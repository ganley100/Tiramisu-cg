// tiramisu/src/host/gog_client.cpp - see gog_client.h and gog_content.h.
#include "gog_client.h"

#include "game_versions.h"
#include "gog_content.h"
#include "host_log.h"
#include "vendor/miniz.h"
#include "../../third_party/innoextract-uwp/inno_api.h"

#include <windows.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Headers.h>

#include <algorithm>
#include <cstring>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <map>
#include <fstream>
#include <mutex>
#include <thread>

namespace longan {
namespace {

std::mutex g_mu;
std::string g_local_state, g_games_dir;
gog::token g_tok;
uint64_t g_tok_expiry_ms = 0;  // GetTickCount64 deadline
gog_account g_acct;
std::vector<gog_item> g_items;
struct job {
  uint64_t id;
  std::function<void()> done;
  uint64_t addon = 0;
  std::string build_id;
  bool offline = false;
};
std::deque<job> g_queue;
uint64_t g_active = 0;
std::atomic<bool> g_cancel{false};

constexpr const char* kDosboxStagingZip =
    "https://github.com/dosbox-staging/dosbox-staging/releases/download/v0.82.2/"
    "dosbox-staging-windows-x64-v0.82.2.zip";

std::wstring w(const std::string& s) {
  if (s.empty()) return L"";
  const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring o((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &o[0], n);
  return o;
}
std::string u8(const std::wstring& s) {
  if (s.empty()) return "";
  const int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0, nullptr, nullptr);
  std::string o((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), &o[0], n, nullptr, nullptr);
  return o;
}

// GET with an optional bearer token. Bytes out; false + err on failure.
bool http_get(const std::string& url, const std::string& bearer, std::vector<uint8_t>* out,
              std::string* err) {
  try {
    using namespace winrt::Windows::Web::Http;
    using namespace winrt::Windows::Storage::Streams;
    HttpClient http;
    HttpRequestMessage req(HttpMethod::Get(), winrt::Windows::Foundation::Uri(w(url)));
    if (!bearer.empty())
      req.Headers().Authorization(Headers::HttpCredentialsHeaderValue(L"Bearer", w(bearer)));
    auto resp = http.SendRequestAsync(req).get();
    if (!resp.IsSuccessStatusCode()) {
      if (err) *err = "HTTP " + std::to_string((int)resp.StatusCode());
      return false;
    }
    IBuffer buf = resp.Content().ReadAsBufferAsync().get();
    DataReader dr = DataReader::FromBuffer(buf);
    out->resize(buf.Length());
    if (!out->empty()) dr.ReadBytes(*out);
    return true;
  } catch (winrt::hresult_error const& e) {
    if (err) *err = u8(std::wstring(e.message().c_str()));
  } catch (...) {
    if (err) *err = "network error";
  }
  return false;
}
bool http_text(const std::string& url, const std::string& bearer, std::string* out,
               std::string* err) {
  std::vector<uint8_t> b;
  if (!http_get(url, bearer, &b, err)) return false;
  out->assign(b.begin(), b.end());
  return true;
}

// Stream a (multi-GB) download straight to a file. on_bytes(n) after each
// block; returning false cancels.
bool http_download(const std::string& url, const std::string& path,
                   const std::function<bool(uint64_t)>& on_bytes, std::string* err,
                   uint64_t range_offset = 0, uint64_t range_size = 0) {
  HANDLE h = INVALID_HANDLE_VALUE;
  bool ok = false;
  try {
    using namespace winrt::Windows::Web::Http;
    using namespace winrt::Windows::Storage::Streams;
    HttpClient http;
    HttpRequestMessage req(HttpMethod::Get(), winrt::Windows::Foundation::Uri(w(url)));
    if (range_size)  // a byte range of a bigger file (GOG's v1 main.bin)
      req.Headers().TryAppendWithoutValidation(
          L"Range", w("bytes=" + std::to_string(range_offset) + "-" +
                      std::to_string(range_offset + range_size - 1)));
    auto resp = http.SendRequestAsync(req, HttpCompletionOption::ResponseHeadersRead).get();
    if (!resp.IsSuccessStatusCode()) {
      if (err) *err = "HTTP " + std::to_string((int)resp.StatusCode());
      return false;
    }
    if (range_size && resp.StatusCode() != HttpStatusCode::PartialContent) {
      if (err) *err = "the server ignored the byte range";
      return false;
    }
    IInputStream in = resp.Content().ReadAsInputStreamAsync().get();
    h = CreateFile2(w(path).c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      if (err) *err = "cannot write " + path;
      return false;
    }
    Buffer buf(1u << 20);
    ok = true;
    uint64_t total = 0;
    for (;;) {
      IBuffer got = in.ReadAsync(buf, buf.Capacity(), InputStreamOptions::Partial).get();
      const uint32_t n = got.Length();
      if (!n) break;
      total += n;
      if (range_size && total > range_size) {
        if (err) *err = "more data than the byte range";
        ok = false;
        break;
      }
      DWORD wrote = 0;
      if (!WriteFile(h, got.data(), n, &wrote, nullptr) || wrote != n) {
        if (err) *err = "disk full?";
        ok = false;
        break;
      }
      if (!on_bytes(n)) {
        if (err) *err = "cancelled";
        ok = false;
        break;
      }
    }
  } catch (winrt::hresult_error const& e) {
    if (err) *err = u8(std::wstring(e.message().c_str()));
    ok = false;
  } catch (...) {
    if (err) *err = "network error";
    ok = false;
  }
  if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
  if (!ok) DeleteFileW(w(path).c_str());
  return ok;
}

// Beta passwords the user typed, per game (memory only)
std::map<uint64_t, std::string> g_beta_pw;
std::string beta_password(uint64_t id) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_beta_pw.find(id);
  return it == g_beta_pw.end() ? std::string() : it->second;
}

// zlib stream (content-system manifests and chunks) -> bytes
bool inflate_zlib(const std::vector<uint8_t>& in, std::string* out) {
  size_t n = 0;
  void* p = tinfl_decompress_mem_to_heap(in.data(), in.size(), &n, TINFL_FLAG_PARSE_ZLIB_HEADER);
  if (!p) return false;
  out->assign((const char*)p, n);
  mz_free(p);
  return true;
}

void ensure_dirs(const std::string& path) {
  for (size_t i = 3; i < path.size(); ++i)
    if (path[i] == '\\') CreateDirectoryW(w(path.substr(0, i)).c_str(), nullptr);
  CreateDirectoryW(w(path).c_str(), nullptr);
}

std::string sanitize_dir(const std::string& s) {
  std::string o;
  for (unsigned char c : s) {
    if (c < 32 || strchr("<>:\"/\\|?*", c)) continue;
    o.push_back((char)c);
  }
  while (!o.empty() && (o.back() == ' ' || o.back() == '.')) o.pop_back();
  while (!o.empty() && o.front() == ' ') o.erase(0, 1);
  return o.empty() ? "GOG Game" : o;
}

std::string auth_path() { return g_local_state + "\\gog_auth.txt"; }

void save_refresh_locked() {
  std::ofstream f(auth_path(), std::ios::trunc);
  if (f) f << g_tok.refresh << "\n" << g_tok.user_id << "\n";
}

void set_status_locked(const std::string& s) { g_acct.status_line = s; }

gog_item* find_locked(uint64_t id) {
  for (auto& it : g_items)
    if (it.id == id) return &it;
  return nullptr;
}

// A valid access token (refreshing when it is about to expire).
bool access_token(std::string* out) {
  std::string refresh;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_tok.access.empty() && GetTickCount64() + 60000 < g_tok_expiry_ms) {
      *out = g_tok.access;
      return true;
    }
    refresh = g_tok.refresh;
  }
  if (refresh.empty()) return false;
  std::string body, err;
  gog::token t;
  if (!http_text(gog::token_url_for_refresh(refresh), "", &body, &err) ||
      !gog::parse_token(body, &t)) {
    log_line(("gog: token refresh failed: " + err).c_str());
    return false;
  }
  std::lock_guard<std::mutex> lk(g_mu);
  g_tok = t;
  g_tok_expiry_ms = GetTickCount64() + t.expires_in * 1000ull;
  save_refresh_locked();
  *out = t.access;
  return true;
}

// Installed GOG games: games_dir\*\.tiramisu\gog_product.txt
void rescan_locked() {
  for (auto& it : g_items) {
    if (!it.downloading && !it.queued) {
      it.installed = false;
      it.install_dir.clear();
    }
  }
  WIN32_FIND_DATAW fd;
  HANDLE h = FindFirstFileW(w(g_games_dir + "\\*").c_str(), &fd);
  if (h == INVALID_HANDLE_VALUE) return;
  do {
    if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == L'.') continue;
    const std::string dir = g_games_dir + "\\" + u8(fd.cFileName);
    std::ifstream f(dir + "\\.tiramisu\\gog_product.txt");
    uint64_t id = 0;
    if (!(f >> id) || !id) continue;
    if (std::ifstream(dir + "\\.tiramisu\\gog_install_pending")) continue;
    if (std::ifstream(dir + "\\.tiramisu\\gog_variant.txt")) continue;
    if (gog_item* it = find_locked(id)) {
      it->installed = true;
      it->install_dir = dir;
      if (!it->downloading) it->status = "Ready to Play";
    }
  } while (FindNextFileW(h, &fd));
  FindClose(h);
}

void load_library(std::function<void()> on_done) {
  std::thread([on_done]() {
    try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}
    std::string tok;
    if (!access_token(&tok)) {
      std::lock_guard<std::mutex> lk(g_mu);
      g_acct.busy = false;
      set_status_locked("GOG sign-in expired: sign in again");
      g_acct.signed_in = false;
      return;
    }
    std::vector<gog::product> all;
    int pages = 1;
    std::string err;
    for (int page = 1; page <= pages && page <= 100; ++page) {
      std::string body;
      if (!http_text(gog::library_url(page), tok, &body, &err) ||
          !gog::parse_library_page(body, &all, &pages)) {
        log_line(("gog: library page " + std::to_string(page) + " failed: " + err).c_str());
        break;
      }
    }
    {
      std::lock_guard<std::mutex> lk(g_mu);
      std::vector<gog_item> items;
      for (const auto& p : all) {
        gog_item it;
        if (const gog_item* old = find_locked(p.id)) it = *old;
        it.id = p.id;
        it.title = p.title;
        it.image = p.image;
        it.windows = p.windows;
        if (it.status.empty()) it.status = p.windows ? "In GOG account" : "No Windows version";
        items.push_back(it);
      }
      g_items = std::move(items);
      rescan_locked();
      g_acct.busy = false;
      set_status_locked(std::to_string(g_items.size()) + " GOG games");
    }
    log_line(("gog: library " + std::to_string(all.size()) + " games").c_str());
    if (on_done) on_done();
  }).detach();
}

// ---- install ----
void set_item(uint64_t id, bool downloading, float pct, const std::string& st) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (gog_item* it = find_locked(id)) {
    it->downloading = downloading;
    it->queued = false;
    it->pct = pct;
    it->status = st;
  }
  set_status_locked(st);
}

bool write_file(const std::string& path, const std::string& data) {
  HANDLE h = CreateFile2(w(path).c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
  if (h == INVALID_HANDLE_VALUE) return false;
  DWORD n = 0;
  const bool ok = WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) && n == data.size();
  CloseHandle(h);
  return ok;
}

// 64-bit DOSBox Staging next to a DOS game (GOG's DOSBox is 32-bit), with a
// controller layout; returns the relative exe path or "".
std::string add_dosbox_staging(const std::string& dir, std::string* err) {
  std::vector<uint8_t> zip;
  if (!http_get(kDosboxStagingZip, "", &zip, err)) return "";
  mz_zip_archive z{};
  if (!mz_zip_reader_init_mem(&z, zip.data(), zip.size(), 0)) {
    *err = "DOSBox Staging download is not a zip";
    return "";
  }
  const std::string root = dir + "\\DOSBOX64";
  bool exe = false;
  const mz_uint n = mz_zip_reader_get_num_files(&z);
  for (mz_uint i = 0; i < n; ++i) {
    mz_zip_archive_file_stat st;
    if (!mz_zip_reader_file_stat(&z, i, &st)) continue;
    std::string name = st.m_filename;
    const size_t slash = name.find('/');  // drop "dosbox-staging-v0.82.2/"
    if (slash == std::string::npos) continue;
    std::string rel;
    if (!gog::safe_rel_path(name.substr(slash + 1), &rel) || rel.empty()) continue;
    if (rel.find("dosbox_with_debugger") != std::string::npos) continue;
    const std::string out = root + "\\" + rel;
    if (mz_zip_reader_is_file_a_directory(&z, i)) { ensure_dirs(out); continue; }
    ensure_dirs(out.substr(0, out.find_last_of('\\')));
    size_t sz = 0;
    void* p = mz_zip_reader_extract_to_heap(&z, i, &sz, 0);
    if (!p) continue;
    write_file(out, std::string((const char*)p, sz));
    mz_free(p);
    if (rel == "dosbox.exe") exe = true;
  }
  mz_zip_reader_end(&z);
  if (!exe) {
    *err = "DOSBox Staging zip had no dosbox.exe";
    return "";
  }
  ensure_dirs(root + "\\resources\\mapperfiles");
  write_file(root + "\\resources\\mapperfiles\\xbox_dos.map",
             "key_up \"stick_0 axis 1 0\" \"stick_0 hat 0 1\"\n"
             "key_down \"stick_0 axis 1 1\" \"stick_0 hat 0 4\"\n"
             "key_left \"stick_0 axis 0 0\" \"stick_0 hat 0 8\"\n"
             "key_right \"stick_0 axis 0 1\" \"stick_0 hat 0 2\"\n"
             "key_lctrl \"stick_0 axis 5 1\" \"stick_0 button 5\"\n"
             "key_lshift \"stick_0 axis 4 1\"\n"
             "key_lalt \"stick_0 button 4\"\n"
             "key_space \"stick_0 button 0\"\n"
             "key_esc \"stick_0 button 1\" \"stick_0 button 6\"\n"
             "key_enter \"stick_0 button 7\" \"stick_0 button 2\"\n"
             "key_tab \"stick_0 button 3\"\n"
             "key_y \"stick_0 button 9\"\n"
             "key_n \"stick_0 button 8\"\n");
  write_file(dir + "\\cgl_dosbox64.conf",
             "# Chris Game Library: 64-bit DOSBox Staging on Xbox (overrides GOG's conf)\n"
             "[sdl]\nfullscreen = true\noutput = texture\ntexture_renderer = direct3d11\n"
             "mapperfile = xbox_dos.map\npause_when_inactive = false\n"
             "[joystick]\njoysticktype = hidden\ntimed = false\n"
             "[cpu]\ncpu_cycles = max\n");
  return "DOSBOX64\\dosbox.exe";
}

void install_worker(uint64_t id, std::function<void()> on_done, uint64_t addon,
                    std::string build_id, bool offline);

void start_next() {
  job j{0, nullptr};
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (g_active || g_queue.empty()) return;
    j = std::move(g_queue.front());
    g_queue.pop_front();
    g_active = j.id;
    g_cancel = false;
  }
  std::thread(install_worker, j.id, std::move(j.done), j.addon, j.build_id, j.offline).detach();
}

// Every build GOG offers: the newer format (release + betas), then the older one.
bool all_builds(uint64_t id, const std::string& tok, std::vector<gog::build_entry>* out,
                std::string* err) {
  const std::string pw = beta_password(id);
  std::string body;
  if (!http_text(gog::builds_url(id, 2, pw), tok, &body, err)) return false;
  *out = gog::parse_builds(body);
  std::string body1, e1;
  if (http_text(gog::builds_url(id, 1, pw), tok, &body1, &e1))
    for (auto& b : gog::parse_builds(body1))
      if (b.generation == 1) out->push_back(b);
  return true;
}

// Product ids the signed-in account owns (games and DLC).
bool owned_products(const std::string& tok, std::vector<uint64_t>* out, std::string* err) {
  std::string body;
  return http_text(gog::owned_url(), tok, &body, err) && gog::parse_owned(body, out);
}

// ---- launch files from goggame-<id>.info, then the install is done ----
void finish_install(uint64_t id, const std::string& dir, uint64_t launch_product, bool dos_dep,
                    const std::string& variant, const std::string& title,
                    const std::function<void()>& on_done,
                    const std::function<void(const std::string&)>& fail) {
  set_item(id, true, 0.97f, "GOG: setting up the launcher…");
  std::string info;
  {
    std::ifstream f(dir + "\\goggame-" + std::to_string(launch_product) + ".info",
                    std::ios::binary);
    info.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  }
  gog::play_task task;
  if (gog::parse_goggame_info(info, &task)) {
    std::string exe = task.path, args = task.arguments;
    const bool dos = dos_dep;
    std::string lower = exe;
    for (char& c : lower) c = (char)tolower((unsigned char)c);
    if (dos || lower.find("dosbox.exe") != std::string::npos) {
      set_item(id, true, 0.98f, "GOG: adding 64-bit DOSBox…");
      std::string e;
      const std::string dbx = add_dosbox_staging(dir, &e);
      if (dbx.empty()) return fail("DOS game: could not add DOSBox: " + e);
      exe = dbx;
      // GOG's confs stay (same ..\ paths from DOSBOX64\); ours overrides the
      // video / controller settings; -noconsole is a 0.74-only switch.
      const size_t nc = args.find("-noconsole");
      if (nc != std::string::npos) args.erase(nc, 10);
      args += " -conf \"..\\cgl_dosbox64.conf\"";
      write_file(dir + "\\tiramisu_input.txt", "controller\n");
    }
    write_file(dir + "\\tiramisu_exe.txt", exe + "\n");
    write_file(dir + "\\tiramisu_args.txt", "# from GOG's play task\n" + args + "\n");
  } else {
    log_line(("gog[" + std::to_string(id) + "]: no play task; the Library picks the exe").c_str());
  }
  DeleteFileW(w(dir + "\\.tiramisu\\gog_install_pending").c_str());
  if (variant.empty()) {
    std::lock_guard<std::mutex> lk(g_mu);
    if (gog_item* it = find_locked(id)) {
      it->installed = true;
      it->install_dir = dir;
    }
  }
  set_item(id, false, 1.0f, variant.empty() ? "Ready to Play" : title + " installed - it is its own game");
  log_line(("gog[" + std::to_string(id) + "]: installed " + title + " -> " + dir).c_str());
  if (on_done) {
    try { on_done(); } catch (...) {}
  }
}

// Folder for an install: the title; another game of that name -> "Title (2)".
std::string install_folder(const std::string& games_dir, const std::string& title,
                           uint64_t tile_product, const std::string& variant) {
  const std::string want = sanitize_dir(title);
  return games_dir + "\\" + unique_install_name(want, [&](const std::string& n) {
    const std::string d = games_dir + "\\" + n;
    if (GetFileAttributesW(w(d).c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    uint64_t other = 0;
    std::ifstream f(d + "\\.tiramisu\\gog_product.txt");
    std::string other_variant;
    {
      std::ifstream vf(d + "\\.tiramisu\\gog_variant.txt");
      std::getline(vf, other_variant);
      if (!other_variant.empty()) other_variant += "\n";
    }
    return !((f >> other) && other == tile_product && other_variant == variant);
  });
}

// unpack progress -> the item's bar (0.86 .. 0.96)
struct unpack_ctx {
  uint64_t id;
};
void on_unpack(void* ctx, unsigned long long done, unsigned long long total) {
  static uint64_t last_ms = 0;
  const uint64_t now = GetTickCount64();
  if (now - last_ms < 250 && done < total) return;
  last_ms = now;
  const float f = total ? (float)((double)done / (double)total) : 0.0f;
  char b[96];
  snprintf(b, sizeof(b), "%d%% · unpacking the installer", (int)((0.86f + 0.10f * f) * 100.0f));
  set_item(static_cast<unpack_ctx*>(ctx)->id, true, 0.86f + 0.10f * f, b);
}

// DRM-free install from GOG's offline installer: download setup_*.exe and its
// .bin parts, unpack them with innoextract (nothing is run), move the game
// files (the installer's {app}) into the game folder.
// true when a folder (or one under it, 4 deep) holds a runnable .exe
bool folder_has_exe(const std::filesystem::path& p, int depth = 0) {
  std::error_code ec;
  if (depth > 4) return false;
  for (const auto& e : std::filesystem::directory_iterator(p, ec)) {
    const std::wstring n = e.path().filename().wstring();
    if (!n.empty() && n[0] == L'.') continue;
    if (e.is_directory(ec)) {
      if (folder_has_exe(e.path(), depth + 1)) return true;
    } else if (n.size() > 4 && _wcsicmp(n.c_str() + n.size() - 4, L".exe") == 0 &&
               _wcsnicmp(n.c_str(), L"unins", 5) != 0) {
      return true;
    }
  }
  return false;
}

// Returns false when the offline installer could not give a playable game
// and the caller should install GOG's build files instead (*why says why);
// true when it finished (installed, or failed for a reason a fallback would
// not fix: sign-in, ownership, cancel).
bool install_offline(uint64_t id, std::string title, const std::string& games_dir,
                     const std::function<void()>& on_done,
                     const std::function<void(const std::string&)>& fail_hard,
                     std::string* why) {
  auto fail = [&](const std::string& m) { fail_hard(m); return true; };
  set_item(id, true, 0.01f, "GOG: finding the offline installer…");
  std::string tok, body, err;
  if (!access_token(&tok)) return fail("GOG sign-in expired: sign in again");
  if (!http_text(gog::downloads_url(id), tok, &body, &err)) return fail("GOG downloads: " + err);
  gog::offline_installer oi;
  if (!gog::pick_offline_installer(body, &oi)) {
    *why = "GOG offers no Windows offline installer for it";
    return false;
  }
  if (title.empty()) title = "GOG Game";

  const std::string dir = install_folder(games_dir, title, id, "");
  const std::string stage = dir + "\\.tiramisu\\installer";
  const std::string unpack = dir + "\\.tiramisu\\unpack";
  ensure_dirs(stage);
  write_file(dir + "\\.tiramisu\\gog_product.txt", std::to_string(id) + "\n");
  write_file(dir + "\\.tiramisu\\gog_install_pending", "1\n");
  write_file(dir + "\\.tiramisu\\gog_source.txt",
             "offline installer " + oi.id + " " + oi.version + "\n");
  auto soft = [&](const std::string& m) {
    std::error_code e2;
    std::filesystem::remove_all(std::filesystem::path(w(dir)), e2);  // nothing playable in it
    *why = m;
    log_line(("gog[" + std::to_string(id) + "]: offline installer: " + m +
              " - falling back to GOG's build files").c_str());
    return false;
  };

  uint64_t total = 0, done = 0;
  for (const auto& f : oi.files) total += f.size;
  uint64_t last_ms = 0;
  auto on_bytes = [&](uint64_t n) {
    done += n;
    const uint64_t now = GetTickCount64();
    if (now - last_ms >= 500) {
      last_ms = now;
      const float pct = total ? 0.02f + 0.84f * (float)std::min(1.0, (double)done / (double)total) : 0.4f;
      char b[160];
      snprintf(b, sizeof(b), "%d%% · offline installer %.1f / %.1f GB", (int)(pct * 100.0f),
               (double)done / 1073741824.0, (double)total / 1073741824.0);
      set_item(id, true, pct, b);
    }
    return !g_cancel.load();
  };
  // setup.exe, setup-1.bin, setup-2.bin... (innoextract finds the parts by name)
  for (size_t k = 0; k < oi.files.size(); ++k) {
    if (g_cancel) return fail("");
    std::string link_body;
    if (!http_text(oi.files[k].downlink, tok, &link_body, &err))
      return fail("GOG refused the installer download (do you own this game?) " + err);
    const std::string url = gog::parse_downlink(link_body);
    if (url.empty()) return fail("GOG gave no download link for the installer");
    const std::string name = k == 0 ? "setup.exe" : "setup-" + std::to_string(k) + ".bin";
    bool got = false;
    for (int attempt = 0; attempt < 3 && !got && !g_cancel; ++attempt) {
      const uint64_t before = done;
      got = http_download(url, stage + "\\" + name, on_bytes, &err);
      if (!got) done = before;
    }
    if (!got) return fail("Offline installer download failed (" + name + "): " + err);
  }

  // 2014-2016 installers keep the game in RAR .bin parts (innoextract would
  // need an external unrar, which a UWP app cannot start)
  if (oi.files.size() > 1) {
    char magic[4] = {};
    std::ifstream bf(w(stage + "\\setup-1.bin"), std::ios::binary);
    bf.read(magic, 4);
    if (!memcmp(magic, "Rar!", 4)) return soft("this older installer keeps the game in RAR parts");
  }
  set_item(id, true, 0.86f, "86% · unpacking the installer");
  std::error_code ec;
  std::filesystem::remove_all(std::filesystem::path(w(unpack)), ec);
  ensure_dirs(unpack);
  unpack_ctx uc{id};
  char ierr[512] = {}, ilog[4096] = {};
  const int rc = inno_extract((stage + "\\setup.exe").c_str(), unpack.c_str(), on_unpack, &uc,
                              ierr, sizeof(ierr), ilog, sizeof(ilog));
  if (ilog[0]) log_line(("gog[" + std::to_string(id) + "]: innoextract: " + ilog).c_str());
  if (rc == 1) return soft(std::string("could not unpack it (") + ierr + ")");
  if (rc == 2) log_line(("gog[" + std::to_string(id) + "]: unpacked with errors: " + ierr).c_str());

  // the installer's {app} is the game folder
  namespace fs = std::filesystem;
  const fs::path app = fs::path(w(unpack)) / L"app";
  if (!fs::is_directory(app, ec)) return soft("it held no game files ({app})");
  if (!folder_has_exe(app)) return soft("it held no game .exe");
  set_item(id, true, 0.97f, "GOG: moving the game files…");
  for (const auto& e : fs::directory_iterator(app, ec)) {
    const fs::path to = fs::path(w(dir)) / e.path().filename();
    fs::remove_all(to, ec);
    fs::rename(e.path(), to, ec);
    if (ec) return fail("Could not move " + u8(e.path().filename().wstring()) + ": " + ec.message());
  }
  fs::remove_all(fs::path(w(unpack)), ec);
  fs::remove_all(fs::path(w(stage)), ec);  // the installer itself is not kept
  log_line(("gog[" + std::to_string(id) + "]: offline installer " + oi.version + " unpacked").c_str());
  finish_install(id, dir, id, false, "", title, on_done, fail_hard);
  return true;
}

// An older-format (generation 1) GOG build: files are byte ranges of one
// uncompressed main.bin per product, fetched with HTTP Range requests.
// An older version's publish date (YYYY-MM-DD -> .tiramisu\build_date.txt,
// YYYYMMDD): its cover art comes from back then (cover_art.cpp).
static void write_build_date(const std::string& dir, const std::string& date) {
  std::string d;
  for (char c : date) if (c >= '0' && c <= '9') d += c;
  if (d.size() == 8) write_file(dir + "\\.tiramisu\\build_date.txt", d + "\n");
}

void install_v1(uint64_t id, const gog::build_entry& b, uint64_t addon, bool own_game,
                std::string title, const std::string& games_dir, const std::string& tok,
                const std::function<void()>& on_done,
                const std::function<void(const std::string&)>& fail) {
  std::string err, text;
  set_item(id, true, 0.01f, "GOG: reading the older-format build…");
  std::vector<uint8_t> raw;
  if (!http_get(b.link, "", &raw, &err)) return fail("GOG build unreadable " + err);
  if (raw.size() > 2 && raw[0] == 0x78) {  // some are zlib-packed
    if (!inflate_zlib(raw, &text)) return fail("GOG build unreadable (zlib)");
  } else {
    text.assign(raw.begin(), raw.end());
  }
  gog::v1_repository repo;
  if (!gog::parse_v1_repository(text, &repo)) return fail("GOG build (older format) unreadable");
  if (title.empty()) title = repo.title;
  uint64_t launch_product = repo.root_product;
  if (addon) {
    std::string addon_name;
    for (const auto& p : repo.products)
      if (p.first == addon) addon_name = p.second;
    if (addon_name.empty()) return fail("That add-on is not part of this GOG build");
    std::vector<uint64_t> owned;
    if (!owned_products(tok, &owned, &err)) return fail("Could not check which GOG add-ons you own " + err);
    if (std::find(owned.begin(), owned.end(), addon) == owned.end())
      return fail(addon_name + " is not in your GOG account");
    title = addon_name;
    launch_product = addon;
  }
  if (own_game)
    title += (b.branch.empty() ? " (GOG version " : " (GOG beta " + b.branch + " ") +
             (b.version.empty() ? b.build_id : b.version) + ")";
  const auto depots = gog::select_v1_depots(repo, addon);
  if (depots.empty()) return fail("No English or language-neutral files in this build");

  set_item(id, true, 0.02f, "GOG: listing files…");
  std::vector<gog::v1_file> files;
  uint64_t total = 0;
  for (const auto& d : depots) {
    std::string body;
    if (!http_text(gog::v1_depot_url(b.link, d.manifest), "", &body, &err) ||
        !gog::parse_v1_depot(body, &files))
      return fail("GOG depot list unreadable " + err);
  }
  for (const auto& f : files) total += f.size;
  std::map<uint64_t, std::string> main_bin;  // product -> main.bin URL
  for (const auto& f : files) {
    if (f.directory || main_bin.count(f.product)) continue;
    std::string body;
    if (!http_text(gog::v1_secure_link_url(f.product, repo.timestamp), tok, &body, &err))
      return fail("GOG download link refused (do you own this game?) " + err);
    const std::string u = gog::v1_main_bin_url(body);
    if (u.empty()) return fail("GOG gave no download link for this build");
    main_bin[f.product] = u;
  }
  if (g_cancel) return fail("");

  const uint64_t tile_product = addon ? addon : id;
  const std::string variant = addon || own_game
      ? std::to_string(id) + " " + std::to_string(addon) + " " + b.build_id + "\n" : std::string();
  const std::string dir = install_folder(games_dir, title, tile_product, variant);
  ensure_dirs(dir + "\\.tiramisu");
  write_file(dir + "\\.tiramisu\\gog_product.txt", std::to_string(tile_product) + "\n");
  if (!variant.empty()) write_file(dir + "\\.tiramisu\\gog_variant.txt", variant);
  write_file(dir + "\\.tiramisu\\gog_install_pending", "1\n");
  write_file(dir + "\\.tiramisu\\gog_source.txt", "GOG build " + b.build_id + " (older format)\n");
  if (own_game) write_build_date(dir, b.date);

  uint64_t done = 0, last_ms = 0;
  std::string current;
  auto on_bytes = [&](uint64_t n) {
    done += n;
    const uint64_t now = GetTickCount64();
    if (now - last_ms >= 500) {
      last_ms = now;
      const float pct = total ? 0.03f + 0.93f * (float)std::min(1.0, (double)done / (double)total) : 0.5f;
      char pb[200];
      snprintf(pb, sizeof(pb), "%d%% · %s", (int)(pct * 100.0f), current.c_str());
      set_item(id, true, pct, pb);
    }
    return !g_cancel.load();
  };
  for (const auto& f : files) {
    if (g_cancel) return fail("");
    const std::string path = dir + "\\" + f.path;
    if (f.directory) { ensure_dirs(path); continue; }
    ensure_dirs(path.substr(0, path.find_last_of('\\')));
    if (!f.size) {
      if (!write_file(path, "")) return fail("cannot write " + f.path);
      continue;
    }
    current = f.path;
    bool got = false;
    for (int attempt = 0; attempt < 3 && !got && !g_cancel; ++attempt) {
      const uint64_t before = done;
      got = http_download(main_bin[f.product], path, on_bytes, &err, f.offset, f.size);
      if (!got) done = before;
    }
    if (!got) return fail("GOG download failed (" + f.path + "): " + err);
  }
  finish_install(id, dir, launch_product, false, variant, title, on_done, fail);
}

void install_worker(uint64_t id, std::function<void()> on_done, uint64_t addon,
                    std::string build_id, bool offline) {
  try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}
  struct scope {
    ~scope() {
      {
        std::lock_guard<std::mutex> lk(g_mu);
        g_active = 0;
      }
      start_next();
    }
  } sc;
  std::string title, games_dir, err;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (gog_item* it = find_locked(id)) title = it->title;
    games_dir = g_games_dir;
  }
  auto fail = [&](const std::string& msg) {
    const std::string st = g_cancel ? std::string("Download cancelled") : msg;
    log_line(("gog[" + std::to_string(id) + "]: " + st).c_str());
    set_item(id, false, 0.0f, st);
  };
  std::string offline_why;
  if (offline && install_offline(id, title, games_dir, on_done, fail, &offline_why)) return;
  if (g_cancel) return fail("");
  set_item(id, true, 0.01f, offline_why.empty() ? std::string("GOG: reading the game's build…")
           : "DRM-free installer: " + offline_why + " - installing GOG's build files instead (also DRM-free)");

  std::string tok;
  if (!access_token(&tok)) return fail("GOG sign-in expired: sign in again");

  std::vector<gog::build_entry> builds;
  if (!all_builds(id, tok, &builds, &err)) return fail("GOG builds: " + err);
  gog::build_ref build;
  // that build; or the normal install: the newest release build, the newer
  // format first (GOG lists newest first in each format)
  const gog::build_entry* chosen = nullptr;
  for (int gen : {2, 1}) {
    for (const auto& b : builds) {
      if (!build_id.empty() ? b.build_id == build_id
                            : (b.branch.empty() && b.generation == gen)) {
        chosen = &b;
        break;
      }
    }
    if (chosen) break;
  }
  if (!chosen) return fail(!build_id.empty() ? "That GOG version is no longer offered"
                                             : "No Windows build of this game on GOG");
  if (chosen->generation == 1)
    return install_v1(id, *chosen, addon, !build_id.empty(), title, games_dir, tok, on_done, fail);
  build.link = chosen->link;
  build.build_id = chosen->build_id;
  build.version = chosen->version;
  build.generation = 2;
  std::vector<uint8_t> raw;
  std::string text;
  gog::build_manifest bm;
  if (!http_get(build.link, "", &raw, &err) || !inflate_zlib(raw, &text) ||
      !gog::parse_build_manifest(text, &bm))
    return fail("GOG build manifest unreadable " + err);
  if (title.empty()) title = bm.title;
  // an add-on: in this build, and owned by the account
  uint64_t launch_product = bm.base_product;
  if (addon) {
    std::string addon_name;
    for (const auto& p : bm.products)
      if (p.first == addon) addon_name = p.second;
    if (addon_name.empty()) return fail("That add-on is not part of this game's GOG build");
    std::vector<uint64_t> owned;
    if (!owned_products(tok, &owned, &err))
      return fail("Could not check which GOG add-ons you own " + err);
    if (std::find(owned.begin(), owned.end(), addon) == owned.end())
      return fail(addon_name + " is not in your GOG account");
    title = addon_name;
    launch_product = addon;
  }
  if (!build_id.empty())
    title += (chosen->branch.empty() ? " (GOG version " : " (GOG beta " + chosen->branch + " ") +
             (build.version.empty() ? build_id : build.version) + ")";
  const auto depots = gog::select_depots(bm, addon);
  if (depots.empty()) return fail("No English or language-neutral files in this build");

  set_item(id, true, 0.02f, "GOG: listing files…");
  std::vector<gog::depot_manifest> files;
  uint64_t total = 0;
  for (const auto& d : depots) {
    gog::depot_manifest dm;
    raw.clear();
    if (!http_get(gog::meta_url(d.manifest), "", &raw, &err) || !inflate_zlib(raw, &text) ||
        !gog::parse_depot_manifest(text, &dm))
      return fail("GOG depot list unreadable " + err);
    total += dm.total_size;
    files.push_back(std::move(dm));
  }
  if (g_cancel) return fail("");

  std::string link_body;
  gog::cdn_link link;
  if (!http_text(gog::secure_link_url(bm.base_product), tok, &link_body, &err) ||
      !gog::parse_secure_link(link_body, &link))
    return fail("GOG download link refused (do you own this game?) " + err);

  // Folder: the GOG title; another version or game of that name -> "Title (2)"
  const std::string want = sanitize_dir(title);
  const uint64_t tile_product = addon ? addon : id;
  const std::string variant = addon || !build_id.empty()
      ? std::to_string(id) + " " + std::to_string(addon) + " " + build_id + "\n" : std::string();
  const std::string dir_name = unique_install_name(want, [&](const std::string& n) {
    const std::string d = games_dir + "\\" + n;
    if (GetFileAttributesW(w(d).c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    uint64_t other = 0;
    std::ifstream f(d + "\\.tiramisu\\gog_product.txt");
    std::string other_variant;
    {
      std::ifstream vf(d + "\\.tiramisu\\gog_variant.txt");
      std::getline(vf, other_variant);
      if (!other_variant.empty()) other_variant += "\n";
    }
    // reinstall into our own folder (same product, same add-on / version)
    return !((f >> other) && other == tile_product && other_variant == variant);
  });
  const std::string dir = games_dir + "\\" + dir_name;
  ensure_dirs(dir + "\\.tiramisu");
  // the tile's product (an add-on's own id: its art and name)
  write_file(dir + "\\.tiramisu\\gog_product.txt", std::to_string(tile_product) + "\n");
  if (!variant.empty()) write_file(dir + "\\.tiramisu\\gog_variant.txt", variant);
  write_file(dir + "\\.tiramisu\\gog_install_pending", "1\n");
  if (!build_id.empty()) write_build_date(dir, chosen->date);

  uint64_t done = 0;
  auto progress = [&](const std::string& what) {
    const float pct = total ? 0.03f + 0.93f * (float)((double)done / (double)total) : 0.5f;
    char b[200];
    snprintf(b, sizeof(b), "%d%% · %s", (int)(pct * 100.0f), what.c_str());
    set_item(id, true, pct, b);
  };
  auto fetch_chunk = [&](const gog::chunk& c, std::string* out) -> bool {
    for (int attempt = 0; attempt < 3 && !g_cancel; ++attempt) {
      std::vector<uint8_t> cz;
      std::string e;
      if (http_get(gog::chunk_url(link, c.compressed_md5), "", &cz, &e) &&
          inflate_zlib(cz, out) && out->size() == c.size)
        return true;
      err = e.empty() ? "chunk size mismatch" : e;
    }
    return false;
  };

  for (size_t di = 0; di < files.size(); ++di) {
    const gog::depot_manifest& dm = files[di];
    std::string sfc;  // small-files container, fetched once per depot
    bool sfc_ready = false;
    for (const auto& f : dm.files) {
      if (g_cancel) return fail("");
      const std::string path = dir + "\\" + f.path;
      if (f.directory) { ensure_dirs(path); continue; }
      ensure_dirs(path.substr(0, path.find_last_of('\\')));
      if (f.in_sfc) {
        if (!sfc_ready) {
          for (const auto& c : dm.sfc_chunks) {
            std::string part;
            if (!fetch_chunk(c, &part)) return fail("GOG download failed: " + err);
            sfc += part;
          }
          sfc_ready = true;
        }
        if (f.sfc_offset + f.sfc_size > sfc.size()) return fail("GOG small-file container too short");
        if (!write_file(path, sfc.substr((size_t)f.sfc_offset, (size_t)f.sfc_size)))
          return fail("cannot write " + f.path);
        done += f.sfc_size;
        continue;
      }
      HANDLE h = CreateFile2(w(path).c_str(), GENERIC_WRITE, 0, CREATE_ALWAYS, nullptr);
      if (h == INVALID_HANDLE_VALUE) return fail("cannot write " + f.path);
      bool ok = true;
      for (const auto& c : f.chunks) {
        std::string data;
        if (!fetch_chunk(c, &data)) { ok = false; break; }
        DWORD n = 0;
        if (!WriteFile(h, data.data(), (DWORD)data.size(), &n, nullptr) || n != data.size()) {
          ok = false;
          err = "disk full?";
          break;
        }
        done += c.size;
        progress(f.path);
      }
      CloseHandle(h);
      if (!ok) return fail("GOG download failed (" + f.path + "): " + err);
    }
  }

  bool dos_dep = false;
  for (const auto& dep : bm.dependencies)
    if (dep.rfind("DOSBox", 0) == 0) dos_dep = true;
  finish_install(id, dir, launch_product, dos_dep, variant, title, on_done, fail);
}

}  // namespace

void gog_client_init(const std::string& local_state, const std::string& games_dir) {
  bool have = false;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_local_state = local_state;
    g_games_dir = games_dir;
    std::ifstream f(auth_path());
    std::string refresh, user;
    if (f && std::getline(f, refresh) && !refresh.empty()) {
      std::getline(f, user);
      g_tok.refresh = refresh;
      g_tok.user_id = user;
      g_acct.signed_in = true;
      g_acct.user_id = user;
      g_acct.busy = true;
      set_status_locked("GOG: loading your library…");
      have = true;
    } else {
      set_status_locked("Not signed in to GOG");
    }
  }
  if (have) load_library(nullptr);
}

std::string gog_client_login_url() { return gog::login_url(); }

bool gog_client_sign_in(const std::string& pasted, std::function<void()> on_done) {
  const std::string code = gog::extract_login_code(pasted);
  if (code.empty()) return false;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_acct.busy = true;
    set_status_locked("GOG: signing in…");
  }
  std::thread([code, on_done]() {
    try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}
    std::string body, err;
    gog::token t;
    if (!http_text(gog::token_url_for_code(code), "", &body, &err) || !gog::parse_token(body, &t)) {
      std::lock_guard<std::mutex> lk(g_mu);
      g_acct.busy = false;
      set_status_locked("GOG sign-in failed (the code is single-use: sign in again) " + err);
      log_line(("gog: sign-in failed " + err).c_str());
      return;
    }
    {
      std::lock_guard<std::mutex> lk(g_mu);
      g_tok = t;
      g_tok_expiry_ms = GetTickCount64() + t.expires_in * 1000ull;
      g_acct.signed_in = true;
      g_acct.user_id = t.user_id;
      set_status_locked("GOG: signed in, loading your library…");
      save_refresh_locked();
    }
    log_line("gog: signed in");
    load_library(on_done);
  }).detach();
  return true;
}

void gog_client_sign_out() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_tok = gog::token{};
  g_tok_expiry_ms = 0;
  g_acct = gog_account{};
  set_status_locked("Not signed in to GOG");
  g_items.clear();
  DeleteFileW(w(auth_path()).c_str());
}

void gog_client_refresh(std::function<void()> on_done) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_acct.signed_in) return;
    g_acct.busy = true;
    set_status_locked("GOG: loading your library…");
  }
  load_library(std::move(on_done));
}

void gog_client_rescan_local() {
  std::lock_guard<std::mutex> lk(g_mu);
  rescan_locked();
}

gog_account gog_client_account() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_acct;
}

std::vector<gog_item> gog_client_items() {
  std::lock_guard<std::mutex> lk(g_mu);
  return g_items;
}

bool gog_client_download(uint64_t id, std::function<void()> on_done, uint64_t addon,
                         const std::string& build_id, bool offline) {
  if (build_id.size() > 32 || build_id.find_first_not_of("0123456789") != std::string::npos)
    return false;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_acct.signed_in) return false;
    gog_item* it = find_locked(id);
    if (!it || !it->windows) return false;
    if (g_active == id) return false;  // one install of a game at a time
    for (const auto& j : g_queue)
      if (j.id == id) return false;
    if (g_queue.size() >= 32) return false;
    it->queued = true;
    it->status = "Queued";
    g_queue.push_back({id, std::move(on_done), addon, build_id, offline});
  }
  start_next();
  return true;
}

bool gog_client_fetch_extras(uint64_t id) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_acct.signed_in) return false;
    gog_item* it = find_locked(id);
    if (!it || !it->windows) return false;
    if (it->extras_loading) return true;
    it->extras_loading = true;
    it->extras_error.clear();
  }
  std::thread([id]() {
    try { winrt::init_apartment(winrt::apartment_type::multi_threaded); } catch (...) {}
    std::vector<gog_addon> addons;
    std::vector<gog_version> versions;
    std::string err, tok, body;
    auto finish = [&](const std::string& e) {
      std::lock_guard<std::mutex> lk(g_mu);
      if (gog_item* it = find_locked(id)) {
        it->addons = addons;
        it->versions = versions;
        it->extras_loaded = true;
        it->extras_loading = false;
        it->extras_error = e;
      }
    };
    if (!access_token(&tok)) return finish("GOG sign-in expired: sign in again");
    std::vector<gog::build_entry> builds;
    if (!all_builds(id, tok, &builds, &err)) return finish("GOG builds: " + err);
    for (const auto& b : builds) versions.push_back({b.build_id, b.version, b.date, b.branch, b.generation});
    if (builds.empty()) return finish("No Windows build of this game on GOG");
    // add-ons: from the newest build's product list (either format)
    std::vector<std::pair<uint64_t, std::string>> products;
    uint64_t base = id;
    const gog::build_entry* newest = &builds[0];
    for (const auto& b : builds)
      if (b.branch.empty()) { newest = &b; break; }
    std::vector<uint8_t> raw;
    std::string text;
    if (!http_get(newest->link, "", &raw, &err)) return finish("GOG build unreadable " + err);
    if (newest->generation == 2) {
      gog::build_manifest bm;
      if (!inflate_zlib(raw, &text) || !gog::parse_build_manifest(text, &bm))
        return finish("GOG build manifest unreadable");
      products = bm.products;
      base = bm.base_product;
    } else {
      if (raw.size() > 2 && raw[0] == 0x78) inflate_zlib(raw, &text);
      else text.assign(raw.begin(), raw.end());
      gog::v1_repository r;
      if (!gog::parse_v1_repository(text, &r)) return finish("GOG build (older format) unreadable");
      products = r.products;
      base = r.root_product;
    }
    std::vector<uint64_t> owned;
    const bool have_owned = owned_products(tok, &owned, &err);
    for (const auto& p : products) {
      if (p.first == base) continue;
      gog_addon a;
      a.id = p.first;
      a.name = p.second;
      a.owned = have_owned && std::find(owned.begin(), owned.end(), p.first) != owned.end();
      addons.push_back(a);
    }
    log_line(("gog[" + std::to_string(id) + "]: " + std::to_string(addons.size()) + " add-ons, " +
              std::to_string(versions.size()) + " versions").c_str());
    finish(have_owned ? "" : "Could not check which add-ons you own");
  }).detach();
  return true;
}

void gog_client_set_beta_password(uint64_t id, const std::string& password) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (password.empty()) g_beta_pw.erase(id);
  else g_beta_pw[id] = password;
}

bool gog_client_cancel(uint64_t id) {
  std::lock_guard<std::mutex> lk(g_mu);
  for (auto q = g_queue.begin(); q != g_queue.end(); ++q) {
    if (q->id == id) {
      g_queue.erase(q);
      if (gog_item* it = find_locked(id)) {
        it->queued = false;
        it->status = "In GOG account";
      }
      return true;
    }
  }
  if (g_active == id) {
    g_cancel = true;
    return true;
  }
  return false;
}

}  // namespace longan
