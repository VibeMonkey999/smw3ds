# Scenario "event" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# event: enter Yoshi's Island 2, leave it 2 s later as if beaten (TEST_EXIT=1 build),
#   screenshot every frame of the overworld path reveal (EVENT_SHOTS=FROM-TO)
# shellcheck shell=bash disable=SC2034
SCEN_NAME=smw3ds-testexit  # the Makefile names TEST_EXIT builds this, whatever else is set
SCEN_BUILD_ARGS=(TEST_EXIT=1)  # 2 s into the level, exit as if beaten
scenario_args() {
  # Overworld path reveal after the level (Yoshi's Island 2's event): every frame.
  ARGS=(--frames 3200 "${INTRO[@]}" --shots ${EVENT_SHOTS:-2980-3199})
}
