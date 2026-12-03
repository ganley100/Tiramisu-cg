// tiramisu/src/host/gog_content.h
// GOG: account sign-in, library and the Galaxy "content system" (generation
// 2) that installs a game file by file. Pure (no Windows, no network): the
// client (gog_client.cpp) fetches, this parses and plans. Gate:
// tests/test_gog.cpp, run against real content-system manifests.
//
// Install path, as GOG Galaxy and open-source clients (Heroic / gogdl,
// lgogdownloader) do it:
//   1. builds  GET content-system.gog.com/products/<id>/os/windows/builds?generation=2
//              -> newest build's "link" (a zlib-compressed JSON manifest)
//   2. build manifest: installDirectory, depots[] {manifest, languages,
//              productId, size}, dependencies[] (e.g. "DOSBox074_2CS")
//   3. depot manifest (cdn .../content-system/v2/meta/aa/bb/<hash>, zlib
//              JSON): items[] DepotFile {path, flags, chunks[] {md5,
//              compressedMd5, size, compressedSize}} or sfcRef {offset,size}
//              into the depot's smallFilesContainer
//   4. secure link GET content-system.gog.com/products/<id>/secure_link
//              ?generation=2&_version=2&path=/ (signed in) -> url_format +
//              parameters; each chunk is <path>/aa/bb/<compressedMd5>,
//              zlib-compressed.
//   5. goggame-<id>.info in the installed files: playTasks[] -> the exe to
//              launch, its arguments and working directory.
#ifndef TIRAMISU_GOG_CONTENT_H
#define TIRAMISU_GOG_CONTENT_H

#include "mini_json.h"

#include <cstdint>
#include <algorithm>
#include <cstdlib>
#include <string>
#include <vector>

namespace longan {
namespace gog {

// The public GOG Galaxy client id/secret every open-source GOG client uses for
// the account login (the same values GOG's own Galaxy client ships).
constexpr const char* kClientId = "46899977096215655";
constexpr const char* kClientSecret =
    "9d85c43b1482497dbbce61f6e4aa173a433796eeae2ca8c5f6129f2dc4de46d9";
constexpr const char* kRedirect = "https://embed.gog.com/on_login_success?origin=client";
constexpr const char* kRedirectEnc =
    "https%3A%2F%2Fembed.gog.com%2Fon_login_success%3Forigin%3Dclient";

// Page the user opens (phone / PC) to sign in.
inline std::string login_url() {
  return std::string("https://login.gog.com/auth?client_id=") + kClientId +
         "&redirect_uri=" + kRedirectEnc + "&response_type=code&layout=client2";
}
inline std::string token_url_for_code(const std::string& code) {
  return std::string("https://auth.gog.com/token?client_id=") + kClientId +
         "&client_secret=" + kClientSecret + "&grant_type=authorization_code&code=" + code +
         "&redirect_uri=" + kRedirectEnc;
}
inline std::string token_url_for_refresh(const std::string& refresh_token) {
  return std::string("https://auth.gog.com/token?client_id=") + kClientId +
         "&client_secret=" + kClientSecret + "&grant_type=refresh_token&refresh_token=" +
         refresh_token;
}

// The code from what the user pasted: the whole on_login_success address
// ("...?origin=client&code=XYZ") or the bare code. "" when none is found.
inline std::string extract_login_code(std::string s) {
  while (!s.empty() && (s.back() == ' ' || s.back() == '\n' || s.back() == '\r')) s.pop_back();
  size_t b = 0;
  while (b < s.size() && s[b] == ' ') ++b;
  s = s.substr(b);
  const size_t at = s.find("code=");
  std::string code = at == std::string::npos ? s : s.substr(at + 5);
  const size_t amp = code.find_first_of("&# ");
  if (amp != std::string::npos) code = code.substr(0, amp);
  for (char c : code)
    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
          c == '-' || c == '_' || c == '.'))
      return "";
  return code.size() >= 8 ? code : "";
}

struct token {
  std::string access, refresh, user_id;
  uint64_t expires_in = 0;
};
inline bool parse_token(const std::string& text, token* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  out->access = v["access_token"].as_string();
  out->refresh = v["refresh_token"].as_string();
  out->user_id = v["user_id"].as_string();
  out->expires_in = v["expires_in"].as_u64(3600);
  return !out->access.empty() && !out->refresh.empty();
}

// ---- library: embed.gog.com/account/getFilteredProducts?mediaType=1&page=N
struct product {
  uint64_t id = 0;
  std::string title;
  std::string image;  // https://images.gog-statics.com/<hash> (add a suffix + ".jpg")
  bool windows = false;
};
inline std::string library_url(int page) {
  return "https://embed.gog.com/account/getFilteredProducts?mediaType=1&sortBy=title&page=" +
         std::to_string(page);
}
inline bool parse_library_page(const std::string& text, std::vector<product>* out,
                               int* total_pages) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  if (total_pages) *total_pages = (int)v["totalPages"].as_u64(1);
  const json::value& ps = v["products"];
  for (size_t i = 0; i < ps.size(); ++i) {
    const json::value& p = ps[i];
    product g;
    g.id = p["id"].as_u64();
    g.title = p["title"].as_string();
    std::string img = p["image"].as_string();
    if (img.rfind("//", 0) == 0) img = "https:" + img;
    g.image = img;
    g.windows = p["worksOn"]["Windows"].as_bool(true);
    if (g.id && !g.title.empty()) out->push_back(g);
  }
  return true;
}

// ---- builds / manifests ----
inline std::string builds_url(uint64_t product_id) {
  return "https://content-system.gog.com/products/" + std::to_string(product_id) +
         "/os/windows/builds?generation=2";
}
inline std::string secure_link_url(uint64_t product_id) {
  return "https://content-system.gog.com/products/" + std::to_string(product_id) +
         "/secure_link?generation=2&_version=2&path=/";
}
// GOG's "galaxy path": aa/bb/<hash>
inline std::string galaxy_path(const std::string& hash) {
  if (hash.size() < 4) return hash;
  return hash.substr(0, 2) + "/" + hash.substr(2, 2) + "/" + hash;
}
inline std::string meta_url(const std::string& hash) {
  return "https://gog-cdn-fastly.gog.com/content-system/v2/meta/" + galaxy_path(hash);
}

struct build_ref {
  std::string link;     // manifest URL
  std::string build_id;
  std::string version;
  int generation = 0;
};
// The newest public generation-2 build (GOG lists newest first).
inline bool pick_build(const std::string& text, build_ref* out, bool* only_gen1 = nullptr) {
  json::value v;
  if (only_gen1) *only_gen1 = false;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  const json::value& items = v["items"];
  bool any = false;
  for (size_t i = 0; i < items.size(); ++i) {
    const json::value& b = items[i];
    any = true;
    if (b["generation"].as_u64() != 2) continue;
    out->link = b["link"].as_string();
    out->build_id = b["build_id"].as_string();
    out->version = b["version_name"].as_string();
    out->generation = 2;
    return !out->link.empty();
  }
  if (only_gen1) *only_gen1 = any;
  return false;
}

// Every public generation-2 build, newest first (GOG's "versions" of a game).
struct build_entry {
  std::string link, build_id, version, date;  // date: "YYYY-MM-DD"
};
inline std::vector<build_entry> parse_builds(const std::string& text) {
  std::vector<build_entry> out;
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return out;
  const json::value& items = v["items"];
  for (size_t i = 0; i < items.size(); ++i) {
    const json::value& b = items[i];
    if (b["generation"].as_u64() != 2 || b["link"].as_string().empty()) continue;
    if (b.has("public") && !b["public"].as_bool()) continue;
    build_entry e;
    e.link = b["link"].as_string();
    e.build_id = b["build_id"].as_string();
    e.version = b["version_name"].as_string();
    e.date = b["date_published"].as_string().substr(0, 10);
    out.push_back(e);
  }
  return out;
}

// Product ids the account owns, games and DLC alike:
// embed.gog.com/user/data/games -> {"owned":[id,...]}
inline std::string owned_url() { return "https://embed.gog.com/user/data/games"; }
inline bool parse_owned(const std::string& text, std::vector<uint64_t>* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  const json::value& o = v["owned"];
  for (size_t i = 0; i < o.size(); ++i)
    if (const uint64_t id = o[i].as_u64()) out->push_back(id);
  return true;
}

struct depot_ref {
  std::string manifest;
  std::vector<std::string> languages;
  uint64_t product_id = 0;
  uint64_t size = 0, compressed_size = 0;
  bool gog_depot = false;  // Galaxy support files (goggame-<id>.info ...)
};
struct build_manifest {
  uint64_t base_product = 0;
  std::string install_dir;
  std::vector<depot_ref> depots;
  std::vector<std::string> dependencies;
  std::string title;  // products[base].name
  // every product in the build: the base game and its add-ons (DLC, mods
  // GOG ships with it such as Deus Ex Revision), {id, name}
  std::vector<std::pair<uint64_t, std::string>> products;
};
inline bool parse_build_manifest(const std::string& text, build_manifest* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  out->base_product = v["baseProductId"].as_u64();
  out->install_dir = v["installDirectory"].as_string();
  const json::value& ds = v["depots"];
  for (size_t i = 0; i < ds.size(); ++i) {
    depot_ref d;
    d.manifest = ds[i]["manifest"].as_string();
    d.product_id = ds[i]["productId"].as_u64();
    d.size = ds[i]["size"].as_u64();
    d.compressed_size = ds[i]["compressedSize"].as_u64();
    d.gog_depot = ds[i]["isGogDepot"].as_bool();
    const json::value& ls = ds[i]["languages"];
    for (size_t k = 0; k < ls.size(); ++k) d.languages.push_back(ls[k].as_string());
    if (!d.manifest.empty()) out->depots.push_back(d);
  }
  const json::value& deps = v["dependencies"];
  for (size_t i = 0; i < deps.size(); ++i) out->dependencies.push_back(deps[i].as_string());
  const json::value& ps = v["products"];
  for (size_t i = 0; i < ps.size(); ++i) {
    const uint64_t pid = ps[i]["productId"].as_u64();
    if (pid == out->base_product) out->title = ps[i]["name"].as_string();
    if (pid) out->products.push_back({pid, ps[i]["name"].as_string()});
  }
  return out->base_product != 0 && !out->depots.empty();
}

// Depots to install: the base game's (DLC needs ownership checks; not yet),
// language-neutral ("*") or English; if a game has no English depot at all,
// its first language.
inline std::vector<depot_ref> select_depots(const build_manifest& m, uint64_t addon = 0) {
  auto wanted = [&](uint64_t pid) { return pid == m.base_product || (addon && pid == addon); };
  auto english = [](const std::string& l) {
    return l == "*" || l == "en" || l.rfind("en-", 0) == 0 || l == "English";
  };
  std::vector<depot_ref> out;
  bool any_en = false;
  for (const auto& d : m.depots) {
    if (!wanted(d.product_id)) continue;
    for (const auto& l : d.languages)
      if (english(l) && l != "*") any_en = true;
  }
  std::string fallback;
  for (const auto& d : m.depots) {
    if (!wanted(d.product_id)) continue;
    bool ok = d.languages.empty();
    for (const auto& l : d.languages) {
      if (l == "*" || (any_en && english(l))) ok = true;
      if (!any_en && l != "*") {
        if (fallback.empty()) fallback = l;
        if (l == fallback) ok = true;
      }
    }
    if (ok) out.push_back(d);
  }
  return out;
}

struct chunk {
  std::string md5, compressed_md5;
  uint64_t size = 0, compressed_size = 0;
};
struct depot_file {
  std::string path;  // relative, '\\' separated
  std::vector<chunk> chunks;
  bool executable = false;
  bool in_sfc = false;  // a slice of the small-files container
  uint64_t sfc_offset = 0, sfc_size = 0;
  bool directory = false;
};
struct depot_manifest {
  std::vector<depot_file> files;
  std::vector<chunk> sfc_chunks;  // smallFilesContainer
  uint64_t total_size = 0;
};

// Relative install path; refuses absolute paths and ".." (a manifest must
// never write outside the game folder).
inline bool safe_rel_path(const std::string& in, std::string* out) {
  std::string p;
  for (char c : in) p.push_back(c == '/' ? '\\' : c);
  while (!p.empty() && p[0] == '\\') p.erase(0, 1);
  if (p.empty() || p.find(':') != std::string::npos) return false;
  size_t s = 0;
  while (true) {
    const size_t e = p.find('\\', s);
    const std::string part = p.substr(s, e == std::string::npos ? std::string::npos : e - s);
    if (part == ".." || part == ".") return false;
    if (e == std::string::npos) break;
    s = e + 1;
  }
  *out = p;
  return true;
}

inline bool parse_depot_manifest(const std::string& text, depot_manifest* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  const json::value& d = v["depot"];
  const json::value& items = d["items"];
  auto read_chunks = [](const json::value& cs, std::vector<chunk>* to) {
    for (size_t k = 0; k < cs.size(); ++k) {
      chunk c;
      c.md5 = cs[k]["md5"].as_string();
      c.compressed_md5 = cs[k]["compressedMd5"].as_string();
      c.size = cs[k]["size"].as_u64();
      c.compressed_size = cs[k]["compressedSize"].as_u64();
      to->push_back(c);
    }
  };
  for (size_t i = 0; i < items.size(); ++i) {
    const json::value& it = items[i];
    const std::string type = it["type"].as_string();
    depot_file f;
    if (!safe_rel_path(it["path"].as_string(), &f.path)) continue;
    if (type == "DepotDirectory") {
      f.directory = true;
      out->files.push_back(f);
      continue;
    }
    if (type != "DepotFile") continue;  // DepotLink (symlinks): not on Windows installs
    const json::value& flags = it["flags"];
    for (size_t k = 0; k < flags.size(); ++k)
      if (flags[k].as_string() == "executable") f.executable = true;
    read_chunks(it["chunks"], &f.chunks);
    if (it.has("sfcRef")) {
      f.in_sfc = true;
      f.sfc_offset = it["sfcRef"]["offset"].as_u64();
      f.sfc_size = it["sfcRef"]["size"].as_u64();
      out->total_size += f.sfc_size;
    } else {
      for (const auto& c : f.chunks) out->total_size += c.size;
    }
    out->files.push_back(f);
  }
  if (d.has("smallFilesContainer")) read_chunks(d["smallFilesContainer"]["chunks"], &out->sfc_chunks);
  return true;
}

// ---- secure link: chunk URLs ----
struct cdn_link {
  std::string url_format;
  std::vector<std::pair<std::string, std::string>> params;
};
inline bool parse_secure_link(const std::string& text, cdn_link* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  const json::value& urls = v["urls"];
  for (size_t i = 0; i < urls.size(); ++i) {
    const json::value& u = urls[i];
    const json::value& gens = u["supports_generation"];
    bool gen2 = gens.size() == 0;
    for (size_t k = 0; k < gens.size(); ++k) gen2 |= gens[k].as_u64() == 2;
    if (!gen2 || u["url_format"].as_string().empty()) continue;
    out->url_format = u["url_format"].as_string();
    const json::value& ps = u["parameters"];
    for (const auto& kv : ps.obj) out->params.push_back({kv.first, kv.second.as_string()});
    return true;
  }
  return false;
}
// URL of one compressed chunk: url_format with its {parameters}, where
// {path} gets "/aa/bb/<compressedMd5>" appended.
inline std::string chunk_url(const cdn_link& link, const std::string& compressed_md5) {
  std::string u = link.url_format;
  for (const auto& kv : link.params) {
    std::string val = kv.second;
    if (kv.first == "path") {
      while (!val.empty() && val.back() == '/') val.pop_back();
      val += "/" + galaxy_path(compressed_md5);
    }
    const std::string key = "{" + kv.first + "}";
    for (size_t at = u.find(key); at != std::string::npos; at = u.find(key, at + val.size()))
      u.replace(at, key.size(), val);
  }
  return u;
}

// ---- offline installers (GOG's DRM-free setup_*.exe + setup_*-N.bin) ----
// api.gog.com/products/<id>?expand=downloads -> downloads.installers[], each
// {id, os, language, version, total_size, files:[{id, size, downlink}]};
// a file's downlink (signed in) answers {"downlink": <CDN url>, ...}.
inline std::string downloads_url(uint64_t product_id) {
  return "https://api.gog.com/products/" + std::to_string(product_id) + "?expand=downloads";
}
struct installer_file {
  std::string id, downlink;
  uint64_t size = 0;
};
struct offline_installer {
  std::string id, language, version;
  uint64_t total_size = 0;
  std::vector<installer_file> files;  // [0] the setup .exe, then its .bin parts in order
};
// The Windows installer in English (else the first Windows one).
inline bool pick_offline_installer(const std::string& text, offline_installer* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  const json::value& ins = v["downloads"]["installers"];
  const json::value* best = nullptr;
  for (size_t i = 0; i < ins.size(); ++i) {
    const json::value& x = ins[i];
    if (x["os"].as_string() != "windows" || x["files"].size() == 0) continue;
    if (!best || (x["language"].as_string() == "en" && (*best)["language"].as_string() != "en"))
      best = &x;
  }
  if (!best) return false;
  out->id = (*best)["id"].as_string();
  out->language = (*best)["language"].as_string();
  out->version = (*best)["version"].as_string();
  out->total_size = (*best)["total_size"].as_u64();
  const json::value& fs = (*best)["files"];
  for (size_t i = 0; i < fs.size(); ++i) {
    installer_file f;
    f.id = fs[i]["id"].as_string();
    f.size = fs[i]["size"].as_u64();
    f.downlink = fs[i]["downlink"].as_string();
    if (f.downlink.rfind("https://", 0) != 0) return false;
    out->files.push_back(f);
  }
  // GOG lists them as <lang>1installer0 (the .exe), <lang>1installer1... (the .bins)
  std::stable_sort(out->files.begin(), out->files.end(),
                   [](const installer_file& a, const installer_file& b) {
                     auto num = [](const std::string& s) {
                       size_t i = s.size();
                       while (i && s[i - 1] >= '0' && s[i - 1] <= '9') --i;
                       return atoi(s.c_str() + i);
                     };
                     return num(a.id) < num(b.id);
                   });
  return !out->files.empty();
}
inline std::string parse_downlink(const std::string& text) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return "";
  const std::string u = v["downlink"].as_string();
  return u.rfind("https://", 0) == 0 ? u : "";
}

// ---- launch info: goggame-<id>.info ----
struct play_task {
  std::string path, arguments, working_dir;
};
inline bool parse_goggame_info(const std::string& text, play_task* out) {
  json::value v;
  if (!json::parse(text, &v) || !v.is_object()) return false;
  const json::value& tasks = v["playTasks"];
  const json::value* best = nullptr;
  for (size_t i = 0; i < tasks.size(); ++i) {
    const json::value& t = tasks[i];
    if (t["type"].as_string() != "FileTask" && t["type"].as_string() != "") continue;
    if (t["category"].as_string() == "document" || t["category"].as_string() == "tool")
      continue;
    if (t["isPrimary"].as_bool() || !best) best = &t;
    if (t["isPrimary"].as_bool()) break;
  }
  if (!best) return false;
  std::string p;
  if (!safe_rel_path((*best)["path"].as_string(), &p)) return false;
  out->path = p;
  out->arguments = (*best)["arguments"].as_string();
  std::string wd;
  out->working_dir = safe_rel_path((*best)["workingDir"].as_string(), &wd) ? wd : "";
  return true;
}

}  // namespace gog
}  // namespace longan

#endif
