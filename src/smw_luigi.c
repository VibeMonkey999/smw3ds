// Luigi in a 1-player game (docs/ARCHITECTURE.md).
//
// The game only knows Luigi as player 2 of a 2-player game (player_current_character =
// 1). A 1-player Luigi game keeps player_current_character = 0, so lives, power-up,
// item box, score and map position all stay in Mario's slots exactly as in a 1-player
// Mario game; only what the player *sees* asks SmwPlayerLook() instead: the palette,
// the status bar name, "LUIGI START!", the course-clear text, the map sprite and, with
// the All-Stars data, the player graphics. That makes the bottom menu's character
// switch safe at any moment: no game data moves, the look changes on the next frame.
//
// The choice is a bit in unused RAM next to the cheat flags (so save states keep it),
// and is remembered per save file in unused SRAM (after the three files and their
// backups), which the file-select screen shows as "LUIGI A".
//
// The player-select screen becomes MARIO GAME / LUIGI GAME / 2 PLAYER GAME, written
// with the title font's own tiles on the rows the file names use, so going back to
// file select overwrites it the same way the original's two rows are.
//
// All-Stars look (optional, assets/extract_luigi.py): as All-Stars' own upload routine,
// the extra 8x8 tile and the first body slots of each row come from Luigi's copy of
// GFX32 (same layout, indexed by the same tile pointers); cape etc. from RAM as for
// Mario. In the ending, one kiss-scene tile moves as in All-Stars.
//
// Only built with SMW_LUIGI (3DS); without it, the hooks are the original code.
#include "types.h"
#include "smw_rtl.h"
#include "variables.h"
#include "smw_uberasm.h"

#ifdef SMW_LUIGI

bool g_smw_luigi_allstars_option = true;
static const uint8 *g_luigi_gfx;
static uint32 g_luigi_gfx_size;
static int g_luigi_body_slots, g_luigi_kiss_dy;

enum {
  kGfx32Ram = 0x2000,      // RAM address of GFX32 (the player's tiles)
  kSramLuigiFiles = 0x7FD, // one byte per save file A-C, after files and backups (0x35A)
  kSramLuigiMark = 'L',    // anything else is Mario (blank or never-written SRAM)
};

static bool OnePlayerLuigi(void) {
  return !flag_two_player_game && misc_game_mode >= 0x0B && (g_ram[kSmwRam_luigi] & 1);
}

uint8 SmwPlayerLook(void) {
  // Title screen, demo and menus (modes < 0x0B) and 2-player games: as the original.
  if (flag_two_player_game || misc_game_mode < 0x0B)
    return player_current_character;
  return g_ram[kSmwRam_luigi] & 1;
}

uint16 SmwOwPlayerPalette(void) {
  // Map sprite: Luigi's palette is the next one (the 2-player game adds 0x200 too).
  return OnePlayerLuigi() ? 0x200 : 0;
}

void SmwLuigi_StatusBarName(void) {
  if (SmwPlayerLook()) {
    for (int i = 0; i < 5; i++)
      misc_status_bar_tilemap[i] = 0x40 + i;  // LUIGI
  } else if (!flag_two_player_game && misc_status_bar_tilemap[0] == 0x40) {
    for (int i = 0; i < 5; i++)
      misc_status_bar_tilemap[i] = 0x30 + i;  // MARIO again (switched back mid-level)
  }
}

// ---------------------------------------------------------------------------
// The character per save file

static bool SramOk(void) { return g_sram && g_sram_size >= kSramLuigiFiles + 3; }

static bool FileIsLuigi(uint8 file) {
  return file < 3 && SramOk() && g_sram[kSramLuigiFiles + file] == kSramLuigiMark;
}

static void StoreFileCharacter(uint8 file, bool luigi) {
  if (file >= 3 || !SramOk() || FileIsLuigi(file) == luigi)
    return;
  g_sram[kSramLuigiFiles + file] = luigi ? kSramLuigiMark : 0;
  RtlWriteSram();
}

void SmwLuigi_EraseFile(uint8 file) {
  if (file < 3 && SramOk())
    g_sram[kSramLuigiFiles + file] = 0;  // the game writes SRAM after erasing
}

// File select: "LUIGI A" for a Luigi file (the game just put "MARIO A" in the buffer).
// Each file's row: 6 clearing runs (6 bytes each), then 36 bytes per row, name first.
void SmwLuigi_FileSelectName(uint8 file) {
  static const uint16 kLuigi[5] = { 0x3170, 0x307B, 0x3082, 0x3175, 0x3082 };
  if (!FileIsLuigi(file))
    return;
  uint8 *p = stripe_image_upload_data + 0x28 + 0x24 * file;
  for (int i = 0; i < 5; i++)
    WORD(p[2 * i]) = kLuigi[i];
}

// ---------------------------------------------------------------------------
// Player select: MARIO GAME / LUIGI GAME / 2 PLAYER GAME

static uint8 *StripeRow(uint8 *p, uint16 vram, const uint16 *tiles, int n) {
  p[0] = vram >> 8, p[1] = vram;
  p[2] = (2 * n - 1) >> 8, p[3] = 2 * n - 1;
  for (int i = 0; i < n; i++)
    WORD(p[4 + 2 * i]) = tiles[i];
  return p + 4 + 2 * n;
}

static uint8 *StripeClear(uint8 *p, uint16 vram, int n) {
  p[0] = vram >> 8, p[1] = vram;
  p[2] = 0x40 | (2 * n - 1) >> 8, p[3] = 2 * n - 1;
  WORD(p[4]) = 0x38FC;
  return p + 6;
}

// Instead of stripe image 0x12 (1 PLAYER GAME / 2 PLAYER GAME).
void SmwLuigi_ShowPlayerSelect(void) {
  // Title font tiles: M A R I O, L U I G I, G A M E, 2, P L A Y E R; 0x38FC = blank.
  static const uint16 kMario[10] = { 0x3176, 0x3171, 0x3174, 0x3082, 0x3083, 0x38FC, 0x3175, 0x3171, 0x3176, 0x3173 };
  static const uint16 kLuigi[10] = { 0x3170, 0x307B, 0x3082, 0x3175, 0x3082, 0x38FC, 0x3175, 0x3171, 0x3176, 0x3173 };
  static const uint16 kTwo[13] = { 0x316E, 0x38FC, 0x316F, 0x3170, 0x3171, 0x3172, 0x3173, 0x3174, 0x38FC,
                                   0x3175, 0x3171, 0x3176, 0x3173 };
  uint8 *p = stripe_image_upload_data;
  // The same clearing runs as image 0x12: the file rows and ERASE DATA.
  p = StripeClear(p, 0x51E5, 24);
  p = StripeClear(p, 0x5225, 24);
  p = StripeClear(p, 0x5265, 24);
  p = StripeClear(p, 0x52A5, 14);
  // On the file rows; the cursor (HandleMenuCursor, j = 4) is 2 tiles to the left.
  p = StripeRow(p, 0x51EA, kMario, 10);
  p = StripeRow(p, 0x522A, kLuigi, 10);
  p = StripeRow(p, 0x526A, kTwo, 13);
  *p = 0xFF;
  graphics_stripe_image_to_upload = 0;
  stripe_image_upload = (uint16)(p - stripe_image_upload_data);
  misc_blinking_cursor_pos = FileIsLuigi(misc_current_save_file);  // the file's last choice
}

// A hack whose game starts without the player select (Uber_SkipsPlayerSelect): a 1-player
// game as Mario, as the hack has it; the bottom-screen menu doesn't offer Luigi either
// (SmwLuigi_MenuCharacter). The file's remembered choice is left as it is.
void SmwLuigi_MarioOnly(void) {
  g_ram[kSmwRam_luigi] &= ~1;
}

// The chosen row; returns flag_two_player_game.
uint8 SmwLuigi_PlayerSelected(uint8 row) {
  if (row == 2) {
    g_ram[kSmwRam_luigi] &= ~1;
    return 1;
  }
  g_ram[kSmwRam_luigi] = (g_ram[kSmwRam_luigi] & ~1) | (row == 1);
  StoreFileCharacter(misc_current_save_file, row == 1);
  return 0;
}

// ---------------------------------------------------------------------------
// Bottom-screen menu

int SmwLuigi_MenuCharacter(void) {
#ifdef SMW_UBERASM
  if (Uber_SkipsPlayerSelect())
    return -3;  // a hack built for one player as Mario (no player select): no choice
#endif
  if (misc_game_mode < 0x0B)
    return -1;  // no game running (title, file or player select)
  if (flag_two_player_game)
    return -2;
  return g_ram[kSmwRam_luigi] & 1;
}

void SmwLuigi_SetCharacter(bool luigi) {
  if (SmwLuigi_MenuCharacter() < 0)
    return;
  g_ram[kSmwRam_luigi] = (g_ram[kSmwRam_luigi] & ~1) | luigi;
  StoreFileCharacter(misc_current_save_file, luigi);
}

// ---------------------------------------------------------------------------
// All-Stars graphics

void SmwLuigi_SetAllStarsData(const uint8 *gfx, uint32 size, int body_slots, int kiss_dy) {
  g_luigi_gfx = gfx;
  g_luigi_gfx_size = gfx ? size : 0;
  g_luigi_body_slots = body_slots;
  g_luigi_kiss_dy = kiss_dy;
}

bool SmwLuigi_HasAllStarsData(void) { return g_luigi_gfx != NULL; }

static bool AllStarsLook(void) {
  return g_luigi_gfx && g_smw_luigi_allstars_option && SmwPlayerLook();
}

const uint8 *SmwPlayerGfxSrc(uint16 ptr, int slot, int len) {
  if ((slot < 0 || slot < g_luigi_body_slots) && ptr >= kGfx32Ram &&
      (uint32)(ptr - kGfx32Ram) + len <= g_luigi_gfx_size && AllStarsLook())
    return g_luigi_gfx + (ptr - kGfx32Ram);
  return g_ram + ptr;
}

int SmwLuigiKissDy(void) {
  return AllStarsLook() ? g_luigi_kiss_dy : 0;
}

#endif  // SMW_LUIGI
