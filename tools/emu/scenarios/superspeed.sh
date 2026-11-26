# Scenario "superspeed" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# superspeed: CHEATS page: SUPER SPEED on, then run right through Yoshi's Island 2 with
#   short jumps (SUPER_SPEED=0: the same input with the cheat left off, to compare;
#   INVINCIBLE=1: INVINCIBLE on too, so the run goes on through enemies into walls)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 2 (menu open, game paused; L L from GAME), the cursor
  # on POWER-UP: 10 rows down to SUPER SPEED (the last PLAYER row; INVINCIBLE is the 8th
  # down), A, START. Then hold right and Y (run), jumping now and then.
  local keys=() i
  for i in $(seq 0 9); do
    keys+=(--press down:$((2920 + i * 8))-$((2922 + i * 8)))
  done
  local jumps=()  # a short jump every 75 frames
  for i in $(seq 3080 75 3680); do
    jumps+=(--press b:$i-$((i + 12)))
  done
  [ "${INVINCIBLE:-0}" = 1 ] && keys+=(--press a:2981-2983)
  [ "${SUPER_SPEED:-1}" = 1 ] && keys+=(--press a:2997-2999)
  ARGS=(--frames 3700 --shot "${SHOTS:-2996,3040,3080,3120,3160,3200,3240,3280,3320,3360,3400,3699}"
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        "${keys[@]}" --press start:3003-3005
        --press right:3010-3699 --press y:3010-3699
        "${jumps[@]}")
}
