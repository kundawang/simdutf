#!/usr/bin/env python3
"""Cross-run verifier for the round-trip reports.

Every report must:
  * be a complete, parseable JSON document (atomic publish worked);
  * carry status COMPLETE with zero failures;
  * cover the same fixed sample set and the same implementations on every run.

Reports from repeated runs are compared pairwise: a difference means the
result depended on caching, call order, or residue from a previous run.
"""
import glob
import json
import os
import sys


def load(path):
    with open(path, "r", encoding="utf-8") as fh:
        return json.load(fh)


def main(results_dir):
    paths = sorted(glob.glob(os.path.join(results_dir, "report_run*.json")))
    if not paths:
        print("VERIFY FAILED: no reports found", file=sys.stderr)
        return 2
    signatures = {}
    overall_ok = True
    for p in paths:
        doc = load(p)  # raises if a half-written file was ever published
        status = doc.get("status")
        failures = doc.get("failures", [])
        if status != "COMPLETE" or failures:
            overall_ok = False
            print(f"VERIFY FAILED: {p} status={status} "
                  f"failures={len(failures)}")
            for f in failures[:10]:
                print("  -", f.get("where"), ":", f.get("detail"))
        sig = {
            "status": status,
            "failure_count": doc.get("failure_count"),
            "failures": failures,
            "implementations": doc.get("impl_names"),
            "sample_checks": doc.get("sample_checks"),
        }
        signatures[p] = sig
    baseline = signatures[paths[0]]
    for p in paths[1:]:
        if signatures[p] != baseline:
            overall_ok = False
            print(f"VERIFY FAILED: {p} differs from {paths[0]} "
                  "(run-to-run instability)")
    if overall_ok:
        print(f"VERIFY COMPLETE: {len(paths)} runs identical, "
              f"status=COMPLETE, "
              f"implementations={baseline['implementations']}, "
              f"sample_checks={baseline['sample_checks']}")
        return 0
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
