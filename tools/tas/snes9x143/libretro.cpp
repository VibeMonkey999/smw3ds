// Snes9x 1.43 rerecording v17 (TASEmulators/snes9x-rr tag snes9x-143-v17, C CPU core) as a
// minimal libretro core for tools/tas/tas_libretro.c. Input is read where 1.43 reads a
// movie's frame (S9xUpdateJoypadButtons at the start of vblank), once per retro_run.
// Core options (the SMV's sync settings; tas_libretro -o key=value):
//   s9x143_sync         SMV sync flags, hex (default 57: WIP1 timing, left+right, fake mute)
//   s9x143_sync2        SMV sync flags 2, hex (default 01: init fastrom)
//   s9x143_controllers  SMV controller mask, hex (default 1: only pad 1 connected; 1f: five)
//   s9x143_mp5          1: multitap in port 2 (default 0)
#define S9X_LIBRETRO
#include "driver.cpp"

#include <stdarg.h>

struct retro_variable { const char *key; const char *value; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_system_info { const char *library_name, *library_version, *valid_extensions; bool need_fullpath, block_extract; };
struct retro_game_geometry { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; };
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info { retro_game_geometry geometry; retro_system_timing timing; };
typedef bool (*retro_environment_t)(unsigned, void *);
typedef void (*retro_video_refresh_t)(const void *, unsigned, unsigned, size_t);
typedef void (*retro_audio_sample_t)(int16_t, int16_t);
typedef size_t (*retro_audio_sample_batch_t)(const int16_t *, size_t);
typedef void (*retro_input_poll_t)(void);
typedef int16_t (*retro_input_state_t)(unsigned, unsigned, unsigned, unsigned);

static retro_environment_t env_cb;
static retro_video_refresh_t video_cb;
static retro_audio_sample_batch_t audio_batch_cb;
static retro_input_poll_t input_poll_cb;
static retro_input_state_t input_state_cb;
static char g_rom_path[4096];
static unsigned g_controllers = 1;
static uint16 g_video[512 * 478];

#define RETRO_API extern "C" __attribute__((visibility("default")))

static unsigned HexOpt(const char *key, unsigned def) {
  retro_variable v = { key, NULL };
  if (env_cb && env_cb(15, &v) && v.value) return (unsigned)strtoul(v.value, NULL, 16);
  return def;
}

// SNES masks are bit (15 - libretro id) for B, Y, Select, Start, Up, Down, Left, Right, A, X, L, R.
uint32 S9xReadJoypad(int which) {
  if (which > 4 || !(g_controllers & (1u << which))) return 0;
  uint32 pad = 0x80000000u;
  if (which < 2 && input_state_cb)
    for (unsigned id = 0; id < 12; id++)
      if (input_state_cb(which, 1, 0, id)) pad |= 1u << (15 - id);
  return pad;
}

bool8 S9xDeinitUpdate(int w, int h, bool8) {
  if (!video_cb) return TRUE;
  // GFX's "RGB565" here is 5-5-5 with green at bit 6; make it real RGB565
  for (int y = 0; y < h; y++) {
    const uint16 *row = (const uint16 *)(GFX.Screen + y * GFX.Pitch2);
    for (int x = 0; x < w; x++) {
      uint16 v = row[x];
      g_video[y * w + x] = (v & 0xf800) | ((v & 0x07c0) >> 0) | (v & 0x1f);
    }
  }
  video_cb(g_video, w, h, w * 2);
  return TRUE;
}
bool8 S9xDeinitUpdate(int w, int h) { return S9xDeinitUpdate(w, h, FALSE); }

static void ApplySync() {
  unsigned sync = HexOpt("s9x143_sync", 0x57), sync2 = HexOpt("s9x143_sync2", 0x01);
  g_controllers = HexOpt("s9x143_controllers", 0x1);
  unsigned mp5 = HexOpt("s9x143_mp5", 0);
  // as S9xMovieOpen + restore_movie_settings
  Settings.UseWIPAPUTiming = (sync & MOVIE_SYNC_WIP1TIMING) ? TRUE : FALSE;
  Settings.SoundEnvelopeHeightReading = (sync & MOVIE_SYNC_VOLUMEENVX) ? TRUE : FALSE;
  Settings.FakeMuteFix = (sync & MOVIE_SYNC_FAKEMUTE) ? TRUE : FALSE;
  Settings.UpAndDown = (sync & MOVIE_SYNC_LEFTRIGHT) ? TRUE : FALSE;
  Settings.SoundSync = (sync & MOVIE_SYNC_SYNCSOUND) ? TRUE : FALSE;
  Settings.ShutdownMaster = (sync & MOVIE_SYNC_NOCPUSHUTDOWN) ? FALSE : TRUE;
  Settings.InitFastROMSetting = (sync2 & MOVIE_SYNC2_INIT_FASTROM) ? TRUE : FALSE;
  Settings.ForcePAL = Settings.PAL = FALSE;
  Settings.ForceNTSC = TRUE;
  Settings.MultiPlayer5Master = Settings.MultiPlayer5 = mp5 ? TRUE : FALSE;
  Settings.ControllerOption = mp5 ? SNES_MULTIPLAYER5 : SNES_JOYPAD;
}

RETRO_API unsigned retro_api_version(void) { return 1; }
RETRO_API void retro_set_environment(retro_environment_t cb) {
  env_cb = cb;
  static const retro_variable vars[] = {
    { "s9x143_sync", "SMV sync flags (hex); 57|77|55|d7|17" },
    { "s9x143_sync2", "SMV sync flags 2 (hex); 01|00" },
    { "s9x143_controllers", "SMV controller mask (hex); 1|3|1f" },
    { "s9x143_mp5", "Multitap in port 2; 0|1" },
    { NULL, NULL },
  };
  cb(16, (void *)vars);
}
RETRO_API void retro_set_video_refresh(retro_video_refresh_t cb) { video_cb = cb; }
RETRO_API void retro_set_audio_sample(retro_audio_sample_t) {}
RETRO_API void retro_set_audio_sample_batch(retro_audio_sample_batch_t cb) { audio_batch_cb = cb; }
RETRO_API void retro_set_input_poll(retro_input_poll_t cb) { input_poll_cb = cb; }
RETRO_API void retro_set_input_state(retro_input_state_t cb) { input_state_cb = cb; }
RETRO_API void retro_get_system_info(retro_system_info *info) {
  info->library_name = "Snes9x 1.43 rr v17";
  info->library_version = "snes9x-143-v17 C core";
  info->valid_extensions = "smc|sfc|swc|fig";
  info->need_fullpath = true;
  info->block_extract = false;
}
RETRO_API void retro_get_system_av_info(retro_system_av_info *info) {
  info->geometry = { 256, 224, 512, 478, 4.0f / 3.0f };
  info->timing = { 60.098811862348, 32000.0 };
}
RETRO_API void retro_init(void) {
  DefaultSettings();
  InitCore();
}
RETRO_API void retro_deinit(void) {}
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
RETRO_API void retro_reset(void) { S9xSoftReset(); }
RETRO_API bool retro_load_game(const retro_game_info *game) {
  if (!game || !game->path) return false;
  int fmt = 2;  // RGB565
  env_cb(10, &fmt);
  snprintf(g_rom_path, sizeof(g_rom_path), "%s", game->path);
  ApplySync();
  if (!Memory.LoadROM(g_rom_path)) return false;
  Memory.ClearSRAM(false);  // 1.43 movies from power-on: SRAM all 0x60 (SRAMInitialValue)
  return true;
}
RETRO_API void retro_unload_game(void) {}
RETRO_API void retro_run(void) {
  if (input_poll_cb) input_poll_cb();
  S9xMainLoop();
  static uint8 sound[1066 * 2];
  S9xMixSamples(sound, 1066);
  if (audio_batch_cb) audio_batch_cb((const int16_t *)sound, 533);
}
RETRO_API unsigned retro_get_region(void) { return 0; }
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info *, size_t) { return false; }
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *, size_t) { return false; }
RETRO_API bool retro_unserialize(const void *, size_t) { return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned, bool, const char *) {}
RETRO_API void *retro_get_memory_data(unsigned id) {
  if (id == 2) return Memory.RAM;
  if (id == 0) return Memory.SRAM;
  return NULL;
}
RETRO_API size_t retro_get_memory_size(unsigned id) {
  if (id == 2) return 0x20000;
  if (id == 0) return Memory.SRAMSize ? (1024u << Memory.SRAMSize) : 0;
  return 0;
}
