// Fast PPU renderer for the 3DS build.
//
// Starts as a copy of the line renderer in src/snes/ppu.c (upstream's "new" renderer)
// and is optimised for the 3DS's ARM11. It must stay pixel-identical to upstream:
// tools/ppu-check.sh runs both over the same gameplay and compares every frame.
//
// Enabled with PPU_FAST_RENDERER; src/snes/ppu.c then calls PpuFast_RunLine() for
// every visible line instead of its own renderer.
#include "snes/ppu.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>

#include "snes/snes.h"
#include "snes/snes_regs.h"

#include "ppu_fast.h"

static void PpuDrawWholeLine(Ppu *ppu, uint y);
static bool ppu_evaluateSprites(Ppu* ppu, int line);

#ifdef PPU_FAST_PROFILE
uint64_t g_ppu_fast_profile[kPpuProf_Count];
static uint64_t g_prof_t;
#define PROF_BEGIN() (g_prof_t = PpuFast_ProfileClock())
#define PROF_MARK(stage) do { uint64_t t_ = PpuFast_ProfileClock(); \
    g_ppu_fast_profile[stage] += t_ - g_prof_t; g_prof_t = t_; } while (0)
#else
#define PROF_BEGIN()
#define PROF_MARK(stage)
#endif

// Fills a line buffer with the backdrop value (0x0500).
// Upstream does this with 64-bit stores, but inside struct Ppu these buffers are only
// 2-byte aligned on the 3DS. ARM's 64-bit stores (STRD) need at least 4-byte alignment
// and fault otherwise ("data abort, Alignment" on real hardware; Azahar doesn't check).
// So: one 16-bit store if needed to reach 4-byte alignment, then aligned 32-bit stores.
static inline void ClearBackdrop(PpuPixelPrioBufs *buf) {
  uint16 *p = buf->data;
  size_t n = arraysize(buf->data);
  if ((uintptr_t)p & 2)
    *p++ = 0x0500, n--;
  uint32 *q = (uint32 *)p;
  for (size_t i = 0; i < n / 2; i++)
    q[i] = 0x05000500;
  if (n & 1)
    p[n - 1] = 0x0500;
}

typedef struct PpuWindows {
  int16 edges[6];
  uint8 nr;
  uint8 bits;
} PpuWindows;

static void PpuWindows_Clear(PpuWindows *win, Ppu *ppu, uint layer) {
  win->edges[0] = -(layer != 2 ? ppu->extraLeftCur : 0);
  win->edges[1] = 256 + (layer != 2 ? ppu->extraRightCur : 0);
  win->nr = 1;
  win->bits = 0;
}

static void PpuWindows_Calc(PpuWindows *win, Ppu *ppu, uint layer) {
  // Evaluate which spans to render based on the window settings.
  // There are at most 5 windows.
  // Algorithm from Snes9x
  uint32 winflags = GET_WINDOW_FLAGS(ppu, layer);
  uint nr = 1;
  int window_right = 256 + (layer != 2 ? ppu->extraRightCur : 0);
  win->edges[0] = - (layer != 2 ? ppu->extraLeftCur : 0);
  win->edges[1] = window_right;
  uint i, j;
  int t;
  bool w1_ena = (winflags & kWindow1Enabled) && ppu->window1left <= ppu->window1right;
  if (w1_ena) {
    if (ppu->window1left > win->edges[0]) {
      win->edges[nr] = ppu->window1left;
      win->edges[++nr] = window_right;
    }
    if (ppu->window1right + 1 < window_right) {
      win->edges[nr] = ppu->window1right + 1;
      win->edges[++nr] = window_right;
    }
  }
  bool w2_ena = (winflags & kWindow2Enabled) && ppu->window2left <= ppu->window2right;
  if (w2_ena) {
    for (i = 0; i <= nr && (t = ppu->window2left) != win->edges[i]; i++) {
      if (t < win->edges[i]) {
        for (j = nr++; j >= i; j--)
          win->edges[j + 1] = win->edges[j];
        win->edges[i] = t;
        break;
      }
    }
    for (; i <= nr && (t = ppu->window2right + 1) != win->edges[i]; i++) {
      if (t < win->edges[i]) {
        for (j = nr++; j >= i; j--)
          win->edges[j + 1] = win->edges[j];
        win->edges[i] = t;
        break;
      }
    }
  }
  win->nr = nr;
  // get a bitmap of how regions map to windows
  uint8 w1_bits = 0, w2_bits = 0;
  if (w1_ena) {
    for (i = 0; win->edges[i] != ppu->window1left; i++);
    for (j = i; win->edges[j] != ppu->window1right + 1; j++);
    w1_bits = ((1 << (j - i)) - 1) << i;
  }
  if ((winflags & (kWindow1Enabled | kWindow1Inversed)) == (kWindow1Enabled | kWindow1Inversed))
    w1_bits = ~w1_bits;
  if (w2_ena) {
    for (i = 0; win->edges[i] != ppu->window2left; i++);
    for (j = i; win->edges[j] != ppu->window2right + 1; j++);
    w2_bits = ((1 << (j - i)) - 1) << i;
  }
  if ((winflags & (kWindow2Enabled | kWindow2Inversed)) == (kWindow2Enabled | kWindow2Inversed))
    w2_bits = ~w2_bits;
  win->bits = w1_bits | w2_bits;
}

// Bitplane → pixel decoding through lookup tables. A tile row is 2 or 4 bitplane bytes;
// g_nib[v] spreads the 8 bits of a byte into the low bit of 8 nibbles, so
//   n = g_nib[p0] | g_nib[p1] << 1 | g_nib[p2] << 2 | g_nib[p3] << 3
// holds the eight 4-bit pixels of the row, leftmost in the low nibble. g_nib_rev is the
// same with the bit order reversed (for the other horizontal orientation). This replaces
// ~10 shift/mask operations per pixel with 4 lookups per 8 pixels.
static uint32 g_nib[256], g_nib_rev[256];

static void InitNibbleTables(void) {
  if (g_nib[1])
    return;
  for (int v = 0; v < 256; v++) {
    uint32 a = 0, b = 0;
    for (int k = 0; k < 8; k++) {
      if (v & (1 << k)) {
        a |= 1u << (4 * k);
        b |= 1u << (4 * (7 - k));
      }
    }
    g_nib[v] = a, g_nib_rev[v] = b;
  }
}

// Decodes one tile row. In upstream's terms, tile bit 0x4000 set means pixel i comes from
// bit i of each plane (g_nib); clear means bit 7 - i (g_nib_rev).
// Fully transparent rows (common: sparse foreground layers) skip the lookups.
static inline uint32 DecodeRow4(const uint16 *addr, bool low_bit_first) {
  uint32 p01 = addr[0], p23 = addr[8];
  if ((p01 | p23) == 0)
    return 0;
  const uint32 *t = low_bit_first ? g_nib : g_nib_rev;
  return t[p01 & 0xff] | t[p01 >> 8] << 1 | t[p23 & 0xff] << 2 | t[p23 >> 8] << 3;
}

static inline uint32 DecodeRow2(const uint16 *addr, bool low_bit_first) {
  uint32 p01 = addr[0];
  if (p01 == 0)
    return 0;
  const uint32 *t = low_bit_first ? g_nib : g_nib_rev;
  return t[p01 & 0xff] | t[p01 >> 8] << 1;
}

// Draws a whole line of a 2bpp or 4bpp background layer into bgBuffers. Same output as
// upstream's PpuDrawBackground_2bpp/_4bpp.
static inline void PpuDrawBackground_Nbpp(Ppu *ppu, uint y, bool sub, uint layer,
                                          PpuZbufType zhi, PpuZbufType zlo, int bpp) {
  // 4bpp: 16 words per tile, palette = 16 colors; 2bpp: 8 words per tile, 4 colors.
  const int kTileWords = bpp == 4 ? 16 : 8, kPaletteShift = bpp == 4 ? 6 : 8;
#define DECODE(ta, tile, flip) (bpp == 4 ? \
    DecodeRow4(&ppu->vram[((ta) + ((tile) & 0x3ff) * kTileWords) & 0x7fff], flip) : \
    DecodeRow2(&ppu->vram[((ta) + ((tile) & 0x3ff) * kTileWords) & 0x7fff], flip))
#define PLOT(i) do { uint32 p_ = (n >> (4 * (i))) & 15; \
    if (p_ && z > dstz[i]) dstz[i] = z + p_; } while (0)
  if (!IS_SCREEN_ENABLED(ppu, sub, layer))
    return;  // layer is completely hidden
  PpuWindows win;
  IS_SCREEN_WINDOWED(ppu, sub, layer) ? PpuWindows_Calc(&win, ppu, layer) : PpuWindows_Clear(&win, ppu, layer);
  y += ppu->vScroll[layer];
  int sc_offs = PPU_bgTilemapAdr(ppu, layer) + (((y >> 3) & 0x1f) << 5);
  if ((y & 0x100) && PPU_bgTilemapHigher(ppu, layer))
    sc_offs += PPU_bgTilemapWider(ppu, layer) ? 0x800 : 0x400;
  const uint16 *tps[2] = {
    &ppu->vram[sc_offs & 0x7fff],
    &ppu->vram[sc_offs + (PPU_bgTilemapWider(ppu, layer) ? 0x400 : 0) & 0x7fff]
  };
  int tileadr = PPU_bgTileAdr(ppu, layer);
  int tileadr1 = tileadr + 7 - (y & 0x7), tileadr0 = tileadr + (y & 0x7);
  for (size_t windex = 0; windex < win.nr; windex++) {
    if (win.bits & (1 << windex))
      continue;  // layer is disabled for this window part
    uint x = win.edges[windex] + ppu->hScroll[layer];
    uint w = win.edges[windex + 1] - win.edges[windex];
    PpuZbufType *dstz = ppu->bgBuffers[sub].data + win.edges[windex] + kPpuExtraLeftRight;
    const uint16 *tp = tps[x >> 8 & 1] + ((x >> 3) & 0x1f);
    const uint16 *tp_last = tps[x >> 8 & 1] + 31;
    const uint16 *tp_next = tps[(x >> 8 & 1) ^ 1];
#define NEXT_TP() if (tp != tp_last) tp += 1; else tp = tp_next, tp_next = tp_last - 31, tp_last = tp + 31;
    // Handle clipped pixels on left side
    if (x & 7) {
      int curw = IntMin(8 - (x & 7), w);
      w -= curw;
      uint32 tile = *tp;
      NEXT_TP();
      int ta = (tile & 0x8000) ? tileadr1 : tileadr0;
      PpuZbufType z = (tile & 0x2000) ? zhi : zlo;
      uint32 n = DECODE(ta, tile, (tile & 0x4000) != 0) >> (4 * (x & 7));
      if (n) {
        z += ((tile & 0x1c00) >> kPaletteShift);
        do PLOT(0); while (n >>= 4, dstz++, --curw);
      } else {
        dstz += curw;
      }
      x += curw;
    }
    // Handle full tiles in the middle
    while (w >= 8) {
      uint32 tile = *tp;
      NEXT_TP();
      int ta = (tile & 0x8000) ? tileadr1 : tileadr0;
      uint32 n = DECODE(ta, tile, (tile & 0x4000) != 0);
      if (n) {
        PpuZbufType z = ((tile & 0x2000) ? zhi : zlo) + ((tile & 0x1c00) >> kPaletteShift);
        PLOT(0); PLOT(1); PLOT(2); PLOT(3); PLOT(4); PLOT(5); PLOT(6); PLOT(7);
      }
      dstz += 8, w -= 8;
    }
    // Handle remaining clipped part
    if (w) {
      uint32 tile = *tp;
      int ta = (tile & 0x8000) ? tileadr1 : tileadr0;
      uint32 n = DECODE(ta, tile, (tile & 0x4000) != 0);
      if (n) {
        PpuZbufType z = ((tile & 0x2000) ? zhi : zlo) + ((tile & 0x1c00) >> kPaletteShift);
        do PLOT(0); while (n >>= 4, dstz++, --w);
      }
    }
#undef NEXT_TP
  }
#undef DECODE
#undef PLOT
}

static void PpuDrawBackground_4bpp(Ppu *ppu, uint y, bool sub, uint layer, PpuZbufType zhi, PpuZbufType zlo) {
  PpuDrawBackground_Nbpp(ppu, y, sub, layer, zhi, zlo, 4);
}

static void PpuDrawBackground_2bpp(Ppu *ppu, uint y, bool sub, uint layer, PpuZbufType zhi, PpuZbufType zlo) {
  PpuDrawBackground_Nbpp(ppu, y, sub, layer, zhi, zlo, 2);
}

// Draw a whole line of a 4bpp background layer into bgBuffers, with mosaic applied
static void PpuDrawBackground_4bpp_mosaic(Ppu *ppu, uint y, bool sub, uint layer, PpuZbufType zhi, PpuZbufType zlo) {
#define GET_PIXEL() pixel = (bits) & 1 | (bits >> 7) & 2 | (bits >> 14) & 4 | (bits >> 21) & 8
#define GET_PIXEL_HFLIP() pixel = (bits >> 7) & 1 | (bits >> 14) & 2 | (bits >> 21) & 4 | (bits >> 28) & 8
#define READ_BITS(ta, tile) (addr = &ppu->vram[((ta) + (tile) * 16) & 0x7fff], addr[0] | addr[8] << 16)
  enum { kPaletteShift = 6 };
  if (!IS_SCREEN_ENABLED(ppu, sub, layer))
    return;  // layer is completely hidden
  PpuWindows win;
  IS_SCREEN_WINDOWED(ppu, sub, layer) ? PpuWindows_Calc(&win, ppu, layer) : PpuWindows_Clear(&win, ppu, layer);
  y = ppu->mosaicModulo[y] + ppu->vScroll[layer];
  int sc_offs = PPU_bgTilemapAdr(ppu, layer) + (((y >> 3) & 0x1f) << 5);
  if ((y & 0x100) && PPU_bgTilemapHigher(ppu, layer))
    sc_offs += PPU_bgTilemapWider(ppu, layer) ? 0x800 : 0x400;
  const uint16 *tps[2] = {
    &ppu->vram[sc_offs & 0x7fff],
    &ppu->vram[sc_offs + (PPU_bgTilemapWider(ppu, layer) ? 0x400 : 0) & 0x7fff]
  };
  int tileadr = PPU_bgTileAdr(ppu, layer), pixel;
  int tileadr1 = tileadr + 7 - (y & 0x7), tileadr0 = tileadr + (y & 0x7);
  const uint16 *addr;
  for (size_t windex = 0; windex < win.nr; windex++) {
    if (win.bits & (1 << windex))
      continue;  // layer is disabled for this window part
    int sx = win.edges[windex];
    PpuZbufType *dstz = ppu->bgBuffers[sub].data + sx + kPpuExtraLeftRight;
    PpuZbufType *dstz_end = ppu->bgBuffers[sub].data + win.edges[windex + 1] + kPpuExtraLeftRight;
    uint x = sx + ppu->hScroll[layer];
    const uint16 *tp = tps[x >> 8 & 1] + ((x >> 3) & 0x1f);
    const uint16 *tp_last = tps[x >> 8 & 1] + 31, *tp_next = tps[(x >> 8 & 1) ^ 1];
    x &= 7;
    int mosaic_size = PPU_mosaicSize(ppu);
    int w = mosaic_size - (sx - ppu->mosaicModulo[sx]);
    do {
      w = IntMin(w, dstz_end - dstz);
      uint32 tile = *tp;
      int ta = (tile & 0x8000) ? tileadr1 : tileadr0;
      PpuZbufType z = (tile & 0x2000) ? zhi : zlo;
      uint32 bits = READ_BITS(ta, tile & 0x3ff);
      if (tile & 0x4000) bits >>= x, GET_PIXEL(); else bits <<= x, GET_PIXEL_HFLIP();
      if (pixel) {
        pixel += (tile & 0x1c00) >> kPaletteShift;
        int i = 0;
        do {
          if (z > dstz[i])
            dstz[i] = pixel + z;
        } while (++i != w);
      }
      dstz += w, x += w;
      for (; x >= 8; x -= 8)
        tp = (tp != tp_last) ? tp + 1 : tp_next;
      w = mosaic_size;
    } while (dstz_end - dstz != 0);
  }
#undef READ_BITS
#undef GET_PIXEL
#undef GET_PIXEL_HFLIP
}

// Draw a whole line of a 2bpp background layer into bgBuffers, with mosaic applied
static void PpuDrawBackground_2bpp_mosaic(Ppu *ppu, int y, bool sub, uint layer, PpuZbufType zhi, PpuZbufType zlo) {
#define GET_PIXEL() pixel = (bits) & 1 | (bits >> 7) & 2
#define GET_PIXEL_HFLIP() pixel = (bits >> 7) & 1 | (bits >> 14) & 2
#define READ_BITS(ta, tile) (addr = &ppu->vram[((ta) + (tile) * 8) & 0x7fff], addr[0])
  enum { kPaletteShift = 8 };
  if (!IS_SCREEN_ENABLED(ppu, sub, layer))
    return;  // layer is completely hidden
  PpuWindows win;
  IS_SCREEN_WINDOWED(ppu, sub, layer) ? PpuWindows_Calc(&win, ppu, layer) : PpuWindows_Clear(&win, ppu, layer);
  y = ppu->mosaicModulo[y] + ppu->vScroll[layer];
  int sc_offs = PPU_bgTilemapAdr(ppu, layer) + (((y >> 3) & 0x1f) << 5);
  if ((y & 0x100) && PPU_bgTilemapHigher(ppu, layer))
    sc_offs += PPU_bgTilemapWider(ppu, layer) ? 0x800 : 0x400;
  const uint16 *tps[2] = {
    &ppu->vram[sc_offs & 0x7fff],
    &ppu->vram[sc_offs + (PPU_bgTilemapWider(ppu, layer) ? 0x400 : 0) & 0x7fff]
  };
  int tileadr = PPU_bgTileAdr(ppu, layer), pixel;
  int tileadr1 = tileadr + 7 - (y & 0x7), tileadr0 = tileadr + (y & 0x7);
  const uint16 *addr;
  for (size_t windex = 0; windex < win.nr; windex++) {
    if (win.bits & (1 << windex))
      continue;  // layer is disabled for this window part
    int sx = win.edges[windex];
    PpuZbufType *dstz = ppu->bgBuffers[sub].data + sx + kPpuExtraLeftRight;
    PpuZbufType *dstz_end = ppu->bgBuffers[sub].data + win.edges[windex + 1] + kPpuExtraLeftRight;
    uint x = sx + ppu->hScroll[layer];
    const uint16 *tp = tps[x >> 8 & 1] + ((x >> 3) & 0x1f);
    const uint16 *tp_last = tps[x >> 8 & 1] + 31, *tp_next = tps[(x >> 8 & 1) ^ 1];
    x &= 7;
    int mosaic_size = PPU_mosaicSize(ppu);
    int w = mosaic_size - (sx - ppu->mosaicModulo[sx]);
    do {
      w = IntMin(w, dstz_end - dstz);
      uint32 tile = *tp;
      int ta = (tile & 0x8000) ? tileadr1 : tileadr0;
      PpuZbufType z = (tile & 0x2000) ? zhi : zlo;
      uint32 bits = READ_BITS(ta, tile & 0x3ff);
      if (tile & 0x4000) bits >>= x, GET_PIXEL(); else bits <<= x, GET_PIXEL_HFLIP();
      if (pixel) {
        pixel += (tile & 0x1c00) >> kPaletteShift;
        uint i = 0;
        do {
          if (z > dstz[i])
            dstz[i] = pixel + z;
        } while (++i != w);
      }
      dstz += w, x += w;
      for (; x >= 8; x -= 8)
        tp = (tp != tp_last) ? tp + 1 : tp_next;
      w = mosaic_size;
    } while (dstz_end - dstz != 0);
  }
#undef READ_BITS
#undef GET_PIXEL
#undef GET_PIXEL_HFLIP
}


#ifdef PPU_MODE3
// BG mode 3 (only hacks set it: SMWCP1's Toad Town, a 256-colour BG1; the game itself uses
// modes 1 and 7): BG1 8bpp, BG2 4bpp. An 8bpp tile is 32 words, planes 0-1 at word 0, 2-3
// at 8, 4-5 at 16, 6-7 at 24; the pixel is the CGRAM index itself (no palette bits). Not
// done: direct colour (CGWSEL bit 0), BG1 mosaic, 16x16 tiles (as for the other layers).
// The same code in src/snes/ppu.c and src/platform/3ds/ppu_fast.c (tools/ppu-check.sh).
static void PpuDrawBackground_8bpp(Ppu *ppu, uint y, bool sub, uint layer, PpuZbufType zhi, PpuZbufType zlo) {
  if (!IS_SCREEN_ENABLED(ppu, sub, layer))
    return;  // layer is completely hidden
  PpuWindows win;
  IS_SCREEN_WINDOWED(ppu, sub, layer) ? PpuWindows_Calc(&win, ppu, layer) : PpuWindows_Clear(&win, ppu, layer);
  y += ppu->vScroll[layer];
  int sc_offs = PPU_bgTilemapAdr(ppu, layer) + (((y >> 3) & 0x1f) << 5);
  if ((y & 0x100) && PPU_bgTilemapHigher(ppu, layer))
    sc_offs += PPU_bgTilemapWider(ppu, layer) ? 0x800 : 0x400;
  const uint16 *tps[2] = {
    &ppu->vram[sc_offs & 0x7fff],
    &ppu->vram[sc_offs + (PPU_bgTilemapWider(ppu, layer) ? 0x400 : 0) & 0x7fff]
  };
  int tileadr = PPU_bgTileAdr(ppu, layer);
  for (size_t windex = 0; windex < win.nr; windex++) {
    if (win.bits & (1 << windex))
      continue;  // layer is disabled for this window part
    uint x = win.edges[windex] + ppu->hScroll[layer];
    PpuZbufType *dstz = ppu->bgBuffers[sub].data + win.edges[windex] + kPpuExtraLeftRight;
    PpuZbufType *dstz_end = ppu->bgBuffers[sub].data + win.edges[windex + 1] + kPpuExtraLeftRight;
    for (; dstz != dstz_end; dstz++, x++) {
      uint32 tile = tps[x >> 8 & 1][(x >> 3) & 0x1f];
      int ta = tileadr + (tile & 0x3ff) * 32 + ((tile & 0x8000) ? 7 - (y & 7) : y & 7);
      int bit = (tile & 0x4000) ? x & 7 : 7 - (x & 7);
      uint pixel = 0;
      for (int k = 0; k < 4; k++) {
        uint planes = ppu->vram[(ta + 8 * k) & 0x7fff];
        pixel |= ((planes >> bit) & 1) << (2 * k) | ((planes >> (8 + bit)) & 1) << (2 * k + 1);
      }
      PpuZbufType z = (tile & 0x2000) ? zhi : zlo;
      if (pixel && z > dstz[0])
        dstz[0] = z + pixel;
    }
  }
}
#endif

// Assumes it's drawn on an empty backdrop
static void PpuDrawBackground_mode7(Ppu *ppu, uint y, bool sub, PpuZbufType z) {
  int layer = 0;
  if (!IS_SCREEN_ENABLED(ppu, sub, layer))
    return;  // layer is completely hidden
  PpuWindows win;
  IS_SCREEN_WINDOWED(ppu, sub, layer) ? PpuWindows_Calc(&win, ppu, layer) : PpuWindows_Clear(&win, ppu, layer);

  // expand 13-bit values to signed values
  int hScroll = ((int16_t)(ppu->m7matrix[6] << 3)) >> 3;
  int vScroll = ((int16_t)(ppu->m7matrix[7] << 3)) >> 3;
  int xCenter = ((int16_t)(ppu->m7matrix[4] << 3)) >> 3;
  int yCenter = ((int16_t)(ppu->m7matrix[5] << 3)) >> 3;
  int clippedH = hScroll - xCenter;
  int clippedV = vScroll - yCenter;
  clippedH = (clippedH & 0x2000) ? (clippedH | ~1023) : (clippedH & 1023);
  clippedV = (clippedV & 0x2000) ? (clippedV | ~1023) : (clippedV & 1023);
  uint8 mosaic_enabled = PPU_mosaicEnabled(ppu, 0);
  if (mosaic_enabled)
    y = ppu->mosaicModulo[y];
  uint32 ry = PPU_m7yFlip(ppu) ? 255 - y : y;
  uint32 m7startX = (ppu->m7matrix[0] * clippedH & ~63) + (ppu->m7matrix[1] * ry & ~63) +
    (ppu->m7matrix[1] * clippedV & ~63) + (xCenter << 8);
  uint32 m7startY = (ppu->m7matrix[2] * clippedH & ~63) + (ppu->m7matrix[3] * ry & ~63) +
    (ppu->m7matrix[3] * clippedV & ~63) + (yCenter << 8);
  for (size_t windex = 0; windex < win.nr; windex++) {
    if (win.bits & (1 << windex))
      continue;  // layer is disabled for this window part
    int x = win.edges[windex], x2 = win.edges[windex + 1], tile;
    PpuZbufType *dstz = ppu->bgBuffers[sub].data + x + kPpuExtraLeftRight;
    PpuZbufType *dstz_end = ppu->bgBuffers[sub].data + x2 + kPpuExtraLeftRight;
    uint32 rx = PPU_m7xFlip(ppu) ? 255 - x : x;
    uint32 xpos = m7startX + ppu->m7matrix[0] * rx;
    uint32 ypos = m7startY + ppu->m7matrix[2] * rx;
    uint32 dx = PPU_m7xFlip(ppu) ? -ppu->m7matrix[0] : ppu->m7matrix[0];
    uint32 dy = PPU_m7xFlip(ppu) ? -ppu->m7matrix[2] : ppu->m7matrix[2];
    uint32 outside_value = PPU_m7largeField(ppu) ? 0x3ffff : 0xffffffff;
    bool char_fill = PPU_m7charFill(ppu);
    if (mosaic_enabled) {
      int w = PPU_mosaicSize(ppu) - (x - ppu->mosaicModulo[x]);
      do {
        w = IntMin(w, dstz_end - dstz);
        if ((uint32)(xpos | ypos) > outside_value) {
          if (!char_fill)
            continue;
          tile = 0;
        } else {
          tile = ppu->vram[(ypos >> 11 & 0x7f) * 128 + (xpos >> 11 & 0x7f)] & 0xff;
        }
        uint8 pixel = ppu->vram[tile * 64 + (ypos >> 8 & 7) * 8 + (xpos >> 8 & 7)] >> 8;
        if (pixel) {
          int i = 0;
          do dstz[i] = pixel + z; while (++i != w);
        }
      } while (xpos += dx * w, ypos += dy * w, dstz += w, w = PPU_mosaicSize(ppu), dstz_end - dstz != 0);
    } else {
      do {
        if ((uint32)(xpos | ypos) > outside_value) {
          if (!char_fill)
            continue;
          tile = 0;
        } else {
          tile = ppu->vram[(ypos >> 11 & 0x7f) * 128 + (xpos >> 11 & 0x7f)] & 0xff;
        }
        uint8 pixel = ppu->vram[tile * 64 + (ypos >> 8 & 7) * 8 + (xpos >> 8 & 7)] >> 8;
        if (pixel)
          dstz[0] = pixel + z;
      } while (xpos += dx, ypos += dy, ++dstz != dstz_end);
    }
  }
}

static void PpuDrawSprites(Ppu *ppu, uint y, uint sub, bool clear_backdrop) {
  int layer = 4;
  if (!IS_SCREEN_ENABLED(ppu, sub, layer))
    return;  // layer is completely hidden
  PpuWindows win;
  IS_SCREEN_WINDOWED(ppu, sub, layer) ? PpuWindows_Calc(&win, ppu, layer) : PpuWindows_Clear(&win, ppu, layer);
  for (size_t windex = 0; windex < win.nr; windex++) {
    if (win.bits & (1 << windex))
      continue;  // layer is disabled for this window part
    int left = win.edges[windex];
    int width = win.edges[windex + 1] - left;
    PpuZbufType *src = ppu->objBuffer.data + left + kPpuExtraLeftRight;
    PpuZbufType *dst = ppu->bgBuffers[sub].data + left + kPpuExtraLeftRight;
    if (clear_backdrop) {
      memcpy(dst, src, width * sizeof(uint16));
    } else {
      do {
        if (src[0] > dst[0])
          dst[0] = src[0];
      } while (src++, dst++, --width);
    }
  }
}

static void PpuDrawBackgrounds(Ppu *ppu, int y, bool sub) {
  // Top 4 bits contain the prio level, and bottom 4 bits the layer type.
  // SPRITE_PRIO_TO_PRIO can be used to convert from obj prio to this prio.
  //  15: BG3 tiles with priority 1 if bit 3 of $2105 is set
  //  14: Sprites with priority 3 (4 * sprite_prio + 2)
  //  12: BG1 tiles with priority 1
  //  11: BG2 tiles with priority 1
  //  10: Sprites with priority 2 (4 * sprite_prio + 2)
  //  8: BG1 tiles with priority 0
  //  7: BG2 tiles with priority 0
  //  6: Sprites with priority 1 (4 * sprite_prio + 2)
  //  3: BG3 tiles with priority 1 if bit 3 of $2105 is clear
  //  2: Sprites with priority 0 (4 * sprite_prio + 2)
  //  1: BG3 tiles with priority 0
  //  0: backdrop

  if (PPU_mode(ppu) == 1) {
    if (ppu->lineHasSprites)
      PpuDrawSprites(ppu, y, sub, true);

    bool mosaic_size = PPU_mosaicSize(ppu) > 1;
    if (mosaic_size && PPU_mosaicEnabled(ppu, 0))
      PpuDrawBackground_4bpp_mosaic(ppu, y, sub, 0, 0xc000, 0x8000);
    else
      PpuDrawBackground_4bpp(ppu, y, sub, 0, 0xc000, 0x8000);

    if (mosaic_size && PPU_mosaicEnabled(ppu, 1))
      PpuDrawBackground_4bpp_mosaic(ppu, y, sub, 1, 0xb100, 0x7100);
    else
      PpuDrawBackground_4bpp(ppu, y, sub, 1, 0xb100, 0x7100);

    uint bg3prio = PPU_bg3priority(ppu) ? 0xf200 : 0x3200;
    if (mosaic_size && PPU_mosaicEnabled(ppu, 2))
      PpuDrawBackground_2bpp_mosaic(ppu, y, sub, 2, bg3prio, 0x1200);
    else
      PpuDrawBackground_2bpp(ppu, y, sub, 2, bg3prio, 0x1200);
#ifdef PPU_MODE3
  } else if (PPU_mode(ppu) == 3) {
    // Mode 3, front to back: OBJ 3, BG1 high, OBJ 2, BG2 high, OBJ 1, BG1 low, OBJ 0, BG2
    // low (the OBJ levels are 14, 10, 6, 2; the layer in bits 8-11 as in mode 1).
    if (ppu->lineHasSprites)
      PpuDrawSprites(ppu, y, sub, true);
    PpuDrawBackground_8bpp(ppu, y, sub, 0, 0xc000, 0x4000);
    if (PPU_mosaicSize(ppu) > 1 && PPU_mosaicEnabled(ppu, 1))
      PpuDrawBackground_4bpp_mosaic(ppu, y, sub, 1, 0x8100, 0x1100);
    else
      PpuDrawBackground_4bpp(ppu, y, sub, 1, 0x8100, 0x1100);
#endif
  } else {
    // mode 7
    PpuDrawBackground_mode7(ppu, y, sub, 0x5000);
    if (ppu->lineHasSprites)
      PpuDrawSprites(ppu, y, sub, false);
  }
}

// Per-palette-entry caches of the 256 CGRAM colors, refreshed for each line from a
// shadow copy (CGRAM can change between lines through HDMA, and game code also writes it
// directly, so there's no single place to hook):
//   g_pal_final[i]   final pixel at the current brightness
//   g_pal_spread[i]  the color's channels in byte lanes, r | g << 8 | b << 16 (0..31 each),
//                    so color math can add/subtract all three channels at once.
// With these, a pixel without color math is a single table lookup.
static uint32 g_pal_final[256], g_pal_spread[256];
static uint16 g_pal_shadow[256];
static int g_pal_brightness = -1;
static uint32 g_pal_generation;  // bumped whenever any cached palette entry changes

// Color math on the backdrop is SMW's usual setup (the level background sits on the
// subscreen and is added where the main screen shows the backdrop). The main color is
// then always CGRAM entry 0, so the result depends only on the subscreen pixel: cache it
// per subscreen palette index. Entries are valid while g_mc_stamp[i] == g_mc_cur;
// g_mc_cur changes whenever anything else the result depends on changes.
static uint32 g_mc_value[256], g_mc_stamp[256];
static uint32 g_mc_cur = 1, g_mc_key = ~0u, g_mc_generation = ~0u;

static inline uint32 SpreadColor(uint32 color) {
  return (color & 0x1f) | (color & 0x3e0) << 3 | (color & 0x7c00) << 6;
}

static inline uint32 FinalColor(const uint8 *bright, uint32 color) {
  return PPU_MAKE_PIXEL(bright[color & 0x1f], bright[(color >> 5) & 0x1f], bright[(color >> 10) & 0x1f]);
}

_Static_assert(offsetof(Ppu, cgram) % 4 == 0, "UpdatePalette reads CGRAM as 32-bit words");

static void UpdatePalette(Ppu *ppu) {
  const uint8 *bright = ppu->brightnessMult;
  const uint16 *cgram = ppu->cgram;
  if (g_pal_brightness != ppu->lastBrightnessMult) {
    g_pal_brightness = ppu->lastBrightnessMult;
    g_pal_generation++;
    for (int i = 0; i < 256; i++) {
      g_pal_shadow[i] = cgram[i];
      g_pal_final[i] = FinalColor(bright, cgram[i]);
      g_pal_spread[i] = SpreadColor(cgram[i]);
    }
    return;
  }
  // Compare two entries at a time; usually nothing changed.
  const uint32 *cur = (const uint32 *)cgram;
  uint32 *shadow = (uint32 *)g_pal_shadow;
  for (int j = 0; j < 128; j++) {
    if (cur[j] != shadow[j]) {
      shadow[j] = cur[j];
      g_pal_generation++;
      for (int i = j * 2; i < j * 2 + 2; i++) {
        g_pal_final[i] = FinalColor(bright, cgram[i]);
        g_pal_spread[i] = SpreadColor(cgram[i]);
      }
    }
  }
}

// Color math for one span: pixels whose main-screen layer has math enabled are added
// to / subtracted from the subscreen pixel or the fixed color. ADD_SUB and SUBTRACT are
// constants in each expansion, so each of the four variants is a tight loop.
#define COMPOSE_MATH_SPAN(ADD_SUB, SUBTRACT) do { \
    do { \
      uint32 m = *main_p; \
      if (!((math_enabled_cur >> ((m >> 8) & 0xf)) & 1)) { \
        *dst = clip ? black : pal_final[m & 0xff]; \
        continue; \
      } \
      uint32 sub_index = ADD_SUB ? (*sub_p & 0xff) : 0; \
      bool backdrop = (m == 0x0500); \
      if (backdrop && g_mc_stamp[sub_index] == mc_cur) { \
        *dst = g_mc_value[sub_index]; \
        continue; \
      } \
      const uint8 *color_map = half_color_map; \
      uint32 a = pal_spread[m & 0xff] & main_mask, b; \
      if (ADD_SUB) { \
        if (sub_index != 0) \
          b = pal_spread[sub_index]; \
        else /* Don't halve if PPU_addSubscreen(ppu) && backdrop */ \
          b = fixed_lanes, color_map = bright; \
      } else { \
        b = fixed_lanes; \
      } \
      uint32 sum; \
      if (SUBTRACT) { \
        /* Per-lane max(a - b, 0): set bit 7 in each lane, subtract, and keep only the \
           lanes where bit 7 survived (no borrow). */ \
        uint32 d = (a | 0x808080) - b; \
        sum = d & (((d & 0x808080) >> 7) * 0x7f); \
      } else { \
        sum = a + b;  /* lanes stay <= 62: no carries between them */ \
      } \
      uint32 out = PPU_MAKE_PIXEL(color_map[sum & 0xff], color_map[(sum >> 8) & 0xff], color_map[sum >> 16]); \
      *dst = out; \
      if (backdrop) \
        g_mc_value[sub_index] = out, g_mc_stamp[sub_index] = mc_cur; \
    } while (dst++, main_p++, sub_p++, main_p != main_end); \
  } while (0)

static NOINLINE void PpuDrawWholeLine(Ppu *ppu, uint y) {
  if (PPU_forcedBlank(ppu)) {
    uint8 *dst = &ppu->renderBuffer[(y - 1) * ppu->renderPitch];
    size_t n = sizeof(uint32) * (256 + ppu->extraLeftRight * 2);
    memset(dst, 0, n);
    return;
  }

  // Default background is backdrop
  ClearBackdrop(&ppu->bgBuffers[0]);

  // Render main screen
  PpuDrawBackgrounds(ppu, y, false);
  PROF_MARK(kPpuProf_MainScreen);

  // Render also the subscreen?
  bool rendered_subscreen = false;
  if (PPU_preventMathMode(ppu) != 3 && PPU_addSubscreen(ppu) && PPU_mathEnabled(ppu)) {
    ClearBackdrop(&ppu->bgBuffers[1]);
    if (ppu->screenEnabled[1] != 0) {
      PpuDrawBackgrounds(ppu, y, true);
      rendered_subscreen = true;
    }
  }
  PROF_MARK(kPpuProf_SubScreen);

  // Color window affects the drawing mode in each region
  PpuWindows cwin;
  PpuWindows_Calc(&cwin, ppu, 5);
  static const uint8 kCwBitsMod[8] = {
    0x00, 0xff, 0xff, 0x00,
    0xff, 0x00, 0xff, 0x00,
  };
  uint32 cw_clip_math = ((cwin.bits & kCwBitsMod[PPU_clipMode(ppu)]) ^ kCwBitsMod[PPU_clipMode(ppu) + 4]) |
    ((cwin.bits & kCwBitsMod[PPU_preventMathMode(ppu)]) ^ kCwBitsMod[PPU_preventMathMode(ppu) + 4]) << 8;

  uint32 *dst = (uint32*)&ppu->renderBuffer[(y - 1) * ppu->renderPitch], *dst_org = dst;

  dst += (ppu->extraLeftRight - ppu->extraLeftCur);

  UpdatePalette(ppu);
  const uint32 *pal_final = g_pal_final, *pal_spread = g_pal_spread;
  const uint32 black = PPU_MAKE_PIXEL(ppu->brightnessMult[0], ppu->brightnessMult[0], ppu->brightnessMult[0]);

  uint32 windex = 0;
  do {
    uint32 left = cwin.edges[windex] + kPpuExtraLeftRight, right = cwin.edges[windex + 1] + kPpuExtraLeftRight;
    const PpuZbufType *main_p = ppu->bgBuffers[0].data + left, *main_end = ppu->bgBuffers[0].data + right;
    const PpuZbufType *sub_p = ppu->bgBuffers[1].data + left;
    // If clip is set, then zero out the rgb values from the main screen.
    bool clip = !(cw_clip_math & 1);
    uint32 math_enabled_cur = PPU_mathEnabled(ppu) & ((cw_clip_math & 0x100) ? -1 : 0);
    uint32 fixed_color = ppu->fixedColor;
    if (math_enabled_cur == 0 || fixed_color == 0 && !PPU_halfColor(ppu) && !rendered_subscreen) {
      // Math is disabled (or has no effect), so can avoid the per-pixel maths check
      if (clip) {
        do *dst = black; while (dst++, ++main_p != main_end);
      } else {
        do *dst = pal_final[*main_p & 0xff]; while (dst++, ++main_p != main_end);
      }
    } else {
      const uint8 *bright = ppu->brightnessMult;
      const uint8 *half_color_map = PPU_halfColor(ppu) ? ppu->brightnessMultHalf : bright;
      uint32 main_mask = clip ? 0 : 0x1f1f1f;
      uint32 fixed_lanes = SpreadColor(fixed_color);
      // Everything besides the subscreen index that a backdrop result depends on:
      // fixed color, clip, math mode bits (add/subtract/half, add-subscreen), and the
      // palette + brightness (through g_pal_generation).
      uint32 key = (fixed_color & 0x7fff) | clip << 15 | (ppu->cgadsub & 0xc0) << 16 | (ppu->cgwsel & 2) << 24;
      if (key != g_mc_key || g_pal_generation != g_mc_generation) {
        g_mc_key = key, g_mc_generation = g_pal_generation;
        g_mc_cur++;
      }
      const uint32 mc_cur = g_mc_cur;
      if (PPU_addSubscreen(ppu)) {
        if (PPU_subtractColor(ppu)) COMPOSE_MATH_SPAN(1, 1); else COMPOSE_MATH_SPAN(1, 0);
      } else {
        if (PPU_subtractColor(ppu)) COMPOSE_MATH_SPAN(0, 1); else COMPOSE_MATH_SPAN(0, 0);
      }
    }
  } while (cw_clip_math >>= 1, ++windex < cwin.nr);

}

static const uint8 kSpriteSizes[8][2] = {
  {8, 16}, {8, 32}, {8, 64}, {16, 32},
  {16, 64}, {32, 64}, {16, 32}, {16, 32}
};

// Which of the 128 sprites touch each of the 256 possible lines: bit (i & 31) of
// word (i >> 5) is set if sprite i covers that line. Built once per frame, so that each
// line only visits its own sprites instead of scanning all 128 OAM entries (upstream's
// way, which costs a few ms per frame on an Old 3DS).
static uint32 g_line_sprites[256][4];

static void BuildSpriteLineMasks(Ppu *ppu) {
  memset(g_line_sprites, 0, sizeof(g_line_sprites));
  for (int i = 0; i < 128; i++) {
    uint index = i * 2;
    uint8_t y = ppu->oam[index] >> 8;
    int spriteSize = kSpriteSizes[PPU_objSize(ppu)][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    int spriteHeight = PPU_objInterlace(ppu) ? spriteSize / 2 : spriteSize;
    for (int r = 0; r < spriteHeight; r++)
      g_line_sprites[(uint8)(y + r)][i >> 5] |= 1u << (i & 31);
  }
}

static bool ppu_evaluateSprites(Ppu* ppu, int line) {
  // Same results as upstream: sprites are visited in the same order (starting at
  // `index`, wrapping around), but only those whose y-range covers this line.
  uint8_t index = PPU_objPriority(ppu) ? (ppu->oamaddl & 0xfe) : 0;
  int spritesFound = 0;
  int tilesFound = 0;
  const uint32 *masks = g_line_sprites[(uint8)line];
  // Visit sprites start..127, then 0..start-1: the start word from bit `start & 31` up,
  // the other three words whole, then the start word again below bit `start & 31`.
  uint start = index >> 1, w0 = start >> 5, b0 = start & 31;
  for (uint k = 0; k < 5; k++) {
    uint w = (w0 + k) & 3;
    uint32 bits = masks[w];
    if (k == 0)
      bits &= ~0u << b0;
    else if (k == 4)
      bits &= (1u << b0) - 1;  // b0 == 0: nothing left
  for (; bits; bits &= bits - 1) {
    index = (w * 32 + __builtin_ctz(bits)) * 2;
    uint8_t y = ppu->oam[index] >> 8;
    uint8_t row = line - y;
    int spriteSize = kSpriteSizes[PPU_objSize(ppu)][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    {
      // in y-range, get the x location, using the high bit as well
      int x = ppu->oam[index] & 0xff;
      x |= ((ppu->highOam[index >> 3] >> (index & 7)) & 1) << 8;
      if(x > 255) x -= 512;
      // if in x-range
      if(x > -spriteSize) {
        // break if we found 32 sprites already
        spritesFound++;
        if(spritesFound > 32) {
          ppu->rangeOver = true;
          goto done;
        }
        // update row according to obj-interlace
        if(PPU_objInterlace(ppu)) row = row * 2 + (ppu->evenFrame ? 0 : 1);
        // get some data for the sprite and y-flip row if needed
        int oam1 = ppu->oam[index + 1];
        int tile = oam1 & 0xff;
        int objAdr = (oam1 & 0x100) ? PPU_objTileAdr2(ppu) : PPU_objTileAdr1(ppu);
        int palette = (oam1 & 0xe00) >> 9;
        bool hFlipped = oam1 & 0x4000;
        if(oam1 & 0x8000) row = spriteSize - 1 - row;
        // fetch all tiles in x-range
        int paletteBase = 0x80 + 16 * ((oam1 & 0xe00) >> 9);
        int prio = SPRITE_PRIO_TO_PRIO((oam1 & 0x3000) >> 12, (oam1 & 0x800) == 0);
        PpuZbufType z = paletteBase + (prio << 8);

        for(int col = 0; col < spriteSize; col += 8) {
          if(col + x > -8 && col + x < 256) {
            // break if we found 34 8*1 slivers already
            tilesFound++;
            if(tilesFound > 34) {
              ppu->timeOver = true;
              break;
            }
            // figure out which tile this uses, looping within 16x16 pages, and get it's data
            int usedCol = oam1 & 0x4000 ? spriteSize - 1 - col : col;
            int usedTile = ((((oam1 & 0xff) >> 4) + (row >> 3)) << 4) | (((oam1 & 0xf) + (usedCol >> 3)) & 0xf);
            const uint16 *addr = &ppu->vram[(objAdr + usedTile * 16 + (row & 0x7)) & 0x7fff];
            // go over each pixel
            int px_left = IntMax(-(col + x + kPpuExtraLeftRight), 0);
            int px_right = IntMin(256 + kPpuExtraLeftRight - (col + x), 8);
            uint32 n = DecodeRow4(addr, (oam1 & 0x4000) != 0) >> (4 * px_left);
            PpuZbufType *dst = ppu->objBuffer.data + col + x + px_left + kPpuExtraLeftRight;

            for (int px = px_left; n && px < px_right; px++, dst++, n >>= 4) {
              uint32 pixel = n & 15;
              // draw it in the buffer if there is a pixel here, and the buffer there is still empty
              if (pixel != 0 && (dst[0] & 0xff) == 0)
                dst[0] = z + pixel;
            }

          }
        }
        if(tilesFound > 34) goto done; // break out of sprite-loop if max tiles found
      }
    }
  }
  }
done:
  return tilesFound != 0;
}

static void RenderLine(Ppu *ppu, int line) {
  // Cache the brightness computation
  if (PPU_brightness(ppu) != ppu->lastBrightnessMult) {
    uint8_t ppu_brightness = PPU_brightness(ppu);
    ppu->lastBrightnessMult = ppu_brightness;
    for (int i = 0; i < 32; i++)
      ppu->brightnessMultHalf[i * 2] = ppu->brightnessMultHalf[i * 2 + 1] = ppu->brightnessMult[i] =
      ((i << 3) | (i >> 2)) * ppu_brightness / 15;
    // Store 31 extra entries to remove the need for clamping to 31.
    memset(&ppu->brightnessMult[32], ppu->brightnessMult[31], 31);
  }

  InitNibbleTables();

  // evaluate sprites
  PROF_BEGIN();
  if (line == 1)
    BuildSpriteLineMasks(ppu);
  ClearBackdrop(&ppu->objBuffer);
  ppu->lineHasSprites = !PPU_forcedBlank(ppu) && ppu_evaluateSprites(ppu, line - 1);
  PROF_MARK(kPpuProf_Sprites);

  PpuDrawWholeLine(ppu, line);
  PROF_MARK(kPpuProf_Compose);
}

// ---------------------------------------------------------------------------
// Capture mode: record each line's PPU registers instead of drawing, and decide at the
// end of the frame how to draw it (GPU, or this CPU renderer via a replay).

bool g_ppu_fast_capture;
static PpuCapturedFrame g_frame;
extern uint32 g_ppu_cgram_writes;  // in ppu.c
static uint32 g_cgram_writes_seen;

_Static_assert(offsetof(Ppu, cgwsel) + 1 - offsetof(Ppu, inidisp) == PPU_SAVESTATE_REGS_SIZE,
               "the register block must be contiguous");

void PpuFast_RunLine(Ppu *ppu, int line) {
  if (!g_ppu_fast_capture) {
    RenderLine(ppu, line);
    return;
  }
  PpuCapturedFrame *f = &g_frame;
  PpuLineState *ls = &f->lines[line];
  memcpy(ls->regs, &ppu->inidisp, PPU_SAVESTATE_REGS_SIZE);
  // CGRAM can change between lines (HDMA). Keep a snapshot per distinct state.
  if (line == 1) {
    f->num_cgram = 1;
    memcpy(f->cgram[0], ppu->cgram, sizeof(f->cgram[0]));
    f->first_line = 1;
  } else if (g_ppu_cgram_writes != g_cgram_writes_seen &&
             memcmp(f->cgram[f->num_cgram - 1], ppu->cgram, sizeof(f->cgram[0])) != 0 &&
             f->num_cgram < kPpuMaxCgramSnapshots) {
    // Only compared when something wrote CGRAM through the PPU port (HDMA does).
    memcpy(f->cgram[f->num_cgram++], ppu->cgram, sizeof(f->cgram[0]));
  }
  g_cgram_writes_seen = g_ppu_cgram_writes;
  ls->cgram_index = f->num_cgram - 1;
  f->last_line = line;
}

const PpuCapturedFrame *PpuFast_GetCapturedFrame(void) {
  return &g_frame;
}

void PpuFast_LoadLineState(Ppu *ppu, const PpuCapturedFrame *f, int line) {
  memcpy(&ppu->inidisp, f->lines[line].regs, PPU_SAVESTATE_REGS_SIZE);
  memcpy(ppu->cgram, f->cgram[f->lines[line].cgram_index], sizeof(ppu->cgram));
}

void PpuFast_SaveState(Ppu *ppu, PpuSavedState *st) {
  memcpy(st->regs, &ppu->inidisp, PPU_SAVESTATE_REGS_SIZE);
  memcpy(st->cgram, ppu->cgram, sizeof(st->cgram));
}

void PpuFast_RestoreState(Ppu *ppu, const PpuSavedState *st) {
  memcpy(&ppu->inidisp, st->regs, PPU_SAVESTATE_REGS_SIZE);
  memcpy(ppu->cgram, st->cgram, sizeof(st->cgram));
}

void PpuFast_RenderCapturedFrame(Ppu *ppu) {
  const PpuCapturedFrame *f = &g_frame;
  PpuSavedState saved;
  PpuFast_SaveState(ppu, &saved);
  for (int line = f->first_line; line <= f->last_line; line++) {
    PpuFast_LoadLineState(ppu, f, line);
    RenderLine(ppu, line);
  }
  PpuFast_RestoreState(ppu, &saved);
}
