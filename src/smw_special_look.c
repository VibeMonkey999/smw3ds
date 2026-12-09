// Option to turn off the Special World "passed" look.
//
// After Funky is beaten, bit 7 of ow_level_tile_settings[73] makes the game use autumn
// overworld palettes, the GFX31 sprite set (mask Koopas, Pumpkin Plants), yellow/blue
// Koopas instead of green/red, and a few other cosmetic changes. The bit is also save
// data (Funky's "beaten" bit) that the overworld reads, so it is never cleared: the
// SMW_SPECIAL_WORLD_LOOK(site) test at those places (src/smw_rtl.h) asks this file instead.
//
// The palettes, the GFX file and the Koopa IDs are all chosen when a map, level or room
// loads. Changing the answer in the middle of a level would mix the two looks (mask-Koopa
// graphics on green Koopas), so a change of the option is only picked up outside the
// overworld (game mode 0x0E) and level (0x14) main loops, i.e. at the next load.
//
// Only built with SMW_SPECIAL_WORLD_LOOK_OPTION (3DS); without it, the macro is the
// original test and this file is empty.
#include "types.h"
#include "smw_rtl.h"
#include "variables.h"

#ifdef SMW_SPECIAL_WORLD_LOOK_OPTION

bool g_smw_special_look_option = true;
static bool g_special_look_applied = true;

bool SmwSpecialWorldLook(bool passed) {  // passed: the game's test (SMW_SPECIAL_WORLD_PASSED)
  if (misc_game_mode != 0x0E && misc_game_mode != 0x14)
    g_special_look_applied = g_smw_special_look_option;
  return passed && g_special_look_applied;
}

#endif  // SMW_SPECIAL_WORLD_LOOK_OPTION
