#!/usr/bin/env bash
# Top-level acceptance entry point.
#
# Reproduces the entire verification from scratch with no dependence on cached
# state or call ordering:
#   0. (re)builds simdutf and every harness;
#   1. regenerates the independent Python-codec encoding table;
#   2. runs the fixed-sample round-trip harness RUNS times and cross-checks
#      the reports are byte-stable and COMPLETE;
#   3. runs the service-level acceptance harness;
#   4. runs the explicit COMPLETE/STOPPED/FAILED lifecycle demonstration;
#   5. runs the large differential probes against the fallback reference.
#
# Every JSON document is atomically published; a failure never overwrites the
# last complete report. Exit status is locatable: 0 COMPLETE, 1 a check
# failure, 3 a harness/IO failure.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DRIVER="$ROOT/driver"
RESULTS="$DRIVER/results"
BUILD="$ROOT/build"
RUNS="${RUNS:-3}"

mkdir -p "$RESULTS"
echo "### 0. building simdutf and harnesses"
cmake -S "$ROOT" -B "$BUILD" -G Ninja -DCMAKE_BUILD_TYPE=Debug \
      -DSIMDUTF_TESTS=OFF -DSIMDUTF_BENCHMARKS=OFF >/dev/null
cmake --build "$BUILD" -j"$(nproc)" >/dev/null
"$DRIVER/build_harness.sh"

echo "### 1. fixed-sample round-trip harness, $RUNS repeated runs"
for i in $(seq 1 "$RUNS"); do
  "$DRIVER/roundtrip_harness" \
      "$RESULTS/report_run${i}.json" "accept-run-${i}"
done
python3 -I "$DRIVER/verify_reports.py" "$RESULTS"

echo "### 2. service-level acceptance harness (repeated twice)"
"$DRIVER/service_harness" "$RESULTS/service_report_a.json" "svc-a"
"$DRIVER/service_harness" "$RESULTS/service_report_b.json" "svc-b"
python3 -I "$DRIVER/compare_service_reports.py" \
    "$RESULTS/service_report_a.json" "$RESULTS/service_report_b.json"

echo "### 3. explicit COMPLETE/STOPPED/FAILED lifecycle demonstration"
"$DRIVER/lifecycle_demo" "$RESULTS/lifecycle_demo.json"

echo "### 4. large differential probes (fallback reference)"
"$DRIVER/diff_probe"
"$DRIVER/diff_probe2"

echo "### 5. independent Python oracle over SIMD block boundaries"
python3 -I "$DRIVER/boundary_oracle.py"

echo
echo "ACCEPTANCE COMPLETE: all gates passed; reports in $RESULTS"
