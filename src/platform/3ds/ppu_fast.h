// Fast PPU renderer for the 3DS build (see ppu_fast.c).
#pragma once
#include "snes/ppu.h"

// Renders visible line `line` (1..224); replaces the line-rendering part of ppu_runLine.
// In capture mode it only records the line's registers (see below).
void PpuFast_RunLine(Ppu *ppu, int line);

// Capture mode (g_ppu_fast_capture): during the frame, each line's PPU registers and
// CGRAM are recorded instead of drawn. At the end of the frame the platform either
// draws the frame on the GPU from this record, or calls PpuFast_RenderCapturedFrame,
// which replays the lines through the CPU renderer (same pixels as drawing live).
enum { kPpuMaxCgramSnapshots = 225 };

typedef struct PpuLineState {
  // Ppu fields inidisp..cgwsel for this line (word-aligned: compared a word at a time)
  uint8 regs[PPU_SAVESTATE_REGS_SIZE] __attribute__((aligned(4)));
  uint8 cgram_index;                    // which CGRAM snapshot was current
} PpuLineState;

typedef struct PpuCapturedFrame {
  PpuLineState lines[225];  // indexed by line, first_line..last_line valid
  int first_line, last_line;
  int num_cgram;
  uint16 cgram[kPpuMaxCgramSnapshots][256];
} PpuCapturedFrame;

typedef struct PpuSavedState {
  uint8 regs[PPU_SAVESTATE_REGS_SIZE];
  uint16 cgram[256];
} PpuSavedState;

extern bool g_ppu_fast_capture;
const PpuCapturedFrame *PpuFast_GetCapturedFrame(void);
void PpuFast_RenderCapturedFrame(Ppu *ppu);
// Helpers to look at a captured line through the normal Ppu struct and macros.
void PpuFast_SaveState(Ppu *ppu, PpuSavedState *st);
void PpuFast_RestoreState(Ppu *ppu, const PpuSavedState *st);
void PpuFast_LoadLineState(Ppu *ppu, const PpuCapturedFrame *f, int line);

// Optional per-stage timing (build with PPU_FAST_PROFILE; the platform supplies the clock).
enum {
  kPpuProf_Sprites,     // sprite evaluation into the sprite line buffer
  kPpuProf_MainScreen,  // backgrounds + sprites of the main screen
  kPpuProf_SubScreen,   // same for the subscreen (only when color math needs it)
  kPpuProf_Compose,     // palette lookup, color math, writing pixels
  kPpuProf_DrawFrame,   // the game's PPU frame (HDMA, IRQ, line capture), measured by main
  kPpuProf_GpuBands,    // GPU renderer: line analysis into bands
  kPpuProf_GpuDiff,     // GPU renderer: VRAM/CGRAM diff
  kPpuProf_GpuTiles,    // GPU renderer: layer texture updates
  kPpuProf_GpuMode7,    // GPU renderer: mode 7 BG1 lines (on the CPU)
  kPpuProf_GpuSprites,  // GPU renderer: sprite list
  kPpuProf_GpuCommands, // GPU renderer: building the GPU commands (after the vsync wait)
  kPpuProf_GpuObj,      //   of which: the sprites into the OBJ textures
  kPpuProf_GpuEyes,     //   of which: each eye's layer passes (DrawEye)
  kPpuProf_GpuPresent,  // GPU renderer: the top/bottom pictures and frame end (Video_PresentGpu)
  kPpuProf_PassBg1,     //   DrawPasses' time per kind of pass (both eyes, main and sub): BG1
  kPpuProf_PassBg2,     //   BG2
  kPpuProf_PassBg3,     //   BG3
  kPpuProf_PassOther,   //   OBJ, mode 7 and the rest
  kPpuProf_TilesUpdate, //   GPU TILES, of which: finding the tiles that changed (UpdateSlot)
  kPpuProf_TilesVisible,//     decoding those on screen (FillVisible)
  kPpuProf_TilesFill,   //     decoding new tilemaps' other tiles (FillSlot)
  kPpuProf_TilesAtlas,  //     sprite tiles into the atlas
  kPpuProf_TilesFlush,  //     storing the written blocks from the cache (FlushStoredBlocks)
  kPpuProf_Count,
};
#ifdef PPU_FAST_PROFILE
uint64_t PpuFast_ProfileClock(void);
extern uint64_t g_ppu_fast_profile[kPpuProf_Count];
#endif
