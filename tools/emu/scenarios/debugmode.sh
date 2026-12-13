# Scenario "debugmode" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# debugmode: CHEATS page: DEBUG MODE on, then in Yoshi's Island 2 L+A twice (the game's
#   debug free movement, mode 2): up, then right with Y through the level; L+A once more
#   (mode 0): Mario falls again; then START and SELECT held: the level exits as beaten
#   (debug exit; SECRET=1: B held too, the secret exit) and the map shows its event
#   (DEBUG=0: the same input with the cheat left off)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 2 (menu open, game paused; L L from GAME), the cursor
  # on POWER-UP: 11 rows down to DEBUG MODE (the last PLAYER row), A, START.
  local keys=() i
  for i in $(seq 0 10); do
    keys+=(--press down:$((2920 + i * 8))-$((2922 + i * 8)))
  done
  [ "${DEBUG:-1}" = 1 ] && keys+=(--press a:3005-3007)
  [ "${SECRET:-0}" = 1 ] && keys+=(--press b:3480-3500)
  ARGS=(--frames 3900 --shot "${SHOTS:-3004,3060,3140,3280,3440,3500,3600,3750,3899}"
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        "${keys[@]}" --press start:3011-3013
        --press l:3030-3070 --press a:3040-3042 --press a:3055-3057
        --press up:3075-3135
        --press right:3140-3420 --press y:3140-3420
        --press l:3430-3450 --press a:3440-3442
        --press start:3470-3472 --press select:3480-3500)
}
