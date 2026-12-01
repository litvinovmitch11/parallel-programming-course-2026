#include "router.hpp"

#include "search_dynamic.hpp"

#include <algorithm>
#include <chrono>
#include <initializer_list>
#include <stdexcept>
#include <utility>

namespace lab3::router {
namespace {

constexpr int min_layover = 60;
constexpr int max_layover = 360;
constexpr int minutes_per_day = 1440;
constexpr std::size_t top_limit = 10;

bool better_route(std::int64_t price, std::int64_t duration,
                  std::span<const std::int32_t> flight_ids, const Route &other) {
    if (price != other.price) {
        return price < other.price;
    }
    if (duration != other.duration) {
        return duration < other.duration;
    }
    return std::ranges::lexicographical_compare(flight_ids, other.flight_ids);
}

void record_route(SearchResult &result, std::int64_t price, std::int64_t duration,
                  std::initializer_list<std::int32_t> flight_ids) {
    ++result.count;

    const auto better_than = [&](const Route &other) {
        return better_route(price, duration, flight_ids, other);
    };

    auto &top = result.top;
    if (top.size() == top_limit && !better_than(top.back())) {
        return;
    }

    const auto position = std::ranges::find_if(top, better_than);
    top.insert(position, Route{price, duration, flight_ids});
    if (top.size() > top_limit) {
        top.pop_back();
    }
}

void search_from_first_leg(const Index &index, const Departure &first, std::string_view from,
                           const AirportCode &destination, SearchResult &result) {
    const auto first_to = first.destination();
    if (first_to == from) {
        return;
    }

    const std::int64_t start = first.dep;
    if (first.to == destination) {
        record_route(result, first.base_price, first.arr - start, {first.flight_id});
        return;
    }

    const auto second_legs =
        index.departures(first_to, first.arr + min_layover, first.arr + max_layover);
    for (const auto &second : second_legs) {
        const auto second_to = second.destination();
        if (second_to == from || second.to == first.to) {
            continue;
        }

        const auto price = static_cast<std::int64_t>(first.base_price) + second.base_price;
        if (second.to == destination) {
            record_route(result, price, second.arr - start, {first.flight_id, second.flight_id});
            continue;
        }

        const auto third_legs = index.departures_to(second_to, destination, second.arr + min_layover,
                                                    second.arr + max_layover);
        for (std::size_t i = 0; i < third_legs.size(); ++i) {
            const auto &third = third_legs[i];
            record_route(result, price + third.base_price, third.arr - start,
                         {first.flight_id, second.flight_id, third.flight_id});
        }
    }
}

} // namespace

Searcher::Searcher(const Index &index, SearchOptions options) : index_(index), options_(options) {
    if (options_.mode != SearchMode::sequential && options_.threads == 0) {
        throw std::invalid_argument("Thread count must be positive");
    }
    if (options_.mode == SearchMode::dynamic_threads) {
        if (options_.chunk_size == 0) {
            throw std::invalid_argument("Chunk size must be positive");
        }
        dynamic_ =
            std::make_unique<detail::DynamicSearch>(index_, options_.threads, options_.chunk_size);
    }
}

Searcher::~Searcher() = default;

SearchResult Searcher::search(std::string_view from, std::string_view to, int day,
                              SearchMetrics *metrics) {
    std::span<WorkerMetrics> worker_metrics;
    if (metrics != nullptr) {
        metrics->first_legs = 0;
        const auto worker_count = options_.mode == SearchMode::sequential ? 1 : options_.threads;
        metrics->workers.assign(worker_count, WorkerMetrics{});
        worker_metrics = metrics->workers;
    }
    if (from == to || to.size() != AirportCode{}.size()) {
        return {};
    }

    const AirportCode destination{to[0], to[1], to[2]};
    const auto first_minute = day * minutes_per_day;
    const auto first_legs =
        index_.departures(from, first_minute, first_minute + minutes_per_day - 1);
    if (metrics != nullptr) {
        metrics->first_legs = first_legs.size();
    }

    switch (options_.mode) {
    case SearchMode::sequential: {
        using Clock = std::chrono::steady_clock;
        const auto started = worker_metrics.empty() ? Clock::time_point{} : Clock::now();
        SearchResult result;
        detail::search_range(index_, first_legs, from, destination, result);
        if (!worker_metrics.empty() && !first_legs.empty()) {
            const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
                Clock::now() - started);
            worker_metrics.front() = {result.count, elapsed.count()};
        }
        return result;
    }
    case SearchMode::static_threads:
        return detail::search_static(index_, first_legs, from, destination, options_.threads,
                                     worker_metrics);
    case SearchMode::dynamic_threads:
        return dynamic_->search(first_legs, from, destination, worker_metrics);
    }
    throw std::logic_error("Unknown search mode");
}

void detail::search_range(const Index &index, std::span<const Departure> first_legs,
                          std::string_view from, const AirportCode &destination,
                          SearchResult &result) {
    for (const auto &first : first_legs) {
        search_from_first_leg(index, first, from, destination, result);
    }
}

SearchResult detail::merge_results(std::span<SearchResult> partials) {
    SearchResult result;
    for (auto &partial : partials) {
        result.count += partial.count;
        for (auto &route : partial.top) {
            result.top.push_back(std::move(route));
        }
    }

    std::ranges::sort(result.top, [](const Route &left, const Route &right) {
        return better_route(left.price, left.duration, left.flight_ids, right);
    });
    if (result.top.size() > top_limit) {
        result.top.resize(top_limit);
    }
    return result;
}

} // namespace lab3::router
