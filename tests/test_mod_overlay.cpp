// tiramisu/tests/test_mod_overlay.cpp
// Automated test suite for VFS mod overlay, mod loader subtree redirects,
// loose-file tombstone (.shim-removed) masking, C:\Windows\Fonts pass-through,
// and GDI region hit-testing.
#include "../src/trt/trt.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#if defined(_WIN32)
#  include <direct.h>
#  include <windows.h>
#else
#  include <sys/stat.h>
#  include <unistd.h>
#endif

extern "C" {
int trt_bridge_register_kernel32(void);
int trt_bridge_register_gdi(void);
}

static int g_pass = 0, g_fail = 0;

#define CHECK(cond, msg)                                            \
  do {                                                              \
    if (cond) {                                                     \
      ++g_pass;                                                     \
      printf("  ok: %s\n", (msg));                                  \
    } else {                                                        \
      ++g_fail;                                                     \
      printf("  FAIL: %s (line %d)\n", (msg), __LINE__);            \
    }                                                               \
  } while (0)

static std::vector<u16> u16_lit(const char* s) {
  std::vector<u16> out;
  while (*s) out.push_back((u16)(u8)*s++);
  out.push_back(0);
  return out;
}

static std::string u16_to_str(const u16* w) {
  std::string out;
  while (w && *w) {
    out.push_back((char)(*w < 128 ? *w : '?'));
    ++w;
  }
  return out;
}

static void make_test_file(const std::string& path, const std::string& content) {
  size_t last_slash = path.find_last_of("/\\");
  if (last_slash != std::string::npos) {
    std::string dir = path.substr(0, last_slash);
    trt_vfs_mkdir_p(dir.c_str());
  }
  FILE* f = fopen(path.c_str(), "wb");
  if (f) {
    fwrite(content.data(), 1, content.size(), f);
    fclose(f);
  }
}

static std::string read_test_file(const std::string& path) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return {};
  char buf[4096];
  size_t n = fread(buf, 1, sizeof(buf), f);
  fclose(f);
  return std::string(buf, n);
}

int main() {
  printf("=== VFS Mod Overlay, Redirects, Fonts, and Region Tests ===\n");

  const std::string test_root = "/tmp/tiramisu_mod_test";
  (void)system(("rm -rf " + test_root).c_str());
  trt_vfs_mkdir_p(test_root.c_str());

  const std::string base_game_dir = test_root + "/base_game";
  const std::string mod_dir = test_root + "/mods/cool_mod";
  const std::string redirect_dir = test_root + "/shimloader_mods";
  const std::string drive_c = test_root + "/drive_c";

  // 1. Create base game files
  make_test_file(base_game_dir + "/paks/game.pak", "BASE_PAK_CONTENT");
  make_test_file(base_game_dir + "/config.ini", "resolution=1080p");
  make_test_file(base_game_dir + "/intro.mp4", "VIDEO_CONTENT");
  make_test_file(base_game_dir + "/unmodified.txt", "ORIGINAL_TEXT");

  // 2. Create mod files
  make_test_file(mod_dir + "/paks/game.pak", "MODDED_PAK_CONTENT");
  make_test_file(mod_dir + "/mod_info.txt", "Mod v1.0 by community");
  // Tombstone intro.mp4 to skip intro
  make_test_file(mod_dir + "/intro.mp4.shim-removed", "");

  // 3. Create redirect directory files (e.g. shimloader /Mods)
  make_test_file(redirect_dir + "/script.lua", "print('hello from mod script')");

  // Mount VFS
  trt_vfs_mount("c:", drive_c.c_str());
  trt_vfs_mount("z:", base_game_dir.c_str());

  // Mount mod overlays
  CHECK(trt_vfs_mount_mod_overlay("z:", mod_dir.c_str(), 0) == 0,
        "Mount loose-file mod overlay for Z:");
  CHECK(trt_vfs_mount_mod_overlay("z:\\Mods", redirect_dir.c_str(), 1) == 0,
        "Mount subtree redirect for Z:\\Mods");
  trt_vfs_set_mod_profile("cool_mod");
  CHECK(strcmp(trt_vfs_get_mod_profile(), "cool_mod") == 0,
        "Mod profile name matches set value");
  CHECK(trt_vfs_mod_overlay_count() == 2, "2 mod overlays registered");

  // ---- Test 1: Loose-file overlay shadowing ----
  {
    char resolved[1024] = {};
    auto w_pak = u16_lit("Z:\\paks\\game.pak");
    CHECK(trt_vfs_resolve_utf16(w_pak.data(), resolved, sizeof(resolved)) == 0,
          "Resolve Z:\\paks\\game.pak");
    CHECK(read_test_file(resolved) == "MODDED_PAK_CONTENT",
          "Mod overlay file shadows base game file (MODDED_PAK_CONTENT)");

    auto w_new = u16_lit("Z:\\mod_info.txt");
    CHECK(trt_vfs_resolve_utf16(w_new.data(), resolved, sizeof(resolved)) == 0,
          "Resolve Z:\\mod_info.txt from mod overlay");
    CHECK(read_test_file(resolved) == "Mod v1.0 by community",
          "New mod file correctly read from mod overlay");

    auto w_base = u16_lit("Z:\\unmodified.txt");
    CHECK(trt_vfs_resolve_utf16(w_base.data(), resolved, sizeof(resolved)) == 0,
          "Resolve Z:\\unmodified.txt from base game");
    CHECK(read_test_file(resolved) == "ORIGINAL_TEXT",
          "Unmodified file falls through to base game");
  }

  // ---- Test 2: Tombstone (.shim-removed) masking ----
  {
    CHECK(trt_vfs_is_mod_tombstoned("intro.mp4") == 1,
          "intro.mp4 recognized as tombstoned by .shim-removed");
    CHECK(trt_vfs_is_z_deleted_rel("intro.mp4", 0) == 1,
          "intro.mp4 treated as deleted in VFS");

    char resolved[1024] = {};
    auto w_intro = u16_lit("Z:\\intro.mp4");
    trt_vfs_resolve_utf16(w_intro.data(), resolved, sizeof(resolved));
    int is_dir = 0;
    CHECK(trt_vfs_stat(resolved, &is_dir, nullptr) != 0,
          "Stat on tombstoned intro.mp4 returns ENOENT");
  }

  // ---- Test 3: Subtree redirect (Z:\Mods) ----
  {
    char resolved[1024] = {};
    auto w_script = u16_lit("Z:\\Mods\\script.lua");
    CHECK(trt_vfs_resolve_utf16(w_script.data(), resolved, sizeof(resolved)) == 0,
          "Resolve Z:\\Mods\\script.lua via subtree redirect");
    CHECK(read_test_file(resolved) == "print('hello from mod script')",
          "Subtree redirect reads directly from redirect target directory");

    auto w_log = u16_lit("Z:\\Mods\\output.log");
    CHECK(trt_vfs_resolve_utf16_rw(w_log.data(), 1, resolved, sizeof(resolved)) == 0,
          "Resolve write path for Z:\\Mods\\output.log");
    make_test_file(resolved, "LOG_OK");
    CHECK(read_test_file(redirect_dir + "/output.log") == "LOG_OK",
          "Writes to redirected subtree write directly to redirect host target");
  }

  // ---- Test 4: FindFirstFileW / FindNextFileW directory enumeration ----
  {
    trt_bridge_register_kernel32();
    using FindFirstW_t = void*(TRT_STDCALL*)(const u16*, void*);
    using FindNextW_t = int(TRT_STDCALL*)(void*, void*);
    using FindClose_t = int(TRT_STDCALL*)(void*);

    auto pFind1W = (FindFirstW_t)trt_resolve_module(nullptr, "kernel32.dll", "FindFirstFileW", 0);
    auto pFindNW = (FindNextW_t)trt_resolve_module(nullptr, "kernel32.dll", "FindNextFileW", 0);
    auto pFindClose = (FindClose_t)trt_resolve_module(nullptr, "kernel32.dll", "FindClose", 0);

    CHECK(pFind1W != nullptr && pFindNW != nullptr && pFindClose != nullptr,
          "Kernel32 FindFirstFileW functions resolved");

    if (pFind1W && pFindNW && pFindClose) {
      auto w_pat = u16_lit("Z:\\*");
      u8 wfd[592] = {};
      std::vector<std::string> found;
      void* hf = pFind1W(w_pat.data(), wfd);
      if (hf != (void*)(intptr_t)-1) {
        do {
          found.push_back(u16_to_str((const u16*)(wfd + 44)));
        } while (pFindNW(hf, wfd));
        pFindClose(hf);
      }

      auto has = [&](const std::string& s) {
        int count = 0;
        for (const auto& item : found) if (item == s) ++count;
        return count == 1;
      };
      auto absent = [&](const std::string& s) {
        for (const auto& item : found) if (item == s) return false;
        return true;
      };

      CHECK(has("config.ini"), "Enumeration finds config.ini from base game");
      CHECK(has("unmodified.txt"), "Enumeration finds unmodified.txt from base game");
      CHECK(has("mod_info.txt"), "Enumeration finds mod_info.txt from mod overlay");
      CHECK(absent("intro.mp4"), "Tombstoned intro.mp4 is absent from enumeration");
      CHECK(absent("intro.mp4.shim-removed"), ".shim-removed tombstone files hidden from guest");

      // Verify subfolder enumeration with overlay overriding pak
      auto w_subpat = u16_lit("Z:\\paks\\*");
      std::vector<std::string> sub_found;
      void* hf_sub = pFind1W(w_subpat.data(), wfd);
      if (hf_sub != (void*)(intptr_t)-1) {
        do {
          sub_found.push_back(u16_to_str((const u16*)(wfd + 44)));
        } while (pFindNW(hf_sub, wfd));
        pFindClose(hf_sub);
      }
      int pak_count = 0;
      for (const auto& item : sub_found) if (item == "game.pak") ++pak_count;
      CHECK(pak_count == 1, "game.pak appears exactly once (no duplicates between overlay and base)");
    }
  }

  // ---- Test 5: C:\Windows\Fonts pass-through ----
  {
    char resolved[1024] = {};
    auto w_fonts = u16_lit("C:\\Windows\\Fonts");
    CHECK(trt_vfs_resolve_utf16(w_fonts.data(), resolved, sizeof(resolved)) == 0,
          "Resolve C:\\Windows\\Fonts");
#if !defined(_WIN32)
    CHECK(strcmp(resolved, "/usr/share/fonts") == 0,
          "C:\\Windows\\Fonts maps to host /usr/share/fonts on Linux");
#endif
  }

  // ---- Test 6: GDI Region Hit-Testing (PtInRegion, RectInRegion, CombineRgn) ----
  {
    trt_bridge_register_gdi();
    using CreateRectRgn_t = void*(TRT_GUEST_ABI*)(i32, i32, i32, i32);
    using PtInRegion_t = int(TRT_GUEST_ABI*)(void*, int, int);
    using RectInRegion_t = int(TRT_GUEST_ABI*)(void*, const void*);
    using CombineRgn_t = int(TRT_GUEST_ABI*)(void*, void*, void*, int);
    using DeleteObject_t = int(TRT_GUEST_ABI*)(void*);

    auto pCreateRectRgn = (CreateRectRgn_t)trt_resolve_module(nullptr, "gdi32.dll", "CreateRectRgn", 0);
    auto pPtInRegion = (PtInRegion_t)trt_resolve_module(nullptr, "gdi32.dll", "PtInRegion", 0);
    auto pRectInRegion = (RectInRegion_t)trt_resolve_module(nullptr, "gdi32.dll", "RectInRegion", 0);
    auto pCombineRgn = (CombineRgn_t)trt_resolve_module(nullptr, "gdi32.dll", "CombineRgn", 0);
    auto pDeleteObject = (DeleteObject_t)trt_resolve_module(nullptr, "gdi32.dll", "DeleteObject", 0);

    CHECK(pCreateRectRgn && pPtInRegion && pRectInRegion && pCombineRgn,
          "GDI region functions resolved");

    if (pCreateRectRgn && pPtInRegion && pRectInRegion && pCombineRgn) {
      void* r1 = pCreateRectRgn(50, 50, 150, 150);
      void* r2 = pCreateRectRgn(100, 100, 200, 200);
      void* rdst = pCreateRectRgn(0, 0, 0, 0);

      // Hit-testing point
      CHECK(pPtInRegion(r1, 100, 100) == 1, "PtInRegion(100,100) inside [50,150)");
      CHECK(pPtInRegion(r1, 50, 50) == 1, "PtInRegion(50,50) on top-left edge inside [50,150)");
      CHECK(pPtInRegion(r1, 150, 150) == 0, "PtInRegion(150,150) on bottom-right boundary outside");
      CHECK(pPtInRegion(r1, 20, 20) == 0, "PtInRegion(20,20) outside");

      // Hit-testing rect
      i32 rect_inside[4] = {60, 60, 140, 140};
      i32 rect_overlap[4] = {120, 120, 180, 180};
      i32 rect_outside[4] = {200, 200, 300, 300};
      CHECK(pRectInRegion(r1, rect_inside) == 1, "RectInRegion inside");
      CHECK(pRectInRegion(r1, rect_overlap) == 1, "RectInRegion overlapping");
      CHECK(pRectInRegion(r1, rect_outside) == 0, "RectInRegion outside");

      // CombineRgn: AND
      int mode_and = pCombineRgn(rdst, r1, r2, 1);
      CHECK(mode_and == 2, "CombineRgn(AND) -> SIMPLEREGION");
      CHECK(pPtInRegion(rdst, 125, 125) == 1, "Combined AND region contains [100,150)");
      CHECK(pPtInRegion(rdst, 75, 75) == 0, "Combined AND region excludes [50,100)");

      if (pDeleteObject) {
        pDeleteObject(r1);
        pDeleteObject(r2);
        pDeleteObject(rdst);
      }
    }
  }

  // Cleanup
  (void)system(("rm -rf " + test_root).c_str());

  printf("=== Test Summary: %d passed, %d failed ===\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
