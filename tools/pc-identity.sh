#!/usr/bin/env bash
# Checks that shared game files changed on this branch compile to the same machine code as
# main's when no flag is defined (the PC build stays upstream's):
#   tools/pc-identity.sh [FILE...]     (default: every src/*.c and src/snes/*.c that differs from main)
# Each file is compiled from main (git archive) and from this tree with the PC Makefile's flags
# (-O2 -fno-strict-aliasing -DNDEBUG, SDL2's cflags, -I.), both with this tree's generated
# assets/smw_assets.h, and `objdump -d --no-show-raw-insn` compared. Exit 1 on a difference.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
cd "$ROOT"
files=("$@")
if [ ${#files[@]} -eq 0 ]; then
  mapfile -t files < <(git diff --name-only main -- 'src/*.c' 'src/snes/*.c' | grep -v '^src/platform/')
fi
[ ${#files[@]} -eq 0 ] && { echo "pc-identity: no shared .c file differs from main"; exit 0; }
tmp="$(mktemp -d)"
trap 'rm -rf "$tmp"' EXIT
git archive main src assets | tar -x -C "$tmp"
cp assets/smw_assets.h "$tmp/assets/smw_assets.h"
CF=(-O2 -fno-strict-aliasing -DNDEBUG $(sdl2-config --cflags) -I.)
bad=0
for f in "${files[@]}"; do
  o="$tmp/$(echo "$f" | tr / _)"
  if [ -f "$tmp/$f" ]; then
    (cd "$tmp" && cc -c "${CF[@]}" "$f" -o "$o.main.o")
    objdump -d --no-show-raw-insn "$o.main.o" | tail -n +3 | grep -v '^$' > "$o.main.s" || true
  else
    : > "$o.main.s"  # new file: must compile to nothing
  fi
  cc -c "${CF[@]}" "$f" -o "$o.tree.o"
  objdump -d --no-show-raw-insn "$o.tree.o" | tail -n +3 | grep -v '^$' > "$o.tree.s" || true
  if cmp -s "$o.main.s" "$o.tree.s"; then
    echo "same: $f"
  else
    echo "DIFFERENT: $f"; diff "$o.main.s" "$o.tree.s" | head -20; bad=1
  fi
done
exit $bad
