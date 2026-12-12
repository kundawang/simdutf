#!/usr/bin/env bash
# Build the round-trip service and its verification harnesses against the
# already-built simdutf static library.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
DRIVER="$ROOT/driver"
BUILD="$ROOT/build"

# 1. regenerate the independent table and the C++ header (deterministic)
python3 -I "$DRIVER/generate_expected.py" "$DRIVER/expected/table.json"
python3 -I "$DRIVER/gen_header.py" "$DRIVER/expected/table.json" \
    "$DRIVER/expected_table.h"

CXX="${CXX:-g++}"
WARN="-std=c++17 -O2 -g -Wall -Wextra -Werror"
INCS="-I$ROOT/include -I$DRIVER"
LIB="$BUILD/src/libsimdutf.a"

"$CXX" $WARN $INCS "$DRIVER/roundtrip_harness.cpp" "$LIB" \
    -o "$DRIVER/roundtrip_harness"

"$CXX" $WARN $INCS "$DRIVER/roundtrip_service.cpp" \
    "$DRIVER/service_harness.cpp" "$LIB" \
    -o "$DRIVER/service_harness"

"$CXX" $WARN $INCS "$DRIVER/diff_probe.cpp" "$LIB" \
    -o "$DRIVER/diff_probe"

"$CXX" $WARN $INCS "$DRIVER/diff_probe2.cpp" "$LIB" \
    -o "$DRIVER/diff_probe2"

"$CXX" $WARN $INCS "$DRIVER/roundtrip_service.cpp" \
    "$DRIVER/lifecycle_demo.cpp" "$LIB" \
    -o "$DRIVER/lifecycle_demo"

"$CXX" $WARN $INCS "$DRIVER/boundary_dumper.cpp" "$LIB" \
    -o "$DRIVER/boundary_dumper"

echo "built roundtrip_harness, service_harness, lifecycle_demo, boundary_dumper, diff_probe, diff_probe2"
