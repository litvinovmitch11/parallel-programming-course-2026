#pragma once

#include "router.hpp"

#include <condition_variable>
#include <mutex>
#include <thread>

namespace lab3::router::detail {

class DynamicSearch {
  public:
    DynamicSearch(const Index &index, std::size_t threads, std::size_t chunk_size);

    SearchResult search(std::span<const Departure> first_legs, std::string_view from,
                        const AirportCode &destination, std::span<WorkerMetrics> worker_metrics);

  private:
    struct Query;
    void worker_loop(std::stop_token stop, std::size_t worker_id);

    const Index &index_;
    const std::size_t chunk_size_;
    std::mutex search_mutex_;
    std::mutex mutex_;
    std::condition_variable_any work_ready_;
    std::condition_variable work_done_;
    Query *query_ = nullptr;
    std::size_t generation_ = 0;
    std::size_t remaining_workers_ = 0;
    // jthreads stop and join before the shared state above is destroyed.
    std::vector<std::jthread> workers_;
};

} // namespace lab3::router::detail
