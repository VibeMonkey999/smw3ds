// Bottom-screen drawing for the menu: rectangles and text in the game's own font.
//
// The CPU draws the screen's picture (RGB565) into memory, only when something changed;
// the GPU shows it (bottom_3ds.c), uploading only the changed rectangle, so an idle menu
// costs next to nothing. Pixels of kUiTransparent show what the GPU draws underneath (the
// LEVEL theme's live background while playing).
#pragma once
#include <stdbool.h>
#include <stdint.h>

enum { kUiW = 320, kUiH = 240, kUiCharW = 8, kUiCharH = 8 };

// Special characters in Ui_Text strings.
#define UI_UP "\x01"
#define UI_DOWN "\x02"
#define UI_LEFT "\x03"
#define UI_RIGHT "\x04"
#define UI_TIMES "\x05"

// RGB565.
#define UI_RGB(r, g, b) ((uint16_t)(((r) >> 3) << 11 | ((g) >> 2) << 5 | (b) >> 3))
// A screen pixel of this color (magenta, not used by any theme) is see-through.
enum { kUiTransparent = 0xf81f };

// Builds the font from the game graphics in the assets (call after the assets are loaded).
void Ui_Init(void);
// Before any game data is loaded (the ROM picker): libctru's console font (zlib
// license, part of the program), mixed case, with the same black outline. Ui_Init
// replaces it with the game's font.
void Ui_InitFallbackFont(void);
bool Ui_UsingFallbackFont(void);
// Takes over the bottom screen from the text console (stdout goes to the debug log), or
// gives it back (error screens print there). Needs Bottom_Init.
void Ui_TakeScreen(void);
void Ui_ReleaseScreen(void);

void Ui_FillRect(int x, int y, int w, int h, uint16_t color);
void Ui_FrameRect(int x, int y, int w, int h, uint16_t color);  // 1-pixel border
// Text in the game's bold font (upper case; lower case is drawn as upper case), or the
// fallback font (mixed case; bytes 0x80-0xFF as '?'). Scale 1 or 2. Returns the x after
// the last character.
int Ui_Text(int x, int y, const char *s, uint16_t color, int scale);
int Ui_TextWidth(const char *s, int scale);
// The screen's picture (layout as below) and whether it changed since the last Takes.
// TakeCleared: it was all filled with kUiTransparent (then only what was drawn after
// counts as changed); TakeChanged: the changed rectangle [x0, x1] x [y0, y1]. Taking
// resets them.
const uint16_t *Ui_Screen(void);
bool Ui_ScreenChanged(void);
bool Ui_TakeCleared(void);
bool Ui_TakeChanged(int *x0, int *y0, int *x1, int *y1);

// Off-screen pictures (the menu's background) use the framebuffer's layout: column x is
// kUiH pixels, bottom row first. UI_INDEX is the pixel at (x, y).
#define UI_INDEX(x, y) ((x) * kUiH + (kUiH - 1 - (y)))
// Draws into `buf` (kUiW * kUiH pixels) instead of the screen; NULL: the screen again.
void Ui_SetTarget(uint16_t *buf);
// The picture Ui_ClearRect restores (NULL: black).
void Ui_SetBackground(const uint16_t *bg);
void Ui_ClearRect(int x, int y, int w, int h);
// A rectangle of another picture (same layout; NULL: black).
void Ui_CopyRect(const uint16_t *src, int x, int y, int w, int h);
// Text with (default) or without its black outline (dark text on a light bar).
void Ui_SetOutline(bool on);

// The wooden plank of SMW's title-screen border (layer 3 tiles 0x55-0x5A over 0x65-0x6A
// of GFX28): 48x16 pixels, color indexes 0-3 (0 = transparent).
enum { kUiPlankW = 48, kUiPlankH = 16 };
extern uint8_t g_ui_plank[kUiPlankH][kUiPlankW];
