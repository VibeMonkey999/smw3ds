#!/usr/bin/env bash
# The ROM picker's labels on a PC (src/platform/3ds/picker_hack.c, the console's code):
#   tools/picker-labels.sh [ROM...]   (default: the hack survey's ROMs, <main>/.tools/hacks/survey/*/hack.sfc)
# One line per ROM: label, tag, tone, what it detects, the box text; with the survey's ROMs
# also its measured class (verdict.json) and "MISMATCH" where the label promises more than
# the class (good tone, class "issues" or worse) or warns about an Accurate hack. Then the
# game's own findings for each converted hack (the survey runner, 600 frames of its hack.dat:
# UberASM, custom sprites, AddmusicK in C or on the SPC700, own sound system) against the
# picker's: "DIFF" where they disagree. ~1 min.
# Builds the game code with the 3DS flags (tools/hack-survey/build.sh into
# .tools/picker-labels/build; ~1 min the first time) for the AddmusicK checks.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
W="$ROOT/.tools/picker-labels"
mkdir -p "$W"
OUT="$W/build" "$ROOT/tools/hack-survey/build.sh" > "$W/build.log" 2>&1 || { tail -20 "$W/build.log"; exit 1; }
# Only the AddmusicK checks of the game code (Amk_RomKind, AmkDrv_EngineName: pure functions
# of the bytes given); the rest of those files' references (the emulator, the game's RAM) are
# never reached from here, so left unresolved.
B="$W/build/obj"
cc -O1 -g -Wall -Wextra -Wno-unknown-pragmas -Wno-maybe-uninitialized -DSMW_AMK -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -no-pie \
  -o "$W/picker_labels" "$ROOT/src/platform/3ds/picker_hack.c" "$ROOT/src/platform/3ds/luigi_extract.c" \
  "$ROOT/src/platform/3ds/sha1.c" "$ROOT/tools/picker-labels/picker_labels_cli.c" \
  "$B/smw_amk.o" "$B/smw_amk_driver.o" "$B/smw_amk_drv_108.o" "$B/smw_amk_drv_109.o" -lm \
  -Wl,--unresolved-symbols=ignore-all
if [ $# -gt 0 ]; then
  "$W/picker_labels" "$@"
  exit 0
fi
"$W/picker_labels" "$MAIN"/.tools/hacks/survey/*/hack.sfc > "$W/labels.tsv"
python3 -I - "$W/labels.tsv" <<'PY'
import json, os, sys
order = {'tas': 0, 'accurate': 1, 'playable': 2, 'issues': 3, 'broken': 4, 'unsupported': 5}
rows = []
for line in open(sys.argv[1]):
    f = line.rstrip('\n').split('\t')
    d = os.path.dirname(f[0])
    v = json.load(open(os.path.join(d, 'verdict.json')))
    cls = v.get('class', '?')
    label = f[1]
    tag, tone, det, text = (f[2:6] + [''] * 4)[:4] if label == 'hack' else (label.upper(), 'bad' if label in ('sa1', 'not-smw', 'exlorom') else '', '', '')
    mismatch = ''
    if label == 'hack' and tone == 'good' and order.get(cls, 9) >= 3:
        mismatch = 'MISMATCH: promises more'
    elif label == 'hack' and tone == 'warn' and cls in ('tas', 'accurate'):
        mismatch = 'MISMATCH: warns, Accurate'
    elif label != 'hack' and cls != 'unsupported':
        mismatch = 'MISMATCH: refused, plays'
    elif label == 'hack' and cls == 'unsupported':
        mismatch = 'MISMATCH: pickable, refused'
    rows.append((order.get(cls, 9), os.path.basename(d), cls, tag, tone, det, text, mismatch))
rows.sort()
for r in rows:
    print('\t'.join(r[1:]))
print('mismatches: %d of %d' % (sum(1 for r in rows if r[7]), len(rows)))
PY

# The game's findings (what its init code prints) against the picker's.
rm -rf "$W/run"
for d in "$MAIN"/.tools/hacks/survey/*/; do
  n="$(basename "$d")"
  [ -f "$d/hack.dat" ] || continue
  mkdir -p "$W/run/$n/saves"
  (cd "$W/run/$n" && timeout 120 "$W/build/runner" "$d/hack.dat" 600 out.txt > log 2>&1 || true) &
done
wait
python3 -I - "$W/labels.tsv" "$W/run" <<'PY'
import os, re, sys
picker = {}
for line in open(sys.argv[1]):
    f = line.rstrip('\n').split('\t')
    if f[1] == 'hack':
        u, s, m, _ = f[4].split(' ', 3)
        picker[os.path.basename(os.path.dirname(f[0]))] = (int(u), int(s), m)
diff = n = 0
for name in sorted(os.listdir(sys.argv[2])):
    log = open(os.path.join(sys.argv[2], name, 'log'), errors='replace').read()
    music = 'smw'
    if re.search(r'^AddmusicK \d+ found', log, re.M):
        # The C driver's ticks (a known engine); none: the SPC700 plays (the driver never starts).
        m = re.search(r'amk driver: (\d+) ticks in C', log)
        music = 'amk-c' if m and int(m.group(1)) > 0 else 'amk-spc'
    elif "A sound system of the hack's own" in log:
        music = 'own'
    game = (int(bool(re.search(r'^UberASM found', log, re.M))),
            int('Sprite Tool / PIXI custom sprites' in log), music)
    n += 1
    if picker.get(name) != game:
        diff += 1
        print('DIFF %s: picker %s, game %s' % (name, picker.get(name), game))
print('game vs picker: %d of %d differ' % (diff, n))
PY
