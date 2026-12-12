#ifndef SIMDUTF_UTF8_STREAMING_VALIDATOR_H
#define SIMDUTF_UTF8_STREAMING_VALIDATOR_H

namespace simdutf {

// Lifecycle state reported by utf8_streaming_validator after each chunk and at
// finish(). The three states are exhaustive and make every outcome locatable:
//
//  - utf8_stream_status::complete:   every byte presented so far belongs to a
//                                    complete, well-formed UTF-8 sequence.
//  - utf8_stream_status::incomplete: the stream ends in the middle of a
//                                    multibyte sequence. The partial sequence
//                                    is held back, i.e. never counted as
//                                    validated, and is resumed when the next
//                                    chunk arrives (or reported by finish()).
//  - utf8_stream_status::error:      the first malformed subsequence of the
//                                    stream was found. first_result() gives
//                                    its error code and absolute byte offset.
//                                    The validator resumes at the next complete
//                                    boundary, so further chunks can be fed.
enum class utf8_stream_status : unsigned char {
  complete = 0,
  incomplete,
  error,
};

// Deterministic, stateful UTF-8 validator for input that arrives in chunks.
//
// A regular validate_utf8_with_errors() call treats its buffer as one complete
// string: a multibyte character cut at a chunk boundary is indistinguishable
// from a genuinely truncated encoding, and naively validating each chunk on
// its own either reports a spurious error or, when the caller skips "failed"
// chunks, silently swallows the real one. This validator instead keeps the
// parser state of at most one multibyte sequence between calls, so the result
// of a stream is identical to validating the concatenation of all chunks in a
// single validate_utf8_with_errors() call.
//
// Guarantees:
//  * The first error is latched: first_result() always reports the first
//    malformed subsequence of the whole stream with the same code and the same
//    absolute byte offset as simdutf::validate_utf8_with_errors on the
//    concatenated stream, no matter where the chunk boundaries fall. It never
//    changes on subsequent chunks, so the outcome is repeatable.
//  * A partial sequence at a chunk boundary is never published:
//    validated_bytes() only advances over complete sequences.
//  * After an error the parser resumes at the next leading byte (a complete
//    boundary); feeding chunks can continue and later valid characters are
//    still accepted. Each subsequent error is observable through
//    latest_result(), while first_result() keeps the stable first error. The
//    stream status stays "error" until reset().
//  * All results derive from the bytes passed to this instance. There is no
//    cache, global state or dependence on call ordering, so two fresh
//    validators fed the same chunks always return identical results.
//
// The implementation is scalar and header-only; it does not dispatch to a
// SIMD backend, which keeps the per-byte state machine independent of block
// sizes and rewind heuristics.
class utf8_streaming_validator {
public:
  simdutf_constexpr23 utf8_streaming_validator() noexcept = default;

  // Feeds one chunk to the validator and returns the status after the whole
  // chunk has been consumed. An empty chunk is a no-op and reports the current
  // status.
  //
  // On utf8_stream_status::error, the malformed subsequence is not published;
  // first_result() describes the stable first error, latest_result() the most
  // recent one, and parsing of the chunk remainder continues from the next
  // complete boundary.
  //
  // The const char* overload is a runtime-only entry: reinterpret_cast cannot
  // appear in a constexpr function. Compile-time use goes through the span
  // overload below, which mirrors the project's validate_utf8 pattern.
  utf8_stream_status process_chunk(const char *chunk,
                                   size_t chunk_len) noexcept {
    return process_bytes(reinterpret_cast<const uint8_t *>(chunk), chunk_len);
  }

#if SIMDUTF_SPAN
  simdutf_constexpr23 utf8_stream_status
  process_chunk(const detail::input_span_of_byte_like auto &input) noexcept {
  #if SIMDUTF_CPLUSPLUS23
    if consteval {
      return process_bytes(detail::constexpr_cast_ptr<uint8_t>(input.data()),
                           input.size());
    }
  #endif
    return process_chunk(reinterpret_cast<const char *>(input.data()),
                         input.size());
  }
#endif // SIMDUTF_SPAN

  // Flushes the stream. A multibyte sequence still pending at the end of the
  // input is a genuine truncation and is reported as error_code::TOO_SHORT at
  // the absolute offset of its leading byte. Otherwise the status is complete.
  //
  // finish() is idempotent: once an error has been latched it keeps returning
  // utf8_stream_status::error without overwriting first_result(), and a clean
  // stream stays complete across repeated calls. It never resets the cumulative
  // counters; use reset() to start a new stream.
  simdutf_constexpr23 utf8_stream_status finish() noexcept {
    if (has_error()) {
      return utf8_stream_status::error;
    }
    if (_needed != 0) {
      report_error(error_code::TOO_SHORT, _sequence_start);
      _needed = 0;
      _sequence_length = 0;
      _code_point = 0;
      return utf8_stream_status::error;
    }
    _latest = result(error_code::SUCCESS, _validated);
    return utf8_stream_status::complete;
  }

  // Total number of bytes presented to process_chunk() so far.
  simdutf_constexpr23 size_t total_bytes() const noexcept { return _total; }

  // Number of bytes that belong to complete, well-formed sequences. A sequence
  // straddling a chunk boundary only counts once all of its bytes have been
  // seen, so this never publishes half a character. Bytes of malformed
  // subsequences are excluded.
  simdutf_constexpr23 size_t validated_bytes() const noexcept {
    return _validated;
  }

  // Number of bytes of the multibyte sequence currently held back at the end
  // of the stream (0 when the status is complete or error).
  simdutf_constexpr23 size_t held_bytes() const noexcept {
    return _sequence_length - _needed;
  }

  // The stable first error of the stream. On error, error is the code and
  // count is the absolute byte offset of the first malformed subsequence's
  // leading byte, measured from the first byte ever presented. This matches
  // simdutf::validate_utf8_with_errors on the whole stream and never changes
  // on later chunks. Before any error, error is SUCCESS and count equals
  // validated_bytes().
  simdutf_constexpr23 result first_result() const noexcept { return _first; }

  // The most recent outcome: either the latest malformed subsequence found
  // while resuming after an earlier error, or SUCCESS with validated_bytes()
  // when the last bytes were well formed. Useful for re-checking each fragment
  // after recovery; first_result() remains the authoritative first error.
  simdutf_constexpr23 result latest_result() const noexcept { return _latest; }

  simdutf_constexpr23 bool has_error() const noexcept {
    return _first.error != error_code::SUCCESS;
  }

  // Restores the validator to the state of a freshly constructed instance.
  simdutf_constexpr23 void reset() noexcept {
    _total = 0;
    _validated = 0;
    _needed = 0;
    _sequence_length = 0;
    _sequence_start = 0;
    _code_point = 0;
    _first = result(error_code::SUCCESS, 0);
    _latest = result(error_code::SUCCESS, 0);
  }

private:
  simdutf_constexpr23 utf8_stream_status current_status() const noexcept {
    if (has_error()) {
      return utf8_stream_status::error;
    }
    return _needed != 0 ? utf8_stream_status::incomplete
                        : utf8_stream_status::complete;
  }

  simdutf_constexpr23 void report_error(error_code code,
                                        size_t absolute_offset) noexcept {
    result r(code, absolute_offset);
    _latest = r;
    // The first error is latched and never overwritten by later errors.
    if (_first.error == error_code::SUCCESS) {
      _first = r;
    }
  }

  // Byte-at-a-time core. The pointer type is a template so that the same code
  // runs on a raw const uint8_t* at runtime and on
  // detail::constexpr_ptr<uint8_t, const char> during constant evaluation
  // (where reinterpret_cast is unavailable).
  template <typename BytePtr>
  simdutf_constexpr23 utf8_stream_status
  process_bytes(BytePtr bytes, size_t chunk_len) noexcept {
    for (size_t i = 0; i < chunk_len; i++) {
      consume(static_cast<uint8_t>(*bytes), _total);
      ++bytes;
      _total++;
    }
    return current_status();
  }

  // Consumes one byte at the given absolute stream offset. The branch
  // structure mirrors scalar::utf8::validate_with_errors so that every error
  // code and position matches the independent byte-at-a-time table.
  simdutf_constexpr23 void consume(uint8_t byte, size_t offset) noexcept {
    if (_needed == 0) {
      start_sequence(byte, offset);
    } else {
      continue_sequence(byte, offset);
    }
  }

  simdutf_constexpr23 void start_sequence(uint8_t byte,
                                          size_t offset) noexcept {
    if (byte < 0x80) {
      // ASCII: a one-byte sequence is complete immediately.
      _validated++;
      _latest = result(error_code::SUCCESS, _validated);
      return;
    }
    if ((byte & 0b11100000) == 0b11000000) {
      // Two-byte lead, including 0xC0/0xC1, which fail the overlong check once
      // their continuation byte arrives (or TOO_SHORT if truncated).
      _needed = 1;
      _sequence_length = 2;
      _sequence_start = offset;
      _code_point = byte & 0b00011111;
    } else if ((byte & 0b11110000) == 0b11100000) {
      _needed = 2;
      _sequence_length = 3;
      _sequence_start = offset;
      _code_point = byte & 0b00001111;
    } else if ((byte & 0b11111000) == 0b11110000) {
      // Four-byte lead. 0xF5..0xF7 enter here and fail the range check on the
      // assembled code point, exactly like the scalar validator.
      _needed = 3;
      _sequence_length = 4;
      _sequence_start = offset;
      _code_point = byte & 0b00000111;
    } else if ((byte & 0b11000000) == 0b10000000) {
      // A continuation byte without a leading byte.
      report_error(error_code::TOO_LONG, offset);
    } else {
      // 0xF8..0xFF: too many header bits.
      report_error(error_code::HEADER_BITS, offset);
    }
  }

  simdutf_constexpr23 void continue_sequence(uint8_t byte,
                                             size_t offset) noexcept {
    if ((byte & 0b11000000) != 0b10000000) {
      // The sequence ends before all of its continuation bytes arrived. The
      // offending byte starts something new, so it is reprocessed as a leading
      // byte after the error is recorded at the original sequence start.
      report_error(error_code::TOO_SHORT, _sequence_start);
      _needed = 0;
      _sequence_length = 0;
      _code_point = 0;
      start_sequence(byte, offset);
      return;
    }

    _code_point = (_code_point << 6) | (byte & 0b00111111);
    _needed--;
    if (_needed != 0) {
      return;
    }

    // The sequence is complete: run the same range checks as the scalar
    // validator, which attributes every range error to the leading byte.
    error_code code = error_code::SUCCESS;
    switch (_sequence_length) {
    case 2:
      if (_code_point < 0x80) {
        code = error_code::OVERLONG;
      }
      break;
    case 3:
      if (_code_point < 0x800) {
        code = error_code::OVERLONG;
      } else if (0xD7FF < _code_point && _code_point < 0xE000) {
        code = error_code::SURROGATE;
      }
      break;
    case 4:
      if (_code_point <= 0xFFFF) {
        code = error_code::OVERLONG;
      } else if (_code_point > 0x10FFFF) {
        code = error_code::TOO_LARGE;
      }
      break;
    default:
      break;
    }

    if (code != error_code::SUCCESS) {
      report_error(code, _sequence_start);
    } else {
      _validated += _sequence_length;
      _latest = result(error_code::SUCCESS, _validated);
    }
    _sequence_length = 0;
    _code_point = 0;
  }

  size_t _total = 0;
  size_t _validated = 0;
  // Continuation bytes still required to finish the sequence in progress, and
  // the total length (2..4) of that sequence.
  uint8_t _needed = 0;
  uint8_t _sequence_length = 0;
  size_t _sequence_start = 0;
  uint32_t _code_point = 0;
  // _first latches the first malformed subsequence (stable for repeat checks);
  // _latest tracks the most recent outcome so recovery remains observable.
  result _first{};
  result _latest{};
};

} // namespace simdutf

#endif // SIMDUTF_UTF8_STREAMING_VALIDATOR_H
