// Headless libretro frontend for automated testing of the 3DS build in Azahar.
//
// Loads the Azahar libretro core, runs a .3dsx for a fixed number of frames with
// scripted button presses, saves screenshots as PNG, and reports audio levels.
// No window, no GPU: the core is told there's no hardware renderer, so it uses its
// software renderer.
//
// Build:  cc -O2 -o retro_harness retro_harness.c -ldl
// Usage:  see tools/emu-test.sh, or run with no arguments for help.
#include <signal.h>
#include <dlfcn.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// ---- The parts of libretro.h we need ----------------------------------------
#define RETRO_ENVIRONMENT_EXPERIMENTAL 0x10000
enum {
  ENV_GET_CAN_DUPE = 3,
  ENV_SET_MESSAGE = 6,
  ENV_SHUTDOWN = 7,
  ENV_GET_SYSTEM_DIRECTORY = 9,
  ENV_SET_PIXEL_FORMAT = 10,
  ENV_SET_HW_RENDER = 14,
  ENV_GET_VARIABLE = 15,
  ENV_SET_VARIABLES = 16,
  ENV_GET_VARIABLE_UPDATE = 17,
  ENV_GET_LOG_INTERFACE = 27,
  ENV_GET_SAVE_DIRECTORY = 31,
  ENV_SET_SYSTEM_AV_INFO = 32,
  ENV_SET_GEOMETRY = 37,
  ENV_GET_CORE_OPTIONS_VERSION = 52,
  ENV_GET_PREFERRED_HW_RENDER = 56,
};
enum { PIXFMT_0RGB1555 = 0, PIXFMT_XRGB8888 = 1, PIXFMT_RGB565 = 2 };
enum { DEVICE_JOYPAD = 1, DEVICE_ANALOG = 5, DEVICE_POINTER = 6 };

struct retro_variable { const char *key; const char *value; };
struct retro_game_info { const char *path; const void *data; size_t size; const char *meta; };
struct retro_system_info {
  const char *library_name, *library_version, *valid_extensions;
  bool need_fullpath, block_extract;
};
struct retro_game_geometry {
  unsigned base_width, base_height, max_width, max_height;
  float aspect_ratio;
};
struct retro_system_timing { double fps, sample_rate; };
struct retro_system_av_info { struct retro_game_geometry geometry; struct retro_system_timing timing; };
typedef void (*retro_log_printf_t)(int level, const char *fmt, ...);
struct retro_log_callback { retro_log_printf_t log; };

typedef bool (*env_cb_t)(unsigned cmd, void *data);
typedef void (*video_cb_t)(const void *data, unsigned w, unsigned h, size_t pitch);
typedef void (*audio_cb_t)(int16_t l, int16_t r);
typedef size_t (*audio_batch_cb_t)(const int16_t *data, size_t frames);
typedef void (*input_poll_cb_t)(void);
typedef int16_t (*input_state_cb_t)(unsigned port, unsigned device, unsigned index, unsigned id);

// ---- Options -----------------------------------------------------------------
#define MAX_OPTS 64
static struct { char key[96]; char value[128]; } g_opts[MAX_OPTS];
static int g_nopts;
static const char *g_system_dir = ".", *g_save_dir = ".", *g_out_dir = ".";
static bool g_verbose;

static const char *GetOpt(const char *key) {
  for (int i = 0; i < g_nopts; i++)
    if (!strcmp(g_opts[i].key, key))
      return g_opts[i].value;
  return NULL;
}

static void SetOpt(const char *key, const char *value, bool overwrite) {
  for (int i = 0; i < g_nopts; i++) {
    if (!strcmp(g_opts[i].key, key)) {
      if (overwrite)
        snprintf(g_opts[i].value, sizeof(g_opts[i].value), "%s", value);
      return;
    }
  }
  if (g_nopts == MAX_OPTS)
    return;
  snprintf(g_opts[g_nopts].key, sizeof(g_opts[0].key), "%s", key);
  snprintf(g_opts[g_nopts].value, sizeof(g_opts[0].value), "%s", value);
  g_nopts++;
}

// ---- Input script ------------------------------------------------------------
// --press NAME:FROM-TO   holds a button for frames FROM..TO (inclusive)
// --touch X,Y:FROM-TO    touches the 3DS bottom screen at pixel (X,Y)
#define MAX_PRESSES 256
static struct { int id; int from, to; int x, y; } g_presses[MAX_PRESSES];
static int g_npresses;
static int g_frame;

static int ButtonId(const char *name) {
  static const char *kNames[] = { "b", "y", "select", "start", "up", "down", "left", "right",
                                  "a", "x", "l", "r", "zl", "zr" };
  for (int i = 0; i < (int)(sizeof(kNames) / sizeof(kNames[0])); i++)
    if (!strcmp(name, kNames[i]))
      return i;
  return -1;
}

static int16_t InputState(unsigned port, unsigned device, unsigned index, unsigned id) {
  if (port != 0)
    return 0;
  if (device == DEVICE_JOYPAD) {
    for (int i = 0; i < g_npresses; i++)
      if (g_presses[i].id == (int)id && g_frame >= g_presses[i].from && g_frame <= g_presses[i].to)
        return 1;
  } else if (device == DEVICE_POINTER) {
    for (int i = 0; i < g_npresses; i++) {
      if (g_presses[i].id == -2 && g_frame >= g_presses[i].from && g_frame <= g_presses[i].to) {
        // Default layout: top screen 400x240 above bottom screen 320x240, centered.
        // Pointer coordinates span the whole output frame, -0x7fff..0x7fff.
        double fx = (40 + g_presses[i].x) / 400.0, fy = (240 + g_presses[i].y) / 480.0;
        if (id == 0) return (int16_t)(fx * 0xfffe - 0x7fff);
        if (id == 1) return (int16_t)(fy * 0xfffe - 0x7fff);
        if (id == 2) return 1;
      }
    }
  }
  return 0;
}

static void InputPoll(void) {}

// ---- RAM pokes and traces (SNES cores: system RAM = the 128 KiB WRAM) ---------
// --poke FRAME:ADDR=VAL   writes byte VAL to RAM offset ADDR before frame FRAME runs
// --trace ADDR,ADDR,...   prints those RAM bytes after every frame
// --dump-ram FRAME:FILE   writes all of RAM to FILE after frame FRAME
#define RETRO_MEMORY_SYSTEM_RAM 2
#define MAX_POKES 256
static struct { int frame; unsigned addr, val; } g_pokes[MAX_POKES];
static int g_npokes;
static unsigned g_trace[32];
static int g_ntrace;
#define MAX_RAM_DUMPS 16
static struct { int frame; char path[512]; } g_ram_dumps[MAX_RAM_DUMPS];
static int g_nram_dumps;

// ---- Video -----------------------------------------------------------------
static int g_pixfmt = PIXFMT_0RGB1555;
static int *g_shots, g_nshots;
static unsigned g_last_w, g_last_h;
// --video FILE: every frame (a dupe repeats the last one, so it stays in step with --wav)
// piped as raw RGB to ffmpeg, which writes FILE (.mkv, lossless FFV1: every ffmpeg has it;
// re-encode it for sharing, tools/emu-video.sh); opened on the first frame (its size).
static const char *g_video_path;
static FILE *g_video;
static unsigned g_video_w, g_video_h;
static uint8_t *g_video_last;
static double g_fps = 60;

static void VideoWrite(const uint8_t *rgb, unsigned w, unsigned h) {
  if (!g_video_path) return;
  if (!g_video) {
    if (!rgb) return;  // nothing to repeat yet
    char cmd[2048];
    snprintf(cmd, sizeof(cmd),
             "ffmpeg -loglevel error -y -f rawvideo -pix_fmt rgb24 -s %ux%u -r %.6f -i - "
             "-c:v ffv1 -level 3 -threads 4 '%s'",
             w, h, g_fps, g_video_path);
    signal(SIGPIPE, SIG_IGN);  // ffmpeg failed: no video, the run goes on
    g_video = popen(cmd, "w");
    if (!g_video) { fprintf(stderr, "cannot run ffmpeg for %s\n", g_video_path); g_video_path = NULL; return; }
    g_video_w = w, g_video_h = h;
    g_video_last = calloc((size_t)w * h, 3);
  }
  if (rgb && w == g_video_w && h == g_video_h)
    memcpy(g_video_last, rgb, (size_t)w * h * 3);
  size_t n = (size_t)g_video_w * g_video_h;
  if (fwrite(g_video_last, 3, n, g_video) != n) {
    fprintf(stderr, "video: ffmpeg stopped, no more frames for %s\n", g_video_path);
    pclose(g_video);
    g_video = NULL, g_video_path = NULL;
  }
}

static uint32_t Crc32(uint32_t crc, const uint8_t *p, size_t n) {
  static uint32_t table[256];
  if (!table[1])
    for (uint32_t i = 0; i < 256; i++) {
      uint32_t c = i;
      for (int k = 0; k < 8; k++) c = c & 1 ? 0xedb88320u ^ (c >> 1) : c >> 1;
      table[i] = c;
    }
  crc = ~crc;
  while (n--) crc = table[(crc ^ *p++) & 0xff] ^ (crc >> 8);
  return ~crc;
}

static void PutBE32(uint8_t *p, uint32_t v) {
  p[0] = v >> 24, p[1] = v >> 16, p[2] = v >> 8, p[3] = v;
}

static void WriteChunk(FILE *f, const char *type, const uint8_t *data, uint32_t len) {
  uint8_t hdr[8];
  PutBE32(hdr, len);
  memcpy(hdr + 4, type, 4);
  fwrite(hdr, 1, 8, f);
  if (len) fwrite(data, 1, len, f);
  uint32_t crc = Crc32(Crc32(0, (const uint8_t *)type, 4), data, len);
  PutBE32(hdr, crc);
  fwrite(hdr, 1, 4, f);
}

// PNG with uncompressed ("stored") deflate blocks: no zlib needed.
static void WritePng(const char *path, const uint8_t *rgb, unsigned w, unsigned h) {
  FILE *f = fopen(path, "wb");
  if (!f) { fprintf(stderr, "cannot write %s\n", path); return; }
  static const uint8_t kSig[8] = { 0x89, 'P', 'N', 'G', '\r', '\n', 0x1a, '\n' };
  fwrite(kSig, 1, 8, f);
  uint8_t ihdr[13];
  PutBE32(ihdr, w), PutBE32(ihdr + 4, h);
  ihdr[8] = 8, ihdr[9] = 2, ihdr[10] = 0, ihdr[11] = 0, ihdr[12] = 0;
  WriteChunk(f, "IHDR", ihdr, 13);

  size_t raw_len = (size_t)h * (1 + w * 3);
  uint8_t *raw = malloc(raw_len);
  for (unsigned y = 0; y < h; y++) {
    raw[y * (1 + w * 3)] = 0;
    memcpy(raw + y * (1 + w * 3) + 1, rgb + (size_t)y * w * 3, w * 3);
  }
  size_t nblocks = (raw_len + 65534) / 65535;
  size_t z_len = 2 + raw_len + nblocks * 5 + 4;
  uint8_t *z = malloc(z_len), *p = z;
  *p++ = 0x78, *p++ = 0x01;
  uint32_t a = 1, b = 0;
  for (size_t off = 0; off < raw_len;) {
    size_t n = raw_len - off > 65535 ? 65535 : raw_len - off;
    *p++ = off + n == raw_len;
    *p++ = n & 0xff, *p++ = n >> 8, *p++ = ~n & 0xff, *p++ = (~n >> 8) & 0xff;
    memcpy(p, raw + off, n);
    for (size_t i = 0; i < n; i++) a = (a + raw[off + i]) % 65521, b = (b + a) % 65521;
    p += n, off += n;
  }
  PutBE32(p, b << 16 | a);
  WriteChunk(f, "IDAT", z, (uint32_t)z_len);
  WriteChunk(f, "IEND", NULL, 0);
  fclose(f);
  free(raw);
  free(z);
}

// Azahar's software renderer (LoadFBToScreenInfo in renderer_software.cpp) reads each
// screen column of a framebuffer one pixel too far: `pixel_stride - x` instead of
// `pixel_stride - 1 - x`. So screen row r shows the framebuffer's row r - 1, and row 0
// shows row 239 of the next column (the next 240-pixel line in memory): the picture one
// row low, a line of its last row at the top. Checked 2026-12-11 with 1-pixel markers on
// both screens: row 0 -> 1, row 239 of column x -> row 0 of column x - 1, columns exact.
// A real 3DS shows the framebuffer as written. This moves each screen's rows back up:
// row 239 of a column is row 0 of the column to its left; column 0's row 239 is never read
// by the core (repeated from row 238). Only the default layout (top 400x240 above the
// bottom's 320x240, centred). HARNESS_RAW_FB=1: the core's picture as it is.
static void FixScreenRows(uint8_t *rgb, unsigned w, unsigned x0, unsigned y0, unsigned sw, unsigned sh) {
  size_t stride = (size_t)w * 3;
  for (int x = (int)(x0 + sw) - 1; x >= (int)x0; x--) {  // right to left: row 0 of x - 1 still the core's
    uint8_t *col = rgb + y0 * stride + (size_t)x * 3;
    for (unsigned r = 0; r + 1 < sh; r++)
      memcpy(col + r * stride, col + (r + 1) * stride, 3);
    const uint8_t *last = x > (int)x0 ? col - 3 : col + (sh - 2) * stride;
    memcpy(col + (sh - 1) * stride, last, 3);
  }
}

static void FixCoreRows(uint8_t *rgb, unsigned w, unsigned h) {
  static int raw = -1;
  if (raw < 0) {
    const char *e = getenv("HARNESS_RAW_FB");
    raw = e && *e && strcmp(e, "0") != 0;
  }
  if (raw || w != 400 || h != 480)
    return;
  FixScreenRows(rgb, w, 0, 0, 400, 240);     // top screen
  FixScreenRows(rgb, w, 40, 240, 320, 240);  // bottom screen
}

static void VideoRefresh(const void *data, unsigned w, unsigned h, size_t pitch) {
  g_last_w = w, g_last_h = h;
  if (!data) {  // frame dupe
    VideoWrite(NULL, w, h);
    return;
  }
  bool want = false;
  for (int i = 0; i < g_nshots; i++)
    if (g_shots[i] == g_frame)
      want = true;
  if (!want && !g_video_path)
    return;
  uint8_t *rgb = calloc((size_t)w * h, 3);
  for (unsigned y = 0; y < h; y++) {
    const uint8_t *row = (const uint8_t *)data + y * pitch;
    for (unsigned x = 0; x < w; x++) {
      uint8_t *o = rgb + ((size_t)y * w + x) * 3;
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
    }
  }
  FixCoreRows(rgb, w, h);
  VideoWrite(rgb, w, h);
  if (want) {
    char path[1024];
    snprintf(path, sizeof(path), "%s/frame_%05d.png", g_out_dir, g_frame);
    WritePng(path, rgb, w, h);
    printf("[harness] screenshot %s (%ux%u)\n", path, w, h);
  }
  free(rgb);
}

// ---- Audio -------------------------------------------------------------------
// Prints the audio level once per second, so tests can check that sound is produced.
static double g_audio_sumsq;
static long g_audio_frames, g_audio_total_frames;
static double g_sample_rate = 32728;

static FILE *g_wav;

static void AudioAccumulate(const int16_t *d, size_t frames) {
  if (g_wav)
    fwrite(d, sizeof(int16_t) * 2, frames, g_wav);
  for (size_t i = 0; i < frames * 2; i++)
    g_audio_sumsq += (double)d[i] * d[i];
  g_audio_frames += frames;
  g_audio_total_frames += frames;
}

static void AudioSample(int16_t l, int16_t r) {
  int16_t d[2] = { l, r };
  AudioAccumulate(d, 1);
}

static size_t AudioBatch(const int16_t *d, size_t frames) {
  AudioAccumulate(d, frames);
  return frames;
}

static void ReportAudio(void) {
  if (g_audio_frames == 0) {
    printf("[harness] frame %d: audio: no samples\n", g_frame);
    return;
  }
  double rms = __builtin_sqrt(g_audio_sumsq / (g_audio_frames * 2.0));
  printf("[harness] frame %d: audio rms %.1f over %ld samples\n", g_frame, rms, g_audio_frames);
  g_audio_sumsq = 0, g_audio_frames = 0;
}

static void WavHeader(FILE *f, uint32_t rate, uint32_t frames) {
  uint32_t data = frames * 4;
  uint8_t h[44] = { 'R', 'I', 'F', 'F', 0, 0, 0, 0, 'W', 'A', 'V', 'E', 'f', 'm', 't', ' ',
                    16, 0, 0, 0, 1, 0, 2, 0 };
  uint32_t riff = 36 + data, byte_rate = rate * 4;
  memcpy(h + 4, &riff, 4);
  memcpy(h + 24, &rate, 4);
  memcpy(h + 28, &byte_rate, 4);
  h[32] = 4, h[34] = 16;
  memcpy(h + 36, "data", 4);
  memcpy(h + 40, &data, 4);
  fseek(f, 0, SEEK_SET);
  fwrite(h, 1, 44, f);
}

// ---- Environment -------------------------------------------------------------
static void LogPrintf(int level, const char *fmt, ...) {
  static const char *kLevel[] = { "debug", "info", "warn", "error" };
  if (level == 0 && !g_verbose)
    return;
  printf("[core:%s] ", level >= 0 && level < 4 ? kLevel[level] : "?");
  va_list va;
  va_start(va, fmt);
  vprintf(fmt, va);
  va_end(va);
}

static bool g_shutdown;

static bool Environment(unsigned cmd, void *data) {
  switch (cmd & ~RETRO_ENVIRONMENT_EXPERIMENTAL) {
  case ENV_GET_CAN_DUPE: *(bool *)data = true; return true;
  case ENV_SET_MESSAGE: printf("[core:message] %s\n", *(const char **)data); return true;
  case ENV_SHUTDOWN: g_shutdown = true; return true;
  case ENV_GET_SYSTEM_DIRECTORY: *(const char **)data = g_system_dir; return true;
  case ENV_GET_SAVE_DIRECTORY: *(const char **)data = g_save_dir; return true;
  case ENV_SET_PIXEL_FORMAT: g_pixfmt = *(const int *)data; return true;
  case ENV_SET_HW_RENDER: return false;  // force the software renderer
  case ENV_GET_PREFERRED_HW_RENDER: return false;
  case ENV_GET_CORE_OPTIONS_VERSION: return false;  // → core uses SET_VARIABLES
  case ENV_GET_LOG_INTERFACE: ((struct retro_log_callback *)data)->log = LogPrintf; return true;
  case ENV_SET_VARIABLES: {
    // "Description; first|second|..." — the first value is the default.
    for (const struct retro_variable *v = data; v->key; v++) {
      const char *semi = strchr(v->value, ';');
      const char *vals = semi ? semi + 1 : v->value;
      while (*vals == ' ') vals++;
      char def[128];
      size_t n = strcspn(vals, "|");
      snprintf(def, sizeof(def), "%.*s", (int)n, vals);
      SetOpt(v->key, def, false);
      if (g_verbose)
        printf("[harness] option %s = %s   (%s)\n", v->key, GetOpt(v->key), v->value);
    }
    return true;
  }
  case ENV_GET_VARIABLE: {
    struct retro_variable *v = data;
    v->value = GetOpt(v->key);
    return v->value != NULL;
  }
  case ENV_GET_VARIABLE_UPDATE: *(bool *)data = false; return true;
  case ENV_SET_SYSTEM_AV_INFO: {
    const struct retro_system_av_info *av = data;
    g_sample_rate = av->timing.sample_rate;
    return true;
  }
  case ENV_SET_GEOMETRY: return true;
  default:
    if (g_verbose)
      printf("[harness] unhandled env %u\n", cmd);
    return false;
  }
}

// ---- Main --------------------------------------------------------------------
static void Usage(void) {
  fprintf(stderr,
    "usage: retro_harness --core CORE.so --game GAME.3dsx --system DIR --save DIR --out DIR\n"
    "                     --frames N [--shot F1,F2,...] [--press BUTTON:FROM-TO]...\n"
    "                     [--touch X,Y:FROM-TO]... [--wav FILE] [-o key=value]... [-v]\n"
    "                     [--poke FRAME:ADDR=VAL]... [--trace ADDR,...] [--shots FROM-TO]\n"
    "                     [--dump-ram FRAME:FILE]... [--video FILE.mkv]\n"
    "buttons: a b x y l r zl zr start select up down left right\n");
  exit(2);
}

#define LOAD(sym) \
  sym = dlsym(core, #sym); \
  if (!sym) { fprintf(stderr, "core lacks %s\n", #sym); return 1; }

int main(int argc, char **argv) {
  const char *core_path = NULL, *game_path = NULL;
  int frames = 600;
  static int shots[256];
  g_shots = shots;

  for (int i = 1; i < argc; i++) {
    const char *a = argv[i], *v = i + 1 < argc ? argv[i + 1] : NULL;
    if (!strcmp(a, "-v")) { g_verbose = true; continue; }
    if (!v) Usage();
    i++;
    if (!strcmp(a, "--core")) core_path = v;
    else if (!strcmp(a, "--game")) game_path = v;
    else if (!strcmp(a, "--system")) g_system_dir = v;
    else if (!strcmp(a, "--save")) g_save_dir = v;
    else if (!strcmp(a, "--out")) g_out_dir = v;
    else if (!strcmp(a, "--frames")) frames = atoi(v);
    else if (!strcmp(a, "--video")) g_video_path = v;
    else if (!strcmp(a, "--wav")) {
      g_wav = fopen(v, "wb");
      if (!g_wav) { fprintf(stderr, "cannot write %s\n", v); return 1; }
      fseek(g_wav, 44, SEEK_SET);
    }
    else if (!strcmp(a, "--shot")) {
      for (const char *p = v; *p && g_nshots < 256;) {
        shots[g_nshots++] = atoi(p);
        p += strcspn(p, ",");
        if (*p == ',') p++;
      }
    } else if (!strcmp(a, "--shots")) {  // every frame in a range
      int from, to;
      if (sscanf(v, "%d-%d", &from, &to) != 2) Usage();
      for (int f = from; f <= to && g_nshots < 256; f++)
        shots[g_nshots++] = f;
    } else if (!strcmp(a, "--poke")) {
      if (g_npokes == MAX_POKES) continue;
      if (sscanf(v, "%d:%x=%x", &g_pokes[g_npokes].frame, &g_pokes[g_npokes].addr,
                 &g_pokes[g_npokes].val) != 3) Usage();
      g_npokes++;
    } else if (!strcmp(a, "--dump-ram")) {
      if (g_nram_dumps == MAX_RAM_DUMPS) continue;
      if (sscanf(v, "%d:%511s", &g_ram_dumps[g_nram_dumps].frame, g_ram_dumps[g_nram_dumps].path) != 2)
        Usage();
      g_nram_dumps++;
    } else if (!strcmp(a, "--trace")) {
      for (const char *p = v; *p && g_ntrace < 32;) {
        g_trace[g_ntrace++] = (unsigned)strtoul(p, NULL, 16);
        p += strcspn(p, ",");
        if (*p == ',') p++;
      }
    } else if (!strcmp(a, "--press") || !strcmp(a, "--touch")) {
      if (g_npresses == MAX_PRESSES) continue;
      char name[32]; int from, to, x = 0, y = 0;
      if (!strcmp(a, "--press")) {
        if (sscanf(v, "%31[^:]:%d-%d", name, &from, &to) != 3 || ButtonId(name) < 0) Usage();
        g_presses[g_npresses].id = ButtonId(name);
      } else {
        if (sscanf(v, "%d,%d:%d-%d", &x, &y, &from, &to) != 4) Usage();
        g_presses[g_npresses].id = -2;
      }
      g_presses[g_npresses].from = from, g_presses[g_npresses].to = to;
      g_presses[g_npresses].x = x, g_presses[g_npresses].y = y;
      g_npresses++;
    } else if (!strcmp(a, "-o")) {
      char key[96], val[128];
      if (sscanf(v, "%95[^=]=%127[^\n]", key, val) != 2) Usage();
      SetOpt(key, val, true);
    } else Usage();
  }
  if (!core_path || !game_path) Usage();

  void *core = dlopen(core_path, RTLD_NOW | RTLD_LOCAL);
  if (!core) { fprintf(stderr, "dlopen: %s\n", dlerror()); return 1; }

  void (*retro_set_environment)(env_cb_t);
  void (*retro_set_video_refresh)(video_cb_t);
  void (*retro_set_audio_sample)(audio_cb_t);
  void (*retro_set_audio_sample_batch)(audio_batch_cb_t);
  void (*retro_set_input_poll)(input_poll_cb_t);
  void (*retro_set_input_state)(input_state_cb_t);
  void (*retro_init)(void);
  void (*retro_deinit)(void);
  void (*retro_get_system_info)(struct retro_system_info *);
  void (*retro_get_system_av_info)(struct retro_system_av_info *);
  void (*retro_set_controller_port_device)(unsigned, unsigned);
  bool (*retro_load_game)(const struct retro_game_info *);
  void (*retro_unload_game)(void);
  void (*retro_run)(void);
  void *(*retro_get_memory_data)(unsigned) = dlsym(core, "retro_get_memory_data");
  size_t (*retro_get_memory_size)(unsigned) = dlsym(core, "retro_get_memory_size");
  LOAD(retro_set_environment); LOAD(retro_set_video_refresh); LOAD(retro_set_audio_sample);
  LOAD(retro_set_audio_sample_batch); LOAD(retro_set_input_poll); LOAD(retro_set_input_state);
  LOAD(retro_init); LOAD(retro_deinit); LOAD(retro_get_system_info);
  LOAD(retro_get_system_av_info); LOAD(retro_set_controller_port_device);
  LOAD(retro_load_game); LOAD(retro_unload_game); LOAD(retro_run);

  retro_set_environment(Environment);
  retro_set_video_refresh(VideoRefresh);
  retro_set_audio_sample(AudioSample);
  retro_set_audio_sample_batch(AudioBatch);
  retro_set_input_poll(InputPoll);
  retro_set_input_state(InputState);
  retro_init();

  struct retro_system_info si = { 0 };
  retro_get_system_info(&si);
  printf("[harness] core %s %s\n", si.library_name, si.library_version);

  struct retro_game_info gi = { .path = game_path };
  if (!si.need_fullpath) {  // e.g. SNES cores want the ROM in memory
    FILE *gf = fopen(game_path, "rb");
    if (!gf) { fprintf(stderr, "cannot read %s\n", game_path); return 1; }
    fseek(gf, 0, SEEK_END);
    long size = ftell(gf);
    fseek(gf, 0, SEEK_SET);
    void *data = malloc(size);
    if (fread(data, 1, size, gf) != (size_t)size) { fprintf(stderr, "read error\n"); return 1; }
    fclose(gf);
    gi.data = data, gi.size = size;
  }
  if (!retro_load_game(&gi)) { fprintf(stderr, "retro_load_game failed\n"); return 1; }
  retro_set_controller_port_device(0, DEVICE_JOYPAD);

  struct retro_system_av_info av = { 0 };
  retro_get_system_av_info(&av);
  g_sample_rate = av.timing.sample_rate;
  if (av.timing.fps > 1) g_fps = av.timing.fps;
  printf("[harness] video %ux%u @ %.2f fps, audio %.0f Hz\n", av.geometry.base_width,
         av.geometry.base_height, av.timing.fps, av.timing.sample_rate);

  int report_every = av.timing.fps > 1 ? (int)(av.timing.fps + 0.5) : 60;
  uint8_t *ram = NULL;
  size_t ram_size = 0;
  bool need_ram = g_npokes || g_ntrace || g_nram_dumps;
  if (need_ram && retro_get_memory_data && retro_get_memory_size) {
    ram = retro_get_memory_data(RETRO_MEMORY_SYSTEM_RAM);
    ram_size = retro_get_memory_size(RETRO_MEMORY_SYSTEM_RAM);
  }
  if (need_ram && !ram) { fprintf(stderr, "core has no system RAM\n"); return 1; }
  for (g_frame = 0; g_frame < frames && !g_shutdown; g_frame++) {
    for (int i = 0; i < g_npokes; i++)
      if (g_pokes[i].frame == g_frame && g_pokes[i].addr < ram_size)
        ram[g_pokes[i].addr] = (uint8_t)g_pokes[i].val;
    retro_run();
    if (g_ntrace) {
      printf("[trace] %d", g_frame);
      for (int i = 0; i < g_ntrace; i++)
        printf(" %02x", g_trace[i] < ram_size ? ram[g_trace[i]] : 0);
      printf("\n");
    }
    for (int i = 0; i < g_nram_dumps; i++) {
      if (g_ram_dumps[i].frame != g_frame) continue;
      FILE *f = fopen(g_ram_dumps[i].path, "wb");
      if (!f || fwrite(ram, 1, ram_size, f) != ram_size) {
        fprintf(stderr, "cannot write %s\n", g_ram_dumps[i].path);
        return 1;
      }
      fclose(f);
    }
    if ((g_frame + 1) % report_every == 0)
      ReportAudio();
  }
  printf("[harness] ran %d frames, %ld audio samples total, last video %ux%u%s\n", g_frame,
         g_audio_total_frames, g_last_w, g_last_h, g_shutdown ? " (core requested shutdown)" : "");

  if (g_video) {
    pclose(g_video);
    printf("[harness] video %s (%ux%u, %d frames)\n", g_video_path, g_video_w, g_video_h, g_frame);
  }
  if (g_wav) {
    WavHeader(g_wav, (uint32_t)(g_sample_rate + 0.5), (uint32_t)g_audio_total_frames);
    fclose(g_wav);
  }

  retro_unload_game();
  retro_deinit();
  return 0;
}
