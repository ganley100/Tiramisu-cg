// tiramisu/src/host/ui.h
// Obsidian & Champagne Glassmorphic Xbox Series X|S Dashboard UI.
#ifndef TIRAMISU_UI_H
#define TIRAMISU_UI_H

#include <cstdint>
#include <string>
#include <vector>
#include "vendor/qrcodegen.h"

namespace longan {

struct ui_game {
  std::wstring name;
  std::wstring exe;
  std::wstring meta;         // e.g. input mode / appid
  std::wstring engine_type;  // Direct3D 11 | Vulkan | Unity | Mono / FNA | ...
  std::string key_utf8;      // UTF-8 game key for cover_art lookup
  bool is_external = false;
  bool win32_readable = true;
  std::wstring source_badge; // e.g. L"USB E: · NTFS" or L"Internal SSD"
  std::string platform = "pc";  // platforms.h id: "pc", "ps3", ...
  std::wstring core_name;       // emulator core for non-PC platforms ("RPCS3")
  std::wstring version_tag;     // "Legacy", "GFWL", "Beta"... ("" = current)
  bool icon_only = false;       // imported zip game: its exe icon, no store art
};

struct ui_usb_item {
  std::wstring id;
  std::wstring name;
  std::wstring drive_badge;  // e.g. L"E: · NTFS"
  std::wstring kind;         // L"Folder" | L"ZIP" | L"ISO"
  std::wstring size_str;
  bool win32_readable = true;
  bool installed_internal = false;
};

// 6 primary capsule tabs:
// Home | Library | Steam | GOG | Tools (Transfer & Logs) | Settings
enum ui_screen {
  UI_SHELF = 0,     // Home (Hero spotlight + Library/Storage cards + Continue Playing)
  UI_LIBRARY = 1,   // Full cover-art library grid & inspector
  UI_STEAM = 2,     // On-console Steam library, QR auth & native depot downloader
  UI_GOG = 3,       // GOG library, sign-in via the dashboard, content-system installs
  UI_TOOLS = 4,     // LAN File Transfer + QR Code + System Health + Live Log
  UI_SETTINGS = 5,  // Xbox Console & Runtime Settings
  UI_TAB_COUNT = 6,
  UI_QUICKMENU = UI_TAB_COUNT,  // In-game Steam Community & Quick Overlay
  // Legacy aliases kept so older callers stay readable:
  UI_SETUP = UI_TOOLS,
  UI_LOG = UI_TOOLS
};

struct ui_steam_item {
  std::wstring title;
  unsigned app_id;
  std::wstring size_str;
  bool installed;
  bool downloading;
  bool queued = false;
  float download_pct;
  std::wstring status_str;
  std::wstring install_dir;
  std::vector<std::wstring> betas;  // Steam betas (no password); "public" not listed
  bool betas_loaded = false;
  bool betas_loading = false;
};

struct ui_gog_item {
  unsigned long long id = 0;
  std::wstring title;
  std::string key_utf8;  // cover_art key (the title) for the 460x215 header
  std::wstring status;
  float pct = 0.0f;
  bool installed = false, downloading = false, queued = false, windows = true;
};

struct ui_steam_friend {
  std::wstring persona;
  int state;  // 0=Offline, 1=Online, 3=Away, 6=In-Game
  std::wstring game_name;
};

struct ui_steam_ach {
  std::wstring name;
  bool achieved;
  unsigned cur_progress;
  unsigned max_progress;
};

void ui_steam_nav_up();
void ui_steam_nav_down();
unsigned ui_steam_selected_app();
// GOG tab
void ui_set_gog(const std::vector<ui_gog_item>& items, bool signed_in, const std::wstring& status,
                const std::string& signin_url);
unsigned long long ui_gog_selected_id();
void ui_gog_nav_up();
void ui_gog_nav_down();
// Steam betas of the selected game: View steps through them, Menu installs.
// Returns "" when the game's betas are not loaded or it has none.
std::wstring ui_steam_selected_beta();
void ui_steam_next_beta();
void ui_steam_cycle_filter(int direction);
void ui_set_steam_account(bool signed_in, uint64_t steamid64,
                          std::wstring persona, std::wstring status_line);
void ui_set_steam_items(const std::vector<ui_steam_item>& items);
void ui_set_steam_friends(const std::vector<ui_steam_friend>& friends);
void ui_set_steam_achievements(const std::vector<ui_steam_ach>& achs);
void ui_quick_menu_nav_up();
void ui_quick_menu_nav_down();
int ui_quick_menu_selected();

// Adaptive input mode: when controller_active == true, Xbox controller button
// badges (A/B/X/Y/LB/RB) are drawn on screen; when KBM input is detected,
// controller badges are hidden until controller input resumes.
void ui_set_input_mode(bool controller_active, bool pad_connected);

// Live mouse/pointer position & visibility for crisp D2D vector cursor
void ui_set_pointer_pos(int x, int y);
void ui_set_cursor_visible(bool visible);
bool ui_can_draw_cursor();
int ui_settings_step(int direction);
int ui_settings_next_section();

// Sleek top-center glassmorphic toast banner (auto-fades after duration_sec)
void ui_toast(std::wstring message, float duration_sec = 3.2f);
// Non-empty: draw only this line on black (a game started from Shelf)
void ui_set_splash(std::wstring text);

// Real Xbox storage telemetry (from GetDiskFreeSpaceExA)
void ui_set_storage(double used_gb, double total_gb);
void ui_set_usb_state(const std::vector<std::wstring>& volume_summaries,
                      const std::vector<ui_usb_item>& items,
                      bool installing = false, float install_pct = 0.0f,
                      const std::wstring& install_label = {});
int ui_library_filter();
// "We found your game" prompt over every screen (A play / X copy / B dismiss
// are handled by main.cpp while it is active).
void ui_show_found_game(const std::string& cover_key, const std::wstring& name,
                        const std::wstring& source, const std::wstring& platform);
bool ui_found_game_active();
void ui_hide_found_game();
// Emulator core frames (PS3): draws the newest frame full screen (letterboxed)
// instead of the library, or the game's title and `status` until the first
// frame arrives. new_frame = the pixels changed since the last call.
void ui_render_core_frame(const uint8_t* bgra, unsigned w, unsigned h, bool new_frame,
                          const std::wstring& title, const std::wstring& status);
void ui_release_core_frame();
// Columns in the Library poster grid as last drawn (controller up/down step).
int ui_library_columns();
int ui_library_move_row(int cur, int dir);
void ui_library_set_filter(int filter);
// LT / RT: previous / next collection (ALL GAMES, per-platform, USB / DRIVES).
void ui_library_cycle(int dir);
// Move the Library selection by `delta` within the active collection
// (0 = snap a selection that is outside it to the collection's first game).
// Takes and returns indices into the full game list.
int ui_library_move(int cur, int delta);
int ui_usb_selected();
void ui_usb_nav_up();
void ui_usb_nav_down();

// Live LAN file transfer progress bar telemetry
void ui_set_upload_progress(uint64_t done_bytes, uint64_t total_bytes,
                            std::wstring label);

// Interactive tools on the Tools screen
struct ui_tool_item {
  std::wstring title;
  std::wstring desc;
  std::wstring badge;
};
void ui_set_tools(const std::vector<ui_tool_item>& tools, int selected,
                  std::wstring last_result);
void ui_tools_nav_up();
void ui_tools_nav_down();
int ui_tools_selected();

// One editable setting row on the Settings screen
struct ui_setting {
  wchar_t label[64];
  wchar_t value[64];
  bool is_bool;
  bool is_choice;
  bool is_int;
};

int32_t ui_init(unsigned width, unsigned height, void* d2d_factory_v,
             void* dwrite_factory_v, void* d2d_device_v, void* swapchain_v);
void ui_shutdown();
void ui_set_games(const std::vector<ui_game>& games, int selected);
void ui_set_lines(const std::vector<std::wstring>& lines);
void ui_set_qr(const std::string& qr_text);  // empty = hide QR
void ui_set_setup(const std::vector<std::wstring>& steps, int done_count,
                  bool finished);
void ui_dismiss_first_run();
void ui_set_transfer(std::wstring url, std::wstring status);
void ui_set_control_hint(std::wstring hint);
void ui_set_screen(ui_screen s);
void ui_set_settings(const ui_setting* rows, int count, int selected);
void ui_set_quick_menu(bool visible);
void ui_set_fps(float fps);
void ui_set_sysinfo(const std::wstring& info);
void ui_set_log_tail(const std::vector<std::wstring>& lines);
void ui_log_scroll(int delta);
void ui_set_delete_confirm(int game_index);

enum class ui_click_type {
  none,
  tab,
  open_home,
  play,
  select_game,
  cycle_exe,
  cycle_input,
  delete_game,
  open_transfer,
  select_setting,
  select_settings_section,
  reset_settings,
  select_steam,
  steam_action,
  gog_action,
  steam_qr,
  run_tool,
  quick_menu_item,
  library_filter,
  install_usb_game,
  pick_usb_folder,
  rescan_usb,
  select_usb_item,
  install_usb_item
};
struct ui_click {
  ui_click_type type;
  int index;
};
ui_click ui_hit_test(int x, int y);
void ui_render();

} // namespace longan

#endif
