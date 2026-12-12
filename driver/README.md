# UTF-8 ↔ UTF-16 round-trip verification

This directory delivers a semantically consistent round trip between UTF-8 and
UTF-16 on top of simdutf, plus the verification harness for the two acceptance
gates. Nothing under `src/` or `include/` in the library is modified: the
lifecycle guarantees are provided by the service layer here.

## What is delivered

| File | Role |
| --- | --- |
| `roundtrip_service.h` / `.cpp` | The round-trip service: length pre-checks, stateless one-way `forward()`/`reverse()` entry points, a full `roundtrip()` with explicit lifecycle, and atomic publication. |
| `generate_expected.py` | Builds the **independent encoding table** from Python's own codecs (UTF-8, UTF-16-LE, UTF-16-BE). Fixed samples cover ASCII, BMP (2/3-byte), non-BMP (4-byte / surrogate pair), the empty string, lone and embedded NULs, and mixed content. |
| `gen_header.py` | Renders that table as a deterministic C++ header (`expected_table.h`) consumed by the harnesses. |
| `roundtrip_harness.cpp` | Gate-1/Gate-2 checks through the simdutf API on every runtime implementation (native/LE/BE, valid/with-errors, length pre-checks, bounded safe resume, invalid-then-retry, repeatability, clean buffer boundaries). |
| `service_harness.cpp` | Same gates through the service API, including failure-keeps-prior-output. |
| `lifecycle_demo.cpp` | Drives and prints the COMPLETE / STOPPED / FAILED transitions and asserts each invariant. |
| `boundary_dumper.cpp` + `boundary_oracle.py` | 1832 boundary-sweep inputs (every length 1..256, astral pairs at every block offset) compared against the independent Python codec, per implementation. |
| `diff_probe.cpp`, `diff_probe2.cpp` | Large randomized differential probes (valid + malformed, both directions, replacement/safe variants) against the fallback reference. |
| `verify_reports.py`, `compare_service_reports.py` | Cross-run stability verifiers. |
| `acceptance.sh` | One-command, from-scratch acceptance pipeline. |

## Status lifecycle

`rtservice::outcome::status` is one of:

- **COMPLETE** — both legs finished and the returned bytes equal the source
  byte-for-byte (embedded NULs included); the output is committed only here.
- **STOPPED** — malformed input; conversion stopped at a complete scalar
  boundary with a locatable `error_position`. No output buffer is published and
  the previously published document is left byte-intact.
- **FAILED** — service/IO failure (allocation, length disagreement, unwritable
  publication). Publication uses `tmp + fsync + rename`, so a failed publish
  never overwrites the last complete document.

The service holds no per-request mutable state: every call allocates fresh
buffers starting at offset zero, so retries and the next input never depend on
cached data, call ordering, or residue from a previous request.

The ordinary length pre-checks (`utf16_length_from_utf8`,
`utf8_length_from_utf16`) and one-way conversion entry points are wrapped
unchanged for compatibility.

## Running

```sh
./acceptance.sh            # full pipeline (rebuild + all gates)
RUNS=5 ./acceptance.sh     # more repeated fixed-sample runs
```

Exit codes: `0` all gates COMPLETE, `1` a check failed, `2` harness usage/IO
setup error, `3` atomic publication failure. JSON reports are written
atomically under `results/`.

## Result

All gates pass on the four runtime implementations available on this host
(`icelake`, `haswell`, `westmere`, `fallback`), the upstream `ctest` suite
(88 tests) passes, and >220k randomized plus 1832×4 boundary cases match the
independent Python codec table with no mismatches.
