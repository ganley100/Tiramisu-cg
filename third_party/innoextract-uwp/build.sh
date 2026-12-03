#!/usr/bin/env bash
# third_party/innoextract-uwp/build.sh - innoextract (git 6e9e34e, Inno Setup
# up to 6.4, GOG offline installers) as a static library for the UWP host,
# with its dependencies: liblzma (xz 5.4.6), bzip2 1.0.8, zlib 1.3.1 and the
# Boost 1.84 headers (+ Boost.Iostreams' zlib/bzip2 filters). Boost.Filesystem
# is replaced by shim/ (std::filesystem; its own Windows code is desktop-only).
#
# Sources are fetched into $INNO_UWP_CACHE (default ~/.cache/tiramisu/
# innoextract-uwp); the only stdout line is the library path:
#   INNO_LIB="$(third_party/innoextract-uwp/build.sh)"
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
root="$(cd "$here/../.." && pwd)"
cache="${INNO_UWP_CACHE:-$HOME/.cache/tiramisu/innoextract-uwp}"
out="$cache/out"
lib="$out/innoextract-uwp.lib"
mkdir -p "$cache" "$out"
log() { echo "innoextract-uwp: $*" >&2; }

INNO_COMMIT=6e9e34ed0876014fdb46e684103ef8c3605e382e
stamp_src="$(cat "$0" "$here/configure.hpp" "$here/release.cpp" "$here/inno_api.cpp" "$here/inno_api.h" \
  "$here"/shim/boost/filesystem/*.hpp | sha256sum | cut -c1-16)"
if [[ -f "$lib" && "$(cat "$out/stamp" 2>/dev/null)" == "$stamp_src" && -z "${INNO_UWP_REBUILD:-}" ]]; then
  echo "$lib"; exit 0
fi

fetch() {  # url dir
  [[ -d "$cache/$2" ]] && return 0
  log "fetching $1"
  curl -sSfL --retry 3 -o "$cache/dl.tmp" "$1"
  case "$1" in
    *.tar.bz2) tar xjf "$cache/dl.tmp" -C "$cache" ;;
    *) tar xzf "$cache/dl.tmp" -C "$cache" ;;
  esac
  rm -f "$cache/dl.tmp"
}
if [[ ! -d "$cache/innoextract" ]]; then
  log "cloning innoextract"
  git clone -q https://github.com/dscharrer/innoextract.git "$cache/innoextract"
fi
git -C "$cache/innoextract" checkout -q "$INNO_COMMIT"
fetch https://github.com/tukaani-project/xz/releases/download/v5.4.6/xz-5.4.6.tar.gz xz-5.4.6
fetch https://sourceware.org/pub/bzip2/bzip2-1.0.8.tar.gz bzip2-1.0.8
fetch https://zlib.net/fossils/zlib-1.3.1.tar.gz zlib-1.3.1
if [[ ! -d "$cache/boost_1_84_0/boost" ]]; then
  log "fetching Boost 1.84 headers"
  curl -sSfL --retry 3 -o "$cache/boost.tar.bz2" \
    https://archives.boost.io/release/1.84.0/source/boost_1_84_0.tar.bz2
  tar xjf "$cache/boost.tar.bz2" -C "$cache" boost_1_84_0/boost boost_1_84_0/libs/iostreams/src
  rm -f "$cache/boost.tar.bz2"
fi

# innoextract working copy with the UWP changes
src="$cache/inno-src"
rm -rf "$src"; cp -r "$cache/innoextract/src" "$src"
cp "$here/configure.hpp" "$src/configure.hpp"
cp "$here/release.cpp" "$src/release.cpp"
# files go through std::fstream (the shim), not Boost.Iostreams' CreateFileW device
sed -i 's/^#if !defined(_WIN32)$/#if 1 \/\/ UWP: std::fstream via the Boost.Filesystem shim/' "$src/util/fstream.hpp"
# progress and messages reach the app (inno_api.cpp) instead of a console
python3 - "$src" <<'PY'
import sys
src = sys.argv[1]
def patch(rel, old, new):
    p = src + "/" + rel
    s = open(p).read()
    assert old in s, (rel, old)
    open(p, "w").write(s.replace(old, new, 1))
patch("util/console.cpp", "bool progress::update(boost::uint64_t delta, bool force) {\n\t\n\tif(!show_progress) {\n\t\treturn false;\n\t}\n",
      "void (*inno_progress_hook)(boost::uint64_t, boost::uint64_t) = 0;\n"
      "bool progress::update(boost::uint64_t delta, bool force) {\n\t\n\tif(!show_progress) {\n"
      "\t\tvalue += delta;\n\t\tif(inno_progress_hook) { inno_progress_hook(value, max); }\n"
      "\t\treturn false;\n\t}\n")
patch("util/log.cpp", "logger::~logger() {\n",
      "void (*inno_log_hook)(int, const std::string &) = 0;\n"
      "logger::~logger() {\n\tif(inno_log_hook) { inno_log_hook(int(level), buffer.str()); }\n")
# app partition: no _tzset / CreateFileW (time zone and file times: CreateFile2)
patch("util/time.cpp", "\tSetEnvironmentVariableA(variable, value);\n\t_tzset();\n",
      "\tSetEnvironmentVariableA(variable, value);\n")
patch("util/time.cpp", "\treturn CreateFileA(name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);\n",
      "\t(void)name; return INVALID_HANDLE_VALUE;\n")
patch("util/time.cpp", "\treturn CreateFileW(name, GENERIC_WRITE, 0, NULL, OPEN_EXISTING, 0, NULL);\n",
      "\treturn CreateFile2(name, GENERIC_WRITE, 0, OPEN_EXISTING, NULL);\n")
# no other programs on the Xbox (old GOG installers' RAR parts needed unrar)
patch("util/process.cpp", "\tbool success = (CreateProcessW(reinterpret_cast<LPCWSTR>(exe.c_str()),\n"
      "\t                               reinterpret_cast<LPWSTR>(&cmdline[0]), 0, 0, 0, 0, 0, 0, &si, &pi) != 0);\n",
      "\tbool success = false; (void)si; (void)cmdline;\n")
PY

inno=(
  cli/extract.cpp cli/gog.cpp cli/goggalaxy.cpp
  crypto/adler32.cpp crypto/arc4.cpp crypto/checksum.cpp crypto/crc32.cpp crypto/hasher.cpp
  crypto/md5.cpp crypto/pbkdf2.cpp crypto/sha1.cpp crypto/sha256.cpp crypto/xchacha20.cpp
  loader/exereader.cpp loader/offsets.cpp
  setup/component.cpp setup/data.cpp setup/delete.cpp setup/directory.cpp setup/expression.cpp
  setup/file.cpp setup/filename.cpp setup/header.cpp setup/icon.cpp setup/info.cpp setup/ini.cpp
  setup/item.cpp setup/language.cpp setup/message.cpp setup/permission.cpp setup/registry.cpp
  setup/run.cpp setup/task.cpp setup/type.cpp setup/version.cpp setup/windows.cpp
  stream/block.cpp stream/chunk.cpp stream/file.cpp stream/lzma.cpp stream/slice.cpp
  util/console.cpp util/encoding.cpp util/load.cpp util/log.cpp util/process.cpp
  util/time.cpp release.cpp
)
xz="$cache/xz-5.4.6"
lzma_srcs=$(grep -o 'ClCompile Include="[^"]*"' "$xz/windows/vs2019/liblzma.vcxproj" \
  | sed 's/.*="..\\..\\//;s/"//' | tr '\\' '/' | grep -v '_encoder\|encoder_\|_mt\.c\|outqueue\|easy_\|hardware_\|tuklib_')
srcs=()
for f in "${inno[@]}"; do srcs+=("$src/$f"); done
for f in $lzma_srcs; do srcs+=("$xz/$f"); done
for f in blocksort huffman crctable randtable compress decompress bzlib; do srcs+=("$cache/bzip2-1.0.8/$f.c"); done
for f in adler32 crc32 inffast inflate inftrees zutil deflate trees compress uncompr; do
  srcs+=("$cache/zlib-1.3.1/$f.c")
done
srcs+=("$cache/boost_1_84_0/libs/iostreams/src/zlib.cpp" "$cache/boost_1_84_0/libs/iostreams/src/bzip2.cpp")
srcs+=("$here/inno_api.cpp")

CB="${UWP_CROSSBUILD:-$root/../gow-uwp/ref/uwp-crossbuild}"
[[ -x "$CB/scripts/build.sh" ]] || CB="$HOME/gow-uwp/ref/uwp-crossbuild"
log "compiling ${#srcs[@]} sources"
rm -f "$lib"
UWP_OBJ_DIR="$out/obj" "$CB/scripts/build.sh" --uwp --static-lib --out "$lib" --jobs "${TRT_JOBS:-4}" \
  -I "$here/shim" -I "$src" -I "$cache/boost_1_84_0" \
  -I "$xz/windows/vs2019" -I "$xz/src/liblzma/api" -I "$xz/src/liblzma/common" \
  -I "$xz/src/liblzma/check" -I "$xz/src/liblzma/lz" -I "$xz/src/liblzma/rangecoder" \
  -I "$xz/src/liblzma/lzma" -I "$xz/src/liblzma/delta" -I "$xz/src/liblzma/simple" -I "$xz/src/common" \
  -I "$cache/bzip2-1.0.8" -I "$cache/zlib-1.3.1" \
  "${srcs[@]}" \
  -- /MT /O2 /EHsc /DNDEBUG /DUNICODE /D_UNICODE /DWIN32_LEAN_AND_MEAN /D_CRT_SECURE_NO_WARNINGS \
     /DHAVE_CONFIG_H /DLZMA_API_STATIC /DZ_PREFIX /Dz_errmsg=inno_z_errmsg /DBOOST_ALL_NO_LIB /DBOOST_IOSTREAMS_NO_LIB \
     /D_SILENCE_ALL_CXX17_DEPRECATION_WARNINGS /D_SILENCE_ALL_CXX20_DEPRECATION_WARNINGS \
     -Wno-deprecated-declarations -Wno-unused-parameter -w >&2
[[ -f "$lib" ]] || { log "no library produced"; exit 1; }
echo "$stamp_src" > "$out/stamp"
echo "$lib"
