#!/usr/bin/env bash
# Automated test of the 3DS build in the Azahar emulator, headless (no window).
#
#   tools/emu-test.sh [SCENARIO] [new|old]     (default: play, New 3DS)
#   tools/emu-test.sh help                     every scenario, one line each
#
# Scenarios: one file each in tools/emu/scenarios/ (the input script and what it needs:
# build flags, settings). The common ones:
#   boot   run 10 s to the title screen
#   play   overworld → Yoshi's Island 1, switch display mode (menu): the smoke test
#   menu   every bottom-screen menu page, save states from the touch screen and hotkeys
#   stats  play on Old 3DS settings with the menu on its debug page (frame times)
# A new scenario is a new file there (copy one): no edit of this script, so branches that
# add scenarios at the same time don't collide.
#
# Fast start: the frame numbers in the scenarios count from power-on, through the title
# screen, file select and the ~35 s intro message (about 2,430 frames). Instead, a run
# loads a save state made at that point and skips straight there (tools/emu/fast_start.py
# shifts the script); the state is made once (one intro) and kept in the main checkout's
# .tools/emu-states/, per player choice and per version of the files that decide the
# state's format. Each fast run checks that the state loaded (a screenshot against the one
# taken when it was made, top or bottom screen: 3D changes only the top) and falls back to
# the full intro if not. SHOTS=... ends a run at its last screenshot. The full intro is used
# by FULL_INTRO=1, KEEP_SAVES=1, COMPARE=1, TEST_OW=..., and scenarios that need it
# (boot, continue, submap).
#
# PLAYER=luigi (default in the luigi scenarios) or PLAYER=2p picks LUIGI GAME or 2 PLAYER
#   GAME on the player screen instead of MARIO GAME, in any scenario (e.g. PLAYER=luigi
#   CREDITS=cinema tools/emu-test.sh credits: the ending with Luigi).
# Each run starts with no save file unless KEEP_SAVES=1, and with default settings
# (no smw.ini) unless SMW_INI="..." gives the file's contents. Exception: the display
# mode is ORIGINAL (the game's default is WIDESCREEN) unless the ini or the scenario sets
# one; MODE=widescreen (or stretched, original) runs any scenario in that mode, MODE= in
# the game's default. The play scenario runs in the game's default.
# PROFILE=1 uses a profiling build that shows per-stage PPU timings.
# COMPARE=1 uses a build that checks the GPU renderer against the CPU one every second
#   (images in .tools/emu-run/save/Azahar/sdmc/3ds/smw3ds/compare/, view with
#   tools/emu/compare_view.py). COMPARE_EVERY=N compares every Nth frame instead of 20th;
#   use 90 to get past the title screen (comparisons stall the game).
# TEST_LEVEL=0x009 uses a build where Yoshi's Island 1/2 on the overworld enter that level
#   instead (level number as in Lunar Magic), so "play" tests any level (0x009 = Donut
#   Plains 2, 0x004 = Donut Plains Ghost House). Sublevels work too (0x1F6 = Iggy's mode 7
#   boss room; see test_level.h). Combines with COMPARE=1 and PROFILE=1.
# TEST_STEREO=left|right|off: 3D with the slider up, the top screen showing that eye
#   (compare runs of both eyes; the core's own 3D output modes don't fit this harness).
# CIA=1 runs the .cia's program (src/platform/3ds/build/smw3ds.cxi, the same file the
#   .cia wraps; the emulator core can't install a .cia) instead of the .3dsx.
# EMBEDDED=1 builds the game data (dist/romfs/) into the .3dsx/.cxi, as tools/stage-sd.sh --with-rom
#   does, and puts no data files on the virtual SD card: tests that path (also CIA=1).
#   Luigi's All-Stars look is then inside too if it exists (LUIGI_ASSETS=0 doesn't apply).
# ASSETS=romfree runs the ROM-free build (tools/stage-sd.sh, the default): no RomFS, the
#   original icon and banner, your ROM as smw.sfc on the virtual SD card and nothing else:
#   the game converts it at start (assets_rom.c). Always the full intro (the fast start's
#   state already holds the data). ASSETS=bps is the same (the patch it tested is gone).
# EMU_OPTS="-o key=value ..." passes extra emulator options, e.g.
#   EMU_OPTS="-o citra_cpu_clock_percentage=50"  (a slower CPU, to test frame skipping)
# EMU_DRY_RUN=1 prints the build, settings and emulator arguments instead of running.
#
# The host runs at most EMU_SLOTS emulators at once, over all checkouts and worktrees
# (default: one per 6 cores; each uses ~5-6 cores): a run waits for a free slot instead
# of slowing every other run down.
#
# Output in .tools/emu-run/out/: screenshots (frame_NNNNN.png, both screens, numbered by
# emulator frame), sheet.png (all screenshots in one image), audio.wav, and log.txt.
#
# Emulator timing is NOT hardware timing: the frame-time numbers are only a rough hint.
#
# Requires: cc, python3 with Pillow (for sheet.png), curl + unzip (first run only).
# Makes the game data in dist/romfs/ from the ROMs first if it is missing (tools/make-data.sh).
set -euo pipefail

SCENARIO="${1:-play}"
MODEL="${2:-new}"
ROOT="$(cd "$(dirname "$0")/.." && pwd)"
# The main checkout holds the shared emulator core download (also from a git worktree).
MAIN="$ROOT"  # without git (e.g. a downloaded archive): this folder
gd="$(git -C "$ROOT" rev-parse --path-format=absolute --git-common-dir 2>/dev/null)" && MAIN="$(cd "$gd/.." && pwd)"
SCENARIOS="$ROOT/tools/emu/scenarios"
if [ "$SCENARIO" = help ]; then
  for f in "$SCENARIOS"/*.sh; do sed -n '2s/^# //p' "$f"; done
  exit 0
fi
[ -f "$SCENARIOS/$SCENARIO.sh" ] || { echo "unknown scenario $SCENARIO (tools/emu-test.sh help)" >&2; exit 2; }
TOOLS="$ROOT/.tools"
CORE_VERSION=2126.2
CORE="$MAIN/.tools/azahar-libretro/azahar_libretro.so"
HARNESS="$TOOLS/retro_harness"
RUN="${EMU_RUN_DIR:-$TOOLS/emu-run}"  # EMU_RUN_DIR: another folder, for parallel runs
SD="$RUN/save/Azahar/sdmc"
OUT="$RUN/out"

# The scenario: sets what it needs below (SCEN_*) and defines scenario_args (the input
# script, ARGS) and optionally scenario_after (run at the end).
SCEN_NAME=""          # build name, for builds the Makefile names differently (TEST_EXIT)
SCEN_BUILD_ARGS=()    # extra build flags
SCEN_INI=""           # smw.ini contents unless SMW_INI is given
SCEN_MODE=original    # DISPLAY mode when the ini has no Mode (empty: the game's default)
SCEN_SHEET_FULL=0     # 1: contact sheet with both screens at full size
SCEN_FULL_INTRO=0     # 1: never the fast start
USER_SHOTS="${SHOTS:-}"  # before the scenario: some use a SHOTS variable of their own
# shellcheck source=/dev/null
. "$SCENARIOS/$SCENARIO.sh"

NAME=smw3ds
BUILD_ARGS=()
if [ "${PROFILE:-0}" = 1 ]; then  # per-stage PPU timings on the bottom screen
  NAME=smw3ds-profile
  BUILD_ARGS=(PROFILE=1)
elif [ "${COMPARE:-0}" = 1 ]; then  # GPU vs CPU renderer comparison (images in compare/)
  NAME=smw3ds-compare
  BUILD_ARGS=(COMPARE=1)
  # COMPARE_EVERY=N: compare every Nth GPU frame (default 20). Each comparison stalls the
  # game, so with frequent ones the scripted input falls behind and never leaves the
  # title screen; 90 reaches the levels.
  if [ -n "${COMPARE_EVERY:-}" ]; then BUILD_ARGS+=(COMPARE_EVERY="$COMPARE_EVERY"); fi
  # COMPARE_FROM=a COMPARE_TO=b: compare only in game frames a..b (e.g. 2950-3600 for a
  # TEST_LEVEL room), so the run gets there at full speed first.
  if [ -n "${COMPARE_FROM:-}" ]; then
    BUILD_ARGS+=(COMPARE_FROM="$COMPARE_FROM" COMPARE_TO="${COMPARE_TO:-999999}")
  fi
fi
if [ -n "$SCEN_NAME" ]; then  # TEST_EXIT builds: their own name, whatever else is set
  NAME="$SCEN_NAME"
elif [ -n "${TEST_LEVEL:-}" ]; then  # YI1/YI2 enter TEST_LEVEL
  NAME="$NAME-testlevel-$TEST_LEVEL"
  BUILD_ARGS+=(TEST_LEVEL="$TEST_LEVEL")
fi
BUILD_ARGS+=("${SCEN_BUILD_ARGS[@]}")
# TEST_POWERUP=N: Mario always has power-up N inside levels (2 = cape). Same file names as
# without it: the Makefile rebuilds when the flags change.
[ -n "${TEST_POWERUP:-}" ] && BUILD_ARGS+=(TEST_POWERUP="$TEST_POWERUP")
# TEST_STEREO=left|right|off: 3D as with the slider all the way up, the top screen showing
# that eye (the emulator core's own 3D output doesn't fit this harness). Same file names;
# with NO_BUILD=1, runs of both eyes can share one TEST_STEREO build (EMU_RUN_DIR).
[ -n "${TEST_STEREO:-}" ] && BUILD_ARGS+=(TEST_STEREO=1)
# TEST_OW=0x15: the overworld starts on the main map at that translevel (Donut Plains 1).
# Same file names as without it (rebuilds when the flags change).
[ -n "${TEST_OW:-}" ] && BUILD_ARGS+=(TEST_OW="$TEST_OW")
GAME="$ROOT/src/platform/3ds/$NAME.3dsx"
if [ "${CIA:-0}" = 1 ]; then
  [ "${#BUILD_ARGS[@]}" = 0 ] || { echo "CIA=1 needs a plain build (no PROFILE/COMPARE/TEST_...)" >&2; exit 1; }
  GAME="$ROOT/src/platform/3ds/build/smw3ds.cxi"
fi

# 1. Emulator core (Azahar libretro build), pinned version.
if [ ! -f "$CORE" ]; then
  echo "Downloading Azahar $CORE_VERSION libretro core..."
  mkdir -p "$MAIN/.tools/azahar-libretro"
  curl -sSL -o "$MAIN/.tools/azahar-libretro/core.zip" \
    "https://github.com/azahar-emu/azahar/releases/download/$CORE_VERSION/azahar-libretro-linux-x86_64-$CORE_VERSION.zip"
  (cd "$MAIN/.tools/azahar-libretro" && unzip -o -q core.zip)
fi

# 2. Headless frontend.
mkdir -p "$TOOLS"
if [ ! -x "$HARNESS" ] || [ "$ROOT/tools/emu/retro_harness.c" -nt "$HARNESS" ]; then
  cc -O2 -Wall -o "$HARNESS" "$ROOT/tools/emu/retro_harness.c" -ldl -lm
fi

# 3. Game build and the virtual SD card.
mkdir -p "$SD/3ds/smw3ds" "$RUN/system" "$OUT"
# The game data from the ROM (a fraction of a second; tools/stage-sd.sh does it too, with
# the banner and a release build, which the emulator doesn't need).
# Luigi's All-Stars look too, if the All-Stars ROM is in roms/.
DATA="$ROOT/dist/romfs"
"$ROOT/tools/make-data.sh" --if-missing
ROMFS_ARG=""
[ "${ASSETS:-dat}" != bps ] || ASSETS=romfree  # (until 1.1.0: the ROM + smw_assets.bps)
if [ "${ASSETS:-dat}" = romfree ]; then
  [ "${EMBEDDED:-0}" != 1 ] || { echo "ASSETS=romfree: not with EMBEDDED=1" >&2; exit 1; }
  export ORIGINAL_ART=1
elif [ "${EMBEDDED:-0}" = 1 ]; then
  [ "${LUIGI_ASSETS:-1}" != 0 ] || { echo "EMBEDDED=1: LUIGI_ASSETS=0 doesn't apply (the data is inside)" >&2; exit 1; }
  ROMFS_ARG="$DATA"
fi
# The sources this run tests (tracked files as they are now, committed or not): a passing
# plain "play" records it, so a later check can skip its own run.
# (None while a merge or rebase has unresolved files: then nothing is recorded.)
TREE="$(git -C "$ROOT" stash create 2>/dev/null | grep -xE '[0-9a-f]{40,64}' || true)"
if git -C "$ROOT" diff --name-only --diff-filter=U 2>/dev/null | grep -q .; then
  TREE=""
else
  TREE="$(git -C "$ROOT" rev-parse -q --verify "${TREE:-HEAD}^{tree}" 2>/dev/null || true)"
fi
# NO_BUILD=1: use the build that's there (e.g. several runs in parallel of one build).
if [ "${NO_BUILD:-0}" != 1 ] && [ -z "${EMU_DRY_RUN:-}" ]; then
  ROMFS="$ROMFS_ARG" "$ROOT/tools/build-3ds.sh" -j"$(nproc)" "${BUILD_ARGS[@]}" > "$RUN/build.log" 2>&1 || { grep -E "error" "$RUN/build.log"; exit 1; }
fi
rm -f "$SD/3ds/smw3ds/smw_assets.dat" "$SD/3ds/smw3ds/luigi_assets.dat" \
  "$SD/3ds/smw3ds/smw_assets.bps" "$SD/3ds/smw3ds/smw.sfc"
if [ "${ASSETS:-dat}" = romfree ]; then
  cp "$("$ROOT/tools/make-data.sh" --find-rom)" "$SD/3ds/smw3ds/smw.sfc"
elif [ -z "$ROMFS_ARG" ]; then
  cp "$DATA/smw_assets.dat" "$SD/3ds/smw3ds/"
fi
# Luigi's All-Stars look (optional): LUIGI_ASSETS=0 runs without it.
LUIGI_DAT="$DATA/luigi_assets.dat"
# GAME page rows above PLAY WITH MENU: PLAYER, LUIGI LOOK if usable, LUIGI ROM.
LUIGI_ROWS=2
if [ "${LUIGI_ASSETS:-1}" != 0 ] && [ -f "$LUIGI_DAT" ]; then
  [ -n "$ROMFS_ARG" ] || [ "${ASSETS:-dat}" = romfree ] || cp "$LUIGI_DAT" "$SD/3ds/smw3ds/"
  LUIGI_ROWS=3
fi
if [ "${ASSETS:-dat}" = romfree ]; then  # a shared build has no luigi_assets.dat inside
  LUIGI_ROWS=2
fi
# libctru's ndspInit wants sdmc:/3ds/dspfirm.cdc. Azahar's HLE audio doesn't run the
# firmware, so an empty placeholder (just the "DSP1" magic) is enough in the emulator.
if [ ! -f "$SD/3ds/dspfirm.cdc" ]; then
  python3 -I -c "import sys; d=bytearray(0x400); d[0x100:0x104]=b'DSP1'; open(sys.argv[1],'wb').write(d)" \
    "$SD/3ds/dspfirm.cdc"
fi
rm -f "$OUT"/*
# Start from a blank save so the input script always sees the same menus.
# KEEP_SAVES=1 keeps the previous run's save (to check that saves load back).
[ "${KEEP_SAVES:-0}" = 1 ] || rm -rf "$SD/3ds/smw3ds/saves"
# Default settings (the menu writes smw.ini), or the scenario's, or SMW_INI's:
# SMW_INI=$'[Sound]\nMusic = 0' starts with those settings instead.
rm -f "$SD/3ds/smw3ds/smw.ini"
INI="${SMW_INI:-$SCEN_INI}"
# The game starts in WIDESCREEN; the scenarios were written for the 256-wide picture, so
# they run in ORIGINAL unless the ini or the scenario says else (see MODE= above).
SCEN_MODE=${MODE-$SCEN_MODE}
if [ -n "$SCEN_MODE" ] && ! grep -qiE '^[[:space:]]*Mode[[:space:]]*=' <<< "$INI"; then
  INI=$'[Display]\nMode = '"$SCEN_MODE"${INI:+$'\n'"$INI"}
fi
[ -n "$INI" ] && printf '%s\n' "$INI" > "$SD/3ds/smw3ds/smw.ini"
# RUN_LEVEL=0x009 with a TEST_LEVEL build: that level instead of the build's (read by the
# game at start), so one build serves every level.
rm -f "$SD/3ds/smw3ds/test_level.txt"
[ -n "${RUN_LEVEL:-}" ] && echo "$RUN_LEVEL" > "$SD/3ds/smw3ds/test_level.txt"
rm -f "$SD/3ds/smw3ds/test_stereo.txt"
[ -n "${TEST_STEREO:-}" ] && echo "$TEST_STEREO" > "$SD/3ds/smw3ds/test_stereo.txt"
# PROFILE=1: the profiling build logs its stage times to profile.txt only if it exists.
rm -f "$SD/3ds/smw3ds/profile.txt"
[ "${PROFILE:-0}" = 1 ] && : > "$SD/3ds/smw3ds/profile.txt"
rm -rf "$SD/3ds/smw3ds/compare"

# 4. Input script (frame numbers are emulator frames at 60 fps, counted from power-on).
ARGS=()
# The intro message can only be closed after ~35 s; then the overworld appears with
# Mario on Yoshi's House, one step left of Yoshi's Island 1.
INTRO=(--press start:420-424 --press a:540-544 --press a:620-624
       --press a:2250-2258 --press a:2330-2338 --press right:2520-2620 --press a:2700-2708)
scenario_args
# SHOTS=... (narrowed screenshots): the run ends at the last one instead of the scenario's
# last frame (e.g. play with SHOTS=3000,3100: 3101 frames, not 3600). Not for scenarios
# that check something at the end (scenario_after).
if [ -n "$USER_SHOTS" ] && ! declare -F scenario_after > /dev/null; then
  last_shot=-1 frames_at=-1
  for ((i = 0; i + 1 < ${#ARGS[@]}; i++)); do
    case "${ARGS[i]}" in
      --frames) frames_at=$((i + 1)) ;;
      --shot) for f in ${ARGS[i + 1]//,/ }; do [ "$f" -gt "$last_shot" ] && last_shot=$f; done ;;
    esac
  done
  if [ "$frames_at" -ge 0 ] && [ "$last_shot" -ge 0 ] && [ $((last_shot + 1)) -lt "${ARGS[frames_at]}" ]; then
    ARGS[frames_at]=$((last_shot + 1))
  fi
fi
# The player screen (cursor on MARIO GAME for a new file; the INTRO's A at 620 picks).
PLAYER="${PLAYER:-$(case "$SCENARIO" in luigi|luigisave) echo luigi ;; *) echo mario ;; esac)}"
case "$PLAYER" in
  mario) PLAYER_ARGS=() ;;
  luigi) PLAYER_ARGS=(--press down:580-582) ;;
  2p) PLAYER_ARGS=(--press down:580-582 --press down:590-592) ;;
  *) echo "PLAYER must be mario, luigi or 2p" >&2; exit 2 ;;
esac
ARGS+=("${PLAYER_ARGS[@]}")
case "$MODEL" in
  new) MODEL_OPT="citra_is_new_3ds=New 3DS" ;;
  old) MODEL_OPT="citra_is_new_3ds=Old 3DS" ;;
  *) echo "model must be new or old" >&2; exit 2 ;;
esac

# Fast start (see the top): the state is saved at SAVE_AT (Mario idle on Yoshi's House,
# the intro message closed) and loaded at LOAD_AT; CHECK_AFTER frames later both runs
# take a screenshot, which must match.
SAVE_AT=2430 LOAD_AT=180 CHECK_AFTER=20
FAST=0
if [ "${FULL_INTRO:-0}" != 1 ] && [ "$SCEN_FULL_INTRO" != 1 ] && [ "${KEEP_SAVES:-0}" != 1 ] &&
   [ "${ASSETS:-dat}" = dat ] &&
   [ "${COMPARE:-0}" != 1 ] && [ -z "${TEST_OW:-}" ] && [[ " ${ARGS[*]} " == *" start:420-424 "* ]]; then
  FAST=1
fi
if [ "$FAST" = 1 ]; then
  # The level a TEST_LEVEL build (or RUN_LEVEL) puts on the map's YI1/YI2 tiles: its hook
  # rewrites them during the intro too, so the saved state has them changed and another
  # level's build can't find them any more (it entered that level instead; 2026-11-19).
  # Each level gets a state of its own; plain builds share one.
  STATE_LEVEL="$(printf '%s\n' "${BUILD_ARGS[@]}" | sed -n 's/^TEST_LEVEL=//p' | tail -n 1)"
  STATE_LEVEL="${RUN_LEVEL:-$STATE_LEVEL}"
  STATE_KEY="$( { echo "$SAVE_AT $CHECK_AFTER $PLAYER $((LUIGI_ROWS - 1)) ${INTRO[*]:0:10} level=$STATE_LEVEL"
                  cd "$ROOT" && cat src/snes/*.[ch] src/common_rtl.[ch] src/smw_rtl.[ch] \
                    src/smw_spc_player.c src/platform/3ds/states_3ds.c src/platform/3ds/Makefile \
                    tools/emu/fast_start.py; } | sha1sum | cut -c1-16)"
  STATE_DIR="$MAIN/.tools/emu-states/$STATE_KEY"
  mapfile -t FAST_ARGS < <(python3 -I "$ROOT/tools/emu/fast_start.py" "$SAVE_AT" "$LOAD_AT" "${ARGS[@]}")
  CHECK_FRAME=$((LOAD_AT + CHECK_AFTER))
  if [ "$MODEL" = old ]; then  # Old 3DS hotkey: SELECT+L (held SELECT, then L)
    FAST_ARGS+=(--press select:$((LOAD_AT - 4))-$((LOAD_AT + 6)) --press l:"$LOAD_AT"-$((LOAD_AT + 2)))
  else  # New 3DS: ZR
    FAST_ARGS+=(--press zr:"$LOAD_AT"-$((LOAD_AT + 2)))
  fi
  KEEP_CHECK=0  # the scenario's own screenshots include that frame
  for ((i = 0; i + 1 < ${#FAST_ARGS[@]}; i++)); do
    [ "${FAST_ARGS[i]}" = --shot ] && [[ ",${FAST_ARGS[i + 1]}," == *",$CHECK_FRAME,"* ]] && KEEP_CHECK=1
  done
  FAST_ARGS+=(--shot "$CHECK_FRAME")
fi

if [ -n "${EMU_DRY_RUN:-}" ]; then
  echo "game: $GAME"; echo "build: ${BUILD_ARGS[*]}"; echo "model: $MODEL_OPT"
  echo "sheet: $([ "$SCEN_SHEET_FULL" = 1 ] && echo --full)"
  echo "ini:"; cat "$SD/3ds/smw3ds/smw.ini" 2>/dev/null || true
  echo "args:"; printf '%s\n' "${ARGS[@]}"
  [ "$FAST" = 1 ] && { echo "fast start ($STATE_DIR):"; printf '%s\n' "${FAST_ARGS[@]}"; }
  exit 0
fi

# An emulator slot (a lock file; the lock goes with this process and the emulator).
SLOTS="${EMU_SLOTS:-$(( $(nproc) / 6 > 0 ? $(nproc) / 6 : 1 ))}"
mkdir -p "$MAIN/.tools/emu-slots"
waited=0
while :; do
  for i in $(seq 1 "$SLOTS"); do
    exec {SLOT_FD}>"$MAIN/.tools/emu-slots/$i.lock"
    flock -n "$SLOT_FD" && break 2
    exec {SLOT_FD}>&-
  done
  [ "$waited" = 0 ] && echo "waiting for a free emulator slot (EMU_SLOTS=$SLOTS, all in use)..." >&2
  waited=1
  sleep 1
done

harness() {  # harness SAVE_DIR OUT_DIR ARGS...
  local save=$1 out=$2; shift 2
  "$HARNESS" --core "$CORE" --game "$GAME" --system "$RUN/system" --save "$save" \
    --out "$out" --wav "$out/audio.wav" -o citra_graphics_api=Software -o "$MODEL_OPT" \
    ${EMU_OPTS:-} "$@"
}

if [ "$FAST" = 1 ] && [ ! -f "$STATE_DIR/state1.sav" ]; then
  # Make the state: the intro with this build (New 3DS, default settings), ZL saves it.
  echo "fast start: making the save state (one intro, kept in $STATE_DIR)"
  GEN="$RUN/state-gen"
  rm -rf "$GEN"
  mkdir -p "$GEN/out" "$GEN/save/Azahar/sdmc/3ds/smw3ds"
  cp "$SD/3ds/dspfirm.cdc" "$GEN/save/Azahar/sdmc/3ds/"
  [ -f "$SD/3ds/smw3ds/smw_assets.dat" ] && cp "$SD/3ds/smw3ds/smw_assets.dat" "$GEN/save/Azahar/sdmc/3ds/smw3ds/"
  [ -f "$SD/3ds/smw3ds/luigi_assets.dat" ] && cp "$SD/3ds/smw3ds/luigi_assets.dat" "$GEN/save/Azahar/sdmc/3ds/smw3ds/"
  # ORIGINAL, as before WIDESCREEN became the default: the wide title demo spawns its
  # enemies differently, so the state (and every fast run's game) would differ.
  printf '[Display]\nMode = original\n' > "$GEN/save/Azahar/sdmc/3ds/smw3ds/smw.ini"
  # RUN_LEVEL's level too: the state is kept per level (STATE_KEY), and the build's hook
  # puts that level on the map's YI1/YI2 tiles during the intro.
  [ -f "$SD/3ds/smw3ds/test_level.txt" ] && cp "$SD/3ds/smw3ds/test_level.txt" "$GEN/save/Azahar/sdmc/3ds/smw3ds/"
  MODEL_OPT_RUN="$MODEL_OPT"; MODEL_OPT="citra_is_new_3ds=New 3DS"
  harness "$GEN/save" "$GEN/out" --frames $((SAVE_AT + CHECK_AFTER + 60)) "${INTRO[@]:0:10}" \
    "${PLAYER_ARGS[@]}" --press zl:"$SAVE_AT"-$((SAVE_AT + 2)) --shot $((SAVE_AT + CHECK_AFTER)) \
    > "$GEN/log.txt" 2>&1 || { tail -20 "$GEN/log.txt"; exit 1; }
  MODEL_OPT="$MODEL_OPT_RUN"
  [ -f "$GEN/save/Azahar/sdmc/3ds/smw3ds/saves/state1.sav" ] || { echo "fast start: no state saved (see $GEN)" >&2; exit 1; }
  mkdir -p "$STATE_DIR.tmp.$$"
  cp "$GEN/save/Azahar/sdmc/3ds/smw3ds/saves/state1.sav" "$STATE_DIR.tmp.$$/"
  cp "$GEN/out/frame_$(printf %05d $((SAVE_AT + CHECK_AFTER))).png" "$STATE_DIR.tmp.$$/check.png"
  mv -T "$STATE_DIR.tmp.$$" "$STATE_DIR" 2>/dev/null || rm -rf "$STATE_DIR.tmp.$$"  # another run made it first
  rm -rf "$GEN"
fi
if [ "$FAST" = 1 ]; then
  mkdir -p "$SD/3ds/smw3ds/saves"
  cp "$STATE_DIR/state1.sav" "$SD/3ds/smw3ds/saves/"
  ARGS=("${FAST_ARGS[@]}")
fi

# 5. Run.
harness "$RUN/save" "$OUT" "${ARGS[@]}" > "$OUT/log.txt" 2>&1 || { tail -20 "$OUT/log.txt"; exit 1; }
grep -E "^\[harness\] (frame|ran)" "$OUT/log.txt" | tail -4
# Reads/writes of unmapped memory: the emulator logs them and goes on, a real 3DS stops
# with a data abort (e.g. a NULL pointer; 2026-11-15, C3D_TexBind(1, NULL)).
UNMAPPED=$(grep -c "UnmappedAccess" "$OUT/log.txt" || true)

if [ "$FAST" = 1 ]; then
  CHECK="$OUT/frame_$(printf %05d "$CHECK_FRAME").png"
  if ! python3 -I "$ROOT/tools/emu/same_picture.py" "$STATE_DIR/check.png" "$CHECK"; then
    echo "fast start: the state didn't load as expected; again with the full intro" >&2
    # The shared state goes only when a run without picture-changing options failed: a
    # 3D, ini, profile, Old 3DS... run that differs on both screens says nothing about the
    # state, and deleting it made every other worktree's next run make it again.
    if [ -z "${TEST_STEREO:-}" ] && [ -z "$INI" ] && [ "${PROFILE:-0}" != 1 ] &&
       [ -z "${EMU_OPTS:-}" ] && [ "$MODEL" = new ] && [ "${CIA:-0}" != 1 ]; then
      rm -rf "$STATE_DIR"
    fi
    exec {SLOT_FD}>&-  # the new run takes its own slot
    exec env FULL_INTRO=1 NO_BUILD=1 "$0" "$@"
  fi
  [ "$KEEP_CHECK" = 1 ] || rm -f "$CHECK"  # not one of the scenario's screenshots
fi

SHEET_ARGS=()
[ "$SCEN_SHEET_FULL" = 1 ] && SHEET_ARGS=(--full)
python3 -I "$ROOT/tools/emu/contact_sheet.py" "$OUT/sheet.png" "$OUT"/frame_*.png "${SHEET_ARGS[@]}"
echo "Screenshots: $OUT/sheet.png"
if [ "$FAST" = 1 ]; then
  echo "(fast start: emulator frame N here is frame N+$((SAVE_AT - LOAD_AT)) of the full intro; FULL_INTRO=1 for that)"
fi
if [ "${UNMAPPED:-0}" != 0 ]; then
  echo "ERROR: $UNMAPPED unmapped memory accesses (a crash on hardware), first ones:" >&2
  grep -m3 "UnmappedAccess" "$OUT/log.txt" >&2
  exit 3
fi
if declare -F scenario_after > /dev/null; then scenario_after; fi
# A plain smoke test passed on these sources: recorded, so a later check can skip its own.
if [ -n "$TREE" ] && [ "$SCENARIO" = play ] && [ "${NO_BUILD:-0}" != 1 ] && [ "${#BUILD_ARGS[@]}" = 0 ] &&
   [ "${CIA:-0}" != 1 ] && [ "$MODEL" = new ] && [ "$PLAYER" = mario ] && [ -z "${SMW_INI:-}" ] &&
   [ -z "${EMU_OPTS:-}" ] && [ -z "${RUN_LEVEL:-}" ]; then
  echo "$TREE" > "$TOOLS/emu-play-passed"
fi
