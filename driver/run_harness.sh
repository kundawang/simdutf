#!/usr/bin/env bash
# Run the round-trip harness repeatedly against the same fixed sample and
# verify that every run is independently reproducible: no caching, no
# dependence on call ordering or residue from a previous request.
#
# Outputs land in driver/results/ and are published atomically by the harness
# itself, so a failed run can never overwrite the last complete report.
set -euo pipefail

DRIVER="$(cd "$(dirname "$0")" && pwd)"
RESULTS="$DRIVER/results"
mkdir -p "$RESULTS"

RUNS="${RUNS:-3}"
rc=0

for i in $(seq 1 "$RUNS"); do
  report="$RESULTS/report_run${i}.json"
  set +e
  "$DRIVER/roundtrip_harness" "$report" "run-${i}"
  run_rc=$?
  set -e
  echo "run $i exit=$run_rc -> $report"
  if [ "$run_rc" -ne 0 ]; then
    rc="$run_rc"
  fi
done

# Cross-run stability: all reports must carry COMPLETE and identical failure
# sets (the fixed corpus is deterministic).
python3 -I "$DRIVER/verify_reports.py" "$RESULTS" || rc=$?

exit "$rc"
