// Throughput under contention.
//
//   bench throughput [threads...]   e.g. bench throughput 1 2 4 8
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "sliding_window/sliding_window.hpp"

// ---------------------------------------------------------------------------
using namespace std::chrono_literals;
using Factory = std::function<std::unique_ptr<ratelimit::RateLimiter>(std::size_t shards,
                                                                       std::size_t limit)>;

struct Algo {
    const char* name;
    Factory make;
};

static const Algo kAlgos[] = {
    {"sliding_window",
     [](std::size_t s, std::size_t l) {
         return std::make_unique<ratelimit::SlidingWindow>(s, l, 1000ms);
     }},
};

static std::vector<std::string> make_ids(std::size_t n) {
    std::vector<std::string> ids;
    ids.reserve(n);
    char buf[32];
    for (std::size_t i = 0; i < n; ++i) {
        std::snprintf(buf, sizeof buf, "client-%06zu", i);  // 13 chars: fits SSO
        ids.emplace_back(buf);
    }
    return ids;
}

static void throughput(const std::vector<int>& thread_counts) {
    constexpr std::size_t kClients = 10'000;
    constexpr std::size_t kOpsPerThread = 1'000'000;
    constexpr std::size_t kLimit = 100;
    const std::size_t shard_counts[] = {1, 4, 16, 64};
    const auto ids = make_ids(kClients);

    std::printf("| algorithm | shards | threads | Mops/s |\n|---|---:|---:|---:|\n");
    for (const auto& algo : kAlgos) {
        for (std::size_t shards : shard_counts) {
            for (int threads : thread_counts) {
                auto limiter = algo.make(shards, kLimit);
                std::atomic<int> ready{0};
                std::atomic<bool> go{false};
                std::vector<std::thread> pool;
                for (int t = 0; t < threads; ++t) {
                    pool.emplace_back([&, t] {
                        std::mt19937_64 rng(t + 1);
                        std::uniform_int_distribution<std::size_t> pick(0, kClients - 1);
                        std::vector<std::size_t> order(kOpsPerThread);
                        for (auto& o : order) o = pick(rng);
                        ready.fetch_add(1);
                        while (!go.load(std::memory_order_acquire)) {}
                        std::size_t admitted = 0;
                        for (std::size_t o : order) admitted += limiter->allow(ids[o]);
                        if (admitted == static_cast<std::size_t>(-1)) std::puts("");  // keep
                    });
                }
                while (ready.load() != threads) {}
                const auto start = std::chrono::steady_clock::now();
                go.store(true, std::memory_order_release);
                for (auto& th : pool) th.join();
                const std::chrono::duration<double> secs = std::chrono::steady_clock::now() - start;
                const double mops = threads * kOpsPerThread / secs.count() / 1e6;
                std::printf("| %s | %zu | %d | %.2f |\n", algo.name, shards, threads, mops);
                std::fflush(stdout);
            }
        }
    }
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "throughput";
    if (mode == "throughput") {
        std::vector<int> threads;
        for (int i = 2; i < argc; ++i) threads.push_back(std::atoi(argv[i]));
        if (threads.empty()) {
            const int hw = static_cast<int>(std::thread::hardware_concurrency());
            for (int t = 1; t <= std::max(1, hw); t *= 2) threads.push_back(t);
        }
        throughput(threads);
    } else {
        std::fprintf(stderr, "usage: %s [throughput [threads...]]\n", argv[0]);
        return 2;
    }
}
