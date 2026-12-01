#pragma once

#include "index.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace lab3::router {

namespace detail {
class DynamicSearch;
}

struct Route {
    std::int64_t price;
    std::int64_t duration;
    std::vector<std::int32_t> flight_ids;
};

struct SearchResult {
    std::uint64_t count = 0;
    std::vector<Route> top;
};

struct WorkerMetrics {
    std::uint64_t routes = 0;
    std::int64_t elapsed_ns = 0;
};

struct SearchMetrics {
    std::size_t first_legs = 0;
    std::vector<WorkerMetrics> workers;
};

enum class SearchMode { sequential, static_threads, dynamic_threads };

struct SearchOptions {
    SearchMode mode = SearchMode::sequential;
    std::size_t threads = 1;
    std::size_t chunk_size = 1;
};

class Searcher {
  public:
    explicit Searcher(const Index &index, SearchOptions options = {});
    ~Searcher();

    // Processes one query and waits for its complete result.
    SearchResult search(std::string_view from, std::string_view to, int day,
                        SearchMetrics *metrics = nullptr);

  private:
    const Index &index_;
    SearchOptions options_;
    std::unique_ptr<detail::DynamicSearch> dynamic_;
};

} // namespace lab3::router

namespace lab3::router::detail {

void search_range(const Index &index, std::span<const Departure> first_legs, std::string_view from,
                  const AirportCode &destination, SearchResult &result);

SearchResult search_static(const Index &index, std::span<const Departure> first_legs,
                           std::string_view from, const AirportCode &destination,
                           std::size_t threads, std::span<WorkerMetrics> worker_metrics);

SearchResult merge_results(std::span<SearchResult> partials);

} // namespace lab3::router::detail
