// tiramisu/src/host/xbox_disc.h
// Original Xbox / Xbox 360 game detection: the XDVDFS disc file system used
// by both consoles' discs (raw dumps and trimmed "XISO" images), and the
// original Xbox XBE header (title + title id). Reading is injected, so
// tests/test_xbox_disc.cpp runs offline on Linux.
//
// XDVDFS: the volume descriptor sits 0x10000 bytes into the game partition:
//   "MICROSOFT*XBOX*MEDIA" (20 bytes), root dir sector u32, root dir size u32.
// The game partition starts at 0 (XISO / extracted), 0x18300000 (XGD1 full
// dump), 0xFD90000 (XGD2) or 0x2080000 (XGD3). Directory entries form a
// binary tree: left u16, right u16 (both in dwords, 0xFFFF = none), start
// sector u32, size u32, attributes u8, name length u8, name.
#ifndef TIRAMISU_XBOX_DISC_H
#define TIRAMISU_XBOX_DISC_H

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <set>
#include <string>
#include <vector>

namespace longan {

// read(offset, buffer, size) -> true when all `size` bytes were read.
using xdvdfs_reader = std::function<bool(uint64_t, void*, size_t)>;

struct xdvdfs_volume {
  bool ok = false;
  uint64_t partition = 0;  // byte offset of the game partition
  uint32_t root_sector = 0;
  uint32_t root_size = 0;
};

inline constexpr uint64_t kXdvdfsSector = 2048;

inline xdvdfs_volume xdvdfs_open(const xdvdfs_reader& read) {
  static const uint64_t partitions[] = {0, 0xFD90000ull, 0x2080000ull, 0x18300000ull};
  for (uint64_t base : partitions) {
    uint8_t vd[28] = {};
    if (!read(base + 0x10000, vd, sizeof(vd))) continue;
    if (memcmp(vd, "MICROSOFT*XBOX*MEDIA", 20) != 0) continue;
    xdvdfs_volume v;
    v.ok = true;
    v.partition = base;
    v.root_sector = vd[20] | (vd[21] << 8) | (vd[22] << 16) | ((uint32_t)vd[23] << 24);
    v.root_size = vd[24] | (vd[25] << 8) | (vd[26] << 16) | ((uint32_t)vd[27] << 24);
    if (v.root_size == 0 || v.root_size > (64u << 20)) continue;
    return v;
  }
  return {};
}

struct xdvdfs_file {
  bool found = false;
  uint64_t offset = 0;  // absolute byte offset in the image
  uint32_t size = 0;
};

// Find a file in the root directory (case-insensitive).
inline xdvdfs_file xdvdfs_find_root(const xdvdfs_reader& read, const xdvdfs_volume& v,
                                    const std::string& name) {
  xdvdfs_file out;
  if (!v.ok) return out;
  std::vector<uint8_t> dir(v.root_size);
  const uint64_t dir_off = v.partition + (uint64_t)v.root_sector * kXdvdfsSector;
  if (!read(dir_off, dir.data(), dir.size())) return out;
  auto lower = [](std::string s) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    return s;
  };
  const std::string want = lower(name);
  std::vector<uint32_t> stack = {0};
  std::set<uint32_t> seen;
  while (!stack.empty()) {
    const uint32_t off = stack.back();
    stack.pop_back();
    if (!seen.insert(off).second || off + 14 > dir.size()) continue;
    const uint8_t* e = dir.data() + off;
    const uint16_t left = e[0] | (e[1] << 8), right = e[2] | (e[3] << 8);
    if (left == 0xFFFF && right == 0xFFFF && e[4] == 0xFF) continue;  // padding
    const uint32_t sector = e[4] | (e[5] << 8) | (e[6] << 16) | ((uint32_t)e[7] << 24);
    const uint32_t size = e[8] | (e[9] << 8) | (e[10] << 16) | ((uint32_t)e[11] << 24);
    const uint8_t name_len = e[13];
    if (off + 14 + name_len > dir.size()) continue;
    const std::string got = lower(std::string((const char*)e + 14, name_len));
    if (got == want) {
      out.found = true;
      out.offset = v.partition + (uint64_t)sector * kXdvdfsSector;
      out.size = size;
      return out;
    }
    if (left != 0xFFFF && left != 0) stack.push_back((uint32_t)left * 4);
    if (right != 0xFFFF && right != 0) stack.push_back((uint32_t)right * 4);
  }
  return out;
}

// ---- original Xbox XBE header ----------------------------------------------
// "XBEH"; base address u32 @0x104; certificate address u32 @0x118. In the
// certificate: title id u32 @+0x08, title name 40 x UTF-16LE @+0x0C.
struct xbe_info {
  bool ok = false;
  std::string title;     // UTF-8
  std::string title_id;  // e.g. "4D530004"
};

inline std::string utf16le_to_utf8(const uint8_t* p, size_t chars) {
  std::string o;
  for (size_t i = 0; i < chars; ++i) {
    const uint32_t c = p[2 * i] | (p[2 * i + 1] << 8);
    if (c == 0) break;
    if (c < 0x80) {
      o.push_back((char)c);
    } else if (c < 0x800) {
      o.push_back((char)(0xC0 | (c >> 6)));
      o.push_back((char)(0x80 | (c & 0x3F)));
    } else {
      o.push_back((char)(0xE0 | (c >> 12)));
      o.push_back((char)(0x80 | ((c >> 6) & 0x3F)));
      o.push_back((char)(0x80 | (c & 0x3F)));
    }
  }
  while (!o.empty() && o.back() == ' ') o.pop_back();
  return o;
}

// `hdr` holds the first bytes of the .xbe (64 KiB is plenty).
inline xbe_info parse_xbe(const uint8_t* hdr, size_t n) {
  xbe_info x;
  auto u32 = [&](size_t o) -> uint32_t {
    return hdr[o] | (hdr[o + 1] << 8) | (hdr[o + 2] << 16) | ((uint32_t)hdr[o + 3] << 24);
  };
  if (!hdr || n < 0x120 || memcmp(hdr, "XBEH", 4) != 0) return x;
  const uint32_t base = u32(0x104), cert_addr = u32(0x118);
  if (cert_addr < base) return x;
  const size_t cert = cert_addr - base;
  if (cert + 0x0C + 80 > n) return x;
  x.ok = true;
  char id[16];
  snprintf(id, sizeof(id), "%08X", u32(cert + 0x08));
  x.title_id = id;
  x.title = utf16le_to_utf8(hdr + cert + 0x0C, 40);
  return x;
}

// What an Xbox-family disc image holds.
struct xbox_disc_info {
  std::string platform;  // "xbox360" (default.xex) | "xbox" (default.xbe) | ""
  std::string title;     // from the XBE (original Xbox only)
  std::string title_id;
};

inline xbox_disc_info probe_xbox_disc(const xdvdfs_reader& read) {
  xbox_disc_info info;
  const xdvdfs_volume v = xdvdfs_open(read);
  if (!v.ok) return info;
  if (xdvdfs_find_root(read, v, "default.xex").found) {
    info.platform = "xbox360";
    return info;
  }
  const xdvdfs_file xbe = xdvdfs_find_root(read, v, "default.xbe");
  if (xbe.found) {
    info.platform = "xbox";
    std::vector<uint8_t> hdr(std::min<uint32_t>(xbe.size, 64 * 1024));
    if (!hdr.empty() && read(xbe.offset, hdr.data(), hdr.size())) {
      const xbe_info x = parse_xbe(hdr.data(), hdr.size());
      if (x.ok) {
        info.title = x.title;
        info.title_id = x.title_id;
      }
    }
  }
  return info;
}

}  // namespace longan

#endif
