// tiramisu/src/host/games_storage.h
// Picks the primary games folder (where LAN uploads, USB copies and Steam
// downloads land). The default is the Xbox Dev Mode D:\DevelopmentFiles
// partition so large installs do not live inside the app's LocalState;
// LocalState\games stays the fallback and is always still scanned.
//
// Pure std::string logic: the writability probe is injected, so this is
// offline-gateable on Linux (tests/test_games_storage.cpp).
#ifndef TIRAMISU_GAMES_STORAGE_H
#define TIRAMISU_GAMES_STORAGE_H

#include <cctype>
#include <functional>
#include <string>

namespace longan {

struct games_storage_choice {
  std::string games_dir;   // primary install/scan root
  std::string legacy_dir;  // LocalState\games when it is not games_dir, else ""
  std::string staging_dir; // temp area for uploads/copies, same volume as games_dir
  bool configured = false; // games_dir is the configured root (not the fallback)
  std::string note;        // one log line explaining the choice
};

// Trim spaces and trailing separators ("D:\x\" -> "D:\x", but "D:\" stays).
inline std::string games_storage_normalize(std::string p) {
  const auto b = p.find_first_not_of(" \t\r\n\"");
  if (b == std::string::npos) return {};
  const auto e = p.find_last_not_of(" \t\r\n\"");
  p = p.substr(b, e - b + 1);
  while (p.size() > 1 && (p.back() == '\\' || p.back() == '/')) {
    if (p.size() == 3 && p[1] == ':') break;  // keep drive root "D:\"
    p.pop_back();
  }
  return p;
}

// `usable(dir)` must create the directory tree if needed and confirm a file
// can be written there. It is only called for a non-empty configured root.
inline games_storage_choice choose_games_storage(
    const std::string& local_state, const std::string& configured_root,
    const std::function<bool(const std::string&)>& usable, char sep = '\\') {
  games_storage_choice c;
  const std::string local_games = local_state + sep + "games";
  const std::string local_staging = local_state + sep + "incoming";
  const std::string root = games_storage_normalize(configured_root);
  if (root.empty()) {
    c.games_dir = local_games;
    c.staging_dir = local_staging;
    c.note = "games storage: LocalState (games_storage_root is blank)";
    return c;
  }
  if (usable && usable(root)) {
    c.games_dir = root;
    c.configured = true;
    // Stage next to the games folder so a finished upload is a same-volume
    // rename, and partial files never count against LocalState.
    const bool drive_root = root.size() <= 3 && root.size() >= 2 && root[1] == ':';
    c.staging_dir = drive_root
        ? (root.size() == 2 ? root + sep : root) + "TiramisuIncoming"
        : root + "-incoming";
    if (usable && !usable(c.staging_dir)) c.staging_dir = local_staging;
    c.note = "games storage: " + root + " (staging " + c.staging_dir + ")";
  } else {
    c.games_dir = local_games;
    c.staging_dir = local_staging;
    c.note = "games storage: " + root +
             " is not writable; falling back to LocalState";
    return c;
  }
  bool same = c.games_dir.size() == local_games.size();
  for (size_t i = 0; same && i < local_games.size(); ++i) {
    char a = c.games_dir[i], b = local_games[i];
    if (a == '/') a = '\\';
    if (b == '/') b = '\\';
    same = std::tolower((unsigned char)a) == std::tolower((unsigned char)b);
  }
  if (!same) c.legacy_dir = local_games;
  return c;
}

}  // namespace longan

#endif
