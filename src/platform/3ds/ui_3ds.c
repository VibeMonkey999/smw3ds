// Bottom-screen drawing (see ui_3ds.h).
//
// Font: the bold font of SMW's status bar and overworld (layer 3 graphics file GFX28:
// digits at tiles 0x00-0x09, A-Z at 0x0A-0x23, white with a black outline). It's read
// from smw_assets.dat, i.e. from your own ROM, when the game starts. A few
// characters it doesn't have are taken from the message-box font (GFX2A, ink only) with
// the same outline added, and the rest (: / % + < > = ...) are small shapes drawn here.
#include <3ds.h>
#include <stdio.h>
#include <string.h>
#include <sys/iosupport.h>

#include "types.h"
#include "funcs.h"
#include "assets/smw_assets.h"
#include "assets_rom.h"
#include "bottom_3ds.h"
#include "ui_3ds.h"

// A glyph pixel: 0 transparent, 1 fill (the text color), 2 outline (black).
static uint8 g_font[128][kUiCharH][kUiCharW];
// The screen's picture. The GPU shows it (bottom_3ds.c): it uploads the changed part as a
// texture and draws it over the live background where it isn't kUiTransparent.
static uint16 g_screen[kUiW * kUiH];
static uint16 *g_fb;                // g_screen once the screen is taken
static uint16 *g_target;            // where drawing goes: g_fb or an off-screen picture
static const uint16 *g_background;  // what Ui_ClearRect restores
static bool g_outline = true;
static int g_dirty_x0 = kUiW, g_dirty_x1 = -1, g_dirty_y0 = kUiH, g_dirty_y1 = -1;
static bool g_cleared;  // the whole screen was filled with kUiTransparent since the last Take

// SNES 2bpp tile: 8 rows of (plane 0 byte, plane 1 byte), bit 7 = leftmost pixel.
static int TilePixel(const uint8 *tile, int x, int y) {
  return (tile[y * 2] >> (7 - x) & 1) | (tile[y * 2 + 1] >> (7 - x) & 1) << 1;
}

static void GlyphFromBoldTile(int ch, const uint8 *gfx, int tile) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) {
      int c = TilePixel(gfx + tile * 16, x, y);
      g_font[ch][y][x] = c == 0 ? 0 : c == 3 ? 2 : 1;
    }
}

// Adds a 1-pixel outline (8 neighbors) around the fill pixels of a glyph.
static void AddOutline(int ch) {
  uint8 (*g)[8] = g_font[ch];
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++) {
      if (g[y][x])
        continue;
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) {
          int yy = y + dy, xx = x + dx;
          if (yy >= 0 && yy < 8 && xx >= 0 && xx < 8 && g[yy][xx] == 1)
            g[y][x] = 2;
        }
    }
}

// Message-box font glyph (ink = color 3) turned into the bold style.
static void GlyphFromMessageTile(int ch, const uint8 *gfx, int tile) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++)
      g_font[ch][y][x] = TilePixel(gfx + tile * 16, x, y) == 3;
  AddOutline(ch);
}

// Characters neither game font has: '#' = fill, outline added.
static const struct { char ch; const char *rows[8]; } kExtraGlyphs[] = {
  { ':', { "        ", "  ##    ", "  ##    ", "        ", "        ", "  ##    ", "  ##    ", "        " } },
  { ';', { "        ", "  ##    ", "  ##    ", "        ", "        ", "  ##    ", "   #    ", "  #     " } },
  { '/', { "      ##", "     ## ", "    ##  ", "   ##   ", "  ##    ", " ##     ", "##      ", "        " } },
  { '%', { "##   ## ", "##  ##  ", "   ##   ", "  ##    ", " ##     ", "##   ## ", "#    ## ", "        " } },
  { '+', { "        ", "   ##   ", "   ##   ", " ###### ", " ###### ", "   ##   ", "   ##   ", "        " } },
  { '<', { "    ##  ", "   ##   ", "  ##    ", " ##     ", "  ##    ", "   ##   ", "    ##  ", "        " } },
  { '>', { " ##     ", "  ##    ", "   ##   ", "    ##  ", "   ##   ", "  ##    ", " ##     ", "        " } },
  { '=', { "        ", "        ", " ###### ", "        ", " ###### ", "        ", "        ", "        " } },
  { '_', { "        ", "        ", "        ", "        ", "        ", "        ", "        ", "########" } },
  { '[', { " ####   ", " ##     ", " ##     ", " ##     ", " ##     ", " ##     ", " ####   ", "        " } },
  { ']', { " ####   ", "   ##   ", "   ##   ", "   ##   ", "   ##   ", "   ##   ", " ####   ", "        " } },
  { '"', { " ## ##  ", " ## ##  ", " #  #   ", "        ", "        ", "        ", "        ", "        " } },
  { '*', { "        ", " #  #   ", "  ##    ", " ####   ", "  ##    ", " #  #   ", "        ", "        " } },
  { '\x01', { "        ", "   ##   ", "  ####  ", " ###### ", "   ##   ", "   ##   ", "   ##   ", "        " } },  // up
  { '\x02', { "        ", "   ##   ", "   ##   ", "   ##   ", " ###### ", "  ####  ", "   ##   ", "        " } },  // down
  { '\x03', { "        ", "   #    ", "  ##    ", " ###### ", " ###### ", "  ##    ", "   #    ", "        " } },  // left
  { '\x04', { "        ", "    #   ", "    ##  ", " ###### ", " ###### ", "    ##  ", "    #   ", "        " } },  // right
};

// The fallback font (Ui_InitFallbackFont): 1 bpp rows, bit 7 = leftmost pixel. Its
// glyphs use the whole 8x8 cell, so the outline is drawn around the fill at draw time
// (all outlines first, then the fills), and may reach 1 pixel outside the cell.
static uint8 g_fallback[256][8];
static bool g_use_fallback;

void Ui_InitFallbackFont(void) {
  const ConsoleFont *f = &consoleGetDefault()->font;
  memset(g_fallback, 0, sizeof(g_fallback));
  for (int c = 0; c < 256; c++)
    if (c >= f->asciiOffset && c - f->asciiOffset < f->numChars)
      memcpy(g_fallback[c], f->gfx + (c - f->asciiOffset) * 8, 8);
  // Our special characters (UI_UP ...) are CP437's arrows and a small x.
  memcpy(g_fallback[1], g_fallback[0x18], 8);
  memcpy(g_fallback[2], g_fallback[0x19], 8);
  memcpy(g_fallback[3], g_fallback[0x1B], 8);
  memcpy(g_fallback[4], g_fallback[0x1A], 8);
  memcpy(g_fallback[5], g_fallback['x'], 8);
  for (int c = 0x80; c < 256; c++)  // (file names are UTF-8: not CP437)
    memcpy(g_fallback[c], g_fallback['?'], 8);
  g_use_fallback = true;
}

bool Ui_UsingFallbackFont(void) {
  return g_use_fallback;
}

// CRC-32 (bitwise: a few hundred bytes once), `crc` from the last call (start 0xFFFFFFFF;
// the result inverted).
static uint32_t FontCrc(uint32_t crc, const uint8 *p, size_t n) {
  while (n--) {
    crc ^= *p++;
    for (int k = 0; k < 8; k++)
      crc = (crc >> 1) ^ (0xEDB88320u & -(crc & 1));
  }
  return crc;
}

void Ui_Init(void) {
  g_use_fallback = false;
  memset(g_font, 0, sizeof(g_font));
  static uint8 gfx28[0x800], gfx2a[0x800];
  // Layer 3 files decompress to 0x800 bytes (128 2bpp tiles); the buffers are larger
  // than any GFX file needs, as DecompressTo doesn't bound its output.
  static uint8 buf[0x2000];
  // Checked (a ROM hack's graphics may be bad data or another format: then zeros).
  MemBlk g28 = kGraphicsPtrs(0x28), g2a = kGraphicsPtrs(0x2A);
  memset(buf, 0, sizeof(buf));
  if (!g28.ptr || !Lz2Decompress(g28.ptr, g28.ptr + g28.size, buf, sizeof(buf)))
    memset(buf, 0, sizeof(buf));
  memcpy(gfx28, buf, sizeof(gfx28));
  memset(buf, 0, sizeof(buf));
  if (!g2a.ptr || !Lz2Decompress(g2a.ptr, g2a.ptr + g2a.size, buf, sizeof(buf)))
    memset(buf, 0, sizeof(buf));
  memcpy(gfx2a, buf, sizeof(gfx2a));

  for (int i = 0; i < 10; i++)
    GlyphFromBoldTile('0' + i, gfx28, i);
  for (int i = 0; i < 26; i++)
    GlyphFromBoldTile('A' + i, gfx28, 0x0A + i);
  GlyphFromBoldTile('.', gfx28, 0x24);
  GlyphFromBoldTile(',', gfx28, 0x25);
  GlyphFromBoldTile(5, gfx28, 0x26);  // the multiplication sign (UI_TIMES)
  GlyphFromBoldTile('-', gfx28, 0x27);
  GlyphFromBoldTile('!', gfx28, 0x28);
  GlyphFromMessageTile('?', gfx2a, 0x1E);
  GlyphFromMessageTile('#', gfx2a, 0x5A);
  GlyphFromMessageTile('(', gfx2a, 0x5B);
  GlyphFromMessageTile(')', gfx2a, 0x5C);
  GlyphFromMessageTile('\'', gfx2a, 0x5D);
  for (size_t i = 0; i < sizeof(kExtraGlyphs) / sizeof(kExtraGlyphs[0]); i++) {
    int ch = kExtraGlyphs[i].ch;
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++)
        g_font[ch][y][x] = kExtraGlyphs[i].rows[y][x] == '#';
    AddOutline(ch);
  }
  // A hack that redrew these letters (a translation: Cyrillic in place of A-Z) or whose
  // graphics didn't decompress: the fallback font, so the menu stays readable. The
  // letters' tiles against the unmodified game's (CRC-32 of GFX28's tiles 0x00-0x28 and
  // GFX2A's 0x1E and 0x5A-0x5D).
  uint32_t crc = FontCrc(0xFFFFFFFFu, gfx28, 0x29 * 16);
  crc = FontCrc(crc, gfx2a + 0x1E * 16, 16);
  crc = ~FontCrc(crc, gfx2a + 0x5A * 16, 4 * 16);
  if (crc != 0x1da0620du) {
    printf("Menu font: the game's letters are changed (CRC %08x), the fallback font\n", (unsigned)crc);
    Ui_InitFallbackFont();
  }
  // The title screen's wooden plank, from the same file.
  for (int t = 0; t < 12; t++) {
    int tile = (t < 6 ? 0x55 : 0x65) + t % 6;
    for (int y = 0; y < 8; y++)
      for (int x = 0; x < 8; x++)
        g_ui_plank[(t / 6) * 8 + y][(t % 6) * 8 + x] = (uint8_t)TilePixel(gfx28 + tile * 16, x, y);
  }
}

uint8_t g_ui_plank[kUiPlankH][kUiPlankW];

// stdout to the debug log (svcOutputDebugString; the emulator's log) instead of the
// bottom-screen console, so nothing the game prints draws over the menu.
static const devoptab_t *g_console_stdout;  // the console's, back in Ui_ReleaseScreen
void Ui_TakeScreen(void) {
  if (!g_console_stdout)
    g_console_stdout = devoptab_list[STD_OUT];
  consoleDebugInit(debugDevice_SVC);
  devoptab_list[STD_OUT] = devoptab_list[STD_ERR];
  Bottom_Take();
  g_fb = g_target = g_screen;
  g_dirty_x0 = g_dirty_y0 = 0, g_dirty_x1 = kUiW - 1, g_dirty_y1 = kUiH - 1;
}

void Ui_ReleaseScreen(void) {
  if (g_target == g_fb)
    g_target = NULL;
  g_fb = NULL;
  Bottom_Release();
  // (Not while closing: consoleInit waits for a vblank, and the screens are the HOME
  // Menu's then; Video_Closing.)
  if (!aptShouldClose())
    consoleInit(GFX_BOTTOM, NULL);
  // (consoleInit sets stdout only the first time: without this an error screen during the
  // game, Die(), stayed black, its text in the debug log.)
  if (g_console_stdout)
    devoptab_list[STD_OUT] = g_console_stdout;
}

// The rectangle [x0, x1] x [y0, y1] of the screen changed.
static inline void MarkDirty(int x0, int x1, int y0, int y1) {
  if (g_target != g_fb)
    return;
  if (x0 < g_dirty_x0) g_dirty_x0 = x0;
  if (x1 > g_dirty_x1) g_dirty_x1 = x1;
  if (y0 < g_dirty_y0) g_dirty_y0 = y0;
  if (y1 > g_dirty_y1) g_dirty_y1 = y1;
}

// The framebuffer is the screen rotated: column x is 240 pixels, bottom row first.
static inline uint16 *Column(int x) {
  return g_target + x * kUiH;
}

void Ui_SetTarget(uint16_t *buf) {
  g_target = buf ? buf : g_fb;
}

void Ui_SetBackground(const uint16_t *bg) {
  g_background = bg;
}

void Ui_SetOutline(bool on) {
  g_outline = on;
}

static bool Clip(int *x, int *y, int *w, int *h) {
  if (*x < 0) *w += *x, *x = 0;
  if (*y < 0) *h += *y, *y = 0;
  if (*x + *w > kUiW) *w = kUiW - *x;
  if (*y + *h > kUiH) *h = kUiH - *y;
  return *w > 0 && *h > 0;
}

void Ui_CopyRect(const uint16_t *src, int x, int y, int w, int h) {
  if (!g_target) return;
  if (!src) {
    Ui_FillRect(x, y, w, h, 0);
    return;
  }
  if (!Clip(&x, &y, &w, &h)) return;
  for (int i = 0; i < w; i++) {
    int off = (x + i) * kUiH + (kUiH - y - h);
    memcpy(g_target + off, src + off, h * sizeof(uint16));
  }
  MarkDirty(x, x + w - 1, y, y + h - 1);
}

void Ui_ClearRect(int x, int y, int w, int h) {
  Ui_CopyRect(g_background, x, y, w, h);
}

void Ui_FillRect(int x, int y, int w, int h, uint16_t color) {
  if (!g_target) return;
  if (x < 0) w += x, x = 0;
  if (y < 0) h += y, y = 0;
  if (x + w > kUiW) w = kUiW - x;
  if (y + h > kUiH) h = kUiH - y;
  if (w <= 0 || h <= 0) return;
  bool clear_all = g_target == g_fb && color == kUiTransparent && w == kUiW && h == kUiH;
  for (int i = 0; i < w; i++) {
    uint16 *p = Column(x + i) + (kUiH - y - h);
    for (int j = 0; j < h; j++)
      p[j] = color;
  }
  if (clear_all) {  // all see-through: nothing to upload (bottom_3ds.c)
    g_cleared = true;
    g_dirty_x0 = kUiW, g_dirty_x1 = -1, g_dirty_y0 = kUiH, g_dirty_y1 = -1;
    return;
  }
  MarkDirty(x, x + w - 1, y, y + h - 1);
}

void Ui_FrameRect(int x, int y, int w, int h, uint16_t color) {
  Ui_FillRect(x, y, w, 1, color);
  Ui_FillRect(x, y + h - 1, w, 1, color);
  Ui_FillRect(x, y, 1, h, color);
  Ui_FillRect(x + w - 1, y, 1, h, color);
}

static int GlyphIndex(char c) {
  unsigned char ch = (unsigned char)c;
  if (ch >= 'a' && ch <= 'z')
    ch -= 32;
  return ch < 128 ? ch : '?';
}

int Ui_TextWidth(const char *s, int scale) {
  return (int)strlen(s) * kUiCharW * scale;
}

// One pixel block (scale x scale) of a glyph, clipped to the screen.
static inline void PutBlock(int px, int py, int scale, uint16 c) {
  for (int sx = 0; sx < scale; sx++) {
    int xx = px + sx;
    if (xx < 0 || xx >= kUiW)
      continue;
    uint16 *col = Column(xx);
    for (int sy = 0; sy < scale; sy++) {
      int yy = py + sy;
      if (yy >= 0 && yy < kUiH)
        col[kUiH - 1 - yy] = c;
    }
  }
}

static int FallbackText(int x, int y, const char *s, uint16_t color, int scale) {
  static const uint16 kOutline = UI_RGB(0, 0, 0);
  int x_start = x, n = (int)strlen(s);
  for (int pass = g_outline ? 0 : 1; pass < 2; pass++)
    for (int i = 0; i < n; i++) {
      const uint8 *g = g_fallback[(unsigned char)s[i]];
      int cx = x_start + i * kUiCharW * scale;
      for (int gy = 0; gy < 8; gy++)
        for (int gx = 0; gx < 8; gx++) {
          if (!(g[gy] & 0x80 >> gx))
            continue;
          if (pass == 1) {
            PutBlock(cx + gx * scale, y + gy * scale, scale, color);
            continue;
          }
          for (int dy = -1; dy <= 1; dy++)
            for (int dx = -1; dx <= 1; dx++)
              PutBlock(cx + (gx + dx) * scale, y + (gy + dy) * scale, scale, kOutline);
        }
    }
  x = x_start + n * kUiCharW * scale;
  if (n) {
    int x0 = x_start - scale, x1 = x + scale - 1, y0 = y - scale, y1 = y + 9 * scale - 1;
    x0 = x0 < 0 ? 0 : x0, y0 = y0 < 0 ? 0 : y0;
    x1 = x1 >= kUiW ? kUiW - 1 : x1, y1 = y1 >= kUiH ? kUiH - 1 : y1;
    if (x0 <= x1 && y0 <= y1)
      MarkDirty(x0, x1, y0, y1);
  }
  return x;
}

int Ui_Text(int x, int y, const char *s, uint16_t color, int scale) {
  if (!g_target) return x;
  if (g_use_fallback)
    return FallbackText(x, y, s, color, scale);
  static const uint16 kOutline = UI_RGB(0, 0, 0);
  int x_start = x;
  for (; *s; s++, x += kUiCharW * scale) {
    const uint8 (*g)[8] = g_font[GlyphIndex(*s)];
    for (int gx = 0; gx < 8; gx++) {
      for (int sx = 0; sx < scale; sx++) {
        int px = x + gx * scale + sx;
        if (px < 0 || px >= kUiW)
          continue;
        uint16 *col = Column(px);
        for (int gy = 0; gy < 8; gy++) {
          uint8 v = g[gy][gx];
          if (!v || (v == 2 && !g_outline))
            continue;
          uint16 c = v == 1 ? color : kOutline;
          for (int sy = 0; sy < scale; sy++) {
            int py = y + gy * scale + sy;
            if (py >= 0 && py < kUiH)
              col[kUiH - 1 - py] = c;
          }
        }
      }
    }
  }
  if (x > x_start)
    MarkDirty(x_start < 0 ? 0 : x_start, x - 1 < kUiW ? x - 1 : kUiW - 1,
              y < 0 ? 0 : y, y + 8 * scale - 1 < kUiH ? y + 8 * scale - 1 : kUiH - 1);
  return x;
}

const uint16_t *Ui_Screen(void) {
  return g_screen;
}

bool Ui_ScreenChanged(void) {
  return g_fb && (g_cleared || (g_dirty_x1 >= g_dirty_x0 && g_dirty_y1 >= g_dirty_y0));
}

bool Ui_TakeCleared(void) {
  bool c = g_cleared;
  g_cleared = false;
  return c;
}

bool Ui_TakeChanged(int *x0, int *y0, int *x1, int *y1) {
  if (!g_fb || g_dirty_x1 < g_dirty_x0 || g_dirty_y1 < g_dirty_y0)
    return false;
  *x0 = g_dirty_x0, *x1 = g_dirty_x1, *y0 = g_dirty_y0, *y1 = g_dirty_y1;
  g_dirty_x0 = kUiW, g_dirty_x1 = -1, g_dirty_y0 = kUiH, g_dirty_y1 = -1;
  return true;
}
