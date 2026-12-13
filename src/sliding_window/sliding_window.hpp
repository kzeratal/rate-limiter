#pragma once

#include <cstdint>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>

#include "common/clock.hpp"
#include "common/rate_limiter.hpp"
#include "common/sharded.hpp"
#include "sliding_window/timestamp_ring.hpp"

namespace ratelimit {

namespace detail {

class SlidingWindowShard {
public:
    SlidingWindowShard(std::uint64_t limit, Millis window, const Clock& clock);

    bool allow(const std::string& client_id);
    std::size_t tracked_clients() const;

private:
    struct ClientState {
        TimestampRing reqs;                             // timestamps of admitted requests
        std::list<const std::string*>::iterator order;  // position in cleanup_order_
    };

    void cleanup_expired_clients(std::int64_t now_ms);

    std::uint64_t limit_;
    std::int64_t window_ms_;
    const Clock& clock_;
    // Clients ordered by their most recent admitted request, oldest first.
    // Points at the key stored in records_: unordered_map nodes never move,
    // so the pointer stays valid until the entry is erased.
    std::list<const std::string*> cleanup_order_;
    std::unordered_map<std::string, ClientState> records_;
    mutable std::mutex mutex_;
};

}  // namespace detail

// Admits at most `limit` requests per client in any rolling `window`.
// Exact, but stores one timestamp per admitted request.
class SlidingWindow final : public RateLimiter {
public:
    SlidingWindow(std::size_t shard_count, std::uint64_t limit, Millis window,
                     const Clock& clock = SteadyClock::instance());

    bool allow(const std::string& client_id) override;
    std::size_t tracked_clients() const override;

private:
    detail::Sharded<detail::SlidingWindowShard> shards_;
};

}  // namespace ratelimit
