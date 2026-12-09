# Scenario "amkow" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# amkow: "amkhack" left on the hack's first overworld: power-on, title, file select, the
#   intro message closed (A at 2250), then no level is entered: the overworld's song until
#   AMK_FRAMES (default 4200; a few steps left and right from 3300). With PROFILE=1 (and
#   "old") every second is a line of profile.txt; printed at the end: SPC, C, DSP (ms per
#   audio block), AUDIO/MAX (ms per frame), UND (underruns), FPS. For an older AddMusic
#   hack's overworld, e.g. Windows Mario World's (AMK_HACK=<survey>/10412-windows/hack.dat;
#   the development notes 2026-12-08). Hacks whose intro needs other presses may enter a level instead.
# shellcheck shell=bash disable=SC2034
AMK_FRAMES="${AMK_FRAMES:-4200}"
# shellcheck source=amkhack.sh
. "$SCENARIOS/amkhack.sh"
eval "amkhack_scenario_args() $(declare -f scenario_args | tail -n +2)"
eval "amkhack_scenario_after() $(declare -f scenario_after | tail -n +2)"

scenario_args() {
  amkhack_scenario_args
  ARGS=(--frames "$AMK_FRAMES" --shot "${SHOTS:-1900,2600,3200,$((AMK_FRAMES - 1))}"
        --press start:420-424 --press a:540-544 --press a:620-624 --press a:2250-2258
        --press left:3300-3340 --press right:3500-3540 --press left:3700-3740)
}

scenario_after() {
  amkhack_scenario_after
  local p="$SD/3ds/smw3ds/profile.txt"
  [ -s "$p" ] || return 0
  echo "amkow: per second (profile.txt): mode, SPC/C/DSP ms per block, AUDIO/MAX ms per frame, UND, FPS"
  awk '{o = ""; m = 0
        for (i = 1; i <= NF; i++)
          if ($i ~ /^(FPS|AUDIO|UND|SPC|C|DSP)=/ || ($i ~ /^MAX=/ && !m++)) o = o " " $i
        printf "  %2d s: mode %s%s\n", NR, $5, o}' "$p"
}
