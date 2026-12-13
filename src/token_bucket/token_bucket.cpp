#include "token_bucket/token_bucket.hpp"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace ratelimit {
namespace detail {

TokenBucketShard::TokenBucketShard(std::size_t limit, Millis window, const Clock& clock)
    : clock_(clock) {
    if (limit == 0)
        throw std::invalid_argument("Limit must be positive.");
    if (window <= Millis::zero())
        throw std::invalid_argument("Window must be positive.");
    limit_ = static_cast<double>(limit);
    window_ = window;
    ms_per_token_ = static_cast<double>(window.count()) / limit;
}

bool TokenBucketShard::allow(const std::string& client_id) {
    std::lock_guard<std::mutex> lock(mutex_);
    const auto now = clock_.now();
    cleanup_expired_clients(now);
    auto [it, inserted] = client_states_.try_emplace(client_id, ClientState{limit_, now, {}});
    auto& state = it->second;

    if (inserted) {
        // Undo the map insert if this allocation throws; otherwise state.order
        // would stay singular and the splice below is undefined behaviour.
        try {
            cleanup_order_.push_back(&it->first);
        } catch (...) {
            client_states_.erase(it);
            throw;
        }
        state.order = std::prev(cleanup_order_.end());
    }

    const auto elapsed = now - state.last_refill;
    state.tokens += elapsed.count() / ms_per_token_;
    state.tokens = std::min(limit_, state.tokens);
    state.last_refill = now;
    cleanup_order_.splice(cleanup_order_.end(), cleanup_order_, state.order);

    if (state.tokens < 1) return false;
    state.tokens--;
    return true;
}

void TokenBucketShard::cleanup_expired_clients(Millis now) {
    while (!cleanup_order_.empty()) {
        auto it = client_states_.find(*cleanup_order_.front());
        const auto elapsed = now - it->second.last_refill;
        if (elapsed < window_) break;
        client_states_.erase(it);
        cleanup_order_.pop_front();
    }
}

std::size_t TokenBucketShard::tracked_clients() const {
    std::lock_guard lock(mutex_);
    return client_states_.size();
}

}  // namespace detail

TokenBucket::TokenBucket(std::size_t shard_count, std::size_t limit, Millis window,
                         const Clock& clock)
    : shards_(shard_count, limit, window, clock) {}

bool TokenBucket::allow(const std::string& client_id) { return shards_.allow(client_id); }

std::size_t TokenBucket::tracked_clients() const { return shards_.tracked_clients(); }

}  // namespace ratelimit
