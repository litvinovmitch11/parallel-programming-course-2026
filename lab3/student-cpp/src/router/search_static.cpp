#include "router.hpp"

#include <algorithm>
#include <chrono>
#include <exception>
#include <thread>
#include <utility>

namespace lab3::router::detail {

SearchResult search_static(const Index &index, std::span<const Departure> first_legs,
                           std::string_view from, const AirportCode &destination,
                           std::size_t threads, std::span<WorkerMetrics> worker_metrics) {
    if (first_legs.empty()) {
        return {};
    }

    const auto worker_count = std::min(threads, first_legs.size());
    const auto block_size = first_legs.size() / worker_count;
    const auto remainder = first_legs.size() % worker_count;
    std::vector<SearchResult> partials(worker_count);
    std::vector<std::exception_ptr> errors(worker_count);
    std::vector<std::jthread> workers;
    workers.reserve(worker_count);

    std::size_t start = 0;
    for (std::size_t worker = 0; worker < worker_count; ++worker) {
        const auto size = block_size + (worker < remainder ? 1 : 0);
        const auto block = first_legs.subspan(start, size);
        start += size;

        workers.emplace_back([&, worker, block] {
            try {
                using Clock = std::chrono::steady_clock;
                SearchResult result;
                const auto started = worker_metrics.empty() ? Clock::time_point{} : Clock::now();
                search_range(index, block, from, destination, result);
                if (!worker_metrics.empty()) {
                    const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                        Clock::now() - started);
                    worker_metrics[worker] = {result.count, elapsed.count()};
                }
                partials[worker] = std::move(result);
            } catch (...) {
                errors[worker] = std::current_exception();
            }
        });
    }

    for (auto &worker : workers) {
        worker.join();
    }
    for (const auto &error : errors) {
        if (error) {
            std::rethrow_exception(error);
        }
    }
    return merge_results(partials);
}

} // namespace lab3::router::detail
