#include "pricer/dispatcher.hpp"

#include <boost/asio/bind_cancellation_slot.hpp>
#include <boost/asio/cancellation_signal.hpp>

#include <condition_variable>
#include <deque>
#include <exception>
#include <limits>
#include <mutex>

namespace lab3::pricer {
namespace {

using namespace std::chrono_literals;

std::size_t pool_size(const kit &options) {
    const auto size = options.int_option("pool", 128);
    if (size <= 0) {
        throw std::invalid_argument("pool must be positive");
    }
    return static_cast<std::size_t>(size);
}

class BlockingAggregator final : public Dispatcher {
  public:
    explicit BlockingAggregator(kit &resources) : BlockingAggregator(resources, pool_size(resources)) {}

    ~BlockingAggregator() override {
        stop_dispatcher();
        for (auto &worker : workers_) {
            worker.request_stop();
        }
    }

  private:
    BlockingAggregator(kit &resources, std::size_t size) : Dispatcher(resources, size) {
        workers_.reserve(size);
        for (std::size_t i = 0; i < size; ++i) {
            workers_.emplace_back([this](std::stop_token stop) { worker_loop(stop); });
        }
        start_dispatcher();
    }

    void launch(Job job) override {
        {
            const std::lock_guard lock(jobs_mutex_);
            jobs_.push_back(std::move(job));
        }
        jobs_ready_.notify_one();
    }

    void worker_loop(std::stop_token stop) {
        while (true) {
            std::unique_lock lock(jobs_mutex_);
            if (!jobs_ready_.wait(lock, stop, [this] { return !jobs_.empty(); })) {
                return;
            }
            auto job = std::move(jobs_.front());
            jobs_.pop_front();
            lock.unlock();

            const auto &search = *job.search;
            const auto remaining = std::chrono::duration_cast<std::chrono::nanoseconds>(
                search.cutoff - clock::now());
            const auto search_stop = search.stop.get_token();
            price_result result;
            std::chrono::nanoseconds blocked{};
            if (remaining > 0ns && !search_stop.stop_requested()) {
                const auto started = diagnostics_enabled() ? clock::now() : clock::time_point{};
                try {
                    result = client_.get(search.state.requests[job.key_index].key,
                                         search.state.input->id, remaining, search_stop);
                } catch (const boost::system::system_error &) {
                    // A transport failure leaves this key without a price.
                }
                if (diagnostics_enabled()) {
                    blocked = std::chrono::duration_cast<std::chrono::nanoseconds>(clock::now() - started);
                }
            }

            asio::post(io_, [this, job = std::move(job), result = std::move(result), blocked]() mutable {
                complete(job, std::move(result), blocked);
            });
        }
    }

    std::mutex jobs_mutex_;
    std::condition_variable_any jobs_ready_;
    std::deque<Job> jobs_;
    std::vector<std::jthread> workers_;
};

class AttemptCancellation {
  public:
    explicit AttemptCancellation(std::stop_token stop) : on_stop_(stop, Emit{signal_}) {}

    asio::cancellation_slot slot() { return signal_.slot(); }

  private:
    struct Emit {
        asio::cancellation_signal &signal;
        void operator()() const { signal.emit(asio::cancellation_type::terminal); }
    };

    asio::cancellation_signal signal_;
    std::stop_callback<Emit> on_stop_;
};

class AsyncAggregator final : public Dispatcher {
  public:
    explicit AsyncAggregator(kit &resources)
        : Dispatcher(resources, std::numeric_limits<std::size_t>::max()) {
        start_dispatcher();
    }

    ~AsyncAggregator() override { stop_dispatcher(); }

  private:
    void launch(Job job) override {
        auto cancellation = std::make_shared<AttemptCancellation>(job.search->stop.get_token());
        auto pending = request_price(job);
        auto completion = [this, job = std::move(job), cancellation](std::exception_ptr error,
                                                                      price_result result) {
            // Keep the cancellation signal alive until co_spawn delivers completion.
            (void)cancellation;
            complete(job, error ? price_result{} : std::move(result));
        };
        asio::co_spawn(io_, std::move(pending),
                       asio::bind_cancellation_slot(cancellation->slot(), std::move(completion)));
    }

    asio::awaitable<price_result> request_price(Job job) {
        const auto &search = *job.search;
        if (search.stop.stop_requested() || clock::now() >= search.cutoff) {
            co_return price_result{};
        }
        co_return co_await client_.async_get(search.state.requests[job.key_index].key,
                                             search.state.input->id);
    }
};

LAB3_REGISTER("student", BlockingAggregator);
LAB3_REGISTER("async", AsyncAggregator);

} // namespace
} // namespace lab3::pricer
