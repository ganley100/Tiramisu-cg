// tiramisu/tests/test_platforms.cpp
// Offline gate for src/host/platforms.h: PS3 PARAM.SFO parsing and folder
// layout detection (disc dump vs HDD/PSN install), plus malformed input.
#include "../src/host/platforms.h"

#include <cstdio>
#include <set>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg)                                                   \
  do {                                                                     \
    if (cond) { ++g_pass; printf("  ok: %s\n", (msg)); }                   \
    else { ++g_fail; printf("  FAIL: %s (line %d)\n", (msg), __LINE__); }  \
  } while (0)

// Build a PARAM.SFO the way the PS3 SDK lays it out.
static std::vector<uint8_t> make_sfo(
    const std::vector<std::pair<std::string, std::string>>& strs, uint32_t attr) {
  struct ent { std::string k; uint16_t fmt; std::vector<uint8_t> v; };
  std::vector<ent> es;
  for (auto& kv : strs) {
    std::vector<uint8_t> v(kv.second.begin(), kv.second.end());
    v.push_back(0);
    while (v.size() % 4) v.push_back(0);
    es.push_back({kv.first, 0x0204, v});
  }
  es.push_back({"ATTRIBUTE", 0x0404, {(uint8_t)attr, (uint8_t)(attr >> 8),
                                     (uint8_t)(attr >> 16), (uint8_t)(attr >> 24)}});
  std::vector<uint8_t> keys, data, idx;
  auto put16 = [](std::vector<uint8_t>& b, uint32_t v) { b.push_back(v & 255); b.push_back(v >> 8); };
  auto put32 = [&](std::vector<uint8_t>& b, uint32_t v) { put16(b, v & 0xffff); put16(b, v >> 16); };
  for (auto& e : es) {
    put16(idx, keys.size());
    put16(idx, e.fmt);
    const uint32_t len = e.fmt == 0x0404 ? 4 : (uint32_t)(strlen((const char*)e.v.data()) + 1);
    put32(idx, len);
    put32(idx, e.v.size());
    put32(idx, data.size());
    keys.insert(keys.end(), e.k.begin(), e.k.end());
    keys.push_back(0);
    data.insert(data.end(), e.v.begin(), e.v.end());
  }
  while (keys.size() % 4) keys.push_back(0);
  std::vector<uint8_t> out = {0, 'P', 'S', 'F', 1, 1, 0, 0};
  const uint32_t key_tab = 20 + idx.size(), data_tab = key_tab + keys.size();
  put32(out, key_tab);
  put32(out, data_tab);
  put32(out, es.size());
  out.insert(out.end(), idx.begin(), idx.end());
  out.insert(out.end(), keys.begin(), keys.end());
  out.insert(out.end(), data.begin(), data.end());
  return out;
}

int main() {
  using namespace longan;
  {
    auto sfo = make_sfo({{"CATEGORY", "DG"}, {"TITLE", "Demon's\nSouls"},
                         {"TITLE_ID", "BLUS30443"}}, 32);
    std::map<std::string, std::string> kv;
    CHECK(parse_param_sfo(sfo.data(), sfo.size(), &kv), "parses a PARAM.SFO");
    CHECK(kv["TITLE_ID"] == "BLUS30443", "reads TITLE_ID");
    CHECK(kv["CATEGORY"] == "DG", "reads CATEGORY");
    CHECK(kv["ATTRIBUTE"] == "32", "reads a u32 value");
    CHECK(ps3_display_title(kv) == "Demon's Souls", "title line breaks fold to spaces");
  }
  {
    std::map<std::string, std::string> kv;
    std::vector<uint8_t> junk = {'n', 'o', 'p', 'e'};
    CHECK(!parse_param_sfo(junk.data(), junk.size(), &kv), "rejects non-SFO data");
    auto sfo = make_sfo({{"TITLE", "X"}}, 0);
    CHECK(!parse_param_sfo(sfo.data(), 19, &kv), "rejects a truncated header");
    sfo[16] = 0xff;  // absurd entry count
    sfo[17] = 0xff;
    CHECK(!parse_param_sfo(sfo.data(), sfo.size(), &kv), "rejects an impossible entry count");
    CHECK(ps3_display_title({}) .empty(), "no TITLE -> empty title");
  }
  {
    std::set<std::string> disc = {"PS3_GAME\\USRDIR\\EBOOT.BIN", "PS3_GAME\\PARAM.SFO",
                                  "PS3_DISC.SFB"};
    auto l = detect_ps3_layout([&](const std::string& r) { return disc.count(r) > 0; });
    CHECK(l.found && l.disc && l.eboot == "PS3_GAME\\USRDIR\\EBOOT.BIN" &&
              l.sfo == "PS3_GAME\\PARAM.SFO", "detects a disc dump");
    std::set<std::string> hdd = {"USRDIR\\EBOOT.BIN", "PARAM.SFO"};
    l = detect_ps3_layout([&](const std::string& r) { return hdd.count(r) > 0; });
    CHECK(l.found && !l.disc && l.eboot == "USRDIR\\EBOOT.BIN", "detects an HDD/PSN install");
    std::set<std::string> pc = {"Game.exe", "PARAM.SFO"};
    l = detect_ps3_layout([&](const std::string& r) { return pc.count(r) > 0; });
    CHECK(!l.found, "a PC game folder is not PS3");
    std::set<std::string> half = {"PS3_GAME\\USRDIR\\EBOOT.BIN"};
    l = detect_ps3_layout([&](const std::string& r) { return half.count(r) > 0; });
    CHECK(!l.found, "EBOOT without PARAM.SFO is not enough");
  }
  printf("platforms: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
