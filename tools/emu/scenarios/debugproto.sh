# Scenario "debugproto" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# debugproto: DEBUG MODE's features from the localization prototype, the cheat on from
#   smw.ini (DEBUG=0: off, the same input, to compare). PART=level (default): in Yoshi's
#   Island 2, SELECT with Up held three times (big, cape, fire), and the timer poked to 9
#   (it runs out: Mario lives with the cheat, dies without). PART=map: SELECT on the map
#   three times (Yoshi colors), then into Yoshi's Island 2. PART=cutscene: castle 1's
#   cutscene (TEST_EXIT=8 build), L+R (again), then L+R+Up (castle 2's). HELP=1: with
#   DEBUG CONTROLS on (the controls on the bottom screen).
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
SCEN_INI=$'[Cheats]\nDebugMode = '"$([ "${DEBUG:-1}" = 1 ] && echo on || echo off)"
# HELP=1: DEBUG CONTROLS on too, the controls on the bottom screen while playing
[ "${HELP:-0}" = 1 ] && SCEN_INI+=$'\nDebugControls = on'
case "${PART:-level}" in
  cutscene)
    SCEN_NAME=smw3ds-testcutscene1
    SCEN_BUILD_ARGS=(TEST_EXIT=8 TEST_CUTSCENE=1)
    ;;
  level)
    # Time 009 in the 30th frame of the level: 9 x 40 frames later it runs out.
    SCEN_INI+=$'\n[Menu]\nTestPoke = 30:F31=0,30:F32=0,30:F33=9'
    ;;
esac
scenario_args() {
  case "${PART:-level}" in
    level)
      ARGS=(--frames 3400 --shot "${SHOTS:-2960,3000,3040,3080,3200,3300,3399}" "${INTRO[@]}"
            --press up:2940-3070 --press select:2970-2972 --press select:3010-3012
            --press select:3050-3052)
      ;;
    map)
      ARGS=(--frames 3000 --shot "${SHOTS:-2470,2520,2560,2600,2999}" "${INTRO[@]:0:10}"
            --press select:2500-2502 --press select:2540-2544 --press select:2580-2582
            --press right:2620-2624 --press a:2700-2704)
      ;;
    cutscene)
      ARGS=(--frames 4300 --shot "${SHOTS:-3100,3300,3420,3600,3800,3950,4100,4299}" "${INTRO[@]}"
            --press l:3330-3340 --press r:3330-3340
            --press l:3830-3840 --press r:3830-3840 --press up:3825-3845)
      ;;
  esac
}
