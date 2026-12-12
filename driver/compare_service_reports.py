#!/usr/bin/env python3
"""Compare two service-level acceptance reports for run-to-run stability."""
import json
import sys


def load(path):
    with open(path, "r", encoding="utf-8") as fh:
        return json.load(fh)


def main(a_path, b_path):
    a = load(a_path)
    b = load(b_path)
    ok = True
    for key in ("status", "failure_count", "failures", "implementations",
                "sample_checks"):
        if a.get(key) != b.get(key):
            print(f"FAIL: {key} differs: {a.get(key)!r} vs {b.get(key)!r}")
            ok = False
    if a.get("status") != "COMPLETE" or a.get("failure_count") != 0:
        print("FAIL: reports are not COMPLETE with zero failures")
        ok = False
    if ok:
        print(f"SERVICE STABILITY COMPLETE: {a_path} == {b_path}, "
              f"status=COMPLETE, checks={a.get('sample_checks')}")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1], sys.argv[2]))
