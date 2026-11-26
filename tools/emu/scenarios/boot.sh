# Scenario "boot" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# boot: run 10 s to the title screen
# shellcheck shell=bash disable=SC2034
scenario_args() {
  ARGS=(--frames 600 --shot 120,599)
}
