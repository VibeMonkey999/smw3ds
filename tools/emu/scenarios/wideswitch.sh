# Scenario "wideswitch" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# wideswitch: in a level, the VIDEO page's DISPLAY switched from WIDESCREEN to ORIGINAL,
#   then on to STRETCHED and back to WIDESCREEN, walking between (the backgrounds must look
#   as if the level had been entered in the new mode). TEST_LEVEL=..., SHOTS=... as "play".
#   WS_HACK=<a ROM hack>: its game data (the console's converter, --lenient) instead of the
#   unmodified game's, full intro (e.g. WS_HACK=<main>/.tools/hacks/web/logic1.sfc
#   TEST_LEVEL=0x105: a Lunar Magic background, issue 20261204-233738).
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Display]\nMode = widescreen'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
[ -z "${WS_HACK:-}" ] || SCEN_FULL_INTRO=1  # (the fast start's state is the unmodified game's)
scenario_args() {
  if [ -n "${WS_HACK:-}" ]; then
    [ -z "$ROMFS_ARG" ] && [ "${ASSETS:-dat}" = dat ] || { echo "wideswitch: WS_HACK only with the default ASSETS=dat" >&2; exit 2; }
    local d="$RUN/wideswitch-data"
    rm -rf "$d"; mkdir -p "$d"
    cc -O2 -I"$ROOT" -I"$ROOT/src" -o "$d/assets_compile" "$ROOT/src/platform/3ds/assets_compile.c" \
      "$ROOT/tools/assets-compile/assets_compile_cli.c" || exit 2
    "$d/assets_compile" "$WS_HACK" "$SD/3ds/smw3ds/smw_assets.dat" --lenient > "$d/log.txt" ||
      { echo "wideswitch: no data from $WS_HACK:" >&2; cat "$d/log.txt" >&2; exit 2; }
    rm -f "$SD/3ds/smw3ds/luigi_assets.dat"
  fi
  # Open the menu (touch, pauses; GAME page), R> (VIDEO), DISPLAY's > (ORIGINAL), START;
  # walk; open (VIDEO again), > > (STRETCHED, WIDESCREEN), START; walk.
  ARGS=(--frames 3260 --shot "${SHOTS:-2990,3030,3090,3140,3190,3259}"
        "${INTRO[@]}" --press right:2900-2985
        --touch 160,120:3000-3002 --touch 298,14:3005-3007 --touch 304,48:3012-3014
        --press start:3020-3022 --press right:3040-3090
        --touch 160,120:3100-3102 --touch 304,48:3108-3110 --touch 304,48:3116-3118
        --press start:3124-3126 --press right:3150-3259)
}
if [ -n "${WS_HACK:-}" ]; then
  scenario_after() {
    # Nothing made from the hack stays behind.
    rm -rf "$RUN/wideswitch-data" "$SD/3ds/smw3ds/smw_assets.dat"
  }
fi
