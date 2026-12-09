#!/usr/bin/env bash
# The release notes for version X.Y.Z: its section of CHANGELOG.md (from its heading
# "## [X.Y.Z] - ..." up to the next "## ["), or a one-line note if there is none.
#
#   tools/release/notes.sh [X.Y.Z [CHANGELOG.md]]   # default: VERSION, the repo's CHANGELOG.md
#   QR_REPO=owner/repo TAG=vX.Y.Z tools/release/notes.sh ...
# With QR_REPO (tools/release/ci-build.sh sets it for a public repository): an "Install with
# FBI" paragraph and the release's smw3ds-cia-qr.png (TAG default: v + X.Y.Z).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
VER="${1:-$("$ROOT/tools/version.sh")}"
LOG="${2:-$ROOT/CHANGELOG.md}"
body=""
if [ -f "$LOG" ]; then
  body="$(awk -v v="$VER" '
    { sub(/\r$/, "") }
    /^## \[/ { if (on) exit; if (index($0, "## [" v "]") == 1) { on = 1; next } }
    on { print }' "$LOG" | sed -e '/./,$!d' | sed -e ':a' -e '/^\n*$/{$d;N;ba' -e '}')"
fi
if [ -z "$body" ]; then
  echo "warning: no section for $VER in $LOG: a one-line note instead" >&2
  body="smw3ds $VER, a Nintendo 3DS port of Super Mario World."
fi
printf '%s\n\n' "$body"
if [ -f "$LOG" ] && grep -q -F -i "## [$VER] - Unreleased" "$LOG"; then
  echo "warning: CHANGELOG.md still calls $VER Unreleased (give it the release date when tagging)" >&2
fi
# One line: GitHub shows each line break of a release's notes.
echo "**Download:** \`smw3ds-$VER.zip\` has the files in their SD card folders plus a README.txt: \`3ds/smw3ds/smw3ds.3dsx\` for the Homebrew Launcher, \`cias/smw3ds.cia\` to install with FBI (either is enough). The build holds nothing from the game: you need your own Super Mario World (USA) ROM on the SD card, picked in the game's ROM picker on the first start. \`SHA256SUMS\` lists the files' SHA-256."
if [ -n "${QR_REPO:-}" ]; then
  dl="https://github.com/$QR_REPO/releases/download/${TAG:-v$VER}"
  printf '\n**Install with FBI:** on a 3DS with custom firmware and an internet connection, open FBI → Remote Install → Scan QR Code and scan the code below: FBI downloads this release'"'"'s `smw3ds.cia` and installs it. You still need your own ROM on the SD card.\n\n'
  echo "![QR code: smw3ds.cia]($dl/smw3ds-cia-qr.png)"
fi
