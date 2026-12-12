#!/usr/bin/env python3
"""Generate the fixed sample corpus and an independent encoding table.

The expected byte/code-unit sequences are produced solely by Python's own
codec machinery (the "independent encoding table"), never by the code under
test. Output is a single JSON document written atomically (tmp + rename) so
a crashed or failed run can never leave a half-written table behind.
"""
import json
import os
import sys
import tempfile

# Fixed sample set: ASCII, BMP (incl. embedded NUL), non-BMP (4-byte UTF-8 /
# surrogate pair in UTF-16), empty string, and mixed content.
FIXED_SAMPLES = [
    {"id": "ascii_basic", "text": "Hello, World!"},
    {"id": "ascii_empty", "text": ""},
    {"id": "bmp_2byte", "text": "café résumé"},          # U+00E9
    {"id": "bmp_3byte", "text": "中文测试"},            # CJK
    {"id": "embedded_nul", "text": "ab\x00cd\x00ef"},                    # NUL inside
    {"id": "only_nul", "text": "\x00"},
    {"id": "nul_then_nonbmp", "text": "\x00\U0001F600"},
    {"id": "nonbmp_emoji", "text": "\U0001F600\U0001F4A9"},              # 2 astral chars
    {"id": "nonbmp_max", "text": "\U0010FFFF"},                          # highest codepoint
    {"id": "nonbmp_min", "text": "\U00010000"},                          # lowest astral
    {"id": "mixed_all",
     "text": "A\x00é中\U0001F600Z\x00\U0010FFFF"},
    {"id": "nul_boundary_lead", "text": "\x00\U0001F600\x00"},
    {"id": "bmp_surrogate_edge_bmp", "text": "퟿"},            # just outside surrogate range
]


def encode_table(text: str) -> dict:
    utf8 = text.encode("utf-8")
    utf16le = text.encode("utf-16-le")
    utf16be = text.encode("utf-16-be")
    # code units as integers, little-endian host view of the native API
    cu16 = [int.from_bytes(utf16le[i:i + 2], "little")
            for i in range(0, len(utf16le), 2)]
    return {
        "unicode_codepoints": [ord(c) for c in text],
        "utf8_bytes": list(utf8),
        "utf8_len": len(utf8),
        "utf16le_bytes": list(utf16le),
        "utf16be_bytes": list(utf16be),
        "utf16_code_units": cu16,
        "utf16_len": len(cu16),
        # scalar length pre-checks offered by the library
        "scalar_utf16_len_from_utf8": len(cu16),
        "scalar_utf8_len_from_utf16": len(utf8),
    }


def main(out_path: str) -> int:
    corpus = []
    for s in FIXED_SAMPLES:
        entry = {"id": s["id"], **encode_table(s["text"])}
        corpus.append(entry)
    document = {
        "schema": "simdutf-roundtrip-expected/v1",
        "generator": "python3 codec (utf-8, utf-16-le, utf-16-be)",
        "sample_count": len(corpus),
        "samples": corpus,
    }
    out_dir = os.path.dirname(os.path.abspath(out_path))
    fd, tmp_path = tempfile.mkstemp(prefix=".expected.", suffix=".tmp",
                                    dir=out_dir)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as fh:
            json.dump(document, fh, indent=2, ensure_ascii=False)
            fh.write("\n")
            fh.flush()
            os.fsync(fh.fileno())
        os.replace(tmp_path, out_path)
    except BaseException:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass
        raise
    print(f"wrote {len(corpus)} samples -> {out_path}")
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1]))
