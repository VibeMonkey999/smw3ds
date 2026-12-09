// Interfaces between the 3DS front-end modules.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Where the game looks for smw_assets.dat, smw.ini and saves/ (saves_3ds.c: per ROM).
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
bool Video_Closing(void);  // the program is closing (HOME > close): no frames, no GPU waits
void Video_SetSmooth(bool smooth);           // linear filtering in Stretched mode
void Video_SetStereo(bool mode_3d, bool on); // top screen in 3D mode / drawing both eyes (stereo_3ds.c decides)
// GPU path: Video_PresentGpu in gpu_3ds.h.

// saves_3ds.c: the battery save and save states per ROM (R12). After game data is loaded:
// picks its save folder ("saves" for the unmodified game: the ROM inside the data, `rom`
// (kRom), is Super Mario World (USA) by its CRC-32; else saves/hacks/<name>, from the
// ROM file's name `name`) and makes it; `hack`: a ROM hack converted on the console
// (assets_compile.c), never the unmodified game's folder. True if the folder changed.
bool Saves_UseData(const uint8_t *rom, size_t rom_size,
                   const char *name, bool hack);
const char *Saves_Dir(void);       // "saves" or "saves/hacks/<name>", in the data folder
bool Saves_IsUnmodifiedGame(void); // false: a hack (or other data) is loaded

// luigi_rom_3ds.c: Luigi's All-Stars look from the All-Stars ROM.
// luigi_assets.dat made from the All-Stars ROM the search finds on the SD card (and kept
// in the data folder); malloc'd, NULL if there's no usable ROM (or a ROM hack is loaded).
uint8_t *LuigiRom_MakeAssets(size_t *length);
// Takes `data` (malloc'd luigi_assets.dat) as Luigi's All-Stars look, in place of the one
// before; false (and freed) if it isn't usable.
bool LuigiRom_Use(uint8_t *data, size_t length);
// The menu's LUIGI ROM: the ROM picker in its Luigi mode (the game paused, the menu has
// the bottom screen). True when a new look was made; `msg`: what to tell the player
// (empty: nothing, e.g. the player went back).
bool LuigiRom_Pick(char *msg, size_t msg_size);

// main_3ds.c: a ROM hack is loaded (Phase 6 C; none can be yet). No Luigi extraction then.
bool Main_IsRomHack(void);
// main_3ds.c: the menu's CHANGE ROM: the ROM picker (the game paused, the menu has the
// bottom screen); another source picked: loaded, the game restarted, true. `msg`: what
// the menu shows afterwards (empty: nothing).
bool Main_ChangeRom(char *msg, size_t msg_size);
// Where the game data in use came from, for the menu: BUILT-IN, DATA FILE or ROM FILE.
const char *Main_RomSourceName(void);

// main_3ds.c: GPU test on the DEBUG page (runs while the game does; results on the page).
void GpuTest_Start(void);
bool GpuTest_Running(void);

// audio_3ds.c
void Audio_InitLock(void);        // call before the game runs: backs RtlApuLock()
bool Audio_Init(void);            // false if ndsp isn't available (no DSP firmware)
void Audio_Shutdown(void);
void Audio_PumpWithoutOutput(void);  // keeps the sound driver running when there's no audio
uint64_t Audio_TakeBusyTicks(void);  // CPU ticks spent generating audio since the last call
// Since the last call: the longest block (ticks), the fewest blocks queued ahead when one
// was added (-1: none added); the underruns since the start;
// and the longest wait (ticks) from ndsp asking for more to the audio thread running.
void Audio_TakeBlockStats(uint32_t *max_ticks, int *min_ahead, uint32_t *underruns, uint32_t *max_wake);
int Audio_GetBufferCount(void);      // blocks of 16.7 ms in the output queue (playing + ahead)
int Audio_GetBufferSetting(void);    // audio queue depth (a test, not in the menu): 0 = automatic
void Audio_SetBufferSetting(int blocks);
int Audio_GetCore(void);             // CPU core of the audio thread (0: the main core; -1: none)
// The DEBUG page's split of the audio work (sampled while on): the SPC700's and the DSP's
// ticks per 534-sample block (0: none timed, e.g. the SPC700 with the C sound player) since
// the last call, and the AddmusicK hack's 65816 routine's ticks (game thread) since then.
void Audio_SetProfiling(bool on);
uint32_t Audio_TakeGameLockWait(void);  // the game thread's longest wait for an audio lock (ticks)
void Audio_TakeApuSplit(uint32_t *spc_ticks, uint32_t *dsp_ticks, uint32_t *drv_ticks,
                        uint32_t *cpu65_ticks);
// Which compiled copy of the SPC700 + DSP code runs (apu_code_3ds.h): AUTO (the default:
// -Os while an AddmusicK hack's sound runs, else -O3), or -O3, -O2 or -Os (a test: smw.ini
// [Sound] ApuCode). Audio_GetApuCode: the copy that runs now.
enum { kApuCode_O3, kApuCode_O2, kApuCode_Os, kApuCode_Count, kApuCode_Auto = -1 };
int Audio_GetApuCode(void);
int Audio_GetApuCodeSetting(void);   // kApuCode_Auto or a copy
void Audio_SetApuCode(int setting);
// Where audio is generated: AUTO (core 1 on an Old 3DS, core 2 on a New 3DS, else the main
// core), or that core; MAIN: the main core above the game thread. smw.ini's [Sound]
// AudioCore before Audio_Init; the DEBUG page switches it live (the thread is stopped
// after its block and started on the new core; false: that core was refused and audio
// stays where it was). Main thread only.
enum { kAudioCore_Auto, kAudioCore_1, kAudioCore_2, kAudioCore_Main };
bool Audio_SetCoreChoice(int choice);
int Audio_GetCoreChoice(void);
int Audio_GetCore1Limit(void);       // Old 3DS: audio's share of core 1, percent (0: no share)
bool Audio_SetCore1Limit(int percent);  // (a test from the DEBUG page; false: refused)
void Audio_SetVolume(int percent);   // 0..100 (0 = silent)
void Audio_SetPaused(bool paused);   // silence, and the sound driver stops (menu open)
void Audio_SetMix(int music_percent, int sfx_percent);  // 0..100 each

// Memory (memstat_3ds.c). Mem_Log: with memlog.txt in the data folder at start, appends a
// line (printf-style label, then heap used/free/largest and linear free) to it (tests).
uint32_t Mem_HeapFree(void);
bool Mem_LogEnabled(void);
void Mem_Log(const char *fmt, ...);
void Mem_SimulateConsole(void);  // tests: memcap.txt (MB) cuts the heap to that console's

// Frame watchdog (watchdog_3ds.c): a game frame that runs for seconds (an endless loop in the
// game code) gets the error screen, so HOME and START work again instead of a frozen console.
void Watchdog_Start(const uint8_t *ram);  // on the main thread, before the game loop
void Watchdog_FrameBegin(void);           // around the game logic and the PPU capture
void Watchdog_FrameEnd(void);
// From the end of the main loop on: if the program hasn't ended ~4 s later (a wait on the
// exit path that never returns), the watchdog ends it, so closing always works.
void Watchdog_Exiting(void);
