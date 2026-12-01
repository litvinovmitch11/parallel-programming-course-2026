#include "index.hpp"
#include "router.hpp"
#include "schedule.hpp"

#include <charconv>
#include <chrono>
#include <exception>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
constexpr int days_per_week = 7;

bool parse_positive_size(std::string_view text, std::size_t &value) {
    const auto end = text.data() + text.size();
    const auto [ptr, error] = std::from_chars(text.data(), end, value);
    return error == std::errc{} && ptr == end && value > 0;
}

void measure_query(lab3::router::Searcher &searcher, int query_number, std::string_view from,
                   std::string_view to, int day, std::size_t warmup, std::size_t runs) {
    lab3::router::SearchMetrics metrics;
    for (std::size_t run = 0; run < warmup; ++run) {
        searcher.search(from, to, day, &metrics);
    }
    for (std::size_t run = 0; run < runs; ++run) {
        const auto start = std::chrono::steady_clock::now();
        const auto result = searcher.search(from, to, day, &metrics);
        const auto elapsed = std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now() - start);

        std::cout << query_number << ',' << run + 1 << ',' << elapsed.count() << ',' << result.count
                  << ',' << metrics.first_legs;
        for (const auto &worker : metrics.workers) {
            std::cout << ',' << worker.routes;
        }
        for (const auto &worker : metrics.workers) {
            std::cout << ',' << worker.elapsed_ns;
        }
        std::cout << '\n';
    }
}
} // namespace

int main(int argc, char *argv[]) {
    lab3::router::SearchOptions options;
    std::size_t warmup = 0;
    std::size_t runs = 0;
    if (argc >= 6 && std::string_view(argv[argc - 3]) == "--metrics") {
        if (!parse_positive_size(argv[argc - 2], warmup) ||
            !parse_positive_size(argv[argc - 1], runs)) {
            std::cerr << "--metrics expects positive warmup and sample counts\n";
            return 2;
        }
        argc -= 3;
    }
    if (argc == 5 && std::string_view(argv[3]) == "--static") {
        if (!parse_positive_size(argv[4], options.threads)) {
            std::cerr << "--static expects a positive thread count\n";
            return 2;
        }
        options.mode = lab3::router::SearchMode::static_threads;
    } else if (argc == 6 && std::string_view(argv[3]) == "--dynamic") {
        if (!parse_positive_size(argv[4], options.threads) ||
            !parse_positive_size(argv[5], options.chunk_size)) {
            std::cerr << "--dynamic expects a positive thread count and chunk size\n";
            return 2;
        }
        options.mode = lab3::router::SearchMode::dynamic_threads;
    } else if (argc != 3) {
        std::cerr << "Usage: " << argv[0]
                  << " <schedule.bin> <queries.txt> [--static N | --dynamic N CHUNK_SIZE]"
                     " [--metrics WARMUP RUNS]\n";
        return 2;
    }

    try {
        std::ifstream queries(argv[2]);
        if (!queries) {
            throw std::runtime_error(std::string("Cannot open ") + argv[2]);
        }

        const lab3::router::Index index(lab3::schedule::open(argv[1]));
        lab3::router::Searcher searcher(index, options);

        std::string from, to;
        int day;
        for (int query_number = 1; queries >> from; ++query_number) {
            if (!(queries >> to >> day) || day < 0 || day >= days_per_week) {
                throw std::runtime_error("Invalid query Q" + std::to_string(query_number));
            }

            if (runs != 0) {
                measure_query(searcher, query_number, from, to, day, warmup, runs);
                continue;
            }

            const auto start = std::chrono::steady_clock::now();
            const auto result = searcher.search(from, to, day);
            const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - start);

            std::cout << 'Q' << query_number << ' ' << from << ' ' << to << ' ' << day
                      << " count=" << result.count << " ms=" << elapsed.count() << '\n';
            for (const auto &route : result.top) {
                std::cout << "  " << route.price << ' ' << route.duration << ' '
                          << route.flight_ids.front();
                for (std::size_t i = 1; i < route.flight_ids.size(); ++i) {
                    std::cout << '-' << route.flight_ids[i];
                }
                std::cout << '\n';
            }
        }
        if (queries.bad()) {
            throw std::runtime_error(std::string("Cannot read ") + argv[2]);
        }
    } catch (const std::exception &error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
