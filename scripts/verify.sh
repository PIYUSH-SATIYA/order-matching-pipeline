#!/usr/bin/env bash
# Full verification: Release + ASan + TSan + deterministic epoll checksum check.
# The end-to-end check runs three configurations over epoll with the same seed
# and compares trades, traded quantity, and traded notional across them.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT"
JOBS=$(nproc)
TMP=${TMPDIR:-/tmp}/me-verify
mkdir -p "$TMP"

echo "== Release build"
cmake -S . -B build-verify -DCMAKE_BUILD_TYPE=Release >/dev/null
cmake --build build-verify -j"$JOBS" >/dev/null
ctest --test-dir build-verify --output-on-failure

echo "== ASan/UBSan build"
cmake -S . -B build-verify-asan -DENABLE_SANITIZERS=ON >/dev/null
cmake --build build-verify-asan -j"$JOBS" >/dev/null
ctest --test-dir build-verify-asan --output-on-failure

echo "== TSan build (ring buffers only: the rest has no shared mutable state)"
cmake -S . -B build-verify-tsan -DENABLE_TSAN=ON >/dev/null
cmake --build build-verify-tsan -j"$JOBS" --target ring_buffer_test spsc_ring_buffer_test >/dev/null
ctest --test-dir build-verify-tsan -R 'ring_buffer_test|spsc_ring_buffer_test' --output-on-failure

echo "== end-to-end epoll checksum"
run_e2e() {
  local name=$1 queue=$2 book=$3 port=$4
  local csv="$TMP/$name.csv"
  rm -f "$csv"
  timeout 60 ./build-verify/matching_engine --port "$port" --queue "$queue" \
    --book "$book" --net epoll --sched default --warmup 1000 \
    --stats "$csv" --config "$name" --run 1 --kind latency \
    --exit-on-disconnect >"$TMP/$name.log" 2>&1 &
  local pid=$!
  timeout 60 ./build-verify/load_client 127.0.0.1 "$port" 50000 42 0 \
    >"$TMP/$name.client.log" 2>&1
  wait "$pid"
  tail -3 "$TMP/$name.log"
}

run_e2e spsc-fast-slab spsc fast-slab 9601
run_e2e spsc-fast-heap spsc fast-heap 9602
run_e2e mutex-v1 mutex v1 9603

read -r base_trades base_qty base_notional < <(
  awk -F, 'NR==2{print $8,$26,$27}' "$TMP/spsc-fast-slab.csv"
)
for name in spsc-fast-heap mutex-v1; do
  read -r trades qty notional < <(
    awk -F, 'NR==2{print $8,$26,$27}' "$TMP/$name.csv"
  )
  if [ "$trades" != "$base_trades" ] || [ "$qty" != "$base_qty" ] || \
      [ "$notional" != "$base_notional" ]; then
    echo "checksum FAILED: spsc-fast-slab=($base_trades,$base_qty,$base_notional) $name=($trades,$qty,$notional)" >&2
    exit 1
  fi
done
if [ -z "${base_trades:-}" ] || [ "$base_trades" -le 0 ]; then
  echo "checksum FAILED: no trades recorded" >&2
  exit 1
fi
# Fixed input (50000 orders, seed 42): the matching result is deterministic.
if [ "$base_trades" != "39101" ] || [ "$base_qty" != "996046" ] || \
    [ "$base_notional" != "9960376773" ]; then
  echo "checksum FAILED: expected trades=39101 qty=996046 notional=9960376773, got ($base_trades,$base_qty,$base_notional)" >&2
  exit 1
fi
echo "checksum OK: trades=$base_trades qty=$base_qty notional=$base_notional"
echo "verification complete"
