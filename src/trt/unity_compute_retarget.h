// tiramisu/src/trt/unity_compute_retarget.h
// Unity compute shaders for DirectX 12 from a DirectX 11-only build.
//
// A Unity player built with only Direct3D 11 in its Graphics APIs stores
// each ComputeShader variant with targetRenderer = 2 (kGfxRendererD3D11).
// Run with -force-d3d12 (the console gives apps D3D11 feature level 10.1,
// too low for compute; its D3D12 is 12.0), Unity only accepts variants for
// renderer 18 (kGfxRendererD3D12), finds none and HDRP fails every frame:
// "Kernel 'KSampleCopy4_1_x_8' not found" (Skater XL). Both renderers run
// the same DXBC, so the bridge relabels the variant as it is read: it
// finds, in a Unity serialized file (.assets, globalgamemanagers, levelN),
// the targetRenderer field of every single-variant D3D11 ComputeShader.
// Only that one byte (0x02 -> 0x12) changes, in memory; the file on disk
// is untouched. Pure (no Windows); gated by tests/test_unity_compute_retarget.cpp.
#ifndef TIRAMISU_UNITY_COMPUTE_RETARGET_H
#define TIRAMISU_UNITY_COMPUTE_RETARGET_H

#include <cstdint>
#include <cstring>
#include <functional>
#include <string>
#include <vector>

namespace trt_unity {

constexpr int32_t k_renderer_d3d11 = 2;
constexpr int32_t k_renderer_d3d12 = 18;
constexpr int32_t k_class_compute_shader = 72;

// read(offset, dst, len) -> true when all len bytes were read.
using read_fn = std::function<bool(uint64_t, void*, size_t)>;

inline uint32_t be32(const uint8_t* p) {
  return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

// A file name Unity keeps serialized assets in.
inline bool is_unity_serialized_name(std::string name) {
  for (char& c : name) c = (char)((c >= 'A' && c <= 'Z') ? c + 32 : c);
  const size_t sl = name.find_last_of("/\\");
  if (sl != std::string::npos) name = name.substr(sl + 1);
  if (name == "globalgamemanagers" || name == "mainData") return true;
  if (name.size() > 7 && name.compare(name.size() - 7, 7, ".assets") == 0) return true;
  if (name.size() > 5 && name.compare(0, 5, "level") == 0) {
    for (size_t i = 5; i < name.size(); ++i)
      if (name[i] < '0' || name[i] > '9') return false;
    return true;
  }
  return false;
}

// Offsets (absolute, in the file) of the targetRenderer field of each
// ComputeShader whose only variant is for D3D11. False when the file is not
// a serialized file this parser understands (it is then left alone).
inline bool find_d3d11_compute_renderers(const read_fn& read, uint64_t file_size,
                                         std::vector<uint64_t>* out) {
  out->clear();
  uint8_t hdr[20];
  if (file_size < sizeof(hdr) || !read(0, hdr, sizeof(hdr))) return false;
  const uint32_t meta_size = be32(hdr), version = be32(hdr + 8), data_off = be32(hdr + 12);
  const uint8_t big_endian = hdr[16];
  // Unity 5.x - 2019.x (format 9..21); 22+ moved to 64-bit offsets.
  if (version < 9 || version > 21 || big_endian || be32(hdr + 4) != file_size ||
      meta_size < 8 || meta_size > (64u << 20) || data_off > file_size ||
      20ull + meta_size > file_size)
    return false;
  std::vector<uint8_t> m(meta_size);
  if (!read(20, m.data(), m.size())) return false;
  size_t p = 0;
  auto need = [&](size_t n) { return p + n <= m.size(); };
  auto u8 = [&](uint8_t* v) { if (!need(1)) return false; *v = m[p++]; return true; };
  auto i16 = [&](int16_t* v) { if (!need(2)) return false; memcpy(v, &m[p], 2); p += 2; return true; };
  auto i32 = [&](int32_t* v) { if (!need(4)) return false; memcpy(v, &m[p], 4); p += 4; return true; };
  auto i64 = [&](int64_t* v) { if (!need(8)) return false; memcpy(v, &m[p], 8); p += 8; return true; };
  auto u32 = [&](uint32_t* v) { if (!need(4)) return false; memcpy(v, &m[p], 4); p += 4; return true; };
  auto skip = [&](size_t n) { if (!need(n)) return false; p += n; return true; };
  // unity version string, target platform
  while (p < m.size() && m[p]) ++p;
  if (!skip(1)) return false;
  int32_t platform = 0;
  if (!i32(&platform)) return false;
  uint8_t type_tree = 0;
  if (version >= 13 && !u8(&type_tree)) return false;
  if (type_tree) return false;  // editor-style files with type trees: not handled
  int32_t type_count = 0;
  if (!i32(&type_count) || type_count < 0 || type_count > 100000) return false;
  std::vector<int32_t> class_ids((size_t)type_count);
  for (int32_t t = 0; t < type_count; ++t) {
    int32_t cls = 0;
    if (!i32(&cls)) return false;
    if (version >= 16) { uint8_t stripped; if (!u8(&stripped)) return false; }
    if (version >= 17) { int16_t script_index; if (!i16(&script_index)) return false; }
    if (version >= 13) {
      if ((version < 16 && cls < 0) || (version >= 16 && cls == 114))
        if (!skip(16)) return false;  // script id
      if (!skip(16)) return false;    // old type hash
    }
    class_ids[(size_t)t] = cls;
  }
  int32_t object_count = 0;
  if (!i32(&object_count) || object_count < 0 || object_count > 10000000) return false;
  struct obj { uint64_t start; uint32_t size; int32_t type; };
  std::vector<obj> shaders;
  for (int32_t o = 0; o < object_count; ++o) {
    if (version >= 14) {
      // 4-byte alignment of the absolute file position (metadata starts at 20)
      const size_t abs = 20 + p;
      if (!skip((4 - abs % 4) % 4)) return false;
      int64_t path_id; if (!i64(&path_id)) return false;
    } else {
      int32_t path_id; if (!i32(&path_id)) return false;
    }
    uint32_t start = 0, size = 0;
    int32_t type = 0;
    if (!u32(&start) || !u32(&size) || !i32(&type)) return false;
    if (version < 11 && !skip(4)) return false;                       // classID + isDestroyed
    if (version >= 11 && version < 17) { int16_t s; if (!i16(&s)) return false; }
    if (version == 15 || version == 16) { uint8_t s; if (!u8(&s)) return false; }
    const int32_t cls = (version >= 16)
                            ? ((type >= 0 && type < type_count) ? class_ids[(size_t)type] : -1)
                            : type;
    if (cls == k_class_compute_shader) shaders.push_back({(uint64_t)data_off + start, size, type});
  }
  for (const obj& s : shaders) {
    uint8_t b[4];
    if (s.size < 16 || !read(s.start, b, 4)) continue;
    int32_t name_len = 0;
    memcpy(&name_len, b, 4);
    if (name_len < 0 || (uint32_t)name_len > s.size - 12) continue;
    const uint64_t at = s.start + 4 + (((uint64_t)name_len + 3) & ~3ull);
    uint8_t v[8];
    if (at + 8 > s.start + s.size || !read(at, v, 8)) continue;
    int32_t variants = 0, renderer = 0;
    memcpy(&variants, v, 4);
    memcpy(&renderer, v + 4, 4);
    // single-variant shaders only: past the first variant the layout depends
    // on its kernels
    if (variants == 1 && renderer == k_renderer_d3d11) out->push_back(at + 4);
  }
  return true;
}

// Apply the relabel to bytes just read from offset `off` (n bytes).
inline void apply_d3d11_to_d3d12(const std::vector<uint64_t>& at, uint64_t off, uint8_t* buf,
                                 size_t n) {
  for (uint64_t a : at) {
    // little-endian 2 -> 18: only the low byte differs
    if (a >= off && a < off + n && buf[a - off] == (uint8_t)k_renderer_d3d11)
      buf[a - off] = (uint8_t)k_renderer_d3d12;
  }
}

}  // namespace trt_unity

#endif
