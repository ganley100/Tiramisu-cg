// tiramisu/src/desktop/desktop_stubs.cpp
// What the shared Library code calls from the Xbox engine, for the Windows
// build (filled in as the link asks for it).
#include "../trt/bridge_audio.h"
#include "../trt/bridge_dsound.h"
#include "../trt/trt_trace.h"

#define STB_IMAGE_IMPLEMENTATION
#include "../host/vendor/stb_image.h"

// No translated games run here (Windows runs them itself), so the engine's
// audio and trace hooks have nothing to connect to.
extern "C" {
void trt_audio_set_hooks(int (*)(const void*, u32, u32, u32, u32, void*), void*) {}
void trt_audio_set_voice_hook(trt_audio_voice_submit_fn, void*) {}
void trt_dsound_bind_sink(int (*)(const void*, u32, u32, u32, u32, void*), void*) {}
void trt_trace_init(const char*) {}
void trt_trace(const char*) {}
void trt_trace_close(void) {}
}

// ---- Steam downloads on Windows -------------------------------------------
// The Xbox app hands a downloaded game to its translation engine. On a PC the
// game runs as it is, so these only pick the game's exe.
#include "../trt/engine_synthesizer.h"
#include "../trt/bridge_steam.h"
#include <windows.h>
#include <cctype>
#include <fstream>
#include <string>

namespace {
bool is_exe(const std::string& p) {
  if (p.size() < 4 || _stricmp(p.c_str() + p.size() - 4, ".exe") != 0) return false;
  std::ifstream f(p, std::ios::binary);
  char mz[2] = {};
  return f.read(mz, 2) && mz[0] == 'M' && mz[1] == 'Z';
}
bool skip_name(const std::string& n) {
  static const char* bad[] = {"unins", "setup", "install", "redist", "vcredist", "dxsetup",
                              "crashreport", "crashhandler", "unitycrash", "launcherhelper",
                              "dotnet", "directx", "ue4prereq", "easyanticheat_setup"};
  std::string l;
  for (char c : n) l += (char)tolower((unsigned char)c);
  for (const char* b : bad)
    if (l.find(b) != std::string::npos) return true;
  return false;
}
// largest real exe, not deeper than 3 folders, not an installer or helper
void walk(const std::string& base, const std::string& rel, int depth, std::string* best,
          uint64_t* best_size) {
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((base + "\\" + rel + (rel.empty() ? "*" : "\\*")).c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::string n = fd.cFileName;
    if (n == "." || n == ".." || n == ".tiramisu") continue;
    const std::string r = rel.empty() ? n : rel + "\\" + n;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (depth < 3 && _stricmp(n.c_str(), "_CommonRedist") != 0 &&
          _stricmp(n.c_str(), "Redist") != 0)
        walk(base, r, depth + 1, best, best_size);
      continue;
    }
    if (skip_name(n) || !is_exe(base + "\\" + r)) continue;
    const uint64_t sz = ((uint64_t)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
    // a shallower exe wins unless a deeper one is much bigger (Unreal's
    // Binaries\Win64\Game-Win64-Shipping.exe next to a tiny launcher)
    if (best->empty() || sz > *best_size) {
      *best = r;
      *best_size = sz;
    }
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}
std::string fix(const char* rel) {
  std::string s = rel ? rel : "";
  for (char& c : s)
    if (c == '/') c = '\\';
  while (!s.empty() && (s[0] == '\\' || s[0] == '.')) s.erase(0, 1);
  return s;
}
}  // namespace

extern "C" uint32_t trt_steam_read_appid(const char* game_dir) {
  if (!game_dir || !game_dir[0]) return 0;
  std::ifstream f(std::string(game_dir) + "\\steam_appid.txt");
  unsigned long v = 0;
  if (!(f >> v) || v == 480 || v > 0xFFFFFFFFul) return 0;
  return (uint32_t)v;
}

extern "C" bool trt_find_guest_executable(const char* game_dir, const char* relative_exe,
                                          std::string* selected) {
  if (!game_dir || !game_dir[0] || !selected) return false;
  selected->clear();
  if (relative_exe) {
    const std::string r = fix(relative_exe);
    if (r.empty() || !is_exe(std::string(game_dir) + "\\" + r)) return false;
    *selected = r;
    return true;
  }
  uint64_t sz = 0;
  walk(game_dir, "", 0, selected, &sz);
  return !selected->empty();
}

extern "C" bool trt_synthesize_engine(const char* game_dir, const char* target_exe_hint,
                                      trt_engine_profile* out) {
  if (!out) return false;
  *out = {};
  std::string exe;
  if (!(target_exe_hint && trt_find_guest_executable(game_dir, target_exe_hint, &exe)) &&
      !trt_find_guest_executable(game_dir, nullptr, &exe))
    return false;
  out->game_dir = game_dir;
  out->main_exe_rel = exe;
  out->main_exe_abs = std::string(game_dir) + "\\" + exe;
  out->pe_scanned = true;
  return true;
}

int trt_pc2xb_translate_file(const char*, const char*) { return 0; }
extern "C" void trt_steam_set_identity(const char*, const char*) {}
extern "C" void trt_steam_set_owned_appids(const unsigned*, int) {}
extern "C" void trt_steam_set_friends(const trt_steam_friend_info*, int) {}
