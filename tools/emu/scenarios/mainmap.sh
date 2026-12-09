# Scenario "mainmap" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# mainmap: the main map with everything unlocked, the player on a level tile, menu closed
#   (MAINMAP_LEVEL, default 15 = Donut Plains 1; a translevel in hex, as GO TO lists it).
#   Saved, reset and loaded again: the cheat leaves some paths undrawn until the map is
#   built from the save file.
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
SCEN_INI=$'[Cheats]\nLevelFavorites = '"${MAINMAP_LEVEL:-15}"  # first in GO TO's list
scenario_args() {
  # As "unlock" up to the second reload: CHEATS page, UNLOCK ALL LEVELS AND PATHS (the map
  # reloads with the Special World look), GAME page: HALLOWEEN PALETTE off, CHEATS page:
  # ALL SWITCH PALACES (reloads again). Then the menu again: L, R (the CHEATS page with the
  # cursor on its first row), down to GO TO, A: the list; up held to its top (BACK), down
  # to the favorite, A goes there (onto its tile; the map reloads), START closes the menu.
  # Then the menu again: L, R, down to SAVE GAME, A (saves file A with the player there);
  # R R: the GAME page, down past CHANGE ROM to RESET GAME (HALLOWEEN PALETTE is shown
  # now: one row more than in "reset"), A A. Title screen: START, A (file A), A (MARIO GAME): the map from
  # the save file.
  DOWN1=(); DOWN2=(); DOWNG=(); DOWN3=(); DOWN4=(); DOWN5=(); S=$((5 * LUIGI_ROWS))
  for i in $(seq 0 10); do DOWN1+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  for i in $(seq 1 $LUIGI_ROWS); do DOWNG+=(--press down:$((2778 + i * 5))-$((2780 + i * 5))); done
  for i in $(seq 0 11); do DOWN2+=(--press down:$((2802 + S + i * 5))-$((2804 + S + i * 5))); done
  G=$((3070 + S))  # the GO TO part
  for i in $(seq 0 12); do DOWN3+=(--press down:$((G + 18 + i * 5))-$((G + 20 + i * 5))); done
  H=$((G + 400))  # save and reset
  for i in $(seq 0 13); do DOWN4+=(--press down:$((H + 18 + i * 5))-$((H + 20 + i * 5))); done
  for i in $(seq 0 $((4 + LUIGI_ROWS))); do DOWN5+=(--press down:$((H + 114 + i * 5))-$((H + 116 + i * 5))); done
  R=$((H + 166))  # the reset (at most 3651)
  # Shots: the last A is at R + 500 (at most 4140); the map is there ~100 frames later.
  ARGS=(--frames 4661 --shot "${SHOTS:-4560,4610,4660}"
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        "${DOWN1[@]}" --press a:2552-2554 --press start:2560-2562
        --touch 160,120:2760-2762 --press r:2766-2768 --press r:2772-2774
        "${DOWNG[@]}" --press a:$((2784 + S))-$((2786 + S))
        --press l:$((2790 + S))-$((2792 + S)) --press l:$((2796 + S))-$((2798 + S))
        "${DOWN2[@]}" --press a:$((2862 + S))-$((2864 + S)) --press start:$((2870 + S))-$((2872 + S))
        --touch 160,120:$G-$((G + 2)) --press l:$((G + 6))-$((G + 8)) --press r:$((G + 12))-$((G + 14))
        "${DOWN3[@]}" --press a:$((G + 84))-$((G + 86))
        --press up:$((G + 90))-$((G + 190)) --press down:$((G + 196))-$((G + 198))
        --press a:$((G + 202))-$((G + 204)) --press start:$((G + 208))-$((G + 210))
        --touch 160,120:$H-$((H + 2)) --press l:$((H + 6))-$((H + 8)) --press r:$((H + 12))-$((H + 14))
        "${DOWN4[@]}" --press a:$((H + 90))-$((H + 92))
        --press r:$((H + 100))-$((H + 102)) --press r:$((H + 106))-$((H + 108))
        "${DOWN5[@]}" --press a:$((H + 156))-$((H + 158)) --press a:$R-$((R + 2))
        --press start:$((R + 300))-$((R + 304)) --press a:$((R + 420))-$((R + 424))
        --press a:$((R + 500))-$((R + 504)))
}
