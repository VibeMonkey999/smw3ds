# Scenario "reset" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# reset: play, walk into Yoshi's Island 1, GAME page: RESET GAME twice (title screen),
#   then SAVE page: UNDO RESET (back in the level)
# shellcheck shell=bash disable=SC2034
scenario_args() {
  # In Yoshi's Island 1 (walked right a bit): open the menu (GAME page), down past the
  # PLAYER/LUIGI rows, PLAY WITH MENU, WHILE PLAYING, MENU THEME and CHANGE ROM to RESET
  # GAME (HALLOWEEN PALETTE is locked: hidden), A (PRESS AGAIN), A: the game resets and
  # the menu hides. Title screen; open again, R x4 to SAVE, down 3 times to UNDO RESET,
  # A, START: back in the level where Mario was.
  DOWNS=()
  for i in $(seq 0 $((3 + LUIGI_ROWS))); do DOWNS+=(--press down:$((3064 + i * 5))-$((3066 + i * 5))); done
  A1=$((3065 + (4 + LUIGI_ROWS) * 5))  # after the last down
  ARGS=(--frames 3800 --shot $((A1 - 2)),$((A1 + 6)),$((A1 + 20)),3250,3480,3575,3590,3640,3799
        "${INTRO[@]}" --press right:2900-3040
        --touch 160,120:3060-3062 "${DOWNS[@]}" --press a:$A1-$((A1 + 2)) --press a:$((A1 + 10))-$((A1 + 12))
        --touch 160,120:3500-3502 --press r:3510-3512 --press r:3518-3520
        --press r:3526-3528 --press r:3534-3536 --press down:3544-3546
        --press down:3550-3552 --press down:3556-3558 --press a:3580-3582
        --press start:3600-3602)
}
