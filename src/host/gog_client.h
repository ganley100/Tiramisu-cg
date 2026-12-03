// tiramisu/src/host/gog_client.h
// GOG on the console: account sign-in, the user's GOG library and native
// installs through GOG's content system (gog_content.h). Each install is its
// own Library game (games_dir\<title>), launched from its goggame-<id>.info
// play task. DOS games get the 64-bit DOSBox Staging in place of GOG's
// 32-bit DOSBox (which the x86 engine cannot run at game speed).
#ifndef TIRAMISU_HOST_GOG_CLIENT_H
#define TIRAMISU_HOST_GOG_CLIENT_H

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace longan {

// An add-on GOG ships in a game's build (DLC, or a bundled mod such as Deus
// Ex Revision), installable as its own Library game.
struct gog_addon {
  uint64_t id = 0;
  std::string name;
  bool owned = false;
};
// One public GOG build ("version") of a game.
struct gog_version {
  std::string build_id, version, date;
  std::string branch;   // "" = a normal release; else a GOG beta branch
  int generation = 2;   // 1 = GOG's older build format
};

struct gog_item {
  uint64_t id = 0;
  std::string title;
  std::string image;  // GOG art base URL (append "_392.jpg", "_glx_vertical_cover.webp"...)
  bool windows = true;
  bool installed = false;
  bool downloading = false;
  bool queued = false;
  float pct = 0.0f;
  uint64_t size_bytes = 0;
  std::string status;
  std::string install_dir;
  // filled by gog_client_fetch_extras()
  std::vector<gog_addon> addons;
  std::vector<gog_version> versions;
  bool extras_loaded = false;
  bool extras_loading = false;
  std::string extras_error;
};

struct gog_account {
  bool signed_in = false;
  bool busy = false;
  std::string user_id;
  std::string status_line;
};

// local_state: where the sign-in is kept (gog_auth.txt); games_dir: installs.
void gog_client_init(const std::string& local_state, const std::string& games_dir);

// The page the user signs in on (phone / PC).
std::string gog_client_login_url();
// Finish sign-in with what the user pasted (the on_login_success address or
// the bare code). False when no code is in it; the exchange runs async.
bool gog_client_sign_in(const std::string& pasted, std::function<void()> on_done = nullptr);
void gog_client_sign_out();

// Reload the GOG library (and which games are installed).
void gog_client_refresh(std::function<void()> on_done = nullptr);
void gog_client_rescan_local();

gog_account gog_client_account();
std::vector<gog_item> gog_client_items();

// Install / cancel; on_done runs on the worker thread after a finished install.
// `addon`: also install that add-on (it must be owned) as its own game,
// launched from the add-on's play task ("Deus Ex Revision").
// `build_id`: that GOG version instead of the newest, as its own game
// ("Title (GOG version 1.6.0.0)"). Both 0 / "" = the normal install.
// `offline`: the DRM-free offline installer (setup_*.exe + .bin parts),
// downloaded and unpacked on the console, in place of the Galaxy files.
bool gog_client_download(uint64_t id, std::function<void()> on_done = nullptr,
                         uint64_t addon = 0, const std::string& build_id = "",
                         bool offline = false);
// Read a game's add-ons (with ownership) and versions from GOG; async,
// results land in gog_item::addons / versions.
bool gog_client_fetch_extras(uint64_t id);
// A private beta's password (GOG Galaxy: Settings > Beta channels): its
// builds then show in gog_client_fetch_extras() and can be installed.
void gog_client_set_beta_password(uint64_t id, const std::string& password);
bool gog_client_cancel(uint64_t id);

}  // namespace longan

#endif
