# Scenario "amkswitch" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# amkswitch: "amkhack" on the Old 3DS model with the menu shown while playing (PLAY WITH
#   MENU) on its DEBUG page, and the footer's C1 button touched while the music plays:
#   audio moves to the main core (MAIN) and back to core 1, live (issue 20261205-115307).
#   Frames 1200-1220: 50 -> 40 -> 30 % -> MAIN; 2000-2030: 80 -> 70 -> 60 -> 50 % (core 1);
#   2850-2870: 40 -> 30 % -> MAIN until the end. The screenshots' bottom screens show the
#   button and the AUDIO line (core, MAX, UND, Q); the audio per second as in amkhack (the
#   music must go on through every switch). AMK_HACK=... as there.
# shellcheck shell=bash disable=SC2034
# shellcheck source=amkhack.sh
. "$SCENARIOS/amkhack.sh"
SCEN_INI=$'[Menu]\nPage = debug\nDebugLive = on\nWhilePlaying = on'
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
eval "amkhack_scenario_args() $(declare -f scenario_args | tail -n +2)"

scenario_args() {
  MODEL=old
  local SHOTS="${SHOTS:-1150,1500,1950,2400,2840,2999}"
  amkhack_scenario_args
  local b="--touch 220,226"  # the C1 button (menu_3ds.c, PageDebug)
  # shellcheck disable=SC2206
  ARGS+=($b:1200-1202 $b:1210-1212 $b:1220-1222
         $b:2000-2002 $b:2010-2012 $b:2020-2022 $b:2030-2032
         $b:2850-2852 $b:2860-2862 $b:2870-2872)
}
