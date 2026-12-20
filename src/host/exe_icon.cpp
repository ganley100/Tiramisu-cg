// See exe_icon.h. PE resource tree: type -> name/id -> language -> data entry.
#include "exe_icon.h"

#include <cstdio>
#include <cstring>

namespace longan {
bool cover_art_decode_image(const uint8_t* d, size_t n, std::vector<uint8_t>* out,
                            unsigned* w, unsigned* h);

namespace {
struct pe_file {
  FILE* f = nullptr;
  long long size = 0;
  struct sec { uint32_t va, vsize, raw_size, raw_ptr; };
  std::vector<sec> secs;
  ~pe_file() { if (f) fclose(f); }
  bool read(long long off, void* out, size_t n) {
    if (off < 0 || off + (long long)n > size) return false;
    if (_fseeki64(f, off, SEEK_SET) != 0) return false;
    return fread(out, 1, n, f) == n;
  }
  uint32_t u32(long long off, bool* ok) {
    uint8_t b[4];
    if (!read(off, b, 4)) { *ok = false; return 0; }
    return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
  }
  uint16_t u16(long long off, bool* ok) {
    uint8_t b[2];
    if (!read(off, b, 2)) { *ok = false; return 0; }
    return (uint16_t)(b[0] | (b[1] << 8));
  }
  long long rva_to_off(uint32_t rva) const {
    for (const sec& s : secs) {
      const uint32_t span = s.vsize > s.raw_size ? s.vsize : s.raw_size;
      if (rva >= s.va && rva < s.va + span) {
        if (rva - s.va >= s.raw_size) return -1;
        return (long long)s.raw_ptr + (rva - s.va);
      }
    }
    return -1;
  }
};

// The first entry of a resource directory at `dir` whose id is `want` (or
// any entry when want < 0); its offset field (subdirectory flag kept).
bool find_entry(pe_file& pe, long long base, long long dir, int want, uint32_t* val) {
  bool ok = true;
  const uint32_t n = (uint32_t)pe.u16(dir + 12, &ok) + pe.u16(dir + 14, &ok);
  if (!ok || n > 4096) return false;
  for (uint32_t i = 0; i < n; ++i) {
    const uint32_t id = pe.u32(dir + 16 + i * 8, &ok);
    const uint32_t v = pe.u32(dir + 20 + i * 8, &ok);
    if (!ok) return false;
    if (want < 0 || (!(id & 0x80000000u) && (int)(id & 0xFFFF) == want)) {
      *val = v;
      return true;
    }
  }
  (void)base;
  return false;
}

// Follow type/id directories down to the first language's data: bytes.
bool resource_bytes(pe_file& pe, long long base, uint32_t type, int id, std::vector<uint8_t>* out) {
  uint32_t v = 0;
  if (!find_entry(pe, base, base, (int)type, &v) || !(v & 0x80000000u)) return false;
  if (!find_entry(pe, base, base + (v & 0x7FFFFFFF), id, &v)) return false;
  if (v & 0x80000000u) {  // language level
    if (!find_entry(pe, base, base + (v & 0x7FFFFFFF), -1, &v) || (v & 0x80000000u)) return false;
  }
  bool ok = true;
  const uint32_t rva = pe.u32(base + v, &ok), sz = pe.u32(base + v + 4, &ok);
  if (!ok || sz == 0 || sz > 4 * 1024 * 1024) return false;
  const long long off = pe.rva_to_off(rva);
  if (off < 0) return false;
  out->resize(sz);
  return pe.read(off, out->data(), sz);
}
}  // namespace

bool icon_image_to_bgra(const uint8_t* d, size_t n, std::vector<uint8_t>* bgra, unsigned* w,
                        unsigned* h) {
  if (n >= 8 && d[0] == 0x89 && d[1] == 'P' && d[2] == 'N' && d[3] == 'G')
    return cover_art_decode_image(d, n, bgra, w, h);
  if (n < 40) return false;
  auto r32 = [&](size_t o) { return (uint32_t)(d[o] | (d[o + 1] << 8) | (d[o + 2] << 16) | ((uint32_t)d[o + 3] << 24)); };
  auto r16 = [&](size_t o) { return (uint16_t)(d[o] | (d[o + 1] << 8)); };
  const uint32_t hdr = r32(0);
  const int32_t iw = (int32_t)r32(4), ih2 = (int32_t)r32(8);
  const uint16_t bpp = r16(14);
  const uint32_t comp = r32(16), used = r32(32);
  if (hdr < 40 || hdr > n || iw <= 0 || iw > 512 || ih2 <= 0 || ih2 > 1024 || comp != 0) return false;
  const unsigned W = (unsigned)iw, H = (unsigned)(ih2 / 2);  // XOR image + AND mask
  if (!H || (bpp != 1 && bpp != 4 && bpp != 8 && bpp != 24 && bpp != 32)) return false;
  const uint32_t ncolors = bpp <= 8 ? (used ? used : (1u << bpp)) : 0;
  const size_t pal = hdr, xor_off = pal + (size_t)ncolors * 4;
  const size_t xor_stride = ((W * bpp + 31) / 32) * 4, and_stride = ((W + 31) / 32) * 4;
  const size_t and_off = xor_off + xor_stride * H;
  if (xor_off + xor_stride * H > n) return false;
  const bool has_and = and_off + and_stride * H <= n;
  bool any_alpha = false;
  if (bpp == 32)
    for (unsigned y = 0; y < H && !any_alpha; ++y)
      for (unsigned x = 0; x < W; ++x)
        if (d[xor_off + y * xor_stride + x * 4 + 3]) { any_alpha = true; break; }
  bgra->assign((size_t)W * H * 4, 0);
  for (unsigned y = 0; y < H; ++y) {
    const uint8_t* row = d + xor_off + (size_t)(H - 1 - y) * xor_stride;  // bottom-up
    for (unsigned x = 0; x < W; ++x) {
      uint8_t b = 0, g = 0, r = 0, a = 255;
      if (bpp == 32) {
        b = row[x * 4]; g = row[x * 4 + 1]; r = row[x * 4 + 2];
        if (any_alpha) a = row[x * 4 + 3];
      } else if (bpp == 24) {
        b = row[x * 3]; g = row[x * 3 + 1]; r = row[x * 3 + 2];
      } else {
        uint32_t idx;
        if (bpp == 8) idx = row[x];
        else if (bpp == 4) idx = (row[x / 2] >> ((x & 1) ? 0 : 4)) & 15;
        else idx = (row[x / 8] >> (7 - (x & 7))) & 1;
        if (idx < ncolors) { b = d[pal + idx * 4]; g = d[pal + idx * 4 + 1]; r = d[pal + idx * 4 + 2]; }
      }
      if (!(bpp == 32 && any_alpha) && has_and) {
        const uint8_t* mrow = d + and_off + (size_t)(H - 1 - y) * and_stride;
        if ((mrow[x / 8] >> (7 - (x & 7))) & 1) a = 0;  // 1 = transparent
      }
      uint8_t* o = &(*bgra)[((size_t)y * W + x) * 4];
      o[0] = (uint8_t)(b * a / 255);
      o[1] = (uint8_t)(g * a / 255);
      o[2] = (uint8_t)(r * a / 255);
      o[3] = a;
    }
  }
  *w = W;
  *h = H;
  return true;
}

namespace {
// The best entry of a GRPICONDIR (PE: 14-byte entries, NE: same layout):
// a 32x32 image when there is one (deepest colour), else the largest.
int pick_icon(const std::vector<uint8_t>& grp) {
  if (grp.size() < 6) return -1;
  const unsigned count = grp[4] | (grp[5] << 8);
  int best_id = -1, best_score = -1;
  for (unsigned i = 0; i < count && 6 + i * 14 + 14 <= grp.size(); ++i) {
    const uint8_t* e = &grp[6 + i * 14];
    const int ew = e[0] ? e[0] : 256, eh = e[1] ? e[1] : 256;
    int bits = e[6] | (e[7] << 8);
    if (!bits && e[2]) bits = e[2] <= 2 ? 1 : e[2] <= 16 ? 4 : 8;  // colour count
    const int score = (ew == 32 && eh == 32 ? 1000000 : 0) + ew * 64 + bits;
    if (score > best_score) { best_score = score; best_id = e[12] | (e[13] << 8); }
  }
  return best_id;
}

// NE (16-bit Windows): resource table of (type, count, entries) blocks;
// offsets and lengths are in units of 1 << align_shift.
bool ne_resource(pe_file& pe, long long ne, uint16_t type, int id, std::vector<uint8_t>* out) {
  bool ok = true;
  const long long rt = ne + pe.u16(ne + 0x24, &ok);
  const unsigned shift = pe.u16(rt, &ok);
  if (!ok || shift > 16) return false;
  long long p = rt + 2;
  for (int guard = 0; guard < 256; ++guard) {
    const uint16_t t = pe.u16(p, &ok);
    if (!ok || t == 0) return false;
    const uint16_t count = pe.u16(p + 2, &ok);
    if (!ok || count > 4096) return false;
    const long long entries = p + 8;
    if (t == (0x8000 | type)) {
      for (uint16_t i = 0; i < count; ++i) {
        const long long e = entries + i * 12;
        const uint16_t rid = pe.u16(e + 6, &ok);
        if (!ok) return false;
        if (id >= 0 && rid != (0x8000 | id)) continue;
        const long long off = (long long)pe.u16(e, &ok) << shift;
        const long long len = (long long)pe.u16(e + 2, &ok) << shift;
        if (!ok || len <= 0 || len > 1024 * 1024) return false;
        out->resize((size_t)len);
        return pe.read(off, out->data(), (size_t)len);
      }
      return false;
    }
    p = entries + (long long)count * 12;
  }
  return false;
}
}  // namespace

bool exe_icon_bgra(const std::string& exe_path, std::vector<uint8_t>* bgra, unsigned* w,
                   unsigned* h) {
  pe_file pe;
  pe.f = fopen(exe_path.c_str(), "rb");
  if (!pe.f) return false;
  _fseeki64(pe.f, 0, SEEK_END);
  pe.size = _ftelli64(pe.f);
  bool ok = true;
  if (pe.u16(0, &ok) != 0x5A4D || !ok) return false;
  const long long nt = pe.u32(0x3C, &ok);
  if (ok && pe.u16(nt, &ok) == 0x454E) {  // "NE": 16-bit Windows
    std::vector<uint8_t> grp, img;
    if (!ne_resource(pe, nt, 14 /*RT_GROUP_ICON*/, -1, &grp)) return false;
    const int id = pick_icon(grp);
    if (id < 0 || !ne_resource(pe, nt, 3 /*RT_ICON*/, id, &img)) return false;
    return icon_image_to_bgra(img.data(), img.size(), bgra, w, h);
  }
  if (!ok || pe.u32(nt, &ok) != 0x00004550u) return false;
  const uint16_t nsec = pe.u16(nt + 6, &ok), optsz = pe.u16(nt + 20, &ok);
  const uint16_t magic = pe.u16(nt + 24, &ok);
  if (!ok || (magic != 0x10b && magic != 0x20b) || nsec > 96) return false;
  const long long dirs = nt + 24 + (magic == 0x10b ? 96 : 112);
  const uint32_t rsrc_rva = pe.u32(dirs + 2 * 8, &ok);
  if (!ok || !rsrc_rva) return false;
  const long long sh = nt + 24 + optsz;
  for (uint16_t i = 0; i < nsec; ++i) {
    pe_file::sec s{pe.u32(sh + i * 40 + 12, &ok), pe.u32(sh + i * 40 + 8, &ok),
                   pe.u32(sh + i * 40 + 16, &ok), pe.u32(sh + i * 40 + 20, &ok)};
    pe.secs.push_back(s);
  }
  if (!ok) return false;
  const long long base = pe.rva_to_off(rsrc_rva);
  if (base < 0) return false;
  // the first icon group (the exe's own icon in Explorer), any id
  std::vector<uint8_t> grp;
  if (!resource_bytes(pe, base, 14 /*RT_GROUP_ICON*/, -1, &grp) || grp.size() < 6) return false;
  const int best_id = pick_icon(grp);
  if (best_id < 0) return false;
  std::vector<uint8_t> img;
  if (!resource_bytes(pe, base, 3 /*RT_ICON*/, best_id, &img)) return false;
  return icon_image_to_bgra(img.data(), img.size(), bgra, w, h);
}
}  // namespace longan
