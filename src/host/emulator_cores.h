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
  if (platform == kPlatformPS3) {
    // Port in progress: docs/rpcs3-port.md.
    return {kPlatformPS3, "RPCS3", false,
            "PS3 core (RPCS3) is not built into this version of Tiramisu yet"};
  }
  return {platform, "", false, "No emulator core for platform '" + platform + "'"};
}

}  // namespace longan

#endif
