#!/usr/bin/env bash
# The console's smw_assets.dat maker (src/platform/3ds/assets_compile.c) against upstream's
# assets/compile_resources.py run as `restool.py -f`:
#   - every ROM in roms/ and the test hacks in <main>/.tools/hacks/ (make them with
#     tools/assets-compile/make-test-hacks.sh: four Lunar Magic 3.33 hacks): the same
#     smw_assets.dat byte for byte, or both refuse it
#   - the USA ROM with and without a copier header, and with --no-include-rom
#   - a cut-short ROM: both refuse it
#   - MUTANTS (default 60) copies of each ROM with random bytes changed where the converter
#     looks (Lunar Magic hooks and flags, pointer tables and what they point to): both
#     refuse it, or both write the same file
#   - the lenient mode (--lenient, for the console's ROM hacks) on all of these: no crash,
#     and the strict mode's file wherever the strict mode writes one without leaving levels
#     out and the lenient mode reports no fallback (a mutant can fail its layout checks), but
#     for what only the lenient mode adds (tools/assets-compile/dat-diff.py --lm-newer; the
#     lenient pass alone too, --lenient-pass); and on the newer-Lunar-Magic test hacks in
#     <main>/.tools/hacks/web/ (if there): no crash, each converts or is refused with a reason
#     (printed)
#   - LZ3 (tools/assets-compile/lz3-check.py): Lunar Magic's LC_LZ3 graphics in lenient mode
# The C side is built with AddressSanitizer and UBSan, so a bad read stops the check.
#   tools/assets-check.sh         (~1 min)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
W="$ROOT/.tools/assets-check"
rm -rf "$W/run" "$W/mut"
mkdir -p "$W/run" "$W/mut" "$W/ref"
BIN="$W/assets_compile"
SRC=("$ROOT/src/platform/3ds/assets_compile.c" "$ROOT/tools/assets-compile/assets_compile_cli.c")
CFLAGS=(-std=gnu11 -O1 -g -Wall -Wextra -Werror -Wno-unknown-pragmas -I"$ROOT" -I"$ROOT/src")
# Without the sanitizer runtimes installed: UBSan in trap mode (needs no runtime).
cc "${CFLAGS[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all -o "$BIN" "${SRC[@]}" 2> /dev/null ||
  cc "${CFLAGS[@]}" -fsanitize=undefined -fsanitize-trap=all -fstack-protector-strong -o "$BIN" "${SRC[@]}"
export ASAN_OPTIONS=exitcode=99 UBSAN_OPTIONS=halt_on_error=1:exitcode=99
fail=0
bad() { echo "FAIL: $*"; fail=1; }

# restool.py writes smw_assets.dat into the current directory; its result per ROM content
# (SHA-1) is kept in $W/ref, so later runs only run the C side for unchanged ROMs.
# py ROM OUT [--no-include-rom]: exit status of the script (0 = OUT written)
py() {
  local d
  d="$(mktemp -d "$W/run/py.XXXXXX")"
  if (cd "$d" && python3 "$ROOT/assets/restool.py" --rom "$1" -f ${3:-} > log 2>&1); then
    mv "$d/smw_assets.dat" "$2"; rm -rf "$d"; return 0
  fi
  tail -n 1 "$d/log" > "$2.err"; rm -rf "$d"; return 1
}
c() { "$BIN" "$@" > "$2.log" 2>&1; }

# The Python side, cached: ref ROM OUT_PREFIX → $OUT_PREFIX.dat or a failure.
ref() {
  local sha
  sha="$(sha1sum < "$1" | cut -c1-40)"
  if [ ! -e "$W/ref/$sha.ok" ] && [ ! -e "$W/ref/$sha.fail" ]; then
    if py "$1" "$W/ref/$sha.dat"; then touch "$W/ref/$sha.ok"; else touch "$W/ref/$sha.fail"; fi
  fi
  [ -e "$W/ref/$sha.ok" ] && ln -sf "$W/ref/$sha.dat" "$2.dat"
}

# lenient NAME ROM: the lenient mode doesn't crash, and gives the strict file when the strict
# mode wrote one with no level left out (run after compare, which leaves $o.c.dat).
lenient() {
  local name="$1" rom="$2" o="$W/run/$1" lr
  if c "$rom" "$o.l.dat" --lenient; then lr=0; else lr=$?; fi
  if [ "$lr" -gt 1 ]; then
    cat "$o.l.dat.log"; bad "$name: the lenient mode crashed"; return
  fi
  if [ -f "$o.c.dat" ] && ! grep -q "levels left out" "$o.c.dat.log" && ! grep -q "fell back" "$o.l.dat.log" &&
     ! python3 -I "$ROOT/tools/assets-compile/dat-diff.py" "$o.c.dat" "$o.l.dat" --lm-newer > /dev/null; then
    bad "$name: lenient file differs from the strict one"
  fi
  # The lenient pass on its own (normally it runs only where the strict one fails) gives the
  # strict file too: its own code paths read every ROM the strict mode reads the same way
  # (or it refuses: SA-1; AssetsCompile gives the strict file then), but for what only the
  # lenient mode adds (kLmFeatures' "LMX1" chunks: Lunar Magic options a 3.33 hack can have
  # too; kLmModifyMap16Ids), printed (tools/assets-compile/dat-diff.py).
  if [ -f "$o.c.dat" ] && ! grep -q "levels left out" "$o.c.dat.log"; then
    if c "$rom" "$o.lp.dat" --lenient-pass; then lr=0; else lr=$?; fi
    if [ "$lr" -gt 1 ]; then
      cat "$o.lp.dat.log"; bad "$name: the lenient pass crashed"
    elif [ "$lr" = 0 ] && ! cmp -s "$o.c.dat" "$o.lp.dat"; then
      if python3 -I "$ROOT/tools/assets-compile/dat-diff.py" "$o.c.dat" "$o.lp.dat" --lm-newer > "$o.lp.diff"; then
        [ ! -s "$o.lp.diff" ] || echo "$name: the lenient pass alone: $(tr '\n' ' ' < "$o.lp.diff")(not in the strict file)"
      else
        cat "$o.lp.diff"; bad "$name: the lenient pass alone differs from the strict file"
      fi
    fi
    rm -f "$o.lp.dat"
  fi
}

# compare NAME ROM: both refuse, or the same file
compare() {
  local name="$1" rom="$2" o="$W/run/$1" pr cr
  if ref "$rom" "$o.py"; then pr=0; else pr=1; fi
  if c "$rom" "$o.c.dat"; then cr=0; else cr=$?; fi
  if [ "$cr" -gt 1 ]; then
    cat "$o.c.dat.log"; bad "$name: the C side crashed"; return
  fi
  if [ "$pr" != "$cr" ]; then
    bad "$name: python exit $pr, C exit $cr ($(head -n 1 "$o.c.dat.log"))"; return
  fi
  if [ "$pr" = 0 ]; then
    if cmp -s "$o.py.dat" "$o.c.dat"; then
      echo "same: $name ($(head -n 1 "$o.c.dat.log" | sed 's/^ok: //'))"
    else
      bad "$name: outputs differ"
    fi
  else
    echo "refused by both: $name ($(head -n 1 "$o.c.dat.log" | sed 's/^error: //'))"
  fi
}

USA="$("$ROOT/tools/make-data.sh" --find-rom)"
[ -n "$USA" ] || { echo "no Super Mario World (USA) ROM in $MAIN/roms/"; exit 1; }
ROMS=()
for f in "$MAIN"/roms/* "$MAIN"/.tools/hacks/*.sfc; do
  [ -f "$f" ] && [ "$(stat -c %s "$f")" -le $((8 << 20)) ] && ROMS+=("$f")
done
n_hacks=$(ls "$MAIN"/.tools/hacks/*.sfc 2> /dev/null | wc -l)
[ "$n_hacks" -gt 0 ] || echo "note: no test hacks (tools/assets-compile/make-test-hacks.sh makes them)"

for rom in "${ROMS[@]}"; do
  compare "$(basename "$rom")" "$rom"
  lenient "$(basename "$rom")" "$rom"
done
# Newer Lunar Magic versions and others the strict mode refuses: lenient only.
for rom in "$MAIN"/.tools/hacks/web/*.sfc; do
  [ -f "$rom" ] || continue
  n="web-$(basename "$rom")"
  c "$rom" "$W/run/$n.c.dat" || rm -f "$W/run/$n.c.dat"  # strict (lenient compares with it)
  lenient "$n" "$rom"
  echo "lenient: $(basename "$rom"): $(head -n 1 "$W/run/$n.l.dat.log" | cut -c1-150)"
  rm -f "$W/run/$n.l.dat" "$W/run/$n.c.dat"
done

# The USA ROM: without its copier header (or with one), and without kRom.
python3 - "$USA" "$W/run/nohdr.sfc" "$W/run/short.sfc" <<'PY'
import sys
d = open(sys.argv[1], 'rb').read()
other = d[512:] if len(d) % 1024 == 512 else bytes(512) + d
open(sys.argv[2], 'wb').write(other)
open(sys.argv[3], 'wb').write(d[:0x7F000])
PY
compare "USA ROM, header toggled" "$W/run/nohdr.sfc"
compare "USA ROM, cut short" "$W/run/short.sfc"
if py "$USA" "$W/run/norom.py.dat" --no-include-rom && c "$USA" "$W/run/norom.c.dat" --no-include-rom &&
   cmp -s "$W/run/norom.py.dat" "$W/run/norom.c.dat"; then
  echo "same: USA ROM --no-include-rom"
else
  bad "USA ROM --no-include-rom"
fi

# Mutants: bytes changed at the flags and hooks the converter tests, in its pointer tables
# and in what those pointers point to, so some still convert and some are refused.
MUTANTS="${MUTANTS:-60}"
i=0
for rom in "${ROMS[@]}"; do
  i=$((i + 1))
  python3 - "$rom" "$W/mut/$i" "$MUTANTS" "$i" <<'PY'
import random, sys
d = open(sys.argv[1], 'rb').read()
if len(d) & 0x7fff == 0x200:
  d = d[0x200:]
out, n, seed = sys.argv[2], int(sys.argv[3]), int(sys.argv[4])
def off(ea):  # LoROM, as util.py reads it
  return ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff) if ea & 0x8000 else None
# Code bytes and flags the script tests (Lunar Magic hooks, version string, feature checks).
flags = [0xFF0A0, 0xFF0AC, 0xFF0B5, 0x6F540, 0x6F54B, 0x05D8F5, 0x4E9F7, 0x48509, 0x48566, 0x0583AD,
         0xA149, 0x480D0, 0xA5E1, 0xAF71, 0xEF570, 0xAA6B, 0xAACE, 0x05B15D, 0x5855C, 0xA045,
         0x194B6, 0xA0A0, 0xAA8D, 0x58E24, 0x3BA26, 0xA2A1, 0xAD32, 0x5B1A3, 0x3BB9A, 0x3BBB0,
         0x9C6F, 0x48E81, 0x4D813, 0x4D832, 0xA140, 0x5D9A1, 0x5DD80, 0xEF577]
# Single pointers it follows.
ptrs = [0x4E49F, 0x4EC8C, 0x4EEC9, 0x4E69C, 0x4EDB8, 0x4E9F4, 0x4EA27, 0x4EA32, 0x4EA38, 0x4E67C,
        0x4EAF5, 0x4DD45, 0x4DC72, 0x4DC8D, 0x6F624, 0x5D9A2, 0x5DC86, 0x5DC8B, 0x5DC81, 0xDE191,
        0x583AE, 0xAD33, 0x3BC0B, 0x9C70, 0x3BB57, 0x4D803, 0x4D822, 0xFF7FF, 0xEF30C, 0xFF937,
        0xB8D8, 0xB88B, 0x4E9F8, 0x4850A, 0x48567, 0x6F553, 0x6F55C, 0x6F586, 0x6F594]
# Pointer tables: (address, entry size, count).
tables = [(0x5E000, 3, 512), (0x5E600, 3, 512), (0x5EC00, 2, 512), (0x84D0, 3, 86),
          (0x59000, 3, 45), (0xEF600, 3, 512), (0xFF600, 3, 128), (0xEFD50, 3, 16),
          (0xB992, 1, 150), (0x5D766, 3, 6), (0xCAD58, 2, 13), (0xC93C1, 2, 7)]
def get24(o):
  return d[o] | d[o + 1] << 8 | d[o + 2] << 16 if o is not None and o + 2 < len(d) else 0
rnd = random.Random(seed * 7919)
for m in range(n):
  b = bytearray(d)
  for _ in range(rnd.choice((1, 1, 2, 3))):
    k = rnd.random()
    if k < 0.3:
      o = off(rnd.choice(flags) + rnd.randrange(0, 5))
    elif k < 0.5:
      o = off(rnd.choice(ptrs) + rnd.randrange(0, 3))
    elif k < 0.7:
      a, sz, cnt = rnd.choice(tables)
      o = off(a + rnd.randrange(cnt) * sz + rnd.randrange(sz))
    else:  # inside the data a pointer points to (level data, RATS tags, exanim, ...)
      a, sz, cnt = rnd.choice(tables + [(p, 3, 1) for p in ptrs])
      t = get24(off(a + rnd.randrange(cnt) * sz)) if sz == 3 else 0
      o = off(t + rnd.randrange(-8, 64)) if t & 0x8000 else None
    if o is not None and o < len(b):
      b[o] = rnd.choice((rnd.randrange(256), b[o] ^ 1, b[o] ^ 0x80, 0xff, 0x00, 0x22, 0x5c, 0xea))
  open('%s-%03d.sfc' % (out, m), 'wb').write(bytes(b))
PY
done
export -f py c ref
export W BIN ROOT
# Each mutant: "same", "refused" or a failure line; run in parallel.
ls "$W"/mut/*.sfc | xargs -P "$(nproc)" -I{} bash -c '
  m={}; o="${m%.sfc}"
  if ref "$m" "$o.py"; then pr=0; else pr=1; fi
  if c "$m" "$o.c.dat"; then cr=0; else cr=$?; fi
  if c "$m" "$o.l.dat" --lenient; then lr=0; else lr=$?; fi
  if [ "$cr" -gt 1 ]; then echo "crash $(basename "$m") (exit $cr: $(grep -m1 -E "ERROR|runtime error" "$o.c.dat.log"))"
  elif [ "$lr" -gt 1 ]; then echo "crash $(basename "$m") lenient (exit $lr)"
  elif [ "$cr" = 0 ] && ! grep -q "levels left out" "$o.c.dat.log" && ! grep -q "fell back" "$o.l.dat.log" &&
       ! python3 -I "$ROOT/tools/assets-compile/dat-diff.py" "$o.c.dat" "$o.l.dat" --lm-newer > /dev/null; then
    echo "differ $(basename "$m") lenient file"
  elif [ "$pr" != "$cr" ]; then echo "differ $(basename "$m") python $pr, C $cr ($(head -n1 "$o.c.dat.log"))"
  elif [ "$pr" = 0 ]; then
    if cmp -s "$o.py.dat" "$o.c.dat"; then echo "same lenient=$lr"; rm -f "$m"; else echo "differ $(basename "$m") outputs"; fi
  else echo "refused lenient=$lr"; rm -f "$m"; fi
  rm -f "$o.c.dat" "$o.py.dat" "$o.l.dat"' > "$W/mut/results.txt"
same=$(grep -c '^same' "$W/mut/results.txt" || true)
refused=$(grep -c '^refused' "$W/mut/results.txt" || true)
if grep -E '^(crash|differ)' "$W/mut/results.txt"; then
  bad "mutants (the failing ones kept in $W/mut)"
fi
lenient_ok=$(grep -c 'lenient=0' "$W/mut/results.txt" || true)
echo "mutants: $same written the same, $refused refused by both; lenient mode: $lenient_ok converted, none crashed"
# Lunar Magic's LZ3 graphics (lenient mode; restool.py can't read them): a test ROM made
# from the USA ROM, and mutants of its LZ3 data against a reference decoder.
rm -rf "$W/lz3"
python3 "$ROOT/tools/assets-compile/lz3-check.py" "$BIN" "$USA" "$W/lz3" "$((MUTANTS * 5))" || bad "LZ3 (files kept in $W/lz3)"
find "$W/ref" -name '*.dat' -mmin +1440 -delete 2> /dev/null || true  # old mutant references
if [ "$fail" = 0 ]; then echo "assets-check: OK"; else echo "assets-check: FAILED"; exit 1; fi
