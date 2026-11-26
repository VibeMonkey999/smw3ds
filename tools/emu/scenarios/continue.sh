# Scenario "continue" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# continue: with KEEP_SAVES=1 after a run that saved: load file A and show the overworld
# shellcheck shell=bash disable=SC2034
SCEN_FULL_INTRO=1  # loads the save file from the title screen itself
scenario_args() {
  # With KEEP_SAVES=1 after a run that saved: load file A and show the overworld.
  ARGS=(--frames 1300 --shot 700,1000,1299
        --press start:420-424 --press a:540-544 --press a:620-624)
}
