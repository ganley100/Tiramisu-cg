// tests/test_unity_compute_retarget.cpp - gate for src/trt/unity_compute_retarget.h
// Builds a minimal Unity serialized file (format 17, no type tree) with one
// D3D11 ComputeShader and one other object, and checks that exactly the
// shader's targetRenderer is found and relabelled. With a directory argument
// it also scans real .assets files there and prints what it finds.
#include "../src/trt/unity_compute_retarget.h"

#include <cstdio>
#include <string>
#include <vector>

static int g_fail = 0;
#define CHECK(c, m) do { if (c) printf("  PASS %s\n", m); else { printf("  FAIL %s\n", m); ++g_fail; } } while (0)

static void put32le(std::vector<uint8_t>& v, uint32_t x) {
  for (int i = 0; i < 4; ++i) v.push_back((uint8_t)(x >> (8 * i)));
}
static void put32be(std::vector<uint8_t>& v, size_t at, uint32_t x) {
  v[at] = (uint8_t)(x >> 24); v[at + 1] = (uint8_t)(x >> 16); v[at + 2] = (uint8_t)(x >> 8); v[at + 3] = (uint8_t)x;
}

// one ComputeShader ("GPUCopy", 1 variant, renderer 2) + one Texture2D (class 28)
static std::vector<uint8_t> make_file(uint64_t* renderer_at) {
  std::vector<uint8_t> meta;
  const char* ver = "2018.3.0f2";
  meta.insert(meta.end(), ver, ver + strlen(ver) + 1);
  put32le(meta, 19);   // target platform (Windows x64)
  meta.push_back(0);   // no type tree
  put32le(meta, 2);    // types
  for (int cls : {72, 28}) {
    put32le(meta, (uint32_t)cls);
    meta.push_back(0);               // stripped
    meta.push_back(0xFF); meta.push_back(0xFF);  // script type index -1
    for (int i = 0; i < 16; ++i) meta.push_back(0);  // old type hash
  }
  put32le(meta, 2);    // objects
  // object 0: the compute shader at data+0 (size 64); object 1: texture at data+64
  for (int o = 0; o < 2; ++o) {
    while ((20 + meta.size()) % 4) meta.push_back(0);
    for (int i = 0; i < 8; ++i) meta.push_back(o == 0 ? (i == 0 ? 1 : 0) : (i == 0 ? 2 : 0));
    put32le(meta, o == 0 ? 0 : 64);
    put32le(meta, 64);
    put32le(meta, (uint32_t)o);  // type index
  }
  const uint32_t data_off = (uint32_t)((20 + meta.size() + 15) & ~15u);
  std::vector<uint8_t> f(data_off, 0);
  memcpy(&f[20], meta.data(), meta.size());
  // shader object: name "GPUCopy" (7) -> padded 8, variants 1, renderer 2, level 0
  std::vector<uint8_t> sh;
  put32le(sh, 7);
  const char* nm = "GPUCopy";
  sh.insert(sh.end(), nm, nm + 7); sh.push_back(0);
  put32le(sh, 1);
  *renderer_at = data_off + sh.size();
  put32le(sh, 2);
  put32le(sh, 0);
  sh.resize(64, 0);
  // texture object: starts with a name too, then a "2" that must stay
  std::vector<uint8_t> tx;
  put32le(tx, 3); tx.insert(tx.end(), {'T', 'e', 'x', 0}); put32le(tx, 1); put32le(tx, 2);
  tx.resize(64, 0);
  f.insert(f.end(), sh.begin(), sh.end());
  f.insert(f.end(), tx.begin(), tx.end());
  put32be(f, 0, (uint32_t)meta.size());
  put32be(f, 4, (uint32_t)f.size());
  put32be(f, 8, 17);
  put32be(f, 12, data_off);
  return f;
}

int main(int argc, char** argv) {
  printf("unity compute retarget test\n");
  CHECK(trt_unity::is_unity_serialized_name("Z:\\SkaterXL_Data\\sharedassets0.assets"), "*.assets");
  CHECK(trt_unity::is_unity_serialized_name("SkaterXL_Data/globalgamemanagers"), "globalgamemanagers");
  CHECK(trt_unity::is_unity_serialized_name("level12"), "levelN");
  CHECK(!trt_unity::is_unity_serialized_name("sharedassets0.assets.resS"), ".resS is raw data");
  CHECK(!trt_unity::is_unity_serialized_name("levels.txt"), "levels.txt is not a level");

  uint64_t want = 0;
  std::vector<uint8_t> f = make_file(&want);
  auto rd = [&](uint64_t off, void* dst, size_t n) {
    if (off + n > f.size()) return false;
    memcpy(dst, &f[off], n);
    return true;
  };
  std::vector<uint64_t> at;
  const bool ok = trt_unity::find_d3d11_compute_renderers(rd, f.size(), &at);
  CHECK(ok && at.size() == 1 && at[0] == want, "finds exactly the shader's targetRenderer");
  // relabel through a read that starts mid-file and covers the field
  std::vector<uint8_t> chunk(f.begin() + (long)(want - 6), f.begin() + (long)(want + 10));
  trt_unity::apply_d3d11_to_d3d12(at, want - 6, chunk.data(), chunk.size());
  CHECK(chunk[6] == 18 && chunk[7] == 0, "renderer 2 reads as 18");
  std::vector<uint8_t> tex(f.end() - 64, f.end());
  trt_unity::apply_d3d11_to_d3d12(at, f.size() - 64, tex.data(), tex.size());
  CHECK(tex[12] == 2, "a 2 in another object is left alone");
  std::vector<uint8_t> junk(64, 0x41);
  auto rj = [&](uint64_t off, void* dst, size_t n) {
    if (off + n > junk.size()) return false;
    memcpy(dst, &junk[off], n);
    return true;
  };
  CHECK(!trt_unity::find_d3d11_compute_renderers(rj, junk.size(), &at), "non-Unity data is rejected");

  if (argc > 1) {
    for (const char* name : {"globalgamemanagers.assets", "sharedassets0.assets", "level0"}) {
      const std::string path = std::string(argv[1]) + "/" + name;
      FILE* fp = fopen(path.c_str(), "rb");
      if (!fp) continue;
      fseek(fp, 0, SEEK_END);
      const uint64_t size = (uint64_t)ftell(fp);
      auto rf = [&](uint64_t off, void* dst, size_t n) {
        return fseek(fp, (long)off, SEEK_SET) == 0 && fread(dst, 1, n, fp) == n;
      };
      std::vector<uint64_t> found;
      const bool r = trt_unity::find_d3d11_compute_renderers(rf, size, &found);
      printf("  %s: parsed=%d d3d11 compute shaders=%zu first@%llu\n", name, r ? 1 : 0, found.size(),
             found.empty() ? 0ull : (unsigned long long)found[0]);
      fclose(fp);
    }
  }
  printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
