# Scenario "credits" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# credits: YI1 jumps to the ending: CREDITS=rollcall (enemies), cinema, thankyou (Yoshi's
#   House), theend, or castle (CUTSCENE=1-7)
# shellcheck shell=bash disable=SC2034
case "${CREDITS:-rollcall}" in
  cinema) N=4 ;;
  thankyou) N=11 ;;
  theend) N=12 ;;
  castle) N=8 ;;
  *) N=3 ;;
esac
if [ $N = 8 ]; then  # a castle's cutscene: CUTSCENE=1-7 (castle number, default 1)
  SCEN_NAME=smw3ds-testcutscene${CUTSCENE:-1}
  SCEN_BUILD_ARGS=(TEST_EXIT=8 TEST_CUTSCENE="${CUTSCENE:-1}")
else
  SCEN_NAME=smw3ds-testending$N
  SCEN_BUILD_ARGS=(TEST_EXIT=$N)  # 2 s into the level, the ending
fi
SCEN_INI=$'[Menu]\nTheme = level'  # unless SMW_INI says else
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # Yoshi's Island 1 jumps 2 s in to the ending (TEST_EXIT=3/4 build): CREDITS=rollcall
  # (default) the enemy roll call, CREDITS=cinema the credits with Mario and Peach,
  # CREDITS=thankyou Yoshi's House (THANK YOU ~1000 frames in), CREDITS=theend THE END;
  # CREDITS=castle a castle's cutscene instead (TEST_EXIT=8, CUTSCENE=1-7). LEVEL
  # theme unless SMW_INI says else; a screenshot every FADE_STEP (30) frames.
  ARGS=(--frames $((${FADE_TO:-4500} + 1))
        --shot "$(seq -s, "${FADE_FROM:-2900}" "${FADE_STEP:-30}" "${FADE_TO:-4500}")" "${INTRO[@]}")
}
