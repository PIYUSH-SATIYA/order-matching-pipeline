#!/usr/bin/env bash
# One-command benchmark run: core session, then profile-driven workloads.
#
# Runs ./scripts/run_session.sh first; only if every phase passes does it run
# ./scripts/run_workloads.sh. The original power profile is restored on exit.
set -uo pipefail

ROOT=$(cd "$(dirname "$0")/.." && pwd)
cd "$ROOT" || exit 1

ORIG_PROFILE=""
if command -v powerprofilesctl >/dev/null 2>&1; then
  ORIG_PROFILE=$(powerprofilesctl get 2>/dev/null || true)
fi
restore_profile() {
  if [ -n "$ORIG_PROFILE" ]; then
    powerprofilesctl set "$ORIG_PROFILE" >/dev/null 2>&1 || true
  fi
}
trap restore_profile EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

echo "=== full benchmark run $(date +%Y%m%dT%H%M%S) ==="
echo "repo=$ROOT"

"$ROOT/scripts/run_session.sh"
rc=$?
if [ "$rc" -ne 0 ]; then
  echo "core session failed (rc=$rc); skipping workloads" >&2
  exit "$rc"
fi

echo
echo "Core session passed. Waiting 10s before profile workloads."
sleep 10

"$ROOT/scripts/run_workloads.sh"
rc=$?
if [ "$rc" -ne 0 ]; then
  echo "profile workloads failed (rc=$rc)" >&2
  exit "$rc"
fi

latest_log=$(ls -t "$ROOT"/results/bench-session-*.log 2>/dev/null | head -1 || true)
echo
echo "full benchmark complete"
echo "core summary:      results/summary.md"
echo "core transcript:   ${latest_log:-results/bench-session-*.log}"
echo "workload summary:  results/workloads/summary.md"
