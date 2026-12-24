// Widescreen: see smw_wide.h and docs/ARCHITECTURE.md, "Widescreen".
#ifdef SMW_WIDESCREEN
#include "smw_wide.h"
#include "snes/ppu.h"
#include "smw_rtl.h"
#include "variables.h"
#include "funcs.h"
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

uint8 g_wide_setting;
uint8 g_wide_l, g_wide_r;
uint8 g_wide_t, g_wide_b;
static bool g_wide_overworld;  // this frame's picture is the overworld (SmwWide_Update)
int g_wide_title_l, g_wide_title_r;  // the title screen's picture extras (game code sees none)
static bool g_wide_title_pic;  // the picture is the title screen's (kept while it fades out)
// The portrait's entries in g_wide_oam_x and the band offset they are placed for (SmwWide_ReadOam).
static uint32 g_wide_oam_portrait[4];
static int g_wide_oam_band;
static void PortraitFollowsBand(void);
static void FineWindowsOff(void);

// A level's extras from its width and the camera: the view is the kWideViewW pixels
// around the window's middle, stopped at the level's edges.
// Kept in RAM (so in save states), in spare bits of the Luigi byte (smw_rtl.h): this room's
// picture stays 256 wide because its camera doesn't move sideways (see SmwWide_Update), and
// its camera doesn't move up or down (vertical scrolling off: TallRows), it is the bonus game.
enum { kWideRam = 0x19C7F, kWideRam_FixedRoom = 2, kWideRam_FixedY = 4, kWideRam_BonusGame = 8 };

// Decided while a room loads (modes 0x11 - 0x13), from its scroll settings. The bonus game:
// the room loaded while its flag ($1425) is on (LoadLevel's kLoadLevel_BonusLevelSublevelsLo);
// the flag already comes on in the level before, when the 100th bonus star is counted.
static void NoteRoom(void) {
  bool fixed = !flag_layer1_horiz_scroll_level_setting && !l1_l2_scroll_spr_spriteid[0];
  bool fixed_y = !flag_layer1_vert_scroll_level_setting;
  g_ram[kWideRam] = (g_ram[kWideRam] & ~(kWideRam_FixedRoom | kWideRam_FixedY | kWideRam_BonusGame)) |
                    (fixed ? kWideRam_FixedRoom : 0) | (fixed_y ? kWideRam_FixedY : 0) |
                    (flag_active_bonus_game ? kWideRam_BonusGame : 0);
}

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

// Fading out (the title before its demo starts over or before the map, a level or a room,
// the map before a level): the picture being left keeps what it had (SmwWide_Update).
static bool FadingOut(uint8 mode) {
  return mode == 0x02 || mode == 0x0B || mode == 0x0F || mode == 0x10 || mode == 0x15 || mode == 0x16;
}

// The level's height in pixels for the tall view: the view doesn't go below it.
static int LevelHeight(void) {
  if (misc_level_layout_flags & 1)  // vertical levels: their screens (the camera stops a screen before)
    return camera_last_screen_vert * 256;
  // Lunar Magic: its height setting; with its flag 0x40 the camera goes 15 lines further
  // down (LmHook_HandleStandardLevelCameraScrollD), to the level's last line.
  return g_lunar_magic ? lm_level_height : 0x1B0;
}

// The tall view's rows above the window (smw_wide.h) from the camera as it is now, -1 where
// the picture stays 224 lines: the 240 lines around the window (8 above, 8 below), stopped
// at the level's top and bottom: view_top = clamp(camera y - 8, -1, height - 241),
// rows above = camera y - view_top. The height doesn't depend on the width: rooms that stay
// 256 wide are 256x240 too, all 16 lines above the window where the camera doesn't move up
// or down (see below). 224 lines: the overworld (its own rule, TallUpdate), levels lower than
// 240 lines. In the level's own modes from its preparation (the tilemaps are filled then, and
// the fade in starts tall). The entrance scenes too (below).
// The title screen's demo level: only its picture is tall, as only its picture is wide (the
// demo replays recorded input: the game code sees no extras). SmwWide_EndFrame asks with
// g_tall_title set, for the picture; the game code (SmwWide_Update) gets 224 lines.
static bool g_tall_title;

// Layer 2's 432-line picture in its 64x64 map (the game's own levels: a background in any
// level, the level's layer 2 in horizontal ones): tile rows 0..53 hold its lines 0..431,
// rows 54..63 (lines 432..511, also -80..-1) the game never fills or shows (leftover VRAM, the
// overworld's layer 2; the overworld rewrites the whole map). The tall view's 16 extra lines
// don't stop at layer 2's ends (the view follows the camera and the level only), so where
// they reach those rows TallUpdate fills them (L2EdgeRows): below line 431 layer 2's own
// picture continued (it repeats its bottom rows with the period they have: Valley of Bowser
// 2's 0x115 pillars go on down, the user 2026-12-12: "it doesnt make sense to have no
// graphics under the platforms"); above line 0 an empty tile where layer 2 is the level's
// (Wendy's Castle's 0x0D4 platforms hang from nothing), the background's picture continued
// where it is one (its top rows with their period: Vanilla Secret 1's top, caves).
// Vertical levels' layer 2 and Lunar Magic's tilemaps are rings the game fills as the layer
// moves: not touched.
enum { kL2EdgeNone, kL2EdgeLevel, kL2EdgeBackground };
extern void (*kBufferScrollingTiles_Layer2_Init_PtrsLong05895E[32])(void);  // smw_05.c

static int L2EdgeKind(int t) {
  if (g_lunar_magic || !((mirror_main_screen_layers | mirror_sub_screen_layers) & 2))
    return kL2EdgeNone;
  void (*f)(void) = kBufferScrollingTiles_Layer2_Init_PtrsLong05895E[misc_level_mode_setting & 31];
  int kind = f == &BufferScrollingTiles_Layer2_Background ? kL2EdgeBackground :
             f == &BufferScrollingTiles_Layer2 && !(misc_level_layout_flags & 1) ? kL2EdgeLevel :
             kL2EdgeNone;
  // Its y in the 512-line map (lines 0x1B0..0x1FF are the ones above line 0; a sprite moves
  // Wendy's Castle's to -1): the view shows its lines y + 1 - t .. y + 240 - t.
  int l2 = mirror_current_layer2_ypos & 0x1FF;
  if (l2 >= 0x1B0)
    l2 -= 0x200;
  if (l2 + 1 - t >= 0 && l2 + kWideViewH - t <= 0x1AF)
    return kL2EdgeNone;
  return kind;
}

static uint16 L2RowAddr(uint16 map, int r, int half) {  // a 64x64 map's tile row r, half 0/1
  return (map + (r >> 5) * 0x800 + half * 0x400 + (r & 31) * 32) & 0x7FFF;
}

static bool L2RowsSame(uint16 map, int a, int b) {
  const uint16 *v = g_ppu->vram;
  for (int half = 0; half < 2; half++)
    if (memcmp(&v[L2RowAddr(map, a, half)], &v[L2RowAddr(map, b, half)], 64))
      return false;
  return true;
}

// The background's period (tile rows) at its top (bottom = false) or bottom: the smallest p
// whose rows repeat for at least 8 rows from that edge (a sky: 1).
static int L2Period(uint16 map, bool bottom) {
  for (int p = 1; p <= 27; p++) {
    int n = p > 8 ? p : 8, r = 0;
    for (; r < n && r + p < 54; r++)
      if (!(bottom ? L2RowsSame(map, 53 - r, 53 - r - p) : L2RowsSame(map, r, r + p)))
        break;
    if (r == n)
      return p;
  }
  return 2;  // (none: its edge block row repeated)
}

static int g_l2_blank_char = -1;  // an all-0 8x8 tile (transparent), found in VRAM

static bool ZeroTile(uint16 chars, int c) {
  const uint16 *v = g_ppu->vram;
  for (int k = 0; k < 16; k++)
    if (v[(chars + c * 16 + k) & 0x7FFF])
      return false;
  return true;
}

static void L2EdgeRows(int kind) {
  uint8 sc = g_ppu->bgXsc[1];
  if ((sc & 3) != 3)
    return;  // (not a 64x64 map)
  uint16 map = (sc & 0xFC) << 8;
  const uint16 *v = g_ppu->vram;
  static uint16 rows[10][64];  // tile rows 54..63: 54..58 below line 431, 59..63 above line 0
  // Below: row 54 + j is row 54 - p + j mod p (both kinds).
  int pb = L2Period(map, true);
  for (int j = 0; j < 5; j++)
    for (int half = 0; half < 2; half++)
      memcpy(&rows[j][half * 32], &v[L2RowAddr(map, 54 - pb + j % pb, half)], 64);
  if (kind == kL2EdgeLevel) {  // above: empty
    uint16 chars = (g_ppu->bgTileAdr >> 4 & 0xF) << 12;
    int c = g_l2_blank_char;
    if (c < 0 || !ZeroTile(chars, c))  // (the last such tile: the level's own graphics come first)
      for (c = 1023; c >= 0 && !ZeroTile(chars, c); c--) {}
    if (c < 0)
      return;
    g_l2_blank_char = c;
    for (int r = 5; r < 10; r++)
      for (int i = 0; i < 64; i++)
        rows[r][i] = c;
  } else {  // above: row -1 - j (63 - j) is row p - 1 - j mod p
    int pt = L2Period(map, false);
    for (int r = 5; r < 10; r++) {
      int j = 63 - (54 + r), src = pt - 1 - j % pt;
      for (int half = 0; half < 2; half++)
        memcpy(&rows[r][half * 32], &v[L2RowAddr(map, src, half)], 64);
    }
  }
  for (int r = 0; r < 10; r++)
    for (int half = 0; half < 2; half++) {
      uint16 a = L2RowAddr(map, 54 + r, half);
      if (memcmp(&v[a], &rows[r][half * 32], 64))
        SmwCopyToVram(a, (const uint8 *)&rows[r][half * 32], 64);
    }
}

static int g_l2_edge;  // TallRows: L2EdgeKind, the view shows layer 2's unfilled rows

static int TallRows(void) {
  uint8 mode = misc_game_mode;
  g_l2_edge = 0;
  if (!g_wide_setting)
    return -1;
  if (g_tall_title) {
#if defined(PPU_WIDE) && !defined(PPU_TALL)
    return -1;  // (tools/wide-pc.sh's TALL=0 build draws 224 lines: the title's border as before)
#endif
    if (!(mode >= 0x03 && mode <= 0x0A) || !(g_wide_title_l | g_wide_title_r))
      return -1;
  } else if (!(mode >= 0x12 && mode <= 0x14) || g_wide_title_pic || g_wide_overworld) {
    return -1;
  }
  // Mode 7 rooms (the bosses' rooms) don't move up or down either: as below, the extra lines
  // go above the window (the status bar's black or Bowser's sky; the lava, the floor and
  // Bowser's roof stay at the picture's bottom, where the SNES has them: below the roof was
  // nothing). Their own IRQ split and HDMA: rows above the window are line 1's state, the
  // plane's math goes on upwards (gpu_ppu.c, ppu.c).
  if (misc_nmito_use_flag & 0xC0)
    return kWideTallExtra;
  // The entrance scenes (the castle gate, the ghost house door, the "no Yoshi" sign): the
  // game's own one-screen rooms, loaded in place of a level's first room (LoadLevel's
  // kEntranceData_*), played as player state 0x0A until the scene fades out. Made for the
  // SNES's 224 lines: they keep the bars (the user, 2026-12-11).
  if (player_current_state == 0x0A)
    return -1;
  // The bonus game's room (0x000/0x100): its striped frame stops at the window's top, the 16
  // lines above showed only the background behind it. 224 lines too (the user, 2026-12-24).
  if (g_ram[kWideRam] & kWideRam_BonusGame)
    return -1;
  int h = LevelHeight();
  if (h < kWideViewH)
    return -1;
  // (A layer's first visible line shows its line y + 1: the window shows the level's lines
  // camera y + 1 .. + 224, the view top + 1 .. top + 240, kept inside the level's 0 .. h - 1.)
  int cam = (int16)mirror_current_layer1_ypos;
  // The game's horizontal levels have 512-line tilemaps (64x64 tiles), so a camera below the
  // level shows its rows again from the top: 0x012 keeps its camera at 0x200, which shows
  // the level's lines 1 .. 224 (the view stopped below the level showed its top band from
  // past the level's end).
  bool ring512 = !(misc_level_layout_flags & 1) && !g_lunar_magic;
  if (ring512)
    cam &= 0x1FF;
  // A room that stays 256 wide and whose camera doesn't move up or down (vertical scrolling
  // off: Yoshi's House, bonus rooms, the rooms before a boss) is a single picture made for
  // the SNES's 224 lines, its floor at the window's bottom (the ground is a block or two:
  // below it was the background): the extra lines go above it, where the level goes on.
  int above = kWideTallExtra / 2;
  if (!(g_wide_l | g_wide_r) && (g_ram[kWideRam] & kWideRam_FixedY))
    above = kWideTallExtra;
  int top = cam - above;
  if (top > h - kWideViewH - 1)
    top = h - kWideViewH - 1;
  if (top < -1)
    top = -1;
  int t = cam - top;
  t = t < 0 ? 0 : t > kWideTallExtra ? kWideTallExtra : t;
  // Layer 2 doesn't move the view (the user, 2026-12-12: the camera jumped as Wendy's
  // Castle's and Valley of Bowser 2's platforms neared their ends): where the view's extra
  // lines show layer 2 above its line 0 or below its line 431, L2EdgeRows fills those rows.
  g_l2_edge = L2EdgeKind(t);
  return t;
}

// The tall overworld's 8 rows above the window show the border's tilemap row above row 0:
// row 63 of layer 3's 64x64 map (VRAM 0x5BE0), which the game leaves empty (the SNES never
// shows it). While the overworld is tall it holds a copy of the border's row 30 (plain fill,
// never shown either), and its old contents are put back afterwards. (Drawing those rows in
// pieces of their own, from rows 29-30, split the GPU renderer's bands at the window's top,
// and its first row then showed the map through the border.)
enum { kOwL3Row63 = 0x5BE0, kOwL3Row30 = 0x53C0 };
static bool g_ow_row63;           // row 63 holds the copy
static uint8 g_ow_row63_keep[64]; // its contents before

static void OwRowAbove(bool tall) {
  uint8 row[64], fill[64];
  if (!tall) {
    if (g_ow_row63)
      SmwCopyToVram(kOwL3Row63, g_ow_row63_keep, sizeof(g_ow_row63_keep)), g_ow_row63 = false;
    return;
  }
  SmwCopyFromVram(kOwL3Row63, row, sizeof(row));
  SmwCopyFromVram(kOwL3Row30, fill, sizeof(fill));
  if (!memcmp(row, fill, sizeof(row)))
    return;
  if (!g_ow_row63) {
    if (memcmp(row, row + 2, sizeof(row) - 2))
      return;  // (not empty: a hack uses it)
    memcpy(g_ow_row63_keep, row, sizeof(row)), g_ow_row63 = true;
  }
  SmwCopyToVram(kOwL3Row63, fill, sizeof(fill));
}

// While a level or room fades out the height is kept.
static void TallUpdate(void) {
  if (g_wide_setting && (g_wide_l | g_wide_r | g_wide_t | g_wide_b) && FadingOut(misc_game_mode))
    return;
  int t = TallRows();
  // The overworld (main map and submaps, while it loads, fades in and shows): its 224 lines
  // in the picture's middle, where they are with the bars (the portrait, lives and level
  // name don't move), 8 rows of border above it and, on the main map, its opening 8 rows
  // taller with the frame's bottom and the band below it 8 rows lower (SmwWide_Layer3Pieces;
  // on submaps the border's rows below the window, plain). The game code is unchanged.
  if (g_wide_overworld && (g_wide_l | g_wide_r))
    t = kWideTallExtra / 2;
  OwRowAbove(g_wide_overworld && t > 0);
  if (t >= 0 && g_l2_edge)
    L2EdgeRows(g_l2_edge);
  g_wide_t = t < 0 ? 0 : t;
  g_wide_b = t < 0 ? 0 : kWideTallExtra - t;
}

bool SmwWide_LmTall(void) {
  return TallRows() >= 0;
}

int SmwWide_LmTop(uint16 y) {
  int t = TallRows();
  return (int16)y - (t < 0 ? 0 : t);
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
    // 240 lines like a level's (the border at the picture's edges: SmwWide_Layer3Pieces).
    // Fading out keeps the picture's height: its own, not the game code's 224 lines (the
    // fade starts on a frame that began with the title's mode), also on the frame it ends.
    static uint8 title_t, title_b;
    if (FadingOut(misc_game_mode) || misc_game_mode < 0x03 || misc_game_mode > 0x0A) {
      g_wide_t = title_t, g_wide_b = title_b;
    } else {
      g_tall_title = true;
      TallUpdate();
      g_tall_title = false;
      title_t = g_wide_t, title_b = g_wide_b;
    }
    return;
  }
  // The camera's final place this frame (the camera code, then scroll sprites and
  // auto-scroll move it after SmwWide_Update ran): the picture must be cut from it, or the
  // view lags a frame behind and the level creeps by the camera's movement near its ends.
  if (!(g_wide_l | g_wide_r)) {
    TallUpdate();
    return;
  }
  int l = g_wide_l, r = g_wide_r;
  if (misc_game_mode == 0x14)
    LevelExtras(&l, &r);
  else if (g_wide_overworld && (g_wide_ow_l | g_wide_ow_r) && !ow_players_map[player_current_character])
    MainMapExtras(&l, &r), g_wide_ow_l = l, g_wide_ow_r = r;
  if (l | r)
    g_wide_l = l, g_wide_r = r;
  PortraitFollowsBand();
  TallUpdate();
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
  if (g_wide_setting && (g_wide_l | g_wide_r) && FadingOut(mode))
    return;
  int l = 0, r = 0, ow_l = 0, ow_r = 0;
  g_wide_title_l = g_wide_title_r = 0;
  g_wide_l3_clip = false;  // (a layer 3 picture's sprite sets it again each frame it runs)
  if (mode != 0x14)
    g_wide_win_scale = 1, g_wide_win_dx = 0, FineWindowsOff();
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
        // The tall view's 8 more map lines below the SNES's: the camera stops 8 pixels
        // higher (WIDE_OW_YMAX in smw_04.c's camera code), here also for a camera from
        // before (the display mode switched on the map, a save state from another mode).
        // Only the SNES's own range (up to 0x132): a hack's other limits stay as they are.
        int cy = (int16)mirror_current_layer1_ypos, ymax = WIDE_OW_YMAX(0x131);
        if (mode == 0x0E && cy > ymax && cy <= 0x132)
          mirror_current_layer1_ypos = mirror_current_layer2_ypos = ymax;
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
      if (mode != 0x14)
        NoteRoom();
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
  TallUpdate();
}

int16 g_wide_oam_x[128];
int8 g_wide_oam_top[128];
// Per OAM slot: the tile marked as above the window (SmwWide_OamTop): its x | number << 8 |
// attributes << 16 | 1 << 24 (0: none), and its window y.
static uint32 g_wide_top_mark[128];
static int8 g_wide_top_wy[128];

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
  if (m != 0x14)  // loading: the room's own fixed-camera rule (see SmwWide_Update)
    NoteRoom();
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
// rest of its group: the 3 platforms of a 0xE0 entry, same number and x). `unseen_only`
// (while the wide view loads x earlier than the SNES would, and always for a sprite that
// isn't KeepsWaiting's): only one that is out of the view too (at most 8 pixels of it at
// the view's edge), so nothing vanishes in sight before the SNES would load x. 0xFF if
// there is none.
static uint8 Evict(int x, uint8 lo, uint8 hi, bool unseen_only) {
  int odd = x - mirror_current_layer1_xpos >= 128;  // loading on the right: room from the left
  int k = -1, far = 0;
  for (int j = hi; j > (int8)lo; j--) {
    int wx = (int16)(GetSprXPos(j) - mirror_current_layer1_xpos), d = odd ? -wx : wx;
    bool unseen = odd ? wx < -8 - g_wide_l : wx >= 248 + g_wide_r;  // (at most 8 pixels at the edge)
    if (SnesGone(j, odd) && (unseen || !unseen_only) && (k < 0 || d > far))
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

static bool KeepsWaiting(uint8 id);

int g_wide_load_cam = -1;

// Whether level x is in the columns the SNES loads a room's first sprites from (96 left
// of the window to 160 right of it, LoadSpritesOnLevelLoad).
static bool InSnesLoadColumns(int x) {
  int d = x - (g_wide_load_cam & ~15);
  return d >= -96 && d < 0x1A0;
}

// While a room's first sprites load: the slot of one loaded from the wide view's extra
// columns (the one furthest out), for an entry the SNES loads then. 0xFF if there is none.
static uint8 EvictLoadExtra(int x, uint8 lo, uint8 hi) {
  if (!InSnesLoadColumns(x))
    return 0xFF;
  int k = -1, far = 0;
  for (int j = hi; j > (int8)lo; j--) {
    int sx = GetSprXPos(j), d = abs(sx + 8 - (g_wide_load_cam + 128));
    if (spr_current_status[j] && spr_load_status_table_index[j] < 128 && !InSnesLoadColumns(sx) && (k < 0 || d > far))
      k = j, far = d;
  }
  if (k < 0)
    return 0xFF;
  sprites_load_status[spr_load_status_table_index[k]] = 0;  // (it loads again when the view comes near)
  spr_current_status[k] = 0;
  g_wide_snes_out[k][0] = g_wide_snes_out[k][1] = 0;
  return k;
}

uint8 SmwWide_NoSlot(uint8 i, const uint8 *e, uint8 lo, uint8 hi) {
  if (!WideSpawning() || i >= 128)
    return 0xFF;
  SpriteList();
  int x = EntryX(e);
  uint8 k = g_wide_load_cam >= 0 ? EvictLoadExtra(x, lo, hi) : Evict(x, lo, hi, Early(x) || !KeepsWaiting(e[2]));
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
  bool unseen_only = Early(pt.x) || !KeepsWaiting(SpriteList()[1 + 3 * i + 2]);
  while (FreeSlots(lo, hi) < n && Evict(pt.x, lo, hi, unseen_only) != 0xFF) {}
  if (FreeSlots(lo, hi) >= n || !Early(pt.x))
    return false;  // (from the SNES's column on: as many as fit, as on the SNES)
  SetPending(i, true);
  return true;
}

// Entries that keep waiting for a slot up to the SNES's own column even where they then
// start inside the view: sprites the level needs to be played as it was made (platforms
// and other things to stand on, keys, keyholes, switches, springboards, Yoshi, items and
// blocks, the goal, message and info boxes, bosses, the dark room's light), by sprite
// number: the wait only runs in the original game (WideSpawning: no Lunar Magic hacks),
// where the numbers are always these sprites. Everything else (the enemies) is dropped
// once it would start inside the view, as on the SNES when its column finds no slot.
static bool KeepsWaiting(uint8 id) {
  switch (id) {
  case 0x0E:  // keyhole
  case 0x19:  // message box text
  case 0x29:  // Koopa Kid
  case 0x2C: case 0x2D:  // Yoshi egg, baby Yoshi
  case 0x2F:  // springboard
  case 0x35:  // Yoshi
  case 0x3E:  // P-switch
  case 0x41: case 0x42: case 0x43:  // dolphins (ridden across water)
  case 0x45:  // directional coins
  case 0x49:  // growing / shrinking pipe end
  case 0x4A:  // goal sphere
  case 0x87:  // Lakitu's cloud
  case 0x9C:  // the Hammer Brother's flying blocks
  case 0xA0:  // Bowser's scene
  case 0xA3:  // grey platform on a chain
  case 0xA9:  // Reznor
  case 0xB1:  // creating / eating block
  case 0xC0: case 0xC1:  // grey platform on lava, flying grey turn blocks
  case 0xE0:  // 3 platforms on chains (a group)
    return true;
  }
  return (id >= 0x52 && id <= 0x64) ||  // moving hole, throw block, net door, platforms, skulls, rope
         (id >= 0x6A && id <= 0x6D) ||  // coin game cloud, wall springboards, invisible solid block
         (id >= 0x74 && id <= 0x84) ||  // items, vine, goal tape, Peach, P-balloon, key, bonus game, ? blocks
         (id >= 0x89 && id <= 0x8F) ||  // layer 3 smasher, Yoshi's house, ghost house exit, warp hole, scale platforms
         (id >= 0xB7 && id <= 0xBB) ||  // carrot top lifts, info box, timed lift, castle block
         (id >= 0xC4 && id <= 0xC8);    // falling grey platform, Big Boo boss, dark room, invisible mushroom, light switch
}

// Whether entry `e`, loaded at level x now, would start inside the view: drawn from 8
// left of its start to 16 right of it (16 to either side for a line-guided chainsaw,
// grinder or fuzzy, 0x65-0x68: those start 15 right of x with x bit 4 set, else 320 left
// of it, SprXXX_LineGuided_Init_ChainsawEntry; 5 Eeries, 0xDE: 32 to either side of x),
// and up to 32 above it. Above or below the view (horizontal levels are up to 432 high)
// counts as out of it.
static bool StartsInView(const uint8 *e, int x) {
  int x0 = x - 8, x1 = x + 16;
  if (e[2] >= 0x65 && e[2] <= 0x68)
    x0 = x + ((x & 0x10) ? 15 : -0x140) - 16, x1 = x0 + 32;
  else if (e[2] == 0xDE)
    x0 = x - 40, x1 = x + 48;
  int cam = mirror_current_layer1_xpos, y = (e[0] & 0xF0) | (e[0] & 1) << 8;
  int wy = y - (int16)mirror_current_layer1_ypos;
  return x1 > cam - g_wide_l && x0 < cam + 256 + g_wide_r && wy + 16 > -g_wide_t && wy - 32 < 224 + g_wide_b;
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
    // One that waited until it would start inside the view isn't loaded (it would appear
    // out of nothing in sight: Cheese Bridge Area's saws, Forest of Illusion 2's urchins
    // and fish), as on the SNES when its column finds no slot; except what the level needs.
    if (!KeepsWaiting(e[2]) && StartsInView(e, x))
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

// SmwWide_FineWindows' shape: window rows -16 .. 239 (kFineTop above the window's first).
enum { kFineTop = 16, kFineRows = kFineTop + 240 };
static struct {
  bool on;
  uint8 scale;                    // g_wide_win_scale / g_wide_win_dx it was made with
  int16 dx;
  uint8 l8[224], r8[224];         // the game's table (HDMA entry n: window row n)
  int16 x0[kFineRows], x1[kFineRows];
} g_fine;

void SmwWide_FineWindows(const uint8 *top, const uint8 *bottom, uint8 r0, uint8 cy) {
  g_fine.on = false;
  // (The title's circle: its game code sees no extras, its picture is wide and tall.)
  if (!(g_wide_l | g_wide_r | g_wide_t | g_wide_b | g_wide_title_l | g_wide_title_r))
    return;
  int s = timer_hdmawindow_scaling_factor;
  int cx = r0 * g_wide_win_scale + g_wide_win_dx;  // (the center in window x)
  // The radius in 1/16 pixels: the game's s, or for the level end's circle (the circle
  // table in both halves, in a level) in a wide view eased from view / 256 times s.
  int r16 = s * 16, extra = g_wide_l + g_wide_r;
  if (bottom && misc_game_mode == 0x14 && extra)
    r16 = r16 * (256 * 240 + extra * s) / (256 * 240);
  for (int i = 0; i < kFineRows; i++) {
    int w = i - kFineTop;  // (the rows as the game's loop makes them: d = 1 next to cy)
    int d = w < cy ? cy - w : w - cy + 1;
    const uint8 *tab = w < cy ? top : bottom;
    g_fine.x0[i] = 1, g_fine.x1[i] = 0;
    if (!tab || d * 16 >= r16)
      continue;
    int h = tab[d * 2048 / r16] * r16 >> 12;  // (as UpdateHDMAWindowBuffer_00CC14)
    g_fine.x0[i] = cx - h, g_fine.x1[i] = cx + h + 1;
  }
  for (int i = 0; i < 224; i++)
    g_fine.l8[i] = misc_hdmawindow_effect_table[2 * i], g_fine.r8[i] = misc_hdmawindow_effect_table[2 * i + 1];
  g_fine.scale = g_wide_win_scale, g_fine.dx = g_wide_win_dx;
  g_fine.on = true;
}

static void FineWindowsOff(void) {
  g_fine.on = false;
}

bool SmwWide_FineWindowRow(int w, uint8 l8, uint8 r8, int *x0, int *x1) {
  if (!g_fine.on || !(g_wide_l | g_wide_r | g_wide_t | g_wide_b) ||
      g_fine.scale != g_wide_win_scale || g_fine.dx != g_wide_win_dx || w < -kFineTop || w >= 240)
    return false;
  int e = w < 0 ? 0 : w > 223 ? 223 : w;  // (the rows outside the window show these)
  if (l8 != g_fine.l8[e] || r8 != g_fine.r8[e])
    return false;
  *x0 = g_fine.x0[w + kFineTop], *x1 = g_fine.x1[w + kFineTop];
  return true;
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

bool SmwWide_TallL3ShowsBar(const uint8 *bar, const uint8 *post, int y) {
  enum {
    kXsc = offsetof(Ppu, bgXsc[2]) - offsetof(Ppu, inidisp),
    kV = offsetof(Ppu, vScroll[2]) - offsetof(Ppu, inidisp),
  };
  if (bar[kXsc] != post[kXsc])
    return false;
  int vb = bar[kV] | bar[kV + 1] << 8, vp = post[kV] | post[kV + 1] << 8;
  int d = (y + vp - vb) & ((post[kXsc] & 2 ? 512 : 256) - 1);  // (the tilemap's height)
  return d >= 1 && d <= g_wide_hud_rows;
}

// The title screen's border (SmwWide_Layer3Pieces): 2 tiles thick on every side, screen row y
// showing its layer line y + 1 (tile row (y + 1) / 8): the top planks lines 0-15 (the SNES
// shows 1-15), the bottom ones 208-223, the sides' blocks between them (16 lines each, lines
// 16k + 1 .. 16k + 16, the joint at their last two). In the middle the logo, the copyright
// line and the menus; between them and the border, the demo level.
// Tall (240 lines, the window's 224 at rows g_wide_t ..): the planks at the picture's top
// and bottom edges (picture rows 0-15 show lines 0-15, rows 224-239 lines 208-223), the
// sides from line 16 down to line 207 with one block twice (lines 97-112, picture rows
// 97-112 and 113-128) for the 16 more rows, the middle where it is in the window (centered
// on the screen in the vanilla demo, g_wide_t 8) without its planks' rows: the demo level
// shows in the rows the planks leave.
enum { kTitleSideRepeat = 113 };

static int TitlePieces(int row, WidePiece *out) {
  int l = g_wide_l, r = g_wide_r, n = 0, cx = (r - l) / 2, y = row + 1;
  bool tall = (g_wide_t | g_wide_b) && l + r == kWideExtra;
  int p = row + g_wide_t;  // (picture row)
  if (!tall)
    row = row < 0 ? 0 : row > 223 ? 223 : row, y = row + 1;
  // The plank rows: their line, -1: a side row (the side's line `side`, the middle's when
  // `mid`).
  int plank = -1, side = y;
  bool mid = true;
  if (!tall) {
    plank = y < 16 || y >= 208 ? y : -1;
  } else if (p < 16) {
    plank = p;
  } else if (p >= 224) {
    plank = p - 16;
  } else {
    side = p < kTitleSideRepeat ? p : p - 16;
    mid = y >= 16 && y < 208;
  }
  if (plank >= 0 && l + r == kWideExtra) {
    // The top and bottom rows are wood planks: runs of a 3-tile piece between joints and
    // end caps. The 18 more tiles of the wide picture are 6 more pieces in those runs, so
    // every block stays whole and meets the corners as on the SNES (copies of a 224 pixel
    // stretch cut blocks). {picture tile column, border tile
    // column, tiles}: top row: corner and joint, 3 pieces (+3), end cap, joint, 3 pieces
    // (+3), end cap and corner; bottom row: up to its second run of 3 pieces (+6), the rest.
    static const uint8 kTop[5][3] = { { 0, 0, 15 }, { 15, 6, 9 }, { 24, 15, 13 }, { 37, 19, 9 }, { 46, 28, 4 } };
    static const uint8 kBottom[4][3] = { { 0, 0, 20 }, { 20, 11, 9 }, { 29, 11, 9 }, { 38, 20, 12 } };
    const uint8 (*t)[3] = plank < 16 ? kTop : kBottom;
    for (int i = 0, nt = plank < 16 ? 5 : 4; i < nt; i++) {
      int x0 = t[i][0] * 8 - l;
      out[n++] = (WidePiece){ x0, x0 + t[i][2] * 8, x0 - t[i][1] * 8, plank - y };
    }
    return n;
  }
  out[n++] = (WidePiece){ -l, 16 - l, -l, side - y };
  out[n++] = (WidePiece){ 240 + r, 256 + r, r, side - y };
  if (plank >= 0) {  // (a picture of another width: copies of the planks' middle)
    for (int x = 16 - l; x < 240 + r && n < kWideMaxPieces; x += 224)
      out[n++] = (WidePiece){ x, (x + 224 < 240 + r ? x + 224 : 240 + r), x - 16, 0 };
  } else if (mid) {
    out[n++] = (WidePiece){ 16 + cx, 240 + cx, cx, 0 };
  }
  return n;
}

int SmwWide_Layer3Pieces(int row, WidePiece *out) {
  int l = g_wide_l, r = g_wide_r, n = 0;
  if (!(l | r))
    return 0;
  if (g_wide_title_pic)
    return TitlePieces(row, out);
  if (!g_wide_overworld)  // (rows above / below the window: the nearest row's pieces)
    row = row < 0 ? 0 : row > 223 ? 223 : row;
  else if (row < 0)
    row = 0;  // (the overworld's 8 rows above the window: as row 0, see OwRowAbove)
  if (g_wide_overworld && (g_wide_ow_l | g_wide_ow_r)) {
    // The main map. The border's tilemap (screen row y shows its row (y + 1) / 8): tile
    // columns 0-1 border, 2 the left frame, 3-6 the portrait, 7-8 the lives, 11-29 the
    // level name (row 4), 29 the right frame, 30 its shadow; rows 0-3 and 26-27
    // decorations (26: the shadow), 5 and 25 the frame, 6-24 the opening. Inside the
    // opening: the prompts, and START's arrows at columns 3-4, 15-16 and 27-28.
    // In the tall view (8 more rows below the window) the opening is 8 rows taller: the
    // frame's bottom and the band below it are drawn 8 rows lower (dy -8).
    int cx = (r - l) / 2, y = row + 1, dy = 0;
    if (g_wide_t | g_wide_b) {
      if (y >= 200 && y < 208) {  // the opening's new rows: the frame beside the map
        out[n++] = (WidePiece){ -l, 24 - l, -l, -8 };
        out[n++] = (WidePiece){ 232 + r, 256 + r, r, -8 };
        return n;
      }
      if (y >= 208)
        y -= 8, dy = -8;
    }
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
    out[n++] = (WidePiece){ -l, 88 - l, -l, dy };
    out[n++] = (WidePiece){ 88 + r, 256 + r, r, dy };
    if (y >= 208) {  // decorations: columns 12-29 once more in between
      out[n++] = (WidePiece){ 88 - l, 88 + r, 88 - l - 96, dy };
    } else {  // the frame's bottom: columns 9-10 (plain) repeated
      for (int x = 88 - l; x < 88 + r && n < kWideMaxPieces; x += 16)
        out[n++] = (WidePiece){ x, x + 16, x - 72, dy };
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

void SmwWide_Layer3Image(int image) {
  // Images 11 / 44 end with row 51, 17 / 41 (tileset 5 / 13: the same y) with row 52.
  int last = image == 11 || image == 44 ? 51 : image == 17 || image == 41 ? 52 : 0;
  if (!g_wide_setting || !last)
    return;
  enum { kLastRow = 54 };  // the view's bottom line at y 0xC0: 0xC0 + 240 = 432, row 54
  int n = kLastRow - last;
  for (int half = 0; half < 2; half++) {  // (the picture is in both bottom screens of the 64x64 map)
    uint16 row = 0x5800 + half * 0x400 + (last - 32) * 32;
    uint8 below[3 * 64], tiles[64];
    SmwCopyFromVram(row + 32, below, n * 64);
    if (memcmp(below, below + 2, n * 64 - 2))
      continue;  // (not empty: something else is there)
    SmwCopyFromVram(row, tiles, sizeof(tiles));
    for (int i = 1; i <= n; i++)
      SmwCopyToVram(row + i * 32, tiles, sizeof(tiles));
  }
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

void SmwWide_OamTop(int slot, int wy) {
  const uint8 *e = &g_ram[0x200 + 4 * (slot &= 127)];
  bool top = WIDE_TALL && wy <= -16 && wy >= -15 - g_wide_t && e[1] == (uint8)wy;
  g_wide_top_mark[slot] = top ? e[0] | e[2] << 8 | e[3] << 16 | 1u << 24 : 0;
  g_wide_top_wy[slot] = top ? wy : 0;
}

void SmwWide_OamTopForget(int from) {
  for (int i = from; i < 128; i++)
    g_wide_top_mark[i] = 0;
}

// The marked slots that still hold their tile (not written over by another, nor moved).
static void ReadOamTop(void) {
  for (int i = 0; i < 128; i++) {
    const uint8 *e = &g_ram[0x200 + 4 * i];
    g_wide_oam_top[i] = g_wide_top_mark[i] && e[1] == (uint8)g_wide_top_wy[i] &&
        g_wide_top_mark[i] == (e[0] | e[2] << 8 | e[3] << 16 | 1u << 24) ? g_wide_top_wy[i] : 0;
  }
}

void SmwWide_ReadOam(void) {
  ReadOamTop();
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
  memset(g_wide_oam_portrait, 0, sizeof(g_wide_oam_portrait));
  if (g_wide_overworld) {
    int pcx = g_wide_portrait_cx, d = (g_wide_ow_r - g_wide_ow_l) / 2 - pcx;
    for (int i = 0; i < 128; i++) {
      int x = g_wide_oam_x[i], y = g_ram[0x201 + 4 * i];
      if (y < 40 && x >= pcx + 8 && x < pcx + 72)
        g_wide_oam_x[i] = x + d, g_wide_oam_portrait[i >> 5] |= 1u << (i & 31);
    }
    g_wide_oam_band = pcx + d;
  }
}

// Frames whose NMI uploads no OAM (the submap switch's processes 1-4, which upload the new
// map's tilemaps instead) keep the last upload's sprites, so g_wide_oam_x isn't read again:
// the portrait stayed where it was for the map before (Yoshi's Island's band, offset 0)
// while the border was already drawn for the main map's (72), and its hole showed the map
// for 4 frames ("Mario disappears, the background flashes"). The portrait's tiles follow
// the band (a frame with an upload places them again in SmwWide_ReadOam).
static void PortraitFollowsBand(void) {
  int d = (g_wide_ow_r - g_wide_ow_l) / 2 - g_wide_oam_band;
  if (!g_wide_overworld || !d)
    return;
  for (int i = 0; i < 128; i++)
    if (g_wide_oam_portrait[i >> 5] >> (i & 31) & 1)
      g_wide_oam_x[i] += d;
  g_wide_oam_band += d;
}

bool SmwWide_InView(int wx, int min, int limit) {
  return wx >= min - g_wide_l && wx < limit + g_wide_r;
}

bool SmwWide_InViewY(int wy, int min, int limit) {
  if (limit < 0xF0)
    limit = limit + g_wide_b < 0xF0 ? limit + g_wide_b : 0xF0;
  return wy >= min - g_wide_t && wy >= -15 && wy < limit;
}

// OAM y 0xF1..0xFF is read as -15..-1, above the window (a sprite coming in from the top).
// The SNES showed those lines' wrap only from line 0 on, so the game's draw routines don't
// always hide such a tile of something just below the window: GetDrawInfo hides from 0xF0
// (bank 1) or 0xF4 (bank 2), the skull raft adds 3 after its test; on the SNES the bottom
// pixel row or two of such a tile showed on the hidden line 0 or line 1, in the tall view
// the whole tile showed above the window (Vanilla Dome 3's skull rafts falling off the
// bottom). Which way such a tile is meant is decided from the sprite that drew it:
// the one of y and y - 256 nearer the sprite's own window y. The tiles a sprite's code left
// at 0xF1..0xFF (those whose y it changed) while it is in the window's lower half or below
// are hidden (0xF0) as the game's own off-screen tests do. Only where the picture is tall:
// the 224-line picture wraps them as the SNES did.
static int16 g_wide_spr_wy;
static bool g_wide_spr_low;
static uint8 g_wide_spr_oamy[128];

void SmwWide_SpriteBegin(uint8 k) {
  g_wide_spr_low = false;
  if (!WIDE_TALL || !spr_current_status[k])
    return;
  int wy = (int16)(GetSprYPos(k) - mirror_current_layer1_ypos);
  if (wy <= 0xF1 - 128)  // (y - 256 is nearer for every y 0xF1..0xFF)
    return;
  g_wide_spr_wy = wy, g_wide_spr_low = true;
  for (int i = 0; i < 128; i++)
    g_wide_spr_oamy[i] = g_ram[0x201 + 4 * i];
}

void SmwWide_SpriteEnd(void) {
  if (!g_wide_spr_low)
    return;
  g_wide_spr_low = false;
  for (int i = 0; i < 128; i++) {
    uint8 *y = &g_ram[0x201 + 4 * i];
    if (*y > 0xF0 && *y != g_wide_spr_oamy[i] && g_wide_spr_wy > *y - 128)
      *y = 0xF0;
  }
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
