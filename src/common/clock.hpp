#pragma once

#include <atomic>
#include <chrono>
#include <cstdint>

namespace ratelimit {

using Millis = std::chrono::milliseconds;

// Time source used by the limiters. Injecting it lets tests control time
// exactly instead of sleeping. Implementations must be monotonic.
class Clock {
public:
    virtual ~Clock() = default;
    virtual Millis now() const = 0;
};

class SteadyClock final : public Clock {
public:
    Millis now() const override {
        return std::chrono::duration_cast<Millis>(
            std::chrono::steady_clock::now().time_since_epoch());
    }

    static const SteadyClock& instance() {
        static const SteadyClock clock;
        return clock;
    }
};

// A clock that only moves when told to. Safe to read from many threads.
class ManualClock final : public Clock {
public:
    explicit ManualClock(Millis start = Millis{0}) : now_ms_(start.count()) {}

    Millis now() const override { return Millis{now_ms_.load(std::memory_order_relaxed)}; }
    void advance(Millis by) { now_ms_.fetch_add(by.count(), std::memory_order_relaxed); }

private:
    std::atomic<std::int64_t> now_ms_;
};

}  // namespace ratelimit
