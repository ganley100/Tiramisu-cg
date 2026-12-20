// tiramisu/src/host/disc_install.h - "Install from disc": unpack a CD game's
// InstallShield cabinets (data1.hdr / data1.cab) from a disc image on the
// Xbox drive into a normal game folder, then keep the image beside it as the
// disc in drive D:.
#ifndef TIRAMISU_HOST_DISC_INSTALL_H
#define TIRAMISU_HOST_DISC_INSTALL_H

#include <cstdint>
#include <string>
#include <vector>

struct disc_image_info {
  std::string path;       // full host path
  std::string rel;        // path relative to the games folder (the web id)
  std::string label;      // volume label, may be empty
  std::string installer;  // "installshield", "installshield3", "msi", "none", "unreadable"
  uint64_t bytes = 0;
  bool installed = false; // sits in a game folder that already has game files
};

// Disc images in the games folder (top level and one folder down).
std::vector<disc_image_info> disc_install_list(const std::string& games_dir);

// Start installing `rel` (from disc_install_list) as game `name` (empty: the
// image's label or file name). False with *err when it cannot start.
bool disc_install_start(const std::string& games_dir, const std::string& rel,
                        const std::string& name, std::string* err);

// Progress for /api/status: active, phase text ("Installing: 12/340 files").
bool disc_install_phase(std::string* phase);

// Once per finished install: true with the game name (or the error).
bool disc_install_take_result(std::string* game, std::string* error);

#endif
