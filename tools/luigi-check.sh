#!/usr/bin/env bash
# The console's Luigi extractor (src/platform/3ds/luigi_extract.c) against assets/extract_luigi.py:
#   - SHA-1 (src/platform/3ds/sha1.c) == sha1sum, on lengths around the block size
#   - each All-Stars ROM in roms/ (Europe, USA): same luigi_assets.dat, byte for byte,
#     also with a 512-byte copier header
#   - the SMW ROM and a cut-short All-Stars ROM: refused, no crash
#   - MUTANTS (default 40) copies of each All-Stars ROM with random bytes changed in and
#     around the code the extractor matches: both refuse it, or both write the same file
# The C side is built with AddressSanitizer and UBSan, so a bad read stops the check.
#   tools/luigi-check.sh         (~1 min with the two ROMs)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
MAIN="$ROOT"
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
W="$ROOT/.tools/luigi-check"
rm -rf "$W"
mkdir -p "$W"
BIN="$W/luigi_extract"
SRC=("$ROOT/src/platform/3ds/luigi_extract.c" "$ROOT/src/platform/3ds/sha1.c" "$ROOT/tools/luigi/luigi_extract_cli.c")
CFLAGS=(-std=gnu11 -O1 -g -Wall -Wextra -Werror)
# Without the sanitizer runtimes installed: UBSan in trap mode (needs no runtime).
cc "${CFLAGS[@]}" -fsanitize=address,undefined -fno-sanitize-recover=all -o "$BIN" "${SRC[@]}" 2> /dev/null ||
  cc "${CFLAGS[@]}" -fsanitize=undefined -fsanitize-trap=all -fstack-protector-strong -o "$BIN" "${SRC[@]}"
fail=0
bad() { echo "FAIL: $*"; fail=1; }

# SHA-1
for n in 0 1 3 55 56 57 63 64 65 119 120 127 128 1000 100000; do
  head -c "$n" /dev/urandom > "$W/s"
  [ "$("$BIN" --sha1 "$W/s")" = "$(sha1sum < "$W/s" | cut -c1-40)" ] || bad "SHA-1 of $n bytes"
done
echo "SHA-1: 15 lengths match sha1sum"

mapfile -t ROMS < <(python3 -I - "$MAIN/roms" <<'PY'
import hashlib, os, sys
want = {'be560f0a8de05e432b34be768198ef3defb13cb6', 'd245e41a2b590f7d63666b0772cbddfb26f254a2'}
d = sys.argv[1]
for n in sorted(os.listdir(d)) if os.path.isdir(d) else []:
    p = os.path.join(d, n)
    if os.path.isfile(p) and os.path.getsize(p) < 16 << 20:
        b = open(p, 'rb').read()
        if hashlib.sha1(b[512:] if len(b) % 1024 == 512 else b).hexdigest() in want:
            print(p)
PY
)
[ "${#ROMS[@]}" -gt 0 ] || { echo "no All-Stars + SMW ROM in $MAIN/roms/: nothing to compare"; exit 1; }

py() { python3 -I "$ROOT/assets/extract_luigi.py" --rom "$1" -o "$2" > "$W/py.log" 2>&1; }
c() { "$BIN" "$1" "$2" > "$W/c.log" 2>&1; }

i=0
for rom in "${ROMS[@]}"; do
  i=$((i + 1))
  py "$rom" "$W/py$i.dat" || bad "extract_luigi.py on $rom"
  c "$rom" "$W/c$i.dat" || { cat "$W/c.log"; bad "C on $rom"; }
  if cmp -s "$W/py$i.dat" "$W/c$i.dat"; then
    echo "same: $(basename "$rom") ($(sed -n 1p "$W/c.log"), $(stat -c %s "$W/c$i.dat") bytes)"
  else
    bad "outputs differ for $rom"
  fi
  { head -c 512 /dev/zero; cat "$rom"; } > "$W/hdr.sfc"
  { c "$W/hdr.sfc" "$W/h$i.dat" && cmp -s "$W/py$i.dat" "$W/h$i.dat"; } || bad "with a copier header: $rom"
  head -c 2000000 "$rom" > "$W/short.sfc"
  if c "$W/short.sfc" "$W/x.dat"; then bad "a cut-short ROM was accepted"; fi
done
echo "copier header: same output; cut-short ROM: refused ($(sed -n 2p "$W/c.log"))"
SMW="$("$ROOT/tools/make-data.sh" --find-rom)"
if [ -n "$SMW" ]; then
  if c "$SMW" "$W/x.dat"; then bad "the SMW ROM was accepted"; else echo "SMW ROM: refused ($(sed -n 2p "$W/c.log"))"; fi
fi

# Mutants: random bytes changed near the code the extractor matches (and a few anywhere),
# so some still extract and some are refused.
MUTANTS="${MUTANTS:-40}"
same=0 refused=0 i=0
for rom in "${ROMS[@]}"; do
  i=$((i + 1))
  for ((m = 0; m < MUTANTS; m++)); do
    python3 -I - "$rom" "$W/m.sfc" "$i$m" <<'PY'
import random, re, sys
d = bytearray(open(sys.argv[1], 'rb').read())
rnd = random.Random(int(sys.argv[3]))
# The signatures extract_luigi.py matches: the upload routine (both layouts), the
# Peach-kiss code, the GFX32 loader and the decompressor's copy command.
spots = [m.start() for p in (rb'\xc2\x20\xad\xb3\x0d\x29\xff\x00\xf0', rb'\x8d\x22\x43\xa0.\x8c\x24\x43',
                             rb'\xad\xb3\x0d\xf0.\xb9\x01\x03', rb'\xc2\x10\xa0..\x84\x8a\xa9',
                             rb'\x20..\xeb\x20')
         for m in re.finditer(p, d, re.DOTALL)]
for _ in range(rnd.choice((1, 2, 3, 6))):
    o = rnd.choice(spots) + rnd.randrange(-2, 40) if rnd.random() < 0.9 else rnd.randrange(len(d))
    if 0 <= o < len(d):
        d[o] = rnd.choice((rnd.randrange(256), d[o] ^ 1, 0xff, 0x3a, 0x20, 0xeb))
open(sys.argv[2], 'wb').write(d)
PY
    if py "$W/m.sfc" "$W/mp.dat"; then pr=0; else pr=1; fi
    if c "$W/m.sfc" "$W/mc.dat"; then cr=0; else cr=$?; fi
    if [ "$cr" -gt 1 ]; then
      cat "$W/c.log"; bad "mutant $i/$m: the C side crashed"; cp "$W/m.sfc" "$W/mutant-$i-$m.sfc"
    elif [ "$pr" != "$cr" ]; then
      bad "mutant $i/$m: python exit $pr, C exit $cr ($(tail -n 1 "$W/py.log") / $(tail -n 1 "$W/c.log"))"
      cp "$W/m.sfc" "$W/mutant-$i-$m.sfc"
    elif [ "$pr" = 0 ]; then
      if cmp -s "$W/mp.dat" "$W/mc.dat"; then same=$((same + 1)); else
        bad "mutant $i/$m: outputs differ"; cp "$W/m.sfc" "$W/mutant-$i-$m.sfc"; fi
    else
      refused=$((refused + 1))
    fi
  done
done
echo "mutants: $same written the same, $refused refused by both"
rm -f "$W/m.sfc" "$W/hdr.sfc" "$W/short.sfc" "$W/s"
if [ "$fail" = 0 ]; then echo "luigi-check: OK"; else echo "luigi-check: FAILED (failing mutants kept in $W)"; exit 1; fi
