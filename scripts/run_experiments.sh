#!/usr/bin/env bash
# Component experiments not covered by the integrated matrix:
#   * allocator isolation: fast-slab vs fast-heap vs v1 (map/list book)
#
# Queue, scheduling (default/pin) and network comparisons come from run_matrix.sh.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
RESULTS=${RESULTS:-"$ROOT/results"}
BIN=${BIN:-"$ROOT/build-rel"}
LAT_RUNS=${ME_LAT_RUNS:-10}
LAT_ORDERS=${ME_LAT_ORDERS:-1010000}
LAT_RATE=${ME_LAT_RATE:-200000}
THR_RUNS=${ME_THR_RUNS:-5}
THR_ORDERS=${ME_THR_ORDERS:-2000000}

mkdir -p "$RESULTS"

run_kind() {
  local config=$1 book=$2 kind=$3 runs=$4 orders=$5 rate=$6
  local csv="$RESULTS/raw/$config/runs.csv"
  for ((r = 1; r <= runs; ++r)); do
    if [ -f "$csv" ] && awk -F, -v c="$config" -v k="$kind" -v r="$r" \
        '$1==c && $3==k && $2==r {f=1} END{exit !f}' "$csv"; then
      echo "== $config [$kind] run $r already present, skipping"
      continue
    fi
    local samples=""
    if [ "$kind" = "latency" ] && [ "$r" -eq 1 ]; then
      samples="$RESULTS/raw/$config/samples-run1.bin"
    fi
    echo "== $config [$kind] run $r/$runs"
    "$ROOT/scripts/run_one.sh" "$config" spsc "$book" epoll pin \
      "$kind" "$r" "$orders" "$rate" "$samples"
  done
}

for book in fast-slab fast-heap v1; do
  config="alloc-$book"
  run_kind "$config" "$book" latency "$LAT_RUNS" "$LAT_ORDERS" "$LAT_RATE"
  run_kind "$config" "$book" throughput "$THR_RUNS" "$THR_ORDERS" 0
done

echo "component experiments complete: $RESULTS/raw"
