#!/usr/bin/env bash
# third_party/dosbox-pure-uwp/build.sh - DOSBox Pure (GPL-2.0+, libretro core)
# as a static library for the UWP host: the DOS games core. Entry points are
# renamed retro_* -> dbp_retro_* (retro_prefix.h) so other cores can sit
# beside it. The interpreter CPU core only for now (DISABLE_DYNAREC).
#
# The only stdout line is the library path:
#   DOSBOX_PURE_LIB="$(third_party/dosbox-pure-uwp/build.sh)"
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
cache="${DOSBOX_PURE_UWP_CACHE:-$HOME/.cache/tiramisu/dosbox-pure-uwp}"
out="$cache/out"
lib="$out/dosbox-pure-uwp.lib"
mkdir -p "$cache" "$out"
log() { echo "dosbox-pure-uwp: $*" >&2; }

DBP_COMMIT=e39497e7c2a32c67c26e6598dd14f6d58c384bfd  # 1.0-preview8 (libretro mirror)
stamp_src="$( (cat "$0" "$here"/*.h; echo "$DBP_COMMIT") | sha256sum | cut -c1-16)"
if [[ -f "$lib" && "$(cat "$out/stamp" 2>/dev/null)" == "$stamp_src" && -z "${DOSBOX_PURE_UWP_REBUILD:-}" ]]; then
  echo "$lib"; exit 0
fi
src="$cache/dosbox-pure"
if [[ ! -d "$src/.git" ]]; then
  log "cloning dosbox-pure"
  git clone -q https://github.com/libretro/dosbox-pure.git "$src"
fi
git -C "$src" fetch -q origin "$DBP_COMMIT" 2>/dev/null || true
git -C "$src" checkout -q "$DBP_COMMIT"

mapfile -t srcs < <(cd "$src" && ls *.cpp src/*.cpp src/*/*.cpp src/*/*/*.cpp 2>/dev/null | sed "s#^#$src/#")
CB="${UWP_CROSSBUILD:-$root/../gow-uwp/ref/uwp-crossbuild}"
[[ -x "$CB/scripts/build.sh" ]] || CB="$HOME/gow-uwp/ref/uwp-crossbuild"
log "compiling ${#srcs[@]} sources"
rm -f "$lib"
UWP_OBJ_DIR="$out/obj" "$CB/scripts/build.sh" --uwp --static-lib --out "$lib" --jobs "${TRT_JOBS:-4}" \
  -I "$src/include" -I "$src/libretro-common/include" \
  "${srcs[@]}" \
  -- /MT /O2 /EHsc /DNDEBUG /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS \
     /DDISABLE_DYNAREC=1 /DNOMINMAX -FI"$here/retro_prefix.h" -march=btver2 \
     -Wno-unused-parameter -w >&2
[[ -f "$lib" ]] || { log "no library produced"; exit 1; }
echo "$stamp_src" > "$out/stamp"
echo "$lib"
