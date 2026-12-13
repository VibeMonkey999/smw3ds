# Scenario "l2cycle" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# l2cycle: WIDESCREEN, enter the TEST_LEVEL / RUN_LEVEL level (YI1) and stand still for
#   ~1250 frames, a screenshot every 24: a room whose layer 2 a sprite moves up and down
#   over its whole cycle (Wendy's Castle 0x0D4 ~1000 frames, Valley of Bowser 2 0x115 ~600):
#   the tall view's extra rows at layer 2's ends (docs/ARCHITECTURE.md "Tall view").
#   SHOTS=... as with "play".
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Display]\nMode = widescreen'  # unless SMW_INI says else
scenario_args() {
  ARGS=(--frames 4150 --shot "${SHOTS:-$(seq -s, 2900 24 4149)}" "${INTRO[@]}")
}
