// libretro shim around BizHawk's libsnes (bsnes v087 fork, waterbox/libsnes), replacing
// libsnes_pwrap.cpp. Mirrors LibsnesCore: CMD_init (config.random from BIZ_RANDOM, default 1;
// randomSeed() is 0 in BizHawk's libsnes.cpp), ports connected (BIZ_PORT1/BIZ_PORT2 device ids,
// default joypad), load_cartridge_normal (+power), then CMD_power, CMD_Run per frame.
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "libsnes.hpp"
#include <snes/snes.hpp>
#include <new>

extern "C" {
void *alloc_invisible(size_t n) { return calloc(1, n); }
void *alloc_sealed(size_t n) { return calloc(1, n); }
void *alloc_plain(size_t n) { return calloc(1, n); }
void _debug_puts(const char *s) { fputs(s, stderr); }
}
// waterbox heaps start zeroed: zero every new'd object too
void *operator new(size_t n) { void *p = calloc(1, n ? n : 1); if (!p) abort(); return p; }
void *operator new[](size_t n) { void *p = calloc(1, n ? n : 1); if (!p) abort(); return p; }
void operator delete(void *p) noexcept { free(p); }
void operator delete[](void *p) noexcept { free(p); }
void operator delete(void *p, size_t) noexcept { free(p); }
void operator delete[](void *p, size_t) noexcept { free(p); }

static void *SharedAlloc(const char *, size_t amt) { return calloc(1, amt); }
static void SharedFree(void *p) { free(p); }
void pwrap_init() { snes_set_allocSharedMemory(SharedAlloc); snes_set_freeSharedMemory(SharedFree); }

// pwrap's debug hooks (HOOKS) are referenced by libsnes.cpp only through pwrap; none needed.

#define RETRO_API extern "C" __attribute__((visibility("default")))
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_system_info { const char *library_name, *library_version, *valid_extensions; bool need_fullpath, block_extract; };
struct retro_game_geometry { unsigned base_width, base_height, max_width, max_height; float aspect_ratio; };
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info { retro_game_geometry geometry; retro_system_timing timing; };
typedef bool (*env_t)(unsigned, void *);
typedef void (*video_t)(const void *, unsigned, unsigned, size_t);
typedef void (*asample_t)(int16_t, int16_t);
typedef size_t (*abatch_t)(const int16_t *, size_t);
typedef void (*ipoll_t)(void);
typedef int16_t (*istate_t)(unsigned, unsigned, unsigned, unsigned);
static env_t env; static video_t video; static asample_t asample; static ipoll_t ipoll; static istate_t istate;
static uint32_t *lut;

RETRO_API void retro_set_environment(env_t e) { env = e; }
RETRO_API void retro_set_video_refresh(video_t v) { video = v; }
RETRO_API void retro_set_audio_sample(asample_t a) { asample = a; }
RETRO_API void retro_set_audio_sample_batch(abatch_t) {}
RETRO_API void retro_set_input_poll(ipoll_t p) { ipoll = p; }
RETRO_API void retro_set_input_state(istate_t s) { istate = s; }
RETRO_API unsigned retro_api_version(void) { return 1; }
RETRO_API void retro_get_system_info(retro_system_info *i) {
  memset(i, 0, sizeof(*i)); i->library_name = "bizhawk-libsnes"; i->library_version = "v087-compat"; i->valid_extensions = "sfc|smc";
}
RETRO_API void retro_get_system_av_info(retro_system_av_info *i) {
  memset(i, 0, sizeof(*i)); i->geometry.base_width = 256; i->geometry.base_height = 224; i->geometry.max_width = 512;
  i->geometry.max_height = 480; i->timing.fps = 60.0988; i->timing.sample_rate = 32040;
}
static void VideoCb(const uint32_t *data, unsigned w, unsigned h) {
  // data: lut'ed XRGB8888, pitch 1024 >> interlace pixels (libsnes.cpp's buffer)
  unsigned pitch = (h > 240 ? 512 : 1024) * 4;
  if (video) video(data, w, h, pitch);
}
static void AudioCb(uint16_t l, uint16_t r) { if (asample) asample((int16_t)l, (int16_t)r); }
static void PollCb(void) {}
static int16_t StateCb(unsigned port, unsigned device, unsigned index, unsigned id) {
  if (!istate) return 0;
  if (device == SNES_DEVICE_JOYPAD) return istate(port, 1, index, id);
  return 0;
}
static void NotifyCb(int) {}
static const char *PathCb(int, const char *) { return ""; }

#include <unistd.h>
static void QuickExit(void) { fflush(NULL); _exit(0); }  // bsnes v087 globals abort() when destroyed
RETRO_API void retro_init(void) { atexit(QuickExit); }
RETRO_API void retro_deinit(void) {}
RETRO_API void retro_set_controller_port_device(unsigned, unsigned) {}
static int EnvInt(const char *k, int d) { const char *v = getenv(k); return v && *v ? atoi(v) : d; }

RETRO_API bool retro_load_game(const retro_game_info *gi) {
  int fmt = 1;  // XRGB8888
  if (env) env(10, &fmt);
  // CMD_init
  SNES::config.random = EnvInt("BIZ_RANDOM", 1) != 0;
  snes_init();
  SNES::input.connect(SNES::Controller::Port1, (SNES::Input::Device)EnvInt("BIZ_PORT1", SNES_DEVICE_JOYPAD));
  SNES::input.connect(SNES::Controller::Port2, (SNES::Input::Device)EnvInt("BIZ_PORT2", SNES_DEVICE_JOYPAD));
  snes_set_path_request(PathCb);
  // LoadCurrent
  if (!snes_load_cartridge_normal(nullptr, (const uint8_t *)gi->data, (unsigned)gi->size)) return false;
  if (EnvInt("BIZ_POWER_AFTER_LOAD", 1)) snes_power();  // LibsnesCore: Api.CMD_power() after LoadCurrent
  snes_set_path_request(nullptr);
  snes_set_video_refresh(VideoCb);
  snes_set_input_poll(PollCb);
  snes_set_input_state(StateCb);
  snes_set_input_notify(NotifyCb);
  snes_set_audio_sample(AudioCb);
  // palette: BizHawk's BizHawk colour type is close enough for pictures (sync doesn't use it)
  if (!lut) lut = (uint32_t *)malloc(16 * 32768 * 4);
  for (int l = 0; l < 16; l++)
    for (int c = 0; c < 32768; c++) {
      int r = c & 31, g = c >> 5 & 31, b = c >> 10 & 31;
      double s = l / 15.0;
      int R = (int)((r << 3 | r >> 2) * s), G = (int)((g << 3 | g >> 2) * s), B = (int)((b << 3 | b >> 2) * s);
      lut[l << 15 | c] = R << 16 | G << 8 | B;
    }
  snes_set_color_lut(lut);
  return true;
}
RETRO_API void retro_unload_game(void) { snes_unload_cartridge(); }
RETRO_API void retro_reset(void) { snes_reset(); }
RETRO_API void retro_run(void) {
  if (ipoll) ipoll();
  for (;;) {  // pwrap's CMD_Run
    SNES::scheduler.sync = SNES::Scheduler::SynchronizeMode::None;
    SNES::scheduler.clearExitReason();
    SNES::scheduler.enter();
    if (SNES::scheduler.exit_reason() == SNES::Scheduler::ExitReason::FrameEvent) {
      SNES::video.update();
      break;
    }
    if (SNES::scheduler.exit_reason() == SNES::Scheduler::ExitReason::DebuggerEvent) break;
  }
}
RETRO_API void *retro_get_memory_data(unsigned id) {
  if (id == 2) return snes_get_memory_data(SNES_MEMORY_WRAM);
  if (id == 0) return snes_get_memory_data(SNES_MEMORY_CARTRIDGE_RAM);
  return nullptr;
}
RETRO_API size_t retro_get_memory_size(unsigned id) {
  if (id == 2) return snes_get_memory_size(SNES_MEMORY_WRAM);
  if (id == 0) return snes_get_memory_size(SNES_MEMORY_CARTRIDGE_RAM);
  return 0;
}
RETRO_API size_t retro_serialize_size(void) { return 0; }
RETRO_API bool retro_serialize(void *, size_t) { return false; }
RETRO_API bool retro_unserialize(const void *, size_t) { return false; }
RETRO_API void retro_cheat_reset(void) {}
RETRO_API void retro_cheat_set(unsigned, bool, const char *) {}
RETRO_API bool retro_load_game_special(unsigned, const retro_game_info *, size_t) { return false; }
RETRO_API unsigned retro_get_region(void) { return 0; }
