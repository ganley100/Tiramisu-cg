// tiramisu/tests/test_games_storage.cpp
// Offline gate for src/host/games_storage.h: the default games folder is
// D:\DevelopmentFiles\TiramisuGames, LocalState\games is the fallback and is
// still scanned, and staging stays on the same volume as the games folder.
#include "../src/host/games_storage.h"
#include "../src/host/settings.h"

#include <cstdio>
#include <set>
#include <string>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg)                                                   \
  do {                                                                     \
    if (cond) { ++g_pass; printf("  ok: %s\n", (msg)); }                   \
    else { ++g_fail; printf("  FAIL: %s (line %d)\n", (msg), __LINE__); }  \
  } while (0)

int main() {
  using namespace longan;
  const std::string ls = "C:\\Users\\U\\AppData\\Local\\Packages\\T\\LocalState";
  const std::string ls_games = ls + "\\games";

  host_settings defaults;
  CHECK(defaults.games_storage_root == "D:\\DevelopmentFiles\\TiramisuGames",
        "default games_storage_root is D:\\DevelopmentFiles\\TiramisuGames");

  {  // ini round-trip keeps the value, and blank means LocalState
    host_settings a;
    a.games_storage_root = "E:\\Games";
    host_settings b;
    b.apply_ini(a.to_ini());
    CHECK(b.games_storage_root == "E:\\Games", "games_storage_root round-trips");
    host_settings c;
    c.apply_ini("games_storage_root=\n");
    CHECK(c.games_storage_root.empty(), "blank games_storage_root is kept blank");
  }

  {  // writable D: -> games on D:, LocalState still scanned, staging on D:
    std::set<std::string> probed;
    auto ok = [&](const std::string& d) { probed.insert(d); return true; };
    auto c = choose_games_storage(ls, defaults.games_storage_root, ok);
    CHECK(c.configured, "writable default root is used");
    CHECK(c.games_dir == "D:\\DevelopmentFiles\\TiramisuGames", "games_dir on D:");
    CHECK(c.legacy_dir == ls_games, "LocalState\\games kept as a scanned legacy root");
    CHECK(c.staging_dir == "D:\\DevelopmentFiles\\TiramisuGames-incoming",
          "staging sits beside the games folder");
    CHECK(probed.count(c.staging_dir) == 1, "staging folder is probed");
  }

  {  // unwritable -> LocalState fallback, no legacy duplicate
    auto no = [](const std::string&) { return false; };
    auto c = choose_games_storage(ls, defaults.games_storage_root, no);
    CHECK(!c.configured, "unwritable root falls back");
    CHECK(c.games_dir == ls_games, "fallback games_dir is LocalState\\games");
    CHECK(c.legacy_dir.empty(), "no legacy root on fallback");
    CHECK(c.staging_dir == ls + "\\incoming", "fallback staging is LocalState\\incoming");
    CHECK(c.note.find("falling back") != std::string::npos, "fallback is logged");
  }

  {  // blank setting -> LocalState without probing
    bool called = false;
    auto c = choose_games_storage(ls, "  ", [&](const std::string&) { called = true; return true; });
    CHECK(!called && c.games_dir == ls_games && c.legacy_dir.empty(),
          "blank root uses LocalState and never probes");
  }

  {  // trailing separators / quotes trimmed; drive root handled
    auto ok = [](const std::string&) { return true; };
    auto c = choose_games_storage(ls, "\"E:\\Games\\\\\"", ok);
    CHECK(c.games_dir == "E:\\Games", "quotes and trailing slashes trimmed");
    auto r = choose_games_storage(ls, "F:\\", ok);
    CHECK(r.games_dir == "F:\\" && r.staging_dir == "F:\\TiramisuIncoming",
          "drive root keeps its slash and stages in TiramisuIncoming");
  }

  {  // configured root equal to LocalState\games (any case) -> no duplicate scan
    auto ok = [](const std::string&) { return true; };
    std::string upper = ls_games;
    for (auto& ch : upper) ch = (char)toupper((unsigned char)ch);
    auto c = choose_games_storage(ls, upper, ok);
    CHECK(c.legacy_dir.empty(), "same folder is not scanned twice");
  }

  {  // staging unwritable -> LocalState staging, games stay on D:
    auto ok = [](const std::string& d) { return d.find("-incoming") == std::string::npos; };
    auto c = choose_games_storage(ls, defaults.games_storage_root, ok);
    CHECK(c.configured && c.staging_dir == ls + "\\incoming",
          "unwritable staging falls back alone");
  }

  printf("games_storage: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
