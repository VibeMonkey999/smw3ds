# Scenario "luigisave" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# luigisave: LUIGI GAME, save (cheat page), reset: file select shows LUIGI A, the
#   player screen starts on LUIGI GAME
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1  # the fast start's save has no Luigi mark for file A (player screen not run)
scenario_args() {
  # The character is remembered per save file: LUIGI GAME, on the map the CHEATS page's
  # SAVE GAME (L L, 14 downs: past GO TO, A), then the GAME page's RESET GAME (R R, down
  # past CHANGE ROM, A A). Title, START: file select says LUIGI A; A: the player screen
  # starts on LUIGI GAME.
  STEPS=()
  for i in $(seq 0 13); do STEPS+=(--press down:$((2498 + i * 5))-$((2500 + i * 5))); done
  STEPS+=(--press a:2570-2572 --press r:2580-2582 --press r:2586-2588)
  for i in $(seq 0 $((3 + LUIGI_ROWS))); do STEPS+=(--press down:$((2594 + i * 5))-$((2596 + i * 5))); done
  A1=$((2595 + (4 + LUIGI_ROWS) * 5))  # after the last down
  ARGS=(--frames 3100 --shot 2470,2568,2578,$((A1 - 2)),$((A1 + 18)),3000,3099
        "${INTRO[@]:0:10}"
        --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494 "${STEPS[@]}"
        --press a:$A1-$((A1 + 2)) --press a:$((A1 + 10))-$((A1 + 12))
        --press start:2900-2904 --press a:3020-3024)
}
