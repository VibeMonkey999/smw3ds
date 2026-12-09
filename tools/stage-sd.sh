#!/usr/bin/env sh
# Put together the files for the 3DS SD card.
#
#   tools/stage-sd.sh                          the default: a ROM-free build, in dist/share/
#   tools/stage-sd.sh --with-rom [path/to/rom] the game data from your ROM inside, in dist/sd/
#
# Both put the same layout in their folder (copy its contents to the root of the SD card,
# or only one of the two files):
#
#   3ds/smw3ds/smw3ds.3dsx      (Homebrew Launcher)
#   cias/smw3ds.cia             (install with FBI)
#
# Default (ROM-free, can be shared; --rom-free is accepted too): nothing from the ROM
# inside and no ROM needed to build it (the release workflow, docs/RELEASING.md). No RomFS:
# the game asks for the player's ROM in the ROM picker (sdmc:/roms/snes/, ...) the first
# time and converts it itself. The icon, banner and banner sound are the port's own art
# (tools/banner/original.py). tools/romfree/check.py then checks both files; the scan for
# ROM pieces (none outside the program compiled from the source) runs when roms/ has the ROM.
#
# --with-rom: the game data inside (tools/make-data.sh: smw_assets.dat from your ROM, the
# default is the SMW ROM in roms/, and Luigi's All-Stars look if the All-Stars ROM is in
# roms/ or ALLSTARS_ROM=...), so no ROM has to be on the SD card; the game makes
# sdmc:/3ds/smw3ds/ for smw.ini and saves. Its icon, banner and banner sound
# (tools/banner/) are made from your ROM too: it is yours only, never commit or share it.
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout (shared ROMs, emulator core, 3DS address), also from a git worktree.
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
WITH_ROM=0
ROM=""
for a in "$@"; do
  case "$a" in
    --with-rom) WITH_ROM=1 ;;
    --rom-free) ;;  # the default
    -h|--help) sed -n '2,24p' "$0"; exit 0 ;;
    -*) echo "unknown option: $a (tools/stage-sd.sh --help)" >&2; exit 2 ;;
    *) ROM="$a" ;;
  esac
done
if [ -n "$ROM" ] && [ "$WITH_ROM" = 0 ]; then
  echo "a ROM path goes with --with-rom (the default build has nothing from the ROM inside):" >&2
  echo "  tools/stage-sd.sh --with-rom $ROM" >&2
  exit 2
fi
case "$ROM" in ""|/*) ;; *) ROM="$PWD/$ROM" ;; esac
OUT="$ROOT/dist/sd/3ds/smw3ds"

if [ "$WITH_ROM" = 0 ]; then
  SHARE="$ROOT/dist/share"
  rm -rf "$ROOT/dist/romfs-free"  # (the patch folder of builds before 1.1.0)
  ORIGINAL_ART=1 "$ROOT/tools/build-3ds.sh" -j"$(nproc)"
  B="$ROOT/src/platform/3ds"
  [ -f "$B/smw3ds.cia" ] || { echo "error: no .cia was built (makerom/bannertool missing?)" >&2; exit 1; }
  SMW_ROM="$("$ROOT/tools/make-data.sh" --find-rom)"
  [ -n "$SMW_ROM" ] || echo "no ROM in roms/: the ROM-free check runs without its scan for ROM pieces"
  python3 -I "$ROOT/tools/romfree/check.py" ${SMW_ROM:+--rom "$SMW_ROM"} \
    --elf "$B/smw3ds.elf" \
    --3dsx "$B/smw3ds.3dsx" --cia "$B/smw3ds.cia" \
    --bannertool "$("$ROOT/tools/cia/fetch-tools.sh")/bannertool"
  rm -rf "$SHARE"
  mkdir -p "$SHARE/3ds/smw3ds" "$SHARE/cias"
  cp "$B/smw3ds.3dsx" "$SHARE/3ds/smw3ds/"
  cp "$B/smw3ds.cia" "$SHARE/cias/"
  echo "Staged ROM-free v$("$ROOT/tools/version.sh" full) (can be shared):"
  ls -l "$SHARE/3ds/smw3ds" "$SHARE/cias"
  exit 0
fi

mkdir -p "$OUT" "$ROOT/dist/sd/cias"
# The game data (dist/romfs/), made fresh: it has to match this version.
DATA="$ROOT/dist/romfs"
"$ROOT/tools/make-data.sh" ${ROM:+"$ROM"}
# Loose data files from before it went inside: the game would read only the inside copy.
rm -f "$OUT/smw_assets.dat" "$OUT/luigi_assets.dat"

# Icon, banner and banner sound from the game's own frames (needs cc and Pillow; builds
# and runs the game on PC, so it takes a while). A git worktree without them takes
# the main checkout's, which are the same unless tools/banner/ changed: BANNER=capture
# makes them anyway.
BANNER_FILES="icon.png icon24.png banner.png sound.wav"
have_banner() { for f in $BANNER_FILES; do [ -f "$1/.tools/banner/$f" ] || return 1; done; }
if [ "${BANNER:-}" != capture ] && ! have_banner "$ROOT" && [ "$MAIN" != "$ROOT" ] && have_banner "$MAIN" &&
   git -C "$ROOT" diff --quiet main -- tools/banner; then
  mkdir -p "$ROOT/.tools/banner"
  for f in $BANNER_FILES; do cp "$MAIN/.tools/banner/$f" "$ROOT/.tools/banner/"; done
  echo "banner: copied from the main checkout (BANNER=capture to make it here)"
elif [ "${BANNER:-}" = capture ] || ! have_banner "$ROOT"; then
  "$ROOT/tools/banner/capture.sh" "$DATA/smw_assets.dat" > /dev/null
  python3 "$ROOT/tools/banner/compose.py" all
fi

ROMFS="$DATA" "$ROOT/tools/build-3ds.sh" -j"$(nproc)"

cp "$ROOT/src/platform/3ds/smw3ds.3dsx" "$OUT/"
rm -f "$ROOT/dist/sd/cias/smw3ds.cia"
if [ -f "$ROOT/src/platform/3ds/smw3ds.cia" ]; then
  cp "$ROOT/src/platform/3ds/smw3ds.cia" "$ROOT/dist/sd/cias/"
fi

echo "Staged v$("$ROOT/tools/version.sh" full) with the game data from your ROM inside (yours only, don't share):"
ls -l "$OUT" "$ROOT/dist/sd/cias"
