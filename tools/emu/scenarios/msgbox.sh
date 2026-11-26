# Scenario "msgbox" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# msgbox: a message box opens 2 s into Yoshi's Island 1 (TEST_EXIT=5 build) and B closes
#   it (MSG_CLOSE, frame from power-on), LEVEL theme: the bottom screen shouldn't follow
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testmessage
SCEN_BUILD_ARGS=(TEST_EXIT=5)  # 2 s into the level, a message box
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # A message box opens 2 s into Yoshi's Island 1 (TEST_EXIT=5 build), B closes it at
  # MSG_CLOSE. LEVEL theme unless SMW_INI says else; a screenshot every FADE_STEP (4)
  # frames from FADE_FROM to FADE_TO.
  C=${MSG_CLOSE:-3040}
  ARGS=(--frames $((${FADE_TO:-3160} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2880}" "${FADE_STEP:-4}" "${FADE_TO:-3160}")" "${INTRO[@]}"
        --press b:$C-$((C + 4)))
}
