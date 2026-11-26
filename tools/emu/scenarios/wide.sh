# Scenario "wide" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# wide: the WIDESCREEN display mode (docs/ARCHITECTURE.md, "Widescreen"): the overworld with
#   its border to the screen's edges, a level's start (the view at the level's edge), the
#   level scrolling (view around the player, enemies in the margins); both screens.
#   TEST_LEVEL=..., TEST_STEREO=left|right and SHOTS=... as with "play".
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Display]\nMode = widescreen'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  ARGS=(--frames 3400 --shot "${SHOTS:-2700,2900,3100,3250,3399}"
        "${INTRO[@]}" --press right:2900-3399 --press y:2900-3399 --press b:3100-3115 --press b:3250-3265)
}
