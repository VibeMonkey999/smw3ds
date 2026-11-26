#!/usr/bin/env bash
# The port's version number, kept in the VERSION file at the repo root (MAJOR.MINOR.PATCH).
#
#   tools/version.sh                 print the version, e.g. 0.0.1
#   tools/version.sh full            version plus build revision, e.g. 0.0.1 (03c12eb+)
#   tools/version.sh rev             git revision of the working tree ("+" = uncommitted changes)
#   tools/version.sh bump patch      0.0.1 -> 0.0.2  (a fix or feature worth testing on hardware)
#   tools/version.sh bump minor      0.0.7 -> 0.1.0  (a milestone: a set of features is complete)
#   tools/version.sh bump major      0.7.3 -> 1.0.0  (a major milestone)
#
# bump only edits VERSION; commit it with the work it belongs to.
set -euo pipefail

ROOT="$(cd "$(dirname "$0")/.." && pwd)"
FILE="$ROOT/VERSION"

die() { echo "error: $*" >&2; exit 1; }

read_version() {
  local v
  v="$(tr -d ' \r\n' < "$FILE")"
  [[ "$v" =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "VERSION holds '$v', expected MAJOR.MINOR.PATCH"
  echo "$v"
}

rev() {
  local r
  r="$(git -C "$ROOT" rev-parse --short=7 HEAD 2>/dev/null)" || { echo unknown; return; }
  # Uncommitted changes to tracked files get a "+". Untracked files don't count: build
  # outputs and ROMs are git-ignored anyway.
  git -C "$ROOT" diff --quiet HEAD -- 2>/dev/null || r="$r+"
  echo "$r"
}

case "${1:-}" in
  "") read_version ;;
  full) echo "$(read_version) ($(rev))" ;;
  rev) rev ;;
  bump)
    IFS=. read -r major minor patch <<< "$(read_version)"
    case "${2:-}" in
      patch) patch=$((patch + 1)) ;;
      minor) minor=$((minor + 1)); patch=0 ;;
      major) major=$((major + 1)); minor=0; patch=0 ;;
      *) die "usage: tools/version.sh bump patch|minor|major" ;;
    esac
    echo "$major.$minor.$patch" > "$FILE"
    echo "$major.$minor.$patch"
    ;;
  *) sed -n '2,11p' "$0"; exit 2 ;;
esac
