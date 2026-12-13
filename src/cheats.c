// Cheats (see cheats.h, docs/CHEATS.md). Only built with SMW_CHEATS.
#include <stdio.h>
#include <string.h>

#include "cheats.h"
#include "funcs.h"
#include "smw_rtl.h"
#include "sprite_names.h"
#include "variables.h"
#include "assets/smw_assets.h"

#ifdef SMW_CHEATS

static void Set(uint8 *p, uint8 v) {
  *p = v;
  RtlRecordRamPatch(p, 1);
}

// ---------------------------------------------------------------------------
// Labels

const char *Cheat_PowerUpLabel(uint8 v, int *kind) {
  static const char *const kNames[4] = { "SMALL", "BIG", "CAPE", "FIRE" };
  *kind = v < 4 ? kCheatValue_Normal : kCheatValue_Invalid;
  return v < 4 ? kNames[v] : "INVALID";
}

// The item box drops sprite (value + 0x73) & 0xFF (DropReservedItem, smw_02.c), so
// every value but the normal items is labelled with the sprite it drops (sprite_names.c;
// the glitches are in docs/CHEATS.md). Values past the sprite tables are blocked.
static const char *ItemBoxLabel(uint8 v, int *kind, bool full) {
  *kind = v <= 4 ? kCheatValue_Normal : kCheatValue_Invalid;
  if (v == 0)
    return "EMPTY";
  uint8 sprite = (uint8)(v + 0x73);
  const char *name = full ? SpriteFullName(sprite) : SpriteName(sprite);
  if (!name) {
    // Not a sprite: the sprite tables have 201 entries, dropping one would crash.
    *kind = kCheatValue_Blocked;
    return "NOT A SPRITE";
  }
  return name;
}

const char *Cheat_ItemBoxLabel(uint8 v, int *kind) {
  return ItemBoxLabel(v, kind, false);
}

const char *Cheat_ItemBoxFullLabel(uint8 v, int *kind) {
  return ItemBoxLabel(v, kind, true);
}

// The color is the Yoshi sprite's palette bits (YXPPCCCT): 4/6/8/A are the real ones.
const char *Cheat_YoshiLabel(uint8 v, int *kind) {
  *kind = kCheatValue_Invalid;
  switch (v) {
  case 0x00: *kind = kCheatValue_Normal; return "NO YOSHI";
  case 0x04: *kind = kCheatValue_Normal; return "YELLOW";
  case 0x06: *kind = kCheatValue_Normal; return "BLUE";
  case 0x08: *kind = kCheatValue_Normal; return "RED";
  case 0x0A: *kind = kCheatValue_Normal; return "GREEN";
  case 0x02: return "PALETTE 1";
  case 0x0C: return "PALETTE 6";
  case 0x0E: return "PALETTE 7";
  }
  return v & 1 ? "2ND GFX PAGE" : "INVALID";
}

// ---------------------------------------------------------------------------
// Player

void Cheat_SetPowerUp(uint8 v) {
  Set(&player_current_power_up, v);
  Set(&players_power_up[player_current_character], v);
}

void Cheat_SetItemBox(uint8 v) {
  Set(&player_current_item_box, v);
  Set(&players_item_box[player_current_character], v);
  if (Cheat_ItemBoxLocked())
    Set(&g_ram[kSmwRam_cheat_item_box], v);
}

void Cheat_LockItemBox(bool on, uint8 v) {
  // The game restores the box from the locked value (SMW_CHEAT_ITEM_BOX_LOCK).
  if (on) {
    Set(&g_ram[kSmwRam_cheat_item_box], v);
    Cheat_SetItemBox(v);
  }
  Cheat_SetFlags(on ? Cheat_Flags() | kSmwCheat_ItemBoxLock : Cheat_Flags() & ~kSmwCheat_ItemBoxLock);
}

bool Cheat_ItemBoxLocked(void) {
  return (Cheat_Flags() & kSmwCheat_ItemBoxLock) != 0;
}

void Cheat_GiveYoshi(uint8 color) {
  // The carry-over flag holds the color (0 = no Yoshi). In a level, Yoshi comes with
  // the next room or level (SpawnMountedYoshiOnLevelLoad); the overworld load copies
  // it to players_has_yoshi.
  Set(&yoshi_carry_over_levels_flag, color);
  Set(&players_has_yoshi[player_current_character], color);
  if (color)
    Set(&yoshi_current_yoshi_color, color);
}

void Cheat_SetLives(int lives) {
  lives = lives < 1 ? 1 : lives > 99 ? 99 : lives;
  Set(&player_current_life_count, (uint8)(lives - 1));
  Set(&players_lives[player_current_character], (uint8)(lives - 1));
}

void Cheat_SetTime(int t) {
  t = t < 0 ? 0 : t > 999 ? 999 : t;
  // Three digits, one per byte (hundreds first).
  Set(&counter_timer_hundreds, (uint8)(t / 100));
  Set(&counter_timer_hundreds + 1, (uint8)(t / 10 % 10));
  Set(&counter_timer_hundreds + 2, (uint8)(t % 10));
}

uint8 Cheat_Flags(void) {
  return g_ram[kSmwRam_cheat_flags];
}

void Cheat_SetFlags(uint8 flags) {
  // Debug mode starts at mode 0 when switched on or off (the game steps $1E01 with L+A
  // even without it, so it could hold any mode).
  if ((g_ram[kSmwRam_cheat_flags] ^ flags) & kSmwCheat_DebugMode)
    Set(&debug_free_movement, 0);
  Set(&g_ram[kSmwRam_cheat_flags], flags);
}

// ---------------------------------------------------------------------------
// World

bool Cheat_OnOverworld(void) {
  return misc_game_mode == 0x0E;
}

static void ReloadOverworld(void) {
  // Fade out and load the overworld again (game mode 0x0C rebuilds paths and level
  // tiles from the event flags), as after leaving a level.
  Set(&misc_game_mode, 0x0B);
}

void Cheat_UnlockAllLevels(void) {
  if (!Cheat_OnOverworld())
    return;
  // Every level tile of the loaded overworld: beaten, and the directions its normal
  // and secret exits open (2-bit codes in bits 6-7 and 4-5 of the tile's direction
  // flags; see the end of the level-exit code in smw_04.c).
  static const uint8 kDirBit[4] = { 8, 4, 2, 1 };
  for (int pos = 0; pos < 0x800; pos++) {
    uint8 level = ow_level_number_of_each_tiletbl[pos];
    if (!level || level >= 0x60)
      continue;
    uint8 dirs = ow_level_direction_flags[pos];
    ow_level_tile_settings[level] |= 0x80 | kDirBit[dirs >> 6 & 3] | kDirBit[dirs >> 4 & 3];
  }
  memset(ow_event_flags, 0xFF, 15);
  counter_events_triggered = 96;
  // One record for the whole progress block (0x1EA2-0x1F2E).
  RtlRecordRamPatch(ow_level_tile_settings, (int)(&counter_events_triggered - ow_level_tile_settings) + 1);
  // The exit codes only open the ways out that beating a level opens. The game opens the
  // way back when the player walks onto a tile (OwProcess04_PlayerIsMoving), which never
  // happened for tiles the player only reaches by a warp, such as the Forest of Illusion and
  // Vanilla Dome stars: arriving there from the Star World, no direction with a path was
  // open. The paths the new events reveal are only in layer 1 after the reload, so the
  // rest is done then (Cheat_OverworldLayer1Loaded).
  Set(&g_ram[kSmwRam_cheat_flags], g_ram[kSmwRam_cheat_flags] | kSmwCheat_OpenPathsPending);
  ReloadOverworld();
}

static int TilePos(int x, int y, bool submap) {  // as CalculateOverworldPlayerPosition
  return (x & 0xF) + 16 * (x & 0x10) + ((16 * y) & 0xFF) + (y & 0x10 ? 0x200 : 0) + (submap ? 0x400 : 0);
}

// Called by the game (end of LoadOverworldLayer1AndEvents) after Cheat_UnlockAllLevels:
// every level tile gets every direction that leads onto a path tile, as after walking
// every path both ways. Checked with every level tile and direction: each such step
// walks to the next level tile or pipe. Runs inside the game frame, so replays redo it.
// SMW_CHEAT_SUPER_SPEED: one more movement step and its level collision. In one combined
// step of twice the length, Mario's feet go deeper into a slope than the collision
// pushes back up (more than 7 pixels: it then takes the slope for a wall).
void Cheat_SuperSpeedStep(void) {
  if (!player_in_air_flag && !player_climbing_flag) {
    UpdatePlayerSpritePosition();
  } else {  // the X half of UpdatePlayerSpritePosition
    uint16 tx = player_sub_xpos + (uint8)(player_xspeed * 16);
    player_sub_xpos = tx;
    player_xpos += ((int8)player_xspeed >> 4) + (tx >> 8);
  }
  HandlePlayerLevelCollision();
}

// SMW_CHEAT_DEBUG_MOVEMENT: the ROM's $00:CC86-$00:CCB8, which its BRA at $00:CC84 skips.
// The speeds are the words at $00:CC5C, indexed by (d-pad bits) * 4 + (Y held: 2). Left+right
// or up+down read past the table into the code at $00:CC68 (LDA $17; AND #$20), as the ROM.
bool Cheat_DebugMovement(void) {
  static const uint16 kSpeed[8] = { 0, 0, 2, 6, 0xFFFE, 0xFFFA, 0x17A5, 0x2029 };
  uint8 mode = debug_free_movement;
  if (!mode)
    return false;
  if (!(mode >> 1)) {  // mode 1
    player_pmeter = 0x70;
    timer_wait_before_cape_flight_begins = 0x70;
    return false;
  }
  timer_player_hurt = 0xFF;
  uint8 fast = (io_controller_hold1 & 0x40) ? 1 : 0;
  player_xpos += kSpeed[(io_controller_hold1 & 3) * 2 | fast];
  player_ypos += kSpeed[((io_controller_hold1 & 0xC) >> 1) | fast];
  return true;
}

void Cheat_OverworldLayer1Loaded(void) {
  static const uint8 kDirBit[4] = { 8, 4, 2, 1 };  // up, down, left, right
  static const int8 kDx[4] = { 0, 0, -1, 1 }, kDy[4] = { -1, 1, 0, 0 };
  g_ram[kSmwRam_cheat_flags] &= ~kSmwCheat_OpenPathsPending;
  for (int pos = 0; pos < 0x800; pos++) {
    uint8 level = ow_level_number_of_each_tiletbl[pos];
    if (!level || level >= 0x60)
      continue;
    int x = (pos & 0xF) | (pos & 0x100 ? 16 : 0), y = ((pos >> 4) & 0xF) | (pos & 0x200 ? 16 : 0);
    for (int d = 0; d < 4; d++) {
      int nx = x + kDx[d], ny = y + kDy[d];
      if (nx < 0 || nx > 31 || ny < 0 || ny > 31)
        continue;
      // The tiles the player can step onto (OwProcess03_StandingStill: nonzero, <= 0x86).
      uint8 t = blocks_map16_table_lo[TilePos(nx, ny, pos >= 0x400)];
      if (t && t <= 0x86)
        ow_level_tile_settings[level] |= kDirBit[d];
    }
  }
  // Hardcoded paths (over water etc.) start on a tile that isn't a path tile. The way out
  // along one is the first step of the level's own path, from kOwHardcodedPathLevel_049078,
  // kOwHardcodedPathStartIndex_04910E and kOwHardcodedPathDirs_0490CA in smw_04.c (the
  // Chocolate Island 2 entry goes by position and needs nothing here).
  static const uint8 kHardcodedPathFirstStep[][2] = {
    { 0x09, 4 }, { 0x15, 2 }, { 0x23, 2 }, { 0x1B, 1 }, { 0x43, 1 },
    { 0x44, 2 }, { 0x24, 4 }, { 0x30, 1 }, { 0x31, 2 },
  };
  for (int i = 0; i < (int)(sizeof(kHardcodedPathFirstStep) / 2); i++)
    ow_level_tile_settings[kHardcodedPathFirstStep[i][0]] |= kHardcodedPathFirstStep[i][1];
}

void Cheat_AllSwitchPalaces(void) {
  if (!Cheat_OnOverworld())
    return;
  for (int i = 0; i < 4; i++)
    Set(&flag_activated_switches[i], 1);
  ReloadOverworld();
}

// ---------------------------------------------------------------------------
// Level select

// Level names, as the overworld border shows them (UpdateLevelName, smw_04.c): three
// parts picked by the name word of the level, each a string of layer 3 tile numbers
// (message-box font) in the ROM. Same index tables as smw_04.c.
static const uint16 kNamePart1[31] = { 0x1cb, 0x0, 0x8, 0xd, 0x17, 0x23, 0x2e, 0x3a, 0x43, 0x4e, 0x59, 0x5f, 0x65, 0x75, 0x7d, 0x83, 0x87, 0x8c, 0x9a, 0xa8, 0xb2, 0xc2, 0xc9, 0xd3, 0xe5, 0xf7, 0xfe, 0x108, 0x113, 0x11a, 0x122 };
static const uint16 kNamePart2[15] = { 0x1cb, 0x12b, 0x131, 0x138, 0x146, 0x14d, 0x154, 0x160, 0x167, 0x16c, 0x175, 0x180, 0x18a, 0x18f, 0x195 };
static const uint16 kNamePart3[13] = { 0x1cb, 0x19d, 0x19e, 0x19f, 0x1a0, 0x1a1, 0x1a2, 0x1a8, 0x1ac, 0x1b2, 0x1b7, 0x1c1, 0x1c6 };
enum { kNameMaxTiles = 19 };  // the border's width (UpdateLevelName cuts off the rest)

static const char *TileText(uint8 t) {
  static char one[2];
  if (t < 26) {
    one[0] = 'A' + t, one[1] = 0;
    return one;
  }
  if (t >= 0x64 && t <= 0x6A) {
    one[0] = '1' + (t - 0x64), one[1] = 0;
    return one;
  }
  switch (t) {
  case 0x1A: return "!";
  case 0x1B: return ".";
  case 0x1C: return "-";
  case 0x1D: return ",";
  case 0x1E: return "?";
  case 0x1F: return " ";
  case 0x5A: return "#";
  case 0x5D: return "'";
  case 0x6B: return "0";
  // Words drawn with packed tiles: " ILLUSI" (+ "ON") and "YELLOW".
  case 0x32: return " ";
  case 0x33: return "I";
  case 0x34: case 0x35: return "L";
  case 0x36: return "U";
  case 0x37: return "SI";
  case 0x38: return "Y";
  case 0x39: return "E";
  case 0x3A: case 0x3B: return "L";
  case 0x3C: return "OW";
  }
  return "";
}

static int NamePart(uint16 j, uint8 *tiles, int n) {
  const uint8 *s = kUpdateLevelName_LevelNameStrings;
  uint8 t;
  do {
    t = s[j++];
    if (n < kNameMaxTiles)
      tiles[n++] = t & 0x7F;
  } while (!(t & 0x80));
  return n;
}

void Cheat_LevelName(uint8 level, char *out, size_t size) {
  uint16 r = kLevelNames[level];
  uint8 tiles[kNameMaxTiles];
  int n = 0;
  out[0] = 0;
  if (((r >> 8) & 0x7F) >= 31 || (r & 0xF) >= 13)
    return;
  const uint8 *s = kUpdateLevelName_LevelNameStrings;
  uint16 p1 = kNamePart1[(r >> 8) & 0x7F], p2 = kNamePart2[(r >> 4) & 0xF];
  if (!(s[p1] & 0x80))
    n = NamePart(p1, tiles, n);
  if (s[p2] != 0x9F)
    n = NamePart(p2, tiles, n);
  n = NamePart(kNamePart3[r & 0xF], tiles, n);
  size_t len = 0;
  for (int i = 0; i < n; i++) {
    const char *t = TileText(tiles[i]);
    for (; *t && len + 1 < size; t++)
      out[len++] = *t;
  }
  while (len && out[len - 1] == ' ')
    len--;
  out[len] = 0;
}

// The tile's map and its grid position there: the inverse of
// CalculateOverworldPlayerPosition (smw_04.c). Tiles from 0x400 on are the submaps,
// which share one 32x32 area: left half Yoshi's Island / Vanilla Dome / Forest of
// Illusion from the top, right half Valley of Bowser / Special World / Star World (the
// camera positions of GameMode0C_LoadOverworld).
static uint8 TileMap(int pos, int *x, int *y) {
  *x = (pos & 0xF) | (pos & 0x100 ? 16 : 0);
  *y = ((pos >> 4) & 0xF) | (pos & 0x200 ? 16 : 0);
  return pos & 0x400 ? (uint8)(1 + (*y < 11 ? 0 : *y < 21 ? 1 : 2) + (*x >= 16 ? 3 : 0)) : 0;
}

int Cheat_ListLevels(uint8 *levels, uint8 *maps, int max) {
  if (!Cheat_OnOverworld())
    return 0;
  int16 first[0x60];
  for (int level = 0; level < 0x60; level++)
    first[level] = -1;
  for (int pos = 0; pos < 0x800; pos++) {
    uint8 level = ow_level_number_of_each_tiletbl[pos];
    if (level && level < 0x60 && first[level] < 0)
      first[level] = (int16)pos;
  }
  int n = 0, x, y;
  for (int level = 1; level < 0x60 && n < max; level++) {
    if (first[level] < 0)
      continue;
    if (maps)
      maps[n] = TileMap(first[level], &x, &y);
    levels[n++] = (uint8)level;
  }
  return n;
}

bool Cheat_GoToLevel(uint8 level) {
  if (!Cheat_OnOverworld())
    return false;
  int pos = 0;
  while (pos < 0x800 && ow_level_number_of_each_tiletbl[pos] != level)
    pos++;
  if (pos == 0x800)
    return false;
  int x, y;
  uint8 map = TileMap(pos, &x, &y);
  int c = player_current_character;
  ow_players_map[c] = map;
  ow_players_pos[c].x = x * 16 + 8;  // the player stands 8 pixels into the tile
  ow_players_pos[c].y = y * 16 + 8;
  ow_players_grid_aligned_pos[c].x = x;
  ow_players_grid_aligned_pos[c].y = y;
  // One record from the map numbers to the end of the grid positions.
  RtlRecordRamPatch(ow_players_map, (int)((uint8 *)&ow_players_grid_aligned_pos[2] - ow_players_map));
  ReloadOverworld();
  return true;
}

// ---------------------------------------------------------------------------
// Save anywhere on the overworld

bool Cheat_CanSaveGame(void) {
  return Cheat_OnOverworld() && pointer_current_overworld_process == 3;  // standing still
}

void Cheat_SaveGame(void) {
  if (!Cheat_CanSaveGame())
    return;
  // What the game does on a save tile (smw_04.c, then UpdateSaveBuffer): the progress
  // block into the save buffer, the current player's position also for the other
  // player, then SaveGame (writes the save file).
  memcpy(ow_save_buffer + 96, ow_event_flags, 45);
  uint16 v2 = player_current_characterx4, v3 = player_current_characterx4 ^ 4;
  WORD(ow_save_buffer[v3 + 117]) = WORD(ow_save_buffer[v2 + 117]);
  WORD(ow_save_buffer[v3 + 119]) = WORD(ow_save_buffer[v2 + 119]);
  WORD(ow_save_buffer[v3 + 125]) = WORD(ow_save_buffer[v2 + 125]);
  WORD(ow_save_buffer[v3 + 127]) = WORD(ow_save_buffer[v2 + 127]);
  v2 >>= 1;
  WORD(ow_save_buffer[(v2 ^ 2) + 113]) = WORD(ow_save_buffer[v2 + 113]);
  ow_save_buffer[(((uint8)v2 >> 1) ^ 1) + 111] = ow_save_buffer[((uint8)v2 >> 1) + 111];
  memcpy(ow_save_buffer, ow_level_tile_settings, 96);
  RtlRecordRamPatch(ow_save_buffer, 0x8D);
  SaveGame();
}

#endif  // SMW_CHEATS
