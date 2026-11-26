# Scenario "goal" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# goal: Yoshi's Island 1 ends 2 s in through the goal tape (TEST_EXIT=2 build), LEVEL theme
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testgoal
# 2 s into the level, as if the goal tape was crossed; TEST_LEVEL=0x015: in that level
# (YI1/YI2 enter it; the build name stays smw3ds-testgoal)
SCEN_BUILD_ARGS=(TEST_EXIT=2 ${TEST_LEVEL:+TEST_LEVEL=$TEST_LEVEL})
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # Yoshi's Island 1 ends 2 s in as if the goal tape was crossed (TEST_EXIT=2 build): the
  # walk, the palette fade, the closing circle, back to the overworld. LEVEL theme unless
  # SMW_INI says else; a screenshot every FADE_STEP (4) frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-3300} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2900}" "${FADE_STEP:-4}" "${FADE_TO:-3300}")" "${INTRO[@]}")
}
