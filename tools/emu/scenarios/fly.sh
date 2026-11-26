# Scenario "fly" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# fly: play, but Yoshi's Island 1 enters Donut Plains 1 (TEST_LEVEL, default 0x015)
#   with the cape (TEST_POWERUP=2), and the level plays a scripted cape flight
#   (TEST_FLY=1, see test_level.h): run, take off, pull up and dive. A screenshot
#   every 2nd frame of the flight. Not combinable with COMPARE=1; for that, build
#   with COMPARE=1 COMPARE_IN_AIR=1 TEST_LEVEL=0x015 TEST_POWERUP=2 TEST_FLY=1.
# shellcheck shell=bash disable=SC2034
TEST_LEVEL="${TEST_LEVEL:-0x015}"
TEST_POWERUP="${TEST_POWERUP:-2}"
SCEN_BUILD_ARGS=(TEST_FLY=1)
scenario_args() {
  # The flight itself comes from TEST_FLY (game frames), so only the intro is scripted.
  ARGS=(--frames 3200 --shot 2800,"$(seq -s, 2940 2 3160)" "${INTRO[@]}")
}
