# Scenario "lists" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# lists: CHEATS page: the ITEM BOX list (page, pick, reopen, B back), then the GO TO list
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # CHEATS page on the overworld: ITEM BOX, A opens its list (on 01 MUSHROOM), right
  # pages down it 17 times (past the blocked 56-8C line), down twice, A sets that item;
  # A opens the list again (on it), B goes back. Then down to GO TO, A opens the level
  # list, right twice, A goes there; START, and Mario stands on that level.
  PAGES=(); DOWNS=()
  for i in $(seq 0 16); do PAGES+=(--press right:$((2518 + i * 6))-$((2520 + i * 6))); done
  for i in $(seq 0 10); do DOWNS+=(--press down:$((2686 + i * 6))-$((2688 + i * 6))); done
  ARGS=(--frames 3000 --shot 2498,2512,2560,2590,2620,2638,2652,2664,2676,2752,2764,2776,2788,2800,2816,2999
        "${INTRO[@]:0:10}" --touch 160,120:2480-2482 --press l:2486-2488 --press l:2492-2494
        --press down:2500-2502 --press a:2506-2508 "${PAGES[@]}"
        --press down:2626-2628 --press down:2632-2634 --press a:2644-2646
        --press a:2656-2658 --press b:2668-2670 "${DOWNS[@]}"
        --press a:2756-2758 --press right:2768-2770 --press right:2780-2782
        --press a:2792-2794 --press start:2806-2808)
}
