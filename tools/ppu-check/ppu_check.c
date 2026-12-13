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
//                  [--dump-range FROM-TO] [--dump-ppu] [--wav FILE] [--dsp-log FILE]
//
// --wav FILE: write the game's audio (32 kHz stereo, 534 samples per frame) for all
// frames to a WAV file (used for the .cia banner sound, tools/banner/).
//
// --amk-driver off|c|verify (AddmusicK hacks, SMW_AMK): the emulated SPC700 only; the C
// driver where the engine is a known version (the default; smw_amk_driver.c); or (a build
// with -DAMK_DRIVER_VERIFY) the C driver checked against the SPC700 at every timer tick,
// differences printed, the SPC700's result kept. Without the option: $AMK_DRIVER.
//
// --dsp-log FILE (DSP_WRITE_LOG builds, tools/amk-driver-check.sh): every DSP register write
// (by the SPC700 or by a C sound driver) to FILE, binary, in the order they happen. Format
// (little-endian): a 16-byte header "DSPLOG1\n", u32 534 (samples per block), u32 0; then
// 8 bytes per write: u32 sample position, u8 register (0-7F), u8 value (as written: the
// $7C/ENDX write is logged with its value, though the DSP stores 0), u8 flags, u8 0.
// Sample position = audio blocks rendered before (one per frame, 534 samples) * 534 + the
// DSP's sampleOffset (samples of the current block already made) at the write, so a write
// between two DSP steps has the position of the next sample it affects. Flags: bit 0 = the
// DSP is the APU's (g_snes->apu->dsp; else the C player's), bit 1 = written while the game's
// frame ran (RtlRunFrame: e.g. the 65816 uploading a song with the APU in step), not while
// the frame's audio block was rendered. Reader: tools/amk-audio-check/dsplog_cmp.py.
//
// --apu-hash: append the APU's state after each frame's audio block to its line (" a" + a
// hash of ARAM, the SPC700's registers, the timers, the cycle position and the DSP), to check
// that a faster APU path does exactly what the old one did (tools/amk-audio-check.sh).
// --ram-hash: append a hash of the 128 KiB of WRAM after each frame (" r" + the hash), e.g. to
// check that AddmusicK's routines in C leave the game's RAM as the emulated ones (tools/amk-c-check.sh).
//
// --ram-hash-skip A-B,...: WRAM ranges (hex offsets, end exclusive) hashed as zeros, e.g. the
// scratch RAM and stack that compare mode doesn't compare either (tools/hack-survey/accuracy.py);
// the token "stripe": the stripe image buffer's bytes after its end mark ($7F837D + the length
// at $7F837B + 1 to $7F977A: left over from an earlier, longer stripe, never uploaded).
// --pure-rom (with --rom --theirs): the ROM side runs the hack's own bytes where compare mode's
// setup (SmwCpuInitialize) puts the game's back for the C code's sake (the AddmusicK reverts,
// the sprite tile limit patch, upstream's two table fixes); kept are only what the runner's
// SNES needs: the hooks (BRK bytes: the controller check, the bug-fix hooks; upstream's carry
// sites only without SMW_FIX_UPSTREAM_BUGS: with it the C adds the ROM's carry there and compare
// mode patches none, smw_cpu_infra.c), the h-blank wait ($00:843B) and a FastROM hack's vectors and bank switch
// ($00:801C, $00:8713, $00:FFEA, $00:FFFC: the frame loop looks for the game's addresses; the
// same code, run at the slow speed). And the runner's SNES runs as a console (g_rom_alone,
// smw_cpu_infra.c): time passes with the instructions ($4212's bits; a hack's own vblank wait
// with the NMI off ends the frame), the SPC700 in step with the 65816, so the hack's own sound
// code runs (AddmusicK's upload and routines, $00:8052/$8075; Windows' NMI music, $00:817C),
// with no stand-in hooks for the APU (the upload's step mode, $00:817E's port read).
// For the Accurate class of the hack survey (the hack survey notes): the hack as it is on a SNES.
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
// --submap-switch MAP: the overworld's map switch from map MAP (1: Yoshi's Island, 0: the
// main map) to the other one, after Mario stood still on it for a second.
// --fly: the first level after the overworld plays a scripted cape flight (test_level.h).
// --trace-player: print Mario's pose, cape image and flight phase per frame to stderr.
// --pin-player WX,WY: inside levels Mario is held at that window position with a star,
// and a death is undone
// --midway: once the overworld was seen, every level is entered at its midway point (its
// $1EA2 flag set while the level fades in), inside levels with star power and a death undone
// as with --invincible (TestMidway_BeforeFrame in test_level.h, the TEST_MIDWAY=1 3DS build).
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
// --random-menus: with --random, also get through the title (START), file and player select
// (A) on its own, so --random can start at power-on (tools/hack-survey: hacks whose title
// and intro take their own time); on the overworld a step in a random direction, then A
// (other levels than the one Mario starts on).
//
// --yoshi-swap SPRITE: the item-swap glitch behind the cloud and orb glitches (docs/CHEATS.md):
// the first time Yoshi's tongue pulls a sprite in, that slot becomes a freshly initialized
// SPRITE (hex), as if a new sprite had loaded into the slot, and Yoshi swallows that
// instead. 91 = Chargin' Chuck (small Mario: cloud), 95 = Clappin' Chuck (fire: orb).
//
// --keep-mine A-B,...: in compare mode (--rom), WRAM ranges (hex offsets, end exclusive) the
// C code keeps for itself: its values are copied over the ROM's before the compare, so they
// never count as a mismatch and the next frame starts from them. For hacks saved with an older
// Lunar Magic, whose ROM code doesn't use the RAM lm.c (Lunar Magic 3.33's code in C) keeps its
// state in, e.g. the screen tables at $0BF6-$0D75 (tools/hack-survey, the development notes).
//
// --read-sram: start with the battery save (saves/<title>.srm, and a hack's own SRAM file,
// smw_uberasm.c) read as the game does at power-on. --save-at F: the game's save routine
// (SaveGame, as the overworld's save prompt) runs before frame F (also writes them).
// --dump-ram FILE: after the last frame, write the 128 KiB of WRAM to FILE (e.g. to compare
// a --theirs run with a run of the C code alone: lasting effects of a glitch).
// --dump-aram FILE: the same with the APU's 64 KiB of ARAM (e.g. a hack's sound engine as it
// uploads it, to compare with SMW's; local analysis only, it holds the hack's data).
//
// --level N: Yoshi's Island 1 and 2 on the overworld enter level N instead (level number
// as in Lunar Magic, e.g. 0x009 = Donut Plains 2), so the intro script reaches any level.
//
// --modes (fast renderer build only): append the BG modes used in each frame to its hash
// line ("m1", "m7", "m1+7"), e.g. to find frames with mode 7 bosses, and the number of
// bands the GPU renderer would make ("b103": lines whose registers differ from the last).
//
// --no-sprites: frames drawn without sprites (comparing the backgrounds of two runs whose
// sprites went different ways, e.g. a display mode switch against a run in that mode).
// PPU_WIDE builds (tools/wide-pc.sh): --wide 0 (the widescreen setting off), --wide-from F
// (on from frame F), --wide-at F:V (set to V before frame F, repeatable: the 3DS menu's
// DISPLAY switched mid-run, issue 20261204-233738).
#include <stdio.h>
#include <stdlib.h>
#include <stddef.h>
#include <string.h>
#include <time.h>
#include <sys/stat.h>
#ifdef __linux__
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

#include "types.h"
#include "assets/smw_assets.h"
#include "snes/ppu.h"
#include "snes/snes.h"
#include "smw_rtl.h"
#include "common_cpu_infra.h"
#include "config.h"
#include "util.h"
#include "smw_spc_player.h"
#include "smw_amk.h"
#ifdef SMW_AMK
#include "smw_amk_driver.h"
#endif
#ifdef DSP_WRITE_LOG
#include "snes/dsp.h"
#endif
// The picture's width: 256, or the widest view in a PPU_WIDE build (--wide N shows N more
// pixels on each side, in the middle of it).
enum { kPicW = 256 + 2 * kPpuExtraLeftRight };
// The picture's height: 224, or 240 in a PPU_TALL build (the tall view; 224 lines in the
// middle of it where the game's view isn't tall).
#ifdef PPU_TALL
enum { kPicH = 240 };
#else
enum { kPicH = 224 };
#endif
#ifdef PPU_WIDE
void PpuSetExtraSideSpace(Ppu *ppu, int left, int right);
static int wide = 1;  // --wide 0: the game's widescreen setting off
static int wide_from = -1;
static struct { int frame, on; } wide_at[16];  // --wide-at F:V: the setting set to V before frame F
static int nwide_at;
// --trace-spawns: every sprite loaded from the level's sprite list while a level plays, on
// the first frame it runs (status 8+): where it is in the view (stderr "spawn ..."), and
// a count of those that start inside it at the end ("in view": its 16x16 box's middle
// inside the picture; "snes": inside the SNES's 256x224 window too, where the SNES itself
// would have shown it). For widescreen sprite loading (issue 20261211, late spawns).
extern uint8 *g_sprites_load_status;
static bool g_trace_spawns;
static uint8 g_ts_prev_load[128], g_ts_fresh[12];  // (entry + 1 per slot, 0: none)
static int g_ts_total, g_ts_in_view, g_ts_snes;
static void TraceSpawns_Before(void) {
  memcpy(g_ts_prev_load, g_sprites_load_status, 128);
}
static void TraceSpawns_After(int frame) {
  const uint8 *r = g_snes->ram;
  if (r[0x100] != 0x14) {  // (a room's first sprites, loaded while it fades in: only listed)
    memset(g_ts_fresh, 0, sizeof(g_ts_fresh));
    for (int i = 0; i < 128; i++)
      if (!g_ts_prev_load[i] && g_sprites_load_status[i])
        fprintf(stderr, "loadspawn %d entry %d\n", frame, i);
    return;
  }
  for (int i = 0; i < 128; i++)
    if (!g_ts_prev_load[i] && g_sprites_load_status[i])
      for (int k = 0; k < 12; k++)
        if (r[0x14C8 + k] && r[0x161A + k] == i)
          g_ts_fresh[k] = i + 1;
  int cam = r[0x1A] | r[0x1B] << 8, camy = r[0x1C] | r[0x1D] << 8;
  for (int k = 0; k < 12; k++) {
    if (!g_ts_fresh[k] || r[0x14C8 + k] < 8)
      continue;
    int wx = (int16)((r[0xE4 + k] | r[0x14E0 + k] << 8) - cam) + 8;
    int wy = (int16)((r[0xD8 + k] | r[0x14D4 + k] << 8) - camy) + 8;
    bool in = wx >= -g_wide_l && wx < 256 + g_wide_r && wy >= -g_wide_t && wy < 224 + g_wide_b;
    bool snes = wx >= 0 && wx < 256 && wy >= 0 && wy < 224;
    g_ts_total++, g_ts_in_view += in, g_ts_snes += in && snes;
    fprintf(stderr, "spawn %d entry %d id %02x slot %d wx %d wy %d l %d r %d dir %d%s%s\n", frame,
            g_ts_fresh[k] - 1, r[0x9E + k], k, wx - 8, wy - 8, g_wide_l, g_wide_r, r[0x55],
            in ? " IN_VIEW" : "", in && snes ? " SNES_WINDOW" : "");
    if (in)  // what holds the other slots
      for (int j = 0; j < 12; j++)
        if (j != k && r[0x14C8 + j])
          fprintf(stderr, "  slot %d id %02x status %02x wx %d wy %d\n", j, r[0x9E + j], r[0x14C8 + j],
                  (int16)((r[0xE4 + j] | r[0x14E0 + j] << 8) - cam), (int16)((r[0xD8 + j] | r[0x14D4 + j] << 8) - camy));
    g_ts_fresh[k] = 0;
  }
}
#endif
static bool g_no_sprites;  // --no-sprites: frames without sprites (comparing backgrounds of runs whose sprites differ)

#ifdef PPU_FAST_RENDERER
#include "ppu_fast.h"
#endif
#include "test_level.h"

// --submap-switch MAP: the first time Mario stands still on overworld map MAP (1: Yoshi's
// Island, 0: the main map) for a second, he's put on its exit to the other one and the map
// switch starts as when he walks onto it (as TEST_SUBMAP=1's TestSubmap_BeforeFrame, both ways).
void HandleOverworldPathExits(void);
void OwPrompt01_InitializeOwPrompt_04F407(void);
static void TestSubmapSwitch_BeforeFrame(uint8 *ram, int map) {
  static int t, done;
  if (done || ram[0x100] != 0x0E || ram[0x13D9] != 3 || ram[0x1F11] != map) {
    t = 0;
    return;
  }
  if (++t < 60)
    return;
  done = 1;
  int x = map ? 0x48 : 0x28, y = map ? 0x10 : 0x140;  // (kOwExitSource_049964 in smw_04.c)
  ram[0x1F17] = x, ram[0x1F18] = x >> 8, ram[0x1F19] = y, ram[0x1F1A] = y >> 8;
  HandleOverworldPathExits();
  ram[0x1B9E] = 1;
  OwPrompt01_InitializeOwPrompt_04F407();
  ram[0x1B8C] = 0;
  ram[0x701] = 0, ram[0x702] = 0;
  ram[0x1B8D] = 0x00, ram[0x1B8E] = 0x70;
  ram[0x1B8F] = 0x00, ram[0x1B90] = 0x54;
  ram[0x13D9] = 10;
}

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

#ifdef DSP_WRITE_LOG
// --dsp-log (format at the top of this file).
static FILE *g_dsp_log;
static uint32 g_dsp_log_block;  // audio blocks rendered so far
static uint8 g_dsp_log_in_frame;  // 2 while RtlRunFrame runs
static void DspLogWrite(Dsp *dsp, uint8_t adr, uint8_t val) {
  uint32 pos = g_dsp_log_block * 534 + dsp->sampleOffset;
  uint8 rec[8] = { pos, pos >> 8, pos >> 16, pos >> 24, adr, val,
                   (uint8)((g_snes && dsp == g_snes->apu->dsp) | g_dsp_log_in_frame), 0 };
  fwrite(rec, 1, 8, g_dsp_log);
}
static void DspLogClose(void) {
  if (g_dsp_log && fclose(g_dsp_log) != 0)
    fprintf(stderr, "Error: writing the DSP log failed\n");
  g_dsp_log = NULL;
}
static void DspLogOpen(const char *path) {
  g_dsp_log = fopen(path, "wb");
  if (!g_dsp_log) Die("can't write the DSP log");
  setvbuf(g_dsp_log, NULL, _IOFBF, 1 << 20);
  static const uint8 hdr[16] = { 'D', 'S', 'P', 'L', 'O', 'G', '1', '\n', 0x16, 0x02 };  // 534
  fwrite(hdr, 1, sizeof(hdr), g_dsp_log);
  atexit(DspLogClose);  // also on Die()
  g_dsp_write_log = DspLogWrite;
}
#endif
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

// --player-select-as-snes (the port alone): the player select's cursor moves over two rows
// as the game's (1 PLAYER GAME / 2 PLAYER GAME) and picks MARIO GAME or 2 PLAYER GAME, so a
// TAS's choice is the same in the port (tools/tas/verify.py).
// --input FILE: the input of every frame from FILE, one line per frame "P1 P2" (hex, the
// bits of ButtonBit; tools/tas/verify.py: a TAS's input, one line per game frame). Builds
// with -DRTL_TAS_INPUT (tools/tas/build.sh) keep opposing directions as the file has them.
// Both pads count as plugged in (the game's $0DA0 = $82, as snes9x's two joypads: in a 2-player
// game Luigi then plays with pad 2).
static uint32 *g_input_file;
static int g_input_file_n;

static void ReadInputFile(const char *path) {
  FILE *f = fopen(path, "r");
  if (!f) Die("can't read --input");
  int cap = 1 << 16;
  g_input_file = malloc(cap * sizeof(uint32));
  char line[256];
  while (fgets(line, sizeof(line), f)) {
    unsigned p1, p2 = 0;
    if (sscanf(line, "%x %x", &p1, &p2) < 1) continue;
    if (g_input_file_n == cap) g_input_file = realloc(g_input_file, (cap *= 2) * sizeof(uint32));
    g_input_file[g_input_file_n++] = (p1 & 0xfff) | (p2 & 0xfff) << 12;
  }
  fclose(f);
#ifdef RTL_TAS_INPUT
  g_rtl_tas_input = true;
#endif
}

// --random: xorshift32 input; a new button set every 1-32 frames.
static bool g_random_menus;
static uint32 RandomInput(const uint8 *ram, int frame, unsigned seed) {
  static uint32 state, held;
  static int until = -1;
  if (until < 0)
    state = seed * 2654435761u + 0x9E3779B9u | 1;
  // title: START; file/player select: A; still in game mode 00 (a hack's power-on screen that
  // waits for START: magdragons' warning): START.
  if (g_random_menus && ram[0x100] <= 0x0B)
    return (frame & 16) ? 0 : ram[0x100] == 0x07 || ram[0x100] == 0x00 ? 1u << 3 : 1u << 8;
  if (ram[0x100] == 0x0E && g_random_menus) {  // overworld: a step along some path, then A
    int phase = frame & 63, dir = (int)((frame >> 6) * 2654435761u >> 28) & 3;
    return phase < 6 ? 1u << (4 + dir) : (phase >= 40 && phase < 46) ? 1u << 8 : 0;
  }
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

// --time also counts the x86 instructions of the audio blocks where Linux allows it (this
// process's user-space instructions: steadier than the time on a busy machine), and lists
// the five slowest game frames (by those instructions, else by time), e.g. an AddmusicK
// hack's song changes.
static int OpenInstructionCounter(void) {
#ifdef __linux__
  struct perf_event_attr a;
  memset(&a, 0, sizeof(a));
  a.size = sizeof(a);
  a.type = PERF_TYPE_HARDWARE;
  a.config = PERF_COUNT_HW_INSTRUCTIONS;
  a.exclude_kernel = 1;
  a.exclude_hv = 1;
  return (int)syscall(SYS_perf_event_open, &a, 0, -1, -1, 0);
#else
  return -1;
#endif
}

static uint64 ReadCounter(int fd) {
  uint64 v = 0;
#ifdef __linux__
  if (fd >= 0 && read(fd, &v, sizeof(v)) != sizeof(v))
    v = 0;
#endif
  return v;
}

static uint64 HashBytes(uint64 h, const void *data, size_t n) {
  const uint8 *p = data;
  for (size_t i = 0; i < n; i++)
    h = (h ^ p[i]) * 1099511628211ull;
  return h;
}

static uint64 HashApu(const Apu *apu) {
  uint64 h = HashBytes(1469598103934665603ull, apu->ram, sizeof(apu->ram));
  const Spc *spc = apu->spc;
  h = HashBytes(h, &spc->a, offsetof(Spc, cyclesUsed) - offsetof(Spc, a));
  for (int i = 0; i < 3; i++)
    h = HashBytes(h, &apu->timer[i], sizeof(Timer));
  uint32 pos[2] = { apu->cycles, apu->cpuCyclesLeft };
  h = HashBytes(h, pos, sizeof(pos));
  h = HashBytes(h, apu->inPorts, sizeof(apu->inPorts));
  h = HashBytes(h, apu->outPorts, sizeof(apu->outPorts));
  h = HashBytes(h, &apu->romReadable, 1);
  h = HashBytes(h, &apu->dspAdr, 1);
  return HashBytes(h, apu->dsp->ram, sizeof(Dsp) - offsetof(Dsp, ram));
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
  fprintf(f, "P6\n%d %d\n255\n", g_dump_w, kPicH);
  for (int y = 0; y < kPicH; y++)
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

// --ram-hash-skip
static unsigned g_hash_skip[64][2];
static int g_hash_skip_n;
static bool g_hash_skip_stripe;
static uint64 HashRamMasked(const uint8 *ram) {
  static uint8 copy[0x20000];
  memcpy(copy, ram, sizeof(copy));
  if (g_hash_skip_stripe) {
    unsigned end = 0x1837D + (ram[0x1837B] | ram[0x1837C] << 8) + 1;
    if (end < 0x1977B)
      memset(copy + end, 0, 0x1977B - end);
  }
  for (int i = 0; i < g_hash_skip_n; i++)
    memset(copy + g_hash_skip[i][0], 0, g_hash_skip[i][1] - g_hash_skip[i][0]);
  return HashBytes(1469598103934665603ull, copy, sizeof(copy));
}

// --pure-rom: the hack's own bytes back where they were changed for compare mode.
static void PureRom(const uint8 *org, size_t size) {
  static const struct { uint32 addr, n; } kKeep[] = {
    {0x843B, 1},
    {0x801C, 1}, {0x8713, 4}, {0xFFEA, 2}, {0xFFFC, 2},  // FastROM hacks: run in banks $00-$7D
  };
  int restored = 0;
  for (uint32 off = 0; off < size && off < 0x3F0000; off++) {  // banks $00-$7D
    uint32 addr = (off >> 15) << 16 | 0x8000 | (off & 0x7FFF);
    uint8 *p = SnesRomPtr(addr);
    if (*p == org[off] || *p == 0)  // 0: a hook (BRK) the runner needs
      continue;
    bool keep = false;
    for (size_t k = 0; k < sizeof(kKeep) / sizeof(kKeep[0]); k++)
      keep |= addr >= kKeep[k].addr && addr < kKeep[k].addr + kKeep[k].n;
    if (!keep) {
      if (getenv("PURE_ROM_VERBOSE"))
        fprintf(stderr, "pure-rom: $%06X %02X -> %02X\n", addr, *p, org[off]);
      *p = org[off], restored++;
    }
  }
  fprintf(stderr, "pure-rom: %d bytes back as the hack has them\n", restored);
}

// --keep-mine
static unsigned g_keep_mine[32][2];
static int g_keep_mine_n;
static FixSnapshotForCompareFunc *g_keep_mine_org;
static uint8 g_keep_mine_ram[0x20000];  // the C code's values, also after a mismatch frame
static bool g_keep_mine_have;
static void KeepMineFixSnapshot(Snapshot *mine, Snapshot *theirs) {
  for (int i = 0; i < g_keep_mine_n; i++) {
    unsigned a = g_keep_mine[i][0], n = g_keep_mine[i][1] - a;
    memcpy(&theirs->ram[a], &mine->ram[a], n);
    memcpy(&g_keep_mine_ram[a], &mine->ram[a], n);
  }
  g_keep_mine_have = true;
  g_keep_mine_org(mine, theirs);
}
// After the frame: a mismatch frame is run again as the ROM's alone (its state is what
// continues), which would lose the C code's own RAM; it's put back.
static void KeepMineAfterFrame(void) {
  if (!g_keep_mine_have)
    return;
  for (int i = 0; i < g_keep_mine_n; i++)
    memcpy(&g_snes->ram[g_keep_mine[i][0]], &g_keep_mine_ram[g_keep_mine[i][0]],
           g_keep_mine[i][1] - g_keep_mine[i][0]);
  g_keep_mine_have = false;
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
  bool timing = false, modes = false, dump_ppu = false, apu_hash = false, ram_hash = false, pure_rom = false;
  const char *wav_path = NULL;
  int level = -1, powerup = -1, ow_trans = -1, exit_how = -1, submap_switch = -1;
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
  bool invincible = false, midway = false, read_sram = false, player_select_as_snes = false;
  int snes_cursor = 0;
  int save_at[8], nsave_at = 0;
  const char *dump_ram = NULL, *dump_aram = NULL;
#ifdef SMW_AMK
  bool amk_driver_set = false;  // else AMK_DRIVER=off|c|verify from the environment (tools/hack-survey)
#endif
  for (int i = 4; i < argc; i++) {
    if (!strcmp(argv[i], "--keep-mine") && i + 1 < argc) {
      for (const char *q = argv[++i]; *q && g_keep_mine_n < 32; ) {
        char *e;
        unsigned a = strtoul(q, &e, 16), b = *e == '-' ? strtoul(e + 1, &e, 16) : a + 1;
        if (b > a && b <= 0x20000)
          g_keep_mine[g_keep_mine_n][0] = a, g_keep_mine[g_keep_mine_n++][1] = b;
        q = *e == ',' ? e + 1 : e + strlen(e);
      }
      continue;
    }
    if (!strcmp(argv[i], "--ram-hash-skip") && i + 1 < argc) {
      for (const char *q = argv[++i]; *q && g_hash_skip_n < 64; ) {
        char *e;
        if (!strncmp(q, "stripe", 6)) {
          g_hash_skip_stripe = true;
          q += 6 + (q[6] == ',');
          continue;
        }
        unsigned a = strtoul(q, &e, 16), b = *e == '-' ? strtoul(e + 1, &e, 16) : a + 1;
        if (b > a && b <= 0x20000)
          g_hash_skip[g_hash_skip_n][0] = a, g_hash_skip[g_hash_skip_n++][1] = b;
        q = *e == ',' ? e + 1 : e + strlen(e);
      }
      continue;
    }
    if (!strcmp(argv[i], "--pure-rom")) {
      pure_rom = true;
      continue;
    }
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
    } else if (!strcmp(argv[i], "--submap-switch") && i + 1 < argc) {  // TestSubmapSwitch_BeforeFrame
      submap_switch = atoi(argv[++i]);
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
    } else if (!strcmp(argv[i], "--trace-spawns")) {  // sprites loaded from the level's list: where they start (stderr)
      g_trace_spawns = true;
#endif
    } else if (!strcmp(argv[i], "--pin-player") && i + 1 < argc) {
      if (sscanf(argv[++i], "%d,%d", &pin_x, &pin_y) != 2) Die("bad --pin-player");
    } else if (!strcmp(argv[i], "--ride") && i + 1 < argc) {
      if (sscanf(argv[++i], "%d,%d", &ride_speed, &ride_y) != 2) Die("bad --ride");
    } else if (!strcmp(argv[i], "--invincible")) {
      invincible = true;
    } else if (!strcmp(argv[i], "--midway")) {  // levels entered at their midway point (TestMidway_BeforeFrame)
      midway = true;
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
    } else if (!strcmp(argv[i], "--player-select-as-snes")) {
      player_select_as_snes = true;
    } else if (!strcmp(argv[i], "--input") && i + 1 < argc) {
      ReadInputFile(argv[++i]);
    } else if (!strcmp(argv[i], "--read-sram")) {
      read_sram = true;
    } else if (!strcmp(argv[i], "--save-at") && i + 1 < argc && nsave_at < 8) {
      save_at[nsave_at++] = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--random-menus")) {
      g_random_menus = true;
    } else if (!strcmp(argv[i], "--wav") && i + 1 < argc) {
      wav_path = argv[++i];
    } else if (!strcmp(argv[i], "--dump-ram") && i + 1 < argc) {
      dump_ram = argv[++i];
    } else if (!strcmp(argv[i], "--dump-aram") && i + 1 < argc) {
      dump_aram = argv[++i];
    } else if (!strcmp(argv[i], "--yoshi-swap") && i + 1 < argc) {
      yoshi_swap = (int)strtol(argv[++i], NULL, 16);
    } else if (!strcmp(argv[i], "--dsp-log") && i + 1 < argc) {
#ifdef DSP_WRITE_LOG
      DspLogOpen(argv[++i]);
#else
      Die("--dsp-log needs a build with -DDSP_WRITE_LOG (tools/amk-driver-check.sh)");
#endif
    } else if (!strcmp(argv[i], "--apu-hash")) {
      apu_hash = true;
    } else if (!strcmp(argv[i], "--ram-hash")) {
      ram_hash = true;
    } else if (!strcmp(argv[i], "--dump-ppu")) {
      dump_ppu = true;
    } else if (!strcmp(argv[i], "--no-sprites")) {
      g_no_sprites = true;
    } else if (!strcmp(argv[i], "--modes")) {
      modes = true;
#ifdef PPU_WIDE
    } else if (!strcmp(argv[i], "--wide") && i + 1 < argc) {
      wide = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--wide-from") && i + 1 < argc) {  // the setting goes on at that frame
      wide = 0, wide_from = atoi(argv[++i]);
    } else if (!strcmp(argv[i], "--wide-at") && i + 1 < argc && nwide_at < 16) {  // switched mid-run (the 3DS menu's DISPLAY)
      if (sscanf(argv[++i], "%d:%d", &wide_at[nwide_at].frame, &wide_at[nwide_at].on) != 2)
        Die("bad --wide-at");
      nwide_at++;
#endif
    } else if (!strcmp(argv[i], "--time")) {
      timing = true;
#ifdef SMW_AMK
    } else if (!strcmp(argv[i], "--amk-driver") && i + 1 < argc) {  // AddmusicK: off (SPC700), c, verify
      i++;
      g_amk_driver_mode = !strcmp(argv[i], "off") ? 0 : !strcmp(argv[i], "verify") ? 2 : 1;
      amk_driver_set = true;
#endif
    } else {
      Die("bad argument");
    }
  }

#ifdef SMW_AMK
  const char *amk_env = getenv("AMK_DRIVER");
  if (!amk_driver_set && amk_env && *amk_env)
    g_amk_driver_mode = !strcmp(amk_env, "off") ? 0 : !strcmp(amk_env, "verify") ? 2 : 1;
#endif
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
#ifdef SMW_LM_OLD
  extern bool g_rom_alone;  // smw_cpu_infra.c: the ROM alone, as on a console (--pure-rom)
  g_rom_alone = pure_rom && rom && theirs;
#endif
  if (SnesInit(rom, (int)rom_size) == NULL) Die("SnesInit failed");
  if (pure_rom && rom && theirs)
    PureRom(rom, rom_size);
  if (read_sram)
    RtlReadSram();
  if (g_keep_mine_n && rom_path) {
    static RtlGameInfo info;
    info = *g_rtl_game_info;
    g_keep_mine_org = info.fix_snapshot_for_compare;
    info.fix_snapshot_for_compare = &KeepMineFixSnapshot;
    g_rtl_game_info = &info;
  }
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
  double ppu_seconds = 0, audio_seconds = 0;
  int insn_fd = timing ? OpenInstructionCounter() : -1;

  uint64 slow_insns[5] = { 0 };
  double slow_ms[5] = { 0 };
  int slow_frame[5] = { 0 };
  uint64 audio_insns = 0;
  for (int frame = 0; frame < frames; frame++) {
    uint32 input = 0;
    for (int i = 0; i < npresses; i++)
      if (frame >= presses[i].from && frame <= presses[i].to)
        input |= 1u << presses[i].bit;
    if (random_from >= 0 && frame >= random_from)
      input = RandomInput(g_snes->ram, frame, random_seed);
    if (g_input_file)
      input = frame < g_input_file_n ? g_input_file[frame] : 0;
    if (level >= 0)
      TestLevel_BeforeFrame(g_snes->ram, level);
    if (ow_trans >= 0)
      TestOverworld_BeforeFrame(g_snes->ram, ow_trans);
    if (submap_switch >= 0)
      TestSubmapSwitch_BeforeFrame(g_snes->ram, submap_switch);
    if (exit_how >= 0)
      TestExit_BeforeFrame(g_snes->ram, exit_how);
    if (powerup >= 0)
      TestPowerup_BeforeFrame(g_snes->ram, powerup);
    if (midway)
      TestMidway_BeforeFrame(g_snes->ram);
    if (fly)
      input = TestFly_Input(g_snes->ram, input);
    for (int i = 0; i < nsave_at; i++)
      if (save_at[i] == frame) {
        void SaveGame(void);
        SaveGame();
      }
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
    for (int j = 0; j < nwide_at; j++)
      if (frame == wide_at[j].frame)
        g_wide_setting = wide_at[j].on != 0;
#endif
#ifdef SMW_LUIGI
    if (player_select_as_snes && !rom_path) {
      // The port's player select has three rows (MARIO GAME / LUIGI GAME / 2 PLAYER GAME),
      // the game's two (1 PLAYER / 2 PLAYER): the cursor moves as on the SNES (the presses
      // this frame's logic sees, HandleMenuCursor), shown on the port's row 0 or 2.
      uint8 *r = g_snes->ram;
      if (r[0x100] != 0x0A) {
        snes_cursor = 0;
      } else {
        uint8 p1 = r[0x16], p2 = r[0x18];
        if (!((p1 & 0x90) || (p2 & 0x80)) && ((p1 | (p1 & 0x20) >> 3) & 0x0C)) {
          snes_cursor ^= 1;
          r[0x1B91] = 0xFF;  // the blink counter restarts on a move (0 after the routine's ++)
        }
        r[0x16] = p1 & ~0x2C;  // no move in the port's own three-row menu
        r[0x1B92] = snes_cursor ? 2 : 0;
      }
    }
#endif
    uint64 g0 = ReadCounter(insn_fd);
    struct timespec gt0, gt1;
    clock_gettime(CLOCK_MONOTONIC, &gt0);
#ifdef DSP_WRITE_LOG
    g_dsp_log_in_frame = 2;
#endif
#ifdef PPU_WIDE
    if (g_trace_spawns)
      TraceSpawns_Before();
#endif
    RtlRunFrame(input | (g_input_file ? 3u : 1u) << 30);  // --input: both pads plugged in, as in the reference
#ifdef PPU_WIDE
    if (g_trace_spawns)
      TraceSpawns_After(frame);
#endif
#ifdef DSP_WRITE_LOG
    g_dsp_log_in_frame = 0;
#endif
    clock_gettime(CLOCK_MONOTONIC, &gt1);
    if (timing) {  // the slowest game frames (an AddmusicK song change: its upload)
      double ms = (gt1.tv_sec - gt0.tv_sec) * 1e3 + (gt1.tv_nsec - gt0.tv_nsec) * 1e-6;
      uint64 n = insn_fd >= 0 ? ReadCounter(insn_fd) - g0 : (uint64)(ms * 1e3);  // else microseconds
      for (int k = 0; k < 5; k++)
        if (n > slow_insns[k]) {
          memmove(slow_insns + k + 1, slow_insns + k, (4 - k) * sizeof(slow_insns[0]));
          memmove(slow_ms + k + 1, slow_ms + k, (4 - k) * sizeof(slow_ms[0]));
          memmove(slow_frame + k + 1, slow_frame + k, (4 - k) * sizeof(slow_frame[0]));
          slow_insns[k] = n, slow_ms[k] = ms, slow_frame[k] = frame;
          break;
        }
    }
    if (g_keep_mine_n && rom_path)
      KeepMineAfterFrame();
#ifdef PPU_WIDE
    if (trace_wide)
      fprintf(stderr, "wide %d l %d r %d cam %d bg1 %d bg2 %d bg3 %d owl %d pcx %d t %d b %d camy %d mode %d nmi %d\n",
              frame, g_wide_l, g_wide_r,
              g_snes->ram[0x1A] | g_snes->ram[0x1B] << 8, g_my_ppu->hScroll[0], g_my_ppu->hScroll[1],
              g_my_ppu->hScroll[2], g_wide_ow_l, g_wide_portrait_cx, g_wide_t, g_wide_b,
              (int16)(g_snes->ram[0x1C] | g_snes->ram[0x1D] << 8), g_snes->ram[0x100], g_snes->ram[0xD9B]);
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
#ifdef DSP_WRITE_LOG
      g_dsp_log_block++;
#endif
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
    if (g_no_sprites)
      g_my_ppu->screenEnabled[0] &= ~0x10, g_my_ppu->screenEnabled[1] &= ~0x10;
    g_rtl_game_info->draw_ppu_frame();
#ifdef PPU_FAST_RENDERER
    PpuFast_RenderCapturedFrame(g_my_ppu);  // the 3DS build's CPU path: capture, then replay
#endif
    clock_gettime(CLOCK_MONOTONIC, &t1);
    ppu_seconds += (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
    uint64 i0 = ReadCounter(insn_fd);
    clock_gettime(CLOCK_MONOTONIC, &t0);
    RtlRenderAudio(audio, 534, 2);  // keep the sound driver in step, deterministically
#ifdef DSP_WRITE_LOG
    g_dsp_log_block++;
#endif
    clock_gettime(CLOCK_MONOTONIC, &t1);
    audio_insns += ReadCounter(insn_fd) - i0;
    audio_seconds += (t1.tv_sec - t0.tv_sec) + (t1.tv_nsec - t0.tv_nsec) * 1e-9;
    if (wav) memcpy(wav + (size_t)frame * 534 * 2, audio, sizeof(audio));

    fprintf(out, "%d %016llx", frame, (unsigned long long)HashFrame(pixels, kPicH, kPicW * 4));
    if (apu_hash)
      fprintf(out, " a%016llx", (unsigned long long)HashApu(g_snes->apu));
    if (ram_hash)
      fprintf(out, " r%016llx", (unsigned long long)(g_hash_skip_n || g_hash_skip_stripe ? HashRamMasked(g_snes->ram) :
                                    HashBytes(1469598103934665603ull, g_snes->ram, 0x20000)));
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
  if (dump_aram) {
    FILE *f = fopen(dump_aram, "wb");
    if (!f || fwrite(g_snes->apu->ram, 1, 0x10000, f) != 0x10000) Die("can't write the ARAM dump");
    fclose(f);
  }
  if (timing)
    printf("PPU: %.3f ms/frame average over %d frames\n", ppu_seconds * 1000 / frames, frames);
  if (timing)  // the sound driver + DSP per 534-sample block (drawn frames only)
    printf("audio: %.3f ms/frame average%s", audio_seconds * 1000 / frames, insn_fd >= 0 ? "," : "\n");
  if (timing && insn_fd >= 0)
    printf(" %.0f x86 instructions/frame\n", (double)audio_insns / frames);
  if (timing) {
    printf("slowest game frames:");
    for (int k = 0; k < 5 && slow_insns[k]; k++)
      printf(" %d (%.2f ms, %.1f M x86 instructions)", slow_frame[k], slow_ms[k], slow_insns[k] / 1e6);
    printf("\n");
  }
#ifdef AMK_CHECK
  AmkC_CheckSummary();
#endif
#ifdef SPC_DC_STATS  // the SPC700's instructions run (snes/spc.c, spc_decode.h)
  {
    extern uint64_t g_spc_stats_ins;
    uint32_t peak, max, flushes, kills, revives, bytes;
    uint64_t steps = 0, plain = 0;
#ifdef SPC_DECODE_CACHE
    spc_dcStats(&peak, &max, &flushes, &kills, &revives, &steps, &plain, &bytes);
#endif
    printf("spc700: %.0f instructions/frame\n", (double)(g_spc_stats_ins + steps + plain) / frames);
  }
#endif
#ifdef SPC_DECODE_CACHE
  {  // the SPC700's decode cache (snes/spc_decode.h; the counts of instructions: SPC_DC_STATS builds)
    uint32_t peak, max, flushes, kills, revives, bytes;
    uint64_t steps, plain;
    spc_dcStats(&peak, &max, &flushes, &kills, &revives, &steps, &plain, &bytes);
    if (bytes)
      printf("spc cache: %u of %u SdIns used at the most, emptied %u times, %u written over (%u decoded again in place); "
             "%llu instructions decoded, %llu plain\n", peak, max, flushes, kills, revives,
             (unsigned long long)steps, (unsigned long long)plain);
  }
#endif
#ifdef SMW_AMK
  if (g_amk_drv_stats.ticks_c | g_amk_drv_stats.ticks_emulated | g_amk_drv_stats.verify_ticks)
    printf("amk driver: %u ticks in C, %u on the SPC700; verified %u, %u differed; %u run again (ports)\n",
           g_amk_drv_stats.ticks_c, g_amk_drv_stats.ticks_emulated, g_amk_drv_stats.verify_ticks,
           g_amk_drv_stats.verify_mismatch, g_amk_drv_stats.reruns);
#endif
#ifdef DSP_WRITE_LOG
  if (g_dsp_log && fclose(g_dsp_log) != 0)
    Die("writing the DSP log failed");
  g_dsp_log = NULL;
#endif
#ifdef PPU_WIDE
  if (g_trace_spawns)
    fprintf(stderr, "spawns %d in view %d (inside the SNES's window too: %d)\n", g_ts_total, g_ts_in_view, g_ts_snes);
#endif
  return 0;
}
