#!/usr/bin/env bash
# tiramisu/tools/pack-desktop.sh — the Windows 11 app as an MSIX that can be
# the full screen experience's home app (package/desktop/AppxManifest.xml).
#   in:  out/desktop/ChrisGameLibrary.exe (tools/build-desktop.sh), out/dev.pfx
#        (tools/pack.sh makes it), out/layout/Assets (the Xbox app's logos)
#   out: out/desktop/ChrisGameLibrary-Windows.zip (msix + dev.cer + Install.cmd)
set -euo pipefail
export PATH="$HOME/.local/bin:$PATH"
here="$(cd "$(dirname "$0")/.." && pwd)"; cd "$here"
out="${1:-out}"; d="$out/desktop"; L="$d/layout"
ver="${DESKTOP_VERSION:-0.3.0.0}"
[[ -f "$d/ChrisGameLibrary.exe" && -f "$out/dev.pfx" && -d "$out/layout/Assets" ]] \
  || { echo "ERROR: build the exe and the Xbox package first" >&2; exit 2; }
rm -rf "$L" && mkdir -p "$L/Public"
cp "$d/ChrisGameLibrary.exe" "$L/"
cp -r "$out/layout/Assets" "$L/"
cp package/desktop/CustomCapability.SCCD "$L/"
cp package/desktop/Public.txt "$L/Public/readme.txt"
sed "s/Version=\"0.3.0.0\"/Version=\"$ver\"/" package/desktop/AppxManifest.xml > "$L/AppxManifest.xml"
rm -f "$d/ChrisGameLibrary-unsigned.msix" "$d/ChrisGameLibrary.msix"
makemsix pack -d "$L" -p "$d/ChrisGameLibrary-unsigned.msix"
osslsigncode sign -pkcs12 "$out/dev.pfx" -pass tiramisu -h sha256 \
  -in "$d/ChrisGameLibrary-unsigned.msix" -out "$d/ChrisGameLibrary.msix"
osslsigncode verify -in "$d/ChrisGameLibrary.msix" -CAfile "$out/dev-ca.pem" \
  | grep -q 'Signature verification: ok' || { echo "FATAL: signature" >&2; exit 4; }
rm -f "$d/ChrisGameLibrary-Windows.zip"
( cd "$d" && cp ../dev.cer . && cp "$here/package/desktop/Install.cmd" . &&
  zip -q ChrisGameLibrary-Windows.zip ChrisGameLibrary.msix dev.cer Install.cmd ChrisGameLibrary.exe )
ls -l "$d/ChrisGameLibrary-Windows.zip"
