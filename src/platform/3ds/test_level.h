// Test helper: makes Yoshi's Island 1 and 2 on the overworld enter another level, so the
// scripted emulator/PC tests can reach any level (e.g. 0x009 = Donut Plains 2) without a
// save file. Used by the TEST_LEVEL=... 3DS build and tools/ppu-check (--level).
// Call before every game frame with the game's RAM. Single player only.
// Limit: ghost houses and castles only reach their no-Yoshi entrance scene; the level after
// it loads as the wrong level (the reload reads overworld state this doesn't fake). To get
// inside, add 0x1000 (e.g. 0x1101 = Iggy's Castle): the level is then entered like a
// sublevel, through the door below (its main entrance, without the entrance scene).
//
// Sublevels (rooms that aren't on the overworld, e.g. 0x1F6 = Iggy's boss room): YI1/YI2
// are entered as themselves, then 40 frames into a level entered from the overworld (not
// the intro level) Mario "takes a door" to the
// room: every screen exit points at it, then the game's own door code path runs
// (counter_sublevels_entered++, game mode 0x0F, as IncrementSublevelsEnteredAndPrepare-
// ToLoadSublevel in smw_00.c). Rooms that need state set up by the level before them
// (keys, boss defeat flags) may not behave like in the real game.
// A sublevel's translevel (RAM $13BF) is YI's then; bits 16-23 give the one it has in the
// game, written at the door (e.g. 0x1800F8: the Sunken Ghost Ship's Boo room, translevel
// 0x18, which the 3D depths and see-through enemies tell apart by it).
// 0x2000 + N: the door is secondary exit N (0x000-0x1FF) instead, as a pipe whose screen
// exit names it (Lunar Magic's form, $19D8 = 0x06 | high bit): the level and entrance its
// tables give (e.g. 0x012008 in Return to Dinosaur Land: level 0x1C2, issue 20261204-220720).
// 0x8000 + N (with 0x1000): the door is a screen exit to level N's main entrance with Lunar
// Magic's flag bit 3 ($19D8 = 0x0C | high bit): its midway entrance if the level has its own
// midway settings (src/lm_midway.c), else water. E.g. 0x069106 in Logic World.
// 0x4000 + a level on the overworld: the first level tile Mario enters from the overworld
// becomes that level, whatever it is (ROM hacks whose start map has no YI1/YI2 tile; e.g.
// 0x4101 in All in a Day's World: Pom's Cavern, translevel 0x25).
#pragma once
#include "types.h"
#include <stdbool.h>
extern bool g_lunar_magic;  // smw_rtl.c: the data is a Lunar Magic hack's

// level: level number as in Lunar Magic (0x000-0x024 main map, 0x101-0x138 submaps,
// anything else: a sublevel, see above). 0x139-0x13B (translevels 0x5D-0x5F) have no
// overworld tile and no name in the US game, so they're entered as sublevels too: put on
// a tile, the overworld border would read past the level name tables (compare-mode
// mismatch the real game can't reach).
static inline void TestLevel_BeforeFrame(uint8 *ram, int level) {
  static int saved_map = -1, frames_in_level = -1;  // -1: not armed (e.g. the intro level)
  static int first_tile = 0;  // 0x4000: 1 once the overworld was seen, 2 once a tile was taken
  uint8 mode = ram[0x100];  // game mode: 0x0E overworld, 0x0F-0x14 entering/in a level
  uint8 *map = ram + 0x1F11;  // submap of player 1; level number high byte = (map != 0)
  uint8 *tiles = ram + 0xD000;  // overworld tile -> translevel (level data inside levels)
  int sub_trans = level >> 16 & 0xFF;  // the sublevel's translevel (0: leave YI's)
  level &= 0xFFFF;
  bool first = level & 0x4000;  // the first level tile entered
  bool exit_midway = level & 0x8000;  // a screen exit with flag bit 3
  level &= ~0xC000;
  bool secondary = level & 0x2000;  // level: a secondary exit number
  bool sublevel = (level & 0x3000) || !(level <= 0x24 || (level >= 0x101 && level <= 0x138));
  level &= 0xFFF;
  if (sublevel) {
    if (mode == 0x0E) {  // overworld: put the submap back, arm the warp
      if (saved_map >= 0)
        map[0] = saved_map, saved_map = -1;
      frames_in_level = 0;
    } else if (mode == 0x14 && frames_in_level >= 0 && ++frames_in_level == 40) {
      for (int i = 0; i < 0x20; i++) {
        ram[0x19B8 + i] = level & 0xFF;  // misc_subscreen_exit_entrance_number_lo
        // (Lunar Magic: bit 2 = bit 0 is the level's high byte; without it LmHook_LoadLevelInfo_A
        // takes it from $13BF >= 0x25 and loaded level N - 0x100 for N >= 0x100, issue 20261207-151712)
        ram[0x19D8 + i] = secondary ? 0x06 | (level >> 8 & 1) :
                          exit_midway ? 0x0C | (level >> 8 & 1) :
                          g_lunar_magic ? 0x04 | (level >> 8 & 1) : 0;  // misc_subscreen_exit_properties
      }
      ram[0x1B93] = secondary;           // flag_use_secondary_entrance
      saved_map = map[0];
      map[0] = level >= 0x100;           // the level number's high byte
      ram[0x141A]++;                     // counter_sublevels_entered
      if (sub_trans)
        ram[0x13BF] = sub_trans;         // ow_level_number_lo
      ram[0x100] = 0x0F;
      frames_in_level = -1;              // once per level visit
    }
    return;
  }
  uint8 trans = level >= 0x100 ? level - 0xDC : level;
  if (mode == 0x0E) {
    if (first && !first_tile)
      first_tile = 1;
    for (int t = 0; t < 0x800; t++)
      if (tiles[t] == 0x29 || tiles[t] == 0x2A)  // YI1, YI2
        tiles[t] = trans;
  } else if (mode == 0x0F && saved_map < 0) {
    // Entering a level: is it one of those tiles? (same lookup as LoadLevel, smw_05.c)
    uint16 x = ram[0x1F1F] | ram[0x1F20] << 8, y = ram[0x1F21] | ram[0x1F22] << 8;
    int t = (x & 0xF) | 16 * (x & 0x10) | 16 * (y & 0xF) | 32 * (y & 0x10);
    if (map[0] & 0xF)
      t += 0x400;
    if (first_tile == 1)
      tiles[t] = trans, first_tile = 2;
    if (tiles[t] == trans) {
      // The level number's high byte comes from the submap (YI is submap 1), so pretend
      // to be on the main map for 0x0xx levels, until back on the overworld.
      saved_map = map[0];
      map[0] = level >= 0x100;
      if (!map[0])
        tiles[t & 0x3FF] = trans;  // the main map's half of the table
      else
        tiles[(t & 0x3FF) + 0x400] = trans;  // the submaps' half (a hack's YI tile on the main map)
    }
  } else if (mode < 0x0F && saved_map >= 0) {  // back to the overworld: restore first
    map[0] = saved_map;
    saved_map = -1;
  }
}

// Test helper: inside a level, Mario always has power-up `p` (0 small, 1 big, 2 cape,
// 3 fire), so scripted tests can e.g. fly without collecting a feather first.
// Not during player animations (state $71 != 0): the power-down animation with the cape
// still set shows pose 0x46, which the cape code reads past the end of a table (the
// game itself never combines them: DamagePlayer_Hurt clears the power-up first).
static inline void TestPowerup_BeforeFrame(uint8 *ram, int p) {
  if (ram[0x100] == 0x14 && ram[0x71] == 0)  // in a level, player in the normal state
    ram[0x19] = p;
}

// Test helper (TEST_MIDWAY=1, tools/emu-test.sh midway): every level is entered at its
// midway point (the overworld's per-level flag $1EA2 bit 6, as after touching the midway
// tape), and inside levels Mario is invincible as with ppu_check --invincible (star
// power, a death undone, lifted 180 px out of a pit), so a scripted run gets to the
// scenery after the checkpoint.
// (Set only after the overworld was seen, while fading into a level (modes 0x0F/0x10,
// before it loads): the intro and the overworld in the fast-start save state stay as
// without it.)
static inline void TestMidway_BeforeFrame(uint8 *ram) {
  static bool seen_overworld;
  if (ram[0x100] == 0x0E)
    seen_overworld = true;
  if (!seen_overworld)
    return;
  if (ram[0x100] == 0x0F || ram[0x100] == 0x10) {
    for (int i = 0; i < 0x60; i++)
      ram[0x1EA2 + i] |= 0x40;  // ow_level_tile_settings: midway point reached
  } else if (ram[0x100] == 0x14) {
    ram[0x1490] = 0xFF;         // timer_star_power
    if (ram[0x71] == 9)         // player_current_state: dying
      ram[0x71] = 0, ram[0x9D] = 0, ram[0x1496] = 0;
    int y = ram[0x96] | ram[0x97] << 8, cy = ram[0x1C] | ram[0x1D] << 8;
    if ((int16)(y - cy) > 200)
      y -= 180, ram[0x96] = ram[0xD3] = y, ram[0x97] = ram[0xD4] = y >> 8, ram[0x7D] = 0;
  }
}

// Test helper (TEST_RIDE=N, tools/emu-test.sh ride): once the overworld was seen, inside
// levels Mario moves N pixels right per frame at window height 100, with star power and a
// death undone (as ppu_check --ride): through a whole level at a steady speed, the camera
// following him, to see what spawns where without platforming.
static inline void TestRide_BeforeFrame(uint8 *ram, int speed) {
  static bool seen_overworld;
  if (ram[0x100] == 0x0E)
    seen_overworld = true;
  if (!seen_overworld || ram[0x100] != 0x14)
    return;
  int x = (ram[0x94] | ram[0x95] << 8) + speed, y = (ram[0x1C] | ram[0x1D] << 8) + 100;
  ram[0x94] = ram[0xD1] = x, ram[0x95] = ram[0xD2] = x >> 8;
  ram[0x96] = ram[0xD3] = y, ram[0x97] = ram[0xD4] = y >> 8;
  ram[0x7B] = ram[0x7D] = 0, ram[0x1490] = 0xFF;
  if (ram[0x71] == 9)  // player_current_state: dying
    ram[0x71] = 0, ram[0x9D] = 0, ram[0x1496] = 0;
}

// Test helper: a scripted cape flight. Once the overworld has been seen, the first level
// entered gets these inputs, counted in game frames from the moment the level starts
// (so PC and 3DS runs fly exactly the same way): run right with Y, jump with a full
// P-meter, then pull up (left) and dive (right) a few times. Returns the input to use.
static inline uint32 TestFly_Input(const uint8 *ram, uint32 input) {
  enum { B = 1 << 0, Y = 1 << 1, L = 1 << 6, R = 1 << 7 };
  static const struct { int16 from, to; uint16 buttons; } kScript[] = {
    {15, 600, Y}, {15, 235, R}, {135, 195, B}, {236, 255, L}, {256, 305, R},
    {306, 330, L}, {331, 395, R}, {396, 425, L}, {426, 600, R},
  };
  static int t = -1;
  static bool seen_overworld;
  if (ram[0x100] == 0x0E)
    seen_overworld = true;
  if (!seen_overworld || ram[0x100] != 0x14)
    return input;
  t++;  // (keeps counting after the level: the script runs once)
  for (size_t i = 0; i < sizeof(kScript) / sizeof(kScript[0]); i++)
    if (t >= kScript[i].from && t <= kScript[i].to)
      input |= kScript[i].buttons;
  return input;
}

// Test helper: 2 s after entering a level, leave it through the normal exit, as if the
// goal was reached, so the overworld runs that level's event (path reveal). Same RAM
// writes as the game's own palace-switch exit (sub_5B165(1) in smw_05.c). Used by the
// TEST_EXIT=1 3DS build (tools/emu-test.sh event). how = 2: as if Mario crossed the goal
// tape instead (what Spr07B_GoalTape in smw_01.c sets): the goal walk, the palette fade,
// the victory pose and the closing circle (tools/emu-test.sh goal). how = 3: straight to
// the ending's enemy roll call (game mode 0x21 about to load its first screen); how = 4:
// straight to the ending cinema with the credits (cutscene 8, game mode 0x19)
// (tools/emu-test.sh credits CREDITS=rollcall|cinema); how = 5: a message box opens, as
// when Mario hits a message block (tools/emu-test.sh msgbox; a button closes it); how = 6:
// a key enters a keyhole 48 pixels right of Mario, as Spr00E_Keyhole (smw_01.c) sets it:
// the keyhole window, then the secret exit (tools/emu-test.sh keyhole); how = 7: on the
// overworld, once Mario has stood still for 1 s, the save prompt opens, as after a beaten
// castle (UpdateSaveBuffer in smw_04.c) (tools/emu-test.sh saveprompt); how = 8: straight
// to the cutscene after a castle's boss, cutscene SMW3DS_TEST_CUTSCENE (1-7 = castles 1-7,
// default 1) (tools/emu-test.sh credits CREDITS=castle CUTSCENE=7); how = 9: in Bowser's
// room (level mode 0x10, TEST_LEVEL=0x1C7), Bowser is hit 1.5 s into each of his fighting
// phases and after each hit, as by a Mechakoopa (Spr0A0_ActivateBowserBattle_03B0F3 in
// smw_03.c): the tear and the stars over his head, then the next phase, up to the end of
// the battle (tools/emu-test.sh bowser).
// how = 10: 2 s in, Mario jumps into a vine block put above him (tools/emu-test.sh vine).
// how = 11: straight to Yoshi's House after the cinema (game mode 0x1D: the eggs hatch,
// THANK YOU); how = 12:
// straight to THE END (game mode 0x27) (tools/emu-test.sh credits CREDITS=thankyou|theend).
void DespawnNonBossSprites(void);
#ifndef SMW3DS_TEST_CUTSCENE
#define SMW3DS_TEST_CUTSCENE 1
#endif
static inline void TestExit_BeforeFrame(uint8 *ram, int how) {
  static int in_level, standing;
  if (how == 9) {
    static int waited;
    if (ram[0x100] != 0x14 || (ram[0x1925] & 0x1F) != 0x10 || ram[0x9D]) {
      waited = 0;  // not in Bowser's room, or sprites locked
      return;
    }
    for (int k = 0; k < 12; k++) {
      if (ram[0x14C8 + k] != 8 || ram[0x9E + k] != 0xA0)  // status normal, sprite 0xA0
        continue;
      uint8 state = ram[0x151C + k];  // 7-9: fighting phases 1-3
      if (state < 7 || ram[0x14B5]) {  // bowserbattle_var14b5: already hurt
        waited = 0;
        return;
      }
      if (++waited == 90) {
        waited = 0;
        ram[0x14B5] = 76;     // bowserbattle_var14b5
        ram[0x14B3] = 0;      // bowserbattle_var14b3
        ram[0x14B4] = state;  // bowserbattle_var14b4
        ram[0x1DFC] = 40;     // io_sound_ch3
        if (state == 9 && ram[0x187B + k] == 1)  // spr_table187b: the last hit
          DespawnNonBossSprites();
      }
      return;
    }
    return;
  }
  if (how == 7) {
    // Game mode 0x0E: overworld; process $13D9 = 3: standing still; $1B87: prompt.
    standing = ram[0x100] == 0x0E && ram[0x13D9] == 3 ? standing + 1 : 0;
    if (standing == 60)
      ram[0x1B87] = 5;   // pointer_display_overworld_prompt: the save prompt
    return;
  }
  // Game mode 0x14: in a level. $0109: the intro scene (also a level), not this one.
  if (ram[0x100] != 0x14 || ram[0x109]) {
    in_level = 0;
    return;
  }
  if (++in_level == 120 && (how == 3 || how == 4 || how == 8 || how == 11 || how == 12)) {
    // As after a fade-out: black, and the next fade is a fade-in.
    ram[0xDAE] = 0;      // mirror_screen_display_register
    ram[0xDAF] = 0;      // misc_mosaic_direction
    if (how == 3) {
      ram[0x145B] = 1;   // HIBYTE(misc_layer3_yspeed): the roll call's delay, last frame
      ram[0x100] = 0x21; // game mode: delay enemy roll call
    } else if (how == 11) {
      ram[0x13C6] = 8;   // the ending (GameMode1D_LoadYoshisHouse counts it on to 9)
      ram[0x100] = 0x1D; // game mode: load Yoshi's House
    } else if (how == 12) {
      ram[0x13C6] = 9;
      ram[0x1DE9] = 12;  // counter_enemy_rollcall_screen: after the last roll call screen
      ram[0x100] = 0x27; // game mode: load THE END
    } else {
      // misc_currently_active_boss_end_cutscene: the ending, or a castle's cutscene
      ram[0x13C6] = how == 8 ? SMW3DS_TEST_CUTSCENE : 8;
      ram[0x100] = 0x19; // game mode: cutscene
    }
  } else if (in_level == 120 && how == 6) {
    uint16 x = (ram[0x94] | ram[0x95] << 8) + 48, y = ram[0x96] | ram[0x97] << 8;
    ram[0x1434] = 48;    // timer_end_level_via_keyhole
    ram[0x1DFB] = 16;    // io_music_ch1: the keyhole music
    ram[0x13FB]++;       // player_freeze_player_flag
    ram[0x9D]++;         // flag_sprites_locked
    ram[0x1436] = x, ram[0x1437] = x >> 8;  // player_on_tilting_platform_xpos: the keyhole
    ram[0x1438] = y, ram[0x1439] = y >> 8;  // player_on_tilting_platform_ypos
  } else if ((in_level == 120 || in_level == 121) && how == 10) {
    // A vine block two rows above Mario's head, and he jumps into it: block 0x11A (the
    // turn block whose content depends on its column, CheckIfBlockWasHit_Entry3 in
    // smw_00.c: a vine in columns 2, 5, 8, 11, 14 of a screen). Mario is moved to the next
    // such column and gets star power (nothing hurts him while the vine grows). Only in
    // horizontal levels; the block isn't drawn until hit (only the level data changes).
    uint16 x = ram[0x94] | ram[0x95] << 8, y = ram[0x96] | ram[0x97] << 8;
    int bx = (x + 8) >> 4, by = (y >> 4) - 2;
    while ((bx & 15) % 3 != 2)
      bx++;
    if (in_level == 120) {
      uint32 off = 0xC800 + (bx >> 4) * 0x1B0 + by * 16 + (bx & 15);  // as Stereo_Bg1Block
      ram[off] = 0x1A, ram[off + 0x10000] = 0x01;
      ram[0x94] = bx * 16, ram[0x95] = bx * 16 >> 8;
      ram[0x1490] = 0xFF;  // timer_star_power
    } else {
      ram[0x7D] = 0xB0;    // player_yspeed: a jump
    }
  } else if (in_level == 120 && how == 5) {
    ram[0x1426] = 1;     // misc_display_message: the level's first message (smw_01.c)
  } else if (in_level == 120 && how == 2) {
    ram[0x141C] = 0;     // flag_secret_goal_sprite: the normal exit
    ram[0x1DFB] = 12;    // io_music_ch1: the goal music
    ram[0xDDA] = 0xFF;   // misc_music_register_backup
    ram[0x1493] = 0xFF;  // timer_end_level
    ram[0x1490] = 0;     // timer_star_power
  } else if (in_level == 120) {
    ram[0xDD5] = 1;     // misc_exit_level_action: normal exit
    ram[0x1DE9] = 1;    // counter_enemy_rollcall_screen: run the level's event
    ram[0x13CE] = 1;    // flag_got_midpoint: mark the level beaten
    ram[0x100] = 0x0B;  // game mode: fade out to the overworld
  }
}

// TEST_OW=0x15: the first time the overworld shows, Mario is moved onto the main-map tile
// of that translevel (0x15 = Donut Plains 1) and the overworld is loaded again there, to
// test overworld maps other than Yoshi's Island without a save file.
static inline void TestOverworld_BeforeFrame(uint8 *ram, int trans) {
  static bool done;
  if (done || ram[0x100] != 0x0E)  // game mode 0x0E: overworld
    return;
  done = true;
  const uint8 *tiles = ram + 0xD000;  // overworld tile -> translevel; main map: t < 0x400
  for (int t = 0; t < 0x400; t++) {
    if (tiles[t] != trans)
      continue;
    // Inverse of the tile index in LoadLevel: t = x&15 | (x&16)<<4 | (y&15)<<4 | (y&16)<<5.
    int x = (t & 15) | (t >> 8 & 1) << 4, y = (t >> 4 & 15) | (t >> 9 & 1) << 4;
    ram[0x1F11] = 0;                                    // ow_players_map: main map
    ram[0x1F17] = x * 16, ram[0x1F18] = x * 16 >> 8;    // ow_players_pos (pixels)
    ram[0x1F19] = y * 16, ram[0x1F1A] = y * 16 >> 8;
    ram[0x1F1F] = x, ram[0x1F20] = 0;                   // ow_players_grid_aligned_pos
    ram[0x1F21] = y, ram[0x1F22] = 0;
    ram[0x100] = 0x0B;                                  // game mode: fade out, reload overworld
    return;
  }
}

#ifdef SMW3DS_TEST_SUBMAP
// Test helper (TEST_SUBMAP=1): the first time Mario stands still on Yoshi's Island's map, a
// second later he's put on its exit to the main map (kOwExitSource_049964[2] in smw_04.c)
// and the map switch starts as when he walks onto it (the closing and opening black box,
// tools/emu-test.sh submap).
void HandleOverworldPathExits(void);
void OwPrompt01_InitializeOwPrompt_04F407(void);
static inline void TestSubmap_BeforeFrame(uint8 *ram) {
  static int t, done;
  // Game mode 0x0E, overworld process 3 (standing still), on map 1 (Yoshi's Island).
  if (done || ram[0x100] != 0x0E || ram[0x13D9] != 3 || ram[0x1F11] != 1) {
    t = 0;
    return;
  }
  if (++t < 60)
    return;
  done = 1;
  ram[0x1F17] = 0x48, ram[0x1F18] = 0;  // ow_players_pos[0].x
  ram[0x1F19] = 0x10, ram[0x1F1A] = 0;  // ow_players_pos[0].y
  HandleOverworldPathExits();
  // As in smw_04.c when the player arrives on an exit tile:
  ram[0x1B9E] = 1;                      // flag_change_submap_music_on_player_switch
  OwPrompt01_InitializeOwPrompt_04F407();
  ram[0x1B8C] = 0;                      // ow_hdmatransition_effect_flag
  ram[0x701] = 0, ram[0x702] = 0;       // palettes_background_color
  ram[0x1B8D] = 0x00, ram[0x1B8E] = 0x70;  // ow_hdmatransition_effect_xpos = 0x7000
  ram[0x1B8F] = 0x00, ram[0x1B90] = 0x54;  // ow_hdmatransition_effect_ypos = 0x5400
  ram[0x13D9] = 10;                     // pointer_current_overworld_process: switch maps
}
#endif
