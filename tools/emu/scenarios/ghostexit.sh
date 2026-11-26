# Scenario "ghostexit" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# ghostexit: Donut Ghost House's secret exit room (sublevel 0x0EB unless TEST_LEVEL says
#   else), LEVEL theme: the open black exit door shouldn't show on the bottom screen; then
#   right through the goal tape, whose closing circle should
# shellcheck shell=bash disable=SC2034
GHOST_ROOM="${TEST_LEVEL:-0x0EB}"  # 0x0C4: the normal exit's room
SCEN_NAME="smw3ds-testlevel-$GHOST_ROOM"
SCEN_BUILD_ARGS=(TEST_LEVEL="$GHOST_ROOM")
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # Yoshi's Island 1's tile enters the level, 40 frames in the room loads (it's shown from
  # ~2950); right from WALK (3000) to the goal tape. A screenshot every FADE_STEP (30)
  # frames from FADE_FROM to FADE_TO.
  W=${WALK:-3000}
  ARGS=(--frames $((${FADE_TO:-3540} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2880}" "${FADE_STEP:-30}" "${FADE_TO:-3540}")" "${INTRO[@]}"
        --press right:$W-$((W + 200)))
}
