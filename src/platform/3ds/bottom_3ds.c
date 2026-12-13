// The bottom screen, drawn by the GPU.
//
// The menu UI (ui_3ds.c) is drawn by the CPU into a picture in memory, only when it
// changes; here the changed rectangle is converted into a texture, and the screen is the
// GPU drawing that texture (only the 8x8 blocks with something on them). Its pixels of
// kUiTransparent show what's drawn underneath: black, or the LEVEL theme's background
// while playing (BottomBg), every frame:
//
//  Live, from the GPU renderer's own layer textures (gpu_ppu.c): the layer (and the
//  backdrop) as the frame shows it, every band with its own scroll, the part of the
//  game's screen shown drawn straight at 160x120 into g_cells with bilinear sampling
//  (each texel about a 2x2 average of the screen's pixels); scaled up bilinearly that's
//  the same soft picture the CPU builds for the menu (menu_theme_3ds.c).
//  Otherwise (mode 7, frames the CPU renderer drew, ...): the CPU's picture, uploaded
//  into g_pic when it changes, plus a constant color while the sky is brighter than when
//  it was built (Bowser's lightning, BottomBg.sky: no upload, the same pass).
//  The live picture is then multiplied by a mask of where the top screen's frame isn't
//  black (one texel per 8x8 block of the game's screen, from the GPU renderer's finished
//  frame): wherever the game shows black for whatever reason (windows closing as a box
//  or circle, color math switched off, letterboxes, black frames made of tiles in the
//  credits), the bottom is black too, without redoing the SNES's rules for one layer.
//  Either one goes on the screen at the game's brightness (and the live picture's
//  dimming), one constant color; with the game's mosaic on, first sampled at the middle
//  of each mosaic block (into g_blocks) and drawn with nearest filtering.
//
// The Old 3DS GPU is slow at filling pixels (full 320x240 passes cost ~1 ms each on
// hardware), so the live background is one 160x120 pass and one 320x240 pass, all
// 16-bit. A frame where the UI didn't change and there's no background draws nothing:
// the screen keeps its picture (citro3d only transfers render targets drawn in the frame).
#include <3ds.h>
#include <citro3d.h>
#include <string.h>

#include "bottom_3ds.h"
#include "gpu_3ds.h"
#include "gpu_ppu.h"
#include "ui_3ds.h"

enum {
  kTexW = 512, kTexH = 256,            // UI and CPU picture (CPU-written)
  kCellsTexW = 256, kCellsTexH = 128,  // g_cells, g_blocks
  kCellsW = kUiW / 2, kCellsH = kUiH / 2,
  kHudRows = 40,                       // SMW's status bar (see GpuPpu_DrawLayer)
  kBlocksX = kUiW / 8, kBlocksY = kUiH / 8,
  kHoldFrames = 30,                    // see g_since_live
  kFlashK = 154,                       // BottomBg.sky's flash at 60% (1/256), like the live picture's dimming
};

// Render target → bottom screen framebuffer (RGB565, see Bottom_Take).
#define BOTTOM_TRANSFER_FLAGS                                                   \
  (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
   GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB565) |                               \
   GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB565) |                              \
   GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

static C3D_RenderTarget *g_screen_rt, *g_cells_rt, *g_blocks_rt;
static C3D_Tex g_ui_tex, g_pic_tex, g_cells_tex, g_blocks_tex;
// The mask: three halvings of the top frame, 128x112, 64x56, 32x28 (in 128, 64, 32
// square textures), then the 32x28 cleaned of small black things, in two passes (the
// last one inverted, 1 = black; see BuildMask).
static C3D_RenderTarget *g_mask_rt[5];
static C3D_Tex g_mask_tex[5];
static bool g_ok, g_taken, g_was_on, g_avail;
static bool g_ui_empty = true;              // the UI texture is all see-through: not drawn
static bool g_ui_opaque[kBlocksY][kBlocksX];  // blocks of it with something on them
// Frames since the background was last live. On a frame the GPU renderer drew outside
// mode 7, a layer that's off means black (text screens, the next map loading): the CPU
// picture would be of another scene. It's only for mode 7 rooms (at once) and frames
// the CPU renderer draws (after kHoldFrames of them: a transition can have a few).
static int g_since_live = kHoldFrames;
static bool g_cells_ok;                     // g_cells holds the last live picture (BottomBg.held)
static bool g_pic_valid;                    // g_pic holds the picture with id g_pic_id
static uint32_t g_pic_id;
static bool B_on;
static BottomBg B = { .layer = 1, .w = 256, .h = 224, .k = 154, .bright = 15, .mosaic = 1 };
static uint8_t g_morton[64];  // offset of pixel (x, y) in an 8x8 GPU block (Z-order)

static C3D_RenderTarget *TargetOf(C3D_Tex *tex, int w, int h, GPU_TEXCOLOR fmt) {
  if (!C3D_TexInitVRAM(tex, w, h, fmt))
    return NULL;
  C3D_TexSetWrap(tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
  return C3D_RenderTargetCreateFromTex(tex, GPU_TEXFACE_2D, 0, -1);
}

bool Bottom_Init(void) {
  for (int y = 0; y < 8; y++)
    for (int x = 0; x < 8; x++)
      g_morton[y * 8 + x] = (x & 1) | (y & 1) << 1 | (x & 2) << 1 | (y & 2) << 2 | (x & 4) << 2 | (y & 4) << 3;
  // Like the top screen's: the screen rotated (240 wide, 320 high).
  g_screen_rt = C3D_RenderTargetCreate(kUiH, kUiW, GPU_RB_RGB565, -1);
  g_cells_rt = TargetOf(&g_cells_tex, kCellsTexW, kCellsTexH, GPU_RGB565);
  g_blocks_rt = TargetOf(&g_blocks_tex, kCellsTexW, kCellsTexH, GPU_RGB565);
  for (int i = 0; i < 5; i++) {
    int size = i < 3 ? 128 >> i : 32;
    if (!(g_mask_rt[i] = TargetOf(&g_mask_tex[i], size, size, GPU_RGB565)))
      return false;
    C3D_TexSetFilter(&g_mask_tex[i], i < 4 ? GPU_NEAREST : GPU_LINEAR, i < 4 ? GPU_NEAREST : GPU_LINEAR);
  }
  // The CPU writes the UI and picture textures, so they live in linear memory (see
  // gpu_ppu.c).
  if (!g_screen_rt || !g_cells_rt || !g_blocks_rt || !C3D_TexInit(&g_ui_tex, kTexW, kTexH, GPU_RGBA5551) ||
      !C3D_TexInit(&g_pic_tex, kTexW, kTexH, GPU_RGB565))
    return false;
  C3D_TexSetFilter(&g_ui_tex, GPU_NEAREST, GPU_NEAREST);
  C3D_TexSetFilter(&g_pic_tex, GPU_LINEAR, GPU_LINEAR);
  C3D_TexSetWrap(&g_pic_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
  C3D_TexSetFilter(&g_cells_tex, GPU_LINEAR, GPU_LINEAR);
  C3D_TexSetFilter(&g_blocks_tex, GPU_NEAREST, GPU_NEAREST);
  g_ok = true;
  return true;
}

extern u32 __ctru_linear_heap, __ctru_linear_heap_size;  // libctru

void Bottom_Take(void) {
  // Frames that start the GPU early end without citro3d's flush of the whole linear heap
  // (video_3ds.c): write back anything the CPU left in the cache here (the console's
  // writes to the bottom framebuffer), once, so it can't land on the GPU's pixels later.
  GSPGPU_FlushDataCache((const void *)__ctru_linear_heap, __ctru_linear_heap_size);
  gfxSetScreenFormat(GFX_BOTTOM, GSP_RGB565_OES);
  gfxSetDoubleBuffering(GFX_BOTTOM, true);
  if (g_ok)
    C3D_RenderTargetSetOutput(g_screen_rt, GFX_BOTTOM, GFX_LEFT, BOTTOM_TRANSFER_FLAGS);
  g_taken = g_ok;
}

void Bottom_Release(void) {
  if (g_taken)
    C3D_RenderTargetDetachOutput(g_screen_rt);
  gfxSetDoubleBuffering(GFX_BOTTOM, false);
  g_taken = false;
}

void Bottom_SetBackground(bool on, const BottomBg *bg) {
  B_on = on;
  if (bg)
    B = *bg;
}

bool Bottom_LiveAvailable(void) {
  return g_avail;
}

// ---------------------------------------------------------------------------
// Textures the CPU writes. Texture block row 0 is the top (v = 1, as in gpu_ppu.c).

static inline uint16_t *Block(C3D_Tex *tex, int tx, int ty) {
  return (uint16_t *)tex->data + (ty * (kTexW / 8) + tx) * 64;
}

static void FlushTileRows(C3D_Tex *tex, int ty0, int ty1) {
  GSPGPU_FlushDataCache(Block(tex, 0, ty0), (ty1 - ty0) * (kTexW / 8) * 64 * sizeof(uint16_t));
}

// The changed part of the UI picture into its texture (RGB565 → RGBA5551, the key color
// see-through), whole 8x8 blocks, noting which blocks have something on them. All
// see-through (the background on and nothing on it) isn't drawn at all.
static void UploadUi(void) {
  if (Ui_TakeCleared()) {
    g_ui_empty = true;
    memset(g_ui_opaque, 0, sizeof(g_ui_opaque));
  }
  int x0, y0, x1, y1;
  if (!Ui_TakeChanged(&x0, &y0, &x1, &y1))
    return;
  int flush0 = y0 >> 3, flush1 = (y1 >> 3) + 1;
  if (g_ui_empty) {  // what isn't redrawn now is see-through
    memset(Block(&g_ui_tex, 0, 0), 0, kBlocksY * (kTexW / 8) * 64 * sizeof(uint16_t));
    g_ui_empty = false;
    flush0 = 0, flush1 = kBlocksY;
  }
  const uint16_t *src = Ui_Screen();
  for (int ty = y0 >> 3; ty <= y1 >> 3; ty++) {
    for (int tx = x0 >> 3; tx <= x1 >> 3; tx++) {
      uint16_t *block = Block(&g_ui_tex, tx, ty);
      bool opaque = false;
      for (int x = 0; x < 8; x++) {
        const uint16_t *col = src + UI_INDEX(tx * 8 + x, ty * 8);  // rows below at -1, -2...
        for (int y = 0; y < 8; y++) {
          uint16_t c = col[-y];
          bool see_through = c == kUiTransparent;
          opaque |= !see_through;
          block[g_morton[y * 8 + x]] = see_through ? 0 : (c & 0xffc0) | (c & 0x1f) << 1 | 1;
        }
      }
      g_ui_opaque[ty][tx] = opaque;
    }
  }
  FlushTileRows(&g_ui_tex, flush0, flush1);
}

// The CPU picture into g_pic (same RGB565), with its last column and row repeated to the
// texture's edge (the mosaic's edge blocks sample a little past it).
static void UploadPicture(const uint16_t *pic) {
  for (int ty = 0; ty < kTexH / 8; ty++) {
    for (int tx = 0; tx < 336 / 8; tx++) {
      uint16_t *block = Block(&g_pic_tex, tx, ty);
      for (int x = 0; x < 8; x++) {
        int sx = tx * 8 + x < kUiW ? tx * 8 + x : kUiW - 1;
        for (int y = 0; y < 8; y++) {
          int sy = ty * 8 + y < kUiH ? ty * 8 + y : kUiH - 1;
          block[g_morton[y * 8 + x]] = pic[UI_INDEX(sx, sy)];
        }
      }
    }
  }
  FlushTileRows(&g_pic_tex, 0, kTexH / 8);
}

// ---------------------------------------------------------------------------
// Drawing

// u, v of texel position (x, y) (y from the top) in a texture of w x h.
#define U(x, w) ((float)(x) / (w))
#define V(y, h) (1.0f - (float)(y) / (h))

static void ReplaceBlend(void) {
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
  C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
  C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

// The live layer over its backdrop into g_cells: the part (B.x, B.y)-(B.x + B.w, B.y +
// B.h) of the game's screen onto 160x120 texels. (Texels past them are stale: nothing
// samples them, see DrawPicture.)
static void DrawCells(void) {
  C3D_FrameDrawOn(g_cells_rt);
  Gpu_SetProjection(B.x, B.x + B.w * (float)kCellsTexW / kCellsW, B.y + B.h * (float)kCellsTexH / kCellsH, B.y);
  GpuPpu_DrawBackdrop(B.x, B.x + B.w);
  Gpu_TexEnvTexture();
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA, GPU_ONE, GPU_ONE_MINUS_SRC_ALPHA);
  if (B.continuous)  // every line at one scroll: parts the top doesn't show
    GpuPpu_FillLayerRows(B.layer, B.y + B.h / 2, B.y, B.y + B.h);
  if (!B.no_layer)
    GpuPpu_DrawLayer(B.layer, B.x, B.x + B.w, B.y + B.h / 2, B.continuous ? kUiH : kHudRows, true);
  ReplaceBlend();
}

// Along one axis of the mosaic: blocks [first, end) of n game pixels, the shown part
// starting at game pixel `from`, `s` texels of the picture per game pixel, the
// picture's last texel center at `last`. Block i samples its middle; blocks whose middle
// is past `last` sample `last` (stale texels beyond). Returns how many blocks sample
// inside, and the texel position of the edges of block `first` and of block `first +
// inside`.
static int BlockAxis(int first, int end, int n, int from, float s, float last, float *t0, float *t1) {
  int inside = 0;
  while (first + inside < end && ((first + inside + 0.5f) * n - from) * s <= last)
    inside++;
  *t0 = (first * n - from) * s, *t1 = ((first + inside) * n - from) * s;
  return inside;
}

// Where the top frame isn't black: a texel of g_mask_tex[2] is 1 if any pixel of its 8x8
// block isn't black, 0 if all are. The first pass halves the frame with one bilinear
// sample per 2x2 (r + g + b, times 4, saturating), a quarter texel off the 2x2's corner
// so that it mixes texels on both axes wherever a GPU puts texel centers. The next two
// don't rely on filtering (Azahar took one texel of four when shrinking, leaving holes):
// they add up the four texels of each 2x2, each a nearest sample at a texel's center
// (saturating). Then a closing: g_mask_tex[3], a block stays black only if its 3x3
// neighbours are too, so black things smaller than ~3 blocks (a pipe's opening, a black
// enemy) don't darken the bottom in dots; and g_mask_tex[4], inverted (1 = black), a
// block is black again if any of its 3x3 neighbours in [3] is, so large black areas
// (transitions, letterboxes) keep their size instead of shrinking by a block on every
// side: that block showed whatever the layer holds under the game's black (in the
// credits cinema, map tiles left above a scene for two frames as its letterbox opened).
// Targets 1-4 are cleared once (nothing ever draws outside the passes' w x h, and the
// clean-up passes read one row past them), not per frame: on the Old 3DS each clear is a
// memory fill of its own in the GPU's queue. Each pass's first quad replaces instead.
static bool g_mask_cleared;

// Quads [first, first + n) of the current batch: the first with replace blending, the
// rest added (ONE, ONE).
static void DrawSumQuads(int first, int n) {
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
  Gpu_DrawRange(first, 6);
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ONE, GPU_ONE, GPU_ONE);
  Gpu_DrawRange(first + 6, (n - 1) * 6);
}

static void BuildMask(void) {
  if (!g_mask_cleared) {
    g_mask_cleared = true;
    for (int i = 1; i < 4; i++)
      C3D_RenderTargetClear(g_mask_rt[i], C3D_CLEAR_COLOR, 0, 0);
  }
  // (C3D_GetTexEnv marks a stage changed: fetch it again for every change:
  // changes through an older pointer are ignored.)
  C3D_Tex *frame = GpuPpu_FrameTexture();
  C3D_TexSetFilter(frame, GPU_LINEAR, GPU_LINEAR);
  C3D_TexEnv *env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_TEXTURE0, 0);
  C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_R, GPU_TEVOP_RGB_SRC_G, 0);
  C3D_TexEnvFunc(env, C3D_RGB, GPU_ADD);
  env = C3D_GetTexEnv(1);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_PREVIOUS, GPU_TEXTURE0, 0);
  C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_SRC_COLOR, GPU_TEVOP_RGB_SRC_B, 0);
  C3D_TexEnvFunc(env, C3D_RGB, GPU_ADD);
  C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_4);
  C3D_FrameDrawOn(g_mask_rt[0]);
  Gpu_SetPixelProjection(128, 128, false);
  C3D_TexBind(0, frame);
  int wx = GpuPpu_FrameWindowX(), wy = GpuPpu_FrameWindowY();
  Gpu_DrawQuad(0, 0, 128, 112, U(wx - 0.25f, frame->width), V(wy - 0.25f, 256), U(wx + 256 - 0.25f, frame->width),
               V(wy + 224 - 0.25f, 256));
  C3D_TexEnvInit(C3D_GetTexEnv(1));  // stage 1 passes through again
  C3D_TexSetFilter(frame, GPU_NEAREST, GPU_NEAREST);  // as the top screen wants it
  env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, 0, 0);
  C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
  C3D_TexEnvScale(env, C3D_RGB, GPU_TEVSCALE_4);
  for (int i = 1; i < 3; i++) {
    int size = 128 >> i, w = 128 >> i, h = 112 >> i, src = 2 * size;
    C3D_FrameDrawOn(g_mask_rt[i]);
    Gpu_SetPixelProjection(size, size, false);
    C3D_TexBind(0, &g_mask_tex[i - 1]);
    // Output texel x (center x + 0.5) samples source position start + 2x + 1: with start
    // = o - 0.5, the center of source texel 2x + o (o = 0, 1). (Starting half a texel
    // later sampled texel edges, which real hardware rounds differently: dark dots.)
    int first = Gpu_VertexCount();
    for (int d = 0; d < 4; d++) {
      float dx = (d & 1) - 0.5f, dy = (d >> 1) - 0.5f;
      Gpu_AddQuad(0, 0, w, h, U(dx, src), V(dy, src), U(2 * w + dx, src), V(2 * h + dy, src));
    }
    DrawSumQuads(first, 4);
  }
  // Clean-up: any of the 3x3 blocks around not black → not black (1:1, texel centers).
  C3D_FrameDrawOn(g_mask_rt[3]);
  Gpu_SetPixelProjection(32, 32, false);
  C3D_TexBind(0, &g_mask_tex[2]);
  int first = Gpu_VertexCount();
  for (int oy = -1; oy <= 1; oy++)
    for (int ox = -1; ox <= 1; ox++)
      Gpu_AddQuad(0, 0, 32, 28, U(ox, 32), V(oy, 32), U(32 + ox, 32), V(28 + oy, 32));
  DrawSumQuads(first, 9);
  // And back, inverted: any of the 3x3 blocks around black → black (1 - texel, added up).
  // [3] is all 0 or 1 by now (three times 4x per non-black texel, saturating). Past the
  // edges: clamping repeats the edge (top, sides); the rows below 28 are black, so the
  // bottom row doesn't look one down.
  env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, 0, 0);
  C3D_TexEnvOpRgb(env, GPU_TEVOP_RGB_ONE_MINUS_SRC_COLOR, 0, 0);
  C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
  C3D_FrameDrawOn(g_mask_rt[4]);
  C3D_TexBind(0, &g_mask_tex[3]);
  first = Gpu_VertexCount();
  for (int oy = -1; oy <= 1; oy++) {
    int h = oy > 0 ? 27 : 28;
    for (int ox = -1; ox <= 1; ox++)
      Gpu_AddQuad(0, 0, 32, h, U(ox, 32), V(oy, 32), U(32 + ox, 32), V(h + oy, 32));
  }
  DrawSumQuads(first, 9);
  ReplaceBlend();
}

// The live picture (g_cells) times the mask (1 - g_mask_tex[4]), over the part of the
// game's screen shown, a block in from its edges: the blocks at its edges also see a little past it (e.g. the
// overworld's border, through the first pass's sample and the bilinear scaling).
static void ApplyMask(void) {
  C3D_FrameDrawOn(g_cells_rt);
  Gpu_SetPixelProjection(kCellsTexW, kCellsTexH, false);
  Gpu_TexEnvTexture();
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ZERO, GPU_ONE_MINUS_SRC_COLOR, GPU_ZERO, GPU_ONE);
  C3D_TexBind(0, &g_mask_tex[4]);
  Gpu_DrawQuad(0, 0, kCellsW, kCellsH, U(B.x / 8.0f + 1, 32), V(B.y / 8.0f + 1, 32),
               U((B.x + B.w) / 8.0f - 1, 32), V((B.y + B.h) / 8.0f - 1, 32));
  ReplaceBlend();
}

// `src` holds the 320x240 picture at `s` texels per screen pixel (g_cells: 0.5, g_pic: 1);
// onto the screen target (all of it) at brightness `bright` (0-15) times k/256, with
// the mosaic `n` (blocks of n x n pixels of the game's screen, counted from its top
// left, each the color at its middle), plus the constant color `add` (Gpu_Rgba, 0 =
// none; in the same pass, a second texture combiner stage).
static void DrawPicture(C3D_Tex *src, float s, int bright, int n, int k, u32 add) {
  int j0 = 0, k0 = 0;
  float last_x = kUiW * s - 0.5f, last_y = kUiH * s - 0.5f;  // last texel centers
  if (n > 1) {
    j0 = B.x / n, k0 = B.y / n;
    int j1 = (B.x + B.w + n - 1) / n, k1 = (B.y + B.h + n - 1) / n;
    float ua, ub, va, vb;
    int nx = BlockAxis(j0, j1, n, B.x, s * kUiW / B.w, last_x, &ua, &ub);
    int ny = BlockAxis(k0, k1, n, B.y, s * kUiH / B.h, last_y, &va, &vb);
    float W = src->width, H = src->height;
    C3D_FrameDrawOn(g_blocks_rt);
    Gpu_SetPixelProjection(kCellsTexW, kCellsTexH, false);
    Gpu_TexEnvTexture();
    C3D_TexBind(0, src);
    Gpu_BeginQuads();
    int bx = j1 - j0, by = k1 - k0;
    Gpu_AddQuad(0, 0, nx, ny, U(ua, W), V(va, H), U(ub, W), V(vb, H));
    if (nx < bx)
      Gpu_AddQuad(nx, 0, bx, ny, U(last_x, W), V(va, H), U(last_x, W), V(vb, H));
    if (ny < by)
      Gpu_AddQuad(0, ny, nx, by, U(ua, W), V(last_y, H), U(ub, W), V(last_y, H));
    if (nx < bx && ny < by)
      Gpu_AddQuad(nx, ny, bx, by, U(last_x, W), V(last_y, H), U(last_x, W), V(last_y, H));
    Gpu_EndQuads();
  }
  C3D_FrameDrawOn(g_screen_rt);
  Gpu_SetPixelProjection(kUiW, kUiH, true);
  int c = k * bright * 255 / (256 * 15);  // SNES brightness: color * b / 15
  Gpu_TexEnvTextureModulate(Gpu_Rgba(c, c, c, 255));
  if (add & 0xffffff) {
    C3D_TexEnv *env = C3D_GetTexEnv(1);
    C3D_TexEnvInit(env);
    C3D_TexEnvSrc(env, C3D_RGB, GPU_PREVIOUS, GPU_CONSTANT, 0);
    C3D_TexEnvFunc(env, C3D_RGB, GPU_ADD);
    C3D_TexEnvColor(env, add);
  }
  if (n > 1) {
    C3D_TexBind(0, &g_blocks_tex);
    Gpu_DrawQuad(0, 0, kUiW, kUiH, U((float)B.x / n - j0, kCellsTexW), V((float)B.y / n - k0, kCellsTexH),
                 U((float)(B.x + B.w) / n - j0, kCellsTexW), V((float)(B.y + B.h) / n - k0, kCellsTexH));
  } else {
    // Bilinear scaling (g_cells): from the first to the last texel center, so nothing
    // past them is sampled (0.3% narrower than exact, which nobody sees).
    float in = s < 1 ? 0.25f : 0;
    C3D_TexBind(0, src);
    Gpu_DrawQuad(0, 0, kUiW, kUiH, U(in, src->width), V(in, src->height),
                 U(kUiW * s - in, src->width), V(kUiH * s - in, src->height));
  }
  if (add & 0xffffff)
    C3D_TexEnvInit(C3D_GetTexEnv(1));  // stage 1 passes through again
}

// The sky's flash (BottomBg.sky) as the constant DrawPicture adds: at kFlashK and the
// game's brightness.
static u32 FlashColor(int bright) {
  if (!B.sky)
    return 0;
  int m = kFlashK * bright * 255 / (256 * 15), rgb[3];
  for (int i = 0; i < 3; i++) {
    int d = (*B.sky >> 5 * i & 31) - (B.sky_min >> 5 * i & 31);
    rgb[i] = d > 0 ? d * m / 31 : 0;
  }
  return Gpu_Rgba(rgb[0], rgb[1], rgb[2], 0);
}

// The UI's blocks with something on them, as runs along each block row.
static void DrawUi(void) {
  Gpu_SetPixelProjection(kUiW, kUiH, true);
  C3D_AlphaTest(true, GPU_GREATER, 0);
  Gpu_TexEnvTexture();
  C3D_TexBind(0, &g_ui_tex);
  Gpu_BeginQuads();
  for (int ty = 0; ty < kBlocksY; ty++) {
    for (int tx = 0; tx < kBlocksX;) {
      if (!g_ui_opaque[ty][tx]) {
        tx++;
        continue;
      }
      int t0 = tx;
      while (tx < kBlocksX && g_ui_opaque[ty][tx])
        tx++;
      Gpu_AddQuad(t0 * 8, ty * 8, tx * 8, ty * 8 + 8, U(t0 * 8, kTexW), V(ty * 8, kTexH), U(tx * 8, kTexW), V(ty * 8 + 8, kTexH));
    }
  }
  Gpu_EndQuads();
  C3D_AlphaTest(false, GPU_ALWAYS, 0);
}

// GPU test: the screen target linked to the bottom screen or not (drawn, but not copied).
void Bottom_TestOutput(bool on) {
  static bool off;
  if (!g_taken || on == !off)
    return;
  off = !on;
  if (on)
    C3D_RenderTargetSetOutput(g_screen_rt, GFX_BOTTOM, GFX_LEFT, BOTTOM_TRANSFER_FLAGS);
  else
    C3D_RenderTargetDetachOutput(g_screen_rt);
}

void Bottom_Draw(bool gpu_frame) {
  if (!g_taken)
    return;
  GpuPpuLine line;
  bool info = gpu_frame && GpuPpu_LineInfo(B.y + B.h / 2, B.layer, &line);
  bool live = info && line.layer_on && !B.black;
  bool fallback_ok = !B.black && (!info || line.mode7);  // see g_since_live
  g_avail = live;
  if (!live || !B_on)
    g_cells_ok = false;
  if (live)
    g_since_live = 0;
  else if (g_since_live < kHoldFrames)
    g_since_live++;
  // Black: no CPU picture here, or a CPU-renderer frame within kHoldFrames of live ones.
  bool hold = B_on && !live && (!fallback_ok || (!info && g_since_live < kHoldFrames));
  // Nothing to do unless the UI changed or there's a background (or it just went away).
  if (!B_on && !g_was_on && !Ui_ScreenChanged())
    return;
  g_was_on = B_on;
  uint64_t t_up = svcGetSystemTick();
  UploadUi();
  g_gpu_ppu_stats.bottom_upload_ticks += svcGetSystemTick() - t_up;
  ReplaceBlend();
  bool covered = false;  // the background covers the whole screen (no clear needed)
  if (B_on && live) {
    if (!line.blank && line.brightness) {
      if (!B.held || !g_cells_ok) {  // held: g_cells as the last live frame left it
        DrawCells();
        if (!B.continuous && !B.unmasked && !(g_gpu_skip & kGpuTest_NoMask)) {
          BuildMask();
          ApplyMask();
        }
        g_cells_ok = true;
      }
      DrawPicture(&g_cells_tex, 0.5f, line.brightness, line.mosaic, B.k, 0);
      covered = true;
    }
  } else if (B_on && !hold && B.picture && B.bright) {
    if (!g_pic_valid || g_pic_id != B.picture_id) {
      UploadPicture(B.picture);
      g_pic_valid = true, g_pic_id = B.picture_id;
    }
    DrawPicture(&g_pic_tex, 1.0f, B.bright, B.mosaic, 256, FlashColor(B.bright));
    covered = true;
  }
  if (!covered)
    C3D_RenderTargetClear(g_screen_rt, C3D_CLEAR_COLOR, 0, 0);  // black (raw RGB565 bits)
  C3D_FrameDrawOn(g_screen_rt);
  if (!g_ui_empty)
    DrawUi();
}
