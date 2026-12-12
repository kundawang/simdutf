#ifndef SIMDUTF_UTF8_TO_UTF16_CAPACITY_H
#define SIMDUTF_UTF8_TO_UTF16_CAPACITY_H

// Capacity-bounded UTF-8 -> UTF-16 conversion with an explicit failure
// boundary.
//
// The ordinary simdutf::convert_utf8_to_utf16* entries follow the buffer
// contract documented on utf16_length_from_utf8(): the caller allocates at
// least the returned number of char16_t units and the converters never write
// more, even when they reject the input. That contract is one-directional: the
// entry has no capacity parameter, so a caller that allocated one unit too
// few cannot receive a controlled "stopped" result.
//
// This header adds the missing half of the contract.
// convert_utf8_to_utf16_with_capacity() takes the exact output capacity and
// returns an exhaustive, locatable status:
//
//   complete - every input byte was decoded and every UTF-16 code unit fit;
//   stopped  - the capacity ended at a complete-code-unit boundary. The next
//              code unit (or both halves of a surrogate pair) did not fit and
//              nothing was written for it. A supplementary character is placed
//              atomically, so the output never contains a lone high surrogate
//              because of capacity;
//   failed   - the input is ill-formed UTF-8. error and error_offset describe
//              the stable first error, using the same codes and leading-byte
//              offsets as convert_utf8_to_utf16*_with_errors().
//
// On both stopped and failed the stored prefix consists only of complete,
// deterministically encoded code units. Repeating the same call with the same
// buffers reproduces byte-identical output; retrying the untouched full input
// with a larger capacity continues from byte zero and reaches complete (for
// legal input) or the same stable first error (for invalid input).
//
// The decoder is scalar and header-only on purpose: its bounds are obvious and
// independent of any SIMD block size. The deterministic acceptance harness in
// artifacts/verify/capacity_contract_verify.cpp cross-checks it against every
// compiled SIMD implementation and an independent byte table.

#include <cstddef>
#include <cstdint>

#include "simdutf/error.h"
#include "simdutf/encoding_types.h"

namespace simdutf {

// Outcome of convert_utf8_to_utf16_with_capacity().
enum class utf16_capacity_status : unsigned char {
  complete = 0, // All input decoded; all units fit.
  stopped,      // Output capacity exhausted at a complete boundary.
  failed,       // Malformed UTF-8 input.
};

struct utf8_to_utf16_capacity_result {
  utf16_capacity_status status;
  // Number of char16_t units actually stored in the output buffer.
  size_t written;
  // SUCCESS for complete; OUTPUT_BUFFER_TOO_SMALL for stopped; the UTF-8
  // error code (HEADER_BITS, TOO_SHORT, TOO_LONG, OVERLONG, SURROGATE or
  // TOO_LARGE) for failed.
  error_code error;
  // For failed: byte offset of the first error's leading byte. For stopped:
  // input offset of the next sequence that did not fit. For complete: length.
  size_t error_offset;
};

namespace utf8_to_utf16_capacity_detail {

simdutf_really_inline constexpr uint16_t swap16(uint16_t value) noexcept {
  return static_cast<uint16_t>((value >> 8) | (value << 8));
}

// Store one already-decoded UTF-16 code unit in the requested endianness.
// Returns false without writing when the capacity is exhausted.
template <endianness endian>
simdutf_really_inline bool
store_unit(char16_t *output, size_t capacity, size_t &written,
           uint16_t unit) noexcept {
  if (written >= capacity) {
    return false;
  }
  const uint16_t stored =
      (endian == endianness::BIG) != SIMDUTF_IS_BIG_ENDIAN ? swap16(unit)
                                                           : unit;
  output[written] = static_cast<char16_t>(stored);
  ++written;
  return true;
}

// Store a supplementary character as one surrogate pair. The pair is atomic
// with respect to capacity: if both halves do not fit, neither is written.
template <endianness endian>
simdutf_really_inline bool
store_pair(char16_t *output, size_t capacity, size_t &written,
           uint16_t high_surrogate, uint16_t low_surrogate) noexcept {
  if (capacity - written < 2) {
    return false;
  }
  const uint16_t high =
      (endian == endianness::BIG) != SIMDUTF_IS_BIG_ENDIAN
          ? swap16(high_surrogate)
          : high_surrogate;
  const uint16_t low =
      (endian == endianness::BIG) != SIMDUTF_IS_BIG_ENDIAN
          ? swap16(low_surrogate)
          : low_surrogate;
  output[written] = static_cast<char16_t>(high);
  output[written + 1] = static_cast<char16_t>(low);
  written += 2;
  return true;
}

// Strict scalar decoder with a hard output-capacity boundary. The validation
// rules and first-error classification mirror
// scalar::utf8_to_utf16::convert_with_errors exactly.
template <endianness endian>
simdutf_really_inline utf8_to_utf16_capacity_result convert_impl(
    const uint8_t *data, size_t length, char16_t *output,
    size_t output_capacity) noexcept {
  size_t pos = 0;
  size_t written = 0;

  auto stop = [&](size_t at) -> utf8_to_utf16_capacity_result {
    return {utf16_capacity_status::stopped, written,
            error_code::OUTPUT_BUFFER_TOO_SMALL, at};
  };
  auto fail = [&](error_code code,
                  size_t at) -> utf8_to_utf16_capacity_result {
    return {utf16_capacity_status::failed, written, code, at};
  };

  while (pos < length) {
    const uint8_t leading = data[pos];

    if (leading < 0x80) {
      if (!store_unit<endian>(output, output_capacity, written, leading)) {
        return stop(pos);
      }
      ++pos;
      continue;
    }

    if ((leading & 0b11100000) == 0b11000000) { // Two-byte sequence.
      if (pos + 1 >= length) {
        return fail(error_code::TOO_SHORT, pos);
      }
      if ((data[pos + 1] & 0b11000000) != 0b10000000) {
        return fail(error_code::TOO_SHORT, pos);
      }
      uint32_t code_point =
          (uint32_t(leading & 0b00011111) << 6) |
          uint32_t(data[pos + 1] & 0b00111111);
      if (code_point < 0x80) {
        return fail(error_code::OVERLONG, pos);
      }
      if (!store_unit<endian>(output, output_capacity, written,
                              static_cast<uint16_t>(code_point))) {
        return stop(pos);
      }
      pos += 2;
      continue;
    }

    if ((leading & 0b11110000) == 0b11100000) { // Three-byte sequence.
      if (pos + 2 >= length) {
        return fail(error_code::TOO_SHORT, pos);
      }
      if ((data[pos + 1] & 0b11000000) != 0b10000000 ||
          (data[pos + 2] & 0b11000000) != 0b10000000) {
        return fail(error_code::TOO_SHORT, pos);
      }
      uint32_t code_point =
          (uint32_t(leading & 0b00001111) << 12) |
          (uint32_t(data[pos + 1] & 0b00111111) << 6) |
          uint32_t(data[pos + 2] & 0b00111111);
      if (code_point < 0x800) {
        return fail(error_code::OVERLONG, pos);
      }
      if (0xD7FF < code_point && code_point < 0xE000) {
        return fail(error_code::SURROGATE, pos);
      }
      if (!store_unit<endian>(output, output_capacity, written,
                              static_cast<uint16_t>(code_point))) {
        return stop(pos);
      }
      pos += 3;
      continue;
    }

    if ((leading & 0b11111000) == 0b11110000) { // Four-byte sequence.
      if (pos + 3 >= length) {
        return fail(error_code::TOO_SHORT, pos);
      }
      if ((data[pos + 1] & 0b11000000) != 0b10000000 ||
          (data[pos + 2] & 0b11000000) != 0b10000000 ||
          (data[pos + 3] & 0b11000000) != 0b10000000) {
        return fail(error_code::TOO_SHORT, pos);
      }
      uint32_t code_point =
          (uint32_t(leading & 0b00000111) << 18) |
          (uint32_t(data[pos + 1] & 0b00111111) << 12) |
          (uint32_t(data[pos + 2] & 0b00111111) << 6) |
          uint32_t(data[pos + 3] & 0b00111111);
      if (code_point <= 0xFFFF) {
        return fail(error_code::OVERLONG, pos);
      }
      if (0x10FFFF < code_point) {
        return fail(error_code::TOO_LARGE, pos);
      }
      code_point -= 0x10000;
      const uint16_t high_surrogate =
          static_cast<uint16_t>(0xD800 + ((code_point >> 10) & 0x3FF));
      const uint16_t low_surrogate =
          static_cast<uint16_t>(0xDC00 + (code_point & 0x3FF));
      if (!store_pair<endian>(output, output_capacity, written,
                              high_surrogate, low_surrogate)) {
        return stop(pos);
      }
      pos += 4;
      continue;
    }

    // A bare continuation byte or an invalid leading byte.
    if ((leading & 0b11000000) == 0b10000000) {
      return fail(error_code::TOO_LONG, pos);
    }
    return fail(error_code::HEADER_BITS, pos);
  }

  return {utf16_capacity_status::complete, written, error_code::SUCCESS,
          length};
}

} // namespace utf8_to_utf16_capacity_detail

// Capacity-bounded UTF-8 -> UTF-16 conversion.
//
// input/length is the complete source buffer (the function never modifies it).
// output/output_capacity is the caller-owned destination in char16_t units.
// endian selects the byte order of the stored units; NATIVE matches the
// ordinary convert_utf8_to_utf16() entry on this platform.
//
// The function is stateless and uses no cache: two calls with identical bytes
// and capacities always return the same result, regardless of call order or
// earlier requests.
simdutf_really_inline utf8_to_utf16_capacity_result
convert_utf8_to_utf16_with_capacity(const char *input, size_t length,
                                    char16_t *output,
                                    size_t output_capacity,
                                    endianness endian = endianness::NATIVE) noexcept {
  // NATIVE is an alias for LITTLE/BIG (same enumerator value), so dispatch
  // on a resolved endian instead of switching over the alias.
  endianness resolved = endian;
  if (resolved == endianness::NATIVE) {
    resolved = SIMDUTF_IS_BIG_ENDIAN ? endianness::BIG : endianness::LITTLE;
  }
  const uint8_t *bytes = reinterpret_cast<const uint8_t *>(input);
  if (resolved == endianness::BIG) {
    return utf8_to_utf16_capacity_detail::convert_impl<endianness::BIG>(
        bytes, length, output, output_capacity);
  }
  return utf8_to_utf16_capacity_detail::convert_impl<endianness::LITTLE>(
      bytes, length, output, output_capacity);
}

// Endian-explicit wrappers matching the library's _le/_be entry naming.
simdutf_really_inline utf8_to_utf16_capacity_result
convert_utf8_to_utf16le_with_capacity(const char *input, size_t length,
                                     char16_t *output,
                                     size_t output_capacity) noexcept {
  return utf8_to_utf16_capacity_detail::convert_impl<endianness::LITTLE>(
      reinterpret_cast<const uint8_t *>(input), length, output,
      output_capacity);
}

simdutf_really_inline utf8_to_utf16_capacity_result
convert_utf8_to_utf16be_with_capacity(const char *input, size_t length,
                                     char16_t *output,
                                     size_t output_capacity) noexcept {
  return utf8_to_utf16_capacity_detail::convert_impl<endianness::BIG>(
      reinterpret_cast<const uint8_t *>(input), length, output,
      output_capacity);
}

} // namespace simdutf

#endif // SIMDUTF_UTF8_TO_UTF16_CAPACITY_H
