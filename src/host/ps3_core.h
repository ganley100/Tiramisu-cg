// tiramisu/src/host/ps3_core.h
// The PlayStation 3 core: RPCS3 (rpcs3-xbox, GPL-2.0) built as
// librpcs3core.dll inside the package (tools/build-rpcs3.sh). It is a
// GNU-ABI build, so the host talks to it only through its plain C API
// (third_party/rpcs3-uwp/patches/0001-embed-core-api.patch). See
// docs/rpcs3-port.md.
#ifndef TIRAMISU_PS3_CORE_H
#define TIRAMISU_PS3_CORE_H

#include <cstdint>
#include <string>
#include <vector>

namespace longan {
namespace ps3_core {

enum class state { idle = 0, booting = 1, running = 2, failed = 3 };

// Loads librpcs3core.dll from the package once. False when it is not in this
// build (the PS3 slot then says the core is missing).
bool available();

// Boots a PS3 game: its EBOOT.BIN, game folder or disc image.
bool boot(const std::wstring& path);
state current_state();
// Copies the newest frame into `bgra` when it is newer than `serial`.
bool frame(std::vector<uint8_t>* bgra, uint32_t* w, uint32_t* h, uint64_t* serial);
void stop();

// PS3 firmware (the user's own PS3UPDAT.PUP).
bool install_firmware(const std::wstring& pup_path);
// -1 running, 0 done, 1 failed, -2 nothing started; done/total for progress.
int firmware_status(uint32_t* done, uint32_t* total);

}  // namespace ps3_core
}  // namespace longan

#endif
