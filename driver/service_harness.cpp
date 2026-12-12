// Final acceptance driver for the round-trip service.
//
// Gate 1 - functional correctness & compatibility:
//   For every fixed sample (ASCII, BMP, non-BMP, empty string, embedded NUL),
//   the service's length pre-checks, one-way forward/reverse entry points and
//   full round trip are compared against the independent Python-codec table,
//   byte for byte and code unit for code unit. Repeated on every runtime
//   implementation.
//
// Gate 2 - state lifecycle:
//   * STOPPED on malformed input publishes nothing and keeps the previous
//     complete output byte-intact;
//   * a retry with corrected input COMPLETEs from a clean state;
//   * the next input starts at a fresh buffer boundary (no append/residue);
//   * repeated runs on the same fixed sample are byte-identical (no cache or
//     ordering dependence);
//   * each run emits a locatable COMPLETE/STOPPED/FAILED status and an
//     atomically published JSON report.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

#include "expected_table.h"
#include "roundtrip_service.h"
#include "simdutf.h"

namespace {

struct Failure {
  std::string where;
  std::string detail;
};
static std::vector<Failure> g_failures;
static void fail(const std::string &where, const std::string &detail) {
  g_failures.push_back({where, detail});
}

static std::string hex_of(const uint8_t *p, size_t n) {
  static const char *d = "0123456789abcdef";
  std::string s;
  for (size_t i = 0; i < n; ++i) {
    if (i)
      s.push_back(' ');
    s.push_back(d[p[i] >> 4]);
    s.push_back(d[p[i] & 0xF]);
  }
  return s;
}

static bool eq_u8(const uint8_t *a, const uint8_t *b, size_t n) {
  return std::memcmp(a, b, n) == 0;
}

using simdutf::implementation;
using rtservice::state;

// Gate 1 per-sample functional checks through the service API.
static void gate1_functional(const implementation *impl,
                             const rt_expected::sample &s) {
  const std::string tag =
      std::string(impl->name()) + "/" + s.id + "/gate1";

  const size_t p16 = rtservice::plan_utf16_len(s.utf8_bytes, s.utf8_len);
  if (p16 != s.utf16_len)
    fail(tag + "/plan16", "want " + std::to_string(s.utf16_len) + " got " +
                              std::to_string(p16));

  const auto *u16 = reinterpret_cast<const char16_t *>(s.utf16_code_units);
  const size_t p8 = rtservice::plan_utf8_len(u16, s.utf16_len);
  if (p8 != s.utf8_len)
    fail(tag + "/plan8", "want " + std::to_string(s.utf8_len) + " got " +
                             std::to_string(p8));

  // One-way forward entry point (fresh buffer, starts at offset zero).
  std::vector<char16_t> fwd(s.utf16_len + 2, char16_t{0});
  const size_t fw =
      rtservice::forward(s.utf8_bytes, s.utf8_len, fwd.data());
  if (fw != s.utf16_len ||
      std::memcmp(fwd.data(), s.utf16_code_units, s.utf16_len * 2) != 0)
    fail(tag + "/forward", "code units mismatch");

  // One-way reverse entry point.
  std::vector<uint8_t> rev(s.utf8_len + 2, uint8_t{0});
  const size_t rv = rtservice::reverse(u16, s.utf16_len, rev.data());
  if (rv != s.utf8_len || !eq_u8(rev.data(), s.utf8_bytes, s.utf8_len))
    fail(tag + "/reverse", "bytes mismatch");

  // Full service round trip with explicit lifecycle.
  rtservice::outcome o =
      rtservice::roundtrip(s.utf8_bytes, s.utf8_len);
  if (o.status != state::COMPLETE) {
    fail(tag + "/roundtrip/status",
         std::string("want COMPLETE got ") + rtservice::state_name(o.status));
    return;
  }
  if (o.utf16_code_units != s.utf16_len || o.utf8_bytes != s.utf8_len)
    fail(tag + "/roundtrip/lengths",
         "units=" + std::to_string(o.utf16_code_units) + " bytes=" +
             std::to_string(o.utf8_bytes));
  if (o.utf8.size() != s.utf8_len ||
      !eq_u8(o.utf8.data(), s.utf8_bytes, s.utf8_len))
    fail(tag + "/roundtrip/identity",
         "got [" + hex_of(o.utf8.data(), o.utf8.size()) + "] want [" +
             hex_of(s.utf8_bytes, s.utf8_len) + "]");

  // Embedded NUL and empty-string semantics must survive length-based APIs:
  // explicit length, not NUL termination, governs the result.
  if (s.utf16_len != fw)
    fail(tag + "/nul-length", "NUL affected the forward length");
}

// Gate 2a: malformed input stops with a locatable position and never
// overwrites a previously published complete document.
static void gate2_stop_keeps_prior_output(const implementation *impl,
                                          const std::string &report_path,
                                          const std::string &good_payload) {
  const std::string tag =
      std::string(impl->name()) + "/gate2/stop-keeps-output";

  // Publish a known complete document first.
  if (!rtservice::publish_atomic(report_path, good_payload)) {
    fail(tag + "/publish-good", "could not publish baseline document");
    return;
  }

  // Truncated 4-byte sequence (astral char missing its last byte).
  const uint8_t truncated[] = {0x41, 0xF0, 0x9F, 0x98}; // A + partial
  rtservice::outcome o =
      rtservice::roundtrip(truncated, sizeof(truncated));
  if (o.status != state::STOPPED) {
    fail(tag + "/status",
         std::string("want STOPPED got ") + rtservice::state_name(o.status));
    return;
  }
  if (o.error_position == 0 && sizeof(truncated) > 1)
    fail(tag + "/position", "error position not locatable");
  if (!o.utf8.empty())
    fail(tag + "/half-output", "STOPPED run carried output bytes");

  // The published document must be untouched by the failed attempt.
  std::FILE *fh = std::fopen(report_path.c_str(), "rb");
  if (!fh) {
    fail(tag + "/read-prior", "previous document vanished");
    return;
  }
  std::string seen;
  char buf[256];
  size_t r;
  while ((r = std::fread(buf, 1, sizeof(buf), fh)) > 0)
    seen.append(buf, r);
  std::fclose(fh);
  if (seen != good_payload)
    fail(tag + "/integrity",
         "STOPPED run overwrote the previous complete output");

  // A failed atomic publish to an unwritable location must also leave the
  // good document intact.
  const std::string bad_path = report_path + "/nonexistent-dir/doc";
  if (rtservice::publish_atomic(bad_path, "x"))
    fail(tag + "/publish-fail", "publishing into a bad path succeeded");
  fh = std::fopen(report_path.c_str(), "rb");
  std::string seen2;
  if (fh) {
    while ((r = std::fread(buf, 1, sizeof(buf), fh)) > 0)
      seen2.append(buf, r);
    std::fclose(fh);
  }
  if (seen2 != good_payload)
    fail(tag + "/integrity2", "failed publish clobbered the good document");
}

// Gate 2b: after a STOPPED request, retrying corrected input completes from
// a clean state, and the next input starts at a fresh buffer boundary.
static void gate2_retry_and_boundary(const implementation *impl,
                                     const rt_expected::sample &s,
                                     size_t index) {
  const std::string tag =
      std::string(impl->name()) + "/" + s.id + "/gate2/retry";

  // Failing request first.
  const uint8_t bad[] = {0x42, 0xE4, 0xB8}; // truncated 3-byte char
  rtservice::outcome bad_o = rtservice::roundtrip(bad, sizeof(bad));
  if (bad_o.status != state::STOPPED) {
    fail(tag + "/stop",
         std::string("want STOPPED got ") +
             rtservice::state_name(bad_o.status));
  }

  // Retry with the corrected, complete fixed sample.
  rtservice::outcome good =
      rtservice::roundtrip(s.utf8_bytes, s.utf8_len);
  if (good.status != state::COMPLETE ||
      !eq_u8(good.utf8.data(), s.utf8_bytes, s.utf8_len)) {
    fail(tag + "/retry", "retry after failure did not restore clean state");
  }

  // Another distinct request immediately after: must start at offset zero and
  // carry no residue from either prior request.
  const auto &other =
      rt_expected::samples[(index + 1) % rt_expected::sample_count];
  rtservice::outcome next =
      rtservice::roundtrip(other.utf8_bytes, other.utf8_len);
  if (next.status != state::COMPLETE ||
      !eq_u8(next.utf8.data(), other.utf8_bytes, other.utf8_len)) {
    fail(tag + "/next-boundary",
         "following request did not start at a clean boundary");
  }
}

// Gate 2c: repeatability - same fixed sample N times, interleaved, always
// identical; no cache/order dependence.
static void gate2_repeatability(const implementation *impl,
                                const rt_expected::sample &s) {
  const std::string tag =
      std::string(impl->name()) + "/" + s.id + "/gate2/repeat";
  std::vector<uint8_t> first;
  for (int run = 0; run < 5; ++run) {
    // Interleave a different sample on even runs to expose ordering residue.
    if (run % 2 == 0) {
      const auto &alt =
          rt_expected::samples[(run + 3) % rt_expected::sample_count];
      rtservice::roundtrip(alt.utf8_bytes, alt.utf8_len);
    }
    rtservice::outcome o =
        rtservice::roundtrip(s.utf8_bytes, s.utf8_len);
    if (o.status != state::COMPLETE) {
      fail(tag, std::string("run ") + std::to_string(run) + " not COMPLETE");
      return;
    }
    if (run == 0)
      first = o.utf8;
    else if (o.utf8 != first)
      fail(tag, std::string("run ") + std::to_string(run) +
                    " differed from run 0");
  }
  if (first.size() != s.utf8_len ||
      !eq_u8(first.data(), s.utf8_bytes, s.utf8_len))
    fail(tag, "repeated output diverged from the encoding table");
}

static std::string json_escape(std::string_view v) {
  std::string out;
  for (char c : v) {
    if (c == '"')
      out += "\\\"";
    else if (c == '\\')
      out += "\\\\";
    else if (c == '\n')
      out += "\\n";
    else
      out.push_back(c);
  }
  return out;
}

} // namespace

int main(int argc, char **argv) {
  const char *out_path =
      (argc >= 2) ? argv[1] : "results/service_report.json";
  const char *run_id = (argc >= 3) ? argv[2] : "service-run";

  const auto &impls = simdutf::get_available_implementations();
  size_t n_impl = 0, n_checks = 0;
  std::vector<std::string> names;

  for (const implementation *impl : impls) {
    if (!impl->supported_by_runtime_system())
      continue;
    simdutf::get_active_implementation() = impl;
    names.emplace_back(impl->name());
    ++n_impl;

    const std::string prior_path =
        std::string(out_path) + "." + std::string(impl->name()) + ".prior";
    const std::string good_payload =
        std::string("{\"complete\":\"") + std::string(impl->name()) + "\"}";

    for (size_t i = 0; i < rt_expected::sample_count; ++i) {
      const auto &s = rt_expected::samples[i];
      ++n_checks;
      gate1_functional(impl, s);
      gate2_retry_and_boundary(impl, s, i);
      gate2_repeatability(impl, s);
    }
    gate2_stop_keeps_prior_output(impl, prior_path, good_payload);
    std::remove(prior_path.c_str());
  }

  const bool ok = g_failures.empty();
  std::string json;
  json += "{\n  \"run_id\": \"" + json_escape(run_id) + "\",\n";
  json += std::string("  \"status\": \"") +
          (ok ? "COMPLETE" : "FAILED") + "\",\n";
  json += "  \"implementations\": [";
  for (size_t i = 0; i < names.size(); ++i) {
    if (i)
      json += ", ";
    json += "\"" + json_escape(names[i]) + "\"";
  }
  json += "],\n  \"sample_checks\": " + std::to_string(n_checks) + ",\n";
  json += "  \"failure_count\": " + std::to_string(g_failures.size()) +
          ",\n  \"failures\": [\n";
  for (size_t i = 0; i < g_failures.size(); ++i) {
    json += "    {\"where\": \"" + json_escape(g_failures[i].where) +
            "\", \"detail\": \"" + json_escape(g_failures[i].detail) + "\"}";
    if (i + 1 < g_failures.size())
      json += ",";
    json += "\n";
  }
  json += "  ]\n}\n";

  if (!rtservice::publish_atomic(out_path, json)) {
    std::fprintf(stderr, "FATAL: atomic publish failed for %s\n", out_path);
    return 3;
  }
  std::printf("%s: %s across %zu implementation(s), %zu sample checks, "
              "%zu failure(s) -> %s\n",
              run_id, ok ? "COMPLETE" : "FAILED", n_impl, n_checks,
              g_failures.size(), out_path);
  return ok ? 0 : 1;
}
