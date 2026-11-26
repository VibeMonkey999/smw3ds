# Scenario "favorites" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# favorites: CHEATS page, ITEM BOX list: X adds and removes favorites (smw.ini printed
#   at the end)
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page in Yoshi's Island 1, ITEM BOX list (A; on 01 MUSHROOM): X adds 01, down,
  # X adds 02, down 2, X adds 04, right 2 (a screen each), X adds that invalid value;
  # B, A opens the list again (on 01 in FAVORITES), down, X removes 02 (the cursor is
  # then on 04), A sets 04 FEATHER; START. A key every 6 frames, a screenshot after
  # each A/B/X. SMW_INI=$'[Cheats]\nItemBoxFavorites = 01, 35' starts with favorites
  # (as a later playthrough would).
  KEYS=(down a x down x down down x right right x b a down x a start)
  STEPS=(); SHOTS=2915; t=2918
  for k in "${KEYS[@]}"; do
    STEPS+=(--press "$k:$t-$((t + 2))")
    case "$k" in a|b|x) SHOTS+=",$((t + 5))" ;; esac
    t=$((t + 6))
  done
  ARGS=(--frames $((t + 120)) --shot "$SHOTS,$((t + 100))"
        "${INTRO[@]}" --touch 160,120:2900-2902 --press l:2906-2908 --press l:2912-2914
        "${STEPS[@]}")
}
scenario_after() {
  echo "smw.ini [Cheats]:"
  sed -n '/^\[Cheats\]/,$p' "$SD/3ds/smw3ds/smw.ini" || true
}
