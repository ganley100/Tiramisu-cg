// tiramisu/tests/test_disc_media.cpp
// Offline gate for src/host/disc_media.h: disc type from root files.
#include "../src/host/disc_media.h"

#include <cstdio>
#include <map>
#include <set>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg)                                                   \
  do {                                                                     \
    if (cond) { ++g_pass; printf("  ok: %s\n", (msg)); }                   \
    else { ++g_fail; printf("  FAIL: %s (line %d)\n", (msg), __LINE__); }  \
  } while (0)

using namespace longan;

static disc_kind classify(std::set<std::string> files, std::map<std::string, std::string> text = {},
                          bool exe = false) {
  return classify_disc([&](const std::string& r) { return files.count(r) > 0; },
                       [&](const std::string& r) { return text.count(r) ? text[r] : std::string(); },
                       [&] { return exe; });
}

int main() {
  CHECK(classify({"SYSTEM.CNF"}, {{"SYSTEM.CNF", "BOOT2 = cdrom0:\\SLUS_203.12;1\r\nVER = 1.00\r\n"}}) ==
            disc_kind::ps2, "PS2 SYSTEM.CNF (BOOT2)");
  CHECK(classify({"SYSTEM.CNF"}, {{"SYSTEM.CNF", "BOOT = cdrom:\\SCUS_944.26;1\r\nTCB = 4\r\n"}}) ==
            disc_kind::ps1, "PS1 SYSTEM.CNF (BOOT)");
  CHECK(classify({"PS3_DISC.SFB", "PS3_GAME"}) == disc_kind::ps3, "PS3 disc");
  CHECK(classify({"default.xex"}) == disc_kind::xbox360, "Xbox 360 root");
  CHECK(classify({"default.xbe"}) == disc_kind::xbox, "original Xbox root");
  CHECK(classify({"VIDEO_TS"}) == disc_kind::dvd_video, "DVD movie");
  CHECK(classify({"BDMV", "CERTIFICATE"}) == disc_kind::bd_video, "Blu-ray movie");
  CHECK(classify({"autorun.inf", "Setup"}) == disc_kind::pc, "PC disc with autorun.inf");
  CHECK(classify({"Data"}, {}, true) == disc_kind::pc, "PC disc with a root .exe");
  CHECK(classify({"Music"}) == disc_kind::unknown, "data disc with no game");
  CHECK(disc_offered_as_volume(disc_kind::pc) && !disc_offered_as_volume(disc_kind::dvd_video),
        "games are offered, movie discs are not");
  CHECK(std::string(disc_kind_name(disc_kind::ps2)) == "ps2", "kind names for the log");
  printf("disc_media: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
