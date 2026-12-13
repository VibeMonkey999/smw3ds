// GPU PPU renderer for the 3DS.
//
// The CPU PPU decodes and combines every pixel of every layer each frame, which an Old
// 3DS can't do in 16 ms. Here the CPU only keeps textures up to date and describes the
// frame; the GPU draws it:
//
//  - Each background layer's whole tilemap lives in two textures (tiles with priority 0
//    and 1), decoded once and then updated only where tiles, tile graphics or palettes
//    changed (found by diffing VRAM and CGRAM against copies from the previous frame;
//    only the VRAM blocks the game wrote, see PPU_VRAM_DIRTY in src/snes/ppu.h).
//    The textures are written directly in the GPU's tiled layout: one SNES 8x8 tile is
//    exactly one GPU 8x8 block.
//  - The frame is split into bands of lines with identical PPU registers (the status bar
//    and the playfield, or one band per line for wavy effects). Each band draws each
//    layer as one quad, scrolled through the texture coordinates (textures wrap).
//  - Sprites are drawn as quads from a tile atlas into an OBJ texture, in OAM order so the
//    first sprite wins like on the SNES; the alpha channel stores the sprite's priority
//    (and whether color math applies to it). The OBJ texture is then drawn into the
//    layer stack once per priority with an alpha test.
//  - Layers are drawn back to front in SNES priority order. Color math uses the stencil
//    buffer: bit 0 = "the main-screen pixel has color math enabled", bit 1 = "the
//    subscreen has a layer pixel there" (vs. backdrop). The subscreen is drawn to its own
//    texture and blended on top where the stencil says so.
//  - Brightness is applied per band at the end.
//
//  - Colors that change mid-frame (a ROM hack's status bar with its own colors, set by its
//    IRQ): two sets of BG colors per frame, the layers of the other set's bands drawn from
//    their own textures (LayerSlot.alt), decoded with that set's colors.
// Anything not handled (mode 7, windows, mosaic, more palette changes mid-frame, ...) makes
// GpuPpu_Prepare return false, and the frame is drawn by the CPU renderer instead.
// Colors can differ from the CPU renderer by rounding (8-bit vs 5-bit math).
#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef GPU_PPU_COMPARE
#include <sys/stat.h>
#endif

#include "types.h"
#include "snes/ppu.h"
#include "ppu_fast.h"
#include "gpu_3ds.h"
#include "gpu_ppu.h"
#include "stereo_3ds.h"
#include "smw_wide.h"
#include "settings_3ds.h"

#ifdef PPU_FAST_PROFILE
static uint64_t g_gprof_t;
#define GPROF_BEGIN() (g_gprof_t = PpuFast_ProfileClock())
#define GPROF_MARK(stage) do { uint64_t t_ = PpuFast_ProfileClock(); \
    g_ppu_fast_profile[stage] += t_ - g_gprof_t; g_gprof_t = t_; } while (0)
// Sub-stages ("of which"), timed separately from the stage they're part of.
static uint64_t g_gprof_sub_t;
#define GPROF_SUB_BEGIN() (g_gprof_sub_t = PpuFast_ProfileClock())
#define GPROF_SUB_MARK(stage) do { uint64_t t_ = PpuFast_ProfileClock(); \
    g_ppu_fast_profile[stage] += t_ - g_gprof_sub_t; g_gprof_sub_t = t_; } while (0)
#else
#define GPROF_BEGIN()
#define GPROF_MARK(stage)
#define GPROF_SUB_BEGIN()
#define GPROF_SUB_MARK(stage)
#endif

enum {
  kScreenW = 256,
  kScreenH = 224,
  kMaxH = 240,  // the picture's height at most (the tall view, smw_wide.h): sizes per-row arrays
  kTargetSize = 256,
  kWideTargetW = 512,  // the main, sub and OBJ targets' width in the widescreen display mode
  kMaxSlots = 8,
  kAtlasSize = 512,  // OBJ tile atlas: 64x64 tiles of 8x8
  kAtlasTiles = 64,
  kAtlasSlots = 4096,
};

// GPU textures store rows bottom-up: texture row 0 is v = 0, the bottom of the image as
// we draw it. SNES row r of a texture of height h therefore lives in GPU row h - 1 - r.
// (Same convention as the CPU-path frame texture, whose top row is at v = 1.)

#define kTexFlipRows 0

// Offset of pixel (x, y) inside an 8x8 GPU block (Z-order), y counted in GPU rows.
static uint8 g_morton[64];

static void InitMorton(void) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++)
      g_morton[y * 8 + x] = (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 |
                            (x & 4) << 2 | (y & 4) << 3;
}

// Start of the 8x8 block for SNES tile (tx, ty) in a texture of w_tiles x h_tiles.
// Widescreen (smw_wide.h; docs/ARCHITECTURE.md, "Widescreen"). The frame's picture is g_vw
// pixels wide: the SNES's 256 (the window) with g_vl more to its left and the rest to its
// right. Everything below works in picture coordinates (x = window x + g_vl): the window
// positions, sprite x and layer scrolls are converted where they are read (CalcWindows,
// BuildSprites, FillBand), so with a 256 pixel picture (g_vl 0) nothing differs.
// The targets are g_tw wide: 256, or kWideTargetW in the widescreen display mode
// (GpuPpu_SetWideTargets), where both eyes share one set of them (VRAM).
static int g_vw = kScreenW, g_vl;
// The same vertically (the tall view, docs/ARCHITECTURE.md "Tall view"): the picture is g_vh
// rows (224, or 240), the window's 224 lines with g_vt more above them. Picture row p shows
// window line p - g_vt (rows outside the window: the state of its first or last line), so
// the vertical scrolls are converted where they are read (FillBand: vscroll = the
// register - g_vt), sprite y in BuildSprites. Except the status bar: its layer 3 is at
// picture rows 0 .. g_hud_end - 1 as on the SNES (window line p, Band.l3_off 0), and below
// it, where p - g_vt is still a status bar line, layer 3 is the one after the IRQ
// continued up (Band.line3 g_hud_end + 1).
static int g_vh = kScreenH, g_vt;
static int g_hud_end;  // the tall view's status bar rows (0: none)
#ifdef SMW_WIDESCREEN
_Static_assert((int)kWideViewH <= (int)kMaxH, "the tall picture fits the per-row arrays");
#endif
static int g_tw = kTargetSize;

static inline int IntClamp(int v, int lo, int hi) {
  return v < lo ? lo : v > hi ? hi : v;
}
// Floor division (picture rows above the window are negative window rows).
static inline int FloorDiv(int a, int n) {
  return a >= 0 ? a / n : -((n - 1 - a) / n);
}

static inline uint16 *TexBlock(C3D_Tex *tex, int w_tiles, int h_tiles, int tx, int ty) {
  return (uint16 *)tex->data + ((kTexFlipRows ? h_tiles - 1 - ty : ty) * w_tiles + tx) * 64;
}


// ---------------------------------------------------------------------------
// Change tracking: frame numbers at which VRAM blocks and palette groups last changed.

static uint32 g_frame_no = 1;
static uint16 g_vram_shadow[0x8000];
static uint32 g_vram_mod[0x8000 / 8];  // per 8-word block (one 2bpp tile / half a 4bpp)
// A set of colors (the frame's, and a second one for bands with other colors mid-frame:
// g_pal_ctx[1], used by layer slots with alt set).
typedef struct PalCtx {
  uint16 cgram_shadow[256];
  uint32 pal_mod[64];           // per group of 4 colors
  // The same per BG palette, without its color 0 (transparent in tiles, and color 0 of
  // palette 0 is the backdrop, which effects like the disco-ball room's light change):
  // palettes of 16 colors (4-bit tiles) and of 4 (2-bit tiles).
  uint32 pal16_mod[16], pal4_mod[64];
  uint16 pal5551[256];          // CGRAM as GPU colors (alpha set)
  // The same with each palette's color 0 transparent (0), for decoding tiles without a test
  // per pixel: 4-bit tiles (palettes of 16 colors) and 2-bit ones (palettes of 4, BG3).
  // 32 bits each, so a lookup is one load with a scaled index.
  uint32 pal4_z[256], pal2_z[32];
  bool valid;
} PalCtx;
static PalCtx g_pal_ctx[2];
#define g_pal_mod (g_pal_ctx[0].pal_mod)
#define g_pal5551 (g_pal_ctx[0].pal5551)
#define g_pal4_z (g_pal_ctx[0].pal4_z)
static bool g_shadows_valid;

// Blocks that changed in the latest diff (frame g_changed_frame); -1 count = too many.
static uint16 g_changed[512];
static int g_num_changed;
static uint32 g_changed_frame;

// Block b (8 words) against the copy; on a change, the copy, its frame stamp and the list.
static inline void DiffBlock(const uint32 *vram, int b) {
  const uint32 *cur = vram + b * 4;
  uint32 *shadow = (uint32 *)g_vram_shadow + b * 4;
  if (cur[0] != shadow[0] || cur[1] != shadow[1] || cur[2] != shadow[2] || cur[3] != shadow[3] ||
      !g_shadows_valid) {
    memcpy(shadow, cur, 16);
    g_vram_mod[b] = g_frame_no;
    if (g_num_changed >= 0 && g_num_changed < (int)countof(g_changed))
      g_changed[g_num_changed++] = b;
    else
      g_num_changed = -1;
  }
}

#if defined(PPU_VRAM_DIRTY) && defined(GPU_PPU_COMPARE)
// COMPARE=1 builds: blocks that changed though no write marked them (a VRAM write path
// without a PpuVramDirty call), each logged to compare/dirty_missed.txt.
static void CheckUnmarkedVramWrites(const uint32 *vram) {
  for (int b = 0; b < 0x8000 / 8; b++) {
    if (memcmp(vram + b * 4, (uint32 *)g_vram_shadow + b * 4, 16) == 0)
      continue;
    mkdir("compare", 0755);
    FILE *f = fopen("compare/dirty_missed.txt", "a");
    if (f) {
      fprintf(f, "GPU frame %u: VRAM block 0x%03X (word 0x%04X) changed unmarked\n",
              (unsigned)g_frame_no, b, b * 8);
      fclose(f);
    }
    DiffBlock(vram, b);
  }
}
#endif

static void DiffCgram(PalCtx *pc, const uint16 *cgram) {
  for (int i = 0; i < 256; i++) {
    uint16 c = cgram[i];
    if (c != pc->cgram_shadow[i] || !pc->valid) {
      pc->cgram_shadow[i] = c;
      pc->pal_mod[i >> 2] = g_frame_no;
      if (i & 15)
        pc->pal16_mod[i >> 4] = g_frame_no;
      if (i & 3)
        pc->pal4_mod[i >> 2] = g_frame_no;
      pc->pal5551[i] = (c & 0x1f) << 11 | (c >> 5 & 0x1f) << 6 | (c >> 10 & 0x1f) << 1 | 1;
      pc->pal4_z[i] = (i & 15) ? pc->pal5551[i] : 0;
      if (i < 32)
        pc->pal2_z[i] = (i & 3) ? pc->pal5551[i] : 0;
    }
  }
  pc->valid = true;
}

// cgram: the frame's colors; alt: the second set's (NULL: none this frame).
static void DiffVramAndCgram(const Ppu *ppu, const uint16 *cgram, const uint16 *alt) {
  _Static_assert(offsetof(Ppu, vram) % 4 == 0, "VRAM is compared as 32-bit words");
  const uint32 *vram = (const uint32 *)ppu->vram;
  g_num_changed = g_shadows_valid ? 0 : -1;
#ifdef PPU_VRAM_DIRTY
  // Only the blocks written since the last diff (src/snes/ppu.h), unless VRAM was
  // replaced as a whole. Comparing all 64 KB took ~1.7 ms a frame on an Old 3DS.
  if (g_shadows_valid && !g_ppu_vram_dirty_all) {
    for (int w = 0; w < (int)countof(g_ppu_vram_dirty); w++) {
      uint32 bits = g_ppu_vram_dirty[w];
      if (!bits)
        continue;
      g_ppu_vram_dirty[w] = 0;
      do {
        DiffBlock(vram, w * 32 + __builtin_ctz(bits));
        bits &= bits - 1;
      } while (bits);
    }
#ifdef GPU_PPU_COMPARE
    CheckUnmarkedVramWrites(vram);
#endif
  } else {
    g_ppu_vram_dirty_all = false;
    memset(g_ppu_vram_dirty, 0, sizeof(g_ppu_vram_dirty));
    for (int b = 0; b < 0x8000 / 8; b++)
      DiffBlock(vram, b);
  }
#else
  for (int b = 0; b < 0x8000 / 8; b++)
    DiffBlock(vram, b);
#endif
  g_changed_frame = g_frame_no;
  DiffCgram(&g_pal_ctx[0], cgram);
  if (alt)
    DiffCgram(&g_pal_ctx[1], alt);
  g_shadows_valid = true;
}

// ---------------------------------------------------------------------------
// Background layer textures

// Tile content flags (LayerSlot.content): bits 0/1 = pixels in the priority 0/1 texture,
// kTileValid = decoded at least once since the slot was (re)used, kTileStale = its
// graphics, palette or tilemap entry changed since: decoded again only once it's on
// screen (FillVisible), so animated tiles off screen cost nothing.
enum { kTileValid = 0x80, kTileStale = 0x40 };

typedef struct LayerSlot {
  bool allocated;
  uint32 key;          // tilemap address, size, tile data address, bpp, alt
  bool alt;            // decoded with the second set of colors (g_pal_ctx[1])
  uint32 last_used;    // frame number
  int w_tiles, h_tiles;
  int tilemap_adr, tile_adr, bpp;
  C3D_Tex tex[2];      // priority 0 / 1, RGBA5551
  uint16 *entry;       // tilemap entry each tile was decoded from
  uint32 updated;      // frame of the last update (0 = never: decode everything)
  uint8 *content;      // per tile: bit p = has pixels in the priority-p texture,
                       // kTileValid = decoded at least once since the slot was (re)used
  int pending;         // tiles not decoded yet (filled in over a few frames)
  int stale;           // tiles with kTileStale set
  // Per tile row, bit tx: tile (tx, ty) needs decoding (not decoded yet, or stale), so
  // FillVisible finds them without looking at every tile on screen each frame.
  uint64_t *todo;
  // How many decoded tiles use each tile number / palette (by their entry): a change to
  // graphics or colors no tile of this layer uses needs no look at its tilemap. And the
  // tile rows where each was decoded since the slot was (re)used (bit ty; may include
  // rows that don't have it any more): only those rows are looked at.
  uint16 *tile_uses;   // [1024]
  uint16 pal_uses[8];
  uint64_t *tile_rows; // [1024]
  uint64_t pal_rows[8];
  int cursor;          // where the background fill continues
  int pixels[2];       // number of tiles with pixels, per priority texture
} LayerSlot;

static LayerSlot g_slots[kMaxSlots];

static uint32 LayerKey(int tilemap_adr, bool wider, bool higher, int tile_adr, int bpp, bool alt) {
  return tilemap_adr | wider | higher << 1 | (uint32)tile_adr << 16 | (bpp == 4) << 2 | alt << 3;
}

static LayerSlot *FindSlot(uint32 key) {
  for (int i = 0; i < kMaxSlots; i++)
    if (g_slots[i].allocated && g_slots[i].key == key)
      return &g_slots[i];
  return NULL;
}

static void FreeSlotMemory(LayerSlot *s) {
  if (!s->allocated)
    return;
  C3D_TexDelete(&s->tex[0]);
  C3D_TexDelete(&s->tex[1]);
  free(s->entry);
  free(s->content);
  free(s->todo);
  free(s->tile_uses);
  free(s->tile_rows);
  s->allocated = false;
}


// Textures the CPU writes (layer tiles, sprite atlas) must live in linear memory: on real
// hardware the CPU may not write VRAM (data abort, "Permission - Section", at the first
// GPU frame; Azahar allows it). VRAM would need a staging buffer + GX_TextureCopy.
static bool TexInitCpuWritten(C3D_Tex *tex, int w, int h, GPU_TEXCOLOR fmt) {
  return C3D_TexInit(tex, w, h, fmt);
}


static LayerSlot *GetSlot(int tilemap_adr, bool wider, bool higher, int tile_adr, int bpp, bool alt) {
  uint32 key = LayerKey(tilemap_adr, wider, higher, tile_adr, bpp, alt);
  LayerSlot *s = FindSlot(key);
  if (s) {
    s->last_used = g_frame_no;
    return s;
  }
  // Reuse the least recently used slot (not one used this frame).
  LayerSlot *victim = NULL;
  for (int i = 0; i < kMaxSlots; i++) {
    LayerSlot *c = &g_slots[i];
    if (c->allocated && c->last_used == g_frame_no)
      continue;
    if (!victim || !c->allocated || (victim->allocated && c->last_used < victim->last_used))
      victim = c;
  }
  if (!victim)
    return NULL;
  int w = wider ? 64 : 32, h = higher ? 64 : 32;
  if (victim->allocated && (victim->w_tiles != w || victim->h_tiles != h))
    FreeSlotMemory(victim);
  if (!victim->allocated) {
    // The CPU writes tiles into these (only while the GPU is idle, see WriteTextures).
    if (!TexInitCpuWritten(&victim->tex[0], w * 8, h * 8, GPU_RGBA5551))
      return NULL;
    if (!TexInitCpuWritten(&victim->tex[1], w * 8, h * 8, GPU_RGBA5551)) {
      C3D_TexDelete(&victim->tex[0]);
      return NULL;
    }
    for (int p = 0; p < 2; p++) {
      C3D_TexSetFilter(&victim->tex[p], GPU_NEAREST, GPU_NEAREST);
      C3D_TexSetWrap(&victim->tex[p], GPU_REPEAT, GPU_REPEAT);
    }
    victim->entry = malloc(w * h * sizeof(uint16));
    victim->content = malloc(w * h);
    victim->todo = malloc(h * sizeof(uint64_t));
    victim->tile_uses = malloc(1024 * sizeof(uint16));
    victim->tile_rows = malloc(1024 * sizeof(uint64_t));
    victim->allocated = true;
  }
  victim->key = key;
  victim->w_tiles = w, victim->h_tiles = h;
  victim->tilemap_adr = tilemap_adr, victim->tile_adr = tile_adr, victim->bpp = bpp;
  victim->alt = alt;
  victim->last_used = g_frame_no;
  // Nothing decoded yet. Visible tiles are decoded right away, the rest a few hundred
  // per frame (decoding a whole 64x64 tilemap at once took ~50 ms on an Old 3DS).
  victim->updated = g_frame_no - 1;
  memset(victim->content, 0, w * h);
  for (int y = 0; y < h; y++)
    victim->todo[y] = w == 64 ? ~0ull : (1ull << w) - 1;
  memset(victim->tile_uses, 0, 1024 * sizeof(uint16));
  memset(victim->pal_uses, 0, sizeof(victim->pal_uses));
  memset(victim->tile_rows, 0, 1024 * sizeof(uint64_t));
  memset(victim->pal_rows, 0, sizeof(victim->pal_rows));
  victim->pixels[0] = victim->pixels[1] = 0;
  victim->pending = w * h;
  victim->stale = 0;
  victim->cursor = 0;
  return victim;
}

// Same nibble tables as ppu_fast.c: spread a bitplane byte into the low bit of 8 nibbles.
static uint32 g_nib[256], g_nib_rev[256];

static void InitNibbleTables(void) {
  for (int v = 0; v < 256; v++) {
    uint32 a = 0, b = 0;
    for (int k = 0; k < 8; k++)
      if (v & (1 << k))
        a |= 1u << (4 * k), b |= 1u << (4 * (7 - k));
    g_nib[v] = a, g_nib_rev[v] = b;
  }
}

// Eight 4-bit pixels of one tile row, leftmost in the low nibble. `low_bit_first` is the
// SNES horizontal flip (pixel 0 from bit 0 instead of bit 7).
static inline uint32 DecodeRow(const uint16 *vram, int addr, int bpp, bool low_bit_first) {
  const uint32 *t = low_bit_first ? g_nib : g_nib_rev;
  uint32 p01 = vram[addr & 0x7fff];
  uint32 n = t[p01 & 0xff] | t[p01 >> 8] << 1;
  if (bpp == 4) {
    uint32 p23 = vram[(addr + 8) & 0x7fff];
    n |= t[p23 & 0xff] << 2 | t[p23 >> 8] << 3;
  }
  return n;
}

// Two neighbouring pixels (the low two nibbles of n) as two texels: the left one in the
// low half. lp: the palette, color 0 = 0.
static inline uint32 PixelPair(const uint32 *lp, uint32 n) {
  return lp[n & 15] | lp[n >> 4 & 15] << 16;
}

#if kTexFlipRows
#error "DecodeTile assumes SNES row y = block row y"
#endif
// One tile into an 8x8 GPU block (Z-order), two rows at a time: in Z-order, texels
// (x, y), (x+1, y), (x, y+1), (x+1, y+1) for even x and y are 4 in a row, so each pair of
// pixels is one 32-bit store (a table lookup and a 16-bit store per pixel cost more).
// Returns nonzero if any pixel isn't color 0.
static inline __attribute__((always_inline)) uint32 DecodeTile(uint32 blk[32], const uint16 *vram,
    int base, int bpp, bool hflip, bool vflip, const uint32 *lp) {
  static const uint8 kRowPair[4] = { 0, 4, 16, 20 };  // Z-order of (0, 2k), in pairs
  uint32 any = 0;
  for (int k = 0; k < 4; k++) {
    int y = 2 * k;
    uint32 n0 = DecodeRow(vram, base + (vflip ? 7 - y : y), bpp, hflip);
    uint32 n1 = DecodeRow(vram, base + (vflip ? 6 - y : y + 1), bpp, hflip);
    any |= n0 | n1;
    uint32 *q = blk + kRowPair[k];
    q[0] = PixelPair(lp, n0), q[1] = PixelPair(lp, n1);
    q[2] = PixelPair(lp, n0 >> 8), q[3] = PixelPair(lp, n1 >> 8);
    q[8] = PixelPair(lp, n0 >> 16), q[9] = PixelPair(lp, n1 >> 16);
    q[10] = PixelPair(lp, n0 >> 24), q[11] = PixelPair(lp, n1 >> 24);
  }
  return any;
}

static int g_tiles_decoded;  // statistics

// Texture blocks written this frame must leave the CPU cache before the GPU reads them.
// For a few blocks, one cache-store system call each is cheapest; for many, flushing
// whole textures is (and a system call per block got very slow).
enum { kMaxStoredBlocks = 4096, kMaxTouched = 2 * 8 + 1 };
static const void *g_stored[kMaxStoredBlocks];  // flushed as merged runs, see FlushStoredBlocks
static int g_num_stored;
static bool g_store_overflow;

// Textures written this frame; stored whole only after a whole-texture decode or more
// than kMaxStoredBlocks blocks.
static const C3D_Tex *g_touched[kMaxTouched];
static int g_num_touched;

static inline void StoreBlock(const C3D_Tex *tex, const void *block) {
  int i = 0;
  while (i < g_num_touched && g_touched[i] != tex)
    i++;
  if (i == g_num_touched && g_num_touched < kMaxTouched)
    g_touched[g_num_touched++] = tex;
  if (g_num_stored < kMaxStoredBlocks)
    g_stored[g_num_stored++] = block;
  else
    g_store_overflow = true;
}

// Called once per frame after all texture writes.
static void FlushStoredBlocks(void);
static C3D_Tex g_atlas;  // sprite tile atlas (see BuildSprites)

// Tiles decoded in the current WriteTextures call, by tile data address, depth and
// tilemap entry without the priority bit (direct-mapped): backgrounds repeat a few tiles
// all over, so most can be copied from the block written for the first one instead of
// decoded. Valid only during one call (g_decoded_gen): VRAM and CGRAM don't change during
// it, and a block written in it isn't written again (a tile is decoded at most once per
// call, and its block in the other priority's texture is a different one).
enum { kDecodedCacheSize = 256 };
static struct {
  uint32 key, gen;
  const uint32 *blk;  // the texture block written for it (NULL: no pixels)
} g_decoded[kDecodedCacheSize];
static uint32 g_decoded_gen;

static void DecodeBgTile(LayerSlot *s, const Ppu *ppu, int tx, int ty, uint16 entry, bool store) {
  int prio = entry >> 13 & 1;
  uint8 *c = &s->content[ty * s->w_tiles + tx];
  // Built on the stack, then written with one 128-byte copy: stores scattered straight
  // into the texture are slow on hardware (each one goes to memory on its own).
  uint32 blk64[32];
  const uint32 *src = blk64;
  const PalCtx *pc = &g_pal_ctx[s->alt];
  uint32 key = (entry & 0xdfff) | (s->bpp == 4) << 13 | (uint32)s->tile_adr << 16 | (uint32)s->alt << 31;
  uint32 h = (key * 0x9e3779b1u) >> 24;
  bool hit = g_decoded[h].gen == g_decoded_gen && g_decoded[h].key == key;
  uint32 any;
  if (hit) {
    any = g_decoded[h].blk != NULL;
    if (any)
      src = g_decoded[h].blk;
    else
      memset(blk64, 0, sizeof(blk64));
  } else {
    int words = s->bpp == 4 ? 16 : 8;
    int pal = (entry >> 10 & 7) * (s->bpp == 4 ? 16 : 4);
    int base = s->tile_adr + (entry & 0x3ff) * words;
    bool hflip = entry & 0x4000, vflip = entry & 0x8000;
    any = s->bpp == 4 ? DecodeTile(blk64, ppu->vram, base, 4, hflip, vflip, &pc->pal4_z[pal])
                      : DecodeTile(blk64, ppu->vram, base, 2, hflip, vflip, &pc->pal2_z[pal]);
    g_decoded[h].key = key, g_decoded[h].gen = g_decoded_gen, g_decoded[h].blk = NULL;
  }
  // A block known to be blank (decoded before, no pixels) needn't be written again.
  bool valid = *c & kTileValid;
  if (any || !valid || ((*c >> prio) & 1)) {
    uint16 *dst = TexBlock(&s->tex[prio], s->w_tiles, s->h_tiles, tx, ty);
    memcpy(dst, src, sizeof(blk64));
    if (store)
      StoreBlock(&s->tex[prio], dst);
    if (!hit && any)
      g_decoded[h].blk = (const uint32 *)dst;
  }
  if (!valid || ((*c >> (prio ^ 1)) & 1)) {
    uint16 *other = TexBlock(&s->tex[prio ^ 1], s->w_tiles, s->h_tiles, tx, ty);
    memset(other, 0, 64 * sizeof(uint16));
    if (store)
      StoreBlock(&s->tex[prio ^ 1], other);
  }
  if (!store)
    g_store_overflow = true;  // whole-texture decode: flush everything
  // Keep count of tiles with pixels per priority texture (empty textures aren't drawn).
  for (int p = 0; p < 2; p++)
    s->pixels[p] -= (*c >> p) & 1;
  if (!valid)
    s->pending--;
  if (*c & kTileStale)
    s->stale--;
  *c = (any ? 1 << prio : 0) | kTileValid;
  s->pixels[prio] += any != 0;
  g_tiles_decoded++;
}


// Brings the slot's textures up to date with VRAM/CGRAM. All tiles of a slot are always
// current as of s->updated (the frame of its last update), so a tile needs decoding only
// if its tilemap entry, its graphics or its palette changed after that.
static void UpdateSlot(LayerSlot *s, const Ppu *ppu) {
  uint32 since = s->updated;
  int words = s->bpp == 4 ? 16 : 8;
  int screens_x = s->w_tiles / 32, screens_y = s->h_tiles / 32, screens = screens_x * screens_y;
  const bool full = false;  // whole-slot decodes are spread over frames (see FillSlot)
  uint32 pal_dirty = 0;
  bool chars_dirty = false;
  // Which of the 1024 tile numbers had their graphics changed, and which tilemap blocks
  // (8 entries each, 128 per 32x32 screen) changed, since the last update. In the usual
  // case also listed (dirty_list), so only those are cleared and looked at again.
  static uint8 tile_dirty[1024], map_dirty[4 * 128];
  static uint16 dirty_list[1024 + 4 * 128];  // tile numbers, then 1024 + map block
  static int num_dirty = -1;                 // -1: not listed, clear all
  if (num_dirty < 0) {
    memset(tile_dirty, 0, sizeof(tile_dirty));
    memset(map_dirty, 0, sizeof(map_dirty));
  } else {
    for (int i = 0; i < num_dirty; i++) {
      int k = dirty_list[i];
      if (k < 1024)
        tile_dirty[k] = 0;
      else
        map_dirty[k - 1024] = 0;
    }
  }
  num_dirty = 0;
  bool any_map = full;
  if (!full) {
    const PalCtx *pc = &g_pal_ctx[s->alt];
    for (int p = 0; p < 8; p++)
      if ((s->bpp == 4 ? pc->pal16_mod[p] : pc->pal4_mod[p]) > since)
        pal_dirty |= 1 << p;
    if (since + 1 == g_frame_no && g_changed_frame == g_frame_no && g_num_changed >= 0) {
      // Usual case: updated last frame, so this frame's list of changed blocks says it all.
      for (int i = 0; i < g_num_changed; i++) {
        int adr = g_changed[i] * 8;
        int moff = (adr - s->tilemap_adr) & 0x7fff;
        if (moff < screens * 1024 && !map_dirty[moff >> 3]) {
          map_dirty[moff >> 3] = 1, any_map = true;
          dirty_list[num_dirty++] = 1024 + (moff >> 3);
        }
        int toff = (adr - s->tile_adr) & 0x7fff;
        if (toff < 1024 * words && !tile_dirty[toff / words]) {
          tile_dirty[toff / words] = 1, chars_dirty = true;
          dirty_list[num_dirty++] = toff / words;
        }
      }
    } else {
      num_dirty = -1;
      for (int t = 0; t < 1024; t++) {
        int blk = ((s->tile_adr + t * words) & 0x7fff) >> 3;
        uint8 d = g_vram_mod[blk] > since || (words == 16 && g_vram_mod[(blk + 1) & 0xfff] > since);
        tile_dirty[t] = d;
        chars_dirty |= d;
      }
      for (int b = 0; b < screens * 128; b++)
        if (g_vram_mod[((s->tilemap_adr >> 3) + b) & 0xfff] > since)
          map_dirty[b] = 1, any_map = true;
    }
  }
  // Only graphics and palettes that some decoded tile of this layer uses matter (layers
  // share tile graphics: another layer's animated tiles needn't scan this one's map).
  uint64_t rows = 0;  // tile rows that may have such tiles
  for (int p = 0; p < 8; p++) {
    if (!s->pal_uses[p])
      pal_dirty &= ~(1 << p);
    if (pal_dirty >> p & 1)
      rows |= s->pal_rows[p];
  }
  if (chars_dirty) {
    int n = num_dirty < 0 ? 1024 : num_dirty;
    for (int i = 0; i < n; i++) {
      int t = num_dirty < 0 ? i : dirty_list[i];
      if (t >= 1024 || !tile_dirty[t])
        continue;
      if (!s->tile_uses[t])
        tile_dirty[t] = 0;
      else
        rows |= s->tile_rows[t];
    }
  }
  // Tiles whose palette or graphics changed: decoded again once on screen (FillVisible);
  // off-screen animated tiles (water all over an overworld map) would otherwise be decoded
  // every frame. A pass over the slot's own copy of the entries (those of unchanged map
  // blocks are what VRAM has), in the rows that can have them.
  if (rows) {
    int w = s->w_tiles;
    for (; rows; rows &= rows - 1) {
      int ty = __builtin_ctzll(rows);
      const uint16 *shadow = &s->entry[ty * w];
      uint8 *content = &s->content[ty * w];
      for (int tx = 0; tx < w; tx++) {
        if ((content[tx] & (kTileValid | kTileStale)) != kTileValid)
          continue;  // not decoded yet (FillSlot will), or already stale
        uint16 old = shadow[tx];
        if (((pal_dirty >> (old >> 10 & 7)) & 1) || tile_dirty[old & 0x3ff]) {
          content[tx] |= kTileStale;
          s->stale++;
          s->todo[ty] |= 1ull << tx;
        }
      }
    }
  }
  // Tiles whose tilemap entry changed.
  if (any_map) {
    for (int sc = 0; sc < screens; sc++) {
      int sx = sc % screens_x, sy = sc / screens_x;
      // Screen order in VRAM: left/right first when wider, then top/bottom.
      int screen_index = (sx ? 1 : 0) + (sy ? (s->w_tiles == 64 ? 2 : 1) : 0);
      for (int b = 0; b < 128; b++) {
        if (!map_dirty[screen_index * 128 + b])
          continue;
        int ty = sy * 32 + b / 4, tx0 = sx * 32 + (b & 3) * 8;
        const uint16 *map = &ppu->vram[(s->tilemap_adr + screen_index * 1024 + b * 8) & 0x7fff];
        uint16 *shadow = &s->entry[ty * s->w_tiles + tx0];
        uint8 *content = &s->content[ty * s->w_tiles + tx0];
        for (int x = 0; x < 8; x++) {
          if ((content[x] & (kTileValid | kTileStale)) != kTileValid || map[x] == shadow[x])
            continue;
          content[x] |= kTileStale;
          s->stale++;
          s->todo[ty] |= 1ull << (tx0 + x);
        }
      }
    }
  }
  s->updated = g_frame_no;
  if (full) {
    C3D_TexFlush(&s->tex[0]);
    C3D_TexFlush(&s->tex[1]);
  }
}

static uint32 TilemapWord(const LayerSlot *s, int tx, int ty) {
  int screen = ((tx >> 5) & 1) + (((ty >> 5) & 1) ? (s->w_tiles == 64 ? 2 : 1) : 0);
  return (s->tilemap_adr + screen * 1024 + (ty & 31) * 32 + (tx & 31)) & 0x7fff;
}

static void DecodeIfInvalid(LayerSlot *s, const Ppu *ppu, int tx, int ty) {
  int i = ty * s->w_tiles + tx;
  if ((s->content[i] & (kTileValid | kTileStale)) == kTileValid)
    return;  // decoded and up to date
  if (s->content[i] & kTileValid) {
    uint16 old = s->entry[i];
    s->tile_uses[old & 0x3ff]--;
    s->pal_uses[old >> 10 & 7]--;
  }
  uint16 entry = ppu->vram[TilemapWord(s, tx, ty)];
  DecodeBgTile(s, ppu, tx, ty, entry, true);
  s->entry[i] = entry;
  s->tile_uses[entry & 0x3ff]++;
  s->pal_uses[entry >> 10 & 7]++;
  s->tile_rows[entry & 0x3ff] |= 1ull << ty;
  s->pal_rows[entry >> 10 & 7] |= 1ull << ty;
  s->todo[ty] &= ~(1ull << tx);
}

// Makes sure the tiles shown on screen rows [row0, row1) with the given scroll are decoded,
// and `margin` columns more on each side (3D moves layers sideways).
static void FillVisible(LayerSlot *s, const Ppu *ppu, int row0, int row1, int hscroll, int vscroll,
                        int margin) {
  int W = s->w_tiles * 8, H = s->h_tiles * 8;
  int y0 = (row0 + 1 + vscroll) & (H - 1), x0 = (hscroll - margin) & (W - 1);
  int rows = ((y0 & 7) + (row1 - row0) + 7) >> 3, cols = ((x0 & 7) + g_vw + 2 * margin + 7) >> 3;
  int w = s->w_tiles, c0 = x0 >> 3;
  uint64_t all = w == 64 ? ~0ull : (1ull << w) - 1;
  // The visible columns c0 .. c0 + cols - 1 (wrapping around the tilemap) as a mask.
  uint64_t visible = all;
  if (cols < w) {
    visible = (1ull << cols) - 1;
    if (c0)
      visible = (visible << c0 | visible >> (w - c0)) & all;
  }
  for (int r = 0; r < rows; r++) {
    int ty = ((y0 >> 3) + r) & (s->h_tiles - 1);
    for (uint64_t m = s->todo[ty] & visible; m; m &= m - 1)
      DecodeIfInvalid(s, ppu, __builtin_ctzll(m), ty);
  }
}

// Decodes up to `budget` more of the not-yet-decoded tiles.
static void FillSlot(LayerSlot *s, const Ppu *ppu, int budget) {
  int n = s->w_tiles * s->h_tiles;
  for (int k = 0; k < n && s->pending > 0 && budget > 0; k++) {
    int i = s->cursor;
    s->cursor = (s->cursor + 1) % n;
    if (!(s->content[i] & kTileValid)) {
      DecodeIfInvalid(s, ppu, i % s->w_tiles, i / s->w_tiles);
      budget--;
    }
  }
}

static int ComparePointers(const void *a, const void *b) {
  uintptr_t x = (uintptr_t)*(const void *const *)a, y = (uintptr_t)*(const void *const *)b;
  return x < y ? -1 : x > y;
}

// Writes the blocks written this frame from the CPU cache to memory, for the GPU. Blocks
// of neighbouring tiles in a row are next to each other in memory: sorted and merged into
// runs (small gaps included), one system call per run. A call per block got very slow in
// big updates, and storing whole textures (512 KB each) costs milliseconds on hardware.
static void FlushStoredBlocks(void) {
  g_gpu_ppu_stats.flush_overflow = g_store_overflow;
  if (g_store_overflow) {
    for (int i = 0; i < g_num_touched; i++)
      svcStoreProcessDataCache(CUR_PROCESS_HANDLE, (u32)g_touched[i]->data, g_touched[i]->size);
  } else if (g_num_stored) {
    enum { kBlock = 64 * sizeof(uint16), kMaxGap = 1024 };
    qsort(g_stored, g_num_stored, sizeof(g_stored[0]), ComparePointers);
    uintptr_t run0 = (uintptr_t)g_stored[0], run1 = run0 + kBlock;
    for (int i = 1; i <= g_num_stored; i++) {
      uintptr_t b = i < g_num_stored ? (uintptr_t)g_stored[i] : 0;
      if (i < g_num_stored && b <= run1 + kMaxGap) {
        if (b + kBlock > run1)
          run1 = b + kBlock;
        continue;
      }
      svcStoreProcessDataCache(CUR_PROCESS_HANDLE, (u32)run0, run1 - run0);
      run0 = b, run1 = b + kBlock;
    }
  }
  g_num_stored = 0;
  g_num_touched = 0;
  g_store_overflow = false;
}

// ---------------------------------------------------------------------------
// Sprites

typedef struct SpriteQuad {
  int16 x, y;          // screen position of the 8x8 tile
  uint8 row0, row1;    // rows of the tile drawn ([0, 8) unless cut by sprite limits)
  uint16 slot;         // atlas slot
  uint8 hflip, vflip;
  uint8 code;          // OBJ texture alpha code
  int8 depth;          // 3D (Stereo_SpriteDepth)
  uint8 cue;           // 3D depth cue: dimmed as a background (castle flames; 0: not)
} SpriteQuad;

static uint32 g_atlas_tag[kAtlasSlots];    // (char block << 3 | palette) + 1, 0 = empty
static uint32 g_atlas_stamp[kAtlasSlots];
static uint32 g_atlas_used_frame[kAtlasSlots];
static SpriteQuad g_sprite_quads[128 * 64 * 2 * 4];
static int g_num_sprite_quads;

// Alpha codes in the OBJ texture: one per (priority, color math allowed), spaced so
// alpha tests with thresholds tolerate rounding (see DrawLayers).
static inline uint8 ObjCode(int prio, bool mathable) {
  return (uint8)(32 + prio * 64 + mathable * 16);
}

static void DecodeAtlasTile(int slot, const Ppu *ppu, int char_adr, int pal) {
  uint16 *dst = TexBlock(&g_atlas, kAtlasTiles, kAtlasTiles, slot % kAtlasTiles, slot / kAtlasTiles);
  uint32 blk[32];
  DecodeTile(blk, ppu->vram, char_adr, 4, false, false, &g_pal4_z[128 + pal * 16]);
  memcpy(dst, blk, sizeof(blk));
}

// Returns the atlas slot holding (char_adr, pal), decoding it if needed, or -1 if the
// slot is already taken by another tile this frame.
static bool g_atlas_changed;

static struct { uint16 slot, char_adr; uint8 pal; } g_atlas_pending[kAtlasSlots];
static int g_num_atlas_pending;

static int GetAtlasSlot(const Ppu *ppu, int char_adr, int pal) {
  int blk = (char_adr & 0x7fff) >> 3;
  int slot = ((blk >> 1) & 511) | pal << 9;
  uint32 tag = ((uint32)blk << 3 | pal) + 1;
  if (g_atlas_tag[slot] != tag) {
    if (g_atlas_used_frame[slot] == g_frame_no)
      return -1;  // collision within one frame
    g_atlas_tag[slot] = tag;
    g_atlas_stamp[slot] = 0;
  }
  g_atlas_used_frame[slot] = g_frame_no;
  uint32 mod = g_vram_mod[blk];
  if (g_vram_mod[(blk + 1) & 0xfff] > mod) mod = g_vram_mod[(blk + 1) & 0xfff];
  for (int g = 0; g < 4; g++)
    if (g_pal_mod[32 + pal * 4 + g] > mod) mod = g_pal_mod[32 + pal * 4 + g];
  if (g_atlas_stamp[slot] < mod || g_atlas_stamp[slot] == 0) {
    // Decoded later, once the GPU has finished with the previous frame (WriteTextures).
    g_atlas_pending[g_num_atlas_pending].slot = slot;
    g_atlas_pending[g_num_atlas_pending].char_adr = char_adr & 0x7fff;
    g_atlas_pending[g_num_atlas_pending].pal = pal;
    g_num_atlas_pending++;
    g_atlas_stamp[slot] = g_frame_no;
  }
  return slot;
}

static const uint8 kSpriteSizes[8][2] = {
  {8, 16}, {8, 32}, {8, 64}, {16, 32},
  {16, 64}, {32, 64}, {16, 32}, {16, 32}
};

// Builds the sprite tile quads in drawing order (last OAM entry first, so the first one
// ends up on top). Returns false if the atlas can't hold this frame's tiles.
// Sprite limits, as in the CPU renderer (and the SNES): per line, at most 32 sprites and
// 34 8-pixel slivers, in OAM order from the rotation start. Per screen row we record where
// drawing stopped: sprites before position limit_pos are drawn, the sprite at limit_pos
// only its first limit_tiles on-screen slivers, later ones not at all.
static uint8 g_limit_pos[kMaxH], g_limit_tiles[kMaxH];
static bool g_any_limit;

typedef struct SpriteInfo {
  int16 x;
  int16 y;             // picture row of the top (SpriteTop)
  uint8 size;
  bool on_line_range;  // counts toward the limits (x > -size)
} SpriteInfo;

// A sprite's top as a picture row: OAM y 0xF1..0xFF are above the window (y - 256), 0..0xF0
// below its top (0xF0: the game's "hidden", below the tall view too; but -16 or higher up
// where the game marked the slot as a tile there, g_wide_oam_top). Its rows whose window
// row is past 255 wrap to the window's top, as on the SNES (rows 224..255 aren't shown
// there, so in a 224-row picture this is the SNES's y mod 256).
static inline int SpriteTop(int y) {
  return (y > 0xf0 ? y - 256 : y) + g_vt;
}
// Picture row of a sprite row at picture row `pr` (from SpriteTop + its row): wrapped.
static inline int SpriteRowWrap(int pr) {
  return pr - g_vt >= 256 ? pr - 256 : pr;
}

static void ComputeSpriteLimits(const Ppu *ppu, int start, SpriteInfo *info) {
  static uint32 masks[256][4];
  memset(masks, 0, sizeof(masks));
  for (int p = 0; p < 128; p++) {
    const SpriteInfo *si = &info[p];
    if (!si->on_line_range)
      continue;
    for (int r = 0; r < si->size; r++) {
      int row = SpriteRowWrap(si->y + r);
      if (row >= 0 && row < g_vh)
        masks[row][p >> 5] |= 1u << (p & 31);
    }
  }
  g_any_limit = false;
  for (int row = 0; row < g_vh; row++) {
    g_limit_pos[row] = 255, g_limit_tiles[row] = 0;
    int sprites = 0, tiles = 0;
    for (int w = 0; w < 4 && g_limit_pos[row] == 255; w++) {
      for (uint32 bits = masks[row][w]; bits; bits &= bits - 1) {
        int p = w * 32 + __builtin_ctz(bits);
        const SpriteInfo *si = &info[p];
        if (++sprites > 32) {
          g_limit_pos[row] = p, g_limit_tiles[row] = 0;
          break;
        }
        int drawn = 0;
        for (int col = 0; col < si->size; col += 8) {
          if (col + si->x > -8 && col + si->x < g_vw) {
            if (++tiles > 34)
              break;
            drawn++;
          }
        }
        if (tiles > 34) {
          g_limit_pos[row] = p, g_limit_tiles[row] = drawn;
          break;
        }
      }
    }
    if (g_limit_pos[row] != 255)
      g_any_limit = true;
  }
  (void)ppu, (void)start;
}

// Screen cells (8x8) covered by sprites of each priority: bit c of g_obj_cells[p][r] =
// cell (c, r). The OBJ passes draw only these cells instead of whole bands.
static uint64_t g_obj_cells[4][kMaxH / 8];

static bool g_sprites_move;  // 3D: some sprite has its own shift (the eyes' OBJ textures differ)
static void LineSpriteInfo(int row, bool *see_through, bool *mode7);

static void MarkObjCells(int prio, int x, int y, int row0, int row1) {
  int r0 = IntMax(y + row0, 0), r1 = IntMin(y + row1, g_vh);
  int x0 = IntMax(x, 0), x1 = IntMin(x + 8, g_vw);
  if (r0 < r1 && x0 < x1) {
    uint64_t cols = ((2ull << ((x1 - 1) >> 3)) - 1) & ~((1ull << (x0 >> 3)) - 1);
    for (int r = r0 >> 3; r <= (r1 - 1) >> 3; r++)
      g_obj_cells[prio][r] |= cols;
  }
}

// (3D: the cells cover where the tile is in either eye, so both eyes' OBJ textures are
// cleared and read in the same cells.)
static void AddSpriteQuad(int x, int y, int row0, int row1, int slot, bool hflip, bool vflip, uint8 code,
                          int depth, int cue) {
  int prio = (code - 32) >> 6;
  int dl = Stereo_EyeShift(depth, 0), dr = Stereo_EyeShift(depth, 1);
  MarkObjCells(prio, x + dl, y, row0, row1);
  if (dr != dl) {
    MarkObjCells(prio, x + dr, y, row0, row1);
    g_sprites_move = true;
  }
  SpriteQuad *q = &g_sprite_quads[g_num_sprite_quads++];
  q->x = x, q->y = y, q->row0 = row0, q->row1 = row1;
  q->slot = slot, q->hflip = hflip, q->vflip = vflip, q->code = code, q->depth = depth;
  q->cue = cue;
}

// Builds the sprite tile quads in drawing order (last sprite in OAM order first, so the
// first one ends up on top). Returns false if the atlas can't hold this frame's tiles.
static bool BuildSprites(const Ppu *ppu) {
  g_num_sprite_quads = 0;
  g_sprites_move = false;
  memset(g_obj_cells, 0, sizeof(g_obj_cells));
  g_atlas_changed = false;
  int start = PPU_objPriority(ppu) ? (ppu->oamaddl & 0xfe) >> 1 : 0;
  // Positions p = 0..127 in OAM order from the rotation start.
  static SpriteInfo info[128];
  for (int p = 0; p < 128; p++) {
    int index = ((start + p) & 127) * 2;
    int x = (ppu->oam[index] & 0xff) | ((ppu->highOam[index >> 3] >> (index & 7)) & 1) << 8;
    if (x > 255) x -= 512;
#ifdef SMW_WIDESCREEN
    if (g_vw != kScreenW)  // the game's own x, more than 9 bits (smw_wide.h)
      x = g_wide_oam_x[(start + p) & 127] + g_vl;
#endif
    info[p].x = x;
    info[p].y = (int16)SpriteTop(ppu->oam[index] >> 8);
#ifdef SMW_WIDESCREEN
    if (g_wide_oam_top[(start + p) & 127])  // a tile above the window at -16 or higher (smw_wide.h)
      info[p].y = (int16)(g_vt + g_wide_oam_top[(start + p) & 127]);
#endif
    info[p].size = kSpriteSizes[PPU_objSize(ppu)][(ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1];
    info[p].on_line_range = x > -info[p].size;
  }
  ComputeSpriteLimits(ppu, start, info);

  for (int p = 127; p >= 0; p--) {
    const SpriteInfo *si = &info[p];
    if (!si->on_line_range)
      continue;
    int x = si->x, y = si->y, size = si->size;
    // Visible rows: picture rows y .. y+size-1 (wrapped, SpriteRowWrap), rows < g_vh.
    if (!((y < g_vh && y + size > 0) || y - g_vt + size > 256))
      continue;
    int index = ((start + p) & 127) * 2;
    int oam1 = ppu->oam[index + 1];
    int obj_adr = (oam1 & 0x100) ? PPU_objTileAdr2(ppu) : PPU_objTileAdr1(ppu);
    int pal = (oam1 >> 9) & 7;
    int prio = (oam1 >> 12) & 3;
    bool hflip = oam1 & 0x4000, vflip = oam1 & 0x8000;
    uint8 code = ObjCode(prio, pal >= 4);
    // See-through: palettes 4-7 where the line has color math on sprites.
    // (3D: the SNES's y in a 224-row picture; in the tall view the window row, signed.)
    int stereo_y = g_vh == kScreenH ? ppu->oam[index] >> 8 : y - g_vt;
    StereoSprite ss = { (start + p) & 127, oam1 & 0x1ff, pal, prio, x - g_vl, stereo_y, size, false, false };
    LineSpriteInfo(y >= 0 && y < g_vh ? y : 0, &ss.translucent, &ss.mode7);
    ss.translucent &= pal >= 4;  // (only palettes 4-7 get color math)
    bool background;
    int depth = Stereo_SpriteDepth(&ss, &background);
    int cue = background && Stereo_DimOn() ? Stereo_CueLevel(depth) : 0;  // (no sprite blur)
    int n = size / 8;
    int sliver = 0;  // index among this sprite's on-screen slivers, in column order
    for (int c8 = 0; c8 < n; c8++) {
      int sx = x + c8 * 8;
      if (sx <= -8 || sx >= g_vw)
        continue;
      int my_sliver = sliver++;
      int src_c = hflip ? n - 1 - c8 : c8;
      for (int r8 = 0; r8 < n; r8++) {
        int src_r = vflip ? n - 1 - r8 : r8;
        int used_tile = ((((oam1 & 0xff) >> 4) + src_r) << 4) | (((oam1 & 0xf) + src_c) & 0xf);
        int slot = -2;
        for (int wrap = 0; wrap < 2; wrap++) {
          int sy = y + r8 * 8;
          if (wrap && sy + 8 - g_vt <= 256)
            break;  // (only a tile reaching past window row 255 wraps)
          sy -= wrap * 256;
          if (sy <= -8 || sy >= g_vh)
            continue;
          if (slot == -2 && (slot = GetAtlasSlot(ppu, obj_adr + used_tile * 16, pal)) < 0)
            return false;
          if (!g_any_limit) {
            AddSpriteQuad(sx, sy, 0, 8, slot, hflip, vflip, code, depth, cue);
            continue;
          }
          // Only the rows of this tile where the line limits let it through.
          int run = -1;
          for (int r = 0; r <= 8; r++) {
            int row = sy + r;
            bool ok = r < 8 && row >= 0 && row < g_vh &&
                      (p < g_limit_pos[row] || (p == g_limit_pos[row] && my_sliver < g_limit_tiles[row]));
            if (ok && run < 0)
              run = r;
            else if (!ok && run >= 0)
              AddSpriteQuad(sx, sy, run, r, slot, hflip, vflip, code, depth, cue), run = -1;
          }
        }
      }
    }
  }
  return true;
}

// ---------------------------------------------------------------------------
// Bands

typedef struct Spans {
  uint8 n;
  int16 x0[3], x1[3];
} Spans;

typedef struct Band {
  int y0, y1;            // screen (picture) rows [y0, y1)
  int line;              // first line (y0 + 1 - g_vt, within 1..224); its registers describe the band
  // Layer 3's line and offset (picture row - window row): line and g_vt, except in and
  // under the tall view's status bar (g_hud_end; GpuPpu_Prepare).
  int line3, l3_off;
  bool blank;            // forced blank
  bool m7;               // mode 7 (BG1 drawn by RenderMode7Band into g_m7_tex)
  LayerSlot *slot[3];    // BG1..BG3
  uint16 backdrop;       // CGRAM[0] for the band
  uint8 brightness;      // 0..15
  uint8 main, sub;       // enabled layers (bit 0-3 BG1-4, bit 4 OBJ)
  uint8 enabled;         // layers on (TM | TS), whatever the windows hide (bottom_3ds.c)
  bool l3_hidden;        // tall view: layer 3 left out under the status bar (HideLayer3)
  bool bg3prio;
  uint16 hscroll[3], vscroll[3];
  // Color math
  bool math_on;          // any math in this band
  bool use_sub;          // math with the subscreen (else with the fixed color)
  bool half, subtract;
  uint8 math_layers;     // cgadsub & 0x3f
  uint16 fixed;
  // Windows: visible x ranges per screen (0 main, 1 sub) and layer (0-2 BG, 4 OBJ), and
  // the color window's regions where colors are clipped to black / math is prevented.
  Spans vis[2][5];
  // (After GpuPpu_Prepare these are the first row's: the rows' own are in g_row_clip and
  // g_row_nomath, since bands that differ only in them are merged; any_*: some row has one.)
  Spans clip, nomath;
  bool any_clip, any_nomath;
  // Mosaic: block size (1 = off) and the BG layers it applies to.
  uint8 mosaic_n, mosaic_layers;
  // Stereoscopic 3D: each layer class's depth (stereo_3ds.c), and the x shift of each in
  // the eye being drawn (SetEyeShifts; all 0 without 3D).
  StereoDepths depth;
  int8 dx[kStereo_Classes];
  uint8 cue[kStereo_Classes];  // each class's depth cue level (SetDepthCues; 0: none)
  uint8 back_k, fixed_k; // depth cues: the backdrop's and the fixed color's dimming (255: none)
  bool alt;              // the second set of colors (its layers' slots are alt ones where they differ)
  bool hud;              // widescreen: BG3 is drawn in pieces in these rows (SmwWide_Layer3Pieces)
  uint8 piece_set;       // ... which change from one piece_set to the next (bands aren't merged across)
  int m7_step;           // mode 7: |(A, C)| of the matrix (256 = the layer at its normal size)
} Band;

static Band g_bands[kMaxH];
static int g_num_bands;
// Each screen row's color window (Band.clip, Band.nomath of the line it was built from).
// A spotlight (the disco-ball room) changes only these from line to line: its ~110
// one-line bands become a few, and only the clip and no-math passes go row by row.
static Spans g_row_clip[kMaxH], g_row_nomath[kMaxH];

// For BuildSprites: whether screen row `row` makes sprites see-through (color math on
// sprites, added and halved: the ghost houses; not the disco-ball room's darkening, which
// subtracts), and whether it's a mode 7 line.
static void LineSpriteInfo(int row, bool *see_through, bool *mode7) {
  *see_through = *mode7 = false;
  for (int i = 0; i < g_num_bands; i++) {
    const Band *b = &g_bands[i];
    if (b->y0 <= row && row < b->y1) {
      *see_through = b->math_on && (b->math_layers & 0x10) && b->half && !b->subtract;
      *mode7 = b->m7;
      return;
    }
  }
}
static PpuSavedState g_saved;

// Windows, computed exactly like PpuWindows_Calc in the CPU renderer: up to 5 regions
// along the line, and a bit per region saying whether the window masks it.
typedef struct WinRegions {
  int16 edges[6];
  uint8 nr, bits;
} WinRegions;

enum {  // (window 1's registers in PpuLineState.regs)
  kRegWindow1Left = offsetof(Ppu, window1left) - offsetof(Ppu, inidisp),
  kRegWindow1Right = offsetof(Ppu, window1right) - offsetof(Ppu, inidisp),
};

// A window position in the picture. 256 wide: itself. Wide: moved as the game says
// (g_wide_win_scale, g_wide_win_dx: smw_wide.h, "Windows"), with a left edge at 0 and a
// right edge at 255 staying the picture's edges.
static inline int WinLeft(int v) {
#ifdef SMW_WIDESCREEN
  if (g_vw != kScreenW) {
    v = v <= g_wide_win_open_l ? 0 : v * g_wide_win_scale + g_wide_win_dx + g_vl;
    return v < 0 ? 0 : v > g_vw ? g_vw : v;
  }
#endif
  return v;
}
static inline int WinRight1(int v) {  // (one past the right edge)
#ifdef SMW_WIDESCREEN
  if (g_vw != kScreenW) {
    v = v >= g_wide_win_open_r ? g_vw : (v + 1) * g_wide_win_scale + g_wide_win_dx + g_vl;
    return v < 0 ? 0 : v > g_vw ? g_vw : v;
  }
#endif
  return v + 1;
}

// Window 1 of the band being made at full resolution (GpuPpu_Prepare, SmwWide_FineWindowRow:
// the level end's circle and the keyhole in a wide or tall view): its edges in the picture.
static bool g_win_fine;
static int g_win_fine_l, g_win_fine_r;

static void CalcWindows(WinRegions *win, const Ppu *ppu, uint layer) {
  uint32 winflags = GET_WINDOW_FLAGS(ppu, layer);
  uint nr = 1;
  int window_right = g_vw;
  win->edges[0] = 0;
  win->edges[1] = window_right;
  uint i, j;
  int t;
  int w1l = WinLeft(ppu->window1left), w1r = WinRight1(ppu->window1right);
  int w2l = WinLeft(ppu->window2left), w2r = WinRight1(ppu->window2right);
  bool w1_ena = (winflags & kWindow1Enabled) && ppu->window1left <= ppu->window1right;
  if (g_win_fine)
    w1l = g_win_fine_l, w1r = g_win_fine_r, w1_ena = (winflags & kWindow1Enabled) && w1l < w1r;
  if (w1_ena) {
    if (w1l > win->edges[0]) {
      win->edges[nr] = w1l;
      win->edges[++nr] = window_right;
    }
    if (w1r < window_right) {
      win->edges[nr] = w1r;
      win->edges[++nr] = window_right;
    }
  }
  bool w2_ena = (winflags & kWindow2Enabled) && ppu->window2left <= ppu->window2right;
  if (w2_ena) {
    for (i = 0; i <= nr && (t = w2l) != win->edges[i]; i++) {
      if (t < win->edges[i]) {
        for (j = nr++; j >= i; j--)
          win->edges[j + 1] = win->edges[j];
        win->edges[i] = t;
        break;
      }
    }
    for (; i <= nr && (t = w2r) != win->edges[i]; i++) {
      if (t < win->edges[i]) {
        for (j = nr++; j >= i; j--)
          win->edges[j + 1] = win->edges[j];
        win->edges[i] = t;
        break;
      }
    }
  }
  win->nr = nr;
  uint8 w1_bits = 0, w2_bits = 0;
  if (w1_ena) {
    for (i = 0; win->edges[i] != w1l; i++);
    for (j = i; win->edges[j] != w1r; j++);
    w1_bits = ((1 << (j - i)) - 1) << i;
  }
  if ((winflags & (kWindow1Enabled | kWindow1Inversed)) == (kWindow1Enabled | kWindow1Inversed))
    w1_bits = ~w1_bits;
  if (w2_ena) {
    for (i = 0; win->edges[i] != w2l; i++);
    for (j = i; win->edges[j] != w2r; j++);
    w2_bits = ((1 << (j - i)) - 1) << i;
  }
  if ((winflags & (kWindow2Enabled | kWindow2Inversed)) == (kWindow2Enabled | kWindow2Inversed))
    w2_bits = ~w2_bits;
  win->bits = w1_bits | w2_bits;
}

// Collects the regions whose bit equals `want` into merged x ranges.
static void RegionsToSpans(Spans *sp, const WinRegions *win, uint32 bits, bool want) {
  sp->n = 0;
  for (int r = 0; r < win->nr; r++) {
    if ((((bits >> r) & 1) != 0) != want)
      continue;
    int x0 = win->edges[r], x1 = win->edges[r + 1];
    if (x1 <= x0)
      continue;
    if (sp->n && sp->x1[sp->n - 1] == x0)
      sp->x1[sp->n - 1] = x1;
    else if (sp->n < 3)
      sp->x0[sp->n] = x0, sp->x1[sp->n] = x1, sp->n++;
  }
}

// A line's window regions depend only on the window positions and the layer's 4 window
// flags, so layers (and both screens) with the same flags share them, and the visible
// spans made from them: computed once per distinct flags per line (with a window per
// line, 100+ lines a frame).
typedef struct WinMemo {
  uint16 have;        // bit k: r[k] computed
  uint16 have_spans;  // bit k: spans[k] computed
  WinRegions r[16];
  Spans spans[16];
} WinMemo;

static const WinRegions *MemoWindows(WinMemo *m, const Ppu *ppu, uint layer) {
  uint k = GET_WINDOW_FLAGS(ppu, layer) & 15;
  if (!(m->have >> k & 1)) {
    CalcWindows(&m->r[k], ppu, layer);
    m->have |= 1 << k;
  }
  return &m->r[k];
}

static void LayerSpans(Spans *sp, const Ppu *ppu, int screen, int layer, WinMemo *memo) {
  if (!(ppu->screenEnabled[screen] & (1 << layer))) {
    sp->n = 0;
    return;
  }
  if (!(ppu->screenWindowed[screen] & (1 << layer))) {
    sp->n = 1, sp->x0[0] = 0, sp->x1[0] = g_vw;
    return;
  }
  uint k = GET_WINDOW_FLAGS(ppu, layer) & 15;
  if (!(memo->have_spans >> k & 1)) {
    const WinRegions *win = MemoWindows(memo, ppu, layer);
    RegionsToSpans(&memo->spans[k], win, win->bits, false);  // visible where not masked
    memo->have_spans |= 1 << k;
  }
  *sp = memo->spans[k];
}

// The window row of layer 3's registers at band b's first row (SmwWide_Layer3Pieces' row):
// under the status bar its line's; rows outside the window as they are (SmwWide_Layer3Pieces
// takes them: the overworld's border has its own rows there).
static inline int Layer3Row(const Band *b) {
  int r = b->y0 - b->l3_off;
  return r >= 0 && r < kScreenH ? IntClamp(b->line3 - 1, 0, kScreenH - 1) : r;
}
// Picture row - window row of layer l in band b.
static inline int LayerOff(const Band *b, int l) {
  return l == 2 ? b->l3_off : g_vt;
}
// The picture row of SNES screen row y of layer l in band b (Stereo_LayerWindow's
// rectangles). Layer 3 in the tall view's levels: rows up to the status bar's end are at
// their own place (the bar is at rows 0 .., the layer under it starts at g_hud_end).
static inline int LayerWinRow(const Band *b, int l, int y) {
  return l == 2 && g_hud_end && y <= g_hud_end ? y : y + LayerOff(b, l);
}

// Whether the line's registers are something this renderer handles.
static bool g_mosaic_ok;  // mosaic render targets were created
static bool g_m7_ok;      // mode 7 textures were created

// Mode 7 mosaic with BG1 windows: the CPU renderer starts a new mosaic block at every
// window region edge (masked or not), RenderMode7Band only at block boundaries. Same
// result unless an edge falls inside a block.
static bool M7MosaicWindowsOk(const Ppu *ppu) {
  if (!PPU_mosaicEnabled(ppu, 0) || PPU_mosaicSize(ppu) <= 1 ||
      !((ppu->screenWindowed[0] | ppu->screenWindowed[1]) & 1))
    return true;
  WinRegions win;
  CalcWindows(&win, ppu, 0);
  for (int i = 1; i < win.nr; i++)
    if (ppu->mosaicModulo[win.edges[i]] != win.edges[i])
      return false;
  return true;
}

static bool LineSupported(const Ppu *ppu) {
  if (PPU_forcedBlank(ppu))
    return true;
  uint8 used = ppu->screenEnabled[0] | ppu->screenEnabled[1];
  if (!g_mosaic_ok && PPU_mosaicSize(ppu) > 1 && (ppu->mosaic & used & 0xf))
    return false;
  if (PPU_mode(ppu) == 7) {
    // Mode 7: BG1 only. Not handled: EXTBG (BG2 from the same data) and direct color.
    if (!g_m7_ok || PPU_m7extBg(ppu) || PPU_directColor(ppu))
      return false;
    if (!M7MosaicWindowsOk(ppu))
      return false;
  } else if (PPU_mode(ppu) != 1) {
    return false;
  }
  // (Direct color only matters for 256-color layers, which mode 1 doesn't have.)
  if (PPU_interlace(ppu) || PPU_objInterlace(ppu) || PPU_pseudoHires(ppu))
    return false;
  return true;
}

static const char *LineUnsupportedReason(const Ppu *ppu) {
  uint8 used = ppu->screenEnabled[0] | ppu->screenEnabled[1];
  if (PPU_mode(ppu) == 7 && PPU_m7extBg(ppu)) return "mode 7 EXTBG";
  if (PPU_mode(ppu) == 7 && PPU_directColor(ppu)) return "mode 7 direct color";
  if (PPU_mode(ppu) == 7 && !g_m7_ok) return "mode 7 textures missing";
  if (PPU_mode(ppu) == 7) return "mode 7 mosaic + window edge";
  if (PPU_mode(ppu) != 1) return "BG mode other than 1 and 7";
  (void)used;
  if (PPU_interlace(ppu)) return "interlace";
  if (PPU_objInterlace(ppu)) return "OBJ interlace";
  if (PPU_pseudoHires(ppu)) return "pseudo hires";
  return "?";
}

static void FillBand(Band *b, const Ppu *ppu, const uint16 *cgram) {
  b->blank = PPU_forcedBlank(ppu) != 0;
  b->brightness = PPU_brightness(ppu);
  b->enabled = ppu->screenEnabled[0] | ppu->screenEnabled[1];
  b->backdrop = cgram[0];
  b->main = b->sub = 0;
  WinMemo memo;
  memo.have = memo.have_spans = 0;
  for (int screen = 0; screen < 2; screen++) {
    for (int l = 0; l < 5; l++) {
      if (l == 3) {
        b->vis[screen][l].n = 0;
        continue;
      }
      LayerSpans(&b->vis[screen][l], ppu, screen, l, &memo);
      if (b->vis[screen][l].n)
        (screen ? &b->sub : &b->main)[0] |= 1 << l;
    }
  }
  // Color window, as in PpuDrawWholeLine: per region, bit set = not clipped / math allowed.
  static const uint8 kCwBitsMod[8] = { 0x00, 0xff, 0xff, 0x00, 0xff, 0x00, 0xff, 0x00 };
  const WinRegions *cwin = MemoWindows(&memo, ppu, 5);
  uint32 clip_ok = (cwin->bits & kCwBitsMod[PPU_clipMode(ppu)]) ^ kCwBitsMod[PPU_clipMode(ppu) + 4];
  uint32 math_ok = (cwin->bits & kCwBitsMod[PPU_preventMathMode(ppu)]) ^ kCwBitsMod[PPU_preventMathMode(ppu) + 4];
  RegionsToSpans(&b->clip, cwin, clip_ok, false);
  RegionsToSpans(&b->nomath, cwin, math_ok, false);
  b->bg3prio = PPU_bg3priority(ppu) != 0;
  for (int l = 0; l < 3; l++)  // (picture x 0 is window x -g_vl)
    b->hscroll[l] = (ppu->hScroll[l] - g_vl) & 0x3ff, b->vscroll[l] = ppu->vScroll[l] - g_vt;
  b->math_layers = PPU_mathEnabled(ppu);
  if (b->nomath.n == 1 && b->nomath.x0[0] == 0 && b->nomath.x1[0] == g_vw)
    b->math_layers = 0, b->nomath.n = 0;  // math prevented on the whole line
  b->half = PPU_halfColor(ppu);
  b->subtract = PPU_subtractColor(ppu);
  b->fixed = ppu->fixedColor & 0x7fff;
  b->use_sub = PPU_addSubscreen(ppu);
  b->math_on = b->math_layers != 0 && !b->blank;
  b->mosaic_n = PPU_mosaicSize(ppu);
  b->mosaic_layers = (b->mosaic_n > 1 && g_mosaic_ok) ? (ppu->mosaic & 7) : 0;
  b->m7 = PPU_mode(ppu) == 7;
  b->m7_step = 256;
  if (b->m7) {
    float a = ppu->m7matrix[0], c = ppu->m7matrix[2];
    b->m7_step = (int)sqrtf(a * a + c * c);
    // Only BG1 exists in mode 7; its mosaic is done by RenderMode7Band.
    for (int screen = 0; screen < 2; screen++)
      b->vis[screen][1].n = b->vis[screen][2].n = 0;
    b->main &= 0x11, b->sub &= 0x11;
    b->mosaic_layers = 0;
  }
}

// ---------------------------------------------------------------------------
// GPU resources

static C3D_Tex g_main_tex, g_sub_tex, g_obj_tex;
static C3D_RenderTarget *g_main_rt, *g_sub_rt, *g_obj_rt;
// Stereoscopic 3D: the right eye's main and sub screens. Not shared with the left eye:
// citro3d runs a frame's clears before its drawing, so a target can't be cleared and
// drawn twice in one frame.
static C3D_Tex g_main_tex_r, g_sub_tex_r, g_obj_tex_r;
static C3D_RenderTarget *g_main_rt_r, *g_sub_rt_r, *g_obj_rt_r;
static bool g_stereo_ok;
static C3D_Tex *g_cur_sub_tex;  // the eye being drawn's subscreen
static C3D_Tex *g_cur_obj_tex;  // and its sprites (each sprite at its own 3D shift)
static int g_eye = -1;          // the eye being drawn (-1: no 3D shifts)
// Mosaic: each BG layer and priority drawn at block resolution (one texel per block),
// then scaled up with nearest filtering when the layers are composed.
static C3D_Tex g_mos_tex[3][2];
static C3D_RenderTarget *g_mos_rt[3][2];
static bool g_mos_used[3][2];
// Mode 7 BG1 in screen space (row y = screen row y), computed on the CPU. Two of them,
// alternating per frame: Prepare writes one while the GPU may still read the other.
static C3D_Tex g_m7_tex[2];
static int g_m7_cur;
static bool g_inited;
GpuPpuStats g_gpu_ppu_stats;

// The main, sub and OBJ targets, `tw` wide. 256: a set per eye (the right eye's last, so a
// lack of VRAM costs only the 3D). kWideTargetW (the widescreen display mode): one set
// that the eyes use one after the other (g_shared_eyes; VRAM has no room for two: a
// wide set is 2 MB).
static bool g_shared_eyes;
static bool g_targets_cleared;  // (GpuPpu_Draw clears new targets once)

static void FreeTarget(C3D_RenderTarget **rt, C3D_Tex *tex) {
  if (*rt)
    C3D_RenderTargetDelete(*rt);
  *rt = NULL;
  if (tex->data)
    C3D_TexDelete(tex);
  memset(tex, 0, sizeof(*tex));
}

static bool CreateTargets(int tw) {
  g_tw = tw, g_shared_eyes = tw != kTargetSize, g_targets_cleared = false;
  if (!C3D_TexInitVRAM(&g_main_tex, tw, kTargetSize, GPU_RGBA8) ||
      !C3D_TexInitVRAM(&g_sub_tex, tw, kTargetSize, GPU_RGBA8) ||
      !C3D_TexInitVRAM(&g_obj_tex, tw, kTargetSize, GPU_RGBA8))
    return false;
  g_main_rt = C3D_RenderTargetCreateFromTex(&g_main_tex, GPU_TEXFACE_2D, 0, GPU_RB_DEPTH24_STENCIL8);
  g_sub_rt = C3D_RenderTargetCreateFromTex(&g_sub_tex, GPU_TEXFACE_2D, 0, -1);
  g_obj_rt = C3D_RenderTargetCreateFromTex(&g_obj_tex, GPU_TEXFACE_2D, 0, -1);
  if (!g_main_rt || !g_sub_rt || !g_obj_rt)
    return false;
  C3D_TexSetFilter(&g_main_tex, GPU_NEAREST, GPU_NEAREST);
  C3D_TexSetFilter(&g_sub_tex, GPU_NEAREST, GPU_NEAREST);
  C3D_TexSetFilter(&g_obj_tex, GPU_NEAREST, GPU_NEAREST);
  if (g_shared_eyes) {
    g_stereo_ok = true;
    return true;
  }
  g_stereo_ok = C3D_TexInitVRAM(&g_main_tex_r, kTargetSize, kTargetSize, GPU_RGBA8) &&
                C3D_TexInitVRAM(&g_sub_tex_r, kTargetSize, kTargetSize, GPU_RGBA8) &&
                (g_main_rt_r = C3D_RenderTargetCreateFromTex(&g_main_tex_r, GPU_TEXFACE_2D, 0,
                                                             GPU_RB_DEPTH24_STENCIL8)) &&
                (g_sub_rt_r = C3D_RenderTargetCreateFromTex(&g_sub_tex_r, GPU_TEXFACE_2D, 0, -1)) &&
                C3D_TexInitVRAM(&g_obj_tex_r, kTargetSize, kTargetSize, GPU_RGBA8) &&
                (g_obj_rt_r = C3D_RenderTargetCreateFromTex(&g_obj_tex_r, GPU_TEXFACE_2D, 0, -1));
  if (g_stereo_ok) {
    C3D_TexSetFilter(&g_main_tex_r, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetFilter(&g_sub_tex_r, GPU_NEAREST, GPU_NEAREST);
    C3D_TexSetFilter(&g_obj_tex_r, GPU_NEAREST, GPU_NEAREST);
  }
  return true;
}

static void FreeTargets(void) {
  FreeTarget(&g_main_rt, &g_main_tex), FreeTarget(&g_sub_rt, &g_sub_tex), FreeTarget(&g_obj_rt, &g_obj_tex);
  FreeTarget(&g_main_rt_r, &g_main_tex_r), FreeTarget(&g_sub_rt_r, &g_sub_tex_r);
  FreeTarget(&g_obj_rt_r, &g_obj_tex_r);
}

bool GpuPpu_SetWideTargets(bool wide) {
  int tw = wide ? kWideTargetW : kTargetSize;
  if (!g_inited || tw == g_tw)
    return g_inited && tw == g_tw;
  // An empty frame: its begin waits until the GPU is done with the last one's targets.
  C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
  C3D_FrameEnd(0);
  FreeTargets();
  if (CreateTargets(tw))
    return true;
  FreeTargets();  // no room: back to the 256 pixel ones
  if (!CreateTargets(kTargetSize))
    g_inited = false;  // (they fit before; the CPU renderer draws from now on)
  return false;
}

bool GpuPpu_Init(void) {
  InitMorton();
  InitNibbleTables();
  if (!CreateTargets(kTargetSize))
    return false;
  g_mosaic_ok = true;
  for (int l = 0; l < 3 && g_mosaic_ok; l++) {
    for (int p = 0; p < 2 && g_mosaic_ok; p++) {
      if (!C3D_TexInitVRAM(&g_mos_tex[l][p], kTargetSize, kTargetSize, GPU_RGBA5551) ||
          !(g_mos_rt[l][p] = C3D_RenderTargetCreateFromTex(&g_mos_tex[l][p], GPU_TEXFACE_2D, 0, -1)))
        g_mosaic_ok = false;
      else
        C3D_TexSetFilter(&g_mos_tex[l][p], GPU_NEAREST, GPU_NEAREST);
    }
  }
  if (!TexInitCpuWritten(&g_atlas, kAtlasSize, kAtlasSize, GPU_RGBA5551))
    return false;
  C3D_TexSetFilter(&g_atlas, GPU_NEAREST, GPU_NEAREST);
  // Mode 7 textures in main memory: VRAM is better left to the layer textures, and the
  // CPU writes these every mode 7 frame.
  g_m7_ok = C3D_TexInit(&g_m7_tex[0], kTargetSize, kTargetSize, GPU_RGBA5551) &&
            C3D_TexInit(&g_m7_tex[1], kTargetSize, kTargetSize, GPU_RGBA5551);
  for (int i = 0; i < 2 && g_m7_ok; i++)
    C3D_TexSetFilter(&g_m7_tex[i], GPU_NEAREST, GPU_NEAREST);
  g_inited = true;
  return true;
}

// ---------------------------------------------------------------------------
// Preparing a frame (CPU work)

// Mode 7 BG1 for the lines of band b (the Ppu holds the band's registers), into the
// current mode 7 texture: the same math as PpuDrawBackground_mode7 in ppu_fast.c /
// upstream ppu.c, mosaic included, so it's exact. Windows are left to the GPU (span quads).
// Color index 0 is transparent (alpha 0).
// Mode 7 characters whose 64 pixels are all color 0 (transparent).
static bool g_m7_char_empty[256];
// Bit rx of g_m7_region_empty[ry]: the 8x8 tiles (64x64 texels) of region (rx, ry) of the
// 1024x1024 plane all use empty characters.
static uint16 g_m7_region_empty[16];
static uint32 g_m7_tables_frame;  // g_frame_no of the last update, 0 = never

// Mode 7 data is VRAM words 0-0x3FFF: tilemap in the low bytes, characters in the high
// bytes (char t = words t*64.., = 16-byte diff blocks t*8..t*8+7). Brought up to date
// from the diff's per-block frame stamps, which also covers changes made during frames
// that weren't mode 7 (e.g. while a boss room loads).
static bool Mode7RegionEmpty(const Ppu *ppu, int rx, int ry) {
  for (int ty = ry * 8; ty < ry * 8 + 8; ty++)
    for (int tx = rx * 8; tx < rx * 8 + 8; tx++)
      if (!g_m7_char_empty[ppu->vram[ty * 128 + tx] & 0xff])
        return false;
  return true;
}

static void UpdateMode7Tables(const Ppu *ppu) {
  uint32 since = g_m7_tables_frame;
  bool rebuild_all = since == 0;  // also when a character turned empty / non-empty
  uint16 dirty_regions[16] = { 0 };
  for (int t = 0; t < 256; t++) {
    bool dirty = since == 0;
    for (int k = 0; k < 8; k++) {
      if (g_vram_mod[t * 8 + k] > since) {
        // Block t*8+k holds tilemap entries (words) 8(t*8+k).. : 8 tiles in one region.
        int word = (t * 8 + k) * 8;
        dirty_regions[word >> 10] |= 1 << ((word & 127) >> 3);
        dirty = true;
      }
    }
    if (!dirty)
      continue;
    const uint16 *w = &ppu->vram[t * 64];
    uint16 bits = 0;
    for (int i = 0; i < 64; i++)
      bits |= w[i];
    bool empty = (bits & 0xff00) == 0;
    rebuild_all |= empty != g_m7_char_empty[t];
    g_m7_char_empty[t] = empty;
  }
  g_m7_tables_frame = g_frame_no;
  for (int ry = 0; ry < 16; ry++) {
    uint16 todo = rebuild_all ? 0xffff : dirty_regions[ry];
    for (int rx = 0; todo; rx++, todo >>= 1) {
      if (!(todo & 1))
        continue;
      uint16 bit = 1 << rx;
      g_m7_region_empty[ry] = Mode7RegionEmpty(ppu, rx, ry) ? g_m7_region_empty[ry] | bit
                                                           : g_m7_region_empty[ry] & ~bit;
    }
  }
}

// Mode 7 line parameters (lines 1..224), set up per band by SetupMode7Band, then drawn
// block by block by RenderMode7Lines.
typedef struct M7Line {
  bool on, mosaic, char_fill;
  uint8 mosaic_size;
  uint32 x, y, dx, dy;  // position at screen x = 0 and step per pixel (8.8 fixed point)
  uint32 outside;       // positions above this are outside the plane
} M7Line;
static M7Line g_m7_lines[kMaxH + 1];
// Per texture: bit tx of g_m7_blank[t][ty] = block (tx, ty) is known to be all zero.
static uint32 g_m7_blank[2][kTargetSize / 8];

// The same math as PpuDrawBackground_mode7 in ppu_fast.c / upstream ppu.c, so it's exact.
static void SetupMode7Band(const Band *b, const Ppu *ppu) {
  int hScroll = ((int16_t)(ppu->m7matrix[6] << 3)) >> 3;
  int vScroll = ((int16_t)(ppu->m7matrix[7] << 3)) >> 3;
  int xCenter = ((int16_t)(ppu->m7matrix[4] << 3)) >> 3;
  int yCenter = ((int16_t)(ppu->m7matrix[5] << 3)) >> 3;
  int clippedH = hScroll - xCenter;
  int clippedV = vScroll - yCenter;
  clippedH = (clippedH & 0x2000) ? (clippedH | ~1023) : (clippedH & 1023);
  clippedV = (clippedV & 0x2000) ? (clippedV | ~1023) : (clippedV & 1023);
  // (Boss rooms leave BG1's mosaic bit on with size 1, which is the same as no mosaic.)
  int mosaic_size = PPU_mosaicSize(ppu);
  bool mosaic = PPU_mosaicEnabled(ppu, 0) && mosaic_size > 1;
  bool xflip = PPU_m7xFlip(ppu);
  for (int r = b->y0; r < b->y1; r++) {
    M7Line *l = &g_m7_lines[r + 1];  // (picture row r; its window line: r + 1 - g_vt)
    int line = r + 1 - g_vt;
    int y = mosaic ? ppu->mosaicModulo[IntClamp(line, 0, 255)] : line;
    uint32 ry = PPU_m7yFlip(ppu) ? 255 - y : y;
    l->x = (ppu->m7matrix[0] * clippedH & ~63) + (ppu->m7matrix[1] * ry & ~63) +
           (ppu->m7matrix[1] * clippedV & ~63) + (xCenter << 8);
    l->y = (ppu->m7matrix[2] * clippedH & ~63) + (ppu->m7matrix[3] * ry & ~63) +
           (ppu->m7matrix[3] * clippedV & ~63) + (yCenter << 8);
    if (xflip)
      l->x += ppu->m7matrix[0] * 255, l->y += ppu->m7matrix[2] * 255;
    l->dx = xflip ? -ppu->m7matrix[0] : ppu->m7matrix[0];
    l->dy = xflip ? -ppu->m7matrix[2] : ppu->m7matrix[2];
    l->outside = PPU_m7largeField(ppu) ? 0x3ffff : 0xffffffff;
    l->char_fill = PPU_m7charFill(ppu) != 0;
    l->mosaic = mosaic, l->mosaic_size = mosaic_size;
    l->on = true;
  }
}

static inline uint16 Mode7Pixel(const uint16 *vram, uint32 xpos, uint32 ypos, const M7Line *l) {
  int tile;
  if ((uint32)(xpos | ypos) > l->outside) {
    if (!l->char_fill)
      return 0;
    tile = 0;
  } else {
    tile = vram[(ypos >> 11 & 0x7f) * 128 + (xpos >> 11 & 0x7f)] & 0xff;
  }
  uint8 pixel = vram[tile * 64 + (ypos >> 8 & 7) * 8 + (xpos >> 8 & 7)] >> 8;
  return pixel ? g_pal5551[pixel] : 0;
}

// Whether 8 pixels from (x, y) on are all transparent, cheaply: the mapping is affine, so
// if both ends are in the same tile (inside the plane), or past the same edge of the
// 1024x1024 plane, all 8 are; then only that tile's character (or character 0) counts.
static inline bool Mode7GroupEmpty(const uint16 *vram, uint32 x, uint32 y, const M7Line *l) {
  uint32 xb = x + l->dx * 7, yb = y + l->dy * 7;
  if ((uint32)(x | y) <= l->outside && (uint32)(xb | yb) <= l->outside) {
    if ((((x ^ xb) | (y ^ yb)) >> 11 & 0x7f) == 0)  // one tile
      return g_m7_char_empty[vram[(y >> 11 & 0x7f) * 128 + (x >> 11 & 0x7f)] & 0xff];
    // Several tiles (scaled down, or a tile edge): the 64x64-texel regions of both ends.
    // A segment between two adjacent regions (also diagonally) stays inside the 2x2 box.
    int32 ax = (int32)x >> 14, bx = (int32)xb >> 14, ay = (int32)y >> 14, by = (int32)yb >> 14;
    if (bx - ax > 1 || ax - bx > 1 || by - ay > 1 || ay - by > 1)
      return false;
    uint16 cols = 1 << (ax & 15) | 1 << (bx & 15);
    return (g_m7_region_empty[ay & 15] & cols) == cols && (g_m7_region_empty[by & 15] & cols) == cols;
  }
  return l->outside == 0x3ffff && (!l->char_fill || g_m7_char_empty[0]) &&
         (((int32)x < 0 && (int32)xb < 0) || ((int32)x > 0x3ffff && (int32)xb > 0x3ffff) ||
          ((int32)y < 0 && (int32)yb < 0) || ((int32)y > 0x3ffff && (int32)yb > 0x3ffff));
}

// Mode 7 BG1 of all lines set up, into the current mode 7 texture (color index 0 =
// alpha 0). Each 8x8 texture block is built on the stack and written with one 128-byte
// copy, or not at all if it's blank and the texture already has it blank: on hardware,
// scattered 16-bit stores straight into the texture cost ~10 ms a frame (each one a
// separate memory write; Azahar doesn't show this). Windows are left to the GPU.
static void RenderMode7Lines(const Ppu *ppu) {
  const uint16 *vram = ppu->vram;
  C3D_Tex *tex = &g_m7_tex[g_m7_cur];
  uint32 *blank = g_m7_blank[g_m7_cur];
  uint8 *written0 = NULL, *written1 = NULL;
  static uint16 mosaic_rows[8][kScreenW];
  for (int ty = 0; ty < g_vh / 8; ty++) {
    const M7Line *lines = &g_m7_lines[ty * 8 + 1];  // texture row r = line - 1
    uint32 x[8], y[8];
    bool any_on = false;
    for (int i = 0; i < 8; i++) {
      const M7Line *l = &lines[i];
      if (!l->on)
        continue;
      any_on = true;
      x[i] = l->x, y[i] = l->y;
      if (l->mosaic) {  // whole row first: mosaic blocks don't line up with texture blocks
        int w = l->mosaic_size;
        uint32 xp = l->x, yp = l->y;
        for (int sx = 0; sx < kScreenW; sx += w, xp += l->dx * w, yp += l->dy * w) {
          uint16 c = Mode7Pixel(vram, xp, yp, l);
          for (int k = 0; k < w && sx + k < kScreenW; k++)
            mosaic_rows[i][sx + k] = c;
        }
      }
    }
    if (!any_on)
      continue;
    for (int tx = 0; tx < kScreenW / 8; tx++) {
      uint64_t blk64[16];  // one 8x8 block, Z-ordered
      uint16 *blk = (uint16 *)blk64;
      memset(blk64, 0, sizeof(blk64));
      uint32 any = 0;
      for (int i = 0; i < 8; i++) {
        const M7Line *l = &lines[i];
        if (!l->on)
          continue;
        const uint8 *z = &g_morton[(kTexFlipRows ? 7 - i : i) * 8];
        if (l->mosaic) {
          for (int k = 0; k < 8; k++)
            any |= blk[z[k]] = mosaic_rows[i][tx * 8 + k];
          continue;
        }
        uint32 xp = x[i], yp = y[i];
        x[i] += l->dx * 8, y[i] += l->dy * 8;
        if (Mode7GroupEmpty(vram, xp, yp, l))
          continue;
        for (int k = 0; k < 8; k++, xp += l->dx, yp += l->dy)
          any |= blk[z[k]] = Mode7Pixel(vram, xp, yp, l);
      }
      uint32 bit = 1u << tx;
      if (!any && (blank[ty] & bit))
        continue;  // already blank in this texture
      uint8 *dst = (uint8 *)TexBlock(tex, kTargetSize / 8, kTargetSize / 8, tx, ty);
      memcpy(dst, blk64, sizeof(blk64));
      blank[ty] = any ? blank[ty] & ~bit : blank[ty] | bit;
      if (!written0 || dst < written0) written0 = dst;
      if (!written1 || dst + sizeof(blk64) > written1) written1 = dst + sizeof(blk64);
    }
  }
  if (written0)
    svcStoreProcessDataCache(CUR_PROCESS_HANDLE, (u32)written0, written1 - written0);
}

// 3D: BG1 blocks with their own depth (Stereo_Bg1BlockDepth: nets, vines, decorations),
// looked up once per frame for the blocks around the view; g_block_levels: the depths
// that occur, far to near (BG1 is drawn in those groups, then the rest).
enum { kBlockCols = 35, kBlockRows = 20 };  // (columns: enough for the widest view; g_block_cols are in use)
static int g_block_cols = 26;
static int8 g_block_depth[kBlockRows][kBlockCols];
static int g_block_x0, g_block_y0;      // level pixel of g_block_depth[0][0]
static int g_block_l1x, g_block_l1y;    // layer 1's level position (RAM)
static int8 g_block_levels[4];
static int g_num_block_levels;
static bool g_block_berries;            // some block is a berry (kStereoBerry)
static int g_berry_depth;               // their bushes' depth
static bool g_block_empty[kBlockRows][kBlockCols];  // air (block 0x025)
// A block with a depth that has a non-empty play-layer block left (L) or right (R) of it:
// in the strip that opens between the two when the block moves away from that neighbour
// (a bush against a house or a castle wall), its own pixels are drawn at the play layer,
// so no gap shows (and only there: elsewhere the copy would double its outline).
enum { kBlockBackfillL = 0x08, kBlockBackfillR = 0x10, kBlockBackfill = 0x18 };
typedef struct BackfillCell { int8 r, c; uint8 flags; } BackfillCell;
static BackfillCell g_backfill[32];
static int g_num_backfill;
// Blocks with two depths (Stereo_Bg1BlockSplit: the forest canopy where a trunk comes out
// from under it): marked kBlockSplit in g_block_depth, so no group draws them; AddSplitBlocks
// draws their lower part (rows a[y]..z[y]) with the group of `depth` and the rest with the
// play layer. The rows come from the block's pixels, the first time a frame draws it.
enum { kBlockSplit = 0x20 };  // (kStereoNearDecor's bit, free once BuildBlockDepths resolved it)
// edge: rows where the block's column at the part's side (0 or 15) is black (its outline);
// inner: rows where the column next to it (1 or 14) is. side != 0: an edge cell
// (Stereo_Bg1BlockEdge: leaves beside a trunk at `depth` on that side, no part of their
// own; their column on that side, black from the top, is the trunk's outline as well).
typedef struct SplitCell {
  int8 r, c, depth, side;
  bool rows_ok;
  uint8 a[16], z[16];
  uint16 edge, inner;
} SplitCell;
static SplitCell g_split[16];
static int g_num_split;
static int16 g_block_num[kBlockRows][kBlockCols];  // the block numbers (-1: none)

static void BuildBlockDepths(void) {
  g_num_block_levels = 0;
  g_block_berries = false;
  g_num_backfill = 0;
  g_num_split = 0;
  if (!Stereo_HasBlockDepths())
    return;
  Stereo_Layer1Position(&g_block_l1x, &g_block_l1y);
  // Around the view (widescreen: g_vl left of the SNES window, g_vw wide) and its 3D shifts.
  g_block_x0 = (g_block_l1x - g_vl - 2 * kStereoMaxShift - 16) & ~15;
  g_block_cols = (g_vw + 160) / 16;
  g_block_y0 = (g_block_l1y - g_vt - 16) & ~15;
  for (int r = 0; r < kBlockRows; r++) {
    for (int c = 0; c < g_block_cols; c++) {
      int lx = g_block_x0 + c * 16, ly = g_block_y0 + r * 16;
      g_block_depth[r][c] = Stereo_Bg1BlockDepth(lx, ly);
      int blk = Stereo_Bg1Block(lx, ly), split = Stereo_Bg1BlockSplit(blk);
      g_block_empty[r][c] = blk == 0x25;
      if (split && !g_block_depth[r][c] && g_num_split < (int)countof(g_split))
        g_split[g_num_split++] = (SplitCell){ (int8)r, (int8)c, (int8)split, 0, false };
      g_block_num[r][c] = (int16)blk;
    }
  }
  // kStereoNearDecor blocks take their depth when connected (4-neighbours, through more
  // of them) to a plain block of that depth, else 0: grown from the decorations out.
  for (bool changed = true; changed;) {
    changed = false;
    for (int r = 0; r < kBlockRows; r++) {
      for (int c = 0; c < g_block_cols; c++) {
        int raw = g_block_depth[r][c];
        if (!(raw & kStereoNearDecor))
          continue;
        int d = raw & ~kStereoNearDecor;
        for (int i = 0; i < 4; i++) {
          int rr = r + (i == 0) - (i == 1), cc = c + (i == 2) - (i == 3);
          if (rr >= 0 && rr < kBlockRows && cc >= 0 && cc < g_block_cols && g_block_depth[rr][cc] == d) {
            g_block_depth[r][c] = d, changed = true;
            break;
          }
        }
      }
    }
  }
  for (int r = 0; r < kBlockRows; r++)
    for (int c = 0; c < g_block_cols; c++)
      if (g_block_depth[r][c] & kStereoNearDecor)
        g_block_depth[r][c] = 0;
  for (int r = 0; r < kBlockRows; r++) {
    for (int c = 0; c < g_block_cols; c++) {
      int raw = g_block_depth[r][c];
      if (raw & kStereoBerry) {
        // A berry goes with its bush only next to one (a decoration block of its depth);
        // in a tree at the play layer (Forest of Illusion) the whole block stays there.
        int d = raw & ~kStereoBerry;
        bool bush = false;
        for (int i = 0; i < 4; i++) {
          int rr = r + (i == 0) - (i == 1), cc = c + (i == 2) - (i == 3);
          bush |= rr >= 0 && rr < kBlockRows && cc >= 0 && cc < g_block_cols && g_block_depth[rr][cc] == d;
        }
        if (!bush)
          g_block_depth[r][c] = raw = 0;
      }
      if (raw & kStereoBerry)
        g_block_berries = true, g_berry_depth = raw & ~kStereoBerry;
      int d = raw & ~kStereoBerry;
      if (!d)
        continue;
      int k = 0;
      while (k < g_num_block_levels && g_block_levels[k] != d)
        k++;
      if (k == g_num_block_levels && k < (int)countof(g_block_levels)) {
        // insert, keeping them sorted far to near
        int i = g_num_block_levels++;
        while (i > 0 && g_block_levels[i - 1] < d)
          g_block_levels[i] = g_block_levels[i - 1], i--;
        g_block_levels[i] = d;
      }
    }
  }
  for (int r = 0; r < kBlockRows; r++) {
    for (int c = 1; c + 1 < g_block_cols; c++) {
      int d = g_block_depth[r][c] & ~(kStereoBerry | kBlockBackfill);
      if (d <= 0)
        continue;
      int flags = 0;
      for (int n = c - 1; n <= c + 1; n += 2)
        if (!(g_block_depth[r][n] & ~(kStereoBerry | kBlockBackfill)) && !g_block_empty[r][n])
          flags |= n < c ? kBlockBackfillL : kBlockBackfillR;
      if (flags && g_num_backfill < (int)countof(g_backfill)) {
        g_block_depth[r][c] |= flags;
        g_backfill[g_num_backfill++] = (BackfillCell){ r, c, flags };
      }
    }
  }
  // Split blocks: drawn apart from the groups (to their neighbours they count as play
  // layer blocks, as before), the lower part with the group of its depth.
  // (No room for another group: the whole block at the play layer, as before.)
  // Edge cells (Stereo_Bg1BlockEdge): leaves next to a trunk of their depth, only where an
  // eye moves the trunk away from them by 2 px or more (else as before); that trunk's
  // backfill strip toward them goes (it drew the trunk's outline a second time beside the
  // moved trunk).
  for (int r = 0; r < kBlockRows; r++) {
    for (int c = 0; c < g_block_cols && g_num_split < (int)countof(g_split); c++) {
      int side = 0, d = g_block_depth[r][c] ? 0 : Stereo_Bg1BlockEdge(g_block_num[r][c], &side);
      int nc = c + side, out = 0;
      if (!d || nc < 0 || nc >= g_block_cols ||
          (g_block_depth[r][nc] & ~(kStereoBerry | kBlockBackfill)) != d)
        continue;
      for (int eye = 0; eye < 2; eye++)
        out = IntMax(out, side * (Stereo_EyeShift(d, eye) - Stereo_EyeShift(0, eye)));
      if (out < 2)
        continue;
      uint8 flag = side > 0 ? kBlockBackfillL : kBlockBackfillR;
      g_block_depth[r][nc] &= ~flag;
      for (int j = 0; j < g_num_backfill; j++)
        if (g_backfill[j].r == r && g_backfill[j].c == nc)
          g_backfill[j].flags &= ~flag;
      g_split[g_num_split++] = (SplitCell){ (int8)r, (int8)c, (int8)d, (int8)side, false };
    }
  }
  int n = 0;
  for (int i = 0; i < g_num_split; i++) {
    const SplitCell *f = &g_split[i];
    int k = 0;
    while (k < g_num_block_levels && g_block_levels[k] != f->depth)
      k++;
    if (k == g_num_block_levels) {
      if (k == (int)countof(g_block_levels))
        continue;
      int j = g_num_block_levels++;
      while (j > 0 && g_block_levels[j - 1] < f->depth)
        g_block_levels[j] = g_block_levels[j - 1], j--;
      g_block_levels[j] = f->depth;
    }
    g_block_depth[f->r][f->c] = kBlockSplit;
    g_split[n++] = *f;
  }
  g_num_split = n;
}

static inline int BlockDepthAt(int lx, int ly) {
  int c = (lx - g_block_x0) >> 4, r = (ly - g_block_y0) >> 4;
  if (lx < g_block_x0 || ly < g_block_y0 || c >= g_block_cols || r >= kBlockRows)
    return 0;
  return g_block_depth[r][c];
}

// AddLayerBand's block filter: `only` = a depth, -2 = the berry blocks, -3 / -4 = the
// kBlockBackfillL / kBlockBackfillR blocks.
static inline bool BlockOnly(int raw, int only) {
  return only == -2 ? (raw & kStereoBerry) != 0 : only == -3 ? (raw & kBlockBackfillL) != 0 :
         only == -4 ? (raw & kBlockBackfillR) != 0 : (raw & ~(kStereoBerry | kBlockBackfill)) == only;
}

// Berry blocks drawn again at the play layer: only what isn't the bushes' bright green.
// Alpha = (R + B + (1 - G)) x texture alpha, then the alpha test: bright green (R = B = 0,
// G > ~0.5) fails, the berry, its outline and highlight pass. `fill` != 0: those pixels
// in that color (RGBA8, 0xAABBGGRR) instead of the texture's: the bush's green where the
// berry was, in the bush's own picture.
static void TexEnvBerryKey(u32 fill) {
  C3D_TexEnv *env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_RGB, fill ? GPU_CONSTANT : GPU_TEXTURE0, 0, 0);
  C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
  if (fill)
    C3D_TexEnvColor(env, fill);
  C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_TEXTURE0, 0);
  C3D_TexEnvOpAlpha(env, GPU_TEVOP_A_SRC_R, GPU_TEVOP_A_SRC_B, 0);
  C3D_TexEnvFunc(env, C3D_Alpha, GPU_ADD);
  env = C3D_GetTexEnv(1);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, GPU_TEXTURE0, 0);
  C3D_TexEnvOpAlpha(env, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_ONE_MINUS_SRC_G, 0);
  C3D_TexEnvFunc(env, C3D_Alpha, GPU_ADD);
  env = C3D_GetTexEnv(2);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, GPU_TEXTURE0, 0);
  C3D_TexEnvOpAlpha(env, GPU_TEVOP_A_SRC_ALPHA, GPU_TEVOP_A_SRC_ALPHA, 0);
  C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
  C3D_AlphaTest(true, GPU_GREATER, 130);
}

static void TexEnvBerryKeyEnd(void) {
  C3D_TexEnvInit(C3D_GetTexEnv(1));
  C3D_TexEnvInit(C3D_GetTexEnv(2));
  Gpu_TexEnvTexture();
  C3D_AlphaTest(true, GPU_GREATER, 0);
}

// A BG scroll register (10 bits) as a level position, using the game's own (RAM) position
// of that layer for the bits above.
static int FullScroll(int reg, int pos) {
  int d = (int)(reg & 1023) - (pos & 1023);
  d = ((d + 512) & 1023) - 512;
  return pos + d;
}

static const Ppu *g_draw_ppu;

// The bushes' green around the berries: color 11 of the berry tiles (0x80/0x81/0x90/0x91)
// in every berry color's palette row (2-4), 0x0320 in all levels checked.
enum { kBerryGreen = 2 * 16 + 11 };

// That green as RGBA8.
static u32 BerryGreen(void) {
  uint16 c = g_draw_ppu->cgram[kBerryGreen];
  return 0xff000000u | (c >> 10 & 31) << 19 | (c >> 5 & 31) << 11 | (c & 31) << 3;
}

#define FAIL(reason) do { g_gpu_ppu_stats.fail_reason = reason; return false; } while (0)

// PpuFast_LoadLineState without the line's CGRAM (512 bytes): for code that reads only
// registers (the band analysis gets the CGRAM snapshot separately).
static inline void LoadLineRegs(Ppu *ppu, const PpuCapturedFrame *f, int line) {
  memcpy(&ppu->inidisp, f->lines[line].regs, PPU_SAVESTATE_REGS_SIZE);
}

// Whether two lines' registers are the same, a word at a time (224 lines a frame; memcmp
// went byte by byte).
typedef uint32 __attribute__((may_alias)) AliasU32;
static inline bool LineRegsEqual(const PpuLineState *a, const PpuLineState *b) {
  _Static_assert(PPU_SAVESTATE_REGS_SIZE % 4 == 0, "registers compared as words");
  const AliasU32 *x = (const AliasU32 *)a->regs, *y = (const AliasU32 *)b->regs;
  uint32 d = 0;
  for (int i = 0; i < PPU_SAVESTATE_REGS_SIZE / 4; i++)
    d |= x[i] ^ y[i];
  return d == 0;
}

static bool SpansEqual(const Spans *a, const Spans *b);

// Whether band b can join band a: everything but the color window the same (and not mode
// 7, whose lines have their own matrices).
static bool SameButColorWindow(const Band *a, const Band *b) {
  if (a->m7 || b->m7 || a->y1 != b->y0 || a->blank != b->blank || a->brightness != b->brightness ||
      a->enabled != b->enabled || a->backdrop != b->backdrop || a->main != b->main || a->sub != b->sub ||
      a->bg3prio != b->bg3prio || a->math_on != b->math_on || a->use_sub != b->use_sub ||
      a->half != b->half || a->subtract != b->subtract || a->math_layers != b->math_layers ||
      a->fixed != b->fixed || a->mosaic_n != b->mosaic_n || a->mosaic_layers != b->mosaic_layers ||
      a->hud != b->hud || a->piece_set != b->piece_set || a->m7_step != b->m7_step || a->alt != b->alt ||
      a->l3_off != b->l3_off || a->l3_hidden != b->l3_hidden)
    return false;
  for (int l = 0; l < 3; l++)
    if (a->hscroll[l] != b->hscroll[l] || a->vscroll[l] != b->vscroll[l])
      return false;
  for (int screen = 0; screen < 2; screen++)
    for (int l = 0; l < 5; l++)
      if (l != 3 && !SpansEqual(&a->vis[screen][l], &b->vis[screen][l]))
        return false;
  return true;
}

// The rows' color windows into g_row_clip / g_row_nomath, then the bands that differ only
// in them merged.
static void MergeColorWindowBands(void) {
  int n = 0;
  for (int i = 0; i < g_num_bands; i++) {
    Band *b = &g_bands[i];
    for (int y = b->y0; y < b->y1; y++)
      g_row_clip[y] = b->clip, g_row_nomath[y] = b->nomath;
    if (n && SameButColorWindow(&g_bands[n - 1], b)) {
      Band *a = &g_bands[n - 1];
      a->y1 = b->y1;
      a->any_clip |= b->clip.n != 0, a->any_nomath |= b->nomath.n != 0;
      continue;
    }
    if (n != i)
      g_bands[n] = *b;
    g_bands[n].any_clip = b->clip.n != 0, g_bands[n].any_nomath = b->nomath.n != 0;
    n++;
  }
  g_num_bands = n;
}

// Colors during the frame: the backdrop may change from line to line (each band has its
// own); the others may switch between two sets (a ROM hack's status bar with its own
// colors, set by its IRQ: Mario is Missing's bottom HUD, JUMP½'s layouts), as long as the
// sprites' (128-255) stay. The set most lines have is the frame's; g_line_alt marks the
// lines with the other (g_alt_cgram), whose layers are drawn from slots decoded with it
// where that set differs in the colors the layer's tiles use (2-bit: 0-31, 4-bit: 0-127).
static uint8 g_line_alt[kScreenH + 1];
static const uint16 *g_alt_cgram;
static bool g_alt_diff2, g_alt_diff4;

static bool SplitPalettes(const PpuCapturedFrame *f, const uint16 **cgram) {
  uint8 group[kPpuMaxCgramSnapshots];
  int other = -1, lines[2] = { 0, 0 };
  *cgram = f->cgram[0], g_alt_cgram = NULL;
  memset(g_line_alt, 0, sizeof(g_line_alt));
  for (int s = 0; s < f->num_cgram; s++) {
    if (s == 0 || !memcmp(&f->cgram[s][1], &f->cgram[0][1], 255 * sizeof(uint16)))
      group[s] = 0;
    else if (other < 0 || !memcmp(&f->cgram[s][1], &f->cgram[other][1], 255 * sizeof(uint16)))
      group[s] = 1, other = other < 0 ? s : other;
    else
      return false;
  }
  if (other < 0)
    return true;
  if (memcmp(&f->cgram[other][128], &f->cgram[0][128], 128 * sizeof(uint16)))
    return false;  // the sprites' colors
  for (int line = 1; line <= kScreenH; line++)
    lines[group[f->lines[line].cgram_index]]++;
  int alt_group = lines[1] > lines[0] ? 0 : 1;
  const uint16 *base = f->cgram[alt_group ? 0 : other], *alt = f->cgram[alt_group ? other : 0];
  for (int line = 1; line <= kScreenH; line++)
    g_line_alt[line] = group[f->lines[line].cgram_index] == alt_group;
  g_alt_diff2 = g_alt_diff4 = false;
  for (int i = 1; i < 128; i++) {
    if (base[i] != alt[i]) {
      g_alt_diff4 |= (i & 15) != 0;
      g_alt_diff2 |= i < 32 && (i & 3);
    }
  }
  *cgram = base, g_alt_cgram = alt;
  return true;
}

// In and under the tall view's status bar (GpuPpu_Prepare): band b without layer 3, or with
// layer 3 as band t has it (filled from line3), scrolled for its offset (vscroll).
static void HideLayer3(Band *b) {
  b->l3_hidden = (b->enabled & 4) != 0;
  b->main &= ~4, b->sub &= ~4, b->enabled &= ~4;
  b->vis[0][2].n = b->vis[1][2].n = 0;
  b->math_layers &= ~4, b->mosaic_layers &= ~4;
  b->math_on = b->math_layers != 0 && !b->blank;
}

static void TakeLayer3(Band *b, const Band *t, int vscroll) {
  b->main = (b->main & ~4) | (t->main & 4), b->sub = (b->sub & ~4) | (t->sub & 4);
  b->enabled = (b->enabled & ~4) | (t->enabled & 4);
  b->vis[0][2] = t->vis[0][2], b->vis[1][2] = t->vis[1][2];
  b->hscroll[2] = t->hscroll[2], b->vscroll[2] = (uint16)vscroll;
  b->bg3prio = t->bg3prio;
  b->math_layers = (b->math_layers & ~4) | (t->math_layers & 4);
  b->math_on = b->math_layers != 0 && !b->blank;
  b->mosaic_layers = (b->mosaic_layers & ~4) | (t->mosaic_layers & 4);
}

bool GpuPpu_Prepare(Ppu *ppu) {
  g_gpu_ppu_stats.fail_reason = "";
  if (!g_inited)
    FAIL("not initialised");
  const PpuCapturedFrame *f = PpuFast_GetCapturedFrame();
  if (f->first_line != 1 || f->last_line != kScreenH)
    FAIL("incomplete frame");
  GPROF_BEGIN();
  const uint16 *frame_cgram;
  if (!SplitPalettes(f, &frame_cgram))
    FAIL("palette changes mid-frame");

  g_frame_no++;
  g_gpu_ppu_stats.tiles_decoded = g_tiles_decoded = 0;
  int hud_rows = 0;
  g_vl = 0, g_vw = kScreenW, g_vt = 0, g_vh = kScreenH;
#ifdef SMW_WIDESCREEN
  if (g_tw >= kScreenW + g_wide_l + g_wide_r) {  // (else the targets are 256 wide: the window only)
    g_vl = g_wide_l, g_vw = kScreenW + g_wide_l + g_wide_r;
    if (g_vw != kScreenW)
      hud_rows = g_wide_hud_rows;
  }
  // The tall view, also where the picture stays 256 wide (the targets are 256 rows either way).
  if (g_wide_t + g_wide_b == kWideTallExtra)
    g_vt = g_wide_t, g_vh = kWideViewH, hud_rows = g_wide_hud_rows;
#endif

  // Look at each line through the Ppu struct (macros), then put the real state back.
  PpuFast_SaveState(ppu, &g_saved);
  bool ok = true;
  uint8 piece_set = 0;
#ifdef SMW_WIDESCREEN
  static WidePiece cur_pieces[kWideMaxPieces], prev_pieces[kWideMaxPieces];
  int cur_n = 0, prev_n = 0;
#endif
  g_num_bands = 0;
  uint8 obsel = 0;
  // The tall view's status bar (docs/ARCHITECTURE.md, "Tall view"): picture rows before
  // hud_end show layer 3 from window row p, as on the SNES (offset 0). Below them, where
  // window row p - g_vt is still one of the bar's, layer 3 is the one after the IRQ (line
  // hud_end + 1's registers) continued up, except where that shows the bar's tilemap rows
  // again (SmwWide_TallL3ShowsBar: COURSE CLEAR, messages): there no layer 3.
  int hud_end = 0;
#ifdef SMW_WIDESCREEN
  if (g_vh != kScreenH && hud_rows && hud_rows < kScreenH)
    hud_end = hud_rows;
#endif
  g_hud_end = hud_end;
  int pline = 0, pline3 = 0, pl3_off = 0;
  bool pl3_hide = false;
  for (int p = 0; p < g_vh && ok; p++) {
    // Picture row p: window line p + 1 - g_vt; above and below the window the state of its
    // first and last line (HDMA tables are made for 224 lines).
    int line = IntClamp(p + 1 - g_vt, 1, kScreenH);
    int l3_off = p < hud_end ? 0 : g_vt, w3 = p - l3_off;
    bool under = hud_end && p >= hud_end && w3 < hud_end, l3_hide = false;
    int line3 = IntClamp(under ? hud_end + 1 : w3 + 1, 1, kScreenH);
#ifdef SMW_WIDESCREEN
    if (under)
      l3_hide = SmwWide_TallL3ShowsBar(f->lines[hud_end].regs, f->lines[hud_end + 1].regs, w3 + 1);
#endif
    const PpuLineState *ls = &f->lines[line];
    bool same_pieces = true;
    // Window 1 at full resolution for this picture row (smw_wide.h, "Windows"): every layer
    // of the row, layer 3 in and under the status bar too, as the picture has the shape.
    bool fine = false;
    int fx0 = 0, fx1 = 0;
#ifdef SMW_WIDESCREEN
    if ((g_vw != kScreenW || g_vh != kScreenH) &&
        SmwWide_FineWindowRow(p - g_vt, ls->regs[kRegWindow1Left], ls->regs[kRegWindow1Right], &fx0, &fx1)) {
      fine = true;
      fx0 = IntClamp(fx0 + g_vl, 0, g_vw), fx1 = IntClamp(fx1 + g_vl, 0, g_vw);
    }
#endif
#ifdef SMW_WIDESCREEN
    if (g_vw != kScreenW) {  // (the rows where layer 3's pieces change start a band)
      memset(cur_pieces, 0, sizeof(cur_pieces));
      cur_n = l3_hide ? 0 : SmwWide_Layer3Pieces(w3 >= 0 && w3 < kScreenH ? line3 - 1 : w3, cur_pieces);  // (as Layer3Row)
      same_pieces = p == 0 || (cur_n == prev_n && !memcmp(cur_pieces, prev_pieces, sizeof(cur_pieces)));
      memcpy(prev_pieces, cur_pieces, sizeof(cur_pieces)), prev_n = cur_n;
      piece_set += !same_pieces;
    }
#endif
    if (p > 0) {
      const PpuLineState *prev = &f->lines[pline];
      bool same = same_pieces && l3_off == pl3_off && l3_hide == pl3_hide &&
                  fine == g_win_fine && (!fine || (fx0 == g_win_fine_l && fx1 == g_win_fine_r)) &&
                  (line == pline || LineRegsEqual(ls, prev)) &&
                  (line3 == pline3 || (line3 == line && pline3 == pline) ||
                   LineRegsEqual(&f->lines[line3], &f->lines[pline3])) &&
                  g_line_alt[line] == g_line_alt[pline] &&
                  f->cgram[ls->cgram_index][0] == f->cgram[prev->cgram_index][0];
      pline = line, pline3 = line3, pl3_off = l3_off, pl3_hide = l3_hide;
      if (same) {
        g_bands[g_num_bands - 1].y1 = p + 1;
        continue;
      }
    }
    pline = line, pline3 = line3, pl3_off = l3_off, pl3_hide = l3_hide;
    g_win_fine = fine, g_win_fine_l = fx0, g_win_fine_r = fx1;  // (CalcWindows, for this band)
    LoadLineRegs(ppu, f, line);
    if (!LineSupported(ppu)) {
      g_gpu_ppu_stats.fail_reason = LineUnsupportedReason(ppu);
      ok = false;
      break;
    }
    if (p == 0)
      obsel = ppu->obsel;
    else if (ppu->obsel != obsel && ((ppu->screenEnabled[0] | ppu->screenEnabled[1]) & 0x10))
      ok = false, g_gpu_ppu_stats.fail_reason = "OBSEL changes mid-frame";
    Band *b = &g_bands[g_num_bands++];
    b->y0 = p, b->y1 = p + 1, b->line = line, b->line3 = line3, b->l3_off = l3_off;
    b->hud = false, b->piece_set = piece_set, b->alt = g_line_alt[line], b->l3_hidden = false;
#ifdef SMW_WIDESCREEN
    b->hud = g_vw != kScreenW && cur_n != 0;
#endif
    FillBand(b, ppu, f->cgram[ls->cgram_index]);
    memset(b->slot, 0, sizeof(b->slot));
    if (l3_hide) {
      HideLayer3(b);
    } else if (line3 != line || l3_off != g_vt) {
      LoadLineRegs(ppu, f, line3);
      if (!LineSupported(ppu)) {
        g_gpu_ppu_stats.fail_reason = LineUnsupportedReason(ppu);
        ok = false;
        break;
      }
      Band t = *b;
      FillBand(&t, ppu, f->cgram[f->lines[line3].cgram_index]);
      TakeLayer3(b, &t, ppu->vScroll[2] - l3_off);
    }
  }
  g_win_fine = false;
  PpuFast_RestoreState(ppu, &g_saved);
  GPROF_MARK(kPpuProf_GpuBands);
  if (!ok)
    return false;
  MergeColorWindowBands();
  for (int i = 0; i < g_num_bands; i++) {
    Band *b = &g_bands[i];
    Stereo_BandDepths(b->main, b->sub, b->m7, b->m7_step, &b->depth);
    memset(b->dx, 0, sizeof(b->dx));
  }
  GPROF_MARK(kPpuProf_GpuBands);

  DiffVramAndCgram(ppu, frame_cgram, g_alt_cgram);
  GPROF_MARK(kPpuProf_GpuDiff);

  // Layer textures for every BG used by a band.
  for (int i = 0; i < g_num_bands && ok; i++) {
    Band *b = &g_bands[i];
    if (b->m7 && b->alt && !b->blank) {  // (mode 7 is drawn with the frame's colors)
      ok = false, g_gpu_ppu_stats.fail_reason = "palette changes mid-frame";
      break;
    }
    if (b->blank || b->m7)
      continue;
    LoadLineRegs(ppu, f, b->line);
    for (int l = 0; l < 3; l++) {
      if (!((b->main | b->sub) & (1 << l)))
        continue;
      if (l == 2 && b->line3 != b->line)  // (in and under the tall view's status bar)
        LoadLineRegs(ppu, f, b->line3);
      bool alt = b->alt && (l == 2 ? g_alt_diff2 : g_alt_diff4);
      LayerSlot *s = GetSlot(PPU_bgTilemapAdr(ppu, l), PPU_bgTilemapWider(ppu, l) != 0,
                             PPU_bgTilemapHigher(ppu, l) != 0, PPU_bgTileAdr(ppu, l), l == 2 ? 2 : 4, alt);
      if (!s) {
        ok = false, g_gpu_ppu_stats.fail_reason = "out of layer slots";
        break;
      }
      b->slot[l] = s;
    }
  }
  PpuFast_RestoreState(ppu, &g_saved);
  GPROF_MARK(kPpuProf_GpuBands);  // (choosing the bands' layer slots)
  if (!ok)
    return false;
  // Mode 7 BG1, into the texture the GPU isn't using (the previous frame's may still be
  // being drawn).
  bool any_m7 = false;
  for (int i = 0; i < g_num_bands; i++) {
    Band *b = &g_bands[i];
    if (!b->m7 || b->blank || !((b->main | b->sub) & 1))
      continue;
    if (!any_m7)
      memset(g_m7_lines, 0, sizeof(g_m7_lines));
    any_m7 = true;
    LoadLineRegs(ppu, f, b->line);
    SetupMode7Band(b, ppu);
  }
  if (any_m7) {
    PpuFast_RestoreState(ppu, &g_saved);
    g_m7_cur ^= 1;
    UpdateMode7Tables(ppu);
    RenderMode7Lines(ppu);
  }
  GPROF_MARK(kPpuProf_GpuMode7);
  // Sprites, with the OBJ settings of line 1. (Atlas tiles are decoded in WriteTextures.)
  g_num_atlas_pending = 0;
  PpuFast_LoadLineState(ppu, f, 1);
  ok = BuildSprites(ppu);
  PpuFast_RestoreState(ppu, &g_saved);
  GPROF_MARK(kPpuProf_GpuSprites);
  if (!ok) {
    g_gpu_ppu_stats.fail_reason = "sprite atlas collision";
    // This frame falls back to the CPU renderer, so WriteTextures won't decode the tiles
    // queued so far: unmark them, or later GPU frames would show their old pixels.
    for (int i = 0; i < g_num_atlas_pending; i++)
      g_atlas_stamp[g_atlas_pending[i].slot] = 0;
    g_num_atlas_pending = 0;
  }
  g_draw_ppu = ppu;
  BuildBlockDepths();

  g_gpu_ppu_stats.tiles_decoded = g_tiles_decoded;
  g_gpu_ppu_stats.bands = g_num_bands;
  g_gpu_ppu_stats.sprite_quads = g_num_sprite_quads;
  return ok;
}

// ---------------------------------------------------------------------------
// Drawing (GPU)

static u32 ColorFromSnes(uint16 c, uint8 a) {
  int r = c & 0x1f, g = c >> 5 & 0x1f, b = c >> 10 & 0x1f;
  return Gpu_Rgba(r << 3 | r >> 2, g << 3 | g >> 2, b << 3 | b >> 2, a);
}

// The same, times k / 255 (depth cues: a dimmed backdrop or fixed color).
static u32 ColorFromSnesDim(uint16 c, uint8 a, uint8 k) {
  if (k == 255)
    return ColorFromSnes(c, a);
  int r = c & 0x1f, g = c >> 5 & 0x1f, b = c >> 10 & 0x1f;
  r = r << 3 | r >> 2, g = g << 3 | g >> 2, b = b << 3 | b >> 2;
  return Gpu_Rgba((r * k + 127) / 255, (g * k + 127) / 255, (b * k + 127) / 255, a);
}

static bool SpansEqual(const Spans *a, const Spans *b) {
  if (a->n != b->n)
    return false;
  for (int k = 0; k < a->n; k++)
    if (a->x0[k] != b->x0[k] || a->x1[k] != b->x1[k])
      return false;
  return true;
}

// Whether band b, right below band a, has layer l (0-2 BG, 4 OBJ) drawn the same way on
// that screen: then both are drawn as one strip. With windows changing every line (a
// spotlight is the color window) there are 100+ one-line bands whose layers are all the
// same.
static bool SameLayerDraw(const Band *a, const Band *b, int l, int screen, int cls) {
  if (!SpansEqual(&a->vis[screen][l], &b->vis[screen][l]) || a->dx[cls] != b->dx[cls] ||
      a->cue[cls] != b->cue[cls])
    return false;
  if (l == 2 && (a->hud != b->hud || a->piece_set != b->piece_set))
    return false;
  return l == 4 || (a->hscroll[l] == b->hscroll[l] && a->vscroll[l] == b->vscroll[l]);
}

// ---------------------------------------------------------------------------
// Depth cues (3D): the backgrounds dimmed and blurred in proportion to how deep they
// appear (DISPLAY page 3D DIMMING / 3D BLUR). Which layers and
// sprites are backgrounds, and their cue level (0-kStereoCueMax), come from stereo_3ds.c.
//  - Dimming: the texture combiner multiplies the color by a constant, in the passes that
//    draw the background anyway (layers, mosaic layers; background sprites as they go
//    into the OBJ texture). Nothing extra is drawn.
//  - Blur: the layer texture sampled twice with bilinear filtering, half a texel apart
//    diagonally at most (texture units 0 and 1, offsets in the vertex shader), averaged:
//    a soft 3x3 blur. The layer textures' transparent texels are 0 (alpha and color), so
//    the result is premultiplied and blended "over" what's under it. Without texture unit
//    1 (Gpu_CanUseTexUnit1), one bilinear tap.
// Cue level 0 is drawn with exactly the commands used without the cues (3D off, slider at
// 0: the 2D picture is unchanged).
enum { kCueDimMax = 102 };      // dimming at kStereoCueMax: 40 % (of 255)
static const float kCueBlurMax = 0.5f;  // tap offset at kStereoCueMax, texels (more ghosts)
static bool g_cue_dim, g_cue_blur;  // this frame: the settings, while it's drawn in 3D
static int g_blur_test;  // this frame's blur variant (kGpuTest_Blur* bits, with g_gpu_skip's)
static bool g_cue_blur_any;         // some band's background is blurred
static bool g_back_dim_any;         // some band's backdrop is dimmed (Band.back_k)
// What the combiner, blending and texture units are set up for (SetCue): cue level 0 =
// plain (Gpu_TexEnvTexture, blending replace, one unit, no offsets); `blur` = the texture
// set to bilinear filtering and bound to both units.
static struct { int cue; C3D_Tex *blur; bool alpha_cut; } g_env;
static bool g_layer_blur;           // AddLayerBand draws for the blur (g_env.blur set)
static int g_env_haze;              // the combiner stage SetCue set up for the haze (0: none)

// Each band's cue level per layer class, and what this frame does. Before WriteTextures.
static inline u8 CueDim(int cue) {
  return (u8)(255 - (kCueDimMax * cue + kStereoCueMax / 2) / kStereoCueMax);
}

// Each band's cue level per layer class, and what this frame does. Before WriteTextures.
// The backdrop (the sky's "fill" color: CGRAM 0, and the fixed color where color math
// adds it, e.g. a sky gradient) is dimmed with the band's deepest background on,
// in bands that have one. The fixed color only where the math adds it to
// nothing but the backdrop and BG2 backgrounds (else it would dim the play layer's math).
static void SetDepthCues(bool stereo) {
  g_cue_dim = stereo && Stereo_DimOn();
  g_cue_blur = stereo && Stereo_BlurOn() && !(g_gpu_skip & kGpuSkip_DepthBlur);
  // Old 3DS: the blur of wide pictures with one bilinear tap instead of two. With two a
  // wide 3D frame doesn't fit the 16.7 ms (measured on hardware, YI2 at full
  // slider: two taps 56 fps with or without blending, one tap 59.x, no blur 59.x).
  g_blur_test = (g_vw != kScreenW && !Settings_IsNew3ds()) ? kGpuTest_BlurOneTap : 0;
  g_cue_blur_any = g_back_dim_any = false;
  for (int i = 0; i < g_num_bands; i++) {
    Band *b = &g_bands[i];
    int deepest = 0;
    // The tall view's rows under the status bar whose layer 3 is left out (HideLayer3:
    // COURSE CLEAR, messages) have it on the SNES: the backdrop is dimmed as with it, else
    // those rows' sky was dimmed less than the rest (Vanilla Secret 3: a more saturated
    // band: the 8 rows above the bar, which have no layer 3).
    uint8 shown = b->enabled | (b->l3_hidden ? 4 : 0);
    for (int c = 0; c < kStereo_Classes; c++) {
      bool on = (g_cue_dim || g_cue_blur) && !b->blank && (b->depth.background >> c & 1);
      b->cue[c] = on ? Stereo_CueLevel(b->depth.d[c]) : 0;
      g_cue_blur_any |= g_cue_blur && b->cue[c];
      static const uint8 kClassLayer[kStereo_Classes] = { 0, 1, 1, 2, 2, 4 };  // enum StereoClass
      if (shown >> kClassLayer[c] & 1)  // (a layer the band shows)
        deepest = IntMax(deepest, b->cue[c]);
    }
    // Rows where the windows hide every layer show the backdrop alone, nothing deep: not
    // dimmed. Above and below the goal's closing circle (and the keyhole's) the backdrop
    // is black, but it was dimmed toward the haze there: bands of the haze's color above
    // and below the circle.
    if (!((b->main | b->sub) & 0x17))
      deepest = 0;
    b->back_k = b->fixed_k = 255;
    if (g_cue_dim && deepest) {
      b->back_k = CueDim(deepest);
      uint8 bg = (b->depth.background & (1 << kStereo_Bg2 | 1 << kStereo_Bg2Top)) ? 2 : 0;
      if (!(b->math_layers & 0x1f & ~bg))
        b->fixed_k = b->back_k;
      // Math with the subscreen: the fixed color is only the subscreen's backdrop, behind
      // everything on it, so it's dimmed like the backdrop whatever the math is on. Soda
      // Lake and Star World 2 (black CGRAM 0 + the water color as the fixed color, BG2 on
      // the subscreen) add BG3 to the math below the status bar, not in it: dimmed only in
      // the status bar's rows, it was a dark band there.
      else if (b->use_sub && b->sub)
        b->fixed_k = b->back_k;
      g_back_dim_any = true;
    }
  }
}

// Haze: what the dimming fades toward: not always black, but the background's most
// prominent color.
// A dimmed color is c x k + H x (1 - k), k = CueDim: the haze H is the most common color
// of the frame's background (in the bands with a dimmed one: its frontmost background
// layer pixel, else the backdrop with what the math adds: HazeSample; not the play layer
// or sprites), one color for the whole background, so all its depths fade toward the
// same tint (a mostly-sky background toward its sky). From the decoded layer textures, one
// texel every 16 pixels and lines (offset by 8 each frame: an 8 x 8 grid every 4 frames),
// into 512 color bins (3 bits per channel); every 4 frames the fullest bin wins (the old
// one stays unless the new one has 25 % more), its average color is the target, and H
// moves a quarter of the way there each frame (no jumps while scrolling). No samples (a
// background of sprites only): black, as before. Black haze adds nothing: the commands are
// then those of the dimming toward black. Costs ~250-400 texel reads per frame.
// In the Sunken Ghost Ship only (Stereo_HazeHeld), H is settled once per room instead:
// learned from its first kHazeLearnFrames frames (the first frame's estimate at once, then
// every 4 frames from all samples so far), then held until the room changes
// (Stereo_SceneKey, or a frame without a dimmed background: the blank screen between
// rooms, 3D off). Picked again all the time, it followed what the game does to its
// background mid-room: in the boo room (0x0F8) the boo swarm's fade turns the halving of
// the background's color math off and on (CGADSUB 0x70 <-> 0x24 / 0x34,
// FadingBooPaletteAnimation), the background got twice as bright, its dark grey left its
// bin, black won, and H eased to black and back with each wave: the background went
// lighter and darker. Held everywhere, it was the wrong color in other
// rooms, so everywhere else H is picked every 4 frames.
// Held, H still follows its sources: it's scaled by how far the background CGRAM entries
// of its color (those in its bin when it settled) and the sky (the backdrop with the
// math's fixed color, if in its bin; neither: the sky) have faded since (HazeFollowPalette). The goal tape's walk fades the background palettes and the
// backdrop to black (HandlePaletteFades): with H held the dimmed background faded to
// H x (1 - k) instead, a grey (Donut Plains 1: beige) background and grey bands above and
// below the closing circle. Donut Plains 1's sky is no CGRAM entry
// (a black backdrop + the fixed color, which the game fades too): followed only through
// the palette, its beige H stayed at 40 % on the black screen.
// Up to 128 CGRAM reads per frame, one per band.
enum { kHazeLearnFrames = 16 };
static struct {
  uint16 count[512];     // per bin: samples
  uint32 sum[512][3];    // ... their r, g, b (5 bits) summed
  int frames;            // frames in the bins (held rooms: the room's first ones)
  int bin;               // the target's bin (-1: none)
  int target[3];         // the target color, 8 bits per channel x 16
  int cur[3];            // H now, x 16
  bool valid;            // H is set (else the first estimate is taken as it is)
  bool settled;          // learned: H held until the room changes (Stereo_HazeHeld rooms)
  uint32 key;            // Stereo_SceneKey of the room
  uint8 pal_mask[16];    // the background CGRAM entries (0-127) H follows
  bool sky;              // ... and the sky (HazeSkySum)
  uint32 pal_sum;        // their r + g + b (5 bits) x 16 summed when H settled (0: none)
} g_haze = { .bin = -1 };
static u8 g_haze_rgb[3];  // H this frame, 8 bits per channel
// Which screen gets H: in a band whose backdrop the math adds the subscreen to, the
// subscreen (its background layers, its backdrop = the fixed color), else the main screen
// (layers and backdrop). So it's added once (a subscreen background over a hazy main
// backdrop would get H twice, or H at the backdrop's level and its own dimming).
static inline bool HazeOnSub(const Band *b) {
  return b->math_on && b->use_sub && b->sub && (b->math_layers & 0x20);
}
static bool g_haze_on;      // the run CueRun / SetCue set up next gets H (DrawPasses: HazeOnSub == sub)
static bool g_env_haze_on;  // ... what the combiner is set up for

// The frontmost opaque background pixel of band b at (x, row y) among `layers` (b->main
// or b->sub), BGR555, -1: none.
static int HazeLayers(const Band *b, int x, int y, uint8 layers) {
  // Front to back (mode 1): BG2 priority 1, BG2 priority 0, BG3 priority 1, BG3 priority 0.
  static const uint8 kOrder[4][3] = {
    { kStereo_Bg2Top, 1, 1 }, { kStereo_Bg2, 1, 0 }, { kStereo_Bg3Top, 2, 1 }, { kStereo_Bg3, 2, 0 },
  };
  for (int i = 0; i < 4; i++) {
    int c = kOrder[i][0], l = kOrder[i][1], prio = kOrder[i][2];
    LayerSlot *s = b->slot[l];
    if (!b->cue[c] || !s || !(layers >> l & 1) || !s->pixels[prio])
      continue;
    int lx = (x + b->hscroll[l]) & (s->w_tiles * 8 - 1), ly = (y + 1 + b->vscroll[l]) & (s->h_tiles * 8 - 1);
    int tx = lx >> 3, ty = ly >> 3;
    if ((s->content[ty * s->w_tiles + tx] & (kTileValid | 1 << prio)) != (kTileValid | 1 << prio))
      continue;  // (no pixels in this tile)
    uint16 t = TexBlock(&s->tex[prio], s->w_tiles, s->h_tiles, tx, ty)[g_morton[(ly & 7) * 8 + (lx & 7)]];
    if (t & 1)  // RGBA5551 -> BGR555
      return (t >> 11) | (t >> 6 & 0x1f) << 5 | (t >> 1 & 0x1f) << 10;
  }
  return -1;
}

// A background pixel's color at (x, row y) of band b (BGR555): its main screen's
// background layers, else the backdrop with what the math adds to it: the subscreen's
// background layers (Donut Plains 1's mountains, Yoshi's Island 2's leaves: BG2 on the
// subscreen over a black backdrop), else the fixed color (sky gradients; the subscreen's
// backdrop), not halved against the subscreen's backdrop (as in FixedMathKey).
// The backdrop of band b with what the math adds to it: subscreen layer pixel sc (BGR555),
// -1: none there (the fixed color). sc -1 everywhere: the band's sky.
static int HazeBackdrop(const Band *b, int sc) {
  int c = b->backdrop;
  if (b->math_on && (b->math_layers & 0x20)) {
    bool half = b->half && (sc >= 0 || !b->use_sub);
    int add = sc >= 0 ? sc : b->fixed, r = 0;
    for (int sh = 0; sh < 15; sh += 5) {
      int v = c >> sh & 0x1f, f = add >> sh & 0x1f;
      v = b->subtract ? IntMax(v - f, 0) : v + f;
      if (half)
        v >>= 1;
      r |= IntMin(v, 31) << sh;
    }
    c = r;
  }
  return c;
}

static int HazeSample(const Band *b, int x, int y) {
  int c = HazeLayers(b, x, y, b->main);
  if (c >= 0)
    return c;
  bool sub = b->math_on && (b->math_layers & 0x20) && b->use_sub && b->sub;
  return HazeBackdrop(b, sub ? HazeLayers(b, x, y, b->sub) : -1);
}

static inline int Rgb555Sum(uint16 c) { return (c & 0x1f) + (c >> 5 & 0x1f) + (c >> 10 & 0x1f); }
// A color's haze bin (3 bits per channel), as in UpdateHaze.
static inline int Rgb555Bin(uint16 c) { return (c & 0x1c) << 4 | (c >> 5 & 0x1c) << 1 | (c >> 12 & 7); }

// The sky's r + g + b (5 bits) x 16, averaged over the rows of the bands with a dimmed
// background (0: none); *in_bin: some band's sky is in H's bin.
static uint32 HazeSkySum(bool *in_bin) {
  uint32 sum = 0, rows = 0;
  for (int i = 0; i < g_num_bands; i++) {
    const Band *b = &g_bands[i];
    if (b->back_k == 255 || b->blank || b->m7)
      continue;
    int c = HazeBackdrop(b, -1), n = b->y1 - b->y0;
    sum += Rgb555Sum(c) * n, rows += n;
    if (in_bin && Rgb555Bin(c) == g_haze.bin)
      *in_bin = true;
  }
  return rows ? sum * 16 / rows : 0;
}

// H's sources, what it follows: their r + g + b x 16 now (the CGRAM entries in pal_mask,
// the sky if g_haze.sky).
static uint32 HazeSourceSum(void) {
  const uint16 *cg = g_draw_ppu->cgram;
  uint32 sum = 0;
  for (int i = 0; i < 16; i++)
    for (uint32 m = g_haze.pal_mask[i]; m; m &= m - 1)
      sum += Rgb555Sum(cg[i * 8 + __builtin_ctz(m)]) * 16;
  return sum + (g_haze.sky ? HazeSkySum(NULL) : 0);
}

// When H settles: its sources, the colors it was taken from: the background CGRAM entries
// in its bin, and the sky (the backdrop with the fixed color the math adds: Donut Plains
// 1's beige sky is a black backdrop + the fixed color) if it's in its bin. Neither: the sky.
static void HazeTrackPalette(void) {
  const uint16 *cg = g_draw_ppu->cgram;
  memset(g_haze.pal_mask, 0, sizeof(g_haze.pal_mask));
  g_haze.sky = false;
  for (int i = 0; i < 128 && g_haze.bin >= 0; i++)
    if (Rgb555Bin(cg[i]) == g_haze.bin)
      g_haze.pal_mask[i >> 3] |= 1 << (i & 7);
  HazeSkySum(&g_haze.sky);
  uint32 sum = HazeSourceSum();
  if (!sum) {
    memset(g_haze.pal_mask, 0, sizeof(g_haze.pal_mask));
    g_haze.sky = true, sum = HazeSourceSum();
  }
  g_haze.pal_sum = sum;
}

// H's scale (256: whole) for how far its sources have faded since it settled. Not above
// 256 (brighter sources leave H as it was).
static int HazeFollowPalette(void) {
  if (!g_haze.settled || !g_haze.pal_sum)
    return 256;
  uint32 sum = HazeSourceSum();
  return sum >= g_haze.pal_sum ? 256 : (int)(sum * 256 / g_haze.pal_sum);
}

// Samples this frame's background into the bins (held rooms: while the room's H is
// learned), and moves H. After WriteTextures (the visible tiles are decoded).
static void UpdateHaze(void) {
  bool on = g_cue_dim && g_back_dim_any;
  uint32 key = Stereo_SceneKey();
  if (!on || key != g_haze.key) {
    if (g_haze.valid || g_haze.frames || g_haze.settled) {
      g_haze.valid = g_haze.settled = false, g_haze.frames = 0, g_haze.bin = -1, g_haze.pal_sum = 0;
      memset(g_haze.count, 0, sizeof(g_haze.count));
      memset(g_haze.sum, 0, sizeof(g_haze.sum));
    }
    g_haze.key = key;
    if (!on) {
      g_haze_rgb[0] = g_haze_rgb[1] = g_haze_rgb[2] = 0;
      return;
    }
  }
  if (!g_haze.settled) {
    int fx = (g_frame_no & 1) * 8, fy = (g_frame_no >> 1 & 1) * 8;
    int i = 0;
    for (int y = fy; y < g_vh; y += 16) {
      while (i < g_num_bands && g_bands[i].y1 <= y)
        i++;
      if (i == g_num_bands)
        break;
      const Band *b = &g_bands[i];
      if (y < b->y0 || b->back_k == 255 || b->blank || b->m7)
        continue;  // (only bands with a dimmed background)
      for (int x = fx; x < g_vw; x += 16) {
        int c = HazeSample(b, x, y);
        int r = c & 0x1f, g = c >> 5 & 0x1f, bl = c >> 10 & 0x1f;
        int bin = (r >> 2) << 6 | (g >> 2) << 3 | bl >> 2;
        g_haze.count[bin]++;
        g_haze.sum[bin][0] += r, g_haze.sum[bin][1] += g, g_haze.sum[bin][2] += bl;
      }
    }
    bool held = Stereo_HazeHeld();
    g_haze.frames++;
    if (!g_haze.valid || (g_haze.frames & 3) == 0) {
      int best = -1, n = 0;
      for (int k = 0; k < 512; k++)
        if (g_haze.count[k] > n)
          n = g_haze.count[k], best = k;
      if (best >= 0) {
        if (!held && g_haze.bin >= 0 && g_haze.count[g_haze.bin] && g_haze.count[g_haze.bin] * 5 >= n * 4)
          best = g_haze.bin;  // (hysteresis: no flicker between two near-equal colors)
        g_haze.bin = best;
        uint32 nb = g_haze.count[best];
        for (int ch = 0; ch < 3; ch++)
          g_haze.target[ch] = (int)((g_haze.sum[best][ch] * 255 * 16 + nb * 31 / 2) / (nb * 31));
        if (!g_haze.valid)
          memcpy(g_haze.cur, g_haze.target, sizeof(g_haze.cur)), g_haze.valid = true;
      }
      if (!held) {  // (picked again every 4 frames, from those 4 frames' samples)
        g_haze.frames = 0;
        memset(g_haze.count, 0, sizeof(g_haze.count));
        memset(g_haze.sum, 0, sizeof(g_haze.sum));
      }
    }
    if (held && g_haze.frames >= kHazeLearnFrames)
      g_haze.settled = true, HazeTrackPalette();
  }
  int scale = HazeFollowPalette();
  for (int ch = 0; ch < 3; ch++) {
    int d = g_haze.target[ch] - g_haze.cur[ch];
    g_haze.cur[ch] += d / 4 ? d / 4 : d;
    g_haze_rgb[ch] = (u8)(((g_haze.cur[ch] + 8) >> 4) * scale >> 8);
  }
}

// H x (255 - k) / 255 as a combiner constant (alpha 0), 0: nothing to add.
static u32 HazePart(u8 k) {
  if (k == 255)
    return 0;
  int h = 255 - k;
  int r = (g_haze_rgb[0] * h + 127) / 255, g = (g_haze_rgb[1] * h + 127) / 255,
      b = (g_haze_rgb[2] * h + 127) / 255;
  return r | g | b ? Gpu_Rgba(r, g, b, 0) : 0;
}

// Combiner stage `stage` adds the haze part of k to the previous stage's color: times its
// alpha (`premultiplied`: the blur's soft edges; a layer's alpha is otherwise 0 or 1) or
// not (sprites into the OBJ texture: alpha is the priority code, the alpha test drops 0).
// Alpha passes through. Returns false (stage untouched) if there's nothing to add.
static bool TexEnvHaze(int stage, u8 k, bool premultiplied) {
  u32 t = HazePart(k);
  if (!t)
    return false;
  C3D_TexEnv *env = C3D_GetTexEnv(stage);
  C3D_TexEnvInit(env);
  if (premultiplied) {  // constant x previous alpha + previous
    C3D_TexEnvSrc(env, C3D_RGB, GPU_CONSTANT, GPU_PREVIOUS, GPU_PREVIOUS);
    C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_ALPHA, GPU_TEVOP_RGB_SRC_COLOR);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_MULTIPLY_ADD);
  } else {
    C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_ADD);
  }
  C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, 0, 0);
  C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
  C3D_TexEnvColor(env, t);
  return true;
}

// A backdrop color dimmed toward the haze: c x k + H x (1 - k).
static u32 ColorFromSnesHaze(uint16 c, uint8 a, uint8 k) {
  if (k == 255)
    return ColorFromSnes(c, a);
  int r = c & 0x1f, g = c >> 5 & 0x1f, b = c >> 10 & 0x1f;
  r = r << 3 | r >> 2, g = g << 3 | g >> 2, b = b << 3 | b >> 2;
  int h = 255 - k;
  return Gpu_Rgba((r * k + g_haze_rgb[0] * h + 127) / 255, (g * k + g_haze_rgb[1] * h + 127) / 255,
                  (b * k + g_haze_rgb[2] * h + 127) / 255, a);
}

// The cue a run of quads sampling `tex` is drawn with, and its blurred texture (NULL: none;
// can_blur false: dimming only, e.g. the mosaic layers' screen-space textures).
static int EffectiveCue(int cue, C3D_Tex *tex, bool can_blur, C3D_Tex **blur) {
  bool dim = g_cue_dim && cue, blurred = g_cue_blur && cue && can_blur && tex;
  *blur = blurred ? tex : NULL;
  return dim || blurred ? cue : 0;
}

// Sets up the drawing of what follows (texture `tex` on unit 0) for depth cue `cue`. Not
// inside a batch of quads (CueRun is).
static void SetCue(int cue, C3D_Tex *tex, bool can_blur) {
  C3D_Tex *blur;
  cue = EffectiveCue(cue, tex, can_blur, &blur);
  bool haze = g_haze_on && cue;
  if (cue == g_env.cue && blur == g_env.blur && haze == g_env_haze_on)
    return;
  g_env_haze_on = haze;
  if (g_env_haze)
    C3D_TexEnvInit(C3D_GetTexEnv(g_env_haze)), g_env_haze = 0;
  if (g_env.blur) {  // back from the blur
    C3D_TexSetFilter(g_env.blur, GPU_NEAREST, GPU_NEAREST);
    if (Gpu_CanUseTexUnit1())
      Gpu_UnbindTexUnit1();
    Gpu_SetTexOffsets(0, 0, 0, 0);
    C3D_TexEnvInit(C3D_GetTexEnv(1));
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    if (g_env.alpha_cut)
      C3D_AlphaTest(true, GPU_GREATER, 0), g_env.alpha_cut = false;
  }
  g_env.cue = cue, g_env.blur = blur, g_layer_blur = blur != NULL;
  u8 k = g_cue_dim ? CueDim(cue) : 255;
  if (blur) {
    float r = kCueBlurMax * cue / kStereoCueMax, du = r / tex->width, dv = r / tex->height;
    C3D_TexSetFilter(tex, GPU_LINEAR, GPU_LINEAR);
    if ((g_gpu_skip | g_blur_test) & kGpuTest_BlurNoBlend) {
      // (GPU test) No blending, which reads the target: the soft edges cut at half alpha.
      C3D_AlphaTest(true, GPU_GREATER, 0x7f), g_env.alpha_cut = true;
    } else {
      C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE,
                     GPU_ONE_MINUS_SRC_ALPHA);
    }
    C3D_TexEnv *env = C3D_GetTexEnv(0);
    C3D_TexEnvInit(env);
    // Two taps (one in the GPU test's 1TAP: on the Old 3DS both cost the same, ~11.0 ms
    // in Yoshi's Island 2, so the blur isn't what makes it miss frames).
    bool two = Gpu_CanUseTexUnit1() && !((g_gpu_skip | g_blur_test) & kGpuTest_BlurOneTap) &&
               (g_gpu_blur_two_taps || (g_gpu_skip & kGpuTest_BlurTwoTaps));
    if (two) {
      // Two taps, (+r, +r) and (-r, -r) texels: their average.
      C3D_TexBind(1, tex);
      Gpu_SetTexOffsets(du, dv, -du, -dv);
      C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_TEXTURE1, GPU_CONSTANT);
      C3D_TexEnvFunc(env, C3D_Both, GPU_INTERPOLATE);
      C3D_TexEnvColor(env, 0x80808080);
      if (k != 255) {
        env = C3D_GetTexEnv(1);
        C3D_TexEnvInit(env);
        C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvSrc(env, C3D_Alpha, GPU_PREVIOUS, 0, 0);
        C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
        C3D_TexEnvColor(env, Gpu_Rgba(k, k, k, 255));
      }
      if (haze && TexEnvHaze(2, k, true))  // + the haze (premultiplied)
        g_env_haze = 2;
    } else {
      // One tap at (+r, +r).
      Gpu_SetTexOffsets(du, dv, 0, 0);
      C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, 0);
      C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
      C3D_TexEnvFunc(env, C3D_Alpha, GPU_REPLACE);
      C3D_TexEnvColor(env, Gpu_Rgba(k, k, k, 255));
      if (haze && TexEnvHaze(1, k, true))
        g_env_haze = 1;
    }
  } else if (cue) {
    Gpu_TexEnvTextureModulate(Gpu_Rgba(k, k, k, 255));
    if (haze && TexEnvHaze(1, k, true))
      g_env_haze = 1;
  } else {
    Gpu_TexEnvTexture();
  }
  if (tex)
    C3D_TexBind(0, tex);  // (again: its filter may have changed)
}

// SetCue inside a batch of quads: the batch is drawn first if the setup changes.
static void CueRun(int cue, C3D_Tex *tex, bool can_blur) {
  C3D_Tex *blur;
  cue = EffectiveCue(cue, tex, can_blur, &blur);
  if (cue == g_env.cue && blur == g_env.blur && (g_haze_on && cue) == g_env_haze_on)
    return;
  Gpu_EndQuads();
  SetCue(cue, tex, can_blur);
  Gpu_BeginQuads();
}

// Blur: whether the tile at texel (mx, my) of a layer texture or one of its 8 neighbours
// has pixels in the priority texture `bit` (the blur spreads them by a texel).
static bool BlurTileOn(const LayerSlot *s, int mx, int my, uint8 bit) {
  int tx = mx >> 3, ty = my >> 3, wm = s->w_tiles - 1, hm = s->h_tiles - 1;
  for (int dy = -1; dy <= 1; dy++) {
    const uint8 *row = &s->content[((ty + dy) & hm) * s->w_tiles];
    if ((row[(tx - 1) & wm] | row[tx] | row[(tx + 1) & wm]) & bit)
      return true;
  }
  return false;
}

// Texture coordinates use v = 1 at the top of a texture (see TexBlock).
//
// The layer is scrolled through the texture coordinates. Where the visible area wraps
// around the tilemap's edge, the quad is split so that every coordinate stays inside
// [0, 1]: negative coordinates with GPU_REPEAT came out one texel off (rounding toward
// zero), and large ones lose precision. A quarter-texel offset keeps every sample well
// inside its texel whether the GPU samples at pixel centers or corners. (Not for the blur,
// g_layer_blur, which filters: there pixel centers sample texel centers.)
//
// Only runs of tiles with pixels in priority texture `prio` are drawn: most of a layer's
// tiles are empty in one of its two priority textures, and drawing them cost GPU fill.
//
// dx moves the layer right on screen (3D): it shows what scrolling dx pixels left would.
// only >= 0: only the tiles whose BG1 block has that depth (BlockDepthAt; the tile at
// screen (x, y) is level pixel (x + lx_off, y + ly_off)).
static void AddLayerBand(const Band *b, int y1, int l, int prio, int xa, int xb, int dx, int only,
                         int lx_off, int ly_off) {
  const LayerSlot *s = b->slot[l];
  int W = s->w_tiles * 8, H = s->h_tiles * 8;
  int hs = b->hscroll[l] - dx;
  uint8 bit = 1 << prio;
  float bias = g_layer_blur ? 0.0f : 0.25f;
  for (int y = b->y0; y < y1;) {
    // Screen row y shows tilemap row y + 1 + vscroll (the SNES draws line y + 1).
    int my = (y + 1 + b->vscroll[l]) & (H - 1);
    int h = IntMin(8 - (my & 7), y1 - y);
    const uint8 *crow = &s->content[(my >> 3) * s->w_tiles];
    float v0 = 1.0f - (my + bias) / H, v1 = 1.0f - (my + h + bias) / H;
    int ly = y + ly_off;
#define TILE_ON(xx, mxx) (g_layer_blur ? BlurTileOn(s, mxx, my, bit) : \
    (crow[(mxx) >> 3] & bit) && (only == -1 || BlockOnly(BlockDepthAt((xx) + lx_off, ly), only)))
    for (int x = xa; x < xb;) {
      int mx = (x + hs) & (W - 1);
      int step = IntMin(8 - (mx & 7), xb - x);
      if (!TILE_ON(x, mx)) {
        x += step;
        continue;
      }
      int x0 = x, mx0 = mx;
      for (x += step; x < xb; x += IntMin(8, xb - x)) {
        mx = (x + hs) & (W - 1);
        if (mx == 0 || !TILE_ON(x, mx))
          break;  // empty tile, or the tilemap wraps (keep coordinates in [0, 1])
      }
#undef TILE_ON
      Gpu_AddQuad(x0, y, x, y + h, (mx0 + bias) / W, v0, (mx0 + x - x0 + bias) / W, v1);
    }
    y += h;
  }
}

// 3D draws each layer once per eye, and BG1 with block depths once per depth group, per
// berry pass and per backfill strip, each a subset of the same tiles. Instead of scanning
// the layer's tiles each time (AddLayerBand), a band's tiles are classified once per frame
// into runs (texel columns, so independent of any shift; for BG1 with block depths, of
// equal block depth), and each eye and group just shifts and clips those runs. Same quads
// as AddLayerBand would make.
typedef struct Bg1Run {
  int16 y, h;      // screen rows
  int16 u0, u1;    // texel columns, unwrapped (screen x = u - hscroll + dx), no wrap inside
  int16 my;        // tilemap row of y
  int8 raw;        // the block depth with its flags (BlockOnly)
} Bg1Run;
enum { kBg1RunPool = 16384 };
static Bg1Run g_bg1_runs[kBg1RunPool];
static int g_num_bg1_runs;
// One entry per first band of a run, layer and priority (a frame with a band per line, the
// disco-ball room's spotlight or the title's circle, has hundreds of runs).
static struct { uint32 frame; int16 y1, first, n; uint8 mode; } g_bg1_cache[kMaxH][3][2];
static uint32 g_bg1_cache_frame;

// The runs of layer l of band b (rows b->y0 .. y1) in priority texture `prio`, classified
// the first time a frame asks. mode: 0 = tiles with pixels, 1 = BG1 with block depths
// (lx, ly: the level position of screen (0, 0) at shift 0), 2 = the blur's (tiles with
// pixels or next to one, BlurTileOn). NULL if the pool is full (then the caller scans).
static const Bg1Run *LayerRuns(const Band *b, int y1, int l, int prio, int mode, int lx, int ly, int *n) {
  if (g_bg1_cache_frame != g_frame_no)
    g_bg1_cache_frame = g_frame_no, g_num_bg1_runs = 0;
  int bi = (int)(b - g_bands);
  if (bi < 0 || bi >= kMaxH || l > 2 || prio > 1)
    return NULL;
  typeof(g_bg1_cache[0][0][0]) *e = &g_bg1_cache[bi][l][prio];
  if (e->frame == g_frame_no && e->y1 == y1 && e->mode == mode) {
    *n = e->n;
    return &g_bg1_runs[e->first];
  }
  const LayerSlot *s = b->slot[l];
  int W = s->w_tiles * 8, H = s->h_tiles * 8, hs = b->hscroll[l];
  uint8 bit = 1 << prio;
  int first = g_num_bg1_runs;
  // Every texel column some shift can show: the screen +- the largest shift and a tile.
  int u_start = (hs - 2 * kStereoMaxShift - 8) & ~7, u_end = hs + g_vw + 2 * kStereoMaxShift + 8;
  for (int y = b->y0; y < y1;) {
    int my = (y + 1 + b->vscroll[l]) & (H - 1);
    int h = IntMin(8 - (my & 7), y1 - y);
    const uint8 *crow = &s->content[(my >> 3) * s->w_tiles];
    Bg1Run *run = NULL;
    for (int u = u_start; u < u_end; u += 8) {
      int mx = u & (W - 1);
      if (mode == 2 ? !BlurTileOn(s, mx, my, bit) : !(crow[mx >> 3] & bit)) {
        run = NULL;
        continue;
      }
      int raw = mode == 1 ? BlockDepthAt(u - hs + lx, y + ly) : 0;
      if (run && run->raw == raw && mx != 0) {
        run->u1 = u + 8;
        continue;
      }
      if (g_num_bg1_runs == kBg1RunPool) {
        g_num_bg1_runs = first;
        return NULL;
      }
      run = &g_bg1_runs[g_num_bg1_runs++];
      *run = (Bg1Run){ y, h, u, u + 8, my, raw };
    }
    y += h;
  }
  *e = (typeof(*e)){ g_frame_no, (int16)y1, (int16)first, (int16)(g_num_bg1_runs - first), (uint8)mode };
  *n = g_num_bg1_runs - first;
  return &g_bg1_runs[first];
}

// Draws the runs of layer l that pass BlockOnly(raw, only) (only -1: all), shifted right
// by dx, inside the screen columns [xa, xb). (AddLayerBand's quads for those tiles.)
static void AddLayerRuns(const Band *b, int l, const Bg1Run *runs, int n, int dx, int only, int xa, int xb) {
  const LayerSlot *s = b->slot[l];
  int W = s->w_tiles * 8, H = s->h_tiles * 8, hs = b->hscroll[l] - dx;
  float bias = g_layer_blur ? 0.0f : 0.25f;
  for (int i = 0; i < n; i++) {
    const Bg1Run *r = &runs[i];
    if (only != -1 && !BlockOnly(r->raw, only))
      continue;
    int x0 = IntMax(r->u0 - hs, xa), x1 = IntMin(r->u1 - hs, xb);
    if (x0 >= x1)
      continue;
    int mx0 = (x0 + hs) & (W - 1);
    float v0 = 1.0f - (r->my + bias) / H, v1 = 1.0f - (r->my + r->h + bias) / H;
    Gpu_AddQuad(x0, r->y, x1, r->y + r->h, (mx0 + bias) / W, v0, (mx0 + x1 - x0 + bias) / W, v1);
  }
}

// A split block's rows (SplitCell): its 16x16 pixels from VRAM (tile (tx, ty) of BG1's
// slot is its top left), then the non-black pixels connected to its bottom row (4-way,
// through anything but black and transparent: the trunk under the leaves' outline); per
// row the columns from its first to its last, and the black outline at the block's edge
// next to them (the trunk's own; the leaves' outline is black too, but not at the edge).
// Kept for the next frames (g_split_cache) while the four tiles' graphics and palettes
// don't change.
static struct SplitCache {
  uint16 e[4];
  int tile_adr, bpp;
  bool alt;
  uint32 at;  // frame it was found in (0: unused)
  uint8 a[16], z[16];
  uint16 edge, inner;
  int8 side;
} g_split_cache[4];
static int g_split_cache_next;

static void SplitRows(SplitCell *f, const LayerSlot *s, int tx, int ty) {
  const Ppu *ppu = g_draw_ppu;
  const PalCtx *pc = &g_pal_ctx[s->alt];
  uint16 ok[16] = { 0 }, black[16] = { 0 }, reg[16] = { 0 }, ents[4];
  int words = s->bpp == 4 ? 16 : 8, colors = s->bpp == 4 ? 16 : 4;
  for (int q = 0; q < 4; q++)
    ents[q] = ppu->vram[TilemapWord(s, (tx + (q & 1)) & (s->w_tiles - 1), (ty + (q >> 1)) & (s->h_tiles - 1))];
  for (int i = 0; i < (int)countof(g_split_cache); i++) {
    struct SplitCache *k = &g_split_cache[i];
    if (!k->at || k->tile_adr != s->tile_adr || k->bpp != s->bpp || k->alt != s->alt || k->side != f->side ||
        memcmp(k->e, ents, sizeof(ents)))
      continue;
    bool same = true;
    for (int q = 0; q < 4 && same; q++) {
      int base = s->tile_adr + (ents[q] & 0x3ff) * words, pal = ents[q] >> 10 & 7;
      for (int w = 0; w < words; w += 8)
        same &= g_vram_mod[((base + w) & 0x7fff) >> 3] <= k->at;
      same &= (s->bpp == 4 ? pc->pal16_mod[pal] : pc->pal4_mod[pal]) <= k->at;
    }
    if (same) {
      memcpy(f->a, k->a, 16), memcpy(f->z, k->z, 16);
      f->edge = k->edge, f->inner = k->inner;
      f->rows_ok = true;
      return;
    }
  }
  for (int q = 0; q < 4; q++) {
    int qx = (q & 1) * 8, qy = (q >> 1) * 8;
    uint16 e = ents[q];
    int base = s->tile_adr + (e & 0x3ff) * words, pal = (e >> 10 & 7) * colors;
    for (int y = 0; y < 8; y++) {
      uint32 n = DecodeRow(ppu->vram, base + ((e & 0x8000) ? 7 - y : y), s->bpp, (e & 0x4000) != 0);
      for (int x = 0; x < 8; x++, n >>= 4) {
        if (!(n & 15))
          continue;
        if (pc->cgram_shadow[pal + (n & 15)] & 0x7fff)
          ok[qy + y] |= 1 << (qx + x);
        else
          black[qy + y] |= 1 << (qx + x);
      }
    }
  }
  reg[15] = ok[15];
  for (bool changed = true; changed;) {
    changed = false;
    for (int y = 15; y >= 0; y--) {
      uint16 r = (reg[y] | (y < 15 ? reg[y + 1] : 0) | (y > 0 ? reg[y - 1] : 0)) & ok[y];
      for (uint16 r2; (r2 = (r | r << 1 | r >> 1) & ok[y]) != r;)
        r = r2;
      if (r != reg[y])
        reg[y] = r, changed = true;
    }
  }
  for (int y = 0; y < 16; y++) {
    int a = 0, z = 0;
    if (reg[y]) {
      a = __builtin_ctz(reg[y]), z = 32 - __builtin_clz(reg[y]);
      if (a == 1 && (black[y] & 1))
        a = 0;
      if (z == 15 && (black[y] & 0x8000))
        z = 16;
    }
    f->a[y] = (uint8)a, f->z[y] = (uint8)z;
  }
  // The outline column at the part's side, from the bottom row up while it's black.
  int side = f->side ? (f->side > 0 ? 15 : 0) :
             f->a[15] == 0 && f->z[15] < 16 ? 0 : f->a[15] > 0 && f->z[15] == 16 ? 15 : -1;
  f->edge = f->inner = 0;
  if (f->side)  // an edge cell: from the top down
    for (int y = 0; y < 16 && (black[y] >> side & 1); y++)
      f->edge |= 1 << y;
  for (int y = 15; !f->side && side >= 0 && y >= 0 && (black[y] >> side & 1); y--)
    f->edge |= 1 << y;
  for (int y = 0; side >= 0 && y < 16; y++)
    f->inner |= (black[y] >> (side ? 14 : 1) & 1) << y;
  f->rows_ok = true;
  struct SplitCache *k = &g_split_cache[g_split_cache_next++ % countof(g_split_cache)];
  memcpy(k->e, ents, sizeof(ents));
  k->tile_adr = s->tile_adr, k->bpp = s->bpp, k->alt = s->alt, k->at = g_frame_no;
  memcpy(k->a, f->a, 16), memcpy(k->z, f->z, 16);
  k->edge = f->edge, k->inner = f->inner, k->side = f->side;
}

// The split blocks (g_split) in band b's rows [b->y0, y1), inside the spans sp, from
// BG1's priority `prio` texture: with the group of depth `only`, those of that depth's
// lower parts at shift dx, and where that opens a gap to the leaves beside it (at the play
// layer's shift dx0) the part's last column stretched over it (the trunk goes on behind
// them; that column's texel from the bottom row: the part's top rows can be just its
// edge, green dots in 0xB7); with the play layer (only 0, dx = dx0) the rest of each.
//
// Where the part moves out past the leaves' edge by 2 px or more in one eye (0xB7 in the
// right eye; SplitEdgeMode), the block's outer column (the leaves' outline above, the
// trunk's below: one straight line in the picture, going on down the trunk) is drawn
// whole at the trunk's shift, so it stays one straight line (a per-row
// ramp looked crooked at full 3D). In the eye that moves it out, the leaves' last column
// is stretched over the gap it leaves (the leaves reach the line); in the other, the line
// is drawn over the leaves. Rows where the trunk is just that line and one pixel (its
// green dot) take that pixel from the bottom row. (0xB2 moves out by 1 at most: as before.)
static int SplitEdgeMode(const SplitCell *f) {  // the outer column, -1: none
  int a = f->a[15], z = f->z[15];
  int side = f->side ? f->side : (a > 0 && z == 16) ? 1 : (a == 0 && z < 16) ? -1 : 0;
  int d = Stereo_BlockDepth(f->depth), out = 0;
  for (int eye = 0; eye < 2; eye++)
    out = IntMax(out, side * (Stereo_EyeShift(d, eye) - Stereo_EyeShift(0, eye)));
  return out < 2 ? -1 : side > 0 ? 15 : 0;
}

static void AddSplitBlocks(const Band *b, int y1, const Spans *sp, int prio, int lx, int ly,
                           int only, int dx, int dx0) {
  const LayerSlot *s = b->slot[0];
  int W = s->w_tiles * 8, H = s->h_tiles * 8, wm = s->w_tiles - 1, hm = s->h_tiles - 1;
  float bias = g_layer_blur ? 0.0f : 0.25f;
  if (!sp->n)
    return;
  for (int i = 0; i < g_num_split; i++) {
    SplitCell *f = &g_split[i];
    int bx = g_block_x0 + f->c * 16, by = g_block_y0 + f->r * 16;  // level pixel
    int ex = bx - lx, ey = by - ly;                                // screen, at shift 0
    if ((only && f->depth != only) || ey >= y1 || ey + 16 <= b->y0)
      continue;
    int tx = (bx >> 3) & wm, ty = (by >> 3) & hm;
    const uint8 *c0 = &s->content[ty * s->w_tiles], *c1 = &s->content[((ty + 1) & hm) * s->w_tiles];
    if (!((c0[tx] | c0[(tx + 1) & wm] | c1[tx] | c1[(tx + 1) & wm]) & (1 << prio)))
      continue;
    if (!f->rows_ok)
      SplitRows(f, s, tx, ty);
    int mx = bx & (W - 1);
    // The bottom row's texture row, for the stretched columns.
    float vb = 1.0f - (((by + 15) & (H - 1)) + 0.5f) / H;
    // Edge mode: the outer column e (rows f->edge) at the trunk's shift dt; `out`: this
    // eye moves it out by that much (> 0), or in over the leaves (< 0).
    int e = SplitEdgeMode(f), dt = Stereo_EyeShift(Stereo_BlockDepth(f->depth), g_eye);
    int out = e < 0 ? 0 : e == 15 ? dt - dx0 : dx0 - dt;
    if (f->side && out <= 0)
      e = -1;  // an edge cell, in the eye that doesn't move the trunk away: as before
    for (int y = 0, n; y < 16; y += n) {
      int a = f->a[y], z = f->z[y];
      bool edge = e >= 0 && (f->edge >> y & 1);
      for (n = 1; y + n < 16 && f->a[y + n] == a && f->z[y + n] == z &&
                  (e < 0 || ((f->edge >> (y + n) & 1) == edge && !(edge && a >= z && out > 0 && only)));
           n++) {}
      int ya = IntMax(ey + y, b->y0), yb = IntMin(ey + y + n, y1);
      if (ya >= yb)
        continue;
      int my = (by + ya - ey) & (H - 1);
      float v0 = 1.0f - (my + bias) / H, v1 = 1.0f - (my + yb - ya + bias) / H;
      // Pieces: block columns [c0, c1) at shift d; stretch >= 0: that column over all of
      // it, from the bottom row if `bottom` (else the row's own).
      struct { int c0, c1, d, stretch; bool bottom; } pc[6];
      int np = 0;
      bool part = a < z;
      if (only) {
        int pa = a, pz = z;  // the part without the outer column (drawn below)
        if (edge && part)
          pa += e == 0, pz -= e == 15;
        if (pa < pz)
          pc[np++] = (typeof(pc[0])){ pa, pz, dx,
                                      e >= 0 && pz - pa == 1 && f->a[15] <= pa && pa < f->z[15] ? pa : -1, true };
        int gs = -1, g0 = 0, g1 = 0;
        if (part && a == 0 && z < 16 && dx < dx0)
          gs = z - 1, g0 = z, g1 = z + dx0 - dx;
        else if (part && a > 0 && z == 16 && dx > dx0)
          gs = a, g0 = a - (dx - dx0), g1 = a;
        if (gs >= 0)
          pc[np++] = (typeof(pc[0])){ g0, g1, dx, gs, f->a[15] <= gs && gs < f->z[15] };
        if (edge && (part || out > 0))
          pc[np++] = (typeof(pc[0])){ e, e + 1, dt, -1, false };
        if (edge && !part && out > 0) {
          // The gap between the leaves and the line: the leaves' outline that meets the
          // edge (black next to it, rows ylow - k + 1 .. ylow above the trunk) goes on
          // with its slope (1 px per k rows) until it reaches the line; the leaves' last
          // column inside it, the trunk (bottom row) outside. (Stretching that black
          // outward drew a horizontal bar.)
          // (An edge cell: the outline leaves the edge below the gap rows; outside it is
          // background, nothing drawn.)
          int s1 = e == 15 ? 1 : -1, in = e - s1, g0 = e, ge = e + s1 * (out - 1);  // gap g0 .. ge
          int ylast = 0, top = -1, k = 0;
          while (ylast + 1 < 16 && (f->edge >> (ylast + 1) & 1) && f->a[ylast + 1] >= f->z[ylast + 1])
            ylast++;
          if (f->inner >> ylast & 1)
            for (top = ylast; top > 0 && (f->inner >> (top - 1) & 1); top--) {}
          else if (ylast < 15 && (f->inner >> (ylast + 1) & 1))
            top = ylast + 1;
          for (; top >= 0 && top + k < 16 && (f->inner >> (top + k) & 1); k++) {}
          int c = !k ? e + s1 * (out + 1) :  // no outline: all leaves
                  in + s1 * (top > y ? (top - y + k - 1) / k : 0);
          bool has_part = f->a[15] < f->z[15], tb = f->a[15] <= in && in < f->z[15];
          for (int x = g0; x != ge + s1; x += s1) {
            if (s1 * (x - c) > 0 && !has_part)
              continue;
            int st = s1 * (x - c) < 0 ? in : x == c ? e : in;
            pc[np++] = (typeof(pc[0])){ x, x + 1, dx0, st, s1 * (x - c) > 0 && tb };
            if (np == (int)countof(pc))
              break;
          }
        }
      } else if (!part) {
        pc[np++] = (typeof(pc[0])){ edge && e == 0, edge && e == 15 ? 15 : 16, dx, -1, false };
        if (edge && out <= 0)  // the line over the leaves
          pc[np++] = (typeof(pc[0])){ e, e + 1, dt, -1, false };
      } else {
        if (a > 0)
          pc[np++] = (typeof(pc[0])){ 0, a, dx, -1, false };
        if (z < 16)
          pc[np++] = (typeof(pc[0])){ z, 16, dx, -1, false };
      }
      for (int p = 0; p < np; p++) {
        int X0 = ex + pc[p].d + pc[p].c0, X1 = ex + pc[p].d + pc[p].c1;
        for (int k = 0; k < sp->n; k++) {
          int xa = IntMax(X0, sp->x0[k]), xb = IntMin(X1, sp->x1[k]);
          if (xa >= xb)
            continue;
          float u0, u1;
          if (pc[p].stretch >= 0) {
            u0 = u1 = (mx + pc[p].stretch + 0.5f) / W;
            if (pc[p].bottom) {
              Gpu_AddQuad(xa, ya, xb, yb, u0, vb, u1, vb);
              continue;
            }
          } else {
            u0 = (mx + pc[p].c0 + xa - X0 + bias) / W, u1 = u0 + (float)(xb - xa) / W;
          }
          Gpu_AddQuad(xa, ya, xb, yb, u0, v0, u1, v1);
        }
      }
    }
  }
}

// A quad of a texture in screen space (OBJ, mode 7, mosaic layers): screen rows [y0, y1)
// at texture rows v0..v1, screen columns [x0, x1) moved right by dx (3D), texel column
// (x - dx) / n. Columns whose texels would be outside the frame's 256 are left out.
// fill_edges (a BG layer's mosaic texture): those columns repeat the texture's edge
// column instead, so a moved layer still reaches the screen's edges.
static float g_ssq_inv = 1.0f / kTargetSize;  // 1 / the texture's width

// Mosaic textures: the texture row of block row 0 (the tall view's rows above the window
// have negative block rows: at most 8 / 2).
static inline int MosaicRow0(void) {
  return g_vh != kScreenH ? 8 : 0;
}
static void AddScreenSpaceQuad(int x0, int y0, int x1, int y1, int dx, float n, float v0, float v1,
                               bool fill_edges) {
  const float inv = g_ssq_inv;
  if (fill_edges && dx) {
    int xl = IntMin(x1, dx), xr = IntMax(x0, g_vw + dx);
    float ul = 0.5f * inv, ur = ((int)((g_vw - 1) / n) + 0.5f) * inv;
    if (x0 < xl)
      Gpu_AddQuad(x0, y0, xl, y1, ul, v0, ul, v1);
    if (xr < x1)
      Gpu_AddQuad(xr, y0, x1, y1, ur, v0, ur, v1);
  }
  x0 = IntMax(x0, dx), x1 = IntMin(x1, g_vw + dx);
  if (x0 >= x1)
    return;
  Gpu_AddQuad(x0, y0, x1, y1, (x0 - dx) / n * inv, v0, (x1 - dx) / n * inv, v1);
}

enum { kStencilMath = 1, kStencilSub = 2 };

// Decided per frame in GpuPpu_Draw (3D draws steps 2-6 twice):
//  - g_merge_math: no band halves its math with the subscreen and all of them use the same
//    fixed color. The subscreen starts out as that color (the SNES's subscreen backdrop
//    is the fixed color), so one pass does main +- sub everywhere, without the subscreen
//    coverage pass and the separate fixed-color pass. SMW's normal levels (add, no half).
// (Doing the math in the top-screen picture pass instead, with the math flag in alpha and
// the subscreen as a second texture, was tried on the Old 3DS: 1.8 ms slower per frame
// than the math passes, filtered or not.)
static bool g_merge_math;
static uint16 g_merge_fixed;

// Main screen: what's drawn next has color math (stencil bit kStencilMath).
static void MarkMath(bool math) {
  C3D_StencilTest(true, GPU_ALWAYS, math ? kStencilMath : 0, 0xff, kStencilMath);
}

// What gets drawn in one step of the back-to-front order.
typedef enum { kPassBg, kPassObj, kPassM7 } PassKind;
typedef struct Pass { PassKind kind; int layer; int prio; int bg3prio_only; } Pass;

// Which 3D depth a pass's pixels get.
static int PassClass(const Pass *p) {
  if (p->kind == kPassObj)
    return kStereo_Obj;
  if (p->kind == kPassM7 || p->layer == 0)
    return kStereo_Bg1;
  if (p->layer == 1)
    return p->prio ? kStereo_Bg2Top : kStereo_Bg2;
  return p->prio ? kStereo_Bg3Top : kStereo_Bg3;  // (by tile priority, see stereo_3ds.c)
}

// Mode 1 order, back to front (see PpuDrawBackgrounds in ppu.c). For BG3 priority 1,
// bg3prio_only selects bands with ($2105 bit 3) clear (1) or set (2).
static const Pass kMode1Passes[] = {
  { kPassBg, 2, 0, 0 },
  { kPassObj, 4, 0, 0 },
  { kPassBg, 2, 1, 1 },
  { kPassObj, 4, 1, 0 },
  { kPassBg, 1, 0, 0 },
  { kPassBg, 0, 0, 0 },
  { kPassObj, 4, 2, 0 },
  { kPassBg, 1, 1, 0 },
  { kPassBg, 0, 1, 0 },
  { kPassObj, 4, 3, 0 },
  { kPassBg, 2, 1, 2 },
};

// Mode 7 order, back to front: OBJ 0, BG1, OBJ 1-3 (PpuDrawBackgrounds: BG1 at z 5).
static const Pass kMode7Passes[] = {
  { kPassObj, 4, 0, 0 },
  { kPassM7, 0, 0, 0 },
  { kPassObj, 4, 1, 0 },
  { kPassObj, 4, 2, 0 },
  { kPassObj, 4, 3, 0 },
};

// Draws one screen's layers (main: sub = false). With `coverage_only`, nothing is drawn
// in color; the stencil bit kStencilSub is set wherever a layer pixel is (used to find
// where the subscreen isn't backdrop).
//
// Mode 1 and mode 7 bands use different orders; bands don't overlap, so each order is
// drawn on its own bands (`m7`).
// Which bands a BG pass draws, as runs of bands drawn the same way, grouped by layer slot
// and color math (the order DrawPasses draws them in). The same for both eyes, so worked
// out once a frame per pass and screen: with a band per line (the disco-ball room's
// spotlight) going through every slot, math state and band per pass and eye was a large
// part of the Old 3DS's frame. In 3D, bands only join a run when their depths match (so
// their shifts do in both eyes); in 2D as before (shift 0).
typedef struct BgRunEntry { uint8 si, math, i, j; } BgRunEntry;  // bands [i, j)
enum { kBgRunEntries = 16384, kBgRunLists = 64 };
static BgRunEntry g_bgrun_e[kBgRunEntries];
static int g_bgrun_n, g_bgrun_lists;
static struct { const Pass *pass; bool sub, cov; int first, n; } g_bgrun_list[kBgRunLists];
static uint32 g_bgrun_frame;

static const BgRunEntry *BgRuns(const Pass *pass, bool sub, bool coverage_only, int cls, int *n) {
  if (g_bgrun_frame != g_frame_no)
    g_bgrun_frame = g_frame_no, g_bgrun_n = 0, g_bgrun_lists = 0;
  for (int k = 0; k < g_bgrun_lists; k++)
    if (g_bgrun_list[k].pass == pass && g_bgrun_list[k].sub == sub && g_bgrun_list[k].cov == coverage_only) {
      *n = g_bgrun_list[k].n;
      return &g_bgrun_e[g_bgrun_list[k].first];
    }
  // Worst case a pass's runs fill kMaxSlots x 2 x bands: start over if that might not fit
  // (nothing else uses the entries while a pass draws).
  if (g_bgrun_lists == kBgRunLists || g_bgrun_n + 2 * kMaxSlots * g_num_bands > kBgRunEntries)
    g_bgrun_n = 0, g_bgrun_lists = 0;
  uint8 bit = 1 << pass->layer;
  int first = g_bgrun_n;
  for (int si = 0; si < kMaxSlots; si++) {
    LayerSlot *slot = &g_slots[si];
    if (!slot->allocated || slot->last_used != g_frame_no)
      continue;
    for (int math = 0; math < 2; math++) {
      if ((coverage_only || sub) && math)
        continue;
      if (slot->pixels[pass->prio] == 0)
        continue;
#define BG_QUALIFIES(b) (!(b)->blank && ((sub ? (b)->sub : (b)->main) & bit) && \
    (b)->slot[pass->layer] == slot && !((b)->mosaic_layers & bit) && \
    (!pass->bg3prio_only || ((b)->bg3prio ? 2 : 1) == pass->bg3prio_only) && \
    (coverage_only || sub || (((b)->math_on && ((b)->math_layers & bit)) ? 1 : 0) == math))
      for (int i = 0, j; i < g_num_bands; i = j) {
        const Band *b = &g_bands[i];
        j = i + 1;
        if (!BG_QUALIFIES(b))
          continue;
        while (j < g_num_bands && g_bands[j].y0 == g_bands[j - 1].y1 && BG_QUALIFIES(&g_bands[j]) &&
               SameLayerDraw(&g_bands[j - 1], &g_bands[j], pass->layer, sub, cls) &&
               (g_eye < 0 || g_bands[j - 1].depth.d[cls] == g_bands[j].depth.d[cls]))
          j++;
        g_bgrun_e[g_bgrun_n++] = (BgRunEntry){ (uint8)si, (uint8)math, (uint8)i, (uint8)j };
      }
#undef BG_QUALIFIES
    }
  }
  g_bgrun_list[g_bgrun_lists++] = (typeof(g_bgrun_list[0])){ pass, sub, coverage_only, first, g_bgrun_n - first };
  *n = g_bgrun_n - first;
  return &g_bgrun_e[first];
}

static void DrawPasses(const Pass *passes, size_t num_passes, bool m7, bool sub, bool coverage_only) {
#ifdef PPU_FAST_PROFILE
  uint64_t prof_t = PpuFast_ProfileClock();
  int prof_bucket = -1;
#endif
  for (size_t p = 0; p < num_passes; p++) {
    const Pass *pass = &passes[p];
#ifdef PPU_FAST_PROFILE
    if (prof_bucket >= 0) {
      uint64_t now = PpuFast_ProfileClock();
      g_ppu_fast_profile[prof_bucket] += now - prof_t, prof_t = now;
    }
    prof_bucket = pass->kind == kPassBg && pass->layer <= 2 ? kPpuProf_PassBg1 + pass->layer : kPpuProf_PassOther;
#endif
    uint8 bit = 1 << pass->layer;
    int cls = PassClass(pass);
    if (pass->kind == kPassM7) {
      for (int math = 0; math < 2; math++) {
        int count = 0;
        for (int i = 0; i < g_num_bands; i++) {
          const Band *b = &g_bands[i];
          if (!b->m7 || b->blank || !((sub ? b->sub : b->main) & 1))
            continue;
          if (!coverage_only && !sub && ((b->math_on && (b->math_layers & 1)) ? 1 : 0) != math)
            continue;
          if ((coverage_only || sub) && math)
            continue;
          if (count++ == 0) {
            C3D_TexBind(0, &g_m7_tex[g_m7_cur]);
            if (coverage_only)
              C3D_StencilTest(true, GPU_ALWAYS, kStencilSub, 0xff, kStencilSub);
            else if (!sub)
              MarkMath(math);
            Gpu_BeginQuads();
          }
          // Screen space, like the OBJ texture: top row at v = 1.
          const Spans *sp = &b->vis[sub][0];
          for (int k = 0; k < sp->n; k++)
            AddScreenSpaceQuad(sp->x0[k], b->y0, sp->x1[k], b->y1, b->dx[cls], 1.0f,
                               1.0f - b->y0 / (float)kTargetSize, 1.0f - b->y1 / (float)kTargetSize, false);
        }
        if (count)
          Gpu_EndQuads();
      }
    } else if (pass->kind == kPassBg) {
      int wx0, wy0, wx1, wy1, win_in, win_out;  // a layer's window (Stereo_LayerWindow)
      // Group bands by texture and stencil value (BgRuns: the runs, slot by slot).
      int nentries;
      const BgRunEntry *entries = BgRuns(pass, sub, coverage_only, cls, &nentries);
      (void)bit;
      for (int e = 0; e < nentries;) {
        int si = entries[e].si, math = entries[e].math;
        LayerSlot *slot = &g_slots[si];
        {
          int count = 0;
          for (; e < nentries && entries[e].si == si && entries[e].math == math; e++) {
            const Band *b = &g_bands[entries[e].i];
            int run_y1 = g_bands[entries[e].j - 1].y1;
            if (count++ == 0) {
              C3D_TexBind(0, &slot->tex[pass->prio]);
              if (coverage_only) {
                C3D_StencilTest(true, GPU_ALWAYS, kStencilSub, 0xff, kStencilSub);
              } else if (!sub) {
                MarkMath(math);
              }
              Gpu_BeginQuads();
            }
            g_haze_on = HazeOnSub(b) == sub;
            CueRun(coverage_only ? 0 : b->cue[cls], &slot->tex[pass->prio], true);
            const Spans *sp = &b->vis[sub][pass->layer];
            if (pass->layer == 0 && g_num_block_levels && g_eye >= 0) {
              // BG1 with blocks of their own depth: far to near, each group at its own
              // shift, then the rest (nearer blocks cover farther ones where they meet).
              int lx = FullScroll(b->hscroll[0], g_block_l1x), ly = FullScroll(b->vscroll[0], g_block_l1y) + 1;
              int nruns;
              const Bg1Run *runs = LayerRuns(b, run_y1, 0, pass->prio, 1, lx, ly, &nruns);
              // Backfill strips (kBlockBackfill), under everything: the block's own pixels at
              // the play layer's shift, only between its shifted edge and the neighbour's.
              for (int i = 0; i < g_num_backfill; i++) {
                const BackfillCell *f = &g_backfill[i];
                int s0 = b->dx[cls], sd = Stereo_EyeShift(g_block_depth[f->r][f->c] & 7, g_eye);
                int ex = g_block_x0 + f->c * 16 - lx;  // the block's left edge on screen
                for (int side = 0; side < 2; side++) {
                  int xa, xb;
                  if (side == 0 && (f->flags & kBlockBackfillL) && sd > s0)
                    xa = ex + s0, xb = ex + sd;
                  else if (side == 1 && (f->flags & kBlockBackfillR) && sd < s0)
                    xa = ex + 16 + sd, xb = ex + 16 + s0;
                  else
                    continue;
                  for (int k = 0; k < sp->n; k++) {
                    int a = IntMax(xa, sp->x0[k]), z = IntMin(xb, sp->x1[k]);
                    if (a >= z)
                      continue;
                    if (runs)
                      AddLayerRuns(b, 0, runs, nruns, s0, side ? -4 : -3, a, z);
                    else
                      AddLayerBand(b, run_y1, 0, pass->prio, a, z, s0, side ? -4 : -3, lx - s0, ly);
                  }
                }
              }
              // (Blocks in front of the screen, kStereoFront, sort last: drawn after the rest.)
              int nback = 0;
              while (nback < g_num_block_levels && g_block_levels[nback] > 0)
                nback++;
              for (int gi = 0; gi <= g_num_block_levels; gi++) {
                int g = gi < nback ? gi : gi == nback ? g_num_block_levels : gi - 1;
                int only = g < g_num_block_levels ? g_block_levels[g] : 0;
                int dx = g < g_num_block_levels ? Stereo_EyeShift(Stereo_BlockDepth(only), g_eye) : b->dx[cls];
                for (int k = 0; k < sp->n; k++) {
                  if (runs)
                    AddLayerRuns(b, 0, runs, nruns, dx, only, sp->x0[k], sp->x1[k]);
                  else
                    AddLayerBand(b, run_y1, 0, pass->prio, sp->x0[k], sp->x1[k], dx, only, lx - dx, ly);
                }
                if (g_num_split && (g == g_num_block_levels || only > 0))
                  AddSplitBlocks(b, run_y1, sp, pass->prio, lx, ly, g < g_num_block_levels ? only : 0,
                                 dx, b->dx[cls]);
                if (g_block_berries && !coverage_only && !sub && only == g_berry_depth &&
                    g < g_num_block_levels) {
                  // The berry blocks with their bush: the berry's pixels in the bush's
                  // green (it's drawn again at the play layer below).
                  Gpu_EndQuads();
                  TexEnvBerryKey(BerryGreen());
                  Gpu_BeginQuads();
                  for (int k = 0; k < sp->n; k++) {
                    if (runs)
                      AddLayerRuns(b, 0, runs, nruns, dx, -2, sp->x0[k], sp->x1[k]);
                    else
                      AddLayerBand(b, run_y1, 0, pass->prio, sp->x0[k], sp->x1[k], dx, -2, lx - dx, ly);
                  }
                  Gpu_EndQuads();
                  TexEnvBerryKeyEnd();
                  Gpu_BeginQuads();
                }
              }
              if (g_block_berries && !coverage_only && !sub) {
                // The berries themselves at the play layer, over their blocks drawn with
                // the bushes (so there's no hole beside them).
                Gpu_EndQuads();
                TexEnvBerryKey(0);
                Gpu_BeginQuads();
                int dx = b->dx[cls];
                for (int k = 0; k < sp->n; k++) {
                  if (runs)
                    AddLayerRuns(b, 0, runs, nruns, dx, -2, sp->x0[k], sp->x1[k]);
                  else
                    AddLayerBand(b, run_y1, 0, pass->prio, sp->x0[k], sp->x1[k], dx, -2, lx - dx, ly);
                }
                Gpu_EndQuads();
                TexEnvBerryKeyEnd();
                Gpu_BeginQuads();
              }
            } else if (g_eye >= 0 && Stereo_LayerWindow(pass->layer, pass->prio, &wx0, &wy0, &wx1,
                                                        &wy1, &win_in, &win_out)) {
              // A layer with another depth inside a screen rectangle than outside it
              // (castle cutscenes' picture in its border, the title's logo, the underwater fish).
              wy0 = LayerWinRow(b, pass->layer, wy0), wy1 = LayerWinRow(b, pass->layer, wy1);  // (window rows)
              int dx_in = win_in == kStereoBandDepth ? b->dx[cls] : Stereo_EyeShift(win_in, g_eye);
              int dx_out = win_out == kStereoBandDepth ? b->dx[cls] : Stereo_EyeShift(win_out, g_eye);
              int L = pass->layer, P = pass->prio;
              // (Widescreen: the layer may be drawn in pieces, each moved to its place, the
              // title's border and logo. The rectangle is in the layer's SNES screen place:
              // moved with each piece, and into the picture by g_vl.)
              int npieces = 1, wx0_s = wx0, wx1_s = wx1, dx_in_s = dx_in, dx_out_s = dx_out;
              // (Bands wholly above or below the window, or in its rows where it covers the
              // span, draw the cached runs as other layers do: the underwater fish's window
              // covers every column below the status bar, so no band is split there.)
              bool w_out = run_y1 <= wy0 || b->y0 >= wy1, w_rows_in = b->y0 >= wy0 && run_y1 <= wy1;
              int w_nruns = 0;
              const Bg1Run *w_runs = (w_out || w_rows_in) ?
                  LayerRuns(b, run_y1, L, P, g_layer_blur ? 2 : 0, 0, 0, &w_nruns) : NULL;
#ifdef SMW_WIDESCREEN
              WidePiece lw_pieces[kWideMaxPieces];
              if (b->hud && L == 2)
                npieces = SmwWide_Layer3Pieces(Layer3Row(b), lw_pieces);
#endif
              for (int piece = 0; piece < npieces; piece++) {
              int pa = 0, pb = g_vw, pdx = 0, pdy = 0;
#ifdef SMW_WIDESCREEN
              if (b->hud && L == 2) {
                pa = lw_pieces[piece].x0 + g_vl, pb = lw_pieces[piece].x1 + g_vl, pdx = lw_pieces[piece].dx;
                // (A piece from other rows of the layer, e.g. the tall title's planks at the
                // picture's top and bottom edges: the band's rows show the layer's lines pdy
                // further down, so not the band's runs, and the rectangle moves with them.)
                pdy = lw_pieces[piece].dy;
              }
#endif
              wx0 = wx0_s + g_vl + pdx, wx1 = wx1_s + g_vl + pdx;
              int pwy0 = wy0 - pdy, pwy1 = wy1 - pdy;
              dx_in = dx_in_s + pdx, dx_out = dx_out_s + pdx;
              for (int k = 0; k < sp->n; k++) {
                int xa = IntMax(sp->x0[k], pa), xb = IntMin(sp->x1[k], pb);
                if (xa >= xb)
                  continue;
                if (w_runs && !pdy && (w_out || (wx0 <= xa && xb <= wx1))) {
                  AddLayerRuns(b, L, w_runs, w_nruns, w_out ? dx_out : dx_in, -1, xa, xb);
                  continue;
                }
                for (int part = 0; part < 3; part++) {  // rows above, in, below the window
                  Band t = *b;
                  t.vscroll[L] += pdy;
                  int ya = part == 0 ? t.y0 : part == 1 ? IntMax(t.y0, pwy0) : IntMax(t.y0, pwy1);
                  int yb = part == 0 ? IntMin(run_y1, pwy0) : part == 1 ? IntMin(run_y1, pwy1) : run_y1;
                  if (ya >= yb)
                    continue;
                  t.y0 = ya;
                  if (part != 1) {
                    AddLayerBand(&t, yb, L, P, xa, xb, dx_out, -1, 0, 0);
                    continue;
                  }
                  if (xa < IntMin(xb, wx0))
                    AddLayerBand(&t, yb, L, P, xa, IntMin(xb, wx0), dx_out, -1, 0, 0);
                  if (IntMax(xa, wx0) < IntMin(xb, wx1))
                    AddLayerBand(&t, yb, L, P, IntMax(xa, wx0), IntMin(xb, wx1), dx_in, -1, 0, 0);
                  if (IntMax(xa, wx1) < xb)
                    AddLayerBand(&t, yb, L, P, IntMax(xa, wx1), xb, dx_out, -1, 0, 0);
                }
              }
              }
            } else {
              int nruns;
              const Bg1Run *runs = LayerRuns(b, run_y1, pass->layer, pass->prio, g_layer_blur ? 2 : 0, 0, 0, &nruns);
              // (Widescreen: BG3 in pieces, each moved to its place: the status bar, the
              // overworld's border.)
              int npieces = 1;
#ifdef SMW_WIDESCREEN
              WidePiece pieces[kWideMaxPieces];
              if (b->hud && pass->layer == 2)
                npieces = SmwWide_Layer3Pieces(Layer3Row(b), pieces);
#endif
              for (int piece = 0; piece < npieces; piece++) {
                int pa = 0, pb = g_vw, pdx = 0, pdy = 0;
#ifdef SMW_WIDESCREEN
                if (b->hud && pass->layer == 2) {
                  // (In 3D the piece moves whole with the layer's shift, its edges too: else
                  // an edge shows a column of the tiles beside it, e.g. the coin's outline
                  // next to TIME in Iggy's Castle's first room, whose status bar is 1 px
                  // in front of the screen, issue 20261211-222142.)
                  int sdx = b->dx[cls];
                  pa = pieces[piece].x0 + g_vl + sdx, pb = pieces[piece].x1 + g_vl + sdx;
                  pdx = pieces[piece].dx, pdy = pieces[piece].dy;
                }
#endif
                Band moved_band;  // (a piece from other rows of the layer: not the band's runs)
                if (pdy)
                  moved_band = *b, moved_band.vscroll[pass->layer] += pdy;
                for (int k = 0; k < sp->n; k++) {
                  int xa = IntMax(sp->x0[k], pa), xb = IntMin(sp->x1[k], pb);
                  if (xa >= xb)
                    continue;
                  if (pdy)
                    AddLayerBand(&moved_band, run_y1, pass->layer, pass->prio, xa, xb, b->dx[cls] + pdx, -1, 0, 0);
                  else if (runs)
                    AddLayerRuns(b, pass->layer, runs, nruns, b->dx[cls] + pdx, -1, xa, xb);
                  else
                    AddLayerBand(b, run_y1, pass->layer, pass->prio, xa, xb, b->dx[cls] + pdx, -1, 0, 0);
                }
              }
            }
          }
          if (count)
            Gpu_EndQuads();
        }
      }
      SetCue(0, NULL, false);
      // Bands with mosaic on this layer: the block-resolution texture, scaled up.
      if (g_mos_used[pass->layer][pass->prio]) {
        for (int math = 0; math < 2; math++) {
          int count = 0;
          for (int i = 0; i < g_num_bands; i++) {
            const Band *b = &g_bands[i];
            if (b->blank || !((sub ? b->sub : b->main) & bit) || !(b->mosaic_layers & bit))
              continue;
            if (pass->bg3prio_only && (b->bg3prio ? 2 : 1) != pass->bg3prio_only)
              continue;
            if (!sub && ((b->math_on && (b->math_layers & bit)) ? 1 : 0) != math)
              continue;
            if (sub && math)
              continue;
            if (count++ == 0) {
              C3D_TexBind(0, &g_mos_tex[pass->layer][pass->prio]);
              if (!sub)
                MarkMath(math);
              Gpu_BeginQuads();
            }
            g_haze_on = HazeOnSub(b) == sub;
            CueRun(b->cue[cls], &g_mos_tex[pass->layer][pass->prio], false);
            // Screen pixel (x, row r) shows block (x / n, (r + 1) / n): the SNES draws
            // line r + 1 and mosaic blocks start at lines that are multiples of n. (Tall
            // view: line r + 1 - the layer's offset, blocks MosaicRow0 rows down.)
            float n = b->mosaic_n, inv = 1.0f / kTargetSize;
            int voff = LayerOff(b, pass->layer), m0 = MosaicRow0();
            const Spans *sp = &b->vis[sub][pass->layer];
            for (int k = 0; k < sp->n; k++)
              AddScreenSpaceQuad(sp->x0[k], b->y0, sp->x1[k], b->y1, b->dx[cls], n,
                                 1.0f - ((b->y0 + 1 - voff) / n + m0) * inv,
                                 1.0f - ((b->y1 + 1 - voff) / n + m0) * inv, true);
          }
          if (count)
            Gpu_EndQuads();
        }
        SetCue(0, NULL, false);
      }
    } else {
      // Sprites: the OBJ texture with an alpha test on the priority code. The GPU's
      // alpha math may be off by one, so the tests use thresholds, not equality:
      // sub-pass A draws every sprite pixel of this priority *or higher* (higher ones are
      // drawn again, on top, at their own pass, so drawing them early is harmless) and
      // marks it "no color math"; sub-pass B redraws those whose code says "color math
      // allowed" (or higher priority) and marks them per the band's math setting.
      for (int sub_pass = 0; sub_pass < 2; sub_pass++) {
        if (sub_pass == 1 && (sub || coverage_only))
          break;  // only the main screen records color math
        int threshold = 64 * pass->prio + (sub_pass ? 40 : 24);
        int count = 0;
        // (sub-pass B: only bands with math; sub-pass A already wrote "no math")
#define OBJ_QUALIFIES(b) ((b)->m7 == m7 && !(b)->blank && ((sub ? (b)->sub : (b)->main) & 0x10) && \
    (sub_pass == 0 || ((b)->math_on && ((b)->math_layers & 0x10))))
        for (int i = 0, j; i < g_num_bands; i = j) {
          const Band *b = &g_bands[i];
          j = i + 1;
          if (!OBJ_QUALIFIES(b))
            continue;
          while (j < g_num_bands && g_bands[j].y0 == g_bands[j - 1].y1 && OBJ_QUALIFIES(&g_bands[j]) &&
                 SameLayerDraw(&g_bands[j - 1], &g_bands[j], 4, sub, cls))
            j++;
          int run_y0 = b->y0, run_y1 = g_bands[j - 1].y1;
          if (count++ == 0) {
            C3D_TexBind(0, g_cur_obj_tex);
            g_ssq_inv = 1.0f / g_tw;
            C3D_AlphaTest(true, GPU_GEQUAL, threshold);
            if (coverage_only)
              C3D_StencilTest(true, GPU_ALWAYS, kStencilSub, 0xff, kStencilSub);
            else if (!sub)
              MarkMath(sub_pass);
            Gpu_BeginQuads();
          }
          // OBJ texture: rendered with the same y-down projection; top row at v = 1.
          // Only the cells covered by sprites of this priority (pixels of other
          // priorities inside them fail the alpha test or are redrawn later).
          const Spans *sp = &b->vis[sub][4];
          int dx = b->dx[cls];
          for (int r = run_y0 >> 3; r <= (run_y1 - 1) >> 3; r++) {
            uint64_t m = g_obj_cells[pass->prio][r];
            if (!m)
              continue;
            int y0 = IntMax(run_y0, r * 8), y1 = IntMin(run_y1, r * 8 + 8);
            while (m) {
              int c0 = __builtin_ctzll(m), c1 = c0 + __builtin_ctzll(~(m >> c0));
              m &= ~((1ull << c1) - 1);
              for (int k = 0; k < sp->n; k++) {
                int x0 = IntMax(sp->x0[k], c0 * 8 + dx), x1 = IntMin(sp->x1[k], c1 * 8 + dx);
                if (x0 < x1)
                  AddScreenSpaceQuad(x0, y0, x1, y1, dx, 1.0f, 1.0f - y0 / (float)kTargetSize,
                                     1.0f - y1 / (float)kTargetSize, false);
              }
            }
          }
        }
#undef OBJ_QUALIFIES
        if (count) {
          Gpu_EndQuads();
          g_ssq_inv = 1.0f / kTargetSize;
          C3D_AlphaTest(true, GPU_GREATER, 0);
        }
      }
    }
  }
#ifdef PPU_FAST_PROFILE
  if (prof_bucket >= 0)
    g_ppu_fast_profile[prof_bucket] += PpuFast_ProfileClock() - prof_t;
#endif
}

static void DrawLayers(bool sub, bool coverage_only) {
  bool any_m1 = false, any_m7 = false;
  for (int i = 0; i < g_num_bands; i++)
    (g_bands[i].m7 ? &any_m7 : &any_m1)[0] |= !g_bands[i].blank;
  C3D_AlphaTest(true, GPU_GREATER, 0);
  g_env.cue = 0, g_env.blur = NULL;  // (the callers start with Gpu_TexEnvTexture)
  g_haze_on = g_env_haze_on = false;  // (DrawPasses sets g_haze_on per band)
  if (any_m1)
    DrawPasses(kMode1Passes, countof(kMode1Passes), false, sub, coverage_only);
  if (any_m7)
    DrawPasses(kMode7Passes, countof(kMode7Passes), true, sub, coverage_only);
  C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

// Not cleared (on the Old 3DS a target's clear costs far more than drawing it: ~1 ms for
// 256x256, GPU test 7742aab): only the 8x8 cells sprites cover are read later (the OBJ
// passes go by g_obj_cells), so only those are made transparent first.
static void DrawSpritesToObjTexture(int eye, C3D_RenderTarget *rt) {
  if (!g_num_sprite_quads)
    return;
  C3D_FrameDrawOn(rt);
  Gpu_SetPixelProjection(g_tw, kTargetSize, false);
  C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
  C3D_AlphaTest(false, GPU_ALWAYS, 0);
  Gpu_TexEnvConstant(0);
  Gpu_BeginQuads();
  for (int r = 0; r < g_vh / 8; r++) {
    uint64_t m = g_obj_cells[0][r] | g_obj_cells[1][r] | g_obj_cells[2][r] | g_obj_cells[3][r];
    for (int c = 0; c < 64;) {
      if (!(m >> c & 1)) {
        c++;
        continue;
      }
      int c0 = c;
      while (c < 64 && (m >> c & 1))
        c++;
      Gpu_AddQuad(c0 * 8, r * 8, c * 8, r * 8 + 8, 0, 0, 0, 0);
    }
  }
  Gpu_EndQuads();
  C3D_AlphaTest(true, GPU_GREATER, 0);
  C3D_TexBind(0, &g_atlas);
  // RGB from the atlas, alpha = atlas alpha (0/1) * the sprite's code.
  int code = -1, cue = 0;
  bool haze = false;  // combiner stage 1 adds the haze
  const float inv = 1.0f / kAtlasSize;
  for (int i = 0; i < g_num_sprite_quads; i++) {
    const SpriteQuad *q = &g_sprite_quads[i];
    int q_cue = g_cue_dim ? q->cue : 0;  // depth cue: a background sprite dimmed
    if (q->code != code || q_cue != cue) {
      if (code >= 0)
        Gpu_EndQuads();
      code = q->code, cue = q_cue;
      // Fetch the stage each time: C3D_GetTexEnv is what marks it as changed, so edits
      // through an old pointer would be ignored (every sprite got the first code).
      if (haze)
        C3D_TexEnvInit(C3D_GetTexEnv(1)), haze = false;
      C3D_TexEnv *env = C3D_GetTexEnv(0);
      C3D_TexEnvInit(env);
      if (cue) {  // RGB x the cue's dimming
        u8 k = CueDim(cue);
        C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, GPU_CONSTANT, 0);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_MODULATE);
        C3D_TexEnvColor(env, (u32)code << 24 | Gpu_Rgba(k, k, k, 0));
      } else {
        C3D_TexEnvSrc(env, C3D_RGB, GPU_TEXTURE0, 0, 0);
        C3D_TexEnvFunc(env, C3D_RGB, GPU_REPLACE);
        C3D_TexEnvColor(env, (u32)code << 24);
      }
      C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, GPU_CONSTANT, 0);
      C3D_TexEnvFunc(env, C3D_Alpha, GPU_MODULATE);
      if (cue)  // + the haze
        haze = TexEnvHaze(1, CueDim(cue), false);
      Gpu_BeginQuads();
    }
    // Atlas tile rows src0..src1 (from the tile's top) show on screen rows row0..row1.
    float ax = (q->slot % kAtlasTiles) * 8, ay = (q->slot / kAtlasTiles) * 8;
    int src0 = q->vflip ? 8 - q->row0 : q->row0, src1 = q->vflip ? 8 - q->row1 : q->row1;
    float u0 = ax * inv, u1 = (ax + 8) * inv;
    float v0 = 1.0f - (ay + src0) * inv, v1 = 1.0f - (ay + src1) * inv;
    if (q->hflip) { float t = u0; u0 = u1; u1 = t; }
    int x = q->x + (eye < 0 ? 0 : Stereo_EyeShift(q->depth, eye));
    Gpu_AddQuad(x, q->y + q->row0, x + 8, q->y + q->row1, u0, v0, u1, v1);
  }
  Gpu_EndQuads();
  if (haze)
    C3D_TexEnvInit(C3D_GetTexEnv(1));
}

#ifdef GPU_PPU_COMPARE
void GpuPpu_DumpSprites(FILE *f, const Ppu *ppu) {
  fprintf(f, "obsel %02x oamaddl %02x oamaddh %02x\n", ppu->obsel, ppu->oamaddl, ppu->oamaddh);
  for (int i = 0; i < 128; i++) {
    int index = i * 2, y = ppu->oam[index] >> 8;
    int x = (ppu->oam[index] & 0xff) | ((ppu->highOam[index >> 3] >> (index & 7)) & 1) << 8;
    if (x > 255) x -= 512;
    int big = (ppu->highOam[index >> 3] >> ((index & 7) + 1)) & 1, oam1 = ppu->oam[index + 1];
    if (y >= 224 && y < 240) continue;
    fprintf(f, "spr %3d x %4d y %3d big %d tile %03x pal %d prio %d flip %d%d\n", i, x, y, big,
            oam1 & 0x1ff, oam1 >> 9 & 7, oam1 >> 12 & 3, oam1 >> 14 & 1, oam1 >> 15 & 1);
  }
}

void GpuPpu_DumpBands(FILE *f) {
  for (int i = 0; i < g_num_bands; i++) {
    const Band *b = &g_bands[i];
    fprintf(f, "band %d rows %d-%d main %02x sub %02x math %02x half %d sub %d bright %d bg3p %d\n",
            i, b->y0, b->y1, b->main, b->sub, b->math_layers, b->half, b->use_sub, b->brightness, b->bg3prio);
    for (int l = 0; l < 3; l++)
      if (b->slot[l])
        fprintf(f, "  BG%d scroll %d,%d map %04x tiles %04x %dx%d bpp %d\n", l + 1, b->hscroll[l],
                b->vscroll[l], b->slot[l]->tilemap_adr, b->slot[l]->tile_adr, b->slot[l]->w_tiles,
                b->slot[l]->h_tiles, b->slot[l]->bpp);
  }
}

// Debug: copies the last GPU-drawn frame (main-screen texture) to a linear RGBA8 buffer
// of 256x256 pixels. Waits for the GPU.
void GpuPpu_ReadBack(uint32 *dst, int which) {
  C3D_Tex *tex = which == 1 ? &g_obj_tex : which == 2 ? &g_sub_tex : &g_main_tex;
  C3D_FrameBegin(C3D_FRAME_SYNCDRAW);  // waits for the previous frame to finish
  C3D_SyncDisplayTransfer((u32 *)tex->data, GX_BUFFER_DIM(kTargetSize, kTargetSize),
                          (u32 *)dst, GX_BUFFER_DIM(kTargetSize, kTargetSize),
                          GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) |
                          GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                          GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8));
  C3D_FrameEnd(0);
  GSPGPU_InvalidateDataCache(dst, kTargetSize * kTargetSize * 4);
}
#endif

// Draws layer l / priority p of every mosaic band at block resolution into
// g_mos_tex[l][p]: texel (i, k) = the tilemap pixel at the block's top-left corner,
// (hscroll + i*n, vscroll + k*n), as in the CPU renderer.
// Blocks [i0, i1) of band b's rows, from the layer scrolled to (hs, vs).
// (voff: the layer's picture row - window row, LayerOff; block row k is drawn at texture row
// k + MosaicRow0.)
static void AddMosaicBlocks(const Band *b, const LayerSlot *s, int hs, int vs, int voff, int i0, int i1) {
  int n = b->mosaic_n, W = s->w_tiles * 8, H = s->h_tiles * 8, m0 = MosaicRow0();
  int k0 = FloorDiv(b->y0 + 1 - voff, n), k1 = FloorDiv(b->y1 - voff, n) + 1;
  int sx0 = (hs + i0 * n) & (W - 1), sy0 = (vs + voff + k0 * n) & (H - 1);
  // Split where the source wraps around the tilemap, so coordinates stay in range.
  int iw = (W - sx0 + n - 1) / n, kw = (H - sy0 + n - 1) / n;
  for (int ys = 0; ys < 2; ys++) {
    int ka = ys ? k0 + kw : k0, kb = ys ? k1 : IntMin(k1, k0 + kw);
    if (ka >= kb) continue;
    int ty = ys ? sy0 + kw * n - H : sy0;  // source row of block row ka
    for (int xs = 0; xs < 2; xs++) {
      int ia = xs ? i0 + iw : i0, ib = xs ? i1 : IntMin(i1, i0 + iw);
      if (ia >= ib) continue;
      int tx = xs ? sx0 + iw * n - W : sx0;  // source column of block ia
      // Edge X maps to source tx + (X - ia) * n - n/2 + 0.5, so pixel centers hit
      // the middle of each block's first texel.
      float u0 = (tx - 0.5f * n + 0.5f) / W, u1 = (tx + (ib - ia) * n - 0.5f * n + 0.5f) / W;
      float v0 = 1.0f - (ty - 0.5f * n + 0.5f) / H, v1 = 1.0f - (ty + (kb - ka) * n - 0.5f * n + 0.5f) / H;
      Gpu_AddQuad(ia, ka + m0, ib, kb + m0, u0, v0, u1, v1);
    }
  }
}

static void RenderMosaicLayer(int l, int p) {
  C3D_RenderTargetClear(g_mos_rt[l][p], C3D_CLEAR_ALL, 0, 0);
  C3D_FrameDrawOn(g_mos_rt[l][p]);
  Gpu_SetPixelProjection(kTargetSize, kTargetSize, false);
  for (int i = 0; i < g_num_bands; i++) {
    const Band *b = &g_bands[i];
    if (b->blank || !(b->mosaic_layers & (1 << l)) || !b->slot[l] || !((b->main | b->sub) & (1 << l)))
      continue;
    const LayerSlot *s = b->slot[l];
    C3D_TexBind(0, &s->tex[p]);
    int n = b->mosaic_n, cols = (g_vw + n - 1) / n;
    Gpu_BeginQuads();
#ifdef SMW_WIDESCREEN
    WidePiece pieces[kWideMaxPieces];
    int npieces = b->hud && l == 2 ? SmwWide_Layer3Pieces(Layer3Row(b), pieces) : 0;
    // (Widescreen: BG3 in its pieces, as in DrawPasses. A block belongs to the piece its
    // left column is in.)
    for (int k = 0; k < npieces; k++) {
      int xa = IntMax(pieces[k].x0 + g_vl, 0), xb = IntMin(pieces[k].x1 + g_vl, g_vw);
      int i0 = (xa + n - 1) / n, i1 = IntMin((xb + n - 1) / n, cols);
      if (i0 < i1)
        AddMosaicBlocks(b, s, b->hscroll[l] - pieces[k].dx, b->vscroll[l] + pieces[k].dy, LayerOff(b, l), i0, i1);
    }
    if (!npieces)
#endif
    AddMosaicBlocks(b, s, b->hscroll[l], b->vscroll[l], LayerOff(b, l), 0, cols);
    Gpu_EndQuads();
  }
}

// Texture writes for the prepared frame. Done after C3D_FrameBegin, which waits for the
// GPU to finish the previous frame: writing textures earlier changed them while the GPU
// could still be reading them.

static void WriteTextures(void) {
  const Ppu *ppu = g_draw_ppu;
  GPROF_BEGIN();
  GPROF_SUB_BEGIN();
  if (++g_decoded_gen == 0) {  // (wrapped: entries of 2^32 calls ago would look current)
    memset(g_decoded, 0, sizeof(g_decoded));
    g_decoded_gen = 1;
  }
  for (int i = 0; i < kMaxSlots; i++)
    if (g_slots[i].allocated && g_slots[i].last_used == g_frame_no)
      UpdateSlot(&g_slots[i], ppu);
  GPROF_SUB_MARK(kPpuProf_TilesUpdate);
  // Tiles of newly used tilemaps: what's on screen now, then a few hundred more per frame.
  // (Runs of bands with the same tilemap and scroll are done in one go.)
  for (int l = 0; l < 3; l++) {
    for (int i = 0, j; i < g_num_bands; i = j) {
      const Band *b = &g_bands[i];
      LayerSlot *s = b->slot[l];
      j = i + 1;
      if (!s || !(s->pending || s->stale))
        continue;
      int above = (b->mosaic_layers >> l & 1) ? b->mosaic_n - 1 : 0;
      while (j < g_num_bands && g_bands[j].y0 == g_bands[j - 1].y1 && g_bands[j].slot[l] == s &&
             g_bands[j].hscroll[l] == b->hscroll[l] && g_bands[j].vscroll[l] == b->vscroll[l] &&
             ((g_bands[j].mosaic_layers >> l & 1) ? g_bands[j].mosaic_n - 1 : 0) == above)
        j++;
      // Mosaic samples each block's top row, up to n - 1 lines above the band; the depth
      // cues' blur a texel above and below.
      int edge = g_cue_blur_any ? 1 : 0;
      FillVisible(s, ppu, b->y0 - above - edge, g_bands[j - 1].y1 + edge, b->hscroll[l], b->vscroll[l],
                  Stereo_Active() ? kStereoMaxShift : 0);
    }
  }
  GPROF_SUB_MARK(kPpuProf_TilesVisible);
  for (int i = 0; i < kMaxSlots; i++)
    if (g_slots[i].allocated && g_slots[i].last_used == g_frame_no && g_slots[i].pending)
      FillSlot(&g_slots[i], ppu, 384);
  GPROF_SUB_MARK(kPpuProf_TilesFill);
  for (int i = 0; i < g_num_atlas_pending; i++) {
    int slot = g_atlas_pending[i].slot;
    DecodeAtlasTile(slot, ppu, g_atlas_pending[i].char_adr, g_atlas_pending[i].pal);
    StoreBlock(&g_atlas, TexBlock(&g_atlas, kAtlasTiles, kAtlasTiles, slot % kAtlasTiles, slot / kAtlasTiles));
  }
  g_num_atlas_pending = 0;
  GPROF_SUB_MARK(kPpuProf_TilesAtlas);
  FlushStoredBlocks();
  GPROF_SUB_MARK(kPpuProf_TilesFlush);
  g_gpu_ppu_stats.tiles_decoded = g_tiles_decoded;
  GPROF_MARK(kPpuProf_GpuTiles);
}

// Draws per-band quads with as few draw calls as possible: bands with the same key share
// one batch (set up once with `setup`). Bands never overlap, so the order between
// batches doesn't matter. key(b) == kNoKey: band not drawn. With windows changing on
// every line (spotlights, iris wipes) there are 100+ bands, and a draw call per band and
// step cost ~8 ms of CPU on hardware.
enum { kNoKey = 0xffffffff };
typedef uint32 BandKeyFn(const Band *b);
typedef void BandSetupFn(const Band *b);
typedef void BandAddFn(const Band *b);

// The screen-fixed passes (backdrop, color window, math, brightness) are the same for both
// eyes: the left eye's draws are recorded (the group's first band for the setup, its
// vertices) and the right eye only sets up and draws them again. (With a band per line,
// building them twice was a good part of the Old 3DS's frame.)
typedef struct BandsRecord {
  BandKeyFn *key;
  BandAddFn *add;
  uint32 frame;
  int n;
  int16 band[kMaxH];
  int start[kMaxH], count[kMaxH];
} BandsRecord;
static BandsRecord g_bands_rec[10];

static BandsRecord *BandsRecordFor(BandKeyFn *key, BandAddFn *add) {
  BandsRecord *free_rec = NULL;
  for (size_t r = 0; r < countof(g_bands_rec); r++) {
    BandsRecord *rec = &g_bands_rec[r];
    if (rec->key == key && rec->add == add)
      return rec;
    if (!free_rec && (!rec->key || rec->frame != g_frame_no))
      free_rec = rec;
  }
  if (free_rec)
    free_rec->key = key, free_rec->add = add, free_rec->frame = 0;
  return free_rec;
}

// Bands by key: setup once per key (in the order the keys first appear), then the key's
// bands in screen order. One pass over the bands (a small hash of the keys), not one per
// key: a band per line can mean a key per band.
static void DrawBandsGrouped(BandKeyFn *key, BandSetupFn *setup, BandAddFn *add) {
  BandsRecord *rec = g_eye >= 0 ? BandsRecordFor(key, add) : NULL;
  if (rec && g_eye == 1 && rec->frame == g_frame_no) {
    for (int g = 0; g < rec->n; g++) {
      setup(&g_bands[rec->band[g]]);
      Gpu_DrawRange(rec->start[g], rec->count[g]);
    }
    return;
  }
  enum { kHash = 512 };
  static uint32 hkey[kHash], hstamp[kHash], stamp;
  static int16 hgroup[kHash], first[kMaxH], last[kMaxH], next[kMaxH];
  int ngroups = 0;
  stamp++;
  for (int i = 0; i < g_num_bands; i++) {
    uint32 k = key(&g_bands[i]);
    next[i] = -1;
    if (k == kNoKey)
      continue;
    uint32 h = (k * 2654435761u) >> 23;  // 9 bits
    while (hstamp[h] == stamp && hkey[h] != k)
      h = (h + 1) & (kHash - 1);
    if (hstamp[h] != stamp) {
      hstamp[h] = stamp, hkey[h] = k, hgroup[h] = (int16)ngroups;
      first[ngroups] = last[ngroups] = (int16)i;
      ngroups++;
    } else {
      int g = hgroup[h];
      next[last[g]] = (int16)i, last[g] = (int16)i;
    }
  }
  if (rec)
    rec->frame = g_eye == 0 ? g_frame_no : 0, rec->n = ngroups;
  for (int g = 0; g < ngroups; g++) {
    setup(&g_bands[first[g]]);
    int start = Gpu_VertexCount();
    Gpu_BeginQuads();
    for (int i = first[g]; i >= 0; i = next[i])
      add(&g_bands[i]);
    Gpu_EndQuads();
    if (rec)
      rec->band[g] = first[g], rec->start[g] = start, rec->count[g] = Gpu_VertexCount() - start;
  }
}

static void AddBandQuad(const Band *b) {
  Gpu_AddQuad(0, b->y0, g_vw, b->y1, 0, 0, 0, 0);
}

static void AddBandSubQuad(const Band *b) {
  Gpu_AddQuad(0, b->y0, g_vw, b->y1, 0, 1.0f - b->y0 / (float)kTargetSize, (float)g_vw / g_tw,
              1.0f - b->y1 / (float)kTargetSize);
}

// Backdrop: color, and whether it has color math.
static uint32 BackdropKey(const Band *b) {
  if (b->blank)
    return kNoKey;
  return b->backdrop | (b->math_on && (b->math_layers & 0x20)) << 16 | (uint32)(255 - b->back_k) << 17 |
         (uint32)HazeOnSub(b) << 25;
}
static void BackdropSetup(const Band *b) {
  // All stencil bits (the main screen isn't cleared: this resets them).
  C3D_StencilTest(true, GPU_ALWAYS, (BackdropKey(b) >> 16 & 1) ? kStencilMath : 0, 0xff, 0xff);
  Gpu_TexEnvConstant((HazeOnSub(b) ? ColorFromSnesDim : ColorFromSnesHaze)(b->backdrop, 255, b->back_k));
}

static uint32 ClipKey(const Band *b) { return !b->blank && b->any_clip ? 0 : kNoKey; }
// The rows y0..y1 of a band's color window spans (g_row_clip / g_row_nomath), runs of
// rows with the same spans as one quad per span.
static void AddRowSpanQuads(const Band *b, const Spans *rows) {
  for (int y = b->y0, y1; y < b->y1; y = y1) {
    const Spans *sp = &rows[y];
    for (y1 = y + 1; y1 < b->y1 && SpansEqual(&rows[y1], sp); y1++) {}
    for (int k = 0; k < sp->n; k++)
      Gpu_AddQuad(sp->x0[k], y, sp->x1[k], y1, 0, 0, 0, 0);
  }
}
static void NoSetup(const Band *b) { (void)b; }
static void AddClipQuads(const Band *b) {
  AddRowSpanQuads(b, g_row_clip);
}
static uint32 NoMathKey(const Band *b) { return b->math_on && b->any_nomath ? 0 : kNoKey; }
static void AddNoMathQuads(const Band *b) {
  AddRowSpanQuads(b, g_row_nomath);
}

// Color math, part 1: math pixels over a subscreen layer pixel, main +- sub (halved).
static uint32 SubMathKey(const Band *b) {
  if (!b->math_on || !(b->use_sub && b->sub))
    return kNoKey;
  return b->subtract | b->half << 1;
}
static void SubMathSetup(const Band *b) {
  GPU_BLENDEQUATION eq = b->subtract ? GPU_BLEND_REVERSE_SUBTRACT : GPU_BLEND_ADD;
  if (b->half) {
    C3D_BlendingColor(0x80808080);
    C3D_AlphaBlend(eq, GPU_BLEND_ADD, GPU_CONSTANT_COLOR, GPU_CONSTANT_COLOR, GPU_ZERO, GPU_ONE);
  } else {
    C3D_AlphaBlend(eq, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ZERO, GPU_ONE);
  }
  if (g_merge_math)
    C3D_StencilTest(true, GPU_EQUAL, kStencilMath, kStencilMath, 0);
  else
    C3D_StencilTest(true, GPU_EQUAL, kStencilMath | kStencilSub, 0xff, 0);
  Gpu_TexEnvTexture();
  C3D_TexBind(0, g_cur_sub_tex);
}

// Color math, part 2: math pixels over subscreen backdrop (or math with the fixed color):
// main +- fixed. The SNES doesn't halve against the subscreen backdrop, only against the
// fixed color when the subscreen isn't used.
static uint32 FixedMathKey(const Band *b) {
  if (!b->math_on || (g_merge_math && b->use_sub && b->sub))
    return kNoKey;
  bool half = b->half && !b->use_sub, with_sub = b->use_sub && b->sub;
  return (b->fixed & 0x7fff) | b->subtract << 15 | half << 16 | with_sub << 17 |
         (uint32)(255 - b->fixed_k) << 18 | (uint32)HazeOnSub(b) << 26;
}
static void FixedMathSetup(const Band *b) {
  GPU_BLENDEQUATION eq = b->subtract ? GPU_BLEND_REVERSE_SUBTRACT : GPU_BLEND_ADD;
  if (b->half && !b->use_sub) {
    C3D_BlendingColor(0x80808080);
    C3D_AlphaBlend(eq, GPU_BLEND_ADD, GPU_CONSTANT_COLOR, GPU_CONSTANT_COLOR, GPU_ZERO, GPU_ONE);
  } else {
    C3D_AlphaBlend(eq, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ZERO, GPU_ONE);
  }
  if (b->use_sub && b->sub)
    C3D_StencilTest(true, GPU_EQUAL, kStencilMath, kStencilMath | kStencilSub, 0);
  else
    C3D_StencilTest(true, GPU_EQUAL, kStencilMath, kStencilMath, 0);
  // (The subscreen's backdrop with the haze on the subscreen; halved math with a dimmed
  // fixed color: the haze on both halves, so it stays whole.)
  bool haze = !b->subtract && (HazeOnSub(b) || (b->half && !b->use_sub));
  Gpu_TexEnvConstant((haze ? ColorFromSnesHaze : ColorFromSnesDim)(b->fixed, 255, b->fixed_k));
}

// Brightness and forced blank: 16 = black (blank or brightness 0), else dst * k / 15.
static uint32 BrightnessKey(const Band *b) {
  if (b->blank || b->brightness == 0)
    return 16;
  return b->brightness == 15 ? kNoKey : b->brightness;
}
static void BrightnessSetup(const Band *b) {
  if (BrightnessKey(b) == 16) {
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    Gpu_TexEnvConstant(Gpu_Rgba(0, 0, 0, 255));
  } else {
    u8 k = b->brightness * 255 / 15;
    C3D_BlendingColor(Gpu_Rgba(k, k, k, 255));
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_CONSTANT_COLOR, GPU_ZERO, GPU_ONE);
    Gpu_TexEnvConstant(0xffffffff);
  }
}

// The subscreen's start in bands that do math with it, per band when the depth cues blur
// or dim the fixed color (DrawEye).
static uint32 SubStartKey(const Band *b) {
  return b->math_on && b->use_sub && b->sub ?
         (b->fixed & 0x7fff) | (uint32)(255 - b->fixed_k) << 15 | (uint32)HazeOnSub(b) << 23 : kNoKey;
}
static void SubStartSetup(const Band *b) {
  Gpu_TexEnvConstant((HazeOnSub(b) ? ColorFromSnesHaze : ColorFromSnesDim)(b->fixed, 0, b->fixed_k));
}

static void SetEyeShifts(int eye);
static void DrawEye(C3D_RenderTarget *main_rt, C3D_RenderTarget *sub_rt, C3D_Tex *sub_tex,
                    bool need_sub);

void GpuPpu_Draw(enum DisplayMode mode) {
  if (aptShouldClose())  // closing: the GPU is the HOME Menu's (Video_Closing)
    return;
  uint64_t t_wait = svcGetSystemTick();
  C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
  uint64_t t_tex = svcGetSystemTick();
  g_gpu_ppu_stats.wait_ticks = t_tex - t_wait;
  Gpu_ResetVertices();
  SetDepthCues(Video_StereoOn() && g_stereo_ok);
  WriteTextures();
  UpdateHaze();  // (the visible tiles are decoded now)
  g_gpu_ppu_stats.tex_ticks = svcGetSystemTick() - t_tex;
  g_gpu_ppu_stats.early_ticks = 0;
  memset(g_gpu_ppu_stats.early_part, 0, sizeof(g_gpu_ppu_stats.early_part));
  memset(g_gpu_ppu_stats.eye_ticks, 0, sizeof(g_gpu_ppu_stats.eye_ticks));
  g_gpu_ppu_stats.bottom_upload_ticks = 0;
#ifdef PPU_FAST_PROFILE
  uint64_t prof_cmds = PpuFast_ProfileClock();
#endif
  Gpu_BindQuadProgram();
  uint32 fill0 = g_gpu_fill;
  // The targets are never cleared per frame (see DrawSpritesToObjTexture), so once at the
  // start: rows nothing draws (224-255, read by bilinear sampling at the bottom edge, e.g.
  // the bottom screen's mask) stay black instead of whatever VRAM held.
  if (!g_targets_cleared) {
    g_targets_cleared = true;
    C3D_RenderTarget *rts[] = { g_main_rt, g_sub_rt, g_obj_rt, g_main_rt_r, g_sub_rt_r, g_obj_rt_r };
    for (size_t i = 0; i < countof(rts); i++)
      if (rts[i])
        C3D_RenderTargetClear(rts[i], C3D_CLEAR_ALL, 0x000000ff, 0);
  }

  // An eye needs its own picture only if something moves: a layer, a sprite or a block.
  bool stereo = Video_StereoOn() && g_stereo_ok, moved = false;
  for (int i = 0; i < g_num_bands && stereo && !moved; i++)
    for (int c = 0; c < kStereo_Classes; c++)
      moved |= Stereo_EyeShift(g_bands[i].depth.d[c], 0) != Stereo_EyeShift(g_bands[i].depth.d[c], 1);
  moved |= stereo && (g_sprites_move || g_num_block_levels);
  if (g_gpu_skip & kGpuSkip_RightEye)
    moved = false;

  // 1. Sprites into the OBJ texture (3D: one per eye, each sprite at its own shift).
#ifdef PPU_FAST_PROFILE
  uint64_t prof_obj = PpuFast_ProfileClock();
#endif
  DrawSpritesToObjTexture(moved ? 0 : -1, g_obj_rt);
  if (moved && !g_shared_eyes)
    DrawSpritesToObjTexture(1, g_obj_rt_r);
#ifdef PPU_FAST_PROFILE
  g_ppu_fast_profile[kPpuProf_GpuObj] += PpuFast_ProfileClock() - prof_obj;
#endif
  // 3D: the GPU starts on the sprite textures while the CPU builds the left eye (and
  // again after it, below): the earlier it starts, the sooner a frame heavy for the GPU
  // is done (the disco-ball room waited ~4 ms for the left eye's commands).
  // Not with shared targets (widescreen): there only one eye's sprites are drawn here, and
  // starting an idle GPU cost ~1.3 ms of CPU each time on an Old 3DS (a request to the GSP
  // service, which runs on core 1 next to the audio thread; widescreen 3D title, measured:
  // the two starts before the bottom screen 2.6 ms, the one after it, with the GPU busy,
  // 0.1). The sprites go with the left eye's start instead.
  if (moved && !g_shared_eyes && !(g_gpu_skip & kGpuTest_NoEarlyStart)) {
    uint64_t t_early = svcGetSystemTick();
    Gpu_StartQueueEarly();
    uint64_t d = svcGetSystemTick() - t_early;
    g_gpu_ppu_stats.early_ticks += d, g_gpu_ppu_stats.early_part[0] += d;
  }

  // 1b. Mosaic layers at block resolution.
  memset(g_mos_used, 0, sizeof(g_mos_used));
  for (int i = 0; i < g_num_bands; i++)
    for (int l = 0; l < 3; l++)
      if (g_bands[i].mosaic_layers & (1 << l) && g_bands[i].slot[l])
        for (int p = 0; p < 2; p++)
          if (g_bands[i].slot[l]->pixels[p])
            g_mos_used[l][p] = true;
  bool any_mosaic = false;
  for (int l = 0; l < 3; l++)
    for (int p = 0; p < 2; p++)
      any_mosaic |= g_mos_used[l][p];
  if (any_mosaic) {
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    Gpu_TexEnvTexture();
    for (int l = 0; l < 3; l++)
      for (int p = 0; p < 2; p++)
        if (g_mos_used[l][p])
          RenderMosaicLayer(l, p);
  }

  // 2-6 for each eye (3D: the left eye into g_main_tex, the right one into g_main_tex_r).
  bool need_sub = false;
  g_merge_math = true;
  for (int i = 0; i < g_num_bands; i++) {
    const Band *b = &g_bands[i];
    if (!(b->math_on && b->use_sub && b->sub))
      continue;
    if (b->half || (need_sub && b->fixed != g_merge_fixed))
      g_merge_math = false;
    need_sub = true;
    g_merge_fixed = b->fixed;
  }
  g_merge_math &= need_sub;
  uint32 fill1 = g_gpu_fill;
  g_gpu_fill_part[kFill_Prep] += fill1 - fill0;
  if (g_gpu_skip & kGpuSkip_Sub)
    need_sub = false;
#ifdef PPU_FAST_PROFILE
  uint64_t prof_eyes = PpuFast_ProfileClock();
#endif
  Video_SetPictureWidth(g_vw);
  Video_SetPictureHeight(g_vh);
  for (int eye = 0; eye < (moved ? 2 : 1); eye++) {
    uint64_t t_eye = svcGetSystemTick();
    SetEyeShifts(moved ? eye : -1);
    // (Shared targets: the right eye's sprites and picture go where the left eye's were,
    // after the left picture's copy to the top screen below.)
    bool own = eye && !g_shared_eyes;
    if (eye && g_shared_eyes) {
      DrawSpritesToObjTexture(1, g_obj_rt);
      Gpu_BindQuadProgram();
    }
    g_cur_obj_tex = own ? &g_obj_tex_r : &g_obj_tex;
    DrawEye(own ? g_main_rt_r : g_main_rt, own ? g_sub_rt_r : g_sub_rt, own ? &g_sub_tex_r : &g_sub_tex,
            need_sub);
    g_gpu_ppu_stats.eye_ticks[eye] += svcGetSystemTick() - t_eye;
    // 3D: the GPU draws the left eye while the CPU builds the right one (it only stores the
    // vertices so far: cheap, so every 3D frame does it).
    if (moved && eye == 0 && (g_shared_eyes || !(g_gpu_skip & kGpuTest_NoEarlyStart))) {
      uint64_t t_early = svcGetSystemTick();
      // The left eye first, on its own: the GPU draws it while the CPU builds the left
      // picture and the bottom screen (Old 3DS, widescreen 3D title: the GPU got the left
      // eye only after those, ~5 ms of CPU, and still had 10.7 ms to draw after the
      // frame's last submit: 42 fps).
      if (!(g_gpu_skip & kGpuTest_NoEarlyStart))
        Gpu_StartQueueEarly();
      g_gpu_ppu_stats.early_part[4] += svcGetSystemTick() - t_early;
      // With it, what only needs the left eye: its picture on the top screen and the
      // bottom screen (before, the GPU got those after the right eye, at the frame's end).
      Video_PresentGpuLeft(mode, &g_main_tex, 1.0f, 1.0f - (float)g_vh / kTargetSize, 255);
      Gpu_BindQuadProgram();
      uint64_t t_start = svcGetSystemTick();
      if (!(g_gpu_skip & kGpuTest_NoEarlyStart))
        Gpu_StartQueueEarly();
      uint64_t t_end = svcGetSystemTick();
      g_gpu_ppu_stats.early_ticks += t_end - t_early;
      g_gpu_ppu_stats.early_part[3] += t_end - t_start;
    }
  }
  g_eye = -1;
#ifdef PPU_FAST_PROFILE
  g_ppu_fast_profile[kPpuProf_GpuEyes] += PpuFast_ProfileClock() - prof_eyes;
#endif

  g_gpu_fill_part[kFill_Eyes] += g_gpu_fill - fill1;

  // 7. To the screen.
#ifdef PPU_FAST_PROFILE
  uint64_t prof_present = PpuFast_ProfileClock();
  g_ppu_fast_profile[kPpuProf_GpuCommands] += prof_present - prof_cmds;
#endif
  uint64_t t_present = svcGetSystemTick();
  Video_PresentGpu(mode, &g_main_tex, !moved ? NULL : g_shared_eyes ? &g_main_tex : &g_main_tex_r, 1.0f,
                   1.0f - (float)g_vh / kTargetSize, 255);
  g_gpu_ppu_stats.present_ticks = svcGetSystemTick() - t_present;
#ifdef PPU_FAST_PROFILE
  g_ppu_fast_profile[kPpuProf_GpuPresent] += PpuFast_ProfileClock() - prof_present;
#endif
}

// This eye's shift of every layer class in every band (eye -1: none).
static void SetEyeShifts(int eye) {
  g_eye = eye;
  for (int i = 0; i < g_num_bands; i++) {
    Band *b = &g_bands[i];
    for (int c = 0; c < kStereo_Classes; c++)
      b->dx[c] = eye < 0 ? 0 : Stereo_EyeShift(b->depth.d[c], eye);
  }
}

// Steps 2-6 of GpuPpu_Draw: one eye's picture into main_rt.
static void DrawEye(C3D_RenderTarget *main_rt, C3D_RenderTarget *sub_rt, C3D_Tex *sub_tex,
                    bool need_sub) {
  g_cur_sub_tex = sub_tex;
  // 2. Subscreen (only if some band does color math with it).
  if (need_sub) {
    // Not cleared (see DrawSpritesToObjTexture): the bands the math reads it in start out
    // as the subscreen backdrop, transparent (alpha 0: no layer pixel), or with merged
    // math the fixed color.
    C3D_FrameDrawOn(sub_rt);
    Gpu_SetPixelProjection(g_tw, kTargetSize, false);
    C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
    C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    Gpu_TexEnvConstant(g_merge_math ? ColorFromSnes(g_merge_fixed, 0) : 0);
    if ((g_cue_blur_any && !g_merge_math) || (g_back_dim_any && g_merge_math)) {
      // Blurred layers' edges blend into what's under them: there the band's fixed color,
      // which the math uses where the subscreen has no layer pixel (and with merged math
      // the start is that color, dimmed with the band's backdrop).
      DrawBandsGrouped(SubStartKey, SubStartSetup, AddBandQuad);
    } else {
      Gpu_BeginQuads();
      for (int i = 0; i < g_num_bands; i++) {
        const Band *b = &g_bands[i];
        if (b->math_on && b->use_sub && b->sub)
          AddBandQuad(b);
      }
      Gpu_EndQuads();
    }
    Gpu_TexEnvTexture();
    DrawLayers(true, false);
  }

  // 3. Main screen: backdrop, then layers, recording color math in the stencil buffer.
  // Not cleared: the backdrop covers every band that isn't blank and sets all its stencil
  // bits; blank bands are made black by step 6, and nothing reads their stencil.
  C3D_FrameDrawOn(main_rt);
  Gpu_SetPixelProjection(g_tw, kTargetSize, false);
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
  C3D_AlphaTest(false, GPU_ALWAYS, 0);
  C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
  DrawBandsGrouped(BackdropKey, BackdropSetup, AddBandQuad);
  Gpu_TexEnvTexture();
  if (!(g_gpu_skip & kGpuSkip_MainLayers))
    DrawLayers(false, false);

  // Color window: regions clipped to black (the main color only; color math still
  // applies to them), and regions where color math is prevented (clear stencil bit 0).
  C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
  Gpu_TexEnvConstant(Gpu_Rgba(0, 0, 0, 255));
  DrawBandsGrouped(ClipKey, NoSetup, AddClipQuads);
  C3D_StencilTest(true, GPU_ALWAYS, 0, 0xff, kStencilMath);
  C3D_DepthTest(false, GPU_ALWAYS, 0);
  DrawBandsGrouped(NoMathKey, NoSetup, AddNoMathQuads);
  C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);

  // 4. Where the subscreen has layer pixels, set stencil bit 1 (colors untouched). The
  // subscreen texture was cleared to alpha 0 and layer pixels have alpha > 0, so one pass
  // over it with an alpha test does it. (Not needed when the math is merged.)
  if (need_sub && !g_merge_math) {
    C3D_DepthTest(false, GPU_ALWAYS, 0);
    Gpu_TexEnvTexture();
    C3D_AlphaTest(true, GPU_GREATER, 0);
    C3D_StencilTest(true, GPU_ALWAYS, kStencilSub, 0xff, kStencilSub);
    C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_REPLACE);
    C3D_TexBind(0, sub_tex);
    Gpu_BeginQuads();
    for (int i = 0; i < g_num_bands; i++) {
      const Band *b = &g_bands[i];
      if (b->math_on && b->use_sub && b->sub)
        AddBandSubQuad(b);
    }
    Gpu_EndQuads();
    C3D_AlphaTest(false, GPU_ALWAYS, 0);
    C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
  }

  // 5. Color math, per band (grouped by settings).
  C3D_StencilOp(GPU_STENCIL_KEEP, GPU_STENCIL_KEEP, GPU_STENCIL_KEEP);
  if (!(g_gpu_skip & kGpuSkip_Math)) {
    DrawBandsGrouped(SubMathKey, SubMathSetup, AddBandSubQuad);
    DrawBandsGrouped(FixedMathKey, FixedMathSetup, AddBandQuad);
  }

  // 6. Brightness and forced blank, per band (grouped).
  C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
  DrawBandsGrouped(BrightnessKey, BrightnessSetup, AddBandQuad);
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
}

// ---------------------------------------------------------------------------
// The frame just drawn, for the bottom screen (bottom_3ds.c): valid from GpuPpu_Draw's
// texture updates until the next GpuPpu_Prepare. Rows there are the window's (the tall
// view's picture row - g_vt).

static const Band *BandAt(int row) {
  for (int i = 0; i < g_num_bands; i++)
    if (g_bands[i].y0 <= row && row < g_bands[i].y1)
      return &g_bands[i];
  return NULL;
}

bool GpuPpu_LineInfo(int row, int layer, GpuPpuLine *out) {
  const Band *b = BandAt(row + g_vt);
  if (!b)
    return false;
  out->blank = b->blank;
  out->brightness = b->brightness;
  out->mosaic = b->mosaic_layers ? b->mosaic_n : 1;
  // On, even where windows hide it (a closing circle or box hides it on the middle line
  // well before the screen is black: the bottom draws it, masked by the top frame).
  out->layer_on = !b->m7 && b->slot[layer] && (b->enabled & (1 << layer));
  out->mode7 = b->m7;
  return true;
}

// What band i shows of layer l for GpuPpu_DrawLayer: the band itself, or within the
// status bar's rows the reference band (the status bar is BG3, which is the background
// in some levels; in the tall view also the rows where layer 3 is the status bar's). NULL:
// nothing.
static const Band *LayerSource(int i, int l, const Band *ref, int hud_rows) {
  const Band *g = &g_bands[i];
  const Band *b = ref && (g->y1 - g_vt <= hud_rows || LayerOff(g, l) != g_vt) ? ref : g;
  return !b->blank && !b->m7 && b->slot[l] && (b->enabled & (1 << l)) ? b : NULL;
}

static bool SameLayerSource(const Band *a, const Band *b, int l) {
  return a->slot[l] == b->slot[l] && a->hscroll[l] == b->hscroll[l] && a->vscroll[l] == b->vscroll[l];
}

void GpuPpu_DrawLayer(int l, int x0, int x1, int ref_row, int hud_rows, bool linear) {
  const Band *ref = BandAt(ref_row + g_vt);
  // (AddLayerBand's blur mode is the top's depth cue pass, whichever ran last: not here.)
  bool layer_blur = g_layer_blur;
  g_layer_blur = false;
  for (int p = 0; p < 2; p++) {
    LayerSlot *bound = NULL;
    for (int i = 0, j; i < g_num_bands; i = j) {
      const Band *src = LayerSource(i, l, ref, hud_rows);
      // Runs of bands showing the layer the same way (same layer data and scroll) are one
      // strip (a spotlight's color window makes a band per line: drawn per band, that
      // was thousands of quads). Windows are left to the top frame's mask (bottom_3ds.c).
      for (j = i + 1; j < g_num_bands && g_bands[j].y0 == g_bands[j - 1].y1; j++) {
        const Band *next = LayerSource(j, l, ref, hud_rows);
        if (!src || !next || !SameLayerSource(src, next, l))
          break;
      }
      if (!src || !src->slot[l]->pixels[p])
        continue;
      Band b = *src;
      b.y0 = g_bands[i].y0 - g_vt, b.y1 = g_bands[j - 1].y1 - g_vt;  // (window rows)
      b.vscroll[l] += g_vt;
      // (x0, x1 are the bottom screen's 256 columns: the picture's middle ones, which stand
      // still with the view at a level's end, where the SNES window moves on.)
      b.hscroll[l] += (g_vw - kScreenW) / 2;
      LayerSlot *s = b.slot[l];
      if (s != bound) {
        if (bound) {
          Gpu_EndQuads();
          C3D_TexSetFilter(&bound->tex[p], GPU_NEAREST, GPU_NEAREST);  // as the top renderer wants it
        }
        if (linear)
          C3D_TexSetFilter(&s->tex[p], GPU_LINEAR, GPU_LINEAR);
        C3D_TexBind(0, &s->tex[p]);
        bound = s;
        Gpu_BeginQuads();
      }
      AddLayerBand(&b, b.y1, l, p, x0, x1, 0, -1, 0, 0);
    }
    if (bound) {
      Gpu_EndQuads();
      C3D_TexSetFilter(&bound->tex[p], GPU_NEAREST, GPU_NEAREST);
    }
  }
  g_layer_blur = layer_blur;
}

// CGRAM 0, or, when that's black and color math is on for the backdrop, with the fixed
// color added or subtracted (how SMW often makes its skies, and their gradients).
static uint16 ShownBackdrop(const Band *b) {
  uint16 c = b->backdrop;
  if (b->blank)
    return 0;
  if (c != 0 || !(b->math_layers & 0x20))
    return c;
  int rgb[3] = { c & 31, c >> 5 & 31, c >> 10 & 31 };
  int fix[3] = { b->fixed & 31, b->fixed >> 5 & 31, b->fixed >> 10 & 31 };
  for (int i = 0; i < 3; i++) {
    int v = b->subtract ? rgb[i] - fix[i] : rgb[i] + fix[i];
    if (b->half)
      v /= 2;
    rgb[i] = v < 0 ? 0 : v > 31 ? 31 : v;
  }
  return (uint16)(rgb[0] | rgb[1] << 5 | rgb[2] << 10);
}

void GpuPpu_DrawBackdrop(int x0, int x1) {
  for (int i = 0, j; i < g_num_bands; i = j) {
    uint16 c = ShownBackdrop(&g_bands[i]);
    for (j = i + 1; j < g_num_bands && ShownBackdrop(&g_bands[j]) == c; j++) {}
    Gpu_TexEnvConstant(ColorFromSnes(c, 255));
    Gpu_DrawQuad(x0, g_bands[i].y0 - g_vt, x1, g_bands[j - 1].y1 - g_vt, 0, 0, 0, 0);
  }
}


C3D_Tex *GpuPpu_FrameTexture(void) {
  return &g_main_tex;
}

int GpuPpu_FrameWindowX(void) {
  return (g_vw - kScreenW) / 2;  // (the picture's middle 256 columns, as GpuPpu_DrawLayer)
}

int GpuPpu_FrameWindowY(void) {
  return g_vt;
}

void GpuPpu_FillLayerRows(int l, int ref_row, int y0, int y1) {
  const Band *ref = BandAt(ref_row + g_vt);
  if (!ref || !ref->slot[l] || !g_draw_ppu)
    return;
  int off = LayerOff(ref, l);
  FillVisible(ref->slot[l], g_draw_ppu, y0 + off, y1 + off, ref->hscroll[l], ref->vscroll[l], 0);  // (the picture's columns: more than the window's)
  FlushStoredBlocks();
}
