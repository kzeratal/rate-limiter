#include "sliding_window/sliding_window.hpp"

#include <stdexcept>

namespace ratelimit {

SlidingWindow::SlidingWindow(std::uint64_t limit, Millis window, const Clock& clock)
    : limit_(limit), window_ms_(window.count()), clock_(clock) {
    if (limit == 0)
        throw std::invalid_argument("Limit must be positive.");
    if (window <= Millis::zero())
        throw std::invalid_argument("Window must be positive.");
}

bool SlidingWindow::allow(const std::string& client_id) {
    std::lock_guard lock(mutex_);

    const std::int64_t now_ms = clock_.now().count();

    auto& reqs = records_[client_id];
    while (!reqs.empty() && reqs.front() <= now_ms - window_ms_)
        reqs.pop();

    if (reqs.size() >= limit_)
        return false;

    reqs.push(now_ms);
    return true;
}

std::size_t SlidingWindow::tracked_clients() const {
    std::lock_guard lock(mutex_);
    return records_.size();
}

}  // namespace ratelimit
