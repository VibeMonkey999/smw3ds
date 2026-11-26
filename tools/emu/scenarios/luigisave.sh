# Scenario "luigisave" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# luigisave: LUIGI GAME, save (cheat page), reset: file select shows LUIGI A, the
#   player screen starts on LUIGI GAME
# shellcheck shell=bash disable=SC2034
scenario_args() {
  # The character is remembered per save file: LUIGI GAME, on the map the CHEATS page's
  # SAVE GAME (L L, 13 downs, A), then the GAME page's RESET GAME (R R, A A). Title,
  # START: file select says LUIGI A; A: the player screen starts on LUIGI GAME.
  STEPS=()
  for i in $(seq 0 12); do STEPS+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  STEPS+=(--press a:2566-2568 --press r:2580-2582 --press r:2586-2588)
  for i in $(seq 0 $((2 + LUIGI_ROWS))); do STEPS+=(--press down:$((2594 + i * 5))-$((2596 + i * 5))); done
  ARGS=(--frames 3100 --shot 2470,2564,2572,2620,2640,3000,3099
        "${INTRO[@]:0:10}"
        --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494 "${STEPS[@]}"
        --press a:2622-2624 --press a:2632-2634
        --press start:2900-2904 --press a:3020-3024)
}
