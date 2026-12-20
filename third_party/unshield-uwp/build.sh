#!/usr/bin/env bash
# third_party/unshield-uwp/build.sh - unshield (MIT, InstallShield 5+ cabinet
# extractor) as a static library for the UWP host, used by "Install from
# disc" for CD games whose setup.exe unpacks data1.cab. zlib comes from the
# innoextract-uwp build (same Z_PREFIX names), so link that library too.
#
# The only stdout line is the library path:
#   UNSHIELD_LIB="$(third_party/unshield-uwp/build.sh)"
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
cache="${UNSHIELD_UWP_CACHE:-$HOME/.cache/tiramisu/unshield-uwp}"
zlib="${INNO_UWP_CACHE:-$HOME/.cache/tiramisu/innoextract-uwp}/zlib-1.3.1"
out="$cache/out"
lib="$out/unshield-uwp.lib"
mkdir -p "$cache" "$out"
log() { echo "unshield-uwp: $*" >&2; }

UNSHIELD_COMMIT=6f14d7a7a8273ba0fffb21bfd4d0c3736c4eb9ce
stamp_src="$( (cat "$0" "$here/unshield_config.h" "$here"/shim/*.h; echo "$UNSHIELD_COMMIT") | sha256sum | cut -c1-16)"
if [[ -f "$lib" && "$(cat "$out/stamp" 2>/dev/null)" == "$stamp_src" && -z "${UNSHIELD_UWP_REBUILD:-}" ]]; then
  echo "$lib"; exit 0
fi
[[ -f "$zlib/zlib.h" ]] || { log "zlib not found at $zlib (build innoextract-uwp first)"; exit 1; }

if [[ ! -d "$cache/unshield" ]]; then
  log "cloning unshield"
  git clone -q https://github.com/twogood/unshield.git "$cache/unshield"
fi
git -C "$cache/unshield" fetch -q origin "$UNSHIELD_COMMIT" 2>/dev/null || true
git -C "$cache/unshield" checkout -q "$UNSHIELD_COMMIT"

src="$cache/src"
rm -rf "$src"; mkdir -p "$src"
cp -r "$cache/unshield/lib" "$src/lib"
cp "$here/unshield_config.h" "$src/lib/unshield_config.h"
printf '#define UNSHIELD_API\n#define LIBUNSHIELD_STATIC_DEFINE 1\n' > "$src/lib/libunshield_export.h"

srcs=()
for f in component converter directory file file_group helper libunshield log; do srcs+=("$src/lib/$f.c"); done
srcs+=("$src/lib/md5/md5c.c")

CB="${UWP_CROSSBUILD:-$root/../gow-uwp/ref/uwp-crossbuild}"
[[ -x "$CB/scripts/build.sh" ]] || CB="$HOME/gow-uwp/ref/uwp-crossbuild"
log "compiling ${#srcs[@]} sources"
rm -f "$lib"
UWP_OBJ_DIR="$out/obj" "$CB/scripts/build.sh" --uwp --static-lib --out "$lib" --jobs "${TRT_JOBS:-4}" \
  -I "$here/shim" -I "$src" -I "$src/lib" -I "$zlib" \
  "${srcs[@]}" \
  -- /MT /O2 /DNDEBUG /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS /D_CRT_NONSTDC_NO_WARNINGS /DZ_PREFIX \
     -Wno-unused-parameter -w >&2
[[ -f "$lib" ]] || { log "no library produced"; exit 1; }
echo "$stamp_src" > "$out/stamp"
echo "$lib"
