# Scenario "hang" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# hang: the frame watchdog (src/platform/3ds/watchdog_3ds.c). A TEST_HANG build loops forever
#   in game frame HANG_AT (default 2600, the overworld after the intro; counted from power-on,
#   so not with the fast start: its in-game state is loaded at frame 180); about 5 s
#   later the watchdog shows the error screen on the bottom screen (both screens on the
#   sheet: the top keeps the last picture), the sound stops, and START would exit.
# shellcheck shell=bash disable=SC2034
HANG_AT="${HANG_AT:-2600}"
SCEN_NAME=smw3ds-testhang
SCEN_FULL_INTRO=1
SCEN_BUILD_ARGS=(TEST_HANG="$HANG_AT")
SCEN_SHEET_FULL=1      # the error is on the bottom screen

scenario_args() {
  ARGS=(--frames $((HANG_AT + 600)) --shot "${SHOTS:-$((HANG_AT - 10)),$((HANG_AT + 200)),$((HANG_AT + 400)),$((HANG_AT + 599))}"
        "${INTRO[@]}")
}
