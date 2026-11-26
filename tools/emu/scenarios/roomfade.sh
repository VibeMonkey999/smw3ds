# Scenario "roomfade" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# roomfade: Yoshi's Island 1 fades out through a door into a room (TEST_LEVEL, default
#   0x0EB) as a pipe or door does (game mode 0x0F), LEVEL theme: the bottom screen keeps
#   the level's view through the fade (it once zoomed in as on the overworld)
# shellcheck shell=bash disable=SC2034
ROOM="${TEST_LEVEL:-0x0EB}"
SCEN_NAME="smw3ds-testlevel-$ROOM"
SCEN_BUILD_ARGS=(TEST_LEVEL="$ROOM")
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # 40 frames into Yoshi's Island 1 the test hook takes a door to the room (game mode
  # 0x0F, the fade out), which is shown from ~2950. A screenshot every FADE_STEP (4)
  # frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-2984} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2880}" "${FADE_STEP:-4}" "${FADE_TO:-2984}")" "${INTRO[@]}")
}
