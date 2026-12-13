// Throughput under contention, and heap memory per tracked client.
//
//   bench throughput [threads...]   e.g. bench throughput 1 2 4 8
//   bench memory
#include <malloc.h>
#include <sys/wait.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <memory>
#include <new>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include "sliding_window/sliding_window.hpp"
#include "token_bucket/token_bucket.hpp"

// ---- heap accounting -------------------------------------------------------
// Counts bytes actually reserved by malloc (usable size), so allocator slack
// is included: that is what a process really pays.
static std::atomic<long long> g_live_bytes{0};

static void* counted(void* p) {
    if (!p) throw std::bad_alloc();
    g_live_bytes.fetch_add(static_cast<long long>(malloc_usable_size(p)), std::memory_order_relaxed);
    return p;
}
static void uncounted(void* p) noexcept {
    if (!p) return;
    g_live_bytes.fetch_sub(static_cast<long long>(malloc_usable_size(p)), std::memory_order_relaxed);
    std::free(p);
}
static std::size_t round_up(std::size_t n, std::size_t a) { return (n + a - 1) / a * a; }

void* operator new(std::size_t n) { return counted(std::malloc(n ? n : 1)); }
void* operator new[](std::size_t n) { return counted(std::malloc(n ? n : 1)); }
void* operator new(std::size_t n, std::align_val_t a) {
    const auto al = static_cast<std::size_t>(a);
    return counted(std::aligned_alloc(al, round_up(n ? n : 1, al)));
}
void* operator new[](std::size_t n, std::align_val_t a) { return operator new(n, a); }
void operator delete(void* p) noexcept { uncounted(p); }
void operator delete[](void* p) noexcept { uncounted(p); }
void operator delete(void* p, std::size_t) noexcept { uncounted(p); }
void operator delete[](void* p, std::size_t) noexcept { uncounted(p); }
void operator delete(void* p, std::align_val_t) noexcept { uncounted(p); }
void operator delete[](void* p, std::align_val_t) noexcept { uncounted(p); }
void operator delete(void* p, std::size_t, std::align_val_t) noexcept { uncounted(p); }
void operator delete[](void* p, std::size_t, std::align_val_t) noexcept { uncounted(p); }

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
    {"token_bucket",
     [](std::size_t s, std::size_t l) {
         return std::make_unique<ratelimit::TokenBucket>(s, l, 1000ms);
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

static void memory() {
    constexpr std::size_t kClients = 100'000;
    const auto ids = make_ids(kClients);
    std::printf("| algorithm | limit | requests per client | bytes per client |\n"
                "|---|---:|---:|---:|\n");
    for (const auto& algo : kAlgos) {
        for (std::size_t limit : {2u, 100u}) {
            for (std::size_t reqs : {std::size_t{1}, limit}) {
                // Measure each case in a fresh child process so heap reuse from
                // the previous case cannot change malloc's usable sizes.
                std::fflush(stdout);
                const pid_t pid = fork();
                if (pid == 0) {
                    const long long before = g_live_bytes.load();
                    auto limiter = algo.make(16, limit);
                    for (const auto& id : ids)
                        for (std::size_t r = 0; r < reqs; ++r) limiter->allow(id);
                    const long long used = g_live_bytes.load() - before;
                    std::printf("| %s | %zu | %zu | %.0f |\n", algo.name, limit, reqs,
                                static_cast<double>(used) / kClients);
                    std::fflush(stdout);
                    _exit(0);
                }
                waitpid(pid, nullptr, 0);
            }
        }
    }
}

int main(int argc, char** argv) {
    const std::string mode = argc > 1 ? argv[1] : "throughput";
    if (mode == "memory") {
        memory();
    } else if (mode == "throughput") {
        std::vector<int> threads;
        for (int i = 2; i < argc; ++i) threads.push_back(std::atoi(argv[i]));
        if (threads.empty()) {
            const int hw = static_cast<int>(std::thread::hardware_concurrency());
            for (int t = 1; t <= std::max(1, hw); t *= 2) threads.push_back(t);
        }
        throughput(threads);
    } else {
        std::fprintf(stderr, "usage: %s [throughput [threads...] | memory]\n", argv[0]);
        return 2;
    }
}
