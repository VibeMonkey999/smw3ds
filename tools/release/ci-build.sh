#!/usr/bin/env bash
# The release build without the ROM, as the release workflow runs it
# (.github/workflows/release.yml, docs/RELEASING.md); runs the same way locally.
#
#   tools/release/ci-build.sh
#   TAG=vX.Y.Z tools/release/ci-build.sh   # also: the tag must be v + VERSION
#
# Nothing from the ROM is needed: the ROM-free build has no game data inside (the console
# converts the player's ROM with the port's built-in converter), so it builds from the
# source alone.
# 1. tools/stage-sd.sh: the ROM-free build → dist/share/, with tools/romfree/check.py's
#    checks (the ROM-piece scan only when a ROM is in roms/).
# 2. tools/release/package.sh → dist/release/ (zip, .3dsx, .cia, SHA256SUMS), and
#    tools/release/notes.sh → dist/release-notes.md.
# 3. Public repository only: dist/release/smw3ds-cia-qr.png (tools/release/qr.py, also in
#    SHA256SUMS), a QR code of the release's smw3ds.cia download link for FBI's Remote
#    Install, shown in the notes. On GitHub Actions: when GITHUB_REPOSITORY is set and
#    REPO_PRIVATE (the workflow's github.event.repository.private) is "false". A private
#    repository's downloads need a login FBI can't give: no QR. Locally:
#    QR_REPO=owner/repo [TAG=vX.Y.Z] makes it (TAG default: v + VERSION).
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
case "${1:-}" in
  "") ;;
  *) sed -n '2,20p' "$0"; exit 2 ;;
esac
VER="$("$ROOT/tools/version.sh")"
if [ -n "${TAG:-}" ] && [ "$TAG" != "v$VER" ]; then
  echo "error: tag $TAG doesn't match VERSION ($VER): tag v$VER, or bump VERSION first" >&2
  exit 1
fi

QR_REPO="${QR_REPO:-}"
if [ -z "$QR_REPO" ] && [ -n "${GITHUB_REPOSITORY:-}" ] && [ "${REPO_PRIVATE:-}" = false ]; then
  QR_REPO="$GITHUB_REPOSITORY"
fi
QR_TAG="${TAG:-v$VER}"
if [ -n "$QR_REPO" ] && ! [[ "$QR_REPO" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]]; then
  echo "error: QR_REPO must be owner/repo, not '$QR_REPO'" >&2
  exit 1
fi

"$ROOT/tools/stage-sd.sh"
"$ROOT/tools/release/package.sh" "$ROOT/dist/share" "$ROOT/dist/release"
if [ -n "$QR_REPO" ]; then
  python3 -I "$ROOT/tools/release/qr.py" \
    "https://github.com/$QR_REPO/releases/download/$QR_TAG/smw3ds.cia" \
    "$ROOT/dist/release/smw3ds-cia-qr.png"
  (cd "$ROOT/dist/release" && sha256sum smw3ds-cia-qr.png >> SHA256SUMS)
else
  echo "no QR code: not a public repository's release (QR_REPO=owner/repo makes one)"
fi
QR_REPO="$QR_REPO" TAG="$QR_TAG" "$ROOT/tools/release/notes.sh" "$VER" > "$ROOT/dist/release-notes.md"
echo "release notes: dist/release-notes.md"
