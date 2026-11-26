# Scenario "cheats" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# cheats: CHEATS page: the PLAYER cheats with the buttons
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 1 (menu open, game paused; L L from GAME), PLAYER rows
  # with the buttons: cape, mushroom in the box (A opens the list on it, A sets it),
  # (LOCK ITEM BOX skipped), Yoshi (next
  # room), 99 lives, time 999, stop time, infinite lives, invincible, moon jump; START,
  # walk, hold B (moon jump: Mario keeps rising); then the invalid power-up 4 (L R puts
  # the cursor back on top).
  STEPS=()
  for i in $(seq 0 7); do
    o=$((i ? 6 : 0))  # after the item box: one more down over LOCK ITEM BOX (2938)
    STEPS+=(--press down:$((2926 + i * 12 + o))-$((2928 + i * 12 + o)) --press a:$((2932 + i * 12 + o))-$((2934 + i * 12 + o)))
  done
  STEPS+=(--press a:2936-2937 --press down:2938-2940)
  ARGS=(--frames 3700 --shot 2915,3025,3060,3230,3260,3300,3434,3600,3699
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        --press a:2920-2922 "${STEPS[@]}"
        --press start:3030-3032 --press right:3100-3390 --press b:3200-3300
        --touch 160,120:3400-3402 --press l:3406-3408 --press r:3412-3414
        --press right:3418-3420 --press right:3424-3426 --press a:3430-3432 --press start:3436-3438
        --press right:3450-3690 --press b:3500-3510)
}
