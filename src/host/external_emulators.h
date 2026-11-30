// tiramisu/src/host/external_emulators.h
// Xbox and Xbox 360 games play in separate emulator apps installed on the
// console (the same split Game Vault uses): the library hands the game over
// with the app's launch link and the emulator takes the screen.
//   original Xbox: xemu (Xbox port)        xemu:?disc=<disc image>
//   Xbox 360:      Xenia (UWP Canary port) gamevault-xenia:?cmd="<game file>"
// Pure string building, gated by tests/test_external_emulators.cpp.
#ifndef TIRAMISU_EXTERNAL_EMULATORS_H
#define TIRAMISU_EXTERNAL_EMULATORS_H

#include "platforms.h"

#include <cstdio>
#include <string>

namespace longan {

struct external_emulator {
  const char* app_name = "";  // shown when the app is missing
  std::string uri;            // empty: this game can't be handed over
  std::string why_not;        // reason when uri is empty
};

// RFC 3986 percent-encoding of a query value (UTF-8 in, ASCII out).
inline std::string uri_encode(const std::string& s) {
  static const char* hex = "0123456789ABCDEF";
  std::string o;
  for (unsigned char c : s) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
        c == '-' || c == '_' || c == '.' || c == '~') {
      o += (char)c;
    } else {
      o += '%';
      o += hex[c >> 4];
      o += hex[c & 15];
    }
  }
  return o;
}

inline bool ends_with_ci(const std::string& s, const char* suf) {
  const size_t n = std::char_traits<char>::length(suf);
  if (s.size() < n) return false;
  for (size_t i = 0; i < n; ++i) {
    char a = s[s.size() - n + i], b = suf[i];
    if (a >= 'A' && a <= 'Z') a = (char)(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = (char)(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

// platform: platforms.h id. image: the disc image (may be empty); dir + exe:
// an extracted game folder and its default.xbe / default.xex.
inline external_emulator external_emulator_for(const std::string& platform,
                                               const std::string& image,
                                               const std::string& dir,
                                               const std::string& exe) {
  external_emulator e;
  if (platform == kPlatformXbox) {
    e.app_name = "xemu (Xbox port)";
    if (image.empty()) {
      e.why_not = "xemu plays original Xbox disc images (.iso / .xiso); this game is a folder";
      return e;
    }
    e.uri = "xemu:?disc=" + uri_encode(image);
    return e;
  }
  if (platform == kPlatformXbox360) {
    e.app_name = "Xenia (Xbox 360)";
    std::string path = image;
    if (path.empty() && !dir.empty())
      path = dir + "\\" + (exe.empty() ? std::string("default.xex") : exe);
    if (path.empty()) {
      e.why_not = "no game file found";
      return e;
    }
    e.uri = "gamevault-xenia:?cmd=" + uri_encode("\"" + path + "\"");
    return e;
  }
  e.why_not = "no emulator app for this platform";
  return e;
}

}  // namespace longan

#endif
