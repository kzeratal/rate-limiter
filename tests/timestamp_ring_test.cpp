#include <cstdint>
#include <deque>
#include <random>

#include <gtest/gtest.h>

#include "sliding_window/timestamp_ring.hpp"

using ratelimit::detail::TimestampRing;

TEST(TimestampRing, MatchesDequeUnderRandomOperations) {
    for (std::size_t max_size : {1u, 2u, 3u, 7u, 64u}) {
        std::mt19937 rng(static_cast<unsigned>(max_size));
        TimestampRing ring;
        std::deque<std::int64_t> model;
        std::int64_t next = 0;
        for (int i = 0; i < 10'000; ++i) {
            const bool push = model.empty() || (model.size() < max_size && rng() % 2 == 0);
            if (push) {
                ring.push_back(next, max_size);
                model.push_back(next++);
            } else {
                ring.pop_front();
                model.pop_front();
            }
            ASSERT_EQ(ring.size(), model.size());
            if (!model.empty()) {
                ASSERT_EQ(ring.front(), model.front());
                ASSERT_EQ(ring.back(), model.back());
            }
        }
    }
}
