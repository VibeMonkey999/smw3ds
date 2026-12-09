// Widescreen: see smw_wide.h and docs/ARCHITECTURE.md, "Widescreen".
#ifdef SMW_WIDESCREEN
#include "smw_wide.h"
#include "smw_rtl.h"
#include "variables.h"
#include "funcs.h"
#include <string.h>

uint8 g_wide_setting;
uint8 g_wide_l, g_wide_r;
static bool g_wide_overworld;  // this frame's picture is the overworld (SmwWide_Update)
int g_wide_title_l, g_wide_title_r;  // the title screen's picture extras (game code sees none)
static bool g_wide_title_pic;  // the picture is the title screen's (kept while it fades out)

// A level's extras from its width and the camera: the view is the kWideViewW pixels
// around the window's middle, stopped at the level's edges.
// Kept in RAM (so in save states), in spare bits of the Luigi byte (smw_rtl.h): this room's
// picture stays 256 wide because its camera doesn't move sideways (see SmwWide_Update).
enum { kWideRam = 0x19C7F, kWideRam_FixedRoom = 2 };

static void LevelExtras(int *l, int *r) {
  if (misc_nmito_use_flag & 0xC0)
    return;  // mode 7 rooms (bosses)
  if (g_ram[kWideRam] & kWideRam_FixedRoom)
    return;
  // Horizontal levels are their screens wide (not $5E: that is 32 while a level loads),
  // vertical ones two screens.
  int width = (misc_level_layout_flags & 1) ? 512 : misc_screens_in_lvl * 256;
  if (misc_screens_in_lvl == 0xFF || width < kWideViewW)
    return;
  int cam = (int16)mirror_current_layer1_xpos;
  int view = cam - kWideExtra / 2;
  if (!flag_layer1_horiz_scroll_level_setting && l1_l2_scroll_spr_spriteid[0]) {
    // Auto-scroll (a scroll sprite moves the camera): the view moves whenever the camera
    // does. Centered, it stood still while the camera went its first and last 72 pixels
    // (over 3 s at the start: autoscrolling sections took a while to start scrolling).
    // Within 144 pixels of either end it moves at half the camera's speed, from
    // the window at the picture's edge to the window in its middle.
    int span = width - 256;
    if (span >= 2 * kWideExtra) {
      int a = (cam + 1) >> 1, b = width - kWideViewW - ((span - cam + 1) >> 1);
      view = view > b ? b : view;
      view = view < a ? a : view;
    } else {  // (narrow rooms: in step over the whole way)
      view = cam * (width - kWideViewW) / span;
    }
  }
  if (view > width - kWideViewW)
    view = width - kWideViewW;
  if (view < 0)
    view = 0;
  int left = cam - view;
  if (left < 0)
    left = 0;
  if (left > kWideExtra)
    left = kWideExtra;
  *l = left, *r = kWideExtra - left;
}

// The main map's extras from its camera (see SmwWide_Update).
static void MainMapExtras(int *pl, int *pr) {
  int cam = (int16)mirror_current_layer1_xpos, l = kWideExtra / 2;
  int lo = cam - 129 < 0 ? 0 : cam - 129, hi = cam + 17 > kWideExtra ? kWideExtra : cam + 17;
  l = l < lo ? lo : l > hi ? hi : l;
  // (Clamped: while the overworld loads after a level, the camera still holds the level's
  // position, outside the map's range: lo > hi.)
  if (l < 0)
    l = 0;
  if (l > kWideExtra)
    l = kWideExtra;
  *pl = l, *pr = kWideExtra - l;
}

// The title's demo level runs with the SNES's sprite ranges (SmwWide_Update), so its
// sprites load in the column 0x120 right of the camera: 40 pixels inside the wide picture's
// right edge, where they appeared from nothing (enemies popped up in mid air instead of
// coming in from the right of the screen). Those that will load there
// are drawn ahead of time, where they stand, as they look when they load: in a copy of the
// game, where they load and run their init and then draw with sprites locked (no moving),
// thrown away afterwards except for the sprite tiles it added. The demo itself runs exactly
// as before. The copy is of the first 8 KB of RAM: all that the demo's sprites change while
// they load, init and draw (checked over the whole demo, 2026-11-20).
enum { kWidePreviewRam = 0x2000 };
static uint8 g_wide_preview_ram[kWidePreviewRam];
static uint16 g_wide_preview_new;  // slots that loaded last frame (init this frame, drawn the next)

static void TitlePreview(void) {
  uint16 was_new = g_wide_preview_new;
  g_wide_preview_new = 0;
  if (misc_game_mode != 0x07 || !g_wide_r || g_lunar_magic || misc_display_message || flag_pause ||
      (misc_nmito_use_flag & 0x80) || (misc_level_layout_flags & 1))
    return;
  int cam = (int16)mirror_current_layer1_xpos;
  int lo = (cam + 0x120) & ~0xF, hi = cam + 256 + g_wide_r;
  // Anything to draw: a sprite of the level's list in those columns that hasn't loaded, or
  // one in the right margin that loaded this frame or last frame: it runs its init on the
  // frame after it loads and first draws itself on the one after that.
  uint16 draw = 0;
  for (int k = 0; k < 12; k++) {
    if ((int16)(GetSprXPos(k) - cam) < 0x100)
      continue;
    if (spr_current_status[k] == 1)
      g_wide_preview_new |= 1 << k, draw |= 1 << k;
    else if (spr_current_status[k] == 8 && (was_new >> k & 1))
      draw |= 1 << k;
  }
  bool any = draw != 0;
  const uint8 *p = GetSpriteListPtr();
  for (int j = 1, i = 0; !any && p[j] != 0xFF; j += 3, i++) {
    int x = (((p[j] << 3) & 0x10) | (p[j + 1] & 0xF)) << 8 | (p[j + 1] & 0xF0);
    any = x >= lo && x < hi && !sprites_load_status[i];
  }
  if (!any)
    return;
  memcpy(g_wide_preview_ram, g_ram, kWidePreviewRam);
  flag_sprites_locked = 1;  // sprites only draw (and run their init)
  for (int col = lo; col < hi; col += 16)
    if (col < 0x2000)
      ParseLevelSpriteList_LoadSpriteLoopStrt(0, 1, (PointU16) { .x = col, .y = 0 });
  for (int k = 11; k >= 0; k--) {
    if (!(draw >> k & 1) && (spr_current_status[k] != 1 || (int16)(GetSprXPos(k) - cam) < 0x100))
      continue;
    spr_current_slotid = k;
    ProcessNormalSprites_GetNormalSpriteOAMIndexAndDecrementTimers(k);
    if (spr_current_status[k] == 1)
      ProcessNormalSprites_HandleSprite(k);  // init
    if (spr_current_status[k] == 8)
      ProcessNormalSprites_HandleSprite(k);  // drawn
  }
  CompressOamEntExt();
  // Keep the OAM buffer (0x200: tiles, 0x400: packed bits, 0x420: size bytes), restore the rest.
  uint8 oam[0x2A0];
  memcpy(oam, g_ram + 0x200, sizeof(oam));
  memcpy(g_ram, g_wide_preview_ram, kWidePreviewRam);
  memcpy(g_ram + 0x200, oam, sizeof(oam));
}

void SmwWide_EndFrame(void) {
  if (g_wide_title_l | g_wide_title_r) {  // the title screen: only the picture is wide
    g_wide_title_l = g_wide_title_r = 0;
    LevelExtras(&g_wide_title_l, &g_wide_title_r);
    g_wide_l = g_wide_title_l, g_wide_r = g_wide_title_r;
    // The opening circle's window table stays on after it (computed at half size,
    // SmwWide_TitleCircle): drawn at twice the size around the screen's middle.
    if (g_wide_l | g_wide_r)
      g_wide_win_scale = 2, g_wide_win_dx = (g_wide_r - g_wide_l) / 2 - 128;
    TitlePreview();
    return;
  }
  // The camera's final place this frame (the camera code, then scroll sprites and
  // auto-scroll move it after SmwWide_Update ran): the picture must be cut from it, or the
  // view lags a frame behind and the level creeps by the camera's movement near its ends.
  if (!(g_wide_l | g_wide_r))
    return;
  int l = g_wide_l, r = g_wide_r;
  if (misc_game_mode == 0x14)
    LevelExtras(&l, &r);
  else if (g_wide_overworld && (g_wide_ow_l | g_wide_ow_r) && !ow_players_map[player_current_character])
    MainMapExtras(&l, &r), g_wide_ow_l = l, g_wide_ow_r = r;
  if (l | r)
    g_wide_l = l, g_wide_r = r;
}

bool Lm_Layer2IsBackground(void);  // lm.c

// The setting changed in the middle of a level: its tilemaps hold other columns than the
// picture now shows (SmwWide_TileCol0). Filled again, as when the level loaded.
// A Lunar Magic hack's background picture: the level loader put it at $7EB900 / $7EBD00
// (the lo / hi bytes of its blocks), where the game takes it from, and Lunar Magic keeps a
// copy at $7FBC00 / $7FC300 that its own code takes it from from then on: $7EB900 is reused
// (other data there by the time the level shows), and the refill filled the background with
// garbage. The copy goes there while the tilemaps are filled.
enum { kBgLo = 0xB900, kBgHi = 0xBD00, kLmBgLo = 0x1BC00, kLmBgHi = 0x1C300, kBgSize = 0x400 };

static void RefillTilemaps(void) {
  static uint8 keep[2 * kBgSize];
  bool lm_bg = g_lunar_magic && Lm_Layer2IsBackground();
  if (lm_bg) {
    memcpy(keep, g_ram + kBgLo, sizeof(keep));  // (kBgHi follows kBgLo)
    memcpy(g_ram + kBgLo, g_ram + kLmBgLo, kBgSize);
    memcpy(g_ram + kBgHi, g_ram + kLmBgHi, kBgSize);
  }
  uint8 dir1 = camera_layer1_scrolling_direction, dir2 = camera_layer2_scrolling_direction;
  InitializeLevelLayer1And2Tilemaps();
  camera_layer1_scrolling_direction = dir1, camera_layer2_scrolling_direction = dir2;
  if (lm_bg)
    memcpy(g_ram + kBgLo, keep, sizeof(keep));
}

void SmwWide_Update(void) {
  uint8 mode = misc_game_mode;
  // Fading out (the title before its demo starts over or before the map, a level or a
  // room, the map before a level): the picture being left keeps everything as it was,
  // its width, layer 3's pieces, its windows (the level end's circle), the smasher's cut.
  if (g_wide_setting && (g_wide_l | g_wide_r) &&
      (mode == 0x02 || mode == 0x0B || mode == 0x0F || mode == 0x10 || mode == 0x15 || mode == 0x16))
    return;
  int l = 0, r = 0, ow_l = 0, ow_r = 0;
  g_wide_title_l = g_wide_title_r = 0;
  g_wide_l3_clip = false;  // (a layer 3 picture's sprite sets it again each frame it runs)
  if (mode != 0x14)
    g_wide_win_scale = 1, g_wide_win_dx = 0;
  if (g_wide_setting) {
    if (mode >= 0x0C && mode <= 0x0E) {
      // The overworld. Submaps: the 256 pixels in the middle, the border continued beside
      // them (SmwWide_Layer3Pieces); nothing in the game code looks at the margins.
      l = r = kWideExtra / 2;
      // The main map: its opening (24 .. 223 in the window, 24 .. 367 in the picture)
      // shows 144 pixels more of the map, inside the columns the SNES can show (sheet x
      // 7 .. 497: the camera's -17 .. 0x111 with the opening).
      if (!ow_players_map[player_current_character]) {
        MainMapExtras(&l, &r);
        ow_l = l, ow_r = r;
      }
    } else if (mode >= 0x03 && mode <= 0x0A) {
      // The title screen (its demo level, file and player select). Wide picture only: the
      // demo replays recorded input, and with the wide view's sprite ranges it goes wrong
      // (Mario got 1060 pixels into the demo level instead of 1788, 2026-11-19). The game
      // code runs with no extras; SmwWide_EndFrame gives the picture its extras.
      LevelExtras(&g_wide_title_l, &g_wide_title_r);
    } else if (mode >= 0x11 && mode <= 0x14) {
      // A room that loads with sideways scrolling off and no auto-scroll is a single
      // screen inside a bigger area (side rooms of caves and ghost houses, one shaft of
      // a vertical level, boss rooms): what lies beside it is not meant to be seen.
      // Decided while it loads; scrolling switched off later (the goal, a boss) changes nothing.
      if (mode != 0x14) {
        bool fixed = !flag_layer1_horiz_scroll_level_setting && !l1_l2_scroll_spr_spriteid[0];
        g_ram[kWideRam] = (g_ram[kWideRam] & ~kWideRam_FixedRoom) | (fixed ? kWideRam_FixedRoom : 0);
      }
      LevelExtras(&l, &r);
    }
  }
  g_wide_title_pic = (g_wide_title_l | g_wide_title_r) != 0;
  g_wide_ow_l = ow_l, g_wide_ow_r = ow_r;
  g_wide_win_open_l = 0, g_wide_win_open_r = 255;
  if (mode >= 0x0C && mode <= 0x0E) {  // the overworld's windows (prompts, the submap switch's box)
    g_wide_win_dx = (ow_r - ow_l) / 2;
    if (ow_l | ow_r)
      g_wide_win_open_l = 16, g_wide_win_open_r = 240;
  }
  bool was_wide = (g_wide_l | g_wide_r) != 0;
  g_wide_l = l, g_wide_r = r;
  g_wide_overworld = mode >= 0x0C && mode <= 0x0E;
  if (mode == 0x14 && was_wide != ((l | r) != 0) && !(misc_nmito_use_flag & 0xC0))
    RefillTilemaps();
}

int16 g_wide_oam_x[128];

extern void (*kBufferScrollingTiles_Layer2_Init_PtrsLong05895E[32])(void);
uint16 Lm_Layer2XAt(uint16 cam);  // lm.c

int SmwWide_Cx(void) {
  if (!(g_wide_l | g_wide_r))
    return 0;
  if (misc_game_mode == 0x14 && !g_wide_title_pic && !g_wide_overworld) {
    int l = 0, r = 0;
    LevelExtras(&l, &r);
    if (l | r)
      return (r - l) / 2;
  }
  return (g_wide_r - g_wide_l) / 2;
}

int SmwWide_SpawnExtra(int right) {
  uint8 m = misc_game_mode;
  if (!g_wide_setting)
    return 0;
  if (m < 0x11 || m > 0x14)
    return right ? g_wide_r : g_wide_l;  // (the title: 0 for its game code)
  if (m != 0x14) {  // loading: the room's own fixed-camera rule (see SmwWide_Update)
    bool fixed = !flag_layer1_horiz_scroll_level_setting && !l1_l2_scroll_spr_spriteid[0];
    g_ram[kWideRam] = (g_ram[kWideRam] & ~kWideRam_FixedRoom) | (fixed ? kWideRam_FixedRoom : 0);
  }
  int l = 0, r = 0;
  LevelExtras(&l, &r);
  return right ? r : l;
}

uint8 g_wide_spawn_pass;

// A level sprite entry (3 bytes: y / x / number) that loads late when scrolling right.
static bool SpawnsLate(const uint8 *e) {
  return e[2] >= 0x65 && e[2] <= 0x68 && !(e[1] & 0x10);
}

// The view's extra on the left while a horizontal level scrolls right in the wide view,
// else 0 (then everything loads from the usual column).
static int LateExtra(void) {
  if (!(g_wide_l | g_wide_r) || (misc_level_layout_flags & 1) || camera_layer1_scrolling_direction != 2)
    return 0;
  return SmwWide_SpawnExtra(0);
}

bool SmwWide_SpawnSkip(const uint8 *e) {
  return (SpawnsLate(e) && LateExtra()) != (g_wide_spawn_pass == 2);
}

// After ParseLevelSpriteList_Entry2 loaded its column (pass 1): the late sprites' column.
void SmwWide_LateSpawns(void) {
  int l = LateExtra();
  if (!l)
    return;
  uint16 col = mirror_current_layer1_xpos + 0x120 - l;
  if ((int8)(col >> 8) < 0)
    return;
  g_wide_spawn_pass = 2;
  ParseLevelSpriteList_LoadSpriteLoopStrt(0, 1, (PointU16) { .x = col & 0xFFF0, .y = 0 });
  g_wide_spawn_pass = 0;
}

// Sprite slots (smw_wide.h, "When the sprite slots run out"). Per slot and side (0 right,
// 1 left): bit 8 set and the frame counter of the last time the SNES's own off-screen test
// for that side said "erase" (the wide test kept the sprite); 0 once it said "keep".
static uint16 g_wide_snes_out[12][2];
// Level sprite list entries whose load found no free slot, retried every frame.
static uint8 g_wide_pending[16];

void SmwWide_NoteOffscreen(uint8 k, int odd, uint16 snes_test) {
  bool out = (((snes_test >> 8) ^ (odd ? 0x80 : 0)) & 0x80) != 0;
  g_wide_snes_out[k][odd] = out ? 0x100 | counter_global_frames : 0;
}

// Whether the SNES would have erased sprite k by now, off the window on side `odd` (each
// side is tested every other frame, so a result up to 2 frames old counts; the x test
// ignores one left by the slot's sprite before).
static bool SnesGone(int k, int odd) {
  uint16 t = g_wide_snes_out[k][odd];
  int wx = (int16)(GetSprXPos(k) - mirror_current_layer1_xpos);
  return spr_current_status[k] && (t & 0x100) && (uint8)(counter_global_frames - t) <= 2 &&
         spr_spriteid[k] != 0x1F && (odd ? wx < 0 : wx >= 256);  // (0x1F: respawns when erased)
}

static void EraseSlot(int k) {  // as SubOffscreen erases it
  if (spr_current_status[k] >= 8 && spr_load_status_table_index[k] != 0xFF)
    sprites_load_status[spr_load_status_table_index[k]] = 0;
  spr_current_status[k] = 0;
  g_wide_snes_out[k][0] = g_wide_snes_out[k][1] = 0;
}

static int EntryX(const uint8 *e) {  // (horizontal levels)
  return (e[0] & 2) << 11 | (e[1] & 0xF) << 8 | (e[1] & 0xF0);
}

// The wide view is on in a horizontal level (where its spawn lines are further out).
static bool WideSpawning(void) {
  return (g_wide_l | g_wide_r) && !(misc_level_layout_flags & 1) && !g_lunar_magic;
}

static int FreeSlots(uint8 lo, uint8 hi) {  // in lo+1 .. hi (lo 0xFF: from 0)
  int n = 0;
  for (int k = hi; k > (int8)lo; k--)
    n += !spr_current_status[k];
  return n;
}

// Frees a slot in lo+1 .. hi for a sprite that loads at level x: erases the one furthest
// out of those the SNES would have erased already, off the window's other side (with the
// rest of its group: the 3 platforms of a 0xE0 entry, same number and x). While the wide
// view loads x earlier than the SNES would (`early`), only one that is out of the view
// too, so nothing vanishes in sight before the SNES would load x. 0xFF if there is none.
static uint8 Evict(int x, uint8 lo, uint8 hi, bool early) {
  int odd = x - mirror_current_layer1_xpos >= 128;  // loading on the right: room from the left
  int k = -1, far = 0;
  for (int j = hi; j > (int8)lo; j--) {
    int wx = (int16)(GetSprXPos(j) - mirror_current_layer1_xpos), d = odd ? -wx : wx;
    bool unseen = odd ? wx < -16 - g_wide_l : wx >= 256 + g_wide_r;
    if (SnesGone(j, odd) && (unseen || !early) && (k < 0 || d > far))
      k = j, far = d;
  }
  if (k < 0)
    return 0xFF;
  for (int j = 0; j < 12; j++)
    if (j != k && spr_spriteid[j] == spr_spriteid[k] && GetSprXPos(j) == GetSprXPos(k) && SnesGone(j, odd))
      EraseSlot(j);
  EraseSlot(k);
  return k;
}

// This room's sprite list (another room's: its entries are no longer pending).
static const uint8 *SpriteList(void) {
  static const uint8 *room;
  const uint8 *list = GetSpriteListPtr();
  if (list != room)
    memset(g_wide_pending, 0, sizeof(g_wide_pending)), room = list;
  return list;
}

static void SetPending(int i, bool on) {
  if (on)
    g_wide_pending[i >> 3] |= 1 << (i & 7);
  else
    g_wide_pending[i >> 3] &= ~(1 << (i & 7));
}

// The columns the SNES and the wide view load now, on level x's side of the window.
static void Columns(int x, int *snes, int *wide) {
  int cam = mirror_current_layer1_xpos;
  if (x - cam >= 128)
    *snes = (cam + 0x120) & ~15, *wide = (cam + 0x120 + SmwWide_SpawnExtra(1)) & ~15;
  else
    *snes = (cam - 0x30) & ~15, *wide = (cam - 0x30 - SmwWide_SpawnExtra(0)) & ~15;
}

// Whether the wide view loads entry x earlier than the SNES would (it is between the
// wide spawn column and the SNES's, not yet at the SNES's).
static bool Early(int x) {
  int snes, wide;
  Columns(x, &snes, &wide);
  return snes < wide ? x > snes && x <= wide : x < snes && x >= wide;
}

uint8 SmwWide_NoSlot(uint8 i, const uint8 *e, uint8 lo, uint8 hi) {
  if (!WideSpawning() || i >= 128)
    return 0xFF;
  SpriteList();
  int x = EntryX(e);
  uint8 k = Evict(x, lo, hi, Early(x));
  if (k != 0xFF)
    return k;
  // It waits for a slot (SmwWide_RetrySpawns), and so do the entries after it in its
  // column, which the loader leaves when one finds no slot.
  SetPending(i, true);
  for (e += 3, i++; *e != 0xFF && i < 128 && EntryX(e) == x; e += 3, i++)
    if (!sprites_load_status[i] && (e[2] < 0xC9 || e[2] == 0xDE || e[2] == 0xE0) && !WIDE_SPAWN_SKIP(e))
      SetPending(i, true);
  return 0xFF;
}

bool SmwWide_DeferGroup(uint8 i, PointU16 pt, uint8 lo, uint8 hi, int n) {
  if (!WideSpawning() || i >= 128)
    return false;
  SpriteList();
  while (FreeSlots(lo, hi) < n && Evict(pt.x, lo, hi, Early(pt.x)) != 0xFF) {}
  if (FreeSlots(lo, hi) >= n || !Early(pt.x))
    return false;  // (from the SNES's column on: as many as fit, as on the SNES)
  SetPending(i, true);
  return true;
}

void SmwWide_RetrySpawns(void) {
  if (!WideSpawning()) {
    memset(g_wide_pending, 0, sizeof(g_wide_pending));
    return;
  }
  const uint8 *list = SpriteList();
  if (camera_layer1_scrolling_direction == 1)
    return;  // (the room's first sprites loading: later)
  for (int i = 0; i < 128; i++) {
    if (!(g_wide_pending[i >> 3] & (1 << (i & 7))))
      continue;
    SetPending(i, false);
    const uint8 *e = list + 1 + 3 * i;
    int x = EntryX(e), snes, wide;
    Columns(x, &snes, &wide);
    // Until the SNES's own column has it (then it is where the SNES would load it).
    if (sprites_load_status[i] || !(Early(x) || x == snes))
      continue;
    LoadOneSprite(e, i, (PointU16) { .x = x, .y = 0 });  // (pending again if still no slot)
  }
}

bool SmwWide_MovingLayer2(void) {
  return (misc_level_layout_flags & 0x80) && l1_l2_scroll_spr_spriteid[1];
}

// The map16 block of layer 1 or 2 at level position (x, y) (horizontal levels), -1 outside.
static int BlockAt(int layer, int x, int y) {
  if (layer == 2)
    x += (int16)misc_second_level_layer_xpos, y += (int16)misc_second_level_layer_ypos;
  if (y < 0 || y >= 0x1B0 || x < 0 || (x >> 8) >= misc_screens_in_lvl)
    return -1;
  uint16 p = GetLevelLayoutPtr_Horizontal((x >> 8) + (layer == 2 ? 16 : 0)) +
             PAIR16(y >> 8, (y & 0xF0) | ((uint8)x >> 4));
  return g_ram[p] | g_ram[p + 0x10000] << 8;
}

void SmwWide_LiftOutOfLayer2(uint8 k) {
  if (!(g_wide_l | g_wide_r) || !SmwWide_MovingLayer2() || (misc_level_layout_flags & 1))
    return;
  // (Map16 pages 0: air, water, coins...; 1 and up: ledges and solid blocks.)
  int x = GetSprXPos(k) + 8, y0 = (int16)GetSprYPos(k);
  for (int y = y0; y > y0 - 64; y -= 16) {
    if (BlockAt(2, x, y + 15) < 0x100) {
      // Free: on top of the layer 2 platform it was in. Only into the open: a block of
      // layer 1 there means it isn't standing in a platform but in something layer 2 moves
      // past it (Donut Plains 2's pillars: a Swooper was lifted into the ceiling).
      if (y != y0 && BlockAt(1, x, y) < 0x100 && BlockAt(1, x, y + 15) < 0x100)
        SetSprYPos(k, y);
      return;
    }
  }
  // Still inside after 3 blocks: not a platform's top (it stays where the level puts it).
}

int SmwWide_BgDx(int layer) {
  // Levels and the title's demo level, while they play, load (their fade in) and fade out:
  // the same correction throughout, or the background jumps into place.
  uint8 m = misc_game_mode;
  if (!(g_wide_l | g_wide_r) || g_wide_overworld || (misc_nmito_use_flag & 0xC0) || m < 0x02 || m > 0x16)
    return 0;
  int cam = (int16)mirror_current_layer1_xpos, l = g_wide_l, mid = kWideExtra / 2;
  if (m == 0x14 && !g_wide_title_pic) {
    // In a level, from the camera as it is now: the same at the frame's end (the NMI) as
    // for sprites drawn on the background during the frame (castle flames), after the
    // camera has moved for the frame.
    int r = 0;
    l = 0;
    LevelExtras(&l, &r);
    if (!(l | r))
      return 0;
  }
  if (layer == 1) {
    // Only where layer 2 is a background picture (not level geometry), and doesn't move
    // with layer 1 already.
    if (kBufferScrollingTiles_Layer2_Init_PtrsLong05895E[misc_level_mode_setting & 31] !=
        &BufferScrollingTiles_Layer2_Background)
      return 0;
    // Lunar Magic hacks have more speeds (>> 0-6, 3.40+ also x + x/5 and constant speeds):
    // the background where the camera in the view's middle (cam - l + mid) puts it.
    if (g_lunar_magic)
      return (int16)(Lm_Layer2XAt(cam - l + mid) - Lm_Layer2XAt(cam)) - mid + l;
    if (flag_layer2_horiz_scroll_level_setting == 1)
      return 0;
    if (flag_layer2_horiz_scroll_level_setting == 0)
      return l - mid;  // fixed (or moved by a scroll sprite): fixed to the view
    // Half speed: the picture's left edge at (view / 2) - 36, as in the middle of a level.
    return (((cam - l) >> 1) - mid / 2 + l) - (int16)mirror_current_layer2_xpos;
  }
  // Layer 3 holding text (message boxes, COURSE CLEAR and the score tally:
  // flag_disable_layer3_scroll): in the middle of this frame's view. (Set once when the
  // text appears, it slid away while Mario walks on after the goal and the view stands at
  // the level's end.) Not the smasher's picture (g_wide_l3_clip: its room has layer 3's
  // scrolling off too): it is where its sprite puts it, or it stood in the screen's middle
  // and its cut (made for the sprite's place) took off its right side (Iggy's Castle's
  // second room: the wooden stumps looked cut off).
  if (layer == 2 && flag_disable_layer3_scroll && !g_wide_title_pic && !g_wide_l3_clip)
    return -(g_wide_r - g_wide_l) / 2 - (int16)mirror_layer3_xpos;
  // Layer 3 at half speed: ScrollLayer3's tilesets 1 and 3 without tides. Not the title
  // (its layer 3 is the border), nor while a message box or COURSE CLEAR has layer 3
  // (flag_disable_layer3_scroll), nor the smasher's picture (g_wide_l3_clip).
  if (layer == 2 && !g_wide_title_pic && !flag_layer3_tide_level && !g_wide_l3_clip &&
      !flag_disable_layer3_scroll && (misc_level_tileset_setting == 1 || misc_level_tileset_setting == 3))
    return (((cam - l) >> 1) - mid / 2 + l) - (int16)mirror_layer3_xpos;
  return 0;
}

static struct { uint8 lo, hi, valid; } g_wide_smoke[4];

void SmwWide_SmokeAt(uint8 slot, uint16 x) {
  if (slot >= 4)
    return;
  uint8 lo = smoke_spr_xpos_lo[slot];
  x += (int8)(lo - (uint8)x);  // the place with that low byte nearest to x
  g_wide_smoke[slot].lo = lo, g_wide_smoke[slot].hi = x >> 8, g_wide_smoke[slot].valid = 1;
}

int SmwWide_SmokeX(uint8 slot) {
  uint8 lo = smoke_spr_xpos_lo[slot];
  if (slot < 4 && g_wide_smoke[slot].valid && g_wide_smoke[slot].lo == lo)
    return (int16)((g_wide_smoke[slot].hi << 8 | lo) - mirror_current_layer1_xpos);
  if (slot < 4)
    g_wide_smoke[slot].valid = 0;
  return (uint8)(lo - mirror_current_layer1_xpos);
}
uint8 g_wide_hud_rows;
uint8 g_wide_win_scale = 1;
int16 g_wide_win_dx;
int16 g_wide_win_open_l = 0, g_wide_win_open_r = 255;

uint8 SmwWide_WindowsAround(int x) {
  if (!(g_wide_l | g_wide_r))
    return (uint8)x;
  g_wide_win_scale = 2, g_wide_win_dx = x - 256;
  return 128;
}

uint8 g_wide_ow_l, g_wide_ow_r;
int g_wide_portrait_cx;
int16 g_wide_l3_x0, g_wide_l3_x1;
bool g_wide_l3_clip;

void SmwWide_OwFixTiles(int first, int n, int base16, uint8 base8) {
  if (!(g_wide_ow_l | g_wide_ow_r))
    return;
  for (int i = first; i < first + n; i++) {
    int x = base16 + (int8)(g_ram[0x200 + 4 * i] - base8);
    sprites_oamtile_size_buffer[i] = (sprites_oamtile_size_buffer[i] & 2) | SmwWide_OamXBits(x);
  }
}

int SmwWide_OwEventX(uint8 x8) {
  // (The game keeps 8 bits: of the two places 256 apart, the one nearer the view's middle.)
  int x = x8;
  if ((g_wide_ow_l | g_wide_ow_r) && x > 256 + (g_wide_ow_r - g_wide_ow_l) / 2)
    x -= 256;
  return x;
}

int SmwWide_OwCloudX(int x) {
  if (!(g_wide_ow_l | g_wide_ow_r))
    return x;
  return x < 0 ? x - g_wide_ow_l : x * kWideViewW / 256 - g_wide_ow_l;
}

int SmwWide_Layer3Pieces(int row, WidePiece *out) {
  int l = g_wide_l, r = g_wide_r, n = 0;
  if (!(l | r))
    return 0;
  if (g_wide_overworld && (g_wide_ow_l | g_wide_ow_r)) {
    // The main map. The border's tilemap (screen row y shows its row (y + 1) / 8): tile
    // columns 0-1 border, 2 the left frame, 3-6 the portrait, 7-8 the lives, 11-29 the
    // level name (row 4), 29 the right frame, 30 its shadow; rows 0-3 and 26-27
    // decorations (26: the shadow), 5 and 25 the frame, 6-24 the opening. Inside the
    // opening: the prompts, and START's arrows at columns 3-4, 15-16 and 27-28.
    int cx = (r - l) / 2, y = row + 1;
    if (y >= 48 && y < 200) {  // the opening's rows: frame, what's inside, frame
      // (START's arrows: the left and right one stay beside the frame.)
      int a = flag_pause ? 40 : 24, b = flag_pause ? 216 : 232;
      out[n++] = (WidePiece){ -l, a - l, -l, 0 };
      out[n++] = (WidePiece){ a + cx, b + cx, cx, 0 };
      out[n++] = (WidePiece){ b + r, 256 + r, r, 0 };
      return n;
    }
    if (y < 40) {
      // Above the frame: the portrait, lives and level name where they are in the other
      // display modes (relative to the screen's middle), the border's
      // columns 0-1 beside them in strips that each start at another height.
      static const uint8 kStart[10] = { 88, 152, 40, 200, 120, 16, 176, 64, 136, 104 };
      // (The portrait's sprites are moved to the same offset in SmwWide_ReadOam.)
      out[n++] = (WidePiece){ cx, 256 + cx, cx, 0 };
      int i = 0;
      for (int x = cx - 16; x > -l - 16 && n < kWideMaxPieces; x -= 16, i++)
        out[n++] = (WidePiece){ x, x + 16, x, (row + kStart[i]) % 224 - row };
      for (int x = 256 + cx; x < 256 + r && n < kWideMaxPieces; x += 16, i++)
        out[n++] = (WidePiece){ x, x + 16, x, (row + kStart[i]) % 224 - row };
      return n;
    }
    if (y < 48) {  // the frame's top: its corners at the edges, its edge (columns 4-27) between
      out[n++] = (WidePiece){ -l, 24 - l, -l, 0 };
      out[n++] = (WidePiece){ 232 + r, 256 + r, r, 0 };
      for (int x = 24 - l; x < 232 + r && n < kWideMaxPieces; x += 192)
        out[n++] = (WidePiece){ x, (x + 192 < 232 + r ? x + 192 : 232 + r), x - 32, 0 };
      return n;
    }
    out[n++] = (WidePiece){ -l, 88 - l, -l, 0 };
    out[n++] = (WidePiece){ 88 + r, 256 + r, r, 0 };
    if (y >= 208) {  // decorations: columns 12-29 once more in between
      out[n++] = (WidePiece){ 88 - l, 88 + r, 88 - l - 96, 0 };
    } else {  // the frame's bottom: columns 9-10 (plain) repeated
      for (int x = 88 - l; x < 88 + r && n < kWideMaxPieces; x += 16)
        out[n++] = (WidePiece){ x, x + 16, x - 72, 0 };
    }
    return n;
  }
  if (g_wide_overworld) {
    out[n++] = (WidePiece){ 0, 256, 0, 0 };
    // Beside it, strips of the border's columns 0-1 (window x 0-15), outwards from the
    // window. (No other columns are border from top to bottom: 29-31 have the frame's
    // shadow.) Strip i shows them from kStart[i] rows further down, around its 224 rows.
    static const uint8 kStart[10] = { 88, 152, 40, 200, 120, 16, 176, 64, 136, 104 };
    int i = 0;
    for (int x = -16; x > -l - 16 && n < kWideMaxPieces; x -= 16, i++)
      out[n++] = (WidePiece){ x, x + 16, x, (row + kStart[i]) % 224 - row };
    for (int x = 256; x < 256 + r && n < kWideMaxPieces; x += 16, i++)
      out[n++] = (WidePiece){ x, x + 16, x, (row + kStart[i]) % 224 - row };
    return n;
  }
  if (g_wide_title_pic) {
    // The title screen: its border (2 tiles thick on every side, screen row y shows tile
    // row (y + 1) / 8) at the picture's edges; the logo, the copyright line and the file and
    // player select menus in the screen's middle; between them, the demo level.
    int cx = (r - l) / 2, y = row + 1;
    if ((y < 16 || y >= 208) && l + r == kWideExtra) {
      // The top and bottom rows are wood planks: runs of a 3-tile piece between joints and
      // end caps. The 18 more tiles of the wide picture are 6 more pieces in those runs, so
      // every block stays whole and meets the corners as on the SNES (copies of a 224 pixel
      // stretch cut blocks). {picture tile column, border tile
      // column, tiles}: top row: corner and joint, 3 pieces (+3), end cap, joint, 3 pieces
      // (+3), end cap and corner; bottom row: up to its second run of 3 pieces (+6), the rest.
      static const uint8 kTop[5][3] = { { 0, 0, 15 }, { 15, 6, 9 }, { 24, 15, 13 }, { 37, 19, 9 }, { 46, 28, 4 } };
      static const uint8 kBottom[4][3] = { { 0, 0, 20 }, { 20, 11, 9 }, { 29, 11, 9 }, { 38, 20, 12 } };
      const uint8 (*t)[3] = y < 16 ? kTop : kBottom;
      for (int i = 0, nt = y < 16 ? 5 : 4; i < nt; i++) {
        int x0 = t[i][0] * 8 - l;
        out[n++] = (WidePiece){ x0, x0 + t[i][2] * 8, x0 - t[i][1] * 8, 0 };
      }
      return n;
    }
    out[n++] = (WidePiece){ -l, 16 - l, -l, 0 };
    out[n++] = (WidePiece){ 240 + r, 256 + r, r, 0 };
    if (y < 16 || y >= 208) {
      for (int x = 16 - l; x < 240 + r && n < kWideMaxPieces; x += 224)
        out[n++] = (WidePiece){ x, (x + 224 < 240 + r ? x + 224 : 240 + r), x - 16, 0 };
    } else {
      out[n++] = (WidePiece){ 16 + cx, 240 + cx, cx, 0 };
    }
    return n;
  }
  if (row >= g_wide_hud_rows) {
    if (!g_wide_l3_clip)
      return 0;
    out[0] = (WidePiece){ g_wide_l3_x0, g_wide_l3_x1, 0, 0 };
    return 1;
  }
  // The status bar: name and lives in the left corner, coins and score in the right one,
  // the rest (dragon coins, bonus stars, item box, time) in the screen's middle.
  // Screen row `row` shows tile row (row + 1) / 8: row 2 has the name in
  // columns 2-6 and the coins in 25-29, row 3 the lives in 3-5 and the score in 23-29;
  // the other rows only the item box's frame (columns 14-17).
  int cx = (r - l) / 2, t = (row + 1) >> 3;
  if (t != 2 && t != 3) {
    out[0] = (WidePiece){ cx, 256 + cx, cx, 0 };
    return 1;
  }
  int split = t == 2 ? 25 * 8 : 23 * 8;
  out[0] = (WidePiece){ -l, 64 - l, -l, 0 };
  out[1] = (WidePiece){ 64 + cx, split + cx, cx, 0 };
  out[2] = (WidePiece){ split + r, 256 + r, r, 0 };
  return 3;
}

uint8 SmwWide_OamXBits(int x) {
  // A 256 pixel picture: the SNES's bit ("off the window": x bit 8 of its 9), which is all
  // the packed table and the 256 pixel renderers know. (kWideOamHide there would read as
  // "in the window" once CompressOamEntExt masks it.)
  if (!(g_wide_l | g_wide_r))
    return (uint16)x >= 0x100;
  if (x < -kWideExtra - 32 || x >= 256 + kWideExtra + 16)
    return kWideOamHide;
  return ((x >> 8) & 1) | ((x >> 9) & 1) << 2;
}

void SmwWide_ReadOam(void) {
  if (!(g_wide_l | g_wide_r)) {  // the SNES's own: 9 bits from the packed table
    for (int i = 0; i < 128; i++) {
      int x = g_ram[0x200 + 4 * i] | ((g_ram[0x400 + (i >> 2)] >> ((i & 3) * 2)) & 1) << 8;
      g_wide_oam_x[i] = x >= 256 ? x - 512 : x;
    }
    return;
  }
  // The black screens before a level (game modes 0x10-0x12) show only "MARIO START!" and
  // the like, placed around the window's middle: they go in the screen's middle.
  int cx = (misc_game_mode >= 0x10 && misc_game_mode <= 0x12) ? (g_wide_r - g_wide_l) / 2 : 0;
  for (int i = 0; i < 128; i++) {
    // The 9 bits from the packed table: what the SNES shows. Some screens update only that
    // (the map's fade-in kept the size buffer of an earlier frame: the portrait was missing,
    // the hole in the border showed the map). x bit 9 from the size buffer only when its
    // bit 8 agrees with the packed one, i.e. the byte is this frame's.
    uint8 b = sprites_oamtile_size_buffer[i];
    int hi = (g_ram[0x400 + (i >> 2)] >> ((i & 3) * 2)) & 1;
    int x = g_ram[0x200 + 4 * i] | hi << 8;
    if ((b & 4) && (b & 1) == hi)
      x -= 512;  // (10-bit two's complement: x bit 9 set)
    else if (x >= 256 + g_wide_r)
      x -= 512;  // 9 bits, left of the window
    g_wide_oam_x[i] = x + cx;
  }
  // The title screen: a sprite the game parks behind the logo while the title opens
  // (priority 0, tile 0x60, at 113, 55) showed once the logo moved to the screen's middle.
  // Priority 0 sprites in the logo's area move with it.
  if (g_wide_title_pic) {
    int tcx = (g_wide_r - g_wide_l) / 2;
    for (int i = 0; tcx && i < 128; i++) {
      int x = g_wide_oam_x[i], y = g_ram[0x201 + 4 * i], prio = (g_ram[0x203 + 4 * i] >> 4) & 3;
      if (prio == 0 && y >= 24 && y < 116 && x >= 16 && x < 240)
        g_wide_oam_x[i] = x + tcx;
    }
  }
  // The main map's portrait (Mario at window x 30 + the offset of the frame it was drawn in,
  // and the 16 tiles around it at 24-55, rows 7-38) belongs to the border's top band, which
  // is drawn at this frame's offset. The game draws it while the map loads, with the
  // camera still elsewhere, and keeps it through the fade-in; and the view can move after
  // it is drawn in a frame (SmwWide_EndFrame). Moved by the difference, it stays in its
  // hole (a hole showed the map; a pixel's gap showed beside Mario).
  // (On submaps too, whose band is at offset 0: between the main map and a submap the
  // portrait drawn for one was shown with the other's border.)
  if (g_wide_overworld) {
    int pcx = g_wide_portrait_cx, d = (g_wide_ow_r - g_wide_ow_l) / 2 - pcx;
    for (int i = 0; d && i < 128; i++) {
      int x = g_wide_oam_x[i], y = g_ram[0x201 + 4 * i];
      if (y < 40 && x >= pcx + 8 && x < pcx + 72)
        g_wide_oam_x[i] = x + d;
    }
  }
}

bool SmwWide_InView(int wx, int min, int limit) {
  return wx >= min - g_wide_l && wx < limit + g_wide_r;
}

int SmwWide_SpawnX(int x) {
  return (int16)x >= 128 ? x + g_wide_r : x - g_wide_l;
}

int SmwWide_RandX(uint8 r) {
  if (!(g_wide_l | g_wide_r))
    return r;
  return r * (256 + g_wide_l + g_wide_r) / 256 - g_wide_l;
}

// The view's extra pixels left of the window that the tilemaps are filled for, -1: none.
// (The title screen's picture is wide with no extras for the game code: only tilemaps.)
static int TileViewL(void) {
  return g_wide_l | g_wide_r ? g_wide_l : g_wide_title_l | g_wide_title_r ? g_wide_title_l : -1;
}

bool SmwWide_TilesWide(void) {
  return TileViewL() >= 0;
}

int SmwWide_TileCol0(void) {
  int l = TileViewL();
  if (l < 0)
    return -8;
  // The 32 columns from 3 left of the view's first one: 2 spare columns on each side of
  // the view's 25-26 (the game uploads one column per frame). -8 with 72 / 72.
  return -3 - ((l + 8) >> 4);
}

void SmwWide_TitleCircle(void) {
  if (g_wide_title_l | g_wide_title_r)  // at twice the size around the screen's middle
    g_wide_win_scale = 2, g_wide_win_dx = (g_wide_title_r - g_wide_title_l) / 2 - 128;
}

uint16 g_wide_sparkle_x;

uint8 SmwWide_XHiNear(uint8 lo, uint16 x) {
  return (uint16)(x + (int8)(lo - (uint8)x)) >> 8;
}

#endif  // SMW_WIDESCREEN
