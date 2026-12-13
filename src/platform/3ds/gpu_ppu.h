// GPU PPU renderer (see gpu_ppu.c).
#pragma once
#include <stdbool.h>
#include "snes/ppu.h"
#include "platform_3ds.h"

bool GpuPpu_Init(void);
// The widescreen display mode's targets (512 wide, shared by both eyes) or the normal ones.
// Call between frames; does nothing if they are that already. False: no room for the
// wide ones (the normal ones are back).
bool GpuPpu_SetWideTargets(bool wide);
// CPU side of a frame captured by ppu_fast.c (capture mode): checks that the GPU can draw
// it, updates textures and builds the draw lists. False = use the CPU renderer.
bool GpuPpu_Prepare(Ppu *ppu);
// Draws the prepared frame and shows it (waits for vsync, like Video_Present).
void GpuPpu_Draw(enum DisplayMode mode);

// The frame just drawn (from GpuPpu_Draw until the next GpuPpu_Prepare), for the bottom
// screen (bottom_3ds.c). Rows are the window's rows 0-223 (in the tall view, the picture's
// rows GpuPpu_FrameWindowY() on).
typedef struct GpuPpuLine {
  bool blank;
  int brightness;  // 0..15
  int mosaic;      // block size, 1 = off
  bool layer_on;   // the layer asked for is on (main or sub screen, windows aside) and
                   // drawable (not mode 7)
  bool mode7;
} GpuPpuLine;
bool GpuPpu_LineInfo(int row, int layer, GpuPpuLine *out);
// Into the current target with the current projection, in screen coordinates: BG layer
// `layer` (both priorities, each band with its own scroll, windows aside; bands within
// rows [0, hud_rows), the status bar, as the band at ref_row), columns [x0, x1), sampled with
// bilinear filtering if `linear` (transparent texels are 0: blend it premultiplied); and
// the backdrop as the screen shows it, per band.
void GpuPpu_DrawLayer(int layer, int x0, int x1, int ref_row, int hud_rows, bool linear);
void GpuPpu_DrawBackdrop(int x0, int x1);
// The frame just drawn, as GpuPpu_Draw shows it (256x224, or 240 rows in the tall view, at
// the top of a 256x256 RGBA8 texture, top row at v = 1).
C3D_Tex *GpuPpu_FrameTexture(void);
// Widescreen: the texture can be wider (its `width`), and the 256 columns the bottom screen
// works with (the picture's middle ones) start at this column of it.
int GpuPpu_FrameWindowX(void);
// The window's first row in it (the tall view: the rows above the window, else 0).
int GpuPpu_FrameWindowY(void);
// Decodes the tiles of layer `layer` that rows [y0, y1) show at the band at ref_row's
// scroll (the top screen only decodes what it shows: other parts can be stale). Before
// C3D_FrameEnd, like the frame's own texture updates.
void GpuPpu_FillLayerRows(int layer, int ref_row, int y0, int y1);

typedef struct GpuPpuStats {
  int tiles_decoded, bands, sprite_quads;
  bool flush_overflow;      // the last frame flushed whole textures (too many blocks)
  const char *fail_reason;  // why the last frame went to the CPU renderer ("" = it didn't)
  // GpuPpu_Draw's CPU time split (svcGetSystemTick): waiting in C3D_FrameBegin for the
  // previous frame's drawing (and the frame pacing), then the texture writes; the rest of
  // the call builds and submits the GPU commands (DEBUG page, PRESENT+WAIT line).
  uint64_t wait_ticks, tex_ticks;
  uint64_t early_ticks, present_ticks;  // the GPU's early start (3D); Video_PresentGpu
  // early_ticks split (DEBUG page, line 10): [0] the GPU started after the sprites, [4]
  // after the left eye, [1] the left picture, [2] the bottom screen (Video_PresentGpuLeft),
  // [3] the GPU started after those two; and of the bottom screen, the UI texture upload.
  uint64_t early_part[5], bottom_upload_ticks;
  uint64_t eye_ticks[2];  // building each eye's commands (DrawEye; the right eye's sprites too)
} GpuPpuStats;
extern GpuPpuStats g_gpu_ppu_stats;

#ifdef GPU_PPU_COMPARE
// Last GPU frame (which: 0 main screen/result, 1 OBJ texture, 2 subscreen), 256x256 RGBA8.
void GpuPpu_ReadBack(uint32_t *dst, int which);
#include <stdio.h>
void GpuPpu_DumpBands(FILE *f);
void GpuPpu_DumpSprites(FILE *f, const Ppu *ppu);
#endif
