// GENERATED FILE - do not edit. Regenerate with gen_header.py.
#ifndef ROUNDTRIP_EXPECTED_TABLE_H
#define ROUNDTRIP_EXPECTED_TABLE_H
#include <cstddef>
#include <cstdint>
namespace rt_expected {
struct sample {
  const char *id;
  const uint8_t *utf8_bytes;
  size_t utf8_len;
  const uint16_t *utf16_code_units;
  size_t utf16_len;
  const uint8_t *utf16le_bytes;
  const uint8_t *utf16be_bytes;
  size_t utf16_byte_len;
};
static const uint8_t utf8_ascii_basic[] = {72,101,108,108,111,44,32,87,111,114,108,100,33};
static const uint16_t u16_ascii_basic[] = {72,101,108,108,111,44,32,87,111,114,108,100,33};
static const uint8_t u16le_ascii_basic[] = {72,0,101,0,108,0,108,0,111,0,44,0,32,0,87,0,111,0,114,0,108,0,100,0,33,0};
static const uint8_t u16be_ascii_basic[] = {0,72,0,101,0,108,0,108,0,111,0,44,0,32,0,87,0,111,0,114,0,108,0,100,0,33};
static const uint8_t utf8_ascii_empty[] = {};
static const uint16_t u16_ascii_empty[] = {};
static const uint8_t u16le_ascii_empty[] = {};
static const uint8_t u16be_ascii_empty[] = {};
static const uint8_t utf8_bmp_2byte[] = {99,97,102,195,169,32,114,195,169,115,117,109,195,169};
static const uint16_t u16_bmp_2byte[] = {99,97,102,233,32,114,233,115,117,109,233};
static const uint8_t u16le_bmp_2byte[] = {99,0,97,0,102,0,233,0,32,0,114,0,233,0,115,0,117,0,109,0,233,0};
static const uint8_t u16be_bmp_2byte[] = {0,99,0,97,0,102,0,233,0,32,0,114,0,233,0,115,0,117,0,109,0,233};
static const uint8_t utf8_bmp_3byte[] = {228,184,173,230,150,135,230,181,139,232,175,149};
static const uint16_t u16_bmp_3byte[] = {20013,25991,27979,35797};
static const uint8_t u16le_bmp_3byte[] = {45,78,135,101,75,109,213,139};
static const uint8_t u16be_bmp_3byte[] = {78,45,101,135,109,75,139,213};
static const uint8_t utf8_embedded_nul[] = {97,98,0,99,100,0,101,102};
static const uint16_t u16_embedded_nul[] = {97,98,0,99,100,0,101,102};
static const uint8_t u16le_embedded_nul[] = {97,0,98,0,0,0,99,0,100,0,0,0,101,0,102,0};
static const uint8_t u16be_embedded_nul[] = {0,97,0,98,0,0,0,99,0,100,0,0,0,101,0,102};
static const uint8_t utf8_only_nul[] = {0};
static const uint16_t u16_only_nul[] = {0};
static const uint8_t u16le_only_nul[] = {0,0};
static const uint8_t u16be_only_nul[] = {0,0};
static const uint8_t utf8_nul_then_nonbmp[] = {0,240,159,152,128};
static const uint16_t u16_nul_then_nonbmp[] = {0,55357,56832};
static const uint8_t u16le_nul_then_nonbmp[] = {0,0,61,216,0,222};
static const uint8_t u16be_nul_then_nonbmp[] = {0,0,216,61,222,0};
static const uint8_t utf8_nonbmp_emoji[] = {240,159,152,128,240,159,146,169};
static const uint16_t u16_nonbmp_emoji[] = {55357,56832,55357,56489};
static const uint8_t u16le_nonbmp_emoji[] = {61,216,0,222,61,216,169,220};
static const uint8_t u16be_nonbmp_emoji[] = {216,61,222,0,216,61,220,169};
static const uint8_t utf8_nonbmp_max[] = {244,143,191,191};
static const uint16_t u16_nonbmp_max[] = {56319,57343};
static const uint8_t u16le_nonbmp_max[] = {255,219,255,223};
static const uint8_t u16be_nonbmp_max[] = {219,255,223,255};
static const uint8_t utf8_nonbmp_min[] = {240,144,128,128};
static const uint16_t u16_nonbmp_min[] = {55296,56320};
static const uint8_t u16le_nonbmp_min[] = {0,216,0,220};
static const uint8_t u16be_nonbmp_min[] = {216,0,220,0};
static const uint8_t utf8_mixed_all[] = {65,0,195,169,228,184,173,240,159,152,128,90,0,244,143,191,191};
static const uint16_t u16_mixed_all[] = {65,0,233,20013,55357,56832,90,0,56319,57343};
static const uint8_t u16le_mixed_all[] = {65,0,0,0,233,0,45,78,61,216,0,222,90,0,0,0,255,219,255,223};
static const uint8_t u16be_mixed_all[] = {0,65,0,0,0,233,78,45,216,61,222,0,0,90,0,0,219,255,223,255};
static const uint8_t utf8_nul_boundary_lead[] = {0,240,159,152,128,0};
static const uint16_t u16_nul_boundary_lead[] = {0,55357,56832,0};
static const uint8_t u16le_nul_boundary_lead[] = {0,0,61,216,0,222,0,0};
static const uint8_t u16be_nul_boundary_lead[] = {0,0,216,61,222,0,0,0};
static const uint8_t utf8_bmp_surrogate_edge_bmp[] = {237,159,191,238,128,128};
static const uint16_t u16_bmp_surrogate_edge_bmp[] = {55295,57344};
static const uint8_t u16le_bmp_surrogate_edge_bmp[] = {255,215,0,224};
static const uint8_t u16be_bmp_surrogate_edge_bmp[] = {215,255,224,0};
static const sample samples[] = {
  {"ascii_basic", utf8_ascii_basic, 13, u16_ascii_basic, 13, u16le_ascii_basic, u16be_ascii_basic, 26},
  {"ascii_empty", utf8_ascii_empty, 0, u16_ascii_empty, 0, u16le_ascii_empty, u16be_ascii_empty, 0},
  {"bmp_2byte", utf8_bmp_2byte, 14, u16_bmp_2byte, 11, u16le_bmp_2byte, u16be_bmp_2byte, 22},
  {"bmp_3byte", utf8_bmp_3byte, 12, u16_bmp_3byte, 4, u16le_bmp_3byte, u16be_bmp_3byte, 8},
  {"embedded_nul", utf8_embedded_nul, 8, u16_embedded_nul, 8, u16le_embedded_nul, u16be_embedded_nul, 16},
  {"only_nul", utf8_only_nul, 1, u16_only_nul, 1, u16le_only_nul, u16be_only_nul, 2},
  {"nul_then_nonbmp", utf8_nul_then_nonbmp, 5, u16_nul_then_nonbmp, 3, u16le_nul_then_nonbmp, u16be_nul_then_nonbmp, 6},
  {"nonbmp_emoji", utf8_nonbmp_emoji, 8, u16_nonbmp_emoji, 4, u16le_nonbmp_emoji, u16be_nonbmp_emoji, 8},
  {"nonbmp_max", utf8_nonbmp_max, 4, u16_nonbmp_max, 2, u16le_nonbmp_max, u16be_nonbmp_max, 4},
  {"nonbmp_min", utf8_nonbmp_min, 4, u16_nonbmp_min, 2, u16le_nonbmp_min, u16be_nonbmp_min, 4},
  {"mixed_all", utf8_mixed_all, 17, u16_mixed_all, 10, u16le_mixed_all, u16be_mixed_all, 20},
  {"nul_boundary_lead", utf8_nul_boundary_lead, 6, u16_nul_boundary_lead, 4, u16le_nul_boundary_lead, u16be_nul_boundary_lead, 8},
  {"bmp_surrogate_edge_bmp", utf8_bmp_surrogate_edge_bmp, 6, u16_bmp_surrogate_edge_bmp, 2, u16le_bmp_surrogate_edge_bmp, u16be_bmp_surrogate_edge_bmp, 4},
};
static const size_t sample_count = 13;
} // namespace rt_expected
#endif
