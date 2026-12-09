# Scenario "amkstall" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# amkstall: "amkhack" on the Old 3DS model with the menu's DEBUG page live: the frame rate
#   and the time of the hack's AddmusicK 65816 side around its song changes (title,
#   intro, overworld, level). With PROFILE=1 every second (60 frames) is a line of
#   profile.txt (FPS, MISSED, A65 = the 65816 side per frame, LOGIC, BUSYMAX, LOCKW = the
#   longest wait for the APU lock); printed at the end, seconds under 58.5 fps marked. AMK_C=off: the same run with AddmusicK's
#   routines emulated ("[Menu] AmkC = off", the old path), for the before/after
#   (src/smw_amk_c.c; the development notes 2026-12-05). AMK_HACK=... as in amkhack.
# shellcheck shell=bash disable=SC2034
# shellcheck source=amkhack.sh
. "$SCENARIOS/amkhack.sh"
SCEN_INI=$'[Menu]\nPage = debug\nDebugLive = on'
[ "${AMK_C:-on}" = off ] && SCEN_INI+=$'\nAmkC = off'
SCEN_SHEET_FULL=1  # both screens: the DEBUG page's numbers
eval "amkhack_scenario_args() $(declare -f scenario_args | tail -n +2)"
eval "amkhack_scenario_after() $(declare -f scenario_after | tail -n +2)"

scenario_args() {
  MODEL=old
  local SHOTS="${SHOTS:-200,1650,1780,2960,2999}"
  amkhack_scenario_args
}

scenario_after() {
  amkhack_scenario_after
  local p="$SD/3ds/smw3ds/profile.txt"
  if [ -s "$p" ]; then
    echo "amkstall: per second (profile.txt): FPS, MISSED, A65 (AddmusicK's 65816 side, ms per frame), LOGIC, BUSYMAX, LOCKW"
    awk '{fps = ""; a = ""; l = ""; b = ""; m = ""; w = ""
          for (i = 1; i <= NF; i++) {
            if ($i ~ /^FPS=/) fps = substr($i, 5)
            if ($i ~ /^A65=/) a = substr($i, 5)
            if ($i ~ /^LOGIC=/) l = substr($i, 7)
            if ($i ~ /^BUSYMAX=/) b = substr($i, 9)
            if ($i ~ /^MISSED=/) m = substr($i, 8)
            if ($i ~ /^LOCKW=/) w = substr($i, 7)
          }
          printf "  %2d s: mode %s FPS %s MISSED %s A65 %s LOGIC %s BUSYMAX %s LOCKW %s%s\n", NR, $2, fps, m, a, l, b, w,
                 (fps < 58.5 ? "  <-" : "")}' "$p"
  else
    echo "amkstall: no profile.txt (PROFILE=1 for the per-second numbers)"
  fi
}
