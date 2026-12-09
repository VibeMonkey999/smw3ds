#!/usr/bin/env bash
# The release files from a ROM-free build (tools/stage-sd.sh, the default):
#
#   tools/release/package.sh [SHARE_DIR [OUT_DIR]]   # defaults: dist/share, dist/release
#
# → OUT_DIR/smw3ds-X.Y.Z.zip   SD card layout: 3ds/smw3ds/smw3ds.3dsx, cias/smw3ds.cia,
#                              README.txt (tools/release/README.txt) and LICENSE.txt
#   OUT_DIR/smw3ds.3dsx, OUT_DIR/smw3ds.cia   the same two files on their own
#   OUT_DIR/SHA256SUMS                         of the three
# X.Y.Z is VERSION. The zip is made the same way every time (fixed dates and order).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
SHARE="${1:-$ROOT/dist/share}"
OUT="${2:-$ROOT/dist/release}"
VER="$("$ROOT/tools/version.sh")"
for f in 3ds/smw3ds/smw3ds.3dsx cias/smw3ds.cia; do
  [ -f "$SHARE/$f" ] || { echo "error: no $SHARE/$f (tools/stage-sd.sh first)" >&2; exit 1; }
done
rm -rf "$OUT"
mkdir -p "$OUT"
ZIP="smw3ds-$VER.zip"
python3 -I - "$OUT/$ZIP" "$VER" \
  "3ds/smw3ds/smw3ds.3dsx=$SHARE/3ds/smw3ds/smw3ds.3dsx" \
  "cias/smw3ds.cia=$SHARE/cias/smw3ds.cia" \
  "README.txt=$ROOT/tools/release/README.txt" \
  "LICENSE.txt=$ROOT/LICENSE.txt" <<'PY'
import sys, zipfile
out, ver = sys.argv[1], sys.argv[2]
with zipfile.ZipFile(out, 'w', zipfile.ZIP_DEFLATED, compresslevel=9) as z:
    for arg in sys.argv[3:]:
        name, src = arg.split('=', 1)
        data = open(src, 'rb').read()
        if name == 'README.txt':
            data = data.replace(b'@VERSION@', ver.encode())
        info = zipfile.ZipInfo(name, date_time=(2000, 1, 1, 0, 0, 0))
        info.external_attr = 0o644 << 16
        info.compress_type = zipfile.ZIP_DEFLATED
        z.writestr(info, data)
PY
cp "$SHARE/3ds/smw3ds/smw3ds.3dsx" "$SHARE/cias/smw3ds.cia" "$OUT/"
(cd "$OUT" && sha256sum "$ZIP" smw3ds.3dsx smw3ds.cia > SHA256SUMS)
echo "release files for $VER in $OUT:"
ls -l "$OUT"
