// tiramisu/src/host/cover_art.h
// Real game cover art loader & automatic Steam CDN art fetcher for Xbox UWP.
#ifndef TIRAMISU_HOST_COVER_ART_H
#define TIRAMISU_HOST_COVER_ART_H

#include <cstdint>
#include <string>
#include <vector>

namespace longan {

// Initialize cover art cache under <state_dir>\covers.
void cover_art_init(const std::string& state_dir);

// Request cover art for a game (checks local disk first, otherwise fetches
// Steam header art in background without blocking the UI).
// platform: "pc" (Steam art, then SteamGridDB) or an emulated platform id
// (platforms.h; SteamGridDB only, matched by title within that platform's era).
void cover_art_request(const std::string& game_name,
                       const std::string& game_dir, uint32_t steam_appid,
                       const std::string& platform = "pc");

// Save custom uploaded cover bytes (JPEG/PNG) to disk and decode immediately.
// Download an image link (pasted on the web page) and save it as the cover.
bool cover_art_save_from_url(const std::string& game_name, const std::string& url,
                             std::string* err);
bool cover_art_save_bytes(const std::string& game_name, const uint8_t* data,
                          size_t len);

// Get decoded premultiplied BGRA pixels for Direct2D upload (card cover art).
// Returns true if pixels are ready; out_version increments on updates.
bool cover_art_get_bgra(const std::string& game_name,
                        std::vector<uint8_t>* out_bgra, unsigned* out_w,
                        unsigned* out_h, uint64_t* out_version);

// Get decoded premultiplied BGRA pixels for the high-res widescreen Hero banner
// (1920px Steam library_hero / 1080p key art; falls back to card art if absent).
bool cover_art_get_hero_bgra(const std::string& game_name,
                             std::vector<uint8_t>* out_bgra, unsigned* out_w,
                             unsigned* out_h, uint64_t* out_version);

// 460x215 Steam header (Library grid, 2016 Steam style): Steam's header.jpg,
// a SteamGridDB 460x215 / 920x430 grid, or header.jpg/.png in the game folder.
bool cover_art_get_header_bgra(const std::string& game_name,
                               std::vector<uint8_t>* out_bgra, unsigned* out_w,
                               unsigned* out_h, uint64_t* out_version);

// Square Library tile (SteamGridDB 1024x1024 / 512x512, or a square.jpg/.png
// in the game folder). No fallback here: the UI crops the poster when absent.
// The game's own exe icon (read from the exe's resources on a worker).
void cover_art_request_icon(const std::string& game_name, const std::string& exe_path);
bool cover_art_get_icon_bgra(const std::string& game_name, std::vector<uint8_t>* out_bgra,
                             unsigned* out_w, unsigned* out_h, uint64_t* out_version);
bool cover_art_get_square_bgra(const std::string& game_name,
                               std::vector<uint8_t>* out_bgra, unsigned* out_w,
                               unsigned* out_h, uint64_t* out_version);

// Release date (YYYYMMDD) of the installed build or the Steam store listing;
// 0 = not known yet, -1 = none found.
int cover_art_release_date(const std::string& game_name);
// The cover is real portrait art (Steam / SteamGridDB 600x900 or a portrait
// file), not a card built from wide art.
bool cover_art_has_poster(const std::string& game_name);

// Return cached cover file path on disk (for serving via webxfer /api/cover).
std::string cover_art_disk_path(const std::string& game_name);

// Clear in-memory queue/cache so cover_art_request re-fetches missing art.
void cover_art_reset_queue();

} // namespace longan

#endif // TIRAMISU_HOST_COVER_ART_H
