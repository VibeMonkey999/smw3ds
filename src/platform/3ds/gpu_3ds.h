// Small GPU helpers shared by the 3DS video code (video_3ds.c) and the GPU PPU renderer
// (gpu_ppu.c). One shader (shaders/quad.v.pica) draws textured quads in pixel units.
#pragma once
#include <3ds.h>
#include <citro3d.h>

// Binds the quad shader and its vertex layout (position xyz, texcoord uv), texture
// coordinate offsets 0.
void Gpu_BindQuadProgram(void);
// Offsets added to the texture coordinates of units 0 (u0, v0) and 1 (u1, v1).
void Gpu_SetTexOffsets(float u0, float v0, float u1, float v1);
// Texture unit 1 (texcoord1): switched off after use with Gpu_UnbindTexUnit1, which only
// works if Gpu_CanUseTexUnit1 (checked at start; citro3d itself can't, see video_3ds.c).
bool Gpu_CanUseTexUnit1(void);
void Gpu_UnbindTexUnit1(void);
// The GPU starts on the frame's commands so far (video_3ds.c); a no-op if citro3d's
// layout isn't the expected one.
void Gpu_StartQueueEarly(void);
// Pixel-space projection for a render target of the given size, y pointing down.
// `screen` is for the 3DS screens (rotated), otherwise for render-to-texture targets.
void Gpu_SetPixelProjection(float width, float height, bool screen);
// Any rectangle of pixel space onto a render-to-texture target (left edge -> x = 0 etc.).
void Gpu_SetProjection(float left, float right, float bottom, float top);

// Texture combiner setups for stage 0 (stages 1-5 pass through).
void Gpu_TexEnvTexture(void);                  // texture as is
void Gpu_TexEnvTextureModulate(u32 rgba);      // texture * constant color
void Gpu_TexEnvConstant(u32 rgba);             // a flat color (texture unused)
void Gpu_TexEnvConstantColorTextureAlpha(u32 rgb);  // flat color, alpha from texture

// Quads: rectangle (x0,y0)-(x1,y1) in pixels, texture coordinates (u0,v0) at the first
// corner and (u1,v1) at the opposite one. Batch them between Begin/End.
void Gpu_ResetVertices(void);  // at the start of each frame, after C3D_FrameBegin
void Gpu_FlushVertices(void);  // before C3D_FrameEnd (makes the vertices visible to the GPU)
void Gpu_BeginQuads(void);
void Gpu_AddQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1);
void Gpu_EndQuads(void);
// The vertices added so far this frame; draws vertices [start, start + count) again (they
// stay until the next frame's Gpu_ResetVertices).
int Gpu_VertexCount(void);
void Gpu_DrawRange(int start, int count);
extern int g_gpu_draw_calls;  // draw calls issued (counts up; the stats readout resets it)
// Pixels covered by quads (target pixels, every target; counts up like g_gpu_draw_calls).
// The Old 3DS GPU is fill-bound, so this tracks GPU time where the emulator can't.
extern uint32_t g_gpu_fill;
// The same, split by what was drawn (top-screen frames of the GPU renderer only).
enum { kFill_Prep, kFill_Eyes, kFill_Screen, kFill_Bottom, kFill_Parts };
extern uint32_t g_gpu_fill_part[kFill_Parts];
// GPU test (DEBUG page, RENDERER: TEST): parts of the GPU renderer's frame left out, to
// time them on hardware. 0 normally. Pictures are wrong while it's set.
enum {
  kGpuSkip_RightEye = 1,    // the right eye shows the left eye's picture (no own composing)
  kGpuSkip_Pictures = 2,    // the top-screen picture passes (top screen not updated)
  kGpuSkip_Bottom = 4,      // the bottom screen
  kGpuSkip_Sub = 8,         // the subscreen layers
  kGpuSkip_MainLayers = 16, // the main screen's layers (BG and OBJ passes)
  kGpuSkip_Math = 32,       // the color math passes
  kGpuSkip_DepthBlur = 64,  // 3D depth cues: the backgrounds' blur (dimming stays)
  // Not skips: blur variants to time against each other (GPU test).
  kGpuTest_BlurOneTap = 128,   // one bilinear tap
  kGpuTest_BlurTwoTaps = 256,  // two taps (the default)
  kGpuTest_BlurNoBlend = 512,  // no blending: soft edges cut by the alpha test instead
  kGpuTest_NoEarlyStart = 1024,  // the GPU waits for the whole frame's commands (no mid-frame start)
  kGpuTest_PicNearest = 2048,    // the top-screen pictures without smoothing
  kGpuTest_NoTopTransfer = 4096, // the top-screen pictures drawn but not copied to the screen
  kGpuTest_NoMask = 8192,        // the bottom screen's background without its mask passes
  kGpuTest_NoBottomTransfer = 16384,  // the bottom screen drawn but not copied to the screen
  // With kGpuTest_NoTopTransfer: other copies in their place, into scratch memory.
  kGpuTest_VramTransfer = 32768,  // both eyes copied into VRAM instead of the framebuffers
  kGpuTest_WideTransfer = 65536,  // one copy the size of both eyes (240x800) into linear memory
};
extern int g_gpu_skip;
extern bool g_gpu_blur_two_taps;  // the depth blur's two-tap kernel (else one tap)
void Gpu_DrawQuad(float x0, float y0, float x1, float y1, float u0, float v0, float u1, float v1);

// GPU path of video_3ds.c: after C3D_FrameBegin and drawing the frame into `tex` (top
// row at v_top, bottom row at v_bottom), shows it with the given brightness (0..255).
// In 3D (Video_StereoOn), `tex_right` is the right eye's picture (NULL: the same as `tex`).
#include "platform_3ds.h"
// 3D, after the left eye: its picture to the top screen and the bottom screen (see video_3ds.c).
void Video_PresentGpuLeft(enum DisplayMode mode, C3D_Tex *tex, float v_top, float v_bottom,
                          u8 brightness);
void Video_PresentGpu(enum DisplayMode mode, C3D_Tex *tex, C3D_Tex *tex_right, float v_top,
                      float v_bottom, u8 brightness);
void Video_SetPictureWidth(int w);  // the next pictures' width in their texture (256; widescreen: up to 400)
void Video_SetPictureHeight(int h);  // ... and height (224; the widescreen mode's tall view: 240)
bool Video_StereoOn(void);  // this frame draws both eyes (3D in use: setting on, slider up)

// Packs a color for citro3d constant colors (C3D_TexEnvColor etc.): 0xAABBGGRR.
static inline u32 Gpu_Rgba(u8 r, u8 g, u8 b, u8 a) {
  return (u32)a << 24 | (u32)b << 16 | (u32)g << 8 | r;
}
