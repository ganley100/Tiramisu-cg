// Extract a Windows executable's own icon (its first RT_GROUP_ICON, largest
// image) as premultiplied BGRA. Reads only the PE headers and the resource
// section with seeks, so a 100 MB game exe costs a few KB of I/O.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace longan {
bool exe_icon_bgra(const std::string& exe_path, std::vector<uint8_t>* bgra, unsigned* w,
                   unsigned* h);
// The DIB / PNG bytes of one RT_ICON image -> premultiplied BGRA (exposed for tests).
bool icon_image_to_bgra(const uint8_t* d, size_t n, std::vector<uint8_t>* bgra, unsigned* w,
                        unsigned* h);
}  // namespace longan
