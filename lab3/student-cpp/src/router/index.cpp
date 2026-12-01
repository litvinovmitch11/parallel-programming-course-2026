#include "index.hpp"

#include "schedule.hpp"

#include <algorithm>
#include <iterator>
#include <numeric>

namespace lab3::router {

Index::Index(const schedule &timetable) {
    for (int32_t flight_id = 0; flight_id < timetable.n_flights; ++flight_id) {
        const auto flight = timetable.get(flight_id);
        by_airport_[flight.from].flights.push_back({flight.id,
                                            flight.dep,
                                            flight.arr,
                                            flight.base_price,
                                            {flight.to[0], flight.to[1], flight.to[2]}});
    }

    for (auto &[airport, bucket] : by_airport_) {
        auto &[flights, positions, destinations] = bucket;
        std::ranges::sort(flights, {}, &Departure::dep);
        positions.resize(flights.size());
        std::iota(positions.begin(), positions.end(), std::uint32_t{0});
        // Group positions by destination, preserving departure order within each group.
        std::ranges::stable_sort(positions, {}, [&](auto position) { return flights[position].to; });
        for (std::uint32_t i = 0; i < positions.size(); ++i) {
            const auto &to = flights[positions[i]].to;
            if (destinations.empty() || destinations.back().airport != to) {
                destinations.push_back({to, i});
            }
        }
    }
}

std::span<const Departure> Index::departures(std::string_view airport, int32_t earliest,
                                             int32_t latest) const {
    if (earliest > latest) {
        return {};
    }

    const auto bucket = by_airport_.find(airport);
    if (bucket == by_airport_.end()) {
        return {};
    }

    const auto &flights = bucket->second.flights;
    const auto first = std::ranges::lower_bound(flights, earliest, {}, &Departure::dep);
    const auto last = std::ranges::upper_bound(first, flights.end(), latest, {}, &Departure::dep);
    return {first, last};
}

IndexedDepartures Index::departures_to(std::string_view airport, const AirportCode &to,
                                      int32_t earliest, int32_t latest) const {
    if (earliest > latest) {
        return {};
    }
    const auto origin = by_airport_.find(airport);
    if (origin == by_airport_.end()) {
        return {};
    }
    const auto &[flights, positions, destinations] = origin->second;
    const auto destination = std::ranges::lower_bound(destinations, to, {}, &DestinationRange::airport);
    if (destination == destinations.end() || destination->airport != to) {
        return {};
    }
    const auto next = std::next(destination);
    const auto end = next == destinations.end() ? positions.size() : next->start;
    const auto pair_positions =
        std::span(positions).subspan(destination->start, end - destination->start);
    const auto dep = [&](auto position) { return flights[position].dep; };
    const auto first = std::ranges::lower_bound(pair_positions, earliest, {}, dep);
    const auto last = std::ranges::upper_bound(first, pair_positions.end(), latest, {}, dep);
    IndexedDepartures result;
    result.flights_ = flights;
    result.positions_ = {first, last};
    return result;
}

} // namespace lab3::router
