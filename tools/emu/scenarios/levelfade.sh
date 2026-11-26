# Scenario "levelfade" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# levelfade: LEVEL theme: the bottom screen through the fade into Yoshi's Island 1
#   (FADE_FROM, FADE_TO, FADE_STEP: which frames)
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The LEVEL theme (unless SMW_INI says else) through transitions: the bottom screen
  # follows the top one's fades and mosaic, black until the new picture is built. A
  # screenshot every FADE_STEP (2) frames from FADE_FROM to FADE_TO: by default
  # Yoshi's Island 1 entered from the overworld (mosaic fade out and in).
  ARGS=(--frames $((${FADE_TO:-2850} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2690}" "${FADE_STEP:-2}" "${FADE_TO:-2850}")" "${INTRO[@]}")
}
