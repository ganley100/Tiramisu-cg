// tiramisu/tests/test_xbox_disc.cpp
// Offline gate for src/host/xbox_disc.h: XDVDFS volume + root-directory
// lookup at each disc layout offset, XBE title/title-id, and junk input.
#include "../src/host/xbox_disc.h"

#include <cstdio>
#include <map>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg)                                                   \
  do {                                                                     \
    if (cond) { ++g_pass; printf("  ok: %s\n", (msg)); }                   \
    else { ++g_fail; printf("  FAIL: %s (line %d)\n", (msg), __LINE__); }  \
  } while (0)

using namespace longan;

// Sparse image: byte ranges at absolute offsets, zeros elsewhere.
struct sparse_image {
  std::map<uint64_t, std::vector<uint8_t>> chunks;
  uint64_t size = 0;
  void put(uint64_t off, const std::vector<uint8_t>& b) {
    chunks[off] = b;
    size = std::max(size, off + b.size());
  }
  bool read(uint64_t off, void* dst, size_t n) const {
    if (off + n > size) return false;
    uint8_t* d = static_cast<uint8_t*>(dst);
    memset(d, 0, n);
    for (const auto& [o, b] : chunks) {
      const uint64_t lo = std::max(o, off), hi = std::min(o + b.size(), off + n);
      for (uint64_t i = lo; i < hi; ++i) d[i - off] = b[i - o];
    }
    return true;
  }
};

static void put32(std::vector<uint8_t>& b, size_t at, uint32_t v) {
  if (b.size() < at + 4) b.resize(at + 4);
  for (int i = 0; i < 4; ++i) b[at + i] = (uint8_t)(v >> (8 * i));
}

static std::vector<uint8_t> dir_entry(uint16_t left, uint16_t right, uint32_t sector,
                                      uint32_t size, const std::string& name) {
  std::vector<uint8_t> e = {(uint8_t)left, (uint8_t)(left >> 8), (uint8_t)right,
                            (uint8_t)(right >> 8)};
  put32(e, 4, sector);
  put32(e, 8, size);
  e.push_back(0x20);  // attributes
  e.push_back((uint8_t)name.size());
  e.insert(e.end(), name.begin(), name.end());
  while (e.size() % 4) e.push_back(0xFF);
  return e;
}

// Game partition at `base`: root dir with three entries (a tree), the boot
// file named `boot`, and (for .xbe) a real-looking XBE header.
static sparse_image make_disc(uint64_t base, const std::string& boot) {
  sparse_image img;
  std::vector<uint8_t> vd(28);
  memcpy(vd.data(), "MICROSOFT*XBOX*MEDIA", 20);
  // root directory: entry0 (boot) with left -> entry1, right -> entry2
  auto e1 = dir_entry(0xFFFF, 0xFFFF, 0x50, 10, "aaa.txt");
  auto e2 = dir_entry(0xFFFF, 0xFFFF, 0x51, 10, "zzz.bin");
  const size_t e0_len = 14 + boot.size() + ((4 - (14 + boot.size()) % 4) % 4);
  auto e0 = dir_entry((uint16_t)(e0_len / 4), (uint16_t)((e0_len + e1.size()) / 4), 0x40,
                      0x1000, boot);
  std::vector<uint8_t> dir = e0;
  dir.insert(dir.end(), e1.begin(), e1.end());
  dir.insert(dir.end(), e2.begin(), e2.end());
  put32(vd, 20, 0x30);
  put32(vd, 24, (uint32_t)dir.size());
  img.put(base + 0x10000, vd);
  img.put(base + 0x30 * kXdvdfsSector, dir);
  std::vector<uint8_t> xbe(0x1000);
  if (boot == "default.xbe") {
    memcpy(xbe.data(), "XBEH", 4);
    put32(xbe, 0x104, 0x10000);          // base address
    put32(xbe, 0x118, 0x10000 + 0x200);  // certificate address
    put32(xbe, 0x200 + 0x08, 0x4D530004);
    const char16_t* t = u"Halo: Combat Evolved";
    for (size_t i = 0; t[i]; ++i) {
      xbe[0x200 + 0x0C + 2 * i] = (uint8_t)t[i];
      xbe[0x200 + 0x0C + 2 * i + 1] = (uint8_t)(t[i] >> 8);
    }
  }
  img.put(base + 0x40 * kXdvdfsSector, xbe);
  return img;
}

static xdvdfs_reader reader(const sparse_image& img) {
  return [&img](uint64_t o, void* d, size_t n) { return img.read(o, d, n); };
}

int main() {
  {
    auto img = make_disc(0, "default.xbe");
    auto info = probe_xbox_disc(reader(img));
    CHECK(info.platform == "xbox", "trimmed XISO with default.xbe -> original Xbox");
    CHECK(info.title == "Halo: Combat Evolved", "XBE certificate title");
    CHECK(info.title_id == "4D530004", "XBE title id");
  }
  {
    auto img = make_disc(0xFD90000ull, "default.xex");
    auto v = xdvdfs_open(reader(img));
    CHECK(v.ok && v.partition == 0xFD90000ull, "XGD2 partition found at its offset");
    auto info = probe_xbox_disc(reader(img));
    CHECK(info.platform == "xbox360", "default.xex -> Xbox 360");
    CHECK(xdvdfs_find_root(reader(img), v, "ZZZ.BIN").found, "tree walk, case-insensitive");
    CHECK(!xdvdfs_find_root(reader(img), v, "missing.xex").found, "absent file not found");
  }
  {
    auto img = make_disc(0x2080000ull, "DEFAULT.XEX");
    CHECK(probe_xbox_disc(reader(img)).platform == "xbox360", "XGD3 layout, upper-case name");
  }
  {
    sparse_image junk;
    junk.put(0, std::vector<uint8_t>(0x20000, 0xAB));
    CHECK(probe_xbox_disc(reader(junk)).platform.empty(), "a non-Xbox image is rejected");
    auto img = make_disc(0, "readme.txt");
    CHECK(probe_xbox_disc(reader(img)).platform.empty(), "XDVDFS without a boot file is rejected");
    std::vector<uint8_t> bad(0x300);
    memcpy(bad.data(), "XBEH", 4);
    put32(bad, 0x104, 0x10000);
    put32(bad, 0x118, 0x0FFF0);  // certificate before the base: corrupt
    CHECK(!parse_xbe(bad.data(), bad.size()).ok, "corrupt XBE header is rejected");
  }
  printf("xbox_disc: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
