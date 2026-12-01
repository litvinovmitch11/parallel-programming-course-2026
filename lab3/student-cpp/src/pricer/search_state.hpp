#pragma once

#include "aggregator.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lab3::pricer {

struct KeyRequest {
    price_key key;
    price_result result;
    bool retried = false;
};

class SearchState {
  public:
    explicit SearchState(std::shared_ptr<const lab3::search> input) : input(std::move(input)) {
        std::unordered_map<price_key, std::size_t> positions;
        for (const auto &route : this->input->routes) {
            auto &indices = route_keys_.emplace_back();
            for (const auto &flight : route.flights) {
                const auto [it, inserted] = positions.try_emplace(flight.key(), requests.size());
                if (inserted) {
                    requests.push_back({it->first, {}, false});
                }
                indices.push_back(it->second);
            }
        }
    }

    answer make_answer() const {
        std::vector<answer::route_result> results;
        results.reserve(input->routes.size());
        for (std::size_t route = 0; route < input->routes.size(); ++route) {
            const auto &flights = input->routes[route].flights;
            bool missing_price = false;
            bool no_seats = false;
            std::int32_t total = 0;
            for (std::size_t leg = 0; leg < flights.size(); ++leg) {
                const auto &result = requests[route_keys_[route][leg]].result;
                if (!result.ok()) {
                    missing_price = true;
                    continue;
                }
                const auto price = result.price_of(flights[leg].id);
                if (price < 0) {
                    no_seats = true;
                    break;
                }
                total += price;
            }
            if (no_seats) {
                results.push_back(answer::route_result::no_seats());
            } else if (missing_price) {
                results.push_back(answer::route_result::unpriced());
            } else {
                results.push_back(answer::route_result::priced(total));
            }
        }
        return answer::of(*input, std::move(results));
    }

    const std::shared_ptr<const lab3::search> input;
    std::vector<KeyRequest> requests;

  private:
    std::vector<std::vector<std::size_t>> route_keys_;
};

} // namespace lab3::pricer
