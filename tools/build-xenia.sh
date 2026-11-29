#!/usr/bin/env bash
# tiramisu/tools/build-xenia.sh — build the Xenia (Xbox 360) core libraries
# for the Tiramisu UWP host, with the same clang-cl / xwin toolchain as
# tools/build-host.sh.
#
# Source: the Xbox Dev Mode (UWP) port of Xenia Canary used by Game Vault,
# pinned below. Xenia is BSD-3-Clause; see docs/xbox-cores.md. Tiramisu's own
# changes live in third_party/xenia-uwp/:
#   shim/xe_uwp_compat.h   force-included: desktop-partition APIs Xenia needs,
#                          resolved at runtime or mapped to app-partition ones
#   shim/build/version.h   the header xenia-build.py would generate
#   patches/*.patch        source edits (clang vs MSVC differences)
#
#   tools/build-xenia.sh [module ...]     (default: every module that builds)
#
# Output: ~/.cache/tiramisu/xenia/out/xenia-<module>.lib
set -euo pipefail
export PATH="$HOME/.local/bin:$PATH"
here="$(cd "$(dirname "$0")/.." && pwd)"

XENIA_REPO="${XENIA_REPO:-https://github.com/skitzellez/Xenia-GameVault}"
XENIA_COMMIT="${XENIA_COMMIT:-2c209867362f09a952d18af583241a967d1c0cf6}"
CACHE="${XENIA_CACHE:-$HOME/.cache/tiramisu/xenia}"
SRC="$CACHE/src"
OUT="$CACHE/out"
SHIM="$CACHE/shim"

CB="${UWP_CROSSBUILD:-$here/../gow-uwp/ref/uwp-crossbuild}"
[[ -x "$CB/scripts/build.sh" ]] || CB="$HOME/gow-uwp/ref/uwp-crossbuild"
[[ -x "$CB/scripts/build.sh" ]] || { echo "ERROR: uwp-crossbuild wrapper not found (set UWP_CROSSBUILD)" >&2; exit 2; }
XWIN="$HOME/.cache/uwp-crossbuild/xwin"
[[ -d "$XWIN/sdk/include/um" ]] || { echo "ERROR: no xwin SDK at $XWIN" >&2; exit 2; }

# Only the third-party code the emulator core needs (no SDL, Discord, Vulkan
# tooling, libusb, test frameworks).
SUBMODULES=(xbyak capstone fmt imgui rapidjson tomlplusplus cxxopts utfcpp xxhash
            zstd zarchive zlib-ng pugixml DirectX-Headers aes_128 snappy date
            disruptorplus FFmpeg FidelityFX-CAS FidelityFX-FSR tabulate rapidcsv)

# ---- 1. pinned source ----------------------------------------------------------
if [[ ! -d "$SRC/.git" ]]; then
  mkdir -p "$SRC"
  git -C "$SRC" init -q
  git -C "$SRC" remote add origin "$XENIA_REPO"
fi
if [[ "$(git -C "$SRC" rev-parse HEAD 2>/dev/null)" != "$XENIA_COMMIT" ]]; then
  echo "xenia: fetching $XENIA_COMMIT"
  git -C "$SRC" fetch -q --depth 1 origin "$XENIA_COMMIT"
  git -C "$SRC" checkout -q --force FETCH_HEAD
fi
for m in "${SUBMODULES[@]}"; do
  [[ -e "$SRC/third_party/$m/.git" ]] ||
    git -C "$SRC" submodule update -q --init --depth 1 "third_party/$m"
done

# ---- 2. Tiramisu patches (idempotent) -------------------------------------------
for p in "$here"/third_party/xenia-uwp/patches/*.patch; do
  if git -C "$SRC" apply --check "$p" 2>/dev/null; then
    git -C "$SRC" apply "$p"
    echo "xenia: applied $(basename "$p")"
  elif ! git -C "$SRC" apply --reverse --check "$p" 2>/dev/null; then
    echo "ERROR: $(basename "$p") neither applies nor is already applied" >&2
    exit 3
  fi
done

# ---- 3. shim include dir: our headers + case aliases for SDK headers ----------
# Xenia includes <ObjBase.h>, <SDKDDKVer.h>, ...; the xwin splat is lower case
# and Linux file names are case-sensitive.
rm -rf "$SHIM"
mkdir -p "$SHIM"
cp -r "$here"/third_party/xenia-uwp/shim/. "$SHIM/"
python3 - "$SRC" "$SHIM" "$XWIN" <<'PY'
import os, re, sys
src, shim, xwin = sys.argv[1:4]
idx = {}
for d in ("sdk/include/um", "sdk/include/shared", "sdk/include/winrt",
          "sdk/include/ucrt", "crt/include"):
    p = os.path.join(xwin, d)
    if os.path.isdir(p):
        for f in os.listdir(p):
            idx.setdefault(f.lower(), os.path.join(p, f))
inc = set()
for root, _, files in os.walk(os.path.join(src, "src")):
    for f in files:
        if f.endswith((".cc", ".h", ".cpp", ".inl")):
            text = open(os.path.join(root, f), errors="ignore").read()
            inc.update(re.findall(r'#\s*include\s*<([A-Za-z0-9_.]+\.h)>', text))
for h in sorted(inc):
    t = idx.get(h.lower())
    if t and os.path.basename(t) != h and not os.path.exists(os.path.join(shim, h)):
        os.symlink(t, os.path.join(shim, h))
PY

# ---- 4. modules -------------------------------------------------------------------
INCLUDES=(-I "$SHIM" -I src -I . -I third_party -I third_party/fmt/include
          -I third_party/utfcpp/source -I third_party/xbyak
          -I third_party/disruptorplus/include -I third_party/llvm/include
          -I third_party/capstone/include -I third_party/zstd/lib
          -I third_party/zarchive/include -I third_party/zlib-ng
          -I third_party/pugixml/src -I third_party/rapidjson/include
          -I third_party/imgui -I third_party/tomlplusplus/include)
DEFINES=(_UNICODE UNICODE WIN32 _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_DEPRECATE
         NDEBUG USE_CPP17 FMT_HEADER_ONLY)
EXCLUDE='_test|_posix|_linux|_android|_mac|_gnulinux|console_app_main_|main_init_|_x11|_gtk'

module_sources() {  # module_sources <dir relative to src/xenia>
  ls "src/xenia/$1"/*.cc 2>/dev/null | grep -vE "$EXCLUDE" || true
}

build_module() {  # build_module <name> <source dir> ...
  local name="$1"; shift
  local srcs=()
  for d in "$@"; do mapfile -t -O "${#srcs[@]}" srcs < <(module_sources "$d"); done
  # per-module swaps: drop upstream files, add Tiramisu's UWP replacements
  local drop="${MODULE_DROP[$name]:-}"
  if [[ -n "$drop" ]]; then
    local kept=()
    for f in "${srcs[@]}"; do [[ " $drop " == *" $f "* ]] || kept+=("$f"); done
    srcs=("${kept[@]}")
  fi
  for f in ${MODULE_ADD[$name]:-}; do srcs+=("$here/third_party/xenia-uwp/src/$f"); done
  [[ ${#srcs[@]} -gt 0 ]] || { echo "ERROR: no sources for $name" >&2; return 1; }
  local defs=()
  for d in "${DEFINES[@]}" ${MODULE_DEFINES[$name]:-}; do defs+=(--project-define "$d"); done
  mkdir -p "$OUT"
  echo "xenia: building $name (${#srcs[@]} sources)"
  UWP_OBJ_DIR="$OUT/obj-$name" "$CB/scripts/build.sh" --uwp --static-lib \
    --out "$OUT/xenia-$name.lib" --jobs "${TRT_JOBS:-4}" \
    "${INCLUDES[@]}" "${defs[@]}" "${srcs[@]}" \
    -- /FIxe_uwp_compat.h /arch:AVX > "$OUT/$name.log" 2>&1 ||
    { echo "ERROR: xenia-$name failed: $(grep -c 'error:' "$OUT/$name.log") errors, see $OUT/$name.log" >&2
      grep -m5 'error:' "$OUT/$name.log" >&2; return 1; }
  echo "xenia: built $OUT/xenia-$name.lib"
}

# name -> source dirs (relative to src/xenia). Modules are added here as they
# build cleanly for UWP; see docs/xbox-cores.md for the port status.
declare -A MODULES=(
  [base]="base"
  [cpu]="cpu cpu/backend cpu/compiler cpu/compiler/passes cpu/hir cpu/ppc"
  [cpu-backend-x64]="cpu/backend/x64"
  [vfs]="vfs vfs/devices vfs/devices/xcontent_devices"
  [kernel]="kernel kernel/util kernel/xbdm kernel/xboxkrnl kernel/xam kernel/xam/achievement_backends kernel/xam/ui kernel/xam/xdbf kernel/xam/apps kernel/info"
)
# Upstream sources replaced for UWP (dropped) and their replacements in
# third_party/xenia-uwp/src (added).
declare -A MODULE_DROP=(
  [cpu]="src/xenia/cpu/stack_walker_win.cc"
  [vfs]="src/xenia/vfs/vfs_dump.cc"
)
declare -A MODULE_ADD=(
  [cpu]="stack_walker_uwp.cc"
)
# Extra defines per module (Xenia's premake settings).
declare -A MODULE_DEFINES=(
  [cpu-backend-x64]="CAPSTONE_X86_ATT_DISABLE CAPSTONE_HAS_X86 CAPSTONE_USE_SYS_DYN_MEM XBYAK_NO_OP_NAMES XBYAK_ENABLE_OMITTED_OPERAND"
  [kernel]="X86_FEATURES X86_HAVE_XSAVE_INTRIN X86_SSSE3 X86_SSE42 WITH_GZFILEOP X86_SSE2"
)

cd "$SRC"
targets=("$@")
[[ ${#targets[@]} -gt 0 ]] || targets=("${!MODULES[@]}")
for t in "${targets[@]}"; do
  [[ -n "${MODULES[$t]:-}" ]] || { echo "ERROR: unknown module $t" >&2; exit 4; }
  # shellcheck disable=SC2086
  build_module "$t" ${MODULES[$t]}
done
