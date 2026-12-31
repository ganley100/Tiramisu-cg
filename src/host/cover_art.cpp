// tiramisu/src/host/cover_art.cpp
// Automatic local + Steam CDN game cover art loader (premultiplied BGRA for D2D).
#include "cover_art.h"
#include "game_versions.h"
#include "mini_json.h"
#include "host_log.h"
#include "platforms.h"
#include "settings.h"
#include "steamgriddb.h"
#include "exe_icon.h"
#include "vendor/stb_image.h"

#include <windows.h>
#include <winrt/base.h>
#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.Web.Http.h>
#include <winrt/Windows.Web.Http.Headers.h>

#include <algorithm>
#include <ctime>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>

namespace longan {

namespace {

struct cover_entry {
  std::vector<uint8_t> bgra;
  unsigned w = 0;
  unsigned h = 0;
  uint64_t version = 0;
  bool attempted_net = false;
  bool real_poster = false;  // the art was portrait itself (not built from wide art)
  std::string disk_path;
};

struct fetch_job {
  std::string game_name;
  std::string game_dir;
  uint32_t appid = 0;
  std::string platform = "pc";
};

std::mutex g_mu;
std::string g_covers_dir;
std::unordered_map<std::string, cover_entry> g_cache;
std::unordered_map<std::string, cover_entry> g_hero_cache;
// Square tiles for the Library grid (SteamGridDB 1024x1024 / 512x512).
std::unordered_map<std::string, cover_entry> g_square_cache;
// 460x215 Steam header (the 2016 Steam library grid art)
std::unordered_map<std::string, cover_entry> g_header_cache;
// Release date per game (YYYYMMDD; 0 = not known yet, -1 = looked, none).
// From the installed build's date (.tiramisu\build_date.txt) or the Steam
// store's release date; kept in covers\<key>_date.txt.
std::unordered_map<std::string, int> g_date_cache;

// "Nov 4, 2020" / "4 Nov, 2020" (Steam store) -> 20201104; 0 when unparsable
int parse_store_date(const std::string& d) {
  static const char* mon[] = {"jan", "feb", "mar", "apr", "may", "jun",
                              "jul", "aug", "sep", "oct", "nov", "dec"};
  int m = 0, day = 0, year = 0;
  std::string tok;
  auto take = [&]() {
    if (tok.empty()) return;
    if (tok.find_first_not_of("0123456789") == std::string::npos) {
      const int v = atoi(tok.c_str());
      if (tok.size() == 4) year = v;
      else if (v >= 1 && v <= 31) day = v;
    } else if (tok.size() >= 3) {
      std::string l = tok.substr(0, 3);
      for (auto& c : l) c = (char)tolower((unsigned char)c);
      for (int i = 0; i < 12; ++i)
        if (l == mon[i]) m = i + 1;
    }
    tok.clear();
  };
  for (char c : d) {
    if (isalnum((unsigned char)c)) tok += c;
    else take();
  }
  take();
  if (!year || !m) return 0;
  return year * 10000 + m * 100 + (day ? day : 1);
}
std::set<std::string> g_queued;
std::deque<fetch_job> g_jobs;
std::atomic<bool> g_worker_started{false};

std::string lower_key(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) out.push_back((char)std::tolower(c));
  return out;
}

std::string sanitize_key(const std::string& s) {
  std::string out;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_') out.push_back((char)std::tolower(c));
    else if (c == ' ') out.push_back('_');
  }
  return out.empty() ? "game" : out;
}

// covers\<key>_date.txt (caller holds no lock)
std::string date_file(const std::string& game_name) {
  std::lock_guard<std::mutex> lk(g_mu);
  if (g_covers_dir.empty()) return {};
  return g_covers_dir + "\\" + sanitize_key(game_name) + "_date.txt";
}
void set_release_date(const std::string& game_name, int ymd) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_date_cache[lower_key(game_name)] = ymd;
  }
  const std::string f = date_file(game_name);
  if (!f.empty())
    if (FILE* fp = fopen(f.c_str(), "wb")) {
      fprintf(fp, "%d\n", ymd);
      fclose(fp);
    }
}
// the date already known (memory or disk); 0 when not
int known_release_date(const std::string& game_name) {
  {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_date_cache.find(lower_key(game_name));
    if (it != g_date_cache.end()) return it->second;
  }
  const std::string f = date_file(game_name);
  int v = 0;
  if (!f.empty())
    if (FILE* fp = fopen(f.c_str(), "rb")) {
      if (fscanf(fp, "%d", &v) != 1) v = 0;
      fclose(fp);
    }
  if (v) {
    std::lock_guard<std::mutex> lk(g_mu);
    g_date_cache[lower_key(game_name)] = v;
  }
  return v;
}

std::wstring u8to16(const std::string& s) {
  if (s.empty()) return {};
  int n = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), nullptr, 0);
  if (n <= 0) return std::wstring(s.begin(), s.end());
  std::wstring w(n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.c_str(), (int)s.size(), &w[0], n);
  return w;
}

std::string u16to8(const std::wstring& w) {
  if (w.empty()) return {};
  int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), nullptr, 0,
                              nullptr, nullptr);
  if (n <= 0) return {};
  std::string s(n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, w.c_str(), (int)w.size(), &s[0], n, nullptr,
                      nullptr);
  return s;
}

bool read_file_bytes(const std::string& path, std::vector<uint8_t>* out) {
  FILE* f = fopen(path.c_str(), "rb");
  if (!f) return false;
  fseek(f, 0, SEEK_END);
  long sz = ftell(f);
  fseek(f, 0, SEEK_SET);
  if (sz <= 0 || sz > 16 * 1024 * 1024) {
    fclose(f);
    return false;
  }
  out->resize((size_t)sz);
  size_t n = fread(out->data(), 1, (size_t)sz, f);
  fclose(f);
  out->resize(n);
  return n > 16;
}

bool decode_to_bgra(const uint8_t* data, size_t len,
                    std::vector<uint8_t>* out_bgra, unsigned* out_w,
                    unsigned* out_h) {
  int w = 0, h = 0, ch = 0;
  unsigned char* rgba =
      stbi_load_from_memory(data, (int)len, &w, &h, &ch, 4);
  if (!rgba || w <= 0 || h <= 0 || w > 4096 || h > 4096) {
    if (rgba) stbi_image_free(rgba);
    return false;
  }
  const size_t px_count = (size_t)w * (size_t)h;
  out_bgra->resize(px_count * 4);
  uint8_t* dst = out_bgra->data();
  for (size_t i = 0; i < px_count; ++i) {
    const uint8_t r = rgba[i * 4 + 0];
    const uint8_t g = rgba[i * 4 + 1];
    const uint8_t b = rgba[i * 4 + 2];
    const uint8_t a = rgba[i * 4 + 3];
    dst[i * 4 + 0] = (uint8_t)((b * a) / 255);
    dst[i * 4 + 1] = (uint8_t)((g * a) / 255);
    dst[i * 4 + 2] = (uint8_t)((r * a) / 255);
    dst[i * 4 + 3] = a;
  }
  stbi_image_free(rgba);
  *out_w = (unsigned)w;
  *out_h = (unsigned)h;
  return true;
}

bool http_get_bytes(const std::string& url, std::vector<uint8_t>* out) {
  try {
    using namespace winrt::Windows::Web::Http;
    using namespace winrt::Windows::Storage::Streams;
    HttpClient http;
    auto resp = http.GetAsync(winrt::Windows::Foundation::Uri(u8to16(url))).get();
    if (!resp.IsSuccessStatusCode()) return false;
    IBuffer buf = resp.Content().ReadAsBufferAsync().get();
    if (buf.Length() < 128 || buf.Length() > 12 * 1024 * 1024) return false;
    DataReader dr = DataReader::FromBuffer(buf);
    out->resize(buf.Length());
    dr.ReadBytes(*out);
    return true;
  } catch (...) {
    return false;
  }
}

bool http_get_text(const std::string& url, std::string* out) {
  try {
    using namespace winrt::Windows::Web::Http;
    HttpClient http;
    auto resp = http.GetAsync(winrt::Windows::Foundation::Uri(u8to16(url))).get();
    if (!resp.IsSuccessStatusCode()) return false;
    *out = u16to8(std::wstring(resp.Content().ReadAsStringAsync().get().c_str()));
    return !out->empty();
  } catch (...) {
    return false;
  }
}

// A store search for a generic folder name ("hermes") returns whatever Steam
// ranks first (Hello Kitty Island Adventure, in the case that motivated this).
// Only accept a candidate whose name shares a word of 3+ characters with the
// query, so sideloaded/unknown folders keep a placeholder instead of wrong art.
static bool cover_name_matches(const std::string& query,
                               const std::string& candidate) {
  auto lower = [](std::string s) {
    for (char& c : s) c = (char)tolower((unsigned char)c);
    return s;
  };
  auto alnum = [](char c) { return isalnum((unsigned char)c) != 0; };
  const std::string q = lower(query), c = lower(candidate);
  size_t i = 0;
  while (i < q.size()) {
    while (i < q.size() && !alnum(q[i])) ++i;
    const size_t s = i;
    while (i < q.size() && alnum(q[i])) ++i;
    if (i - s < 3) continue;
    const std::string tok = q.substr(s, i - s);
    size_t p = 0;
    while ((p = c.find(tok, p)) != std::string::npos) {
      const bool left_ok = p == 0 || !alnum(c[p - 1]);
      const size_t e = p + tok.size();
      const bool right_ok = e >= c.size() || !alnum(c[e]);
      if (left_ok && right_ok) return true;
      p = e;
    }
  }
  return false;
}

std::string clean_search_name(const std::string& raw) {
  std::string s = raw;
  // Strip staging prefixes like "stage-" or "test-"
  std::string low = lower_key(s);
  if (low.rfind("stage-", 0) == 0 && s.size() > 6) s = s.substr(6);
  else if (low.rfind("stage_", 0) == 0 && s.size() > 6) s = s.substr(6);
  for (char& c : s) {
    if (c == '_' || c == '-') c = ' ';
  }
  return s;
}

// Bilinear sample of a BGRA image at (x, y) in source pixels.
static void sample_bgra(const std::vector<uint8_t>& src, unsigned w, unsigned h, float x,
                        float y, uint8_t out[4]) {
  x = std::min(std::max(x, 0.0f), (float)(w - 1));
  y = std::min(std::max(y, 0.0f), (float)(h - 1));
  const unsigned x0 = (unsigned)x, y0 = (unsigned)y;
  const unsigned x1 = std::min(x0 + 1, w - 1), y1 = std::min(y0 + 1, h - 1);
  const float fx = x - x0, fy = y - y0;
  for (int c = 0; c < 4; ++c) {
    const float a = src[(y0 * w + x0) * 4 + c], b = src[(y0 * w + x1) * 4 + c];
    const float d = src[(y1 * w + x0) * 4 + c], e = src[(y1 * w + x1) * 4 + c];
    out[c] = (uint8_t)((a + (b - a) * fx) * (1 - fy) + (d + (e - d) * fx) * fy + 0.5f);
  }
}

// Every card is a 600x900 portrait. Wide art (a game with no poster
// anywhere: Steam header/capsule, a demo, a PS3/Xbox banner) becomes one:
// the art fills the card blurred and darkened, and sits sharp, full width,
// in the middle.
static void portrait_from_wide(std::vector<uint8_t>* bgra, unsigned* w, unsigned* h) {
  const unsigned sw = *w, sh = *h;
  if (!sw || !sh || sw * 4 <= sh * 3 + sh / 10) return;  // already portrait-ish
  constexpr unsigned W = 600, H = 900, BW = 30, BH = 45;
  const std::vector<uint8_t>& src = *bgra;
  // background: center crop to 2:3, sampled down to 30x45 (a cheap blur)
  const float crop_w = std::min((float)sw, sh * 2.0f / 3.0f);
  const float cx0 = (sw - crop_w) / 2.0f;
  std::vector<uint8_t> blurred(BW * BH * 4);
  for (unsigned y = 0; y < BH; ++y)
    for (unsigned x = 0; x < BW; ++x) {
      unsigned acc[4] = {0, 0, 0, 0};
      for (int sy = 0; sy < 4; ++sy)
        for (int sx = 0; sx < 4; ++sx) {
          uint8_t px[4];
          sample_bgra(src, sw, sh, cx0 + (x + (sx + 0.5f) / 4) * crop_w / BW,
                      (y + (sy + 0.5f) / 4) * sh / BH, px);
          for (int c = 0; c < 4; ++c) acc[c] += px[c];
        }
      for (int c = 0; c < 4; ++c) blurred[(y * BW + x) * 4 + c] = (uint8_t)(acc[c] / 16);
    }
  std::vector<uint8_t> out((size_t)W * H * 4);
  for (unsigned y = 0; y < H; ++y)
    for (unsigned x = 0; x < W; ++x) {
      uint8_t px[4];
      sample_bgra(blurred, BW, BH, (x + 0.5f) * BW / W - 0.5f, (y + 0.5f) * BH / H - 0.5f, px);
      uint8_t* o = &out[((size_t)y * W + x) * 4];
      for (int c = 0; c < 3; ++c) o[c] = (uint8_t)(px[c] * 0.45f);
      o[3] = 255;
    }
  // foreground: full width, centered
  const unsigned fh = std::max(1u, (unsigned)((uint64_t)sh * W / sw));
  const unsigned top = fh < H ? (H - fh) / 2 : 0;
  for (unsigned y = 0; y < fh && top + y < H; ++y)
    for (unsigned x = 0; x < W; ++x) {
      uint8_t* o = &out[((size_t)(top + y) * W + x) * 4];
      sample_bgra(src, sw, sh, (x + 0.5f) * sw / W - 0.5f, (y + 0.5f) * sh / fh - 0.5f, o);
      o[3] = 255;
    }
  bgra->swap(out);
  *w = W;
  *h = H;
}

void store_decoded_cover(const std::string& game_name, const uint8_t* raw,
                         size_t raw_len, const std::string& disk_path) {
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  if (!decode_to_bgra(raw, raw_len, &bgra, &w, &h)) return;
  const bool real_poster = (uint64_t)h * 5 >= (uint64_t)w * 6;  // taller than 5:6
  portrait_from_wide(&bgra, &w, &h);
  std::lock_guard<std::mutex> lk(g_mu);
  auto& e = g_cache[lower_key(game_name)];
  e.real_poster = real_poster;
  e.bgra = std::move(bgra);
  e.w = w;
  e.h = h;
  e.version++;
  if (!disk_path.empty()) e.disk_path = disk_path;
}

void store_decoded_hero(const std::string& game_name, const uint8_t* raw,
                        size_t raw_len, const std::string& disk_path) {
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  if (!decode_to_bgra(raw, raw_len, &bgra, &w, &h)) return;
  std::lock_guard<std::mutex> lk(g_mu);
  auto& e = g_hero_cache[lower_key(game_name)];
  e.bgra = std::move(bgra);
  e.w = w;
  e.h = h;
  e.version++;
  if (!disk_path.empty()) e.disk_path = disk_path;
}

void store_decoded_square(const std::string& game_name, const uint8_t* raw,
                          size_t raw_len, const std::string& disk_path) {
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  if (!decode_to_bgra(raw, raw_len, &bgra, &w, &h)) return;
  std::lock_guard<std::mutex> lk(g_mu);
  auto& e = g_square_cache[lower_key(game_name)];
  e.bgra = std::move(bgra);
  e.w = w;
  e.h = h;
  e.version++;
  if (!disk_path.empty()) e.disk_path = disk_path;
}

void store_decoded_header(const std::string& game_name, const uint8_t* raw,
                          size_t raw_len, const std::string& disk_path) {
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  if (!decode_to_bgra(raw, raw_len, &bgra, &w, &h)) return;
  std::lock_guard<std::mutex> lk(g_mu);
  auto& e = g_header_cache[lower_key(game_name)];
  e.bgra = std::move(bgra);
  e.w = w;
  e.h = h;
  e.version++;
  if (!disk_path.empty()) e.disk_path = disk_path;
}

// ---- SteamGridDB (steamgriddb.h) ----
// GET with the user's API key; text body on HTTP 200.
bool sgdb_get_text(const std::string& url, const std::string& key, std::string* out) {
  if (key.empty()) return false;
  try {
    using namespace winrt::Windows::Web::Http;
    HttpClient http;
    HttpRequestMessage req(HttpMethod::Get(), winrt::Windows::Foundation::Uri(u8to16(url)));
    req.Headers().Authorization(
        Headers::HttpCredentialsHeaderValue(L"Bearer", winrt::hstring(u8to16(key))));
    auto resp = http.SendRequestAsync(req).get();
    if (!resp.IsSuccessStatusCode()) return false;
    *out = u16to8(std::wstring(resp.Content().ReadAsStringAsync().get().c_str()));
    return true;
  } catch (...) {
    return false;
  }
}

// SteamGridDB game id for a title (0 = no confident match).
uint32_t sgdb_find_game(const std::string& title, const std::string& platform,
                        const std::string& key) {
  std::string resp;
  if (!sgdb_get_text(sgdb_search_url(title), key, &resp)) return 0;
  std::vector<sgdb_result> results;
  try {
    auto j = winrt::Windows::Data::Json::JsonObject::Parse(winrt::hstring(u8to16(resp)));
    if (!j.HasKey(L"data")) return 0;
    auto arr = j.GetNamedArray(L"data");
    for (uint32_t i = 0; i < arr.Size() && i < 20; ++i) {
      auto o = arr.GetObjectAt(i);
      sgdb_result r;
      if (o.HasKey(L"id")) r.id = (uint32_t)o.GetNamedNumber(L"id");
      if (o.HasKey(L"name")) r.name = u16to8(std::wstring(o.GetNamedString(L"name").c_str()));
      if (o.HasKey(L"release_date") &&
          o.GetNamedValue(L"release_date").ValueType() ==
              winrt::Windows::Data::Json::JsonValueType::Number)
        r.release_date = (int64_t)o.GetNamedNumber(L"release_date");
      results.push_back(std::move(r));
    }
  } catch (...) {
    return 0;
  }
  return sgdb_pick_game(title, platform, results);
}

// First image URL of a grids/heroes answer ("" when none).
std::string sgdb_first_url(const std::string& api_url, const std::string& key) {
  std::string resp;
  if (!sgdb_get_text(api_url, key, &resp)) return {};
  try {
    auto j = winrt::Windows::Data::Json::JsonObject::Parse(winrt::hstring(u8to16(resp)));
    if (!j.HasKey(L"data")) return {};
    auto arr = j.GetNamedArray(L"data");
    if (arr.Size() == 0) return {};
    auto o = arr.GetObjectAt(0);
    if (!o.HasKey(L"url")) return {};
    return u16to8(std::wstring(o.GetNamedString(L"url").c_str()));
  } catch (...) {
    return {};
  }
}

// GOG's own banner for a product: api.gog.com/products/<id> gives the image
// hash (images.logo = //images-N.gog-statics.com/<hash>_glx_logo.jpg); the
// "_product_tile_398_2x" rendition is 796x364, the 460x215 banner's shape.
std::string gog_banner_url(uint64_t gog_id) {
  std::vector<uint8_t> b;
  if (!http_get_bytes("https://api.gog.com/products/" + std::to_string(gog_id), &b)) return "";
  json::value v;
  if (!json::parse(std::string(b.begin(), b.end()), &v) || !v.is_object()) return "";
  std::string logo = v["images"]["logo"].as_string();
  const size_t cut = logo.find("_glx_logo");
  if (cut == std::string::npos) return "";
  logo.resize(cut);
  if (logo.rfind("//", 0) == 0) logo = "https:" + logo;
  return logo + "_product_tile_398_2x.jpg";
}

// The GOG product a Library folder was installed from: .tiramisu\gog_product.txt
// (written by the GOG installer; an add-on install holds the add-on's id),
// else the base game's goggame-<id>.info (rootGameId == gameId) from a GOG
// installer / Galaxy copy. 0 = not a GOG game.
uint64_t gog_product_of(const std::string& game_dir) {
  if (game_dir.empty()) return 0;
  {
    std::ifstream f(game_dir + "\\.tiramisu\\gog_product.txt");
    uint64_t id = 0;
    if (f >> id && id) return id;
  }
  uint64_t first = 0, base = 0;
  WIN32_FIND_DATAA fd;
  HANDLE fh = FindFirstFileA((game_dir + "\\goggame-*.info").c_str(), &fd);
  if (fh == INVALID_HANDLE_VALUE) return 0;
  do {
    const uint64_t id = gog_id_from_info_name(fd.cFileName);
    if (!id) continue;
    if (!first) first = id;
    std::ifstream f(game_dir + "\\" + fd.cFileName, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    json::value v;
    if (json::parse(text, &v) && v.is_object()) {
      const json::value& r = v["rootGameId"];
      const std::string root = r.as_string().empty() ? std::to_string(r.as_u64()) : r.as_string();
      if (root == std::to_string(id)) base = id;
    }
  } while (!base && FindNextFileA(fh, &fd));
  FindClose(fh);
  return base ? base : first;
}

// Art fetched before GOG games were looked up by their GOG id came from a
// Steam store search by name, which can pick a different game: drop it once.
void reset_gog_art_once(const std::string& game_name, const std::string& game_dir) {
  const std::string marker = game_dir + "\\.tiramisu\\gog_art_v2";
  if (GetFileAttributesA(marker.c_str()) != INVALID_FILE_ATTRIBUTES) return;
  std::string covers_dir;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    covers_dir = g_covers_dir;
  }
  if (!covers_dir.empty()) {
    const std::string sk = covers_dir + "\\" + sanitize_key(game_name);
    for (const char* suf : {"_poster.jpg", "_poster.png", ".jpg", ".png", "_header.jpg",
                            "_header.png", "_hero.jpg", "_hero.png", "_square.jpg", "_square.png"})
      DeleteFileA((sk + suf).c_str());
  }
  CreateDirectoryA((game_dir + "\\.tiramisu").c_str(), nullptr);
  if (FILE* f = fopen(marker.c_str(), "wb")) {
    fputs("art looked up by GOG product id\n", f);
    fclose(f);
  }
  log_line(("cover_art: " + game_name + " is a GOG game - art reloads by its GOG id").c_str());
}

bool try_load_local_cover(const std::string& game_name,
                          const std::string& game_dir) {
  std::string covers_dir;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    covers_dir = g_covers_dir;
  }
  const std::string sk = sanitize_key(game_name);
  std::vector<std::string> candidates;
  // Card art is a 600x900 portrait poster (Steam library_600x900). A cover
  // the user supplied wins; then the cached Steam poster. The old wide
  // header/capsule cache (<key>.jpg) is NOT read here, or it would keep
  // existing games on the old banner forever: see try_load_legacy_cover.
  if (!game_dir.empty()) {
    candidates.push_back(game_dir + "\\cover.jpg");
    candidates.push_back(game_dir + "\\cover.png");
    candidates.push_back(game_dir + "\\poster.jpg");
    candidates.push_back(game_dir + "\\poster.png");
    candidates.push_back(game_dir + "\\library_600x900_2x.jpg");
    candidates.push_back(game_dir + "\\library_600x900.jpg");
    candidates.push_back(game_dir + "\\.tiramisu\\cover.jpg");
    candidates.push_back(game_dir + "\\.tiramisu\\cover.png");
  }
  if (!covers_dir.empty()) {
    candidates.push_back(covers_dir + "\\" + sk + "_custom.jpg");
    candidates.push_back(covers_dir + "\\" + sk + "_custom.png");
    candidates.push_back(covers_dir + "\\" + sk + "_poster.jpg");
  }
  for (const auto& p : candidates) {
    std::vector<uint8_t> bytes;
    if (read_file_bytes(p, &bytes)) {
      store_decoded_cover(game_name, bytes.data(), bytes.size(), p);
      return true;
    }
  }
  return false;
}

// Pre-poster card art: a game-shipped header.jpg, or the wide Steam
// header/capsule (or a cover uploaded before _custom existed) cached as
// <key>.jpg/.png. Used only when no poster could be found or fetched, so an
// offline console or a non-Steam game still shows its old art.
bool try_load_legacy_cover(const std::string& game_name,
                           const std::string& game_dir) {
  std::string covers_dir;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    covers_dir = g_covers_dir;
  }
  const std::string sk = sanitize_key(game_name);
  std::vector<std::string> candidates;
  if (!game_dir.empty()) candidates.push_back(game_dir + "\\header.jpg");
  if (!covers_dir.empty()) {
    candidates.push_back(covers_dir + "\\" + sk + ".jpg");
    candidates.push_back(covers_dir + "\\" + sk + ".png");
  }
  for (const auto& p : candidates) {
    std::vector<uint8_t> bytes;
    if (read_file_bytes(p, &bytes)) {
      store_decoded_cover(game_name, bytes.data(), bytes.size(), p);
      return true;
    }
  }
  return false;
}

// A game-shipped header.jpg/.png, then the cached Steam / SteamGridDB header
// (<key>_header.jpg/.png).
bool try_load_local_header(const std::string& game_name, const std::string& game_dir) {
  std::string covers_dir;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    covers_dir = g_covers_dir;
  }
  const std::string sk = sanitize_key(game_name);
  std::vector<std::string> candidates;
  if (!game_dir.empty()) {
    candidates.push_back(game_dir + "\\header.jpg");
    candidates.push_back(game_dir + "\\header.png");
  }
  if (!covers_dir.empty()) {
    candidates.push_back(covers_dir + "\\" + sk + "_header.jpg");
    candidates.push_back(covers_dir + "\\" + sk + "_header.png");
  }
  for (const auto& p : candidates) {
    std::vector<uint8_t> bytes;
    if (read_file_bytes(p, &bytes)) {
      store_decoded_header(game_name, bytes.data(), bytes.size(), p);
      return true;
    }
  }
  return false;
}

// A user's square.jpg/.png in the game folder, then the cached SteamGridDB
// square (<key>_square.png/.jpg).
bool try_load_local_square(const std::string& game_name, const std::string& game_dir) {
  std::string covers_dir;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    covers_dir = g_covers_dir;
  }
  const std::string sk = sanitize_key(game_name);
  std::vector<std::string> candidates;
  if (!game_dir.empty()) {
    candidates.push_back(game_dir + "\\square.jpg");
    candidates.push_back(game_dir + "\\square.png");
  }
  if (!covers_dir.empty()) {
    candidates.push_back(covers_dir + "\\" + sk + "_square.png");
    candidates.push_back(covers_dir + "\\" + sk + "_square.jpg");
  }
  for (const auto& p : candidates) {
    std::vector<uint8_t> bytes;
    if (read_file_bytes(p, &bytes)) {
      store_decoded_square(game_name, bytes.data(), bytes.size(), p);
      return true;
    }
  }
  return false;
}

bool try_load_local_hero(const std::string& game_name,
                         const std::string& game_dir) {
  std::string covers_dir;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    covers_dir = g_covers_dir;
  }
  const std::string sk = sanitize_key(game_name);
  std::vector<std::string> candidates;
  if (!game_dir.empty()) {
    candidates.push_back(game_dir + "\\hero.jpg");
    candidates.push_back(game_dir + "\\hero.png");
    candidates.push_back(game_dir + "\\library_hero.jpg");
    candidates.push_back(game_dir + "\\.tiramisu\\hero.jpg");
  }
  if (!covers_dir.empty()) {
    candidates.push_back(covers_dir + "\\" + sk + "_hero.jpg");
    candidates.push_back(covers_dir + "\\" + sk + "_hero.png");
  }
  for (const auto& p : candidates) {
    std::vector<uint8_t> bytes;
    if (read_file_bytes(p, &bytes)) {
      store_decoded_hero(game_name, bytes.data(), bytes.size(), p);
      return true;
    }
  }
  return false;
}

// The Internet Archive copy of a Steam app's header.jpg for a date
// (YYYYMMDD): the newest saved on or before it, else the closest. "" = none.
std::string archived_header_url(uint32_t appid, const std::string& when) {
  const std::string id_s = std::to_string(appid);
  const std::string to = (when + "235959").substr(0, 14);
  std::string best_ts, best_orig, best_key;
  // 1) CDX search over every Steam image host (prefix: also ?t= variants and
  //    the hashed .../apps/<id>/<hash>/header.jpg paths)
  for (const char* host :
       {"cdn.akamai.steamstatic.com/steam/apps/", "steamcdn-a.akamaihd.net/steam/apps/",
        "cdn.cloudflare.steamstatic.com/steam/apps/", "cdn.edgecast.steamstatic.com/steam/apps/",
        "shared.akamai.steamstatic.com/store_item_assets/steam/apps/",
        "shared.fastly.steamstatic.com/store_item_assets/steam/apps/",
        "shared.cloudflare.steamstatic.com/store_item_assets/steam/apps/"}) {
    std::vector<uint8_t> body;
    const std::string q = "https://web.archive.org/cdx/search/cdx?url=" + std::string(host) +
                          id_s + "/&matchType=prefix" +
                          "&filter=statuscode:200&filter=original:.*/header%5C.jpg.*"
                          "&fl=timestamp,original&collapse=digest";
    if (!http_get_bytes(q, &body)) continue;
    std::string line;
    for (size_t i = 0; i <= body.size(); ++i) {
      if (i < body.size() && body[i] != '\n') {
        line += (char)body[i];
        continue;
      }
      const size_t sp = line.find(' ');
      if (sp == 14) {
        std::string orig = line.substr(sp + 1);
        while (!orig.empty() && (orig.back() == '\r' || orig.back() == ' ')) orig.pop_back();
        // the banner's date: Steam's upload time in "?t=<unix>" when the
        // address has one (the copy may have been saved weeks later), else
        // the day the Archive saved it
        std::string key = line.substr(0, 14);
        const size_t tq = orig.find("?t=");
        if (tq != std::string::npos) {
          const time_t t = (time_t)strtoll(orig.c_str() + tq + 3, nullptr, 10);
          struct tm tmv {};
          if (t > 946684800 && gmtime_s(&tmv, &t) == 0) {
            char b[16];
            strftime(b, sizeof b, "%Y%m%d%H%M%S", &tmv);
            if (std::string(b) < key) key = b;
          }
        }
        if (key <= to && key > best_key) {
          best_key = key;
          best_ts = line.substr(0, 14);
          best_orig = orig;
        }
      }
      line.clear();
    }
  }
  if (!best_ts.empty()) return "https://web.archive.org/web/" + best_ts + "id_/" + best_orig;
  // 2) no copy from before the date: the closest one (availability API)
  std::string near_ts, near_url;
  for (const char* host : {"cdn.akamai.steamstatic.com", "steamcdn-a.akamaihd.net",
                           "cdn.cloudflare.steamstatic.com"}) {
    const std::string orig = std::string(host) + "/steam/apps/" + id_s + "/header.jpg";
    std::vector<uint8_t> js;
    if (!http_get_bytes("https://archive.org/wayback/available?url=" + orig + "&timestamp=" + when,
                        &js))
      continue;
    json::value v;
    if (!json::parse(std::string(js.begin(), js.end()), &v)) continue;
    const json::value& c = v["archived_snapshots"]["closest"];
    const std::string ts = c["timestamp"].as_string();
    if (!c["available"].as_bool() || c["status"].as_string() != "200" || ts.size() != 14) continue;
    auto dist = [&](const std::string& t) {
      const double x = atof(t.substr(0, 8).c_str()), y = atof(when.substr(0, 8).c_str());
      return x > y ? x - y : y - x;
    };
    if (near_ts.empty() || dist(ts) < dist(near_ts)) {
      near_ts = ts;
      near_url = "https://web.archive.org/web/" + ts + "id_/https://" + orig;
    }
  }
  return near_url;
}

void cover_worker_loop() {
  winrt::init_apartment(winrt::apartment_type::multi_threaded);
  while (true) {
    fetch_job job;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      if (g_jobs.empty()) {
        g_worker_started = false;
        return;
      }
      job = std::move(g_jobs.front());
      g_jobs.pop_front();
    }

    // GOG games: art by their GOG product id, never a Steam search by name
    const uint64_t gog_id = job.platform == kPlatformPC ? gog_product_of(job.game_dir) : 0;
    if (gog_id) reset_gog_art_once(job.game_name, job.game_dir);
    // An older version (a Steam build / branch, a GOG older build) gets the
    // cover art from its own day: .tiramisu\build_date.txt (YYYYMMDD) is
    // written at install; without one the earliest art on record is used.
    std::string era_when;
    bool old_version = false;
    std::string era_marker;
    if (!job.game_dir.empty()) {
      std::ifstream bd(job.game_dir + "\\.tiramisu\\build_date.txt");
      std::string d;
      if (bd >> d && d.size() == 8 && d.find_first_not_of("0123456789") == std::string::npos)
        era_when = d;
      old_version = !era_when.empty() ||
                    GetFileAttributesA((job.game_dir + "\\.tiramisu\\steam_branch.txt").c_str()) !=
                        INVALID_FILE_ATTRIBUTES;
      if (old_version && era_when.empty()) era_when = "20050101";
      std::lock_guard<std::mutex> lk(g_mu);
      if (old_version && !g_covers_dir.empty())
        era_marker = g_covers_dir + "\\" + sanitize_key(job.game_name) + "_era2.txt";
    }
    const bool era_pending = !era_marker.empty() &&
        GetFileAttributesA(era_marker.c_str()) == INVALID_FILE_ATTRIBUTES;
    const bool have_cover = !era_pending && try_load_local_cover(job.game_name, job.game_dir);
    const bool have_hero = try_load_local_hero(job.game_name, job.game_dir);
    const bool have_square = try_load_local_square(job.game_name, job.game_dir);
    // Square tiles only come from SteamGridDB, so without a key they are
    // not worth a network round.
    const bool want_square = !have_square && !settings_get().steamgriddb_api_key.empty();
    // the banner on disk belongs to one build: covers\<key>_header_era.txt
    // holds that build's date ("current" for the current build), so another
    // build installed under the same name fetches its own banner
    std::string header_marker, header_era_now = old_version ? era_when : "current";
    {
      std::lock_guard<std::mutex> lk(g_mu);
      if (!g_covers_dir.empty())
        header_marker = g_covers_dir + "\\" + sanitize_key(job.game_name) + "_header_era.txt";
    }
    bool header_era_stale = false;
    if (!header_marker.empty()) {
      std::ifstream hm(header_marker);
      std::string was;
      if (!(hm >> was)) was = "current";
      header_era_stale = was != header_era_now;
    }
    const bool want_header =
        !try_load_local_header(job.game_name, job.game_dir) || header_era_stale;
    // Release date for the Library's banner/portrait choice: the installed
    // build's own date when known, else the Steam store's (fetched below).
    if (!era_when.empty() && era_when != "20050101")
      set_release_date(job.game_name, atoi(era_when.c_str()));
    const bool need_date = known_release_date(job.game_name) == 0;
    if (have_cover && have_hero && !want_square && !want_header && !need_date) continue;

    // Resolve Steam AppID (ignore 0 and Spacewar 480 placeholder)
    uint32_t resolved_id = (!gog_id && job.appid > 0 && job.appid != 480) ? job.appid : 0;
    std::string fallback_img_url;
    // Emulated titles are not on Steam: a store search by name would find
    // some PC game, so they go straight to SteamGridDB.
    const bool on_steam = job.platform == kPlatformPC && !gog_id;
    const std::string sgdb_key = settings_get().steamgriddb_api_key;
    uint32_t sgdb_id = 0;
    bool sgdb_looked = false;
    auto sgdb_game = [&]() -> uint32_t {
      if (!sgdb_looked && resolved_id == 0) {
        sgdb_looked = true;
        if (gog_id) {  // SteamGridDB knows GOG ids: the exact game, not a name match
          std::string gt;
          json::value gv;
          if (sgdb_get_text(std::string(kSgdbApi) + "games/gog/" + std::to_string(gog_id), sgdb_key, &gt) &&
              json::parse(gt, &gv))
            sgdb_id = (uint32_t)gv["data"]["id"].as_u64();
          if (sgdb_id) return sgdb_id;
        }
        sgdb_id = sgdb_find_game(parse_game_version(job.game_name).base, job.platform, sgdb_key);
      }
      return sgdb_id;
    };
    // a GOG older version: its Steam app id, only to find the Steam art of
    // that day in the Internet Archive (never kept as the game's app id)
    const bool era_lookup = gog_id && era_pending;
    if (resolved_id == 0 && (on_steam || era_lookup)) {
      // a tagged version ("... (Legacy)") uses the game's own art
      std::string term = clean_search_name(parse_game_version(job.game_name).base);
      std::string escaped;
      try {
        escaped = u16to8(std::wstring(
            winrt::Windows::Foundation::Uri::EscapeComponent(u8to16(term))
                .c_str()));
      } catch (...) {
        escaped = term;
      }
      std::string resp;
      if (http_get_text(
              "https://store.steampowered.com/api/storesearch/?term=" +
                  escaped + "&l=english&cc=US",
              &resp)) {
        try {
          auto j = winrt::Windows::Data::Json::JsonObject::Parse(
              winrt::hstring(u8to16(resp)));
          if (j.HasKey(L"items")) {
            auto arr = j.GetNamedArray(L"items");
            const uint32_t limit = arr.Size() < 5 ? arr.Size() : 5;
            for (uint32_t ai = 0; ai < limit; ++ai) {
              auto it0 = arr.GetObjectAt(ai);
              std::string cand;
              if (it0.HasKey(L"name")) {
                cand = u16to8(
                    std::wstring(it0.GetNamedString(L"name").c_str()));
              }
              if (!cover_name_matches(parse_game_version(job.game_name).base, cand)) continue;
              if (it0.HasKey(L"id")) {
                resolved_id = (uint32_t)it0.GetNamedNumber(L"id");
              }
              if (it0.HasKey(L"tiny_image")) {
                fallback_img_url = u16to8(
                    std::wstring(it0.GetNamedString(L"tiny_image").c_str()));
              }
              break;
            }
          }
        } catch (...) {
        }
      }
    }

    uint32_t era_appid = resolved_id;
    if (gog_id) {
      resolved_id = 0;
      fallback_img_url.clear();
    }

    // Persist resolved real Steam AppID (replacing missing or 480 placeholder)
    // so the Steam bridge, overlay, and web dashboard see the title's true AppID.
    if (resolved_id > 0 && resolved_id != 480 && !job.game_dir.empty()) {
      const std::string appid_path = job.game_dir + "\\steam_appid.txt";
      uint32_t cur_id = 0;
      if (FILE* rf = fopen(appid_path.c_str(), "rb")) {
        char buf[32] = {};
        size_t n = fread(buf, 1, sizeof(buf) - 1, rf);
        fclose(rf);
        buf[n] = 0;
        cur_id = (uint32_t)strtoul(buf, nullptr, 10);
      }
      if (cur_id == 0 || cur_id == 480) {
        if (FILE* wf = fopen(appid_path.c_str(), "wb")) {
          fprintf(wf, "%u\n", resolved_id);
          fclose(wf);
          char amsg[160];
          snprintf(amsg, sizeof(amsg),
                   "cover_art: persisted Steam AppID %u for %s",
                   resolved_id, job.game_name.c_str());
          log_line(amsg);
        }
      }
    }

    // Fetch full Steam appdetails once if needed (gives hashed header, HD background_raw, 1080p screenshots)
    std::string ad_header, ad_bg_raw, ad_ss0;
    uint32_t ad_fullgame = 0;  // a demo's full game (its poster art)
    auto query_appdetails = [&]() {
      if (!ad_header.empty() || !ad_bg_raw.empty() || !ad_ss0.empty() || resolved_id == 0) return;
      std::string ad_resp;
      const std::string id_s = std::to_string(resolved_id);
      if (http_get_text(
              "https://store.steampowered.com/api/appdetails?appids=" + id_s,
              &ad_resp)) {
        try {
          auto root = winrt::Windows::Data::Json::JsonObject::Parse(
              winrt::hstring(u8to16(ad_resp)));
          auto w_id = winrt::hstring(u8to16(id_s));
          if (root.HasKey(w_id)) {
            auto entry = root.GetNamedObject(w_id);
            if (entry.HasKey(L"data")) {
              auto data = entry.GetNamedObject(L"data");
              if (data.HasKey(L"fullgame")) {
                // demos: {"appid":"6220","name":"FlatOut"}
                auto fg = data.GetNamedObject(L"fullgame");
                if (fg.HasKey(L"appid")) {
                  const auto v = fg.GetNamedValue(L"appid");
                  ad_fullgame = v.ValueType() == winrt::Windows::Data::Json::JsonValueType::String
                                    ? (uint32_t)wcstoul(v.GetString().c_str(), nullptr, 10)
                                    : (uint32_t)v.GetNumber();
                }
              }
              if (need_date && data.HasKey(L"release_date")) {
                auto rd = data.GetNamedObject(L"release_date");
                if (rd.HasKey(L"date")) {
                  const int ymd = parse_store_date(
                      u16to8(std::wstring(rd.GetNamedString(L"date").c_str())));
                  if (ymd) set_release_date(job.game_name, ymd);
                }
              }
              if (data.HasKey(L"header_image")) {
                ad_header = u16to8(std::wstring(data.GetNamedString(L"header_image").c_str()));
              }
              if (data.HasKey(L"background_raw")) {
                ad_bg_raw = u16to8(std::wstring(data.GetNamedString(L"background_raw").c_str()));
              }
              if (data.HasKey(L"screenshots")) {
                auto ss = data.GetNamedArray(L"screenshots");
                if (ss.Size() > 0) {
                  auto s0 = ss.GetObjectAt(0);
                  if (s0.HasKey(L"path_full")) {
                    ad_ss0 = u16to8(std::wstring(s0.GetNamedString(L"path_full").c_str()));
                  }
                }
              }
            }
          }
        } catch (...) {
        }
      }
    };

    if (need_date) {
      if (resolved_id) query_appdetails();
      // none on Steam (GOG, emulated, unknown): don't ask again each start;
      // the Library shows these as banners
      if (known_release_date(job.game_name) == 0) set_release_date(job.game_name, -1);
    }

    // 1) Card cover art: the 600x900 portrait library poster first, then the
    //    wide 616x353 capsule / 460x215 header for games that have none.
    if (!have_cover) {
      std::vector<std::string> urls;
      size_t poster_urls = 0;  // urls[0..poster_urls) are portrait posters
      if (resolved_id > 0) {
        const std::string id_s = std::to_string(resolved_id);
        // Steam's library_600x900.jpg is served at 300x450; the _2x file is
        // the real 600x900 poster.
        for (const char* file : {"library_600x900_2x.jpg", "library_600x900.jpg"}) {
          urls.push_back(
              "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/" +
              id_s + "/" + file);
          urls.push_back("https://cdn.akamai.steamstatic.com/steam/apps/" + id_s +
                         "/" + file);
        }
        poster_urls = urls.size();
        urls.push_back(
            "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/" +
            id_s + "/capsule_616x353.jpg");
        urls.push_back(
            "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/" +
            id_s + "/header.jpg");
        urls.push_back(
            "https://cdn.akamai.steamstatic.com/steam/apps/" + id_s +
            "/header.jpg");
      }
      if (!fallback_img_url.empty()) urls.push_back(fallback_img_url);

      std::vector<uint8_t> img_bytes;
      bool got_poster = false;
      // 0) an older version: the art of its day from the Internet Archive -
      //    the 600x900 poster saved closest to the build date (Steam has had
      //    posters since 2019), else the Steam banner of that day, which
      //    store_decoded_cover turns into a portrait card
      if (era_pending && era_appid) {
        const std::string id_s = std::to_string(era_appid);
        // Find the saved copy of a Steam art file closest to the build date.
        // The full snapshot index (CDX) lists every copy, including the
        // "?t=<upload time>" variants Steam's store linked to; the quick
        // "available" lookup gives one copy per address, often years off.
        auto day_dist = [&](const std::string& t) {
          auto days = [](const std::string& d) {
            const int y = atoi(d.substr(0, 4).c_str()), m = atoi(d.substr(4, 2).c_str()),
                      dd = atoi(d.substr(6, 2).c_str());
            return y * 372 + m * 31 + dd;
          };
          const int a = days(t), b = days(era_when);
          // a copy from after the build is a little worse than one from before
          return a > b ? (a - b) * 1.25 : (double)(b - a);
        };
        auto find_copy = [&](const char* stem, std::string* url, std::string* ts) -> bool {
          url->clear();
          ts->clear();
          const char* hosts[] = {"cdn.akamai.steamstatic.com", "steamcdn-a.akamaihd.net",
                                 "cdn.cloudflare.steamstatic.com", "cdn.edgecast.steamstatic.com",
                                 "shared.akamai.steamstatic.com/store_item_assets",
                                 "shared.fastly.steamstatic.com/store_item_assets",
                                 "shared.cloudflare.steamstatic.com/store_item_assets"};
          auto consider = [&](const std::string& t, const std::string& orig) {
            if (t.size() != 14) return;
            if (ts->empty() || day_dist(t) < day_dist(*ts)) {
              *ts = t;
              *url = "https://web.archive.org/web/" + t + "id_/" + orig;
            }
          };
          for (const char* host : hosts) {
            const std::string base = std::string(host) + "/steam/apps/" + id_s + "/" + stem;
            std::vector<uint8_t> js;
            if (http_get_bytes("https://web.archive.org/cdx/search/cdx?url=" + base +
                                   "*&output=json&fl=timestamp,original&filter=statuscode:200"
                                   "&collapse=digest&limit=400",
                               &js)) {
              json::value v;
              if (json::parse(std::string(js.begin(), js.end()), &v) && v.is_array()) {
                for (size_t r = 1; r < v.size(); ++r) {  // row 0 is the header
                  const std::string orig = v[r][size_t(1)].as_string();
                  // the file itself (any ?t=), not a different file with the same start
                  const std::string tail = orig.substr(std::min(orig.size(), orig.rfind('/') + 1));
                  if (tail.rfind(stem, 0) != 0) continue;
                  const std::string rest = tail.substr(strlen(stem));
                  if (rest != ".jpg" && rest.rfind(".jpg?", 0) != 0 && rest != "_2x.jpg" &&
                      rest.rfind("_2x.jpg?", 0) != 0)
                    continue;
                  consider(v[r][size_t(0)].as_string(), orig.rfind("http", 0) == 0 ? orig : "https://" + orig);
                }
                continue;
              }
            }
            // no index answer: the quick lookup, for this address only
            for (const char* ext : {"_2x.jpg", ".jpg"}) {
              const std::string orig = base + ext;
              js.clear();
              if (!http_get_bytes("https://archive.org/wayback/available?url=" + orig +
                                      "&timestamp=" + era_when, &js))
                continue;
              json::value v;
              if (!json::parse(std::string(js.begin(), js.end()), &v)) continue;
              const json::value& c = v["archived_snapshots"]["closest"];
              if (c["available"].as_bool() && c["status"].as_string() == "200")
                consider(c["timestamp"].as_string(), "https://" + orig);
            }
          }
          return !url->empty();
        };
        auto fetch_copy = [&](const std::string& url, const std::string& ts, const char* what) {
          if (!http_get_bytes(url, &img_bytes) || img_bytes.size() < 1000) {
            img_bytes.clear();
            return false;
          }
          log_line(("cover_art: " + std::string(what) + " from " + ts.substr(0, 8) +
                    " for the older version " + job.game_name + " (built " + era_when + ")")
                       .c_str());
          return true;
        };
        // The 600x900 cover from closest to the build date; if the archive's
        // nearest cover is much further away than its nearest banner (a
        // build from before Steam had covers, 2019, or one the archive
        // missed), the banner of that day, made into a portrait card.
        std::string p_url, p_ts, h_url, h_ts;
        const bool have_p = find_copy("library_600x900", &p_url, &p_ts);
        const bool have_h = find_copy("header", &h_url, &h_ts);
        const bool use_poster =
            have_p && (!have_h || day_dist(p_ts) <= day_dist(h_ts) + 180.0);
        if (use_poster) got_poster = fetch_copy(p_url, p_ts, "600x900 cover");
        if (img_bytes.empty() && have_h) fetch_copy(h_url, h_ts, "banner");
        if (img_bytes.empty() && have_p && !use_poster)
          got_poster = fetch_copy(p_url, p_ts, "600x900 cover");
      }
      // a) Steam's own 600x900 poster
      for (size_t i = 0; img_bytes.empty() && i < poster_urls; ++i) {
        if (http_get_bytes(urls[i], &img_bytes)) {
          got_poster = true;
          break;
        }
        img_bytes.clear();
      }
      // b) SteamGridDB 600x900 grid (by Steam app id, or by title)
      if (img_bytes.empty() && !sgdb_key.empty()) {
        const uint32_t gid = resolved_id ? 0 : sgdb_game();
        if (resolved_id || gid) {
          const std::string u = sgdb_first_url(sgdb_art_url("grids", gid, resolved_id), sgdb_key);
          if (!u.empty() && http_get_bytes(u, &img_bytes)) {
            got_poster = true;
            log_line(("cover_art: SteamGridDB poster for " + job.game_name).c_str());
          } else {
            img_bytes.clear();
          }
        }
      }
      // b2) a demo has no poster of its own: its full game's (FlatOut Demo ->
      //     FlatOut), from Steam, then SteamGridDB
      if (img_bytes.empty() && resolved_id > 0) {
        query_appdetails();
        if (ad_fullgame && ad_fullgame != resolved_id) {
          const std::string fid = std::to_string(ad_fullgame);
          for (const char* file : {"library_600x900_2x.jpg", "library_600x900.jpg"}) {
            if (http_get_bytes("https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/" +
                                   fid + "/" + file, &img_bytes)) {
              got_poster = true;
              break;
            }
            img_bytes.clear();
          }
          if (img_bytes.empty() && !sgdb_key.empty()) {
            const std::string u = sgdb_first_url(sgdb_art_url("grids", 0, ad_fullgame), sgdb_key);
            if (!u.empty() && http_get_bytes(u, &img_bytes)) got_poster = true;
            else img_bytes.clear();
          }
          if (got_poster)
            log_line(("cover_art: poster for " + job.game_name + " from its full game (appid=" +
                      fid + ")").c_str());
        }
      }
      // b3) SteamGridDB by title, when the app id had no grid
      if (img_bytes.empty() && resolved_id > 0 && !sgdb_key.empty()) {
        std::string title = parse_game_version(job.game_name).base;
        for (const char* tail : {" Demo", " demo", " (Demo)"}) {  // FlatOut Demo -> FlatOut
          const size_t n = strlen(tail);
          if (title.size() > n && title.compare(title.size() - n, n, tail) == 0)
            title.resize(title.size() - n);
        }
        if (const uint32_t gid = sgdb_find_game(title, job.platform, sgdb_key)) {
          const std::string u = sgdb_first_url(sgdb_art_url("grids", gid, 0), sgdb_key);
          if (!u.empty() && http_get_bytes(u, &img_bytes)) {
            got_poster = true;
            log_line(("cover_art: SteamGridDB poster (by title) for " + job.game_name).c_str());
          } else {
            img_bytes.clear();
          }
        }
      }
      // c) wide capsule / header
      for (size_t i = poster_urls; img_bytes.empty() && i < urls.size(); ++i) {
        if (!http_get_bytes(urls[i], &img_bytes)) img_bytes.clear();
      }
      if (img_bytes.empty() && resolved_id > 0) {
        query_appdetails();
        if (!ad_header.empty()) http_get_bytes(ad_header, &img_bytes);
      }
      // Nothing online (offline console, non-Steam title): old art if any.
      if (img_bytes.empty()) try_load_legacy_cover(job.game_name, job.game_dir);
      if (!img_bytes.empty()) {
        std::string save_path;
        {
          std::lock_guard<std::mutex> lk(g_mu);
          if (!g_covers_dir.empty()) {
            // Only a real poster is cached as _poster: a wide fallback goes
            // to the legacy name so the next boot tries for a poster again.
            save_path = g_covers_dir + "\\" + sanitize_key(job.game_name) +
                        (got_poster ? "_poster.jpg" : ".jpg");
          }
        }
        if (!save_path.empty()) {
          FILE* f = fopen(save_path.c_str(), "wb");
          if (f) {
            fwrite(img_bytes.data(), 1, img_bytes.size(), f);
            fclose(f);
          }
        }
        store_decoded_cover(job.game_name, img_bytes.data(), img_bytes.size(),
                            save_path);
        if (era_pending) {  // looked up once; the cached art is the era's (or today's)
          if (FILE* mf = fopen(era_marker.c_str(), "wb")) {
            fprintf(mf, "%s\n", era_when.c_str());
            fclose(mf);
          }
        }
        char msg[192];
        snprintf(msg, sizeof(msg),
                 "cover_art: fetched %s %s (appid=%u, %zu bytes)",
                 got_poster ? "poster" : "wide card", job.game_name.c_str(),
                 resolved_id, img_bytes.size());
        log_line(msg);
      }
    }

    // 1b) Square Library tile from SteamGridDB (by Steam app id or by title).
    if (want_square) {
      const uint32_t gid = resolved_id ? 0 : sgdb_game();
      if (resolved_id || gid) {
        const std::string u = sgdb_first_url(sgdb_square_url(gid, resolved_id), sgdb_key);
        std::vector<uint8_t> sq;
        if (!u.empty() && http_get_bytes(u, &sq)) {
          const bool png = sq.size() > 4 && sq[0] == 0x89 && sq[1] == 'P';
          std::string save_path;
          {
            std::lock_guard<std::mutex> lk(g_mu);
            if (!g_covers_dir.empty())
              save_path = g_covers_dir + "\\" + sanitize_key(job.game_name) +
                          (png ? "_square.png" : "_square.jpg");
          }
          if (!save_path.empty()) {
            if (FILE* f = fopen(save_path.c_str(), "wb")) {
              fwrite(sq.data(), 1, sq.size(), f);
              fclose(f);
            }
          }
          store_decoded_square(job.game_name, sq.data(), sq.size(), save_path);
          log_line(("cover_art: SteamGridDB square tile for " + job.game_name).c_str());
        }
      }
    }

    // 1c) 460x215 Steam header (Library grid): Steam's header.jpg, then a
    //     SteamGridDB 460x215 / 920x430 grid.
    if (want_header) {
      std::vector<uint8_t> hb;
      // An older build of a Steam game (a depot/manifest download, an old
      // branch: .tiramisu\build_date.txt or steam_branch.txt) gets the banner
      // Steam showed at that build's date: the Internet Archive's newest copy
      // of its header.jpg saved on or before the date (any Steam image host,
      // including the hashed store_item_assets paths Steam has used since
      // 2024), else the copy closest to it. Session 0.0.0.1 -> its 2019
      // banner, 1.0 -> the 2022 one; Wreckfest 2 early access -> its first.
      if (resolved_id > 0 && old_version && !era_when.empty()) {
        std::vector<uint8_t> got;
        const std::string ts_url = archived_header_url(resolved_id, era_when);
        if (!ts_url.empty() && http_get_bytes(ts_url, &got) && got.size() > 1000) {
          hb.swap(got);
          log_line(("cover_art: banner of " + era_when + " for the older build " + job.game_name +
                    " <- " + ts_url).c_str());
        }
      }
      if (hb.empty() && resolved_id > 0) {
        const std::string id_s = std::to_string(resolved_id);
        for (const std::string& u :
             {"https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/" + id_s +
                  "/header.jpg",
              "https://cdn.akamai.steamstatic.com/steam/apps/" + id_s + "/header.jpg"}) {
          if (http_get_bytes(u, &hb)) break;
          hb.clear();
        }
      }
      // a GOG game: its 460x215 / 920x430 SteamGridDB banner by GOG product id,
      // then GOG's own store banner (796x364, the same shape)
      if (hb.empty() && gog_id) {
        if (!sgdb_key.empty()) {
          const std::string u = sgdb_first_url(sgdb_header_url_gog(gog_id), sgdb_key);
          if (u.empty() || !http_get_bytes(u, &hb)) hb.clear();
          else log_line(("cover_art: SteamGridDB banner by GOG id " + std::to_string(gog_id) +
                         " for " + job.game_name).c_str());
        }
        if (hb.empty()) {
          const std::string tile = gog_banner_url(gog_id);
          if (!tile.empty() && http_get_bytes(tile, &hb))
            log_line(("cover_art: GOG store banner for " + job.game_name).c_str());
          else
            hb.clear();
        }
      }
      if (hb.empty() && !sgdb_key.empty()) {
        const uint32_t gid = resolved_id ? 0 : sgdb_game();
        if (resolved_id || gid) {
          const std::string u = sgdb_first_url(sgdb_header_url(gid, resolved_id), sgdb_key);
          if (u.empty() || !http_get_bytes(u, &hb)) hb.clear();
        }
      }
      if (!hb.empty()) {
        const bool png = hb.size() > 4 && hb[0] == 0x89 && hb[1] == 'P';
        std::string save_path;
        {
          std::lock_guard<std::mutex> lk(g_mu);
          if (!g_covers_dir.empty())
            save_path = g_covers_dir + "\\" + sanitize_key(job.game_name) +
                        (png ? "_header.png" : "_header.jpg");
        }
        if (!save_path.empty()) {
          if (FILE* f = fopen(save_path.c_str(), "wb")) {
            fwrite(hb.data(), 1, hb.size(), f);
            fclose(f);
          }
        }
        store_decoded_header(job.game_name, hb.data(), hb.size(), save_path);
        if (!header_marker.empty()) {
          std::ofstream hm(header_marker, std::ios::trunc);
          hm << header_era_now << '\n';
        }
        log_line(("cover_art: 460x215 header for " + job.game_name).c_str());
      }
    }

    // 2) Ultra-HD Hero Banner art (1920x620 library_hero.jpg -> SteamGridDB
    //    hero -> 1920x1080 screenshot -> page_bg_raw)
    if (!have_hero && (resolved_id > 0 || !sgdb_key.empty())) {
      const std::string id_s = std::to_string(resolved_id);
      std::vector<std::string> hurls;
      if (resolved_id > 0) {
        hurls = {
            "https://shared.fastly.steamstatic.com/store_item_assets/steam/apps/" +
                id_s + "/library_hero.jpg",
            "https://cdn.akamai.steamstatic.com/steam/apps/" + id_s +
                "/library_hero.jpg",
        };
      }
      std::vector<uint8_t> hero_bytes;
      for (const auto& u : hurls) {
        if (http_get_bytes(u, &hero_bytes)) break;
        hero_bytes.clear();
      }
      if (hero_bytes.empty() && !sgdb_key.empty()) {
        const uint32_t gid = resolved_id ? 0 : sgdb_game();
        if (resolved_id || gid) {
          const std::string u = sgdb_first_url(sgdb_art_url("heroes", gid, resolved_id), sgdb_key);
          if (u.empty() || !http_get_bytes(u, &hero_bytes)) hero_bytes.clear();
        }
      }
      if (hero_bytes.empty() && resolved_id > 0) {
        query_appdetails();
        if (!ad_ss0.empty()) http_get_bytes(ad_ss0, &hero_bytes);
        if (hero_bytes.empty() && !ad_bg_raw.empty())
          http_get_bytes(ad_bg_raw, &hero_bytes);
        if (hero_bytes.empty() && !ad_header.empty())
          http_get_bytes(ad_header, &hero_bytes);
      }
      if (!hero_bytes.empty()) {
        std::string save_path;
        {
          std::lock_guard<std::mutex> lk(g_mu);
          if (!g_covers_dir.empty()) {
            save_path = g_covers_dir + "\\" + sanitize_key(job.game_name) + "_hero.jpg";
          }
        }
        if (!save_path.empty()) {
          FILE* f = fopen(save_path.c_str(), "wb");
          if (f) {
            fwrite(hero_bytes.data(), 1, hero_bytes.size(), f);
            fclose(f);
          }
        }
        store_decoded_hero(job.game_name, hero_bytes.data(), hero_bytes.size(),
                           save_path);
        char msg[192];
        snprintf(msg, sizeof(msg),
                 "cover_art: fetched HD hero %s (appid=%u, %zu bytes)",
                 job.game_name.c_str(), resolved_id, hero_bytes.size());
        log_line(msg);
      }
    }
  }
}

} // namespace

// For exe_icon.cpp (PNG-compressed icon images).
bool cover_art_decode_image(const uint8_t* d, size_t n, std::vector<uint8_t>* out,
                            unsigned* w, unsigned* h) {
  return decode_to_bgra(d, n, out, w, h);
}

void cover_art_reset_queue() {
  std::lock_guard<std::mutex> lk(g_mu);
  g_queued.clear();
  g_cache.clear();
  g_hero_cache.clear();
  g_square_cache.clear();
  g_header_cache.clear();
}

void cover_art_init(const std::string& state_dir) {
  std::lock_guard<std::mutex> lk(g_mu);
  g_covers_dir = state_dir + "\\covers";
  CreateDirectoryA(g_covers_dir.c_str(), nullptr);
}

void cover_art_request(const std::string& game_name,
                       const std::string& game_dir, uint32_t steam_appid,
                       const std::string& platform) {
  if (game_name.empty()) return;
  const std::string key = lower_key(game_name);
  {
    std::lock_guard<std::mutex> lk(g_mu);
    auto it = g_cache.find(key);
    auto hit = g_hero_cache.find(key);
    auto sit = g_square_cache.find(key);
    const bool square_done = (sit != g_square_cache.end() && !sit->second.bgra.empty()) ||
                             settings_get().steamgriddb_api_key.empty();
    auto hdr = g_header_cache.find(key);
    const bool header_done = hdr != g_header_cache.end() && !hdr->second.bgra.empty();
    if (it != g_cache.end() && !it->second.bgra.empty() &&
        hit != g_hero_cache.end() && !hit->second.bgra.empty() && square_done && header_done)
      return;
    if (g_queued.count(key)) return;
    g_queued.insert(key);
  }
  // Fast synchronous disk check for both card & HD hero
  const bool local_cov = try_load_local_cover(game_name, game_dir);
  const bool local_hero = try_load_local_hero(game_name, game_dir);
  const bool local_square = try_load_local_square(game_name, game_dir) ||
                            settings_get().steamgriddb_api_key.empty();
  const bool local_header = try_load_local_header(game_name, game_dir);
  if (local_cov && local_hero && local_square && local_header) return;

  {
    std::lock_guard<std::mutex> lk(g_mu);
    g_jobs.push_back({game_name, game_dir, steam_appid, platform});
  }
  if (!g_worker_started.exchange(true)) {
    std::thread(cover_worker_loop).detach();
  }
}

bool cover_art_save_bytes(const std::string& game_name, const uint8_t* data,
                          size_t len) {
  if (game_name.empty() || !data || len < 16) return false;
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  if (!decode_to_bgra(data, len, &bgra, &w, &h)) return false;
  const bool real_poster = (uint64_t)h * 5 >= (uint64_t)w * 6;
  portrait_from_wide(&bgra, &w, &h);

  std::string save_path;
  {
    std::lock_guard<std::mutex> lk(g_mu);
    if (!g_covers_dir.empty()) {
      const bool is_png = (len >= 4 && data[0] == 0x89 && data[1] == 'P');
      save_path = g_covers_dir + "\\" + sanitize_key(game_name) +
                  (is_png ? "_custom.png" : "_custom.jpg");
    }
  }
  if (!save_path.empty()) {
    FILE* f = fopen(save_path.c_str(), "wb");
    if (f) {
      fwrite(data, 1, len, f);
      fclose(f);
    }
  }
  {
    std::lock_guard<std::mutex> lk(g_mu);
    auto& e = g_cache[lower_key(game_name)];
    e.bgra = std::move(bgra);
    e.w = w;
    e.h = h;
    e.real_poster = real_poster;
    e.version++;
    if (!save_path.empty()) e.disk_path = save_path;
  }
  return true;
}

// A cover from a link the user pasted on the web page (any image URL: a
// SteamDB asset, Steam's CDN, SteamGridDB...). Downloaded here, then saved
// exactly like an uploaded cover.
bool cover_art_save_from_url(const std::string& game_name, const std::string& url,
                             std::string* err) {
  if (url.rfind("https://", 0) != 0 && url.rfind("http://", 0) != 0) {
    if (err) *err = "the link must start with https://";
    return false;
  }
  if (url.size() > 2048 || url.find_first_of(" \r\n\t") != std::string::npos) {
    if (err) *err = "that does not look like a link";
    return false;
  }
  std::vector<uint8_t> bytes;
  if (!http_get_bytes(url, &bytes) || bytes.empty()) {
    if (err) *err = "could not download that link";
    return false;
  }
  if (bytes.size() > 16u * 1024 * 1024) {
    if (err) *err = "that image is over 16 MB";
    return false;
  }
  if (!cover_art_save_bytes(game_name, bytes.data(), bytes.size())) {
    if (err) *err = "the link is not a JPEG or PNG image (copy the image's own address)";
    return false;
  }
  log_line(("cover_art: cover for " + game_name + " set from a pasted link").c_str());
  return true;
}

bool cover_art_get_bgra(const std::string& game_name,
                        std::vector<uint8_t>* out_bgra, unsigned* out_w,
                        unsigned* out_h, uint64_t* out_version) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_cache.find(lower_key(game_name));
  if (it == g_cache.end() || it->second.bgra.empty()) return false;
  if (out_version) *out_version = it->second.version;
  if (out_w) *out_w = it->second.w;
  if (out_h) *out_h = it->second.h;
  if (out_bgra) *out_bgra = it->second.bgra;
  return true;
}

bool cover_art_get_hero_bgra(const std::string& game_name,
                             std::vector<uint8_t>* out_bgra, unsigned* out_w,
                             unsigned* out_h, uint64_t* out_version) {
  std::lock_guard<std::mutex> lk(g_mu);
  const std::string key = lower_key(game_name);
  auto hit = g_hero_cache.find(key);
  if (hit != g_hero_cache.end() && !hit->second.bgra.empty()) {
    if (out_version) *out_version = hit->second.version;
    if (out_w) *out_w = hit->second.w;
    if (out_h) *out_h = hit->second.h;
    if (out_bgra) *out_bgra = hit->second.bgra;
    return true;
  }
  auto it = g_cache.find(key);
  if (it == g_cache.end() || it->second.bgra.empty()) return false;
  if (out_version) *out_version = it->second.version;
  if (out_w) *out_w = it->second.w;
  if (out_h) *out_h = it->second.h;
  if (out_bgra) *out_bgra = it->second.bgra;
  return true;
}

bool cover_art_get_header_bgra(const std::string& game_name,
                               std::vector<uint8_t>* out_bgra, unsigned* out_w,
                               unsigned* out_h, uint64_t* out_version) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_header_cache.find(lower_key(game_name));
  if (it == g_header_cache.end() || it->second.bgra.empty()) return false;
  if (out_version) *out_version = it->second.version;
  if (out_w) *out_w = it->second.w;
  if (out_h) *out_h = it->second.h;
  if (out_bgra) *out_bgra = it->second.bgra;
  return true;
}

bool cover_art_get_square_bgra(const std::string& game_name,
                               std::vector<uint8_t>* out_bgra, unsigned* out_w,
                               unsigned* out_h, uint64_t* out_version) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_square_cache.find(lower_key(game_name));
  if (it == g_square_cache.end() || it->second.bgra.empty()) return false;
  if (out_version) *out_version = it->second.version;
  if (out_w) *out_w = it->second.w;
  if (out_h) *out_h = it->second.h;
  if (out_bgra) *out_bgra = it->second.bgra;
  return true;
}

int cover_art_release_date(const std::string& game_name) {
  return known_release_date(game_name);
}

bool cover_art_has_poster(const std::string& game_name) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_cache.find(lower_key(game_name));
  return it != g_cache.end() && !it->second.bgra.empty() && it->second.real_poster;
}

std::string cover_art_disk_path(const std::string& game_name) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_cache.find(lower_key(game_name));
  if (it != g_cache.end() && !it->second.disk_path.empty()) {
    return it->second.disk_path;
  }
  if (!g_covers_dir.empty()) {
    const std::string base = g_covers_dir + "\\" + sanitize_key(game_name);
    for (const char* suffix : {"_custom.jpg", "_custom.png", "_poster.jpg",
                               ".jpg", ".png"}) {
      const std::string p = base + suffix;
      if (FILE* f = fopen(p.c_str(), "rb")) { fclose(f); return p; }
    }
  }
  return {};
}

// ---- The game's own exe icon (Library tab tiles) ----
namespace {
std::unordered_map<std::string, cover_entry> g_icon_cache;
std::deque<std::pair<std::string, std::string>> g_icon_jobs;  // name, exe path
std::unordered_map<std::string, std::string> g_icon_done;     // key -> exe path read
bool g_icon_worker = false;

void icon_worker() {
  while (true) {
    std::pair<std::string, std::string> job;
    {
      std::lock_guard<std::mutex> lk(g_mu);
      if (g_icon_jobs.empty()) {
        g_icon_worker = false;
        return;
      }
      job = std::move(g_icon_jobs.front());
      g_icon_jobs.pop_front();
    }
    std::vector<uint8_t> bgra;
    unsigned w = 0, h = 0;
    if (!exe_icon_bgra(job.second, &bgra, &w, &h)) continue;
    std::lock_guard<std::mutex> lk(g_mu);
    auto& e = g_icon_cache[lower_key(job.first)];
    e.bgra = std::move(bgra);
    e.w = w;
    e.h = h;
    e.version++;
  }
}
}  // namespace

void cover_art_request_icon(const std::string& game_name, const std::string& exe_path) {
  if (game_name.empty() || exe_path.empty()) return;
  std::lock_guard<std::mutex> lk(g_mu);
  std::string& done = g_icon_done[lower_key(game_name)];
  if (done == exe_path) return;  // already read (or queued) for this exe
  done = exe_path;
  g_icon_jobs.emplace_back(game_name, exe_path);
  if (!g_icon_worker) {
    g_icon_worker = true;
    std::thread(icon_worker).detach();
  }
}

bool cover_art_get_icon_bgra(const std::string& game_name, std::vector<uint8_t>* out_bgra,
                             unsigned* out_w, unsigned* out_h, uint64_t* out_version) {
  std::lock_guard<std::mutex> lk(g_mu);
  auto it = g_icon_cache.find(lower_key(game_name));
  if (it == g_icon_cache.end() || it->second.bgra.empty()) return false;
  if (out_version) *out_version = it->second.version;
  if (out_w) *out_w = it->second.w;
  if (out_h) *out_h = it->second.h;
  if (out_bgra) *out_bgra = it->second.bgra;
  return true;
}

} // namespace longan
