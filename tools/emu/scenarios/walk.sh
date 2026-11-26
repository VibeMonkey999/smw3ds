# Scenario "walk" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# walk: like "play" into the level, then run (Y held) towards WALK_DIR (left or right,
#   default left) to the end, no menu: for scenery left or right of a level's start.
#   TEST_LEVEL=..., RUN_LEVEL=..., TEST_STEREO=left|right and SHOTS=... as with "play".
# shellcheck shell=bash disable=SC2034
scenario_args() {
  ARGS=(--frames 3600 --shot "${SHOTS:-3000,3200,3400,3599}"
        "${INTRO[@]}" --press "${WALK_DIR:-left}":2950-3599 --press y:2950-3599)
}
