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
bool gog_client_download(uint64_t id, std::function<void()> on_done = nullptr);
bool gog_client_cancel(uint64_t id);

}  // namespace longan

#endif
