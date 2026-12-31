# Benchmark method

This document defines how the project is measured, the question each experiment
answers, why the measurement design is valid, and how to read the numbers without
over-claiming. Detailed tables from the latest session live in
[`benchmark_report.md`](benchmark_report.md).

## Benchmarking approach

The suite follows a question-first loop: state the question, fix the variables
that are not under study, change one mechanism or workload dimension, define what
evidence would distinguish the competing explanations, then present figures,
interpretation, and the next question. This is the reasoning structure used to
design and present the experiments; it is not a claim that hypotheses were
formally pre-registered.

The report repeats this structure at the start and end of each section so the
reader can connect each table back to the question it answers.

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

## 3. Questions, measurement design, and evidence signals

Each subsection states the question, the controlled comparison, why it isolates
the mechanism, and what pattern would support which reading. The measured numbers
are in the corresponding sections of
[`benchmark_report.md`](benchmark_report.md).

### Q1. Where does end-to-end latency go?

**Design:** record total, arrival, and service timestamps for every order, then
split p50 and p99.9 by component; compare all runs with clean runs.

**Why valid:** the same order carries all three timestamps, so the components add
without cross-run calibration. Separating clean runs removes host ingress delays
that occur before the engine can act.

**Evidence signal:** if service dominates the tail, matching/queue/book work is
the cause; if arrival dominates, client pacing, loopback, or network-thread
scheduling is the cause. If clean and all-run views differ sharply, host
contamination is material and must be disclosed.

### Q2. What changes the integrated tail at fixed offered load?

**Design:** 4-configuration matrix: queue `{mutex, spsc}` × scheduling
`{default, pin}`, fixed fast-slab book and epoll backend, open-loop 200k
orders/s, 10 repetitions each.

**Why valid:** fixed offered rate and identical book/network isolate the queue and
placement choices; open-loop pacing prevents a slow configuration from hiding its
own latency by reducing load; 10 repetitions expose spread.

**Evidence signal:** a mechanism matters when its clean p99.9 lies outside the
other configurations' run-to-run range and is accompanied by matching mechanism
counters (queue waits, context switches, run-queue wait), not just one noisy run.

### Q3. Why does the V1 book have a multi-millisecond tail?

**Design:** compare books `v1`, `fast-heap`, `fast-slab` in the integrated matrix;
run `bench_order_book` (matching only, no queue/network) and `bench_pipeline`
(queue + matching, no network).

**Why valid:** the component floors remove network and OS scheduling, while the
integrated run keeps the same workload semantics; agreement between the two
localises the cost to book matching rather than transport.

**Evidence signal:** the V1 integrated p99.9 should be far above the fast variants,
with service—not arrival—dominating the split; the isolated book and pipeline
should reproduce the multi-millisecond tail, and all books must return identical
trades/checksums.

### Q4. Does thread pinning help, and what scheduling evidence explains it?

**Design:** compare `default` vs `pin` in the matrix; record engine run-queue wait,
involuntary context switches, and migrations; run ingress probes
(`probe-client-free`, `probe-ingest-epoll`, `probe-net-pinned`).

**Why valid:** pinning changes only CPU placement, while the client is already
pinned away from the engine; run-queue and probe counters distinguish engine
scheduling delay from network-thread placement and client/loopback delay.

**Evidence signal:** lower clean tail plus lower run-queue wait supports a
scheduling benefit; a prior-dominant arrival share and probe results indicate how
much tail remains outside the engine.

### Q5. What is the throughput ceiling and what does the queue cost?

**Design:** unthrottled 2M-order runs for the same 4 matrix configurations plus
the allocator alternatives, 5 repetitions each; report orders/s, CPU/order,
context switches, kernel ops, SPSC yields.

**Why valid:** removing pacing exposes capacity limits; CPU-per-order and context
switch counters show whether the limit is compute or synchronisation overhead.

**Evidence signal:** SPSC should reach higher throughput with few voluntary
switches; mutex should show sleep/wake-up traffic (network-thread voluntary
switches) and a lower plateau.

### Q6. Where does each queue stop absorbing load?

**Design:** saturation sweep over offered rates 50k, 100k, 200k, 400k, 800k,
1.6M, 3.2M, 6.4M orders/s plus unthrottled, 3 repetitions per point, fixed
fast-slab/pinned/epoll.

**Why valid:** open-loop offered rate is fixed by the client, so once service
saturates, achieved rate plateaus and queue `full_waits` grow; latency alone would
not distinguish a fast queue from a saturated one.

**Evidence signal:** below the knee, achieved rate tracks offered rate with
near-zero full waits; above it, achieved rate plateaus, full waits and latency
rise sharply.

### Q7. Do isolated micro-benchmark wins reach end-to-end results?

**Design:** compare allocator isolation (`bench_allocator`, 64-byte nodes) with
integrated `fast-heap` vs `fast-slab`; compare padded vs packed SPSC indices in
`bench_false_sharing`.

**Why valid:** the isolated runs isolate allocation/layout costs without network
or queue noise; the integrated A/B checks whether that difference survives the
full pipeline.

**Evidence signal:** an isolated gain is real only if it exceeds the integrated
run-to-run spread; false-sharing best-case throughput is used because host
preemption can only subtract throughput from spin-waiting trials.

### Q8. Does behaviour hold across order-flow shapes and malformed input?

**Design:** five workload profiles at the standard fixed rate, 3 repetitions each,
separate under `results/workloads/`: `uniform`, `clustered-book`, `market-like`,
`burst`, and `invalid-mix` (2% malformed, 2% duplicate IDs).

**Why valid:** each profile changes price clustering, side imbalance, volatility,
regime structure, or malformed traffic while keeping the wire format, server, and
offered rate fixed; manifests record the generator counters separately from
server parser/rejection counts. All profiles vary **order mix**; client pacing
remains fixed-rate, so `burst` is a burst of order characteristics, not bursty
inter-arrival timing.

| Profile | Generator behaviour | What it stresses / why included |
|---|---|---|
| `uniform` | Balanced sides; offsets normally distributed around the touch; no regime changes | Baseline order mix without clustering or imbalance |
| `clustered-book` | 70% of offsets near the touch, 22% at 3× spread, 8% at 10× spread; narrower spread | Concentrated price levels, longer FIFO queues, hot book/allocator paths |
| `market-like` | 10k-order regimes cycle through balanced, buy-heavy (0.68), high-volatility (tighter spread, larger sizes, price drift), sell-heavy (0.32) | Side imbalance, drifting prices, mixed order sizes, changing book shapes |
| `burst` | 20k-order cycle: 15k calm then 5k with buy skew, tighter spread, larger sizes | Short bursts of heavier/imbalanced order characteristics at fixed arrival rate |
| `invalid-mix` | `market-like` generator plus 2% malformed records (zero id, bad side, zero quantity) and 2% duplicate IDs | Parser rejection, duplicate rejection, and valid-throughput accounting under mixed traffic |

**Evidence signal:** valid profiles should sustain the offered rate without queue
saturation; profile shape should change tail latency without changing correctness.
`invalid-mix` must show parser-invalid and duplicate counts matching the manifest,
with invalid records not entering the book.

### Q9. Can the comparison be trusted?

**Design:** compare trade count, traded quantity, and traded notional across all
configurations for identical seeds; verify deterministic checksums in
`scripts/verify.sh`; disclose contaminated runs and flagged p99.9 outliers.

**Why valid:** checksum equality catches semantic divergence between books,
queues, allocators, and scheduling modes; the clean-run rule keeps host delay
visible instead of deleting inconvenient runs.

**Evidence signal:** exactly one checksum per seeded run shape across all configs;
disclosed runs explain any large tail without changing the recorded totals.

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
previous workload data under `results/workloads-prev-<ts>/`. For a single profile:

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
- Read **all-run** and **clean-run** tables together. A config with zero clean
  runs cannot be fairly compared on that host; disclose it.
- Use **arrival vs service** to see where the tail lives. A high arrival share
  means client pacing/TCP/network-thread scheduling; high service share points at
  queue waits, matching, or allocator/book behaviour.
- On saturation, a flat latency region with near-zero full/empty waits is below the
  knee; once waits grow and achieved rate plateaus, the queue is saturated and the
  tail rises.
- Do not treat an isolated micro-benchmark win as an end-to-end win unless it
  exceeds integrated run-to-run spread.
- Differences within run-to-run spread are noise; report the spread.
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
  protocol-level cancel/modify events, and workload `burst` varies order
  characteristics rather than arrival pacing.
- Workload results are separate from the main uniform-order matrix and use their
  own manifests; do not conflate generated invalid/duplicate client counters with
  server parser/matching rejections.
