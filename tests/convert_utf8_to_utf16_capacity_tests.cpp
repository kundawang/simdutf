// Regression tests for the UTF-8 -> UTF-16 capacity contract and the
// capacity-bounded entry (simdutf/utf8_to_utf16_capacity.h).
//
// The fixed samples mirror artifacts/verify/capacity_contract_verify.cpp:
// exact-capacity legal inputs (including dense surrogate pairs), one-code-unit
// short allocations, overlapping/reused buffers and malformed tails. The
// standalone harness carries the full independent table and guard-page sweep;
// this file locks the contract into the repository's per-implementation test
// run.

#include "simdutf.h"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include <tests/helpers/test.h>

namespace {

constexpr size_t kCanary = 32;
constexpr uint16_t kCanaryWord = 0xA5A5;

struct FixedCase {
  const char *id;
  std::vector<uint8_t> bytes;
  size_t bound;       // utf16_length_from_utf8 upper-bound table
  size_t short_written; // bounded result at capacity bound - 1
  simdutf::error_code error;
  size_t error_offset;
};

std::vector<uint8_t> repeat_seq(std::array<uint8_t, 4> seq, size_t n) {
  std::vector<uint8_t> out;
  out.reserve(seq.size() * n);
  for (size_t i = 0; i < n; ++i)
    out.insert(out.end(), seq.begin(), seq.end());
  return out;
}

const std::vector<FixedCase> &fixed_cases() {
  static const std::vector<FixedCase> cases = [] {
    std::vector<FixedCase> c;
    c.push_back({"ascii64", std::vector<uint8_t>(64, 0x41), 64, 63,
                 simdutf::error_code::SUCCESS, 64});
    {
      auto b = std::vector<uint8_t>();
      for (size_t i = 0; i < 32; ++i) {
        b.push_back(0xC3);
        b.push_back(0xA9);
      }
      c.push_back({"two_byte_block64", std::move(b), 32, 31,
                   simdutf::error_code::SUCCESS, 64});
    }
    {
      auto b = repeat_seq({0xF0, 0x9F, 0x98, 0x80}, 16);
      c.push_back({"emoji_dense64", std::move(b), 32, 30,
                   simdutf::error_code::SUCCESS, 64});
    }
    {
      auto b = std::vector<uint8_t>(60, 0x20);
      auto e = repeat_seq({0xF0, 0x9F, 0x98, 0x80}, 1);
      b.insert(b.end(), e.begin(), e.end());
      c.push_back({"ascii60_tail_pair", std::move(b), 62, 60,
                   simdutf::error_code::SUCCESS, 64});
    }
    {
      auto b = std::vector<uint8_t>(64, 0x41);
      b.push_back(0x80);
      c.push_back({"lone_continuation_tail", std::move(b), 64, 0,
                   simdutf::error_code::TOO_LONG, 64});
    }
    {
      auto b = std::vector<uint8_t>(60, 0x41);
      b.push_back(0xF0);
      b.push_back(0x9F);
      b.push_back(0x8C);
      c.push_back({"truncated_four_byte_tail", std::move(b), 62, 0,
                   simdutf::error_code::TOO_SHORT, 60});
    }
    {
      std::vector<uint8_t> b = {0xF0, 0x9F, 0x98, 0x80, 0x41, 0xE4, 0xB8,
                                 0xAD, 0xE2, 0x82, 0xC0, 0x80, 0xED, 0xA0,
                                 0x80, 0xC2, 0xA9, 0x5A};
      c.push_back({"error_chain", std::move(b), 9, 0,
                   simdutf::error_code::TOO_SHORT, 8});
    }
    {
      auto b = repeat_seq({0xF0, 0x9F, 0x98, 0x80}, 128);
      b.push_back(0xFF);
      c.push_back({"dense_emoji_then_invalid", std::move(b), 258, 0,
                   simdutf::error_code::HEADER_BITS, 512});
    }
    return c;
  }();
  return cases;
}

// Minimal independent strict decoder: logical UTF-16 units of the valid
// prefix plus the first error.
struct Oracle {
  simdutf::error_code error = simdutf::error_code::SUCCESS;
  size_t offset = 0;
  std::vector<uint16_t> units;
};

Oracle oracle_decode(const std::vector<uint8_t> &b) {
  Oracle o;
  size_t pos = 0;
  while (pos < b.size()) {
    uint8_t l = b[pos];
    if (l < 0x80) {
      o.units.push_back(l);
      ++pos;
      continue;
    }
    if ((l & 0xE0) == 0xC0) {
      if (pos + 1 >= b.size() || (b[pos + 1] & 0xC0) != 0x80) {
        o.error = simdutf::error_code::TOO_SHORT;
        o.offset = pos;
        return o;
      }
      uint32_t cp = (l & 0x1F) << 6 | (b[pos + 1] & 0x3F);
      if (cp < 0x80) {
        o.error = simdutf::error_code::OVERLONG;
        o.offset = pos;
        return o;
      }
      o.units.push_back(uint16_t(cp));
      pos += 2;
    } else if ((l & 0xF0) == 0xE0) {
      if (pos + 2 >= b.size() || (b[pos + 1] & 0xC0) != 0x80 ||
          (b[pos + 2] & 0xC0) != 0x80) {
        o.error = simdutf::error_code::TOO_SHORT;
        o.offset = pos;
        return o;
      }
      uint32_t cp = (l & 0x0F) << 12 | (b[pos + 1] & 0x3F) << 6 |
                    (b[pos + 2] & 0x3F);
      if (cp < 0x800) {
        o.error = simdutf::error_code::OVERLONG;
        o.offset = pos;
        return o;
      }
      if (0xD7FF < cp && cp < 0xE000) {
        o.error = simdutf::error_code::SURROGATE;
        o.offset = pos;
        return o;
      }
      o.units.push_back(uint16_t(cp));
      pos += 3;
    } else if ((l & 0xF8) == 0xF0) {
      if (pos + 3 >= b.size() || (b[pos + 1] & 0xC0) != 0x80 ||
          (b[pos + 2] & 0xC0) != 0x80 || (b[pos + 3] & 0xC0) != 0x80) {
        o.error = simdutf::error_code::TOO_SHORT;
        o.offset = pos;
        return o;
      }
      uint32_t cp = (l & 0x07) << 18 | (b[pos + 1] & 0x3F) << 12 |
                    (b[pos + 2] & 0x3F) << 6 | (b[pos + 3] & 0x3F);
      if (cp <= 0xFFFF) {
        o.error = simdutf::error_code::OVERLONG;
        o.offset = pos;
        return o;
      }
      if (cp > 0x10FFFF) {
        o.error = simdutf::error_code::TOO_LARGE;
        o.offset = pos;
        return o;
      }
      cp -= 0x10000;
      o.units.push_back(uint16_t(0xD800 + ((cp >> 10) & 0x3FF)));
      o.units.push_back(uint16_t(0xDC00 + (cp & 0x3FF)));
      pos += 4;
    } else if ((l & 0xC0) == 0x80) {
      o.error = simdutf::error_code::TOO_LONG;
      o.offset = pos;
      return o;
    } else {
      o.error = simdutf::error_code::HEADER_BITS;
      o.offset = pos;
      return o;
    }
  }
  return o;
}

void fill_canary(char16_t *out, size_t bound) {
  for (size_t i = 0; i < kCanary; ++i)
    out[bound + i] = static_cast<char16_t>(kCanaryWord + uint16_t(i));
}

bool canary_intact(const char16_t *out, size_t bound) {
  for (size_t i = 0; i < kCanary; ++i) {
    if (uint16_t(out[bound + i]) != uint16_t(kCanaryWord + uint16_t(i)))
      return false;
  }
  return true;
}

bool le_units_equal(const char16_t *out, const std::vector<uint16_t> &want,
                    size_t n) {
  for (size_t i = 0; i < n; ++i) {
    uint16_t raw;
    std::memcpy(&raw, &out[i], sizeof(raw));
    if (raw != want[i])
      return false;
  }
  return true;
}

} // namespace

TEST(capacity_table_matches_length_entry) {
  for (const FixedCase &tc : fixed_cases()) {
    size_t L = implementation.utf16_length_from_utf8(
        reinterpret_cast<const char *>(tc.bytes.data()), tc.bytes.size());
    ASSERT_EQUAL(L, tc.bound);
  }
}

TEST(legacy_entries_never_cross_the_bound) {
  for (const FixedCase &tc : fixed_cases()) {
    const char *data = reinterpret_cast<const char *>(tc.bytes.data());
    Oracle oracle = oracle_decode(tc.bytes);

    std::vector<char16_t> out(tc.bound + kCanary);
    fill_canary(out.data(), tc.bound);
    size_t ret_le =
        implementation.convert_utf8_to_utf16le(data, tc.bytes.size(), out.data());
    ASSERT_TRUE(canary_intact(out.data(), tc.bound));
    if (tc.error == simdutf::error_code::SUCCESS) {
      ASSERT_EQUAL(ret_le, tc.bound);
      ASSERT_TRUE(le_units_equal(out.data(), oracle.units, tc.bound));
    } else {
      ASSERT_EQUAL(ret_le, 0u);
    }

    fill_canary(out.data(), tc.bound);
    size_t ret_be =
        implementation.convert_utf8_to_utf16be(data, tc.bytes.size(), out.data());
    ASSERT_TRUE(canary_intact(out.data(), tc.bound));
    if (tc.error == simdutf::error_code::SUCCESS) {
      ASSERT_EQUAL(ret_be, tc.bound);
    } else {
      ASSERT_EQUAL(ret_be, 0u);
    }

    auto rle = implementation.convert_utf8_to_utf16le_with_errors(
        data, tc.bytes.size(), out.data());
    ASSERT_TRUE(canary_intact(out.data(), tc.bound));
    if (tc.error == simdutf::error_code::SUCCESS) {
      ASSERT_EQUAL(int(rle.error), int(simdutf::error_code::SUCCESS));
      ASSERT_EQUAL(rle.count, tc.bound);
      ASSERT_TRUE(le_units_equal(out.data(), oracle.units, tc.bound));
    } else {
      ASSERT_EQUAL(int(rle.error), int(tc.error));
      ASSERT_EQUAL(rle.count, tc.error_offset);
    }

    auto rbe = implementation.convert_utf8_to_utf16be_with_errors(
        data, tc.bytes.size(), out.data());
    ASSERT_TRUE(canary_intact(out.data(), tc.bound));
    if (tc.error == simdutf::error_code::SUCCESS) {
      ASSERT_EQUAL(int(rbe.error), int(simdutf::error_code::SUCCESS));
      ASSERT_EQUAL(rbe.count, tc.bound);
    } else {
      ASSERT_EQUAL(int(rbe.error), int(tc.error));
      ASSERT_EQUAL(rbe.count, tc.error_offset);
    }
  }
}

TEST(bounded_entry_exact_and_short_lifecycle) {
  for (const FixedCase &tc : fixed_cases()) {
    const char *data = reinterpret_cast<const char *>(tc.bytes.data());
    Oracle oracle = oracle_decode(tc.bytes);

    // Exact capacity: legal input COMPLETE with the oracle content; invalid
    // input FAILs at the stable table position with its deterministic prefix.
    std::vector<char16_t> out(tc.bound + kCanary, char16_t(0x1234));
    auto r = simdutf::convert_utf8_to_utf16le_with_capacity(
        data, tc.bytes.size(), out.data(), tc.bound);
    if (tc.error == simdutf::error_code::SUCCESS) {
      ASSERT_EQUAL(int(r.status),
                   int(simdutf::utf16_capacity_status::complete));
      ASSERT_EQUAL(r.written, tc.bound);
      ASSERT_EQUAL(int(r.error), int(simdutf::error_code::SUCCESS));
      ASSERT_TRUE(le_units_equal(out.data(), oracle.units, r.written));
    } else {
      ASSERT_EQUAL(int(r.status), int(simdutf::utf16_capacity_status::failed));
      ASSERT_EQUAL(int(r.error), int(tc.error));
      ASSERT_EQUAL(r.error_offset, tc.error_offset);
      ASSERT_EQUAL(r.written, oracle.units.size());
      ASSERT_TRUE(le_units_equal(out.data(), oracle.units, r.written));
    }

    // One unit short only applies to legal samples.
    if (tc.error == simdutf::error_code::SUCCESS && tc.bound > 0) {
      const size_t cap = tc.bound - 1;
      std::vector<char16_t> short_out(cap + kCanary, char16_t(0x5A5A));
      fill_canary(short_out.data(), cap);
      auto s = simdutf::convert_utf8_to_utf16le_with_capacity(
          data, tc.bytes.size(), short_out.data(), cap);
      ASSERT_EQUAL(int(s.status),
                   int(simdutf::utf16_capacity_status::stopped));
      ASSERT_EQUAL(int(s.error),
                   int(simdutf::error_code::OUTPUT_BUFFER_TOO_SMALL));
      ASSERT_EQUAL(s.written, tc.short_written);
      ASSERT_TRUE(s.written <= cap);
      // The stored prefix is the oracle prefix and contains no split pair.
      std::vector<uint16_t> prefix(oracle.units.begin(),
                                   oracle.units.begin() + s.written);
      ASSERT_TRUE(le_units_equal(short_out.data(), prefix, s.written));
      ASSERT_TRUE(canary_intact(short_out.data(), cap));

      // Retry with corrected capacity from the untouched full input.
      std::vector<uint8_t> snapshot = tc.bytes;
      std::vector<char16_t> retry(tc.bound);
      auto rr = simdutf::convert_utf8_to_utf16le_with_capacity(
          data, tc.bytes.size(), retry.data(), tc.bound);
      ASSERT_TRUE(tc.bytes == snapshot);
      ASSERT_EQUAL(int(rr.status),
                   int(simdutf::utf16_capacity_status::complete));
      ASSERT_EQUAL(rr.written, tc.bound);
      ASSERT_TRUE(le_units_equal(retry.data(), oracle.units, tc.bound));
    }
  }
}

TEST(bounded_surrogate_pair_is_atomic_under_short_capacity) {
  // 16 emoji = 32 units. With 31 units of room the 16th pair needs two slots;
  // the entry must STOP after the 15 complete pairs (30 units) and must not
  // write the high surrogate into the last slot.
  auto b = repeat_seq({0xF0, 0x9F, 0x98, 0x80}, 16);
  std::vector<char16_t> out(31 + 8, char16_t(0x0000));
  auto r = simdutf::convert_utf8_to_utf16le_with_capacity(
      reinterpret_cast<const char *>(b.data()), b.size(), out.data(), 31);
  ASSERT_EQUAL(int(r.status), int(simdutf::utf16_capacity_status::stopped));
  ASSERT_EQUAL(r.written, 30u);
  ASSERT_EQUAL(uint16_t(out[29]), uint16_t(0xDE00)); // low half of pair 15
  // Slot 30 (the would-be high surrogate of pair 16) stays at its fill value.
  ASSERT_EQUAL(uint16_t(out[30]), uint16_t(0x0000));
}

TEST(bounded_prefix_is_deterministic_and_order_independent) {
  const FixedCase &tc = fixed_cases()[6]; // error_chain (18-byte composite)
  Oracle oracle = oracle_decode(tc.bytes);
  std::string first;
  for (int rep = 0; rep < 5; ++rep) {
    std::vector<char16_t> out(tc.bound + 8, char16_t(rep & 1 ? 0x1111 : 0x2222));
    auto r = simdutf::convert_utf8_to_utf16be_with_capacity(
        reinterpret_cast<const char *>(tc.bytes.data()), tc.bytes.size(),
        out.data(), tc.bound);
    ASSERT_EQUAL(int(r.status), int(simdutf::utf16_capacity_status::failed));
    ASSERT_EQUAL(r.error_offset, tc.error_offset);
    // BE output: compare via the library BE entry's expected bytes by using
    // the bounded BE result against a byte-swapped oracle.
    std::vector<uint16_t> be_units = oracle.units;
    for (uint16_t &u : be_units)
      u = uint16_t((u >> 8) | (u << 8));
    ASSERT_TRUE(le_units_equal(out.data(), be_units, r.written));
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%d/%zu/%d", int(r.status), r.written,
                   int(r.error));
    if (rep == 0)
      first = buf;
    else
      ASSERT_TRUE(std::string(buf) == first);
  }

  // Reusing one output buffer across different cases and orders gives the same
  // result as fresh buffers: no state is retained by the stateless entry.
  std::vector<char16_t> reused(4096, char16_t(0x7777));
  for (const FixedCase &other : fixed_cases()) {
    auto r = simdutf::convert_utf8_to_utf16_with_capacity(
        reinterpret_cast<const char *>(other.bytes.data()), other.bytes.size(),
        reused.data(), reused.size());
    Oracle o = oracle_decode(other.bytes);
    size_t expected_written =
        other.error == simdutf::error_code::SUCCESS ? other.bound : o.units.size();
    ASSERT_EQUAL(r.written, expected_written);
  }
}

TEST(bounded_matches_active_implementation_on_deterministic_inputs) {
  // Fixed-seed LCG-generated legal mixed input; no random device or ordering
  // dependence. The bounded scalar entry and the active SIMD entry must agree
  // on length and content at the precheck-sized capacity.
  uint64_t state = 0x123456789ABCDEF0ULL;
  auto rnd = [&]() -> uint32_t {
    state = state * 6364136223846793005ULL + 1442695040888963407ULL;
    return uint32_t(state >> 33);
  };
  for (size_t trial = 0; trial < 64; ++trial) {
    std::vector<uint8_t> b;
    size_t points = 20 + rnd() % 120;
    for (size_t i = 0; i < points; ++i) {
      uint32_t kind = rnd() % 4;
      if (kind == 0) {
        b.push_back(uint8_t(rnd() % 0x80));
      } else if (kind == 1) {
        uint32_t cp = 0x80 + rnd() % (0x800 - 0x80);
        b.push_back(uint8_t(0xC0 | (cp >> 6)));
        b.push_back(uint8_t(0x80 | (cp & 0x3F)));
      } else if (kind == 2) {
        uint32_t cp = 0x800 + rnd() % (0xD800 - 0x800);
        b.push_back(uint8_t(0xE0 | (cp >> 12)));
        b.push_back(uint8_t(0x80 | ((cp >> 6) & 0x3F)));
        b.push_back(uint8_t(0x80 | (cp & 0x3F)));
      } else {
        uint32_t cp = 0x10000 + rnd() % (0x110000 - 0x10000);
        b.push_back(uint8_t(0xF0 | (cp >> 18)));
        b.push_back(uint8_t(0x80 | ((cp >> 12) & 0x3F)));
        b.push_back(uint8_t(0x80 | ((cp >> 6) & 0x3F)));
        b.push_back(uint8_t(0x80 | (cp & 0x3F)));
      }
    }
    size_t L = implementation.utf16_length_from_utf8(
        reinterpret_cast<const char *>(b.data()), b.size());
    Oracle o = oracle_decode(b);
    ASSERT_EQUAL(o.error, simdutf::error_code::SUCCESS);
    ASSERT_EQUAL(o.units.size(), L);

    std::vector<char16_t> fast(L);
    size_t got = implementation.convert_utf8_to_utf16le(
        reinterpret_cast<const char *>(b.data()), b.size(), fast.data());
    ASSERT_EQUAL(got, L);
    ASSERT_TRUE(le_units_equal(fast.data(), o.units, L));

    std::vector<char16_t> bounded(L);
    auto r = simdutf::convert_utf8_to_utf16le_with_capacity(
        reinterpret_cast<const char *>(b.data()), b.size(), bounded.data(), L);
    ASSERT_EQUAL(int(r.status), int(simdutf::utf16_capacity_status::complete));
    ASSERT_EQUAL(r.written, L);
    ASSERT_TRUE(le_units_equal(bounded.data(), o.units, L));
    ASSERT_TRUE(std::memcmp(fast.data(), bounded.data(), L * sizeof(char16_t)) == 0);
  }
}

TEST_MAIN
