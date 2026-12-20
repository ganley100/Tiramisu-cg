// tiramisu/src/host/retro_core.h - a small libretro frontend: the emulator
// cores linked into the app (DOSBox Pure for DOS, more later) run on their
// own thread; the launcher's loop shows their newest frame like the PS3 core.
// Video is converted to BGRA, audio goes to the XAudio2 mixer, the Xbox pad
// is RetroPad port 0 and a USB keyboard is the libretro keyboard.
#ifndef TIRAMISU_RETRO_CORE_H
#define TIRAMISU_RETRO_CORE_H

#include <cstdint>
#include <string>
#include <vector>

namespace longan {
namespace retro_core {

enum class state { idle = 0, starting = 1, running = 2, failed = 3 };

// Name of the core built in for a platform ("DOSBox Pure"), or "" when none.
const char* core_name_for(const std::string& platform);

// Starts `content` (a game file: .exe/.com/.bat/.zip/.iso...) on the
// platform's core. system_dir holds BIOS-type files, save_dir saves.
bool start(const std::string& platform, const std::string& content,
           const std::string& system_dir, const std::string& save_dir);
state current_state();
// Copies the newest frame into `bgra` when it is newer than `serial`.
bool frame(std::vector<uint8_t>* bgra, uint32_t* w, uint32_t* h, uint64_t* serial);
// Last message the core asked to show ("" when none new).
bool take_message(std::string* msg);
void stop();

}  // namespace retro_core
}  // namespace longan

#endif
