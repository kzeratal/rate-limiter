#pragma once

#include <cstddef>
#include <list>
#include <mutex>
#include <string>
#include <unordered_map>

#include "common/clock.hpp"
#include "common/rate_limiter.hpp"
#include "common/sharded.hpp"

namespace ratelimit {

namespace detail {

class TokenBucketShard {
public:
    TokenBucketShard(std::size_t limit, Millis window, const Clock& clock);

    bool allow(const std::string& client_id);
    std::size_t tracked_clients() const;

private:
    struct ClientState {
        double tokens;
        Millis last_refill;
        std::list<const std::string*>::iterator order;  // position in cleanup_order_
    };

    void cleanup_expired_clients(Millis now);

    double ms_per_token_;
    double limit_;
    Millis window_;
    const Clock& clock_;
    std::unordered_map<std::string, ClientState> client_states_;
    // Clients ordered by last refill time, oldest first. Points at the key
    // stored in client_states_ (map nodes never move).
    std::list<const std::string*> cleanup_order_;
    mutable std::mutex mutex_;
};

}  // namespace detail

// Each client has a bucket of `limit` tokens that refills at limit / window.
// Allows bursts of up to `limit`, then a smooth rate. O(1) memory per client.
class TokenBucket final : public RateLimiter {
public:
    TokenBucket(std::size_t shard_count, std::size_t limit, Millis window,
                const Clock& clock = SteadyClock::instance());

    bool allow(const std::string& client_id) override;
    std::size_t tracked_clients() const override;

private:
    detail::Sharded<detail::TokenBucketShard> shards_;
};

}  // namespace ratelimit
