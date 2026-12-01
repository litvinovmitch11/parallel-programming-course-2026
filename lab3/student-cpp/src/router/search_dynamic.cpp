#include "search_dynamic.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <exception>
#include <utility>

namespace lab3::router::detail {

struct DynamicSearch::Query {
    std::span<const Departure> first_legs;
    std::string_view from;
    AirportCode destination;
    std::size_t chunk_count;
    std::span<WorkerMetrics> worker_metrics;
    std::vector<SearchResult> partials;
    std::vector<std::exception_ptr> errors;
    std::atomic<std::size_t> next_chunk{0};
};

DynamicSearch::DynamicSearch(const Index &index, std::size_t threads, std::size_t chunk_size)
    : index_(index), chunk_size_(chunk_size) {
    workers_.reserve(threads);
    for (std::size_t worker_id = 0; worker_id < threads; ++worker_id) {
        workers_.emplace_back(
            [this, worker_id](std::stop_token stop) { worker_loop(stop, worker_id); });
    }
}

SearchResult DynamicSearch::search(std::span<const Departure> first_legs, std::string_view from,
                                   const AirportCode &destination,
                                   std::span<WorkerMetrics> worker_metrics) {
    if (first_legs.empty()) {
        return {};
    }

    const std::lock_guard search_lock(search_mutex_);
    Query query{first_legs,
                from,
                destination,
                1 + (first_legs.size() - 1) / chunk_size_,
                worker_metrics,
                std::vector<SearchResult>(workers_.size()),
                std::vector<std::exception_ptr>(workers_.size())};
    {
        std::unique_lock lock(mutex_);
        query_ = &query;
        remaining_workers_ = workers_.size();
        ++generation_;
        work_ready_.notify_all();
        work_done_.wait(lock, [this] { return remaining_workers_ == 0; });
        query_ = nullptr;
    }

    for (const auto &error : query.errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }
    return merge_results(query.partials);
}

void DynamicSearch::worker_loop(std::stop_token stop, std::size_t worker_id) {
    std::size_t seen_generation = 0;
    while (true) {
        Query *query;
        {
            std::unique_lock lock(mutex_);
            if (!work_ready_.wait(lock, stop, [&] { return generation_ != seen_generation; })) {
                return;
            }
            seen_generation = generation_;
            query = query_;
        }

        try {
            using Clock = std::chrono::steady_clock;
            SearchResult result;
            auto chunk = query->next_chunk.fetch_add(1, std::memory_order_relaxed);
            const bool measure = !query->worker_metrics.empty() && chunk < query->chunk_count;
            const auto started = measure ? Clock::now() : Clock::time_point{};
            while (chunk < query->chunk_count) {
                const auto start = chunk * chunk_size_;
                const auto size = std::min(chunk_size_, query->first_legs.size() - start);
                search_range(index_, query->first_legs.subspan(start, size), query->from,
                             query->destination, result);
                chunk = query->next_chunk.fetch_add(1, std::memory_order_relaxed);
            }
            if (measure) {
                const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                    Clock::now() - started);
                query->worker_metrics[worker_id] = {result.count, elapsed.count()};
            }
            query->partials[worker_id] = std::move(result);
        } catch (...) {
            query->errors[worker_id] = std::current_exception();
        }

        {
            const std::lock_guard lock(mutex_);
            if (--remaining_workers_ == 0) {
                work_done_.notify_one();
            }
        }
    }
}

} // namespace lab3::router::detail
