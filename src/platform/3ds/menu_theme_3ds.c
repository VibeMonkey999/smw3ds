// Menu themes (see menu_theme_3ds.h).
//
// Nine fixed color schemes, WOOD (the planks of the title screen's border, from the
// game's graphics) and LEVEL: the background layer of the level on screen, softly
// blurred and dimmed, with colors picked from the palette that layer uses; while playing
// it fades and pixelates with the game's transitions. The game's graphics and palettes
// are read at run time, as for the font.
#include <math.h>
#include <string.h>

#include "types.h"
#include "snes/ppu.h"
#include "bottom_3ds.h"
#include "menu_theme_3ds.h"
#include "ppu_fast.h"
#include "ui_3ds.h"

extern Ppu *g_ppu;

MenuTheme g_menu_theme;
// The pictures (framebuffer layout), in two sets so that LEVEL builds the next one while
// the other is shown: [set][0] the picture alone (shown while playing), [set][1] the
// menu's background.
static uint16_t g_pics[2][2][kUiW * kUiH];
static uint16_t *g_idle = g_pics[0][0], *g_bg = g_pics[0][1];
static int g_theme_index;
static int g_scene;  // what's on screen (enum ThemeScene): which layer and part LEVEL shows
static bool g_unmasked;  // a message box or a spotlight (MenuTheme_SetUnmasked)
static bool g_held;      // an overworld path reveal (MenuTheme_SetHeld)
static bool g_level_end; // a level's end (MenuTheme_SetLevelEnd)
static bool g_sky_flash = true;  // Bowser's battle not over (MenuTheme_SetSkyFlash)

static const char *const kNames[kMenuThemes] = {
  "NIGHT", "MESSAGE BOX", "SKY", "GHOST HOUSE", "CASTLE", "FOREST", "STAR ROAD",
  "HIGH CONTRAST", "SNES GRAY", "WOOD", "LEVEL",
};

const char *MenuTheme_Name(int i) {
  return i >= 0 && i < kMenuThemes ? kNames[i] : "?";
}

// ---------------------------------------------------------------------------
// Colors

typedef struct Rgb { float r, g, b; } Rgb;  // 0..1

static Rgb FromRgb565(uint16_t c) {
  int r = c >> 11, g = c >> 5 & 63, b = c & 31;
  return (Rgb){ r / 31.0f, g / 63.0f, b / 31.0f };
}

static uint16_t ToRgb565(Rgb c) {
  int r = (int)(c.r * 255 + 0.5f), g = (int)(c.g * 255 + 0.5f), b = (int)(c.b * 255 + 0.5f);
  r = r < 0 ? 0 : r > 255 ? 255 : r;
  g = g < 0 ? 0 : g > 255 ? 255 : g;
  b = b < 0 ? 0 : b > 255 ? 255 : b;
  return UI_RGB(r, g, b);
}

// SNES BGR555 (CGRAM) to RGB565.
static uint16_t FromSnes(uint16_t c) {
  int r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
  return (uint16_t)(r << 11 | (g << 1 | g >> 4) << 5 | b);
}

static void ToHsv(Rgb c, float *h, float *s, float *v) {
  float mx = fmaxf(c.r, fmaxf(c.g, c.b)), mn = fminf(c.r, fminf(c.g, c.b)), d = mx - mn;
  *v = mx;
  *s = mx > 0 ? d / mx : 0;
  if (d <= 0) {
    *h = 0;
  } else if (mx == c.r) {
    *h = fmodf((c.g - c.b) / d / 6.0f + 1.0f, 1.0f);
  } else if (mx == c.g) {
    *h = ((c.b - c.r) / d + 2) / 6.0f;
  } else {
    *h = ((c.r - c.g) / d + 4) / 6.0f;
  }
}

static Rgb FromHsv(float h, float s, float v) {
  float f = h * 6;
  int i = (int)f % 6;
  f -= floorf(f);
  float p = v * (1 - s), q = v * (1 - s * f), t = v * (1 - s * (1 - f));
  switch (i) {
  case 0: return (Rgb){ v, t, p };
  case 1: return (Rgb){ q, v, p };
  case 2: return (Rgb){ p, v, t };
  case 3: return (Rgb){ p, q, v };
  case 4: return (Rgb){ t, p, v };
  default: return (Rgb){ v, p, q };
  }
}

static float Lum(uint16_t c) {
  Rgb x = FromRgb565(c);
  return 0.299f * x.r + 0.587f * x.g + 0.114f * x.b;
}

static float Saturation(uint16_t c) {
  float h, s, v;
  ToHsv(FromRgb565(c), &h, &s, &v);
  return s;
}

static float Hue(uint16_t c) {
  float h, s, v;
  ToHsv(FromRgb565(c), &h, &s, &v);
  return h;
}

// The color's hue at brightness v; colored ones get at least saturation s_min (grays
// stay gray).
static uint16_t WithValue(uint16_t c, float v, float s_min) {
  float h, s, old_v;
  ToHsv(FromRgb565(c), &h, &s, &old_v);
  if (s > 0.05f && s < s_min)
    s = s_min;
  return ToRgb565(FromHsv(h, s, v));
}

static uint16_t Mix(uint16_t a, uint16_t b, float t) {
  Rgb x = FromRgb565(a), y = FromRgb565(b);
  return ToRgb565((Rgb){ x.r + (y.r - x.r) * t, x.g + (y.g - x.g) * t, x.b + (y.b - x.b) * t });
}

// Scales a color, k in 1/256.
static inline uint16_t Dim(uint16_t c, int k) {
  int r = (c >> 11) * k >> 8, g = (c >> 5 & 63) * k >> 8, b = (c & 31) * k >> 8;
  return (uint16_t)(r << 11 | g << 5 | b);
}

static const uint16_t kWhite = UI_RGB(255, 255, 255), kBlack = 0;
static const uint16_t kUnset = 0x0001;  // "same as dim" for hint and arrows

// ---------------------------------------------------------------------------
// The fixed themes

static void Defaults(MenuTheme *t) {
  memset(t, 0, sizeof(*t));
  t->background = kThemeBg_Solid;
  t->highlight = kThemeHl_Bar;
  t->separator = kThemeSep_Line;
  t->bg0 = t->bg1 = kBlack;
  t->rule = UI_RGB(200, 200, 220);
  t->title = UI_RGB(248, 208, 0);
  t->text = kWhite;
  t->dim = UI_RGB(130, 140, 180);
  t->value = UI_RGB(248, 208, 0);
  t->arrows = t->hint = kUnset;
  t->danger = UI_RGB(255, 110, 100);
  t->hl_fill = UI_RGB(32, 48, 136);
  t->hl_frame = UI_RGB(248, 208, 0);
  t->hl_text = kBlack;
  t->cursor = UI_RGB(248, 208, 0);
  t->sep = UI_RGB(40, 48, 96);
  t->accent = UI_RGB(216, 120, 0);
  t->accent_hi = UI_RGB(255, 180, 80);
  t->track = UI_RGB(40, 44, 80);
  t->btn = UI_RGB(48, 80, 168);
  t->btn_hi = UI_RGB(140, 170, 240);
  t->btn_text = kWhite;
  t->msg = UI_RGB(248, 208, 0);
  t->dot_on = UI_RGB(248, 208, 0);
  t->dot_off = UI_RGB(60, 68, 110);
}

static void Build(int i, MenuTheme *t) {
  Defaults(t);
  switch (i) {
  case 0:  // NIGHT: black, navy bar
    break;
  case 1:  // MESSAGE BOX: framed like SMW's message box, only a cursor
    t->window = true;
    t->title = kWhite;
    t->highlight = kThemeHl_Cursor;
    t->separator = kThemeSep_None;
    t->accent = UI_RGB(216, 216, 232), t->accent_hi = kWhite, t->track = UI_RGB(48, 48, 64);
    t->btn = kBlack, t->btn_outline = true;
    t->dim = UI_RGB(150, 150, 170);
    t->dot_on = kWhite, t->dot_off = UI_RGB(70, 70, 90);
    break;
  case 2:  // SKY: light blue gradient, dark blue bar
    t->background = kThemeBg_Gradient;
    t->bg0 = UI_RGB(72, 136, 240), t->bg1 = UI_RGB(160, 208, 248);
    t->banner = true, t->banner_color = UI_RGB(24, 48, 144);
    t->rule = kWhite, t->title = kWhite;
    t->hl_fill = UI_RGB(24, 48, 144), t->hl_frame = kWhite, t->cursor = kWhite;
    t->separator = kThemeSep_None;
    t->dim = UI_RGB(24, 40, 112), t->arrows = kWhite, t->hint = kWhite;
    t->accent = UI_RGB(248, 176, 0), t->accent_hi = UI_RGB(255, 232, 120), t->track = UI_RGB(24, 48, 144);
    t->btn = UI_RGB(24, 48, 144), t->btn_hi = UI_RGB(96, 136, 232);
    t->dot_off = UI_RGB(96, 128, 200);
    t->danger = UI_RGB(255, 80, 64);
    break;
  case 3:  // GHOST HOUSE: purple, striped rows, green
    t->background = kThemeBg_Gradient;
    t->bg0 = UI_RGB(36, 12, 56), t->bg1 = UI_RGB(10, 2, 20);
    t->rule = t->title = t->value = t->msg = t->dot_on = UI_RGB(120, 232, 160);
    t->hl_fill = UI_RGB(88, 40, 136), t->hl_frame = t->cursor = UI_RGB(120, 232, 160);
    t->separator = kThemeSep_Zebra, t->zebra0 = UI_RGB(44, 18, 66), t->zebra1 = UI_RGB(30, 10, 46);
    t->dim = UI_RGB(160, 136, 192);
    t->accent = UI_RGB(96, 200, 112), t->accent_hi = UI_RGB(168, 248, 176), t->track = UI_RGB(20, 8, 32);
    t->btn = UI_RGB(88, 40, 136), t->btn_hi = UI_RGB(160, 112, 216);
    t->dot_off = UI_RGB(80, 56, 112);
    break;
  case 4:  // CASTLE: dark red, gold inverted row
    t->background = kThemeBg_Gradient;
    t->bg0 = UI_RGB(40, 8, 8), t->bg1 = UI_RGB(8, 0, 0);
    t->banner = true, t->banner_color = UI_RGB(112, 16, 16);
    t->rule = t->title = t->msg = t->dot_on = t->arrows = UI_RGB(232, 184, 48);
    t->value = UI_RGB(248, 152, 40);
    t->highlight = kThemeHl_Invert, t->hl_fill = UI_RGB(232, 184, 48), t->hl_text = UI_RGB(48, 16, 8);
    t->sep = UI_RGB(72, 24, 16);
    t->dim = UI_RGB(200, 136, 120);
    t->accent = UI_RGB(232, 88, 24), t->accent_hi = UI_RGB(255, 176, 64), t->track = UI_RGB(56, 12, 8);
    t->btn = UI_RGB(112, 16, 16), t->btn_hi = UI_RGB(200, 72, 56);
    t->dot_off = UI_RGB(96, 40, 32);
    break;
  case 5:  // FOREST: green, striped rows, yellow
    t->bg0 = t->bg1 = UI_RGB(8, 32, 16);
    t->rule = UI_RGB(160, 216, 120);
    t->hl_fill = UI_RGB(40, 120, 56);
    t->separator = kThemeSep_Zebra, t->zebra0 = UI_RGB(14, 46, 24), t->zebra1 = UI_RGB(8, 32, 16);
    t->dim = UI_RGB(140, 190, 150);
    t->accent = UI_RGB(248, 208, 0), t->accent_hi = UI_RGB(255, 248, 160), t->track = UI_RGB(4, 20, 8);
    t->btn = UI_RGB(40, 120, 56), t->btn_hi = UI_RGB(120, 200, 120);
    t->dot_off = UI_RGB(40, 80, 48);
    break;
  case 6:  // STAR ROAD: night gradient with stars, cyan
    t->background = kThemeBg_Stars;
    t->bg0 = kBlack, t->bg1 = UI_RGB(32, 20, 80);
    t->rule = t->value = t->msg = t->dot_on = UI_RGB(120, 232, 248);
    t->title = kWhite;
    t->hl_fill = UI_RGB(0, 104, 152), t->hl_frame = t->cursor = kWhite;
    t->separator = kThemeSep_None;
    t->dim = UI_RGB(140, 150, 210);
    t->accent = UI_RGB(64, 200, 240), t->accent_hi = UI_RGB(200, 248, 255), t->track = UI_RGB(16, 16, 56);
    t->btn = UI_RGB(0, 104, 152), t->btn_hi = UI_RGB(96, 200, 232);
    t->dot_off = UI_RGB(48, 48, 104);
    break;
  case 7:  // HIGH CONTRAST: black and white, inverted row
    t->title = t->value = t->msg = t->dot_on = t->rule = kWhite;
    t->highlight = kThemeHl_Invert, t->hl_fill = UI_RGB(248, 248, 248), t->hl_text = kBlack;
    t->sep = UI_RGB(80, 80, 80);
    t->dim = UI_RGB(176, 176, 176);
    t->accent = t->accent_hi = kWhite, t->track = UI_RGB(56, 56, 56);
    t->btn = kBlack, t->btn_outline = true;
    t->dot_off = UI_RGB(72, 72, 72);
    t->danger = UI_RGB(255, 96, 96);
    break;
  case 8:  // SNES GRAY: light console gray, purple
    t->background = kThemeBg_Gradient;
    t->bg0 = UI_RGB(208, 208, 220), t->bg1 = UI_RGB(160, 160, 176);
    t->banner = true, t->banner_color = UI_RGB(72, 56, 144);
    t->rule = UI_RGB(40, 32, 96);
    t->title = t->msg = t->hint = t->dot_on = kWhite;
    t->value = UI_RGB(160, 128, 255);
    t->hl_fill = UI_RGB(88, 64, 176), t->hl_frame = kWhite, t->cursor = UI_RGB(88, 64, 176);
    t->sep = UI_RGB(136, 136, 156);
    t->dim = UI_RGB(88, 88, 112);
    t->accent = UI_RGB(120, 88, 216), t->accent_hi = UI_RGB(192, 168, 255), t->track = UI_RGB(112, 112, 132);
    t->btn = UI_RGB(72, 56, 144), t->btn_hi = UI_RGB(152, 136, 224);
    t->dot_off = UI_RGB(120, 104, 192);
    t->arrows = UI_RGB(72, 56, 144);
    t->danger = UI_RGB(232, 40, 40);
    break;
  case 9:  // WOOD: the title screen's planks
    t->background = kThemeBg_Planks;
    t->rule = UI_RGB(136, 200, 96);
    t->hl_fill = UI_RGB(56, 112, 112);
    t->sep = UI_RGB(72, 64, 40);
    t->dim = UI_RGB(200, 216, 200);
    t->accent = UI_RGB(56, 200, 56), t->accent_hi = UI_RGB(160, 248, 160), t->track = UI_RGB(24, 20, 8);
    t->btn = UI_RGB(56, 112, 112), t->btn_hi = UI_RGB(120, 176, 176);
    t->dot_off = UI_RGB(90, 80, 50);
    break;
  case kMenuTheme_Level:  // colors set by MenuTheme_Refresh
    t->background = kThemeBg_Level;
    break;
  }
  if (t->hint == kUnset)
    t->hint = t->dim;
  if (t->arrows == kUnset)
    t->arrows = t->dim;
}

// ---------------------------------------------------------------------------
// Background pictures

static void Gradient(uint16_t c0, uint16_t c1) {
  // Bands of 8 lines, like an HDMA gradient on the SNES.
  for (int y = 0; y < kUiH; y += 8)
    Ui_FillRect(0, y, kUiW, 8, Mix(c0, c1, y / (float)(kUiH - 8)));
}

static void Stars(void) {
  static const uint16_t kColors[3] = { UI_RGB(255, 255, 255), UI_RGB(160, 170, 230), UI_RGB(248, 208, 0) };
  uint32_t seed = 3;
  for (int i = 0; i < 70; i++) {
    seed = seed * 1103515245 + 12345;
    int x = (seed >> 8) % kUiW;
    seed = seed * 1103515245 + 12345;
    int y = (seed >> 8) % kUiH;
    Ui_FillRect(x, y, 1, 1, kColors[(seed >> 20) % 3]);
  }
}

static void DimArea(uint16_t *pic, int x, int y, int w, int h, int k) {
  for (int i = x; i < x + w; i++)
    for (int j = y; j < y + h; j++)
      pic[UI_INDEX(i, j)] = Dim(pic[UI_INDEX(i, j)], k);
}

// The title screen's planks in staggered rows, at 60% (into g_idle).
static void Planks(void) {
  // The border's palette, as the game loads it for the title screen
  // (entries 5-7 of kGlobalPalettes_DATA_00B63C in smw_00.c; color 0 shows as black).
  static const uint16_t kSnesColors[4] = { 0, 0x5BBF, 0x327B, 0x08E7 };
  uint16_t pal[4];
  for (int i = 0; i < 4; i++)
    pal[i] = FromSnes(kSnesColors[i]);
  for (int row = 0; row * kUiPlankH < kUiH; row++) {
    int y0 = row * kUiPlankH;
    for (int x0 = -(row % 3) * 16; x0 < kUiW; x0 += kUiPlankW)
      for (int y = 0; y < kUiPlankH && y0 + y < kUiH; y++)
        for (int x = 0; x < kUiPlankW; x++)
          if (x0 + x >= 0 && x0 + x < kUiW)
            g_idle[UI_INDEX(x0 + x, y0 + y)] = pal[g_ui_plank[y][x]];
  }
  DimArea(g_idle, 0, 0, kUiW, kUiH, 154);
}

// What every background has on top: header band, message-box frame, rules, stripes.
static void Decorations(const MenuTheme *t) {
  if (t->banner)
    Ui_FillRect(0, 0, kUiW, kMenuRuleTop, t->banner_color);
  if (t->window) {
    static const struct { int d; uint16_t c; } kLines[3] = {
      { 0, UI_RGB(255, 255, 255) }, { 1, UI_RGB(255, 255, 255) }, { 3, UI_RGB(112, 112, 136) },
    };
    int x = 1, y = kMenuRuleTop + 1, w = kUiW - 2, h = kMenuRuleBottom - kMenuRuleTop;
    for (int i = 0; i < 3; i++)
      Ui_FrameRect(x + kLines[i].d, y + kLines[i].d, w - 2 * kLines[i].d, h - 2 * kLines[i].d, kLines[i].c);
    Ui_FillRect(x, y, 1, 1, kBlack);
    Ui_FillRect(x + w - 1, y, 1, 1, kBlack);
    Ui_FillRect(x, y + h - 1, 1, 1, kBlack);
    Ui_FillRect(x + w - 1, y + h - 1, 1, 1, kBlack);
  } else {
    Ui_FillRect(0, kMenuRuleTop, kUiW, 1, t->rule);
    Ui_FillRect(0, kMenuRuleBottom, kUiW, 1, t->rule);
  }
  if (t->separator == kThemeSep_Zebra)
    for (int i = 0; i < kMenuVisibleRows; i++)
      Ui_FillRect(4, kMenuListY + i * kMenuRowPitch - 1, kUiW - 8, kMenuRowPitch, i & 1 ? t->zebra1 : t->zebra0);
}

// ---------------------------------------------------------------------------
// LEVEL: the background layer of the level on screen
//
// Every screen pixel of the layer is sampled into 2x2 cells, which are scaled back up
// bilinearly: a soft picture (a slight blur), not blocks. Built in steps so that, while
// playing, a rebuild costs each frame only a few milliseconds (at most ~3.3 ms each in
// Azahar with Old 3DS settings): a snapshot of the layer registers and palette first,
// then 48 rows per step, the colors, 32 columns of the pictures per step, and the swap. The pictures are built in the set that isn't
// shown, so the screen never shows a half-built one.

enum {
  kRowsPerStep = 48,
  kColsPerStep = 32,
  kCellsX = kUiW / 2, kCellsY = kUiH / 2,  // 2x2 cells
};

// The backdrop as the screen shows it (SNES BGR555): CGRAM 0, or, when that's black and
// color math is on for the backdrop, the fixed color added or subtracted (how SMW often
// makes its skies). Only then: in other levels the math is meant for something else.
static uint16_t ShownBackdrop(const Ppu *p) {
  uint16_t c = p->cgram[0];
  if (c != 0 || !(p->cgadsub & 0x20) || PPU_preventMathMode(p) == 3)
    return c;
  int rgb[3] = { c & 31, c >> 5 & 31, c >> 10 & 31 };
  int fix[3] = { PPU_fixedColorR(p), PPU_fixedColorG(p), PPU_fixedColorB(p) };
  for (int i = 0; i < 3; i++) {
    int v = PPU_subtractColor(p) ? rgb[i] - fix[i] : rgb[i] + fix[i];
    if (PPU_halfColor(p))
      v /= 2;
    rgb[i] = v < 0 ? 0 : v > 31 ? 31 : v;
  }
  return (uint16_t)(rgb[0] | rgb[1] << 5 | rgb[2] << 10);
}


// Where a mode-1 layer is in VRAM, and the part of it the game shows, scaled to 320x240:
// screen pixel (x, y) shows layer pixel (x0 + x * sx / 1024, y0 + y * sy / 1024), which
// is at (wx + x * sx / 1024, wy + y * sy / 1024) on the game's screen.
typedef struct LayerView {
  bool ok;
  bool wide;
  int bpp, ts, map, chr, mask_x, mask_y, x0, y0, sx, sy, wx, wy, ww, wh;
} LayerView;

// Only what the game shows (beyond it a layer can hold anything, e.g. outside a small
// overworld map): on the overworld the map inside its border's black outline (x 17-238,
// y 41-206; the outline is at x 16 and 239, y 40 and 207), elsewhere the whole 256x224
// picture.
static void SceneWindow(int scene, LayerView *v) {
  int ww = 256, wh = 224;
  v->wx = v->wy = 0;
  if (scene == kThemeScene_Overworld)
    v->wx = 17, v->wy = 41, ww = 222, wh = 166;
  v->ww = ww, v->wh = wh;
  v->sx = ww * 1024 / kUiW, v->sy = wh * 1024 / kUiH;
}

static LayerView ViewOf(const Ppu *p, int layer, int scene) {
  LayerView v = { 0 };
  SceneWindow(scene, &v);
  if (PPU_mode(p) != 1 || !((p->screenEnabled[0] | p->screenEnabled[1]) & (1 << layer)))
    return v;
  v.ok = true;
  v.bpp = layer == 2 ? 2 : 4;  // BG3 is 2bpp in mode 1
  v.ts = PPU_bigTiles(p, layer) ? 16 : 8;
  v.wide = PPU_bgTilemapWider(p, layer);
  v.map = PPU_bgTilemapAdr(p, layer), v.chr = PPU_bgTileAdr(p, layer);
  v.mask_x = (v.wide ? 64 : 32) * v.ts - 1;
  v.mask_y = (PPU_bgTilemapHigher(p, layer) ? 64 : 32) * v.ts - 1;
  v.x0 = (p->hScroll[layer] & 0x3ff) + v.wx, v.y0 = (p->vScroll[layer] & 0x3ff) + 1 + v.wy;
  return v;
}

static int g_live_k = 154;  // dimming of the live picture (1/256), see MenuTheme_Background

static struct {
  int step;                       // -1: not building; else the next step
  LayerView pic, bg1;             // the picture layer (BG2, or BG3 when BG2 is level), BG1
  bool with_bg1;                  // the picture layer is (nearly) empty: BG1's colors count too
  bool empty;                     // no BG1 or BG2 at all (mode 1): text on black ("MARIO START!")
  bool mode7;                     // mode 7 at the middle line (the boss rooms): see F.sky
  uint16_t cgram[256];            // as shown (0 = the backdrop), SNES BGR555
  uint32_t counts[256];           // pixels using each color
  uint32_t packed[256];           // cgram, Pack()ed
  // The picture's colors summed per 2x2 cell (so 4x the average; Pack), by column.
  uint32_t cells[kCellsX][kCellsY];
  int k, k_idle;                  // the pictures' brightness (1/256): menu, alone
  MenuTheme theme;                // the colors being built
} R = { -1 };

// SNES BGR555 to three 10-bit fields (red, green, blue from bit 0), so that sums and
// weighted sums of colors take one addition or multiplication for all three.
static inline uint32_t Pack(uint16_t c) {
  return (c & 31) | (uint32_t)(c & 0x3e0) << 5 | (uint32_t)(c & 0x7c00) << 10;
}
enum { kFieldOnes = 1 | 1 << 10 | 1 << 20 };

// Layer row ly from the view's left edge: the CGRAM index of n pixels (0: transparent).
// One tilemap entry and one row of tile data per 8 pixels.
static void DecodeRow(const LayerView *v, int ly, uint8_t *out, int n) {
  const uint16_t *vram = g_ppu->vram;
  int ty = ly / v->ts, row_y = ly % v->ts;
  int map_y = v->map + ((ty & 31) << 5) + ((ty & 32) ? (v->wide ? 0x800 : 0x400) : 0);
  for (int i = 0, lx = v->x0 & v->mask_x; i < n;) {
    int tx = lx / v->ts;
    uint16_t e = vram[(map_y + (tx & 31) + ((tx & 32) ? 0x400 : 0)) & 0x7fff];
    int px = lx % v->ts, py = row_y;
    if (e & 0x4000) px = v->ts - 1 - px;
    if (e & 0x8000) py = v->ts - 1 - py;
    int tile = (e & 0x3ff) + (px >> 3) + ((py >> 3) << 4);
    py &= 7;
    uint32_t w0, w1 = 0;  // bit planes 0-1 (and 2-3)
    int pal;
    if (v->bpp == 4) {
      int base = v->chr + tile * 16;
      w0 = vram[(base + py) & 0x7fff], w1 = vram[(base + 8 + py) & 0x7fff];
      pal = (e >> 10 & 7) << 4;
    } else {
      w0 = vram[(v->chr + tile * 8 + py) & 0x7fff];
      pal = (e >> 10 & 7) << 2;
    }
    // The pixels of this 8-pixel tile row from lx on (flipped: from the other end).
    for (int p = lx & 7; p < 8 && i < n; p++, i++) {
      int bit = e & 0x4000 ? p : 7 - p;
      int idx = (w0 >> bit & 1) | (w0 >> (8 + bit) & 1) << 1 | (w1 >> bit & 1) << 2 | (w1 >> (8 + bit) & 1) << 3;
      out[i] = idx ? pal + idx : 0;
    }
    lx = ((lx | 7) + 1) & v->mask_x;
  }
}

// Screen rows [y0, y1) of a layer: color counts and (cells) the cell sums.
static void ScanRows(const LayerView *v, int y0, int y1, bool cells) {
  uint8_t line[kUiW];
  int n = ((kUiW - 1) * v->sx >> 10) + 1, last_ly = -1;
  for (int y = y0; y < y1 && y < kUiH; y++) {
    int ly = (v->y0 + (y * v->sy >> 10)) & v->mask_y;
    if (ly != last_ly)
      DecodeRow(v, ly, line, n), last_ly = ly;
    uint32_t *cell = &R.cells[0][y >> 1];
    for (int x = 0; x < kUiW; x++) {
      int cg = line[x * v->sx >> 10];
      R.counts[cg]++;
      if (cells)
        cell[(x >> 1) * kCellsY] += R.packed[cg];
    }
  }
}

static float HueDistance(float a, float b) {
  float d = fabsf(a - b);
  return d < 0.5f ? d : 1 - d;
}

// The menu's colors from the colors the layer shows (and the backdrop).
static void LevelColors(MenuTheme *t, uint32_t total) {
  const uint32_t *counts = R.counts;
  uint16_t backdrop = FromSnes(R.cgram[0]);
  // Accent (sliders): the most saturated, fairly bright color with a real share.
  int accent = -1, bar = -1, value = -1;
  float best = -1;
  for (int i = 0; i < 256; i++) {
    if (!counts[i]) continue;
    uint16_t c = FromSnes(R.cgram[i]);
    float share = counts[i] / (float)total;
    if (share > 0.004f && Lum(c) > 0.25f) {
      float score = Saturation(c) * (0.6f + fminf(share, 0.2f) * 2);
      if (score > best) best = score, accent = i;
    }
  }
  uint16_t accent_c = accent >= 0 ? FromSnes(R.cgram[accent]) : UI_RGB(216, 120, 0);
  // Bar (the selected row): the most used colored color of another hue.
  best = -1;
  for (int i = 0; i < 256; i++) {
    if (!counts[i]) continue;
    uint16_t c = FromSnes(R.cgram[i]);
    float share = counts[i] / (float)total;
    if (share > 0.02f && Saturation(c) > 0.2f && HueDistance(Hue(c), Hue(accent_c)) > 0.08f && share > best)
      best = share, bar = i;
  }
  uint16_t bar_c = WithValue(bar >= 0 ? FromSnes(R.cgram[bar]) : backdrop, 0.5f, 0.45f);
  // Values (title, numbers): the brightest saturated color.
  best = -1;
  for (int i = 0; i < 256; i++) {
    if (!counts[i]) continue;
    uint16_t c = FromSnes(R.cgram[i]);
    float share = counts[i] / (float)total;
    if (share > 0.002f && Lum(c) > 0.6f && Saturation(c) > 0.35f && Saturation(c) + Lum(c) > best)
      best = Saturation(c) + Lum(c), value = i;
  }
  uint16_t value_c = value >= 0 ? FromSnes(R.cgram[value]) : WithValue(accent_c, 1.0f, 0.6f);
  if (Lum(value_c) < 0.5f)
    value_c = WithValue(value_c, 1.0f, 0.6f);
  accent_c = WithValue(accent_c, fmaxf(0.75f, Lum(accent_c)), 0.5f);

  t->bg0 = WithValue(backdrop, 0.34f, 0.35f);
  t->bg1 = WithValue(backdrop, 0.16f, 0.35f);
  t->rule = Mix(accent_c, kWhite, 0.4f);
  t->title = t->value = t->msg = t->dot_on = t->hl_frame = t->cursor = value_c;
  t->dim = t->hint = t->arrows = Mix(WithValue(backdrop, 0.9f, 0.25f), kWhite, 0.5f);
  t->hl_fill = t->btn = bar_c;
  t->btn_hi = Mix(bar_c, kWhite, 0.45f);
  t->sep = WithValue(backdrop, 0.35f, 0.3f);
  t->accent = accent_c;
  t->accent_hi = Mix(accent_c, kWhite, 0.5f);
  t->track = WithValue(backdrop, 0.12f, 0.3f);
  t->dot_off = WithValue(backdrop, 0.4f, 0.3f);
}

static void Decorations(const MenuTheme *t);

// The set of pictures that isn't shown.
static uint16_t *NextIdle(void) { return g_idle == g_pics[0][0] ? g_pics[1][0] : g_pics[0][0]; }
static uint16_t *NextBg(void) { return g_bg == g_pics[0][1] ? g_pics[1][1] : g_pics[0][1]; }

// The dimming (1/256) for a picture of average brightness `mean` (0..1): the same
// average brightness in every level, 12% behind the menu (k) and 20% alone (k_idle), so
// dark levels still show their layer; at most 90%.
static void DimFor(float mean, int *k, int *k_idle) {
  int v = mean > 0.001f ? (int)(256 * 0.12f / mean) : 230;
  *k = v < 40 ? 40 : v > 230 ? 230 : v;
  *k_idle = *k * 5 / 3 > 230 ? 230 : *k * 5 / 3;
}

// A first guess of the live picture's dimming from every 16th row and 2nd column, right
// when a rebuild starts (the full scan only finishes several frames later; meanwhile the
// live picture would have the previous scene's dimming).
static void QuickLiveDim(void) {
  uint8_t line[kUiW];
  const LayerView *v = &R.pic;
  int n = ((kUiW - 1) * v->sx >> 10) + 1;
  uint32_t lum = 0;
  for (int y = 8; y < kUiH; y += 16) {
    DecodeRow(v, (v->y0 + (y * v->sy >> 10)) & v->mask_y, line, n);
    for (int x = 0; x < kUiW; x += 2) {
      uint32_t c = R.packed[line[x * v->sx >> 10]];
      lum += (c & 0x3ff) * 299 + (c >> 10 & 0x3ff) * 587 + (c >> 20) * 114;
    }
  }
  int k;
  DimFor(lum / (1000.0f * 31 * (kUiW / 2) * (kUiH / 16)), &k, &g_live_k);
}

// After the scans: the menu's colors and how bright the pictures are (or, with no layer
// to show, the whole pictures).
static void LevelColorsStep(void) {
  MenuTheme *t = &R.theme;
  Build(kMenuTheme_Level, t);
  if (R.pic.ok) {
    LevelColors(t, R.with_bg1 ? 2 * kUiW * kUiH : kUiW * kUiH);
    // Dimmed to the same average brightness in every level (12% behind the menu, 20%
    // alone), so dark levels still show their layer; at most 90%.
    uint64_t lum = 0;
    for (int i = 0; i < kCellsX; i++)
      for (int j = 0; j < kCellsY; j++) {
        uint32_t c = R.cells[i][j];
        lum += (c & 0x3ff) * 299 + (c >> 10 & 0x3ff) * 587 + (c >> 20) * 114;
      }
    DimFor(lum / (1000.0f * 31 * kUiW * kUiH), &R.k, &R.k_idle);
    g_live_k = R.k_idle;  // the live picture's dimming, as soon as it's known
    return;
  }
  // No layer to show (mode 7, layer off): the backdrop color's gradient, with the
  // colors of BG1 if there is one.
  if (R.with_bg1) {
    LevelColors(t, kUiW * kUiH);
  } else {
    memset(R.counts, 0, sizeof(R.counts));
    R.counts[0] = 1;
    LevelColors(t, 1);
  }
  Ui_SetTarget(NextIdle());
  Gradient(t->bg0, t->bg1);
  Ui_SetTarget(NULL);
  memcpy(NextBg(), NextIdle(), sizeof(g_pics[0][0]));
}

// Where screen pixel i (x or y) is between two cell centers: cells a and b, and b's
// weight in quarters (cell centers are 2 pixels apart, half a pixel off the pixels').
typedef struct Tap { uint8_t a, b, w; } Tap;
static Tap g_tap_x[kUiW], g_tap_y[kUiH];

static void InitTaps(Tap *tap, int n, int cells) {
  for (int i = 0; i < n; i++) {
    int t = 2 * i - 1;  // quarters of a cell, from the first cell's center
    int a = t < 0 ? 0 : t / 4, w = t < 0 ? 0 : t % 4, b = a + 1 < cells ? a + 1 : a;
    tap[i] = (Tap){ (uint8_t)a, (uint8_t)b, (uint8_t)w };
  }
}

// Columns [x0, x1) of the next pictures: the cells scaled up bilinearly (a slight blur),
// at brightness k (behind the menu) and k_idle (alone).
static void BlurColumns(int x0, int x1) {
  uint16_t *idle = NextIdle(), *bg = NextBg();
  uint32_t h[kCellsY];
  uint32_t ki = R.k_idle, kb = R.k;
  for (int x = x0; x < x1; x++) {
    Tap tx = g_tap_x[x];
    const uint32_t *ca = R.cells[tx.a], *cb = R.cells[tx.b];
    // Along x: fields up to 4 * 124 (fits 10 bits), rounded back to 4x the average.
    for (int j = 0; j < kCellsY; j++)
      h[j] = ((ca[j] * (4 - tx.w) + cb[j] * tx.w + 2 * kFieldOnes) >> 2) & (0xff * kFieldOnes);
    // Along y (row 0 is the last pixel of a column): 16x the average 5-bit color.
    uint16_t *oi = idle + x * kUiH + kUiH - 1, *ob = bg + x * kUiH + kUiH - 1;
    for (int y = 0; y < kUiH; y++) {
      Tap ty = g_tap_y[y];
      uint32_t v = h[ty.a] * (4 - ty.w) + h[ty.b] * ty.w;
      uint32_t r = v & 0x3ff, g = v >> 10 & 0x3ff, b = v >> 20;
      oi[-y] = (uint16_t)((r * ki >> 12) << 11 | (g * ki >> 11) << 5 | (b * ki >> 12));
      ob[-y] = (uint16_t)((r * kb >> 12) << 11 | (g * kb >> 11) << 5 | (b * kb >> 12));
    }
  }
}

// ---------------------------------------------------------------------------
// LEVEL while playing: the bottom screen's background (bottom_3ds.c) follows the top
// screen's fades (SNES brightness and mosaic). The GPU draws the layer live when it can;
// otherwise it draws g_idle, which after a black screen stays black until the new
// scene's picture is built (started as the screen comes back from black).

static struct {
  int bright, mosaic;  // the top screen's: 0-15 (0: black or forced blank), 1-16
  bool stale;          // g_idle is of what was on screen before a black screen
  uint32_t pic_id;     // changes with g_idle's pixels
  // Mode 7 rooms (g_idle is the backdrop's gradient, built once): the sky's flashes on
  // top (Bowser's lightning, the fireworks at his battle's end: the game rewrites CGRAM
  // 0) as a color added to the picture: how much brighter CGRAM 0 is, per component,
  // than the darkest it has been since the picture was built (the fight's sky is black
  // between flashes; the picture was built while it still had the room's color). The
  // bottom screen reads CGRAM 0 itself when drawing (BottomBg.sky), so it flashes on the
  // same frame as the top (the fireworks change it every frame). Rooms whose backdrop
  // doesn't change get nothing added.
  bool sky;            // following it (g_idle is of a mode 7 room)
  bool sky_set;        // sky_min holds a color
  uint16_t sky_min;    // the darkest CGRAM 0 since, per component (SNES BGR555)
} F = { .bright = 15, .mosaic = 1 };

// Per frame (see F.sky): three comparisons; the GPU adds the flash while drawing the
// picture (bottom_3ds.c), so a flash costs no CPU redraw or upload.
static void FollowSky(const Ppu *p) {
  if (!F.sky || F.stale)
    return;
  uint16_t c = p->cgram[0], m = F.sky_set ? F.sky_min : c;
  for (int i = 0; i < 3; i++) {
    uint16_t mask = 31 << 5 * i;
    if ((c & mask) < (m & mask))
      m = (m & ~mask) | (c & mask);
  }
  F.sky_min = m, F.sky_set = true;
}

void MenuTheme_FollowScreen(void) {
  if (g_theme_index != kMenuTheme_Level || !g_ppu)
    return;
  const Ppu *p = g_ppu;
  int bright = PPU_forcedBlank(p) ? 0 : PPU_brightness(p);
  // Black: what comes next is (usually) another scene. Coming back from black: build its
  // picture, from what's on screen.
  if (bright == 0)
    F.stale = true;
  else if (F.bright == 0)
    MenuTheme_StartRefresh();
  F.bright = bright;
  F.mosaic = (p->mosaic & 0xf) ? PPU_mosaicSize(p) : 1;
  FollowSky(p);
}

bool MenuTheme_Waiting(void) {
  return F.stale && R.step >= 0;
}

// The pictures just built are now the current ones.
static void SwapLevel(void) {
  g_idle = NextIdle(), g_bg = NextBg();
  g_menu_theme = R.theme;
  Ui_SetBackground(g_bg);
  F.pic_id++;
  // A screen with no layer to show (only text on black) stays black while playing, as
  // the top one is (the menu still gets the gradient).
  F.stale = R.empty;
  F.sky = R.mode7, F.sky_set = false;
}

// ---------------------------------------------------------------------------

void MenuTheme_Background(BottomBg *bg) {
  LayerView v;
  SceneWindow(g_scene, &v);
  bg->layer = g_scene == kThemeScene_Layer2Level ? 2 : 1;
  bg->x = v.wx, bg->y = v.wy, bg->w = v.ww, bg->h = v.wh, bg->k = g_live_k;
  // The roll call's scenes are panels framed by black tiles, with their own scroll per
  // region: on the bottom, one calm background instead.
  bg->continuous = g_scene == kThemeScene_RollCall;
  bg->black = g_scene == kThemeScene_Black;  // its background glitches: just black
  bg->unmasked = g_unmasked;
  bg->held = g_held;
  bg->no_layer = g_level_end && g_scene == kThemeScene_Layer2Level;
  bg->picture = F.stale ? NULL : g_idle;
  bg->picture_id = F.pic_id;
  bg->bright = F.bright, bg->mosaic = F.mosaic;
  bg->sky = F.sky && F.sky_set && !F.stale && g_sky_flash ? &g_ppu->cgram[0] : NULL;
  bg->sky_min = F.sky_min;
}

// Only the lightning, not the fireworks after the battle (too much flashing): see
// menu_theme_3ds.h.
void MenuTheme_SetSkyFlash(bool on) {
  g_sky_flash = on;
}

void MenuTheme_SetUnmasked(bool on) {
  g_unmasked = on;
}

void MenuTheme_SetHeld(bool on) {
  g_held = on;
}

void MenuTheme_SetLevelEnd(bool on) {
  g_level_end = on;
}

void MenuTheme_SetScene(int scene) {
  g_scene = scene;
}

bool MenuTheme_IsLevel(void) {
  return g_theme_index == kMenuTheme_Level;
}

void MenuTheme_StartRefresh(void) {
  if (g_theme_index != kMenuTheme_Level || !g_ppu)
    return;
  if (!g_tap_x[kUiW - 1].b) {
    InitTaps(g_tap_x, kUiW, kCellsX);
    InitTaps(g_tap_y, kUiH, kCellsY);
  }
  // The registers at the end of a frame aren't always the ones the picture was drawn
  // with (SMW changes them during the frame, e.g. under the status bar), so look at the
  // frame on screen as it was at its middle line, from the frame the renderer captured;
  // the current state comes back after.
  enum { kLine = 112 };
  static PpuSavedState saved;
  const PpuCapturedFrame *f = g_ppu_fast_capture ? PpuFast_GetCapturedFrame() : NULL;
  bool line_state = f && f->first_line <= kLine && kLine <= f->last_line;
  if (line_state) {
    PpuFast_SaveState(g_ppu, &saved);
    PpuFast_LoadLineState(g_ppu, f, kLine);
  }
  // The picture: the background layer, BG2, except where BG2 is part of the level (moving
  // ground, walls: level modes 1 and 2...), where the background is on BG3, if anywhere.
  R.pic = ViewOf(g_ppu, g_scene == kThemeScene_Layer2Level ? 2 : 1, g_scene);
  R.bg1 = ViewOf(g_ppu, 0, g_scene);
  R.empty = PPU_mode(g_ppu) == 1 && !R.pic.ok && !R.bg1.ok;
  R.mode7 = PPU_mode(g_ppu) == 7;
  memcpy(R.cgram, g_ppu->cgram, sizeof(R.cgram));
  R.cgram[0] = ShownBackdrop(g_ppu);
  if (line_state)
    PpuFast_RestoreState(g_ppu, &saved);
  for (int i = 0; i < 256; i++)
    R.packed[i] = Pack(R.cgram[i]);
  if (R.pic.ok)
    QuickLiveDim();
  memset(R.counts, 0, sizeof(R.counts));
  memset(R.cells, 0, sizeof(R.cells));
  R.with_bg1 = false;
  R.step = 0;
}

bool MenuTheme_Refreshing(void) {
  return R.step >= 0;
}

// Steps: the picture layer's rows (5), BG1's rows if needed (5), the colors, the
// pictures' columns (10), the swap.
enum {
  kScanSteps = (kUiH + kRowsPerStep - 1) / kRowsPerStep,
  kStep_Bg1 = kScanSteps,
  kStep_Colors = 2 * kScanSteps,
  kStep_Blur = kStep_Colors + 1,
  kStep_Swap = kStep_Blur + (kUiW + kColsPerStep - 1) / kColsPerStep,
};

bool MenuTheme_RefreshStep(void) {
  if (R.step < 0)
    return false;
  int s = R.step++;
  if (s < kStep_Bg1) {
    if (R.pic.ok) {
      ScanRows(&R.pic, s * kRowsPerStep, (s + 1) * kRowsPerStep, true);
      if (s == kStep_Bg1 - 1)  // hardly anything there (a black cave or night sky)
        R.with_bg1 = R.counts[0] > kUiW * kUiH * 9 / 10 && R.bg1.ok;
    } else {
      R.with_bg1 = R.bg1.ok;  // no picture layer: the colors from BG1
      R.step = kStep_Bg1;
    }
    return false;
  }
  if (s < kStep_Colors) {
    if (R.with_bg1)
      ScanRows(&R.bg1, (s - kStep_Bg1) * kRowsPerStep, (s - kStep_Bg1 + 1) * kRowsPerStep, false);
    else
      R.step = kStep_Colors;
    return false;
  }
  if (s == kStep_Colors) {
    LevelColorsStep();
    if (!R.pic.ok)
      R.step = kStep_Swap;
    return false;
  }
  if (s < kStep_Swap) {
    int x0 = (s - kStep_Blur) * kColsPerStep;
    BlurColumns(x0, x0 + kColsPerStep < kUiW ? x0 + kColsPerStep : kUiW);
    return false;
  }
  Ui_SetTarget(NextBg());
  Decorations(&R.theme);
  Ui_SetTarget(NULL);
  SwapLevel();
  R.step = -1;
  return true;
}

void MenuTheme_Refresh(void) {
  MenuTheme_StartRefresh();
  while (MenuTheme_Refreshing())
    MenuTheme_RefreshStep();
}

const uint16_t *MenuTheme_Idle(void) {
  return g_idle;
}

void MenuTheme_Select(int i) {
  g_theme_index = i >= 0 && i < kMenuThemes ? i : 0;
  R.step = -1;
  if (g_theme_index == kMenuTheme_Level) {
    MenuTheme_Refresh();
    return;
  }
  MenuTheme *t = &g_menu_theme;
  Build(g_theme_index, t);
  // The picture alone (shown while playing), then with the menu's decorations.
  Ui_SetTarget(g_idle);
  switch (t->background) {
  case kThemeBg_Gradient: Gradient(t->bg0, t->bg1); break;
  case kThemeBg_Stars: Gradient(t->bg0, t->bg1); Stars(); break;
  case kThemeBg_Planks: Planks(); break;
  default: Ui_FillRect(0, 0, kUiW, kUiH, t->bg0); break;
  }
  memcpy(g_bg, g_idle, sizeof(g_pics[0][0]));
  if (t->background == kThemeBg_Planks) {
    // Darker behind the list and the footer.
    DimArea(g_bg, 0, kMenuRuleTop + 1, kUiW, kMenuRuleBottom - kMenuRuleTop - 1, 64);
    DimArea(g_bg, 0, kMenuRuleBottom + 1, kUiW, kUiH - kMenuRuleBottom - 1, 115);
  }
  Ui_SetTarget(g_bg);
  Decorations(t);
  Ui_SetTarget(NULL);
  Ui_SetBackground(g_bg);
}
