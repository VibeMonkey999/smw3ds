# Scenario "ow" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# ow: to the overworld and stay there (Old 3DS settings); TEST_OW=0x15 for Donut Plains
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Menu]\nPage = debug\nDebugLive = on'  # the menu on its debug page (frame times)
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  MODEL=old
  ARGS=(--frames 3600 --shot 2600,3000,3599 "${INTRO[@]:0:10}")
}
