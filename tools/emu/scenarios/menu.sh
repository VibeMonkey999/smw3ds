# Scenario "menu" of tools/emu-test.sh (sourced by it; see "Scenarios" there).
# menu: play, then every bottom-screen menu page, a save state saved and loaded from
#   the touch screen, and one saved with the SELECT+R hotkey
# shellcheck shell=bash disable=SC2034
SCEN_SHEET_FULL=1  # contact sheet with both screens at full size
scenario_args() {
  # The menu with the buttons, in Yoshi's Island 1: open (touch, game pauses), R R to
  # SOUND, down to VOLUME, right/left (-5), R R to SAVE, down to SAVE STATE, A, HIDE
  # (touch), walk, open and LOAD STATE (Mario goes back), the ZL hotkey (New 3DS
  # default; the screen lights up with the message), L to PAD, SNES A remapped to the
  # 3DS X button, R R R to DEBUG, START.
  ARGS=(--frames 3760 --shot 2890,2910,2935,2985,3045,3290,3345,3395,3435,3545,3665,3759
        "${INTRO[@]}"
        --touch 160,120:2900-2902 --press r:2912-2914 --press r:2920-2922
        --press down:2950-2952 --press right:2960-2962 --press left:2970-2972
        --press r:3000-3002 --press r:3010-3012 --press down:3020-3022 --press a:3030-3032
        --touch 286,228:3060-3062 --press right:3100-3250
        --touch 160,120:3300-3302 --press down:3310-3312
        --press a:3330-3332 --press start:3360-3362
        --press zl:3420-3423
        --touch 160,120:3460-3462 --press l:3480-3482 --press a:3500-3502 --press x:3520-3524
        --press start:3560-3562
        --touch 160,120:3600-3602 --press r:3620-3622 --press r:3630-3632 --press r:3640-3642
        --press start:3680-3682)
}
