# Scenario "ride" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# ride: WIDESCREEN display mode; inside the level Mario rides right at TEST_RIDE (default 2)
#   pixels per frame at window height 100 with a star (TEST_RIDE build, test_level.h; as
#   ppu_check --ride): through a whole level to its end, for what spawns where (YI3's
#   swinging platforms, Donut Plains 3's grey platforms). TEST_LEVEL=..., RUN_LEVEL=...,
#   TEST_STEREO=left|right and SHOTS=... as with "play"; the level is on screen from about
#   frame 2850, 2 pixels per frame from there (FRAMES=...: run length without SHOTS' end).
# shellcheck shell=bash disable=SC2034
SCEN_INI=$'[Display]\nMode = widescreen'  # unless SMW_INI says else
SCEN_SHEET_FULL=1
SCEN_BUILD_ARGS=(TEST_RIDE="${TEST_RIDE:-2}")
scenario_args() {
  ARGS=(--frames "${FRAMES:-5400}" --shot "${SHOTS:-3000,3600,4200,4800,5399}" "${INTRO[@]}")
}
