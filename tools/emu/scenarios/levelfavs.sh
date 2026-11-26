# Scenario "levelfavs" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# levelfavs: CHEATS page, GO TO list: X adds and removes level favorites (smw.ini printed
#   at the end)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
# One favorite already (as a later playthrough would have): DONUT PLAINS 1 (0x15).
SCEN_INI=$'[Cheats]\nLevelFavorites = 15'
scenario_args() {
  # CHEATS page on the overworld: down to GO TO, A opens the list (on VANILLA SECRET 2,
  # main map), X adds it (the cursor stays on it as the FAVORITES rows grow), down, X
  # adds VANILLA SECRET 3; up held to the top (BACK), down twice to the 2nd favorite
  # (VANILLA SECRET 2), X removes it (the cursor is then on VANILLA SECRET 3), A goes
  # there; START. Then the menu again: A on GO TO opens the list on VANILLA SECRET 3 in
  # FAVORITES, B. A key every 6 frames, a screenshot after each A/B/X.
  DOWNS=()
  for i in $(seq 0 11); do DOWNS+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  ARGS=(--frames 3000 --shot 2567,2573,2585,2690,2703,2709,2716,2935,2943,2999
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        "${DOWNS[@]}" --press a:2562-2564 --press x:2568-2570 --press down:2574-2576
        --press x:2580-2582 --press up:2588-2686 --press down:2692-2694 --press down:2698-2700
        --press x:2704-2706 --press a:2710-2712 --press start:2718-2720
        --touch 160,120:2930-2932 --press a:2936-2938 --press b:2946-2948)
}
scenario_after() {
  echo "smw.ini [Cheats]:"
  sed -n '/^\[Cheats\]/,$p' "$SD/3ds/smw3ds/smw.ini" || true
}
