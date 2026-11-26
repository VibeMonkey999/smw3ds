// Interfaces between the 3DS front-end modules.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where the game looks for smw_assets.dat, smw.ini and saves/.
#define SMW3DS_DATA_DIR "sdmc:/3ds/smw3ds"

// version.c: the port's version ("0.0.1", from VERSION) and the git revision it was
// built from ("03c12eb", "+" = uncommitted changes, "unknown" outside git).
extern const char g_smw3ds_version[];
extern const char g_smw3ds_git_rev[];

enum DisplayMode {
  kDisplayMode_Original,   // 256x224, 1:1 pixels, centered
  kDisplayMode_Stretched,  // 256x224 scaled to fill 400x240
  kDisplayMode_Widescreen, // the game shows up to 400x224 (smw_wide.h), 1:1; other screens as Original
  kDisplayMode_Count,
};

// video_3ds.c
bool Video_Init(void);
void Video_Shutdown(void);
uint8_t *Video_GetPixelBuffer(void);  // where the PPU renders; RGBA8 (PPU_PIXEL_RGBA8)
size_t Video_GetPixelPitch(void);
void Video_Present(enum DisplayMode mode);  // uploads the frame and waits for vblank
// A frame that only redraws the bottom screen (the menu while the game is paused).
void Video_PresentBottomOnly(void);
void Video_SetSmooth(bool smooth);           // linear filtering in Stretched mode
void Video_SetStereo(bool mode_3d, bool on); // top screen in 3D mode / drawing both eyes (stereo_3ds.c decides)
// GPU path: Video_PresentGpu in gpu_3ds.h.

// main_3ds.c: GPU test on the DEBUG page (runs while the game does; results on the page).
void GpuTest_Start(void);
bool GpuTest_Running(void);

// audio_3ds.c
void Audio_InitLock(void);        // call before the game runs: backs RtlApuLock()
bool Audio_Init(void);            // false if ndsp isn't available (no DSP firmware)
void Audio_Shutdown(void);
void Audio_PumpWithoutOutput(void);  // keeps the sound driver running when there's no audio
uint64_t Audio_TakeBusyTicks(void);  // CPU ticks spent generating audio since the last call
int Audio_GetCore(void);             // CPU core of the audio thread (-1: main core / none)
int Audio_GetCore1Limit(void);       // Old 3DS: audio's share of core 1, percent (0: no share)
bool Audio_SetCore1Limit(int percent);  // (a test from the DEBUG page; false: refused)
void Audio_SetVolume(int percent);   // 0..100 (0 = silent)
void Audio_SetPaused(bool paused);   // silence, and the sound driver stops (menu open)
void Audio_SetMix(int music_percent, int sfx_percent);  // 0..100 each
