# Scenario "itembox" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# itembox: CHEATS page: the ITEM BOX list stepped through every value (full sprite names)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 1: ITEM BOX, A opens its list (on 01 MUSHROOM), down
  # held, so the cursor runs down every value (sprite_names.c's full names) to the end;
  # a screenshot every 24 frames (6 rows: a new screen each).
  ARGS=(--frames 3800 --shot "$(seq -s, 2915 24 3795)"
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        --press down:2918-2920 --press a:2924-2926 --press down:2930-3795)
}
