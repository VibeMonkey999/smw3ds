# Scenario "castledoor" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# castledoor: Iggy's Castle's entrance scene (TEST_LEVEL=0x101 build unless TEST_LEVEL says
#   else), LEVEL theme: the gate opens on a black doorway, the bottom screen shouldn't follow
# shellcheck shell=bash disable=SC2034
CASTLE_LEVEL="${TEST_LEVEL:-0x101}"  # 0x004: Donut Plains Ghost House (its door)
SCEN_NAME="smw3ds-testlevel-$CASTLE_LEVEL"
SCEN_BUILD_ARGS=(TEST_LEVEL="$CASTLE_LEVEL")
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # Yoshi's Island 1's tile enters the castle (INTRO's A at 2700); then no input, so the
  # scene isn't skipped. A screenshot every FADE_STEP (24) frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-3240} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2760}" "${FADE_STEP:-24}" "${FADE_TO:-3240}")" "${INTRO[@]}")
}
