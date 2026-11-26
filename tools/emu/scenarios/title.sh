# Scenario "title" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# title: from power-on to the title screen and its demo, in the WIDESCREEN display mode
#   unless SMW_INI says else (SHOTS=... picks the screenshots, in frames from power-on).
#   For the title's first frames (the opening circle) and a picture of the wide title.
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Display]\nMode = widescreen'
SCEN_FULL_INTRO=1  # the title screen is what the fast start skips
SCEN_SHEET_FULL=1
scenario_args() {
  ARGS=(--frames 900 --shot "${SHOTS:-300,320,340,360,380,400,450,600,899}")
}
