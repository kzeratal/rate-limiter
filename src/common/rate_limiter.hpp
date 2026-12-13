#pragma once

#include <cstddef>
#include <string>

namespace ratelimit {

// Common interface for both algorithms, so tests and benchmarks can treat
// them the same way.
class RateLimiter {
public:
    virtual ~RateLimiter() = default;

    // Returns true if the request is admitted. Thread-safe.
    virtual bool allow(const std::string& client_id) = 0;

    // Number of clients currently holding state. Exposed so tests can check
    // that idle clients are evicted and memory does not grow without bound.
    virtual std::size_t tracked_clients() const = 0;
};

}  // namespace ratelimit
