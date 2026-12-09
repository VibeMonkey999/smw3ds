# Scenario "uberhack" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# uberhack: a ROM hack with UberASM (default All in a Day's World), on Old 3DS settings
#   with the menu on its DEBUG page (frame times), as "stats" does: power-on, title, the
#   hack's file select (allday: its UberASM lives menu), intro, a level.
#   The data folder's smw_assets.dat is the hack converted by the console's converter
#   (src/platform/3ds/assets_compile.c --lenient, the PC build of tools/hack-survey/build.sh),
#   UBER_HACK (default <main>/.tools/hacks/web/allday.sfc). UBER_OFF=1: the same run with
#   UberASM off ("[Menu] UberAsm = off" in smw.ini), for the cost of its code (A/B).
#   CPU_CACHE_OFF=1: the hack's code without the decode cache ("[Menu] CpuCache = off";
#   src/snes/cpu_decode.h), for its gain (A/B). CBLK_OFF=1: the hack's custom blocks off
#   ("[Menu] CustomBlocks = off"; src/smw_custom_blocks.c), for their cost (A/B).
#   DMA_FAST_OFF=1: $420B's DMA through the per-cycle loop ("[Menu] DmaFast = off"; src/snes/snes.c).
#   UBER_POKE=N:ADDR=VAL,...: WRAM pokes in the Nth frame in a level ("[Menu] TestPoke"),
#   e.g. 300:1426=1 (a message box: a hack's VWF dialogue), 300:71=9 (a death: Retry).
#   src/smw_uberasm.c; the development notes 2026-12-05 "UberASM".
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1      # the fast start's state is the unmodified game's
SCEN_INI=$'[Menu]\nPage = debug\nDebugLive = on'
[ "${UBER_OFF:-0}" = 1 ] && SCEN_INI+=$'\nUberAsm = off'
[ "${CPU_CACHE_OFF:-0}" = 1 ] && SCEN_INI+=$'\nCpuCache = off'
[ "${CBLK_OFF:-0}" = 1 ] && SCEN_INI+=$'\nCustomBlocks = off'
[ "${DMA_FAST_OFF:-0}" = 1 ] && SCEN_INI+=$'\nDmaFast = off'
[ -n "${UBER_POKE:-}" ] && SCEN_INI+=$'\nTestPoke = '"$UBER_POKE"
SCEN_SHEET_FULL=1      # both screens: the DEBUG page's numbers
UBER_HACK="${UBER_HACK:-$MAIN/.tools/hacks/web/allday.sfc}"
UBER_FRAMES="${UBER_FRAMES:-3600}"

scenario_args() {
  local conv="$ROOT/.tools/hack-survey/assets_compile"
  MODEL=old
  [ -z "$ROMFS_ARG" ] || { echo "uberhack: not with EMBEDDED=1 or ASSETS=romfree" >&2; exit 2; }
  [ "${ASSETS:-dat}" = dat ] || { echo "uberhack: only with the default ASSETS=dat" >&2; exit 2; }
  [ -f "$UBER_HACK" ] || { echo "uberhack: no $UBER_HACK" >&2; exit 2; }
  [ -x "$conv" ] || "$ROOT/tools/hack-survey/build.sh" > /dev/null
  "$conv" "$UBER_HACK" "$SD/3ds/smw3ds/smw_assets.dat" --lenient > "$RUN/uberhack-convert.txt" 2>&1 ||
    { echo "uberhack: the converter refused the hack:" >&2; cat "$RUN/uberhack-convert.txt" >&2; exit 2; }
  rm -f "$SD/3ds/smw3ds/luigi_assets.dat"
  ARGS=(--frames "$UBER_FRAMES" --shot "${SHOTS:-560,700,1000,2000,3000,$((UBER_FRAMES - 1))}"
        "${INTRO[@]}" --press right:2900-3599 --press b:3100-3115 --press b:3250-3265)
}
