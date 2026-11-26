# Scenario "keyhole" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# keyhole: a key enters a keyhole 2 s into Yoshi's Island 1 (TEST_EXIT=6 build), LEVEL
#   theme: the keyhole window and the secret exit, on both screens
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testkeyhole
SCEN_BUILD_ARGS=(TEST_EXIT=6)  # 2 s into the level, a key enters a keyhole
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The keyhole starts 2 s into Yoshi's Island 1 (TEST_EXIT=6 build). LEVEL theme unless
  # SMW_INI says else; a screenshot every FADE_STEP (16) frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-3400} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2880}" "${FADE_STEP:-16}" "${FADE_TO:-3400}")" "${INTRO[@]}")
}
