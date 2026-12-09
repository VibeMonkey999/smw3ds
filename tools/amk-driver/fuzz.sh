#!/usr/bin/env bash
# The C AddmusicK driver against the SPC700 on made-up input (PC; drv_fuzz.c):
#
#   SNAP=.tools/amk-driver-fuzz/snaps tools/amk-driver/verify.sh HACK...   (snapshots first)
#   tools/amk-driver/fuzz.sh [SEED [ITERATIONS [BLOCKS]]]                     (~1 min per 1000)
#
# Each iteration: a snapshot (the APU while an AMK hack plays, every 1500 ticks of a
# verify.sh run with SNAP=DIR), made-up track data in 1-4 channels and random port input,
# BLOCKS audio blocks (default 30) in verify mode. Prints the differences and a summary
# line. SNAPS=DIR (default .tools/amk-driver-fuzz/snaps), JOBS=N parallel seeds (SEED,
# SEED+1, ...). The snapshots hold the hacks' data: never commit them.
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="$ROOT/.tools/amk-driver-fuzz"
SNAPS="${SNAPS:-$OUT/snaps}"
SEED="${1:-1}" ITER="${2:-500}" BLOCKS="${3:-30}" JOBS="${JOBS:-1}"
mkdir -p "$OUT/obj"
CF=(-O2 -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK -DSMW_AMK -DDSP_VOICE_GAIN
    -DSMW_SPC_PLAYER_TOLERANT -DSMW_FIX_UPSTREAM_BUGS -DSMW_UBERASM -DSMW_LM_NEWER -DSMW_LM_OLD
    -DSMW_LM_HARDENING -DDSP_FAST -DAMK_DRIVER_VERIFY
    -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
objs=()
newest_h="$(ls -t "$ROOT"/src/*.h "$ROOT"/src/snes/*.h | head -1)"
for f in "$ROOT"/src/smw_amk_driver.c "$ROOT"/src/smw_amk_drv_*.c "$ROOT"/src/snes/apu.c "$ROOT"/src/snes/spc.c \
         "$ROOT"/src/snes/dsp.c "$ROOT/tools/amk-driver/drv_fuzz.c"; do
  o="$OUT/obj/$(basename "${f%.c}").o"
  objs+=("$o")
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ "$newest_h" -nt "$o" ]; then
    cc -c "${CF[@]}" "$f" -o "$o" &
  fi
done
wait
cc -o "$OUT/drv_fuzz" "${objs[@]}" -lm
shopt -s nullglob
snaps=("$SNAPS"/*.snap)
[ ${#snaps[@]} -gt 0 ] || { echo "no snapshots in $SNAPS (SNAP=$SNAPS tools/amk-driver/verify.sh HACK... makes them)"; exit 1; }
for j in $(seq 0 $((JOBS - 1))); do
  AMK_VERIFY_DUMP="${AMK_VERIFY_DUMP:+$AMK_VERIFY_DUMP-$((SEED + j))}"   "$OUT/drv_fuzz" $((SEED + j)) "$ITER" "$BLOCKS" "${snaps[@]}" > "$OUT/log-$((SEED + j)).txt" 2>&1 &
done
wait || true
for j in $(seq 0 $((JOBS - 1))); do
  l="$OUT/log-$((SEED + j)).txt"
  echo "seed $((SEED + j)): $(tail -1 "$l")"
  grep -v '^drv_fuzz: [0-9]* iterations' "$l" | grep -v 'to the SPC700' | head -"${SHOW:-8}" | sed 's/^/    /' || true
  grep -h 'to the SPC700' "$l" | sed 's/.*to the SPC700: /    (to the SPC700: /; s/$/)/' | sort -u || true
done
