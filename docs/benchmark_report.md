# Benchmark report

This report is compiled from a benchmark session run in this repository with
`scripts/run_session.sh` on the host and conditions recorded in the session's
`results/env.txt`. Method definitions, clean-run rules, and caveats are in
[`benchmark.md`](benchmark.md).

## Environment

Host, CPU topology, governor, power profile, thermal state, toolchain, and pin
map are captured in `results/env.txt`; the session transcript and thermal
telemetry are written under `results/`.

## Integrated latency matrix

Fixed-rate open-loop runs at 200k orders/s (1,010,000 orders per run, 10k warmup,
10 repetitions per configuration), epoll network backend, fast-slab book.

## Clean-run view

Medians over repetitions with `net_ingest_slow == 0` (no order >1 ms old at network
parse); configurations with no clean runs are disclosed.

## Arrival vs service decomposition

Total latency split into arrival (client send → network parse) and service (parse
→ engine completion), with arrival share of the tail.

## Throughput

Unthrottled runs (2M orders, 5 repetitions) reporting achieved orders/s, engine and
network CPU per order, context switches, kernel operations, and SPSC yields.

## Allocator and book comparison

Fixed-rate and unthrottled comparison of V1 map/list book, fast book with aligned
heap nodes, and fast book with slab nodes at the same offered rate.

## Queue saturation

Fixed offered rates from 50k to 6.4M orders/s plus unthrottled (3 repetitions per
point), reporting achieved rate, latency percentiles, queue full/empty waits, and
engine CPU.

## Scheduling and RT probe

Unpinned vs pinned engine comparisons, migration/run-queue-wait evidence, and the
recorded outcome of the `SCHED_FIFO` capability probe.

## Component micro-benchmarks

No-network floors and isolation runs: order-book matching, pipeline without
network, allocator comparison, and padded vs packed SPSC indices.

## Mechanism probes

Ingress attribution (epoll), unpinned client, and pinned network thread probes.

## Profile-driven workloads

Separate results under `results/workloads/` for uniform, clustered-book,
market-like, burst, regime-switch, and invalid-mix profiles when those runs are
recorded.
