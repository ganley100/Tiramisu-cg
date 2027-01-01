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
#include "../host/steam_client.h"
#include "../host/steam_install.h"
#include "../host/ui_sfx.h"
#include "../host/webxfer.h"
#include "../host/gog_client.h"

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
#include <atomic>
#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <cwctype>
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
std::string g_state_dir;
struct local_game {
  std::string name, dir, exe;
  uint32_t appid = 0;  // a Steam build downloaded from the Steam tab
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
// ---- where games live: this PC, or another drive such as the SD card ----
// The choice is a drive root ("D:\\") kept in <state>\\games_drive.txt; games
// then go to <drive>\\ChrisGameLibrary\\Games. Any drive's own \\Games folder
// (games copied onto the card by hand) is listed too.
struct drive_info {
  std::string root;  // "D:\\"
  std::wstring label;
  bool removable = false;
};
std::vector<drive_info> other_drives() {
  std::vector<drive_info> out;
  wchar_t sysdir[MAX_PATH] = L"C:\\";
  GetWindowsDirectoryW(sysdir, MAX_PATH);
  const DWORD mask = GetLogicalDrives();
  for (int i = 0; i < 26; ++i) {
    if (!(mask & (1u << i))) continue;
    const char letter = (char)('A' + i);
    if (toupper(letter) == toupper((char)sysdir[0])) continue;
    const std::string root = std::string(1, letter) + ":\\";
    const UINT t = GetDriveTypeA(root.c_str());
    if (t != DRIVE_REMOVABLE && t != DRIVE_FIXED) continue;
    wchar_t name[MAX_PATH] = {};
    if (!GetVolumeInformationA(root.c_str(), nullptr, 0, nullptr, nullptr, nullptr, nullptr, 0))
      continue;  // no media (an empty card slot)
    GetVolumeInformationW(u8w(root).c_str(), name, MAX_PATH, nullptr, nullptr, nullptr, nullptr, 0);
    drive_info d{root, name, t == DRIVE_REMOVABLE};
    out.push_back(d);
  }
  return out;
}
std::wstring drive_label(const std::string& root) {
  if (root.empty()) return L"This PC (C:)";
  for (const auto& d : other_drives())
    if (_stricmp(d.root.c_str(), root.c_str()) == 0) {
      std::wstring l = d.removable ? L"SD card" : (d.label.empty() ? L"Drive" : d.label);
      return l + L" (" + u8w(root.substr(0, 2)) + L")";
    }
  return u8w(root.substr(0, 2)) + L" (not connected)";
}
std::string g_games_drive;  // "" = this PC
std::string games_dir_for(const std::string& state, const std::string& drive) {
  return drive.empty() ? state + "\\Games" : drive + "ChrisGameLibrary\\Games";
}

void scan_root(const std::string& root, std::vector<local_game>& out) {
  WIN32_FIND_DATAA fd;
  HANDLE h = FindFirstFileA((root + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    const std::string n = fd.cFileName;
    if (n == "." || n == ".." || !(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
    bool dup = false;
    for (const auto& o : out) dup = dup || _stricmp(o.name.c_str(), n.c_str()) == 0;
    if (dup) continue;
    local_game g{n, root + "\\" + n, {}};
    const auto steam = longan::inspect_steam_install(g.dir);
    if (steam.app_id && steam.state == longan::steam_install_state::incomplete) continue;
    if (steam.app_id && steam.state == longan::steam_install_state::ready) {
      g.appid = steam.app_id;
      g.exe = g.dir + "\\" + steam.executable;
    } else {
      ULONGLONG sz = 0;
      find_main_exe(g.dir, 0, &g.exe, &sz);
    }
    if (!g.exe.empty()) out.push_back(g);
  } while (FindNextFileA(h, &fd));
  FindClose(h);
}
std::vector<local_game> scan_local() {
  std::vector<local_game> out;
  scan_root(g_games_dir, out);
  // the app's Games folder on this PC when games now go elsewhere, and any
  // drive's own Games folder (an SD card filled on another PC)
  scan_root(g_state_dir + "\\Games", out);
  for (const auto& d : other_drives()) {
    scan_root(d.root + "Games", out);
    scan_root(d.root + "ChrisGameLibrary\\Games", out);
  }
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
std::vector<local_game> g_local;
std::vector<longan::ui_game> g_games;
// g_games is one A-Z list of every game. g_order[i] says where the game in row i
// came from: below g_steam.size() it is a Steam game, else g_local[n - g_steam.size()].
std::vector<int> g_order;
int row_of(int raw) {
  for (int i = 0; i < (int)g_order.size(); ++i)
    if (g_order[i] == raw) return i;
  return 0;
}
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
    g.meta.clear();  // (the Home screen shows meta as the input mode)
    g.source_badge = L"Steam";
    g_games.push_back(g);
    longan::cover_art_request(s.name, s.dir, s.appid, "pc");
  }
  g_local = scan_local();
  for (const auto& l : g_local) {
    longan::ui_game g;
    g.name = u8w(l.name);
    g.exe = u8w(l.exe);
    if (l.appid) {  // a Steam build: its cover from the time of that build
      g.key_utf8 = l.name;
      // A copy you renamed with "mod" in the name (e.g. "Skater XL Modded")
      // is your modded install, not a plain Steam build.
      // (whole words only, so "Modern Warfare" stays a Steam build)
      bool modded = false;
      std::string word;
      for (size_t k = 0; k <= l.name.size(); ++k) {
        const char c = k < l.name.size() ? (char)tolower((unsigned char)l.name[k]) : ' ';
        if (isalnum((unsigned char)c)) { word += c; continue; }
        if (word == "mod" || word == "mods" || word == "modded") modded = true;
        word.clear();
      }
      g.engine_type = modded ? L"Modded" : L"Steam build";
      g.source_badge = L"Steam";
      g.meta.clear();
      g_games.push_back(g);
      longan::cover_art_request(l.name, l.dir, l.appid, "pc");
      continue;
    }
    g.key_utf8 = "zip:" + l.name;
    g.engine_type = L"Imported";
    g.source_badge = L"Imported";
    g.icon_only = true;
    g_games.push_back(g);
    longan::cover_art_request_icon(g.key_utf8, l.exe);
  }
  // One list, A-Z, whatever the game came from (Steam, a Steam build, an import).
  g_order.resize(g_games.size());
  for (int i = 0; i < (int)g_order.size(); ++i) g_order[i] = i;
  std::stable_sort(g_order.begin(), g_order.end(), [](int a, int b) {
    return _wcsicmp(g_games[a].name.c_str(), g_games[b].name.c_str()) < 0;
  });
  std::vector<longan::ui_game> sorted;
  sorted.reserve(g_games.size());
  for (int raw : g_order) sorted.push_back(g_games[raw]);
  g_games.swap(sorted);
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

// Steam is running and signed in (what a Steam game checks when it starts).
bool steam_ready() {
  DWORD pid = 0, user = 0, sz = sizeof(DWORD);
  if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"pid",
                   RRF_RT_REG_DWORD, nullptr, &pid, &sz) != ERROR_SUCCESS || !pid)
    return false;
  sz = sizeof(DWORD);
  RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam\\ActiveProcess", L"ActiveUser",
               RRF_RT_REG_DWORD, nullptr, &user, &sz);
  HANDLE h = OpenProcess(SYNCHRONIZE, FALSE, pid);
  if (!h) return false;
  const bool alive = WaitForSingleObject(h, 0) == WAIT_TIMEOUT;
  CloseHandle(h);
  return alive && user != 0;
}

std::atomic<bool> g_waiting_for_steam{false};

void start_local(const local_game& l) {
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
}

void launch(int row) {
  if (row < 0 || row >= (int)g_order.size()) return;
  const int i = g_order[row];
  if (i >= (int)g_steam.size() && i < (int)(g_steam.size() + g_local.size())) {
    const local_game l = g_local[i - g_steam.size()];
    // A downloaded Steam build (or your modded copy of one) needs Steam
    // running and signed in; started without it, the game opens Steam and
    // quits, which is why it used to take a second press. So start Steam
    // first (in the background), wait for it, then start the game.
    if (l.appid && !steam_ready() && !steam_root().empty()) {
      if (g_waiting_for_steam.exchange(true)) return;  // already on its way
      longan::ui_toast(L"Starting Steam first, then " + u8w(l.name) + L"...", 5.0f);
      longan::log_line(("launch " + l.name + ": starting Steam first").c_str());
      g_game_started = GetTickCount();
      std::thread([l]() {
        const std::wstring steam = u8w(steam_root()) + L"\\steam.exe";
        ShellExecuteW(nullptr, L"open", steam.c_str(), L"-silent", nullptr, SW_SHOWMINNOACTIVE);
        const DWORD t0 = GetTickCount();
        while (!steam_ready() && GetTickCount() - t0 < 90000) Sleep(500);
        longan::log_line(steam_ready() ? "steam: ready, starting the game"
                                       : "steam: still not ready after 90 s, starting the game anyway");
        Sleep(2000);  // let Steam finish signing in
        start_local(l);
        g_waiting_for_steam = false;
      }).detach();
      return;
    }
    start_local(l);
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

// ---- Steam tab: sign in with the Steam app's QR code, then download any
// game in the account - the current version, a beta, or an older build by its
// depot manifest (as Steam's console download_depot command takes it). Each
// download is its own folder under Games and shows in the Library. ----
longan::ui_screen g_screen = longan::UI_LIBRARY;
std::atomic<bool> g_steam_changed{false};
void steam_done() { g_steam_changed.store(true); }

void sync_steam() {
  static DWORD next = 0;
  if (GetTickCount() < next) return;
  next = GetTickCount() + 250;
  const auto acct = longan::steam_client_account();
  longan::ui_set_steam_account(acct.signed_in, acct.steamid64,
                               u8w(acct.persona.empty() ? acct.account_name : acct.persona),
                               u8w(acct.status_line));
  std::vector<longan::ui_steam_item> items;
  for (const auto& r : longan::steam_client_items()) {
    longan::ui_steam_item u;
    u.title = u8w(r.title);
    u.app_id = r.app_id;
    u.size_str = u8w(r.size_str);
    u.installed = r.installed;
    u.downloading = r.downloading;
    u.queued = r.queued;
    u.download_pct = r.download_pct;
    u.status_str = u8w(r.status_text);
    u.install_dir = u8w(r.install_dir);
    for (const auto& b : r.betas) u.betas.push_back(u8w(b));
    u.betas_loaded = r.betas_loaded;
    u.betas_loading = r.betas_loading;
    items.push_back(std::move(u));
  }
  longan::ui_set_steam_items(items);
  const std::string portal = longan::webxfer_url();
  if (g_screen == longan::UI_STEAM && !acct.signed_in) longan::ui_set_qr(acct.qr_url);
  else if (longan::settings_get().show_qr && !portal.empty()) longan::ui_set_qr(portal);
  else longan::ui_set_qr(std::string());
  longan::ui_set_transfer(u8w(portal), u8w(longan::webxfer_status_line()));
  uint64_t up_done = 0, up_total = 0;
  std::string up_label;
  longan::webxfer_upload_progress(&up_done, &up_total, &up_label);
  longan::ui_set_upload_progress(up_done, up_total, u8w(up_label));
  // GOG tab
  const auto gacct = longan::gog_client_account();
  std::vector<longan::ui_gog_item> gitems;
  static std::vector<uint64_t> art_done;
  for (const auto& r : longan::gog_client_items()) {
    longan::ui_gog_item u;
    u.id = r.id;
    u.title = u8w(r.title);
    u.key_utf8 = r.title;
    u.status = u8w(r.status);
    u.pct = r.pct;
    u.installed = r.installed;
    u.downloading = r.downloading;
    u.queued = r.queued;
    u.windows = r.windows;
    if (std::find(art_done.begin(), art_done.end(), r.id) == art_done.end()) {
      art_done.push_back(r.id);
      longan::cover_art_request(r.title, r.install_dir, 0, "pc");
    }
    gitems.push_back(std::move(u));
  }
  longan::ui_set_gog(gitems, gacct.signed_in, u8w(gacct.status_line),
                     portal.empty() ? std::string() : portal + "#gog");
  // free space on the games drive
  static DWORD next_disk = 0;
  if (GetTickCount() >= next_disk) {
    next_disk = GetTickCount() + 10000;
    ULARGE_INTEGER freeb{}, total{};
    if (GetDiskFreeSpaceExA(g_games_dir.c_str(), &freeb, &total, nullptr))
      longan::ui_set_storage((total.QuadPart - freeb.QuadPart) / 1e9, total.QuadPart / 1e9);
  }
}

void sync_tools();
void sync_settings();
void set_screen(longan::ui_screen s) {
  if ((int)s < 0 || (int)s >= (int)longan::UI_TAB_COUNT) return;
  g_screen = s;
  longan::ui_set_screen(s);
  longan::ui_sfx_move();
  if (s == longan::UI_STEAM) {
    const auto acct = longan::steam_client_account();
    if (!acct.signed_in && !acct.busy && acct.qr_url.empty())
      longan::steam_client_begin_qr(steam_done);
  } else if (s == longan::UI_GOG) {
    const auto g = longan::gog_client_account();
    if (g.signed_in && !g.busy && longan::gog_client_items().empty())
      longan::gog_client_refresh(steam_done);
  } else if (s == longan::UI_TOOLS) {
    sync_tools();
  } else if (s == longan::UI_SETTINGS) {
    sync_settings();
  }
}
void next_tab(int dir) {
  set_screen((longan::ui_screen)(((int)g_screen + dir + (int)longan::UI_TAB_COUNT) %
                                 (int)longan::UI_TAB_COUNT));
}

// A typed or pasted build: "download_depot 962730 962731 4406763129603688303",
// "-app 962730 -depot 962731 -manifest 4406...", or just the numbers. More
// depot/manifest pairs may follow.
bool parse_depot_command(const std::wstring& text, uint32_t* app, std::string* pairs) {
  std::vector<std::wstring> words;
  std::wstring w;
  for (wchar_t c : text + L" ") {
    if (iswspace(c) || c == L',') {
      if (!w.empty()) words.push_back(w), w.clear();
    } else {
      w += c;
    }
  }
  std::vector<unsigned long long> app_n, depot_n, man_n, plain;
  for (size_t i = 0; i < words.size(); ++i) {
    std::wstring k = words[i];
    for (auto& c : k) c = (wchar_t)towlower(c);
    auto num = [&](size_t j, unsigned long long* v) {
      if (j >= words.size() || words[j].empty() || words[j].size() > 20) return false;
      for (wchar_t c : words[j])
        if (c < L'0' || c > L'9') return false;
      *v = wcstoull(words[j].c_str(), nullptr, 10);
      return true;
    };
    unsigned long long v = 0;
    if ((k == L"-app" || k == L"-depot" || k == L"-manifest") && num(i + 1, &v)) {
      (k == L"-app" ? app_n : k == L"-depot" ? depot_n : man_n).push_back(v);
      ++i;
    } else if (num(i, &v)) {
      plain.push_back(v);
    }
  }
  std::vector<std::pair<unsigned long long, unsigned long long>> pins;
  if (!app_n.empty()) {
    if (depot_n.empty() || depot_n.size() != man_n.size()) return false;
    *app = (uint32_t)app_n[0];
    for (size_t i = 0; i < depot_n.size(); ++i) pins.push_back({depot_n[i], man_n[i]});
  } else {
    if (plain.size() < 3 || plain.size() % 2 != 1) return false;
    *app = (uint32_t)plain[0];
    for (size_t i = 1; i + 1 < plain.size(); i += 2) pins.push_back({plain[i], plain[i + 1]});
  }
  if (!*app || *app != (unsigned long long)(uint32_t)*app || pins.empty()) return false;
  pairs->clear();
  for (const auto& p : pins) {
    if (!p.first || p.first > 0xFFFFFFFFull || !p.second) return false;
    *pairs += (pairs->empty() ? "" : "-") + std::to_string(p.first) + "-" + std::to_string(p.second);
  }
  return true;
}

// A small box to type or paste the command (the clipboard is filled in when it
// already holds one). On the Ally the touch keyboard opens with the text box.
std::wstring g_box_text;
bool g_box_ok = false;
LRESULT CALLBACK box_proc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_COMMAND:
      if (LOWORD(w) == IDOK || LOWORD(w) == IDCANCEL) {
        if (LOWORD(w) == IDOK) {
          wchar_t buf[512] = {};
          GetWindowTextW(GetDlgItem(h, 100), buf, 512);
          g_box_text = buf;
          g_box_ok = true;
        }
        DestroyWindow(h);
        return 0;
      }
      break;
    case WM_CLOSE:
      DestroyWindow(h);
      return 0;
  }
  return DefWindowProcW(h, m, w, l);
}
std::wstring clipboard_text() {
  std::wstring t;
  if (!OpenClipboard(g_hwnd)) return t;
  if (HANDLE d = GetClipboardData(CF_UNICODETEXT))
    if (auto* p = (const wchar_t*)GlobalLock(d)) {
      t = p;
      GlobalUnlock(d);
    }
  CloseClipboard();
  return t.size() > 400 ? std::wstring() : t;
}
// A small text box over the Library (the touch keyboard opens with it on
// the Ally). Returns false when cancelled.
bool ask_text(const wchar_t* title, const wchar_t* hint, const wchar_t* button,
              const std::wstring& prefill, std::wstring* out) {
  static bool reg = false;
  HINSTANCE inst = GetModuleHandleW(nullptr);
  if (!reg) {
    WNDCLASSW wc{};
    wc.lpfnWndProc = box_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)(COLOR_WINDOW + 1);
    wc.lpszClassName = L"CGLDepotBox";
    RegisterClassW(&wc);
    reg = true;
  }
  const UINT dpi = GetDpiForWindow(g_hwnd);
  auto px = [dpi](int v) { return MulDiv(v, (int)dpi, 96); };
  RECT r;
  GetWindowRect(g_hwnd, &r);
  const int bw = px(640), bh = px(226);
  HWND box = CreateWindowExW(WS_EX_TOPMOST | WS_EX_DLGMODALFRAME, L"CGLDepotBox", title,
                             WS_POPUP | WS_CAPTION | WS_SYSMENU,
                             r.left + (r.right - r.left - bw) / 2, r.top + (r.bottom - r.top - bh) / 3,
                             bw, bh, g_hwnd, nullptr, inst, nullptr);
  HFONT font = CreateFontW(-px(15), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                           CLEARTYPE_QUALITY, 0, L"Segoe UI");
  auto child = [&](const wchar_t* cls, const wchar_t* text, DWORD style, int x, int y, int w,
                   int h, int id) {
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, px(x), px(y), px(w),
                             px(h), box, (HMENU)(INT_PTR)id, inst, nullptr);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, TRUE);
    return c;
  };
  child(L"STATIC", hint, 0, 14, 10, 600, 76, -1);
  HWND edit = child(L"EDIT", prefill.c_str(), WS_BORDER | WS_TABSTOP | ES_AUTOHSCROLL, 14, 92, 600, 28, 100);
  child(L"BUTTON", button, WS_TABSTOP | BS_DEFPUSHBUTTON, 394, 136, 106, 32, IDOK);
  child(L"BUTTON", L"Cancel", WS_TABSTOP, 508, 136, 106, 32, IDCANCEL);
  ShowWindow(box, SW_SHOW);
  SetForegroundWindow(box);
  SetFocus(edit);
  SendMessageW(edit, EM_SETSEL, 0, -1);
  g_box_ok = false;
  EnableWindow(g_hwnd, FALSE);
  MSG msg;
  while (IsWindow(box) && GetMessageW(&msg, nullptr, 0, 0)) {
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN) {
      SendMessageW(box, WM_COMMAND, IDOK, 0);
      continue;
    }
    if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
      SendMessageW(box, WM_COMMAND, IDCANCEL, 0);
      continue;
    }
    if (!IsDialogMessageW(box, &msg)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }
  EnableWindow(g_hwnd, TRUE);
  SetForegroundWindow(g_hwnd);
  DeleteObject(font);
  if (g_box_ok) *out = g_box_text;
  return g_box_ok;
}

bool steam_signed_in_or_say() {
  if (longan::steam_client_account().signed_in) return true;
  longan::ui_toast(L"Sign in with Steam first (scan the QR code on the Steam tab)", 3.0f);
  return false;
}

void depot_box() {
  if (!steam_signed_in_or_say()) return;
  std::wstring clip = clipboard_text(), text;
  uint32_t a = 0;
  std::string pr;
  if (!ask_text(L"Download an older Steam build",
                L"Paste or type a Steam console command, for example:\n"
                L"download_depot 962730 962731 961873864225958869",
                L"Download", parse_depot_command(clip, &a, &pr) ? clip : std::wstring(), &text))
    return;
  uint32_t app = 0;
  std::string pairs;
  if (!parse_depot_command(text, &app, &pairs)) {
    longan::ui_toast(L"That doesn't look like a download_depot command", 3.5f);
    return;
  }
  char line[300];
  snprintf(line, sizeof line, "steam: old build requested: app %u, %s", app, pairs.c_str());
  longan::log_line(line);
  if (longan::steam_client_download_build(app, pairs, steam_done))
    longan::ui_toast(L"Downloading that build - it will be its own game in the Library", 4.0f);
  else
    longan::ui_toast(L"Couldn't start it: is the game in your Steam library, and not "
                     L"already downloading?", 4.5f);
}

// A Steam app id or store link ("store.steampowered.com/app/1234/...",
// "steam://install/1234", or just "1234").
uint32_t parse_app_id(const std::wstring& t) {
  size_t p = t.find(L"/app/");
  if (p != std::wstring::npos) p += 5;
  else if ((p = t.find(L"steam://install/")) != std::wstring::npos) p += 16;
  else if ((p = t.find(L"steam://run/")) != std::wstring::npos) p += 12;
  else p = t.find_first_of(L"0123456789");
  if (p == std::wstring::npos || p >= t.size()) return 0;
  unsigned long long v = 0;
  size_t n = 0;
  while (p < t.size() && iswdigit(t[p]) && n < 11) v = v * 10 + (t[p++] - L'0'), ++n;
  return (n == 0 || n > 10 || v > 0xFFFFFFFFull) ? 0 : (uint32_t)v;
}

// Free games, free weekends' games, demos and playtests: Steam adds the free
// licence to the account (as the store's "Download Demo" / "Add to Library"
// does; paid games are refused by Steam), then it downloads like any game.
void free_game_box() {
  if (!steam_signed_in_or_say()) return;
  std::wstring clip = clipboard_text(), text;
  if (!ask_text(L"Add a free game or demo",
                L"Paste the game's Steam store link, or type its app id.\n"
                L"Demos have their own app id: on the store page, use the \"Download Demo\" link.\n"
                L"Old demos that are off the store work too if you type their app id: "
                L"if your account ever had one, it downloads.",
                L"Add", parse_app_id(clip) ? clip : std::wstring(), &text))
    return;
  const uint32_t app = parse_app_id(text);
  if (!app) {
    longan::ui_toast(L"No Steam app id in that", 3.0f);
    return;
  }
  char line[96];
  snprintf(line, sizeof line, "steam: free game/demo requested: app %u", app);
  longan::log_line(line);
  if (longan::steam_client_add_free(app, steam_done))
    longan::ui_toast(L"Asking Steam to add it, then downloading - watch its row on the Steam tab", 4.0f);
  else
    longan::ui_toast(L"Couldn't add it (already downloading?)", 3.0f);
}

void steam_action() {
  const unsigned app = longan::ui_steam_selected_app();
  if (!app) return;
  const auto items = longan::steam_client_items();
  const auto it = std::find_if(items.begin(), items.end(),
                               [app](const auto& x) { return x.app_id == app; });
  if (it == items.end()) return;
  if (it->downloading || it->queued) {
    if (longan::steam_client_cancel_download(app))
      longan::ui_toast(L"Cancelling the download", 2.5f);
    return;
  }
  if (it->installed) {  // show it in the Library
    for (size_t i = 0; i < g_local.size(); ++i)
      if (_stricmp(g_local[i].dir.c_str(), it->install_dir.c_str()) == 0) {
        g_sel = row_of((int)(g_steam.size() + i));
        publish();
        set_screen(longan::UI_LIBRARY);
        return;
      }
    longan::ui_toast(u8w(it->title) + L" is downloaded - press Y in the Library to refresh", 3.0f);
    return;
  }
  if (longan::steam_client_download_app(app, steam_done))
    longan::ui_toast(L"Downloading " + u8w(it->title), 2.5f);
  else
    longan::ui_toast(L"Couldn't start the download", 2.5f);
}

void steam_betas(bool install) {
  const unsigned app = longan::ui_steam_selected_app();
  if (!app) return;
  if (install) {
    const std::wstring beta = longan::ui_steam_selected_beta();
    if (beta.empty()) {
      longan::ui_toast(L"Press View first to pick one of the game's betas", 2.5f);
      return;
    }
    if (longan::steam_client_download_app(app, steam_done, w8(beta)))
      longan::ui_toast(L"Downloading beta " + beta + L" as its own game", 3.0f);
    return;
  }
  const auto items = longan::steam_client_items();
  const auto it = std::find_if(items.begin(), items.end(),
                               [app](const auto& x) { return x.app_id == app; });
  if (it == items.end()) return;
  if (!it->betas_loaded) {
    if (!it->betas_loading && longan::steam_client_fetch_betas(app))
      longan::ui_toast(L"Checking Steam betas for " + u8w(it->title) + L"\u2026", 2.5f);
  } else if (it->betas.empty()) {
    longan::ui_toast(u8w(it->title) + L" has no public Steam betas", 2.5f);
  } else {
    longan::ui_steam_next_beta();
    longan::ui_sfx_move();
  }
}

// ---- GOG tab ----
void gog_action() {
  const unsigned long long id = longan::ui_gog_selected_id();
  if (!id) return;
  const auto items = longan::gog_client_items();
  const auto it = std::find_if(items.begin(), items.end(), [id](const auto& x) { return x.id == id; });
  if (it == items.end()) return;
  if (it->downloading || it->queued) {
    longan::gog_client_cancel(id);
    longan::ui_toast(L"Cancelling " + u8w(it->title), 2.0f);
  } else if (it->installed) {
    rescan();
    for (size_t i = 0; i < g_local.size(); ++i)
      if (_stricmp(g_local[i].dir.c_str(), it->install_dir.c_str()) == 0) g_sel = row_of((int)(g_steam.size() + i));
    publish();
    set_screen(longan::UI_LIBRARY);
  } else if (!it->windows) {
    longan::ui_toast(u8w(it->title) + L" has no Windows version on GOG", 2.5f);
  } else if (longan::gog_client_download(id, steam_done)) {
    longan::ui_toast(L"Installing " + u8w(it->title) + L" from GOG\u2026", 2.5f);
  } else {
    longan::ui_toast(L"Couldn't start the GOG install", 2.5f);
  }
}

// ---- Tools tab ----
std::wstring g_tool_result;
void sync_tools() {
  std::vector<longan::ui_tool_item> items = {
      {L"Rescan Game Library", L"Steam libraries and the app's Games folder", L"RUN"},
      {L"Refresh Game Cover Art", L"Fetch the banners again", L"RUN"},
      {L"Import a Game Zip", L"Unpack a zip into the Library (X in the Library)", L"OPEN"},
      {L"Download an Older Steam Build", L"Paste a download_depot command (R3 on the Steam tab)", L"OPEN"},
      {L"Add a Free Game or Demo", L"A Steam store link or app id (L3 on the Steam tab)", L"OPEN"},
      {L"Open the Web Portal Here", L"The phone/PC portal, in this PC's browser", L"OPEN"},
      {L"Open the Games Folder", L"Where imports and downloads go", L"OPEN"},
      {L"Open the Windows Desktop", L"File Explorer and the taskbar", L"OPEN"},
  };
  longan::ui_set_tools(items, longan::ui_tools_selected(), g_tool_result);
}
void pick_zip();
void depot_box();
void run_tool(int i) {
  switch (i) {
    case 0:
      rescan();
      g_tool_result = L"Rescanned: " + std::to_wstring(g_games.size()) + L" games";
      break;
    case 1:
      longan::cover_art_reset_queue();
      rescan();
      g_tool_result = L"Cover art refresh queued";
      break;
    case 2: pick_zip(); break;
    case 3: depot_box(); break;
    case 4: free_game_box(); break;
    case 5: {
      const std::string url = longan::webxfer_url();
      if (url.empty()) g_tool_result = L"The web portal isn't running";
      else ShellExecuteW(nullptr, L"open", u8w(url).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
      break;
    }
    case 6: {
      // Installed as the app package, Windows keeps the app's AppData files in
      // the package's own folder (...\\Packages\\<app>\\LocalCache\\Local);
      // File Explorer only finds them there.
      std::wstring dir = u8w(g_games_dir);
      UINT32 len = 0;
      if (GetCurrentPackageFamilyName(&len, nullptr) == ERROR_INSUFFICIENT_BUFFER) {
        std::wstring pfn(len, L'\0');
        wchar_t* la = nullptr;
        if (GetCurrentPackageFamilyName(&len, pfn.data()) == ERROR_SUCCESS &&
            SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &la))) {
          pfn.resize(wcslen(pfn.c_str()));
          const std::wstring local = la;
          const std::wstring mine = local + L"\\ChrisGameLibrary";
          if (_wcsnicmp(dir.c_str(), mine.c_str(), mine.size()) == 0) {
            const std::wstring real = local + L"\\Packages\\" + pfn + L"\\LocalCache\\Local\\ChrisGameLibrary" +
                                      dir.substr(mine.size());
            if (GetFileAttributesW(real.c_str()) != INVALID_FILE_ATTRIBUTES) dir = real;
          }
        }
        CoTaskMemFree(la);
      }
      ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"\"" + dir + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
      g_tool_result = L"Games folder: " + dir;
      break;
    }
    case 7: ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOW); break;
  }
  sync_tools();
}

// ---- Settings tab ----
longan::ui_setting g_set[6];
int g_set_sel = 0;
bool shell_is_us();
bool set_shell(bool on);
void sync_settings() {
  auto row = [](int i, const wchar_t* label, const std::wstring& v, bool is_bool) {
    wcsncpy(g_set[i].label, label, 63);
    wcsncpy(g_set[i].value, v.c_str(), 63);
    g_set[i].is_bool = is_bool;
    g_set[i].is_choice = !is_bool;
    g_set[i].is_int = false;
  };
  row(0, L"Start instead of the Windows desktop", shell_is_us() ? L"1" : L"0", true);
  row(1, L"Show the web portal QR code", longan::settings_get().show_qr ? L"1" : L"0", true);
  const auto st = longan::steam_client_account();
  row(2, L"Steam account", st.signed_in ? u8w(st.persona.empty() ? st.account_name : st.persona)
                                        : L"Not signed in", false);
  row(3, L"GOG account", longan::gog_client_account().signed_in ? L"Signed in" : L"Not signed in", false);
  row(4, L"App version", u8w(longan::settings_app_version().empty() ? "dev" : longan::settings_app_version()),
      false);
  row(5, L"Where new games go", drive_label(g_games_drive), false);
  longan::ui_set_settings(g_set, 6, g_set_sel);
}
void relaunch() {
  // packaged (the home app): start it again through its app id; else this exe
  UINT32 len = 0;
  std::wstring target;
  if (GetCurrentPackageFamilyName(&len, nullptr) == ERROR_INSUFFICIENT_BUFFER) {
    std::wstring pfn(len, L'\0');
    if (GetCurrentPackageFamilyName(&len, pfn.data()) == ERROR_SUCCESS) {
      pfn.resize(wcslen(pfn.c_str()));
      target = L"shell:AppsFolder\\" + pfn + L"!App";
    }
  }
  if (target.empty()) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    target = exe;
  }
  ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
  g_running = false;
}
void choose_games_drive() {
  // cycle: this PC -> each other drive (SD card first) -> this PC
  auto drives = other_drives();
  std::stable_sort(drives.begin(), drives.end(),
                   [](const drive_info& a, const drive_info& b) { return a.removable && !b.removable; });
  std::vector<std::string> opts{""};
  for (const auto& d : drives) opts.push_back(d.root);
  size_t cur = 0;
  for (size_t i = 0; i < opts.size(); ++i)
    if (_stricmp(opts[i].c_str(), g_games_drive.c_str()) == 0) cur = i;
  if (opts.size() == 1) {
    longan::ui_toast(L"No SD card or other drive found - is the card in?", 3.0f);
    return;
  }
  const std::string next = opts[(cur + 1) % opts.size()];
  const std::string dir = games_dir_for(g_state_dir, next);
  if (!next.empty()) {
    CreateDirectoryA((next + "ChrisGameLibrary").c_str(), nullptr);
    CreateDirectoryA(dir.c_str(), nullptr);
    if (GetFileAttributesA(dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
      longan::ui_toast(L"Can't write to " + drive_label(next), 3.0f);
      return;
    }
  }
  std::ofstream(g_state_dir + "\\games_drive.txt", std::ios::trunc) << next;
  char line[300];
  snprintf(line, sizeof line, "games folder: new games go to %s (restarting)", dir.c_str());
  longan::log_line(line);
  longan::ui_toast(L"New games will go to " + drive_label(next) + L" - restarting\u2026", 2.5f);
  g_games_drive = next;
  sync_settings();
  // downloads, the web portal and GOG pick their folder at start
  static bool pending = false;
  if (!pending) {
    pending = true;
    SetTimer(g_hwnd, 77, 1500, nullptr);
  }
}

void settings_activate() {
  switch (g_set_sel) {
    case 5: choose_games_drive(); return;
    case 0: {
      const bool on = !shell_is_us();
      longan::ui_toast(set_shell(on) ? (on ? L"The Library will start instead of the desktop next sign-in"
                                           : L"The Windows desktop is back at sign-in")
                                     : L"Couldn't change the sign-in shell", 3.5f);
      break;
    }
    case 1: {
      auto hs = longan::settings_get_global();
      hs.show_qr = !hs.show_qr;
      longan::settings_store(hs, g_state_dir);
      break;
    }
    case 2:
      if (longan::steam_client_account().signed_in) {
        longan::steam_client_sign_out();
        longan::ui_toast(L"Signed out of Steam", 2.5f);
      } else {
        set_screen(longan::UI_STEAM);
      }
      break;
    case 3:
      if (longan::gog_client_account().signed_in) {
        longan::gog_client_sign_out();
        longan::ui_toast(L"Signed out of GOG", 2.5f);
      } else {
        longan::ui_toast(L"Sign in to GOG from the web portal's GOG page", 3.0f);
      }
      break;
  }
  sync_settings();
}

void move(int how) {  // 0 left, 1 right, 2 up, 3 down
  if (g_screen == longan::UI_GOG) {
    if (how == 2) longan::ui_gog_nav_up();
    else if (how == 3) longan::ui_gog_nav_down();
    return;
  }
  if (g_screen == longan::UI_TOOLS) {
    if (how == 2) longan::ui_tools_nav_up();
    else if (how == 3) longan::ui_tools_nav_down();
    sync_tools();
    return;
  }
  if (g_screen == longan::UI_SETTINGS) {
    if (how == 2 || how == 3) g_set_sel = longan::ui_settings_step(how == 2 ? -1 : 1);
    else if (how == 1) g_set_sel = longan::ui_settings_next_section();
    sync_settings();
    return;
  }
  if (g_screen == longan::UI_SHELF && how >= 2) return;  // Home: one row
  if (g_screen == longan::UI_STEAM) {
    if (how == 2) longan::ui_steam_nav_up();
    else if (how == 3) longan::ui_steam_nav_down();
    else longan::ui_steam_cycle_filter(how == 0 ? -1 : 1);
    return;
  }
  if (g_games.empty()) return;
  if (how < 2) g_sel = longan::ui_library_move(g_sel, how == 0 ? -1 : 1);
  else g_sel = longan::ui_library_move_row(g_sel, how == 2 ? -1 : 1);
  publish();
}

void press_a() {
  switch (g_screen) {
    case longan::UI_STEAM: steam_action(); break;
    case longan::UI_GOG: gog_action(); break;
    case longan::UI_TOOLS: run_tool(longan::ui_tools_selected()); break;
    case longan::UI_SETTINGS: settings_activate(); break;
    default:
      if (GetTickCount() - g_game_started > 3000) launch(g_sel);
  }
}

LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l) {
  switch (m) {
    case WM_CLOSE:
      g_running = false;
      return 0;
    case WM_TIMER:
      if (w == 77) {
        KillTimer(h, 77);
        relaunch();
      }
      return 0;
    case WM_KEYDOWN:
      switch (w) {
        case VK_LEFT: move(0); break;
        case VK_RIGHT: move(1); break;
        case VK_UP: move(2); break;
        case VK_DOWN: move(3); break;
        case VK_RETURN: press_a(); break;
        case VK_F5: rescan(); break;
        case 'I': pick_zip(); break;
        case VK_TAB: next_tab(GetKeyState(VK_SHIFT) < 0 ? -1 : 1); break;
        case 'D':
          if (g_screen == longan::UI_STEAM) depot_box();
          break;
        case 'F':
          if (g_screen == longan::UI_STEAM) free_game_box();
          break;
        case 'V':
          if (g_screen == longan::UI_STEAM) steam_betas(false);
          break;
        case 'M':
          if (g_screen == longan::UI_STEAM) steam_betas(true);
          break;
        case 'R':
          if (g_screen == longan::UI_STEAM) longan::steam_client_refresh_remote(steam_done);
          break;
        case VK_BACK:
          if (g_screen != longan::UI_SHELF) set_screen(longan::UI_SHELF);
          break;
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
      if (c.type == longan::ui_click_type::tab) {
        set_screen((longan::ui_screen)c.index);
      } else if (c.type == longan::ui_click_type::select_game) {
        g_sel = c.index;
        publish();
      } else if (c.type == longan::ui_click_type::play) {
        launch(c.index);
      } else if (c.type == longan::ui_click_type::steam_action) {
        steam_action();
      } else if (c.type == longan::ui_click_type::gog_action) {
        gog_action();
      } else if (c.type == longan::ui_click_type::run_tool) {
        run_tool(c.index);
      } else if (c.type == longan::ui_click_type::select_setting) {
        if (g_set_sel == c.index) settings_activate();
        g_set_sel = c.index;
        sync_settings();
      } else if (c.type == longan::ui_click_type::select_settings_section) {
        g_set_sel = c.index;
        sync_settings();
      } else if (c.type == longan::ui_click_type::open_transfer) {
        set_screen(longan::UI_TOOLS);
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
  if (down & XINPUT_GAMEPAD_LEFT_SHOULDER) next_tab(-1);
  if (down & XINPUT_GAMEPAD_RIGHT_SHOULDER) next_tab(1);
  const bool combo2 = (b & XINPUT_GAMEPAD_BACK) && (b & XINPUT_GAMEPAD_START);
  if (g_screen == longan::UI_GOG || g_screen == longan::UI_TOOLS || g_screen == longan::UI_SETTINGS) {
    if (down & XINPUT_GAMEPAD_A) press_a();
    if (down & XINPUT_GAMEPAD_B) set_screen(longan::UI_SHELF);
    if (g_screen == longan::UI_GOG && (down & XINPUT_GAMEPAD_X)) {
      longan::gog_client_refresh(steam_done);
      longan::ui_toast(L"Refreshing GOG library\u2026", 2.0f);
    }
  } else if (g_screen == longan::UI_STEAM) {
    // A download / cancel / show in Library, X refresh, Y sign in again,
    // B Home, View betas, Menu install the beta, R3 an older build, L3 a free
    // game or demo
    const bool combo = (b & XINPUT_GAMEPAD_BACK) && (b & XINPUT_GAMEPAD_START);
    if (down & XINPUT_GAMEPAD_A) steam_action();
    if (down & XINPUT_GAMEPAD_X) {
      longan::steam_client_refresh_remote(steam_done);
      longan::ui_toast(L"Refreshing Steam library\u2026", 2.0f);
    }
    if (down & XINPUT_GAMEPAD_Y) {
      longan::steam_client_begin_qr(steam_done);
      longan::ui_toast(L"Getting a Steam sign-in QR code\u2026", 2.0f);
    }
    if (down & XINPUT_GAMEPAD_B) set_screen(longan::UI_SHELF);
    if ((down & XINPUT_GAMEPAD_BACK) && !combo) steam_betas(false);
    if ((down & XINPUT_GAMEPAD_START) && !combo) steam_betas(true);
    if (down & XINPUT_GAMEPAD_RIGHT_THUMB) depot_box();
    if (down & XINPUT_GAMEPAD_LEFT_THUMB) free_game_box();
  } else {
    if (down & XINPUT_GAMEPAD_A) press_a();
    if (down & XINPUT_GAMEPAD_Y) rescan();
    if (down & XINPUT_GAMEPAD_X) pick_zip();
    if ((down & XINPUT_GAMEPAD_B) && g_screen == longan::UI_LIBRARY) set_screen(longan::UI_SHELF);
  }
  (void)combo2;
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
  g_state_dir = dir;
  CreateDirectoryA((dir + "\\Games").c_str(), nullptr);
  {
    std::ifstream f(dir + "\\games_drive.txt");
    std::getline(f, g_games_drive);
    while (!g_games_drive.empty() && isspace((unsigned char)g_games_drive.back())) g_games_drive.pop_back();
  }
  g_games_dir = games_dir_for(dir, g_games_drive);
  if (!g_games_drive.empty()) {
    CreateDirectoryA((g_games_drive + "ChrisGameLibrary").c_str(), nullptr);
    CreateDirectoryA(g_games_dir.c_str(), nullptr);
    if (GetFileAttributesA(g_games_dir.c_str()) == INVALID_FILE_ATTRIBUTES) {
      longan::log_line(("games folder: " + g_games_drive + " is not connected; using this PC").c_str());
      g_games_dir = dir + "\\Games";
    }
  }
  longan::log_line(("games folder: " + g_games_dir).c_str());
  longan::audio_init();
  longan::steam_client_init(dir, g_games_dir);
  longan::gog_client_init(dir, g_games_dir);
  g_state_dir = dir;
  // app version from the package (when installed as the MSIX)
  {
    UINT32 len = 0;
    if (GetCurrentPackageId(&len, nullptr) == ERROR_INSUFFICIENT_BUFFER) {
      std::vector<BYTE> buf(len);
      if (GetCurrentPackageId(&len, buf.data()) == ERROR_SUCCESS) {
        const auto* id = (const PACKAGE_ID*)buf.data();
        const auto v = id->version;
        longan::settings_set_app_version(std::to_string(v.Major) + "." + std::to_string(v.Minor) + "." +
                                         std::to_string(v.Build) + "." + std::to_string(v.Revision));
      }
    }
  }
  // the web portal: upload games, the Steam depot box, GOG sign-in, from a
  // phone or another PC on the same Wi-Fi
  {
    const std::string staging = dir + "\\staging";
    CreateDirectoryA(staging.c_str(), nullptr);
    longan::webxfer_set_games_storage(g_games_dir, std::string(), staging);
    const std::string url = longan::webxfer_start(dir, 1920);
    longan::log_line(("web portal: " + (url.empty() ? std::string("could not start") : url)).c_str());
  }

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
  g_screen = longan::UI_SHELF;
  longan::ui_set_screen(longan::UI_SHELF);
  longan::ui_dismiss_first_run();
  rescan();

  while (g_running) {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
    poll_pad();
    sync_steam();
    if (g_steam_changed.exchange(false)) rescan();  // a download finished
    {
      std::string rg, want;
      if (longan::webxfer_poll_rescan(&rg)) rescan();
      if (longan::webxfer_poll_launch(&want)) {  // Play from the web portal
        int found = -1;
        for (int i = 0; i < (int)g_games.size(); ++i)
          if (_stricmp(w8(g_games[i].name).c_str(), want.c_str()) == 0) found = i;
        if (found < 0) {
          rescan();
          for (int i = 0; i < (int)g_games.size(); ++i)
            if (_stricmp(w8(g_games[i].name).c_str(), want.c_str()) == 0) found = i;
        }
        if (found >= 0) {
          g_sel = found;
          publish();
          launch(found);
          longan::webxfer_set_running_game(want);
          longan::webxfer_set_launch_result(want, "started");
        } else {
          longan::webxfer_set_launch_result(want, "not found");
        }
      }
      longan::webxfer_poll_stop();
    }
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
