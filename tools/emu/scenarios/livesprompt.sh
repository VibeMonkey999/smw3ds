# Scenario "livesprompt" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# livesprompt: 2 PLAYER GAME, R on the map opens the lives exchange prompt, B gives a life,
#   START closes it (TEST_OW=0x15: on the main map; default Yoshi's Island's)
# shellcheck shell=bash disable=SC2034
PLAYER="${PLAYER:-2p}"  # the prompt only opens in a 2 PLAYER GAME
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # Mario stands on the map from ~2400 (main map with TEST_OW); R at 2700 opens the
  # prompt (it grows for ~25 frames), B at 2760 gives Mario's life to Luigi, START at 2800
  # closes it. Screenshots: before, growing, open, after B, closing, closed.
  ARGS=(--frames 2851 --shot "${PROMPT_SHOTS:-2690,2712,2740,2790,2812,2850}" "${INTRO[@]:0:10}"
        --press r:2700-2702 --press b:2760-2762 --press start:2800-2802)
}
