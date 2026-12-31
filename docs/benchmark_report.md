# Benchmark report

This report is compiled from the benchmark session run on 2026-12-31 with
`scripts/run_full_benchmark.sh` (core session `20261231T020743` plus workload
suite `20261231T022036`) on the host and conditions recorded in
`results/env.txt`. All numbers below come from the generated summaries under
`results/`. Method definitions, rationale, and caveats are in
[`benchmark.md`](benchmark.md).

The suite is organised question-first: each section states what question it is
answering, what was held fixed or varied, what evidence signal would distinguish
competing explanations, then shows the figures and reads them. This is the
reasoning structure used to design and present the experiments, not a claim of
formally pre-registered hypotheses.

## Questions and outcomes

| # | Question | Short outcome | Section |
|---|---|---|---|
| Q1 | Where does end-to-end latency go? | Fast-book clean p99.9 is roughly half arrival and half service; V1 is dominated by service (book) latency | Clean-run view, Arrival vs service |
| Q2 | What changes the integrated tail at fixed load? | SPSC+pinned has the best clean p99.9 (65.3 µs); V1 book is 6.76 ms; heap/slab overlap end-to-end | Integrated latency matrix, Allocator and book comparison |
| Q3 | Why does V1 have a multi-millisecond tail? | Isolated book and pipeline match it: map/list book work, not transport | Allocator and book comparison |
| Q4 | Does pinning help, and what explains it? | Modest p50/tail improvement for SPSC; scheduling counters and probes show remaining host/ingress noise | Scheduling, Mechanism probes |
| Q5 | What is the throughput ceiling and queue cost? | SPSC ~5.5 M/s with a few context switches; mutex ~3.4 M/s with ~167k–170k net nvcsw/run | Throughput |
| Q6 | Where do queues stop absorbing load? | Mutex saturates between 3.2 and 6.4 M/s; SPSC absorbs 6.4 M/s with zero full waits | Queue saturation |
| Q7 | Do isolated micro-benchmark wins reach end-to-end? | Slab wins in isolation but not clearly end-to-end; padded SPSC layout showed no advantage here | Allocator and book comparison |
| Q8 | Does behaviour hold across workloads? | All five profiles sustain 200k/s valid load; malformed traffic is rejected and accounted for | Profile-driven workloads |
| Q9 | Can the comparison be trusted? | One checksum per seeded run shape across all configs; contaminated runs disclosed | Correctness checksums and disclosures |

## Environment

Host, CPU topology, governor, power profile, thermal state, toolchain, and pin
map are captured in `results/env.txt`; the session transcript and thermal
telemetry are written under `results/`.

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

**Question:** at a fixed 200k orders/s offered load, do queue choice, scheduling
mode, allocator/book choice change the integrated latency distribution, and by
how much beyond run-to-run spread?

**What was fixed / varied:** fixed open-loop 200k orders/s, epoll network backend,
fast-slab book unless noted; 1,010,000 orders per run (10k warmup), 10 repetitions
per configuration. The matrix varies `{mutex, spsc}` × `{default, pin}`; the
allocator rows vary `{fast-heap, fast-slab, v1}` at fixed SPSC/pinned/epoll.

**Evidence signal:** a mechanism matters when its clean p99.9 lies outside the
other configurations' spread and matches mechanism counters (queue waits,
run-queue wait, context switches), not just one noisy repetition. Because this is
a desktop host, all-run and clean-run views are shown together; clean runs restrict
medians to repetitions with no order already >1 ms old before the network thread
parsed it.

| config | clean runs | p50 | p90 | p95 | p99 | p99.9 | p99.9 range | max | engine CPU | kernel ops/run | engine run-queue wait | net run-queue wait |
|---|---:|---:|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|
| allocator: fast-heap | 10/10 | 23.8 µs | 31.0 µs | 32.8 µs | 36.4 µs | 81.3 µs | 49.1–225.6 µs | 308.6 µs | 101% | 47338 | 0.08 ms | 0.31 ms |
| allocator: fast-slab | 10/10 | 24.0 µs | 29.6 µs | 31.0 µs | 34.2 µs | 87.5 µs | 40.0–130.4 µs | 286.1 µs | 101% | 47349 | 0.07 ms | 0.09 ms |
| allocator: v1 | 10/10 | 23.8 µs | 29.8 µs | 31.3 µs | 35.3 µs | 6.76 ms | 6.35–7.56 ms | 11.39 ms | 101% | 47350 | 0.16 ms | 0.24 ms |
| mutex / default / epoll | 10/10 | 28.9 µs | 51.1 µs | 54.7 µs | 65.2 µs | 138.5 µs | 59.9–200.7 µs | 326.3 µs | 7% | 47350 | 0.08 ms | 0.14 ms |
| mutex / pin / epoll | 10/10 | 27.2 µs | 57.8 µs | 59.7 µs | 65.8 µs | 126.4 µs | 74.5–228.4 µs | 272.7 µs | 8% | 47350 | 86.25 ms | 0.07 ms |
| spsc / default / epoll | 10/10 | 27.4 µs | 33.7 µs | 35.0 µs | 38.5 µs | 106.2 µs | 43.3–134.3 µs | 267.0 µs | 101% | 47350 | 0.27 ms | 0.30 ms |
| spsc / pin / epoll | 9/10 | 25.0 µs | 31.1 µs | 32.6 µs | 35.2 µs | 73.0 µs | 51.4–105.6 µs | 240.7 µs | 101% | 47341 | 0.17 ms | 0.11 ms |

**Reading:** the fast-book allocator rows have nearly identical medians (p50 23.8–24.0
µs, p99.9 81.3–87.5 µs), while V1 jumps to 6.76 ms at p99.9. Among the queue
rows, SPSC+pinned has the lowest all-run p99.9 (73.0 µs) and lowest p50 (25.0 µs),
but one of its ten runs was host-contended; the clean-run view below is the fair
side-by-side. The mutex configurations show low engine CPU because the engine
blocks on the condition variable; the pinned mutex engine's median run-queue wait
(86.25 ms) is dominated by a handful of scheduling delays (range 0.0–158.95 ms
across its 10 runs) and should not be read as a steady-state cost.

## Clean-run view

**Question:** how much of the apparent latency and tail is caused by host delay
before the network thread parses the order, rather than by the pipeline?

**What was fixed / varied:** same runs as the latency matrix, filtered to
repetitions with `net_ingest_slow == 0` (no order >1 ms old at network parse).
Configurations with no clean runs would be marked `–` and not compared; every
configuration here had at least 9 clean runs.

**Evidence signal:** if all-run and clean-run medians agree, host contamination is
not driving the comparison; if they diverge, the all-run tail reflects ingress
delay and must be disclosed, not used to rank mechanisms.

| config | clean runs | p50 | p99.9 | arrival p99.9 | service p99.9 | arrival share |
|---|---:|---:|---:|---:|---:|---:|
| allocator: fast-heap | 10/10 | 23.8 µs | 81.3 µs | 40.8 µs | 35.1 µs | 50% |
| allocator: fast-slab | 10/10 | 24.0 µs | 87.5 µs | 39.1 µs | 18.3 µs | 45% |
| allocator: v1 | 10/10 | 23.8 µs | 6.76 ms | 43.9 µs | 6.74 ms | 1% |
| mutex / default / epoll | 10/10 | 28.9 µs | 138.5 µs | 64.6 µs | 75.1 µs | 47% |
| mutex / pin / epoll | 10/10 | 27.2 µs | 126.4 µs | 55.8 µs | 42.1 µs | 44% |
| spsc / default / epoll | 10/10 | 27.4 µs | 106.2 µs | 56.0 µs | 22.4 µs | 53% |
| spsc / pin / epoll | 9/10 | 25.8 µs | 65.3 µs | 35.9 µs | 12.3 µs | 55% |

**Reading:** clean-run medians preserve the queue ordering: SPSC+pinned has the
lowest clean p99.9 (65.3 µs), followed by SPSC unpinned (106.2 µs), then mutex
(126.4–138.5 µs). The pinned SPSC tail is lower on its nine clean runs than on all
ten, confirming that the contaminated run should be disclosed rather than treated
as a pipeline effect (see [disclosures](#correctness-checksums-and-disclosures)).

## Arrival vs service decomposition

**Question:** where in the path is the tail spent — before the engine sees the
order (arrival) or inside queue/matching/book work (service)?

**What was fixed / varied:** same runs as above; each order carries all three
timestamps, so the components add without cross-run calibration.

**Evidence signal:** high arrival share points to client pacing, loopback, epoll
wake-up, or network-thread placement; high service share points to queue waits,
matching, or book/allocator work.

| config | total p50 | arrival p50 | service p50 | total p99.9 | arrival p99.9 | service p99.9 | arrival share |
|---|---:|---:|---:|---:|---:|---:|---:|
| allocator: fast-heap | 23.8 µs | 20.3 µs | 3.6 µs | 81.3 µs | 40.8 µs | 35.1 µs | 50% |
| allocator: fast-slab | 24.0 µs | 20.9 µs | 3.0 µs | 87.5 µs | 39.1 µs | 18.3 µs | 45% |
| allocator: v1 | 23.8 µs | 21.1 µs | 2.7 µs | 6.76 ms | 43.9 µs | 6.74 ms | 1% |
| mutex / default / epoll | 28.9 µs | 20.4 µs | 3.8 µs | 138.5 µs | 64.6 µs | 75.1 µs | 47% |
| mutex / pin / epoll | 27.2 µs | 15.8 µs | 12.2 µs | 126.4 µs | 55.8 µs | 42.1 µs | 44% |
| spsc / default / epoll | 27.4 µs | 24.7 µs | 2.9 µs | 106.2 µs | 56.0 µs | 22.4 µs | 53% |
| spsc / pin / epoll | 25.0 µs | 22.0 µs | 3.1 µs | 73.0 µs | 38.2 µs | 17.8 µs | 52% |

**Reading:** for the fast book, roughly half of the clean p99.9 tail is spent
before the engine sees the order; SPSC+pinned has the smallest clean service tail
(12.3 µs) but still has 35.9 µs arrival p99.9. The V1 book is the exception: its
service p99.9 is 6.74 ms while arrival is 43.9 µs, pointing directly at the book
implementation and motivating the component comparison next.

## Throughput

**Question:** what is the capacity ceiling of each configuration, and what does
the mutex queue cost relative to SPSC when pacing is removed?

**What was fixed / varied:** same configurations, 2M orders, unthrottled
(`RATE = 0`), 5 repetitions per config; medians reported.

**Evidence signal:** removing pacing exposes the bottleneck; CPU-per-order,
context switches, kernel ops, and SPSC yields show whether the ceiling is compute
or synchronisation/wake-up overhead.

| config | orders/s | engine CPU/order | net CPU/order | nvcsw | nivcsw | net nvcsw | kernel ops/run | SPSC yields |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| allocator: fast-slab | 5.63 M/s | 0.18 µs | 0.18 µs | 0 | 1 | 8 | 20179 | 37 |
| spsc / pin / epoll | 5.51 M/s | 0.18 µs | 0.18 µs | 0 | 3 | 9 | 20181 | 48 |
| spsc / default / epoll | 5.49 M/s | 0.18 µs | 0.18 µs | 0 | 2 | 8 | 20183 | 62 |
| allocator: fast-heap | 5.16 M/s | 0.19 µs | 0.19 µs | 0 | 1 | 4 | 20162 | 20 |
| allocator: v1 | 4.31 M/s | 0.23 µs | 0.23 µs | 0 | 2 | 9 | 20181 | 307 |
| mutex / default / epoll | 3.39 M/s | 0.30 µs | 0.20 µs | 45 | 3 | 167257 | 20167 | 0 |
| mutex / pin / epoll | 3.39 M/s | 0.30 µs | 0.20 µs | 28 | 3 | 170195 | 20169 | 0 |

**Reading:** the SPSC queue reaches about 5.5 M orders/s with single-digit
involuntary context switches and a few dozen yields per run. The mutex queue
plateaus at 3.39 M/s and records roughly 167k–170k network-thread voluntary
context switches per run, showing sleep/wake-up traffic rather than compute as the
dominant cost. The V1 book reduces throughput to 4.31 M/s even with SPSC; slab and
heap variants are close (5.63 vs 5.16 M/s).

## Allocator and book comparison

**Question:** why does the V1 book produce a multi-millisecond tail, and do
allocator or memory-layout differences visible in isolation survive in the
integrated pipeline?

**What was fixed / varied:** fixed-rate allocator view uses SPSC/pinned/epoll at
200k orders/s; component benchmarks remove network/queue steps one at a time;
`bench_order_book` isolates matching, `bench_pipeline` adds the queue, and
`bench_allocator`/`bench_false_sharing` isolate allocation and cache-line layout.

**Evidence signal:** if the isolated component reproduces the integrated tail,
the cost is localised to that component; if an isolated gain disappears within
integrated spread, it is not claimed as an end-to-end win.

### Fixed-rate allocator view (spsc, epoll, pinned)

| allocator | clean runs | p50 | p99 | p99.9 | p99.9 (clean) |
|---|---:|---:|---:|---:|---:|
| fast-heap | 10/10 | 23.8 µs | 36.4 µs | 81.3 µs | 81.3 µs |
| fast-slab | 10/10 | 24.0 µs | 34.2 µs | 87.5 µs | 87.5 µs |
| v1 | 10/10 | 23.8 µs | 35.3 µs | 6.76 ms | 6.76 ms |

Heap and slab nodes are indistinguishable in the integrated end-to-end tail on
this host (clean p99.9 81.3 vs 87.5 µs, ranges overlapping); the V1 book is ~75×
worse at p99.9.

### Matching core in isolation

`bench_order_book ops=2000000 seed=42 reps=9 cpu=2`, median of 9 repetitions.
Latency is per matching operation and includes roughly 25 ns of clock cost.

| book | throughput | p50 | p90 | p99 | p99.9 | max |
|---|---:|---:|---:|---:|---:|---:|
| v1 map+list+unordered_map | 11.66 M/s | 81 ns | 226 ns | 420 ns | 593 ns | 11.02 ms |
| fast-slab array+slab+bitmap | 33.71 M/s | 95 ns | 126 ns | 248 ns | 374 ns | 25.3 µs |

Checks: `trades=1093640 cancels ok/miss=88304/512136`; v1 and fast-slab results
identical. The V1 median is slightly lower but its p90, p99, p99.9, and max are
worse; the fast book prioritises throughput and tail predictability.

### Queue + matching core (no network)

`bench_pipeline orders=1010000 rate=200000 seed=42 reps=9`, producer CPU 6,
engine CPU 2, medians.

| queue + book | throughput | p50 | p99 | p99.9 | max |
|---|---:|---:|---:|---:|---:|
| mutex + v1 | 3.18 M/s | 1.6 µs | 3.0 µs | 6.11 ms | 10.97 ms |
| mutex + fast | 3.47 M/s | 1.6 µs | 3.6 µs | 13.8 µs | 167.6 µs |
| spsc + v1 | 6.15 M/s | 244 ns | 824 ns | 5.26 ms | 10.08 ms |
| spsc + fast | 7.56 M/s | 296 ns | 859 ns | 12.1 µs | 157.8 µs |

Checks: `trades=789497 traded_qty=20135763`, all four configs identical. The
multi-millisecond V1 tail persists with no network involved, localising it to the
book; SPSC+fast is the best pipeline-only throughput and tail.

### Allocator in isolation (64-byte nodes)

`bench_allocator ops=2000000 live_set=8192 seed=42 reps=9 cpu=2`; absolute
per-op times include two clock reads and are inflated by ~20–25 ns.

| allocator | alloc ns/op | alloc p99 | alloc p99.9 | free ns/op | free p99.9 |
|---|---:|---:|---:|---:|---:|
| heap `operator new/delete` | 17.19 | 21 ns | 44 ns | 21.92 | 137 ns |
| slab (`SlabAllocator`) | 12.61 | 14 ns | 16 ns | 14.21 | 26 ns |

Slab vs heap: alloc 17.19 → 12.61 ns/op (1.36×), free 21.92 → 14.21 ns/op
(1.54×). Checks: `live_ok=YES ops_ok=YES`. The isolation win is clear, but the
integrated allocator table above shows it is small relative to queue/network
overhead at 200k/s.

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

**Question:** at what offered rate does each queue stop absorbing load, and why?

**What was fixed / varied:** fixed offered rate from client, `kind=saturation`,
fast-slab, pinned, epoll, 3 repetitions per point. Offered rates: 50k, 100k, 200k,
400k, 800k, 1.6M, 3.2M, 6.4M orders/s plus unthrottled. Full/empty waits above zero
mean the queue stopped absorbing the burst and a producer or consumer had to wait.

**Evidence signal:** below the knee, achieved rate tracks offered rate with
near-zero full waits; above it, achieved rate plateaus and full waits and latency
rise.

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

**Reading:** the mutex queue keeps up through 3.2 M/s (achieved 3.20 M/s, zero
full waits) but saturates between 3.2 and 6.4 M/s: at 6.4 M/s offered it achieves
only 3.51 M/s with 364,996 full waits and p99.9 36.92 ms. SPSC absorbs the full
6.4 M/s offered rate (achieved 6.40 M/s, zero full waits, p99.9 142.5 µs) and
reaches 5.55 M/s unthrottled. This matches the throughput ranking and explains why
the mutex throughput configuration plateaus near 3.4 M/s.

## Queue blocking at 200k orders/s

**Question:** what do the queue wait counters look like at the normal fixed-rate
latency point, below saturation?

**Evidence signal:** zero full waits means the queue never forced the producer to
block; empty waits show how often consumers found no work (sleep/wake-up cost for
mutex vs spinning for SPSC).

| config | full waits | empty waits | engine CPU | net CPU |
|---|---:|---:|---:|---:|
| allocator: fast-heap | 0 | 15786 | 101% | 5% |
| allocator: fast-slab | 0 | 15786 | 101% | 5% |
| allocator: v1 | 0 | 15740 | 101% | 5% |
| mutex / default / epoll | 0 | 43344 | 7% | 9% |
| mutex / pin / epoll | 0 | 16952 | 8% | 6% |
| spsc / default / epoll | 0 | 15805 | 101% | 6% |
| spsc / pin / epoll | 0 | 15796 | 101% | 5% |

**Reading:** all configurations have zero full waits at 200k/s, so the queue is
below its blocking knee. Mutex default has 43,344 empty waits and only 7% engine
CPU (mostly sleeping); SPSC has ~15.8k empty waits and ~101% CPU (spinning),
trading idle CPU for lower wake-up latency.

## Scheduling

**Question:** does pinning the engine thread reduce latency/tail, and what
scheduling counters explain any difference?

**What was fixed / varied:** fixed SPSC/fast-slab/epoll, 10 repetitions each;
only `default` (unpinned) vs `pin` engine changes. Client is pinned to CPU 6 and
the network thread floats unless `ME_PIN_NET=1`.

**Evidence signal:** lower clean tail plus lower engine run-queue wait supports a
scheduling benefit; migration/involuntary-switch counters and the probes indicate
whether remaining delay is inside or outside the engine.

| config | clean runs | p50 | p99 | p99.9 | p99.9 (clean) | engine run-queue wait | involuntary switches |
|---|---:|---:|---:|---:|---:|---:|---:|
| spsc / default / epoll | 10/10 | 27.4 µs | 38.5 µs | 106.2 µs | 106.2 µs | 0.3 ms | 18 |
| spsc / pin / epoll | 9/10 | 25.0 µs | 35.2 µs | 73.0 µs | 65.3 µs | 0.2 ms | 22 |

**Reading:** pinning reduces median latency slightly (27.4 → 25.0 µs) and the
clean p99.9 (106.2 → 65.3 µs), with lower run-queue wait (0.3 → 0.2 ms);
involuntary switches rose slightly (18 → 22), so the improvement is not explained
by fewer involuntary switches alone. One of ten pinned runs (run 1) was
host-contended; the disclosure list below shows the delay occurred at network
ingress, not in the engine. The benefit is therefore real but modest and sensitive
to host scheduling.

## Mechanism probes

**Question:** how much residual tail is attributable to ingress/client
scheduling, epoll parsing, or network-thread placement?

**What was fixed / varied:** fixed-rate runs for `probe-client-free` (client-free
baseline), `probe-ingest-epoll` (epoll ingress attribution), and
`probe-net-pinned` (network-thread placement), 3 repetitions each.
`net_ingest_slow` counts orders whose client timestamp was already older than
1 ms when the network thread parsed them.

**Evidence signal:** orders >1 ms before parse indicate delay before the engine
can act; differences between probe configurations with zero slow orders point to
the component being varied; a contaminated repetition must be disclosed rather
than averaged silently.

| config | p50 | p99 | p99.9 | orders >1 ms before parse | share of orders | max arrival delay |
|---|---:|---:|---:|---:|---:|---:|
| probe-client-free | 24.6 µs | 37.6 µs | 92.8 µs | 0 / 1000000 | 0.00% | 155.7 µs |
| probe-ingest-epoll | 23.2 µs | 32.3 µs | 73.6 µs | 0 / 1000000 | 0.00% | 327.5 µs |
| probe-net-pinned | 23.1 µs | 31.3 µs | 131.6 µs | 0 / 1000000 | 0.00% | 288.5 µs |

**Reading:** medians show zero orders older than 1 ms at parse and p99.9 between
73.6 and 131.6 µs, so this run does not isolate a single ingress bottleneck beyond
host scheduling noise. One `probe-net-pinned` repetition (run 3) was contaminated
and is listed in [disclosures](#correctness-checksums-and-disclosures); there is
no separate clean-only probe table, so the probe is treated as supporting evidence
alongside arrival/service decomposition rather than as a standalone root-cause
proof.

## Profile-driven workloads

**Question:** does the pipeline hold up across non-uniform order-flow shapes and
malformed traffic, not just the default uniform generator?

**What was fixed / varied:** fixed-rate 200k orders/s offered, 1,010,000 orders,
3 repetitions per profile, SPSC/fast-slab/pinned/epoll, seeds 42–44. Profiles vary
only order mix; client pacing stays fixed-rate, so `burst` is a burst of order
characteristics, not bursty inter-arrival timing.

| Profile | Generator behaviour | What it stresses / why included |
|---|---|---|
| `uniform` | Balanced sides; offsets normally distributed around the touch; no regime changes | Baseline order mix without clustering or imbalance |
| `clustered-book` | 70% of offsets near the touch, 22% at 3× spread, 8% at 10× spread; narrower spread | Concentrated price levels, longer FIFO queues, hot book/allocator paths |
| `market-like` | 10k-order regimes cycle through balanced, buy-heavy (0.68), high-volatility (tighter spread, larger sizes, price drift), sell-heavy (0.32) | Side imbalance, drifting prices, mixed order sizes, changing book shapes |
| `burst` | 20k-order cycle: 15k calm then 5k with buy skew, tighter spread, larger sizes | Short bursts of heavier/imbalanced order characteristics at fixed arrival rate |
| `invalid-mix` | `market-like` generator plus 2% malformed records (zero id, bad side, zero quantity) and 2% duplicate IDs | Parser rejection, duplicate rejection, and valid-throughput accounting under mixed traffic |

**Evidence signal:** valid profiles should sustain the offered rate without queue
saturation; profile shape may change tail latency without changing correctness.
`invalid-mix` must show parser-invalid and duplicate counts matching the manifest,
with invalid records not entering the book.

Values are medians across repetitions; p99.9 range is min–max across the three
runs.

| profile | p50 | p95 | p99 | p99.9 | p99.9 range | throughput | accepted | rejected | parser invalid | generated invalid | duplicates | trades |
|---|---:|---:|---:|---:|---|---:|---:|---:|---:|---:|---:|---:|
| burst | 26.5 µs | 30.0 µs | 31.8 µs | 67.6 µs | 52.1–121.8 µs | 200000 | 1010000 | 0 | 0 | 0 | 0 | 334636 |
| clustered-book | 31.2 µs | 34.3 µs | 46.2 µs | 54.7 µs | 40.9–111.6 µs | 200001 | 1010000 | 0 | 0 | 0 | 0 | 386007 |
| invalid-mix | 27.6 µs | 32.6 µs | 38.4 µs | 56.7 µs | 54.1–156.8 µs | 196013 | 979563 | 10313 | 20124 | 20124 | 19853 | 530957 |
| market-like | 28.6 µs | 35.6 µs | 42.3 µs | 135.2 µs | 56.8–161.7 µs | 200001 | 1010000 | 0 | 0 | 0 | 0 | 538217 |
| uniform | 27.2 µs | 33.3 µs | 37.3 µs | 112.4 µs | 89.1–140.8 µs | 200000 | 1010000 | 0 | 0 | 0 | 0 | 446363 |

**Per-profile reading:**

- **`uniform`:** baseline without clustering or regimes; p50 27.2 µs, p99.9
  112.4 µs (range 89.1–140.8 µs), sustained 200k/s. Confirms the expected
  fixed-rate baseline on the standard client mix.
- **`clustered-book`:** highest median p50 (31.2 µs) but lowest median p99.9
  (54.7 µs), with range 40.9–111.6 µs; concentrated price levels did not produce
  a tail regression in these runs, and 200,001/s was sustained.
- **`market-like`:** regime changes and side imbalance produce the highest median
  p99.9 (135.2 µs, range 56.8–161.7 µs) while p50 is 28.6 µs; it sustained
  200,001/s. The wider tail is consistent with shifting book shapes/volatility,
  though three-run ranges overlap with other profiles.
- **`burst`:** best median p50/p99.9 (26.5 µs / 67.6 µs, range 52.1–121.8 µs) in
  this run; burst phases did not push the queue into saturation at the fixed
  200k/s offered rate.
- **`invalid-mix`:** same generator family as `market-like` with malformed and
  duplicate records; 20,124 parser-invalid, 19,853 generated duplicates, and
  10,313 rejected orders, with accepted throughput 196,013/s because invalid
  records are rejected before the book.

**Overall reading:** all five profiles kept queue full waits at zero
(`queue_full_waits` is 0 for every profile) and sustained the 200k messages/s
client schedule for valid traffic with no correctness failures; `invalid-mix`
accepted throughput is lower because malformed records are rejected before the
book. Profile shape changed latency medians modestly but three-repetition ranges
overlap heavily, so strong pairwise tail rankings are not justified.
`invalid-mix` confirms parser/duplicate accounting matches the manifests and
malformed traffic does not enter the book or stall the valid path. Workload
results are separate from the main uniform-order matrix and use their own
manifests; do not conflate generated invalid/duplicate client counters with
server parser/matching rejections.

## Correctness checksums and disclosures

**Question:** can the performance comparison be trusted, and are inconvenient
runs still accounted for?

**Evidence signal:** identically seeded runs must produce the same trade count,
traded quantity, and traded notional across queue, allocator, scheduling, and
network variants. Host-contended runs (at least one order already >1 ms old when
parsed) are listed rather than deleted so the matrix stays auditable.

- `latency`: 1 distinct checksum across all configs —
  `orders=1010000 warmup=10000 trades=788580 qty=20127113 notional=201270962137`.
- `throughput`: 1 distinct checksum across all configs —
  `orders=2000000 warmup=10000 trades=1561056 qty=39843705 notional=398436546776`.

Host-contended runs:

- `probe-net-pinned` run 3: 384 orders >1 ms, max arrival 2.81 ms, net
  run-queue wait 4.1 ms.
- `q-spsc_sched-pin_net-epoll` run 1: 64 orders >1 ms, max arrival 2.30 ms, net
  run-queue wait 0.1 ms.

Additionally, 18 individual runs were flagged with p99.9 > 1.2× their config
median; the complete list is in `results/summary.md`. No runs were removed from
the all-run medians; the clean-run table gives the uncontaminated view.

## Conclusions

1. **Queue choice is the dominant integrated tail factor on the fast book at
   200k orders/s.** SPSC+pinned has the best clean p99.9 (65.3 µs), SPSC
   unpinned 106.2 µs, and mutex 126.4–138.5 µs; the same ordering appears in the
   pipeline-only component benchmark.
2. **The V1 map/list book is the clear service-time bottleneck.** Its clean p99.9
   is 6.76 ms versus 65–88 µs for the fast book; the arrival share is only 1%,
   and the isolated book/pipeline runs reproduce the multi-millisecond tail.
3. **Mutex queue cost shows up mainly as throughput and wake-up overhead.**
   Unthrottled mutex reaches 3.39 M/s with roughly 167k–170k network voluntary
   context switches per run, versus ~5.5 M/s and single-digit switches for SPSC.
4. **The saturation knee matches the throughput ranking.** Mutex keeps up through
   3.2 M/s but plateaus at 3.51 M/s when offered 6.4 M/s (364,996 full waits);
   SPSC absorbs 6.4 M/s with zero full waits.
5. **Heap vs slab nodes do not separate end-to-end at 200k orders/s in this run.**
   Both stay within run-to-run spread despite a clear 1.36×/1.54× slab win in
   allocator isolation; the honest conclusion is an isolation benefit, not a
   demonstrated integrated-tail benefit. Padded SPSC indices likewise showed no
   best-case throughput advantage here (0.86×).
6. **On the fast book, roughly half of clean p99.9 is pre-engine arrival work.**
   Clean arrival p99.9 is 35.9–64.6 µs across configs, larger than clean service
   p99.9 for SPSC; improving matching/queues alone has limited tail leverage
   without also addressing client/loopback/epoll scheduling.
7. **Pinning helps modestly, but desktop-host scheduling noise remains material.**
   SPSC pinning lowers clean p99.9 from 106.2 to 65.3 µs and run-queue wait, yet
   two disclosed contaminated runs and overlapping ranges show absolute numbers
   are host-specific.
8. **The pipeline is robust across the five workload profiles and malformed
   traffic.** All profiles sustain the offered valid rate with zero full waits;
   profile shape shifts latency medians modestly with overlapping three-run
   ranges; `invalid-mix` handles and accounts for malformed/duplicate records
   without corrupting matching or stalling valid traffic.
