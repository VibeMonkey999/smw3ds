# Scenario "starwarp" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# starwarp: unlock all (cheat), level select to a Star World star, warp to the main map,
#   walk off the star
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
SCEN_INI=$'[Cheats]\nLevelFavorites = 57'  # STAR ROAD 0x57 (Star World), first in GO TO
scenario_args() {
  # Unlock all (as "unlock"), then GO TO's list (A), up held to its top (BACK), down to
  # the favorite STAR ROAD 0x57 (Star World), A goes there; A takes its star to the
  # main-map star at (20,16), then right must walk off it (it didn't before the fix: the
  # cheat left only up/left open there).
  DOWNS=()
  for i in $(seq 0 9); do DOWNS+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  ARGS=(--frames 3700 --shot 2740,2782,2866,2872,3000,3150,3300,3450,3600,3699
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        "${DOWNS[@]}" --press a:2552-2554 --press start:2560-2562
        --touch 160,120:2760-2762 --press down:2766-2768 --press down:2772-2774
        --press a:2778-2780 --press up:2784-2860 --press down:2866-2868
        --press a:2872-2874 --press start:2878-2880 --press a:3000-3004
        --press right:3400-3404)
}
