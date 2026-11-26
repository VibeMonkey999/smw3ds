# Scenario "unlock" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# unlock: CHEATS page on the overworld: unlock all, the Special World look, all switch palaces
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page on the overworld: down to UNLOCK ALL LEVELS AND PATHS, A (after START the
  # map reloads, with the Special World look), the look turned off on the GAME page,
  # ALL SWITCH PALACES (the map reloads again, normal look), then walking on the map.
  # On the GAME page, HALLOWEEN PALETTE is below PLAYER (and LUIGI LOOK), above PLAY WITH MENU.
  DOWN1=(); DOWN2=(); DOWNG=(); S=$((5 * LUIGI_ROWS))
  for i in $(seq 0 10); do DOWN1+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  for i in $(seq 1 $LUIGI_ROWS); do DOWNG+=(--press down:$((2778 + i * 5))-$((2780 + i * 5))); done
  for i in $(seq 0 11); do DOWN2+=(--press down:$((2802 + S + i * 5))-$((2804 + S + i * 5))); done
  ARGS=(--frames 3400 --shot 2470,2556,2740,$((2788 + S)),$((2866 + S)),3000,3200,3399
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        "${DOWN1[@]}" --press a:2552-2554 --press start:2560-2562
        --touch 160,120:2760-2762 --press r:2766-2768 --press r:2772-2774
        "${DOWNG[@]}" --press a:$((2784 + S))-$((2786 + S))
        --press l:$((2790 + S))-$((2792 + S)) --press l:$((2796 + S))-$((2798 + S))
        "${DOWN2[@]}" --press a:$((2862 + S))-$((2864 + S)) --press start:$((2870 + S))-$((2872 + S))
        --press right:3050-3080 --press up:3150-3180 --press left:3250-3280)
}
