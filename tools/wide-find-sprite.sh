#!/usr/bin/env bash
# Which levels have a given normal sprite alive in the first seconds (PC, tools/wide-pc.sh's
# build): for finding a level to look at a sprite in.
#
#   tools/wide-find-sprite.sh 89 c6        # sprite numbers (hex), e.g. layer 3 smasher, spotlight
#
# Prints "LEVEL: sprites seen" for every level number in use where one of them showed up
# while holding right for ~12 s. (A sublevel is entered through its main entrance.)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="$ROOT/.tools/wide-find"
[ $# -gt 0 ] || { sed -n '2,8p' "$0"; exit 1; }
WANT=" $* "
"$ROOT/tools/wide-pc.sh"
rm -rf "$OUT"; mkdir -p "$OUT"
LEVELS=""
for r in "0x001 0x024" "0x0C0 0x0FF" "0x101 0x13B" "0x1C0 0x1FF"; do
  set -- $r
  for n in $(seq $(($1)) $(($2))); do LEVELS+=" $(printf '0x%03X' "$n")"; done
done
run() {
  local lv=$1
  # $9E-$A9: sprite numbers of the 12 slots, $14C8-$14D3: their status (0 = free).
  OUT_DIR="$OUT/$lv" NO_BUILD=1 PLAY=1 "$ROOT/tools/wide-pc.sh" 2700 --level "$lv" --press right:2000-2700 \
    --trace 9e,9f,a0,a1,a2,a3,a4,a5,a6,a7,a8,a9,14c8,14c9,14ca,14cb,14cc,14cd,14ce,14cf,14d0,14d1,14d2,14d3,100 \
    2> /dev/null | awk -v want="$WANT" -v lv="$lv" '
      $1 == "[trace]" && $27 == "14" { for (i = 0; i < 12; i++) if ($(15 + i) != "00" && index(want, " " $(3 + i) " ")) seen[$(3 + i)] = 1 }
      END { s = ""; for (k in seen) s = s " " k; if (s != "") print lv ":" s }'
}
export -f run; export ROOT OUT WANT
printf '%s\n' $LEVELS | xargs -P "$(( $(nproc) - 2 ))" -I{} bash -c 'run {}' | sort
