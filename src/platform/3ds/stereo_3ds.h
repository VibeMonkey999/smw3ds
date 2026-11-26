// Stereoscopic 3D: which depth each SNES layer gets, and how far each eye's picture
// of it moves. The GPU renderer (gpu_ppu.c) draws the frame once per eye with these
// shifts; see docs/ARCHITECTURE.md, "Stereoscopic 3D".
#pragma once
#include <stdbool.h>
#include <stdint.h>

// What a depth is given to. BG3 is split by tile priority: priority 1 is in front (the
// status bar, message boxes, tides, crushing pillars), priority 0 a layer 3 background.
enum StereoClass {
  kStereo_Bg1,
  kStereo_Bg2,       // BG2 priority 0
  kStereo_Bg2Top,    // BG2 priority 1 (same as BG2 except in castle cutscenes)
  kStereo_Bg3,
  kStereo_Bg3Top,
  kStereo_Obj,
  kStereo_Classes,
};

// Depths are disparities in SNES pixels with the 3D slider all the way up: how far apart
// the two eyes' pictures of a layer are. Positive =
// behind the screen, 0 = in the screen plane, negative = in front of it.
typedef struct StereoDepths {
  int8_t d[kStereo_Classes];
  uint8_t background;  // bit c: class c is a background (depth cues, Stereo_CueLevel)
} StereoDepths;

// Once per drawn frame, before GpuPpu_Prepare: reads the 3D slider and the settings,
// and the game state that picks the depth rules (overworld, level, per-level overrides).
// Switches the top screen's 3D mode on or off (Video_SetStereo).
void Stereo_BeginFrame(const uint8_t *ram);
// Whether this frame is drawn in 3D (setting on, slider above 0).
bool Stereo_Active(void);
// Depths for one band of lines, from which layers it has on the main (bit 0-4: BG1-4,
// OBJ) and sub screens; in mode 7, m7_step = the layer's texel step per screen pixel
// (|(A, C)| of its matrix, 256 = normal size). (kStereo_Obj stays 0: sprites have their
// own depths, Stereo_SpriteDepth.)
void Stereo_BandDepths(uint8_t main, uint8_t sub, bool mode7, int m7_step, StereoDepths *out);
// One sprite (OAM entry): its tile (0-0x1FF), palette, priority, position and size;
// translucent: it gets halving color math (see-through, like the ghost-house Boos);
// mode7: its line is a mode 7 line.
typedef struct StereoSprite {
  int oam_index, tile, pal, prio, x, y, size;
  bool translucent, mode7;
} StereoSprite;
// *background: the sprite is part of a background (a castle's flames, the Koopa kid
// rooms' wall and Ludwig's candles: depth cues, Stereo_CueLevel).
int Stereo_SpriteDepth(const StereoSprite *s, bool *background);
// BG1 blocks with their own depth (climbable nets and vines, decorations): whether to
// look them up this frame, and the depth of the block at level pixel (lx, ly) (0: like
// the rest of BG1), | kStereoBerry for a berry block (drawn at that depth, then its own
// pixels again at the play layer), | kStereoNearDecor for a block that has that depth
// only when it touches (through more such blocks) a decoration block of that depth, else
// 0. Stereo_Bg1Block: the block number (-1: none). Stereo_Layer1Position: the level
// position of layer 1 ($1A/$1C).
enum { kStereoBerry = 0x40, kStereoNearDecor = 0x20 };
// A block in front of the screen: kStereoFront | n is at depth -n (n 1-7, no other flags;
// as an int8 it's negative, so it sorts after the depths behind the screen and none of the
// flag tests above match it). Stereo_BlockDepth: the depth of a value without flags.
enum { kStereoFront = 0x80 };
static inline int Stereo_BlockDepth(int raw) {
  return (raw & kStereoFront) ? -(raw & 7) : raw;
}
bool Stereo_HasBlockDepths(void);
int Stereo_Bg1BlockDepth(int lx, int ly);
int Stereo_Bg1Block(int lx, int ly);
// A block drawn in two depths (its own depth 0): the part that continues into the block
// below (what's left of the non-black pixels connected to its bottom row, with an outline
// at its side edge) at the returned depth, the rest at the play layer. Forest of
// Illusion's canopy where a thin trunk comes out from under the leaves (tileset 0x0C,
// blocks 0xB2/0xB7): the trunk with the trunk, the leaves with the canopy. 0: one depth.
int Stereo_Bg1BlockSplit(int block);
// Leaves whose column on one side, black from their top, is also the outline of a trunk
// next to them on that side (Forest of Illusion's canopy blocks 0xB6 / 0xB1 beside a thin
// trunk under a junction): the trunk's depth, *side = +1 (trunk to the right) or -1; 0:
// none. The GPU renderer moves that column with the trunk where an eye moves the trunk away.
int Stereo_Bg1BlockEdge(int block, int *side);
// A layer (0-2) at priority 1 whose part inside a screen rectangle has another depth than
// outside it: castle cutscenes (BG2: the picture inside the black border), the title
// screen (BG3: the logo), the tiny fish of underwater levels' layer 3 (BG3 below the status
// bar). The depths go through Stereo_EyeShift; kStereoBandDepth = the
// band's own. False elsewhere.
enum { kStereoBandDepth = -128 };
bool Stereo_LayerWindow(int layer, int prio, int *x0, int *y0, int *x1, int *y1,
                        int *in_depth, int *out_depth);
void Stereo_Layer1Position(int *x, int *y);
// Largest shift either way (Stereo_EyeShift clamps to it); the GPU renderer decodes this
// many columns past each screen edge.
enum { kStereoMaxShift = 16 };
// The x shift of one eye's picture (eye 0 = left, 1 = right) of a layer at `depth`
// (SNES pixels of disparity at full slider), in SNES pixels, scaled by the slider. 0 when
// 3D is off.
int Stereo_EyeShift(int depth, int eye);
// Depth cues (3D DIMMING, 3D BLUR on the DISPLAY page): backgrounds dimmed and blurred
// in proportion to how deep they appear. The cue level of a background at `depth`: 0
// (none: 3D off, slider at 0, at the screen plane) .. kStereoCueMax (the layer 3
// background, kFarthest, at full slider). Only for what StereoDepths.background or
// Stereo_SpriteDepth flag as background. Stereo_DimOn/BlurOn: the settings, while 3D is on.
enum { kStereoCueMax = 32 };
int Stereo_CueLevel(int depth);
bool Stereo_DimOn(void);
bool Stereo_BlurOn(void);
// Changes when another room or map comes on screen (scene kind, title, and the level's
// translevel and level mode, or the overworld's submap). Rooms of one level with the same
// mode share it; between them the screen goes blank. For what's settled once per room.
uint32_t Stereo_SceneKey(void);
// The dimming's haze color is learned once per room and held (the Sunken Ghost Ship),
// instead of picked again every 4 frames.
bool Stereo_HazeHeld(void);
#ifdef SMW3DS_TEST_STEREO
// Test builds (TEST_STEREO=1): test_stereo.txt in the data folder says "left" or "right"
// (the slider counts as all the way up, and the top screen shows that eye) or "off".
// Returns the eye to show (0 left, 1 right).
int Stereo_TestEye(void);
#endif
// For the DEBUG page: "3D OFF", "3D 1.00 LEVEL B12" (B: BG1 blocks with their own depth)
void Stereo_Describe(char *out, int n);
