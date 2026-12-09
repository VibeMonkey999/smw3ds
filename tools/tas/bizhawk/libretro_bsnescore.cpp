// libretro shim around BizHawk 2.9.1's bsnescore (BSNESv115+, waterbox/bsnescore), as BsnesCore drives it:
// snes_init(SnesInitData from env), load_cartridge_normal, PutSettings defaults, snes_run(false) per frame.
// env: BSNES_ENTROPY (0 None, 1 Low, 2 High; default 1), BSNES_LEFT / BSNES_RIGHT (device ids, default 1 / 0),
// BSNES_HOTFIXES / BSNES_FAST_PPU / BSNES_FAST_DSP / BSNES_FAST_COPROC (default 1), BSNES_REGION (0 auto).
// The waterbox's clock() is 1495889068 s (clock_gettime fixed in waterboxhost): run with --clock 1495889068000000.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <unistd.h>
#include "target-bsnescore/callbacks.h"  // BizHawk 2.9.1: waterbox/bsnescore/bsnes
extern "C" {
void *alloc_invisible(size_t n) { return calloc(1, n); }
void *alloc_sealed(size_t n) { return calloc(1, n); }
void *alloc_plain(size_t n) { return calloc(1, n); }
void _debug_puts(const char *s) { fputs(s, stderr); }
}
struct SnesInitData { int entropy; unsigned left_port, right_port; bool hotfixes, fast_ppu, fast_dsp, fast_coprocessors; int region_override; };
struct LayerEnables { bool b[12]; };
extern "C" {
void snes_set_callbacks(SnesCallbacks *);
void snes_init(SnesInitData *);
void snes_reset(void);
void snes_power(void);
bool snes_run(bool);
void snes_load_cartridge_normal(const uint8_t *, int);
void snes_set_layer_enables(LayerEnables *);
void snes_set_ppu_sprite_limit_enabled(bool);
void snes_set_overscan_enabled(bool);
void snes_set_cursor_enabled(bool);
void snes_set_audio_enabled(bool);
void snes_set_video_enabled(bool);
void snes_set_trace_enabled(bool);
void snes_set_hooks_enabled(bool, bool, bool);
void *snes_get_memory_region(int id, int *size, int *word_size);
short *snes_get_audiobuffer_and_size(int &out_size);
}
#define RETRO_API extern "C" __attribute__((visibility("default")))
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_system_info { const char *library_name, *library_version, *valid_extensions; bool need_fullpath, block_extract; };
struct retro_game_geometry { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; };
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info { retro_game_geometry geometry; retro_system_timing timing; };
typedef bool (*env_t)(unsigned, void *);
typedef void (*video_t)(const void *, unsigned, unsigned, size_t);
typedef void (*ipoll_t)(void);
typedef int16_t (*istate_t)(unsigned, unsigned, unsigned, unsigned);
static env_t env; static video_t video; static ipoll_t ipoll; static istate_t istate;
RETRO_API void retro_set_environment(env_t e) { env = e; }
RETRO_API void retro_set_video_refresh(video_t v) { video = v; }
RETRO_API void retro_set_audio_sample(void (*)(int16_t, int16_t)) {}
RETRO_API void retro_set_audio_sample_batch(size_t (*)(const int16_t *, size_t)) {}
RETRO_API void retro_set_input_poll(ipoll_t p) { ipoll = p; }
RETRO_API void retro_set_input_state(istate_t s) { istate = s; }
RETRO_API unsigned retro_api_version(void) { return 1; }
RETRO_API void retro_get_system_info(retro_system_info *i) {
  memset(i, 0, sizeof(*i)); i->library_name = "bizhawk-bsnescore"; i->library_version = "v115+ (BizHawk 2.9.1)"; i->valid_extensions = "sfc|smc";
}
RETRO_API void retro_get_system_av_info(retro_system_av_info *i) {
  memset(i, 0, sizeof(*i)); i->geometry.base_width = 256; i->geometry.base_height = 224; i->geometry.max_width = 512;
  i->geometry.max_height = 480; i->timing.fps = 60.0988; i->timing.sample_rate = 44100;
}
static void VideoCb(const uint16_t *data, int w, int h, int pitch) { if (video) video(data, w, h, pitch * 2); }
// bsnes v115 gamepad ids: Up Down Left Right B A Y X L R Select Start -> libretro joypad ids
static const unsigned kMap[12] = { 4, 5, 6, 7, 0, 8, 1, 9, 10, 11, 2, 3 };
static int16_t InputCb(int port, int index, int id) {
  if (!istate || id < 0 || id >= 12) return 0;
  return istate(port, 1, index, kMap[id]);
}
static void LatchCb(void) {}
static void NoLagCb(bool) {}
static char empty[1];
static char *PathCb(int, const char *, bool) { return empty; }
static void TraceCb(const char *, const char *) {}
static void ReadHookCb(uint32_t) {}
static void WriteHookCb(uint32_t, uint8_t) {}
static void ExecHookCb(uint32_t) {}
static int64_t TimeCb(void) { return 1262304000; }  // InitialTime 2010-01-01 (deterministic movie playback)
static void MsuOpen(uint16_t) {}
static void MsuSeek(long, bool) {}
static uint8_t MsuRead(void) { return 0; }
static bool MsuEnd(void) { return true; }
static int EnvInt(const char *k, int d) { const char *v = getenv(k); return v && *v ? atoi(v) : d; }
static void QuickExit(void) { fflush(NULL); _exit(0); }
RETRO_API void retro_init(void) { atexit(QuickExit); }
RETRO_API void retro_deinit(void) {}
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
static SnesCallbacks cbs;
RETRO_API bool retro_load_game(const retro_game_info *gi) {
  cbs = SnesCallbacks{ VideoCb, InputCb, LatchCb, NoLagCb, PathCb, TraceCb, ReadHookCb, WriteHookCb, ExecHookCb, TimeCb, MsuOpen, MsuSeek, MsuRead, MsuEnd };
  snes_set_callbacks(&cbs);
  SnesInitData d;
  d.entropy = EnvInt("BSNES_ENTROPY", 1);
  d.left_port = EnvInt("BSNES_LEFT", 1);
  d.right_port = EnvInt("BSNES_RIGHT", 0);
  d.hotfixes = EnvInt("BSNES_HOTFIXES", 1);
  d.fast_ppu = EnvInt("BSNES_FAST_PPU", 1);
  d.fast_dsp = EnvInt("BSNES_FAST_DSP", 1);
  d.fast_coprocessors = EnvInt("BSNES_FAST_COPROC", 1);
  d.region_override = EnvInt("BSNES_REGION", 0);
  snes_init(&d);
  snes_set_callbacks(&cbs);
  snes_load_cartridge_normal((const uint8_t *)gi->data, (int)gi->size);
  LayerEnables le; for (bool &b : le.b) b = true;
  snes_set_layer_enables(&le);
  snes_set_ppu_sprite_limit_enabled(true);
  snes_set_overscan_enabled(false);
  snes_set_cursor_enabled(false);
  return true;
}
RETRO_API void retro_unload_game(void) {}
RETRO_API void retro_reset(void) { snes_reset(); }
RETRO_API void retro_run(void) {
  if (ipoll) ipoll();
  snes_set_hooks_enabled(false, false, false);
  snes_set_trace_enabled(false);
  snes_set_video_enabled(true);
  snes_set_audio_enabled(true);
  snes_run(false);
  int n; snes_get_audiobuffer_and_size(n);
}
static void *Mem(unsigned id, int *size) {
  int ws; *size = 0;
  if (id == 2) return snes_get_memory_region(8, size, &ws);   // WRAM
  if (id == 0) return snes_get_memory_region(0, size, &ws);   // cartridge RAM
  return nullptr;
}
RETRO_API void *retro_get_memory_data(unsigned id) { int s; return Mem(id, &s); }
RETRO_API size_t retro_get_memory_size(unsigned id) { int s; Mem(id, &s); return s; }
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *, size_t) { return false; }
RETRO_API bool retro_unserialize(const void *, size_t) { return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned, bool, const char *) {}
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info *, size_t) { return false; }
RETRO_API unsigned retro_get_region(void) { return 0; }
