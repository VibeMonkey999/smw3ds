#!/usr/bin/env bash
# Compare mode for a ROM hack: the C code (with the 3DS's game flags) next to the hack's own
# ROM code on the emulated SNES, RAM/VRAM/OAM compared every frame (upstream's compare mode,
# tools/ppu-check/ppu_check.c --rom), and a summary of where they differ.
#   tools/hack-survey/lm-compare.sh HACK.sfc FRAMES [runner args...]
#   e.g. ... HACK.sfc 6000 --random 7:300 --random-menus --trace 100,13bf
# Builds nothing: run tools/hack-survey/build.sh first. The hack is converted with the
# console's converter (--lenient) into $OUT (default /tmp/lm-compare-$USER/<name>), the full log
# is $OUT/cmp.out. For hacks saved with Lunar Magic before 3.00 the RAM that only lm.c (Lunar
# Magic 3.33's code in C) uses is kept as the C code's (--keep-mine): the old ROM code never
# writes it, so it would differ in every frame and the next frame would start without it.
# KEEP=... replaces that list (hex WRAM offsets, end exclusive; KEEP= none).
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
TOOLS="$ROOT/.tools/hack-survey"
rom="$(realpath "$1")"; frames="$2"; shift 2
name="$(basename "$(dirname "$rom")")-$(basename "${rom%.*}")"
OUT="${OUT:-/tmp/lm-compare-${USER:-u}/$name}"
mkdir -p "$OUT/saves"
rm -f "$OUT"/saves/*
"$TOOLS/assets_compile" "$rom" "$OUT/hack.dat" --lenient | head -c 300; echo
# $45-$55 camera row/column updates, $F9, $0BEE-$0D75 smart spawn and the screen tables,
# $13D7/$1936 level height, $0695-$06B6 VRAM upload, $7F:8310-$7F:8330, $7F:C000-$7F:C100
KEEP="${KEEP-45-56,f9-fa,bee-d76,13d7-13d9,1936-1938,695-6b7,18310-18330,1c000-1c100}"
keep=()
[ -n "$KEEP" ] && [ "$KEEP" != none ] && keep=(--keep-mine "$KEEP")
(cd "$OUT" && timeout "${TIMEOUT:-600}" "$TOOLS/runner" hack.dat "$frames" hashes.txt --rom "$rom" \
   "${keep[@]}" "$@" > cmp.out 2>&1) || echo "runner exit $?"
python3 -I - "$OUT/cmp.out" <<'PY'
import re, sys, collections
cur = None; frames = {}; trace = {}
for l in open(sys.argv[1], errors='replace'):
  m = re.search(r'@(\d+): (\S+(?: \S+)?) compare failed', l)
  if m:
    cur = (int(m.group(1)), m.group(2)); frames.setdefault(cur, []); continue
  m = re.match(r'\[trace\] (\d+) (.*)', l)
  if m:
    trace[int(m.group(1))] = m.group(2).strip(); continue
  m = re.match(r'0x([0-9A-F]{6}): (\S+) != (\S+)', l)
  if m and cur:
    frames[cur].append(m.groups())
fs = sorted(set(f for f, _ in frames))
print('mismatch frames: %d' % len(fs))
shown = 0
for (f, k), v in sorted(frames.items()):
  if shown < int(__import__('os').environ.get('SHOW', 12)):
    t = (' [%s]' % trace[f]) if f in trace else ''
    print('@%d%s %s: %d: %s' % (f, t, k, len(v), ' '.join('%s:%s/%s' % x for x in v[:8])))
    shown += 1
cnt = collections.Counter()
for (f, k), v in frames.items():
  if k == 'Memory':
    for a, _, _ in v:
      cnt[int(a, 16) & ~0xf] += 1
if cnt:
  print('most frequent RAM (16-byte rows, mine != theirs): ' +
        ' '.join('%05X:%d' % x for x in cnt.most_common(12)))
PY
grep -m3 -i "assert\|bad hook\|segmentation\|invalid access" "$OUT/cmp.out" || true
