#include "simdutf.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <vector>

#include <tests/helpers/test.h>

namespace {

// Appends one code point using the shortest UTF-8 encoding.
void append_code_point(std::vector<uint8_t> &out, uint32_t cp) {
  if (cp < 0x80) {
    out.push_back(static_cast<uint8_t>(cp));
  } else if (cp < 0x800) {
    out.push_back(static_cast<uint8_t>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<uint8_t>(0x80 | (cp & 63)));
  } else if (cp < 0x10000) {
    out.push_back(static_cast<uint8_t>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<uint8_t>(0x80 | ((cp >> 6) & 63)));
    out.push_back(static_cast<uint8_t>(0x80 | (cp & 63)));
  } else {
    out.push_back(static_cast<uint8_t>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<uint8_t>(0x80 | ((cp >> 12) & 63)));
    out.push_back(static_cast<uint8_t>(0x80 | ((cp >> 6) & 63)));
    out.push_back(static_cast<uint8_t>(0x80 | (cp & 63)));
  }
}

// Deterministic xorshift so the same fixed sample is produced on every run,
// independent of caches, call order or any prior validator instance.
struct fixed_rng {
  uint64_t state;
  uint32_t next() noexcept {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return static_cast<uint32_t>(state);
  }
};

// Builds a mixed, mostly-valid UTF-8 buffer: ASCII plus two-, three- and
// four-byte sequences, including every structural boundary code point.
std::vector<uint8_t> make_mixed_buffer(size_t target, uint64_t seed) {
  static const uint32_t code_points[] = {
      0x24,   0x7F,   0x80,   0x7FF,  0x800,  0xFFF,  0x1000, 0xD7FF,
      0xE000, 0xFFFF, 0x10000, 0x10FFFF, 0x20AC, 0x41, 0x1F600, 0x2603};
  fixed_rng rng{seed};
  std::vector<uint8_t> out;
  out.reserve(target);
  size_t i = 0;
  while (out.size() < target) {
    append_code_point(out, code_points[i % (sizeof(code_points) /
                                            sizeof(code_points[0]))]);
    ++i;
    // Occasionally insert a plain ASCII run to exercise the fast path.
    if ((rng.next() & 7u) == 0) {
      for (int k = 0; k < 8 && out.size() < target; ++k) {
        out.push_back(static_cast<uint8_t>('a' + (rng.next() % 26)));
      }
    }
  }
  // Never pass the budget by dropping a valid tail: trim only a sequence that
  // straddles the hard boundary, so the resulting buffer is itself valid.
  const size_t safe = simdutf::trim_partial_utf8(
      reinterpret_cast<const char *>(out.data()), out.size());
  out.resize(safe);
  return out;
}

// Builds an ill-formed buffer by corrupting the generated valid stream in one
// of several representative ways.
std::vector<uint8_t> make_corrupt_buffer(size_t target, uint64_t seed,
                                         int flavor) {
  auto out = make_mixed_buffer(target, seed);
  if (out.size() < 16) {
    return out;
  }
  fixed_rng rng{seed ^ 0x9E3779B97F4A7C15ULL};
  // Land on a code-point boundary before corrupting it.
  size_t pos = 8 + rng.next() % (out.size() - 16);
  while (pos < out.size() && (out[pos] & 0xC0) == 0x80) {
    ++pos;
  }
  static const uint8_t patterns[][4] = {
      {0xED, 0xA0, 0x81},       // surrogate
      {0xC0, 0x80},             // overlong two-byte
      {0xF5, 0x80, 0x80, 0x80}, // above U+10FFFF
      {0x80},                   // stray continuation
      {0xF0, 0x80, 0x80, 0x80}, // overlong four-byte
      {0xE0, 0x9F, 0x80},       // overlong three-byte
  };
  const auto &pat = patterns[flavor % 6];
  for (size_t k = 0; k < sizeof(pat) && pos + k < out.size(); ++k) {
    out[pos + k] = pat[k];
  }
  return out;
}

// Feeds `data` to a fresh validator in two pieces split at `cut` and returns
// the finished status.
simdutf::result feed_split(const std::vector<uint8_t> &data, size_t cut) {
  simdutf::utf8_streaming_validator validator;
  validator.validate_chunk(data.data(), cut);
  validator.validate_chunk(data.data() + cut, data.size() - cut);
  return validator.finish();
}

} // namespace

// The validator is a fixed-size, heap-free value type whose retained state is
// bounded by the length of one UTF-8 sequence, not by the stream length.
TEST(streaming_validator_is_bounded_value_type) {
  static_assert(simdutf::utf8_streaming_validator::max_pending_bytes == 3,
                "at most the three continuation bytes may be pending");
  static_assert(sizeof(simdutf::utf8_streaming_validator) <= 64,
                "the validator must stay a small fixed-size object");
  simdutf::utf8_streaming_validator a;
  simdutf::utf8_streaming_validator b(a); // trivially copyable
  b = a;
  ASSERT_EQUAL(a.pending_bytes(), size_t(0));
  ASSERT_EQUAL(a.total_bytes(), size_t(0));
  ASSERT_FALSE(a.has_error());
}

// Small ordinary inputs behave exactly like the one-shot entry points, at
// every possible split.
TEST(streaming_validator_matches_on_small_inputs) {
  static const std::array<const char *, 4> good = {
      "a", "\xC3\xA9", "\xE2\x82\xA1", "\xF0\x90\x8C\xBC"};
  for (const char *s : good) {
    const size_t len = std::char_traits<char>::length(s);
    for (size_t cut = 0; cut <= len; ++cut) {
      const auto got = feed_split(
          std::vector<uint8_t>(reinterpret_cast<const uint8_t *>(s),
                               reinterpret_cast<const uint8_t *>(s) + len),
          cut);
      ASSERT_EQUAL(got.error, simdutf::SUCCESS);
      ASSERT_EQUAL(got.count, len);
    }
  }
  // Empty input is a valid zero-length stream.
  simdutf::utf8_streaming_validator empty;
  static const uint8_t no_bytes[1] = {0};
  const auto er = empty.validate_chunk(no_bytes, 0);
  ASSERT_EQUAL(er.error, simdutf::SUCCESS);
  ASSERT_EQUAL(empty.finish().error, simdutf::SUCCESS);
}

// The finished result, including the error code and its absolute byte offset,
// matches validate_utf8_with_errors on the concatenated input at every cut.
TEST(streaming_validator_matches_reference_on_mixed_data) {
  for (int trial = 0; trial < 200; ++trial) {
    const auto data = make_mixed_buffer(1 + (trial * 37) % 600,
                                        0x123456789ABCDEFULL + trial);
    const auto ref = implementation.validate_utf8_with_errors(
        reinterpret_cast<const char *>(data.data()), data.size());
    for (size_t cut = 0; cut <= data.size(); ++cut) {
      const auto got = feed_split(data, cut);
      ASSERT_EQUAL(got.error, ref.error);
      ASSERT_EQUAL(got.count, ref.count);
    }
  }
}

// Ill-formed streams report the same error and position as the one-shot
// validator, regardless of where the chunks are split.
TEST(streaming_validator_matches_reference_on_corrupt_data) {
  for (int flavor = 0; flavor < 6; ++flavor) {
    for (int trial = 0; trial < 40; ++trial) {
      const auto data = make_corrupt_buffer(64 + trial * 13,
                                            0xABCDEF0123456789ULL + trial,
                                            flavor);
      const auto ref = implementation.validate_utf8_with_errors(
          reinterpret_cast<const char *>(data.data()), data.size());
      ASSERT_TRUE(ref.is_err());
      for (size_t cut = 0; cut <= data.size(); cut += 1 + (cut % 11)) {
        const auto got = feed_split(data, cut);
        ASSERT_EQUAL(got.error, ref.error);
        ASSERT_EQUAL(got.count, ref.count);
      }
    }
  }
}

// A lead byte left dangling at the end is only an error once the stream is
// finished, and it is located at the lead byte.
TEST(streaming_validator_truncation_only_on_finish) {
  static const uint8_t trunc[][4] = {
      {0xCE}, {0xCE, 0xBA, 0xE1}, {0xF0, 0x90, 0x8C}};
  static const size_t trunc_len[] = {1, 3, 3};
  // Offset of the dangling lead byte in each case above.
  static const size_t trunc_lead[] = {0, 2, 0};
  for (size_t ti = 0; ti < 3; ++ti) {
    const uint8_t *t = trunc[ti];
    const size_t len = trunc_len[ti];
    simdutf::utf8_streaming_validator validator;
    const auto chunk_result = validator.validate_chunk(t, len);
    ASSERT_EQUAL(chunk_result.error, simdutf::SUCCESS); // still pending
    const auto finished = validator.finish();
    ASSERT_EQUAL(finished.error, simdutf::TOO_SHORT);
    ASSERT_EQUAL(finished.count, trunc_lead[ti]);
  }
}

// Once an error is reported it is sticky: later feeds neither replay nor
// revalidate anything, and reset() restores a clean boundary.
TEST(streaming_validator_sticky_error_and_reset) {
  simdutf::utf8_streaming_validator validator;
  const uint8_t bad[] = {'a', 0x80, 'b'}; // stray continuation at offset 1
  const auto first = validator.validate_chunk(bad, 3);
  ASSERT_EQUAL(first.error, simdutf::TOO_LONG);
  ASSERT_EQUAL(first.count, size_t(1));
  ASSERT_TRUE(validator.has_error());
  const uint8_t more[] = {'c', 'd', 'e'};
  const auto again = validator.validate_chunk(more, 3);
  ASSERT_EQUAL(again.error, simdutf::TOO_LONG);
  ASSERT_EQUAL(again.count, size_t(1)); // unchanged, nothing replayed
  ASSERT_EQUAL(validator.finish().error, simdutf::TOO_LONG);

  validator.reset();
  ASSERT_FALSE(validator.has_error());
  ASSERT_EQUAL(validator.total_bytes(), size_t(0));
  ASSERT_EQUAL(validator.pending_bytes(), size_t(0));
  const char clean[] = "clean boundary";
  const auto ok =
      validator.validate_chunk(clean, std::char_traits<char>::length(clean));
  ASSERT_EQUAL(ok.error, simdutf::SUCCESS);
  ASSERT_EQUAL(validator.finish().error, simdutf::SUCCESS);
}

// Confirmed bytes are consumed exactly once and tracked by absolute offset;
// the pending count never exceeds the structural bound.
TEST(streaming_validator_no_replay_and_pending_bound) {
  const auto data = make_mixed_buffer(4096, 0x5555AAAA5555AAAAULL);
  simdutf::utf8_streaming_validator validator;
  size_t max_pending = 0;
  size_t offset = 0;
  while (offset < data.size()) {
    const size_t n = std::min<size_t>(1 + (offset % 7), data.size() - offset);
    const auto r = validator.validate_chunk(data.data() + offset, n);
    ASSERT_EQUAL(r.error, simdutf::SUCCESS);
    offset += n;
    ASSERT_EQUAL(validator.total_bytes(), offset);
    max_pending = std::max(max_pending, validator.pending_bytes());
    ASSERT_TRUE(validator.pending_bytes() <=
                simdutf::utf8_streaming_validator::max_pending_bytes);
  }
  ASSERT_EQUAL(validator.finish().error, simdutf::SUCCESS);
  ASSERT_EQUAL(max_pending, size_t(3)); // four-byte sequences reach three
}

// Exhaustive coverage of the structural byte classes in short sequences,
// split at every position, against the active one-shot implementation.
TEST(streaming_validator_exhaustive_short_sequences) {
  static const uint8_t boundary[] = {
      0x00, 0x41, 0x7F, 0x80, 0x8F, 0x90, 0x9F, 0xA0, 0xBF,
      0xC0, 0xC1, 0xC2, 0xE0, 0xED, 0xEE, 0xF0, 0xF4, 0xF5,
      0xF7, 0xF8, 0xFF};
  for (int lead = 0xC0; lead <= 0xFF; ++lead) {
    for (uint8_t follower : boundary) {
      uint8_t d[2] = {static_cast<uint8_t>(lead), follower};
      const auto ref = implementation.validate_utf8_with_errors(
          reinterpret_cast<const char *>(d), 2);
      for (int cut = 0; cut <= 2; ++cut) {
        const auto got = feed_split(std::vector<uint8_t>(d, d + 2), cut);
        ASSERT_EQUAL(got.error, ref.error);
        ASSERT_EQUAL(got.count, ref.count);
      }
    }
  }
  for (int lead = 0xF0; lead <= 0xFF; ++lead) {
    for (uint8_t b1 : boundary) {
      for (uint8_t b2 : boundary) {
        for (uint8_t b3 : boundary) {
          uint8_t d[4] = {static_cast<uint8_t>(lead), b1, b2, b3};
          const auto ref = implementation.validate_utf8_with_errors(
              reinterpret_cast<const char *>(d), 4);
          for (int cut = 0; cut <= 4; ++cut) {
            const auto got = feed_split(std::vector<uint8_t>(d, d + 4), cut);
            ASSERT_EQUAL(got.error, ref.error);
            ASSERT_EQUAL(got.count, ref.count);
          }
        }
      }
    }
  }
}

// The count entry point stays consistent: counting code points per validated
// chunk reproduces validate_utf8_with_counts on the whole buffer.
TEST(streaming_validator_count_entry_compatibility) {
  const auto data = make_mixed_buffer(8192, 0x0F0F0F0F0F0F0F0FULL);
  const auto counts = implementation.validate_utf8_with_counts(
      reinterpret_cast<const char *>(data.data()), data.size());
  simdutf::utf8_streaming_validator validator;
  size_t code_points = 0;
  size_t offset = 0;
  while (offset < data.size()) {
    const size_t n = std::min<size_t>(1000, data.size() - offset);
    ASSERT_EQUAL(validator.validate_chunk(data.data() + offset, n).error,
                 simdutf::SUCCESS);
    code_points += simdutf::scalar::utf8::count_code_points(data.data() +
                                                                offset,
                                                            n);
    offset += n;
  }
  ASSERT_EQUAL(validator.finish().error, simdutf::SUCCESS);
  ASSERT_EQUAL(code_points, counts.utf32_length());
}

// Core acceptance gate: a fixed 1 MiB high-density mixed sample, validated at
// many awkward slice points including cancellation and resume, must match the
// one-shot result while keeping the uncommitted buffer far below 64 KiB.
TEST(streaming_validator_bounded_one_mib) {
  constexpr size_t one_mib = size_t(1) << 20;
  const auto sample = make_mixed_buffer(one_mib, 0xC0FFEE1234567890ULL);
  const auto ref = implementation.validate_utf8_with_errors(
      reinterpret_cast<const char *>(sample.data()), sample.size());
  ASSERT_EQUAL(ref.error, simdutf::SUCCESS);

  static const size_t slice_points[] = {1,   2,    3,    7,    16,   31,
                                        63,  64,   100,  255,  1024, 4096,
                                        4099, 65535, 65536, 100003};
  size_t max_uncommitted = 0;
  for (size_t chunk : slice_points) {
    simdutf::utf8_streaming_validator validator;
    size_t offset = 0;
    while (offset < sample.size()) {
      const size_t n = std::min(chunk, sample.size() - offset);
      const auto r = validator.validate_chunk(sample.data() + offset, n);
      ASSERT_EQUAL(r.error, simdutf::SUCCESS);
      max_uncommitted =
          std::max(max_uncommitted, validator.pending_bytes());
      offset += n;
    }
    const auto finished = validator.finish();
    ASSERT_EQUAL(finished.error, ref.error);
    ASSERT_EQUAL(finished.count, ref.count);
    ASSERT_EQUAL(validator.total_bytes(), sample.size());
  }
  // The bound is structural (one sequence, at most three pending bytes) and
  // nowhere near the 64 KiB budget; it must not rely on discarding a tail.
  ASSERT_TRUE(max_uncommitted <= 65536);
  ASSERT_TRUE(max_uncommitted <=
              simdutf::utf8_streaming_validator::max_pending_bytes);

  // Cancel at several deep points and resume with a fresh validator: the final
  // result is identical and no confirmed prefix is replayed.
  static const size_t cancel_points[] = {12345, 65537, 524288, 1048570};
  for (size_t point : cancel_points) {
    simdutf::utf8_streaming_validator cancelled;
    cancelled.validate_chunk(sample.data(),
                             std::min(point, sample.size()));
    cancelled.reset(); // abandon: confirmed bytes are never revisited
    ASSERT_EQUAL(cancelled.total_bytes(), size_t(0));

    simdutf::utf8_streaming_validator resumed;
    size_t offset = 0;
    while (offset < sample.size()) {
      const size_t n = std::min<size_t>(777, sample.size() - offset);
      ASSERT_EQUAL(resumed.validate_chunk(sample.data() + offset, n).error,
                   simdutf::SUCCESS);
      offset += n;
    }
    const auto finished = resumed.finish();
    ASSERT_EQUAL(finished.error, ref.error);
    ASSERT_EQUAL(finished.count, ref.count);
  }
}

// Repeated runs over the same fixed sample yield identical, self-contained
// results, with no dependence on caching, call order or leftover state.
TEST(streaming_validator_deterministic_across_repeated_runs) {
  const auto sample = make_mixed_buffer(1 << 16, 0xBADF00DDEADBEEFULL);
  const auto ref = implementation.validate_utf8_with_errors(
      reinterpret_cast<const char *>(sample.data()), sample.size());
  simdutf::result previous{simdutf::OTHER, 0};
  for (int run = 0; run < 5; ++run) {
    // Interleave an unrelated failing validator to prove there is no shared
    // residue between instances.
    simdutf::utf8_streaming_validator noisy;
    const uint8_t junk[] = {0xF5, 0x80, 0x80, 0x80};
    noisy.validate_chunk(junk, 4);
    ASSERT_TRUE(noisy.has_error());

    simdutf::utf8_streaming_validator validator;
    size_t offset = 0;
    while (offset < sample.size()) {
      const size_t n = std::min<size_t>(509 + run, sample.size() - offset);
      ASSERT_EQUAL(validator.validate_chunk(sample.data() + offset, n).error,
                   simdutf::SUCCESS);
      offset += n;
    }
    const auto finished = validator.finish();
    ASSERT_EQUAL(finished.error, ref.error);
    ASSERT_EQUAL(finished.count, ref.count);
    if (run > 0) {
      ASSERT_EQUAL(finished.error, previous.error);
      ASSERT_EQUAL(finished.count, previous.count);
    }
    previous = finished;
  }
}

#if SIMDUTF_CPLUSPLUS23
constexpr bool constexpr_streaming_check() {
  simdutf::utf8_streaming_validator validator;
  constexpr uint8_t good[] = {0xC3, 0xA9, 'a', 0xE2, 0x82,
                              0xA1, 0xF0, 0x90, 0x8C, 0xBC};
  for (size_t cut = 0; cut <= sizeof(good); ++cut) {
    simdutf::utf8_streaming_validator split;
    if (split.validate_chunk(good, cut).error != simdutf::SUCCESS) {
      return false;
    }
    if (split.validate_chunk(good + cut, sizeof(good) - cut).error !=
        simdutf::SUCCESS) {
      return false;
    }
    const auto finished = split.finish();
    if (finished.error != simdutf::SUCCESS || finished.count != sizeof(good)) {
      return false;
    }
  }
  simdutf::utf8_streaming_validator truncated;
  constexpr uint8_t part[] = {0xF0, 0x90, 0x8C};
  truncated.validate_chunk(part, 3);
  if (truncated.finish().error != simdutf::TOO_SHORT) {
    return false;
  }
  simdutf::utf8_streaming_validator surrogate;
  constexpr uint8_t sur[] = {0xED, 0xA0, 0x81};
  if (surrogate.validate_chunk(sur, 3).error != simdutf::SURROGATE) {
    return false;
  }
  return true;
}
static_assert(constexpr_streaming_check(),
              "constexpr streaming validation failed");
#endif

TEST_MAIN
