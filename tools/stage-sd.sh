#!/usr/bin/env sh
# Put together the files for the 3DS SD card in dist/sd/ (git-ignored):
#
#   dist/sd/3ds/smw3ds/smw3ds.3dsx      (Homebrew Launcher)
#   dist/sd/cias/smw3ds.cia             (install with FBI)
#
# Both have the game data inside (tools/make-data.sh: smw_assets.dat from your ROM, and
# Luigi's All-Stars look if the All-Stars ROM is in roms/ or ALLSTARS_ROM=...), so either
# one is all the SD card needs; the game makes sdmc:/3ds/smw3ds/ for smw.ini and saves.
# They and the icon, banner and banner sound (tools/banner/) are made from your ROM:
# they are yours only, never commit or share them.
# Copy the contents of dist/sd/ to the root of the SD card (or only one of the two files).
#
#   tools/stage-sd.sh [path/to/smw-usa-rom]   (default: the SMW ROM in roms/)
set -eu

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout (shared ROMs, emulator core, 3DS address), also from a git worktree.
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
ROM="${1:-}"
case "$ROM" in ""|/*) ;; *) ROM="$PWD/$ROM" ;; esac
OUT="$ROOT/dist/sd/3ds/smw3ds"

mkdir -p "$OUT" "$ROOT/dist/sd/cias"
# The game data (dist/romfs/), made fresh: it has to match this version.
DATA="$ROOT/dist/romfs"
"$ROOT/tools/make-data.sh" "$ROM"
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

echo "Staged v$("$ROOT/tools/version.sh" full):"
ls -l "$OUT" "$ROOT/dist/sd/cias"
