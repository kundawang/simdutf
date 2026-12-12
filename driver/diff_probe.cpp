// Differential probe: compare every runtime implementation against the
// scalar/fallback reference over randomized and boundary-stress inputs for
// both conversion directions and the full round trip.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "simdutf.h"

using simdutf::implementation;

static int g_failures = 0;

static void diff_one(const implementation *ref, const implementation *impl,
                     const std::vector<uint8_t> &u8in, const char *label) {
  const char *in = reinterpret_cast<const char *>(u8in.data());
  const size_t n = u8in.size();

  const bool ref_valid = ref->validate_utf8(in, n);
  const bool tst_valid = impl->validate_utf8(in, n);
  if (ref_valid != tst_valid) {
    std::printf("VALIDATE MISMATCH [%s] n=%zu ref=%d tst=%d\n", label, n,
                ref_valid, tst_valid);
    ++g_failures;
    return;
  }
  if (!ref_valid)
    return;

  const size_t ref16len = ref->utf16_length_from_utf8(in, n);
  const size_t tst16len = impl->utf16_length_from_utf8(in, n);
  if (ref16len != tst16len) {
    std::printf("LEN MISMATCH [%s] n=%zu ref=%zu tst=%zu\n", label, n,
                ref16len, tst16len);
    ++g_failures;
    return;
  }

  std::vector<char16_t> ref16(ref16len + 4, char16_t{0x1111});
  std::vector<char16_t> tst16(tst16len + 4, char16_t{0x2222});
  const size_t rw =
      ref->convert_utf8_to_utf16le(in, n, ref16.data());
  const size_t tw =
      impl->convert_utf8_to_utf16le(in, n, tst16.data());
  if (rw != tw ||
      std::memcmp(ref16.data(), tst16.data(), rw * 2) != 0) {
    std::printf("UTF8->UTF16 MISMATCH [%s] n=%zu rw=%zu tw=%zu\n", label, n,
                rw, tw);
    ++g_failures;
    return;
  }

  const size_t ref8len = ref->utf8_length_from_utf16le(ref16.data(), rw);
  const size_t tst8len = impl->utf8_length_from_utf16le(tst16.data(), tw);
  if (ref8len != tst8len || ref8len != n) {
    std::printf("BACK-LEN MISMATCH [%s] n=%zu ref8=%zu tst8=%zu\n", label, n,
                ref8len, tst8len);
    ++g_failures;
    return;
  }
  std::vector<char> ref8(ref8len + 4, char{0});
  std::vector<char> tst8(tst8len + 4, char{0});
  const size_t rb =
      ref->convert_utf16le_to_utf8(ref16.data(), rw, ref8.data());
  const size_t tb =
      impl->convert_utf16le_to_utf8(tst16.data(), tw, tst8.data());
  if (rb != tb || std::memcmp(ref8.data(), tst8.data(), rb) != 0) {
    std::printf("UTF16->UTF8 MISMATCH [%s] n=%zu rb=%zu tb=%zu\n", label, n,
                rb, tb);
    ++g_failures;
    return;
  }
  if (rb != n || std::memcmp(ref8.data(), in, n) != 0) {
    std::printf("ROUNDTRIP MISMATCH [%s] n=%zu rb=%zu\n", label, n, rb);
    ++g_failures;
  }
}

int main() {
  const auto &all = simdutf::get_available_implementations();
  std::vector<const implementation *> impls;
  const implementation *ref = nullptr;
  for (const implementation *i : all) {
    if (!i->supported_by_runtime_system())
      continue;
    impls.push_back(i);
    if (i->name() == "fallback")
      ref = i;
  }
  if (!ref)
    ref = impls.front();
  std::printf("reference=%s; comparing %zu implementations\n",
              std::string(ref->name()).c_str(), impls.size());

  std::mt19937_64 rng(0xC0FFEEULL);
  std::uniform_int_distribution<int> cp_pick(0, 99);
  auto random_codepoint = [&]() -> uint32_t {
    int bucket = cp_pick(rng);
    if (bucket < 55)
      return uint32_t(rng() % 0x80);                 // ASCII
    if (bucket < 75)
      return 0x80 + uint32_t(rng() % (0x800 - 0x80)); // 2-byte
    if (bucket < 90) {                                // 3-byte, avoid surrogates
      uint32_t v = 0x800 + uint32_t(rng() % (0x10000 - 0x800));
      if (v >= 0xD800 && v <= 0xDFFF)
        v = 0xE000;
      return v;
    }
    return 0x10000 + uint32_t(rng() % (0x110000 - 0x10000)); // astral
  };
  auto encode_u8 = [](uint32_t cp, std::vector<uint8_t> &out) {
    if (cp < 0x80)
      out.push_back(uint8_t(cp));
    else if (cp < 0x800) {
      out.push_back(uint8_t(0xC0 | (cp >> 6)));
      out.push_back(uint8_t(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
      out.push_back(uint8_t(0xE0 | (cp >> 12)));
      out.push_back(uint8_t(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(uint8_t(0x80 | (cp & 0x3F)));
    } else {
      out.push_back(uint8_t(0xF0 | (cp >> 18)));
      out.push_back(uint8_t(0x80 | ((cp >> 12) & 0x3F)));
      out.push_back(uint8_t(0x80 | ((cp >> 6) & 0x3F)));
      out.push_back(uint8_t(0x80 | (cp & 0x3F)));
    }
  };

  // Randomized lengths, with extra weight around SIMD block boundaries:
  // 31/32 code units for utf16->utf8 blocks and 64 bytes for utf8->utf16.
  for (int iter = 0; iter < 200000 && g_failures < 40; ++iter) {
    size_t target;
    const int shape = iter % 10;
    if (shape < 3)
      target = 20 + rng() % 40;                 // around 31/32
    else if (shape < 5)
      target = 55 + rng() % 25;                 // around 64 bytes
    else
      target = 1 + rng() % 300;
    std::vector<uint8_t> u8;
    u8.reserve(target * 2);
    // sprinkle embedded NULs deliberately
    while (u8.size() < target) {
      uint32_t cp = (rng() % 40 == 0) ? 0u : random_codepoint();
      encode_u8(cp, u8);
    }
    for (const implementation *impl : impls) {
      diff_one(ref, impl, u8, "random");
    }
  }

  // Deterministic boundary stress: strings of a repeated astral character at
  // every length 1..140 (surrogate pairs crossing 31-CU blocks).
  for (size_t reps = 1; reps <= 70 && g_failures < 40; ++reps) {
    std::vector<uint8_t> u8;
    for (size_t k = 0; k < reps; ++k)
      encode_u8(0x1F600, u8);
    for (const implementation *impl : impls)
      diff_one(ref, impl, u8, "astral-boundary");
  }
  // NUL-heavy strings across the same boundaries.
  for (size_t len = 1; len <= 140 && g_failures < 40; ++len) {
    std::vector<uint8_t> u8(len, 0);
    for (const implementation *impl : impls)
      diff_one(ref, impl, u8, "nul-boundary");
  }

  std::printf(g_failures ? "DIFF FAILED: %d mismatch(es)\n"
                         : "DIFF COMPLETE: no mismatches\n",
              g_failures);
  return g_failures ? 1 : 0;
}
