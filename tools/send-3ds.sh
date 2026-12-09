#!/usr/bin/env bash
# Build and send the game to the 3DS over Wi-Fi, and start it there (3dslink).
#
# On the 3DS: open the Homebrew Launcher and press Y ("NetLoader"). Then on the PC:
#
#   tools/send-3ds.sh                 # build + send smw3ds.3dsx (ROM-free, as stage-sd.sh)
#   tools/send-3ds.sh --with-rom      # with the game data from your ROM inside
#   tools/send-3ds.sh --profile       # the profiling build instead (with either)
#   tools/send-3ds.sh 192.168.1.50    # give the 3DS's address (remembered for next time)
#
# Without an address it uses the last one, or searches the network for the 3DS.
# Default: the ROM-free build (no RomFS, original art):
# the game reads the ROM picked in its ROM picker, so a ROM has to be on the SD card.
# --with-rom: the game data from your ROM inside (tools/make-data.sh, dist/romfs/, with
# Luigi's All-Stars look), so nothing has to be on the SD card first.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout (shared ROMs, emulator core, 3DS address), also from a git worktree.
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
IMAGE="${DEVKITARM_IMAGE:-docker.io/devkitpro/devkitarm:20260610}"
CONTAINER="${CONTAINER:-podman}"
IP_FILE="$MAIN/.tools/3ds-ip"

FILE=smw3ds.3dsx
BUILD_ARGS=()
WITH_ROM=0
IP="${SMW3DS_IP:-}"
for arg in "$@"; do
  case "$arg" in
    --profile) FILE=smw3ds-profile.3dsx; BUILD_ARGS=(PROFILE=1) ;;
    --with-rom) WITH_ROM=1 ;;
    --rom-free) WITH_ROM=0 ;;  # the default
    -h|--help) sed -n '2,15p' "$0"; exit 0 ;;
    -*) echo "unknown option: $arg (tools/send-3ds.sh --help)" >&2; exit 2 ;;
    *) IP="$arg" ;;
  esac
done
if [ -n "$IP" ]; then
  mkdir -p "$MAIN/.tools" && echo "$IP" > "$IP_FILE"
elif [ -f "$IP_FILE" ]; then
  IP="$(cat "$IP_FILE")"
fi

if [ "$WITH_ROM" = 1 ]; then
  "$ROOT/tools/make-data.sh" --if-missing
  ROMFS="$ROOT/dist/romfs" "$ROOT/tools/build-3ds.sh" -j"$(nproc)" "${BUILD_ARGS[@]}" | grep -E "error|built|linking" || true
  KIND="with the data from your ROM inside"
else
  ORIGINAL_ART=1 "$ROOT/tools/build-3ds.sh" -j"$(nproc)" "${BUILD_ARGS[@]}" | grep -E "error|built|linking" || true
  KIND="ROM-free"
fi
[ -f "$ROOT/src/platform/3ds/$FILE" ] || { echo "build failed" >&2; exit 1; }

ADDR=()
[ -n "$IP" ] && ADDR=(-a "$IP")
echo "Sending $FILE (v$("$ROOT/tools/version.sh" full), $KIND) to ${IP:-the 3DS (searching the network)}..."
# Host networking so the network search (UDP broadcast) and the transfer reach the 3DS.
exec "$CONTAINER" run --rm --network host -v "$ROOT":/project:Z -w /project \
  "$IMAGE" 3dslink "${ADDR[@]}" -r 20 "src/platform/3ds/$FILE"
