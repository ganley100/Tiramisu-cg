#!/usr/bin/env bash
# tiramisu/tools/build-rpcs3.sh - build the RPCS3 (PlayStation 3) core for
# Chris Game Library: librpcs3core.dll plus Mesa Dozen (vulkan_dzn.dll).
#
# Source: rpcs3-xbox (GPL-2.0, github.com/emelin2004/rpcs3-xbox), the Xbox
# Dev Mode port of RPCS3, pinned below. Its own toolchain is used unchanged
# (Zig's clang + mingw-w64 UCRT + libc++, see uwp/toolchain). Chris Game
# Library's changes live in third_party/rpcs3-uwp/:
#   patches/0001-embed-core-api.patch  uwp_main.cpp built as a DLL core
#                                      (RPCS3CORE_EMBED) with a C API, and
#                                      the rpcs3core CMake target
#   src/uwp_telemetry_off.cpp          telemetry removed (as its author asks)
#   src/uwp_update_off.cpp             no update check
# See docs/rpcs3-port.md.
#
#   tools/build-rpcs3.sh [step ...]   steps: source llvm ffmpeg core dozen dxc
#                                     (default: all, skipping finished ones)
#
# Needs: pip install ziglang ninja meson; nasm; llvm-dlltool / llvm-windres /
# llvm-nm (LLVM 19); git. Output: ~/.cache/tiramisu/rpcs3/out/
set -euo pipefail
export PATH="$HOME/.local/bin:$PATH"
here="$(cd "$(dirname "$0")/.." && pwd)"

RPCS3_REPO="${RPCS3_REPO:-https://github.com/emelin2004/rpcs3-xbox}"
RPCS3_COMMIT="${RPCS3_COMMIT:-b151468b435f3d06b475fe9c4264904dd0670868}"
FFMPEG_TAG="n8.1"
MESA_TAG="${MESA_TAG:-mesa-26.2.5}"
W="${RPCS3_WORK:-$HOME/.cache/tiramisu/rpcs3}"
SRC="${RPCS3_SRC:-$W/src}"
OUT="$W/out"
mkdir -p "$W" "$OUT"

steps=("$@")
[[ ${#steps[@]} -gt 0 ]] || steps=(source llvm ffmpeg core dozen dxc)

step_source() {
  if [[ ! -d "$SRC/.git" ]]; then
    git init -q "$SRC"
    git -C "$SRC" remote add origin "$RPCS3_REPO"
  fi
  if [[ "$(git -C "$SRC" rev-parse HEAD 2>/dev/null)" != "$RPCS3_COMMIT" ]]; then
    echo "rpcs3: fetching $RPCS3_COMMIT"
    git -C "$SRC" fetch -q --depth 1 origin "$RPCS3_COMMIT"
    git -C "$SRC" checkout -q --force FETCH_HEAD
  fi
  git -C "$SRC" submodule update -q --init --depth 1 --jobs 6
  local p="$here/third_party/rpcs3-uwp/patches/0001-embed-core-api.patch"
  if git -C "$SRC" apply --check "$p" 2>/dev/null; then
    git -C "$SRC" apply "$p"
    echo "rpcs3: applied $(basename "$p")"
  elif ! git -C "$SRC" apply --reverse --check "$p" 2>/dev/null; then
    echo "ERROR: $(basename "$p") neither applies nor is already applied" >&2
    exit 3
  fi
  [[ -d "$W/Vulkan-Headers" ]] ||
    git clone -q --depth 1 https://github.com/KhronosGroup/Vulkan-Headers.git "$W/Vulkan-Headers"
}

step_llvm() {
  [[ -f "$W/llvm-install/lib/cmake/llvm/LLVMConfig.cmake" ]] && { echo "rpcs3: LLVM already built"; return; }
  sh "$SRC/uwp/toolchain/build-llvm.sh" "$W/llvm-build" "$W/llvm-install"
}

step_ffmpeg() {
  [[ -f "$W/ffmpeg-install/lib/libavcodec.a" ]] && { echo "rpcs3: FFmpeg already built"; return; }
  [[ -d "$W/ffmpeg-src" ]] ||
    git clone -q --depth 1 --branch "$FFMPEG_TAG" https://github.com/FFmpeg/FFmpeg.git "$W/ffmpeg-src"
  sh "$SRC/uwp/toolchain/build-ffmpeg.sh" "$W/ffmpeg-src" "$W/ffmpeg-build" "$W/ffmpeg-install"
}

step_core() {
  # The toolchain gives only .exe links its import libraries (uwp-implibs);
  # librpcs3core.dll needs them too.
  # LTO targets (rpcs3_emu) archive with CMAKE_<LANG>_COMPILER_AR, which the
  # toolchain file leaves unset
  local tc="$SRC/uwp/toolchain"
  local stubs="$here/third_party/rpcs3-uwp/src/uwp_telemetry_off.cpp;$here/third_party/rpcs3-uwp/src/uwp_update_off.cpp"
  cmake -S "$SRC" -B "$W/build-uwp" -G Ninja \
    -DCMAKE_TOOLCHAIN_FILE="$SRC/uwp/toolchain/toolchain-uwp.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DRPCS3_UWP=ON -DRPCS3_UWP_CORE_DLL=ON -DRPCS3CORE_EXTRA_SOURCES="$stubs" \
    -DRPCS3_UWP_FFMPEG_LIB_DIR="$W/ffmpeg-install/lib" \
    -DUSE_VULKAN=ON -DRPCS3_UWP_VULKAN_INCLUDE_DIR="$W/Vulkan-Headers/include" \
    -DWITH_LLVM=ON -DBUILD_LLVM=OFF -DSTATIC_LINK_LLVM=ON -DLLVM_DIR="$W/llvm-install/lib/cmake/llvm" \
    -DUSE_NATIVE_INSTRUCTIONS=OFF -DUSE_PRECOMPILED_HEADERS=OFF \
    -DUSE_SDL=OFF -DUSE_FAUDIO=OFF -DUSE_SYSTEM_ZLIB=OFF -DUSE_SYSTEM_CURL=OFF -DUSE_SYSTEM_SDL=OFF \
    -DUSE_DISCORD_RPC=OFF -DUSE_GAMEMODE=OFF -DUSE_LIBEVDEV=OFF \
    -DCMAKE_C_COMPILER_AR="$tc/zig-ar" -DCMAKE_CXX_COMPILER_AR="$tc/zig-ar" \
    -DCMAKE_C_COMPILER_RANLIB="$tc/zig-ranlib" -DCMAKE_CXX_COMPILER_RANLIB="$tc/zig-ranlib" \
    -DCMAKE_SHARED_LINKER_FLAGS="-L$W/build-uwp/uwp-implibs"
  # a build folder configured before the archiver settings above keeps
  # "-NOTFOUND" in its saved compiler detection, which wins over -D
  local f
  for f in "$W"/build-uwp/CMakeFiles/*/CMake{C,CXX}Compiler.cmake; do
    [[ -f "$f" ]] || continue
    sed -i -E -e "s#\"CMAKE_(C|CXX)_COMPILER_AR-NOTFOUND\"#\"$tc/zig-ar\"#" \
              -e "s#\"CMAKE_(C|CXX)_COMPILER_RANLIB-NOTFOUND\"#\"$tc/zig-ranlib\"#" "$f"
  done
  cmake "$W/build-uwp" > /dev/null
  ninja -C "$W/build-uwp" rpcs3core
  cp "$W/build-uwp/bin/librpcs3core.dll" "$OUT/"
  # runtime files the core reads from the package: overlay icons and fonts
  rm -rf "$OUT/Icons" "$OUT/fonts"
  cp -r "$SRC/bin/Icons" "$OUT/Icons"
  mkdir -p "$OUT/fonts" && cp "$SRC"/uwp/package/fonts/* "$OUT/fonts/"
  echo "rpcs3: built $OUT/librpcs3core.dll"
}

step_dozen() {
  [[ -d "$W/mesa-src" ]] ||
    git clone -q --depth 1 --branch "$MESA_TAG" https://gitlab.freedesktop.org/mesa/mesa.git "$W/mesa-src"
  sh "$SRC/uwp/toolchain/build-mesa-dzn.sh" "$W/mesa-src" "$W/build-dzn"
  cp "$W/build-dzn/src/microsoft/vulkan/vulkan_dzn.dll" "$OUT/"
  echo "rpcs3: built $OUT/vulkan_dzn.dll"
}

# Microsoft's DXIL signer/compiler that Dozen loads (redistributable; licence
# shipped as DXIL-LICENSE.txt), from the Microsoft.Direct3D.DXC NuGet package.
step_dxc() {
  local ver="${DXC_VERSION:-1.9.2609.5}" d="$W/dxc"
  mkdir -p "$d"
  [[ -f "$d/dxc.nupkg" ]] ||
    curl -sSfL -o "$d/dxc.nupkg" \
      "https://api.nuget.org/v3-flatcontainer/microsoft.direct3d.dxc/$ver/microsoft.direct3d.dxc.$ver.nupkg"
  rm -rf "$d/x" && 7z x -y -o"$d/x" "$d/dxc.nupkg" > /dev/null
  cp "$d/x/build/native/bin/x64/dxil.dll" "$d/x/build/native/bin/x64/dxcompiler.dll" "$OUT/"
  cp "$d/x/LICENSE-MS.txt" "$OUT/DXIL-LICENSE.txt"
  echo "rpcs3: dxil.dll + dxcompiler.dll $ver"
}

for s in "${steps[@]}"; do
  echo "== rpcs3: $s"
  "step_$s"
done
