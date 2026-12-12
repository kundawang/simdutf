#include "simdutf.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <ostream>
#include <vector>

#include <tests/helpers/test.h>

inline std::ostream &operator<<(std::ostream &os,
                                simdutf::utf8_stream_status status) {
  switch (status) {
  case simdutf::utf8_stream_status::complete:
    return os << "complete";
  case simdutf::utf8_stream_status::incomplete:
    return os << "incomplete";
  case simdutf::utf8_stream_status::error:
    return os << "error";
  }
  return os << "unknown";
}

namespace {

// The fixed sample. Bytes are laid out so every required defect is present:
//
//   offset 0..3   F0 9F 98 80   valid four-byte character U+1F600
//   offset 4      41            independent ASCII character 'A'
//   offset 5..7   E4 B8 AD      valid three-byte character U+4E2D
//   offset 8..9   E2 82         truncated three-byte lead (missing one byte):
//                               first error, TOO_SHORT @ 8
//   offset 10..11 C0 80         overlong encoding of U+0000 (OVERLONG @ 10)
//   offset 12..14 ED A0 80      surrogate U+D800 (SURROGATE @ 12)
//   offset 15..16 C2 A9         independent valid character U+00A9
//   offset 17     5A            independent ASCII character 'Z'
const std::array<uint8_t, 18> kSample = {
    0xF0, 0x9F, 0x98, 0x80, // 0..3   valid 4-byte U+1F600
    0x41,                   // 4      'A'
    0xE4, 0xB8, 0xAD,       // 5..7   valid 3-byte U+4E2D
    0xE2, 0x82,             // 8..9   truncated 3-byte lead
    0xC0, 0x80,             // 10..11 overlong NUL
    0xED, 0xA0, 0x80,       // 12..14 surrogate U+D800
    0xC2, 0xA9,             // 15..16 valid U+00A9
    0x5A,                   // 17     'Z'
};
constexpr size_t kTruncatedLead = 8;
constexpr size_t kOverlongLead = 10;
constexpr size_t kSurrogateLead = 12;
constexpr size_t kCopyrightLead = 15;

const char *sample_data() {
  return reinterpret_cast<const char *>(kSample.data());
}

// Independent byte-at-a-time reference table for the recovered errors of the
// fixed sample. The first entry must equal validate_utf8_with_errors() on the
// whole sample; the rest are reached after resuming at a complete boundary.
struct ExpectedError {
  size_t position;
  simdutf::error_code code;
};
const std::array<ExpectedError, 3> kExpectedErrors = {{
    {kTruncatedLead, simdutf::error_code::TOO_SHORT},
    {kOverlongLead, simdutf::error_code::OVERLONG},
    {kSurrogateLead, simdutf::error_code::SURROGATE},
}};

// Deterministic LCG, so every test run produces the same chunk boundaries.
struct deterministic_rng {
  uint64_t state;
  explicit deterministic_rng(uint64_t seed) : state(seed) {}
  size_t next_chunk(size_t max_len) {
    state = state * 6364136223846793005ull + 1442695040888963407ull;
    return static_cast<size_t>((state >> 33) % static_cast<uint64_t>(max_len)) +
           1;
  }
};

} // namespace

// Gate 1: the ordinary scalar/SIMD whole-buffer entry and the streaming
// validator agree on the first error code and its absolute position.
TEST(fixed_sample_first_error_matches_independent_table) {
  const simdutf::result whole =
      implementation.validate_utf8_with_errors(sample_data(), kSample.size());
  ASSERT_EQUAL(whole.error, kExpectedErrors[0].code);
  ASSERT_EQUAL(whole.count, kExpectedErrors[0].position);
  ASSERT_FALSE(implementation.validate_utf8(sample_data(), kSample.size()));

  simdutf::utf8_streaming_validator validator;
  const simdutf::utf8_stream_status status =
      validator.process_chunk(sample_data(), kSample.size());
  ASSERT_EQUAL(status, simdutf::utf8_stream_status::error);
  ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::error);
  ASSERT_EQUAL(validator.first_result().error, whole.error);
  ASSERT_EQUAL(validator.first_result().count, whole.count);
  ASSERT_TRUE(validator.has_error());
  ASSERT_EQUAL(validator.total_bytes(), kSample.size());
}

// Gate 2: a truncated sequence at a chunk boundary is held back, never
// published, and finish() turns it into a locatable truncation error.
TEST(truncation_never_publishes_a_half_character) {
  simdutf::utf8_streaming_validator validator;

  simdutf::utf8_stream_status status =
      validator.process_chunk(sample_data(), kTruncatedLead);
  ASSERT_EQUAL(status, simdutf::utf8_stream_status::complete);
  ASSERT_EQUAL(validator.validated_bytes(), kTruncatedLead);
  ASSERT_EQUAL(validator.held_bytes(), size_t(0));

  // The lead byte of the truncated sequence on its own.
  status = validator.process_chunk(sample_data() + kTruncatedLead, 1);
  ASSERT_EQUAL(status, simdutf::utf8_stream_status::incomplete);
  ASSERT_EQUAL(validator.validated_bytes(), kTruncatedLead);
  ASSERT_EQUAL(validator.held_bytes(), size_t(1));

  // Its lone continuation byte: a third byte is still required.
  status = validator.process_chunk(sample_data() + kTruncatedLead + 1, 1);
  ASSERT_EQUAL(status, simdutf::utf8_stream_status::incomplete);
  ASSERT_EQUAL(validator.validated_bytes(), kTruncatedLead);
  ASSERT_EQUAL(validator.held_bytes(), size_t(2));

  ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::error);
  ASSERT_EQUAL(validator.first_result().error, simdutf::error_code::TOO_SHORT);
  ASSERT_EQUAL(validator.first_result().count, kTruncatedLead);
  ASSERT_EQUAL(validator.held_bytes(), size_t(0));

  // finish() is idempotent: the latched error is not lost or moved.
  ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::error);
  ASSERT_EQUAL(validator.first_result().count, kTruncatedLead);
}

// Every possible single cut point yields the same stable first error.
TEST(every_cut_point_reproduces_the_same_first_error) {
  for (size_t cut = 1; cut < kSample.size(); ++cut) {
    simdutf::utf8_streaming_validator validator;
    validator.process_chunk(sample_data(), cut);
    validator.process_chunk(sample_data() + cut, kSample.size() - cut);
    ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::error);
    ASSERT_EQUAL(validator.first_result().error, kExpectedErrors[0].code);
    ASSERT_EQUAL(validator.first_result().count, kExpectedErrors[0].position);
    // The 8-byte prefix plus the recovered copyright and 'Z' are valid.
    ASSERT_EQUAL(validator.validated_bytes(), kTruncatedLead + 3);
  }
}

// Deterministic random chunkings: the first error is independent of the chunk
// boundaries, and held bytes always belong to a single partial sequence.
TEST(random_chunkings_are_deterministic) {
  const uint64_t seeds[] = {1, 2, 7, 42, 1009, 0xDEADBEEFull, 123456789};
  const size_t max_chunks[] = {1, 2, 3, 5, 8, 13};
  for (uint64_t seed : seeds) {
    for (size_t max_chunk : max_chunks) {
      deterministic_rng rng(seed);
      simdutf::utf8_streaming_validator validator;
      size_t cursor = 0;
      while (cursor < kSample.size()) {
        size_t n = rng.next_chunk(max_chunk);
        if (n > kSample.size() - cursor) {
          n = kSample.size() - cursor;
        }
        const simdutf::utf8_stream_status status =
            validator.process_chunk(sample_data() + cursor, n);
        ASSERT_TRUE(validator.held_bytes() <= 3);
        if (status == simdutf::utf8_stream_status::complete) {
          ASSERT_EQUAL(validator.held_bytes(), size_t(0));
        }
        cursor += n;
      }
      ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::error);
      ASSERT_EQUAL(validator.first_result().error, kExpectedErrors[0].code);
      ASSERT_EQUAL(validator.first_result().count, kExpectedErrors[0].position);
      ASSERT_EQUAL(validator.validated_bytes(), kTruncatedLead + 3);
    }
  }
}

// Gate 2, recovery: after the first error the next fragment continues at a
// complete boundary, later malformed subsequences stay observable through
// latest_result(), and valid characters after them are still accepted.
TEST(recovery_resumes_at_complete_boundary) {
  simdutf::utf8_streaming_validator validator;

  // Prefix 0..9 ends inside the truncated sequence.
  ASSERT_EQUAL(validator.process_chunk(sample_data(), kOverlongLead),
               simdutf::utf8_stream_status::incomplete);

  // Byte 0xC0 starts a new (overlong) sequence and diagnoses the truncation.
  simdutf::utf8_stream_status status = validator.process_chunk(
      sample_data() + kOverlongLead, kSample.size() - kOverlongLead);
  ASSERT_EQUAL(status, simdutf::utf8_stream_status::error);
  ASSERT_EQUAL(validator.first_result().error, simdutf::error_code::TOO_SHORT);
  ASSERT_EQUAL(validator.first_result().count, kTruncatedLead);

  // The overlong pair and the surrogate are not published; the copyright and
  // 'Z' after them are, proving parsing resumed on complete boundaries.
  ASSERT_EQUAL(validator.validated_bytes(), kTruncatedLead + 3);

  // The subsequent errors are independently observable on a second validator
  // that stops feeding before the valid tail overwrites latest_result().
  simdutf::utf8_streaming_validator recovered;
  recovered.process_chunk(sample_data(), kOverlongLead);
  recovered.process_chunk(sample_data() + kOverlongLead,
                          kSurrogateLead - kOverlongLead);
  ASSERT_EQUAL(recovered.first_result().error, simdutf::error_code::TOO_SHORT);
  ASSERT_EQUAL(recovered.latest_result().error, simdutf::error_code::OVERLONG);
  ASSERT_EQUAL(recovered.latest_result().count, kOverlongLead);
  recovered.process_chunk(sample_data() + kSurrogateLead,
                          kCopyrightLead - kSurrogateLead);
  ASSERT_EQUAL(recovered.first_result().count, kTruncatedLead);
  ASSERT_EQUAL(recovered.latest_result().error, simdutf::error_code::SURROGATE);
  ASSERT_EQUAL(recovered.latest_result().count, kSurrogateLead);
}

// Two fresh validators fed identical chunks return identical results: no
// dependence on cache, call ordering or leftover instance state.
TEST(identical_chunks_give_identical_results) {
  const size_t cuts[] = {3, 8, 9, 10, 14, 15};
  simdutf::utf8_streaming_validator a;
  simdutf::utf8_streaming_validator b;
  size_t previous = 0;
  for (size_t cut : cuts) {
    a.process_chunk(sample_data() + previous, cut - previous);
    b.process_chunk(sample_data() + previous, cut - previous);
    previous = cut;
  }
  a.process_chunk(sample_data() + previous, kSample.size() - previous);
  b.process_chunk(sample_data() + previous, kSample.size() - previous);
  ASSERT_EQUAL(a.finish(), b.finish());
  ASSERT_EQUAL(a.first_result().error, b.first_result().error);
  ASSERT_EQUAL(a.first_result().count, b.first_result().count);
  ASSERT_EQUAL(a.latest_result().error, b.latest_result().error);
  ASSERT_EQUAL(a.validated_bytes(), b.validated_bytes());
  ASSERT_EQUAL(a.total_bytes(), b.total_bytes());
}

// reset() restores a genuinely clean instance that accepts a new stream.
TEST(reset_clears_all_state) {
  simdutf::utf8_streaming_validator validator;
  validator.process_chunk(sample_data(), kSample.size());
  ASSERT_TRUE(validator.has_error());
  validator.reset();
  ASSERT_EQUAL(validator.total_bytes(), size_t(0));
  ASSERT_EQUAL(validator.validated_bytes(), size_t(0));
  ASSERT_EQUAL(validator.held_bytes(), size_t(0));
  ASSERT_FALSE(validator.has_error());
  ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::complete);

  const uint8_t clean[] = {0xF0, 0x9F, 0x98, 0x80, 0x41};
  ASSERT_EQUAL(
      validator.process_chunk(reinterpret_cast<const char *>(clean), 5),
      simdutf::utf8_stream_status::complete);
  ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::complete);
  ASSERT_EQUAL(validator.first_result().error, simdutf::error_code::SUCCESS);
}

// A valid stream cut at every byte boundary always finishes complete, and the
// ordinary validation/counting entries stay compatible with it.
TEST(valid_stream_compatible_with_plain_entries) {
  const std::array<uint8_t, 11> clean = {
      0xF0, 0x9F, 0x98, 0x80, // U+1F600
      0x41,                   // 'A'
      0xE4, 0xB8, 0xAD,       // U+4E2D
      0xC2, 0xA9,             // U+00A9
      0x5A,                   // 'Z'
  };
  // Offsets that end on a complete sequence boundary.
  const std::array<size_t, 5> complete_boundaries = {4, 5, 8, 10, 11};
  for (size_t cut = 1; cut < clean.size(); ++cut) {
    const bool cut_is_complete =
        std::find(complete_boundaries.begin(), complete_boundaries.end(),
                  cut) != complete_boundaries.end();
    simdutf::utf8_streaming_validator validator;
    ASSERT_EQUAL(validator.process_chunk(
                     reinterpret_cast<const char *>(clean.data()), cut),
                 cut_is_complete ? simdutf::utf8_stream_status::complete
                                 : simdutf::utf8_stream_status::incomplete);
    // A held-back prefix never counts as validated.
    ASSERT_TRUE(validator.validated_bytes() <= cut);
    ASSERT_EQUAL(validator.process_chunk(
                     reinterpret_cast<const char *>(clean.data() + cut),
                     clean.size() - cut),
                 simdutf::utf8_stream_status::complete);
    ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::complete);
    ASSERT_EQUAL(validator.validated_bytes(), clean.size());
    ASSERT_EQUAL(validator.first_result().error, simdutf::error_code::SUCCESS);
  }

  ASSERT_TRUE(implementation.validate_utf8(
      reinterpret_cast<const char *>(clean.data()), clean.size()));
  const simdutf::utf8_result counts = implementation.validate_utf8_with_counts(
      reinterpret_cast<const char *>(clean.data()), clean.size());
  ASSERT_EQUAL(counts.error, simdutf::error_code::SUCCESS);
  ASSERT_EQUAL(counts.input_count, clean.size());
  ASSERT_EQUAL(counts.utf32_length(), size_t(5));
}

// An empty chunk is a no-op and reports the current status.
TEST(empty_chunks_are_no_ops) {
  simdutf::utf8_streaming_validator validator;
  ASSERT_EQUAL(validator.process_chunk(nullptr, 0),
               simdutf::utf8_stream_status::complete);
  validator.process_chunk(sample_data(), kTruncatedLead + 1);
  ASSERT_EQUAL(validator.process_chunk(nullptr, 0),
               simdutf::utf8_stream_status::incomplete);
  validator.process_chunk(sample_data() + kTruncatedLead + 1,
                          kSample.size() - kTruncatedLead - 1);
  ASSERT_EQUAL(validator.finish(), simdutf::utf8_stream_status::error);
  ASSERT_EQUAL(validator.first_result().count, kTruncatedLead);
}

int main(int argc, char *argv[]) { return simdutf::test::main(argc, argv); }
