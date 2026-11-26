#!/usr/bin/env bash
# Install or update the game files on the 3DS's SD card over Wi-Fi (FTP).
#
# On the 3DS: start "ftpd" from the Homebrew Launcher (install it once, e.g. from
# Universal-Updater). It shows the address to use, like 192.168.1.50:5000. Then:
#
#   tools/ftp-push.sh                 # build, then upload everything in dist/sd/
#   tools/ftp-push.sh 192.168.1.50    # give the 3DS's address (remembered for next time)
#
# Uploads to sdmc:/3ds/smw3ds/: smw3ds.3dsx and smw3ds-profile.3dsx, and smw3ds.cia to
# sdmc:/cias/ (install or update it with FBI: SD > cias > smw3ds.cia). All three have the
# game data from your ROM inside (tools/stage-sd.sh).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout (shared ROMs, emulator core, 3DS address), also from a git worktree.
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
IP_FILE="$MAIN/.tools/3ds-ip"
PORT="${FTP_PORT:-5000}"

IP="${1:-${SMW3DS_IP:-}}"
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

# Build both variants, with the game data inside, into dist/sd/.
"$ROOT/tools/stage-sd.sh" > /dev/null
ROMFS="$ROOT/dist/romfs" "$ROOT/tools/build-3ds.sh" -j"$(nproc)" PROFILE=1 > /dev/null
cp "$ROOT/src/platform/3ds/smw3ds-profile.3dsx" "$ROOT/dist/sd/3ds/smw3ds/"

upload() {  # upload FILE SD-PATH
  echo "Uploading $(basename "$1") ($(du -h "$1" | cut -f1))..."
  curl -sS --ftp-create-dirs --connect-timeout 10 -T "$1" "ftp://$IP:$PORT/$2"
}
for f in "$ROOT"/dist/sd/3ds/smw3ds/*; do
  upload "$f" "3ds/smw3ds/$(basename "$f")"
done
CIA="$ROOT/dist/sd/cias/smw3ds.cia"
[ -f "$CIA" ] && upload "$CIA" "cias/smw3ds.cia"
echo "Done, v$("$ROOT/tools/version.sh" full). Start SMW 3DS from the Homebrew Launcher;"
[ -f "$CIA" ] && echo "for the HOME Menu version, install cias/smw3ds.cia with FBI (SD > cias)."
true
