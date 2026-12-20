#include "broker.hpp"

#include <chrono>
#include <thread>
#include <unordered_map>

int partition(const std::string &cat, int parts) {
    std::uint64_t h = 0;
    for (unsigned char c : cat)
        h = h * 31 + c;
    return static_cast<int>(h % parts);
}

void map(const Chunk &chunk, int parts, int level, Broker &b) {
    std::unordered_map<std::string, std::int64_t> sums;
    for (const auto &row : chunk.rows) {
        auto f = split(row, ',');
        if (f[3] != "PAID")
            continue;
        auto v = std::stoll(f[2]);
        if (level == 1)
            b.append(partition(f[1], parts), f[0], f[1], v);
        else
            sums[f[1]] += v;
    }
    for (const auto &[cat, sum] : sums)
        b.append(partition(cat, parts), chunk.id + ":" + cat, cat, sum);
    b.ack(chunk.tag);
}

void reduce(int p, [[maybe_unused]] int level, Broker &b) {
    std::unordered_map<std::string, std::int64_t> sums;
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
