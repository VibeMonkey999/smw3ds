# Scenario "play" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# play: title → new file → intro → overworld → Yoshi's Island 1, switch display mode (menu)
#   (SHOTS=... picks the screenshots, in frames from power-on). Unlike the other scenarios
#   it runs in the game's default display mode, WIDESCREEN (MODE=original: the old run).
# shellcheck shell=bash disable=SC2034
SCEN_MODE=""
scenario_args() {
  # At 3400: touch to open the menu (pauses, GAME page), the R> button in the header
  # (VIDEO), the > arrow of DISPLAY (WIDESCREEN -> ORIGINAL), START back.
  ARGS=(--frames 3600 --shot "${SHOTS:-450,560,800,2450,2650,2900,3100,3300,3500,3599}"
        "${INTRO[@]}" --press right:2900-3599 --press b:3100-3115 --press b:3250-3265
        --touch 160,120:3400-3402 --touch 298,14:3405-3407 --touch 304,48:3412-3414
        --press start:3420-3422)
}
