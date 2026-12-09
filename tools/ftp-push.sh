#!/usr/bin/env bash
# Install or update the game files on the 3DS's SD card over Wi-Fi (FTP).
#
# On the 3DS: start "ftpd" from the Homebrew Launcher (install it once, e.g. from
# Universal-Updater). It shows the address to use, like 192.168.1.50:5000. Then:
#
#   tools/ftp-push.sh                 # build (ROM-free, as stage-sd.sh), then upload it
#   tools/ftp-push.sh 192.168.1.50    # give the 3DS's address (remembered for next time)
#   tools/ftp-push.sh --with-rom      # the build with the game data from your ROM inside
#
# Uploads to sdmc:/3ds/smw3ds/: smw3ds.3dsx and smw3ds-profile.3dsx, and smw3ds.cia to
# sdmc:/cias/ (install or update it with FBI: SD > cias > smw3ds.cia). Default: all three
# ROM-free (tools/stage-sd.sh → dist/share/; the game reads the ROM picked in its ROM
# picker). --with-rom: all three with the game data from your ROM inside
# (tools/stage-sd.sh --with-rom → dist/sd/).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout (shared ROMs, emulator core, 3DS address), also from a git worktree.
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
IP_FILE="$MAIN/.tools/3ds-ip"
PORT="${FTP_PORT:-5000}"

WITH_ROM=0
IP="${SMW3DS_IP:-}"
for arg in "$@"; do
  case "$arg" in
    --with-rom) WITH_ROM=1 ;;
    --rom-free) WITH_ROM=0 ;;  # the default
    -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
    -*) echo "unknown option: $arg (tools/ftp-push.sh --help)" >&2; exit 2 ;;
    *) IP="$arg" ;;
  esac
done
if [ -n "$IP" ]; then
  mkdir -p "$MAIN/.tools" && echo "$IP" > "$IP_FILE"
elif [ -f "$IP_FILE" ]; then
  IP="$(cat "$IP_FILE")"
else
  echo "usage: tools/ftp-push.sh <3DS address shown by ftpd>" >&2
  exit 2
fi

# Check the 3DS is reachable before spending time on the build.
if ! timeout 4 bash -c "</dev/tcp/$IP/$PORT" 2>/dev/null; then
  echo "Can't reach ftpd at $IP:$PORT. Check that ftpd is open on the 3DS (lid open, not" >&2
  echo "asleep), that the address matches what ftpd shows, and that the PC and the 3DS are" >&2
  echo "on the same Wi-Fi network (not a guest network)." >&2
  exit 1
fi

# Build both variants into dist/share/ (ROM-free) or dist/sd/ (--with-rom). The profiling
# build after stage-sd.sh, with the same RomFS and icon.
if [ "$WITH_ROM" = 1 ]; then
  STAGED="$ROOT/dist/sd"
  "$ROOT/tools/stage-sd.sh" --with-rom > /dev/null
  ROMFS="$ROOT/dist/romfs" "$ROOT/tools/build-3ds.sh" -j"$(nproc)" PROFILE=1 > /dev/null
else
  STAGED="$ROOT/dist/share"
  "$ROOT/tools/stage-sd.sh" > /dev/null
  ORIGINAL_ART=1 "$ROOT/tools/build-3ds.sh" -j"$(nproc)" PROFILE=1 > /dev/null
fi
cp "$ROOT/src/platform/3ds/smw3ds-profile.3dsx" "$STAGED/3ds/smw3ds/"

upload() {  # upload FILE SD-PATH
  echo "Uploading $(basename "$1") ($(du -h "$1" | cut -f1))..."
  curl -sS --ftp-create-dirs --connect-timeout 10 -T "$1" "ftp://$IP:$PORT/$2"
}
for f in "$STAGED"/3ds/smw3ds/*; do
  upload "$f" "3ds/smw3ds/$(basename "$f")"
done
CIA="$STAGED/cias/smw3ds.cia"
[ -f "$CIA" ] && upload "$CIA" "cias/smw3ds.cia"
echo "Done, v$("$ROOT/tools/version.sh" full). Start SMW 3DS from the Homebrew Launcher;"
[ -f "$CIA" ] && echo "for the HOME Menu version, install cias/smw3ds.cia with FBI (SD > cias)."
true
