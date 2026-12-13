#!/usr/bin/env bash
# Widescreen sprite loading survey on PC: plays levels with random input (tools/wide-pc.sh's
# build, --invincible --random SEED:1900) and counts the sprites from a level's sprite list
# that start inside the view (ppu_check --trace-spawns: the first frame a loaded sprite runs,
# its 16x16 box's middle inside the 400-wide picture), i.e. sprites that appear out of
# nothing in sight. Summary in $OUT/summary.txt (totals, per level, every such sprite).
#
#   tools/wide-spawns.sh                                  # every level number in use, seeds 1-4
#   LEVELS="0x120 0x00F" SEEDS="$(seq 1 16)" FRAMES=12000 tools/wide-spawns.sh
#   WIDE_DIR=.tools/wide-base NO_BUILD=1 tools/wide-spawns.sh   # another build (before/after)
#   SEEDS=1 RUN_ARGS="--ride 2,100" tools/wide-spawns.sh        # other input (SEED in RUN_ARGS: the seed)
#   ... RUN_ARGS="--ride 2,100 --wide 0"                         # the 256-wide picture (the SNES's loads)
#
# $OUT/loaded.txt: per level and seed the sprite list entries that loaded while it played
# (tools/wide-spawns-cmp.py A B: entries one run loaded and the other never did).
#
# "snes" in the list: inside the SNES's own 256x224 window too (where the SNES itself loads
# sprites in sight, by design or as late as it does).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
OUT="${SPAWNS_DIR:-$ROOT/.tools/wide-spawns}"
JOBS=${JOBS:-$(( $(nproc) / 2 ))}
FRAMES=${FRAMES:-8000}
SEEDS=${SEEDS:-1 2 3 4}
if [ -z "${LEVELS:-}" ]; then
  LEVELS=""
  for r in "0x001 0x024" "0x0C0 0x0FF" "0x101 0x13B" "0x1C0 0x1FF"; do
    set -- $r
    for n in $(seq $(($1)) $(($2))); do LEVELS+=" $(printf '0x%03X' "$n")"; done
  done
fi
if [ "${SUMMARY_ONLY:-0}" != 1 ]; then  # SUMMARY_ONLY=1: only the summary of the logs there
[ "${NO_BUILD:-0}" = 1 ] || "$ROOT/tools/wide-pc.sh"
rm -rf "$OUT"; mkdir -p "$OUT"
run() {
  local lv=$1 seed=$2
  OUT_DIR="$OUT/run/$lv-$seed" NO_BUILD=1 PLAY=1 "$ROOT/tools/wide-pc.sh" "$FRAMES" --level "$lv" \
    ${RUN_ARGS//SEED/$seed} --trace-spawns 2> "$OUT/$lv-$seed.log" > /dev/null || true
  rm -rf "$OUT/run/$lv-$seed"
}
RUN_ARGS=${RUN_ARGS:---invincible --random SEED:1900}
export -f run; export ROOT OUT FRAMES RUN_ARGS
for lv in $LEVELS; do for s in $SEEDS; do echo "$lv $s"; done; done | xargs -P "$JOBS" -n 2 bash -c 'run "$0" "$1"'
fi
python3 - "$OUT" <<'PY'
import sys, glob, os, re, collections
out = sys.argv[1]
total = inview = snes = 0
per_level = collections.Counter(); per_id = collections.Counter(); events = []; loaded = []
for f in sorted(glob.glob(out + '/*.log')):
    lv, seed = os.path.basename(f)[:-4].split('-')
    entries = set()
    for line in open(f, errors='replace'):
        if line.startswith(('spawn ', 'loadspawn ')):  # (loadspawn: while the room loads)
            entries.add(int(line.split()[3]))
        m = re.match(r'spawns (\d+) in view (\d+) \(inside the SNES.s window too: (\d+)\)', line)
        if m:
            total += int(m[1]); inview += int(m[2]); snes += int(m[3]); per_level[lv] += int(m[2])
        elif line.startswith('spawn ') and 'IN_VIEW' in line:
            w = line.split()
            per_id[w[5]] += 1
            events.append('%s seed %s frame %s entry %s id %s wx %s wy %s%s' % (lv, seed, w[1], w[3], w[5], w[9], w[11],
                          ' snes' if 'SNES_WINDOW' in line else ''))
    loaded.append('%s %s %s' % (lv, seed, ' '.join(map(str, sorted(entries)))))
open(out + '/loaded.txt', 'w').write('\n'.join(loaded) + '\n')
with open(out + '/summary.txt', 'w') as s:
    s.write('spawns %d, in view %d (inside the SNES window too: %d)\n' % (total, inview, snes))
    s.write('per level: %s\n' % ' '.join('%s:%d' % kv for kv in sorted(per_level.items()) if kv[1]))
    s.write('per sprite id: %s\n' % ' '.join('%s:%d' % kv for kv in per_id.most_common()))
    s.write('\n'.join(events) + '\n')
print(open(out + '/summary.txt').read().split('\n', 3)[:3])
PY
