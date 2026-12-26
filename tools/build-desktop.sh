#!/usr/bin/env bash
# tiramisu/tools/build-desktop.sh — Chris Game Library for Windows 11
# (ROG Xbox Ally and other PCs): a normal desktop exe, not the Xbox app.
#   out/desktop/ChrisGameLibrary.exe
set -euo pipefail
export PATH="$HOME/.local/bin:$PATH"
here="$(cd "$(dirname "$0")/.." && pwd)"; cd "$here"
out="${1:-out}/desktop"; mkdir -p "$out/obj"
CB="${UWP_CROSSBUILD:-$here/../gow-uwp/ref/uwp-crossbuild}"
[[ -x "$CB/scripts/build.sh" ]] || { echo "ERROR: uwp-crossbuild wrapper not found (set UWP_CROSSBUILD)" >&2; exit 2; }
UWP_OBJ_DIR="$out/obj" "$CB/scripts/build.sh" \
  --out "$out/ChrisGameLibrary.exe" --jobs "${TRT_JOBS:-4}" \
  src/desktop/main_win32.cpp src/desktop/desktop_stubs.cpp \
  src/host/ui.cpp src/host/cover_art.cpp src/host/exe_icon.cpp src/host/settings.cpp \
  src/host/host_log.cpp src/host/audio.cpp src/host/boot_anim.cpp src/host/vendor/qrcodegen.c \
  src/host/steam_client.cpp src/host/steam_install.cpp src/trt/steam_auth.cpp src/trt/steam_library.cpp \
  src/host/vendor/miniz.c src/host/vendor/miniz_tdef.c src/host/vendor/miniz_tinfl.c src/host/vendor/miniz_zip.c third_party/zstddeclib.c \
  --link-arg /subsystem:windows \
  --link-arg d3d11.lib --link-arg dxgi.lib --link-arg d2d1.lib --link-arg dwrite.lib \
  --link-arg shell32.lib --link-arg ole32.lib --link-arg advapi32.lib \
  --link-arg user32.lib --link-arg windowsapp.lib --link-arg xaudio2.lib --link-arg shcore.lib --link-arg bcrypt.lib --link-arg ws2_32.lib --link-arg gdi32.lib \
  -- -DTIRAMISU_DESKTOP=1
echo "built $out/ChrisGameLibrary.exe"
