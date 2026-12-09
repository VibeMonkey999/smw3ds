// The C AddmusicK driver against the emulated SPC700 on made-up input (tools/amk-driver/fuzz.sh).
//
//   drv_fuzz SEED ITERATIONS BLOCKS SNAP...
//
// Each iteration starts from one of the snapshots (an AMK_DRIVER_VERIFY build's AMK_DRV_SNAP:
// ARAM, DSP registers, ports with the SPC700 in the engine's main loop), lets the driver
// recognise the engine, then writes made-up VCMD streams into 1-4 playing channels (every
// command with sensible parameters: subroutines, loop sections, remote code of all types,
// hot patches, arpeggios, pitch bends, echo, noise, ...) and changes the input ports at
// random (sound effects, $1DFA commands, songs, fade-out, speed-up) while BLOCKS audio blocks
// run in verify mode: every tick in C is compared with the SPC700's (smw_amk_driver.c prints
// the differences). Prints per iteration only when a tick differed; a summary at the end.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <setjmp.h>
#include "types.h"
#include "snes/apu.h"
#include "snes/spc.h"
#include "snes/dsp.h"
#include "smw_amk_driver.h"

void getProcessorStateSpc(Apu *a, char *line) { (void)a, line[0] = 0; }  // (apu.c's trace)

static Apu *apu;
static uint8 *snaps[4096];
static int nsnaps;
static uint32 rng = 1;

static uint32 Rand(void) {
  rng ^= rng << 13, rng ^= rng >> 17, rng ^= rng << 5;
  return rng;
}
static int R(int n) { return (int)(Rand() % (uint32)n); }

static uint16 wp;  // where the generator writes
static void B(int v) { apu->ram[wp++] = (uint8)v; }

static const AmkVersion *FindVersion(void);
static const AmkVersion *cur_ver;

static void Block(void) {
  int16 buf[534 * 2];
  AmkDrv_RenderBlock(apu);
  dsp_getSamples(apu->dsp, buf, 534);
}

// The snapshot's state, the SPC700 waiting in the main loop, the engine recognised.
static bool LoadState(const uint8 *s) {
  memcpy(apu->ram, s, 0x10000);
  dsp_reset(apu->dsp);  // (its echo position too: the last iteration's echo length can be longer)
  for (int r = 0; r < 128; r++)
    if (r != 0x4c && r != 0x5c)
      dsp_write(apu->dsp, r, s[0x10000 + r]);
  memcpy(apu->inPorts, s + 0x10080, 4);
  apu->dspAdr = apu->ram[0xf2];
  apu_cpuWrite(apu, 0xf1, 0x00);
  apu_cpuWrite(apu, 0xfa, 0x10);
  apu_cpuWrite(apu, 0xf1, 0x01);
  apu->romReadable = false;
  uint16 ml = 0;
  for (uint32 a = 0x400; a < 0x2000; a++) {
    if (!memcmp(apu->ram + a, "\xeb\xfd\xf0\xfc", 4)) {
      ml = a;
      break;
    }
  }
  if (!ml || !(cur_ver = FindVersion()))
    return false;
  Spc *spc = apu->spc;
  spc->pc = ml, spc->sp = 0xcf, spc->p = false, spc->a = spc->x = spc->y = 0;
  spc->stopped = false;
  AmkDrv_Reset();
  for (int i = 0; i < 300; i++) {  // the SPC700 until it waits in the main loop at a block's end
    Block();
    if (AmkDrv_InC())
      return true;
    if (!strcmp(AmkDrv_Status(), "SPC700"))
      break;
  }
  if (getenv("FUZZ_DEBUG"))
    fprintf(stderr, "drv_fuzz: not in C: '%s', SPC700 at $%04x\n", AmkDrv_Status(), apu->spc->pc);
  return false;
}

// --- Made-up VCMD streams ---

static uint16 region, region_end;  // where they go (away from the echo buffer)
static uint16 side;                // the next subroutine / remote code stream (0x100 each)

static void Note(bool length) {
  if (length) {
    B(1 + R(0x30));
    if (R(2))
      B(R(0x80));
  }
  int k = R(20);
  if (k < 14) B(0x80 + R(0x46));
  else if (k < 16) B(0xc6);
  else if (k < 19) B(0xc7);
  else B(0xd0 + R(10));
}

static void Command(int depth, bool remote);

// A subroutine (notes and commands, then $00) or remote code (commands, then $00).
static uint16 GenSide(int depth, bool remote) {
  if (side + 0x100 > region_end)
    return 0;
  uint16 save = wp, at = side;
  side += 0x100;
  wp = at;
  int n = 1 + R(remote ? 3 : 4);
  for (int i = 0; i < n; i++) {
    if (remote || R(3) == 0)
      Command(depth, remote);
    else
      Note(i == 0 || R(2));
  }
  if (!remote)
    Note(true);
  B(0);
  wp = save;
  return at;
}

// One command with its parameters (in remote code: no loops or arpeggios there).
static void Command(int depth, bool remote) {
  static const uint8 kSafeDsp[] = { 0x00, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06, 0x07, 0x10, 0x11, 0x15,
                                    0x16, 0x17, 0x0c, 0x1c, 0x2d, 0x3d, 0x4d, 0x0d, 0x0f, 0x1f };
  uint8 max_edl = apu->ram[0x38d];
  for (;;) {
    static const uint8 kOften[] = { 0xe6, 0xe9, 0xfb, 0xfc, 0xf4 };  // the structure (readahead)
    int c = R(4) ? 0xda + R(0x25) : kOften[R(sizeof(kOften))];
    switch (c) {
    case 0xda: B(c); B(R(8) ? R(30) : R(3) ? 30 + R(4) : 0x80 + R(0x60)); return;
    case 0xdb: B(c); B(R(256)); return;
    case 0xdc: B(c); B(R(40)); B(R(0x15)); return;
    case 0xde: B(c); B(R(8)); B(R(256)); B(R(256)); return;
    case 0xe0: case 0xe7: case 0xee: B(c); B(R(256)); return;
    case 0xe1: case 0xe8: B(c); B(R(40)); B(R(256)); return;
    case 0xe2: B(c); B(0x18 + R(0x50)); return;
    case 0xe3: B(c); B(R(40)); B(0x18 + R(0x50)); return;
    case 0xe4: B(c); B(R(25) - 12); return;
    case 0xe5: B(c); B(R(8)); B(R(256)); B(R(256)); return;
    case 0xe6:
      if (remote || depth > 0) continue;
      B(c); B(R(2) ? 0 : 1 + R(3)); return;
    case 0xe9: {
      if (remote || depth > 0) continue;
      uint16 s = GenSide(depth + 1, false);
      if (!s) continue;
      B(c); B(s & 0xff); B(s >> 8); B(1 + R(3)); return;
    }
    case 0xea: B(c); B(R(40)); return;
    case 0xeb: case 0xec: B(c); B(R(8)); B(1 + R(12)); B(R(25)); return;
    case 0xed: B(c); B(R(256)); B(R(256)); return;
    case 0xef: B(c); B(R(256)); B(R(0x80)); B(R(0x80)); return;
    case 0xf1: B(c); B(R(max_edl + 1)); B(R(256)); B(R(3)); return;
    case 0xf2: B(c); B(R(40)); B(R(0x80)); B(R(0x80)); return;
    case 0xf3: B(c); B(R(32)); B(R(256)); return;
    case 0xf4: { int s; do s = R(10); while (s == 4); B(c); B(s); return; }
    case 0xf5: B(c); for (int i = 0; i < 8; i++) B(R(256)); return;
    case 0xf6: B(c); B(kSafeDsp[R(sizeof(kSafeDsp))]); B(R(256)); return;
    case 0xf8: B(c); B(R(32)); return;
    case 0xf9: B(c); B(R(256)); B(R(256)); return;
    case 0xfa: {
      int k = R(10);
      B(c);
      if (k == 0) { B(0x7f); B(R(8)); }
      else if (k == 1) { B(0xfe); int n = R(3); for (int i = 0; i < n; i++) B(0x80 | R(256)); B(R(0x80)); }
      else { int s; do s = R(7); while (s == 5); B(s); B(s == 4 ? (R(2) ? 0 : R(max_edl + 1)) : R(256)); }
      return;
    }
    case 0xfb:
      if (remote) continue;
      B(c);
      if (R(3)) { int n = R(5); B(n); B(1 + R(8)); for (int i = 0; i < n; i++) B(R(3) ? R(25) - 12 : 0x80); }
      else { B(0x80 | R(2)); B(1 + R(8)); B(R(13)); }
      return;
    case 0xfc: {
      if (depth > 1) continue;
      static const uint8 kTypes[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8, 0xff };
      int t = kTypes[R(sizeof(kTypes))];
      uint16 a = R(5) ? GenSide(depth + 1, true) : 0;
      if (!a) a = 0x0100 | R(256);  // $01xx: GAIN xx
      B(c); B(a & 0xff); B(a >> 8); B(t); B(R(16)); return;
    }
    case 0xdf: case 0xf0: case 0xfd: case 0xfe: B(c); return;
    default: continue;  // $DD, $F7, $FF: not as commands
    }
  }
}

// New track data for 1-4 playing channels, read from their next tick on.
static void Inject(void) {
  uint8 *ram = apu->ram;
  int n = 1 + R(4);
  for (int k = 0; k < n; k++) {
    int x = R(8) * 2;
    if (!ram[0x31 + x])
      continue;
    uint16 at = wp = (uint16)(region + 0x180 * k);
    if (R(2)) {  // the hot patches of a newer song: e.g. readahead into subroutines
      B(0xfa); B(0x7f); B(R(2) ? 1 : R(8));
    }
    int items = 4 + R(12);
    for (int i = 0; i < items; i++) {
      if (R(3) == 0) {
        Command(0, false);
      } else {
        Note(i == 0 || R(2));
        if (R(8) == 0) {  // a pitch bend right after the note
          B(0xdd); B(R(4)); B(1 + R(8)); B(0x80 + R(0x46));
        }
      }
    }
    Note(true);
    B(0);
    ram[0x30 + x] = at & 0xff, ram[0x31 + x] = at >> 8;
    ram[0x70 + x] = 1;
  }
}

static uint8 PortValue(int port) {
  switch (port) {
  case 0: {
    int k = R(10);
    if (k < 4) return 1 + R(0x40);
    if (k == 4) return 0x80 | R(4);
    if (k == 5) { static const uint8 p[] = { 0x11, 0x12, 0x2c }; return p[R(3)]; }
    return 0;
  }
  case 1: return R(3) ? R(10) : 0;
  case 2: {
    int k = R(10);
    if (k == 0) return apu->ram[0x06];  // (only the song that's loaded: other numbers
    if (k == 1) return 0x80;             // point to data that isn't there)
    return 0;
  }
  default:  // (an engine built with !PSwitchIsSFX: $80+ plays the P-switch song as SFX)
    if (cur_ver && strstr(cur_ver->name, "PSW") && R(6) == 0)
      return 0x80 | R(0x80);
    return R(2) ? 1 + R(0x40) : 0;
  }
}

// The engine's code without its gates and data pointers (as smw_amk_driver.c recognises it):
// unchanged? (Made-up data can set the echo buffer over it, or jump into ARAM.)
static uint32 CodeHash(const AmkVersion *v) {
  uint32 h = 2166136261u;
  const uint16 *m = v->masks;
  for (uint32 a = 0x400; a < v->code_end; a++) {
    if (*m && a == *m) {
      a++, m++;
      continue;
    }
    h = (h ^ apu->ram[a]) * 16777619u;
  }
  return h;
}

static const AmkVersion *FindVersion(void) {
  const AmkVersion *const lists[] = { kAmkVersions108, kAmkVersions109 };
  for (int i = 0; i < 2; i++)
    for (const AmkVersion *v = lists[i]; v->name; v++)
      if (CodeHash(v) == v->hash)
        return v;
  return NULL;
}

static uint8 *Load(const char *fn) {
  FILE *f = fopen(fn, "rb");
  if (!f)
    return NULL;
  uint8 *s = malloc(0x10084);
  size_t n = fread(s, 1, 0x10084, f);
  fclose(f);
  if (n != 0x10084) {
    free(s);
    return NULL;
  }
  return s;
}

// --replay FILE.tick (an AMK_DRIVER_VERIFY build's AMK_VERIFY_DUMP): that tick in C and on
// the SPC700 again; prints what differs and the SPC700's path (TRACE=1: every instruction's
// address, else the addresses it jumped to).
static int Replay(const char *fn) {
  FILE *f = fopen(fn, "rb");
  static uint8 st[0x10085], before[0x10000], after_c[0x10000];
  static uint32 wcyc[256];
  if (!f || fread(st, 1, sizeof(st), f) != sizeof(st)) {
    fprintf(stderr, "can't read %s\n", fn);
    return 1;
  }
  fclose(f);
  memcpy(apu->ram, st, 0x10000);
  for (int r = 0; r < 128; r++)
    dsp_write(apu->dsp, r, st[0x10000 + r]);
  memcpy(apu->inPorts, st + 0x10080, 4);
  uint8 y = st[0x10084];
  const AmkVersion *ver = FindVersion();
  if (!ver) {
    fprintf(stderr, "no known version\n");
    return 1;
  }
  printf("%s, y = %d\n", ver->name, y);
  static AmkCtx c;
  c.ram = apu->ram, c.apu = apu, c.ver = ver, c.ndsp = 0, c.ports_written = 0, c.dsp_adr_set = false, c.cyc = 0;
  memset(c.dsp_written, 0, sizeof(c.dsp_written));
  memcpy(before, apu->ram, 0x10000);
  if (setjmp(c.unsupported)) {
    printf("C: unsupported\n");
    memcpy(apu->ram, before, 0x10000);
  } else {
    ver->tick(&c, y);
  }
  memcpy(after_c, apu->ram, 0x10000);
  memcpy(apu->ram, before, 0x10000);
  Spc *spc = apu->spc;
  apu->timer[0].counter = y;
  spc->pc = ver->main_loop, spc->sp = 0xcf, spc->p = false;
  apu->hist.count = 0;
  bool trace = getenv("TRACE") != NULL;
  int steps = 0;
  uint16 last = spc->pc;
  uint32 cyc = 0;
  printf("SPC700:");
  do {
    uint16 pc = spc->pc;
    if (trace)
      printf(" %04x:%u", pc, cyc);
    else if (pc < last || pc > last + 3)
      printf(" %04x", pc);
    last = pc;
    int h = apu->hist.count;
    uint32 start = cyc;
    cyc += spc_runOpcode(spc);
    for (; h < (int)apu->hist.count && h < 256; h++)
      wcyc[h] = start;
  } while (spc->pc != ver->main_loop && ++steps < 200000);
  printf("\nSPC700 cycles %u, C %u\n", cyc, c.cyc);
  for (uint32 a = 0; a < 0x10000; a++)
    if (apu->ram[a] != after_c[a] && !(a >= 0x100 && a < 0x1d0) && !(a >= 0xf0 && a < 0x100))
      printf("ARAM $%04x: C %02x, SPC700 %02x (before %02x)\n", a, after_c[a], apu->ram[a], before[a]);
  int n = apu->hist.count, k = 0;
  for (int i = 0; i < n; i++)
    if (apu->hist.addr[i] < 0x80)
      apu->hist.addr[k] = apu->hist.addr[i], apu->hist.val[k] = apu->hist.val[i], wcyc[k++] = wcyc[i];
  printf("DSP writes: C %d, SPC700 %d\n", c.ndsp, k);
  for (int i = 0; i < (k > c.ndsp ? k : c.ndsp); i++) {
    printf("  %3d: C %02x=%02x @%u  SPC700 %02x=%02x @%u%s\n", i, i < c.ndsp ? c.dsp_adr[i] : 0, i < c.ndsp ? c.dsp_val[i] : 0,
           i < c.ndsp ? c.dsp_cyc[i] : 0, i < k ? apu->hist.addr[i] : 0, i < k ? apu->hist.val[i] : 0, i < k ? wcyc[i] : 0,
           (i < c.ndsp && i < k && c.dsp_adr[i] == apu->hist.addr[i] && c.dsp_val[i] == apu->hist.val[i] &&
            c.dsp_cyc[i] == wcyc[i]) ? "" : "  <--");
  }
  return 0;
}

int main(int argc, char **argv) {
  if (argc == 3 && !strcmp(argv[1], "--replay")) {
    apu = apu_init();
    apu_reset(apu);
    apu->romReadable = false;
    return Replay(argv[2]);
  }
  if (argc < 5) {
    fprintf(stderr, "usage: drv_fuzz SEED ITERATIONS BLOCKS SNAP...\n");
    return 1;
  }
  rng = (uint32)strtoul(argv[1], NULL, 0) * 2654435761u + 1;
  int iters = atoi(argv[2]), blocks = atoi(argv[3]);
  for (int i = 4; i < argc && nsnaps < 4096; i++)
    if ((snaps[nsnaps] = Load(argv[i])))
      nsnaps++;
  if (!nsnaps) {
    fprintf(stderr, "no snapshots\n");
    return 1;
  }
  apu = apu_init();
  apu_reset(apu);
  g_amk_driver_mode = 2;
  int bad_iters = 0, skipped = 0, code_changed = 0;
  for (int it = 0; it < iters; it++) {
    int si = R(nsnaps);
    if (!LoadState(snaps[si])) {
      skipped++;
      continue;
    }
    // The made-up data goes where the echo buffer isn't (ESA $6D, EDL $7D).
    uint32 esa = snaps[si][0x10000 + 0x6d] << 8, edl = (snaps[si][0x10000 + 0x7d] & 15) * 0x800;
    region = 0x9000;
    if (esa < 0x9000 + 0x3000 && esa + (edl ? edl : 4) > 0x9000)
      region = 0x5000;
    region_end = region + 0x3000;
    side = region + 0x600;
    uint32 bad0 = g_amk_drv_stats.verify_mismatch;
    if (R(4))
      Inject();
    for (int b = 0; b < blocks; b++) {
      for (int p = 0; p < 4; p++)
        if (R(16) == 0)
          apu->inPorts[p] = PortValue(p);
      if (R(12) == 0) {
        side = region + 0x600;
        Inject();
      }
      uint32 emu0 = g_amk_drv_stats.ticks_emulated;
      Block();
      // A tick on the SPC700 (made-up data that jumps into ARAM or the hack's code, an echo
      // buffer moved): what follows can be anything. The next iteration.
      if (g_amk_drv_stats.ticks_emulated != emu0)
        break;
      if (CodeHash(cur_ver) != cur_ver->hash) {
        code_changed++;
        break;
      }
    }
    if (g_amk_drv_stats.verify_mismatch != bad0) {
      bad_iters++;
      fprintf(stderr, "drv_fuzz: iteration %d (snapshot %s): %u ticks differed\n", it, argv[4 + si],
              g_amk_drv_stats.verify_mismatch - bad0);
    }
  }
  if (code_changed)
    printf("drv_fuzz: %d iterations stopped: the engine's code changed\n", code_changed);
  printf("drv_fuzz: %d iterations (%d skipped), %u ticks in C, %u on the SPC700, %u verified, %u differed, %d iterations with differences\n",
         iters, skipped, g_amk_drv_stats.ticks_c, g_amk_drv_stats.ticks_emulated, g_amk_drv_stats.verify_ticks,
         g_amk_drv_stats.verify_mismatch, bad_iters);
  return bad_iters != 0;
}
