# Scenario "luigi" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# luigi: play as Luigi: LUIGI GAME on the player screen, intro, map, Yoshi's Island 1;
#   there the menu's PLAYER row switches to Mario and back, then LUIGI LOOK to
#   ORIGINAL (if the All-Stars data is there; LUIGI_ASSETS=0 runs without it)
# shellcheck shell=bash disable=SC2034
scenario_args() {
  # LUIGI GAME (down on the player screen), the intro, the map, Yoshi's Island 1. There:
  # open the menu (GAME page, on PLAYER), right = MARIO, START (a shot as Mario), open,
  # right = LUIGI, down to LUIGI LOOK, right = ORIGINAL, START (palette-swap Luigi).
  ARGS=(--frames 3400 --shot ${LUIGI_SHOTS:-560,600,800,2450,2650,2780,2900,3060,3122,3160,3224,3260,3399}
        "${INTRO[@]}" --press right:2900-3100
        --press b:3070-3085
        --touch 160,120:3110-3112 --press right:3118-3120 --press start:3124-3126
        --touch 160,120:3200-3202 --press right:3208-3210 --press down:3214-3216
        --press right:3220-3222 --press start:3226-3228)
}
