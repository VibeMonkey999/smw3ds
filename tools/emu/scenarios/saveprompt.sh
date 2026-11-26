# Scenario "saveprompt" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# saveprompt: the save prompt opens on Yoshi's Island's map (TEST_EXIT=7 build) and B
#   closes it (PROMPT_CLOSE), LEVEL theme: the bottom screen shouldn't follow its window
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testsaveprompt
SCEN_BUILD_ARGS=(TEST_EXIT=7)  # overworld: the save prompt after 1 s standing still
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
SCEN_FULL_INTRO=1  # the prompt opens before the fast start's save point: never make the
                   # shared state with this build (it would hold the open prompt)
scenario_args() {
  # The overworld shows from ~2400 (Mario on Yoshi's House), the prompt opens 1 s after
  # Mario stands still; B closes it at PROMPT_CLOSE. Only the INTRO's input up to the
  # intro message: Mario stays on the map.
  # A screenshot every FADE_STEP (8) frames from FADE_FROM to FADE_TO.
  C=${PROMPT_CLOSE:-2640}
  ARGS=(--frames $((${FADE_TO:-2720} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2440}" "${FADE_STEP:-8}" "${FADE_TO:-2720}")"
        "${INTRO[@]:0:10}" --press b:$C-$((C + 4)))
}
