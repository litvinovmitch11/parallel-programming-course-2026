#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace lab3 {
class schedule;
}

namespace lab3::router {

using AirportCode = std::array<char, 3>;

struct Departure {
    int32_t flight_id;
    int32_t dep;
    int32_t arr;
    int32_t base_price;
    AirportCode to;

    std::string_view destination() const { return {to.data(), to.size()}; }
};

class IndexedDepartures {
  public:
    std::size_t size() const { return positions_.size(); }
    const Departure &operator[](std::size_t index) const { return flights_[positions_[index]]; }

  private:
    friend class Index;

    std::span<const Departure> flights_;
    std::span<const std::uint32_t> positions_;
};

class Index {
  public:
    explicit Index(const schedule &timetable);
    [[nodiscard]] std::span<const Departure> departures(std::string_view airport, int32_t earliest,
                                                       int32_t latest) const;
    [[nodiscard]] IndexedDepartures departures_to(std::string_view airport, const AirportCode &to,
                                                  int32_t earliest, int32_t latest) const;

  private:
    struct DestinationRange {
        AirportCode airport;
        std::uint32_t start;
    };

    struct AirportDepartures {
        std::vector<Departure> flights;
        std::vector<std::uint32_t> positions_by_destination;
        std::vector<DestinationRange> destinations;
    };

    std::map<std::string, AirportDepartures, std::less<>> by_airport_;
};

} // namespace lab3::router
