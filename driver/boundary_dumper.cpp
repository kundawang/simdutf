// Dump simdutf round-trip output for boundary-sweep inputs described in a
// JSON file. The Python oracle independently encodes the same codepoints and
// compares every byte/code unit, so verification does not rely on agreement
// between simdutf implementations alone.
//
// Input JSON: {"impl": "<name>|active", "cases": [{"id": str,
//   "codepoints": [int, ...]}, ...]}
// Output JSON: {"results": [{"id": str, "status": str,
//   "u16": [int], "u8_back": [int], "plan16": int, "plan8": int}, ...]}
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "simdutf.h"

namespace {
// Minimal JSON value reader sufficient for the fixed schema produced by the
// Python oracle generator (arrays of non-negative integers).
struct Parser {
  const std::string &s;
  size_t i = 0;
  explicit Parser(const std::string &str) : s(str) {}
  void skip_ws() {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\n' || s[i] == '\t' ||
                            s[i] == '\r'))
      ++i;
  }
  bool consume(char c) {
    skip_ws();
    if (i < s.size() && s[i] == c) {
      ++i;
      return true;
    }
    return false;
  }
  long long num() {
    skip_ws();
    long long v = 0;
    while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
      v = v * 10 + (s[i] - '0');
      ++i;
    }
    return v;
  }
  std::string str() {
    skip_ws();
    std::string out;
    if (i < s.size() && s[i] == '"') {
      ++i;
      while (i < s.size() && s[i] != '"') {
        out.push_back(s[i]);
        ++i;
      }
      if (i < s.size())
        ++i;
    }
    return out;
  }
};

void encode(uint32_t cp, std::vector<uint8_t> &out) {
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
}
} // namespace

int main(int argc, char **argv) {
  if (argc < 3) {
    std::fprintf(stderr, "usage: %s cases.json results.json [impl]\n",
                 argv[0]);
    return 2;
  }
  std::ifstream in(argv[1]);
  std::stringstream ss;
  ss << in.rdbuf();
  const std::string doc = ss.str();

  Parser p(doc);
  // locate "impl"
  size_t impl_pos = doc.find("\"impl\"");
  std::string impl_name = "active";
  if (impl_pos != std::string::npos) {
    Parser q(doc);
    q.i = impl_pos;
    q.str(); // "impl" key (str() consumes the opening quote itself)
    q.consume(':');
    impl_name = q.str();
  }
  if (impl_name != "active") {
    const auto *sel =
        simdutf::get_available_implementations()[impl_name];
    if (!sel || !sel->supported_by_runtime_system()) {
      std::fprintf(stderr, "impl %s unavailable\n", impl_name.c_str());
      return 2;
    }
    simdutf::get_active_implementation() = sel;
  }

  std::ostringstream out;
  out << "{\"impl\":\"" << impl_name << "\",\"results\":[";

  // walk each case object
  size_t pos = 0;
  bool first = true;
  while (true) {
    size_t key = doc.find("\"codepoints\"", pos);
    if (key == std::string::npos)
      break;
    Parser c(doc);
    c.i = key;
    c.str(); // "codepoints" key
    c.consume(':');
    c.consume('[');
    std::vector<uint32_t> cps;
    c.skip_ws();
    if (c.s[c.i] != ']') {
      while (true) {
        cps.push_back(uint32_t(c.num()));
        c.skip_ws();
        if (c.consume(']'))
          break;
        c.consume(',');
      }
    } else {
      c.consume(']');
    }
    pos = c.i;

    // find the id preceding this codepoints array
    size_t id_kw = doc.rfind("\"id\"", key);
    std::string id;
    if (id_kw != std::string::npos) {
      Parser ip(doc);
      ip.i = id_kw;
      ip.str(); // "id" key
      ip.consume(':');
      id = ip.str();
    }

    std::vector<uint8_t> u8;
    for (uint32_t cp : cps)
      encode(cp, u8);

    const size_t plan16 = simdutf::utf16_length_from_utf8(
        reinterpret_cast<const char *>(u8.data()), u8.size());
    std::vector<char16_t> u16(plan16 + 1, char16_t{0});
    simdutf::result fr = simdutf::convert_utf8_to_utf16_with_errors(
        reinterpret_cast<const char *>(u8.data()), u8.size(), u16.data());
    std::string status = "ERROR";
    std::vector<uint8_t> back;
    size_t plan8 = 0;
    if (fr.is_ok()) {
      status = "OK";
      plan8 = simdutf::utf8_length_from_utf16(u16.data(), fr.count);
      std::vector<char> b(plan8 + 1, char{0});
      simdutf::result rr = simdutf::convert_utf16_to_utf8_with_errors(
          u16.data(), fr.count, b.data());
      if (rr.is_ok()) {
        back.assign(b.begin(), b.begin() + rr.count);
      } else {
        status = "REVERSE_ERROR";
      }
    }

    if (!first)
      out << ",";
    first = false;
    out << "{\"id\":\"" << id << "\",\"status\":\"" << status
        << "\",\"plan16\":" << plan16 << ",\"plan8\":" << plan8
        << ",\"u16\":[";
    for (size_t k = 0; k < fr.count; ++k) {
      if (k)
        out << ",";
      out << uint32_t(uint16_t(u16[k]));
    }
    out << "],\"u8_back\":[";
    for (size_t k = 0; k < back.size(); ++k) {
      if (k)
        out << ",";
      out << unsigned(back[k]);
    }
    out << "]}";
  }
  out << "]}\n";

  std::ofstream of(argv[2], std::ios::binary);
  of << out.str();
  return 0;
}
