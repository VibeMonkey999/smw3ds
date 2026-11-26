# Scenario "favdefaults" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# favdefaults: CHEATS page, ITEM BOX list with the default favorites (orb, cloud, Yoshi,
#   blue Koopa), the last one set and dropped with SELECT (smw.ini printed at the end)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 1: ITEM BOX, A opens its list (on 01 MUSHROOM, the
  # FAVORITES above it), up twice (00 EMPTY, then the last favorite: 93 BLUE KOOPA), A
  # sets it; START, SELECT drops it.
  ARGS=(--frames 3200 --shot 2930,2940,2946,2952,2990,3020,3060,3199
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        --press down:2918-2920 --press a:2924-2926 --press up:2934-2936
        --press up:2940-2942 --press a:2946-2948
        --press start:2970-2972 --press select:3000-3001)
}
scenario_after() {
  echo "smw.ini [Cheats]:"
  sed -n '/^\[Cheats\]/,$p' "$SD/3ds/smw3ds/smw.ini" || true
}
