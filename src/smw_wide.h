// Widescreen (docs/ARCHITECTURE.md, "Widescreen"): the picture shows more of the level than
// the SNES's 256 pixels. Only with SMW_WIDESCREEN; without it every macro here is the
// original value, so the game code is upstream's.
//
// The game's camera ($1A, "the window") is not changed: it stays the left edge of the
// 256 pixels the SNES showed. The wide view is kWideViewW pixels that contain the window:
// WIDE_L more pixels to its left and WIDE_R to its right (72 and 72 in the middle of a
// level; at a level's ends the view stops at the level's edge, so 0 and 144, or 144 and
// 0). Game code that asks "is this on screen" asks for -WIDE_L .. 255 + WIDE_R instead of
// 0 .. 255. Both are 0 wherever the picture stays 256 wide (title, cutscenes, rooms
// narrower than the view, the setting off).
#ifndef SMW_WIDE_H_
#define SMW_WIDE_H_

#ifdef SMW_WIDESCREEN
#include "types.h"

enum {
  kWideViewW = 400,                // the view's width (the 3DS top screen)
  kWideExtra = kWideViewW - 256,   // WIDE_L + WIDE_R whenever the view is wide
};

extern uint8 g_wide_setting;       // set by the platform: show the wide view where possible
extern uint8 g_wide_l, g_wide_r;   // this frame's extra pixels left / right of the window

// Brings g_wide_l / g_wide_r up to date with the game mode, the level and the camera.
// Called at the start of every game frame and whenever a level's camera has moved.
void SmwWide_Update(void);
// At the end of every game frame: the view from the camera's final place (only l / r).
void SmwWide_EndFrame(void);
// The title screen's opening circle, on the wide picture (smw_wide.h, "Windows").
void SmwWide_TitleCircle(void);
extern int g_wide_title_l, g_wide_title_r;
// First tile column (of 32, in blocks relative to camera x / 16) the level's layer 1 and 2
// tilemaps hold: -8 on the SNES (the map's 512 pixels centered on the window), moved so
// that they are centered on the view.
int SmwWide_TileCol0(void);
// Lunar Magic hacks stream their tilemaps with lm.c's own code, which works the columns out
// again: rows of 20 blocks from 2 left of the window, and when scrolling the column 1 left or
// 17 right of it (enough for 256 pixels; in the wide view the margins showed old tilemap
// contents). While the tilemaps hold the wide view's columns (SmwWide_TilesWide), rows are
// all 32 blocks from SmwWide_TileCol0's first column and the columns loaded when scrolling
// are its first and last, as in the game's own streaming. WIDE_LM_COL(orig, col): `orig`
// (the SNES's offset from the window's column) or SmwWide_TileCol0() + col.
bool SmwWide_TilesWide(void);
#define WIDE_LM_COL(orig, col) (SmwWide_TilesWide() ? SmwWide_TileCol0() + (col) : (orig))
#define WIDE_LM_ROW_BLOCKS (SmwWide_TilesWide() ? 32 : 20)

// Sprite tiles (OAM). The SNES's 9-bit x can't hold every position of a 400 pixel view
// around the window (-160 .. 399), so while the view is wide a tile's byte in the game's
// size buffer ($0420: bit 0 = x bit 8, bit 1 = size) also has bit 2 = x bit 9, a 10-bit
// two's complement x. SmwWide_OamXBits gives bits 0 and 2 for a tile at window x `x`
// (kWideOamHide: not on screen). Code that still writes 9 bits is read as before, with
// 256 .. 255 + WIDE_R in the right margin. SmwWide_ReadOam (with the OAM upload) turns the
// buffers into g_wide_oam_x for the renderers.
enum { kWideOamHide = 4 };
uint8 SmwWide_OamXBits(int x);
void SmwWide_ReadOam(void);
extern int16 g_wide_oam_x[128];

// Layer 3 pictures made for a 256 pixel screen are drawn in pieces: window columns
// [x0, x1) show the layer moved dx pixels right of its SNES place and dy pixels up (screen
// row y shows the layer's row y + dy); what no piece covers shows nothing of the layer. SmwWide_Layer3Pieces gives screen row `row`'s pieces
// (0: the layer as it is):
// - The status bar, the top g_wide_hud_rows rows of a wide level (0: none): tile columns
//   0-13 (name, lives, dragon coins, bonus stars) at the picture's left edge, 14-17 (the
//   item box) in its middle, 18-31 (time, coins, score) at its right edge.
// - The overworld's border on a submap: in its SNES place around the map, and its two
//   leftmost tile columns (plain border) repeated over the margins beside it, each strip
//   starting at another height (so its decorations don't line up in rows; the pieces
//   change at the rows where a strip's 224 rows start over).
// - The overworld's border on the main map, whose opening is 144 pixels wider: the left
//   part (frame, portrait, lives) at the picture's left edge, the right part (level name,
//   frame, shadow) at its right edge, between them a copy of the top and bottom band's
//   decorations; what is drawn inside the opening (the prompts) in the screen's middle.
// - A single picture on layer 3 that a sprite moves around (the layer 3 smasher: 144 pixels
//   in a 512 pixel tilemap): only its own columns, so its copy 512 pixels away, which a 256
//   pixel screen never shows, isn't seen either (g_wide_l3_x0 / x1, set by the sprite each
//   frame; SmwWide_Update clears them).
typedef struct WidePiece { int16 x0, x1, dx, dy; } WidePiece;
extern int16 g_wide_l3_x0, g_wide_l3_x1;
extern bool g_wide_l3_clip;
enum { kWideMaxPieces = 12 };
extern uint8 g_wide_hud_rows;
int SmwWide_Layer3Pieces(int row, WidePiece *out);

// Windows. The SNES's window 1 and 2 positions are 0 .. 255, too few for the view, so the
// renderers draw a window position v at window x = v * g_wide_win_scale + g_wide_win_dx
// (on every line, both windows), except that a left edge at 0 stays the picture's left
// edge and a right edge at 255 its right edge. An effect that is centered on the screen
// (message boxes) sets dx = WIDE_CX; one around a point anywhere in the view (the level
// end's circle around the player, the keyhole) is computed at half size around 128 with
// scale 2 and dx = the point's window x - 256 (SmwWide_WindowsAround). The game code sets
// them every frame it computes such an effect; they go back to 1 and 0 outside levels.
extern uint8 g_wide_win_scale;
extern int16 g_wide_win_dx;
// The positions that count as the picture's edges: a left edge <= g_wide_win_open_l, a
// right edge >= g_wide_win_open_r (0 and 255; on the wide main map 16 and 240, the
// border's frame: the submap switch's box stays at those when it is done).
// -1 / 256: none (positions 0 and 255 are where they are, as the spotlight's cone needs).
extern int16 g_wide_win_open_l, g_wide_win_open_r;
// Returns the center to compute the effect around (128), or `x` itself when the view isn't
// wide (the SNES: its low byte). WIDE_WIN_W(w): the effect's widths, halved after that.
uint8 SmwWide_WindowsAround(int x);
#define WIDE_WIN_W(w) (g_wide_win_scale == 2 ? (w) >> 1 : (w))

// The overworld. On the main map the view is wide like a level's (the camera unchanged,
// the view stopped at the map's edges): WIDE_OW_L / WIDE_OW_R are WIDE_L / WIDE_R there.
// On submaps they are 0: the picture is wide (the border goes on), but the map and all
// its game code stay 256 (the submaps share one sheet: beside one is the next).
extern uint8 g_wide_ow_l, g_wide_ow_r;
extern int g_wide_portrait_cx;  // WIDE_OW_CX when the map's portrait was drawn (smw_04.c)
#define WIDE_OW_L g_wide_ow_l
#define WIDE_OW_R g_wide_ow_r
#define WIDE_OW_CX ((g_wide_ow_r - g_wide_ow_l) / 2)
#define WIDE_OW_X_OFF(x) ((uint16)((x) + g_wide_ow_l) >= 256 + g_wide_ow_l + g_wide_ow_r)
#define WIDE_OW_XBITS(x) ((g_wide_ow_l | g_wide_ow_r) ? SmwWide_OamXBits((int16)(x)) : 0)
// Gives OAM tiles first .. first + n - 1, drawn with 8-bit x around `base8` (the low byte
// of window x `base16`), their x bits in the size buffer. Nothing unless the main map is wide.
void SmwWide_OwFixTiles(int first, int n, int base16, uint8 base8);
// An event tile's sprites: its 8-bit x on screen as a window x in the view.
int SmwWide_OwEventX(uint8 x8);
// A cloud's spawn x (relative to the camera): at the view's left edge, or along its width.
int SmwWide_OwCloudX(int x);

#define WIDE_L g_wide_l
#define WIDE_R g_wide_r
// Sprite spawning's extras: WIDE_L / WIDE_R.
// Where layer 2 is solid and a scroll sprite moves it (Vanilla Dome 1's second room,
// 0x1EF: its platforms sink as Mario goes right), an enemy spawned earlier than on the
// SNES can find its platform higher than the level expects and start inside it, and then
// fell through. SmwWide_LiftOutOfLayer2: a sprite just placed there
// whose lowest pixel is inside a layer 2 block goes up a block at a time until it is free
// (it drops onto the platform). Spawning at the SNES's distances instead made them pop up
// inside the picture (they popped out of nowhere).
bool SmwWide_MovingLayer2(void);
void SmwWide_LiftOutOfLayer2(uint8 k);
// (From the room as it is now: while a room loads, its first sprites are loaded before
// SmwWide_Update has seen it, and a range from the room before left a gap the scrolling
// spawn line had already passed: the Donut Secret House's first boo ring never loaded.)
int SmwWide_SpawnExtra(int right);
#define WIDE_SPAWN_L SmwWide_SpawnExtra(0)
#define WIDE_SPAWN_R SmwWide_SpawnExtra(1)
// Line-guided chainsaws, grinders and fuzzies placed at an x with bit 4 clear start 320
// pixels left of where they load (SprXXX_LineGuided_Init_ChainsawEntry): from the SNES's
// spawn line (32 past the window's right edge) that is 32 left of its left edge, to come
// in from behind on their line. From the wide spawn line it was inside the view (Cheese
// Bridge Area: a saw appeared in mid air to the left of the player). Scrolling right,
// they load from their own column 0x120 - WIDE_SPAWN_L right of
// the window instead, so they start 32 left of the view's edge, on the line the level
// puts them on (moved further left, some started off their line and fell). While the
// level scrolls, `g_wide_spawn_pass` says which column is being loaded: 1 the usual one
// (without those), 2 theirs (only those); 0 elsewhere (level load: all).
extern uint8 g_wide_spawn_pass;
bool SmwWide_SpawnSkip(const uint8 *entry);
void SmwWide_LateSpawns(void);
#define WIDE_SPAWN_SKIP(entry) (g_wide_spawn_pass && SmwWide_SpawnSkip(entry))
// SubOffscreen's tables: the right limits (even entries) go out by WIDE_R, the left ones by WIDE_L.
#define WIDE_DESPAWN(odd) ((odd) ? -g_wide_l : g_wide_r)
// When the sprite slots run out. A level gets few slots (its sprite memory setting: Yoshi's
// Island 3's swinging platforms only 2), and the wide view loads sprites earlier and keeps
// them longer than the SNES's window, so a level can need more than it has: Yoshi's Island
// 3's last swinging platform found both of its slots taken (by the two before it) and never
// loaded, Donut Plains 3's grey platforms (0xE0: 3 sprites) loaded 2 of 3.
// In the wide view a sprite that finds no slot (SmwWide_NoSlot, from
// LoadOneSprite) takes the slot of one the SNES would have erased already, off the window
// on the other side (WIDE_NOTE_OFFSCREEN: SubOffscreen's SNES test, next to its wide one);
// if there is none it waits, retried every frame (SmwWide_RetrySpawns) up to the column
// the SNES loads it from, so it is never later than on the SNES. A group (0xE0, 0xDE)
// waits for room for all of it until that column (SmwWide_DeferGroup), then loads as many
// as fit, as the SNES does. While it loads earlier than the SNES would, the slot it takes
// is only one whose sprite is out of the view as well (nothing vanishes in sight then).
// (That state is outside RAM: a save state loaded while an entry waits drops the wait.)
void SmwWide_NoteOffscreen(uint8 k, int odd, uint16 snes_test);
uint8 SmwWide_NoSlot(uint8 i, const uint8 *entry, uint8 lo, uint8 hi);
bool SmwWide_DeferGroup(uint8 i, PointU16 pt, uint8 lo, uint8 hi, int n);
void SmwWide_RetrySpawns(void);
#define WIDE_NOTE_OFFSCREEN(k, odd, v) SmwWide_NoteOffscreen(k, odd, (uint16)((v) - WIDE_DESPAWN(odd)))
// Size-buffer value of a tile moved off screen (the SNES: x = 0x180), and the x bits of a
// tile drawn at normal sprite k's own x (the SNES: its "off screen horizontally" flag).
#define WIDE_OAM_HIDDEN ((g_wide_l | g_wide_r) ? kWideOamHide : 1)
#define WIDE_SPR_XBITS(k) SmwWide_OamXBits((int16)(GetSprXPos(k) - mirror_current_layer1_xpos))
// Whether window x `x` (16 bits, signed or not) is outside the picture (the SNES: >= 256).
#define WIDE_X_OFF(x) ((uint16)((x) + g_wide_l) >= 256 + g_wide_l + g_wide_r)
// Backgrounds near a level's ends. The view stops at a level's edge while the game's camera
// goes on to the window's middle, so a background the game scrolls from the camera (layer 2
// at half speed or fixed, layer 3 at half speed) would move while the level doesn't.
// SmwWide_BgDx(layer) (1: BG2, 2: BG3) is what to add to the scroll the game writes, so
// that it scrolls with the view instead (0 in the middle of a level, and for layers that
// move with layer 1).
int SmwWide_BgDx(int layer);
#define WIDE_BG_DX(layer) SmwWide_BgDx(layer)
// Smoke sprites keep only the low byte of their x. WIDE_SMOKE(slot, x) after a smoke
// sprite's x is set remembers where it is (x: a 16-bit level x near it, e.g. its sprite's
// or the player's); SmwWide_SmokeX gives its window x for drawing (in the window, as on
// the SNES, when nothing was remembered for it). Not in save states: a puff lasts a second.
void SmwWide_SmokeAt(uint8 slot, uint16 x);
int SmwWide_SmokeX(uint8 slot);
#define WIDE_SMOKE(slot, x) SmwWide_SmokeAt(slot, x)
// What is centered on the screen (not on the window): its x in the window is 128 + WIDE_CX.
// (In a level from the camera as it is now: things drawn during the frame after the camera
// moved, the disco ball or the item in the box, then stay where the picture's middle is
// when it is drawn; g_wide_l / g_wide_r are from before the camera moved.)
int SmwWide_Cx(void);
#define WIDE_CX SmwWide_Cx()
#define WIDE_TILE_COL0() SmwWide_TileCol0()
#else
#define WIDE_OW_L 0
#define WIDE_OW_R 0
#define WIDE_OW_CX 0
#define WIDE_OW_X_OFF(x) ((uint16)(x) >= 0x100)
#define WIDE_OW_XBITS(x) 0
#define WIDE_L 0
#define WIDE_R 0
#define WIDE_SPAWN_L 0
#define WIDE_SPAWN_R 0
#define WIDE_SPAWN_SKIP(entry) 0
#define WIDE_DESPAWN(odd) 0
#define WIDE_NOTE_OFFSCREEN(k, odd, v) ((void)0)
#define WIDE_OAM_HIDDEN 1
#define WIDE_SPR_XBITS(k) spr_xoffscreen_flag[k]
#define WIDE_X_OFF(x) ((uint16)(x) >= 256)
#define WIDE_SMOKE(slot, x) ((void)0)
#define WIDE_BG_DX(layer) 0
#define WIDE_WIN_W(w) (w)
#define WIDE_CX 0
#define WIDE_TILE_COL0() (-8)
#define WIDE_LM_COL(orig, col) (orig)
#define WIDE_LM_ROW_BLOCKS 20
#endif

// Things the game draws tile by tile itself (extended, minor extended, bounce, coin, score
// and cluster sprites, some sprites' extra tiles). `wx` is the thing's x in the window as a
// signed value: WIDE_WX(its 16-bit level x), only evaluated in the wide view.
// WIDE_VIEW(orig, wx, min, limit): "is it on screen". `orig` is the SNES's own test and is
// what is asked while the picture is 256 wide; in the wide view the test is
// min - WIDE_L <= wx < limit + WIDE_R (min / limit: the SNES's range in the window).
// WIDE_OAMX(wx): the x bits for the tile's size byte (see SmwWide_OamXBits), 0 on the SNES,
// whose code for these writes an 8-bit x only.
// WIDE_SPAWN_X(x): a spawn x relative to the camera, moved out to the view's edge (right of
// the window's middle by WIDE_R, left of it by WIDE_L). WIDE_RAND_X(r): a random byte spread
// over the view's width instead of the window's.
#ifdef SMW_WIDESCREEN
bool SmwWide_InView(int wx, int min, int limit);
int SmwWide_SpawnX(int x);
int SmwWide_RandX(uint8 r);
#define WIDE_ON (g_wide_l | g_wide_r)
// WIDE_SEL(orig, wide): `wide` in the wide view, the SNES's `orig` otherwise (for 8-bit
// distance tests that are only right while everything on screen is within 256 pixels).
// WIDE_IN_WINDOW(pos): is level x `pos` inside the SNES's 256 pixel window; always true on
// the SNES, where the code asking was already told "on screen". For effects whose RAM has
// no x high byte (smoke, sparkles, Z's): they are only made where an 8-bit x is enough.
#define WIDE_SEL(orig, wide) (WIDE_ON ? (wide) : (orig))
#define WIDE_IN_WINDOW(pos) (!WIDE_ON || (uint16)WIDE_WX(pos) < 256)
#define WIDE_WX(pos) ((int16)((uint16)(pos) - mirror_current_layer1_xpos))
#define WIDE_VIEW(orig, wx, min, limit) (WIDE_ON ? SmwWide_InView(wx, min, limit) : (orig))
#define WIDE_OAMX(wx) (WIDE_ON ? SmwWide_OamXBits(wx) : 0)
#define WIDE_SPAWN_X(x) SmwWide_SpawnX(x)
#define WIDE_RAND_X(r) SmwWide_RandX(r)
#else
#define WIDE_VIEW(orig, wx, min, limit) (orig)
#define WIDE_OAMX(wx) 0
#define WIDE_SEL(orig, wide) (orig)
#define WIDE_IN_WINDOW(pos) 1
#define WIDE_SPAWN_X(x) (x)
#define WIDE_RAND_X(r) (r)
#endif

// Additions for the things drawn in the margins (smw_01.c / smw_02.c):
// WIDE_OAM_OFF: the size-buffer value of a tile moved off screen that is right in both
// pictures (kWideOamHide alone is x bit 8 clear, which the 256 pixel picture shows).
// Minor extended sprites the SNES draws from their x low byte alone (sparkles, glitter,
// Z's, egg shell pieces) get a high byte when they are made in the wide view.
// SmwWide_XHiNear(lo, x): the high byte of the place with low byte `lo` nearest to level
// x `x`. WIDE_SPARKLE_NEAR(x) before SpawnSparkles (whose x is 8 bits): a level x near it.
#ifdef SMW_WIDESCREEN
#define WIDE_OAM_OFF (WIDE_ON ? kWideOamHide : 1)
uint8 SmwWide_XHiNear(uint8 lo, uint16 x);
extern uint16 g_wide_sparkle_x;
#define WIDE_SPARKLE_NEAR(x) ((void)(g_wide_sparkle_x = (x)))
#else
#define WIDE_OAM_OFF 1
#define WIDE_SPARKLE_NEAR(x) ((void)0)
#endif

#endif  // SMW_WIDE_H_
