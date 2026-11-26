# Scenario "golevel" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# golevel: CHEATS page: GO TO, with the buttons and by touch
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page on the overworld, with the buttons: down to GO TO, A opens the level list
  # (on the first level, VANILLA SECRET 2), right pages down it 8 times, A goes to that
  # level, START. Then by touch: the scroll arrow twice (the page's end: GO TO and SAVE
  # GAME on the 3rd/4th rows), SAVE GAME, GO TO itself (the list, on the level gone to,
  # on the 3rd row), the row under it (go), START, and A enters it. (Which rows can be
  # selected right after a map change depends on the game's state, so this part goes by
  # position.)
  DOWNS=(); PAGES=()
  for i in $(seq 0 11); do DOWNS+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  for i in $(seq 0 7); do PAGES+=(--press right:$((2570 + i * 6))-$((2572 + i * 6))); done
  ARGS=(--frames 3500 --shot 2470,2568,2618,2700,2822,2834,2840,2846,3140,3300,3499
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        "${DOWNS[@]}" --press a:2564-2566 "${PAGES[@]}" --press a:2620-2622 --press start:2626-2628
        --touch 160,120:2800-2802 --touch 310,170:2806-2808 --touch 310,170:2812-2814
        --touch 100,126:2824-2826 --touch 40,100:2830-2832 --touch 40,126:2836-2838
        --press start:2842-2844 --press a:3150-3154)
}
