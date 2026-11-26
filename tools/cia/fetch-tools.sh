#!/usr/bin/env bash
# Gets the pinned .cia tools into the main checkout's .tools/cia-tools/ (shared by all
# worktrees), once. Every download is checked against its pinned sha256.
#   - bannertool 1.2.0: Linux x86_64 release build (diasurgical fork; the original
#     Steveice10 repository is gone).
#   - makerom v0.19.0: built from its source tag inside the devkitARM container, because
#     the release build needs glibc 2.38 and the container has Debian 12's 2.36.
# tools/build-3ds.sh calls this; it prints the tools folder.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
DIR="$MAIN/.tools/cia-tools"
IMAGE="${DEVKITARM_IMAGE:-docker.io/devkitpro/devkitarm:20260610}"
CONTAINER="${CONTAINER:-podman}"

MAKEROM_URL=https://github.com/3DSGuy/Project_CTR/archive/refs/tags/makerom-v0.19.0.tar.gz
MAKEROM_SHA=446bd23919b7e9fa10540a784202d388a0b93ef4d7165f3990481edd2aa2f946
BANNERTOOL_URL=https://github.com/diasurgical/bannertool/releases/download/1.2.0/bannertool.zip
BANNERTOOL_SHA=69768596f836acb3e3aeaa66e47c6ba560dde813c6dfcd33c8afc25fe29b7524

download() {  # download URL SHA256 FILE
  curl -fsSL -o "$3" "$1"
  echo "$2  $3" | sha256sum -c --quiet - >&2 || { echo "sha256 mismatch: $1" >&2; exit 1; }
}

mkdir -p "$DIR"
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT

if [ ! -x "$DIR/bannertool-1.2.0/bannertool" ]; then
  download "$BANNERTOOL_URL" "$BANNERTOOL_SHA" "$tmp/bannertool.zip"
  mkdir -p "$DIR/bannertool-1.2.0"
  unzip -oq -j "$tmp/bannertool.zip" linux-x86_64/bannertool -d "$DIR/bannertool-1.2.0"
  chmod +x "$DIR/bannertool-1.2.0/bannertool"
fi

if [ ! -x "$DIR/makerom-v0.19.0/makerom" ]; then
  download "$MAKEROM_URL" "$MAKEROM_SHA" "$tmp/src.tar.gz"
  tar xzf "$tmp/src.tar.gz" -C "$tmp"
  echo "building makerom v0.19.0 (once)..." >&2
  "$CONTAINER" run --rm -v "$tmp":/src:Z -w /src/Project_CTR-makerom-v0.19.0/makerom "$IMAGE" \
    sh -c 'make deps -j"$(nproc)" && make -j"$(nproc)"' > "$tmp/build.log" 2>&1 ||
    { tail -20 "$tmp/build.log" >&2; exit 1; }
  mkdir -p "$DIR/makerom-v0.19.0"
  cp "$tmp/Project_CTR-makerom-v0.19.0/makerom/bin/makerom" "$DIR/makerom-v0.19.0/"
fi

# Stable names for the Makefile.
ln -sfn bannertool-1.2.0/bannertool "$DIR/bannertool"
ln -sfn makerom-v0.19.0/makerom "$DIR/makerom"
echo "$DIR"
