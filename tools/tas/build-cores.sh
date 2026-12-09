#!/usr/bin/env bash
# The reference emulators of "TAS verified" (the hack survey notes) that aren't on the libretro
# buildbot as they were when the movies were made, built from their projects' own sources
# into <main>/.tools/tas-cores/ (never committed, like the cores downloaded from the buildbot).
#
#   bsnes_v085_compat   lsnes's core: bsnes v085, compatibility profile (the movies' "bsnes
#                       v085 (Compatibility core)"). libretro's C++98 port of v085
#                       (github.com/libretro/bsnes-libretro-cplusplus98, the one source of v085
#                       still published) built with PROFILE=compatibility, plus what lsnes adds
#                       (its bsnes-patches/v085, repo.or.cz/lsnes.git): 0008 (power-on state of
#                       variables bsnes left uninitialized) and 0014 (lsnes's "alttimings" poll
#                       timings, here switched by the environment: BSNES_ALT_POLL_TIMINGS=1,
#                       tas_libretro --env). bsnes's config.random is false in this port, as
#                       lsnes's default (its "radominit" setting off). And two local changes: the
#                       C++98 tree names the SMP core's file smp_core.cpp (0008's hunk for
#                       core.cpp goes there), and its libretro glue passes pad bits 12-15 (lsnes's
#                       16-button gamepads, used by 3989M's code-writing pads).
#
#   snes9x-143-v17      Snes9x 1.43 rerecording v17 (github.com/TASEmulators/snes9x-rr, tag
#                       snes9x-143-v17: the "Snes9x 1.43 v17" of the .smv movies), its C CPU and
#                       SPC700 cores with the Win32 build's defines, as a libretro core
#                       (tools/tas/snes9x143/libretro.cpp: the SMV's sync settings as core
#                       options) and a headless SMV player (snes9x143/driver.cpp, `s9x143`: 1.43's
#                       own movie code, to check the libretro core against). Two 64-bit fixes,
#                       no emulation change: the renderer's tile offsets signed (they go
#                       negative), and the ZSNES SuperFX snapshot block behind its #ifdef.
#   bizhawk_libsnes_v087  BizHawk's libsnes (its bsnes v087 fork: the "BSNES" core of BizHawk
#                       1.x-2.6, github.com/TASEmulators/BizHawk waterbox/libsnes) and
#   bizhawk_bsnes115_291  BizHawk 2.9.1's bsnescore ("BSNESv115+"), each with a libretro shim
#                       (tools/tas/bizhawk/: what BizHawk's LibsnesCore / BsnesCore do: init
#                       settings, ports, power, one frame per run; settings from the environment:
#                       BIZ_RANDOM, BIZ_PORT1/2; BSNES_ENTROPY, BSNES_LEFT/RIGHT, BSNES_HOTFIXES,
#                       BSNES_FAST_PPU/DSP/COPROC). libco from the v085 source tree.
#
# usage: tools/tas/build-cores.sh [v085|snes9x143|bizhawk]   (needs git, g++, make; ~1-5 min each)
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
MAIN="$(cd "$ROOT" && cd "$(git rev-parse --git-common-dir)/.." && pwd)"
CORES="$MAIN/.tools/tas-cores"
SRC="$CORES/src"
mkdir -p "$SRC"
V085=baec09aa4796b7575aba1c1ae7335f493c2216af   # libretro/bsnes-libretro-cplusplus98
LSNES=980f198aebc53e2fbf315cbc977a0eabc0ae7105  # lsnes (its bsnes-patches/v085)
BIZ_LIBSNES=beffd7807f71d9ac88af1ce429e1ebf76b1a57b6  # BizHawk (waterbox/libsnes; bsnescore from tag 2.9.1)

if [ ! -d "$SRC/bsnes-libretro-cplusplus98" ]; then
  git clone -q https://github.com/libretro/bsnes-libretro-cplusplus98.git "$SRC/bsnes-libretro-cplusplus98"
fi
git -C "$SRC/bsnes-libretro-cplusplus98" checkout -q "$V085"
if [ ! -d "$SRC/lsnes" ]; then
  git clone -q https://repo.or.cz/lsnes.git "$SRC/lsnes"
fi
git -C "$SRC/lsnes" checkout -q "$LSNES" 2>/dev/null || echo "note: lsnes $LSNES not in the clone; using its HEAD"

WHAT="${1:-all}"
if [ "$WHAT" = all ] || [ "$WHAT" = v085 ]; then
B="$SRC/v085-compat"
rm -rf "$B"
cp -r "$SRC/bsnes-libretro-cplusplus98" "$B"
cd "$B"
P="$SRC/lsnes/bsnes-patches/v085"
git apply -q "$P"/0008-Fix-uninitialized-variables.patch --exclude=snes/smp/core/core.cpp
git apply -q "$P"/0014-Support-alternate-more-accurate-poll-timings.patch --exclude=snes/snes.hpp
python3 - <<'EOF'
import re
p = 'snes/smp/core/smp_core.cpp'   # 0008's SMPcore::powercycle (core.cpp in v085's own tree)
s = open(p).read()
i = s.rstrip().rfind('}')
s = s[:i] + '''void SMPcore::powercycle()
{
  opcode = 0;
  dp.w = 0;
  sp.w = 0;
  rd.w = 0;
  wr.w = 0;
  bit.w = 0;
  ya.w = 0;
}

}
'''
open(p, 'w').write(s)
p = 'snes/config/config.cpp'
s = open(p).read()
s = s.replace('  cpu.alt_poll_timings = false;',
              '  cpu.alt_poll_timings = getenv("BSNES_ALT_POLL_TIMINGS") && *getenv("BSNES_ALT_POLL_TIMINGS") == \'1\';  // lsnes "alttimings" (tools/tas)')
open(p, 'w').write(s)
p = 'snes/libretro/libretro.cpp'
s = open(p).read()
s = s.replace('    if(id > 11) return 0;', '    if(id > 15) return 0;  // (was 11) lsnes gamepad16: bits 12-15 (tools/tas)')
open(p, 'w').write(s)
EOF
grep -q 'BSNES_ALT_POLL_TIMINGS' snes/config/config.cpp
grep -q 'id > 15' snes/libretro/libretro.cpp
make -j"$(nproc)" PROFILE=compatibility > build.log 2>&1 || { tail -20 build.log; exit 1; }
mkdir -p "$CORES/bsnes_v085_compat"
cp bsnes_cplusplus98_libretro.so "$CORES/bsnes_v085_compat/new.so"
mv "$CORES/bsnes_v085_compat/new.so" "$CORES/bsnes_v085_compat/bsnes_v085_compat_libretro.so"
echo "built $CORES/bsnes_v085_compat/bsnes_v085_compat_libretro.so"
fi

if [ "$WHAT" = all ] || [ "$WHAT" = snes9x143 ]; then
S="$SRC/snes9x-rr"
[ -d "$S" ] || git clone -q https://github.com/TASEmulators/snes9x-rr.git "$S"
git -C "$S" checkout -q -f snes9x-143-v17
python3 - "$S" <<'EOF'
import re, sys
S = sys.argv[1]
for f in ('tile.cpp', 'gfx.cpp', 'gfx.h'):  # negative offsets in an unsigned 32-bit: a crash on 64-bit
  p = S + '/' + f
  s = open(p, newline='').read()
  open(p, 'w', newline='').write(re.sub(r'\buint32 Offset\b', 'int32 Offset', s))
p = S + '/snapshot.cpp'  # the ZSNES SuperFX block: behind its #ifdef (not built)
s = open(p, newline='').read()
if '#ifdef ZSNES_FX\r\n\t\tif(local_zsuperfx)' not in s and '#ifdef ZSNES_FX\n\t\tif(local_zsuperfx)' not in s:
  i = s.index('if(local_zsuperfx)')
  i = s.rindex('\n', 0, i) + 1
  j = s.index('}', i) + 1
  j = s.index('\n', j) + 1
  nl = '\r\n' if '\r\n' in s else '\n'
  s = s[:i] + '#ifdef ZSNES_FX' + nl + s[i:j] + '#endif' + nl + s[j:]
  open(p, 'w', newline='').write(s)
EOF
OUT="$CORES/snes9x-143-v17"
mkdir -p "$OUT/obj"
DEFS="-DSPC700_C -DCPU_SHUTDOWN -DSPC700_SHUTDOWN -DVAR_CYCLES -DCORRECT_VRAM_READS -DJP_FIX -DSDD1_DECOMP -DEXECUTE_SUPERFX_PER_LINE -DNEW_COLOUR_BLENDING -DNOASM -DHAVE_STDINT_H -DPTR_NOT_INT -D_MAX_PATH=4096 -D__linux -DZLIB"
CFL="-fPIC -I$S/win32/zlib -O1 -g -fno-strict-aliasing -fwrapv -w -fpermissive -I$S -I$S/unzip $DEFS"
objs=()
for f in apu c4 c4emu cheats cheats2 clip cpu cpuexec cpuops data dma dsp1 fxemu fxinst gfx globals memmap movie obc1 ppu reader sa1 sa1cpu sdd1 sdd1emu seta seta010 seta011 seta018 snaporig snapshot soundux spc700 spc7110 srtc tile; do
  objs+=("$OUT/obj/$f.o"); g++ $CFL -c "$S/$f.cpp" -o "$OUT/obj/$f.o" &
done
for z in adler32 compress crc32 deflate gzio infback inffast inflate inftrees trees uncompr zutil; do
  objs+=("$OUT/obj/z_$z.o"); gcc -fPIC -O2 -w -c "$S/win32/zlib/$z.c" -o "$OUT/obj/z_$z.o" &
done
wait
g++ $CFL -c "$ROOT/tools/tas/snes9x143/driver.cpp" -o "$OUT/obj/driver.o"
g++ -o "$OUT/s9x143" "${objs[@]}" "$OUT/obj/driver.o"
g++ $CFL -I"$ROOT/tools/tas/snes9x143" -c "$ROOT/tools/tas/snes9x143/libretro.cpp" -o "$OUT/obj/libretro.o"
g++ -shared -o "$OUT/new.so" "${objs[@]}" "$OUT/obj/libretro.o"
mv "$OUT/new.so" "$OUT/snes9x143_libretro.so"
echo "built $OUT/snes9x143_libretro.so $OUT/s9x143"
fi

if [ "$WHAT" = all ] || [ "$WHAT" = bizhawk ]; then
Z="$SRC/bizhawk"
if [ ! -d "$Z" ]; then  # sparse, blobless: only the SNES cores' sources
  git clone -q --filter=blob:none --sparse https://github.com/TASEmulators/BizHawk.git "$Z"
  git -C "$Z" sparse-checkout set waterbox/libsnes waterbox/bsnescore waterbox/emulibc waterbox/libco
fi
git -C "$Z" fetch -q --tags origin 2>/dev/null || true
git -C "$Z" checkout -q "$BIZ_LIBSNES"
Z291="$SRC/bizhawk-2.9.1"
if [ ! -d "$Z291/waterbox/bsnescore" ]; then
  mkdir -p "$Z291"
  git -C "$Z" archive 2.9.1 waterbox/bsnescore waterbox/emulibc waterbox/libco | tar -x -C "$Z291"
fi
for c in libsnes:bizhawk_libsnes_v087:bizhawk_libsnes_libretro.so:"$Z" bsnescore:bizhawk_bsnes115_291:bizhawk_bsnes115_libretro.so:"$Z291"; do
  IFS=: read -r mk dir so biz <<< "$c"
  mkdir -p "$CORES/$dir"
  make -s -C "$CORES/$dir" -f "$ROOT/tools/tas/bizhawk/$mk.mk" -j"$(nproc)" BIZ="$biz" \
    LIBCO="$SRC/bsnes-libretro-cplusplus98/libco" WRAP="$ROOT/tools/tas/bizhawk" > "$CORES/$dir/build.log" 2>&1 || { tail -20 "$CORES/$dir/build.log"; exit 1; }
  echo "built $CORES/$dir/$so"
done
fi
