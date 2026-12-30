# Benchmark method

This document defines how the project is measured, what each experiment isolates,
how to reproduce the suite, and how to read the numbers without over-claiming.
Detailed tables from the latest session live in
[`benchmark_report.md`](benchmark_report.md).

## 1. What is measured

Latency is **client-send → engine-complete** in nanoseconds on the same host using
`CLOCK_MONOTONIC` (`std::chrono::steady_clock`):

- Client (`load_client`) stamps `client_ts_ns` when it builds a batch.
- Network thread parses the 40-byte message and stamps `enqueue_time`.
- Engine thread reads the clock after `MatchingEngine::process` completes.

Two components are recorded for every measured order:

| Component | Boundary | What it includes |
|---|---|---|
| **arrival** | client timestamp → network parse stamp | client pacing/scheduling, TCP loopback delivery, epoll wake-up and parse |
| **service** | network parse stamp → engine completion | queue wait, matching, book mutation, event counting |
| total | client timestamp → engine completion | arrival + service (plus timestamp overhead) |

Client and server must run on the same machine so steady-clock values are
comparable.

### Workload and pacing

- `load_client HOST PORT N [seed] [RATE]` sends `N` deterministic orders in the
  shared 40-byte wire format using a fixed seed.
- `RATE > 0` is **open-loop fixed-rate**: batches of 64 are paced against an
  absolute schedule so a slow server does not reduce the offered rate (no
  closed-loop coordinated omission). The client timestamp is taken when the batch
  is built.
- `RATE = 0` is unthrottled: batches of 1024 are sent as fast as possible to
  measure capacity.
- Warmup: `--warmup 10000` discards the first 10,000 latency samples; latency runs
  use 1,010,000 orders (10k warmup + 1M measured).

### Statistics

- Per run: p50, p90, p95, p99, p99.9, max, plus arrival/service p50/p99/p99.9.
- Across repetitions: medians and ranges; spread is shown for tails.
- Throughput runs report orders/s, engine/network CPU per order, context switches,
  migrations, run-queue wait, kernel ops, and SPSC yields.
- End-to-end checksums (`traded_qty`, `traded_notional`) verify the same matching
  result across configurations.

## 2. Contamination and clean runs

A desktop host is not a dedicated test machine: client pacing, other processes,
frequency scaling, thermal throttling, SMT sharing, and interrupts can add
milliseconds before the pipeline acts.

- `scripts/env.sh` records host, CPU topology, governor, EPP/power profile,
  turbo/boost, SMT, kernel cmdline, thermal state, `perf_event_paranoid`,
  toolchain, loadavg, top CPU consumers, and pin map.
- `scripts/run_session.sh` refuses to start on a dirty tree, switches the platform
  profile to `performance`, rebuilds Release, preserves previous raw data as
  `results/raw-prev-<ts>`, samples thermal/frequency telemetry, and logs phase exit
  codes.
- `ME_INGEST_STATS=1` (on for latency runs) compares each order's client timestamp
  with the network thread parse time. An order older than 1 ms at parse increments
  `net_ingest_slow`.
- **Clean run:** `net_ingest_slow == 0` — no order was already >1 ms old when the
  network thread parsed it. Analysis reports both **all-run** and **clean-run**
  medians. Contaminated runs are disclosed, never silently dropped or hidden.
- Pinning: client pinned to `ME_CPU_CLIENT` (default 6) via `taskset`; engine
  pinned to `ME_CPU_ENGINE` (default 2) under `--sched pin`; network thread left
  floating unless `ME_PIN_NET=1` (pinning it made it a scheduling victim on this
  host).

## 3. Experiments

| Phase / script | Configurations | Repetitions | Purpose |
|---|---|---|---|
| `run_matrix.sh` latency | queue {mutex, spsc} × sched {default, pin}, book fast-slab, net epoll, 200k orders/s, 1.01M orders | 10 | integrated fixed-rate latency matrix: p50…p99.9, arrival vs service, CPU, kernel ops, queue waits, run-queue wait |
| `run_matrix.sh` throughput | same 4 configs, 2M orders, unthrottled | 5 | achieved orders/s, CPU per order, context switches, yields |
| `run_experiments.sh` allocator | books `fast-slab`, `fast-heap`, `v1` at 200k orders/s (+ unthrottled throughput) | 10 / 5 | isolate slab vs aligned heap vs map/list book |
| `run_saturation.sh` | queue {spsc, mutex} × offered rates `50k, 100k, 200k, 400k, 800k, 1.6M, 3.2M, 6.4M, unthrottled`, fast-slab, pinned, epoll | 3 | find knee where queue stops absorbing: achieved rate, percentiles, `queue_full_waits`, `queue_empty_waits`, engine CPU% |
| `run_components.sh` | `bench_order_book`, `bench_pipeline`, `bench_allocator`, `bench_false_sharing` | 9 | no-network floors: matching-only, queue+matching, allocator isolation, false-sharing cost |
| `run_probe.sh` | `probe-ingest-epoll`, `probe-client-free`, `probe-net-pinned` | 3 | attribute residual tail to ingress/client scheduling/network-thread placement |
| `run_workloads.sh` + `run_workload.sh` + `workload_client` | `uniform`, `clustered-book`, `market-like`, `burst`, and `invalid-mix` (2% malformed, 2% duplicate); lower-level script also supports `regime-switch` and custom rates/seed | 3 | realistic arrival and book distributions beyond uniform random; writes under `results/workloads/`, never mixes into `results/raw/` |

Saturation runs use `kind=saturation` and per-rate config labels so they stay out
of the latency/throughput tables. Component and workload results live in separate
directories and summaries.

## 4. Reproduce

Prerequisites: Linux, C++20 compiler, CMake >= 3.16, pthreads, Python 3 standard
library, `taskset`, a TTY. Benchmarks must be built **Release** (default) and must
not run under sanitizers.

Full chain (~16 minutes), core session plus profile workloads:

```bash
./scripts/run_full_benchmark.sh
```

It runs `run_session.sh` first and, only if every phase passes, runs
`run_workloads.sh`, restoring the original power profile on exit. The core session
runs env capture → matrix → allocator experiments → saturation → components →
probes → `analyze.py` → `analyze_components.py`, with thermal telemetry and a
transcript at `results/bench-session-<ts>.log`. Leave the machine idle and avoid
graphical/heavy CPU load during the run. Previous raw data is preserved under
`results/raw-prev-<ts>/`.

Core session only (~13 minutes):

```bash
./scripts/run_session.sh
```

It leaves the power profile at `performance`; restore it when done.

Useful environment overrides: `ME_LAT_RUNS` (10), `ME_LAT_ORDERS` (1010000),
`ME_LAT_RATE` (200000), `ME_THR_RUNS` (5), `ME_THR_ORDERS` (2000000),
`ME_SAT_REPS` (3), `ME_COMPONENT_REPS` (9), `ME_PROBE_REPS` (3),
`ME_CPU_ENGINE` (2), `ME_CPU_CLIENT` (6), `ME_PIN_NET` (0), `ME_SEED` (42).
`run_matrix.sh --force` discards previous raw runs; without it, completed runs are
skipped so an interrupted matrix resumes.

Individual phases:

```bash
scripts/env.sh
scripts/run_matrix.sh
scripts/run_experiments.sh
scripts/run_saturation.sh
scripts/run_components.sh
scripts/run_probe.sh
scripts/analyze.py
scripts/analyze_components.py
```

Profile workloads (~2 minutes for 5 profiles × 3 runs):

```bash
./scripts/run_workloads.sh
```

It runs `uniform`, `clustered-book`, `market-like`, `burst`, and `invalid-mix`
(2% malformed, 2% duplicate) with the standard fixed-rate configuration, preserving
previous workload data under `results/workloads-prev-<ts>/`. `regime-switch` is
still available through the client but currently shares the market-like generator,
so it is not a separate point in the standard suite. For a single profile:

```bash
scripts/run_workload.sh --profile market-like --runs 3 --orders 1010000 --rate 200000
python3 scripts/analyze_workload.py --input results/workloads --recursive
```

Each workload run writes a manifest (seed/generator parameters), server
`runs.csv`, client counters, logs, `summary.md`/CSV, JSON analysis, and SVG plots.

## 5. Outputs

| Path | Contents |
|---|---|
| `results/env.txt`, `results/thermal-*.csv` | environment, power/thermal/frequency conditions |
| `results/raw/<config>/runs.csv`, `run-*.log`, samples | raw per-run server CSV rows, logs, binary samples |
| `results/summary.csv`, `results/summary.md` | all-run + clean-run latency, decomposition, throughput, saturation tables |
| `results/analysis.json` | machine-readable analysis |
| `results/plots/*.svg` | CDF and bar charts |
| `results/components/`, `results/components-summary.md` | micro-benchmark outputs and analysis |
| `results/workloads/` | profile-driven workload runs and combined analysis |
| `results/workloads-prev-<ts>/` | previous workload data preserved by `run_workloads.sh` |
| `docs/benchmark_report.md` | committed report compiled from the latest session |

`results/` is ignored by git; fresh tables in the report are produced only from a
session run in this repository.

## 6. How to read the results

- Compare only runs collected on the same host, power profile, and settings.
  Absolute nanoseconds depend on CPU, kernel, governor, frequency, SMT, and host
  load; ratios and tail ordering are more portable.
- Treat **all-run** and **clean-run** tables together. A config with zero clean
  runs cannot be fairly compared on that host; disclose it.
- Use **arrival vs service** to see where the tail lives. A high arrival share
  means client pacing/TCP/network-thread scheduling; high service share points at
  queue waits, matching, or allocator/book behaviour.
- On saturation, a flat latency region with near-zero full/empty waits is below the
  knee; once waits grow and achieved rate plateaus, the queue is saturated and the
  tail rises.
- Differences that are within run-to-run spread are noise; report the spread.
- Mechanism evidence uses in-process counters (`getrusage`, schedstat, queue
  counters, epoll syscall counts) because `perf`/`strace` may be unavailable.

## 7. Results snapshot

The latest session is compiled in
[`benchmark_report.md`](benchmark_report.md). Key observations from that run:

- At 200k orders/s, the SPSC queue with fast-slab book and pinned engine had the
  best clean tail (p50 25.8 µs, clean p99.9 65.3 µs over 9/10 clean runs). The
  mutex queue was slower at p99.9 and reached only 3.39 M/s unthrottled versus
  5.51 M/s for SPSC, with roughly 167k–170k network-thread voluntary context
  switches per unthrottled mutex run.
- The V1 map/list book dominated service time at the tail (clean p99.9 6.76 ms
  versus 65–88 µs for the fast book) and was about 3× slower in the isolated
  order-book benchmark (11.66 M/s versus 33.71 M/s).
- Heap and slab node allocation were within run-to-run spread end-to-end at
  200k orders/s, while slab was faster in isolation (1.36× alloc, 1.54× free).
  Best-case false-sharing throughput did not favor the padded layout on this
  host (0.86×).
- The saturation sweep placed the mutex knee between 3.2 and 6.4 M/s offered
  (tens of thousands of full waits and multi-millisecond latency at 6.4 M/s),
  while SPSC absorbed 6.4 M/s with zero full waits.
- Arrival (client/TCP/epoll ingress) accounted for roughly 44–55% of clean
  p99.9 on the fast book, and two runs were host-contended before parse. The
  profile workloads sustained the offered rate across all five profiles, with
  `invalid-mix` rejecting malformed and duplicate traffic as counted in their
  manifests.

## 8. Limitations

- One host, one kernel, one compiler; not a hardware or cloud benchmark matrix.
- Governor may remain `powersave` with turbo enabled; clocks vary. `platform_profile`
  is set to `performance`, EPP and thermal state are recorded, but root-level
  governor/turbo/isolation controls and `isolcpus` are not assumed.
- SMT is enabled; pinned threads can share a core with host work.
- `perf`/`strace` may be unavailable (`perf_event_paranoid`), so no hardware PMU
  counters or syscall traces are required.
- The wire protocol represents new orders only; profile workloads cannot generate
  protocol-level cancel/modify events.
- Workload results are separate from the main uniform-order matrix and use their
  own manifests; do not conflate generated invalid/duplicate client counters with
  server parser/matching rejections.
