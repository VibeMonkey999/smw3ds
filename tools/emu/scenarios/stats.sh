# Scenario "stats" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# stats: play, on Old 3DS settings, with the menu on its debug page (frame times)
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Menu]\nPage = debug\nDebugLive = on'  # the menu on its debug page (frame times)
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  MODEL=old
  ARGS=(--frames 3600 --shot 1000,2000,3000,3599
        "${INTRO[@]}" --press right:2900-3599 --press b:3100-3115 --press b:3250-3265)
}
