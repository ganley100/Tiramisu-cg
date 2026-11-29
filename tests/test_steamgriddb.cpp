// tiramisu/tests/test_steamgriddb.cpp
// Offline gate for src/host/steamgriddb.h. The result lists are real
// SteamGridDB /search/autocomplete answers (ids, names, release dates).
#include "../src/host/steamgriddb.h"

#include <cstdio>

static int g_pass = 0, g_fail = 0;
#define CHECK(cond, msg)                                                   \
  do {                                                                     \
    if (cond) { ++g_pass; printf("  ok: %s\n", (msg)); }                   \
    else { ++g_fail; printf("  FAIL: %s (line %d)\n", (msg), __LINE__); }  \
  } while (0)

int main() {
  using namespace longan;
  const std::vector<sgdb_result> rr = {
      {5259378, "Ridge Racer 7", 1163203200}, {37186, "Ridge Racer", 751939200},
      {5250089, "Ridge Racer", 1102809600},   {5271447, "RIDGE RACER", 1324080000},
      {1770, "Ridge Racer Unbounded", 1333062000}, {38835, "Ridge Racer 64", 950486400}};
  CHECK(sgdb_pick_game("Ridge Racer 7", "ps3", rr) == 5259378, "Ridge Racer 7 -> exact title");
  CHECK(sgdb_pick_game("RIDGE RACER 7", "ps3", rr) == 5259378, "case and spacing ignored");

  const std::vector<sgdb_result> nba = {
      {38915, "NBA Jam", 733622400},   {5374657, "NBA Jam", 1286236800},
      {5460679, "NBA Jam", 1064275200}, {33813, "NBA Jam 2000", 0},
      {34362, "NBA Jam 2001", 0},      {35811, "NBA Jam: Tournament Edition", 793497600}};
  CHECK(sgdb_pick_game("NBA Jam", "ps3", nba) == 5374657, "PS3 NBA Jam -> the 2010 release");
  CHECK(sgdb_pick_game("NBA Jam", "pc", nba) == 38915, "no era preference -> first exact match");
  CHECK(sgdb_pick_game("Totally Different Game", "ps3", nba) == 0, "no name match -> no art");
  CHECK(sgdb_pick_game("", "ps3", nba) == 0, "empty title -> no art");
  CHECK(sgdb_year(1286236800) == 2010, "release date -> year");

  CHECK(sgdb_search_url("Demon's Souls") ==
            "https://www.steamgriddb.com/api/v2/search/autocomplete/Demon%27s%20Souls",
        "search term is URL-escaped");
  CHECK(sgdb_art_url("grids", 5259378, 0) ==
            "https://www.steamgriddb.com/api/v2/grids/game/5259378?dimensions=600x900",
        "poster URL by SteamGridDB id");
  CHECK(sgdb_art_url("grids", 0, 270880) ==
            "https://www.steamgriddb.com/api/v2/grids/steam/270880?dimensions=600x900",
        "poster URL by Steam app id");
  CHECK(sgdb_art_url("heroes", 5374657, 0) ==
            "https://www.steamgriddb.com/api/v2/heroes/game/5374657",
        "hero URL has no poster size");
  CHECK(sgdb_square_url(5374657, 0) ==
            "https://www.steamgriddb.com/api/v2/grids/game/5374657?dimensions=1024x1024,512x512",
        "square tile URL by SteamGridDB id");
  CHECK(sgdb_square_url(0, 270880) ==
            "https://www.steamgriddb.com/api/v2/grids/steam/270880?dimensions=1024x1024,512x512",
        "square tile URL by Steam app id");
  CHECK(longan::sgdb_header_url_gog(1435827232) ==
            "https://www.steamgriddb.com/api/v2/grids/gog/1435827232?dimensions=920x430,460x215",
        "GOG header grid URL by GOG product id");
  CHECK(longan::gog_id_from_info_name("goggame-1435827232.info") == 1435827232ull &&
            longan::gog_id_from_info_name("goggame-1435827232.hashdb") == 0 &&
            longan::gog_id_from_info_name("goggame-abc.info") == 0,
        "GOG product id from goggame-<id>.info");
  printf("steamgriddb: %d passed, %d failed\n", g_pass, g_fail);
  return g_fail ? 1 : 0;
}
