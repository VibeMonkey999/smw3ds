# Scenario "submap" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# submap: the first overworld switches to the main map (TEST_SUBMAP=1): the black box
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1  # the TEST_SUBMAP build changes the first overworld itself
SCEN_BUILD_ARGS=(TEST_SUBMAP=1)  # the first overworld switches to the main map (test_level.h)
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The first overworld switches from Yoshi's Island to the main map (TEST_SUBMAP=1
  # build): the black box closing and opening. LEVEL theme unless SMW_INI says else; a
  # screenshot every FADE_STEP (2) frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-2560} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2360}" "${FADE_STEP:-2}" "${FADE_TO:-2560}")" "${INTRO[@]:0:10}")
}
