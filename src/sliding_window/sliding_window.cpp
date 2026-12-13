#include "sliding_window/sliding_window.hpp"

#include <iterator>
#include <stdexcept>

namespace ratelimit {
namespace detail {

SlidingWindowShard::SlidingWindowShard(std::uint64_t limit, Millis window,
                                             const Clock& clock)
    : limit_(limit), window_ms_(window.count()), clock_(clock) {
    if (limit == 0)
        throw std::invalid_argument("Limit must be positive.");
    if (window <= Millis::zero())
        throw std::invalid_argument("Window must be positive.");
}

void SlidingWindowShard::cleanup_expired_clients(std::int64_t now_ms) {
    while (!cleanup_order_.empty()) {
        auto it = records_.find(*cleanup_order_.front());
        const ClientState& state = it->second;
        if (state.reqs.back() > now_ms - window_ms_) break;
        records_.erase(it);
        cleanup_order_.pop_front();
    }
}

bool SlidingWindowShard::allow(const std::string& client_id) {
    std::lock_guard lock(mutex_);

    const std::int64_t now_ms = clock_.now().count();
    cleanup_expired_clients(now_ms);

    auto [it, inserted] = records_.try_emplace(client_id);
    ClientState& state = it->second;
    if (inserted) {
        // If this allocation throws, undo the map insert: a client without a
        // cleanup_order_ entry would never be evicted, and an empty log would
        // break cleanup_expired_clients().
        try {
            cleanup_order_.push_back(&it->first);
        } catch (...) {
            records_.erase(it);
            throw;
        }
        state.order = std::prev(cleanup_order_.end());
    }

    while (!state.reqs.empty() && state.reqs.front() <= now_ms - window_ms_)
        state.reqs.pop_front();

    if (state.reqs.size() >= limit_)
        return false;

    state.reqs.push_back(now_ms, limit_);
    cleanup_order_.splice(cleanup_order_.end(), cleanup_order_, state.order);
    return true;
}

std::size_t SlidingWindowShard::tracked_clients() const {
    std::lock_guard lock(mutex_);
    return records_.size();
}

}  // namespace detail

SlidingWindow::SlidingWindow(std::size_t shard_count, std::uint64_t limit, Millis window,
                                   const Clock& clock)
    : shards_(shard_count, limit, window, clock) {}

bool SlidingWindow::allow(const std::string& client_id) { return shards_.allow(client_id); }

std::size_t SlidingWindow::tracked_clients() const { return shards_.tracked_clients(); }

}  // namespace ratelimit
