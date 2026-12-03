// tests/test_gog.cpp - gate for src/host/mini_json.h and src/host/gog_content.h
// Fixtures in tests/data/gog are real GOG content-system responses for The
// Ultimate DOOM (product 1435827232): builds list, build manifest, depot
// manifests (all decompressed), and its goggame-1435827232.info.
#include "../src/host/gog_content.h"

#include <cstdio>
#include <fstream>
#include <sstream>

static int g_fail = 0;
#define CHECK(cond, msg) do { \
    if (cond) { printf("  PASS %s\n", msg); } \
    else { printf("  FAIL %s\n", msg); ++g_fail; } \
} while (0)

using namespace longan;

static std::string slurp(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  std::stringstream ss;
  ss << f.rdbuf();
  return ss.str();
}

int main(int argc, char** argv) {
  const std::string dir = argc > 1 ? argv[1] : "tests/data/gog";
  printf("GOG content system test\n");

  // ---- JSON reader ----
  json::value v;
  CHECK(json::parse(R"({"a":[1,2.5,-3e2],"s":"x\u00e9\ud83d\ude00\n","t":true,"n":null,"o":{}})", &v) &&
            v["a"].size() == 3 && v["a"][1].as_double() == 2.5 && v["a"][2].as_double() == -300 &&
            v["s"].as_string() == "x\xC3\xA9\xF0\x9F\x98\x80\n" && v["t"].as_bool() &&
            v["n"].is_null() && v["o"].is_object() && v["missing"]["deep"].is_null(),
        "JSON: arrays, numbers, escapes, surrogate pairs, missing keys");
  CHECK(!json::parse("{\"a\":1,}", &v) && !json::parse("[1 2]", &v) && !json::parse("\"x", &v) &&
            !json::parse("{} x", &v),
        "JSON: malformed input is rejected");
  CHECK(json::parse(R"({"id":"52095434166158492","n":12})", &v) &&
            v["id"].as_u64() == 52095434166158492ull && v["n"].as_string() == "12",
        "JSON: ids as strings or numbers read either way");

  // ---- sign-in ----
  CHECK(gog::extract_login_code("https://embed.gog.com/on_login_success?origin=client&code=AbC-123_xyz.9") ==
            "AbC-123_xyz.9", "login: code from the pasted on_login_success address");
  CHECK(gog::extract_login_code("  AbCdEfGh123  \n") == "AbCdEfGh123", "login: a bare code");
  CHECK(gog::extract_login_code("https://evil/?code=<script>") == "", "login: junk is refused");
  CHECK(gog::login_url().find("client_id=46899977096215655") != std::string::npos &&
            gog::token_url_for_code("XYZ").find("grant_type=authorization_code&code=XYZ") !=
                std::string::npos,
        "login: auth and token URLs");
  gog::token t;
  CHECK(gog::parse_token(R"({"expires_in":3600,"scope":"","token_type":"bearer","access_token":"AAA","user_id":"4855","refresh_token":"RRR","session_id":"S"})", &t) &&
            t.access == "AAA" && t.refresh == "RRR" && t.user_id == "4855" && t.expires_in == 3600,
        "token response");

  // ---- library ----
  std::vector<gog::product> lib;
  int pages = 0;
  CHECK(gog::parse_library_page(R"({"page":1,"totalPages":2,"products":[{"id":1435827232,"title":"The Ultimate DOOM","image":"//images-1.gog-statics.com/abc","worksOn":{"Windows":true,"Mac":false}},{"id":5,"title":"Mac Only","image":"","worksOn":{"Windows":false}}]})", &lib, &pages) &&
            pages == 2 && lib.size() == 2 && lib[0].id == 1435827232ull &&
            lib[0].image == "https://images-1.gog-statics.com/abc" && lib[0].windows && !lib[1].windows,
        "library page: ids, titles, art, Windows support, page count");

  // ---- builds -> manifest -> depots (real data) ----
  gog::build_ref b;
  CHECK(gog::pick_build(slurp(dir + "/builds_1435827232.json"), &b) && b.generation == 2 &&
            b.link.find("5b88e380953d72f83a6d96d208dde6ad") != std::string::npos,
        "builds: the newest generation-2 build");
  gog::build_manifest m;
  CHECK(gog::parse_build_manifest(slurp(dir + "/build_manifest.json"), &m) &&
            m.base_product == 1435827232ull && m.install_dir == "DOOM" && m.depots.size() == 5 &&
            m.dependencies.size() == 1 && m.dependencies[0] == "DOSBox074_2CS" &&
            m.title == "The Ultimate DOOM",
        "build manifest: install dir, 5 depots, the DOSBox dependency, title");
  const auto sel = gog::select_depots(m);
  CHECK(sel.size() == 5, "depots: English + language-neutral depots of the base game");
  CHECK(gog::meta_url("8ede5769bb91302e5ec60843fc175da8") ==
            "https://gog-cdn-fastly.gog.com/content-system/v2/meta/8e/de/8ede5769bb91302e5ec60843fc175da8",
        "meta URL (galaxy path)");

  gog::depot_manifest dm;
  CHECK(gog::parse_depot_manifest(slurp(dir + "/depot_8ede5769bb91302e5ec60843fc175da8.json"), &dm) &&
            dm.files.size() == 14,
        "depot manifest: 14 game files");
  bool wad = false, exe = false;
  uint64_t wad_size = 0;
  for (const auto& f : dm.files) {
    if (f.path == "DOOM.WAD") { wad = true; for (const auto& c : f.chunks) wad_size += c.size; }
    if (f.path == "DOOM.EXE" && f.executable && !f.chunks.empty() && f.chunks[0].compressed_md5.size() == 32) exe = true;
  }
  CHECK(wad && wad_size == 12408292, "DOOM.WAD: chunk sizes add up to the real file (12408292 bytes)");
  CHECK(exe, "DOOM.EXE: executable flag and chunk hashes");
  gog::depot_manifest conf;
  CHECK(gog::parse_depot_manifest(slurp(dir + "/depot_4909994b93cd90d43bb1973679d73fe2.json"), &conf) &&
            conf.files.size() == 7 && conf.files[0].path == "app\\dosbox_doom_single.conf",
        "depot paths become relative Windows paths");

  // small-files container + unsafe paths
  gog::depot_manifest sfc;
  CHECK(gog::parse_depot_manifest(R"({"version":2,"depot":{"items":[
      {"type":"DepotFile","path":"a/one.txt","chunks":[],"sfcRef":{"offset":10,"size":5}},
      {"type":"DepotFile","path":"../../evil.dll","chunks":[]},
      {"type":"DepotFile","path":"C:/abs.dll","chunks":[]},
      {"type":"DepotDirectory","path":"saves"}],
      "smallFilesContainer":{"chunks":[{"md5":"m","compressedMd5":"c","size":100,"compressedSize":60}]}}})", &sfc) &&
            sfc.files.size() == 2 && sfc.files[0].in_sfc && sfc.files[0].sfc_offset == 10 &&
            sfc.files[0].path == "a\\one.txt" && sfc.files[1].directory && sfc.sfc_chunks.size() == 1,
        "small-files container; '..' and absolute paths are refused");

  // ---- secure link ----
  gog::cdn_link link;
  CHECK(gog::parse_secure_link(R"({"product_id":1435827232,"type":"depot","urls":[{"endpoint_name":"fastly","url_format":"{base_url}/token=nva={expires_at}~dirs={dirs}~token={token}{path}","parameters":{"base_url":"https://gog-cdn-fastly.gog.com/content-system/v2/store/1435827232","path":"/","expires_at":1700000000,"dirs":4,"token":"tok"},"priority":1,"supports_generation":[1,2]}]})", &link) &&
            gog::chunk_url(link, "2fb977f51bf54bad80cbef9f30129418") ==
                "https://gog-cdn-fastly.gog.com/content-system/v2/store/1435827232/token=nva=1700000000~dirs=4~token=tok/2f/b9/2fb977f51bf54bad80cbef9f30129418",
        "secure link: chunk URL from url_format + parameters");

  // ---- launch info ----
  gog::play_task pt;
  CHECK(gog::parse_goggame_info(slurp(dir + "/goggame-1435827232.info"), &pt) &&
            pt.path == "DOSBOX\\dosbox.exe" && pt.arguments.find("dosbox_doom.conf") != std::string::npos &&
            pt.working_dir == "DOSBOX",
        "goggame info: primary play task (exe, arguments, working dir)");

  // ---- add-ons and versions: Deus Ex GOTY (1207658995) ships Deus Ex
  //      Revision (1525634891) in its build ----
  {
    const auto builds = gog::parse_builds(slurp(dir + "/deusex_builds.json"));
    CHECK(builds.size() >= 2 && builds[0].build_id == "54183086456810330" &&
              builds[0].version == "1.112fm(Revision 1.6.1.0)" && builds[0].date == "2021-03-03" &&
              builds[0].link.find("/v2/meta/1f/55/") != std::string::npos,
          "versions: every public gen-2 build, newest first, with version and date");
    gog::build_manifest dm;
    CHECK(gog::parse_build_manifest(slurp(dir + "/deusex_build_manifest.json"), &dm) &&
              dm.products.size() == 2 && dm.products[1].first == 1525634891ull &&
              dm.products[1].second == "Deus Ex Revision",
          "add-ons: products in the build manifest");
    auto has = [](const std::vector<gog::depot_ref>& v, uint64_t pid) {
      for (const auto& d : v) if (d.product_id == pid) return true;
      return false;
    };
    const auto base_only = gog::select_depots(dm);
    const auto with_rev = gog::select_depots(dm, 1525634891ull);
    CHECK(!has(base_only, 1525634891ull) && has(base_only, 1207658995ull),
          "add-ons: the normal install leaves them out");
    CHECK(has(with_rev, 1525634891ull) && has(with_rev, 1207658995ull) &&
              with_rev.size() == base_only.size() + 3,
          "add-ons: an add-on install = the base game + the add-on's depots");
    std::vector<uint64_t> owned;
    CHECK(gog::parse_owned(R"({"owned":[1207658995,"1525634891",12]})", &owned) &&
              owned.size() == 3 && owned[1] == 1525634891ull,
          "ownership: owned product ids");
  }

  // ---- offline installers (DRM-free setup_*.exe + .bin parts) ----
  {
    gog::offline_installer oi;
    CHECK(gog::pick_offline_installer(slurp(dir + "/deusex_downloads.json"), &oi) &&
              oi.language == "en" && oi.version == "1.112fm(Revision 1.6.3.0)" &&
              oi.files.size() == 1 && oi.files[0].id == "en1installer0" &&
              oi.files[0].downlink == "https://api.gog.com/products/1207658995/downlink/installer/en1installer0",
          "offline installer: Deus Ex's single setup .exe");
    gog::offline_installer w3;
    bool ordered = gog::pick_offline_installer(slurp(dir + "/witcher3_downloads.json"), &w3) &&
                   w3.language == "en" && w3.files.size() == 24;
    for (size_t k = 0; ordered && k < w3.files.size(); ++k)
      ordered = w3.files[k].id == "en1installer" + std::to_string(k);
    CHECK(ordered, "offline installer: English picked, 24 parts put in order (.exe, -1.bin ... -23.bin)");
    CHECK(gog::parse_downlink(R"({"downlink":"https://gog-cdn-fastly.gog.com/x/setup.exe?t=1","checksum":"https://a"})") ==
              "https://gog-cdn-fastly.gog.com/x/setup.exe?t=1" &&
              gog::parse_downlink(R"({"downlink":"file:///c/x"})").empty(),
          "offline installer: the signed download link");
  }

  // ---- generation-1 builds (The Witcher EE, 1207658924) and beta branches ----
  {
    const auto b1 = gog::parse_builds(slurp(dir + "/witcher_builds_v1.json"));
    CHECK(b1.size() == 2 && b1[0].generation == 1 && b1[0].version == "1.5" &&
              b1[0].date == "2015-08-06" && b1[0].branch.empty() &&
              b1[0].link.find("/v1/manifests/1207658924/windows/45240862/repository.json") != std::string::npos,
          "v1: older-format builds are listed as versions");
    const auto beta = gog::parse_builds(R"({"items":[
      {"build_id":"1","branch":null,"version_name":"2.0","public":true,"date_published":"2024-01-01T00:00:00+0000","generation":2,"link":"https://x/a"},
      {"build_id":"2","branch":"beta_patch","version_name":"2.1 beta","public":false,"date_published":"2024-02-01T00:00:00+0000","generation":2,"link":"https://x/b"},
      {"build_id":"3","branch":null,"version_name":"internal","public":false,"generation":2,"link":"https://x/c"},
      {"build_id":"4","branch":null,"version_name":"x","public":true,"generation":2,"link":"file:///c/x"}]})");
    CHECK(beta.size() == 2 && beta[1].branch == "beta_patch" && beta[1].build_id == "2",
          "betas: a branch's builds are listed with the branch name; GOG-internal ones are not");
    CHECK(gog::builds_url(1, 2, "pa ss&w") ==
              "https://content-system.gog.com/products/1/os/windows/builds?generation=2&password=pa%20ss%26w",
          "betas: a beta password goes into the builds query, escaped");
    gog::v1_repository r;
    CHECK(gog::parse_v1_repository(slurp(dir + "/witcher_v1_repository.json"), &r) &&
              r.root_product == 1207658924ull && r.timestamp == "45240862" &&
              r.title == "The Witcher Enhanced Edition Director's Cut" && r.depots.size() >= 2,
          "v1: repository.json (timestamp, depots, title)");
    const auto sel = gog::select_v1_depots(r);
    bool has_en = false, has_neutral = false;
    for (const auto& d : sel)
      for (const auto& l : d.languages) { has_en |= l == "English"; has_neutral |= l == "Neutral"; }
    CHECK(has_en && has_neutral, "v1: English + language-neutral depots picked");
    CHECK(gog::v1_depot_url(b1[0].link, "59559b04-fe78-4c3a-9cd7-ad33a08f3c0e.json") ==
              "https://gog-cdn-fastly.gog.com/content-system/v1/manifests/1207658924/windows/45240862/59559b04-fe78-4c3a-9cd7-ad33a08f3c0e.json",
          "v1: depot manifest URL beside repository.json");
    std::vector<gog::v1_file> files;
    bool ok = gog::parse_v1_depot(slurp(dir + "/witcher_v1_depot_english.json"), &files);
    bool info = false, dirs = false, ranges = true;
    for (const auto& f : files) {
      info |= f.path == "goggame-1207658924.info";
      dirs |= f.directory;
      if (!f.directory) ranges &= f.product == 1207658924ull;
    }
    CHECK(ok && info && dirs && ranges,
          "v1: files as main.bin byte ranges, folders, the goggame .info");
    std::vector<gog::v1_file> bad;
    CHECK(!gog::parse_v1_depot(R"({"depot":{"files":[{"path":"/../evil.dll","offset":0,"size":1,"url":"1/main.bin"}]}})", &bad),
          "v1: a path outside the game folder is refused");
    CHECK(gog::v1_main_bin_url(R"({"urls":[{"endpoint_name":"fastly","url_format":"{base_url}/token=nva={expires_at}~dirs=4~token={token}{path}","parameters":{"base_url":"https://gog-cdn-fastly.gog.com","path":"/content-system/v1/depots/1207658924/windows/45240862","expires_at":"1","token":"T"},"supports_generation":[1,2]}]})") ==
              "https://gog-cdn-fastly.gog.com/token=nva=1~dirs=4~token=T/content-system/v1/depots/1207658924/windows/45240862/main.bin",
          "v1: main.bin URL from the secure link");
  }

  printf("%s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
  return g_fail ? 1 : 0;
}
