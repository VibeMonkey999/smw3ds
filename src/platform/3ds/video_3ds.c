// 3DS video output.
//
// Two ways a frame reaches the top screen:
//  - CPU path: the CPU PPU renderer writes a 256x224 linear RGBA8 image, the transfer
//    engine tiles it into a texture, and one quad draws it.
//  - GPU path: gpu_ppu.c draws the frame into a render-target texture, which is then
//    drawn the same way.
// Both end in DrawFramePicture(), which applies the display mode.
#include <3ds.h>
#include <citro3d.h>
#include <math.h>
#include <string.h>

#include "platform_3ds.h"
#include "bottom_3ds.h"
#include "gpu_3ds.h"
#include "gpu_ppu.h"
#include "stereo_3ds.h"
#include "quad_shbin.h"

enum {
  kTexW = 256,
  kTexH = 256,
  kSnesW = 256,
  kSnesH = 224,
  kTopW = 400,
  kTopH = 240,
};

// Linear → tiled texture, no vertical flip: verified in Azahar that linear row 0 (top of
// the SNES image) ends up at v = 1.0.
#define TEXTURE_TRANSFER_FLAGS                                                  \
  (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(1) | GX_TRANSFER_RAW_COPY(0) | \
   GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |                                \
   GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGBA8) |                               \
   GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

// Render target → screen framebuffer. Both 24-bit (the top screen's format): the top
// targets are RGB8 since the picture needs no alpha, which is less to write and transfer
// (on the Old 3DS the top-screen output was the most expensive part of a 3D frame).
#define DISPLAY_TRANSFER_FLAGS                                                  \
  (GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) | \
   GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGB8) |                                 \
   GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |                                \
   GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO))

static C3D_RenderTarget *g_top;
static C3D_RenderTarget *g_top_right;  // stereoscopic 3D: the right eye (NULL: no 3D)
static C3D_RenderTarget *g_top_both;   // 3D: both eyes' pictures for one copy (see DrawFramePicture)
static bool g_stereo;                  // this frame draws both eyes (3D with the slider up)
static bool g_mode_3d;                 // the top screen is in 3D mode (gfxSet3D: the 3D LED)
static C3D_Tex g_tex;      // CPU path: the frame as a texture
static uint32_t *g_frame;  // CPU path: kTexW x kTexH, linear memory
static DVLB_s *g_shader_dvlb;
static shaderProgram_s g_program;
static int g_uloc_projection;
static int g_uloc_tcoff;

// ---------------------------------------------------------------------------
// GPU helpers (gpu_3ds.h)

// Quads go into a vertex array in linear memory (the GPU reads it directly), which is
// much cheaper on the CPU than citro3d's immediate mode for thousands of quads (one band
// per line in HDMA effects). The array is reused every frame: C3D_FrameBegin with
// C3D_FRAME_SYNCDRAW has already waited for the previous frame's drawing.
typedef struct Vertex { float x, y, z, u, v; } Vertex;
enum { kMaxVertices = 96 * 1024 };
static Vertex *g_vertices;
static int g_num_vertices, g_batch_start;

void Gpu_BindQuadProgram(void) {
  C3D_BindProgram(&g_program);
  C3D_AttrInfo *attr = C3D_GetAttrInfo();
  AttrInfo_Init(attr);
  AttrInfo_AddLoader(attr, 0, GPU_FLOAT, 3);  // v0 = position
  AttrInfo_AddLoader(attr, 1, GPU_FLOAT, 2);  // v1 = texcoord
  C3D_BufInfo *buf = C3D_GetBufInfo();
  BufInfo_Init(buf);
  BufInfo_Add(buf, g_vertices, sizeof(Vertex), 2, 0x10);
  for (int i = 1; i < 6; i++)
    C3D_TexEnvInit(C3D_GetTexEnv(i));  // pass the previous stage through
  C3D_CullFace(GPU_CULL_NONE);
  C3D_DepthTest(false, GPU_ALWAYS, GPU_WRITE_COLOR);
  Gpu_SetTexOffsets(0, 0, 0, 0);
}

void Gpu_SetTexOffsets(float u0, float v0, float u1, float v1) {
  C3D_FVUnifSet(GPU_VERTEX_SHADER, g_uloc_tcoff, u0, v0, 0, 0);
  C3D_FVUnifSet(GPU_VERTEX_SHADER, g_uloc_tcoff + 1, u1, v1, 0, 0);
}

// citro3d can't switch off a texture unit above 0: C3D_TexBind(unit, NULL) reads the
// texture's type through the NULL pointer first (a data abort on hardware, 2026-11-15;
// the emulator logs "unmapped Read32 @ 0x0000000C" and goes on), and leaving a dummy
// texture bound crashed Azahar's software renderer. This does what C3D_TexBind does,
// without that check (libcitro3d.a of the pinned devkitARM image):
// tex[unit] = NULL in the context, and the unit's "changed" flag. Video_Init
// checks the layout first (g_unit1_ok); without it, nothing uses unit 1.
extern uint32_t __C3D_Context[];
static bool g_unit1_ok;

void Gpu_UnbindTexUnit1(void) {
  if (!g_unit1_ok || !(__C3D_Context[8] & 1))  // flags (byte 32), C3DiF_Active
    return;
  __C3D_Context[71] = 0;              // tex[1]
  __C3D_Context[8] |= 1u << (23 + 1);  // C3DiF_Tex(1)
}

bool Gpu_CanUseTexUnit1(void) {
  return g_unit1_ok;
}

// Starting the GPU on the commands built so far, mid-frame (3D: the left eye draws while
// the CPU builds the right one; on the Old 3DS the GPU otherwise waits for all of the
// frame's commands: ~5 ms a frame, 2026-11-17). citro3d only runs its GX command queue in
// C3D_FrameEnd, after C3D_FrameSplit (the command list into the queue) and a flush of the
// whole linear heap (~1 ms on the Old 3DS); gxCmdQueueRun keeps the queue taking commands
// as they arrive. What the GPU reads that the CPU wrote: every texture write path stores
// its own range right after writing (FlushStoredBlocks, RenderMode7Lines, FlushTileRows),
// so only the vertices (Gpu_FlushVertices: those written since the last store) and the
// command list (GX_CMDLIST_FLUSH: GSP stores it when it runs it) need it here, and at
// the frame end (Video_PresentGpu: C3D_FrameEnd(GX_CMDLIST_FLUSH) after an early start,
// which also keeps the running queue from taking the rest before it's stored).
// Invariant: any CPU write to memory the GPU reads is stored before the next split or
// frame end. The queue is the
// context's first member (C3D_FrameEnd's gxCmdQueueRun(&__C3D_Context), libcitro3d.a of
// the pinned devkitARM image): Video_Init checks that it looks like one (g_early_ok).
static bool g_early_ok;
// Vertices written back to memory (for the GPU) up to this index: the early start stores
// the left eye's, the frame end the rest.
static int g_flushed_vertices;
static bool g_started_early;  // this frame's GPU work began mid-frame (Gpu_StartQueueEarly)

void Gpu_StartQueueEarly(void) {
  if (!g_early_ok)
    return;
  Gpu_FlushVertices();
  C3D_FrameSplit(GX_CMDLIST_FLUSH);
  gxCmdQueueRun((gxCmdQueue_s *)__C3D_Context);
  g_started_early = true;
}

void Gpu_SetPixelProjection(float width, float height, bool screen) {
  C3D_Mtx proj;
  if (screen)
    Mtx_OrthoTilt(&proj, 0.0f, width, height, 0.0f, 0.0f, 1.0f, true);
  else
    Mtx_Ortho(&proj, 0.0f, width, height, 0.0f, 0.0f, 1.0f, true);
  C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_uloc_projection, &proj);
}

void Gpu_SetProjection(float left, float right, float bottom, float top) {
  C3D_Mtx proj;
  Mtx_Ortho(&proj, left, right, bottom, top, 0.0f, 1.0f, true);
  C3D_FVUnifMtx4x4(GPU_VERTEX_SHADER, g_uloc_projection, &proj);
}

void Gpu_TexEnvTexture(void) {
  C3D_TexEnv *env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, 0, 0);
  C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
}

void Gpu_TexEnvTextureModulate(u32 rgba) {
  C3D_TexEnv *env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_TEXTURE0, GPU_CONSTANT, 0);
  C3D_TexEnvFunc(env, C3D_Both, GPU_MODULATE);
  C3D_TexEnvColor(env, rgba);
}

void Gpu_TexEnvConstant(u32 rgba) {
  C3D_TexEnv *env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_Both, GPU_CONSTANT, 0, 0);
  C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
  C3D_TexEnvColor(env, rgba);
}

void Gpu_TexEnvConstantColorTextureAlpha(u32 rgb) {
  C3D_TexEnv *env = C3D_GetTexEnv(0);
  C3D_TexEnvInit(env);
  C3D_TexEnvSrc(env, C3D_RGB, GPU_CONSTANT, 0, 0);
  C3D_TexEnvSrc(env, C3D_Alpha, GPU_TEXTURE0, 0, 0);
  C3D_TexEnvFunc(env, C3D_Both, GPU_REPLACE);
  C3D_TexEnvColor(env, rgb | 0xff000000);
}


int g_gpu_draw_calls;
uint32_t g_gpu_fill;
uint32_t g_gpu_fill_part[kFill_Parts];
int g_gpu_skip;
bool g_gpu_blur_two_taps = true;

void Gpu_ResetVertices(void) {
  g_num_vertices = 0;
  g_flushed_vertices = 0;
  g_started_early = false;
}

void Gpu_FlushVertices(void) {
  if (g_num_vertices > g_flushed_vertices)
    svcStoreProcessDataCache(CUR_PROCESS_HANDLE, (u32)&g_vertices[g_flushed_vertices],
                             (g_num_vertices - g_flushed_vertices) * sizeof(Vertex));
  g_flushed_vertices = g_num_vertices;
}

void Gpu_BeginQuads(void) {
  g_batch_start = g_num_vertices;
}

static inline void PutVertex(Vertex *v, float x, float y, float tu, float tv) {
  v->x = x, v->y = y, v->z = 0.5f, v->u = tu, v->v = tv;
}

void Gpu_AddQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {
  if (g_num_vertices + 6 > kMaxVertices)
    return;  // out of room: drop the quad rather than overrun
  Vertex *v = &g_vertices[g_num_vertices];
  g_gpu_fill += (uint32_t)fabsf((x1 - x0) * (y1 - y0));
  PutVertex(&v[0], x0, y0, u0, v0);
  PutVertex(&v[1], x0, y1, u0, v1);
  PutVertex(&v[2], x1, y0, u1, v0);
  PutVertex(&v[3], x1, y0, u1, v0);
  PutVertex(&v[4], x0, y1, u0, v1);
  PutVertex(&v[5], x1, y1, u1, v1);
  g_num_vertices += 6;
}

void Gpu_EndQuads(void) {
  if (g_num_vertices > g_batch_start)
    C3D_DrawArrays(GPU_TRIANGLES, g_batch_start, g_num_vertices - g_batch_start), g_gpu_draw_calls++;
}

int Gpu_VertexCount(void) {
  return g_num_vertices;
}

void Gpu_DrawRange(int start, int count) {
  if (count > 0)
    C3D_DrawArrays(GPU_TRIANGLES, start, count), g_gpu_draw_calls++;
}

void Gpu_DrawQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1) {
  Gpu_BeginQuads();
  Gpu_AddQuad(x0, y0, x1, y1, u0, v0, u1, v1);
  Gpu_EndQuads();
}

// ---------------------------------------------------------------------------

bool Video_Init(void) {
  if (!C3D_Init(C3D_DEFAULT_CMDBUF_SIZE * 2))
    return false;

  // No depth/stencil buffer: only the picture quad is drawn on the top screen.
  g_top = C3D_RenderTargetCreate(kTopH, kTopW, GPU_RB_RGB8, -1);
  if (!g_top)
    return false;
  C3D_RenderTargetSetOutput(g_top, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);
  // The right eye's picture. If there's no room for it, the game runs without 3D.
  g_top_right = C3D_RenderTargetCreate(kTopH, kTopW, GPU_RB_RGB8, -1);
  if (g_top_right)
    C3D_RenderTargetSetOutput(g_top_right, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);
  // Both eyes in one target for one copy (see DrawFramePicture); without it, two copies.
  if (g_top_right)
    g_top_both = C3D_RenderTargetCreate(kTopH, kTopW * 2, GPU_RB_RGB8, -1);

  g_shader_dvlb = DVLB_ParseFile((u32 *)quad_shbin, quad_shbin_size);
  shaderProgramInit(&g_program);
  shaderProgramSetVsh(&g_program, &g_shader_dvlb->DVLE[0]);
  g_uloc_projection = shaderInstanceGetUniformLocation(g_program.vertexShader, "projection");
  g_uloc_tcoff = shaderInstanceGetUniformLocation(g_program.vertexShader, "tcoff");

  g_vertices = (Vertex *)linearAlloc(kMaxVertices * sizeof(Vertex));
  if (!g_vertices)
    return false;

  g_frame = (uint32_t *)linearAlloc(kTexW * kTexH * 4);
  if (!g_frame)
    return false;
  memset(g_frame, 0, kTexW * kTexH * 4);

  if (!C3D_TexInit(&g_tex, kTexW, kTexH, GPU_RGBA8))
    return false;
  // Can texture unit 1 be switched off again (Gpu_UnbindTexUnit1)? Checked once: bind a
  // texture, see that it landed where that expects it, unbind.
  C3D_TexBind(1, &g_tex);
  g_unit1_ok = (__C3D_Context[8] & 1) && __C3D_Context[71] == (uint32_t)&g_tex;
  if (g_unit1_ok)
    Gpu_UnbindTexUnit1();
  C3D_TexSetWrap(&g_tex, GPU_CLAMP_TO_EDGE, GPU_CLAMP_TO_EDGE);
  // The GX command queue at the context's start (Gpu_StartQueueEarly): entries set, a
  // sane size, citro3d's completion callback set (the flags word 8 above agrees: a queue
  // is 5 words, then cmdBuf, cmdBufSize, cmdBufUsage, flags).
  {
    const gxCmdQueue_s *q = (const gxCmdQueue_s *)__C3D_Context;
    g_early_ok = q->entries && q->maxEntries > 0 && q->maxEntries <= 1024 &&
                 q->numEntries <= q->maxEntries && q->callback && (__C3D_Context[8] & 1);
  }
  return Bottom_Init();
}

void Video_Shutdown(void) {
  C3D_TexDelete(&g_tex);
  if (g_frame)
    linearFree(g_frame);
  g_frame = NULL;
  shaderProgramFree(&g_program);
  DVLB_Free(g_shader_dvlb);
  C3D_RenderTargetDelete(g_top);
  if (g_top_right)
    C3D_RenderTargetDelete(g_top_right);
  C3D_Fini();
}

static bool g_smooth = true;

void Video_SetSmooth(bool smooth) {
  g_smooth = smooth;
}

// Called once per drawn frame (Stereo_BeginFrame), before anything is drawn. mode_3d: the
// game has 3D (the DISPLAY page's 3D on), so the top screen stays in 3D mode (gfxSet3D)
// whatever the slider says: that keeps the Old 3DS's 3D LED on, as in official 3D games.
// on: 3D in use (slider up): every frame that draws the top
// screen draws both eyes. In 3D mode but not in use, only the left eye is drawn and
// copied as in 2D, and citro3d's swap (no right-eye copy: gfxScreenSwapBuffers with
// hasStereo false) shows it to both eyes, so slider 0 costs what 2D does.
void Video_SetStereo(bool mode_3d, bool on) {
  mode_3d = (mode_3d || on) && g_top_right;
  g_stereo = on && mode_3d;
  if (mode_3d != g_mode_3d) {
    g_mode_3d = mode_3d;
    gfxSet3D(mode_3d);
  }
}

bool Video_StereoOn(void) {
  return g_stereo;
}

uint8_t *Video_GetPixelBuffer(void) {
  return (uint8_t *)g_frame;
}

size_t Video_GetPixelPitch(void) {
  return kTexW * 4;
}

// Draws the 256x224 picture in `tex` (top row at v = v_top, bottom at v_bottom) on the
// top screen (`target`: one eye) according to the display mode, darkened by `brightness`
// (0..255).
//
// The targets keep their pixels between frames, so they're cleared only when the picture
// doesn't cover them (Original: the black border) and they last held something else.
static int g_target_mode[3] = { -1, -1, -1 };  // display mode (and picture size) last drawn in g_top, g_top_right, g_top_both
// The picture's width in `tex` (its columns from 0): 256, or more in the widescreen
// display mode (gpu_ppu.c sets it for its frames; the CPU renderer's are 256).
static int g_picture_w = kSnesW;
// Its height: 224, or 240 in the widescreen display mode's tall view (rows from 0, as above).
static int g_picture_h = kSnesH;

void Video_SetPictureWidth(int w) {
  g_picture_w = w;
}

void Video_SetPictureHeight(int h) {
  g_picture_h = h;
}

// 3D frames of the GPU renderer: both eyes' pictures in one target (g_top_both: the right
// eye's in its first 400 lines, the left eye's in the rest: checked in Azahar) and one copy of it to the
// screen. The two eyes' framebuffers follow each other in memory (checked every frame),
// and on an Old 3DS a copy costs ~2 ms whatever its size (2026-11-18: two copies 4.3 ms,
// one of both eyes 2.4 ms). citro3d only copies targets linked to a screen and then
// shows the top screen in 3D only if a right-eye target was copied, so this copy is
// queued here and the buffers swapped when the queue is done (TopSwapCallback).
static bool g_both_frame;                 // this frame's pictures go to g_top_both
static volatile bool g_swap_pending;      // the copy is queued: swap the top screen after it
static volatile u16 g_swap_after;         // ... once this many queue entries are done
static void (*g_queue_callback)(gxCmdQueue_s *);  // citro3d's

static void TopSwapCallback(gxCmdQueue_s *q) {
  bool swap = g_swap_pending && q->curEntry >= g_swap_after;
  if (g_queue_callback)
    g_queue_callback(q);
  if (swap) {
    g_swap_pending = false;
    gfxScreenSwapBuffers(GFX_TOP, true);
  }
}

// Whether this frame's pictures go to g_top_both (decided before the first one).
static void ChooseTopTarget(void) {
  if (g_swap_pending) {  // (the queue is done by now: the callback missed it)
    g_swap_pending = false;
    gfxScreenSwapBuffers(GFX_TOP, true);
  }
  g_both_frame = false;
  if (!g_stereo || !g_top_both || !g_early_ok)
    return;
  u8 *l = gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), *r = gfxGetFramebuffer(GFX_TOP, GFX_RIGHT, NULL, NULL);
  g_both_frame = r == l + kTopW * kTopH * 3;
}

// `eye`: 0 = left, 1 = right.
static void DrawFramePicture(int eye, C3D_Tex *tex, float v_top, float v_bottom,
                             enum DisplayMode mode, u8 brightness) {
  C3D_RenderTarget *target = g_both_frame ? g_top_both : eye ? g_top_right : g_top;
  int *last = &g_target_mode[g_both_frame ? 2 : eye];
  int what = mode == kDisplayMode_Stretched ? (int)mode : (int)mode | g_picture_w << 8 | g_picture_h << 20;
  // (g_top_both: cleared with the left picture, which is drawn first.)
  if (mode != kDisplayMode_Stretched && *last != what && !(g_both_frame && eye))
    C3D_RenderTargetClear(target, C3D_CLEAR_COLOR, 0, 0);  // black
  if (!(g_both_frame && eye))
    *last = what;
  C3D_FrameDrawOn(target);
  if (g_both_frame)
    C3D_SetViewport(0, (1 - eye) * kTopW, kTopH, kTopW);  // (the copy starts at the target's far end)
  Gpu_BindQuadProgram();
  Gpu_SetPixelProjection(kTopW, kTopH, true);
  C3D_AlphaTest(false, GPU_ALWAYS, 0);
  C3D_StencilTest(false, GPU_ALWAYS, 0, 0, 0);
  C3D_AlphaBlend(GPU_BLEND_ADD, GPU_BLEND_ADD, GPU_ONE, GPU_ZERO, GPU_ONE, GPU_ZERO);
  if (brightness == 255)
    Gpu_TexEnvTexture();
  else
    Gpu_TexEnvTextureModulate(Gpu_Rgba(brightness, brightness, brightness, 255));
  C3D_TexBind(0, tex);

  float u1 = (float)g_picture_w / tex->width;
  switch (mode) {
  case kDisplayMode_Stretched:
    {
      bool smooth = g_smooth && !(g_gpu_skip & kGpuTest_PicNearest);
      C3D_TexSetFilter(tex, smooth ? GPU_LINEAR : GPU_NEAREST, smooth ? GPU_LINEAR : GPU_NEAREST);
    }
    Gpu_DrawQuad(0, 0, kTopW, kTopH, 0, v_top, u1, v_bottom);
    break;
  case kDisplayMode_Original:
  default: {  // (and Widescreen: 1:1 too, its picture up to the screen's 400 wide)
    C3D_TexSetFilter(tex, GPU_NEAREST, GPU_NEAREST);
    float x = (kTopW - g_picture_w) / 2, y = (kTopH - g_picture_h) / 2;
    Gpu_DrawQuad(x, y, x + g_picture_w, y + g_picture_h, 0, v_top, u1, v_bottom);
    break;
  }
  }
}

// Closing (HOME > close, or the power button): the HOME Menu has the GPU and gives it back
// only to an app it resumes, so a frame now would wait forever for the GPU (the
// program stuck on "Closing program...", issue 20261207-210339). Nothing is drawn then.
bool Video_Closing(void) {
  return aptShouldClose();
}

void Video_Present(enum DisplayMode mode) {
  if (Video_Closing())
    return;
  C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
  Gpu_ResetVertices();
  GSPGPU_FlushDataCache(g_frame, kTexW * kTexH * 4);
  C3D_SyncDisplayTransfer(g_frame, GX_BUFFER_DIM(kTexW, kTexH),
                          (u32 *)g_tex.data, GX_BUFFER_DIM(kTexW, kTexH),
                          TEXTURE_TRANSFER_FLAGS);
  // (In 3D, both eyes get the same picture: the CPU renderer has no layers to move.)
  if (g_swap_pending) {
    g_swap_pending = false;
    gfxScreenSwapBuffers(GFX_TOP, true);
  }
  g_both_frame = false;
  g_picture_w = kSnesW, g_picture_h = kSnesH;
  DrawFramePicture(0, &g_tex, 1.0f, 1.0f - (float)kSnesH / kTexH, mode, 255);
  if (g_stereo)
    DrawFramePicture(1, &g_tex, 1.0f, 1.0f - (float)kSnesH / kTexH, mode, 255);
  Bottom_Draw(false);
  Gpu_FlushVertices();
  C3D_FrameEnd(0);
}

void Video_PresentBottomOnly(void) {
  if (Video_Closing())
    return;
  C3D_FrameBegin(C3D_FRAME_SYNCDRAW);
  Gpu_ResetVertices();
  Gpu_BindQuadProgram();
  Bottom_Draw(false);
  Gpu_FlushVertices();
  C3D_FrameEnd(0);
}

// 3D: what needs only the left eye's picture (its copy to the top screen, the bottom
// screen) right after it, before the right eye is built, so the GPU gets to it with the
// early start instead of at the frame's end. Video_PresentGpu then draws the rest.
static bool g_left_presented;

void Video_PresentGpuLeft(enum DisplayMode mode, C3D_Tex *tex, float v_top, float v_bottom,
                          u8 brightness) {
  uint32_t f0 = g_gpu_fill;
  bool left = true;
#ifdef SMW3DS_TEST_STEREO
  left = Stereo_TestEye() != 1;  // that test shows the right eye's picture: at the end
#endif
  uint64_t t0 = svcGetSystemTick();
  ChooseTopTarget();
  if (left && !(g_gpu_skip & kGpuSkip_Pictures))
    DrawFramePicture(0, tex, v_top, v_bottom, mode, brightness);
  uint32_t f1 = g_gpu_fill;
  uint64_t t1 = svcGetSystemTick();
  if (!(g_gpu_skip & kGpuSkip_Bottom))
    Bottom_Draw(true);
  g_gpu_ppu_stats.early_part[1] += t1 - t0;
  g_gpu_ppu_stats.early_part[2] += svcGetSystemTick() - t1;
  g_gpu_fill_part[kFill_Screen] += f1 - f0;
  g_gpu_fill_part[kFill_Bottom] += g_gpu_fill - f1;
  g_left_presented = true;
}

void Video_PresentGpu(enum DisplayMode mode, C3D_Tex *tex, C3D_Tex *tex_right, float v_top,
                      float v_bottom, u8 brightness) {
  // The caller has begun the frame (C3D_FrameBegin) and drawn into `tex` (and `tex_right`).
  bool early = g_left_presented, left = !early;
  g_left_presented = false;
#ifdef SMW3DS_TEST_STEREO
  if (Stereo_TestEye() == 1 && tex_right)
    tex = tex_right, left = true;  // the emulator test only sees the left eye's screen
#endif
  uint32_t f0 = g_gpu_fill;
  if (!early)
    ChooseTopTarget();
  if (!(g_gpu_skip & kGpuSkip_Pictures)) {
    if (left)
      DrawFramePicture(0, tex, v_top, v_bottom, mode, brightness);
    if (g_stereo)
      DrawFramePicture(1, tex_right ? tex_right : tex, v_top, v_bottom, mode, brightness);
  }
  uint32_t f1 = g_gpu_fill;
  if (!early && !(g_gpu_skip & kGpuSkip_Bottom))
    Bottom_Draw(true);
  g_gpu_fill_part[kFill_Screen] += f1 - f0;
  g_gpu_fill_part[kFill_Bottom] += g_gpu_fill - f1;
  Gpu_FlushVertices();
  {  // GPU test: frames without the copies to the screens
    static bool top_off;
    bool off = (g_gpu_skip & kGpuTest_NoTopTransfer) != 0;
    if (off != top_off) {
      top_off = off;
      if (off) {
        C3D_RenderTargetDetachOutput(g_top);
        C3D_RenderTargetDetachOutput(g_top_right);
      } else {
        C3D_RenderTargetSetOutput(g_top, GFX_TOP, GFX_LEFT, DISPLAY_TRANSFER_FLAGS);
        C3D_RenderTargetSetOutput(g_top_right, GFX_TOP, GFX_RIGHT, DISPLAY_TRANSFER_FLAGS);
      }
    }
    Bottom_TestOutput(!(g_gpu_skip & kGpuTest_NoBottomTransfer));
    // Copies into scratch memory, to time them (queued before the frame's commands: what
    // they copy doesn't matter).
    if (g_gpu_skip & kGpuTest_VramTransfer) {
      static void *scratch;
      if (!scratch)
        scratch = vramAlloc(kTopW * kTopH * 3);
      u32 dim = GX_BUFFER_DIM(g_top->frameBuf.width, g_top->frameBuf.height);
      if (scratch) {
        GX_DisplayTransfer((u32 *)g_top->frameBuf.colorBuf, dim, (u32 *)scratch, dim, DISPLAY_TRANSFER_FLAGS);
        GX_DisplayTransfer((u32 *)g_top_right->frameBuf.colorBuf, dim, (u32 *)scratch, dim, DISPLAY_TRANSFER_FLAGS);
      }
    }
    if (g_gpu_skip & kGpuTest_WideTransfer) {
      static void *scratch, *source;  // (the frame's textures are too small a source)
      if (!scratch)
        scratch = linearAlloc(kTopW * 2 * kTopH * 3);
      if (!source)
        source = vramAlloc(kTopW * 2 * kTopH * 4);
      u32 dim = GX_BUFFER_DIM(kTopH, kTopW * 2);
      if (scratch && source)
        GX_DisplayTransfer((u32 *)source, dim, (u32 *)scratch, dim,
                           GX_TRANSFER_FLIP_VERT(0) | GX_TRANSFER_OUT_TILED(0) | GX_TRANSFER_RAW_COPY(0) |
                           GX_TRANSFER_IN_FORMAT(GX_TRANSFER_FMT_RGBA8) |
                           GX_TRANSFER_OUT_FORMAT(GX_TRANSFER_FMT_RGB8) |
                           GX_TRANSFER_SCALING(GX_TRANSFER_SCALE_NO));
    }
  }
  if (g_both_frame && !(g_gpu_skip & (kGpuSkip_Pictures | kGpuTest_NoTopTransfer))) {
    // The commands so far, then the copy of both eyes, then the swap (TopSwapCallback).
    // (Queued after C3D_FrameEnd instead, the top screen came a frame late in Azahar; this
    // way the bottom screen's copy, behind the frame end's last command list, comes a
    // frame after the top's there.)
    gxCmdQueue_s *q = (gxCmdQueue_s *)__C3D_Context;
    C3D_FrameSplit(GX_CMDLIST_FLUSH);
    g_started_early = true;
    u32 dim = GX_BUFFER_DIM(g_top_both->frameBuf.width, g_top_both->frameBuf.height);
    GX_DisplayTransfer((u32 *)g_top_both->frameBuf.colorBuf, dim,
                       (u32 *)gfxGetFramebuffer(GFX_TOP, GFX_LEFT, NULL, NULL), dim, DISPLAY_TRANSFER_FLAGS);
    g_swap_after = q->numEntries;
    g_swap_pending = true;
  }
  C3D_FrameEnd(g_started_early ? GX_CMDLIST_FLUSH : 0);
  if (g_swap_pending) {
    // (After the frame end: citro3d sets its own callback there.)
    gxCmdQueue_s *q = (gxCmdQueue_s *)__C3D_Context;
    if (q->callback != TopSwapCallback)
      g_queue_callback = q->callback, q->callback = TopSwapCallback;
  }
}
