// Headless driver for Snes9x 1.43 rerecording (TASEmulators/snes9x-rr tag snes9x-143-v17):
// plays an SMV with snes9x's own movie code (S9xMovieOpen), prints a RAM trace per frame.
// Usage: s9x143 --rom ROM --movie SMV [--frames N] [--trace a,b,..] [--shot F,..] [--out DIR]
//              [--mp5 1] [--mix 0|1] [--flags HEX] [--flags2 HEX] [--dump-ram F:FILE]
#include "snes9x.h"
#include "memmap.h"
#include "cpuexec.h"
#include "apu.h"
#include "soundux.h"
#include "ppu.h"
#include "gfx.h"
#include "display.h"
#include "movie.h"
#include "s9xlua.h"
#include "snapshot.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- Lua stubs
void CallRegisteredLuaFunctions(LuaCallID) {}
void CallRegisteredLuaMemHook(unsigned int, int, unsigned int, LuaMemHookType) {}
void S9xLuaFrameBoundary() {}
int S9xLoadLuaCode(const char *) { return 0; }
int S9xReloadLuaCode() { return 0; }
void S9xLuaStop() {}
int S9xLuaRunning() { return 0; }
int S9xLuaUsingJoypad(int) { return 0; }
int S9xLuaReadJoypad(int) { return 0; }
int S9xLuaSpeed() { return 0; }
bool8 S9xLuaRerecordCountSkip() { return FALSE; }
void S9xLuaGui(void *, int, int, int, int) {}
void S9xLuaClearGui() {}
void S9xLuaEnableGui(bool) {}
struct lua_State *S9xGetLuaState() { return NULL; }
static char g_luaname[4096];
char *S9xGetLuaScriptName() { return g_luaname; }

static const char *g_out = ".";
static int g_frame;
static int g_shots[256], g_nshots;
static bool g_verbose;

// ---- port functions
bool8 S9xReadMousePosition(int, int &x, int &y, uint32 &b) { x = y = 0; b = 0; return FALSE; }
bool8 S9xReadSuperScopePosition(int &x, int &y, uint32 &b) { x = y = 0; b = 0; return FALSE; }
bool JustifierOffscreen() { return true; }
void JustifierButtons(uint32 &) {}
void S9xMessage(int type, int number, const char *msg) {
  if (g_verbose) fprintf(stderr, "[s9x] %d %d %s\n", type, number, msg);
}
bool8 S9xInitUpdate() { return TRUE; }
#ifndef S9X_LIBRETRO
uint32 S9xReadJoypad(int) { return 0; }  // the movie supplies the input
bool8 S9xDeinitUpdate(int w, int h, bool8) {
  bool want = false;
  for (int i = 0; i < g_nshots; i++) want |= g_shots[i] == g_frame;
  if (!want) return TRUE;
  char path[1024];
  snprintf(path, sizeof(path), "%s/frame_%05d.ppm", g_out, g_frame);
  FILE *f = fopen(path, "wb");
  if (!f) return TRUE;
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = 0; y < h; y++) {
    const uint16 *row = (const uint16 *)(GFX.Screen + y * GFX.Pitch2);
    for (int x = 0; x < w; x++) {
      uint16 v = row[x];
      uint8 o[3] = { (uint8)((v >> 11) << 3), (uint8)(((v >> 6) & 31) << 3), (uint8)((v & 31) << 3) };
      fwrite(o, 1, 3, f);
    }
  }
  fclose(f);
  return TRUE;
}
bool8 S9xDeinitUpdate(int w, int h) { return S9xDeinitUpdate(w, h, FALSE); }
#endif
void S9xSyncSpeed() {}
void S9xProcessEvents(bool8) {}
bool8 S9xOpenSoundDevice(int, bool8, int) { return TRUE; }
void S9xGenerateSound() {}
void S9xExit() { exit(0); }
void S9xAutoSaveSRAM() {}
void S9xSetPalette() {}
void S9xToggleSoundChannel(int) {}
void S9xSetupDefaultKeymap() {}
const char *S9xGetFilename(const char *ex, enum s9x_getdirtype) {
  static char buf[4096];
  snprintf(buf, sizeof(buf), "%s/rom%s", g_out, ex);
  return buf;
}
const char *S9xGetFilenameInc(const char *ex, enum s9x_getdirtype t) { return S9xGetFilename(ex, t); }
const char *S9xGetDirectory(enum s9x_getdirtype) { return g_out; }
extern "C" char *osd_GetPackDir() { static char b[4096]; strcpy(b, g_out); return b; }
int dumpstreams = 0;
char lua_spc_autosearch_filename[4096];
void ResetLogger() {}
extern "C" void S9xTraceCPU() {}
bool8 S9xDoScreenshot(int, int) { return FALSE; }
#include "luasav.h"
void LuaSaveData::ExportRecords(void *) const {}
void LuaSaveData::ImportRecords(void *) {}
void LuaSaveData::ClearRecords() {}
void CallRegisteredLuaSaveFunctions(int, LuaSaveData &) {}
void CallRegisteredLuaLoadFunctions(int, const LuaSaveData &) {}
const char *S9xGetSnapshotDirectory() { return g_out; }
const char *S9xGetROMDirectory() { return g_out; }
const char *S9xBasename(const char *f) { const char *p = strrchr(f, '/'); return p ? p + 1 : f; }
const char *S9xChooseFilename(bool8) { return NULL; }
const char *S9xChooseMovieFilename(bool8) { return NULL; }
bool8 S9xOpenSnapshotFile(const char *, bool8, STREAM *) { return FALSE; }
void S9xCloseSnapshotFile(STREAM) {}
char *S9xGetFreezeFilename(int) { static char b[8]; return b; }
const char *S9xStringInput(const char *) { return NULL; }
void S9xLoadSDD1Data() {}
void _makepath(char *path, const char *, const char *dir, const char *fname, const char *ext) {
  sprintf(path, "%s%s%s%s%s", dir && *dir ? dir : "", dir && *dir ? "/" : "", fname, ext && *ext ? "." : "", ext ? ext : "");
}
void _splitpath(const char *path, char *drive, char *dir, char *fname, char *ext) {
  *drive = 0;
  const char *slash = strrchr(path, '/');
  const char *dot = strrchr(path, '.');
  if (slash) { strncpy(dir, path, slash - path); dir[slash - path] = 0; slash++; }
  else { *dir = 0; slash = path; }
  if (dot && dot > slash) { strncpy(fname, slash, dot - slash); fname[dot - slash] = 0; strcpy(ext, dot + 1); }
  else { strcpy(fname, slash); *ext = 0; }
}

static uint8 g_sound[65536];
STREAM S9xGZOpen(const char *filename, const char *mode) { return gzopen(filename, mode); }
STREAM S9xGZReopen(int fileid, const char *mode) { return gzdopen(fileid, mode); }

// Win32 1.43 defaults (win32/wconfig.cpp)
static void DefaultSettings() {
  memset(&Settings, 0, sizeof(Settings));
  Settings.ControllerOption = SNES_JOYPAD;
  Settings.SoundSync = FALSE;
  Settings.InterpolatedSound = TRUE;
  Settings.SoundEnvelopeHeightReading = TRUE;
  Settings.SoundPlaybackRate = 32000;
  Settings.SixteenBitSound = TRUE;
  Settings.Stereo = TRUE;
  Settings.SoundBufferSize = 4;
  Settings.SoundMixInterval = 20;
  Settings.DisableSampleCaching = TRUE;
  Settings.InitFastROMSetting = TRUE;
  Settings.FrameTimePAL = 20000;
  Settings.FrameTimeNTSC = 16667;
  Settings.FrameTime = Settings.FrameTimeNTSC;
  Settings.CyclesPercentage = 100;
  Settings.Shutdown = Settings.ShutdownMaster = TRUE;
  Settings.NextAPUEnabled = Settings.APUEnabled = TRUE;
  Settings.H_Max = SNES_CYCLES_PER_SCANLINE;
  Settings.HBlankStart = (256 * Settings.H_Max) / SNES_HCOUNTER_MAX;
  Settings.SkipFrames = 1;
  Settings.Transparency = TRUE;
  Settings.SupportHiRes = TRUE;
  Settings.ApplyCheats = FALSE;
  Settings.AutoMaxSkipFrames = 1;
}

// one block, in this order: the renderer keeps SubScreen-Screen and SubZBuffer-ZBuffer in
// 32-bit fields (positive on Win32 by allocation order)
static uint8 g_block[4 * 1024 * 480];
static bool InitCore() {
  if (!Memory.Init() || !S9xInitAPU()) return false;
  S9xInitSound(7, Settings.Stereo, 0);
  S9xSetRenderPixelFormat(RGB565);
  uint8 *screen = g_block + 1024 * 4, *sub = screen + 1024 * 480, *zb = sub + 1024 * 480, *szb = zb + 512 * 480;
  GFX.Pitch = GFX.RealPitch = GFX.Pitch2 = 1024;
  GFX.Screen = screen;
  GFX.SubScreen = sub;
  GFX.ZBuffer = zb;
  GFX.SubZBuffer = szb;
  GFX.ZPitch = 512;
  GFX.Delta = (GFX.SubScreen - GFX.Screen) >> 1;
  if (!S9xGraphicsInit()) return false;
  S9xMovieInit();
  return true;
}

#ifndef S9X_LIBRETRO
int main(int argc, char **argv) {
  const char *rom = NULL, *movie = NULL;
  int frames = -1, mp5 = 0, mix = 1;
  int flags = -1, flags2 = -1;
  unsigned trace[64]; int ntrace = 0;
  struct { int frame; char path[512]; } dumps[16]; int ndumps = 0;
  for (int i = 1; i + 1 < argc; i += 2) {
    const char *a = argv[i], *v = argv[i + 1];
    if (!strcmp(a, "--rom")) rom = v;
    else if (!strcmp(a, "--movie")) movie = v;
    else if (!strcmp(a, "--frames")) frames = atoi(v);
    else if (!strcmp(a, "--out")) g_out = v;
    else if (!strcmp(a, "--mp5")) mp5 = atoi(v);
    else if (!strcmp(a, "--mix")) mix = atoi(v);
    else if (!strcmp(a, "--flags")) flags = strtol(v, 0, 16);
    else if (!strcmp(a, "--flags2")) flags2 = strtol(v, 0, 16);
    else if (!strcmp(a, "--verbose")) g_verbose = atoi(v);
    else if (!strcmp(a, "--trace")) {
      for (const char *p = v; *p && ntrace < 64;) {
        trace[ntrace++] = strtoul(p, NULL, 16);
        p += strcspn(p, ","); if (*p == ',') p++;
      }
    } else if (!strcmp(a, "--shot")) {
      for (const char *p = v; *p && g_nshots < 256;) {
        g_shots[g_nshots++] = atoi(p);
        p += strcspn(p, ","); if (*p == ',') p++;
      }
    } else if (!strcmp(a, "--dump-ram")) {
      if (ndumps < 16 && sscanf(v, "%d:%511s", &dumps[ndumps].frame, dumps[ndumps].path) == 2) ndumps++;
    } else { fprintf(stderr, "bad arg %s\n", a); return 1; }
  }
  if (!rom || !movie) { fprintf(stderr, "need --rom and --movie\n"); return 1; }
  DefaultSettings();
  Settings.MultiPlayer5Master = mp5 ? TRUE : FALSE;
  Settings.MultiPlayer5 = Settings.MultiPlayer5Master;
  if (mp5) Settings.ControllerOption = SNES_MULTIPLAYER5;
  if (!InitCore()) { fprintf(stderr, "init failed\n"); return 1; }
  if (!Memory.LoadROM(rom)) { fprintf(stderr, "LoadROM failed\n"); return 1; }
  printf("[rom] crc32 %08x name %.21s\n", Memory.ROMCRC32, Memory.RawROMName);

  MovieInfo mi;
  memset(&mi, 0, sizeof(mi));
  int r = S9xMovieGetInfo(movie, &mi);
  if (r != SUCCESS) { fprintf(stderr, "movie info %d\n", r); return 1; }
  printf("[movie] frames %u controllers %02x opts %02x sync %02x sync2 %02x romcrc %08x\n", mi.LengthFrames,
         mi.ControllersMask, mi.Opts, mi.SyncFlags, mi.SyncFlags2, mi.ROMCRC32);
  r = S9xMovieOpen(movie, TRUE, flags >= 0 ? flags : mi.SyncFlags, flags2 >= 0 ? flags2 : mi.SyncFlags2);
  if (r != SUCCESS) { fprintf(stderr, "movie open %d\n", r); return 1; }
  printf("[settings] wip %d envx %d fakemute %d shutdown %d/%d fastrom %d soundsync %d mp5 %d\n",
         Settings.UseWIPAPUTiming, Settings.SoundEnvelopeHeightReading, Settings.FakeMuteFix,
         Settings.ShutdownMaster, Settings.Shutdown, Settings.InitFastROMSetting, Settings.SoundSync,
         Settings.MultiPlayer5Master);
  if (frames < 0) frames = mi.LengthFrames + 3000;

  for (g_frame = 0; g_frame < frames; g_frame++) {
    S9xMainLoop();
    if (mix) S9xMixSamples(g_sound, 1066);  // ~one frame of 32 kHz stereo
    printf("[f] %d %d", g_frame, IPPU.pad_read_last ? 1 : 0);
    for (int i = 0; i < ntrace; i++) printf(" %02x", Memory.RAM[trace[i] & 0x1ffff]);
    putchar('\n');
    for (int i = 0; i < ndumps; i++)
      if (dumps[i].frame == g_frame) {
        FILE *f = fopen(dumps[i].path, "wb");
        if (f) { fwrite(Memory.RAM, 1, 0x20000, f); fclose(f); }
      }
  }
  printf("[done] %d frames\n", g_frame);
  return 0;
}
#endif
