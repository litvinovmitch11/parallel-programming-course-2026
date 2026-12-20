#include "broker.hpp"

#include <charconv>
#include <chrono>
#include <thread>
#include <unordered_map>
#include <unordered_set>

int partition(const std::string &cat, int parts) {
    std::uint64_t h = 0;
    for (unsigned char c : cat)
        h = h * 31 + c;
    return static_cast<int>(h % parts);
}

static bool parse(const std::vector<std::string> &f, std::int64_t &v) {
    if (f.size() != 4)
        return false;
    for (int i = 0; i < 2; ++i) {
        if (f[i].find_first_not_of(" \t\r\n\f\v") == std::string::npos)
            return false;
    }
    const auto &s = f[2];
    if (s.empty() || s.find_first_not_of("0123456789") != std::string::npos)
        return false;
    auto [p, ec] = std::from_chars(s.data(), s.data() + s.size(), v);
    return ec == std::errc{} && p == s.data() + s.size() &&
           (f[3] == "PAID" || f[3] == "PENDING" || f[3] == "CANCELLED");
}

void map(const Chunk &chunk, int parts, int level, Broker &b) {
    std::unordered_map<std::string, std::int64_t> sums;
    for (const auto &row : chunk.rows) {
        auto f = split(row, ',');
        std::int64_t v;
        if (!parse(f, v)) {
            b.dlq(row);
            continue;
        }
        if (f[3] != "PAID")
            continue;
        if (level == 1)
            b.append(partition(f[1], parts), f[0], f[1], v);
        else
            sums[f[1]] += v;
    }
    for (const auto &[cat, sum] : sums)
        b.append(partition(cat, parts), chunk.id + ":" + cat, cat, sum);
    b.ack(chunk.tag);
}

void reduce(int p, int level, Broker &b) {
    std::unordered_map<std::string, std::int64_t> sums;
    std::unordered_set<std::string> seen;
    int off = b.offset(p);
    while (true) {
        auto batch = b.read(p, off, 64);
        if (batch.state == State::END)
            break;
        if (batch.state == State::WAIT) {
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }
        for (const auto &r : batch.records) {
            if (level < 4 || seen.insert(r.key).second)
                sums[r.category] += r.value;
            off = r.offset + 1;
        }
        b.commit(p, off);
    }
    for (const auto &[cat, sum] : sums) {
        if (sum != 0)
            b.result(p, cat, sum);
    }
}
