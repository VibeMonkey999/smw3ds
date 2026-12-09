#!/usr/bin/env bash
# Builds the tools of the ROM hack survey (the hack survey notes) into .tools/hack-survey/:
#   runner         the headless PC runner (tools/ppu-check/ppu_check.c) with the 3DS build's
#                  game flags (src/platform/3ds/Makefile), so a hack plays as on the console
#                  (upstream's renderer: the fast one draws the same, tools/ppu-check.sh)
#   assets_compile the console's converter (src/platform/3ds/assets_compile.c), --lenient
set -euo pipefail
ROOT="$(cd "$(dirname "$0")/../.." && pwd)"
OUT="${OUT:-$ROOT/.tools/hack-survey}"  # (OUT=...: another build, e.g. tools/cpu-decode/check.sh)
mkdir -p "$OUT/obj"
SRCS=()
for f in "$ROOT"/src/*.c "$ROOT"/src/snes/*.c "$ROOT"/smb1/*.c "$ROOT"/smbll/*.c; do
  case "$(basename "$f")" in main.c|config.c|opengl.c|glsl_shader.c) continue ;; esac
  SRCS+=("$f")
done
# The 3DS Makefile's game-logic flags (not its front-end hooks SMW_LOAD_MESSAGE_HOOK and
# SMW_LAG_FRAMES_HOOK, nor widescreen: the survey looks at the ORIGINAL display mode).
GAME_FLAGS=(-DSMW_SPECIAL_WORLD_LOOK_OPTION
            -DSMW_LUIGI -DSMW_LM_NEWER -DSMW_LM_OLD -DSMW_GLITCH_FIDELITY -DSMW_FIX_UPSTREAM_BUGS
            -DSMW_SPC_PLAYER_TOLERANT -DSMW_AMK -DSMW_UBERASM -DSMW_LM_HARDENING -DPPU_MODE3 ${EXTRA_FLAGS:-})
CFLAGS=(-O2 -g -fno-strict-aliasing -w -DPPU_PIXEL_RGBA8 -DRTL_APU_QUEUE_LOCK "${GAME_FLAGS[@]}"
        -I"$ROOT" -I"$ROOT/src" -I"$ROOT/src/platform/3ds" -I"$ROOT/src/platform/3ds/include")
stamp="$OUT/obj/flags.$(echo "${CFLAGS[*]}" | md5sum | cut -c1-12)"
[ -f "$stamp" ] || rm -f "$OUT"/obj/*
touch "$stamp"
objs=()
for f in "${SRCS[@]}" "$ROOT/tools/ppu-check/ppu_check.c"; do
  o="$OUT/obj/$(basename "${f%.c}").o"
  if [ ! -f "$o" ] || [ "$f" -nt "$o" ] || [ -n "$(find "$ROOT/src" -name '*.h' -newer "$o" -print -quit)" ]; then
    cc -c "${CFLAGS[@]}" "$f" -o "$o" &
  fi
  objs+=("$o")
done
wait
cc -o "$OUT/runner" "${objs[@]}" -lm -lpthread
cc -O2 -g -w -I"$ROOT" -I"$ROOT/src" -o "$OUT/assets_compile" "$ROOT/src/platform/3ds/assets_compile.c" \
  "$ROOT/tools/assets-compile/assets_compile_cli.c"
echo "built $OUT/runner $OUT/assets_compile"
