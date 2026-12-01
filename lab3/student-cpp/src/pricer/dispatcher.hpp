#pragma once

#include "search_state.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdint>
#include <map>
#include <set>
#include <stdexcept>
#include <stop_token>
#include <thread>
#include <tuple>

namespace lab3::pricer {

namespace asio = boost::asio;

inline std::chrono::milliseconds deadline_guard(const kit &options) {
    const auto guard = options.int_option("guard_ms", 15);
    if (guard <= 0 || guard >= 300) {
        throw std::invalid_argument("guard_ms must be between 1 and 299");
    }
    return std::chrono::milliseconds(guard);
}

struct PendingSearch {
    PendingSearch(asio::io_context &io, std::shared_ptr<const lab3::search> input,
                  std::function<void(answer)> done, std::chrono::milliseconds guard)
        : state(std::move(input)), done(std::move(done)), cutoff(state.input->deadline - guard),
          timer(io, cutoff), remaining(state.requests.size()) {}

    SearchState state;
    std::function<void(answer)> done;
    const clock::time_point cutoff;
    asio::steady_timer timer;
    std::stop_source stop;
    // Keys with a queued or in-flight attempt, including a possible retry.
    std::size_t remaining;
    bool closing = false;
};

struct Job {
    std::shared_ptr<PendingSearch> search;
    std::size_t key_index;

    bool operator<(const Job &other) const {
        return std::tie(search->cutoff, search->state.input->id, key_index) <
               std::tie(other.search->cutoff, other.search->state.input->id, other.key_index);
    }
};

struct AirlineQueue {
    std::size_t limit;
    std::size_t active = 0;
    std::set<Job> pending;
};

// Only this executor changes search state, queues and airline permits.
class Dispatcher : public aggregator {
  public:
    void search(std::shared_ptr<const lab3::search> input,
                std::function<void(answer)> done) final {
        asio::post(io_, [this, input = std::move(input), done = std::move(done)]() mutable {
            start_search(std::move(input), std::move(done));
        });
    }

  protected:
    Dispatcher(kit &resources, std::size_t attempt_limit)
        : client_(resources.client), attempt_limit_(attempt_limit), guard_(deadline_guard(resources)),
          diagnose_(resources.int_option("diag", 0) != 0) {
        for (const auto &[airline, limit] : resources.limits) {
            if (limit > 0) {
                airlines_.emplace(airline, AirlineQueue{static_cast<std::size_t>(limit), 0, {}});
            }
        }
    }

    // Derived classes start and join the executor while their transport state is alive.
    void start_dispatcher() { dispatcher_ = std::jthread([this] { io_.run(); }); }

    void stop_dispatcher() {
        asio::post(io_, [this] {
            stopping_ = true;
            for (auto it = searches_.begin(); it != searches_.end();) {
                auto search = (it++)->second;
                close_search(search);
            }
            if (searches_.empty()) {
                work_guard_.reset();
            }
        });
        dispatcher_.join();
        if (diagnose_) {
            const double divisor = 1e6 * static_cast<double>(std::max(std::size_t{1}, diagnostics_.searches));
            std::fprintf(stderr,
                         "PRICER_DIAG searches=%zu pool_wait_ms_per_search=%.3f "
                         "airline_wait_ms_per_search=%.3f blocking_get_ms_per_search=%.3f "
                         "peak_attempts=%zu "
                         "max_timer_lag_ms=%.3f\n",
                         diagnostics_.searches, diagnostics_.pool_queue.count() / divisor,
                         diagnostics_.airline_queue.count() / divisor, diagnostics_.blocking_get.count() / divisor,
                         diagnostics_.peak_attempts,
                         diagnostics_.max_timer_lag.count() / 1e6);
        }
    }

    airline_client &client_;
    asio::io_context io_{1};
    bool diagnostics_enabled() const { return diagnose_; }

    void complete(const Job &job, price_result result, std::chrono::nanoseconds blocked = {}) {
        auto &search = *job.search;
        auto &request = search.state.requests[job.key_index];
        auto &airline = airlines_.at(request.key.airline);
        --airline.active;
        --active_attempts_;
        if (diagnose_) {
            diagnostics_.blocking_get += blocked;
        }

        const auto remaining = search.cutoff - clock::now();
        if (!search.closing && result.k == price_result::kind::err && !request.retried &&
            remaining >= std::chrono::milliseconds(40)) {
            request.retried = true;
            airline.pending.insert(job);
        } else {
            request.result = std::move(result);
            --search.remaining;
        }

        if (!search.closing && remaining <= clock::duration::zero()) {
            close_search(job.search);
        } else if (search.remaining == 0) {
            finish_search(job.search);
        }
        dispatch();
    }

  private:
    struct Diagnostics {
        clock::time_point last = clock::now();
        std::chrono::nanoseconds pool_queue{};
        std::chrono::nanoseconds airline_queue{};
        std::chrono::nanoseconds blocking_get{};
        std::chrono::nanoseconds max_timer_lag{};
        std::size_t waiting_for_pool = 0;
        std::size_t waiting_for_airline = 0;
        std::size_t searches = 0;
        std::size_t peak_attempts = 0;
    };

    virtual void launch(Job job) = 0;

    void start_search(std::shared_ptr<const lab3::search> input,
                      std::function<void(answer)> done) {
        auto search = std::make_shared<PendingSearch>(io_, std::move(input), std::move(done), guard_);
        searches_.emplace(search->state.input->id, search);
        for (std::size_t i = 0; i < search->state.requests.size(); ++i) {
            const auto airline = airlines_.find(search->state.requests[i].key.airline);
            if (airline == airlines_.end()) {
                --search->remaining;
            } else {
                airline->second.pending.insert(Job{search, i});
            }
        }

        if (clock::now() >= search->cutoff) {
            close_search(search);
        } else if (search->remaining == 0) {
            finish_search(search);
        } else {
            search->timer.async_wait([this, search](const boost::system::error_code &error) {
                if (!error) {
                    if (diagnose_) {
                        const auto lag = std::chrono::duration_cast<std::chrono::nanoseconds>(
                            clock::now() - search->cutoff);
                        diagnostics_.max_timer_lag = std::max(diagnostics_.max_timer_lag, lag);
                    }
                    close_search(search);
                    dispatch();
                }
            });
            dispatch();
        }
    }

    void dispatch() {
        while (!stopping_ && active_attempts_ < attempt_limit_) {
            AirlineQueue *selected = nullptr;
            for (auto &[code, airline] : airlines_) {
                if (airline.active < airline.limit && !airline.pending.empty() &&
                    (selected == nullptr || *airline.pending.begin() < *selected->pending.begin())) {
                    selected = &airline;
                }
            }
            if (selected == nullptr) {
                break;
            }

            auto job = *selected->pending.begin();
            if (clock::now() >= job.search->cutoff) {
                close_search(job.search);
                continue;
            }
            selected->pending.erase(selected->pending.begin());
            ++selected->active;
            ++active_attempts_;
            if (diagnose_) {
                diagnostics_.peak_attempts = std::max(diagnostics_.peak_attempts, active_attempts_);
            }
            launch(std::move(job));
        }
        if (diagnose_) {
            sample_queues();
        }
    }

    void sample_queues() {
        const auto now = clock::now();
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(now - diagnostics_.last);
        diagnostics_.pool_queue += elapsed * static_cast<std::int64_t>(diagnostics_.waiting_for_pool);
        diagnostics_.airline_queue += elapsed * static_cast<std::int64_t>(diagnostics_.waiting_for_airline);
        diagnostics_.last = now;
        diagnostics_.waiting_for_pool = 0;
        diagnostics_.waiting_for_airline = 0;
        for (const auto &[code, airline] : airlines_) {
            if (airline.active == airline.limit) {
                diagnostics_.waiting_for_airline += airline.pending.size();
            } else if (active_attempts_ == attempt_limit_) {
                diagnostics_.waiting_for_pool += airline.pending.size();
            }
        }
    }

    void close_search(const std::shared_ptr<PendingSearch> &search) {
        if (search->closing) {
            return;
        }
        search->closing = true;
        search->stop.request_stop();
        for (std::size_t i = 0; i < search->state.requests.size(); ++i) {
            const auto airline = airlines_.find(search->state.requests[i].key.airline);
            if (airline != airlines_.end()) {
                search->remaining -= airline->second.pending.erase(Job{search, i});
            }
        }
        if (search->remaining == 0) {
            finish_search(search);
        }
    }

    void finish_search(const std::shared_ptr<PendingSearch> &search) {
        // A timeout handler may already be queued even if its timer is cancelled here.
        search->closing = true;
        search->timer.cancel();
        auto result = search->state.make_answer();
        searches_.erase(search->state.input->id);
        if (diagnose_) {
            ++diagnostics_.searches;
        }
        auto done = std::move(search->done);
        done(std::move(result));
        if (stopping_ && searches_.empty()) {
            work_guard_.reset();
        }
    }

    const std::size_t attempt_limit_;
    const std::chrono::milliseconds guard_;
    const bool diagnose_;
    Diagnostics diagnostics_;
    asio::executor_work_guard<asio::io_context::executor_type> work_guard_{io_.get_executor()};
    bool stopping_ = false;
    std::size_t active_attempts_ = 0;
    std::map<std::string, AirlineQueue> airlines_;
    std::map<uint64_t, std::shared_ptr<PendingSearch>> searches_;
    std::jthread dispatcher_;
};

} // namespace lab3::pricer
