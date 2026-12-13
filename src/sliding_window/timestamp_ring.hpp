#pragma once

#include <algorithm>
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace ratelimit::detail {

// FIFO of timestamps for one client. Replaces std::queue (a std::deque),
// whose first push allocates a 512-byte block in libstdc++ regardless of how
// few elements are stored. Grows by doubling up to `max_size`, so a client
// with few requests stays small and a busy one never holds more than `limit`.
class TimestampRing {
public:
    bool empty() const { return size_ == 0; }
    std::size_t size() const { return size_; }

    std::int64_t front() const {
        assert(size_ > 0);
        return buf_[head_];
    }
    std::int64_t back() const {
        assert(size_ > 0);
        return buf_[(head_ + size_ - 1) % buf_.size()];
    }

    void pop_front() {
        assert(size_ > 0);
        head_ = (head_ + 1) % buf_.size();
        --size_;
    }

    // Precondition: size() < max_size.
    void push_back(std::int64_t value, std::size_t max_size) {
        assert(size_ < max_size);
        if (size_ == buf_.size()) grow(max_size);
        buf_[(head_ + size_) % buf_.size()] = value;
        ++size_;
    }

private:
    void grow(std::size_t max_size) {
        const std::size_t capacity = std::min(max_size, std::max<std::size_t>(2, buf_.size() * 2));
        std::vector<std::int64_t> next(capacity);
        for (std::size_t i = 0; i < size_; ++i) next[i] = buf_[(head_ + i) % buf_.size()];
        buf_.swap(next);
        head_ = 0;
    }

    std::vector<std::int64_t> buf_;
    std::size_t head_ = 0;
    std::size_t size_ = 0;
};

}  // namespace ratelimit::detail
