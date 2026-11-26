# Scenario "bowser" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# bowser: Bowser's fight (room 0x1C7), Bowser hit in every phase (TEST_EXIT=9 build): the
#   castle roof, the tear and stars after a hit, the end of the battle (TEST_STEREO=left/right)
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testbowser
# Yoshi's Island 1 goes to Bowser's room; Mario stays big (Bowser's fire doesn't end the run).
SCEN_BUILD_ARGS=(TEST_LEVEL=0x1C7 TEST_EXIT=9 TEST_POWERUP=1)
scenario_args() {
  # Yoshi's Island 1's tile enters the level (INTRO's A at 2700), 40 frames in Mario takes
  # a door to Bowser's room (~2850); no input after that. Bowser is first hit at ~3710 (the
  # tear and stars until ~3790), the battle ends at ~7700. A screenshot every FADE_STEP (60)
  # frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-4200} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2880}" "${FADE_STEP:-60}" "${FADE_TO:-4200}")" "${INTRO[@]}")
}
