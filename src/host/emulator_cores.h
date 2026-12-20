// tiramisu/src/host/emulator_cores.h
// Emulator cores for the all-in-one shelf. A game whose platform is not "pc"
// launches through the core registered for its platform instead of the trt
// PE loader. Cores are compiled into the host; a platform whose core is not
// built in yet still shows on the shelf (with art) and says so on Play.
#ifndef TIRAMISU_EMULATOR_CORES_H
#define TIRAMISU_EMULATOR_CORES_H

#include "platforms.h"

#include <string>

namespace longan {

struct emulator_core_info {
  std::string platform;   // platforms.h id
  std::string core_name;  // e.g. "RPCS3"
  bool built_in = false;  // compiled into this build
  std::string status;     // one line for the toast / log / dashboard
};

inline emulator_core_info emulator_core_for(const std::string& platform) {
  if (platform == kPlatformDOS) {
    // DOSBox Pure (GPL-2.0+), linked in as a libretro core (retro_core.h).
    return {kPlatformDOS, "DOSBox Pure", true, "DOS games run on DOSBox Pure"};
  }
  if (platform == kPlatformWin16) {
    // Windows 3.x programs run inside the user's own Windows 3.1, in DOSBox Pure.
    return {kPlatformWin16, "DOSBox Pure", true, "Windows 3.x games run in Windows 3.1 on DOSBox Pure"};
  }
  if (platform == kPlatformPS3) {
    // Port in progress: docs/rpcs3-port.md.
    return {kPlatformPS3, "RPCS3", false,
            "PS3 core (RPCS3) is not built into this version of Tiramisu yet"};
  }
  if (platform == kPlatformXbox360) {
    // Xenia (BSD-3): native D3D12 backend; port notes in docs/xbox-cores.md.
    return {kPlatformXbox360, "Xenia", false,
            "Xbox 360 games start in the Xenia app (external_emulators.h)"};
  }
  if (platform == kPlatformXbox) {
    // xemu (GPL-2.0): needs the user's own MCPX boot ROM, BIOS and HDD image.
    return {kPlatformXbox, "xemu", false,
            "Original Xbox games start in the xemu app (external_emulators.h)"};
  }
  return {platform, "", false, "No emulator core for platform '" + platform + "'"};
}

}  // namespace longan

#endif
