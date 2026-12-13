# Scenario "debugroam" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# debugroam: CHEATS page on the overworld: DEBUG MODE on, then a step in each direction
#   from the starting tile, also the ones not opened yet (DEBUG=0: the same input with the
#   cheat left off, to compare)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page on the overworld (L L from GAME), the cursor on POWER-UP: 11 rows down to
  # DEBUG MODE, A, START. Then right, up, left, down, each with time to walk.
  local keys=() i
  for i in $(seq 0 10); do keys+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  [ "${DEBUG:-1}" = 1 ] && keys+=(--press a:2556-2558)
  ARGS=(--frames 3200 --shot "${SHOTS:-2470,2558,2700,2820,2940,3060,3199}"
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        "${keys[@]}" --press start:2564-2566
        --press right:2600-2604 --press up:2720-2724 --press left:2840-2844
        --press down:2960-2964 --press right:3080-3084)
}
