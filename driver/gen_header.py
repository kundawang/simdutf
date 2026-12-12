#!/usr/bin/env python3
"""Emit the independent encoding table as a compilable C++ header.

The C++ harness includes this generated header instead of parsing JSON, so the
expected byte/code-unit sequences stay a single source of truth (the Python
codec table). Regeneration is deterministic and part of every run.
"""
import json
import os
import sys
import tempfile


def cpp_bytes(values):
    return "{" + ",".join(str(v) for v in values) + "}"


def main(table_path, out_path):
    with open(table_path, "r", encoding="utf-8") as fh:
        doc = json.load(fh)
    lines = [
        "// GENERATED FILE - do not edit. Regenerate with gen_header.py.",
        "#ifndef ROUNDTRIP_EXPECTED_TABLE_H",
        "#define ROUNDTRIP_EXPECTED_TABLE_H",
        "#include <cstddef>",
        "#include <cstdint>",
        "namespace rt_expected {",
        "struct sample {",
        "  const char *id;",
        "  const uint8_t *utf8_bytes;",
        "  size_t utf8_len;",
        "  const uint16_t *utf16_code_units;",
        "  size_t utf16_len;",
        "  const uint8_t *utf16le_bytes;",
        "  const uint8_t *utf16be_bytes;",
        "  size_t utf16_byte_len;",
        "};",
    ]
    for s in doc["samples"]:
        sid = s["id"]
        lines.append(
            f"static const uint8_t utf8_{sid}[] = {cpp_bytes(s['utf8_bytes'])};")
        lines.append(
            f"static const uint16_t u16_{sid}[] = "
            f"{{{','.join(str(v) for v in s['utf16_code_units'])}}};")
        lines.append(
            f"static const uint8_t u16le_{sid}[] = "
            f"{cpp_bytes(s['utf16le_bytes'])};")
        lines.append(
            f"static const uint8_t u16be_{sid}[] = "
            f"{cpp_bytes(s['utf16be_bytes'])};")
    lines.append(f"static const sample samples[] = {{")
    for s in doc["samples"]:
        sid = s["id"]
        lines.append(
            f'  {{"{sid}", utf8_{sid}, {s["utf8_len"]}, u16_{sid}, '
            f'{s["utf16_len"]}, u16le_{sid}, u16be_{sid}, '
            f'{s["utf16_len"] * 2}}},')
    lines.append("};")
    lines.append(
        f"static const size_t sample_count = {len(doc['samples'])};")
    lines.append("} // namespace rt_expected")
    lines.append("#endif")
    content = "\n".join(lines) + "\n"

    out_dir = os.path.dirname(os.path.abspath(out_path))
    fd, tmp = tempfile.mkstemp(prefix=".table.", suffix=".tmp", dir=out_dir)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as fh:
            fh.write(content)
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp, out_path)
    except BaseException:
        try:
            os.unlink(tmp)
        except OSError:
            pass
        raise
    print(f"wrote header -> {out_path} ({len(doc['samples'])} samples)")


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
