#include "roundtrip_service.h"

#include <cstring>
#include <fcntl.h>
#include <unistd.h>

namespace rtservice {

const char *state_name(state s) noexcept {
  switch (s) {
  case state::COMPLETE:
    return "COMPLETE";
  case state::STOPPED:
    return "STOPPED";
  case state::FAILED:
    return "FAILED";
  }
  return "FAILED";
}

size_t plan_utf16_len(const uint8_t *utf8, size_t len) noexcept {
  return simdutf::utf16_length_from_utf8(
      reinterpret_cast<const char *>(utf8), len);
}

size_t plan_utf8_len(const char16_t *utf16, size_t units) noexcept {
  return simdutf::utf8_length_from_utf16(utf16, units);
}

size_t forward(const uint8_t *utf8, size_t len,
               char16_t *utf16_out) noexcept {
  // Native entry point; 0 means the input was rejected and nothing complete
  // was produced.
  return simdutf::convert_utf8_to_utf16(
      reinterpret_cast<const char *>(utf8), len, utf16_out);
}

size_t reverse(const char16_t *utf16, size_t units,
               uint8_t *utf8_out) noexcept {
  return simdutf::convert_utf16_to_utf8(
      utf16, units, reinterpret_cast<char *>(utf8_out));
}

outcome roundtrip(const uint8_t *utf8, size_t len) noexcept {
  outcome o;

  // Empty input is a well-defined complete round trip: both lengths zero.
  if (len == 0) {
    o.status = state::COMPLETE;
    o.error = simdutf::error_code::SUCCESS;
    return o;
  }

  // --- Leg 0: validate first so failures are locatable and stop cleanly. ---
  const size_t planned16 = plan_utf16_len(utf8, len);
  std::vector<char16_t> utf16;
  std::vector<uint8_t> back;
  try {
    utf16.resize(planned16);
  } catch (...) {
    o.status = state::FAILED;
    return o;
  }

  simdutf::result fr = simdutf::convert_utf8_to_utf16_with_errors(
      reinterpret_cast<const char *>(utf8), len, utf16.data());
  if (fr.is_err()) {
    // STOPPED on a complete scalar boundary: no output buffer is committed to
    // the caller, and the error position is locatable.
    o.status = state::STOPPED;
    o.error = fr.error;
    o.error_position = fr.count;
    return o;
  }
  if (fr.count != planned16) {
    // Length pre-check and actual conversion disagree: service-level failure,
    // not an input encoding error.
    o.status = state::FAILED;
    o.error_position = fr.count;
    return o;
  }

  // --- Leg 1: reverse into a fresh, exactly-sized buffer. ------------------
  const size_t planned8 = plan_utf8_len(utf16.data(), fr.count);
  if (planned8 != len) {
    o.status = state::FAILED;
    o.utf16_code_units = fr.count;
    o.utf8_bytes = planned8;
    return o;
  }
  try {
    back.resize(planned8);
  } catch (...) {
    o.status = state::FAILED;
    o.utf16_code_units = fr.count;
    return o;
  }
  simdutf::result rr = simdutf::convert_utf16_to_utf8_with_errors(
      utf16.data(), fr.count, reinterpret_cast<char *>(back.data()));
  if (rr.is_err()) {
    // A valid UTF-8 input must produce valid UTF-16, so this is an internal
    // failure rather than a malformed-input stop.
    o.status = state::FAILED;
    o.error = rr.error;
    o.error_position = rr.count;
    o.utf16_code_units = fr.count;
    return o;
  }
  if (rr.count != len) {
    o.status = state::FAILED;
    o.utf16_code_units = fr.count;
    o.utf8_bytes = rr.count;
    return o;
  }

  // --- Leg 2: byte-for-byte identity check (embedded NULs included). -------
  if (std::memcmp(back.data(), utf8, len) != 0) {
    o.status = state::FAILED;
    o.utf16_code_units = fr.count;
    o.utf8_bytes = rr.count;
    return o;
  }

  // Only now is the output committed to the result.
  o.status = state::COMPLETE;
  o.error = simdutf::error_code::SUCCESS;
  o.utf16_code_units = fr.count;
  o.utf8_bytes = len;
  o.utf8 = std::move(back);
  return o;
}

bool publish_atomic(const std::string &path,
                    const std::string &content) noexcept {
  const std::string tmp = path + ".tmp";
  int fd = ::open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0600);
  if (fd < 0)
    return false;
  const char *data = content.data();
  size_t left = content.size();
  while (left > 0) {
    ssize_t w = ::write(fd, data, left);
    if (w <= 0) {
      ::close(fd);
      ::unlink(tmp.c_str());
      return false;
    }
    data += w;
    left -= static_cast<size_t>(w);
  }
  if (::fsync(fd) != 0) {
    ::close(fd);
    ::unlink(tmp.c_str());
    return false;
  }
  ::close(fd);
  if (::rename(tmp.c_str(), path.c_str()) != 0) {
    ::unlink(tmp.c_str());
    return false;
  }
  return true;
}

} // namespace rtservice
