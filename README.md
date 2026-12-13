# rate-limiter

Two per-client rate limiters in C++17, a **sliding window** and a **token
bucket**, behind one interface, with tests, sanitizer builds and a benchmark.

Each algorithm is built up one requirement at a time, so the git history
reads as a design log: every commit adds one capability, with the reason
and, where it matters, the measured effect in its message. It started as
mock-interview practice.

This is a study project, not a production library. See
[Limitations](#limitations).

## The problem

> Implement `bool allow(client_id)` that admits at most `limit` requests per
> client per `window`. It is called from many threads, and clients come and
> go, so memory must not grow without bound.

Requirements I worked from:

1. Per-client limits; one client's traffic never affects another's.
2. Thread-safe, and threads serving different clients should not serialize
   on one lock.
3. State for idle clients is eventually freed.
4. Invalid configuration (zero shards, zero limit, non-positive window) is
   rejected at construction.

## Usage

```cpp
#include "sliding_window/sliding_window.hpp"
#include "token_bucket/token_bucket.hpp"

using namespace std::chrono_literals;

ratelimit::SlidingWindow swl(/*shards=*/16, /*limit=*/100, /*window=*/1000ms);
ratelimit::TokenBucket      tb (/*shards=*/16, /*limit=*/100, /*window=*/1000ms);

if (swl.allow("client-42")) { /* serve */ }
```

Both implement `ratelimit::RateLimiter`:

```cpp
virtual bool allow(const std::string& client_id);   // thread-safe
virtual std::size_t tracked_clients() const;         // for tests and monitoring
```

An optional last constructor argument takes a `ratelimit::Clock`. Tests pass a
`ManualClock` so time only moves when the test says so.

## Build and test

Requires `make`, a C++17 compiler and GoogleTest (`apt install libgtest-dev`).
Linux is the tested platform. The benchmark uses `malloc_usable_size` and
`fork`, so it is Linux/glibc only.

```sh
make test                              # build and run the tests
make test SANITIZE=address,undefined   # AddressSanitizer + UBSan
make test SANITIZE=thread              # ThreadSanitizer
make test CXX=clang++

make bench
./build/bench throughput 1 2 4
./build/bench memory
```

## Design

```
RateLimiter (interface)
├── SlidingWindow ─┐
└── TokenBucket ──────┴── Sharded<Shard>: hash(client_id) % N → Shard
                                          each Shard: one mutex,
                                          unordered_map<client, state>,
                                          eviction list ordered by last activity
```

### Sharding

`std::hash(client_id) % shards` picks a shard, and each shard has its own
`std::mutex` and map. A client always lands on the same shard, so a single
client's decisions are serialized and exact, while different clients mostly
take different locks. One lock per shard instead of one per client keeps the
memory cost fixed and avoids a global map of locks.

### Sliding window

This is the exact variant of the sliding window, which keeps a timestamp per
request (sometimes called a sliding window log), as opposed to the
approximate counter variant described under alternatives. Each client keeps
the timestamps of its admitted requests in the last `window`. On a call, timestamps older than `now - window` are dropped; if
`limit` remain, the request is rejected, otherwise `now` is appended.
Rejected requests are not logged, so a client hammering at the limit does not
push its own window forward.

The timestamps live in `TimestampRing`, a ring buffer that starts empty,
doubles as needed, and is capped at `limit` entries.

### Token bucket

Each client has `tokens` (a `double`) and `last_refill`. On a call, the bucket
gains `elapsed / (window / limit)` tokens, capped at `limit`; one token is
spent if available. State is two numbers per client no matter how large
`limit` is.

### Eviction

Each shard keeps a `std::list` of its clients ordered by last
activity: last *admitted* request for the sliding window, last call for the token
bucket. Each client's state holds its list iterator, so moving it to the back
is an O(1) `splice`. At the start of every call the shard pops clients from
the front while they are expired:

- Sliding window: the newest logged request is older than `window`, so the log
  would be empty anyway.
- Token bucket: idle for at least `window`, so the bucket would be full
  anyway.

In both cases dropping the state cannot change any future decision, which the
tests check. The list stores a pointer to the key inside the map node
(`unordered_map` nodes do not move on rehash), so each key is stored once.

Eviction is lazy and per shard: an idle shard that receives no calls keeps its
stale clients until the next call.

## Trade-offs between the two

| | Sliding window | Token bucket |
|---|---|---|
| Guarantee | Exactly ≤ `limit` in **any** rolling `window` | ≤ `limit` burst, then `limit / window` sustained |
| Memory per client | O(requests in window), up to `limit` timestamps | O(1) |
| Measured, light client | 165 B | 109 B |
| Measured, `limit` = 100, all used | ~930 B | 109 B |
| Cost per call | Amortized O(1), pops expired timestamps | O(1), a few floating-point ops |
| Boundary behaviour | Strict, no burst beyond `limit` | After idle, allows a full burst immediately |

Use the sliding window when the limit is small and must be exact, for example login
attempts. Use the bucket when limits are large or memory per client matters,
for example API quotas, and short bursts are acceptable.

Alternatives I did not implement:

- **Fixed window counter**: one counter per client, but up to `2 × limit`
  requests can pass around a window boundary.
- **Sliding window counter**: approximates this with two fixed-window
  counters and a weighted average. O(1) memory, small error.
- **GCRA**: the token bucket expressed as one timestamp ("theoretical arrival
  time"). Same behaviour, one `int64` of state, and it can be updated with a
  single compare-and-swap.

## Testing

All tests use `ManualClock`, so none sleep and results are deterministic.

- **Both algorithms**: configuration validation, limit at one instant,
  per-client isolation, recovery after a window, idle eviction.
- **Concurrency**: 8 threads hammering one client must admit exactly `limit`;
  for the sliding window, also 4 threads across 257 clients and 16 shards while
  another thread advances the clock. All run clean under ThreadSanitizer.
- **Property tests**:
  - Sliding window: 20,000 random arrivals are checked call-by-call against a
    simple reference model; no rolling window ever exceeds `limit`.
  - Token bucket: for every pair of admitted requests, the count between them
    is at most `limit + span × rate`.
- **TimestampRing**: checked against `std::deque` under random push/pop.

CI runs gcc, clang, gcc with ASan+UBSan, and gcc with TSan.

## Benchmarks

Numbers below are from a 4-vCPU cloud container (gcc 13, `-O2`), average of
two runs. Treat them as relative, not absolute: the machine is shared and
run-to-run variation is about ±15 %.

**Throughput**, million `allow()` calls per second, total over all threads.
10,000 clients chosen uniformly at random, `limit` 100, `window` 1 s.

| shards | SW 1 thread | SW 2 threads | SW 4 threads | TB 1 thread | TB 2 threads | TB 4 threads |
|---:|---:|---:|---:|---:|---:|---:|
| 1  | 3.3 | 0.5 | 0.8 | 6.7 | 0.8 | 1.0 |
| 4  | 3.1 | 0.8 | 1.4 | 6.6 | 1.2 | 1.5 |
| 16 | 3.1 | 1.9 | 3.2 | 6.2 | 2.1 | 2.6 |
| 64 | 2.9 | 3.4 | 6.4 | 6.2 | 3.3 | 4.2 |

What this shows:

- With one shard, adding a second thread cuts total throughput by 5× or more:
  the threads spend their time handing one mutex back and forth.
- Shards fix that. At 64 shards, 4 threads beat 1 thread instead of losing to
  it. More shards than threads is needed because the hash spreads clients,
  not threads, and two threads still collide on a shard by chance.
- Single-threaded, the token bucket is about 2× faster: no timestamps to
  pop or push.

**Memory**, heap bytes per tracked client (malloc usable size, includes the
map node, key, eviction-list node, and per-client buffers):

| | `std::queue` | ring buffer |
|---|---:|---:|
| Sliding window, 1 request in window | 765 | 165 |
| Sliding window, `limit` = 100, all used | ~1,250 | ~930 |
| Token bucket | 109 | 109 |

`std::queue<int64_t>` is a `std::deque`, which in libstdc++ allocates a
512-byte block as soon as one element is pushed. That block was most of the
per-client cost until the ring buffer replaced it.

## How it was built

`git log --reverse --oneline`:

1. **Sliding window**, single-threaded, per client.
2. **Thread safety**: one mutex; sanitizer builds and CI.
3. **Sharding**: independent locks per shard.
4. **Benchmark: throughput**, showing the single-lock collapse and the
   shard recovery.
5. **Eviction** of idle clients, with keys stored once and exception-safe
   registration.
6. **Benchmark: memory per client**, which exposed the `std::deque` cost.
7. **Ring buffer** for timestamps: 765 → 165 B per light client.
8. **Token bucket**, reusing the sharding.
9. **Token bucket eviction**, proven invisible to clients by a test.
10. **Benchmark: both algorithms** side by side.

## Limitations

- **Single process only.** State is in memory, so it is lost on restart and
  not shared between instances. A distributed limiter needs shared state,
  for example Redis with a Lua script, and has to decide what happens when
  that store is slow or down.
- **Millisecond resolution.** Time is read in whole milliseconds, so
  spacing between requests finer than 1 ms is not enforced; the token bucket
  credits refill in 1 ms steps (totals stay exact).
- **Monotonic clock assumed.** `SteadyClock` is monotonic; a custom `Clock`
  that goes backwards breaks the eviction order.
- **Lazy eviction.** A shard that receives no calls never frees its idle
  clients. A background sweeper or a size cap would bound this.
- **No cap on clients.** A flood of distinct client ids grows memory until
  the window passes. A real service would cap tracked clients per shard and
  decide whether to fail open or closed when full.
- **`std::mutex` per shard.** Fine at this scale. Going further would mean
  GCRA with atomic compare-and-swap, or per-thread shards.
- **`std::hash<std::string>`** is not keyed, so a client who controls ids
  could aim them all at one shard. A seeded hash would prevent that.
