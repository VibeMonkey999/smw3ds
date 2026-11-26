# Scenario "midway" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# midway: like "walk", but the level starts at its midway point and Mario has star power
#   (TEST_MIDWAY=1 build, test_level.h): run (Y held) towards WALK_DIR (default right)
#   from frame 2950 for the scenery after the checkpoint. TEST_LEVEL=..., RUN_LEVEL=...,
#   TEST_STEREO=left|right and SHOTS=... as with "play".
# shellcheck shell=bash disable=SC2034
SCEN_BUILD_ARGS=(TEST_MIDWAY=1)
scenario_args() {
  ARGS=(--frames 3600 --shot "${SHOTS:-3000,3200,3400,3599}"
        "${INTRO[@]}" --press "${WALK_DIR:-right}":2950-3599 --press y:2950-3599)
}
