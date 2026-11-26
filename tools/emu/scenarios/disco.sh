# Scenario "disco" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# disco: Yoshi's Island 1 enters the disco-ball room (sublevel 0x1BD, TEST_LEVEL/RUN_LEVEL
#   0x11BD): walk right to the step under the light switch, jump to turn the light on
#   (the spotlight: a color window per line, ~100 bands), stay there. For renderer timing
#   (PROFILE=1 ... disco old: from frame ~3800 on) and comparisons.
#   (SHOTS=... picks the screenshots, in frames from power-on)
# shellcheck shell=bash disable=SC2034
TEST_LEVEL="${TEST_LEVEL:-0x105}"
RUN_LEVEL="${RUN_LEVEL:-0x11BD}"
scenario_args() {
  ARGS=(--frames "${DISCO_FRAMES:-4800}" --shot "${SHOTS:-3000,3300,3600,3900,4200,4500,4799}"
        "${INTRO[@]}" --press right:2900-"${DISCO_WALK_TO:-4799}"
        --press b:3700-3712)
}
