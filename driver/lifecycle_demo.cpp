// Lifecycle demonstration: drive the service through COMPLETE, STOPPED and
// FAILED transitions and assert the required invariants at each step.
//
//   1. a normal request COMPLETEs and is atomically published;
//   2. malformed requests STOP at a locatable complete-scalar boundary and
//      publish nothing, leaving the previous document byte-intact;
//   3. retrying corrected input COMPLETEs from a clean state;
//   4. the following request starts at a fresh buffer boundary;
//   5. an unwritable publish reports FAILED without touching the good file;
//   6. the empty string and embedded-NUL samples round-trip by explicit
//      length, never by NUL termination.
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

#include "expected_table.h"
#include "roundtrip_service.h"

namespace {
int failures = 0;
void check(bool cond, const std::string &name) {
  std::printf("  [%s] %s\n", cond ? "OK" : "FAIL", name.c_str());
  if (!cond)
    ++failures;
}

std::string read_file(const std::string &p) {
  std::ifstream f(p, std::ios::binary);
  return std::string((std::istreambuf_iterator<char>(f)),
                     std::istreambuf_iterator<char>());
}

const rt_expected::sample &find(const char *id) {
  for (size_t i = 0; i < rt_expected::sample_count; ++i)
    if (std::string(rt_expected::samples[i].id) == id)
      return rt_expected::samples[i];
  return rt_expected::samples[0];
}
} // namespace

int main(int argc, char **argv) {
  const std::string out =
      (argc >= 2) ? argv[1] : "results/lifecycle_demo.json";
  const auto &mixed = find("mixed_all");
  const auto &empty = find("ascii_empty");
  const auto &nul = find("embedded_nul");

  std::printf("== Step 1: normal request COMPLETEs and is published ==\n");
  rtservice::outcome o1 =
      rtservice::roundtrip(mixed.utf8_bytes, mixed.utf8_len);
  check(o1.status == rtservice::state::COMPLETE, "status COMPLETE");
  check(o1.utf16_code_units == mixed.utf16_len, "utf16 length matches table");
  check(o1.utf8_bytes == mixed.utf8_len, "utf8 length matches table");
  const std::string doc1 = "{\"step\":1,\"state\":\"COMPLETE\"}\n";
  check(rtservice::publish_atomic(out, doc1), "atomic publish ok");
  check(read_file(out) == doc1, "published content readable");

  std::printf("== Step 2: malformed input STOPs, nothing published ==\n");
  // Truncated 3-byte sequence: valid prefix "B", then an incomplete char.
  const uint8_t truncated3[] = {'B', 0xE4, 0xB8};
  rtservice::outcome o2 =
      rtservice::roundtrip(truncated3, sizeof(truncated3));
  check(o2.status == rtservice::state::STOPPED, "truncated -> STOPPED");
  check(o2.error_position > 0, "error position is locatable");
  check(o2.utf8.empty(), "no half-output committed on STOPPED");
  check(read_file(out) == doc1, "previous complete output intact");

  // Stray continuation byte at the start.
  const uint8_t stray[] = {0x80, 0x41};
  rtservice::outcome o2b = rtservice::roundtrip(stray, sizeof(stray));
  check(o2b.status == rtservice::state::STOPPED, "stray byte -> STOPPED");
  check(o2b.utf8.empty(), "still no half-output");
  check(read_file(out) == doc1, "prior output still intact");

  // Overlong encoding of NUL.
  const uint8_t overlong[] = {0xC0, 0x80};
  rtservice::outcome o2c =
      rtservice::roundtrip(overlong, sizeof(overlong));
  check(o2c.status == rtservice::state::STOPPED, "overlong -> STOPPED");

  std::printf("== Step 3: retry corrected input COMPLETEs cleanly ==\n");
  rtservice::outcome o3 =
      rtservice::roundtrip(mixed.utf8_bytes, mixed.utf8_len);
  check(o3.status == rtservice::state::COMPLETE, "retry -> COMPLETE");
  check(std::memcmp(o3.utf8.data(), mixed.utf8_bytes, mixed.utf8_len) == 0,
        "retry output equals encoding table");

  std::printf("== Step 4: next request starts at a clean boundary ==\n");
  rtservice::outcome o4 = rtservice::roundtrip(nul.utf8_bytes, nul.utf8_len);
  check(o4.status == rtservice::state::COMPLETE, "next request COMPLETE");
  check(o4.utf8.size() == nul.utf8_len &&
            std::memcmp(o4.utf8.data(), nul.utf8_bytes, nul.utf8_len) == 0,
        "next output has no residue from prior requests");

  std::printf("== Step 5: FAILED on unwritable publish, good file kept ==\n");
  const std::string bad_path = out + "/no/such/dir/doc";
  bool published = rtservice::publish_atomic(bad_path, "garbage");
  check(!published, "unwritable publish returns false (FAILED class)");
  check(read_file(out) == doc1, "good document untouched after failed publish");

  std::printf("== Step 6: empty string and embedded NUL semantics ==\n");
  rtservice::outcome oe =
      rtservice::roundtrip(empty.utf8_bytes, empty.utf8_len);
  check(oe.status == rtservice::state::COMPLETE && oe.utf8.empty() &&
            oe.utf16_code_units == 0 && oe.utf8_bytes == 0,
        "empty string round-trips to zero-length outputs");
  rtservice::outcome on =
      rtservice::roundtrip(nul.utf8_bytes, nul.utf8_len);
  check(on.status == rtservice::state::COMPLETE &&
            on.utf8.size() == nul.utf8_len,
        "embedded NUL preserved by explicit length (no tail loss)");
  check(std::memcmp(on.utf8.data(), nul.utf8_bytes, nul.utf8_len) == 0,
        "NUL-containing bytes match the table exactly");

  std::printf("\n%s: %d lifecycle check(s) failed\n",
              failures ? "LIFECYCLE FAILED" : "LIFECYCLE COMPLETE", failures);
  return failures ? 1 : 0;
}
