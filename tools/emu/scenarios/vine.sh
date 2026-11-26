# Scenario "vine" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# vine: 2 s into Yoshi's Island 1 Mario jumps into a vine block (TEST_EXIT=10 build): the
#   vine's head rising out of it (TEST_STEREO=left|right for its depth)
# shellcheck shell=bash disable=SC2034
SCEN_BUILD_ARGS=(TEST_EXIT=10)  # same file name as the plain build (rebuilds when flags change)
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The level starts ~2900; 2 s in the block is put above Mario and he jumps (test_level.h),
  # the head comes out of the block a few frames later and is a tile out ~16 frames after.
  # A screenshot every FADE_STEP (6) frames from FADE_FROM to FADE_TO.
  ARGS=(--frames $((${FADE_TO:-3120} + 1))
        --shot "$(seq -s, "${FADE_FROM:-3000}" "${FADE_STEP:-6}" "${FADE_TO:-3120}")" "${INTRO[@]}")
}
