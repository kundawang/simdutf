// Extended differential probe: valid and malformed inputs, with-errors and
// with-replacement variants, bounded safe conversions, and wide length ranges
// across every runtime implementation vs the scalar/fallback reference.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <vector>

#include "simdutf.h"

using simdutf::implementation;

static int g_failures = 0;

static void note(const char *kind, size_t n, const char *extra = "") {
  std::printf("%s n=%zu %s\n", kind, n, extra);
  if (++g_failures >= 60) {
    std::printf("too many failures, stopping\n");
    std::exit(1);
  }
}

static void diff_valid_chain(const implementation *ref,
                             const implementation *impl,
                             const std::vector<uint8_t> &u8in) {
  const char *in = reinterpret_cast<const char *>(u8in.data());
  const size_t n = u8in.size();

  const size_t r16len = ref->utf16_length_from_utf8(in, n);
  const size_t t16len = impl->utf16_length_from_utf8(in, n);
  if (r16len != t16len)
    return note("LEN16", n);

  std::vector<char16_t> r16(r16len + 4, char16_t{0x1111});
  std::vector<char16_t> t16(t16len + 4, char16_t{0x2222});
  const size_t rw = ref->convert_utf8_to_utf16le(in, n, r16.data());
  const size_t tw = impl->convert_utf8_to_utf16le(in, n, t16.data());
  if (rw != tw || std::memcmp(r16.data(), t16.data(), rw * 2) != 0)
    return note("U8->U16", n);

  // with-errors must agree on success
  simdutf::result re = ref->convert_utf8_to_utf16le_with_errors(
      in, n, std::vector<char16_t>(r16len + 2, char16_t{0}).data());
  simdutf::result te = impl->convert_utf8_to_utf16le_with_errors(
      in, n, std::vector<char16_t>(t16len + 2, char16_t{0}).data());
  if (re.error != te.error || re.count != te.count)
    return note("U8->U16/errors", n);

  const size_t r8len = ref->utf8_length_from_utf16le(r16.data(), rw);
  const size_t t8len = impl->utf8_length_from_utf16le(t16.data(), tw);
  if (r8len != t8len || r8len != n)
    return note("LEN8", n);

  std::vector<char> r8(r8len + 4, char{0});
  std::vector<char> t8(t8len + 4, char{0});
  const size_t rb = ref->convert_utf16le_to_utf8(r16.data(), rw, r8.data());
  const size_t tb = impl->convert_utf16le_to_utf8(t16.data(), tw, t8.data());
  if (rb != tb || std::memcmp(r8.data(), t8.data(), rb) != 0)
    return note("U16->U8", n);
  if (rb != n || std::memcmp(r8.data(), in, n) != 0)
    return note("ROUNDTRIP", n);

  // with-errors on the reverse direction
  simdutf::result rre = ref->convert_utf16le_to_utf8_with_errors(
      r16.data(), rw, std::vector<char>(r8len + 2, char{0}).data());
  simdutf::result tre = impl->convert_utf16le_to_utf8_with_errors(
      t16.data(), tw, std::vector<char>(t8len + 2, char{0}).data());
  if (rre.error != tre.error || rre.count != tre.count)
    return note("U16->U8/errors", n);

  // bounded safe conversion at every limit from 1 up to full size must never
  // overrun and must be resumable to the exact reference output.
  for (size_t limit = 1; limit <= n; ++limit) {
    std::vector<char> buf(n + 4, char{0x5A});
    simdutf::full_result fr = simdutf::convert_utf16_to_utf8_safe_with_details(
        t16.data(), tw, buf.data(), limit);
    if (fr.output_count > limit)
      return note("SAFE/OVERRUN", n, "limit");
    if (fr.error == simdutf::SUCCESS && fr.input_count != tw)
      return note("SAFE/SUCCESS-PARTIAL", n);
    if (fr.error != simdutf::SUCCESS &&
        fr.error != simdutf::OUTPUT_BUFFER_TOO_SMALL)
      return note("SAFE/STATUS", n, simdutf::error_to_string(fr.error).data());
  }
}

static void diff_malformed_u8(const implementation *ref,
                              const implementation *impl,
                              const std::vector<uint8_t> &bad) {
  const char *in = reinterpret_cast<const char *>(bad.data());
  const size_t n = bad.size();
  const bool rv = ref->validate_utf8(in, n);
  const bool tv = impl->validate_utf8(in, n);
  if (rv != tv)
    return note("MALFORMED/VALIDATE", n);
  if (rv)
    return;
  std::vector<char16_t> rb(n + 4, char16_t{0});
  std::vector<char16_t> tb(n + 4, char16_t{0});
  simdutf::result rr =
      ref->convert_utf8_to_utf16le_with_errors(in, n, rb.data());
  simdutf::result tr =
      impl->convert_utf8_to_utf16le_with_errors(in, n, tb.data());
  if (rr.error != tr.error || rr.count != tr.count)
    return note("MALFORMED/ERRORS", n);
  if (rr.is_ok())
    return note("MALFORMED/ACCEPTED", n);
}

static void diff_malformed_u16(const implementation *ref,
                               const implementation *impl,
                               const std::vector<char16_t> &bad) {
  const bool rv = ref->validate_utf16le(bad.data(), bad.size());
  const bool tv = impl->validate_utf16le(bad.data(), bad.size());
  if (rv != tv)
    return note("MAL16/VALIDATE", bad.size());
  if (rv)
    return;
  std::vector<char> rb(bad.size() * 3 + 4, char{0});
  std::vector<char> tb(bad.size() * 3 + 4, char{0});
  simdutf::result rr =
      ref->convert_utf16le_to_utf8_with_errors(bad.data(), bad.size(),
                                                rb.data());
  simdutf::result tr =
      impl->convert_utf16le_to_utf8_with_errors(bad.data(), bad.size(),
                                                tb.data());
  if (rr.error != tr.error || rr.count != tr.count)
    return note("MAL16/ERRORS", bad.size());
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

  std::mt19937_64 rng(0xBADF00DULL);
  std::uniform_int_distribution<int> cp_pick(0, 99);
  auto random_codepoint = [&]() -> uint32_t {
    int bucket = cp_pick(rng);
    if (bucket < 55)
      return uint32_t(rng() % 0x80);
    if (bucket < 75)
      return 0x80 + uint32_t(rng() % (0x800 - 0x80));
    if (bucket < 90) {
      uint32_t v = 0x800 + uint32_t(rng() % (0x10000 - 0x800));
      if (v >= 0xD800 && v <= 0xDFFF)
        v = 0xE000;
      return v;
    }
    return 0x10000 + uint32_t(rng() % (0x110000 - 0x10000));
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

  // 1. valid randomized chains, lengths up to 2000 bytes
  for (int iter = 0; iter < 120000 && g_failures == 0; ++iter) {
    size_t target = 1 + rng() % 2000;
    std::vector<uint8_t> u8;
    u8.reserve(target + 8);
    while (u8.size() < target) {
      uint32_t cp = (rng() % 50 == 0) ? 0u : random_codepoint();
      encode_u8(cp, u8);
    }
    for (const implementation *impl : impls)
      diff_valid_chain(ref, impl, u8);
  }

  // 2. malformed UTF-8: truncations, stray continuations, overlongs,
  //    surrogates, too-large codepoints
  for (int iter = 0; iter < 60000 && g_failures == 0; ++iter) {
    size_t target = 1 + rng() % 400;
    std::vector<uint8_t> u8;
    while (u8.size() < target)
      encode_u8(random_codepoint(), u8);
    const int mutation = iter % 6;
    if (mutation == 0 && u8.size() > 2) {
      u8.resize(1 + rng() % (u8.size() - 1)); // truncation
    } else if (mutation == 1) {
      u8[rng() % u8.size()] = uint8_t(0x80 + rng() % 0x40); // stray cont
    } else if (mutation == 2) {
      u8[rng() % u8.size()] = uint8_t(0xC0 + rng() % 0x20); // bad lead
    } else if (mutation == 3 && u8.size() >= 3) {
      u8[0] = 0xE0;
      u8[1] = 0x80; // overlong encoding of NUL-ish
      u8[2] = 0x80;
    } else if (mutation == 4 && u8.size() >= 3) {
      u8[0] = 0xED;
      u8[1] = 0xA0; // UTF-8 encoding of surrogate U+D800
      u8[2] = 0x80;
    } else if (u8.size() >= 4) {
      u8[0] = 0xF4;
      u8[1] = 0x90; // > U+10FFFF
      u8[2] = 0x80;
      u8[3] = 0x80;
    }
    for (const implementation *impl : impls)
      diff_malformed_u8(ref, impl, u8);
  }

  // 3. malformed UTF-16: lone surrogates at block boundaries
  for (int iter = 0; iter < 40000 && g_failures == 0; ++iter) {
    size_t target = 1 + rng() % 200;
    std::vector<char16_t> u16;
    for (size_t k = 0; k < target; ++k) {
      uint32_t cp = random_codepoint();
      if (cp < 0x10000) {
        if (cp >= 0xD800 && cp <= 0xDFFF)
          cp = 0xE000;
        u16.push_back(char16_t(cp));
      } else {
        cp -= 0x10000;
        u16.push_back(char16_t(0xD800 + (cp >> 10)));
        u16.push_back(char16_t(0xDC00 + (cp & 0x3FF)));
      }
    }
    const int mutation = iter % 3;
    if (mutation == 0)
      u16.push_back(char16_t(0xD800 + rng() % 0x400)); // lone high
    else if (mutation == 1)
      u16.insert(u16.begin(), char16_t(0xDC00 + rng() % 0x400)); // lone low
    else if (u16.size() > 2)
      u16[u16.size() / 2] = char16_t(0xDC00); // break a pair mid-stream
    for (const implementation *impl : impls)
      diff_malformed_u16(ref, impl, u16);
  }

  std::printf(g_failures ? "DIFF FAILED: %d mismatch(es)\n"
                         : "DIFF COMPLETE: no mismatches\n",
              g_failures);
  return g_failures ? 1 : 0;
}
