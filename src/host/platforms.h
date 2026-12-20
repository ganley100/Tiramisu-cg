// tiramisu/src/host/platforms.h
// Game platforms for the all-in-one shelf: native Windows PC titles run on
// the trt loader; other platforms run on an emulator core (emulator_cores.h).
// This header holds the parts that need no Windows API: platform names, the
// PS3 PARAM.SFO reader, and PS3 folder-layout detection. Filesystem access is
// injected so tests/test_platforms.cpp runs offline on Linux.
#ifndef TIRAMISU_PLATFORMS_H
#define TIRAMISU_PLATFORMS_H

#include <cstdint>
#include <cstring>
#include <functional>
#include <map>
#include <string>
#include <vector>

namespace longan {

// Stable ids (stored in game_entry::platform, used for collections & cores).
inline constexpr const char* kPlatformPC = "pc";
inline constexpr const char* kPlatformPS3 = "ps3";
inline constexpr const char* kPlatformXbox360 = "xbox360";
inline constexpr const char* kPlatformXbox = "xbox";  // original Xbox
inline constexpr const char* kPlatformDOS = "dos";    // MS-DOS (DOSBox Pure core)
inline constexpr const char* kPlatformWin16 = "win16";  // Windows 3.x, in DOSBox Pure

// Shelf order of platform collections.
inline const std::vector<std::string>& platform_order() {
  static const std::vector<std::string> order = {kPlatformPC, kPlatformDOS, kPlatformWin16, kPlatformXbox360,
                                                  kPlatformXbox, kPlatformPS3};
  return order;
}

inline const wchar_t* platform_label(const std::string& id) {
  if (id == kPlatformPS3) return L"PS3";
  if (id == kPlatformXbox360) return L"X360";
  if (id == kPlatformXbox) return L"XBOX";
  if (id == kPlatformDOS) return L"DOS";
  if (id == kPlatformWin16) return L"WIN 3.x";
  return L"PC";
}

// ---- PS3 PARAM.SFO ---------------------------------------------------------
// Layout: 20-byte header ("\0PSF", version, key_table_start, data_table_start,
// entry count, all little-endian), then 16-byte index entries (key_offset u16,
// data_fmt u16, data_len u32, data_max_len u32, data_offset u32).
// data_fmt 0x0204 = UTF-8 string (NUL-terminated), 0x0404 = u32.
inline bool parse_param_sfo(const uint8_t* d, size_t n,
                            std::map<std::string, std::string>* out) {
  auto u16 = [&](size_t o) -> uint32_t { return d[o] | (d[o + 1] << 8); };
  auto u32 = [&](size_t o) -> uint32_t {
    return d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | ((uint32_t)d[o + 3] << 24);
  };
  if (!d || n < 20 || memcmp(d, "\0PSF", 4) != 0) return false;
  const uint32_t key_tab = u32(8), data_tab = u32(12), count = u32(16);
  if (count > 4096 || 20 + (size_t)count * 16 > n || key_tab > n || data_tab > n)
    return false;
  for (uint32_t i = 0; i < count; ++i) {
    const size_t e = 20 + (size_t)i * 16;
    const size_t ko = key_tab + u16(e);
    const uint32_t fmt = u16(e + 2), len = u32(e + 4);
    const size_t vo = (size_t)data_tab + u32(e + 12);
    if (ko >= n || vo > n || len > n - vo) continue;
    std::string key;
    for (size_t k = ko; k < n && d[k]; ++k) key.push_back((char)d[k]);
    if (key.empty()) continue;
    if (fmt == 0x0404 && len >= 4) {
      (*out)[key] = std::to_string(u32(vo));
    } else {
      std::string v((const char*)d + vo, len);
      const size_t z = v.find('\0');
      if (z != std::string::npos) v.resize(z);
      (*out)[key] = v;
    }
  }
  return true;
}

// ---- PS3 folder layouts ----------------------------------------------------
struct ps3_layout {
  bool found = false;
  std::string eboot;     // relative path of EBOOT.BIN (the launch target)
  std::string sfo;       // relative path of PARAM.SFO
  bool disc = false;     // disc dump (PS3_GAME\...) vs HDD/PSN install
};

// `exists(rel)` answers whether a file exists relative to the game folder.
// Disc dumps: PS3_GAME\USRDIR\EBOOT.BIN + PS3_GAME\PARAM.SFO.
// HDD / PSN installs (e.g. NPUB30000\): USRDIR\EBOOT.BIN + PARAM.SFO.
inline ps3_layout detect_ps3_layout(
    const std::function<bool(const std::string&)>& exists, char sep = '\\') {
  const std::string s(1, sep);
  ps3_layout l;
  const std::string disc_eboot = "PS3_GAME" + s + "USRDIR" + s + "EBOOT.BIN";
  const std::string disc_sfo = "PS3_GAME" + s + "PARAM.SFO";
  if (exists(disc_eboot) && exists(disc_sfo)) {
    l.found = true;
    l.disc = true;
    l.eboot = disc_eboot;
    l.sfo = disc_sfo;
    return l;
  }
  const std::string hdd_eboot = "USRDIR" + s + "EBOOT.BIN";
  if (exists(hdd_eboot) && exists("PARAM.SFO")) {
    l.found = true;
    l.eboot = hdd_eboot;
    l.sfo = "PARAM.SFO";
  }
  return l;
}

// Display title from PARAM.SFO: TITLE with line breaks folded to spaces,
// trimmed; empty when absent.
inline std::string ps3_display_title(const std::map<std::string, std::string>& sfo) {
  auto it = sfo.find("TITLE");
  if (it == sfo.end()) return {};
  std::string t;
  for (char c : it->second) t.push_back((c == '\n' || c == '\r') ? ' ' : c);
  const auto b = t.find_first_not_of(' ');
  if (b == std::string::npos) return {};
  const auto e = t.find_last_not_of(' ');
  return t.substr(b, e - b + 1);
}

}  // namespace longan

#endif
