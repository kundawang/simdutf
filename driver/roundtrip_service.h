// Round-trip service built on simdutf.
//
// This component gives the two low-level conversion entry points a single
// lifecycle so callers get a semantically consistent UTF-8 <-> UTF-16 round
// trip with locatable status and no half-published output:
//
//   * plan_*()     - ordinary length pre-checks, unchanged from simdutf;
//   * forward()/
//     reverse()    - stateless one-way conversion wrappers (compatibility
//                    entry points, no retained state between calls);
//   * roundtrip()  - validates and runs both legs; output is committed only
//                    when the whole trip completes. Any malformed input stops
//                    at a complete scalar boundary and returns a locatable
//                    STOPPED result without touching previously published
//                    output;
//   * publish_*()  - atomic file publication (tmp + fsync + rename), so a
//                    failed or stopped run can never overwrite the last
//                    complete document.
//
// The service keeps no mutable per-request state: every call allocates fresh
// buffers and starts at offset zero, so retries and subsequent inputs never
// depend on cached data, call ordering, or residue from a previous request.
#ifndef ROUNDTRIP_SERVICE_H
#define ROUNDTRIP_SERVICE_H

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "simdutf.h"

namespace rtservice {

enum class state : unsigned char {
  COMPLETE, // every byte made the round trip and matched the source
  STOPPED,  // malformed input; conversion stopped at error_position
  FAILED    // service/IO failure unrelated to input encoding
};

const char *state_name(state s) noexcept;

struct outcome {
  state status = state::FAILED;
  simdutf::error_code error = simdutf::error_code::OTHER;
  size_t error_position = 0;   // locatable input offset when not COMPLETE
  size_t utf16_code_units = 0; // forward-leg length (valid when COMPLETE)
  size_t utf8_bytes = 0;       // final UTF-8 length (valid when COMPLETE)
  std::vector<uint8_t> utf8;   // committed round-trip output; empty unless
                               // the whole trip COMPLETE
};

// Ordinary length pre-checks (compatibility wrappers).
size_t plan_utf16_len(const uint8_t *utf8, size_t len) noexcept;
size_t plan_utf8_len(const char16_t *utf16, size_t units) noexcept;

// Stateless one-way conversions. Returns code units/bytes written, 0 on
// invalid input. Each call writes from the start of its output buffer.
size_t forward(const uint8_t *utf8, size_t len,
               char16_t *utf16_out) noexcept;
size_t reverse(const char16_t *utf16, size_t units,
               uint8_t *utf8_out) noexcept;

// Full round trip with explicit lifecycle. Never throws: allocation or
// service errors come back as FAILED, malformed input as STOPPED.
outcome roundtrip(const uint8_t *utf8, size_t len) noexcept;

// Atomically publish a complete document: write <path>.tmp, fsync, rename.
// The previous file at <path> remains byte-intact until the rename succeeds.
// Returns false (and leaves any existing file untouched) on IO failure.
bool publish_atomic(const std::string &path,
                    const std::string &content) noexcept;

} // namespace rtservice

#endif
