# Benchmark report

This report is compiled from the benchmark session run on 2026-12-31 with
`scripts/run_full_benchmark.sh` (core session `20261231T020743` plus workload
suite `20261231T022036`) on the host and conditions recorded in
`results/env.txt`. All numbers below come from the generated summaries under
`results/`; method definitions, clean-run rules, and caveats are in
[`benchmark.md`](benchmark.md).

## Environment

- **Host:** Arch Linux, kernel `7.3.11-arch1-2`, 12 logical CPUs.
  CPUs 0–7 are P-cores at up to 4.4 GHz in SMT pairs; CPUs 8–11 are E-cores at
  up to 3.1 GHz.
- **Power / frequency:** platform profile `performance` during the run (restored
  to `balanced` afterwards), `powersave` governor with turbo enabled, EPP
  `performance`, SMT active.
- **Pin map:** engine CPU 2, client CPU 6, network thread floating unless
  `ME_PIN_NET=1`. CPUs 0 and SMT siblings are avoided.
- **Toolchain:** GCC 16.2.1, CMake 4.5.2, Release build. `perf` and `strace`
  were unavailable; `perf_event_paranoid=2`.
- **Conditions:** host load average 0.20 at start; package temperature sampled
  from 45 °C during capture to 61 °C at the end of the core session. This is a
  desktop host, not a dedicated benchmark machine.

The full core session ran all phases with exit code 0 (matrix, allocator
experiments, saturation, components, probes, analysis). The workload suite ran
5 profiles × 3 repetitions.

## Integrated latency matrix

Fixed-rate open-loop runs at 200k orders/s (1,010,000 orders per run, 10k warmup,
10 repetitions per configuration), epoll network backend, fast-slab book.
Values are medians across repetitions.

| config | clean runs | p50 | p90 | p95 | p99 | p99.9 | p99.9 range | max | engine CPU | kernel ops/run | engine run-queue wait | net run-queue wait |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|
| allocator: fast-heap | 10/10 | 23.8 µs | 31.0 µs | 32.8 µs | 36.4 µs | 81.3 µs | 49.1–225.6 µs | 308.6 µs | 101% | 47338 | 0.08 ms | 0.31 ms |
| allocator: fast-slab | 10/10 | 24.0 µs | 29.6 µs | 31.0 µs | 34.2 µs | 87.5 µs | 40.0–130.4 µs | 286.1 µs | 101% | 47349 | 0.07 ms | 0.09 ms |
| allocator: v1 | 10/10 | 23.8 µs | 29.8 µs | 31.3 µs | 35.3 µs | 6.76 ms | 6.35–7.56 ms | 11.39 ms | 101% | 47350 | 0.16 ms | 0.24 ms |
| mutex / default / epoll | 10/10 | 28.9 µs | 51.1 µs | 54.7 µs | 65.2 µs | 138.5 µs | 59.9–200.7 µs | 326.3 µs | 7% | 47350 | 0.08 ms | 0.14 ms |
| mutex / pin / epoll | 10/10 | 27.2 µs | 57.8 µs | 59.7 µs | 65.8 µs | 126.4 µs | 74.5–228.4 µs | 272.7 µs | 8% | 47350 | 86.25 ms | 0.07 ms |
| spsc / default / epoll | 10/10 | 27.4 µs | 33.7 µs | 35.0 µs | 38.5 µs | 106.2 µs | 43.3–134.3 µs | 267.0 µs | 101% | 47350 | 0.27 ms | 0.30 ms |
| spsc / pin / epoll | 9/10 | 25.0 µs | 31.1 µs | 32.6 µs | 35.2 µs | 73.0 µs | 51.4–105.6 µs | 240.7 µs | 101% | 47341 | 0.17 ms | 0.11 ms |

The mutex configurations show low engine CPU because the engine blocks on the
condition variable; the pinned mutex engine's median run-queue wait (86.25 ms) is
dominated by a handful of scheduling delays (range 0.0–158.95 ms across its 10
runs) and should not be read as a steady-state cost.

## Clean-run view

Medians over repetitions with `net_ingest_slow == 0` (no order >1 ms old at
network parse). Configurations with no clean runs would be marked `–` and not
compared; every configuration here had at least 9 clean runs.

| config | clean runs | p50 | p99.9 | arrival p99.9 | service p99.9 | arrival share |
|---|---:|---:|---:|---:|---:|---:|
| allocator: fast-heap | 10/10 | 23.8 µs | 81.3 µs | 40.8 µs | 35.1 µs | 50% |
| allocator: fast-slab | 10/10 | 24.0 µs | 87.5 µs | 39.1 µs | 18.3 µs | 45% |
| allocator: v1 | 10/10 | 23.8 µs | 6.76 ms | 43.9 µs | 6.74 ms | 1% |
| mutex / default / epoll | 10/10 | 28.9 µs | 138.5 µs | 64.6 µs | 75.1 µs | 47% |
| mutex / pin / epoll | 10/10 | 27.2 µs | 126.4 µs | 55.8 µs | 42.1 µs | 44% |
| spsc / default / epoll | 10/10 | 27.4 µs | 106.2 µs | 56.0 µs | 22.4 µs | 53% |
| spsc / pin / epoll | 9/10 | 25.8 µs | 65.3 µs | 35.9 µs | 12.3 µs | 55% |

## Arrival vs service decomposition

Total latency split into arrival (client send → network parse) and service
(parse → engine completion), medians across all runs. The arrival share is
arrival p99.9 / total p99.9.

| config | total p50 | arrival p50 | service p50 | total p99.9 | arrival p99.9 | service p99.9 | arrival share |
|---|---:|---:|---:|---:|---:|---:|---:|
| allocator: fast-heap | 23.8 µs | 20.3 µs | 3.6 µs | 81.3 µs | 40.8 µs | 35.1 µs | 50% |
| allocator: fast-slab | 24.0 µs | 20.9 µs | 3.0 µs | 87.5 µs | 39.1 µs | 18.3 µs | 45% |
| allocator: v1 | 23.8 µs | 21.1 µs | 2.7 µs | 6.76 ms | 43.9 µs | 6.74 ms | 1% |
| mutex / default / epoll | 28.9 µs | 20.4 µs | 3.8 µs | 138.5 µs | 64.6 µs | 75.1 µs | 47% |
| mutex / pin / epoll | 27.2 µs | 15.8 µs | 12.2 µs | 126.4 µs | 55.8 µs | 42.1 µs | 44% |
| spsc / default / epoll | 27.4 µs | 24.7 µs | 2.9 µs | 106.2 µs | 56.0 µs | 22.4 µs | 53% |
| spsc / pin / epoll | 25.0 µs | 22.0 µs | 3.1 µs | 73.0 µs | 38.2 µs | 17.8 µs | 52% |

For the fast book, roughly half of the clean p99.9 tail is spent before the
engine sees the order; the V1 book is the exception, with its service tail
dominated by the map/list book itself (6.74 ms).

## Throughput

Unthrottled runs (2M orders, 5 repetitions), medians.

| config | orders/s | engine CPU/order | net CPU/order | nvcsw | nivcsw | net nvcsw | kernel ops/run | SPSC yields |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| allocator: fast-slab | 5.63 M/s | 0.18 µs | 0.18 µs | 0 | 1 | 8 | 20179 | 37 |
| spsc / pin / epoll | 5.51 M/s | 0.18 µs | 0.18 µs | 0 | 3 | 9 | 20181 | 48 |
| spsc / default / epoll | 5.49 M/s | 0.18 µs | 0.18 µs | 0 | 2 | 8 | 20183 | 62 |
| allocator: fast-heap | 5.16 M/s | 0.19 µs | 0.19 µs | 0 | 1 | 4 | 20162 | 20 |
| allocator: v1 | 4.31 M/s | 0.23 µs | 0.23 µs | 0 | 2 | 9 | 20181 | 307 |
| mutex / default / epoll | 3.39 M/s | 0.30 µs | 0.20 µs | 45 | 3 | 167257 | 20167 | 0 |
| mutex / pin / epoll | 3.39 M/s | 0.30 µs | 0.20 µs | 28 | 3 | 170195 | 20169 | 0 |

The SPSC queue reaches about 5.5 M orders/s with only a few involuntary context
switches per run; the mutex queue saturates near 3.4 M orders/s and pays roughly
167k–170k network-thread voluntary context switches per run.

## Allocator and book comparison

### Fixed-rate allocator view (spsc, epoll, pinned)

| allocator | clean runs | p50 | p99 | p99.9 | p99.9 (clean) |
|---|---:|---:|---:|---:|---:|
| fast-heap | 10/10 | 23.8 µs | 36.4 µs | 81.3 µs | 81.3 µs |
| fast-slab | 10/10 | 24.0 µs | 34.2 µs | 87.5 µs | 87.5 µs |
| v1 | 10/10 | 23.8 µs | 35.3 µs | 6.76 ms | 6.76 ms |

Heap and slab nodes are indistinguishable in the integrated end-to-end tail on
this host (both clean p99.9 around 81–88 µs within run-to-run spread); the V1
book is ~75× worse at p99.9.

### Matching core in isolation

`bench_order_book ops=2000000 seed=42 reps=9 cpu=2`, median of 9 repetitions.
Latency is per matching operation and includes roughly 25 ns of clock cost.

| book | throughput | p50 | p90 | p99 | p99.9 | max |
|---|---:|---:|---:|---:|---:|---:|
| v1 map+list+unordered_map | 11.66 M/s | 81 ns | 226 ns | 420 ns | 593 ns | 11.02 ms |
| fast-slab array+slab+bitmap | 33.71 M/s | 95 ns | 126 ns | 248 ns | 374 ns | 25.3 µs |

Checks: `trades=1093640 cancels ok/miss=88304/512136`; v1 and fast-slab results
identical.

### Queue + matching core (no network)

`bench_pipeline orders=1010000 rate=200000 seed=42 reps=9`, producer CPU 6,
engine CPU 2, medians.

| queue + book | throughput | p50 | p99 | p99.9 | max |
|---|---:|---:|---:|---:|---:|
| mutex + v1 | 3.18 M/s | 1.6 µs | 3.0 µs | 6.11 ms | 10.97 ms |
| mutex + fast | 3.47 M/s | 1.6 µs | 3.6 µs | 13.8 µs | 167.6 µs |
| spsc + v1 | 6.15 M/s | 244 ns | 824 ns | 5.26 ms | 10.08 ms |
| spsc + fast | 7.56 M/s | 296 ns | 859 ns | 12.1 µs | 157.8 µs |

Checks: `trades=789497 traded_qty=20135763`, all four configs identical.

### Allocator in isolation (64-byte nodes)

`bench_allocator ops=2000000 live_set=8192 seed=42 reps=9 cpu=2`; absolute
per-op times include two clock reads and are inflated by ~20–25 ns.

| allocator | alloc ns/op | alloc p99 | alloc p99.9 | free ns/op | free p99.9 |
|---|---:|---:|---:|---:|---:|
| heap `operator new/delete` | 17.19 | 21 ns | 44 ns | 21.92 | 137 ns |
| slab (`SlabAllocator`) | 12.61 | 14 ns | 16 ns | 14.21 | 26 ns |

Slab vs heap: alloc 17.19 → 12.61 ns/op (1.36×), free 21.92 → 14.21 ns/op
(1.54×). Checks: `live_ok=YES ops_ok=YES`.

### False sharing on the SPSC boundary

`bench_false_sharing orders=5000000 seed=42 reps=9`, producer CPU 6, consumer
CPU 2. Best-case throughput is used for the layout comparison because
preemption only subtracts throughput on this desktop host.

| layout | throughput median | throughput best | p50 median | p99 | p99.9 |
|---|---:|---:|---:|---:|---:|
| padded | 8.51 M/s | 10.04 M/s | 157 ns | 267 ns | 261.0 µs |
| packed | 10.08 M/s | 11.68 M/s | 199 ns | 365 ns | 3.5 µs |

Best-case padded/packed = 0.86×; medians overlap due to host preemption, so this
run does not show a padded-layout advantage on this machine.

## Queue saturation

Fixed offered rates from the client, `kind=saturation`, fast-slab, pinned, epoll,
3 repetitions per point. Full/empty waits above zero mean the queue stopped
absorbing the burst and a producer or consumer had to wait.

| queue / offered rate | achieved orders/s | p50 | p95 | p99 | p99.9 | max | full waits | empty waits | engine CPU |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| mutex / 50 k/s | 50 k/s | 278.5 µs | 480.9 µs | 519.0 µs | 641.5 µs | 713.5 µs | 0 | 1742 | 2% |
| mutex / 100 k/s | 100 k/s | 64.7 µs | 80.7 µs | 89.0 µs | 110.1 µs | 271.8 µs | 0 | 3299 | 4% |
| mutex / 200 k/s | 200 k/s | 29.1 µs | 66.9 µs | 70.9 µs | 132.2 µs | 278.5 µs | 0 | 8039 | 10% |
| mutex / 400 k/s | 400 k/s | 17.3 µs | 23.5 µs | 25.3 µs | 78.3 µs | 232.8 µs | 0 | 12690 | 9% |
| mutex / 800 k/s | 800 k/s | 13.7 µs | 18.2 µs | 20.4 µs | 94.9 µs | 224.0 µs | 0 | 25119 | 15% |
| mutex / 1.60 M/s | 1.60 M/s | 14.6 µs | 20.4 µs | 23.1 µs | 142.2 µs | 227.1 µs | 0 | 46824 | 35% |
| mutex / 3.20 M/s | 3.20 M/s | 14.5 µs | 20.2 µs | 113.4 µs | 207.3 µs | 229.2 µs | 0 | 45940 | 68% |
| mutex / 6.40 M/s | 3.51 M/s | 29.79 ms | 35.57 ms | 36.30 ms | 36.92 ms | 37.35 ms | 364996 | 1 | 100% |
| mutex / unthrottled | 3.42 M/s | 20.96 ms | 23.95 ms | 24.37 ms | 24.74 ms | 25.03 ms | 263033 | 1 | 100% |
| spsc / 50 k/s | 50 k/s | 115.6 µs | 129.6 µs | 138.4 µs | 157.2 µs | 324.4 µs | 0 | 1720 | 110% |
| spsc / 100 k/s | 100 k/s | 23.8 µs | 30.0 µs | 32.8 µs | 57.2 µs | 240.6 µs | 0 | 3287 | 105% |
| spsc / 200 k/s | 200 k/s | 27.2 µs | 33.6 µs | 36.0 µs | 106.9 µs | 237.2 µs | 0 | 6415 | 102% |
| spsc / 400 k/s | 400 k/s | 14.1 µs | 19.0 µs | 23.0 µs | 65.8 µs | 225.5 µs | 0 | 12649 | 101% |
| spsc / 800 k/s | 800 k/s | 11.8 µs | 17.2 µs | 19.4 µs | 146.1 µs | 234.2 µs | 0 | 25114 | 100% |
| spsc / 1.60 M/s | 1.60 M/s | 12.3 µs | 16.5 µs | 18.4 µs | 124.4 µs | 165.9 µs | 0 | 46889 | 100% |
| spsc / 3.20 M/s | 3.20 M/s | 10.2 µs | 14.1 µs | 21.2 µs | 135.4 µs | 281.3 µs | 0 | 46558 | 100% |
| spsc / 6.40 M/s | 6.40 M/s | 10.5 µs | 26.3 µs | 121.3 µs | 142.5 µs | 172.0 µs | 0 | 43552 | 100% |
| spsc / unthrottled | 5.55 M/s | 12.87 ms | 14.81 ms | 15.33 ms | 16.04 ms | 16.28 ms | 1827516 | 1 | 100% |

The mutex queue keeps up through 3.2 M/s but saturates between 3.2 and 6.4 M/s
(achieved 3.51 M/s at 6.4 M/s offered, 364,996 full waits). The SPSC queue
absorbs the full 6.4 M/s offered rate with zero full waits and reaches 5.55 M/s
unthrottled.

## Queue blocking at 200k orders/s

Same counters at the normal fixed-rate point, medians across runs.

| config | full waits | empty waits | engine CPU | net CPU |
|---|---:|---:|---:|---:|
| allocator: fast-heap | 0 | 15786 | 101% | 5% |
| allocator: fast-slab | 0 | 15786 | 101% | 5% |
| allocator: v1 | 0 | 15740 | 101% | 5% |
| mutex / default / epoll | 0 | 43344 | 7% | 9% |
| mutex / pin / epoll | 0 | 16952 | 8% | 6% |
| spsc / default / epoll | 0 | 15805 | 101% | 6% |
| spsc / pin / epoll | 0 | 15796 | 101% | 5% |

## Scheduling

Fixed spsc/fast-slab/epoll view, 10 repetitions each.

| config | clean runs | p50 | p99 | p99.9 | p99.9 (clean) | engine run-queue wait | involuntary switches |
|---|---:|---:|---:|---:|---:|---:|---:|
| spsc / default / epoll | 10/10 | 27.4 µs | 38.5 µs | 106.2 µs | 106.2 µs | 0.3 ms | 18 |
| spsc / pin / epoll | 9/10 | 25.0 µs | 35.2 µs | 73.0 µs | 65.3 µs | 0.2 ms | 22 |

Pinning reduces median latency slightly (27.4 → 25.0 µs) and the clean p99.9
(106.2 → 65.3 µs), but one of ten pinned runs (run 1) was host-contended. The
contention list below shows the delay occurred at network ingress, not in the
engine.

## Component micro-benchmarks

All component tables above are compiled from `results/components/` by
`scripts/analyze_components.py`; each row is the median over 9 repetitions and
the notes there explain which comparisons are meaningful given clock overhead
and host preemption.

## Mechanism probes

`net_ingest_slow` counts orders whose client timestamp was already older than
1 ms when the network thread parsed them.

| config | p50 | p99 | p99.9 | orders >1 ms before parse | max arrival delay |
|---|---:|---:|---:|---:|---:|
| probe-client-free | 24.6 µs | 37.6 µs | 92.8 µs | 0 / 1000000 | 155.7 µs |
| probe-ingest-epoll | 23.2 µs | 32.3 µs | 73.6 µs | 0 / 1000000 | 327.5 µs |
| probe-net-pinned | 23.1 µs | 31.3 µs | 131.6 µs | 0 / 1000000 | 288.5 µs |

Medians over repetitions hide one contaminated repetition on `probe-net-pinned`
(run 3); the disclosure below lists it. All three probes had zero orders older
than 1 ms at parse in their medians, with p99.9 between 73.6 and 131.6 µs, so
this run does not isolate a single ingress bottleneck beyond host scheduling
noise.

## Profile-driven workloads

Separate runs under `results/workloads/` for five profiles, 3 fixed-rate
repetitions each (1,010,000 orders, 200k orders/s offered, spsc, fast-slab,
pinned, epoll, seeds 42–44). Values are medians across repetitions; p99.9 range
is min–max across the three runs.

| profile | p50 | p95 | p99 | p99.9 | p99.9 range | throughput | accepted | rejected | parser invalid | generated invalid | duplicates | trades |
|---|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|
| burst | 26.5 µs | 30.0 µs | 31.8 µs | 67.6 µs | 52.1–121.8 µs | 200000 | 1010000 | 0 | 0 | 0 | 0 | 334636 |
| clustered-book | 31.2 µs | 34.3 µs | 46.2 µs | 54.7 µs | 40.9–111.6 µs | 200001 | 1010000 | 0 | 0 | 0 | 0 | 386007 |
| invalid-mix | 27.6 µs | 32.6 µs | 38.4 µs | 56.7 µs | 54.1–156.8 µs | 196013 | 979563 | 10313 | 20124 | 20124 | 19853 | 530957 |
| market-like | 28.6 µs | 35.6 µs | 42.3 µs | 135.2 µs | 56.8–161.7 µs | 200001 | 1010000 | 0 | 0 | 0 | 0 | 538217 |
| uniform | 27.2 µs | 33.3 µs | 37.3 µs | 112.4 µs | 89.1–140.8 µs | 200000 | 1010000 | 0 | 0 | 0 | 0 | 446363 |

`invalid-mix` uses 2% malformed messages and 2% duplicate IDs. Its manifest
counts are 20,124 generated invalid records and 19,853 generated duplicates
(medians); the server counted 20,124 parser-invalid records and 979,563 accepted
orders. Wire-invalid records never enter the book. All five profiles sustained
the offered 200k orders/s except `invalid-mix`, whose achieved accepted-order
rate is lower because invalid messages are rejected at parse. `regime-switch` is
still a client profile but currently reuses the market-like generator, so it is
not a separate point in this suite.

## Correctness checksums and disclosures

Identically seeded runs must produce the same trade count, traded quantity, and
traded notional across queue, allocator, scheduling, and network variants.

- `latency`: 1 distinct checksum across all configs —
  `orders=1010000 warmup=10000 trades=788580 qty=20127113 notional=201270962137`.
- `throughput`: 1 distinct checksum across all configs —
  `orders=2000000 warmup=10000 trades=1561056 qty=39843705 notional=398436546776`.

Host-contended runs (at least one order already >1 ms old when parsed; listed
rather than deleted):

- `probe-net-pinned` run 3: 384 orders >1 ms, max arrival 2.81 ms, net
  run-queue wait 4.1 ms.
- `q-spsc_sched-pin_net-epoll` run 1: 64 orders >1 ms, max arrival 2.30 ms, net
  run-queue wait 0.1 ms.

Additionally, 18 individual runs were flagged with p99.9 > 1.2× their config
median; the complete list is in `results/summary.md`. No runs were removed from
the all-run medians.
