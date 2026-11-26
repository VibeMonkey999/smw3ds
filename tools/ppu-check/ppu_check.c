// Headless PC runner for checking PPU renderers against each other.
//
// Runs the game (C reimplementation only, no SDL, no ROM) for a number of frames with
// scripted input, renders every frame, and writes one hash per frame. Built twice by
// tools/ppu-check.sh: once with upstream's renderer (the reference) and once with the
// 3DS fast renderer (PPU_FAST_RENDERER). Identical hash files = identical pixels.
//
// usage: ppu_check ASSETS.dat FRAMES HASHES.txt [--press BUTTON:FROM-TO]...
//                  [--dump F1,F2,... --dump-dir DIR] [--time] [--level N]
//                  [--skip-draw FROM-TO] [--poke FRAME:ADDR=VAL]... [--trace ADDR,...]
//                  [--dump-range FROM-TO] [--dump-ppu] [--wav FILE]
//
// --wav FILE: write the game's audio (32 kHz stereo, 534 samples per frame) for all
// frames to a WAV file (used for the .cia banner sound, tools/banner/).
//
// --dump-ppu: next to each dumped frame, also write frame_N.ppu with the raw PPU state at
// the end of that frame (layout in DumpPpuState), so tools/banner/ can draw single
// layers and sprites from it (used to pick and make the .cia banner and icon).
//
// --poke FRAME:ADDR=VAL: writes byte VAL (hex) to WRAM offset ADDR (hex) before that frame.
// --trace ADDR,...: prints those WRAM bytes after every frame (same output as
// tools/emu/retro_harness, so a SNES core's timeline can be lined up with this one).
//
// --skip-draw FROM-TO: in those frames, don't draw every other frame, like the 3DS frame
// skipping when it falls behind (no draw_ppu_frame, so no HDMA or IRQ in that frame).
//
// --powerup N: Mario always has power-up N inside levels (2 = cape), see test_level.h.
// --rom FILE: also load the ROM and run the original game code next to the C code,
// comparing RAM every frame (upstream's compare mode; mismatches print to stdout).
// --theirs (with --rom): run and draw only the original ROM code.
// --fly: the first level after the overworld plays a scripted cape flight (test_level.h).
// --trace-player: print Mario's pose, cape image and flight phase per frame to stderr.
// --pin-player WX,WY: inside levels Mario is held at that window position with a star,
// and a death is undone
// --invincible: inside levels Mario has a star, a death is undone and he is lifted out of
// pits (playing through a level with --press to see what spawns where).
// (riding through an auto-scroll level to see what spawns where).
// --ride SPEED,WY: inside levels Mario moves SPEED pixels right per frame at window height
// WY, with a star, and a death is undone: through a whole level at a steady speed (the
// camera follows him; looking at what spawns where without platforming).
//
// --random SEED:FROM: from frame FROM on, random input inside levels (held for 1-32 frames,
// biased to the right, never START/SELECT); on the overworld it presses A, so Mario walks
// back into the level after dying. For fuzzing in compare mode (--rom), e.g. with --level,
// --powerup and Yoshi pokes; the same SEED gives the same input.
//
// --yoshi-swap SPRITE: the item-swap glitch behind the cloud and orb glitches (docs/CHEATS.md):
// the first time Yoshi's tongue pulls a sprite in, that slot becomes a freshly initialized
// SPRITE (hex), as if a new sprite had loaded into the slot, and Yoshi swallows that
// instead. 91 = Chargin' Chuck (small Mario: cloud), 95 = Clappin' Chuck (fire: orb).
//
// --dump-ram FILE: after the last frame, write the 128 KiB of WRAM to FILE (e.g. to compare
// a --theirs run with a run of the C code alone: lasting effects of a glitch).
//
// --level N: Yoshi's Island 1 and 2 on the overworld enter level N instead (level number
// as in Lunar Magic, e.g. 0x009 = Donut Plains 2), so the intro script reaches any level.
//
// --modes (fast renderer build only): append the BG modes used in each frame to its hash
// line ("m1", "m7", "m1+7"), e.g. to find frames with mode 7 bosses, and the number of
// bands the GPU renderer would make ("b103": lines whose registers differ from the last).
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>

#include "types.h"
#include "assets/smw_assets.h"
#include "snes/ppu.h"
#include "snes/snes.h"
#include "smw_rtl.h"
#include "common_cpu_infra.h"
#include "config.h"
#include "util.h"
#include "smw_spc_player.h"
// The picture's width: 256, or the widest view in a PPU_WIDE build (--wide N shows N more
// pixels on each side, in the middle of it).
enum { kPicW = 256 + 2 * kPpuExtraLeftRight };
#ifdef PPU_WIDE
void PpuSetExtraSideSpace(Ppu *ppu, int left, int right);
static int wide = 1;  // --wide 0: the game's widescreen setting off
static int wide_from = -1;
#endif

#ifdef PPU_FAST_RENDERER
#include "ppu_fast.h"
#endif
#include "test_level.h"

void InitializeNormalSpriteRAMTables(uint8 k);

bool g_debug_flag;
bool g_want_dump_memmap_flags;
bool g_new_ppu = true;
bool g_other_image = true;
struct SpcPlayer *g_spc_player;
int g_got_mismatch_count;
Config g_config;
const uint8 *g_asset_ptrs[kNumberOfAssets];
uint32 g_asset_sizes[kNumberOfAssets];
extern Snes *g_snes;

void NORETURN Die(const char *error) {
  fprintf(stderr, "Error: %s\n", error);
  exit(1);
}
void Warning(const char *error) { fprintf(stderr, "Warning: %s\n", error); }
void MkDir(const char *s) { mkdir(s, 0755); }
void RtlApuLock(void) {}
void RtlApuUnlock(void) {}
void RtlApuQueueLock(void) {}
void RtlApuQueueUnlock(void) {}

MemBlk FindInAssetArray(int asset, int idx) {
  return FindIndexInMemblk((MemBlk){ g_asset_ptrs[asset], g_asset_sizes[asset] }, idx);
}
const uint8 *FindPtrInAsset(int asset, uint32 addr) {
  return FindAddrInMemblk((MemBlk){ g_asset_ptrs[asset], g_asset_sizes[asset] }, addr);
}

static void LoadAssets(const char *path) {
  size_t length = 0;
  uint8 *data = ReadWholeFile(path, &length);
  if (!data) Die("can't read assets");
  static const char kAssetsSig[] = { kAssets_Sig };
  if (length < 16 + 32 + 32 + 8 + kNumberOfAssets * 4 || memcmp(data, kAssetsSig, 48) != 0 ||
      *(uint32 *)(data + 80) != kNumberOfAssets)
    Die("assets file doesn't match this build");
  uint32 offset = 88 + kNumberOfAssets * 4 + *(uint32 *)(data + 84);
  for (size_t i = 0; i < kNumberOfAssets; i++) {
    uint32 size = *(uint32 *)(data + 88 + i * 4);
    offset = (offset + 3) & ~3;
    if ((uint64)offset + size > length) Die("assets corrupt");
    g_asset_sizes[i] = size;
    g_asset_ptrs[i] = data + offset;
    offset += size;
  }
}

// SNES joypad bits as used by RtlRunFrame.
static int ButtonBit(const char *name) {
  static const struct { const char *n; int bit; } k[] = {
    { "b", 0 }, { "y", 1 }, { "select", 2 }, { "start", 3 }, { "up", 4 }, { "down", 5 },
    { "left", 6 }, { "right", 7 }, { "a", 8 }, { "x", 9 }, { "l", 10 }, { "r", 11 },
  };
  for (size_t i = 0; i < sizeof(k) / sizeof(k[0]); i++)
    if (!strcmp(name, k[i].n)) return k[i].bit;
  return -1;
}

// --random: xorshift32 input; a new button set every 1-32 frames.
static uint32 RandomInput(const uint8 *ram, int frame, unsigned seed) {
  static uint32 state, held;
  static int until = -1;
  if (until < 0)
    state = seed * 2654435761u + 0x9E3779B9u | 1;
  if (ram[0x100] == 0x0E)  // overworld: back into the level
    return (frame & 16) ? 1u << 8 : 0;
  if (frame >= until) {
    uint32 r[3];
    for (int i = 0; i < 3; i++) {
      state ^= state << 13, state ^= state >> 17, state ^= state << 5;
      r[i] = state;
    }
    held = 0;
    if (r[0] % 100 < 55) held |= 1u << 7;        // right
    else if (r[0] % 100 < 75) held |= 1u << 6;   // left
    if (r[1] % 100 < 30) held |= 1u << 8;        // A (spin jump)
    if (r[1] / 100 % 100 < 35) held |= 1u << 0;  // B (jump)
    if (r[1] / 10000 % 100 < 45) held |= 1u << 1;  // Y (run, fire, eat)
    if (r[2] % 100 < 10) held |= 1u << 5;        // down
    if (r[2] / 100 % 100 < 10) held |= 1u << 4;  // up
    if (r[2] / 10000 % 100 < 5) held |= 1u << 9;  // X
    until = frame + 1 + (int)(r[2] >> 27);
  }
  return held;
}

static uint64 HashFrame(const uint8 *p, size_t rows, size_t pitch) {
  uint64 h = 1469598103934665603ull;
  for (size_t y = 0; y < rows; y++)
    for (size_t x = 0; x < kPicW * 4; x++)
      h = (h ^ p[y * pitch + x]) * 1099511628211ull;
  return h;
}

// "SMWPPU1\0", then inidisp obsel bgmode mosaic bgXsc[4] screenEnabled[2] (10 bytes),
// bgTileAdr hScroll[4] vScroll[4] (u16 LE), cgram[256] oam[256] (u16 LE), highOam[32],
// vram[0x8000] (u16 LE).
static void DumpPpuState(const char *path, const Ppu *ppu) {
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fwrite("SMWPPU1", 1, 8, f);
  uint8 b[10] = { ppu->inidisp, ppu->obsel, ppu->bgmode, ppu->mosaic, ppu->bgXsc[0], ppu->bgXsc[1],
                  ppu->bgXsc[2], ppu->bgXsc[3], ppu->screenEnabled[0], ppu->screenEnabled[1] };
  fwrite(b, 1, sizeof(b), f);
  uint16 w[9] = { ppu->bgTileAdr };
  for (int i = 0; i < 4; i++) w[1 + i] = ppu->hScroll[i], w[5 + i] = ppu->vScroll[i];
  fwrite(w, 2, 9, f);  // x86 only: little-endian like the file format
  fwrite(ppu->cgram, 2, 0x100, f);
  fwrite(ppu->oam, 2, 0x100, f);
  fwrite(ppu->highOam, 1, 0x20, f);
  fwrite(ppu->vram, 2, 0x8000, f);
  fclose(f);
}

static void WriteWav(FILE *f, const int16 *samples, uint32 frames) {
  uint32 bytes = frames * 4, rate = 32000;
  uint8 h[44];
  memcpy(h, "RIFF", 4);
  uint32 v[] = { 36 + bytes };
  memcpy(h + 4, v, 4);
  memcpy(h + 8, "WAVEfmt ", 8);
  uint32 fmt_size = 16, byte_rate = rate * 4;
  uint16 fmt = 1, chans = 2, align = 4, bits = 16;
  memcpy(h + 16, &fmt_size, 4), memcpy(h + 20, &fmt, 2), memcpy(h + 22, &chans, 2);
  memcpy(h + 24, &rate, 4), memcpy(h + 28, &byte_rate, 4), memcpy(h + 32, &align, 2);
  memcpy(h + 34, &bits, 2);
  memcpy(h + 36, "data", 4), memcpy(h + 40, &bytes, 4);
  fwrite(h, 1, 44, f);  // x86 only: little-endian like the file format
  fwrite(samples, 4, frames, f);
}

static int g_dump_x, g_dump_w = kPicW;  // the columns of the picture that DumpPpm writes
static void DumpPpm(const char *path, const uint8 *p, size_t pitch) {
  FILE *f = fopen(path, "wb");
  if (!f) return;
  fprintf(f, "P6\n%d 224\n255\n", g_dump_w);
  for (int y = 0; y < 224; y++)
    for (int x = g_dump_x; x < g_dump_x + g_dump_w; x++) {
      uint32 v = *(const uint32 *)(p + y * pitch + x * 4);
#ifdef PPU_PIXEL_RGBA8
      uint8 rgb[3] = { v >> 24, v >> 16, v >> 8 };
#else
      uint8 rgb[3] = { v >> 16, v >> 8, v };
#endif
      fwrite(rgb, 1, 3, f);
    }
  fclose(f);
}

int main(int argc, char **argv) {
  if (argc < 4) {
    fprintf(stderr, "usage: ppu_check ASSETS FRAMES HASHES [--press B:F-T]... [--dump F,F --dump-dir D] [--time]\n");
    return 2;
  }
  int frames = atoi(argv[2]);
  FILE *out = fopen(argv[3], "w");
  if (!out) Die("can't write hashes");

  static struct { int bit, from, to; } presses[512];
  int npresses = 0;
  static int dumps[256];
  int ndumps = 0;
  const char *dump_dir = ".";
  bool timing = false, modes = false, dump_ppu = false;
  const char *wav_path = NULL;
  int level = -1, powerup = -1, ow_trans = -1, exit_how = -1;
  bool trace_player = false, fly = false, theirs = false;
  bool trace_wide = false;
  const char *rom_path = NULL;
  int skip_from = -1, skip_to = -1;
  unsigned random_seed = 0;
  int random_from = -1;
  static struct { int frame; unsigned addr, val; } pokes[64];
  int npokes = 0;
  static unsigned trace[128];
  int ntrace = 0;
  int yoshi_swap = -1;
  int pin_x = -1, pin_y = -1, ride_speed = -1, ride_y = 0;
  bool invincible = false;
  const char *dump_ram = NULL;
  for (int i = 4; i < argc; i++) {
    if (!strcmp(argv[i], "--press") && i + 1 < argc) {
      char name[16];
      int from, to;
      if (sscanf(argv[++i], "%15[^:]:%d-%d", name, &from, &to) != 3 || ButtonBit(name) < 0)
        Die("bad --press");
      presses[npresses].bit = ButtonBit(name), presses[npresses].from = from, presses[npresses].to = to;
      npresses++;
    } else if (!strcmp(argv[i], "--dump") && i + 1 < argc) {
      for (const char *p = argv[++i]; *p && ndumps < 256;) {
        dumps[ndumps++] = atoi(p);
        p += strcspn(p, ",");
        if (*p == ',') p++;
      }
    } else if (!strcmp(argv[i], "--dump-dir") && i + 1 < argc) {
      dump_dir = argv[++i];
    } else if (!strcmp(argv[i], "--skip-draw") && i + 1 < argc) {
      if (sscanf(argv[++i], "%d-%d", &skip_from, &skip_to) != 2) Die("bad --skip-draw");
    } else if (!strcmp(argv[i], "--level") && i + 1 < argc) {
      level = (int)strtol(argv[++i], NULL, 0);
    } else if (!strcmp(argv[i], "--exit") && i + 1 < argc) {  // TestExit_BeforeFrame's `how` (test_level.h)
      exit_how = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--ow") && i + 1 < argc) {  // main map, on that translevel's tile (test_level.h)
      ow_trans = (int)strtol(argv[++i], NULL, 0);
    } else if (!strcmp(argv[i], "--powerup") && i + 1 < argc) {
      powerup = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--rom") && i + 1 < argc) {
      rom_path = argv[++i];
    } else if (!strcmp(argv[i], "--theirs")) {
      theirs = true;
    } else if (!strcmp(argv[i], "--fly")) {
      fly = true;
#ifdef PPU_WIDE
    } else if (!strcmp(argv[i], "--trace-wide")) {  // per frame: the view and BG1/BG2/BG3 scroll (stderr)
      trace_wide = true;
#endif
    } else if (!strcmp(argv[i], "--pin-player") && i + 1 < argc) {
      if (sscanf(argv[++i], "%d,%d", &pin_x, &pin_y) != 2) Die("bad --pin-player");
    } else if (!strcmp(argv[i], "--ride") && i + 1 < argc) {
      if (sscanf(argv[++i], "%d,%d", &ride_speed, &ride_y) != 2) Die("bad --ride");
    } else if (!strcmp(argv[i], "--invincible")) {
      invincible = true;
    } else if (!strcmp(argv[i], "--trace-player")) {
      trace_player = true;
    } else if (!strcmp(argv[i], "--poke") && i + 1 < argc && npokes < 64) {
      if (sscanf(argv[++i], "%d:%x=%x", &pokes[npokes].frame, &pokes[npokes].addr,
                 &pokes[npokes].val) != 3) Die("bad --poke");
      npokes++;
    } else if (!strcmp(argv[i], "--trace") && i + 1 < argc) {
      for (const char *p = argv[++i]; *p && ntrace < 128;) {
        trace[ntrace++] = (unsigned)strtoul(p, NULL, 16);
        p += strcspn(p, ",");
        if (*p == ',') p++;
      }
    } else if (!strcmp(argv[i], "--dump-range") && i + 1 < argc) {
      int from, to;
      if (sscanf(argv[++i], "%d-%d", &from, &to) != 2) Die("bad --dump-range");
      for (int f = from; f <= to && ndumps < 256; f++)
        dumps[ndumps++] = f;
    } else if (!strcmp(argv[i], "--random") && i + 1 < argc) {
      if (sscanf(argv[++i], "%u:%d", &random_seed, &random_from) != 2) Die("bad --random");
    } else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
      wav_path = argv[++i];
    } else if (!strcmp(argv[i], "--dump-ram") && i + 1 < argc) {
      dump_ram = argv[++i];
    } else if (!strcmp(argv[i], "--yoshi-swap") && i + 1 < argc) {
      yoshi_swap = (int)strtol(argv[++i], NULL, 16);
    } else if (!strcmp(argv[i], "--dump-ppu")) {
      dump_ppu = true;
    } else if (!strcmp(argv[i], "--modes")) {
      modes = true;
#ifdef PPU_WIDE
    } else if (!strcmp(argv[i], "--wide") && i + 1 < argc) {
      wide = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--wide-from") && i + 1 < argc) {  // the setting goes on at that frame
      wide = 0, wide_from = atoi(argv[++i]);
#endif
    } else if (!strcmp(argv[i], "--time")) {
      timing = true;
    } else {
      Die("bad argument");
    }
  }

  g_config.new_renderer = true;
  g_config.no_sprite_limits = true;
  LoadAssets(argv[1]);
  size_t rom_size = 0;
  uint8 *rom = NULL;
  if (rom_path) {
    rom = ReadWholeFile(rom_path, &rom_size);
    if (!rom) Die("can't read the ROM");
    if (rom_size & 0x200)  // copier header
      memmove(rom, rom + 0x200, rom_size -= 0x200);
    if (theirs) {
      extern uint8 g_runmode;
      g_runmode = 2;  // RM_THEIRS
    }
  }
  if (SnesInit(rom, (int)rom_size) == NULL) Die("SnesInit failed");
#ifdef PPU_WIDE
  g_wide_setting = wide != 0;
#endif

  static uint8 pixels[kPicW * 4 * 240];
  PpuBeginDrawing(g_snes->ppu, pixels, kPicW * 4, 0);
  PpuBeginDrawing(g_my_ppu, pixels, kPicW * 4, 0);

  g_spc_player = SmwSpcPlayer_Create();
  g_spc_player->initialize(g_spc_player);
#ifdef PPU_FAST_RENDERER
  g_ppu_fast_capture = true;
#endif

  static int16 audio[534 * 2];
  int16 *wav = wav_path ? malloc((size_t)frames * 534 * 4) : NULL;
  double ppu_seconds = 0;
  for (int frame = 0; frame < frames; frame++) {
    uint32 input = 0;
    for (int i = 0; i < npresses; i++)
      if (frame >= presses[i].from && frame <= presses[i].to)
        input |= 1u << presses[i].bit;
    if (random_from >= 0 && frame >= random_from)
      input = RandomInput(g_snes->ram, frame, random_seed);
    if (level >= 0)
      TestLevel_BeforeFrame(g_snes->ram, level);
    if (ow_trans >= 0)
      TestOverworld_BeforeFrame(g_snes->ram, ow_trans);
    if (exit_how >= 0)
      TestExit_BeforeFrame(g_snes->ram, exit_how);
    if (powerup >= 0)
      TestPowerup_BeforeFrame(g_snes->ram, powerup);
    if (fly)
      input = TestFly_Input(g_snes->ram, input);
    for (int i = 0; i < npokes; i++)
      if (pokes[i].frame == frame && pokes[i].addr < 0x20000)
        g_snes->ram[pokes[i].addr] = (uint8)pokes[i].val;
    if (pin_x >= 0 && g_snes->ram[0x100] == 0x14) {
      // Mario held at window (pin_x, pin_y) with a star, still: to ride through an
      // auto-scroll level without dying (looking at what spawns where).
      uint8 *r = g_snes->ram;
      int x = (r[0x1A] | r[0x1B] << 8) + pin_x, y = (r[0x1C] | r[0x1D] << 8) + pin_y;
      r[0x94] = r[0xD1] = x, r[0x95] = r[0xD2] = x >> 8;
      r[0x96] = r[0xD3] = y, r[0x97] = r[0xD4] = y >> 8;
      r[0x7B] = r[0x7D] = 0, r[0x1490] = 0xFF;
      if (r[0x71] == 9)  // (crushed: death undone)
        r[0x71] = 0, r[0x9D] = 0, r[0x1496] = 0;
    }
    if (ride_speed >= 0 && g_snes->ram[0x100] == 0x14) {
      uint8 *r = g_snes->ram;
      int x = (r[0x94] | r[0x95] << 8) + ride_speed, y = (r[0x1C] | r[0x1D] << 8) + ride_y;
      r[0x94] = r[0xD1] = x, r[0x95] = r[0xD2] = x >> 8;
      r[0x96] = r[0xD3] = y, r[0x97] = r[0xD4] = y >> 8;
      r[0x7B] = r[0x7D] = 0, r[0x1490] = 0xFF;
      if (r[0x71] == 9)
        r[0x71] = 0, r[0x9D] = 0, r[0x1496] = 0;
    }
    if (invincible && g_snes->ram[0x100] == 0x14) {
      // Mario plays as the input says, with a star; a death is undone and from a pit he
      // is put back 180 pixels up (playing through a level to see what spawns where).
      uint8 *r = g_snes->ram;
      r[0x1490] = 0xFF;
      if (r[0x71] == 9)
        r[0x71] = 0, r[0x9D] = 0, r[0x1496] = 0;
      int y = r[0x96] | r[0x97] << 8, cy = r[0x1C] | r[0x1D] << 8;
      if ((int16)(y - cy) > 200)
        y -= 180, r[0x96] = r[0xD3] = y, r[0x97] = r[0xD4] = y >> 8, r[0x7D] = 0;
    }
    if (yoshi_swap >= 0 && g_snes->ram[0x100] == 0x14) {
      // Yoshi (sprite 0x35) retracting his tongue ($1594 = 2) with a sprite on it ($160E).
      // Both versions start the frame from this RAM, so the swap is the same for both.
      uint8 *r = g_snes->ram;
      for (int k = 0; k < 12; k++) {
        int j = r[0x160E + k];
        if (r[0x14C8 + k] && r[0x9E + k] == 0x35 && r[0x1594 + k] == 2 && j < 12 && j != k) {
          fprintf(stderr, "yoshi-swap: frame %d, slot %d (sprite %02x) -> sprite %02x\n",
                  frame, j, r[0x9E + j], yoshi_swap);
          r[0x9E + j] = (uint8)yoshi_swap;
          InitializeNormalSpriteRAMTables(j);
          yoshi_swap = -1;
          break;
        }
      }
    }
#ifdef PPU_WIDE
    if (frame == wide_from)
      g_wide_setting = 1;
#endif
    RtlRunFrame(input | 1u << 30);
#ifdef PPU_WIDE
    if (trace_wide)
      fprintf(stderr, "wide %d l %d r %d cam %d bg1 %d bg2 %d bg3 %d owl %d pcx %d\n", frame, g_wide_l, g_wide_r,
              g_snes->ram[0x1A] | g_snes->ram[0x1B] << 8, g_my_ppu->hScroll[0], g_my_ppu->hScroll[1],
              g_my_ppu->hScroll[2], g_wide_ow_l, g_wide_portrait_cx);
#endif
    if (trace_player) {
      const uint8 *r = g_snes->ram;
      fprintf(stderr, "%d mode %02x pose %02x cape %02x fly %d air %02x face %d x %d y %d pm %02x lx %d\n",
              frame, r[0x100], r[0x13E0], r[0x13DF], r[0x1407], r[0x72], r[0x76],
              r[0x7E] | r[0x7F] << 8, r[0x80] | r[0x81] << 8, r[0x13E4], r[0x94] | r[0x95] << 8);
    }
    if (ntrace) {
      printf("[trace] %d", frame);
      for (int i = 0; i < ntrace; i++)
        printf(" %02x", trace[i] < 0x20000 ? g_snes->ram[trace[i]] : 0);
      printf("\n");
    }
    if (frame >= skip_from && frame <= skip_to && (frame & 1)) {
      RtlRenderAudio(audio, 534, 2);
      if (wav) memcpy(wav + (size_t)frame * 534 * 2, audio, sizeof(audio));
      fprintf(out, "%d skipped\n", frame);
      continue;
    }
    struct timespec t0, t1;
    clock_gettime(CLOCK_MONOTONIC, &t0);
#ifdef PPU_WIDE
    // The view the game asks for (smw_wide.h), cut out of the renderer's buffer; frames
    // that stay 256 wide in the middle of a picture as wide as the view.
    memset(pixels, 0, sizeof(pixels));
    PpuSetExtraSideSpace(g_my_ppu, g_wide_l, g_wide_r);
    g_dump_w = kWideViewW;
    g_dump_x = kPpuExtraLeftRight - ((g_wide_l | g_wide_r) ? g_wide_l : kWideExtra / 2);
#endif
    g_rtl_game_info->draw_ppu_frame();
#ifdef PPU_FAST_RENDERER
    PpuFast_RenderCapturedFrame(g_my_ppu);  // the 3DS build's CPU path: capture, then replay
#endif
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ppu_seconds += (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
    RtlRenderAudio(audio, 534, 2);  // keep the sound driver in step, deterministically
    if (wav) memcpy(wav + (size_t)frame * 534 * 2, audio, sizeof(audio));

    fprintf(out, "%d %016llx", frame, (unsigned long long)HashFrame(pixels, 224, kPicW * 4));
#ifdef PPU_FAST_RENDERER
    if (modes) {
      const PpuCapturedFrame *f = PpuFast_GetCapturedFrame();
      unsigned used = 0;
      for (int line = f->first_line; line <= f->last_line; line++)
        if (!(f->lines[line].regs[0] & 0x80))  // not forced blank
          used |= 1u << (f->lines[line].regs[offsetof(Ppu, bgmode)] & 7);
      for (int m = 0, n = 0; m < 8; m++)
        if (used >> m & 1)
          fprintf(out, n++ ? "+%d" : " m%d", m);
      int bands = 1;  // lines whose registers differ from the line above (GPU renderer bands)
      for (int line = f->first_line + 1; line <= f->last_line; line++)
        bands += memcmp(f->lines[line].regs, f->lines[line - 1].regs, sizeof(f->lines[line].regs)) != 0;
      fprintf(out, " b%d", bands);
    }
#else
    (void)modes;
#endif
    fputc('\n', out);
    for (int i = 0; i < ndumps; i++) {
      if (dumps[i] == frame) {
        char path[512];
        snprintf(path, sizeof(path), "%s/frame_%05d.ppm", dump_dir, frame);
        DumpPpm(path, pixels, kPicW * 4);
        if (dump_ppu) {
          snprintf(path, sizeof(path), "%s/frame_%05d.ppu", dump_dir, frame);
          extern Ppu *g_ppu;
          DumpPpuState(path, g_ppu);  // the PPU the C game code writes to
        }
      }
    }
  }
  fclose(out);
  if (wav) {
    FILE *f = fopen(wav_path, "wb");
    if (!f) Die("can't write the WAV file");
    WriteWav(f, wav, (uint32)frames * 534);
    fclose(f);
  }
  if (dump_ram) {
    FILE *f = fopen(dump_ram, "wb");
    if (!f || fwrite(g_snes->ram, 1, 0x20000, f) != 0x20000) Die("can't write the RAM dump");
    fclose(f);
  }
  if (timing)
    printf("PPU: %.3f ms/frame average over %d frames\n", ppu_seconds * 1000 / frames, frames);
  return 0;
}
