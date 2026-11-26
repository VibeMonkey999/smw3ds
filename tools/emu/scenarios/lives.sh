# Scenario "lives" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# lives: 2 PLAYER GAME, on Yoshi's Island's map R opens the lives exchange window, START
#   closes it (TEST_STEREO=left|right: Mario and Luigi at the window's depth)
# shellcheck shell=bash disable=SC2034
PLAYER="${PLAYER:-2p}"
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The map shows from ~2400 (Mario on Yoshi's House, standing still); only the INTRO's
  # input up to the intro message, so he stays there.
  ARGS=(--frames 2701 --shot "${SHOTS:-2480,2540,2600,2640,2700}" "${INTRO[@]:0:10}"
        --press r:2500-2504 --press start:2660-2664)
}
