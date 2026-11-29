// tiramisu/src/host/disc_media.h
// What kind of disc is in an optical drive, from the files at its root.
// Used by the disc-drive probe (usb_storage.cpp) to log what Tiramisu can see
// and to decide whether a readable disc is offered like a USB drive.
// Filesystem access is injected; offline gate: tests/test_disc_media.cpp.
#ifndef TIRAMISU_DISC_MEDIA_H
#define TIRAMISU_DISC_MEDIA_H

#include <cctype>
#include <functional>
#include <string>

namespace longan {

enum class disc_kind {
  unknown,
  pc,         // Windows game / installer disc
  ps1,        // SYSTEM.CNF with BOOT=
  ps2,        // SYSTEM.CNF with BOOT2=
  ps3,        // PS3_DISC.SFB
  xbox,       // default.xbe (only if the drive exposes it — normally it can't)
  xbox360,    // default.xex (same)
  dvd_video,  // VIDEO_TS (copy-protected movie; not handled)
  bd_video,   // BDMV (copy-protected movie; not handled)
};

inline const char* disc_kind_name(disc_kind k) {
  switch (k) {
    case disc_kind::pc: return "pc";
    case disc_kind::ps1: return "ps1";
    case disc_kind::ps2: return "ps2";
    case disc_kind::ps3: return "ps3";
    case disc_kind::xbox: return "xbox";
    case disc_kind::xbox360: return "xbox360";
    case disc_kind::dvd_video: return "dvd-video";
    case disc_kind::bd_video: return "bd-video";
    default: return "unknown";
  }
}

// exists(rel): file or folder at the disc root. read_text(rel): small file
// contents ("" when unreadable). any_exe(): an .exe at the root.
inline disc_kind classify_disc(const std::function<bool(const std::string&)>& exists,
                               const std::function<std::string(const std::string&)>& read_text,
                               const std::function<bool()>& any_exe) {
  if (exists("default.xex")) return disc_kind::xbox360;
  if (exists("default.xbe")) return disc_kind::xbox;
  if (exists("PS3_DISC.SFB") || exists("PS3_GAME")) return disc_kind::ps3;
  if (exists("SYSTEM.CNF")) {
    std::string t = read_text("SYSTEM.CNF");
    for (char& c : t) c = (char)std::toupper((unsigned char)c);
    if (t.find("BOOT2") != std::string::npos) return disc_kind::ps2;
    if (t.find("BOOT") != std::string::npos) return disc_kind::ps1;
  }
  if (exists("BDMV")) return disc_kind::bd_video;
  if (exists("VIDEO_TS")) return disc_kind::dvd_video;
  if (exists("autorun.inf") || exists("setup.exe") || any_exe()) return disc_kind::pc;
  return disc_kind::unknown;
}

// Discs offered like a USB drive (their game folders and images are scanned,
// played from the drive, or copied to the games folder).
inline bool disc_offered_as_volume(disc_kind k) {
  return k == disc_kind::pc || k == disc_kind::ps3 || k == disc_kind::xbox ||
         k == disc_kind::xbox360;
}

}  // namespace longan

#endif
