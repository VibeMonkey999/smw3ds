# Scenario "itemlock" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# itemlock: CHEATS page: lock the item box on a feather, then drop it with SELECT 3 times
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 1: ITEM BOX, A opens its list (on 01 MUSHROOM), three
  # down (04 FEATHER), A sets it; LOCK ITEM BOX on (A), START; then SELECT three times:
  # each drop falls and the box stays full.
  ARGS=(--frames 3500 --shot 2946,2966,2990,3010,3025,3045,3080,3140,3165,3200,3320,3360,3499
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        --press down:2918-2920 --press a:2924-2926 --press down:2930-2932
        --press down:2936-2938 --press down:2942-2944 --press a:2948-2950
        --press down:2954-2956 --press a:2960-2962
        --press start:2970-2972
        --press select:3000-3001 --press select:3150-3151 --press select:3300-3301)
}
