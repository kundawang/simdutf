#!/usr/bin/env python3
"""Independent oracle for SIMD block-boundary round trips.

Generates boundary-sweep inputs (every length 1..256) for several code-point
patterns, asks the C++ dumper to run them through simdutf on every runtime
implementation, and then checks each result against Python's own codecs. The
expected sequences here are computed independently of simdutf, so agreement is
not merely implementation-vs-implementation.

Patterns deliberately stress:
  * astral pairs crossing the 31/32-code-unit AVX-512 UTF-16 blocks;
  * 3-byte BMP chars crossing 64-byte UTF-8 blocks;
  * 2-byte and ASCII/NUL runs;
  * astral pairs placed at every offset inside a block.
"""
import json
import os
import subprocess
import sys
import tempfile

MAX_LEN = 256
DRIVER = os.path.dirname(os.path.abspath(__file__))


def build_cases():
    cases = []
    # homogeneous runs at every length
    patterns = {
        "astral": [0x1F600],
        "astral_max": [0x10FFFF],
        "bmp3": [0x4E2D],          # 3-byte CJK
        "bmp2": [0x00E9],          # 2-byte
        "ascii": [0x41],
        "nul": [0x0000],
        "mixed": [0x41, 0x00E9, 0x4E2D, 0x1F600, 0x0000, 0x10FFFF],
    }
    for name, base in patterns.items():
        for length in range(1, MAX_LEN + 1):
            cps = [base[k % len(base)] for k in range(length)]
            cases.append({"id": f"{name}-len{length}", "codepoints": cps})

    # astral pair at every offset inside a 40-CU ASCII window to force pairs
    # across every 31/32 boundary position
    for offset in range(0, 40):
        cps = [0x41] * offset + [0x1F600] + [0x42] * (40 - offset)
        cases.append({"id": f"pair-offset{offset}", "codepoints": cps})
    return cases


def expected(cps):
    text = "".join(chr(c) for c in cps)
    u8 = list(text.encode("utf-8"))
    u16le = text.encode("utf-16-le")
    u16 = [int.from_bytes(u16le[i:i + 2], "little")
           for i in range(0, len(u16le), 2)]
    return u8, u16


def main(impls):
    cases = build_cases()
    failures = []
    for impl in impls:
        with tempfile.TemporaryDirectory(dir=DRIVER) as tmp:
            case_path = os.path.join(tmp, "cases.json")
            result_path = os.path.join(tmp, "results.json")
            with open(case_path, "w", encoding="utf-8") as fh:
                json.dump({"impl": impl, "cases": cases}, fh)
            subprocess.run(
                [os.path.join(DRIVER, "boundary_dumper"), case_path,
                 result_path],
                check=True)
            with open(result_path, "r", encoding="utf-8") as fh:
                got = json.load(fh)

        by_id = {r["id"]: r for r in got["results"]}
        if len(by_id) != len(cases):
            failures.append(f"{impl}: case count {len(by_id)} != {len(cases)}")
            continue
        for c in cases:
            r = by_id[c["id"]]
            if r["status"] != "OK":
                failures.append(f'{impl}/{c["id"]}: status {r["status"]}')
                continue
            exp_u8, exp_u16 = expected(c["codepoints"])
            if r["u16"] != exp_u16:
                failures.append(f'{impl}/{c["id"]}: u16 mismatch')
            if r["plan16"] != len(exp_u16):
                failures.append(f'{impl}/{c["id"]}: plan16 mismatch')
            if r["u8_back"] != exp_u8:
                failures.append(f'{impl}/{c["id"]}: u8 round-trip mismatch')
            if r["plan8"] != len(exp_u8):
                failures.append(f'{impl}/{c["id"]}: plan8 mismatch')
        print(f"{impl}: checked {len(cases)} boundary cases, "
              f"{sum(1 for c in cases if by_id[c['id']]['status'] == 'OK')} OK")

    if failures:
        print("ORACLE FAILED:")
        for f in failures[:30]:
            print("  -", f)
        return 1
    print(f"ORACLE COMPLETE: {len(cases)} cases x {len(impls)} impls match "
          "the independent Python codec table")
    return 0


if __name__ == "__main__":
    impls = sys.argv[1:] or ["icelake", "haswell", "westmere", "fallback"]
    sys.exit(main(impls))
