#!/usr/bin/env bash
# Run the profile-driven workloads and combine their analysis.
#
# Five distinct profiles run for 3 repetitions each at the standard fixed rate:
#   uniform, clustered-book, market-like, burst, and invalid-mix.
# invalid-mix uses 2% malformed records and 2% duplicate ids.
# Results stay under results/workloads/ and never mix with results/raw/.
set -euo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1

WORKLOAD_OUT=${ME_WORKLOAD_RESULTS:-"$ROOT/results/workloads"}
BUILD_DIR=${BIN:-"$ROOT/build-rel"}
RUNS=${ME_WORKLOAD_RUNS:-3}
TS=$(date +%Y%m%dT%H%M%S)

dirty=$(git status --porcelain -- . ':!results' ':!build*' 2>/dev/null || true)
if [ -n "$dirty" ]; then
  echo "$dirty" >&2
  echo "ABORT: working tree has uncommitted changes; commit them first" >&2
  exit 1
fi

if [ ! -x "$BUILD_DIR/matching_engine" ] || [ ! -x "$BUILD_DIR/workload_client" ]; then
  echo "missing Release binaries in $BUILD_DIR; build first or run ./scripts/run_session.sh" >&2
  exit 1
fi

ORIG_PROFILE=""
if command -v powerprofilesctl >/dev/null 2>&1; then
  ORIG_PROFILE=$(powerprofilesctl get 2>/dev/null || true)
  if ! powerprofilesctl set performance >/dev/null 2>&1; then
    echo "WARNING: could not set performance power profile" >&2
  fi
fi
restore_profile() {
  if [ -n "$ORIG_PROFILE" ]; then
    powerprofilesctl set "$ORIG_PROFILE" >/dev/null 2>&1 || true
  fi
}
trap restore_profile EXIT

if [ -d "$WORKLOAD_OUT" ] && [ -n "$(ls -A "$WORKLOAD_OUT" 2>/dev/null)" ]; then
  mv "$WORKLOAD_OUT" "${WORKLOAD_OUT%/}-prev-$TS"
  echo "previous workload data -> ${WORKLOAD_OUT%/}-prev-$TS"
fi
mkdir -p "$WORKLOAD_OUT"

export RESULTS="$WORKLOAD_OUT"
export BIN="$BUILD_DIR"
export ME_WORKLOAD_TIMESTAMP="$TS"

echo "=== profile workloads $TS ==="
for profile in uniform clustered-book market-like burst; do
  echo
  echo "== profile: $profile ($RUNS runs)"
  "$ROOT/scripts/run_workload.sh" --profile "$profile" --runs "$RUNS"
done

echo
echo "== profile: invalid-mix ($RUNS runs, 2% invalid, 2% duplicate)"
"$ROOT/scripts/run_workload.sh" --profile invalid-mix --runs "$RUNS" \
  --invalid-rate 0.02 --duplicate-rate 0.02

echo
python3 "$ROOT/scripts/analyze_workload.py" --input "$WORKLOAD_OUT" --recursive
echo "workload summary: $WORKLOAD_OUT/summary.md"
