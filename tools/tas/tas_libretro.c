// Plays a TAS movie's input on a SNES libretro core (snes9x, bsnes), headless: the
// reference side of tools/tas/verify.py (the hack survey notes, "TAS verified").
//
// Build:  cc -O2 -o tas_libretro tools/tas/tas_libretro.c -ldl   (verify.py does it)
// Usage:  tas_libretro --core CORE.so --game ROM --input FILE [--frames N] [-o key=value]...
//                      [--trace ADDR,...] [--ram-hash A-B,...] [--dump-ram F:FILE]...
//                      [--shot F,...] [--out DIR] [--time T] [--clock C] [--env K=V]... [--verbose 1]
//
// Any SNES libretro core (--core: its path; tools/tas/tases.json names one per movie). A
// copier header (512 bytes) is stripped before the core sees the ROM. -o sets a core option
// (--verbose 1 lists them, and the environment calls the runner doesn't answer).
//
// --input FILE: one line per movie frame (tools/tas/movie.py --dump): "P1 P2 [r|p]", P1/P2
//   hex masks in the runner's bit order (bit 0 B, Y, Select, Start, Up, Down, Left, Right, A,
//   X, L, bit 11 R; the same order as libretro's RETRO_DEVICE_ID_JOYPAD), "r": a soft reset
//   before this frame (retro_reset), "p": a power cycle (the game loaded again). With 8 pads
//   ("P1 .. P8": pads 1-4 on port 1, 5-8 on port 2) and --multitap 1,2: multitaps in those
//   ports (bsnes v085's libretro convention: port 1's tap asks port 0 with index 0-3, port
//   2's tap asks ports 1-4).
// Per frame, one line: "[f] FRAME POLLED TRACE..." — POLLED is 1 if the core asked for the
//   joypad during that frame (bsnes cores ask in the auto-joypad read, so 0 is a frame with
//   auto-joypad off; snes9x asks once per frame whatever the game does), then the --trace
//   bytes at the frame's end, then (--ram-hash) " r" + a hash of WRAM without those ranges,
//   then (polled) " p" + the --trace bytes at the first pad read.
// --shot F,...: the picture after those frames as DIR/frame_F.ppm.
#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

enum {
  ENV_GET_CAN_DUPE = 3, ENV_SET_MESSAGE = 6, ENV_SHUTDOWN = 7, ENV_GET_SYSTEM_DIRECTORY = 9,
  ENV_SET_PIXEL_FORMAT = 10, ENV_SET_HW_RENDER = 14, ENV_GET_VARIABLE = 15, ENV_SET_VARIABLES = 16,
  ENV_GET_VARIABLE_UPDATE = 17, ENV_GET_LOG_INTERFACE = 27, ENV_GET_SAVE_DIRECTORY = 31,
  ENV_SET_SYSTEM_AV_INFO = 32, ENV_SET_GEOMETRY = 37, ENV_GET_CORE_OPTIONS_VERSION = 52,
  ENV_GET_PREFERRED_HW_RENDER = 56,
};
enum { PIXFMT_0RGB1555 = 0, PIXFMT_XRGB8888 = 1, PIXFMT_RGB565 = 2 };
#define DEVICE_JOYPAD 1
#define RETRO_MEMORY_SYSTEM_RAM 2
struct retro_variable { const char *key; const char *value; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_system_info { const char *library_name, *library_version, *valid_extensions; bool need_fullpath, block_extract; };
struct retro_system_av_info { unsigned w, h, mw, mh; float aspect; double fps, rate; };
struct retro_log_callback { void (*log)(int, const char *, ...); };

static struct { char key[96]; char value[128]; } g_opts[64];
static int g_nopts;
static const char *g_out_dir = ".";
static int g_pixfmt = PIXFMT_0RGB1555;
static uint16_t g_pad[8];  // pads 1-4: port 1 (its multitap), 5-8: port 2
static bool g_tap[2];
static bool g_polled;
// The traced bytes at the frame's first pad read ("p ..." on the frame's line): a bsnes core
// reads the pads in the auto-joypad read at the start of v-blank, as the NMI begins, so this
// is the game's state before that NMI (its $10 says whether the NMI is a lag one).
static uint8_t *g_ram;
static size_t g_ram_size;
static unsigned g_trace[64];
static int g_ntrace;
static uint8_t g_poll_trace[64];
static int g_frame;
static int g_shots[256], g_nshots;
static bool g_verbose;

// The cores' clocks, fixed: bsnes seeds its power-on randomness with time(0) (v085-v094) or
// clock() (v115), and lsnes / BizHawk hand it the movie's own start time, so a movie's
// power-on state is the same on every run. Built with -rdynamic, these replace libc's for a
// dlopen'ed core. --time / --clock set them (lsnes: the movie's starttime.second).
static long long g_time = 1000000000, g_clock = 0;
time_t time(time_t *t) {
  if (t) *t = (time_t)g_time;
  return (time_t)g_time;
}
clock_t clock(void) { return (clock_t)g_clock; }

static void Die(const char *s) { fprintf(stderr, "tas_libretro: %s\n", s); exit(1); }

static const char *GetOpt(const char *key) {
  for (int i = 0; i < g_nopts; i++)
    if (!strcmp(g_opts[i].key, key)) return g_opts[i].value;
  return NULL;
}
static void SetOpt(const char *key, const char *value, bool overwrite) {
  for (int i = 0; i < g_nopts; i++)
    if (!strcmp(g_opts[i].key, key)) {
      if (overwrite) snprintf(g_opts[i].value, sizeof(g_opts[i].value), "%s", value);
      return;
    }
  if (g_nopts == 64) return;
  snprintf(g_opts[g_nopts].key, sizeof(g_opts[0].key), "%s", key);
  snprintf(g_opts[g_nopts].value, sizeof(g_opts[0].value), "%s", value);
  g_nopts++;
}

static void LogPrintf(int level, const char *fmt, ...) {
  if (level < 2) return;
  va_list va;
  va_start(va, fmt);
  fprintf(stderr, "[core] ");
  vfprintf(stderr, fmt, va);
  va_end(va);
}

static bool Environment(unsigned cmd, void *data) {
  switch (cmd & 0xffff) {
  case ENV_GET_CAN_DUPE: *(bool *)data = true; return true;
  case ENV_SET_MESSAGE: return true;
  case ENV_SHUTDOWN: return true;
  case ENV_GET_SYSTEM_DIRECTORY: case ENV_GET_SAVE_DIRECTORY: *(const char **)data = g_out_dir; return true;
  case ENV_SET_PIXEL_FORMAT: g_pixfmt = *(const int *)data; return true;
  case ENV_SET_HW_RENDER: case ENV_GET_PREFERRED_HW_RENDER: case ENV_GET_CORE_OPTIONS_VERSION: return false;
  case ENV_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log = LogPrintf; return true;
  case ENV_SET_VARIABLES:
    for (const struct retro_variable *v = data; v->key; v++) {
      const char *semi = strchr(v->value, ';');
      const char *vals = semi ? semi + 1 : v->value;
      while (*vals == ' ') vals++;
      char def[128];
      snprintf(def, sizeof(def), "%.*s", (int)strcspn(vals, "|"), vals);
      SetOpt(v->key, def, false);
    }
    return true;
  case ENV_GET_VARIABLE: {
    struct retro_variable *v = data;
    v->value = GetOpt(v->key);
    return v->value != NULL;
  }
  case ENV_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
  case ENV_SET_SYSTEM_AV_INFO: case ENV_SET_GEOMETRY: return true;
  default:
    if (g_verbose) fprintf(stderr, "[env] unhandled %u\n", cmd);
    return false;
  }
}

static void VideoRefresh(const void *data, unsigned w, unsigned h, size_t pitch) {
  bool want = false;
  for (int i = 0; i < g_nshots; i++)
    if (g_shots[i] == g_frame) want = true;
  if (!want || !data) return;
  char path[1024];
  snprintf(path, sizeof(path), "%s/frame_%05d.ppm", g_out_dir, g_frame);
  FILE *f = fopen(path, "wb");
  if (!f) Die("can't write a shot");
  fprintf(f, "P6\n%u %u\n255\n", w, h);
  for (unsigned y = 0; y < h; y++) {
    const uint8_t *row = (const uint8_t *)data + y * pitch;
    for (unsigned x = 0; x < w; x++) {
      uint8_t o[3];
      if (g_pixfmt == PIXFMT_XRGB8888) {
        uint32_t v = ((const uint32_t *)row)[x];
        o[0] = v >> 16, o[1] = v >> 8, o[2] = v;
      } else {
        uint16_t v = ((const uint16_t *)row)[x];
        if (g_pixfmt == PIXFMT_RGB565)
          o[0] = (v >> 11) << 3, o[1] = ((v >> 5) & 63) << 2, o[2] = (v & 31) << 3;
        else
          o[0] = ((v >> 10) & 31) << 3, o[1] = ((v >> 5) & 31) << 3, o[2] = (v & 31) << 3;
      }
      fwrite(o, 1, 3, f);
    }
  }
  fclose(f);
}
static void AudioSample(int16_t l, int16_t r) { (void)l, (void)r; }
static size_t AudioBatch(const int16_t *d, size_t n) { (void)d; return n; }
static void InputPoll(void) {}
static int16_t InputState(unsigned port, unsigned device, unsigned index, unsigned id) {
  (void)index;
  if ((device & 0xff) != DEVICE_JOYPAD) return 0;
  int pad;
  if (port == 0) pad = g_tap[0] ? (int)(index & 3) : 0;
  else if (g_tap[1] && port <= 4) pad = 4 + (int)port - 1;
  else if (port == 1) pad = 4;
  else return 0;
  if (!g_polled && g_ram)
    for (int i = 0; i < g_ntrace; i++) g_poll_trace[i] = g_trace[i] < g_ram_size ? g_ram[g_trace[i]] : 0;
  g_polled = true;
  if (id == 256)  // RETRO_DEVICE_ID_JOYPAD_MASK
    return (int16_t)g_pad[pad];
  return id < 16 ? (g_pad[pad] >> id) & 1 : 0;
}

#define LOAD(sym) \
  sym = dlsym(core, #sym); \
  if (!sym) Die("core lacks " #sym);

int main(int argc, char **argv) {
  const char *core_path = NULL, *game_path = NULL, *input_path = NULL;
  int frames = -1;
  unsigned *trace = g_trace;
  int ntrace = 0;
  unsigned skip[64][2];
  int nskip = 0;
  bool ram_hash = false;
  struct { int frame; char path[512]; } dumps[16];
  int ndumps = 0;
  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!v) Die("missing value");
    i++;
    if (!strcmp(a, "--core")) core_path = v;
    else if (!strcmp(a, "--game")) game_path = v;
    else if (!strcmp(a, "--input")) input_path = v;
    else if (!strcmp(a, "--frames")) frames = atoi(v);
    else if (!strcmp(a, "--out")) g_out_dir = v;
    else if (!strcmp(a, "--verbose")) g_verbose = atoi(v);
    else if (!strcmp(a, "--time")) g_time = atoll(v);
    else if (!strcmp(a, "--clock")) g_clock = atoll(v);
    else if (!strcmp(a, "--multitap")) g_tap[0] = strchr(v, '1') != NULL, g_tap[1] = strchr(v, '2') != NULL;
    else if (!strcmp(a, "--env")) {  // KEY=VALUE for the core (a local build's switches, e.g. BSNES_ALT_POLL_TIMINGS=1)
      char key[96];
      const char *eq = strchr(v, '=');
      if (!eq || eq - v >= (int)sizeof(key)) Die("bad --env");
      snprintf(key, sizeof(key), "%.*s", (int)(eq - v), v);
      setenv(key, eq + 1, 1);
    }
    else if (!strcmp(a, "--trace")) {
      for (const char *p = v; *p && ntrace < 64;) {
        trace[ntrace++] = (unsigned)strtoul(p, NULL, 16);
        p += strcspn(p, ",");
        if (*p == ',') p++;
      }
    } else if (!strcmp(a, "--ram-hash")) {
      ram_hash = true;
      for (const char *q = v; *q && nskip < 64;) {
        char *e;
        unsigned lo = strtoul(q, &e, 16), hi = *e == '-' ? strtoul(e + 1, &e, 16) : lo + 1;
        if (hi > lo) skip[nskip][0] = lo, skip[nskip++][1] = hi;
        q = *e == ',' ? e + 1 : e + strlen(e);
        if (e == q && *e != ',') break;
      }
    } else if (!strcmp(a, "--dump-ram")) {
      if (ndumps < 16 && sscanf(v, "%d:%511s", &dumps[ndumps].frame, dumps[ndumps].path) == 2) ndumps++;
    } else if (!strcmp(a, "--shot")) {
      for (const char *p = v; *p && g_nshots < 256;) {
        g_shots[g_nshots++] = atoi(p);
        p += strcspn(p, ",");
        if (*p == ',') p++;
      }
    } else if (!strcmp(a, "-o")) {
      char key[96], val[128];
      if (sscanf(v, "%95[^=]=%127[^\n]", key, val) != 2) Die("bad -o");
      SetOpt(key, val, true);
    } else Die("bad argument");
  }
  if (!core_path || !game_path || !input_path) Die("usage: --core CORE --game ROM --input FILE");

  // The input.
  FILE *inf = fopen(input_path, "r");
  if (!inf) Die("can't read the input");
  int cap = 1 << 16, n = 0;
  typedef struct { uint16_t pad[8]; char flag; } Frame;
  Frame *in = malloc(cap * sizeof(Frame));
  char line[256];
  while (fgets(line, sizeof(line), inf)) {
    unsigned v[8];
    int np = 0;
    Frame fr = { { 0 }, 0 };
    for (char *t = strtok(line, " \t\r\n"); t; t = strtok(NULL, " \t\r\n")) {
      if (*t == 'r' || *t == 'p') fr.flag = *t;
      else if (np < 8) v[np++] = (unsigned)strtoul(t, NULL, 16);
    }
    if (np < 2) continue;
    if (np == 8) for (int i = 0; i < 8; i++) fr.pad[i] = v[i] & 0xffff;  // 16-button pads (lsnes gamepad16)
    else fr.pad[0] = v[0] & 0xfff, fr.pad[4] = v[1] & 0xfff;
    if (n == cap) in = realloc(in, (cap *= 2) * sizeof(Frame));
    in[n++] = fr;
  }
  fclose(inf);
  if (frames < 0 || frames > n) frames = n;

  void *core = dlopen(core_path, RTLD_NOW | RTLD_LOCAL);
  if (!core) Die(dlerror());
  void (*retro_set_environment)(bool (*)(unsigned, void *));
  void (*retro_set_video_refresh)(void (*)(const void *, unsigned, unsigned, size_t));
  void (*retro_set_audio_sample)(void (*)(int16_t, int16_t));
  void (*retro_set_audio_sample_batch)(size_t (*)(const int16_t *, size_t));
  void (*retro_set_input_poll)(void (*)(void));
  void (*retro_set_input_state)(int16_t (*)(unsigned, unsigned, unsigned, unsigned));
  void (*retro_init)(void);
  void (*retro_get_system_info)(struct retro_system_info *);
  void (*retro_set_controller_port_device)(unsigned, unsigned);
  bool (*retro_load_game)(const struct retro_game_info *);
  void (*retro_unload_game)(void);
  void (*retro_run)(void);
  void (*retro_reset)(void);
  void *(*retro_get_memory_data)(unsigned);
  size_t (*retro_get_memory_size)(unsigned);
  LOAD(retro_set_environment); LOAD(retro_set_video_refresh); LOAD(retro_set_audio_sample);
  LOAD(retro_set_audio_sample_batch); LOAD(retro_set_input_poll); LOAD(retro_set_input_state);
  LOAD(retro_init); LOAD(retro_get_system_info); LOAD(retro_set_controller_port_device);
  LOAD(retro_load_game); LOAD(retro_unload_game); LOAD(retro_run); LOAD(retro_reset);
  LOAD(retro_get_memory_data); LOAD(retro_get_memory_size);
  retro_set_environment(Environment);
  retro_set_video_refresh(VideoRefresh);
  retro_set_audio_sample(AudioSample);
  retro_set_audio_sample_batch(AudioBatch);
  retro_set_input_poll(InputPoll);
  retro_set_input_state(InputState);
  retro_init();
  struct retro_system_info si = { 0 };
  retro_get_system_info(&si);
  printf("[core] %s %s\n", si.library_name, si.library_version);
  if (g_verbose)
    for (int i = 0; i < g_nopts; i++) fprintf(stderr, "[opt] %s=%s\n", g_opts[i].key, g_opts[i].value);

  FILE *gf = fopen(game_path, "rb");
  if (!gf) Die("can't read the ROM");
  fseek(gf, 0, SEEK_END);
  long size = ftell(gf);
  fseek(gf, 0, SEEK_SET);
  void *data = malloc(size);
  if (fread(data, 1, size, gf) != (size_t)size) Die("read error");
  fclose(gf);
  if ((size & 0x7fff) == 0x200) {  // a copier header: not every core strips it (bsnes v085 doesn't)
    size -= 0x200;
    memmove(data, (uint8_t *)data + 0x200, size);
  }
  struct retro_game_info gi = { .path = game_path, .data = data, .size = (size_t)size };
  if (!retro_load_game(&gi)) Die("retro_load_game failed");
  retro_set_controller_port_device(0, g_tap[0] ? 0x101 : DEVICE_JOYPAD);  // 0x101: RETRO_DEVICE_SUBCLASS(JOYPAD, 0), a multitap
  retro_set_controller_port_device(1, g_tap[1] ? 0x101 : DEVICE_JOYPAD);
  uint8_t *ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
  size_t ram_size = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
  if (!ram || ram_size < 0x20000) Die("core has no 128 KiB system RAM");

  static uint8_t masked[0x20000];
  for (g_frame = 0; g_frame < frames; g_frame++) {
    const Frame *fr = &in[g_frame];
    if (fr->flag == 'p') {
      retro_unload_game();
      if (!retro_load_game(&gi)) Die("retro_load_game failed (power)");
      ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    } else if (fr->flag == 'r') {
      retro_reset();
    }
    memcpy(g_pad, fr->pad, sizeof(g_pad));
    g_ram = ram, g_ram_size = ram_size, g_ntrace = ntrace;
    g_polled = false;
    retro_run();
    printf("[f] %d %d", g_frame, g_polled);
    for (int i = 0; i < ntrace; i++)
      printf(" %02x", trace[i] < ram_size ? ram[trace[i]] : 0);
    if (ram_hash) {
      memcpy(masked, ram, 0x20000);
      for (int i = 0; i < nskip; i++)
        memset(masked + skip[i][0], 0, (skip[i][1] > 0x20000 ? 0x20000 : skip[i][1]) - skip[i][0]);
      uint64_t h = 1469598103934665603ull;
      for (int i = 0; i < 0x20000; i++) h = (h ^ masked[i]) * 1099511628211ull;
      printf(" r%016llx", (unsigned long long)h);
    }
    if (g_polled) {
      printf(" p");
      for (int i = 0; i < ntrace; i++) printf(" %02x", g_poll_trace[i]);
    }
    putchar('\n');
    for (int i = 0; i < ndumps; i++)
      if (dumps[i].frame == g_frame) {
        FILE *f = fopen(dumps[i].path, "wb");
        if (!f || fwrite(ram, 1, 0x20000, f) != 0x20000) Die("can't write a RAM dump");
        fclose(f);
      }
  }
  printf("[done] %d frames\n", g_frame);
  return 0;
}
