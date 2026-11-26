# Scenario "owscroll" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# owscroll: main map (TEST_OW, default 0x15): START free-scroll down (OWSCROLL_DIR) until
#   Mario is off screen, START again, every 2nd frame of the view scrolling back
# shellcheck shell=bash disable=SC2034
TEST_OW="${TEST_OW:-0x15}"
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # Main map (TEST_OW, default Donut Plains 1): START, hold down until Mario is off
  # screen, START again: the view scrolls back to Mario (a screenshot every 2nd frame).
  # OWSCROLL_DIR=left|right|up scrolls that way instead.
  MODEL=old
  SHOTS=()
  for f in $(seq 2690 2 3150); do SHOTS+=("$f"); done
  ARGS=(--frames 3200 --shot "$(IFS=,; echo "${SHOTS[*]}")" "${INTRO[@]:0:10}"
        --press start:2700-2702 --press "${OWSCROLL_DIR:-down}":2710-2820 --press start:2850-2852)
}
