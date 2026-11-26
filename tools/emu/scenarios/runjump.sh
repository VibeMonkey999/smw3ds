# Scenario "runjump" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# runjump: like "walk" (run with Y held towards WALK_DIR, default right), but jumping
#   (A held 22 frames) every 40 frames, with star power (TEST_MIDWAY=1 build, as "midway":
#   a death undone, lifted out of pits), to get further into a room. E.g.
#   TEST_LEVEL=0x41111D: the Forest Ghost House's first room, to its columns under the
#   floor. SHOTS=... as with "play".
# shellcheck shell=bash disable=SC2034
SCEN_BUILD_ARGS=(TEST_MIDWAY=1)
scenario_args() {
  local end=$(( ${RUNJUMP_FRAMES:-4500} - 1 )) f
  ARGS=(--frames $(( end + 1 )) --shot "${SHOTS:-3600,4000,4400}"
        "${INTRO[@]}" --press "${WALK_DIR:-right}":2950-$end --press y:2950-$end)
  for (( f = 2950; f + 22 <= end; f += 40 )); do
    ARGS+=(--press "a:$f-$(( f + 22 ))")
  done
}
