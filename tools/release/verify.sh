#!/usr/bin/env bash
# Checks a release zip (e.g. the draft release's, downloaded) against your ROM before the
# release is published: nothing from the ROM may be in it.
#
#   tools/release/verify.sh smw3ds-X.Y.Z.zip [ROM]   # ROM: default the SMW ROM in roms/
#   ELF=smw3ds.elf tools/release/verify.sh ...       # also: ROM pieces inside the program
#                                                    # only where that ELF has them
#
# 1. The zip holds exactly 3ds/smw3ds/smw3ds.3dsx, cias/smw3ds.cia, README.txt and
#    LICENSE.txt; with SHA256SUMS next to the zip, the zip and both files match it.
# 2. tools/romfree/check.py on the .3dsx and the .cia: neither has a RomFS (no game data
#    inside: the console converts the player's ROM), the icons and banner are the port's
#    own art (banner: if .tools/cia-tools/bannertool is there), and no 32-byte piece of the
#    ROM is anywhere outside the program's code (inside it: upstream's tables in the C
#    code, counted; compared with ELF= if given).
# Exits non-zero on any failure. Check out the release's tag first, so the art is that
# version's.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
ZIP="${1:-}"
case "$ZIP" in ""|-h|--help) sed -n '2,17p' "$0"; exit 2 ;; esac
[ -f "$ZIP" ] || { echo "error: no file $ZIP" >&2; exit 1; }
ROM="${2:-$("$ROOT/tools/make-data.sh" --find-rom)}"
[ -n "$ROM" ] && [ -f "$ROM" ] || { echo "error: no ROM: give its path (Super Mario World (USA))" >&2; exit 1; }

tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
python3 -I - "$ZIP" "$tmp/x" <<'PY'
import os, sys, zipfile
want = ['3ds/smw3ds/smw3ds.3dsx', 'cias/smw3ds.cia', 'README.txt', 'LICENSE.txt']
with zipfile.ZipFile(sys.argv[1]) as z:
    names = [i.filename for i in z.infolist() if not i.is_dir()]
    if sorted(names) != sorted(want):
        sys.exit('FAIL: the zip holds %s, expected %s' % (sorted(names), sorted(want)))
    for n in want:
        p = os.path.join(sys.argv[2], *n.split('/'))
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, 'wb') as f:
            f.write(z.read(n))
print('OK: zip holds ' + ', '.join(want))
PY
X="$tmp/x/3ds/smw3ds/smw3ds.3dsx"
C="$tmp/x/cias/smw3ds.cia"

SUMS="$(dirname "$ZIP")/SHA256SUMS"
if [ -f "$SUMS" ]; then
  python3 -I - "$SUMS" "$(basename "$ZIP")=$ZIP" "smw3ds.3dsx=$X" "smw3ds.cia=$C" <<'PY'
import hashlib, sys
sums = {}
for line in open(sys.argv[1]):
    if line.strip():
        h, n = line.split(None, 1)
        sums[n.strip().lstrip('*')] = h.lower()
for arg in sys.argv[2:]:
    name, path = arg.split('=', 1)
    if name not in sums:
        sys.exit('FAIL: SHA256SUMS has no line for ' + name)
    if hashlib.sha256(open(path, 'rb').read()).hexdigest() != sums[name]:
        sys.exit('FAIL: %s differs from its SHA256SUMS line' % name)
print('OK: SHA256SUMS matches the zip and the .3dsx/.cia in it')
PY
else
  echo "no SHA256SUMS next to the zip: sums not checked"
fi

BT="$MAIN/.tools/cia-tools/bannertool"
[ -x "$BT" ] || { BT=""; echo "no $MAIN/.tools/cia-tools/bannertool: banner bytes not compared (tools/cia/fetch-tools.sh gets it)"; }
python3 -I "$ROOT/tools/romfree/check.py" --rom "$ROM" ${ELF:+--elf "$ELF"} \
  --3dsx "$X" --cia "$C" ${BT:+--bannertool "$BT"}
echo "verified: $(basename "$ZIP")"
