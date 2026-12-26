// tiramisu/src/desktop/main_win32.cpp
// Chris Game Library for Windows 11 (ROG Xbox Ally and other Windows PCs).
//
// A normal desktop program (not the Xbox app): the same Library screen as the
// console build, filled with the games the real Steam client has installed
// (every Steam library folder), launched through Steam itself
// (steam://rungameid/<appid>), so Steam's own DRM, overlay and cloud saves
// work as usual. Controller (XInput) and keyboard.
//
// Games that are not on Steam (an old prototype, a GOG zip...) are imported
// from a .zip (X on the controller, I on the keyboard, or drop the zip on the
// window): unpacked into %LOCALAPPDATA%\ChrisGameLibrary\Games\<name> and
// shown with their exe's own icon, launched directly.
//
// It can also stand in for the Windows desktop at sign-in ("--set-shell"):
// the per-user Winlogon Shell value then points at this exe, so the Ally
// boots straight into the Library. "--unset-shell" (or the Back+Start combo,
// then Y) puts Explorer back. Explorer can always be started from
// Ctrl+Alt+Del > Task Manager > Run new task > explorer.exe.
#include "../host/ui.h"
#include "../host/cover_art.h"
#include "../host/host_log.h"
#include "../host/settings.h"
#include "../host/audio.h"

#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <appmodel.h>
#include <xinput.h>
#include <shobjidl.h>
#include <d3d11_1.h>
#include <dxgi1_2.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <winrt/base.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

namespace {

std::wstring u8w(const std::string& s) {
  if (s.empty()) return {};
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
  return w;
}
std::string w8(const std::wstring& w) {
  if (w.empty()) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
  return s;
}

// ---- Steam's installed games (libraryfolders.vdf + appmanifest_*.acf) ----
struct steam_game {
  uint32_t appid = 0;
  std::string name, dir;
};

// "key" "value" pairs of a Valve KeyValues text file, flattened (nesting is
// ignored; enough for the few keys read here).
std::vector<std::pair<std::string, std::string>> vdf_pairs(const std::string& path) {
  std::vector<std::pair<std::string, std::string>> out;
  std::ifstream f(path, std::ios::binary);
  if (!f) return out;
  std::stringstream ss;
  ss << f.rdbuf();
  const std::string t = ss.str();
  std::vector<std::string> toks;
  for (size_t i = 0; i < t.size(); ++i) {
    if (t[i] == '"') {
      std::string v;
      for (++i; i < t.size() && t[i] != '"'; ++i) {
        if (t[i] == '\\' && i + 1 < t.size()) ++i;
        v += t[i];
      }
      toks.push_back(v);
    } else if (t[i] == '{' || t[i] == '}') {
      // a key followed by a block has no value: drop it so pairs stay aligned
      if (toks.size() % 2 == 1) toks.pop_back();
    }
  }
  for (size_t i = 0; i + 1 < toks.size(); i += 2) out.emplace_back(toks[i], toks[i + 1]);
  return out;
}

std::string steam_root() {
  wchar_t buf[MAX_PATH] = {};
  DWORD sz = sizeof(buf);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ,
                   nullptr, buf, &sz) != ERROR_SUCCESS)
    return {};
  std::string p = w8(buf);
  std::replace(p.begin(), p.end(), '/', '\\');
  return p;
}

std::vector<steam_game> scan_steam() {
  std::vector<steam_game> games;
  const std::string root = steam_root();
  if (root.empty()) {
    longan::log_line("steam: Steam is not installed (no SteamPath)");
    return games;
  }
  // Steam's own folder is in libraryfolders.vdf too, spelled differently
  // ("c:/program files (x86)/steam" vs "C:\\Program Files (x86)\\Steam"):
  // compare without case and trailing slashes
  std::vector<std::string> libs;
  auto add_lib = [&](std::string p) {
    std::replace(p.begin(), p.end(), '/', '\\');
    while (p.size() > 3 && p.back() == '\\') p.pop_back();
    for (const auto& l : libs)
      if (_stricmp(l.c_str(), p.c_str()) == 0) return;
    libs.push_back(p);
  };
  add_lib(root);
  for (auto& kv : vdf_pairs(root + "\\steamapps\\libraryfolders.vdf"))
    if (kv.first == "path") add_lib(kv.second);
  // tools and runtimes Steam installs that are not games
  static const uint32_t skip[] = {228980, 1070560, 1391110, 1628350, 1493710, 2180100, 250820};
  for (const auto& lib : libs) {
    WIN32_FIND_DATAA fd;
    HANDLE h = FindFirstFileA((lib + "\\steamapps\\appmanifest_*.acf").c_str(), &fd);
    if (h == INVALID_HANDLE_VALUE) continue;
    do {
      steam_game g;
      for (auto& kv : vdf_pairs(lib + "\\steamapps\\" + fd.cFileName)) {
        if (kv.first == "appid" && !g.appid) g.appid = (uint32_t)strtoul(kv.second.c_str(), nullptr, 10);
        else if (kv.first == "name" && g.name.empty()) g.name = kv.second;
        else if (kv.first == "installdir" && g.dir.empty())
          g.dir = lib + "\\steamapps\\common\\" + kv.second;
      }
      if (!g.appid || g.name.empty()) continue;
      if (std::find(std::begin(skip), std::end(skip), g.appid) != std::end(skip)) continue;
      if (g.name.rfind("Steamworks", 0) == 0 || g.name.rfind("Proton", 0) == 0) continue;
      bool dup = false;  // one entry per game, whatever folder lists it
      for (const auto& o : games) dup = dup || o.appid == g.appid;
      if (!dup) games.push_back(g);
    } while (FindNextFileA(h, &fd));
    FindClose(h);
  }
  std::sort(games.begin(), games.end(), [](const steam_game& a, const steam_game& b) {
    return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
  });
  char line[160];
  snprintf(line, sizeof line, "steam: %zu installed games in %zu library folder(s)", games.size(),
           libs.size());
  longan::log_line(line);
  return games;
}

// ---- imported (zip) games: <state>\Games\<name>, main exe found inside ----
std::string g_games_dir;
struct local_game {
  std::string name, dir, exe;
};
bool skip_exe(std::string n) {
  for (auto& c : n) c = (char)tolower((unsigned char)c);
  static const char* bad[] = {"unins", "setup", "redist", "vcredist", "dxsetup", "crash",
                              "dotnet", "directx", "install", "launcherpatcher", "updater",
                              "config", "uninstall", "report", "helper"};
  for (const char* b : bad)
    if (n.find(b) != std::string::npos) return true;
  return false;
}
// the biggest .exe in the folder tree that is not an installer or helper
void find_main_exe(const std::string& dir, int depth, std::string* best, ULONGLONG* best_sz) {
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::string n = fd.cFileName;
    if (n == "." || n == "..") continue;
    const std::string p = dir + "\\" + n;
    if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
      if (depth < 4) find_main_exe(p, depth + 1, best, best_sz);
    } else if (n.size() > 4 && _stricmp(n.c_str() + n.size() - 4, ".exe") == 0 && !skip_exe(n)) {
      const ULONGLONG sz = ((ULONGLONG)fd.nFileSizeHigh << 32) | fd.nFileSizeLow;
      // a shallower exe wins over a deeper one of similar size
      const ULONGLONG score = sz >> (depth * 1);
      if (score > *best_sz) *best_sz = score, *best = p;
    }
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}
std::vector<local_game> scan_local() {
  std::vector<local_game> out;
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((g_games_dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return out;
  do {
    const std::string n = fd.cFileName;
    if (n == "." || n == ".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    local_game g{n, g_games_dir + "\\" + n, {}};
    ULONGLONG sz = 0;
    find_main_exe(g.dir, 0, &g.exe, &sz);
    if (!g.exe.empty()) out.push_back(g);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
  std::sort(out.begin(), out.end(), [](const local_game& a, const local_game& b) {
    return _stricmp(a.name.c_str(), b.name.c_str()) < 0;
  });
  return out;
}

// ---- shell replacement (per user) ----
const wchar_t* kWinlogon = L"Software\\Microsoft\\Windows NT\\CurrentVersion\\Winlogon";
bool set_shell(bool on) {
  HKEY k;
  if (RegCreateKeyExW(HKEY_CURRENT_USER, kWinlogon, 0, nullptr, 0, KEY_SET_VALUE, nullptr, &k,
                      nullptr) != ERROR_SUCCESS)
    return false;
  LSTATUS r;
  if (on) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    r = RegSetValueExW(k, L"Shell", 0, REG_SZ, (const BYTE*)exe,
                       (DWORD)((wcslen(exe) + 1) * sizeof(wchar_t)));
  } else {
    r = RegDeleteValueW(k, L"Shell");
    if (r == ERROR_FILE_NOT_FOUND) r = ERROR_SUCCESS;
  }
  RegCloseKey(k);
  return r == ERROR_SUCCESS;
}
// Started by Windows as the full screen experience's home app (the MSIX
// package, package/desktop): there is nothing behind it either.
bool packaged() {
  UINT32 n = 0;
  return GetCurrentPackageFullName(&n, nullptr) == ERROR_INSUFFICIENT_BUFFER;
}
bool shell_is_us() {
  if (packaged()) return true;
  wchar_t v[MAX_PATH] = {}, exe[MAX_PATH] = {};
  DWORD sz = sizeof(v);
  if (RegGetValueW(HKEY_CURRENT_USER, kWinlogon, L"Shell", RRF_RT_REG_SZ, nullptr, v, &sz) !=
      ERROR_SUCCESS)
    return false;
  GetModuleFileNameW(nullptr, exe, MAX_PATH);
  return _wcsicmp(v, exe) == 0;
}

// ---- graphics ----
HWND g_hwnd = nullptr;
winrt::com_ptr<ID3D11Device> g_d3d;
winrt::com_ptr<IDXGISwapChain1> g_sc;
unsigned g_w = 1920, g_h = 1080;

HRESULT init_graphics() {
  RECT rc;
  GetClientRect(g_hwnd, &rc);
  g_w = std::max<LONG>(rc.right - rc.left, 640);
  g_h = std::max<LONG>(rc.bottom - rc.top, 360);
  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
                                 g_d3d.put(), nullptr, nullptr);
  if (FAILED(hr)) return hr;
  auto dxgi_dev = g_d3d.as<IDXGIDevice>();
  winrt::com_ptr<IDXGIAdapter> adapter;
  dxgi_dev->GetAdapter(adapter.put());
  winrt::com_ptr<IDXGIFactory2> fac;
  adapter->GetParent(__uuidof(IDXGIFactory2), fac.put_void());
  DXGI_SWAP_CHAIN_DESC1 d{};
  d.Width = g_w;
  d.Height = g_h;
  d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  d.SampleDesc.Count = 1;
  d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
  d.BufferCount = 2;
  d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
  hr = fac->CreateSwapChainForHwnd(g_d3d.get(), g_hwnd, &d, nullptr, nullptr, g_sc.put());
  if (FAILED(hr)) return hr;
  fac->MakeWindowAssociation(g_hwnd, DXGI_MWA_NO_ALT_ENTER);
  winrt::com_ptr<ID2D1Factory1> d2f;
  const D2D1_FACTORY_OPTIONS opt{};
  hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opt,
                         d2f.put_void());
  if (FAILED(hr)) return hr;
  winrt::com_ptr<IDWriteFactory> dwf;
  hr = DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                           reinterpret_cast<IUnknown**>(dwf.put()));
  if (FAILED(hr)) return hr;
  winrt::com_ptr<ID2D1Device> d2d;
  hr = d2f->CreateDevice(dxgi_dev.get(), d2d.put());
  if (FAILED(hr)) return hr;
  return longan::ui_init(g_w, g_h, d2f.get(), dwf.get(), d2d.get(), g_sc.get());
}

// ---- state ----
std::vector<steam_game> g_steam;
std::vector<local_game> g_local;  // shown after the Steam games
std::vector<longan::ui_game> g_games;
int g_sel = 0;
bool g_running = true;
bool g_launched = false;  // a game was started from the Library this session
DWORD g_game_started = 0;  // tick of the last launch (input pause while Steam starts it)

void publish() { longan::ui_set_games(g_games, g_sel); }

void rescan() {
  g_steam = scan_steam();
  g_games.clear();
  for (const auto& s : g_steam) {
    longan::ui_game g;
    g.name = u8w(s.name);
    g.key_utf8 = s.name;
    g.engine_type = L"Steam";
    g.meta = L"App " + std::to_wstring(s.appid);
    g.source_badge = L"Steam";
    g_games.push_back(g);
    longan::cover_art_request(s.name, s.dir, s.appid, "pc");
  }
  g_local = scan_local();
  for (const auto& l : g_local) {
    longan::ui_game g;
    g.name = u8w(l.name);
    g.key_utf8 = "zip:" + l.name;
    g.exe = u8w(l.exe);
    g.engine_type = L"Imported";
    g.source_badge = L"Imported";
    g.icon_only = true;
    g_games.push_back(g);
    longan::cover_art_request_icon(g.key_utf8, l.exe);
  }
  if (g_sel >= (int)g_games.size()) g_sel = 0;
  publish();
}

// Unpack a game zip into Games\<zip name> with Windows' own tar.exe (it
// refuses absolute paths and ".." entries), on a worker thread.
constexpr UINT WM_APP_IMPORTED = WM_APP + 1;
bool g_importing = false;
void import_zip(const std::wstring& zip) {
  if (g_importing) return;
  g_importing = true;
  std::wstring name = zip.substr(zip.find_last_of(L"\\/") + 1);
  if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".zip") == 0)
    name.resize(name.size() - 4);
  longan::ui_toast(L"Importing " + name + L"\u2026", 30.0f);
  std::thread([zip, name]() {
    const std::wstring dest = u8w(g_games_dir) + L"\\" + name;
    CreateDirectoryW(dest.c_str(), nullptr);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(sys) + L"\\tar.exe\" -xf \"" + zip + L"\" -C \"" +
                       dest + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    DWORD code = 1;
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                       nullptr, &si, &pi)) {
      WaitForSingleObject(pi.hProcess, INFINITE);
      GetExitCodeProcess(pi.hProcess, &code);
      CloseHandle(pi.hProcess);
      CloseHandle(pi.hThread);
    }
    std::string ex;
    ULONGLONG sz = 0;
    find_main_exe(w8(dest), 0, &ex, &sz);
    auto* msg = new std::wstring(
        code != 0 ? L"Couldn't unpack " + name + L" (tar error " + std::to_wstring(code) + L")"
        : ex.empty() ? L"Imported " + name + L", but there is no game .exe in it"
                     : L"Imported " + name);
    char line[512];
    snprintf(line, sizeof line, "import %s: tar exit %lu, exe %s", w8(name).c_str(),
             (unsigned long)code, ex.empty() ? "(none)" : ex.c_str());
    longan::log_line(line);
    PostMessageW(g_hwnd, WM_APP_IMPORTED, 0, (LPARAM)msg);
  }).detach();
}
void pick_zip() {
  winrt::com_ptr<IFileOpenDialog> dlg;
  if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                              IID_PPV_ARGS(dlg.put()))))
    return;
  const COMDLG_FILTERSPEC f[] = {{L"Game zip", L"*.zip"}};
  dlg->SetFileTypes(1, f);
  dlg->SetTitle(L"Import a game zip");
  if (FAILED(dlg->Show(g_hwnd))) return;
  winrt::com_ptr<IShellItem> it;
  if (FAILED(dlg->GetResult(it.put()))) return;
  PWSTR path = nullptr;
  if (SUCCEEDED(it->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
    import_zip(path);
    CoTaskMemFree(path);
  }
}

void launch(int i) {
  if (i >= (int)g_steam.size() && i < (int)(g_steam.size() + g_local.size())) {
    const local_game& l = g_local[i - g_steam.size()];
    std::wstring exe = u8w(l.exe), cwd = exe.substr(0, exe.find_last_of(L'\\'));
    std::wstring cmd = L"\"" + exe + L"\"";
    STARTUPINFOW si{sizeof si};
    PROCESS_INFORMATION pi{};
    const BOOL ok = CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr,
                                   cwd.c_str(), &si, &pi);
    char line[512];
    snprintf(line, sizeof line, "launch %s: %s (%s)", l.name.c_str(), l.exe.c_str(),
             ok ? "started" : "failed");
    longan::log_line(line);
    if (ok) {
      CloseHandle(pi.hProcess);
      CloseHandle(pi.hThread);
      g_game_started = GetTickCount();
      g_launched = true;
    } else {
      longan::ui_toast(L"Couldn't start " + u8w(l.name), 4.0f);
    }
    return;
  }
  if (i < 0 || i >= (int)g_steam.size()) return;
  const std::wstring uri = L"steam://rungameid/" + std::to_wstring(g_steam[i].appid);
  char line[256];
  snprintf(line, sizeof line, "launch %s via Steam (app %u)", g_steam[i].name.c_str(),
           g_steam[i].appid);
  longan::log_line(line);
  ShellExecuteW(nullptr, L"open", uri.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  g_game_started = GetTickCount();
  g_launched = true;
}

void move(int how) {  // 0 left, 1 right, 2 up, 3 down
  if (g_games.empty()) return;
  if (how < 2) g_sel = longan::ui_library_move(g_sel, how == 0 ? -1 : 1);
  else g_sel = longan::ui_library_move_row(g_sel, how == 2 ? -1 : 1);
  publish();
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CLOSE:
      g_running = false;
      return 0;
    case WM_KEYDOWN:
      switch (w) {
        case VK_LEFT: move(0); break;
        case VK_RIGHT: move(1); break;
        case VK_UP: move(2); break;
        case VK_DOWN: move(3); break;
        case VK_RETURN: launch(g_sel); break;
        case VK_F5: rescan(); break;
        case 'I': pick_zip(); break;
        case VK_ESCAPE:
          if (!shell_is_us()) g_running = false;  // as the shell there is nothing behind it
          break;
      }
      return 0;
    case WM_DROPFILES: {
      HDROP d = (HDROP)w;
      wchar_t p[MAX_PATH];
      if (DragQueryFileW(d, 0, p, MAX_PATH)) import_zip(p);
      DragFinish(d);
      return 0;
    }
    case WM_APP_IMPORTED: {
      auto* msg = (std::wstring*)l;
      g_importing = false;
      longan::ui_toast(*msg, 4.0f);
      delete msg;
      rescan();
      return 0;
    }
    case WM_LBUTTONDOWN: {
      const auto c = longan::ui_hit_test((short)LOWORD(l), (short)HIWORD(l));
      if (c.type == longan::ui_click_type::select_game) {
        g_sel = c.index;
        publish();
      } else if (c.type == longan::ui_click_type::play) {
        launch(c.index);
      }
      return 0;
    }
  }
  return DefWindowProcW(h, m, w, l);
}

// XInput from xinput1_4.dll (Windows 8+; the import library in the SDK
// points at the UWP-only XINPUTUAP.dll)
DWORD pad_state(DWORD i, XINPUT_STATE* st) {
  using fn_t = DWORD(WINAPI*)(DWORD, XINPUT_STATE*);
  static fn_t fn = []() -> fn_t {
    HMODULE m = LoadLibraryW(L"xinput1_4.dll");
    if (!m) m = LoadLibraryW(L"xinput9_1_0.dll");
    return m ? (fn_t)GetProcAddress(m, "XInputGetState") : nullptr;
  }();
  return fn ? fn(i, st) : ERROR_DEVICE_NOT_CONNECTED;
}

// Should the Library take controller input now? Not while a game we started
// has the screen; yes otherwise. In Windows' full screen experience the
// Library's window is not always the active one (the full screen host, the
// Game Bar...), so "is our window active" alone would ignore every button.
std::string exe_of(HWND w) {
  DWORD pid = 0;
  GetWindowThreadProcessId(w, &pid);
  std::string name;
  if (HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
    wchar_t buf[MAX_PATH];
    DWORD n = MAX_PATH;
    if (QueryFullProcessImageNameW(h, 0, buf, &n)) {
      const std::wstring f(buf, n);
      name = w8(f.substr(f.find_last_of(L'\\') + 1));
    }
    CloseHandle(h);
  }
  return name;
}
bool input_for_us() {
  HWND fg = GetForegroundWindow();
  static HWND last_fg = (HWND)-1;
  const std::string exe = fg ? exe_of(fg) : std::string();
  if (fg != last_fg) {
    last_fg = fg;
    char cls[128] = {};
    if (fg) GetClassNameA(fg, cls, sizeof cls);
    char line[300];
    snprintf(line, sizeof line, "focus: active window %s (%s)%s", exe.empty() ? "-" : exe.c_str(),
             cls, fg == g_hwnd ? " = the Library" : "");
    longan::log_line(line);
  }
  if (!fg || fg == g_hwnd) return true;
  DWORD pid = 0;
  GetWindowThreadProcessId(fg, &pid);
  if (pid == GetCurrentProcessId() || !g_launched) return true;
  // Windows' own shell and overlay windows never count as a game
  static const char* shell[] = {"explorer.exe", "ShellHost.exe", "ShellExperienceHost.exe",
                                "StartMenuExperienceHost.exe", "ApplicationFrameHost.exe",
                                "GameBar.exe", "GameBarFTServer.exe", "XboxPcApp.exe",
                                "TextInputHost.exe", "SearchHost.exe", "LockApp.exe",
                                "ArmouryCrate.exe", "ArmourySocketServer.exe"};
  for (const char* e : shell)
    if (_stricmp(exe.c_str(), e) == 0) return true;
  // a full screen window of another program: the game has the screen
  RECT r{}, m{};
  MONITORINFO mi{sizeof mi};
  GetWindowRect(fg, &r);
  if (GetMonitorInfoW(MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST), &mi)) m = mi.rcMonitor;
  const bool full = r.left <= m.left && r.top <= m.top && r.right >= m.right && r.bottom >= m.bottom;
  return !full;
}

void poll_pad() {
  static WORD prev = 0;
  static DWORD next_repeat = 0;
  XINPUT_STATE st{};
  WORD b = 0;
  // every connected controller (the Ally's built-in one may not be slot 0)
  static DWORD seen = 0;
  for (DWORD i = 0; i < 4; ++i)
    if (pad_state(i, &st) == ERROR_SUCCESS) {
      if (!(seen & (1u << i))) {
        seen |= 1u << i;
        char line[64];
        snprintf(line, sizeof line, "pad: controller in slot %lu", (unsigned long)i);
        longan::log_line(line);
      }
      WORD pb = st.Gamepad.wButtons;
      const SHORT lx = st.Gamepad.sThumbLX, ly = st.Gamepad.sThumbLY;
      if (lx < -16000) pb |= XINPUT_GAMEPAD_DPAD_LEFT;
      if (lx > 16000) pb |= XINPUT_GAMEPAD_DPAD_RIGHT;
      if (ly > 16000) pb |= XINPUT_GAMEPAD_DPAD_UP;
      if (ly < -16000) pb |= XINPUT_GAMEPAD_DPAD_DOWN;
      b |= pb;
    }
  if (!input_for_us()) {  // a game has the screen
    prev = b;
    return;
  }
  const WORD down = b & ~prev;
  const DWORD now = GetTickCount();
  const WORD dirs = XINPUT_GAMEPAD_DPAD_LEFT | XINPUT_GAMEPAD_DPAD_RIGHT |
                    XINPUT_GAMEPAD_DPAD_UP | XINPUT_GAMEPAD_DPAD_DOWN;
  WORD fire = down;
  if ((b & dirs) && !(down & dirs) && now >= next_repeat) fire |= b & dirs;  // held: repeat
  if (down & dirs) next_repeat = now + 380;
  else if (fire & dirs) next_repeat = now + 110;
  if (fire & XINPUT_GAMEPAD_DPAD_LEFT) move(0);
  if (fire & XINPUT_GAMEPAD_DPAD_RIGHT) move(1);
  if (fire & XINPUT_GAMEPAD_DPAD_UP) move(2);
  if (fire & XINPUT_GAMEPAD_DPAD_DOWN) move(3);
  if ((down & XINPUT_GAMEPAD_A) && now - g_game_started > 3000) launch(g_sel);
  if (down & XINPUT_GAMEPAD_Y) rescan();
  if (down & XINPUT_GAMEPAD_X) pick_zip();
  // Back + Start: leave (as the shell: open the Windows desktop instead)
  if ((b & XINPUT_GAMEPAD_BACK) && (b & XINPUT_GAMEPAD_START) &&
      (down & (XINPUT_GAMEPAD_BACK | XINPUT_GAMEPAD_START))) {
    if (shell_is_us()) ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOW);
    else g_running = false;
  }
  prev = b;
}

std::string state_dir() {
  wchar_t* p = nullptr;
  std::wstring base = L".";
  if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &p))) base = p;
  CoTaskMemFree(p);
  const std::wstring dir = base + L"\\ChrisGameLibrary";
  CreateDirectoryW(dir.c_str(), nullptr);
  return w8(dir);
}

}  // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR cmd, int) {
  if (cmd && wcsstr(cmd, L"--set-shell")) {
    const bool ok = set_shell(true);
    MessageBoxW(nullptr,
                ok ? L"Chris Game Library will start instead of the Windows desktop the next "
                     L"time you sign in.\n\nTo undo: run it with --unset-shell, or press "
                     L"Back+Start in the Library to open the desktop."
                   : L"Could not change the sign-in shell.",
                L"Chris Game Library", MB_OK);
    return ok ? 0 : 1;
  }
  if (cmd && wcsstr(cmd, L"--unset-shell")) {
    const bool ok = set_shell(false);
    MessageBoxW(nullptr,
                ok ? L"The Windows desktop is back as the sign-in shell."
                   : L"Could not change the sign-in shell.",
                L"Chris Game Library", MB_OK);
    return ok ? 0 : 1;
  }
  winrt::init_apartment(winrt::apartment_type::single_threaded);
  SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
  const std::string dir = state_dir();
  longan::log_open(dir);
  longan::log_line("Chris Game Library for Windows starting");
  longan::settings_load(dir);
  longan::cover_art_init(dir);
  g_games_dir = dir + "\\Games";
  CreateDirectoryA(g_games_dir.c_str(), nullptr);
  longan::audio_init();

  WNDCLASSW wc{};
  wc.lpfnWndProc = wndproc;
  wc.hInstance = inst;
  wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
  wc.lpszClassName = L"ChrisGameLibrary";
  RegisterClassW(&wc);
  HMONITOR mon = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
  MONITORINFO mi{sizeof mi};
  GetMonitorInfoW(mon, &mi);
  const RECT r = mi.rcMonitor;
  g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Chris Game Library", WS_POPUP | WS_VISIBLE,
                           r.left, r.top, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                           inst, nullptr);
  const HRESULT hr = init_graphics();
  if (FAILED(hr)) {
    wchar_t msg[128];
    swprintf(msg, 128, L"Graphics could not start (0x%08lx).", (unsigned long)hr);
    MessageBoxW(g_hwnd, msg, L"Chris Game Library", MB_OK | MB_ICONERROR);
    return 1;
  }
  DragAcceptFiles(g_hwnd, TRUE);
  SetForegroundWindow(g_hwnd);
  SetFocus(g_hwnd);
  longan::ui_set_screen(longan::UI_LIBRARY);
  longan::ui_dismiss_first_run();
  rescan();

  while (g_running) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    poll_pad();
    if (IsIconic(g_hwnd)) {
      Sleep(50);
      continue;
    }
    longan::ui_render();
    g_sc->Present(1, 0);
  }
  longan::ui_shutdown();
  longan::log_close();
  return 0;
}
