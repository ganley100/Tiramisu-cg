// tiramisu/src/host/ps3_core.cpp - see ps3_core.h.
#include "ps3_core.h"

#include "host_log.h"

#include <windows.h>

#include <atomic>
#include <mutex>

namespace longan {
namespace ps3_core {
namespace {

using fn_boot = int (*)(const wchar_t*);
using fn_state = int (*)();
using fn_frame = int (*)(void*, size_t, uint32_t*, uint32_t*, uint64_t*);
using fn_stop = void (*)();
using fn_fw_install = int (*)(const wchar_t*);
using fn_fw_status = int (*)(uint32_t*, uint32_t*);

struct api {
  HMODULE dll = nullptr;
  fn_boot boot = nullptr;
  fn_state state = nullptr;
  fn_frame frame = nullptr;
  fn_stop stop = nullptr;
  fn_fw_install fw_install = nullptr;
  fn_fw_status fw_status = nullptr;
};

api g_api;
std::once_flag g_load_once;
bool g_loaded = false;
std::atomic<bool> g_fw_started{false};

void load() {
  // LoadPackagedLibrary: the app-container way to load a DLL from the package.
  HMODULE m = ::LoadPackagedLibrary(L"librpcs3core.dll", 0);
  if (!m) {
    log_line(("ps3 core: librpcs3core.dll not loaded (err " + std::to_string(GetLastError()) +
              ") - PS3 games cannot run in this build")
                 .c_str());
    return;
  }
  api a;
  a.dll = m;
  a.boot = (fn_boot)GetProcAddress(m, "rpcs3core_boot");
  a.state = (fn_state)GetProcAddress(m, "rpcs3core_state");
  a.frame = (fn_frame)GetProcAddress(m, "rpcs3core_frame");
  a.stop = (fn_stop)GetProcAddress(m, "rpcs3core_stop");
  a.fw_install = (fn_fw_install)GetProcAddress(m, "rpcs3core_install_firmware");
  a.fw_status = (fn_fw_status)GetProcAddress(m, "rpcs3core_firmware_status");
  if (!a.boot || !a.state || !a.frame || !a.stop || !a.fw_install || !a.fw_status) {
    log_line("ps3 core: librpcs3core.dll is missing rpcs3core_* exports - not used");
    FreeLibrary(m);
    return;
  }
  g_api = a;
  g_loaded = true;
  log_line("ps3 core: librpcs3core.dll loaded (RPCS3 via rpcs3-xbox)");
}

}  // namespace

bool available() {
  std::call_once(g_load_once, load);
  return g_loaded;
}

bool boot(const std::wstring& path) {
  if (!available()) return false;
  const int r = g_api.boot(path.c_str());
  if (r != 0) log_line(("ps3 core: boot refused (" + std::to_string(r) + ")").c_str());
  return r == 0;
}

state current_state() {
  if (!available()) return state::idle;
  const int s = g_api.state();
  return (s >= 0 && s <= 3) ? static_cast<state>(s) : state::failed;
}

bool frame(std::vector<uint8_t>* bgra, uint32_t* w, uint32_t* h, uint64_t* serial) {
  if (!available() || !bgra) return false;
  // 1920x1080 is the largest display RPCS3 presents here; size once.
  if (bgra->size() < 1920u * 1080u * 4u) bgra->resize(1920u * 1080u * 4u);
  return g_api.frame(bgra->data(), bgra->size(), w, h, serial) == 1;
}

void stop() {
  if (available()) g_api.stop();
}

bool install_firmware(const std::wstring& pup_path) {
  if (!available()) return false;
  g_fw_started = true;
  return g_api.fw_install(pup_path.c_str()) == 0;
}

int firmware_status(uint32_t* done, uint32_t* total) {
  if (!available() || !g_fw_started) return -2;
  return g_api.fw_status(done, total);
}

}  // namespace ps3_core
}  // namespace longan
