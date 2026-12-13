#include <atomic>
#include <cstdint>
#include <deque>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "sliding_window/sliding_window.hpp"

using namespace std::chrono_literals;
using ratelimit::ManualClock;
using ratelimit::SlidingWindow;

TEST(SlidingWindow, WindowRollsInsteadOfResetting) {
    ManualClock clock;
    SlidingWindow limiter(1, 2, 1000ms, clock);

    EXPECT_TRUE(limiter.allow("a"));   // t=0
    clock.advance(500ms);
    EXPECT_TRUE(limiter.allow("a"));   // t=500
    EXPECT_FALSE(limiter.allow("a"));  // t=500: two in (−500, 500]
    clock.advance(500ms);
    EXPECT_TRUE(limiter.allow("a"));   // t=1000: t=0 has left the window
    clock.advance(200ms);
    EXPECT_FALSE(limiter.allow("a"));  // t=1200: 500 and 1000 still inside
    clock.advance(300ms);
    EXPECT_TRUE(limiter.allow("a"));   // t=1500: 500 has left
}

TEST(SlidingWindow, BoundaryIsExclusiveOfTheOldEdge) {
    ManualClock clock;
    SlidingWindow limiter(1, 1, 1000ms, clock);
    EXPECT_TRUE(limiter.allow("a"));
    clock.advance(999ms);
    EXPECT_FALSE(limiter.allow("a"));
    clock.advance(1ms);
    EXPECT_TRUE(limiter.allow("a"));
}

TEST(SlidingWindow, RejectedRequestsAreNotLogged) {
    ManualClock clock;
    SlidingWindow limiter(1, 1, 1000ms, clock);
    EXPECT_TRUE(limiter.allow("a"));  // t=0
    clock.advance(900ms);
    EXPECT_FALSE(limiter.allow("a"));  // t=900, must not extend the window
    clock.advance(100ms);
    EXPECT_TRUE(limiter.allow("a"));  // t=1000
}

// Property: for random arrival times, no rolling window ever contains more
// than `limit` admitted requests, and every rejection was justified.
TEST(SlidingWindow, NeverExceedsLimitInAnyWindow) {
    constexpr std::int64_t kWindow = 1000;
    constexpr std::size_t kLimit = 7;
    std::mt19937 rng(12345);
    std::uniform_int_distribution<int> gap(0, 120);

    ManualClock clock;
    SlidingWindow limiter(1, kLimit, std::chrono::milliseconds{kWindow}, clock);
    std::deque<std::int64_t> admitted;  // reference model
    std::int64_t now = 0;

    for (int i = 0; i < 20'000; ++i) {
        const int step = gap(rng);
        clock.advance(std::chrono::milliseconds{step});
        now += step;
        while (!admitted.empty() && admitted.front() <= now - kWindow) admitted.pop_front();

        const bool expected = admitted.size() < kLimit;
        ASSERT_EQ(limiter.allow("a"), expected) << "at t=" << now;
        if (expected) admitted.push_back(now);
    }
}

TEST(SlidingWindow, RejectsInvalidConfiguration) {
    EXPECT_THROW(SlidingWindow(0, 1, 1000ms), std::invalid_argument);
    EXPECT_THROW(SlidingWindow(1, 0, 1000ms), std::invalid_argument);
    EXPECT_THROW(SlidingWindow(1, 1, 0ms), std::invalid_argument);
    EXPECT_THROW(SlidingWindow(1, 1, -5ms), std::invalid_argument);
}

TEST(SlidingWindow, ClientsAreIndependent) {
    ManualClock clock;
    SlidingWindow limiter(1, 1, 1000ms, clock);
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("b"));
    EXPECT_FALSE(limiter.allow("b"));
}

TEST(SlidingWindow, ConcurrentCallsOnOneClientAdmitExactlyLimit) {
    constexpr std::size_t kLimit = 1000;
    ManualClock clock;
    SlidingWindow limiter(8, kLimit, 60'000ms, clock);
    std::atomic<std::size_t> admitted{0};
    std::vector<std::thread> threads;
    for (int t = 0; t < 8; ++t) {
        threads.emplace_back([&] {
            for (int i = 0; i < 500; ++i)
                if (limiter.allow("shared")) admitted.fetch_add(1, std::memory_order_relaxed);
        });
    }
    for (auto& th : threads) th.join();
    EXPECT_EQ(admitted.load(), kLimit);
}

TEST(SlidingWindow, ConcurrentCallsAcrossClientsAndTime) {
    // Mostly a target for ThreadSanitizer: many clients, many shards, a clock
    // that moves while other threads are inside allow().
    ManualClock clock;
    SlidingWindow limiter(16, 10, 100ms, clock);
    std::atomic<bool> stop{false};
    std::thread ticker([&] {
        while (!stop.load()) {
            clock.advance(1ms);
            std::this_thread::yield();
        }
    });
    std::vector<std::thread> threads;
    for (int t = 0; t < 4; ++t) {
        threads.emplace_back([&, t] {
            for (int i = 0; i < 20'000; ++i)
                limiter.allow("c" + std::to_string((i * 7 + t) % 257));
        });
    }
    for (auto& th : threads) th.join();
    stop = true;
    ticker.join();
    EXPECT_LE(limiter.tracked_clients(), 257u);
}

TEST(SlidingWindow, EvictsIdleClients) {
    ManualClock clock;
    SlidingWindow limiter(1, 5, 1000ms, clock);
    for (int i = 0; i < 100; ++i) limiter.allow("client-" + std::to_string(i));
    EXPECT_EQ(limiter.tracked_clients(), 100u);

    clock.advance(1000ms);
    limiter.allow("fresh");  // eviction runs lazily on the next call to the shard
    EXPECT_EQ(limiter.tracked_clients(), 1u);
}

TEST(SlidingWindow, ActiveClientIsNotEvicted) {
    ManualClock clock;
    SlidingWindow limiter(1, 5, 1000ms, clock);
    limiter.allow("idle");
    for (int i = 0; i < 5; ++i) {
        clock.advance(300ms);
        limiter.allow("busy");
    }
    EXPECT_EQ(limiter.tracked_clients(), 1u);  // "idle" is gone, "busy" stays
}

TEST(SlidingWindow, ClientEvictedOnlyAfterNewestRequestExpires) {
    ManualClock clock;
    SlidingWindow limiter(1, 2, 1000ms, clock);
    limiter.allow("a");  // t=0
    clock.advance(600ms);
    limiter.allow("a");  // t=600
    clock.advance(600ms);
    limiter.allow("b");  // t=1200: "a" still has t=600 in its window
    EXPECT_EQ(limiter.tracked_clients(), 2u);
    clock.advance(400ms);
    limiter.allow("b");  // t=1600: t=600 has expired
    EXPECT_EQ(limiter.tracked_clients(), 1u);
}
