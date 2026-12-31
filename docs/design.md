# Design

## 1. Problem and scope

An exchange receives limit orders and matches them under price-time priority: the
best price trades first, and at the same price the oldest resting order trades
first. The system has three jobs:

1. receive new orders over TCP and parse them into `Order` objects;
2. match each order against a resting order book and emit events/trades;
3. measure where time is spent, especially in the tail (p99/p99.9), not just the
   median.

The implementation is a two-thread pipeline: one network thread and one matching
thread joined by a bounded queue. The queue and the book/allocator are selectable
so each mechanism can be isolated and measured while keeping matching semantics
fixed.

Supported scope: Linux, C++20, CMake, pthreads only, epoll network backend, 40-byte
new-order wire protocol, two book implementations, two node allocators, two queue
implementations, optional thread pinning, and benchmark instrumentation/scripts.

### 1.1 Component map

| Component | Files | Responsibility / key design decision | Main limit | Tests / benchmark |
|---|---|---|---|---|
| Wire framing/parser | `include/wire.hpp`, `include/network_layer.hpp` | Packed 40-byte little-endian new-order messages; parse complete frames and retain a partial tail across reads | New orders only; no cancel/modify/IOC/FOK messages | `wire_test`, e2e checksum |
| Matching engine + sinks | `include/matching_engine.hpp`, `include/event_sinks.hpp`, `src/event_manager.hpp` | One order processed to completion under price-time priority; templated book/sink avoids hot-path virtual calls | Single matching thread; logging via `TeeSink` only when `--log` is requested | `matching_engine_test`, pipeline and e2e checks |
| V1 book | `include/order_book.hpp`, `src/order_book.cpp` | `std::map` price levels + `std::list` FIFO orders + unordered-map id locator; simple unbounded baseline | Per-order allocation and tree/hash overhead; multi-millisecond service tail | `order_book_test`, `bench_order_book`, allocator A/B |
| Fast book | `include/order_book_fast.hpp` | Direct-indexed price levels, intrusive FIFO lists, open-addressed id table with backward-shift deletion, two-level bitmap, 64-byte nodes | Bounded prices `[min_price, min_price+65536)` and `MaxOrders`; pool exhaustion rejects remainder | `order_book_fast_test` (differential vs V1), `bench_order_book`, `bench_pipeline` |
| Allocators | `include/slab_allocator.hpp`, `include/order_book_fast.hpp` | Slab preallocates nodes and stores a free list inside free slots; heap variant gives an aligned allocation baseline | Slab is bounded and single-threaded; heap pays allocator calls | `slab_allocator_test`, `bench_allocator`, allocator A/B |
| Mutex ring | `include/ring_buffer.hpp`, `src/ring_buffer.cpp` | Bounded ring with mutex + condition variables; blocking baseline | Sleep/wake-up and contention cost; throughput ceiling near 3.4 M/s | `ring_buffer_test`, latency/throughput matrix, saturation |
| SPSC ring | `include/spsc_ring_buffer.hpp` | Monotonic counters, release/acquire ordering, cached peer indices, 64-byte-separated indices, spin-then-yield blocking | Exactly one producer and one consumer; bounded capacity | `spsc_ring_buffer_test` (ASan/TSan), latency/throughput matrix, saturation, `bench_false_sharing` |
| Epoll network layer | `include/network_layer.hpp`, `src/network_epoll.cpp` | Non-blocking listener/connections, per-connection frame buffer, epoll event loop, non-blocking accept/recv | Linux-only; epoll-only; one network thread | e2e smoke, probes, integrated matrix |
| Scheduling/affinity | `include/affinity.hpp`, `src/main.cpp` | `default` unpinned or `pin` engine to `--cpu-engine`; network pinning only when `--cpu-net >= 0` | No `isolcpus`/privileged controls; host preemption still possible | latency matrix, scheduling view, probes |
| Instrumentation | `include/benchmark.hpp`, `src/main.cpp` | `CLOCK_MONOTONIC` total/arrival/service split; warmup filter; in-process `getrusage`/schedstat/queue/epoll counters | Counters add small overhead; desktop host noise requires clean-run disclosure | `scripts/analyze.py`, report tables, probes |
| Load/workload clients | `tools/load_client.cpp`, `tools/workload_client.cpp` | Open-loop paced fixed-rate load and unthrottled load; deterministic seeded order profiles and manifests | Same-host clocks; wire protocol is new-order-only; workload profiles vary order mix, not transport pacing | component floors, workload suite |

## 2. Threading model and ownership

```
client process                server process
load_client ──TCP──▶ network thread ──push──▶ queue ──pop──▶ engine thread
                     (epoll)                                  (MatchingEngine)
```

- **Network thread:** owns listening/client sockets and the epoll instance. It
  accepts connections, reads bytes, frames/parses complete 40-byte messages, stamps
  `enqueue_time` on each valid order, and calls `queue.push(order)`. Single
  producer.
- **Queue:** the only hand-off. Mutex ring or SPSC ring, both bounded (capacity
  16384 in the server). Both block when full/empty and count blocking waits.
- **Engine thread:** single consumer. Owns the order book and matching engine; no
  locks, no I/O, no logging in the hot path. Pops an order, calls
  `engine.process(order)`, records latency, repeats.

Why two threads? A single thread doing both cannot receive while matching; a
single matching thread must not block on socket waits. The price of the split is
the queue hand-off and cross-thread wake-up cost, which is a central object of
study. The book is never shared: only the engine thread touches it, so matching
data structures need no synchronisation.

Shutdown: `SIGINT` sets an atomic stop flag. The network thread exits its loop and
(if the engine is alive) pushes a sentinel order to wake the consumer. With
`--exit-on-disconnect`, the server stops after the last client disconnects. Threads
are joined before stats are written.

## 3. Wire protocol and parsing

`include/wire.hpp` defines a packed 40-byte little-endian message (x86-64 host
layout):

| Field | Type | Notes |
|---|---|---|
| `id` | `uint64_t` | must be non-zero |
| `side` | `uint8_t` | 0 = Buy, 1 = Sell |
| `pad` | `uint8_t[7]` | padding to 8-byte alignment |
| `price` | `int64_t` | limit price |
| `quantity` | `uint64_t` | must be > 0 |
| `client_ts_ns` | `uint64_t` | `CLOCK_MONOTONIC` nanoseconds at client send |

`static_assert(sizeof(Msg) == 40)` guards layout. `valid()` rejects zero id, side
outside {0,1}, and zero quantity. `parse()` consumes as many complete 40-byte
messages as are available in a connection buffer, invokes a callback for each
valid message, increments `invalid` for malformed ones, and shifts any trailing
partial frame to the front with `memmove` so the next `recv` completes it. This
handles arbitrary TCP fragmentation and coalescing without per-message allocation.

Because timestamps are same-host `steady_clock` values, client and server must run
on the same machine.

## 4. Matching semantics

`MatchingEngine<Book, Sink>` in `include/matching_engine.hpp` processes one order
to completion. It is templated on the book and sink to remove virtual dispatch
from the hot path; both books implement the same interface.

Order of operations for `process(incoming)`:

1. Read one `steady_clock::now()`; all events/trades for this order share it.
   Reading the clock per event would cost more than some of the matching work.
2. Reject before mutating the book if quantity is zero, price is not accepted by
   the book (`validPrice`), or the id already rests. Emit `OrderRejected`.
3. Emit `OrderAccepted`.
4. Match while the incoming order has quantity and crosses the opposite best price:
   - Buy matches while `hasAsk()` and `bestAsk() <= limit`.
   - Sell matches while `hasBid()` and `bestBid() >= limit`.
   - Trade quantity is `min(incoming qty, resting qty)` at the **resting order's
     price**. Emit `Trade` via `sink.onTrade` and `TradeExecuted` via `onEvent`;
     reduce the resting order and emit `OrderFullyFilled` or
     `OrderPartiallyFilled` for the resting order.
5. If fully filled, emit `OrderFullyFilled` for the incoming order.
6. If partially filled, emit `OrderPartiallyFilled` for the incoming order.
7. Otherwise rest the remainder with `book.add()`; if `add` fails (e.g., pool
   exhausted or invalid price), emit `OrderRejected` and increment
   `rejectedRemainders()`.

Trade ids start at 1 (`next_trade_id_`). Event types: `OrderAccepted`,
`OrderRejected`, `TradeExecuted`, `OrderPartiallyFilled`, `OrderFullyFilled`.
Sinks provide `onEvent(const EngineEvent&)` and `onTrade(const Trade&)`.

Sinks (`include/event_sinks.hpp`, `src/event_manager.hpp`):

- `NullSink` — no-op.
- `CountingSink` — counts accepted/rejected/trade events/fills/trades, plus
  `traded_quantity` and `traded_notional` (`sum(price*quantity)`) as deterministic
  end-to-end checksums.
- `TradeLogSink` — records events/trades and writes a log file.
- `EventManager` — callback registry; `EventManagerSink` forwards events to it;
  `TeeSink<A,B>` fans out to two sinks. The server uses `TeeSink<CountingSink,
  EventManagerSink>` only when `--log` is requested; measured runs use
  `CountingSink` alone so logging indirection is absent from timings.

Both books expose cancel/reduce operations for correctness tests and book
maintenance during matching, although the wire protocol only accepts new orders.

## 5. Order books

### 5.1 V1 reference book (`include/order_book.hpp`, `src/order_book.cpp`)

Simple and obviously correct:

- Bids: `std::map<Price, Level, std::greater<Price>>`; asks:
  `std::map<Price, Level>`. Best price is `begin()`.
- `Level = std::list<Order>`; new orders `push_back` (time priority FIFO), front is
  the oldest. `std::list` nodes have stable addresses.
- `std::unordered_map<OrderId, Locator>` maps id to side, price, and list iterator
  for O(1) average id lookup, `reduce`, and `cancel`.
- `add` rejects qty 0/duplicate id; `reduce` subtracts qty or erases order when
  fully filled, keeping queue position for partial; `cancel` erases; empty levels
  are erased.
- Accepts any price (`validPrice` always true) and allocates per node/entry.

Correctness oracle: the fast book must produce identical event/trade/checksum
behaviour on differential tests.

### 5.2 Fast book (`include/order_book_fast.hpp`)

`OrderBookFast<MaxOrders = 1<<20, NumLevels = 1<<16, UseHeap = false>` keeps the
same public interface with bounded, preallocated data structures:

- **Price levels:** direct-indexed array `levels_[price - min_price]` per side.
  `validPrice` enforces `[min_price, min_price + NumLevels)`; orders outside range
  are rejected. `min_price` is a constructor argument (default 0).
- **Resting orders:** intrusive doubly linked FIFO list per level
  (`Level{head, tail}`). Time priority = append at tail, match from head. Each
  `Node{Order order; Node* prev; Node* next;}` is `alignas(64)` — one resting order
  occupies one cache line, so node writes do not share lines with neighbouring
  nodes.
- **Node allocation:** template choice between `SlabAllocator<Node, MaxOrders>`
  (`--book fast-slab`) and `HeapAllocator<Node>` (`--book fast-heap`). Pool
  exhaustion makes `add` return false and the engine rejects the remainder.
- **Id index:** fixed open-addressing hash table (power-of-two `kHashSize`,
  multiplicative hash + mask, linear probing). `findSlot`, `insert`, and
  `erase`; deletion uses **backward-shift** so probe clusters remain valid without
  tombstones. Duplicate ids are rejected; deletion handles the wrap-around and
  cluster cases carefully.
- **Best price:** cached `best_bid_`/`best_ask_` indices plus a two-level 64-bit
  bitmap over the levels. `set/clear`, `nextSet`/`prevSet` use bit scans
  (`ctz`/`clz`) to find the next non-empty level without scanning the array.
- **Inspect state:** `hasBid/hasAsk`, `bestBid/bestAsk` add `min_price_`,
  `frontAtBestBid/Ask`, `contains`, `orderCount` (= slab allocated count),
  level counts.

Trade-offs: memory is reserved up front (64 B × `MaxOrders` for nodes, level
arrays, hash table); prices/ids are bounded; in exchange, no per-order malloc in
the slab case, no tree walk, no hash rehashing, and predictable best-price lookup.

## 6. Allocators

`HeapAllocator<T>` wraps aligned `::operator new(sizeof(T),
std::align_val_t(alignof(T)), std::nothrow)` / matching `::operator delete`, tracks
live count, returns nullptr on failure. Used as the A/B baseline for the same fast
book.

`SlabAllocator<T, Capacity>` (`include/slab_allocator.hpp`):

- Preallocates `alignas(alignof(T)) std::byte pool_[sizeof(T) * Capacity]`; requires
  `sizeof(T) >= sizeof(void*)`.
- Free list is stored **inside free slots**: first bytes hold the next pointer,
  written with `memcpy` to avoid strict-aliasing violations. Constructor chains
  all slots; `allocate` pops head (O(1)); `deallocate` pushes (O(1)); returns
  nullptr on exhaustion; no system calls/locks.
- Non-copyable/non-movable (owns storage; outstanding pointers would dangle).
- Helpers: `owns(ptr)`, `is_full()`, `available()`, `allocated()`, `capacity()`.
- Single-threaded (engine thread only).

## 7. Queues

Both queues expose `push(const Order&)` (blocks while full), `pop()` (blocks while
empty), `empty()/full()` as applicable, and `fullWaits()/emptyWaits()` counters.

### 7.1 Mutex ring buffer (`include/ring_buffer.hpp`, `src/ring_buffer.cpp`)

- `CAPACITY = 16384`, `std::array<Order, CAPACITY>`; head, tail, count; `std::mutex`
  + `std::condition_variable not_empty/not_full`.
- `push` waits on `not_full` while count == capacity, inserts, notifies
  `not_empty`. `pop` waits on `not_empty` while empty, removes, notifies
  `not_full`.
- `std::atomic<uint64_t>` relaxed counters increment whenever a push/pop finds the
  queue full/empty and has to wait.
- Kept as the blocking baseline: its purpose is to show the cost of sleep/wakeup
  and condition-variable contention, not to be the fastest queue.

### 7.2 SPSC ring buffer (`include/spsc_ring_buffer.hpp`)

`SpscRingBuffer<Capacity = 1024>`, exactly one producer and one consumer:

- Monotonic counters `head_` (consumer-only writer) and `tail_` (producer-only
  writer). No shared count; empty when `head == tail`, full when `tail - head >=
  Capacity`. Capacity power of two; slot index = `counter & (Capacity-1)`.
- `head_` and `tail_` are `alignas(64)` separated to avoid false sharing. Each
  side caches the peer index locally (`cached_head_`, `cached_tail_`) and reloads
  it only when the queue looks full/empty, reducing cross-core cache traffic.
- Memory ordering:
  - producer writes slot, then `tail_.store(release)`;
  - consumer `tail_.load(acquire)` before reading slot;
  - consumer reads slot, then `head_.store(release)`;
  - producer `head_.load(acquire)` before slot reuse.
- Non-blocking `try_push`/`try_pop`; blocking `push`/`pop` loop with `ME_CPU_RELAX`
  (`_mm_pause` on x86, `yield` on arm64, `std::this_thread::yield` fallback), bounded
  spins then `std::this_thread::yield()`. Static atomics count `g_yields`,
  `g_full_waits`, `g_empty_waits` (relaxed reads after join).
- Non-copyable; server instantiates `SpscRingBuffer<16384>` to match the mutex
  ring capacity.

## 8. Network layer (epoll)

`include/network_layer.hpp` defines the seam: `NetStats`, `INetworkServer`
(`start()`, `run(stop)`, `stats()`), `PushFn` callback, and
`makeEpollServer(port, push, ctx, exit_on_disconnect)`. The epoll backend lives in
`src/network_epoll.cpp`.

- Creates a non-blocking listening socket (IPv4 TCP, `SO_REUSEADDR`, listen
  backlog), registers it with epoll (`EPOLLIN`).
- Per-connection state (`Conn`) holds fd, receive buffer, used-byte count, and
  peer handling; new connections are accepted non-blocking with `TCP_NODELAY` and
  registered `EPOLLIN`. Closed/errored connections are removed and closed.
- `epoll_wait` loop counts `epoll_waits`; each `recv` counts `recv_calls` and
  `bytes`; parse consumes complete 40-byte frames via `wire::parse`; each parsed
  message increments counters and pushes an `Order` to the queue. If `used` reaches
  buffer capacity with an incomplete frame, the connection is reset/closed rather
  than growing unboundedly.
- `noteIngest(stats, client_ts_ns, now_ns)` optionally compares each parsed order's
  client timestamp with the network thread's `steady_clock` parse time. When
  `ME_INGEST_STATS` is set, it tracks `ingest_slow` (orders older than 1 ms when
  parsed) and `ingest_max_ns`. This separates "arrived late / network thread
  descheduled" from queue+matching latency.
- `--exit-on-disconnect` stops after the last connected client disconnects, so a
  single load client can drive one server process and the process exits after the
  run.

`NetStats` counters: `accepts`, `recv_calls`, `epoll_waits`, `bytes`, `invalid`,
`ingest_slow`, `ingest_max_ns`.

## 9. Scheduling and CPU placement

`include/affinity.hpp`:

- `pinThisThread(cpu)` sets the current thread's CPU affinity with
  `pthread_setaffinity_np` (no-op for `cpu < 0`).

Server modes: `default` (unpinned), `pin` (engine thread pinned to `--cpu-engine`;
network thread pinned only if `--cpu-net >= 0`). Benchmark runs generally pin the
client away from the engine core; the network thread is left floating unless
`ME_PIN_NET=1`.

Caveat: without `isolcpus` or SMT isolation, a pinned thread can still share a
physical core or be preempted by the host. Run-queue wait statistics capture part
of that scheduling delay.

## 10. Measurement and instrumentation

### 10.1 Latency path

- `submit_time`: client stamps `CLOCK_MONOTONIC` ns into the wire message when
  building the send batch.
- `enqueue_time`: network thread stamps after parse, before queue push.
- Completion: engine reads `steady_clock` after `process` returns; latency =
  completion - `submit_time`; arrival = `enqueue_time - submit_time`; service =
  completion - `enqueue_time`.
- `LatencyRecorder` (`include/benchmark.hpp`) is preallocated, ignores the first
  `warmup` records, stores u64 ns samples up to capacity (4M in main), reports
  `seen`/`count`/`dropped`, sorts on demand, computes percentiles (linear
  interpolation), max, summary, and writes raw little-endian u64 samples.

### 10.2 Server counters

`src/main.cpp` writes one CSV row per run with 46 columns when `--stats` is set:
identity/config (`config`, `run`, `kind`, `offered_rate`), order counts (`orders`,
`warmup`, `measured`, `accepted`, `trades`, `rejected`, `invalid`), timing/rate
(`duration_s`, `throughput`), latency percentiles (`p50`, `p90`, `p95`, `p99`,
`p999`, `max`), arrival/service percentiles (`arr_p50/p99/p999`,
`svc_p50/p99/p999`), event/checksum totals (`traded_qty`, `traded_notional`),
process/thread counters (`minflt`, `majflt`, `nvcsw`, `nivcsw`, `user_s`,
`sys_s`, `migrations`, `engine_runq_ns`, `net_nvcsw`, `net_nivcsw`, `net_user_s`,
`net_sys_s`, `net_runq_ns`), queue/mechanism counters (`kernel_ops`,
`spsc_yields`, `queue_full_waits`, `queue_empty_waits`), and ingestion
(`net_ingest_slow`, `net_ingest_max_ns`).

Sources:

- `getrusage(RUSAGE_THREAD)` before/after measured window for CPU time, context
  switches, page faults.
- `/proc/thread-self/schedstat` second field for cumulative runnable-while-waiting
  time (run-queue wait), measured from baseline after startup/warmup.
- `sched_getcpu()` sampling across orders when `--count-migrations` is set (adds
  overhead, used selectively).
- `kernel_ops = epoll_waits + recv_calls + accepts` (epoll-only).
- `SpscRingBuffer<16384>::g_yields` and queue `fullWaits()/emptyWaits()`.
- `NetStats.invalid` from wire parser; ingest counters from `noteIngest`.

A clean run has `net_ingest_slow == 0`: no parsed order was already >1 ms old at
the network thread. Analysis reports both all-run and clean-run tables. `--log`
uses `TeeSink` + `EventManager`/`TradeLogSink`; no-log measured runs use
`CountingSink` directly.

## 11. Program structure and flags

`src/main.cpp`:

- Parses CLI options into `Options` (`--port`, `--queue`, `--book`, `--net`,
  `--sched`, `--cpu-engine`, `--cpu-net`, `--warmup`, `--samples`, `--stats`,
  `--config`, `--run`, `--kind`, `--offered-rate`, `--count-migrations`,
  `--exit-on-disconnect`, `--log`). Validates choices and requires `--cpu-engine`
  for `pin`.
- Installs a `SIGINT` handler setting `g_stop`.
- Dispatches `runWithBook<Queue>` → `runApp<Queue, Book>` for queue × book
  combinations (mutex/spsc × v1/fast-slab/fast-heap).
- Creates queue and epoll server; creates engine thread; if `--log`, wires
  `EventManager` + `CountingSink` through `TeeSink`.
- Engine loop pins if requested, pops orders, processes until sentinel/stop,
  records latency/arrival/service with warmup, records migrations and stats.
- Network thread runs server, pins if requested, measures net stats, pushes
  sentinel on exit.
- Joins threads, computes summary/percentiles, writes CSV/samples/log, prints a
  human-readable summary, exits.

## 12. Verification strategy

- Seven test binaries cover wire framing/validation, V1 book, fast book
  (including differential vs V1), matching engine semantics on both books, mutex
  ring, slab allocator, and SPSC ring.
- Release build + ctest.
- ASan/UBSan build + ctest (memory/UB errors, leaks).
- TSan build + ring-buffer tests (data races; separate build because TSan and ASan
  cannot coexist).
- End-to-end epoll run with deterministic load comparing event/trade/notional
  checksums (in `scripts/verify.sh`); the same Release, sanitizer, TSan, and e2e
  checks run in `.github/workflows/ci.yml` on push and pull request.
- Benchmark suite adds validation of acceptance/rejection/trade/checksum counts
  and clean-run contamination accounting.

## 13. Trade-offs and limits

- Two threads + queue isolates I/O scheduling from matching but adds handoff
  latency and wake-up variance; single-writer ownership keeps matching lock-free.
- Mutex baseline is intentionally slow-ish; SPSC trades generality (exactly one
  producer/consumer) for lower handoff cost and predictable tails.
- V1 book is simple/unbounded/allocating; fast book is bounded/preallocated with
  faster lookups and cache-line nodes, at the cost of fixed price/order capacity.
- Slab allocator removes malloc/free from the hot path but reserves memory up
  front and requires bounded capacity; heap variant is a controlled comparison.
- Same-host timestamps make latency measurement possible without clock sync, but
  client and server must share a machine and absolute values are host-specific.
- Linux-only APIs and procfs counters; `perf`/`strace` may be unavailable, so
  mechanism evidence relies on in-process counters; governor/frequency/SMT/desktop
  noise remain caveats documented with results.
