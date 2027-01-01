// tiramisu/src/host/ui.cpp
// Native Direct2D / DirectWrite implementation of the Tiramisu Xbox Series X|S
// Obsidian & Champagne Glassmorphic Dashboard UI.
#include "ui.h"
#include "cursor_art.h"
#include "boot_anim.h"
#include "cover_art.h"
#include "platforms.h"
#include "settings.h"
#include "tiramisu_mascot.h"
#include "ui_sfx.h"

#include <algorithm>
#include <cwctype>
#include <map>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <string>
#include <unordered_map>
#include <vector>

#include <d2d1_1.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <windows.h>

#include "vendor/qrcodegen.h"

#pragma comment(lib, "d2d1.lib")
#pragma comment(lib, "dwrite.lib")

// what the screens call the device the app runs on
#if defined(TIRAMISU_DESKTOP)
#define DEV_W L"Ally"
#define DEV_SETTINGS_SUB L"Chris Game Library for the ROG Xbox Ally"
#define DEV_SETTINGS_FOOT L"ROG Xbox Ally (Windows 11)\nChanges save automatically."
#define DEV_SESSION L"ROG Xbox Ally  \u00b7  In-Game"
#else
#define DEV_W L"Xbox"
#define DEV_SETTINGS_SUB L"Tiramisu UWP Runtime & Xbox Dev Mode Config"
#define DEV_SETTINGS_FOOT L"Xbox Series X|S Dev Mode\nChanges save automatically."
#define DEV_SESSION L"Xbox Dev Mode Session  \u00b7  In-Game"
#endif

namespace longan {

namespace {

float g_w = 1920.0f, g_h = 1080.0f;
ID2D1Factory1* g_factory = nullptr;
ID2D1PathGeometry* g_cursor_shape = nullptr;
ID2D1DeviceContext* g_ctx = nullptr;
ID2D1Device* g_d2d_device = nullptr;
IDXGISwapChain1* g_swap = nullptr;
IDWriteFactory* g_dw = nullptr;

// Brushes
ID2D1SolidColorBrush* g_br_white = nullptr;     // #FFFFFF crisp pure white
ID2D1SolidColorBrush* g_br_accent = nullptr;    // #DFCFC9 luminous champagne-pearl
ID2D1SolidColorBrush* g_br_accent2 = nullptr;   // #C9B5AE warm champagne
ID2D1SolidColorBrush* g_br_ink = nullptr;       // #141318 dark pill ink
ID2D1SolidColorBrush* g_br_sub = nullptr;       // #E4E1E6 bright secondary text
ID2D1SolidColorBrush* g_br_dim = nullptr;       // #ACA8B2 cool muted text
ID2D1SolidColorBrush* g_br_glass = nullptr;     // rgba(28,30,38,0.84)
ID2D1SolidColorBrush* g_br_glass2 = nullptr;    // rgba(42,45,56,0.90)
ID2D1SolidColorBrush* g_br_border = nullptr;    // rgba(255,255,255,0.16)
ID2D1SolidColorBrush* g_br_border_hi = nullptr; // rgba(255,255,255,0.38)
ID2D1SolidColorBrush* g_br_pill_bg = nullptr;   // rgba(255,255,255,0.10)
ID2D1SolidColorBrush* g_br_shadow = nullptr;    // rgba(0,0,0,0.62) text shadow
ID2D1SolidColorBrush* g_br_xbox_a = nullptr;    // #35C759
ID2D1SolidColorBrush* g_br_xbox_b = nullptr;    // #E5484D
ID2D1SolidColorBrush* g_br_xbox_x = nullptr;    // #2B8AFF
ID2D1SolidColorBrush* g_br_xbox_y = nullptr;    // #F5B700

// Typography
IDWriteTextFormat* g_f_hero = nullptr;    // 50pt Bold
IDWriteTextFormat* g_f_hero_md = nullptr; // 36pt Bold (auto-fit long hero titles)
IDWriteTextFormat* g_f_stat = nullptr;    // 44pt Bold
IDWriteTextFormat* g_f_h2 = nullptr;      // 24pt SemiBold
IDWriteTextFormat* g_f_nav = nullptr;     // 18pt SemiBold
IDWriteTextFormat* g_f_body = nullptr;    // 16.5pt Normal
IDWriteTextFormat* g_f_small = nullptr;   // 14pt Normal
IDWriteTextFormat* g_f_mono = nullptr;    // 13.5pt Consolas
IDWriteTextFormat* g_f_btn = nullptr;     // 12.5pt Bold centered

// Mascot avatar & dynamic cover / HD hero GPU bitmaps
ID2D1Bitmap* g_mascot_bmp = nullptr;
struct gpu_cover {
  ID2D1Bitmap* bmp = nullptr;
  uint64_t version = 0;
  unsigned w = 0;
  unsigned h = 0;
};
std::unordered_map<std::string, gpu_cover> g_cover_bmps;
std::unordered_map<std::string, gpu_cover> g_hero_bmps;
std::unordered_map<std::string, gpu_cover> g_square_bmps;  // Library square tiles
std::unordered_map<std::string, gpu_cover> g_header_bmps;  // 460x215 Steam headers
std::unordered_map<std::string, gpu_cover> g_icon_bmps;    // the game exe's own icon
ID2D1Bitmap* g_boot_bmp = nullptr;
uint64_t g_boot_frame_ver = 0;

// Dashboard state
std::vector<std::wstring> g_lines;
std::vector<std::wstring> g_setup_steps;
int g_setup_done_count = 0;
bool g_setup_finished = false;
bool g_first_run = false;  // land straight on Home once booted!
std::wstring g_transfer_url;
std::wstring g_transfer_status;
std::wstring g_control_hint;
std::vector<ui_game> g_games;
int g_selected = 0;

// QR state
std::string g_qr_text;
uint8_t g_qr[qrcodegen_BUFFER_LEN_MAX];
int g_qr_size = 0;

// Screen & animations
ui_screen g_screen = UI_SHELF;
bool g_quick_menu = false;
float g_fps = 0.0f;
std::wstring g_sysinfo;
std::vector<ui_setting> g_set_rows;
int g_set_selected = 0;
struct settings_section {
  const wchar_t* title;
  const wchar_t* description;
  std::vector<int> rows;
};
#if defined(TIRAMISU_DESKTOP)
// The Windows app (ROG Xbox Ally): its own short list, rows from main_win32.cpp
const settings_section k_settings_sections[] = {
    {L"Ally", L"How the Library starts and where games are kept.", {0, 1, 5}},
    {L"Accounts", L"The Steam and GOG accounts used for downloads.", {2, 3}},
    {L"About", L"This build of Chris Game Library.", {4}},
};
#else
const settings_section k_settings_sections[] = {
    {L"Input", L"Default controls, cursor speed and controller response.", {0, 1, 2, 3, 15}},
    {L"Display", L"Frame pacing, render targets and on-screen indicators.", {12, 13, 18, 19, 9, 10}},
    {L"Audio", L"Audio latency and decoding options for compatible games.", {16, 20}},
    {L"Console", L"Steam, the LAN dashboard and the in-game overlay.", {7, 8, 11}},
    {L"Compatibility", L"Guest OS, memory budget and engine compatibility.", {4, 5, 6, 14, 17}},
};
#endif

int selected_settings_section() {
  for (int i = 0; i < static_cast<int>(std::size(k_settings_sections)); ++i) {
    const auto& rows = k_settings_sections[i].rows;
    if (std::find(rows.begin(), rows.end(), g_set_selected) != rows.end()) return i;
  }
  return 0;
}

#if defined(TIRAMISU_DESKTOP)
constexpr const wchar_t* k_setting_help[] = {
    L"On: the Library replaces the Windows desktop when you sign in (Back+Start opens the desktop). "
    L"For full screen mode, pick it under Settings > Gaming > Full screen experience instead.",
    L"Shows the web portal's address and QR code on the Tools tab.",
    L"A signs out of Steam, or gets a new sign-in QR code on the Steam tab.",
    L"A signs out of GOG. Sign in from the web portal's GOG page.",
    L"The version of the Windows app.",
    L"A switches between this PC and the SD card (or another drive); the app restarts. "
    L"Games already on either stay in the Library, and so do games in a Games folder on the card.",
};
#else
constexpr const wchar_t* k_setting_help[] = {
    L"Auto exposes connected devices. Controller enables a keyboard gamepad when none is connected.",
    L"Controls movement speed when a controller drives the pointer.",
    L"Controls scroll speed for the controller wheel shortcut.",
    L"Passes game vibration to a connected controller.",
    L"Reports this Windows version to guest apps.",
    L"Reports a Windows 11 build to compatible guest apps.",
    L"Enables write tracking for guest runtimes that request it.",
    L"Enables Steam account linking on the console.",
    L"Shows the transfer address and QR code on the TV.",
    L"Adds an FPS indicator to the on-screen overlay.",
    L"Shows runtime and console information on the TV.",
    L"Enables the Shift+Tab shortcut for the in-game menu.",
    L"Synchronizes presentation with the display refresh where supported.",
    L"Limits the runtime's target frame rate. Off removes the cap.",
    L"Limits the guest heap inside the console's available memory.",
    L"Ignores small stick movements around the controller's neutral position.",
    L"Sets the requested audio buffer duration.",
    L"Reuses compiled shaders in runtime paths that support caching.",
    L"Sets the render scale used by compatible runtime graphics paths.",
    L"Sets the texture preference used by compatible graphics paths.",
    L"Enables the runtime's FSB5 decoding path.",
};
#endif

std::vector<std::wstring> g_log_tail;
int g_log_scroll_offset = 0;
float g_anim_time = 0.0f;
float g_nav_pill_pos = 0.0f;  // smoothed tab index for fluid sliding pill
float g_intro_t = 0.0f;       // master dashboard opening choreography clock (sec)
float g_tab_t = 0.0f;         // per-screen reveal clock (resets on tab change)
ULONGLONG g_last_frame_ms = 0;
bool g_boot_was_active = false;
// Smooth Hero banner crossfade when switching selected games
std::string g_hero_cur_key;
std::string g_hero_prev_key;
float g_hero_xfade_t = 1.0f;  // 0.0 -> 1.0 over 0.34s
// Two-step Library Delete confirmation highlight (-1 = idle)
int g_delete_confirm_idx = -1;

// Adaptive input mode (Controller vs KBM)
bool g_controller_active = true;
bool g_pad_connected = true;
int g_ptr_x = -1000, g_ptr_y = -1000;
bool g_cursor_visible = false;

// Toast notification banner
std::wstring g_toast_msg;
float g_toast_ttl = 0.0f;
float g_toast_max = 3.2f;

// Real storage telemetry
double g_storage_used_gb = 0.0;
double g_storage_total_gb = 0.0;
std::vector<std::wstring> g_usb_volumes;
std::vector<ui_usb_item> g_usb_items;
bool g_usb_installing = false;
float g_usb_install_pct = 0.0f;
std::wstring g_usb_install_label;
int g_lib_filter = 0;  // 0 = All Games shelf, 1 = USB / Drives downloads
std::string g_lib_platform;  // with filter 0: "" = every platform, else one id
int g_usb_selected = 0;

// Live upload progress
uint64_t g_upload_done = 0;
uint64_t g_upload_total = 0;
std::wstring g_upload_label;

// Interactive tools list on Tools screen
std::vector<ui_tool_item> g_tools;
int g_tool_selected = 0;
std::wstring g_tool_result;

// Steam state
int g_steam_selected = 0;
std::vector<ui_steam_item> g_steam_items;
// GOG tab
std::vector<ui_gog_item> g_gog_items;
int g_gog_selected = 0;
bool g_gog_signed_in = false;
std::wstring g_gog_status;
std::string g_gog_qr_text;
uint8_t g_gog_qr[qrcodegen_BUFFER_LEN_MAX];
int g_gog_qr_size = 0;
// Shown beta per Steam game (index into ui_steam_item::betas).
std::map<unsigned, int> g_steam_beta_idx;
std::vector<ui_steam_item> g_steam_library;
int g_steam_filter = 0;
constexpr const wchar_t* k_steam_filters[] = {L"Library", L"Installed", L"Downloads"};
size_t g_steam_installed = 0;
size_t g_steam_downloading = 0;

void filter_steam_items(unsigned selected_app) {
  g_steam_items.clear();
  for (const auto& item : g_steam_library) {
    if ((g_steam_filter == 1 && !item.installed) ||
        (g_steam_filter == 2 && !item.downloading && !item.queued)) continue;
    g_steam_items.push_back(item);
  }
  const auto selected = std::find_if(g_steam_items.begin(), g_steam_items.end(),
      [selected_app](const auto& item) { return item.app_id == selected_app; });
  if (selected != g_steam_items.end())
    g_steam_selected = static_cast<int>(selected - g_steam_items.begin());
  else
    g_steam_selected = std::clamp(g_steam_selected, 0,
                                std::max(0, static_cast<int>(g_steam_items.size()) - 1));
}

bool g_steam_signed_in = false;
uint64_t g_steam_id64 = 0;
std::wstring g_steam_persona;
std::wstring g_steam_status_line = L"Sign in with Steam QR to browse & download purchases";
std::vector<ui_steam_friend> g_steam_friends;
std::vector<ui_steam_ach> g_steam_achs;
int g_qm_selected = 0;

// Scale helpers anchored to 1440x810 design coordinates (16:9)
inline float sx(float v) { return v * (g_w / 1440.0f); }
inline float sy(float v) { return v * (g_h / 810.0f); }
inline float sc(float v) { return v * std::min(g_w / 1440.0f, g_h / 810.0f); }

// Game art is Steam's 600x900 portrait poster (2:3). One layout per screen,
// shared by drawing, mouse hit-testing and controller navigation.
constexpr float kPosterAspect = 1.5f;  // height / width

struct shelf_layout {
  float card_w, card_h, gap;
  int count;  // posters visible in the home row
};
// Home row: posters as tall as the space between the hero and the footer
// allows; as many as fit across, spread edge to edge.
inline shelf_layout home_shelf_layout(float full_w) {
  shelf_layout l{};
  l.card_h = sy(206.0f);
  l.card_w = l.card_h / kPosterAspect;
  const float min_gap = sx(14.0f);  // 9 posters across at 1440x810
  l.count = std::max(1, (int)((full_w + min_gap) / (l.card_w + min_gap)));
  l.gap = l.count > 1 ? (full_w - l.count * l.card_w) / (float)(l.count - 1) : 0.0f;
  return l;
}

struct grid_layout {
  int cols, vis_rows;
  float x0, gpad, cgap, rgap, cw, ch;
};
// Library grid (Big Picture style): two full-width rows of posters in the
// content area, as many columns as fit, gaps spread edge to edge.
constexpr int kLibCols = 7;  // tiles per row, at every resolution
constexpr float kLibTileAspect = 1.0f;  // Library tiles are square (height / width)
inline grid_layout library_grid_layout(float x0, float full_w, float grid_h) {
  grid_layout l{};
  l.x0 = x0;
  l.cols = kLibCols;
  l.gpad = sy(12.0f);  // room for the selected tile to grow
  // PS4-style: tiles nearly touching (5 px), rows likewise.
  l.rgap = sy(5.0f);
  l.cgap = sx(5.0f);
  const float avail_h = grid_h - 2.0f * l.gpad;
  // As wide as 7 across allows, but never so tall that two rows don't fit;
  // the top of a third row peeks in below.
  const float cw_by_width = (full_w - (l.cols - 1) * l.cgap) / (float)l.cols;
  const float cw_by_height = std::max(1.0f, (avail_h - l.rgap) * 0.5f) / kLibTileAspect;
  l.cw = std::min(cw_by_width, cw_by_height);
  l.ch = l.cw * kLibTileAspect;
  l.x0 = x0 + (full_w - l.cols * l.cw - (l.cols - 1) * l.cgap) * 0.5f;  // centred
  l.vis_rows = std::max(1, (int)((avail_h + l.rgap) / (l.ch + l.rgap)));
  return l;
}
// Vertical scroll of the Library grid, in rows: the first fully visible row
// follows the selection one row at a time; g_lib_scroll eases toward it.
int g_lib_first_row = 0;
float g_lib_scroll = 0.0f;
inline void lib_follow_selection(int sel_row, int vis_rows, int total_rows) {
  if (sel_row < g_lib_first_row) g_lib_first_row = sel_row;
  if (sel_row > g_lib_first_row + vis_rows - 1) g_lib_first_row = sel_row - vis_rows + 1;
  g_lib_first_row = std::clamp(g_lib_first_row, 0, std::max(0, total_rows - vis_rows));
}

// Library collections: ALL GAMES, one per platform when the shelf holds
// more than one, then USB / DRIVES.
struct lib_tab {
  std::string platform;  // "" = all games, "usb" = USB / Drives
  std::wstring label;
};
constexpr int kMaxLibTabs = 8;
std::vector<lib_tab> lib_tabs() {
  std::vector<lib_tab> tabs;
  wchar_t buf[64];
  swprintf(buf, 64, L"ALL GAMES  %zu", g_games.size());
  tabs.push_back({"", buf});
  std::vector<std::pair<std::string, int>> present;
  for (const auto& id : platform_order()) {
    int n = 0;
    for (const auto& g : g_games) n += (g.platform == id);
    if (n) present.push_back({id, n});
  }
  if (present.size() > 1) {
    for (const auto& p : present) {
      swprintf(buf, 64, L"%ls  %d", platform_label(p.first), p.second);
      tabs.push_back({p.first, buf});
    }
  }
  swprintf(buf, 64, L"USB / DRIVES  %zu", g_usb_items.size());
  tabs.push_back({"usb", buf});
  if ((int)tabs.size() > kMaxLibTabs) tabs.erase(tabs.begin() + kMaxLibTabs - 1, tabs.end() - 1);
  return tabs;
}
int lib_active_tab(const std::vector<lib_tab>& tabs) {
  for (int i = 0; i < (int)tabs.size(); ++i) {
    if (g_lib_filter == 1 ? tabs[i].platform == "usb"
                          : tabs[i].platform == g_lib_platform)
      return i;
  }
  return 0;
}
void lib_select_tab(const lib_tab& t) {
  if (t.platform == "usb") {
    g_lib_filter = 1;
  } else {
    g_lib_filter = 0;
    g_lib_platform = t.platform;
  }
}
// Global game indices shown in the active games collection.
std::vector<int> lib_view() {
  std::vector<int> v;
  for (int i = 0; i < (int)g_games.size(); ++i)
    if (g_lib_platform.empty() || g_games[i].platform == g_lib_platform) v.push_back(i);
  return v;
}

// Every rectangle on the Library screen, shared by drawing and hit-testing.
struct library_layout {
  float pad_x, full_w;
  int tab_n;
  float tab_y, tab_h, tab_x[kMaxLibTabs], tab_w[kMaxLibTabs];  // collection tabs
  float act_y, act_h, act_x[4], act_w[4];      // Rescan / Pick / LAN / Steam
  float grid_y, grid_h;                        // tile grid / USB list
  float bar_y, bar_h;                          // header: selected title + details
  float btn_y, btn_h, btn_x[4], btn_w[4];      // Play / Exe / Input / Uninstall
};
inline library_layout lib_layout(const std::vector<lib_tab>& tabs) {
  library_layout l{};
  l.pad_x = sx(44.0f);
  l.full_w = g_w - 2.0f * l.pad_x;
  l.tab_y = sy(110.0f);
  l.tab_h = sy(40.0f);
  l.tab_n = std::min((int)tabs.size(), kMaxLibTabs);
  float tx = l.pad_x + sx(4.0f);
  for (int i = 0; i < l.tab_n; ++i) {
    // ~11.5 design px per uppercase char at the 18pt nav font, plus padding
    l.tab_x[i] = tx;
    l.tab_w[i] = sx(10.5f) * (float)tabs[i].label.size() + sx(36.0f);
    tx += l.tab_w[i] + sx(10.0f);
  }
  l.act_y = sy(112.0f);
  l.act_h = sy(34.0f);
  const float aw[4] = {sx(150.0f), sx(124.0f), sx(134.0f), sx(88.0f)};
  float ax = l.pad_x + l.full_w;
  for (int i = 3; i >= 0; --i) {
    ax -= aw[i];
    l.act_x[i] = ax;
    l.act_w[i] = aw[i];
    ax -= sx(10.0f);
  }
  // PS4-style header under the tabs: title, details, then the buttons.
  l.bar_y = sy(160.0f);
  l.bar_h = sy(84.0f);
  l.btn_h = sy(44.0f);
  l.btn_y = sy(252.0f);
  const float bw[4] = {sx(150.0f), sx(170.0f), sx(170.0f), sx(150.0f)};
  float bx = l.pad_x + sx(4.0f);
  for (int i = 0; i < 4; ++i) {
    l.btn_x[i] = bx;
    l.btn_w[i] = bw[i];
    bx += bw[i] + sx(12.0f);
  }
  l.grid_y = sy(312.0f);
  l.grid_h = sy(752.0f) - l.grid_y;
  return l;
}
int g_lib_cols = 7;  // last drawn Library column count (controller up/down)

inline bool ptr_in(float l, float t, float w, float h) {
  return !g_controller_active && g_ptr_x >= l && g_ptr_y >= t &&
         g_ptr_x < l + w && g_ptr_y < t + h;
}

inline float ease_out_quart(float p) {
  const float inv = 1.0f - std::clamp(p, 0.0f, 1.0f);
  return 1.0f - inv * inv * inv * inv;
}

// Hardware-accelerated Direct2D entrance choreography scope (slide + scale + fade).
// Zero-cost fast path once settled (clock >= delay + dur).
struct anim_scope {
  bool pushed = false;
  bool visible = true;
  D2D1::Matrix3x2F prev_xf = D2D1::Matrix3x2F::Identity();

  anim_scope(float clock, float delay, float dur, float dx, float dy,
             float scale_from = 1.0f, float cx = 0.0f, float cy = 0.0f) {
    if (clock >= delay + dur) return;
    if (clock <= delay) {
      visible = false;
      return;
    }
    const float p =
        std::clamp((clock - delay) / std::max(0.01f, dur), 0.0f, 1.0f);
    const float e = ease_out_quart(p);
    const float alpha = std::clamp(p * 1.45f, 0.0f, 1.0f);
    const float tx = dx * (1.0f - e);
    const float ty = dy * (1.0f - e);
    const float s = scale_from + (1.0f - scale_from) * e;

    g_ctx->GetTransform(&prev_xf);
    D2D1::Matrix3x2F xf = D2D1::Matrix3x2F::Translation(tx, ty);
    if (fabsf(s - 1.0f) > 0.0005f) {
      xf = D2D1::Matrix3x2F::Scale(s, s, D2D1::Point2F(cx, cy)) * xf;
    }
    g_ctx->SetTransform(xf * prev_xf);

    D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
        D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
        D2D1::IdentityMatrix(), alpha, nullptr, D2D1_LAYER_OPTIONS1_NONE);
    g_ctx->PushLayer(lp, nullptr);
    pushed = true;
  }

  ~anim_scope() {
    if (pushed) {
      g_ctx->PopLayer();
      g_ctx->SetTransform(prev_xf);
    }
  }
};

void text_out(IDWriteTextFormat* fmt, float x, float y, float w, float h,
              const wchar_t* s, ID2D1Brush* br,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
              DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR) {
  if (!fmt || !s || !br || w <= 1.0f || h <= 1.0f) return;
  fmt->SetTextAlignment(align);
  fmt->SetParagraphAlignment(valign);
  D2D1_RECT_F r{x, y, x + w, y + h};
  g_ctx->DrawText(s, (UINT32)wcslen(s), fmt, r, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// Strict single-line text with DirectWrite ellipsis trimming ("...") so text
// NEVER wraps out of its container or clips ugly mid-glyph.
void text_out_line(IDWriteTextFormat* fmt, float x, float y, float w, float h,
                   const wchar_t* s, ID2D1Brush* br,
                   DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING,
                   DWRITE_PARAGRAPH_ALIGNMENT valign = DWRITE_PARAGRAPH_ALIGNMENT_NEAR,
                   bool shadow = false) {
  if (!fmt || !s || !br || !g_dw || w <= 2.0f || h <= 2.0f) return;
  const UINT32 len = (UINT32)wcslen(s);
  if (len == 0) return;
  IDWriteTextLayout* layout = nullptr;
  if (FAILED(g_dw->CreateTextLayout(s, len, fmt, w, h, &layout)) || !layout) {
    text_out(fmt, x, y, w, h, s, br, align, valign);
    return;
  }
  layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  layout->SetTextAlignment(align);
  layout->SetParagraphAlignment(valign);
  IDWriteInlineObject* ell = nullptr;
  if (SUCCEEDED(g_dw->CreateEllipsisTrimmingSign(fmt, &ell)) && ell) {
    DWRITE_TRIMMING tr{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    layout->SetTrimming(&tr, ell);
    ell->Release();
  }
  if (shadow && g_br_shadow) {
    g_ctx->DrawTextLayout({x, y + sc(2.0f)}, layout, g_br_shadow,
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
  }
  g_ctx->DrawTextLayout({x, y}, layout, br, D2D1_DRAW_TEXT_OPTIONS_CLIP);
  layout->Release();
}

float measure_text_width(IDWriteTextFormat* fmt, const wchar_t* s) {
  if (!fmt || !s || !g_dw || !*s) return 0.0f;
  IDWriteTextLayout* layout = nullptr;
  if (FAILED(g_dw->CreateTextLayout(s, (UINT32)wcslen(s), fmt, 4096.0f, 200.0f,
                                    &layout)) ||
      !layout)
    return 0.0f;
  layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
  DWRITE_TEXT_METRICS m{};
  layout->GetMetrics(&m);
  layout->Release();
  return m.widthIncludingTrailingWhitespace;
}

void fill_rrect(float x, float y, float w, float h, float rad, ID2D1Brush* br) {
  D2D1_ROUNDED_RECT rr{{x, y, x + w, y + h}, rad, rad};
  g_ctx->FillRoundedRectangle(&rr, br);
}

void stroke_rrect(float x, float y, float w, float h, float rad, ID2D1Brush* br,
                  float stroke_w = 1.2f) {
  D2D1_ROUNDED_RECT rr{{x, y, x + w, y + h}, rad, rad};
  g_ctx->DrawRoundedRectangle(&rr, br, stroke_w);
}

void draw_top_specular_rim(float x, float y, float w, float rad, float alpha = 0.24f) {
  const float inset = std::min(rad * 0.85f, w * 0.22f);
  D2D1_GRADIENT_STOP st[3] = {
      {0.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)},
      {0.5f, D2D1::ColorF(1.0f, 1.0f, 1.0f, alpha)},
      {1.0f, D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.0f)}};
  ID2D1GradientStopCollection* gsc = nullptr;
  if (SUCCEEDED(g_ctx->CreateGradientStopCollection(st, 3, &gsc))) {
    ID2D1LinearGradientBrush* lgb = nullptr;
    if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties({x + inset, y + 1.0f},
                                                {x + w - inset, y + 1.0f}),
            gsc, &lgb))) {
      g_ctx->DrawLine({x + inset, y + sc(1.2f)}, {x + w - inset, y + sc(1.2f)},
                      lgb, sc(1.4f));
      lgb->Release();
    }
    gsc->Release();
  }
}

void draw_scrollbar(float x, float y, float h, int start, int vis, int total) {
  if (total <= vis || vis <= 0 || h <= 20.0f) return;
  const float trk_w = sx(5.0f);
  fill_rrect(x, y, trk_w, h, trk_w * 0.5f, g_br_pill_bg);
  const float thumb_h = std::max(sy(28.0f), h * ((float)vis / (float)total));
  const float max_start = (float)std::max(1, total - vis);
  const float thumb_y = y + (h - thumb_h) * ((float)start / max_start);
  fill_rrect(x, thumb_y, trk_w, thumb_h, trk_w * 0.5f, g_br_accent);
}

void draw_glass_card(float x, float y, float w, float h, float rad = 24.0f,
                     bool focused = false) {
  const float r = sc(rad);
  // Crisp luminous obsidian frosted-glass gradient
  D2D1_GRADIENT_STOP stops[2] = {
      {0.0f, D2D1::ColorF(0.145f, 0.155f, 0.192f, 0.84f)},
      {1.0f, D2D1::ColorF(0.082f, 0.088f, 0.112f, 0.90f)}};
  ID2D1GradientStopCollection* gsc = nullptr;
  if (SUCCEEDED(g_ctx->CreateGradientStopCollection(stops, 2, &gsc))) {
    ID2D1LinearGradientBrush* lgb = nullptr;
    if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties({x, y}, {x, y + h}), gsc,
            &lgb))) {
      fill_rrect(x, y, w, h, r, lgb);
      lgb->Release();
    }
    gsc->Release();
  } else {
    fill_rrect(x, y, w, h, r, g_br_glass);
  }
  draw_top_specular_rim(x, y, w, r, focused ? 0.42f : 0.22f);
  stroke_rrect(x, y, w, h, r, focused ? g_br_white : g_br_border,
               focused ? sc(2.4f) : sc(1.2f));
}

void draw_champagne_pill(float x, float y, float w, float h) {
  const float r = h * 0.5f;
  D2D1_GRADIENT_STOP stops[2] = {
      {0.0f, D2D1::ColorF(0.905f, 0.855f, 0.835f, 1.0f)},  // luminous pearl-champagne
      {1.0f, D2D1::ColorF(0.796f, 0.725f, 0.702f, 1.0f)}}; // warm champagne
  ID2D1GradientStopCollection* gsc = nullptr;
  if (SUCCEEDED(g_ctx->CreateGradientStopCollection(stops, 2, &gsc))) {
    ID2D1LinearGradientBrush* lgb = nullptr;
    if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties({x, y}, {x, y + h}), gsc,
            &lgb))) {
      fill_rrect(x, y, w, h, r, lgb);
      lgb->Release();
    }
    gsc->Release();
  } else {
    fill_rrect(x, y, w, h, r, g_br_accent);
  }
  draw_top_specular_rim(x, y, w, r, 0.45f);
}

// Crisp Xbox Controller face button badge (ONLY drawn when controller active!)
void draw_xbox_btn(float cx, float cy, float radius, wchar_t letter,
                   ID2D1SolidColorBrush* fill_br, bool dark_text = true) {
  if (!g_controller_active) return;
  D2D1_ELLIPSE el{{cx, cy}, radius, radius};
  g_ctx->FillEllipse(&el, fill_br);
  wchar_t s[2] = {letter, 0};
  text_out(g_f_btn, cx - radius, cy - radius, radius * 2.0f, radius * 2.0f, s,
           dark_text ? g_br_ink : g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

// Bumper pill badge [LB] / [RB] (ONLY drawn when controller active!)
void draw_bumper_pill(float x, float y, float w, float h, const wchar_t* label) {
  if (!g_controller_active) return;
  fill_rrect(x, y, w, h, h * 0.45f, g_br_pill_bg);
  stroke_rrect(x, y, w, h, h * 0.45f, g_br_border_hi, sc(1.0f));
  text_out(g_f_btn, x, y, w, h, label, g_br_sub, DWRITE_TEXT_ALIGNMENT_CENTER,
           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

// Fetch or lazily upload a game's cover art bitmap to Direct2D
ID2D1Bitmap* get_cover_bitmap(const std::string& key_utf8) {
  if (key_utf8.empty() || !g_ctx) return nullptr;
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  uint64_t ver = 0;
  auto it = g_cover_bmps.find(key_utf8);
  if (!cover_art_get_bgra(key_utf8, nullptr, &w, &h, &ver)) {
    return (it != g_cover_bmps.end()) ? it->second.bmp : nullptr;
  }
  if (it != g_cover_bmps.end() && it->second.bmp && it->second.version == ver) {
    return it->second.bmp;
  }
  if (!cover_art_get_bgra(key_utf8, &bgra, &w, &h, &ver) || w == 0 || h == 0) {
    return nullptr;
  }
  D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                        D2D1_ALPHA_MODE_PREMULTIPLIED));
  ID2D1Bitmap* bmp = nullptr;
  if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(w, h), bgra.data(), w * 4,
                                    props, &bmp))) {
    auto& entry = g_cover_bmps[key_utf8];
    if (entry.bmp) entry.bmp->Release();
    entry.bmp = bmp;
    entry.version = ver;
    entry.w = w;
    entry.h = h;
    return bmp;
  }
  return nullptr;
}

// Fetch or lazily upload a game's HD Hero banner bitmap (1920px library_hero / 1080p art)
// Square Library tile art (nullptr when the game has none yet).
ID2D1Bitmap* get_square_bitmap(const std::string& key_utf8) {
  if (key_utf8.empty() || !g_ctx) return nullptr;
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  uint64_t ver = 0;
  auto it = g_square_bmps.find(key_utf8);
  if (!cover_art_get_square_bgra(key_utf8, nullptr, &w, &h, &ver)) {
    return (it != g_square_bmps.end()) ? it->second.bmp : nullptr;
  }
  if (it != g_square_bmps.end() && it->second.bmp && it->second.version == ver &&
      it->second.w == w && it->second.h == h) {
    return it->second.bmp;
  }
  if (!cover_art_get_square_bgra(key_utf8, &bgra, &w, &h, &ver) || w == 0 || h == 0) {
    return nullptr;
  }
  D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                        D2D1_ALPHA_MODE_PREMULTIPLIED));
  ID2D1Bitmap* bmp = nullptr;
  if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(w, h), bgra.data(), w * 4,
                                    props, &bmp))) {
    auto& entry = g_square_bmps[key_utf8];
    if (entry.bmp) entry.bmp->Release();
    entry.bmp = bmp;
    entry.version = ver;
    entry.w = w;
    entry.h = h;
    return bmp;
  }
  return nullptr;
}

// The game exe's own icon (nullptr when it has none / not read yet).
ID2D1Bitmap* get_icon_bitmap(const std::string& key_utf8) {
  if (key_utf8.empty() || !g_ctx) return nullptr;
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  uint64_t ver = 0;
  auto it = g_icon_bmps.find(key_utf8);
  if (!cover_art_get_icon_bgra(key_utf8, nullptr, &w, &h, &ver))
    return (it != g_icon_bmps.end()) ? it->second.bmp : nullptr;
  if (it != g_icon_bmps.end() && it->second.bmp && it->second.version == ver &&
      it->second.w == w && it->second.h == h)
    return it->second.bmp;
  if (!cover_art_get_icon_bgra(key_utf8, &bgra, &w, &h, &ver) || w == 0 || h == 0)
    return nullptr;
  D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ID2D1Bitmap* bmp = nullptr;
  if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(w, h), bgra.data(), w * 4, props, &bmp))) {
    auto& entry = g_icon_bmps[key_utf8];
    if (entry.bmp) entry.bmp->Release();
    entry.bmp = bmp;
    entry.version = ver;
    entry.w = w;
    entry.h = h;
    return bmp;
  }
  return nullptr;
}

// 460x215 Steam header art (nullptr when the game has none yet).
ID2D1Bitmap* get_header_bitmap(const std::string& key_utf8) {
  if (key_utf8.empty() || !g_ctx) return nullptr;
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  uint64_t ver = 0;
  auto it = g_header_bmps.find(key_utf8);
  if (!cover_art_get_header_bgra(key_utf8, nullptr, &w, &h, &ver))
    return (it != g_header_bmps.end()) ? it->second.bmp : nullptr;
  if (it != g_header_bmps.end() && it->second.bmp && it->second.version == ver &&
      it->second.w == w && it->second.h == h)
    return it->second.bmp;
  if (!cover_art_get_header_bgra(key_utf8, &bgra, &w, &h, &ver) || w == 0 || h == 0)
    return nullptr;
  D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
  ID2D1Bitmap* bmp = nullptr;
  if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(w, h), bgra.data(), w * 4, props, &bmp))) {
    auto& entry = g_header_bmps[key_utf8];
    if (entry.bmp) entry.bmp->Release();
    entry.bmp = bmp;
    entry.version = ver;
    entry.w = w;
    entry.h = h;
    return bmp;
  }
  return nullptr;
}

ID2D1Bitmap* get_hero_bitmap(const std::string& key_utf8) {
  if (key_utf8.empty() || !g_ctx) return nullptr;
  std::vector<uint8_t> bgra;
  unsigned w = 0, h = 0;
  uint64_t ver = 0;
  auto it = g_hero_bmps.find(key_utf8);
  if (!cover_art_get_hero_bgra(key_utf8, nullptr, &w, &h, &ver)) {
    return (it != g_hero_bmps.end()) ? it->second.bmp : nullptr;
  }
  if (it != g_hero_bmps.end() && it->second.bmp && it->second.version == ver &&
      it->second.w == w && it->second.h == h) {
    return it->second.bmp;
  }
  if (!cover_art_get_hero_bgra(key_utf8, &bgra, &w, &h, &ver) || w == 0 || h == 0) {
    return nullptr;
  }
  D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                        D2D1_ALPHA_MODE_PREMULTIPLIED));
  ID2D1Bitmap* bmp = nullptr;
  if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(w, h), bgra.data(), w * 4,
                                    props, &bmp))) {
    auto& entry = g_hero_bmps[key_utf8];
    if (entry.bmp) entry.bmp->Release();
    entry.bmp = bmp;
    entry.version = ver;
    entry.w = w;
    entry.h = h;
    return bmp;
  }
  return nullptr;
}

// Draw bitmap aspect-filled inside a clipped rounded rectangle using
// High-Quality Cubic interpolation for razor-sharp art at any TV resolution.
void draw_clipped_cover(ID2D1Bitmap* bmp, float x, float y, float w, float h,
                        float rad, float opacity = 1.0f,
                        bool bottom_scrim = false, bool anchor_top = false) {
  if (!bmp || !g_factory) return;
  ID2D1RoundedRectangleGeometry* geom = nullptr;
  D2D1_ROUNDED_RECT rr{{x, y, x + w, y + h}, rad, rad};
  if (FAILED(g_factory->CreateRoundedRectangleGeometry(&rr, &geom))) return;

  D2D1_LAYER_PARAMETERS1 lp = D2D1::LayerParameters1(
      D2D1::RectF(x, y, x + w, y + h), geom, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
      D2D1::IdentityMatrix(), opacity, nullptr, D2D1_LAYER_OPTIONS1_NONE);
  g_ctx->PushLayer(lp, nullptr);

  const D2D1_SIZE_F bs = bmp->GetSize();
  const float dst_ar = w / std::max(1.0f, h);
  const float src_ar = bs.width / std::max(1.0f, bs.height);
  D2D1_RECT_F src{0, 0, bs.width, bs.height};
  if (src_ar > dst_ar) {
    float nw = bs.height * dst_ar;
    src.left = (bs.width - nw) * 0.5f;
    src.right = src.left + nw;
  } else {
    float nh = bs.width / dst_ar;
    // anchor_top: keep the top of a tall poster (where its logo usually is)
    src.top = anchor_top ? 0.0f : (bs.height - nh) * 0.5f;
    src.bottom = src.top + nh;
  }
  D2D1_RECT_F dst{x, y, x + w, y + h};
  g_ctx->DrawBitmap(bmp, &dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                    &src);

  if (bottom_scrim) {
    // Seamless bottom title scrim clipped strictly inside the card's rounded corners
    D2D1_GRADIENT_STOP bfade[3] = {
        {0.00f, D2D1::ColorF(0.03f, 0.04f, 0.06f, 0.00f)},
        {0.55f, D2D1::ColorF(0.03f, 0.04f, 0.06f, 0.34f)},
        {1.00f, D2D1::ColorF(0.02f, 0.03f, 0.05f, 0.86f)}};
    ID2D1GradientStopCollection* gsc = nullptr;
    if (SUCCEEDED(g_ctx->CreateGradientStopCollection(bfade, 3, &gsc))) {
      ID2D1LinearGradientBrush* lgb = nullptr;
      if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
              D2D1::LinearGradientBrushProperties({x, y + h * 0.42f},
                                                  {x, y + h}),
              gsc, &lgb))) {
        g_ctx->FillRectangle(D2D1::RectF(x, y + h * 0.42f, x + w, y + h), lgb);
        lgb->Release();
      }
      gsc->Release();
    }
  }

  g_ctx->PopLayer();
  geom->Release();
}

// Background is rendered by the 60 FPS D3D11 HLSL PSP XMB silk-wave shader in
// swapchain.cpp — keep the top luminous and clean so the nav bar pops brightly.
void draw_ambient_background() {
  D2D1_GRADIENT_STOP st[2] = {
      {0.0f, D2D1::ColorF(0.03f, 0.035f, 0.05f, 0.16f)},
      {1.0f, D2D1::ColorF(0.03f, 0.035f, 0.05f, 0.0f)}};
  ID2D1GradientStopCollection* gsc = nullptr;
  if (SUCCEEDED(g_ctx->CreateGradientStopCollection(st, 2, &gsc))) {
    ID2D1LinearGradientBrush* lgb = nullptr;
    if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties({0, 0}, {0, sy(90.0f)}), gsc,
            &lgb))) {
      g_ctx->FillRectangle(D2D1::RectF(0, 0, g_w, sy(90.0f)), lgb);
      lgb->Release();
    }
    gsc->Release();
  }
}

// Draw crisp vector Wi-Fi arcs
void draw_wifi_icon(float cx, float cy, float size, bool online) {
  ID2D1SolidColorBrush* br = online ? g_br_white : g_br_dim;
  D2D1_ELLIPSE dot{{cx, cy + size * 0.34f}, size * 0.10f, size * 0.10f};
  g_ctx->FillEllipse(&dot, br);
  if (!g_factory) return;
  const float radii[3] = {size * 0.28f, size * 0.50f, size * 0.72f};
  for (int i = 0; i < 3; ++i) {
    float r = radii[i];
    ID2D1PathGeometry* arc = nullptr;
    if (SUCCEEDED(g_factory->CreatePathGeometry(&arc))) {
      ID2D1GeometrySink* sink = nullptr;
      if (SUCCEEDED(arc->Open(&sink))) {
        float dx = r * 0.707f, dy = r * 0.707f;
        sink->BeginFigure({cx - dx, cy + size * 0.34f - dy},
                          D2D1_FIGURE_BEGIN_HOLLOW);
        sink->AddArc(D2D1::ArcSegment(
            {cx + dx, cy + size * 0.34f - dy}, {r, r}, 0.0f,
            D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL));
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        sink->Close();
        sink->Release();
      }
      g_ctx->DrawGeometry(arc, br, sc(2.4f));
      arc->Release();
    }
  }
}

// Draw crisp QR code centered inside (box_x, box_y, box_size, box_size)
void draw_qr_in_box(float box_x, float box_y, float box_size) {
  if (g_qr_size <= 0) return;
  const float cell = std::floor(box_size / (float)(g_qr_size + 6));
  if (cell < 1.0f) return;
  const float q = cell * (float)g_qr_size;
  const float pad = cell * 3.0f;
  const float total = q + 2.0f * pad;
  const float qx = std::floor(box_x + (box_size - total) * 0.5f) + pad;
  const float qy = std::floor(box_y + (box_size - total) * 0.5f) + pad;

  ID2D1SolidColorBrush* wbr = nullptr;
  ID2D1SolidColorBrush* bbr = nullptr;
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.96f, 0.96f, 1.0f), &wbr);
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.05f, 0.07f, 1.0f), &bbr);
  if (wbr && bbr) {
    D2D1_ROUNDED_RECT bg{{qx - pad, qy - pad, qx + q + pad, qy + q + pad},
                         sc(14.0f), sc(14.0f)};
    g_ctx->FillRoundedRectangle(&bg, wbr);
    for (int yy = 0; yy < g_qr_size; ++yy) {
      for (int xx = 0; xx < g_qr_size; ++xx) {
        if (qrcodegen_getModule(g_qr, xx, yy)) {
          D2D1_RECT_F c{qx + xx * cell, qy + yy * cell,
                        qx + (xx + 1) * cell, qy + (yy + 1) * cell};
          g_ctx->FillRectangle(&c, bbr);
        }
      }
    }
  }
  if (wbr) wbr->Release();
  if (bbr) bbr->Release();
}

// Layout geometry constants (1440x810 design grid matching TopNavigation.tsx & App.tsx)
struct nav_layout {
  float nav_x, nav_y, nav_w, nav_h;
  float tab_w;
  float wifi_cx, wifi_cy;
};

nav_layout get_nav_layout() {
  nav_layout n{};
  const float pad_x = sx(44.0f);
  const float bumper_reserve = g_controller_active ? sx(48.0f) : 0.0f;
  n.nav_x = pad_x + bumper_reserve;
  n.nav_y = sy(26.0f);
  n.nav_w = sx(940.0f) - bumper_reserve * 2.0f;
  n.nav_h = sy(58.0f);
  n.tab_w = n.nav_w / (float)UI_TAB_COUNT;
  n.wifi_cx = g_w - pad_x - sx(92.0f);
  n.wifi_cy = n.nav_y + n.nav_h * 0.5f;
  return n;
}

void draw_top_navigation() {
  const nav_layout nl = get_nav_layout();
  const int target_tab = (g_screen < UI_TAB_COUNT) ? (int)g_screen : 0;
  g_nav_pill_pos += ((float)target_tab - g_nav_pill_pos) * 0.25f;
  if (fabsf((float)target_tab - g_nav_pill_pos) < 0.005f) {
    g_nav_pill_pos = (float)target_tab;
  }

  // Group 1: Top Navigation Capsule drops smoothly from top
  {
    anim_scope nav_a(g_intro_t, 0.00f, 0.48f, 0.0f, -sy(38.0f), 0.985f,
                     nl.nav_x + nl.nav_w * 0.5f, nl.nav_y + nl.nav_h * 0.5f);
    if (nav_a.visible) {
      // Optional [LB] / [RB] shoulder bumper badges ONLY when controller active
      if (g_controller_active) {
        draw_bumper_pill(sx(44.0f), nl.nav_y + sy(12.0f), sx(40.0f), sy(34.0f), L"LB");
        draw_bumper_pill(nl.nav_x + nl.nav_w + sx(8.0f), nl.nav_y + sy(12.0f),
                         sx(40.0f), sy(34.0f), L"RB");
      }

      // Outer capsule shell — bright frosted obsidian-silver glass + top rim
      {
        D2D1_GRADIENT_STOP nst[2] = {
            {0.0f, D2D1::ColorF(0.185f, 0.198f, 0.242f, 0.86f)},
            {1.0f, D2D1::ColorF(0.105f, 0.112f, 0.142f, 0.92f)}};
        ID2D1GradientStopCollection* gsc = nullptr;
        if (SUCCEEDED(g_ctx->CreateGradientStopCollection(nst, 2, &gsc))) {
          ID2D1LinearGradientBrush* lgb = nullptr;
          if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
                  D2D1::LinearGradientBrushProperties(
                      {nl.nav_x, nl.nav_y}, {nl.nav_x, nl.nav_y + nl.nav_h}),
                  gsc, &lgb))) {
            fill_rrect(nl.nav_x, nl.nav_y, nl.nav_w, nl.nav_h, nl.nav_h * 0.5f, lgb);
            lgb->Release();
          }
          gsc->Release();
        } else {
          fill_rrect(nl.nav_x, nl.nav_y, nl.nav_w, nl.nav_h, nl.nav_h * 0.5f, g_br_glass);
        }
      }
      draw_top_specular_rim(nl.nav_x, nl.nav_y, nl.nav_w, nl.nav_h * 0.5f, 0.34f);
      stroke_rrect(nl.nav_x, nl.nav_y, nl.nav_w, nl.nav_h, nl.nav_h * 0.5f,
                   g_br_border_hi, sc(1.2f));

      // Sliding champagne-taupe pill
      const float inset = sc(7.0f);
      const float pill_x =
          nl.nav_x + inset + g_nav_pill_pos * (nl.nav_w - 2.0f * inset) / (float)UI_TAB_COUNT;
      const float pill_w = (nl.nav_w - 2.0f * inset) / (float)UI_TAB_COUNT;
      draw_champagne_pill(pill_x, nl.nav_y + inset, pill_w, nl.nav_h - 2.0f * inset);

      // 5 Primary Tabs matching TopNavigation.tsx
      const wchar_t* names[UI_TAB_COUNT] = {
          L"Home", L"Library", L"Steam", L"GOG", L"Tools", L"Settings"};
      for (int i = 0; i < UI_TAB_COUNT; ++i) {
        const float tx = nl.nav_x + inset + i * pill_w;
        const bool active = (target_tab == i);
        const bool hov = !active && ptr_in(tx, nl.nav_y, pill_w, nl.nav_h);
        if (hov) {
          fill_rrect(tx + sc(2.0f), nl.nav_y + inset, pill_w - sc(4.0f),
                     nl.nav_h - 2.0f * inset, (nl.nav_h - 2.0f * inset) * 0.5f,
                     g_br_pill_bg);
        }
        text_out(g_f_nav, tx, nl.nav_y, pill_w, nl.nav_h, names[i],
                 active ? g_br_ink : (hov ? g_br_white : g_br_sub),
                 DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        // Thin vertical divider between inactive tabs
        if (i < UI_TAB_COUNT - 1 && !active && target_tab != i + 1) {
          const float dx = tx + pill_w;
          g_ctx->DrawLine({dx, nl.nav_y + sy(18.0f)}, {dx, nl.nav_y + nl.nav_h - sy(18.0f)},
                          g_br_border, sc(1.0f));
        }
      }

      // Glowing champagne under-bar cleanly centered beneath the active tab pill
      const float ub_w = sx(66.0f);
      const float ub_h = sy(4.0f);
      const float ub_x = pill_x + (pill_w - ub_w) * 0.5f;
      fill_rrect(ub_x, nl.nav_y + nl.nav_h + sy(6.0f), ub_w, ub_h, ub_h * 0.5f,
                 g_br_accent);
    }
  }

  // Group 2: Right status cluster drops smoothly with slight parallax stagger
  {
    anim_scope stat_a(g_intro_t, 0.08f, 0.46f, sx(16.0f), -sy(30.0f), 0.96f,
                      nl.wifi_cx, nl.wifi_cy);
    if (stat_a.visible) {
      const float right_sep_x = sx(1065.0f);
      g_ctx->DrawLine({right_sep_x, nl.nav_y + sy(10.0f)},
                      {right_sep_x, nl.nav_y + nl.nav_h - sy(10.0f)},
                      g_br_border_hi, sc(1.2f));

      SYSTEMTIME st{};
      GetLocalTime(&st);
      int hr12 = st.wHour % 12;
      if (hr12 == 0) hr12 = 12;
      const wchar_t* ampm = (st.wHour >= 12) ? L"PM" : L"AM";
      static const wchar_t* kDays[7] = {L"Sun", L"Mon", L"Tue", L"Wed", L"Thu", L"Fri", L"Sat"};
      static const wchar_t* kMons[12] = {L"Jan", L"Feb", L"Mar", L"Apr", L"May", L"Jun",
                                         L"Jul", L"Aug", L"Sep", L"Oct", L"Nov", L"Dec"};
      wchar_t tbuf[32], dbuf[32];
      swprintf(tbuf, 32, L"%d:%02d %s", hr12, (int)st.wMinute, ampm);
      swprintf(dbuf, 32, L"%s, %s %d", kDays[st.wDayOfWeek % 7],
               kMons[(st.wMonth >= 1 && st.wMonth <= 12) ? st.wMonth - 1 : 0],
               (int)st.wDay);

      const float clock_w = sx(160.0f);
      const float clock_x = nl.wifi_cx - sx(34.0f) - clock_w;
      text_out(g_f_h2, clock_x, nl.nav_y + sy(2.0f), clock_w, sy(30.0f), tbuf,
               g_br_white, DWRITE_TEXT_ALIGNMENT_TRAILING);
      text_out(g_f_small, clock_x, nl.nav_y + sy(33.0f), clock_w, sy(22.0f), dbuf,
               g_br_dim, DWRITE_TEXT_ALIGNMENT_TRAILING);

      draw_wifi_icon(nl.wifi_cx, nl.wifi_cy, sc(26.0f), !g_transfer_url.empty());

      // Exact Tiramisu Mascot Avatar (avatar_bear.png) in top-right circular ring
      const float av_sz = sc(48.0f);
      const float av_x = g_w - sx(44.0f) - av_sz;
      const float av_y = nl.nav_y + (nl.nav_h - av_sz) * 0.5f;
      fill_rrect(av_x, av_y, av_sz, av_sz, av_sz * 0.5f, g_br_glass2);
      if (g_mascot_bmp) {
        draw_clipped_cover(g_mascot_bmp, av_x + sc(2.0f), av_y + sc(2.0f),
                           av_sz - sc(4.0f), av_sz - sc(4.0f), av_sz * 0.5f);
      }
      stroke_rrect(av_x, av_y, av_sz, av_sz, av_sz * 0.5f, g_br_border_hi, sc(1.3f));
    }
  }
}

// Bottom adaptive controller hint strip (ONLY drawn when controller active!)
void draw_controller_footer(const std::vector<std::pair<wchar_t, const wchar_t*>>& hints) {
  if (!g_controller_active || hints.empty()) return;
  const float bar_h = sy(34.0f);
  const float y = g_h - bar_h - sy(10.0f);
  float x = sx(44.0f);
  for (const auto& h : hints) {
    ID2D1SolidColorBrush* br = g_br_accent;
    bool dark = true;
    if (h.first == L'A') { br = g_br_xbox_a; dark = true; }
    else if (h.first == L'B') { br = g_br_xbox_b; dark = false; }
    else if (h.first == L'X') { br = g_br_xbox_x; dark = false; }
    else if (h.first == L'Y') { br = g_br_xbox_y; dark = true; }
    draw_xbox_btn(x + sc(12.0f), y + bar_h * 0.5f, sc(11.0f), h.first, br, dark);
    text_out(g_f_small, x + sc(28.0f), y, sx(190.0f), bar_h, h.second, g_br_sub,
             DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    x += sx(210.0f);
  }
}

// ============================================================================
// SCREEN 1: HOME (Exact App.tsx + IMG_4524 layout with REAL installed games)
// ============================================================================
// PS4-style Home: the selected game's art fills the screen, one row of
// square tiles (nearly touching; the selected one larger, always first),
// then its title, details and actions. Shared by drawing and hit-testing.
struct home_layout {
  float x0, row_y, big, tile_sm, gap;  // big / tile_sm: tile WIDTHS
  float aspect = 1.0f;                 // tile height / width: 1 square, 1.5 poster
  bool steam = false;                  // 2016 Steam look: green PLAY, square buttons
  float title_y, meta_y;
  float btn_y, btn_h;
  float info_y;
};
// dy shifts everything down (the Library has collection tabs above the row).
inline home_layout home_layout_get(float dy = 0.0f) {
  home_layout l{};
  l.x0 = sx(64.0f);
  l.row_y = sy(150.0f) + dy;
  l.big = sy(232.0f);
  l.tile_sm = sy(160.0f);
  l.gap = sx(5.0f);
  l.title_y = sy(398.0f) + dy;
  l.meta_y = sy(452.0f) + dy;
  l.btn_y = sy(498.0f) + dy;
  l.btn_h = sy(54.0f);
  l.info_y = sy(598.0f) + dy;
  return l;
}
// Library: tall 600x900 posters (2:3) in the same touching row, so every
// version of a game (current, Beta, Legacy, GFWL) shows its poster.
inline home_layout library_layout_get() {
  home_layout l = home_layout_get(sy(40.0f));
  l.aspect = 1.5f;
  l.big = sy(200.0f);      // 200 x 300
  l.tile_sm = sy(140.0f);  // 140 x 210
  const float below = l.row_y + l.big * l.aspect + sy(16.0f);
  const float shift = below - l.title_y;
  l.title_y += shift;
  l.meta_y += shift;
  l.btn_y += shift;
  l.info_y += shift;
  return l;
}
// x of the tile at position `pos` of the row when `sel_pos` is selected
// (the selected tile is always first; earlier ones scroll off to the left).
inline float home_tile_x(const home_layout& l, int pos, int sel_pos) {
  if (pos == sel_pos) return l.x0;
  return l.x0 + l.big + l.gap + (float)(pos - sel_pos - 1) * (l.tile_sm + l.gap);
}
// Buttons under the row, shared by drawing and hit-testing.
enum class row_btn { play, switch_exe, input, core, library, uninstall };
struct row_button {
  row_btn kind;
  float x, w;
};
inline std::vector<row_button> row_buttons(const home_layout& l, const ui_game& g,
                                           bool library_tab) {
  std::vector<row_btn> kinds = {row_btn::play};
  if (g.platform == kPlatformPC) {
    kinds.push_back(row_btn::switch_exe);
    kinds.push_back(row_btn::input);
  } else {
    kinds.push_back(row_btn::core);
  }
  if (library_tab)
    kinds.push_back(row_btn::uninstall);
  else if (g.platform != kPlatformPC)
    kinds.push_back(row_btn::library);
  std::vector<row_button> out;
  float x = l.x0;
  for (row_btn k : kinds) {
    const float w = k == row_btn::play         ? sx(170.0f)
                    : k == row_btn::switch_exe ? sx(200.0f)
                    : k == row_btn::input      ? sx(210.0f)
                    : k == row_btn::core       ? sx(200.0f)
                                               : sx(190.0f);
    out.push_back({k, x, w});
    x += w + sx(14.0f);
  }
  return out;
}

// Full-screen art of the selected game behind Home (drawn before the top
// navigation, like the Library backdrop).
void draw_home_backdrop() {
  if (g_games.empty() || g_selected < 0 || g_selected >= (int)g_games.size()) return;
  const auto& gm = g_games[g_selected];
  const float xf = ease_out_quart(std::clamp(g_hero_xfade_t, 0.0f, 1.0f));
  auto art = [](const std::string& key) {
    ID2D1Bitmap* bmp = get_hero_bitmap(key);
    return bmp ? bmp : get_cover_bitmap(key);
  };
  if (xf < 0.999f && !g_hero_prev_key.empty() && g_hero_prev_key != gm.key_utf8) {
    if (ID2D1Bitmap* prev = art(g_hero_prev_key))
      draw_clipped_cover(prev, 0, 0, g_w, g_h, 0.0f, 0.9f * (1.0f - xf));
  }
  if (ID2D1Bitmap* cur = art(gm.key_utf8)) draw_clipped_cover(cur, 0, 0, g_w, g_h, 0.0f, 0.9f * xf);
  auto shade = [&](D2D1_POINT_2F from, D2D1_POINT_2F to, float a0, float a1, float a2) {
    D2D1_GRADIENT_STOP st[3] = {{0.0f, D2D1::ColorF(0.04f, 0.04f, 0.055f, a0)},
                                {0.5f, D2D1::ColorF(0.04f, 0.04f, 0.055f, a1)},
                                {1.0f, D2D1::ColorF(0.04f, 0.04f, 0.055f, a2)}};
    ID2D1GradientStopCollection* gsc = nullptr;
    if (FAILED(g_ctx->CreateGradientStopCollection(st, 3, &gsc))) return;
    ID2D1LinearGradientBrush* lgb = nullptr;
    if (SUCCEEDED(g_ctx->CreateLinearGradientBrush(
            D2D1::LinearGradientBrushProperties(from, to), gsc, &lgb))) {
      g_ctx->FillRectangle(D2D1::RectF(0, 0, g_w, g_h), lgb);
      lgb->Release();
    }
    gsc->Release();
  };
  shade({0, 0}, {g_w, 0}, 0.86f, 0.50f, 0.12f);      // left: text stays readable
  shade({0, g_h}, {0, 0}, 0.92f, 0.20f, 0.55f);      // bottom and top
}

// The PS4-style row (tiles, title, details, buttons) for the games in
// `view` (indices into g_games). Home passes every game; the Library passes
// the active collection.
// ---- Library tab: grid of 600x900 portrait covers, 7 per row ----
struct steam_grid {
  float x0, y0, tile_w, tile_h, gap, vgap;
  int cols, rows_vis, top_row;
};
int g_lib_grid_top = 0;  // first visible grid row (kept across frames)
// Every category uses 600x900 portrait covers (the Steam / SteamGridDB
// poster; a game with only wide art gets a portrait card built from it,
// cover_art.cpp portrait_from_wide). The 460x215 banner layout stays below.
inline bool lib_banner_mode() { return false; }
inline steam_grid steam_grid_get(int sel_pos) {
  steam_grid g{};
  g.x0 = sx(52.0f);
  g.y0 = sy(172.0f);
  if (lib_banner_mode()) {
    // PC games (All Games / PC): Steam's 460x215 banners, 6 per row.
    g.cols = 6;
    g.gap = sx(16.0f);
    g.vgap = sy(16.0f);
    g.tile_w = (g_w - 2.0f * g.x0 - (float)(g.cols - 1) * g.gap) / (float)g.cols;
    g.tile_h = g.tile_w * 215.0f / 460.0f;
  } else {
    // Icon grid: each game is its exe icon at 4x (128 px at 1080p,
    // pixel-sharp), 8 large icons to a row, three rows on screen.
    g.cols = 8;
    g.gap = sx(12.0f);
    g.vgap = sy(14.0f);
    g.tile_w = (g_w - 2.0f * g.x0 - (float)(g.cols - 1) * g.gap) / (float)g.cols;
    g.tile_h = std::min(g.tile_w, sy(118.0f));
  }
  const float bottom = sy(640.0f);  // the title strip starts here
  g.rows_vis = std::max(1, (int)((bottom - g.y0 + g.vgap) / (g.tile_h + g.vgap)));
  const int sel_row = sel_pos / g.cols;
  int top = g_lib_grid_top;
  if (sel_row < top) top = sel_row;
  if (sel_row >= top + g.rows_vis) top = sel_row - g.rows_vis + 1;
  g.top_row = std::max(0, top);
  return g;
}
// The game strip under the grid (title, PLAY + actions, details).
inline home_layout steam_strip_layout() {
  home_layout l{};
  l.x0 = sx(44.0f);
  l.title_y = sy(572.0f);
  l.meta_y = sy(618.0f);
  l.btn_y = sy(656.0f);
  l.btn_h = sy(46.0f);
  l.info_y = sy(708.0f);
  l.steam = true;
  return l;
}
// Steam 2016 palette
ID2D1SolidColorBrush* steam_brush(int which) {
  static ID2D1SolidColorBrush* b[8] = {};
  static const uint32_t rgb[8] = {0x1b2838, 0x2a475e, 0x66c0f4, 0xc7d5e0,
                                  0x5c7e10, 0xa4d007, 0x171a21, 0x8f98a0};
  if (which < 0 || which > 7 || !g_ctx) return g_br_white;
  if (!b[which]) {
    const uint32_t c = rgb[which];
    g_ctx->CreateSolidColorBrush(D2D1::ColorF(((c >> 16) & 255) / 255.0f,
                                              ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, 1.0f),
                                 &b[which]);
  }
  return b[which] ? b[which] : g_br_white;
}
enum { kSteamBg = 0, kSteamPanel, kSteamBlue, kSteamText, kSteamGreenDark, kSteamGreen,
       kSteamTop, kSteamGrey };

// Per-console accent (chips, selection glow, backdrop tint).
D2D1_COLOR_F platform_rgb(const std::string& p) {
  uint32_t c = 0x16a34a;  // PC / all games: green
  if (p == "ps3") c = 0x2563eb;
  else if (p == "ps2") c = 0x3b82f6;
  else if (p == "ps1") c = 0x9ca3af;
  else if (p == "xbox") c = 0x22c55e;
  else if (p == "xbox360") c = 0x84cc16;
  return D2D1::ColorF(((c >> 16) & 255) / 255.0f, ((c >> 8) & 255) / 255.0f, (c & 255) / 255.0f, 1.0f);
}
ID2D1SolidColorBrush* tmp_brush(D2D1_COLOR_F c, float a = 1.0f) {
  static ID2D1SolidColorBrush* b = nullptr;
  if (!b && g_ctx) g_ctx->CreateSolidColorBrush(c, &b);
  if (!b) return g_br_white;
  c.a = a;
  b->SetColor(c);
  return b;
}
std::string lib_accent_platform() {
  if (!g_lib_platform.empty()) return g_lib_platform;
  if (g_selected >= 0 && g_selected < (int)g_games.size()) return g_games[g_selected].platform;
  return "pc";
}

// ---- Library: Steam 600x900 covers ----
// Every game shows its 600x900 portrait cover, all the same size. An older
// build (an older version downloaded by depot/manifest, e.g. Session 0.0.0.1)
// shows the cover Steam had at that build's date (cover_art.cpp, from the
// Internet Archive); before Steam had covers (2019) it is that day's banner
// made into a portrait card. Games with no cover fall back to the banner.
struct lib_tile {
  float x, y, w, h;
  int row;
  bool banner;
};
struct lib_flow_t {
  std::vector<lib_tile> t;  // one per view position; y is for top row = 0
  int rows = 0, rows_vis = 1, top_row = 0;
  float y0 = 0, row_h = 0, vgap = 0;
};
inline bool lib_is_banner(int game) {
  (void)game;
  return true;  // every game: its 460x215 Steam banner (Chris prefers these to covers)
}
lib_flow_t lib_flow(const std::vector<int>& view, int sel_pos) {
  lib_flow_t F;
  const float x0 = sx(52.0f), max_x = g_w - sx(52.0f), gap = sx(14.0f);
  F.y0 = sy(172.0f);
  // six 460x215 banners to a row
  F.row_h = std::floor(((max_x - x0) - 5.0f * gap) / 6.0f * 215.0f / 460.0f);
  F.vgap = sy(14.0f);
  float x = x0;
  int row = 0;
  for (int pos = 0; pos < (int)view.size(); ++pos) {
    const bool banner = lib_is_banner(view[pos]);
    const float w = std::floor(F.row_h * (banner ? 460.0f / 215.0f : 2.0f / 3.0f));
    if (x > x0 && x + w > max_x) {
      x = x0;
      ++row;
    }
    F.t.push_back({x, F.y0 + (float)row * (F.row_h + F.vgap), w, F.row_h, row, banner});
    x += w + gap;
  }
  F.rows = F.t.empty() ? 0 : F.t.back().row + 1;
  const float bottom = sy(640.0f);  // the title strip starts here
  F.rows_vis = std::max(1, (int)((bottom - F.y0 + F.vgap) / (F.row_h + F.vgap)));
  const int sel_row = (sel_pos >= 0 && sel_pos < (int)F.t.size()) ? F.t[sel_pos].row : 0;
  int top = g_lib_grid_top;
  if (sel_row < top) top = sel_row;
  if (sel_row >= top + F.rows_vis) top = sel_row - F.rows_vis + 1;
  F.top_row = std::max(0, std::min(top, std::max(0, F.rows - F.rows_vis)));
  for (auto& t : F.t) t.y -= (float)F.top_row * (F.row_h + F.vgap);
  return F;
}
int lib_sel_pos(const std::vector<int>& view) {
  for (int p = 0; p < (int)view.size(); ++p)
    if (view[p] == g_selected) return p;
  return 0;
}

void draw_steam_grid(const std::vector<int>& view) {
  const int sel_pos = lib_sel_pos(view);
  const lib_flow_t F = lib_flow(view, sel_pos);
  g_lib_grid_top = F.top_row;
  const float rad = sc(4.0f);
  for (int pass = 0; pass < 2; ++pass) {  // selected tile last, on top
    for (int pos = 0; pos < (int)view.size(); ++pos) {
      const lib_tile& T = F.t[pos];
      if (T.row < F.top_row || T.row >= F.top_row + F.rows_vis) continue;
      const bool is_sel = pos == sel_pos;
      if ((pass == 1) != is_sel) continue;
      const int i = view[pos];
      const std::string& key = g_games[i].key_utf8;
      // the art for this tile's shape, else the other shape cropped to fit
      ID2D1Bitmap* bmp = nullptr;
      if (!g_games[i].icon_only) {
        bmp = T.banner ? get_header_bitmap(key) : get_cover_bitmap(key);
        if (!bmp) bmp = T.banner ? get_cover_bitmap(key) : get_header_bitmap(key);
      }
      if (g_games[i].icon_only) {
        // imported game: its own exe icon on a plain tile, name underneath
        fill_rrect(T.x, T.y, T.w, T.h, rad, steam_brush(kSteamPanel));
        const float side = std::floor(T.h * 0.5f);
        const float ix = std::floor(T.x + (T.w - side) * 0.5f), iy = T.y + T.h * 0.12f;
        if (ID2D1Bitmap* ico = get_icon_bitmap(key)) {
          const D2D1_SIZE_U px = ico->GetPixelSize();
          g_ctx->DrawBitmap(ico, D2D1::RectF(ix, iy, ix + side, iy + side), 1.0f,
                            px.width <= 48 ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                                           : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR);
        }
        text_out_line(g_f_body, T.x + sx(10.0f), iy + side + sy(8.0f), T.w - sx(20.0f),
                      sy(34.0f), g_games[i].name.c_str(), g_br_white,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      } else if (bmp) {
        draw_clipped_cover(bmp, T.x, T.y, T.w, T.h, rad, 1.0f, false);
      } else {
        fill_rrect(T.x, T.y, T.w, T.h, rad, steam_brush(kSteamPanel));
        text_out_line(g_f_body, T.x + sx(8.0f), T.y, T.w - sx(16.0f), T.h,
                      g_games[i].name.c_str(), g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      }
      if (is_sel) {
        for (int k = 3; k >= 1; --k)  // soft glow
          stroke_rrect(T.x - sc(2.0f * k), T.y - sc(2.0f * k), T.w + sc(4.0f * k),
                       T.h + sc(4.0f * k), rad + sc(2.0f * k),
                       tmp_brush(D2D1::ColorF(0x66c0f4), 0.15f * (4 - k)), sc(3.0f));
        stroke_rrect(T.x, T.y, T.w, T.h, rad, steam_brush(kSteamBlue), sc(4.0f));
      } else if (ptr_in(T.x, T.y, T.w, T.h)) {
        stroke_rrect(T.x, T.y, T.w, T.h, rad, tmp_brush(D2D1::ColorF(0x66c0f4), 0.6f),
                     sc(1.5f));
      }
    }
  }
  // scroll hint: rows above / below
  if (F.rows > F.rows_vis) {
    wchar_t sb[48];
    swprintf(sb, 48, L"%d / %d", F.t[sel_pos].row + 1, F.rows);
    text_out_line(g_f_small, g_w - sx(144.0f), F.y0 - sy(28.0f), sx(100.0f), sy(22.0f), sb,
                  steam_brush(kSteamGrey), DWRITE_TEXT_ALIGNMENT_TRAILING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }
}

void draw_game_row(const home_layout& H, const std::vector<int>& view, bool library_tab,
                   bool draw_tiles);
void draw_game_row(const home_layout& H, const std::vector<int>& view, bool library_tab) {
  draw_game_row(H, view, library_tab, true);
}
void draw_game_row(const home_layout& H, const std::vector<int>& view, bool library_tab,
                   bool draw_tiles) {
  int sel_pos = 0;
  for (int p = 0; p < (int)view.size(); ++p)
    if (view[p] == g_selected) sel_pos = p;
  const int sel = view[sel_pos];

  // ---- tile row ----
  const float anim_clk = std::min(g_intro_t, g_tab_t);
  for (int pass = 0; pass < (draw_tiles ? 2 : 0); ++pass) {  // selected tile last, on top
    for (int pos = sel_pos; pos < (int)view.size(); ++pos) {
      const int i = view[pos];
      const bool is_sel = (pos == sel_pos);
      if ((pass == 0) == is_sel) continue;
      const float tx = home_tile_x(H, pos, sel_pos);
      if (tx > g_w) break;
      const float ts = is_sel ? H.big : H.tile_sm;
      const float th = ts * H.aspect;  // poster tiles are taller than wide
      const float ty = H.row_y;
      const bool hov = !is_sel && ptr_in(tx, ty, ts, th);
      const float rad = sc(4.0f);
      anim_scope ta(anim_clk, 0.20f + (float)(pos - sel_pos) * 0.05f, 0.40f, 0.0f, sy(30.0f),
                    0.94f, tx + ts * 0.5f, ty + th * 0.5f);
      if (!ta.visible) continue;
      const bool poster = H.aspect > 1.01f;
      // posters prefer the 600x900 cover, squares the SteamGridDB square;
      // each falls back to the other (cropped) when it is missing
      ID2D1Bitmap* first = poster ? get_cover_bitmap(g_games[i].key_utf8)
                                  : get_square_bitmap(g_games[i].key_utf8);
      ID2D1Bitmap* other = first ? nullptr
                                 : (poster ? get_square_bitmap(g_games[i].key_utf8)
                                           : get_cover_bitmap(g_games[i].key_utf8));
      if (first) {
        draw_clipped_cover(first, tx, ty, ts, th, rad, 1.0f, false);
      } else if (other) {
        draw_clipped_cover(other, tx, ty, ts, th, rad, 1.0f, false, !poster);
      } else {
        fill_rrect(tx, ty, ts, th, rad, g_br_glass2);
        text_out_line(g_f_body, tx + sx(8.0f), ty, ts - sx(16.0f), th,
                      g_games[i].name.c_str(), g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      }
      // badges bottom-right (platform for emulated games, USB for drive games)
      float bx = tx + ts - sx(54.0f);
      auto badge = [&](const wchar_t* txt) {
        fill_rrect(bx, ty + th - sy(30.0f), sx(46.0f), sy(22.0f), sy(11.0f), g_br_glass2);
        text_out_line(g_f_btn, bx, ty + th - sy(30.0f), sx(46.0f), sy(22.0f), txt, g_br_accent,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        bx -= sx(52.0f);
      };
      if (g_games[i].platform != kPlatformPC) badge(platform_label(g_games[i].platform));
      if (g_games[i].is_external) badge(L"USB");
      if (is_sel) {
        ID2D1SolidColorBrush* glow = nullptr;
        g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.90f, 0.87f, 0.86f, 0.30f), &glow);
        if (glow) {
          stroke_rrect(tx - sc(7.0f), ty - sc(7.0f), ts + sc(14.0f), th + sc(14.0f),
                       rad + sc(7.0f), glow, sc(6.0f));
          glow->Release();
        }
        stroke_rrect(tx - sc(3.5f), ty - sc(3.5f), ts + sc(7.0f), th + sc(7.0f), rad + sc(3.0f),
                     g_br_white, sc(3.0f));
      } else if (hov) {
        stroke_rrect(tx, ty, ts, th, rad, g_br_border_hi, sc(1.5f));
      }
    }
  }

  // ---- title, details, actions ----
  const auto& gm = g_games[sel];
  const bool pc = gm.platform == kPlatformPC;
  anim_scope ia(anim_clk, 0.30f, 0.40f, 0.0f, sy(16.0f), 1.0f);
  if (!ia.visible) return;
  text_out_line(g_f_hero_md, H.x0, H.title_y, g_w * 0.62f, sy(52.0f), gm.name.c_str(),
                g_br_white, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                true);
  const std::wstring where =
      gm.is_external ? (L"On " + (gm.source_badge.empty() ? std::wstring(L"USB drive")
                                                          : gm.source_badge))
                     : std::wstring(L"Installed on " DEV_W);
  std::wstring meta = std::wstring(pc ? L"PC" : platform_label(gm.platform)) + L"  ·  " +
                      gm.engine_type + L"  ·  " + where;
  if (library_tab) meta += L"  ·  " + gm.exe;
  text_out_line(g_f_body, H.x0 + sx(2.0f), H.meta_y, g_w * 0.8f, sy(30.0f), meta.c_str(),
                g_br_sub, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                true);

  for (const row_button& b : row_buttons(H, gm, library_tab)) {
    const float x = b.x, y = H.btn_y, w = b.w, h = H.btn_h;
    const bool primary = b.kind == row_btn::play;
    std::wstring label;
    wchar_t key = 0;
    ID2D1SolidColorBrush* key_br = nullptr;
    ID2D1Brush* text_br = primary ? g_br_ink : g_br_white;
    ID2D1Brush* edge_br = g_br_border_hi;
    switch (b.kind) {
      case row_btn::play:
        label = (!gm.win32_readable && gm.is_external) ? L"⬇  Install" : L"▶  Play";
        key = L'A';
        key_br = g_br_xbox_a;
        break;
      case row_btn::switch_exe:
        label = L"Switch Exe";
        key = L'X';
        key_br = g_br_xbox_x;
        break;
      case row_btn::input:
        label = L"Input: " + (gm.meta.empty() ? std::wstring(L"auto") : gm.meta);
        text_br = g_br_accent;
        break;
      case row_btn::core:
        label = L"Core: " + (gm.core_name.empty() ? std::wstring(L"none") : gm.core_name);
        text_br = g_br_accent;
        break;
      case row_btn::library:
        label = L"Library";
        break;
      case row_btn::uninstall:
        if (gm.is_external) {
          label = g_usb_installing ? L"Installing…" : L"⬇  Save to " DEV_W;
          text_br = g_br_accent;
          edge_br = g_br_accent;
        } else if (g_delete_confirm_idx == sel) {
          fill_rrect(x, y, w, h, h * 0.5f, g_br_xbox_b);
          text_out_line(g_f_nav, x, y, w, h, L"Confirm Delete?", g_br_white,
                        DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
          continue;
        } else {
          label = L"Uninstall";
          text_br = g_br_xbox_b;
          edge_br = g_br_xbox_b;
        }
        break;
    }
    if (H.steam) {
      // 2016 Steam: green PLAY, flat blue-grey buttons, small radius
      if (primary) {
        fill_rrect(x, y, w, h, sc(2.0f), steam_brush(ptr_in(x, y, w, h) ? kSteamGreen : kSteamGreenDark));
        text_br = g_br_white;
        if (label == L"▶  Play") label = L"▶  PLAY";
      } else {
        fill_rrect(x, y, w, h, sc(2.0f), steam_brush(kSteamPanel));
        if (ptr_in(x, y, w, h)) stroke_rrect(x, y, w, h, sc(2.0f), steam_brush(kSteamBlue), sc(1.1f));
        if (text_br == g_br_white || text_br == g_br_accent) text_br = steam_brush(kSteamBlue);
      }
    } else if (primary) {
      draw_champagne_pill(x, y, w, h);
    } else {
      fill_rrect(x, y, w, h, h * 0.5f, g_br_glass2);
      stroke_rrect(x, y, w, h, h * 0.5f, ptr_in(x, y, w, h) ? g_br_white : edge_br, sc(1.1f));
    }
    float tx = x, tw = w;
    if (g_controller_active && key) {
      draw_xbox_btn(x + sx(28.0f), y + h * 0.5f, sc(12.0f), key, key_br, primary);
      tx += sx(40.0f);
      tw -= sx(48.0f);
    }
    text_out_line(g_f_nav, tx, y, tw, h, label.c_str(), text_br, DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  // ---- details row ----
  const std::wstring input = gm.meta.empty() ? std::wstring(L"auto") : gm.meta;
  const std::wstring info[4][2] = {
      {L"Platform", pc ? L"PC" : gm.engine_type},
      {L"Engine", pc ? gm.engine_type : (gm.core_name.empty() ? L"—" : gm.core_name)},
      {L"Input", input},
      {L"Location", gm.is_external ? (gm.source_badge.empty() ? L"USB" : gm.source_badge)
                                   : DEV_W}};
  float ix = H.x0;
  for (const auto& kv : info) {
    text_out_line(g_f_small, ix, H.info_y, sx(220.0f), sy(22.0f), kv[0].c_str(), g_br_dim,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text_out_line(g_f_nav, ix, H.info_y + sy(24.0f), sx(220.0f), sy(28.0f), kv[1].c_str(),
                  g_br_white, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                  true);
    ix += sx(200.0f);
  }
}

void draw_home_screen() {
  const home_layout H = home_layout_get();
  const bool has_game =
      !g_games.empty() && g_selected >= 0 && g_selected < (int)g_games.size();

  if (!has_game) {
    text_out_line(g_f_hero_md, H.x0, H.title_y, g_w - 2.0f * H.x0, sy(50.0f),
                  L"No games yet", g_br_white, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text_out_line(g_f_body, H.x0, H.meta_y, g_w - 2.0f * H.x0, sy(30.0f),
                  L"Add one with LAN Transfer, a USB drive, or Steam.", g_br_dim,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_champagne_pill(H.x0, H.btn_y, sx(230.0f), H.btn_h);
    text_out_line(g_f_nav, H.x0, H.btn_y, sx(230.0f), H.btn_h, L"Add games", g_br_ink,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    draw_controller_footer({{L'A', L"Add games"}, {L'Y', L"Tools"}});
    return;
  }
  std::vector<int> all(g_games.size());
  for (int i = 0; i < (int)all.size(); ++i) all[i] = i;
  draw_game_row(H, all, false);
  const bool pc = g_games[g_selected].platform == kPlatformPC;

  // LAN transfer address / upload progress, bottom right
  if (!g_transfer_url.empty()) {
    std::wstring lan = L"LAN Transfer: " + g_transfer_url;
    if (g_upload_total > 0 && g_upload_done < g_upload_total) {
      wchar_t ub[160];
      swprintf(ub, 160, L"Uploading %d%%  ·  %ls",
               (int)((double)g_upload_done * 100.0 / (double)g_upload_total),
               g_upload_label.c_str());
      lan = ub;
    }
    text_out(g_f_small, g_w - H.x0 - sx(520.0f), sy(724.0f), sx(520.0f), sy(26.0f),
             lan.c_str(), g_br_accent, DWRITE_TEXT_ALIGNMENT_TRAILING);
  }

  draw_controller_footer(pc ? std::vector<std::pair<wchar_t, const wchar_t*>>{
                                  {L'A', L"Play"}, {L'X', L"Switch Exe"},
                                  {L'⇣', L"Library"}, {L'Y', L"Tools"}}
                            : std::vector<std::pair<wchar_t, const wchar_t*>>{
                                  {L'A', L"Play"}, {L'⇣', L"Library"}, {L'Y', L"Tools"}});
}

// ============================================================================
// SCREEN 2: LIBRARY (2-Pane Inspector + 4-Column Cover Art Grid)
// ============================================================================
void draw_library_screen() {
  const std::vector<lib_tab> tabs = lib_tabs();
  const library_layout L = lib_layout(tabs);
  const int act_tab = lib_active_tab(tabs);

  // ---- collection tabs: ALL GAMES n | PC n | PS3 n | USB / DRIVES n ----
  for (int i = 0; i < L.tab_n; ++i) {  // category chips
    const bool act = (i == act_tab);
    const bool hov = !act && ptr_in(L.tab_x[i], L.tab_y, L.tab_w[i], L.tab_h);
    const float r = L.tab_h * 0.5f;
    if (act) {
      fill_rrect(L.tab_x[i], L.tab_y, L.tab_w[i], L.tab_h, r,
                 tmp_brush(platform_rgb(tabs[i].platform.empty() || tabs[i].platform == "usb"
                                            ? "pc" : tabs[i].platform)));
    } else {
      fill_rrect(L.tab_x[i], L.tab_y, L.tab_w[i], L.tab_h, r, g_br_pill_bg);
      stroke_rrect(L.tab_x[i], L.tab_y, L.tab_w[i], L.tab_h, r,
                   hov ? g_br_border_hi : g_br_border, sc(1.0f));
    }
    text_out_line(g_f_nav, L.tab_x[i], L.tab_y, L.tab_w[i], L.tab_h, tabs[i].label.c_str(),
                  act || hov ? g_br_white : g_br_sub, DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  // ---- add-game actions (were the left rail) ----
  constexpr const wchar_t* act_lbl[4] = {L"↻  Rescan USB", L"Pick Folder",
                                         L"LAN Transfer", L"Steam"};
  for (int i = 0; i < 4; ++i) {
    const bool hov = ptr_in(L.act_x[i], L.act_y, L.act_w[i], L.act_h);
    fill_rrect(L.act_x[i], L.act_y, L.act_w[i], L.act_h, L.act_h * 0.5f,
               hov ? g_br_glass2 : g_br_pill_bg);
    stroke_rrect(L.act_x[i], L.act_y, L.act_w[i], L.act_h, L.act_h * 0.5f,
                 hov ? g_br_border_hi : g_br_border, sc(1.0f));
    text_out_line(g_f_small, L.act_x[i], L.act_y, L.act_w[i], L.act_h, act_lbl[i],
                  g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  // ---- bottom action bar (shared frame) ----
  auto draw_bar_btn = [&](int i, const wchar_t* label, ID2D1Brush* text_br,
                          ID2D1Brush* edge_br, bool primary, wchar_t pad_key,
                          ID2D1SolidColorBrush* key_br) {
    const float x = L.btn_x[i], y = L.btn_y, w = L.btn_w[i], h = L.btn_h;
    const bool hov = ptr_in(x, y, w, h);
    if (primary) {
      draw_champagne_pill(x, y, w, h);
    } else {
      fill_rrect(x, y, w, h, h * 0.5f, g_br_glass2);
      stroke_rrect(x, y, w, h, h * 0.5f, hov ? g_br_white : edge_br, sc(1.1f));
    }
    float tx = x, tw = w;
    if (g_controller_active && pad_key) {
      draw_xbox_btn(x + sx(22.0f), y + h * 0.5f, sc(10.0f), pad_key, key_br, primary);
      tx += sx(34.0f);
      tw -= sx(40.0f);
    }
    text_out_line(g_f_small, tx, y, tw, h, label, text_br,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  };

  if (g_lib_filter == 1) {
    // ================= USB / DRIVES collection =================
    if (g_usb_items.empty()) {
      text_out_line(g_f_h2, L.pad_x, L.grid_y + L.grid_h * 0.36f, L.full_w, sy(36.0f),
                    g_usb_volumes.empty() ? L"No USB drive detected"
                                          : L"No game folders, .zip or .iso files found",
                    g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER);
      text_out_line(g_f_body, L.pad_x, L.grid_y + L.grid_h * 0.36f + sy(44.0f), L.full_w,
                    sy(30.0f),
                    L"Plug in an NTFS or exFAT drive, or use Pick Folder above.",
                    g_br_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
    } else {
      const float row_h = sy(62.0f);
      const int max_vis = std::max(1, (int)(L.grid_h / row_h));
      const int n = (int)g_usb_items.size();
      const int start = (n > max_vis)
                            ? std::clamp(g_usb_selected - max_vis / 2, 0, n - max_vis)
                            : 0;
      for (int i = start; i < n && (i - start) < max_vis; ++i) {
        const float rx = L.pad_x, ry = L.grid_y + (i - start) * row_h;
        const float rw = L.full_w, rh = row_h - sy(8.0f);
        const bool sel = (i == g_usb_selected);
        const bool hov = !sel && ptr_in(rx, ry, rw, rh);
        fill_rrect(rx, ry, rw, rh, sc(16.0f), (sel || hov) ? g_br_glass2 : g_br_pill_bg);
        stroke_rrect(rx, ry, rw, rh, sc(16.0f), sel ? g_br_white : g_br_border,
                     sel ? sc(2.2f) : sc(1.0f));
        const auto& ui = g_usb_items[i];
        text_out_line(g_f_body, rx + sx(20.0f), ry + sy(4.0f), rw * 0.6f, sy(26.0f),
                      ui.name.c_str(), g_br_white, DWRITE_TEXT_ALIGNMENT_LEADING,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        const std::wstring meta = ui.drive_badge + L"  ·  " + ui.kind +
                                  (ui.size_str.empty() ? L"" : (L"  ·  " + ui.size_str));
        text_out_line(g_f_small, rx + sx(20.0f), ry + sy(28.0f), rw * 0.6f, sy(22.0f),
                      meta.c_str(), g_br_dim, DWRITE_TEXT_ALIGNMENT_LEADING,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
        text_out_line(g_f_small, rx + rw - sx(260.0f), ry, sx(240.0f), rh,
                      ui.installed_internal ? L"Installed on " DEV_W L" ✓" : L"Not installed",
                      ui.installed_internal ? g_br_accent : g_br_dim,
                      DWRITE_TEXT_ALIGNMENT_TRAILING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      }
    }
    // bar: selected item + Download / Rescan / Pick
    const bool has_usb = g_usb_selected >= 0 && g_usb_selected < (int)g_usb_items.size();
    std::wstring name, sub;
    if (g_usb_installing) {
      wchar_t pb[160];
      swprintf(pb, 160, L"Installing %d%%  ·  %s", (int)(g_usb_install_pct * 100.0f),
               g_usb_install_label.c_str());
      name = pb;
    } else if (has_usb) {
      name = g_usb_items[g_usb_selected].name;
      sub = g_usb_volumes.empty() ? L"" : g_usb_volumes.front();
    } else {
      name = g_usb_volumes.empty() ? L"No USB drive" : g_usb_volumes.front();
    }
    text_out_line(g_f_hero_md, L.pad_x + sx(4.0f), L.bar_y, L.full_w * 0.7f, sy(50.0f),
                  name.c_str(), g_br_white, DWRITE_TEXT_ALIGNMENT_LEADING,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    if (!sub.empty())
      text_out_line(g_f_body, L.pad_x + sx(6.0f), L.bar_y + sy(50.0f), L.full_w * 0.7f,
                    sy(28.0f), sub.c_str(), g_br_sub, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    if (g_usb_installing) {
      const float tw = L.full_w * 0.5f;
      fill_rrect(L.pad_x + sx(4.0f), L.bar_y + L.bar_h - sy(6.0f), tw, sy(4.0f),
                 sy(2.0f), g_br_pill_bg);
      fill_rrect(L.pad_x + sx(4.0f), L.bar_y + L.bar_h - sy(6.0f),
                 tw * std::clamp(g_usb_install_pct, 0.02f, 1.0f), sy(4.0f), sy(2.0f),
                 g_br_accent);
    }
    if (has_usb) {
      draw_bar_btn(0, g_usb_installing ? L"Installing…"
                      : (g_usb_items[g_usb_selected].installed_internal ? L"Re-download"
                                                                        : L"⬇  Download"),
                   g_br_ink, g_br_border_hi, true, L'A', g_br_xbox_a);
    }
    draw_bar_btn(1, L"↻  Rescan", g_br_white, g_br_border_hi, false, L'Y', g_br_xbox_y);
    draw_bar_btn(2, L"Pick Folder", g_br_white, g_br_border_hi, false, 0, nullptr);
    draw_controller_footer({{L'A', L"Download to " DEV_W},
                            {L'Y', L"Rescan USB"},
                            {L'B', L"All Games"},
                            {L'⇄', L"LT / RT  Collections"}});
    return;
  }

  // ================= games collection: the PS4-style row =================
  const std::vector<int> view = lib_view();
  if (view.empty()) {
    text_out_line(g_f_h2, L.pad_x, sy(380.0f), L.full_w, sy(36.0f),
                  L"No games in this collection", g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER);
    text_out_line(g_f_body, L.pad_x, sy(424.0f), L.full_w, sy(30.0f),
                  L"Use LAN Transfer, a USB drive, or Steam to add one.", g_br_dim,
                  DWRITE_TEXT_ALIGNMENT_CENTER);
  } else {
    draw_steam_grid(view);
    // selected game: big title, tag pills, preview art on the right
    if (g_selected >= 0 && g_selected < (int)g_games.size()) {
      const ui_game& gm = g_games[g_selected];
      const D2D1_COLOR_F acc = platform_rgb(gm.platform);
      text_out_line(g_f_hero_md, sx(52.0f), sy(644.0f), g_w * 0.62f, sy(56.0f), gm.name.c_str(),
                    g_br_white, DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER,
                    true);
      float px = sx(52.0f);
      const float py = sy(706.0f), ph = sy(26.0f);
      auto pill = [&](const std::wstring& t, bool filled) {
        if (t.empty()) return;
        const float pw = sx(9.0f) * (float)t.size() + sx(26.0f);
        fill_rrect(px, py, pw, ph, ph * 0.5f, filled ? tmp_brush(acc) : g_br_pill_bg);
        text_out_line(g_f_small, px, py, pw, ph, t.c_str(), g_br_white,
                      DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        px += pw + sx(8.0f);
      };
      pill(platform_label(gm.platform), true);
      pill(gm.version_tag, false);
      pill(gm.engine_type, false);
      if (gm.is_external) pill(gm.source_badge, false);
      // preview art (hero / header) bottom right
      ID2D1Bitmap* pv = get_hero_bitmap(gm.key_utf8);
      if (!pv) pv = get_header_bitmap(gm.key_utf8);
      if (pv) {
        const float pw = sx(232.0f), phh = sy(108.0f);
        const float pvx = g_w - sx(52.0f) - pw, pvy = sy(644.0f);
        stroke_rrect(pvx - sc(3.0f), pvy - sc(3.0f), pw + sc(6.0f), phh + sc(6.0f), sc(9.0f),
                     tmp_brush(acc, 0.45f), sc(4.0f));
        draw_clipped_cover(pv, pvx, pvy, pw, phh, sc(6.0f), 1.0f, false);
      }
    }
  }
  draw_controller_footer({{L'A', L"Play"},
                          {L'X', L"Switch Exe"},
                          {L'Y', L"Rescan"},
                          {L'B', L"Home"},
                          {L'⇄', L"LT / RT  Collections"}});
}

// Full-screen dimmed art of the selected game behind the Library (drawn
// before the top navigation so the tabs stay on top).
void draw_library_backdrop() {
  // Same full-screen art as Home (PS4 style); not behind the USB list.
  if (g_lib_filter != 0) return;
  // Near-black body with a soft glow of the console's colour from the top.
  g_ctx->FillRectangle(D2D1::RectF(0, 0, g_w, g_h), tmp_brush(D2D1::ColorF(0.035f, 0.04f, 0.05f)));
  static ID2D1LinearGradientBrush* grad = nullptr;
  if (!grad && g_ctx) {
    D2D1_GRADIENT_STOP stops[2] = {{0.0f, D2D1::ColorF(1, 1, 1, 1)}, {1.0f, D2D1::ColorF(1, 1, 1, 0)}};
    ID2D1GradientStopCollection* coll = nullptr;
    if (SUCCEEDED(g_ctx->CreateGradientStopCollection(stops, 2, &coll))) {
      g_ctx->CreateLinearGradientBrush(
          D2D1::LinearGradientBrushProperties(D2D1::Point2F(0, 0), D2D1::Point2F(0, 1)), coll,
          &grad);
      coll->Release();
    }
  }
  if (grad) {
    grad->SetStartPoint(D2D1::Point2F(0, 0));
    grad->SetEndPoint(D2D1::Point2F(g_w * 0.25f, g_h * 0.9f));
    grad->SetOpacity(0.22f);
    // tint: draw the white ramp through a coloured layer
    const D2D1_COLOR_F acc = platform_rgb(lib_accent_platform());
    ID2D1Layer* layer = nullptr;
    g_ctx->CreateLayer(nullptr, &layer);
    if (layer) {
      g_ctx->PushLayer(D2D1::LayerParameters(D2D1::InfiniteRect(), nullptr,
                                             D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                             D2D1::IdentityMatrix(), 1.0f, grad),
                       layer);
      g_ctx->FillRectangle(D2D1::RectF(0, 0, g_w, g_h), tmp_brush(acc));
      g_ctx->PopLayer();
      layer->Release();
    }
  }
}

// ============================================================================
// SCREEN 3: STEAM (Obsidian Glass Steam Account & Native Depot Downloader)
// ============================================================================
// ============================================================================
// SCREEN: GOG (library, sign-in through the dashboard, native installs)
// ============================================================================
void draw_qr_buf(const uint8_t* qr, int qsize, float box_x, float box_y, float box_size) {
  if (qsize <= 0) return;
  const float cell = std::floor(box_size / (float)(qsize + 6));
  if (cell < 1.0f) return;
  const float q = cell * (float)qsize, pad = cell * 3.0f, total = q + 2.0f * pad;
  const float qx = std::floor(box_x + (box_size - total) * 0.5f) + pad;
  const float qy = std::floor(box_y + (box_size - total) * 0.5f) + pad;
  ID2D1SolidColorBrush* wbr = nullptr;
  ID2D1SolidColorBrush* bbr = nullptr;
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.96f, 0.96f, 1.0f), &wbr);
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.05f, 0.05f, 0.07f, 1.0f), &bbr);
  if (wbr && bbr) {
    D2D1_ROUNDED_RECT bg{{qx - pad, qy - pad, qx + q + pad, qy + q + pad}, sc(14.0f), sc(14.0f)};
    g_ctx->FillRoundedRectangle(&bg, wbr);
    for (int yy = 0; yy < qsize; ++yy)
      for (int xx = 0; xx < qsize; ++xx)
        if (qrcodegen_getModule(qr, xx, yy)) {
          D2D1_RECT_F c{qx + xx * cell, qy + yy * cell, qx + (xx + 1) * cell, qy + (yy + 1) * cell};
          g_ctx->FillRectangle(&c, bbr);
        }
  }
  if (wbr) wbr->Release();
  if (bbr) bbr->Release();
}

struct gog_layout {
  float pad_x, top_y, full_h, left_w, right_x, right_w, list_y0, row_h;
  int max_vis;
};
inline gog_layout gog_layout_get() {
  gog_layout l{};
  l.pad_x = sx(44.0f);
  l.top_y = sy(108.0f);
  const float full_w = g_w - 2.0f * l.pad_x;
  l.full_h = g_h - l.top_y - sy(54.0f);
  const float gap = sx(18.0f);
  l.left_w = full_w * 0.54f;
  l.right_x = l.pad_x + l.left_w + gap;
  l.right_w = full_w - l.left_w - gap;
  l.list_y0 = l.top_y + sy(72.0f);
  l.row_h = sy(84.0f);
  l.max_vis = std::max(1, (int)((l.full_h - sy(84.0f)) / l.row_h));
  return l;
}
int gog_first_visible(const gog_layout& L) {
  const int n = (int)g_gog_items.size();
  return n > L.max_vis ? std::clamp(g_gog_selected - L.max_vis / 2, 0, n - L.max_vis) : 0;
}

void draw_gog_screen() {
  const gog_layout L = gog_layout_get();
  draw_glass_card(L.pad_x, L.top_y, L.left_w, L.full_h, 24.0f);
  text_out(g_f_h2, L.pad_x + sx(24.0f), L.top_y + sy(20.0f), L.left_w - sx(48.0f), sy(32.0f),
           g_gog_signed_in ? L"Your GOG Library" : L"GOG", g_br_white);
  if (g_gog_items.empty()) {
    text_out(g_f_body, L.pad_x + sx(26.0f), L.list_y0 + sy(24.0f), L.left_w - sx(52.0f),
             sy(140.0f),
             g_gog_signed_in ? L"Loading your GOG games… (X to refresh)"
                             : L"Sign in to GOG to see your games and install them on this " DEV_W L".",
             g_br_dim);
  } else {
    const int start = gog_first_visible(L);
    for (int i = start; i < (int)g_gog_items.size() && i - start < L.max_vis; ++i) {
      const auto& it = g_gog_items[i];
      const bool sel = i == g_gog_selected;
      const float rx = L.pad_x + sx(16.0f), ry = L.list_y0 + (i - start) * L.row_h;
      const float rw = L.left_w - sx(32.0f), rh = L.row_h - sy(8.0f);
      fill_rrect(rx, ry, rw, rh, sc(14.0f), sel ? g_br_glass2 : g_br_pill_bg);
      if (sel) stroke_rrect(rx, ry, rw, rh, sc(14.0f), g_br_white, sc(2.0f));
      // 460x215 header (same art pipeline as the Library)
      const float ih = rh - sy(12.0f), iw = ih * 460.0f / 215.0f;
      ID2D1Bitmap* hdr = get_header_bitmap(it.key_utf8);
      if (!hdr) hdr = get_hero_bitmap(it.key_utf8);
      if (hdr) draw_clipped_cover(hdr, rx + sx(6.0f), ry + sy(6.0f), iw, ih, sc(4.0f), 1.0f, false);
      else fill_rrect(rx + sx(6.0f), ry + sy(6.0f), iw, ih, sc(4.0f), g_br_glass2);
      const float tx = rx + iw + sx(20.0f), tw = rw - iw - sx(30.0f);
      text_out_line(g_f_nav, tx, ry + sy(10.0f), tw, sy(28.0f), it.title.c_str(),
                    sel ? g_br_white : g_br_sub, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      text_out_line(g_f_small, tx, ry + sy(40.0f), tw, sy(22.0f), it.status.c_str(),
                    it.downloading ? g_br_accent : g_br_dim, DWRITE_TEXT_ALIGNMENT_LEADING,
                    DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
      if (it.downloading) {
        fill_rrect(tx, ry + rh - sy(14.0f), tw * 0.7f, sy(6.0f), sy(3.0f), g_br_pill_bg);
        fill_rrect(tx, ry + rh - sy(14.0f), tw * 0.7f * std::clamp(it.pct, 0.02f, 1.0f), sy(6.0f),
                   sy(3.0f), g_br_accent);
      }
    }
    draw_scrollbar(L.pad_x + L.left_w - sx(9.0f), L.list_y0, L.full_h - sy(84.0f),
                   gog_first_visible(L), L.max_vis, (int)g_gog_items.size());
  }

  // right card: selected game + action, sign-in
  draw_glass_card(L.right_x, L.top_y, L.right_w, L.full_h, 24.0f);
  text_out(g_f_small, L.right_x + sx(24.0f), L.top_y + sy(22.0f), L.right_w - sx(48.0f),
           sy(24.0f), g_gog_status.c_str(), g_br_accent);
  float y = L.top_y + sy(56.0f);
  if (g_gog_selected >= 0 && g_gog_selected < (int)g_gog_items.size()) {
    const auto& sel = g_gog_items[g_gog_selected];
    text_out(g_f_h2, L.right_x + sx(24.0f), y, L.right_w - sx(48.0f), sy(38.0f), sel.title.c_str(),
             g_br_white);
    y += sy(50.0f);
    const float bw = L.right_w - sx(48.0f);
    draw_champagne_pill(L.right_x + sx(24.0f), y, bw, sy(48.0f));
    if (g_controller_active)
      draw_xbox_btn(L.right_x + sx(52.0f), y + sy(24.0f), sc(11.0f), L'A', g_br_xbox_a, true);
    const wchar_t* bt = sel.downloading || sel.queued ? L"Cancel download"
                        : sel.installed              ? L"▶  Play (in your Library)"
                        : !sel.windows               ? L"No Windows version"
                                                     : L"Install on " DEV_W;
    text_out(g_f_nav, L.right_x + sx(24.0f), y, bw, sy(48.0f), bt, g_br_ink,
             DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    y += sy(60.0f);
    text_out(g_f_small, L.right_x + sx(24.0f), y, bw, sy(44.0f),
             L"Each GOG game installs as its own Library tile. DOS games get 64-bit DOSBox.",
             g_br_dim, DWRITE_TEXT_ALIGNMENT_CENTER);
    y += sy(54.0f);
  }
  if (!g_gog_signed_in || g_gog_items.empty()) {
    text_out_line(g_f_nav, L.right_x + sx(24.0f), y, L.right_w - sx(48.0f), sy(28.0f),
                  g_gog_signed_in ? L"Signed in" : L"Sign in to GOG", g_br_white);
    y += sy(32.0f);
    text_out(g_f_small, L.right_x + sx(24.0f), y, L.right_w - sx(48.0f), sy(100.0f),
             L"1. Scan the code (opens the app's dashboard on your phone / PC)\n"
             L"2. Press \"Sign in to GOG\" there and sign in\n"
             L"3. Copy the address of the page you land on\n"
             L"4. Paste it into the dashboard's GOG box",
             g_br_sub);
    y += sy(104.0f);
    const float qsz = std::min(L.right_w - sx(120.0f), L.top_y + L.full_h - y - sy(20.0f));
    if (g_gog_qr_size > 0 && qsz > 60.0f)
      draw_qr_buf(g_gog_qr, g_gog_qr_size, L.right_x + (L.right_w - qsz) * 0.5f, y, qsz);
  }
  draw_controller_footer({{L'A', L"Install / Play"},
                          {L'X', L"Refresh"},
                          {L'B', L"Back"}});
}

void draw_steam_screen() {
  const float pad_x = sx(44.0f);
  const float top_y = sy(108.0f);
  const float full_w = g_w - 2.0f * pad_x;
  const float full_h = g_h - top_y - sy(54.0f);
  const float gap = sx(18.0f);

  const float left_w = full_w * 0.54f;
  const float right_x = pad_x + left_w + gap;
  const float right_w = full_w - left_w - gap;

  // Left Card: Owned & Local Steam Titles
  draw_glass_card(pad_x, top_y, left_w, full_h, 24.0f);
  text_out(g_f_h2, pad_x + sx(24.0f), top_y + sy(20.0f), left_w - sx(48.0f),
           sy(32.0f),
           g_steam_signed_in ? L"Your Steam Library" : L"Steam Library",
           g_br_white);

  const float filter_x = pad_x + sx(16.0f);
  const float filter_y = top_y + sy(62.0f);
  const float filter_w = (left_w - sx(48.0f)) / 3;
  const size_t counts[] = {g_steam_library.size(), g_steam_installed, g_steam_downloading};
  for (int i = 0; i < 3; ++i) {
    const float x = filter_x + i * (filter_w + sx(8.0f));
    const auto title = std::wstring(k_steam_filters[i]) + L"  " + std::to_wstring(counts[i]);
    if (i == g_steam_filter) {
      draw_champagne_pill(x, filter_y, filter_w, sy(36.0f));
    } else {
      fill_rrect(x, filter_y, filter_w, sy(36.0f), sy(18.0f), g_br_pill_bg);
      if (ptr_in(x, filter_y, filter_w, sy(36.0f)))
        stroke_rrect(x, filter_y, filter_w, sy(36.0f), sy(18.0f), g_br_border_hi, sc(1.4f));
    }
    text_out_line(g_f_small, x + sx(6.0f), filter_y, filter_w - sx(12.0f),
                  sy(36.0f), title.c_str(), i == g_steam_filter ? g_br_ink : g_br_sub,
                  DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }
  const float list_y0 = top_y + sy(112.0f);
  const float row_h = sy(68.0f);
  const int max_vis = std::max(1, (int)((full_h - sy(128.0f)) / row_h));
  if (g_steam_items.empty()) {
    text_out(g_f_body, pad_x + sx(26.0f), list_y0 + sy(24.0f),
             left_w - sx(52.0f), sy(120.0f),
             g_steam_filter == 2 ? L"No downloads or queued installs."
             : g_steam_filter == 1 ? L"No installed Steam games."
             : g_steam_signed_in ? L"No titles found. Refresh to reload your Steam library."
             : L"Sign in with Steam QR to view your library and install games on " DEV_W L".",
             g_br_dim);
  } else {
    int start = 0;
    if ((int)g_steam_items.size() > max_vis) {
      start = std::clamp(g_steam_selected - max_vis / 2, 0,
                         (int)g_steam_items.size() - max_vis);
    }
    for (int i = start; i < (int)g_steam_items.size() && (i - start) < max_vis; ++i) {
      const auto& it = g_steam_items[i];
      const bool sel = (i == g_steam_selected);
      const float ry = list_y0 + (i - start) * row_h;
      const float rx = pad_x + sx(16.0f);
      const float rw = left_w - sx(32.0f);
      if (sel) {
        fill_rrect(rx, ry, rw, row_h - sy(8.0f), sc(16.0f), g_br_glass2);
        stroke_rrect(rx, ry, rw, row_h - sy(8.0f), sc(16.0f), g_br_white, sc(2.0f));
      } else {
        fill_rrect(rx, ry, rw, row_h - sy(8.0f), sc(16.0f), g_br_pill_bg);
      }

      text_out_line(g_f_nav, rx + sx(18.0f), ry + sy(8.0f), rw * 0.65f, sy(26.0f),
                    it.title.c_str(), sel ? g_br_white : g_br_sub);

      std::wstring st;
      if (it.queued) {
        st = L"Queued";
      } else if (it.downloading) {
        wchar_t b[128];
        swprintf(b, 128, L"%d%% · %s", (int)(it.download_pct * 100.0f),
                 it.status_str.empty() ? L"Downloading..." : it.status_str.c_str());
        st = b;
      } else if (it.installed) {
        st = L"Ready to Play  ·  " + it.size_str;
      } else {
        st = (it.status_str.empty() ? L"In Steam Account" : it.status_str) +
             L"  ·  " + it.size_str;
      }
      text_out_line(g_f_small, rx + sx(18.0f), ry + sy(34.0f), rw - sx(36.0f),
                    sy(22.0f), st.c_str(), it.downloading ? g_br_accent : g_br_dim);

      if (it.downloading) {
        const float pw = rw * 0.28f;
        const float px = rx + rw - pw - sx(18.0f);
        const float py = ry + sy(16.0f);
        fill_rrect(px, py, pw, sy(8.0f), sy(4.0f), g_br_pill_bg);
        fill_rrect(px, py, pw * std::clamp(it.download_pct, 0.02f, 1.0f),
                   sy(8.0f), sy(4.0f), g_br_accent);
      }
    }
  }

  const int total = static_cast<int>(g_steam_items.size());
  const int first_visible = total > max_vis
      ? std::clamp(g_steam_selected - max_vis / 2, 0, total - max_vis) : 0;
  draw_scrollbar(pad_x + left_w - sx(9.0f), list_y0,
                 full_h - sy(128.0f), first_visible, max_vis, total);

  // Right Card: Account Status + Action Button + Centered Steam QR Code
  draw_glass_card(right_x, top_y, right_w, full_h, 24.0f);
  wchar_t hdr[160];
  if (g_steam_signed_in) {
    swprintf(hdr, 160, L"%s  ·  SteamID %llu",
             g_steam_persona.empty() ? L"Steam User" : g_steam_persona.c_str(),
             (unsigned long long)g_steam_id64);
  } else {
    swprintf(hdr, 160, L"Steam Account (Not Signed In)");
  }
  text_out(g_f_small, right_x + sx(24.0f), top_y + sy(22.0f), right_w - sx(48.0f),
           sy(24.0f), hdr, g_br_accent);

  if (g_steam_selected >= 0 && g_steam_selected < (int)g_steam_items.size()) {
    const auto& sel = g_steam_items[g_steam_selected];
    text_out(g_f_h2, right_x + sx(24.0f), top_y + sy(52.0f), right_w - sx(48.0f),
             sy(38.0f), sel.title.c_str(), g_br_white);

    const float by = top_y + sy(104.0f);
    const bool action_enabled = sel.installed || sel.downloading || sel.queued || g_steam_signed_in;
    if (action_enabled)
      draw_champagne_pill(right_x + sx(24.0f), by, right_w - sx(48.0f), sy(48.0f));
    else
      fill_rrect(right_x + sx(24.0f), by, right_w - sx(48.0f), sy(48.0f), sy(24.0f), g_br_pill_bg);
    if (g_controller_active) {
      draw_xbox_btn(right_x + sx(52.0f), by + sy(24.0f), sc(11.0f), L'A',
                    g_br_xbox_a, true);
    }
    std::wstring bt = sel.downloading || sel.queued
                          ? L"Cancel download"
                          : (sel.installed ? L"▶  Launch on " DEV_W
                                           : g_steam_signed_in ? L"Install on " DEV_W
                                                                  : L"Sign in to install");
    text_out(g_f_nav, right_x + sx(24.0f), by, right_w - sx(48.0f), sy(48.0f),
             bt.c_str(), action_enabled ? g_br_ink : g_br_dim, DWRITE_TEXT_ALIGNMENT_CENTER,
             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    // Steam betas: each installs as its own game beside the current version.
    if (g_steam_signed_in) {
      const float bty = by + sy(54.0f);
      std::wstring bl;
      if (sel.betas_loading)
        bl = L"Betas: checking Steam…";
      else if (!sel.betas_loaded)
        bl = L"⧉  Betas: press View to check";
      else if (sel.betas.empty())
        bl = L"Betas: none for this game";
      else {
        const int bi = std::clamp(g_steam_beta_idx[sel.app_id], 0, (int)sel.betas.size() - 1);
        bl = L"Beta: " + sel.betas[(size_t)bi] + L"  (" + std::to_wstring(bi + 1) + L"/" +
             std::to_wstring(sel.betas.size()) + L")   ⧉ next  ·  ☰ install";
      }
      text_out_line(g_f_small, right_x + sx(24.0f), bty, right_w - sx(48.0f), sy(24.0f),
                    bl.c_str(), sel.betas.empty() ? g_br_dim : g_br_accent,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
  }

  // QR Box & Status
  const float qy = top_y + sy(196.0f);  // below the action pill and the Betas line
  text_out(g_f_small, right_x + sx(24.0f), qy, right_w - sx(48.0f), sy(48.0f),
           g_steam_status_line.c_str(), g_br_sub);

  if (g_qr_size > 0 && g_qr_text.find("s.team") != std::string::npos) {
    const float qsz = std::min(right_w - sx(80.0f), full_h - sy(260.0f));
    draw_qr_in_box(right_x + (right_w - qsz) * 0.5f, qy + sy(56.0f), qsz);
  } else {
    const float qbtn_y = top_y + full_h - sy(74.0f);
    const float content_x = right_x + sx(24.0f);
    const float content_w = right_w - sx(48.0f);
    float y = qy + sy(58.0f);
    if (g_steam_signed_in && y + sy(84.0f) < qbtn_y) {
      text_out_line(g_f_nav, content_x, y, content_w, sy(28.0f), L"Friends", g_br_white);
      y += sy(32.0f);
      int shown = 0;
      for (const auto& friend_info : g_steam_friends) {
        if (friend_info.state == 0 || y + sy(62.0f) >= qbtn_y || shown == 4) continue;
        const auto line = friend_info.game_name.empty() ? friend_info.persona
            : friend_info.persona + L"  ·  " + friend_info.game_name;
        text_out_line(g_f_small, content_x, y, content_w, sy(23.0f), line.c_str(), g_br_sub);
        y += sy(24.0f);
        ++shown;
      }
      if (!shown) {
        text_out_line(g_f_small, content_x, y, content_w, sy(24.0f),
                      L"No online friends reported", g_br_dim);
        y += sy(24.0f);
      }
      if (!g_steam_achs.empty() && y + sy(50.0f) < qbtn_y) {
        const auto unlocked = std::count_if(g_steam_achs.begin(), g_steam_achs.end(),
            [](const auto& achievement) { return achievement.achieved; });
        const auto label = L"Achievement activity  ·  " + std::to_wstring(unlocked) +
                           L" of " + std::to_wstring(g_steam_achs.size()) + L" unlocked";
        text_out_line(g_f_small, content_x, y + sy(10.0f), content_w, sy(24.0f),
                      label.c_str(), g_br_accent);
      }
    }
    fill_rrect(right_x + sx(24.0f), qbtn_y, right_w - sx(48.0f), sy(46.0f),
               sy(23.0f), g_br_glass2);
    stroke_rrect(right_x + sx(24.0f), qbtn_y, right_w - sx(48.0f), sy(46.0f),
                 sy(23.0f), g_br_border_hi, sc(1.1f));
    if (g_controller_active) {
      draw_xbox_btn(right_x + sx(52.0f), qbtn_y + sy(23.0f), sc(11.0f), L'Y',
                    g_br_xbox_y, true);
    }
    text_out(g_f_nav, right_x + sx(24.0f), qbtn_y, right_w - sx(48.0f),
             sy(46.0f),
             g_steam_signed_in ? L"Re-Link Steam QR Code"
                               : L"Sign in with Steam Mobile QR",
             g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  draw_controller_footer({{L'A', L"Download / Play"},
                          {L'Y', L"Steam QR Login"},
                          {L'X', L"Refresh"},
                          {L'B', L"Back"}});
  if (!g_controller_active) {
    text_out_line(g_f_small, pad_x + sx(18.0f), top_y + full_h - sy(24.0f),
                  left_w - sx(36.0f), sy(20.0f),
                  L"Left / Right switches library views", g_br_dim);
  }
}

// ============================================================================
// SCREEN 4: TOOLS & LAN FILE TRANSFER (QR Code + Live Progress + System + Logs)
// ============================================================================
void draw_tools_screen() {
  const float pad_x = sx(44.0f);
  const float top_y = sy(108.0f);
  const float full_w = g_w - 2.0f * pad_x;
  const float full_h = g_h - top_y - sy(54.0f);
  const float gap = sx(18.0f);

  const float left_w = full_w * 0.42f;
  const float right_x = pad_x + left_w + gap;
  const float right_w = full_w - left_w - gap;

  // Left Card: LAN File Transfer & Scannable QR Code (NEVER CLIPPED!)
  draw_glass_card(pad_x, top_y, left_w, full_h, 24.0f);
  text_out(g_f_h2, pad_x + sx(26.0f), top_y + sy(22.0f), left_w - sx(52.0f),
           sy(34.0f), L"LAN File Transfer", g_br_white);
  text_out(g_f_small, pad_x + sx(26.0f), top_y + sy(56.0f), left_w - sx(52.0f),
           sy(42.0f),
           L"Scan with your phone or open this URL on your PC to upload games, .zip files, cover art, or download from URL.",
           g_br_dim);

  // Big clear URL pill
  const float url_y = top_y + sy(106.0f);
  fill_rrect(pad_x + sx(24.0f), url_y, left_w - sx(48.0f), sy(44.0f),
             sy(22.0f), g_br_glass2);
  stroke_rrect(pad_x + sx(24.0f), url_y, left_w - sx(48.0f), sy(44.0f),
               sy(22.0f), g_br_accent, sc(1.2f));
  text_out(g_f_nav, pad_x + sx(24.0f), url_y, left_w - sx(48.0f), sy(44.0f),
           g_transfer_url.empty() ? L"Starting LAN Server..."
                                  : g_transfer_url.c_str(),
           g_br_accent, DWRITE_TEXT_ALIGNMENT_CENTER,
           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  // Perfectly centered crisp QR code
  const float qr_top = url_y + sy(58.0f);
  const float qr_avail_h = full_h - sy(274.0f);
  const float qr_box = std::min(left_w - sx(68.0f), qr_avail_h);
  if (g_qr_size > 0 && qr_box > 40.0f) {
    draw_qr_in_box(pad_x + (left_w - qr_box) * 0.5f, qr_top, qr_box);
  }

  // Live Upload Progress Bar & Status at bottom of Left Card
  const float st_y = top_y + full_h - sy(96.0f);
  if (g_upload_total > 0 && g_upload_done <= g_upload_total) {
    const float pct = (float)std::clamp(
        (double)g_upload_done / (double)g_upload_total, 0.0, 1.0);
    wchar_t upb[160];
    swprintf(upb, 160, L"Transferring: %.1f / %.1f MB (%d%%) %s",
             (double)g_upload_done / 1048576.0,
             (double)g_upload_total / 1048576.0, (int)(pct * 100.0f),
             g_upload_label.c_str());
    text_out(g_f_small, pad_x + sx(24.0f), st_y, left_w - sx(48.0f), sy(24.0f),
             upb, g_br_white);
    fill_rrect(pad_x + sx(24.0f), st_y + sy(28.0f), left_w - sx(48.0f),
               sy(14.0f), sy(7.0f), g_br_pill_bg);
    fill_rrect(pad_x + sx(24.0f), st_y + sy(28.0f),
               std::max(sy(14.0f), (left_w - sx(48.0f)) * pct), sy(14.0f),
               sy(7.0f), g_br_accent);
  } else {
    text_out(g_f_small, pad_x + sx(24.0f), st_y + sy(4.0f), left_w - sx(48.0f),
             sy(40.0f),
             g_transfer_status.empty() ? L"Server listening on port 9127"
                                       : g_transfer_status.c_str(),
             g_br_sub, DWRITE_TEXT_ALIGNMENT_CENTER);
  }
  if (!g_control_hint.empty()) {
    text_out(g_f_small, pad_x + sx(24.0f), top_y + full_h - sy(34.0f),
             left_w - sx(48.0f), sy(24.0f), g_control_hint.c_str(), g_br_dim,
             DWRITE_TEXT_ALIGNMENT_CENTER);
  }

  // Right Column Top: Interactive Xbox Console Tools (selectable + clickable!)
  const float sys_h = sy(322.0f);
  draw_glass_card(right_x, top_y, right_w, sys_h, 24.0f);
  text_out(g_f_nav, right_x + sx(24.0f), top_y + sy(16.0f), right_w * 0.45f,
           sy(28.0f), L"Console Tools", g_br_white);
  if (!g_tool_result.empty()) {
    text_out(g_f_small, right_x + right_w * 0.44f, top_y + sy(18.0f),
             right_w * 0.56f - sx(24.0f), sy(26.0f), g_tool_result.c_str(),
             g_br_accent, DWRITE_TEXT_ALIGNMENT_TRAILING,
             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  const float trow_h = sy(38.0f);
  const float tlist_y = top_y + sy(50.0f);
  const int tmax_vis = std::max(1, (int)((sys_h - sy(62.0f)) / trow_h));
  const int tcount = (int)g_tools.size();
  const int tstart =
      tcount > tmax_vis
          ? std::clamp(g_tool_selected - tmax_vis / 2, 0, tcount - tmax_vis)
          : 0;
  for (int i = tstart; i < tcount && (i - tstart) < tmax_vis; ++i) {
    const float ry = tlist_y + (i - tstart) * trow_h;
    const float rx = right_x + sx(18.0f);
    const float rw = right_w - sx(36.0f);
    const bool sel = (i == g_tool_selected);
    if (sel) {
      fill_rrect(rx, ry, rw, trow_h - sy(5.0f), sc(12.0f), g_br_glass2);
      stroke_rrect(rx, ry, rw, trow_h - sy(5.0f), sc(12.0f), g_br_white, sc(1.6f));
    } else {
      fill_rrect(rx, ry, rw, trow_h - sy(5.0f), sc(12.0f),
                 ptr_in(rx, ry, rw, trow_h - sy(5.0f)) ? g_br_glass2 : g_br_pill_bg);
    }
    text_out_line(g_f_small, rx + sx(14.0f), ry, rw * 0.35f, trow_h - sy(5.0f),
                  g_tools[i].title.c_str(), sel ? g_br_white : g_br_sub,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    text_out_line(g_f_small, rx + rw * 0.37f, ry, rw * 0.42f, trow_h - sy(5.0f),
                  g_tools[i].desc.c_str(), g_br_dim,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    const float bw = sx(94.0f);
    const float bh = sy(24.0f);
    const float bx = rx + rw - bw - sx(10.0f);
    const float by = ry + (trow_h - sy(5.0f) - bh) * 0.5f;
    if (sel || g_tools[i].badge == L"ON") {
      draw_champagne_pill(bx, by, bw, bh);
      text_out_line(g_f_small, bx + sx(4.0f), by, bw - sx(8.0f), bh,
                    g_tools[i].badge.c_str(), g_br_ink,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
      fill_rrect(bx, by, bw, bh, bh * 0.5f, g_br_glass);
      text_out_line(g_f_small, bx + sx(4.0f), by, bw - sx(8.0f), bh,
                    g_tools[i].badge.c_str(), g_br_sub,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
  }

  // Right Column Bottom: Live Console Log Tail
  const float log_y = top_y + sys_h + gap;
  const float log_h = full_h - sys_h - gap;
  draw_glass_card(right_x, log_y, right_w, log_h, 24.0f);
  text_out(g_f_nav, right_x + sx(24.0f), log_y + sy(16.0f), right_w - sx(48.0f),
           sy(28.0f), L"Live Console Log", g_br_white);

  const float lrow_h = sy(22.0f);
  const int max_rows = std::max(1, (int)((log_h - sy(58.0f)) / lrow_h));
  const int total_logs = (int)g_log_tail.size();
  int max_off = std::max(0, total_logs - max_rows);
  g_log_scroll_offset = std::clamp(g_log_scroll_offset, 0, max_off);
  int start = std::max(0, total_logs - max_rows - g_log_scroll_offset);
  for (int i = 0; i < max_rows && (start + i) < total_logs; ++i) {
    text_out(g_f_mono, right_x + sx(22.0f), log_y + sy(48.0f) + i * lrow_h,
             right_w - sx(44.0f), lrow_h, g_log_tail[start + i].c_str(),
             g_br_sub);
  }

  draw_controller_footer({{L'A', L"Run Selected Tool"},
                          {L'X', L"Scroll Log Up"},
                          {L'Y', L"Scroll Log Down"},
                          {L'B', L"Back to Home"}});
}

// ============================================================================
// SCREEN 5: SETTINGS (2-Column Xbox Console Settings Menu)
// ============================================================================
void draw_settings_screen() {
  const float pad_x = sx(44.0f);
  const float top_y = sy(108.0f);
  const float full_w = g_w - 2.0f * pad_x;
  const float full_h = g_h - top_y - sy(54.0f);
  const float gap = sx(18.0f);

  const float left_w = full_w * 0.25f;
  const float right_x = pad_x + left_w + gap;
  const float right_w = full_w - left_w - gap;

  // Left Summary Rail
  draw_glass_card(pad_x, top_y, left_w, full_h, 24.0f);
  text_out(g_f_h2, pad_x + sx(22.0f), top_y + sy(22.0f), left_w - sx(44.0f),
           sy(34.0f), L"System Settings", g_br_white);
  text_out(g_f_small, pad_x + sx(22.0f), top_y + sy(58.0f), left_w - sx(44.0f),
           sy(42.0f), DEV_SETTINGS_SUB, g_br_dim);

  const int section = selected_settings_section();
  for (int i = 0; i < static_cast<int>(std::size(k_settings_sections)); ++i) {
    const float x = pad_x + sx(18.0f);
    const float y = top_y + sy(116.0f + 48.0f * i);
    const float w = left_w - sx(36.0f);
    if (i == section) draw_champagne_pill(x, y, w, sy(40.0f));
    else fill_rrect(x, y, w, sy(40.0f), sy(20.0f),
                    ptr_in(x, y, w, sy(40.0f)) ? g_br_glass2 : g_br_pill_bg);
    text_out_line(g_f_body, x + sx(16.0f), y, w - sx(32.0f), sy(40.0f),
                  k_settings_sections[i].title, i == section ? g_br_ink : g_br_white,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }

  const float rbtn_y = top_y + full_h - sy(144.0f);
  const bool rhov = ptr_in(pad_x + sx(18.0f), rbtn_y, left_w - sx(36.0f), sy(40.0f));
  fill_rrect(pad_x + sx(18.0f), rbtn_y, left_w - sx(36.0f), sy(40.0f),
             sy(20.0f), g_br_glass2);
  stroke_rrect(pad_x + sx(18.0f), rbtn_y, left_w - sx(36.0f), sy(40.0f),
               sy(20.0f), rhov ? g_br_white : g_br_border_hi, sc(1.0f));
  if (g_controller_active) {
    draw_xbox_btn(pad_x + sx(40.0f), rbtn_y + sy(20.0f), sc(10.0f), L'Y',
                  g_br_xbox_y, true);
  }
  text_out(g_f_small, pad_x + sx(g_controller_active ? 54.0f : 18.0f), rbtn_y,
           left_w - sx(g_controller_active ? 72.0f : 36.0f), sy(40.0f),
           L"Reset Defaults", g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

  text_out(g_f_small, pad_x + sx(22.0f), top_y + full_h - sy(92.0f),
           left_w - sx(44.0f), sy(72.0f),
           g_sysinfo.empty() ? DEV_SETTINGS_FOOT
                             : (g_sysinfo + L"\nChanges save automatically.").c_str(),
           g_br_dim);

  // Right Settings Rows Card
  draw_glass_card(right_x, top_y, right_w, full_h, 24.0f);
  if (g_set_rows.empty()) {
    text_out(g_f_body, right_x + sx(26.0f), top_y + sy(26.0f),
             right_w - sx(52.0f), sy(40.0f), L"Loading settings...", g_br_dim);
    return;
  }

  const auto& group = k_settings_sections[section];
  text_out_line(g_f_nav, right_x + sx(24.0f), top_y + sy(18.0f),
                right_w - sx(48.0f), sy(28.0f), group.title, g_br_white);
  text_out(g_f_small, right_x + sx(24.0f), top_y + sy(52.0f),
           right_w - sx(48.0f), sy(28.0f), group.description, g_br_dim);
  const float row_h = sy(58.0f);
  int slot = 0;
  for (int i : group.rows) {
    if (i >= static_cast<int>(g_set_rows.size())) continue;
    const float ry = top_y + sy(90.0f) + slot++ * row_h;
    const float rx = right_x + sx(20.0f);
    const float rw = right_w - sx(40.0f);
    const bool sel = (i == g_set_selected);
    const bool hov = !sel && ptr_in(rx, ry, rw, row_h - sy(6.0f));

    if (sel) {
      fill_rrect(rx, ry, rw, row_h - sy(6.0f), sc(14.0f), g_br_glass2);
      stroke_rrect(rx, ry, rw, row_h - sy(6.0f), sc(14.0f), g_br_white, sc(1.8f));
    } else if (hov) {
      fill_rrect(rx, ry, rw, row_h - sy(6.0f), sc(14.0f), g_br_pill_bg);
      stroke_rrect(rx, ry, rw, row_h - sy(6.0f), sc(14.0f), g_br_border_hi, sc(1.0f));
    }

    text_out_line(g_f_body, rx + sx(18.0f), ry, rw - sx(232.0f), row_h - sy(6.0f),
                  g_set_rows[i].label, sel ? g_br_white : g_br_sub,
                  DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);

    const float val_w = sx(188.0f);
    const float val_h = sy(32.0f);
    const float vx = rx + rw - val_w - sx(16.0f);
    const float vy = ry + (row_h - sy(6.0f) - val_h) * 0.5f;
    std::wstring disp_val = g_set_rows[i].value;
    if (g_set_rows[i].is_bool) {
      const bool on = (wcscmp(g_set_rows[i].value, L"1") == 0 ||
                       wcscmp(g_set_rows[i].value, L"ON") == 0);
      disp_val = on ? L"ON" : L"OFF";
    }
    const bool is_on = (disp_val == L"ON");
    if (sel && (g_set_rows[i].is_int || g_set_rows[i].is_choice)) {
      disp_val = L"◀  " + disp_val + L"  ▶";
    }
    if (is_on || sel) {
      draw_champagne_pill(vx, vy, val_w, val_h);
      text_out_line(g_f_small, vx + sx(8.0f), vy, val_w - sx(16.0f), val_h,
                    disp_val.c_str(), g_br_ink,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
      fill_rrect(vx, vy, val_w, val_h, val_h * 0.5f, g_br_pill_bg);
      text_out_line(g_f_small, vx + sx(8.0f), vy, val_w - sx(16.0f), val_h,
                    disp_val.c_str(), g_br_sub,
                    DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
  }

  if (g_set_selected >= 0 &&
      g_set_selected < static_cast<int>(std::size(k_setting_help))) {
    const float help_y = top_y + sy(104.0f) + slot * row_h;
    text_out(g_f_small, right_x + sx(24.0f), help_y,
             right_w - sx(48.0f), sy(64.0f), k_setting_help[g_set_selected], g_br_accent);
  }

  draw_controller_footer({{L'A', L"Change setting"}, {L'X', L"Next section"},
                          {L'Y', L"Reset defaults"}, {L'B', L"Back"}});

}

// ============================================================================
// IN-GAME STEAM COMMUNITY & QUICK OVERLAY (Matching Obsidian & Champagne)
// ============================================================================
void draw_quick_menu() {
  const float pw = sx(1040.0f);
  const float ph = sy(630.0f);
  const float px = (g_w - pw) * 0.5f;
  const float py = (g_h - ph) * 0.5f;

  // Dim backdrop over frozen game frame
  ID2D1SolidColorBrush* dim = nullptr;
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.03f, 0.03f, 0.05f, 0.72f), &dim);
  if (dim) {
    g_ctx->FillRectangle(D2D1::RectF(0, 0, g_w, g_h), dim);
    dim->Release();
  }

  draw_glass_card(px, py, pw, ph, 26.0f, false);
  stroke_rrect(px, py, pw, ph, sc(26.0f), g_br_accent, sc(1.6f));

  // Header
  text_out(g_f_h2, px + sx(28.0f), py + sy(22.0f), pw * 0.55f, sy(34.0f),
           L"TIRAMISU IN-GAME OVERLAY", g_br_white);
  wchar_t acct_buf[160];
  if (g_steam_signed_in) {
    swprintf(acct_buf, 160, L"%s (SteamID %llu)  ·  In-Game",
             g_steam_persona.empty() ? L"Steam User" : g_steam_persona.c_str(),
             (unsigned long long)g_steam_id64);
  } else {
    swprintf(acct_buf, 160, DEV_SESSION);
  }
  text_out(g_f_small, px + sx(28.0f), py + sy(56.0f), pw * 0.55f, sy(22.0f),
           acct_buf, g_br_accent);

  const float fps_val = g_fps > 0.5f ? g_fps : 60.0f;
  wchar_t perf[96];
  swprintf(perf, 96, L"%.1f FPS  ·  %.1f ms", fps_val, 1000.0f / fps_val);
  text_out(g_f_nav, px + pw - sx(280.0f), py + sy(28.0f), sx(250.0f), sy(30.0f),
           perf, g_br_accent, DWRITE_TEXT_ALIGNMENT_TRAILING);

  g_ctx->DrawLine({px + sx(24.0f), py + sy(90.0f)},
                  {px + pw - sx(24.0f), py + sy(90.0f)}, g_br_border, sc(1.0f));

  const float col_y = py + sy(108.0f);
  const float col_h = ph - sy(172.0f);
  const float left_w = pw * 0.39f;
  const float right_x = px + left_w + sx(36.0f);
  const float right_w = pw - left_w - sx(60.0f);

  int online_friends = 0;
  for (const auto& f : g_steam_friends)
    if (f.state > 0 || !f.game_name.empty()) ++online_friends;
  int ach_unlocked = 0;
  for (const auto& a : g_steam_achs)
    if (a.achieved) ++ach_unlocked;

  wchar_t flab[64], alab[64];
  swprintf(flab, 64, L"Friends (%d Online)", online_friends);
  swprintf(alab, 64, L"Achievements (%d/%zu)", ach_unlocked, g_steam_achs.size());
  const wchar_t* nav_items[6] = {
      L"▶  Resume Game",       flab,
      alab,                    L"Toggle Pad-as-Mouse",
      L"Refresh Steam Profile", L"⏏  Exit to Dashboard"};

  const float row_h = sy(56.0f);
  for (int i = 0; i < 6; ++i) {
    const float ry = col_y + i * row_h;
    const bool sel = (i == g_qm_selected);
    if (sel) {
      draw_champagne_pill(px + sx(24.0f), ry, left_w - sx(12.0f), row_h - sy(8.0f));
      text_out(g_f_body, px + sx(44.0f), ry, left_w - sx(48.0f), row_h - sy(8.0f),
               nav_items[i], g_br_ink, DWRITE_TEXT_ALIGNMENT_LEADING,
               DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    } else {
      fill_rrect(px + sx(24.0f), ry, left_w - sx(12.0f), row_h - sy(8.0f),
                 (row_h - sy(8.0f)) * 0.5f, g_br_pill_bg);
      text_out(g_f_body, px + sx(44.0f), ry, left_w - sx(48.0f), row_h - sy(8.0f),
               nav_items[i], g_br_sub, DWRITE_TEXT_ALIGNMENT_LEADING,
               DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
  }

  // Right Column: Live Friends & Achievements
  draw_glass_card(right_x, col_y, right_w, col_h, 20.0f);
  text_out(g_f_small, right_x + sx(20.0f), col_y + sy(16.0f), right_w - sx(40.0f),
           sy(24.0f), L"STEAM FRIENDS", g_br_accent);
  float fy = col_y + sy(48.0f);
  if (g_steam_friends.empty()) {
    text_out(g_f_small, right_x + sx(20.0f), fy, right_w - sx(40.0f), sy(48.0f),
             g_steam_signed_in ? L"No Steam friends currently online."
                               : L"Sign in on the Steam tab to view your friends here.",
             g_br_dim);
    fy += sy(56.0f);
  } else {
    for (size_t i = 0; i < g_steam_friends.size() && i < 5; ++i) {
      const auto& fr = g_steam_friends[i];
      wchar_t fb[160];
      if (!fr.game_name.empty())
        swprintf(fb, 160, L"●  %s — Playing %s", fr.persona.c_str(), fr.game_name.c_str());
      else if (fr.state > 0)
        swprintf(fb, 160, L"●  %s — Online", fr.persona.c_str());
      else
        swprintf(fb, 160, L"○  %s — Offline", fr.persona.c_str());
      text_out(g_f_small, right_x + sx(20.0f), fy, right_w - sx(40.0f), sy(28.0f),
               fb, (!fr.game_name.empty() || fr.state > 0) ? g_br_white : g_br_dim);
      fy += sy(32.0f);
    }
  }

  const float ay = col_y + col_h - sy(140.0f);
  g_ctx->DrawLine({right_x + sx(20.0f), ay - sy(10.0f)},
                  {right_x + right_w - sx(20.0f), ay - sy(10.0f)}, g_br_border, sc(1.0f));
  wchar_t ah[96];
  if (g_steam_achs.empty())
    swprintf(ah, 96, L"ACHIEVEMENTS (NONE FOR ACTIVE SESSION)");
  else
    swprintf(ah, 96, L"ACHIEVEMENTS (%d / %zu UNLOCKED)", ach_unlocked,
             g_steam_achs.size());
  text_out(g_f_small, right_x + sx(20.0f), ay, right_w - sx(40.0f), sy(24.0f),
           ah, g_br_accent);
  for (size_t i = 0; i < g_steam_achs.size() && i < 2; ++i) {
    const auto& a = g_steam_achs[i];
    wchar_t ab[160];
    swprintf(ab, 160, a.achieved ? L"★  %s (Unlocked)" : L"☆  %s (Locked)",
             a.name.c_str());
    text_out(g_f_small, right_x + sx(20.0f), ay + sy(32.0f) + i * sy(28.0f),
             right_w - sx(40.0f), sy(26.0f), ab,
             a.achieved ? g_br_white : g_br_dim);
  }

  // Footer
  text_out(g_f_small, px + sx(28.0f), py + ph - sy(44.0f), pw - sx(56.0f),
           sy(28.0f),
           g_controller_active
               ? L"D-Pad: Navigate   ·   (A) Select   ·   (B) Resume   ·   Back+Start: Exit Game"
               : L"Up/Down: Navigate   ·   Enter: Select   ·   Esc: Resume Game",
           g_br_dim);
}

void draw_fps_overlay() {
  if (g_fps <= 0.5f) return;
  wchar_t buf[32];
  swprintf(buf, 32, L"%.0f FPS", g_fps);
  const float fx = g_w - sx(138.0f);
  const float fy = g_h - sy(38.0f);
  fill_rrect(fx, fy, sx(94.0f), sy(26.0f), sy(13.0f), g_br_glass);
  stroke_rrect(fx, fy, sx(94.0f), sy(26.0f), sy(13.0f), g_br_border, sc(1.0f));
  text_out(g_f_small, fx, fy, sx(94.0f), sy(26.0f), buf,
           g_br_accent, DWRITE_TEXT_ALIGNMENT_CENTER,
           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void draw_sysinfo_overlay() {
  if (g_sysinfo.empty()) return;
  const float w = sx(360.0f);
  const float h = sy(26.0f);
  const float x = g_w - sx(148.0f) - w;
  const float y = g_h - sy(38.0f);
  fill_rrect(x, y, w, h, h * 0.5f, g_br_glass);
  stroke_rrect(x, y, w, h, h * 0.5f, g_br_border, sc(1.0f));
  text_out(g_f_small, x + sx(12.0f), y, w - sx(24.0f), h, g_sysinfo.c_str(),
           g_br_sub, DWRITE_TEXT_ALIGNMENT_CENTER,
           DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

// "We found your game" prompt (a game appeared on a USB drive or disc).
struct found_prompt {
  bool active = false;
  std::string cover_key;
  std::wstring name, source, platform;
  float t = 0.0f;  // reveal clock
} g_found;

void draw_found_prompt(float dt) {
  if (!g_found.active) return;
  g_found.t = std::min(1.0f, g_found.t + dt / 0.25f);
  const float a = ease_out_quart(g_found.t);
  ID2D1SolidColorBrush* dim = nullptr;
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.02f, 0.02f, 0.03f, 0.72f * a), &dim);
  if (dim) {
    g_ctx->FillRectangle(D2D1::RectF(0, 0, g_w, g_h), dim);
    dim->Release();
  }
  const float pw = sx(760.0f), ph = sy(330.0f);
  const float px = (g_w - pw) * 0.5f, py = (g_h - ph) * 0.5f + sy(20.0f) * (1.0f - a);
  draw_glass_card(px, py, pw, ph, 28.0f, true);
  const float cw = sy(270.0f) / 1.5f, ch = sy(270.0f);
  const float cx = px + sx(30.0f), cy = py + (ph - ch) * 0.5f;
  if (ID2D1Bitmap* cover = get_cover_bitmap(g_found.cover_key)) {
    draw_clipped_cover(cover, cx, cy, cw, ch, sc(14.0f), 1.0f, false);
  } else {
    fill_rrect(cx, cy, cw, ch, sc(14.0f), g_br_glass2);
  }
  stroke_rrect(cx, cy, cw, ch, sc(14.0f), g_br_border_hi, sc(1.0f));
  const float tx = cx + cw + sx(28.0f), tw = px + pw - tx - sx(28.0f);
  text_out_line(g_f_small, tx, py + sy(34.0f), tw, sy(24.0f), L"WE FOUND A GAME",
                g_br_accent, DWRITE_TEXT_ALIGNMENT_LEADING,
                DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  text_out_line(g_f_h2, tx, py + sy(62.0f), tw, sy(40.0f), g_found.name.c_str(), g_br_white,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  const std::wstring where = g_found.platform + L"  ·  on " + g_found.source;
  text_out_line(g_f_body, tx, py + sy(104.0f), tw, sy(28.0f), where.c_str(), g_br_dim,
                DWRITE_TEXT_ALIGNMENT_LEADING, DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
  text_out(g_f_small, tx, py + sy(140.0f), tw, sy(48.0f),
           L"Play it straight from the drive, or copy it to D:\\DevelopmentFiles so it stays "
           L"on your " DEV_W L".",
           g_br_sub);
  const float bh = sy(44.0f), by = py + ph - bh - sy(30.0f);
  const float bw1 = sx(196.0f), bw2 = sx(196.0f), bw3 = sx(120.0f);
  draw_champagne_pill(tx, by, bw1, bh);
  draw_xbox_btn(tx + sx(24.0f), by + bh * 0.5f, sc(11.0f), L'A', g_br_xbox_a, true);
  text_out_line(g_f_small, tx + sx(40.0f), by, bw1 - sx(48.0f), bh, L"Play from drive",
                g_br_ink, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  const float x2 = tx + bw1 + sx(12.0f);
  fill_rrect(x2, by, bw2, bh, bh * 0.5f, g_br_glass2);
  stroke_rrect(x2, by, bw2, bh, bh * 0.5f, g_br_border_hi, sc(1.1f));
  draw_xbox_btn(x2 + sx(24.0f), by + bh * 0.5f, sc(11.0f), L'X', g_br_xbox_x, false);
  text_out_line(g_f_small, x2 + sx(40.0f), by, bw2 - sx(48.0f), bh, L"Copy to " DEV_W,
                g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  const float x3 = x2 + bw2 + sx(12.0f);
  fill_rrect(x3, by, bw3, bh, bh * 0.5f, g_br_pill_bg);
  draw_xbox_btn(x3 + sx(22.0f), by + bh * 0.5f, sc(11.0f), L'B', g_br_xbox_b, false);
  text_out_line(g_f_small, x3 + sx(36.0f), by, bw3 - sx(40.0f), bh, L"Not now", g_br_sub,
                DWRITE_TEXT_ALIGNMENT_CENTER, DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
}

void draw_toast_overlay() {
  if (g_toast_ttl <= 0.0f || g_toast_msg.empty()) return;
  const float alpha = std::clamp(g_toast_ttl / 0.45f, 0.0f, 1.0f);
  const float tw = sx(480.0f);
  const float th = sy(42.0f);
  const float tx = (g_w - tw) * 0.5f;
  const float ty = sy(94.0f);
  ID2D1SolidColorBrush* bg = nullptr;
  ID2D1SolidColorBrush* bd = nullptr;
  ID2D1SolidColorBrush* fg = nullptr;
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.11f, 0.10f, 0.13f, 0.94f * alpha), &bg);
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.796f, 0.729f, 0.710f, 0.85f * alpha), &bd);
  g_ctx->CreateSolidColorBrush(D2D1::ColorF(0.97f, 0.96f, 0.96f, alpha), &fg);
  if (bg && bd && fg) {
    fill_rrect(tx, ty, tw, th, th * 0.5f, bg);
    stroke_rrect(tx, ty, tw, th, th * 0.5f, bd, sc(1.4f));
    text_out(g_f_small, tx + sx(18.0f), ty, tw - sx(36.0f), th,
             g_toast_msg.c_str(), fg, DWRITE_TEXT_ALIGNMENT_CENTER,
             DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }
  if (bg) bg->Release();
  if (bd) bd->Release();
  if (fg) fg->Release();
}

bool prepare_vector_cursor() {
  if (!g_factory || !g_ctx || !g_br_white || !g_br_ink) return false;
  if (!g_cursor_shape) {
    if (FAILED(g_factory->CreatePathGeometry(&g_cursor_shape))) return false;
    ID2D1GeometrySink* sink = nullptr;
    if (FAILED(g_cursor_shape->Open(&sink))) {
      g_cursor_shape->Release();
      g_cursor_shape = nullptr;
      return false;
    }
    constexpr D2D1_POINT_2F points[] = {
        {0.f, 0.f}, {0.f, 15.5f}, {4.0f, 12.0f}, {7.0f, 17.5f},
        {9.0f, 16.4f}, {6.2f, 11.2f}, {11.5f, 11.2f},
    };
    sink->BeginFigure(points[0], D2D1_FIGURE_BEGIN_FILLED);
    sink->AddLines(points + 1, static_cast<UINT32>(std::size(points) - 1));
    sink->EndFigure(D2D1_FIGURE_END_CLOSED);
    const HRESULT result = sink->Close();
    sink->Release();
    if (FAILED(result)) {
      g_cursor_shape->Release();
      g_cursor_shape = nullptr;
      return false;
    }
  }
  return true;
}

void draw_vector_cursor() {
  if (!g_cursor_visible || g_ptr_x < 0 || g_ptr_y < 0 || !prepare_vector_cursor()) return;
  const float size = static_cast<float>(cursor_height(g_h)) / 18.f;
  D2D1_MATRIX_3X2_F previous;
  g_ctx->GetTransform(&previous);
  g_ctx->SetTransform(D2D1::Matrix3x2F(size, 0.f, 0.f, size,
                                      static_cast<float>(g_ptr_x), static_cast<float>(g_ptr_y)));
  g_ctx->FillGeometry(g_cursor_shape, g_br_white);
  g_ctx->DrawGeometry(g_cursor_shape, g_br_ink, 1.15f);
  g_ctx->SetTransform(previous);
}
} // namespace

// ============================================================================
// PUBLIC API
// ============================================================================
void ui_steam_nav_up() {
  if (g_steam_selected > 0) {
    --g_steam_selected;
    ui_sfx_move();
  }
}
void ui_steam_nav_down() {
  if (g_steam_selected + 1 < (int)g_steam_items.size()) {
    ++g_steam_selected;
    ui_sfx_move();
  }
}
std::wstring ui_steam_selected_beta() {
  if (g_steam_selected < 0 || g_steam_selected >= (int)g_steam_items.size()) return L"";
  const auto& it = g_steam_items[g_steam_selected];
  if (it.betas.empty()) return L"";
  const int i = g_steam_beta_idx[it.app_id];
  return it.betas[(size_t)std::clamp(i, 0, (int)it.betas.size() - 1)];
}

void ui_steam_next_beta() {
  if (g_steam_selected < 0 || g_steam_selected >= (int)g_steam_items.size()) return;
  const auto& it = g_steam_items[g_steam_selected];
  if (it.betas.empty()) return;
  int& i = g_steam_beta_idx[it.app_id];
  i = (i + 1) % (int)it.betas.size();
}

void ui_set_gog(const std::vector<ui_gog_item>& items, bool signed_in, const std::wstring& status,
                const std::string& signin_url) {
  const unsigned long long sel_id = ui_gog_selected_id();
  g_gog_items = items;
  g_gog_signed_in = signed_in;
  g_gog_status = status;
  for (int i = 0; i < (int)g_gog_items.size(); ++i)
    if (g_gog_items[i].id == sel_id) g_gog_selected = i;
  g_gog_selected = std::clamp(g_gog_selected, 0, std::max(0, (int)g_gog_items.size() - 1));
  if (signin_url != g_gog_qr_text) {
    g_gog_qr_text = signin_url;
    uint8_t tmp[qrcodegen_BUFFER_LEN_MAX];
    g_gog_qr_size = (!signin_url.empty() &&
                     qrcodegen_encodeText(signin_url.c_str(), tmp, g_gog_qr, qrcodegen_Ecc_MEDIUM,
                                          qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                                          qrcodegen_Mask_AUTO, true))
                        ? qrcodegen_getSize(g_gog_qr)
                        : 0;
  }
}
unsigned long long ui_gog_selected_id() {
  return g_gog_selected >= 0 && g_gog_selected < (int)g_gog_items.size()
             ? g_gog_items[g_gog_selected].id : 0;
}
void ui_gog_nav_up() {
  if (g_gog_selected > 0) { --g_gog_selected; ui_sfx_move(); }
}
void ui_gog_nav_down() {
  if (g_gog_selected + 1 < (int)g_gog_items.size()) { ++g_gog_selected; ui_sfx_move(); }
}

unsigned ui_steam_selected_app() {
  return g_steam_selected >= 0 && g_steam_selected < static_cast<int>(g_steam_items.size())
             ? g_steam_items[g_steam_selected].app_id : 0;
}

void ui_steam_cycle_filter(int direction) {
  const unsigned selected_app = ui_steam_selected_app();
  g_steam_filter = (g_steam_filter + direction + 3) % 3;
  g_steam_selected = 0;
  filter_steam_items(selected_app);
  ui_sfx_move();
}

void ui_set_steam_account(bool signed_in, uint64_t steamid64,
                          std::wstring persona, std::wstring status_line) {
  g_steam_signed_in = signed_in;
  g_steam_id64 = steamid64;
  g_steam_persona = std::move(persona);
  g_steam_status_line = std::move(status_line);
}

void ui_set_steam_items(const std::vector<ui_steam_item>& items) {
  const unsigned selected_app = ui_steam_selected_app();
  g_steam_library = items;
  g_steam_installed = std::count_if(items.begin(), items.end(),
      [](const auto& item) { return item.installed; });
  g_steam_downloading = std::count_if(items.begin(), items.end(),
      [](const auto& item) { return item.downloading || item.queued; });
  filter_steam_items(selected_app);
}

void ui_set_steam_friends(const std::vector<ui_steam_friend>& friends) {
  g_steam_friends = friends;
}

void ui_set_steam_achievements(const std::vector<ui_steam_ach>& achs) {
  g_steam_achs = achs;
}

void ui_quick_menu_nav_up() {
  if (g_qm_selected > 0) {
    --g_qm_selected;
    ui_sfx_move();
  }
}
void ui_quick_menu_nav_down() {
  if (g_qm_selected < 5) {
    ++g_qm_selected;
    ui_sfx_move();
  }
}
int ui_quick_menu_selected() { return g_qm_selected; }

void ui_set_input_mode(bool controller_active, bool pad_connected) {
  g_controller_active = controller_active;
  g_pad_connected = pad_connected;
}

void ui_set_pointer_pos(int x, int y) {
  g_ptr_x = x;
  g_ptr_y = y;
}

void ui_set_cursor_visible(bool visible) { g_cursor_visible = visible; }
bool ui_can_draw_cursor() { return prepare_vector_cursor(); }

int ui_settings_step(int direction) {
  const auto& rows = k_settings_sections[selected_settings_section()].rows;
  const auto current = std::find(rows.begin(), rows.end(), g_set_selected);
  const int index = current == rows.end() ? 0 : static_cast<int>(current - rows.begin());
  return rows[std::clamp(index + direction, 0, static_cast<int>(rows.size()) - 1)];
}

int ui_settings_next_section() {
  const int next = (selected_settings_section() + 1) % static_cast<int>(std::size(k_settings_sections));
  return k_settings_sections[next].rows.front();
}


// Shelf launch: a plain black screen with one line instead of the dashboard
std::wstring g_splash;
void ui_set_splash(std::wstring text) { g_splash = std::move(text); }
void ui_toast(std::wstring message, float duration_sec) {
  g_toast_msg = std::move(message);
  g_toast_max = std::max(0.5f, duration_sec);
  g_toast_ttl = g_toast_max;
}

void ui_set_storage(double used_gb, double total_gb) {
  g_storage_used_gb = used_gb;
  g_storage_total_gb = total_gb;
}

void ui_set_usb_state(const std::vector<std::wstring>& volume_summaries,
                      const std::vector<ui_usb_item>& items,
                      bool installing, float install_pct,
                      const std::wstring& install_label) {
  g_usb_volumes = volume_summaries;
  g_usb_items = items;
  g_usb_installing = installing;
  g_usb_install_pct = install_pct;
  g_usb_install_label = install_label;
  if (g_usb_items.empty()) {
    g_usb_selected = 0;
  } else if (g_usb_selected >= (int)g_usb_items.size()) {
    g_usb_selected = (int)g_usb_items.size() - 1;
  }
}

int ui_library_filter() { return g_lib_filter; }
void ui_show_found_game(const std::string& cover_key, const std::wstring& name,
                        const std::wstring& source, const std::wstring& platform) {
  g_found.active = true;
  g_found.cover_key = cover_key;
  g_found.name = name;
  g_found.source = source;
  g_found.platform = platform;
  g_found.t = 0.0f;
}
bool ui_found_game_active() { return g_found.active; }
void ui_hide_found_game() { g_found.active = false; }
int ui_library_columns() { return std::max(1, g_lib_cols); }
void ui_library_set_filter(int filter) {
  g_lib_filter = std::clamp(filter, 0, 1);
  if (g_lib_filter == 0) g_lib_platform.clear();
}
void ui_library_cycle(int dir) {
  const std::vector<lib_tab> tabs = lib_tabs();
  const int n = (int)tabs.size();
  const int next = std::clamp(lib_active_tab(tabs) + (dir < 0 ? -1 : 1), 0, n - 1);
  lib_select_tab(tabs[next]);
}
int ui_library_move(int cur, int delta) {
  const std::vector<int> view = lib_view();
  if (view.empty()) return cur;
  int pos = -1;
  for (int p = 0; p < (int)view.size(); ++p)
    if (view[p] == cur) pos = p;
  if (pos < 0) return view.front();  // selection outside this collection
  return view[std::clamp(pos + delta, 0, (int)view.size() - 1)];
}
// Up/down in the mixed Library rows: the tile in the next row whose middle
// is nearest this one's.
int ui_library_move_row(int cur, int dir) {
  const std::vector<int> view = lib_view();
  if (view.empty()) return cur;
  int pos = -1;
  for (int p = 0; p < (int)view.size(); ++p)
    if (view[p] == cur) pos = p;
  if (pos < 0) return view.front();
  const lib_flow_t F = lib_flow(view, pos);
  const int want = F.t[pos].row + (dir < 0 ? -1 : 1);
  const float mid = F.t[pos].x + F.t[pos].w * 0.5f;
  int best = -1;
  float best_d = 1e9f;
  for (int p = 0; p < (int)view.size(); ++p) {
    if (F.t[p].row != want) continue;
    const float d = std::fabs(F.t[p].x + F.t[p].w * 0.5f - mid);
    if (d < best_d) best_d = d, best = p;
  }
  return best < 0 ? cur : view[best];
}
int ui_usb_selected() { return g_usb_selected; }
void ui_usb_nav_up() {
  if (g_usb_selected > 0) {
    --g_usb_selected;
    ui_sfx_move();
  }
}
void ui_usb_nav_down() {
  if (g_usb_selected + 1 < (int)g_usb_items.size()) {
    ++g_usb_selected;
    ui_sfx_move();
  }
}

void ui_set_upload_progress(uint64_t done_bytes, uint64_t total_bytes,
                            std::wstring label) {
  g_upload_done = done_bytes;
  g_upload_total = total_bytes;
  g_upload_label = std::move(label);
}

void ui_set_tools(const std::vector<ui_tool_item>& tools, int selected,
                  std::wstring last_result) {
  g_tools = tools;
  if (!g_tools.empty()) {
    g_tool_selected = std::clamp(selected, 0, (int)g_tools.size() - 1);
  } else {
    g_tool_selected = 0;
  }
  g_tool_result = std::move(last_result);
}

void ui_tools_nav_up() {
  if (g_tool_selected > 0) {
    --g_tool_selected;
    ui_sfx_move();
  }
}

void ui_tools_nav_down() {
  if (g_tool_selected + 1 < (int)g_tools.size()) {
    ++g_tool_selected;
    ui_sfx_move();
  }
}

int ui_tools_selected() { return g_tool_selected; }

void ui_log_scroll(int delta) {
  g_log_scroll_offset = std::max(0, g_log_scroll_offset + delta);
}

void ui_set_delete_confirm(int game_index) { g_delete_confirm_idx = game_index; }

int32_t ui_init(unsigned width, unsigned height, void* d2d_factory_v,
             void* dwrite_factory_v, void* d2d_device_v, void* swapchain_v) {
  if (!width || !height || !d2d_factory_v || !dwrite_factory_v ||
      !d2d_device_v || !swapchain_v) return E_INVALIDARG;
  g_w = (float)width;
  g_h = (float)height;
  g_factory = (ID2D1Factory1*)d2d_factory_v;
  g_d2d_device = (ID2D1Device*)d2d_device_v;
  g_dw = (IDWriteFactory*)dwrite_factory_v;
  g_swap = (IDXGISwapChain1*)swapchain_v;
  if (g_factory) g_factory->AddRef();
  if (g_dw) g_dw->AddRef();
  if (g_d2d_device) g_d2d_device->AddRef();
  if (g_swap) g_swap->AddRef();

  HRESULT hr = g_d2d_device->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &g_ctx);
  if (FAILED(hr)) {
    ui_shutdown();
    return hr;
  }
  auto create_brush = [&](D2D1_COLOR_F color, ID2D1SolidColorBrush** brush) {
    if (SUCCEEDED(hr)) hr = g_ctx->CreateSolidColorBrush(color, brush);
  };

  create_brush(D2D1::ColorF(1.000f, 1.000f, 1.000f, 1.0f), &g_br_white);
  create_brush(D2D1::ColorF(0.875f, 0.812f, 0.788f, 1.0f), &g_br_accent);
  create_brush(D2D1::ColorF(0.788f, 0.710f, 0.682f, 1.0f), &g_br_accent2);
  create_brush(D2D1::ColorF(0.078f, 0.075f, 0.094f, 1.0f), &g_br_ink);
  create_brush(D2D1::ColorF(0.895f, 0.885f, 0.905f, 1.0f), &g_br_sub);
  create_brush(D2D1::ColorF(0.675f, 0.660f, 0.700f, 1.0f), &g_br_dim);
  create_brush(D2D1::ColorF(0.110f, 0.118f, 0.149f, 0.86f), &g_br_glass);
  create_brush(D2D1::ColorF(0.165f, 0.176f, 0.220f, 0.92f), &g_br_glass2);
  create_brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.16f), &g_br_border);
  create_brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.38f), &g_br_border_hi);
  create_brush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.10f), &g_br_pill_bg);
  create_brush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.62f), &g_br_shadow);
  create_brush(D2D1::ColorF(0.208f, 0.780f, 0.349f, 1.0f), &g_br_xbox_a);
  create_brush(D2D1::ColorF(0.898f, 0.282f, 0.302f, 1.0f), &g_br_xbox_b);
  create_brush(D2D1::ColorF(0.169f, 0.541f, 1.000f, 1.0f), &g_br_xbox_x);
  create_brush(D2D1::ColorF(0.961f, 0.718f, 0.000f, 1.0f), &g_br_xbox_y);

  auto create_font = [&](DWRITE_FONT_WEIGHT weight, float size, IDWriteTextFormat** format) {
    if (SUCCEEDED(hr))
      hr = g_dw->CreateTextFormat(L"Segoe UI", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                  DWRITE_FONT_STRETCH_NORMAL, size, L"en-US", format);
  };
  const float fscale = std::min(g_w / 1440.0f, g_h / 810.0f);
  create_font(DWRITE_FONT_WEIGHT_BOLD, 50.0f * fscale, &g_f_hero);
  create_font(DWRITE_FONT_WEIGHT_BOLD, 36.0f * fscale, &g_f_hero_md);
  create_font(DWRITE_FONT_WEIGHT_BOLD, 44.0f * fscale, &g_f_stat);
  create_font(DWRITE_FONT_WEIGHT_SEMI_BOLD, 24.0f * fscale, &g_f_h2);
  create_font(DWRITE_FONT_WEIGHT_SEMI_BOLD, 18.0f * fscale, &g_f_nav);
  create_font(DWRITE_FONT_WEIGHT_NORMAL, 16.5f * fscale, &g_f_body);
  create_font(DWRITE_FONT_WEIGHT_NORMAL, 14.0f * fscale, &g_f_small);
  g_dw->CreateTextFormat(L"Consolas", nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                         DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                         13.5f * fscale, L"en-US", &g_f_mono);
  create_font(DWRITE_FONT_WEIGHT_BOLD, 12.5f * fscale, &g_f_btn);

  if (FAILED(hr)) {
    ui_shutdown();
    return hr;
  }

  // Upload embedded Tiramisu mascot badge bitmap (avatar_bear.png)
  D2D1_BITMAP_PROPERTIES mp = D2D1::BitmapProperties(
      D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                        D2D1_ALPHA_MODE_PREMULTIPLIED));
  g_ctx->CreateBitmap(D2D1::SizeU(k_mascot_w, k_mascot_h), k_mascot_bgra,
                      k_mascot_w * 4, mp, &g_mascot_bmp);
  return S_OK;
}

void ui_shutdown() {
  for (auto& kv : g_cover_bmps) {
    if (kv.second.bmp) kv.second.bmp->Release();
  }
  g_cover_bmps.clear();
  for (auto& kv : g_hero_bmps) {
    if (kv.second.bmp) kv.second.bmp->Release();
  }
  g_hero_bmps.clear();
  for (auto& kv : g_square_bmps) {
    if (kv.second.bmp) kv.second.bmp->Release();
  }
  g_square_bmps.clear();
  ui_release_core_frame();
  auto rel = [](auto*& p) {
    if (p) { p->Release(); p = nullptr; }
  };
  rel(g_boot_bmp);
  rel(g_mascot_bmp);
  rel(g_br_white); rel(g_br_accent); rel(g_br_accent2); rel(g_br_ink);
  rel(g_br_sub); rel(g_br_dim); rel(g_br_glass); rel(g_br_glass2);
  rel(g_br_border); rel(g_br_border_hi); rel(g_br_pill_bg); rel(g_br_shadow);
  rel(g_br_xbox_a); rel(g_br_xbox_b); rel(g_br_xbox_x); rel(g_br_xbox_y);
  rel(g_f_hero); rel(g_f_hero_md); rel(g_f_stat); rel(g_f_h2); rel(g_f_nav);
  rel(g_f_body); rel(g_f_small); rel(g_f_mono); rel(g_f_btn);
  rel(g_cursor_shape);
  rel(g_ctx); rel(g_dw); rel(g_d2d_device); rel(g_swap); rel(g_factory);
}

void ui_set_games(const std::vector<ui_game>& games, int selected) {
  const int prev_sel = g_selected;
  g_games = games;
  g_selected = selected;
  if (!g_games.empty() && g_selected >= 0 && g_selected < (int)g_games.size()) {
    const std::string& next_key = g_games[g_selected].key_utf8;
    if (g_hero_cur_key.empty()) {
      g_hero_cur_key = next_key;
      g_hero_xfade_t = 1.0f;
    } else if (next_key != g_hero_cur_key) {
      g_hero_prev_key = g_hero_cur_key;
      g_hero_cur_key = next_key;
      g_hero_xfade_t = 0.0f;
      if (prev_sel != g_selected) ui_sfx_move();
    }
  }
}
void ui_set_lines(const std::vector<std::wstring>& lines) { g_lines = lines; }
void ui_set_setup(const std::vector<std::wstring>& steps, int done_count,
                  bool finished) {
  g_setup_steps = steps;
  g_setup_done_count = done_count;
  g_setup_finished = finished;
}
void ui_dismiss_first_run() {
  g_first_run = false;
  if (g_screen == UI_TOOLS) g_screen = UI_SHELF;
}
void ui_set_control_hint(std::wstring hint) { g_control_hint.swap(hint); }
void ui_set_transfer(std::wstring url, std::wstring status) {
  g_transfer_url.swap(url);
  g_transfer_status.swap(status);
}
void ui_set_screen(ui_screen s) {
  if (g_screen != s) {
    g_screen = s;
    g_tab_t = 0.0f;
    if (s < UI_TAB_COUNT && g_intro_t > 0.15f) ui_sfx_tab();
  }
}
void ui_set_quick_menu(bool visible) {
  g_quick_menu = visible;
  g_screen = visible ? UI_QUICKMENU : UI_SHELF;
}
void ui_set_fps(float fps) { g_fps = fps; }
void ui_set_sysinfo(const std::wstring& info) { g_sysinfo = info; }
void ui_set_settings(const ui_setting* rows, int count, int selected) {
  const bool moved = !g_set_rows.empty() && selected != g_set_selected;
  g_set_rows.assign(rows, rows + (count > 0 ? count : 0));
  g_set_selected = selected;
  if (moved) ui_sfx_move();
}
void ui_set_log_tail(const std::vector<std::wstring>& lines) { g_log_tail = lines; }

void ui_set_qr(const std::string& qr_text) {
  if (g_qr_text == qr_text) return;
  g_qr_text = qr_text;
  g_qr_size = 0;
  if (!qr_text.empty()) {
    uint8_t work[qrcodegen_BUFFER_LEN_MAX];
    if (qrcodegen_encodeText(qr_text.c_str(), work, g_qr, qrcodegen_Ecc_MEDIUM,
                             qrcodegen_VERSION_MIN, qrcodegen_VERSION_MAX,
                             qrcodegen_Mask_AUTO, true)) {
      g_qr_size = qrcodegen_getSize(g_qr);
    }
  }
}

ui_click ui_hit_test(int x, int y) {
  auto hits = [x, y](float l, float t, float w, float h) {
    return x >= l && y >= t && x < l + w && y < t + h;
  };
  if (g_screen == UI_QUICKMENU) {
    const float pw = sx(1040.0f);
    const float ph = sy(630.0f);
    const float px = (g_w - pw) * 0.5f;
    const float py = (g_h - ph) * 0.5f;
    const float col_y = py + sy(108.0f);
    const float left_w = pw * 0.39f;
    const float row_h = sy(56.0f);
    for (int i = 0; i < 6; ++i) {
      const float ry = col_y + i * row_h;
      if (hits(px + sx(24.0f), ry, left_w - sx(12.0f), row_h - sy(8.0f))) {
        g_qm_selected = i;
        return {ui_click_type::quick_menu_item, i};
      }
    }
    return {ui_click_type::none, 0};
  }

  // Top capsule nav bar tabs
  const nav_layout nl = get_nav_layout();
  for (int i = 0; i < UI_TAB_COUNT; ++i) {
    if (hits(nl.nav_x + i * nl.tab_w, nl.nav_y, nl.tab_w, nl.nav_h)) {
      return {ui_click_type::tab, i};
    }
  }
  // Clicking Wi-Fi icon jumps to Tools/Transfer
  if (hits(nl.wifi_cx - sc(26.0f), nl.wifi_cy - sc(26.0f), sc(52.0f), sc(52.0f))) {
    return {ui_click_type::open_transfer, 0};
  }

  const float pad_x = sx(44.0f);
  const float top_y = sy(108.0f);
  const float gap = sx(18.0f);
  const float full_w = g_w - 2.0f * pad_x;

  // Row + buttons (draw_game_row): tile clicks select / play, buttons act.
  auto row_hit = [&](const home_layout& H, const std::vector<int>& view,
                     bool library_tab) -> ui_click {
    int sel_pos = 0;
    for (int p = 0; p < (int)view.size(); ++p)
      if (view[p] == g_selected) sel_pos = p;
    for (int pos = sel_pos; pos < (int)view.size(); ++pos) {
      const float tx = home_tile_x(H, pos, sel_pos);
      if (tx > g_w) break;
      const float ts = (pos == sel_pos) ? H.big : H.tile_sm;
      if (hits(tx, H.row_y, ts, ts * H.aspect))
        return (pos == sel_pos) ? ui_click{ui_click_type::play, view[pos]}
                                : ui_click{ui_click_type::select_game, view[pos]};
    }
    const int sel = view[sel_pos];
    for (const row_button& b : row_buttons(H, g_games[sel], library_tab)) {
      if (!hits(b.x, H.btn_y, b.w, H.btn_h)) continue;
      switch (b.kind) {
        case row_btn::play: return {ui_click_type::play, sel};
        case row_btn::switch_exe: return {ui_click_type::cycle_exe, sel};
        case row_btn::input: return {ui_click_type::cycle_input, sel};
        case row_btn::core: return {ui_click_type::none, 0};
        case row_btn::library: return {ui_click_type::tab, UI_LIBRARY};
        case row_btn::uninstall:
          return {g_games[sel].is_external ? ui_click_type::install_usb_game
                                           : ui_click_type::delete_game,
                  sel};
      }
    }
    return {ui_click_type::none, 0};
  };
  if (g_screen == UI_SHELF) {
    const home_layout H = home_layout_get();
    const bool has_game =
        !g_games.empty() && g_selected >= 0 && g_selected < (int)g_games.size();
    if (!has_game) {
      if (hits(H.x0, H.btn_y, sx(230.0f), H.btn_h)) return {ui_click_type::open_transfer, 0};
      return {ui_click_type::none, 0};
    }
    std::vector<int> all(g_games.size());
    for (int i = 0; i < (int)all.size(); ++i) all[i] = i;
    const ui_click c = row_hit(H, all, false);
    if (c.type != ui_click_type::none) return c;
  } else if (g_screen == UI_LIBRARY) {
    // Same rectangles as draw_library_screen (lib_layout / library_grid_layout).
    const std::vector<lib_tab> tabs = lib_tabs();
    const library_layout L = lib_layout(tabs);
    for (int i = 0; i < L.tab_n; ++i) {
      if (hits(L.tab_x[i], L.tab_y, L.tab_w[i], L.tab_h)) {
        lib_select_tab(tabs[i]);
        return {ui_click_type::library_filter, g_lib_filter};
      }
    }
    if (hits(L.act_x[0], L.act_y, L.act_w[0], L.act_h)) return {ui_click_type::rescan_usb, 0};
    if (hits(L.act_x[1], L.act_y, L.act_w[1], L.act_h))
      return {ui_click_type::pick_usb_folder, 0};
    if (hits(L.act_x[2], L.act_y, L.act_w[2], L.act_h)) return {ui_click_type::tab, UI_TOOLS};
    if (hits(L.act_x[3], L.act_y, L.act_w[3], L.act_h)) return {ui_click_type::tab, UI_STEAM};
    auto bar_btn = [&](int i) { return hits(L.btn_x[i], L.btn_y, L.btn_w[i], L.btn_h); };

    if (g_lib_filter == 1) {
      const bool has_usb = g_usb_selected >= 0 && g_usb_selected < (int)g_usb_items.size();
      if (has_usb && bar_btn(0)) return {ui_click_type::install_usb_item, g_usb_selected};
      if (bar_btn(1)) return {ui_click_type::rescan_usb, 0};
      if (bar_btn(2)) return {ui_click_type::pick_usb_folder, 0};
      const float row_h = sy(62.0f);
      const int max_vis = std::max(1, (int)(L.grid_h / row_h));
      const int n = (int)g_usb_items.size();
      const int start = (n > max_vis)
                            ? std::clamp(g_usb_selected - max_vis / 2, 0, n - max_vis)
                            : 0;
      for (int i = start; i < n && (i - start) < max_vis; ++i) {
        const float ry = L.grid_y + (i - start) * row_h;
        if (hits(L.pad_x, ry, L.full_w, row_h - sy(8.0f))) {
          const bool same = (i == g_usb_selected);
          g_usb_selected = i;
          return {same ? ui_click_type::install_usb_item : ui_click_type::select_usb_item, i};
        }
      }
      return {ui_click_type::none, 0};
    }

    // games collection: the 2016 Steam grid + game strip (draw_library_screen)
    const std::vector<int> view = lib_view();
    if (!view.empty()) {
      int sel_pos = 0;
      for (int p = 0; p < (int)view.size(); ++p)
        if (view[p] == g_selected) sel_pos = p;
      const lib_flow_t F = lib_flow(view, sel_pos);
      for (int pos = 0; pos < (int)view.size(); ++pos) {
        const lib_tile& T = F.t[pos];
        if (T.row < F.top_row || T.row >= F.top_row + F.rows_vis) continue;
        if (hits(T.x, T.y, T.w, T.h))
          return pos == sel_pos ? ui_click{ui_click_type::play, view[pos]}
                                : ui_click{ui_click_type::select_game, view[pos]};
      }
    }
  } else if (g_screen == UI_GOG) {
    const gog_layout L = gog_layout_get();
    const int start = gog_first_visible(L);
    for (int i = start; i < (int)g_gog_items.size() && i - start < L.max_vis; ++i) {
      const float ry = L.list_y0 + (i - start) * L.row_h;
      if (hits(L.pad_x + sx(16.0f), ry, L.left_w - sx(32.0f), L.row_h - sy(8.0f))) {
        const bool same = i == g_gog_selected;
        g_gog_selected = i;
        return {same ? ui_click_type::gog_action : ui_click_type::none, i};
      }
    }
    if (!g_gog_items.empty() &&
        hits(L.right_x + sx(24.0f), L.top_y + sy(106.0f), L.right_w - sx(48.0f), sy(48.0f)))
      return {ui_click_type::gog_action, g_gog_selected};
  } else if (g_screen == UI_STEAM) {
    const float full_h = g_h - top_y - sy(54.0f);
    const float left_w = full_w * 0.54f;
    const float right_x = pad_x + left_w + gap;
    const float right_w = full_w - left_w - gap;
    const float filter_w = (left_w - sx(48.0f)) / 3;
    for (int i = 0; i < 3; ++i) {
      const float x = pad_x + sx(16.0f) + i * (filter_w + sx(8.0f));
      if (hits(x, top_y + sy(62.0f), filter_w, sy(36.0f))) {
        if (i != g_steam_filter) ui_steam_cycle_filter(i - g_steam_filter);
        return {ui_click_type::select_steam, 0};
      }
    }
    const float list_y0 = top_y + sy(112.0f);
    const float row_h = sy(68.0f);
    const int max_vis = std::max(1, (int)((full_h - sy(128.0f)) / row_h));
    int start = ((int)g_steam_items.size() > max_vis)
                    ? std::clamp(g_steam_selected - max_vis / 2, 0,
                                 (int)g_steam_items.size() - max_vis)
                    : 0;
    for (int i = start; i < (int)g_steam_items.size() && (i - start) < max_vis; ++i) {
      const float ry = list_y0 + (i - start) * row_h;
      if (hits(pad_x + sx(16.0f), ry, left_w - sx(32.0f), row_h - sy(8.0f))) {
        g_steam_selected = i;
        return {ui_click_type::select_steam, i};
      }
    }
    if (hits(right_x + sx(24.0f), top_y + sy(104.0f), right_w - sx(48.0f), sy(48.0f))) {
      return {ui_click_type::steam_action, g_steam_selected};
    }
    if (!(g_qr_size > 0 && g_qr_text.find("s.team") != std::string::npos) &&
        hits(right_x + sx(24.0f), top_y + full_h - sy(74.0f), right_w - sx(48.0f), sy(46.0f))) {
      return {ui_click_type::steam_qr, 0};
    }
  } else if (g_screen == UI_TOOLS) {
    const float left_w = full_w * 0.42f;
    const float right_x = pad_x + left_w + gap;
    const float right_w = full_w - left_w - gap;
    const float sys_h = sy(322.0f);
    const float trow_h = sy(38.0f);
    const float tlist_y = top_y + sy(50.0f);
    const int tmax_vis = std::max(1, (int)((sys_h - sy(62.0f)) / trow_h));
    const int tcount = (int)g_tools.size();
    const int tstart =
        tcount > tmax_vis
            ? std::clamp(g_tool_selected - tmax_vis / 2, 0, tcount - tmax_vis)
            : 0;
    for (int i = tstart; i < tcount && (i - tstart) < tmax_vis; ++i) {
      const float ry = tlist_y + (i - tstart) * trow_h;
      if (hits(right_x + sx(18.0f), ry, right_w - sx(36.0f), trow_h - sy(5.0f))) {
        g_tool_selected = i;
        return {ui_click_type::run_tool, i};
      }
    }
  } else if (g_screen == UI_SETTINGS) {
    const float full_h = g_h - top_y - sy(54.0f);
    const float left_w = full_w * 0.25f;
    const float right_x = pad_x + left_w + gap;
    const float right_w = full_w - left_w - gap;
    if (hits(pad_x + sx(18.0f), top_y + full_h - sy(144.0f),
             left_w - sx(36.0f), sy(40.0f))) {
      return {ui_click_type::reset_settings, 0};
    }
    for (int i = 0; i < static_cast<int>(std::size(k_settings_sections)); ++i) {
      if (hits(pad_x + sx(18.0f), top_y + sy(116.0f + 48.0f * i),
               left_w - sx(36.0f), sy(40.0f))) {
        return {ui_click_type::select_settings_section, k_settings_sections[i].rows.front()};
      }
    }
    const float row_h = sy(58.0f);
    const auto& group = k_settings_sections[selected_settings_section()];
    int slot = 0;
    for (int i : group.rows) {
      if (i >= static_cast<int>(g_set_rows.size())) continue;
      const float ry = top_y + sy(90.0f) + slot++ * row_h;
      if (hits(right_x + sx(20.0f), ry, right_w - sx(40.0f), row_h - sy(6.0f))) {
        return {ui_click_type::select_setting, i};
      }
    }
  }
  return {ui_click_type::none, 0};
}

void ui_render() {
  if (!g_ctx || !g_swap) return;
  const ULONGLONG now_ms = GetTickCount64();
  const float dt = (g_last_frame_ms != 0 && now_ms > g_last_frame_ms)
                       ? std::clamp((float)(now_ms - g_last_frame_ms) * 0.001f,
                                    0.001f, 0.05f)
                       : 0.016f;
  g_last_frame_ms = now_ms;
  g_anim_time += dt;
  if (g_hero_xfade_t < 1.0f) {
    g_hero_xfade_t = std::min(1.0f, g_hero_xfade_t + dt / 0.34f);
  }
  if (g_toast_ttl > 0.0f) {
    g_toast_ttl -= dt;
    if (g_toast_ttl < 0.0f) g_toast_ttl = 0.0f;
  }

  ID2D1Image* old_target = nullptr;
  g_ctx->GetTarget(&old_target);
  ID2D1Bitmap1* bmp = nullptr;
  IDXGISurface* surf = nullptr;
  if (SUCCEEDED(g_swap->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surf))) {
    D2D1_BITMAP_PROPERTIES1 bp{};
    bp.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE};
    bp.bitmapOptions =
        D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
    bp.dpiX = 96.0f;
    bp.dpiY = 96.0f;
    if (FAILED(g_ctx->CreateBitmapFromDxgiSurface(surf, &bp, &bmp)) || !bmp) {
      surf->Release();
      if (old_target) old_target->Release();
      return;
    }
    g_ctx->SetTarget(bmp);
    g_ctx->BeginDraw();

    // Check if the full-screen HD Tiramisu startup boot animation is playing
    std::vector<uint8_t> boot_bgra;
    unsigned bw = 0, bh = 0;
    uint64_t bver = 0;
    float bop = 0.0f;
    const bool boot_active =
        boot_anim_get_frame(&boot_bgra, &bw, &bh, &bver, &bop);
    if (!boot_active && g_boot_bmp) {
      g_boot_bmp->Release();
      g_boot_bmp = nullptr;
      g_boot_frame_ver = 0;
    }

    // Hold the dashboard entrance choreography at t=0 while the boot animation
    // is opaque, then trigger the smooth staggered drop-in the exact moment the
    // boot animation begins dissolving (or is skipped)!
    if (boot_active && bop >= 0.995f) {
      g_boot_was_active = true;
      g_intro_t = 0.0f;
      g_tab_t = 0.0f;
    } else {
      if (g_boot_was_active) {
        g_boot_was_active = false;
        g_intro_t = 0.0f;
        g_tab_t = 0.0f;
      }
      g_intro_t = std::min(10.0f, g_intro_t + dt);
      g_tab_t = std::min(10.0f, g_tab_t + dt);
    }

    // Draw dashboard underneath whenever boot animation isn't 100% opaque
    // (gives a silky 0.45s crossfade dissolve straight into the choreographed entrance!)
    if (!boot_active || bop < 0.995f) {
      if (!g_splash.empty()) {
        g_ctx->Clear(D2D1::ColorF(0x000000));
        text_out_line(g_f_h2, 0.0f, g_h * 0.5f - sy(30.0f), g_w, sy(60.0f), g_splash.c_str(),
                      g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
                      DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
      } else if (g_screen == UI_QUICKMENU) {
        draw_quick_menu();
      } else {
        draw_ambient_background();
        if (g_screen == UI_LIBRARY) draw_library_backdrop();
        if (g_screen == UI_SHELF) draw_home_backdrop();
        draw_top_navigation();
        switch (g_screen) {
          case UI_SHELF:
            draw_home_screen();
            break;
          case UI_LIBRARY: {
            anim_scope tab_a(g_tab_t, 0.00f, 0.38f, 0.0f, sy(22.0f), 0.985f,
                             g_w * 0.5f, g_h * 0.5f);
            if (tab_a.visible) draw_library_screen();
            break;
          }
          case UI_STEAM: {
            anim_scope tab_a(g_tab_t, 0.00f, 0.38f, 0.0f, sy(22.0f), 0.985f,
                             g_w * 0.5f, g_h * 0.5f);
            if (tab_a.visible) draw_steam_screen();
            break;
          }
          case UI_GOG: {
            anim_scope tab_a(g_tab_t, 0.00f, 0.38f, 0.0f, sy(22.0f), 0.985f,
                             g_w * 0.5f, g_h * 0.5f);
            if (tab_a.visible) draw_gog_screen();
            break;
          }
          case UI_TOOLS: {
            anim_scope tab_a(g_tab_t, 0.00f, 0.38f, 0.0f, sy(22.0f), 0.985f,
                             g_w * 0.5f, g_h * 0.5f);
            if (tab_a.visible) draw_tools_screen();
            break;
          }
          case UI_SETTINGS: {
            anim_scope tab_a(g_tab_t, 0.00f, 0.38f, 0.0f, sy(22.0f), 0.985f,
                             g_w * 0.5f, g_h * 0.5f);
            if (tab_a.visible) draw_settings_screen();
            break;
          }
          default:
            draw_home_screen();
            break;
        }
        {
          anim_scope ov_a(g_intro_t, 0.45f, 0.35f, 0.0f, sy(14.0f));
          if (ov_a.visible) {
            if (longan::trt_settings_show_sysinfo()) draw_sysinfo_overlay();
            if (longan::trt_settings_show_fps()) draw_fps_overlay();
          }
        }
        draw_found_prompt(dt);
        draw_toast_overlay();
      }
      if (!boot_active) draw_vector_cursor();
    }

    if (boot_active && bw > 0 && bh > 0) {
      if (!g_boot_bmp || g_boot_frame_ver != bver) {
        if (g_boot_bmp) {
          g_boot_bmp->Release();
          g_boot_bmp = nullptr;
        }
        D2D1_BITMAP_PROPERTIES bp2 = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM,
                              D2D1_ALPHA_MODE_PREMULTIPLIED));
        if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(bw, bh), boot_bgra.data(),
                                          bw * 4, bp2, &g_boot_bmp))) {
          g_boot_frame_ver = bver;
        }
      }
      if (g_boot_bmp) {
        if (bop >= 0.995f) g_ctx->Clear(D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f));
        D2D1_RECT_F dst{0.0f, 0.0f, g_w, g_h};
        D2D1_RECT_F src{0.0f, 0.0f, (float)bw, (float)bh};
        g_ctx->DrawBitmap(g_boot_bmp, &dst, bop,
                          D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &src);
      }
    }

    g_ctx->EndDraw();
    bmp->Release();
    surf->Release();
    g_ctx->SetTarget(old_target);
    if (old_target) old_target->Release();
  }
}

// ---- emulator core frames (PS3 via librpcs3core.dll) ----
namespace {
ID2D1Bitmap* g_core_bmp = nullptr;
unsigned g_core_w = 0, g_core_h = 0;
}  // namespace

void ui_release_core_frame() {
  if (g_core_bmp) g_core_bmp->Release();
  g_core_bmp = nullptr;
  g_core_w = g_core_h = 0;
}

void ui_render_core_frame(const uint8_t* bgra, unsigned w, unsigned h, bool new_frame,
                          const std::wstring& title, const std::wstring& status) {
  if (!g_ctx || !g_swap) return;
  const ULONGLONG now_ms = GetTickCount64();
  const float dt = (g_last_frame_ms != 0 && now_ms > g_last_frame_ms)
                       ? std::clamp((float)(now_ms - g_last_frame_ms) * 0.001f, 0.001f, 0.05f)
                       : 0.016f;
  g_last_frame_ms = now_ms;
  g_anim_time += dt;
  if (g_toast_ttl > 0.0f) g_toast_ttl = std::max(0.0f, g_toast_ttl - dt);

  ID2D1Image* old_target = nullptr;
  g_ctx->GetTarget(&old_target);
  IDXGISurface* surf = nullptr;
  if (FAILED(g_swap->GetBuffer(0, __uuidof(IDXGISurface), (void**)&surf))) {
    if (old_target) old_target->Release();
    return;
  }
  D2D1_BITMAP_PROPERTIES1 bp{};
  bp.pixelFormat = {DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE};
  bp.bitmapOptions = D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW;
  bp.dpiX = bp.dpiY = 96.0f;
  ID2D1Bitmap1* target = nullptr;
  if (FAILED(g_ctx->CreateBitmapFromDxgiSurface(surf, &bp, &target)) || !target) {
    surf->Release();
    if (old_target) old_target->Release();
    return;
  }
  g_ctx->SetTarget(target);
  g_ctx->BeginDraw();
  g_ctx->Clear(D2D1::ColorF(0, 0, 0, 1));

  if (bgra && w && h) {
    if (!g_core_bmp || g_core_w != w || g_core_h != h) {
      ui_release_core_frame();
      D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
          D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE));
      if (SUCCEEDED(g_ctx->CreateBitmap(D2D1::SizeU(w, h), bgra, w * 4, props, &g_core_bmp))) {
        g_core_w = w;
        g_core_h = h;
      }
    } else if (new_frame) {
      g_core_bmp->CopyFromMemory(nullptr, bgra, w * 4);
    }
  }
  if (g_core_bmp) {
    // fit the emulated display into the TV, black bars where the aspect differs
    const float s = std::min(g_w / (float)g_core_w, g_h / (float)g_core_h);
    const float dw = g_core_w * s, dh = g_core_h * s;
    const D2D1_RECT_F dst{(g_w - dw) * 0.5f, (g_h - dh) * 0.5f, (g_w + dw) * 0.5f,
                          (g_h + dh) * 0.5f};
    g_ctx->DrawBitmap(g_core_bmp, &dst, 1.0f, D2D1_INTERPOLATION_MODE_LINEAR, nullptr);
  } else {
    // booting: the game's name and what the core is doing
    text_out_line(g_f_hero_md, sx(64.0f), g_h * 0.42f, g_w - sx(128.0f), sy(56.0f),
                  title.c_str(), g_br_white, DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER, true);
    text_out_line(g_f_body, sx(64.0f), g_h * 0.42f + sy(64.0f), g_w - sx(128.0f), sy(30.0f),
                  status.c_str(), g_br_dim, DWRITE_TEXT_ALIGNMENT_CENTER,
                  DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
  }
  draw_toast_overlay();

  g_ctx->EndDraw();
  target->Release();
  surf->Release();
  g_ctx->SetTarget(old_target);
  if (old_target) old_target->Release();
}

} // namespace longan
