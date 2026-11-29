// tiramisu/src/host/steamgriddb.h
// SteamGridDB (www.steamgriddb.com, API v2) lookups for posters and hero art:
// endpoint paths and choosing which search result is the game on the shelf.
// Pure std:: code; the HTTP + JSON side lives in cover_art.cpp. Offline gate:
// tests/test_steamgriddb.cpp.
//
//   GET /api/v2/search/autocomplete/{term}              -> data[{id,name,release_date}]
//   GET /api/v2/grids/game/{id}?dimensions=600x900      -> data[{url,width,height}]
//   GET /api/v2/grids/steam/{appid}?dimensions=600x900
//   GET /api/v2/heroes/game/{id}  |  /heroes/steam/{appid}
//   Authorization: Bearer <api key>
#ifndef TIRAMISU_STEAMGRIDDB_H
#define TIRAMISU_STEAMGRIDDB_H

#include <cctype>
#include <cstdint>
#include <ctime>
#include <string>
#include <vector>

namespace longan {

inline constexpr const char* kSgdbApi = "https://www.steamgriddb.com/api/v2/";

struct sgdb_result {
  uint32_t id = 0;
  std::string name;
  int64_t release_date = 0;  // unix seconds, 0 = unknown
};

inline std::string sgdb_norm(const std::string& s) {
  std::string o;
  for (unsigned char c : s)
    if (std::isalnum(c)) o.push_back((char)std::tolower(c));
  return o;
}

inline int sgdb_year(int64_t unix_s) {
  if (unix_s <= 0) return 0;
  const std::time_t t = (std::time_t)unix_s;
  std::tm tmv{};
#ifdef _WIN32
  gmtime_s(&tmv, &t);
#else
  gmtime_r(&t, &tmv);
#endif
  return tmv.tm_year + 1900;
}

// Years a platform's games were released in (0,0 = no preference).
inline void platform_era(const std::string& platform, int* from, int* to) {
  *from = 0;
  *to = 0;
  if (platform == "ps3") { *from = 2006; *to = 2017; }
  if (platform == "xbox360") { *from = 2005; *to = 2016; }
  if (platform == "xbox") { *from = 2001; *to = 2009; }
}

// Pick the search result that is this game. Name similarity decides; for an
// emulated platform a release year in that platform's era breaks ties (the
// 2010 PS3 "NBA Jam" over the 1993 arcade one). Returns 0 when nothing's name
// matches: wrong art is worse than no art.
inline uint32_t sgdb_pick_game(const std::string& title, const std::string& platform,
                               const std::vector<sgdb_result>& results) {
  const std::string want = sgdb_norm(title);
  if (want.empty()) return 0;
  int from = 0, to = 0;
  platform_era(platform, &from, &to);
  int best_score = 0;
  uint32_t best = 0;
  for (size_t i = 0; i < results.size(); ++i) {
    const std::string got = sgdb_norm(results[i].name);
    if (got.empty()) continue;
    int score = 0;
    if (got == want) score = 100;
    else if (got.rfind(want, 0) == 0 || want.rfind(got, 0) == 0) score = 40;
    else if (got.find(want) != std::string::npos) score = 20;
    if (score == 0) continue;
    const int y = sgdb_year(results[i].release_date);
    if (from && y >= from && y <= to) score += 30;
    score -= (int)i;  // keep SteamGridDB's own order among equals
    if (score > best_score) {
      best_score = score;
      best = results[i].id;
    }
  }
  return best;
}

inline std::string sgdb_url_escape(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      o.push_back((char)c);
    } else {
      o.push_back('%');
      o.push_back(hex[c >> 4]);
      o.push_back(hex[c & 15]);
    }
  }
  return o;
}

inline std::string sgdb_search_url(const std::string& title) {
  return std::string(kSgdbApi) + "search/autocomplete/" + sgdb_url_escape(title);
}
// kind: "grids" (600x900 posters) or "heroes".
inline std::string sgdb_art_url(const char* kind, uint32_t sgdb_id, uint32_t steam_appid) {
  std::string u = std::string(kSgdbApi) + kind +
                  (steam_appid ? "/steam/" + std::to_string(steam_appid)
                               : "/game/" + std::to_string(sgdb_id));
  if (std::string(kind) == "grids") u += "?dimensions=600x900";
  return u;
}

// Wide header grids (2016 Steam library): 920x430 preferred, 460x215 accepted.
inline std::string sgdb_header_url(uint32_t sgdb_id, uint32_t steam_appid) {
  return std::string(kSgdbApi) + "grids" +
         (steam_appid ? "/steam/" + std::to_string(steam_appid)
                      : "/game/" + std::to_string(sgdb_id)) +
         "?dimensions=920x430,460x215";
}

// The same wide headers by GOG product id (SteamGridDB maps platform ids:
// /grids/gog/<id>), for GOG games that are not on Steam.
inline std::string sgdb_header_url_gog(uint64_t gog_product_id) {
  return std::string(kSgdbApi) + "grids/gog/" + std::to_string(gog_product_id) +
         "?dimensions=920x430,460x215";
}

// A GOG install's product id from its goggame-<id>.info file name ("" -> 0).
inline uint64_t gog_id_from_info_name(const std::string& file_name) {
  const std::string pre = "goggame-";
  if (file_name.size() <= pre.size() + 5 || file_name.compare(0, pre.size(), pre) != 0) return 0;
  const size_t dot = file_name.find('.', pre.size());
  if (dot == std::string::npos || file_name.compare(dot, std::string::npos, ".info") != 0) return 0;
  uint64_t id = 0;
  for (size_t i = pre.size(); i < dot; ++i) {
    if (file_name[i] < '0' || file_name[i] > '9') return 0;
    id = id * 10 + (uint64_t)(file_name[i] - '0');
  }
  return id;
}

// Square grids (Library tiles): 1024x1024 preferred, 512x512 accepted.
inline std::string sgdb_square_url(uint32_t sgdb_id, uint32_t steam_appid) {
  return std::string(kSgdbApi) + "grids" +
         (steam_appid ? "/steam/" + std::to_string(steam_appid)
                      : "/game/" + std::to_string(sgdb_id)) +
         "?dimensions=1024x1024,512x512";
}

}  // namespace longan

#endif
