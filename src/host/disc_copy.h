// tiramisu/src/host/disc_copy.h
// Copy the disc in the console's drive to an .iso in the games folder.
// Dev Mode refuses every file and volume route to the drive (\\.\O: is
// "access denied"); the drive's CD-ROM device interface opened through
// Windows.Devices.Custom (the package declares the CD-ROM interface class as
// a DeviceCapability) still answers SCSI commands, so the copy reads
// 2048-byte sectors with READ(10) through IOCTL_SCSI_PASS_THROUGH.
// Works for DVD-based discs (PlayStation 2 DVDs, PC DVDs); PlayStation 1
// discs need raw 2352-byte sectors and are not copied.
#ifndef TIRAMISU_HOST_DISC_COPY_H
#define TIRAMISU_HOST_DISC_COPY_H

#include <string>

namespace longan {

struct disc_copy_state {
  bool busy = false;
  float pct = 0.0f;
  std::string label;   // disc volume name
  std::string result;  // last finished copy: message for the TV
};

// Starts copying in the background into games_dir\<volume name>.iso.
// False when a copy is already running.
bool disc_copy_start(const std::string& games_dir);
void disc_copy_cancel();
disc_copy_state disc_copy_status();
// The finished-copy message once (for a toast), then empty.
bool disc_copy_take_result(std::string* out);

}  // namespace longan

#endif
