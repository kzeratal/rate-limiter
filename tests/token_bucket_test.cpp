#include <atomic>
#include <cmath>
#include <cstdint>
#include <random>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

#include "token_bucket/token_bucket.hpp"

using namespace std::chrono_literals;
using ratelimit::ManualClock;
using ratelimit::TokenBucket;

TEST(TokenBucket, BurstThenSteadyRefill) {
    ManualClock clock;
    TokenBucket limiter(1, 2, 1000ms, clock);  // one token every 500 ms

    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
    clock.advance(499ms);
    EXPECT_FALSE(limiter.allow("a"));
    clock.advance(1ms);
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
}

TEST(TokenBucket, BucketIsCappedAtLimit) {
    ManualClock clock;
    TokenBucket limiter(1, 3, 1000ms, clock);
    EXPECT_TRUE(limiter.allow("a"));
    clock.advance(10'000ms);  // long idle must not bank more than `limit`
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
}

TEST(TokenBucket, FractionalRefillAccumulates) {
    ManualClock clock;
    TokenBucket limiter(1, 3, 1000ms, clock);  // 333.33 ms per token
    for (int i = 0; i < 3; ++i) EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
    for (int i = 0; i < 3; ++i) {
        clock.advance(111ms);
        EXPECT_FALSE(limiter.allow("a"));  // rejected calls still refill
    }
    clock.advance(1ms);  // 334 ms since empty
    EXPECT_TRUE(limiter.allow("a"));
}

// Property: over any interval of length T the bucket admits at most
// limit + T * rate requests.
TEST(TokenBucket, AdmissionsBoundedByBurstPlusRate) {
    constexpr std::int64_t kWindow = 1000;
    constexpr std::size_t kLimit = 5;
    const double rate = static_cast<double>(kLimit) / kWindow;  // tokens per ms
    std::mt19937 rng(54321);
    std::uniform_int_distribution<int> gap(0, 80);

    ManualClock clock;
    TokenBucket limiter(1, kLimit, std::chrono::milliseconds{kWindow}, clock);
    std::vector<std::int64_t> admitted;
    std::int64_t now = 0;
    for (int i = 0; i < 5'000; ++i) {
        const int step = gap(rng);
        clock.advance(std::chrono::milliseconds{step});
        now += step;
        if (limiter.allow("a")) admitted.push_back(now);
    }
    ASSERT_GT(admitted.size(), kLimit);

    for (std::size_t i = 0; i < admitted.size(); ++i) {
        for (std::size_t j = i; j < admitted.size() && j < i + 200; ++j) {
            const double span = static_cast<double>(admitted[j] - admitted[i]);
            const double count = static_cast<double>(j - i + 1);
            ASSERT_LE(count, kLimit + span * rate + 1e-9) << "between t=" << admitted[i]
                                                         << " and t=" << admitted[j];
        }
    }
}

TEST(TokenBucket, RejectsInvalidConfiguration) {
    EXPECT_THROW(TokenBucket(0, 1, 1000ms), std::invalid_argument);
    EXPECT_THROW(TokenBucket(1, 0, 1000ms), std::invalid_argument);
    EXPECT_THROW(TokenBucket(1, 1, 0ms), std::invalid_argument);
    EXPECT_THROW(TokenBucket(1, 1, -5ms), std::invalid_argument);
}

TEST(TokenBucket, ClientsAreIndependent) {
    ManualClock clock;
    TokenBucket limiter(1, 1, 1000ms, clock);
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("b"));
    EXPECT_FALSE(limiter.allow("b"));
}

TEST(TokenBucket, ConcurrentCallsOnOneClientAdmitExactlyLimit) {
    constexpr std::size_t kLimit = 1000;
    ManualClock clock;
    TokenBucket limiter(8, kLimit, 60'000ms, clock);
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

TEST(TokenBucket, EvictionIsInvisibleToTheClient) {
    // A client idle for a full window would have a full bucket anyway, so
    // dropping its state must not change any decision.
    ManualClock clock;
    TokenBucket limiter(1, 2, 1000ms, clock);
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("a"));
    clock.advance(1000ms);
    EXPECT_TRUE(limiter.allow("b"));  // triggers eviction of "a"
    EXPECT_EQ(limiter.tracked_clients(), 1u);
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_TRUE(limiter.allow("a"));
    EXPECT_FALSE(limiter.allow("a"));
}

TEST(TokenBucket, EvictsIdleClients) {
    ManualClock clock;
    TokenBucket limiter(1, 5, 1000ms, clock);
    for (int i = 0; i < 100; ++i) limiter.allow("client-" + std::to_string(i));
    EXPECT_EQ(limiter.tracked_clients(), 100u);
    clock.advance(1000ms);
    limiter.allow("fresh");
    EXPECT_EQ(limiter.tracked_clients(), 1u);
}
