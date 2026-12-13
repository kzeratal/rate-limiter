#pragma once

#include <cstdint>
#include <mutex>
#include <queue>
#include <string>
#include <unordered_map>

#include "common/clock.hpp"
#include "common/rate_limiter.hpp"

namespace ratelimit {

// Admits at most `limit` requests per client in any rolling `window`.
// Exact, but stores one timestamp per admitted request. Thread-safe.
class SlidingWindow final : public RateLimiter {
public:
    SlidingWindow(std::uint64_t limit, Millis window,
                     const Clock& clock = SteadyClock::instance());

    bool allow(const std::string& client_id) override;
    std::size_t tracked_clients() const override;

private:
    std::uint64_t limit_;
    std::int64_t window_ms_;
    const Clock& clock_;
    // Timestamps of each client's admitted requests, oldest first.
    std::unordered_map<std::string, std::queue<std::int64_t>> records_;
    mutable std::mutex mutex_;
};

}  // namespace ratelimit
