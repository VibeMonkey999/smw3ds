#!/usr/bin/env sh
# Build the 3DS version inside the official devkitPro container, so devkitPro doesn't
# have to be installed on the host. Needs podman (or docker: set CONTAINER=docker).
#
#   tools/build-3ds.sh            # → src/platform/3ds/smw3ds.3dsx and smw3ds.cia
#   tools/build-3ds.sh clean
#   tools/build-3ds.sh -j8        # extra args go to make
#
# A plain build (no VAR=value arguments, not clean) also makes the .cia. Its icon,
# banner and banner sound come from .tools/banner/ (made from your ROM by
# tools/stage-sd.sh --with-rom); without them, or with ORIGINAL_ART=1 in the environment, the
# port's own original art (tools/banner/original.py, nothing from the game; the
# .3dsx gets the same icon). makerom and bannertool are
# downloaded once by tools/cia/fetch-tools.sh; if that fails, only the .3dsx is built.
# Variant builds (PROFILE=1, COMPARE=1, TEST_LEVEL=..., ...) make only the .3dsx, and so
# does NO_CIA=1 in the environment (e.g. offline).
#
# ROMFS=dir in the environment (a folder inside the repo, e.g. dist/romfs from
# tools/make-data.sh): that folder goes inside the .3dsx and the .cia, so the game needs
# no data files on the SD card. tools/stage-sd.sh --with-rom puts dist/romfs/ there (the
# game data); the default ROM-free build and plain builds have no RomFS (the game converts
# the ROM picked in its ROM picker).
set -eu

IMAGE="${DEVKITARM_IMAGE:-docker.io/devkitpro/devkitarm:20260610}"
CONTAINER="${CONTAINER:-podman}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The git revision shown next to the version (bottom screen). Worked
# out here because git inside the container can't follow a git worktree's .git file.
GIT_REV="$("$ROOT/tools/version.sh" rev)"

plain=1
[ "${NO_CIA:-}" = 1 ] && plain=0
for a in "$@"; do
  case "$a" in *=*|clean) plain=0 ;; esac
done

# Icon (also the .3dsx's), banner and banner sound: extracted from the ROM if
# tools/stage-sd.sh --with-rom made them, else the original art. Paths as seen inside the
# container (/project = $ROOT).
BANNER="$ROOT/.tools/banner"
ART=banner
if [ "${ORIGINAL_ART:-}" = 1 ] || ! { [ -f "$BANNER/icon.png" ] && [ -f "$BANNER/icon24.png" ] &&
     [ -f "$BANNER/banner.png" ] && [ -f "$BANNER/sound.wav" ]; }; then
  python3 "$ROOT/tools/banner/original.py" "$BANNER/original"
  ART=banner/original
  echo "icon and banner: original art (tools/banner/original.py)"
fi
set -- "$@" APP_ICON=/project/.tools/$ART/icon.png APP_ICON_SMALL=/project/.tools/$ART/icon24.png

# The game data inside (any build, also variants): as a path inside the container.
if [ -n "${ROMFS:-}" ]; then
  romfs="$(cd "$ROMFS" && pwd)"
  case "$romfs/" in
    "$ROOT"/*) set -- "$@" ROMFS="/project${romfs#"$ROOT"}" ;;
    *) echo "ROMFS=$ROMFS: must be a folder inside $ROOT" >&2; exit 1 ;;
  esac
fi

MOUNTS=""
if [ "$plain" = 1 ]; then
  BANNER_ARGS="BANNER_PNG=/project/.tools/$ART/banner.png BANNER_WAV=/project/.tools/$ART/sound.wav"
  if CIA_TOOLS="$("$ROOT/tools/cia/fetch-tools.sh")"; then
    MOUNTS="-v $CIA_TOOLS:/cia-tools:ro,z"  # shared by all worktrees: z, not Z
    # shellcheck disable=SC2086
    set -- "$@" all cia $BANNER_ARGS
  else
    echo "warning: no makerom/bannertool (tools/cia/fetch-tools.sh failed): building only the .3dsx" >&2
  fi
fi

# shellcheck disable=SC2086
exec "$CONTAINER" run --rm \
  -v "$ROOT":/project:Z $MOUNTS \
  -w /project/src/platform/3ds \
  "$IMAGE" \
  make GIT_REV="$GIT_REV" "$@"
