# Order Matching Pipeline

A low-latency limit-order matching pipeline in C++20 for Linux. A single-threaded
`epoll` network thread receives 40-byte new-order messages over TCP and hands
parsed orders to a single matching thread through a bounded queue. The matching
thread runs a price-time-priority matching engine over either a simple reference
order book or a cache-conscious fast book, with heap or slab-allocated nodes. Every
stage is instrumented so latency, throughput, and tail behaviour can be decomposed
and compared across mechanisms.

The project is an operating-systems experiment: keep the matching logic fixed,
change one mechanism at a time (queue synchronisation, memory allocation, CPU
placement, traffic profile), and measure the latency distribution.

## Architecture

```
 client (load_client, pinned)
        │ 40-byte messages over TCP
        ▼
 network thread: epoll
        │ push(Order)  [enqueue timestamp]
        ▼
 queue: mutex ring buffer  or  lock-free SPSC ring buffer
        │ pop()
        ▼
 engine thread: MatchingEngine<Book, Sink>
        ├─ OrderBookFast: direct-indexed price levels + best-price bitmap
        │                 + intrusive list + open-addressing id table
        │                 + slab or aligned-heap nodes
        └─ OrderBook (V1): std::map + std::list + unordered_map locator
        │
        └─ sinks: counters (always), optional event manager / trade log (--log)
```

Each order carries a `CLOCK_MONOTONIC` timestamp taken by the client immediately
before the batch is sent. The network thread stamps `enqueue_time` after parsing,
and the engine records completion after matching or resting the order. Reported
latency is client-send → engine-complete, split into:

- **arrival**: client send → network parse
- **service**: network parse → engine completion

Client and server must run on the same host for the steady-clock timestamps to be
comparable.

## Repository layout

| Path | Contents |
|---|---|
| `include/` | order/wire types, order books, matching engine, sinks, ring buffers, slab allocator, network seam, affinity, benchmark recorder |
| `src/` | `main.cpp`, epoll network backend, V1 order book, mutex ring buffer, event manager |
| `tests/` | unit, integration, and differential tests (`wire`, `order_book`, `order_book_fast`, `matching_engine`, `ring_buffer`, `spsc_ring_buffer`, `slab_allocator`) |
| `tools/` | `load_client` (fixed-rate/unthrottled TCP load generator) and `workload_client` (profile-driven workloads) |
| `bench/` | no-network micro-benchmarks: order book, allocator, pipeline, false sharing |
| `scripts/` | environment capture, experiment runners, verification, and analysis scripts |
| `docs/` | design, benchmark method, and generated benchmark report |
| `.github/workflows/ci.yml` | GitHub Actions CI: Release, ASan/UBSan, TSan, and epoll end-to-end checks |

## Build and test

Linux with CMake >= 3.16 and a C++20 compiler. No third-party libraries; only
pthreads.

```bash
cmake -S . -B build-rel -DCMAKE_BUILD_TYPE=Release
cmake --build build-rel -j"$(nproc)"
ctest --test-dir build-rel --output-on-failure
```

Sanitizer builds are separate because ASan/UBSan and TSan cannot coexist:

```bash
cmake -S . -B build-asan -DENABLE_SANITIZERS=ON
cmake --build build-asan -j"$(nproc)"
ctest --test-dir build-asan --output-on-failure

cmake -S . -B build-tsan -DENABLE_TSAN=ON
cmake --build build-tsan -j"$(nproc)" --target ring_buffer_test spsc_ring_buffer_test
ctest --test-dir build-tsan -R 'ring_buffer_test|spsc_ring_buffer_test' --output-on-failure
```

`scripts/verify.sh` automates Release, ASan/UBSan, TSan ring-buffer tests, and an
end-to-end epoll checksum check. GitHub Actions runs the same checks on push and
pull request from `.github/workflows/ci.yml`.

## Run one measurement

```bash
# server
./build-rel/matching_engine --port 9000 --queue spsc --book fast-slab \
  --net epoll --sched pin --cpu-engine 2 --warmup 10000 \
  --stats results/raw/demo/runs.csv --config demo --run 1 \
  --exit-on-disconnect

# client, pinned away from the engine core
taskset -c 6 ./build-rel/load_client 127.0.0.1 9000 1010000 42 200000
```

With `--exit-on-disconnect`, the server stops after the client disconnects and
writes one row per run to the stats CSV.

## Configuration flags

| Flag | Values | Effect |
|---|---|---|
| `--port` | port number | listen port (default `9000`) |
| `--queue` | `mutex`, `spsc` | producer/consumer queue (default `spsc`) |
| `--book` | `v1`, `fast-slab`, `fast-heap` | reference book, fast book with slab nodes, fast book with aligned heap nodes (default `fast-slab`) |
| `--net` | `epoll` | network backend (default `epoll`) |
| `--sched` | `default`, `pin` | scheduler mode: unpinned or engine thread pinned |
| `--cpu-engine` | core id | engine core for `pin` |
| `--cpu-net` | core id | pin network thread when `>= 0` and scheduler mode is not `default` |
| `--warmup` | count | discard the first N latency samples (default `0`) |
| `--samples` | path | write raw little-endian `u64` latency samples |
| `--stats` | path | append one CSV row per run |
| `--config` | name | label written to the stats CSV |
| `--run` | number | repetition number for the CSV |
| `--kind` | `latency`, `throughput`, `saturation` | experiment label |
| `--offered-rate` | orders/s | client offered rate recorded in the CSV |
| `--count-migrations` | flag | sample `sched_getcpu()` to count migrations (adds overhead) |
| `--exit-on-disconnect` | flag | stop after the last client disconnects |
| `--log` | path | write engine events/trades through the event manager sink |

## Benchmarks

The benchmark suite compares:

- **Queue:** blocking mutex ring buffer vs lock-free SPSC ring buffer.
- **Scheduling:** unpinned vs pinned engine thread (`--sched pin`).
- **Allocator/book:** V1 map/list book vs fast book with aligned heap nodes vs
  fast book with slab nodes.
- **Saturation:** offered rates from 50k to 6.4M orders/s plus unthrottled, tracking
  queue blocking waits.
- **Component floors and probes:** no-network micro-benchmarks, ingress attribution,
  client pinning, and network-thread pinning.
- **Workload profiles:** uniform, clustered-book, market-like, burst, and
  invalid-mix traffic (profile definitions and what each tests are in
  [`docs/benchmark.md`](docs/benchmark.md)).

Run the complete benchmark chain (core session + five profile workloads, three
repetitions each; about 16 minutes) from a TTY with a clean working tree and the
machine left idle; the original power profile is restored on exit:

```bash
./scripts/run_full_benchmark.sh
```

For the core session only (environment capture, Release rebuild, matrix,
experiments, saturation, components, probes, analysis, thermal telemetry; about 13
minutes):

```bash
./scripts/run_session.sh
```

Individual phases:

```bash
scripts/env.sh                 # results/env.txt
scripts/run_matrix.sh          # 2 queues × 2 scheduling modes, 10 latency + 5 throughput runs each
scripts/run_experiments.sh     # allocator A/B
scripts/run_saturation.sh      # 2 queues × 9 offered rates + unthrottled
scripts/run_components.sh      # no-network floors, allocator isolation, false sharing
scripts/run_probe.sh           # ingress attribution + client/network pinning probes
scripts/analyze.py             # results/summary.{csv,md}, analysis.json, plots
scripts/analyze_components.py  # results/components-summary.md
```

Profile-driven workloads write below `results/workloads/` and never mix rows into
`results/raw/`. Run the standard five-profile, three-repetition suite:

```bash
./scripts/run_workloads.sh
```

Or run one profile and combine results manually:

```bash
./scripts/run_workload.sh --profile market-like --runs 3 --orders 1010000 --rate 200000
python3 scripts/analyze_workload.py --input results/workloads --recursive
```

Outputs under `results/` are ignored by git. The written analysis lives in
[`docs/benchmark.md`](docs/benchmark.md) and
[`docs/benchmark_report.md`](docs/benchmark_report.md).

## Limitations

- Linux only; uses POSIX threads, `epoll`, `sched_getaffinity`, and Linux procfs
  counters for some instrumentation.
- The wire protocol carries new orders only (no cancel, modify, IOC/FOK, or other
  order types). The book supports cancel/reduce internally and tests exercise them,
  but TCP input is new-order-only.
- The fast book is bounded: prices must lie in
  `[min_price, min_price + NumLevels)` and at most `MaxOrders` resting orders are
  held. Orders outside those bounds are rejected.
- Benchmark results depend on the host, governor/power profile, load, SMT and
  frequency behaviour. Ratios and tail shape are more portable than absolute
  nanoseconds; see [`docs/benchmark.md`](docs/benchmark.md) for conditions and
  caveats.
- This is a portfolio-scale systems project, not a production trading system.

## Documentation

- [`docs/design.md`](docs/design.md) — architecture, data structures, concurrency,
  networking, instrumentation, trade-offs.
- [`docs/benchmark.md`](docs/benchmark.md) — measurement method, experiments,
  interpretation, limitations.
- [`docs/benchmark_report.md`](docs/benchmark_report.md) — tables from the latest
  benchmark session.
