// The bottom screen, drawn by the GPU (see bottom_3ds.c).
#pragma once
#include <stdbool.h>
#include <stdint.h>

bool Bottom_Init(void);     // after Video_Init
void Bottom_Take(void);     // the GPU's picture goes to the bottom screen (Ui_TakeScreen)
void Bottom_Release(void);  // gives the screen back (the text console of error screens)

// The LEVEL theme's background while playing, shown under the UI's transparent pixels.
typedef struct BottomBg {
  // Live: BG layer `layer` (0-2) of frames the GPU renderer drew, the part (x, y, w, h)
  // of the game's 256x224 screen stretched over the bottom screen, blurred like the CPU
  // picture and dimmed to k/256, at that frame's brightness and mosaic.
  int layer, x, y, w, h, k;
  // Every line with the middle line's scroll, not masked by the top screen's black: one
  // continuous picture (the ending's enemy roll call).
  bool continuous;
  // Just black (the roll call's Bowser and Koopalings screen).
  bool black;
  // Not masked by the top screen's black: in a level outside its goal transition and on
  // the overworld outside a map switch (their own black: open doorways, the keyhole,
  // message boxes, the save prompt's window, black parts of rooms), the fade out of a
  // castle's or ghost house's entrance scene (the open doorway) and Bowser's castle's
  // spotlight room (darkens with color math, not black: the mask only made dark dots).
  bool unmasked;
  // Live, the picture of the last frame drawn live again (not redrawn from this frame's
  // layer): an overworld path reveal, whose new tiles are black on layer 2 while sprites
  // cover them on the top screen.
  bool held;
  // Live, only the backdrop (and the mask), not the layer: a level's end in a level whose
  // picture is BG3, where the game writes COURSE CLEAR and the tally.
  bool no_layer;
  // Otherwise: `picture` (320x240 in the UI's layout, already dimmed; NULL = black), whose
  // id changes when its pixels do, at brightness `bright` (0-15) and mosaic `mosaic`
  // (block size, 1 = off; blocks laid out on the same part of the game's screen).
  const uint16_t *picture;
  uint32_t picture_id;
  int bright, mosaic;
  // Added onto `picture`: how much brighter the game's backdrop (`*sky`, CGRAM 0, read
  // when drawing so it's the frame on top, not the last one; NULL = nothing) is than
  // `sky_min`, per component (SNES BGR555): the sky's flashes (Bowser's lightning, see
  // FollowSky in menu_theme_3ds.c).
  const uint16_t *sky;
  uint16_t sky_min;
} BottomBg;
// on: draw it every frame (else the screen is only the UI, drawn when it changes).
void Bottom_SetBackground(bool on, const BottomBg *bg);
// Whether the last frame showed the background live.
bool Bottom_LiveAvailable(void);

// Inside a frame (after C3D_FrameBegin and Gpu_BindQuadProgram, before C3D_FrameEnd):
// draws the bottom screen when the UI changed or the background is on; otherwise the
// screen keeps its picture. `gpu_frame`: the GPU renderer drew this frame (its layer
// textures and bands can be used).
void Bottom_Draw(bool gpu_frame);
void Bottom_TestOutput(bool on);  // GPU test: copy the screen target to the bottom screen or not
