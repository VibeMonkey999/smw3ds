#!/usr/bin/env sh
# The game data from your ROMs, in dist/romfs/ (git-ignored: never commit or share it):
#
#   dist/romfs/smw_assets.dat    from Super Mario World (USA), with a copy of the ROM inside
#   dist/romfs/luigi_assets.dat  optional: Luigi's All-Stars look, only if the All-Stars ROM
#                                is in roms/ or ALLSTARS_ROM=... (ALLSTARS_ROM=none: leave it out)
#
# tools/stage-sd.sh, send-3ds.sh and ftp-push.sh with --with-rom build this folder into the .3dsx and the
# .cia (RomFS, romfs:/ in the game), so nothing else has to go on the SD card. The PC
# tools (ppu-check, wide-pc, banner, emu-test) read smw_assets.dat from here too.
#
#   tools/make-data.sh [path/to/smw-usa-rom]   # (re)make both
#   tools/make-data.sh --if-missing            # only the files that aren't there yet
#   tools/make-data.sh --find-rom              # print the SMW ROM's path (roms/, by SHA-1)
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout holds the ROMs, also from a git worktree.
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
OUT="$ROOT/dist/romfs"

IF_MISSING=0
if [ "${1:-}" = --if-missing ]; then
  IF_MISSING=1
  shift
fi
# The ROMs in roms/ are found by their SHA-1 (without a 512-byte SMC header), so their
# file names don't matter (docs/SETUP.md lists the sums).
find_rom() {  # find_rom SHA1... → the first file in roms/ with one of those sums
  python3 - "$MAIN/roms" "$@" <<'PY'
import hashlib, os, sys
d, want = sys.argv[1], [w.lower() for w in sys.argv[2:]]
for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
    p = os.path.join(d, n)
    if not os.path.isfile(p) or os.path.getsize(p) > 16 << 20:
        continue
    b = open(p, 'rb').read()
    if len(b) % 1024 == 512:
        b = b[512:]
    if hashlib.sha1(b).hexdigest() in want:
        print(p)
        break
PY
}
SMW_SHA1=6b47bb75d16514b6a476aa0c73a683a2a4c18765
ALLSTARS_SHA1="be560f0a8de05e432b34be768198ef3defb13cb6 d245e41a2b590f7d63666b0772cbddfb26f254a2"  # Europe, USA
# --find-rom: only print the path of the SMW ROM in roms/ (empty if none); other scripts use it.
if [ "${1:-}" = --find-rom ]; then
  find_rom $SMW_SHA1
  exit 0
fi

ROM="${1:-$(find_rom $SMW_SHA1)}"
if [ -z "$ROM" ]; then
  echo "error: no Super Mario World (USA) ROM in $MAIN/roms/ (SHA-1 $SMW_SHA1 without" >&2
  echo "the SMC header); put it there or give its path: tools/make-data.sh path/to/rom" >&2
  exit 1
fi
case "$ROM" in /*) ;; *) ROM="$PWD/$ROM" ;; esac
# All-Stars + SMW: the European or the USA ROM (same Luigi data).
[ -z "${ALLSTARS_ROM:-}" ] && ALLSTARS_ROM="$(find_rom $ALLSTARS_SHA1)"
[ -z "$ALLSTARS_ROM" ] && ALLSTARS_ROM=none

mkdir -p "$OUT"
# restool writes smw_assets.dat into the current directory. With the ROM inside (kRom):
# glitch fidelity reads ROM bytes past the end of tables (SMW_GLITCH_FIDELITY,
# docs/CHEATS.md). The game itself still runs only the C code.
if [ "$IF_MISSING" = 0 ] || [ ! -f "$OUT/smw_assets.dat" ]; then
  (cd "$OUT" && python3 "$ROOT/assets/restool.py" --rom "$ROM" > /dev/null)
fi
rm -f "$OUT/smw_assets.bps"  # (builds before 1.1.0 carried a patch; the game converts ROMs itself)
# Without Luigi's All-Stars graphics he keeps his original look (docs/SETUP.md).
[ "$IF_MISSING" = 0 ] && rm -f "$OUT/luigi_assets.dat"
if [ ! -f "$OUT/luigi_assets.dat" ] && [ -f "$ALLSTARS_ROM" ]; then
  python3 "$ROOT/assets/extract_luigi.py" --rom "$ALLSTARS_ROM" -o "$OUT/luigi_assets.dat" > /dev/null
fi
true
