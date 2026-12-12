#ifndef SIMDUTF_UTF8_STREAMING_VALIDATOR_H
#define SIMDUTF_UTF8_STREAMING_VALIDATOR_H

#include <cstring>

#include "simdutf/common_defs.h"
#include "simdutf/error.h"

namespace simdutf {
namespace scalar {
namespace utf8_streaming {

// Bounded, resumable UTF-8 validator for chunked input.
//
// A whole-buffer validator (validate, validate_with_errors) only works when
// every byte of the input is available at once. Feeding it one chunk at a
// time would require buffering the whole stream somewhere, so peak memory
// grows linearly with the input: a 1 MiB message costs 1 MiB of scratch even
// though a UTF-8 code point is at most four bytes long. This validator keeps
// only the state of the single multibyte sequence that straddles a chunk
// boundary (at most three bytes worth of progress), which bounds the
// uncommitted state to a handful of bytes regardless of the total stream
// length.
//
// The validator is a small value type with no dynamic allocation: it is safe
// to keep on the stack, copy, move, reset and reuse across independent
// streams. Every result is determined solely by the bytes fed through the
// current instance; no global or cached state is consulted, so the same fixed
// sample yields the same outcome on every run, in any call order, interleaved
// with other instances.
//
// State machine. The CHECK_*/EXPECT_* states defer an overlong, surrogate or
// too-large decision until the multibyte sequence completes, so a truncated
// sequence always reports TOO_SHORT rather than the range error:
//   ACCEPT           start of a code point
//   EXPECT1/EXPECT2  one/two plain continuation bytes still expected
//   CHECK3           E0 first follower (may become overlong)
//   CHECK_ED         ED first follower (may become a surrogate)
//   CHECK4           F0 first follower (may become overlong)
//   CHECK4B/CHECK4F4 first follower of F1..F3 / F4 (F4 may become too large)
//   CHECK_OVERLONG2  C0/C1 lead, whose only valid-looking form is overlong
//   CHECK_LARGE / EXPECT_LARGE2 / EXPECT_LARGE3
//                    F5..F7 (or an out-of-range F4) assembling toward TOO_LARGE
//   EXPECT_SURROGATE an ED A0..BF lead awaiting the surrogate-confirming byte
//   EXPECT_OVERLONG3 / EXPECT_OVERLONG4 / EXPECT_OVERLONG4B
//                    an E0/F0 overlong candidate assembling toward OVERLONG
//   REJECT           an ill-formed subsequence was found; the state is sticky
//
// The accepted language and the error code assigned to each ill-formed
// subsequence match validate_with_errors on the concatenated input:
//   TOO_SHORT   a lead byte with missing or non-continuation followers,
//               including a truncated final sequence
//   TOO_LONG    an unexpected continuation byte
//   HEADER_BITS 0xF8..0xFF (five/six-byte lead)
//   OVERLONG    an overlong two-, three- or four-byte encoding (C0/C1, E0 80..,
//               F0 80..)
//   SURROGATE   a code point in U+D800..U+DFFF (three-byte sequence ED A0..BF)
//   TOO_LARGE   a code point above U+10FFFF (F5..F7 leads, F4 90..)
class utf8_streaming_validator {
public:
  // At most the three continuation bytes of a four-byte sequence can arrive
  // in later chunks than its lead byte.
  static constexpr size_t max_pending_bytes = 3;

  simdutf_constexpr23 utf8_streaming_validator() noexcept = default;

  // Feeds one chunk. Returns a locatable status:
  //   SUCCESS  every chunk byte was consumed and validated, possibly leaving a
  //            partial (so far well-formed) sequence pending for the next
  //            chunk; finish() decides whether the stream ends cleanly.
  //   any other error_code  the first ill-formed byte, at absolute stream
  //            offset result.count. Bytes at and after it are not consumed:
  //            they belong to the next stream, which starts from a clean
  //            boundary after reset().
  //
  // Once an error is reported, further calls without reset() keep returning
  // the same status without touching the new input.
  simdutf_constexpr23 result
  validate_chunk(const uint8_t *data, size_t len) noexcept {
    if (_state == REJECT) {
      // Sticky failure: do not replay or re-validate anything.
      return result(_error, _total);
    }
    const size_t chunk_start = _total;
    size_t pos = 0;

    // ASCII fast path, identical in spirit to the scalar whole-buffer
    // validator: skip 16 plain ASCII bytes at a time, only when a full
    // sequence boundary is guaranteed (no sequence in flight). The block-wise
    // memcpy is not available during constant evaluation.
#if SIMDUTF_CPLUSPLUS23
    if !consteval
#endif
    {
      if (_state == ACCEPT) {
        while (pos + 16 <= len) {
          uint64_t v1{};
          uint64_t v2{};
          std::memcpy(&v1, data + pos, sizeof(uint64_t));
          std::memcpy(&v2, data + pos + sizeof(uint64_t), sizeof(uint64_t));
          if (((v1 | v2) & 0x8080808080808080u) != 0) {
            break;
          }
          pos += 16;
        }
      }
    }

    while (pos < len) {
      const uint8_t byte = data[pos];
      const state previous = _state;
      const state next = transition(previous, byte);
      if (next == REJECT) {
        // Classify against the state we were in before the rejection: once
        // _state becomes REJECT the classifier would only repeat _error.
        _error = classify_error(previous, byte);
        _state = REJECT;
        size_t error_pos = chunk_start + pos;
        if (previous != ACCEPT) {
          // Every error detected inside a multibyte sequence is reported at
          // its lead byte, matching validate_utf8_with_errors (truncation,
          // overlong, surrogate, too-large). The lead is _pending bytes
          // before the current byte. Errors from ACCEPT (a stray continuation
          // or an impossible lead) point at the offending byte itself.
          error_pos = chunk_start + pos - _pending;
        }
        _total = error_pos;
        return result(_error, _total);
      }
      _state = next;
      pos++;
    }
    _total = chunk_start + len;
    return result(error_code::SUCCESS, _total);
  }

  simdutf_constexpr23 result
  validate_chunk(const char *data, size_t len) noexcept {
    return validate_chunk(reinterpret_cast<const uint8_t *>(data), len);
  }

  // Declares the stream complete. A sequence still waiting for continuation
  // bytes is reported as TOO_SHORT at the offset of its lead byte; otherwise
  // the result is SUCCESS with the total number of validated bytes.
  simdutf_constexpr23 result finish() noexcept {
    if (_state == REJECT) {
      return result(_error, _total);
    }
    if (_state != ACCEPT) {
      _state = REJECT;
      _error = error_code::TOO_SHORT;
      // The lead byte of the pending sequence is _pending bytes back: the
      // bytes already received for it are precisely what is uncommitted.
      _total = _total - _pending;
      return result(_error, _total);
    }
    return result(error_code::SUCCESS, _total);
  }

  // Restores the validator to its initial state so the next input is treated
  // as a brand-new stream starting from a clean boundary. All pending
  // progress is dropped and every counter is cleared.
  simdutf_constexpr23 void reset() noexcept {
    _state = ACCEPT;
    _error = error_code::SUCCESS;
    _total = 0;
    _pending = 0;
  }

  simdutf_constexpr23 size_t total_bytes() const noexcept { return _total; }

  // Bytes already received of the single multibyte sequence in flight across
  // a chunk boundary. Always in [0, 3]: the bound is structural (a UTF-8
  // sequence is at most four bytes), not a best-effort cap.
  simdutf_constexpr23 size_t pending_bytes() const noexcept { return _pending; }

  simdutf_constexpr23 bool has_error() const noexcept {
    return _state == REJECT;
  }

private:
  enum state : uint8_t {
    ACCEPT = 0,
    EXPECT1,
    EXPECT2,
    CHECK3,
    CHECK_ED,
    CHECK4,
    CHECK4B,
    CHECK4F4,
    CHECK_OVERLONG2, // C0/C1 lead: its only possible follower is overlong
    CHECK_LARGE,     // F5..F7 lead, awaiting first continuation
    EXPECT_LARGE2,   // F5..F7, one continuation seen, awaiting second
    EXPECT_LARGE3,   // F5..F7, two seen: the next byte decides TOO_LARGE
    EXPECT_SURROGATE, // ED A0..BF seen; a third continuation confirms a
                      // surrogate, anything else truncates the sequence
    EXPECT_OVERLONG3, // E0 80..9F seen; the last byte decides OVERLONG
    EXPECT_OVERLONG4, // F0 80..8F seen; two bytes later it may be OVERLONG
    EXPECT_OVERLONG4B, // F0 80..8F, one more continuation seen
    REJECT
  };

  simdutf_constexpr23 state transition(state s, uint8_t byte) noexcept {
    const bool is_continuation = (byte & 0b11000000) == 0b10000000;
    switch (s) {
    case ACCEPT:
      if (byte < 0x80) {
        return ACCEPT; // ASCII
      }
      if (byte >= 0xF8) {
        return REJECT; // 0xF8..0xFF: five/six-byte leads never existed
      }
      if (byte < 0xC0) {
        // 0x80..0xBF: a continuation with no lead.
        return REJECT;
      }
      _pending = 1;
      if (byte < 0xC2) {
        // C0/C1 demand a follower first; whether the result is TOO_SHORT or
        // OVERLONG depends on that follower, so defer the decision.
        return CHECK_OVERLONG2;
      }
      if (byte < 0xE0) {
        return EXPECT1;
      }
      if (byte < 0xF0) {
        if (byte == 0xE0) {
          return CHECK3;
        }
        if (byte == 0xED) {
          return CHECK_ED;
        }
        return EXPECT2;
      }
      if (byte == 0xF0) {
        return CHECK4;
      }
      if (byte > 0xF4) {
        // F5..F7: defer until the (potential) four-byte sequence completes.
        // Truncated it is TOO_SHORT; fully assembled it is TOO_LARGE.
        return CHECK_LARGE;
      }
      return byte == 0xF4 ? CHECK4F4 : CHECK4B; // 0xF1..0xF4
    case EXPECT1:
      if (!is_continuation) {
        return REJECT;
      }
      _pending = 0;
      return ACCEPT;
    case EXPECT2:
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return EXPECT1;
    case CHECK3:
      // E0's first follower. 0x80..0x9F would be overlong only if the final
      // byte arrives; defer the decision so a truncation reports TOO_SHORT.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return byte < 0xA0 ? EXPECT_OVERLONG3 : EXPECT1;
    case CHECK_ED:
      // ED's first follower. 0xA0..0xBF would make a surrogate only if the
      // required third byte also arrives; until then the sequence is simply
      // pending, so defer the decision. A non-continuation truncates it.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return byte >= 0xA0 ? EXPECT_SURROGATE : EXPECT1;
    case CHECK4:
      // F0's first follower. Below 0x90 would be overlong only once the full
      // four-byte sequence assembles; until then keep it pending so a missing
      // follower reports TOO_SHORT.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return byte < 0x90 ? EXPECT_OVERLONG4 : EXPECT2;
    case CHECK4B:
      // F1..F3 take any continuation byte as their first continuation; two
      // more continuations are still required.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return EXPECT2;
    case CHECK4F4:
      // F4 may only reach U+10FFFF (F4 8F ..). A follower above 0x8F would be
      // too large only once all four bytes assemble, so defer it through the
      // same path as F5..F7; a non-continuation truncates the sequence here.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return byte > 0x8F ? EXPECT_LARGE2 : EXPECT2;
    case CHECK_OVERLONG2:
      // A C0/C1 lead can only begin an overlong encoding. A continuation
      // follower confirms the overlong form; anything else truncates it.
      if (!is_continuation) {
        return REJECT;
      }
      return REJECT;
    case CHECK_LARGE:
      // F5..F7 demand three continuation bytes. A missing follower truncates
      // the sequence; the first accepted follower leaves two more required.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return EXPECT_LARGE2;
    case EXPECT_LARGE2:
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return EXPECT_LARGE3;
    case EXPECT_LARGE3:
      // Three continuations complete an encoding above U+10FFFF. A missing
      // follower instead truncates the sequence.
      if (!is_continuation) {
        return REJECT;
      }
      return REJECT;
    case EXPECT_SURROGATE:
      // ED A0..BF plus a final continuation forms a surrogate code point. A
      // missing follower leaves the sequence truncated instead.
      if (!is_continuation) {
        return REJECT;
      }
      return REJECT;
    case EXPECT_OVERLONG3:
      // E0 80..9F plus its final continuation is an overlong three-byte
      // encoding; a missing follower truncates it.
      if (!is_continuation) {
        return REJECT;
      }
      return REJECT;
    case EXPECT_OVERLONG4:
      // F0 80..8F: still two followers short.
      if (!is_continuation) {
        return REJECT;
      }
      _pending++;
      return EXPECT_OVERLONG4B;
    case EXPECT_OVERLONG4B:
      // The final follower completes the overlong four-byte encoding.
      if (!is_continuation) {
        return REJECT;
      }
      return REJECT;
    case REJECT:
      return REJECT;
    }
    return REJECT;
  }

  // Assigns the same error code the whole-buffer validator reports for the
  // ill-formed byte that just drove `from` into REJECT.
  simdutf_constexpr23 error_code
  classify_error(state from, uint8_t byte) const noexcept {
    const bool is_continuation = (byte & 0b11000000) == 0b10000000;
    switch (from) {
    case ACCEPT:
      if (is_continuation) {
        return error_code::TOO_LONG;
      }
      // 0xF8..0xFF: five/six-byte leads never existed. C0/C1 and F5..F7 are
      // handled by dedicated states, so only impossible header bits reach here.
      return error_code::HEADER_BITS;
    case EXPECT1:
    case EXPECT2:
      // A required continuation is missing or has the wrong header bits.
      return error_code::TOO_SHORT;
    case CHECK3:
      // Only a missing/non-continuation follower reaches the classifier here;
      // a completed overlong is reported from EXPECT_OVERLONG3.
      return error_code::TOO_SHORT;
    case CHECK_ED:
      // A non-continuation follower truncates the ED sequence; a completed
      // surrogate is reported from EXPECT_SURROGATE instead.
      return error_code::TOO_SHORT;
    case CHECK4:
      // Only a missing/non-continuation follower reaches the classifier here;
      // a completed overlong is reported from EXPECT_OVERLONG4B.
      return error_code::TOO_SHORT;
    case CHECK4B:
      // F1..F3: only a missing continuation can fail here.
      return error_code::TOO_SHORT;
    case CHECK4F4:
      // Only a non-continuation follower fails immediately; the too-large
      // range decision is deferred to EXPECT_LARGE3.
      return error_code::TOO_SHORT;
    case CHECK_OVERLONG2:
      // C0/C1 with a continuation follower is overlong; without one it is
      // truncated.
      return is_continuation ? error_code::OVERLONG
                             : error_code::TOO_SHORT;
    case CHECK_LARGE:
    case EXPECT_LARGE2:
      // A missing follower truncates the would-be four-byte sequence.
      return error_code::TOO_SHORT;
    case EXPECT_LARGE3:
      // The completed F5..F7 sequence encodes above U+10FFFF.
      return is_continuation ? error_code::TOO_LARGE
                             : error_code::TOO_SHORT;
    case EXPECT_SURROGATE:
      // The completed ED A0..BF xx sequence is a surrogate code point.
      return is_continuation ? error_code::SURROGATE
                             : error_code::TOO_SHORT;
    case EXPECT_OVERLONG3:
    case EXPECT_OVERLONG4B:
      // A completed E0/F0 sequence with a too-small first follower.
      return is_continuation ? error_code::OVERLONG
                             : error_code::TOO_SHORT;
    case EXPECT_OVERLONG4:
      // Only a missing follower can fail at this intermediate state.
      return error_code::TOO_SHORT;
    case REJECT:
      return _error;
    }
    return error_code::OTHER;
  }

  state _state = ACCEPT;
  error_code _error = error_code::SUCCESS;
  uint8_t _pending = 0;
  size_t _total = 0;
};

} // namespace utf8_streaming
} // namespace scalar
} // namespace simdutf

#endif // SIMDUTF_UTF8_STREAMING_VALIDATOR_H
