#pragma once

#include <cstddef>
#include <functional>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace ratelimit::detail {

// Splits clients across independent shards, each with its own mutex, so
// threads working on different clients rarely contend on the same lock.
template <typename Shard>
class Sharded {
public:
    template <typename... Args>
    explicit Sharded(std::size_t shard_count, const Args&... args) {
        if (shard_count == 0)
            throw std::invalid_argument("Number of shards must be positive.");
        shards_.reserve(shard_count);
        for (std::size_t i = 0; i < shard_count; ++i)
            shards_.push_back(std::make_unique<Shard>(args...));
    }

    bool allow(const std::string& client_id) {
        const std::size_t hash = std::hash<std::string>{}(client_id);
        return shards_[hash % shards_.size()]->allow(client_id);
    }

    std::size_t tracked_clients() const {
        std::size_t total = 0;
        for (const auto& shard : shards_)
            total += shard->tracked_clients();
        return total;
    }

private:
    std::vector<std::unique_ptr<Shard>> shards_;
};

}  // namespace ratelimit::detail
