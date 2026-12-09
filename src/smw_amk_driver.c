// AddmusicK's SPC700 sound driver in C (SMW_AMK; the development notes, 2026-12-05).
//
// AddmusicK (AMK) hacks bring their own SPC700 sound engine. smw_amk.c runs it on the
// emulated SPC700 (spc.c) and DSP (dsp.c); on an Old 3DS the SPC700 alone takes ~4 ms of
// every 16.7 ms audio block, which the unmodified game doesn't pay (upstream's C sound
// player, smw_spc_player.c, drives the same DSP from C). This file does the same for
// AddmusicK: the engine's work per timer tick in C (smw_amk_drv_*.c, one port per
// family of AMK versions), driving the DSP directly.
//
// How it fits with the emulated SPC700:
// - The C ports keep all of the engine's state where the engine keeps it, in ARAM (its
//   variables at $0000-$03FF): the C driver and the emulated SPC700 can take turns at any
//   timer tick. The SPC700 waits in the engine's main loop ("MOV Y,$FD; BEQ") between
//   ticks; there the C driver takes over and the SPC700 stays parked.
// - Each tick (timer 0, every 2 ms) the C port does what the engine's main loop does. Its
//   DSP and port writes are buffered and applied at the end; whatever it doesn't do
//   (song uploads, data it doesn't know) undoes the tick (ARAM $0000-$03FF restored) and
//   the SPC700 runs that tick instead, until it waits in the main loop again.
// - Song uploads (the hack's 65816 code in step with the APU, smw_amk.c) run on the
//   SPC700 as before: the C driver notices that the APU ran without it and checks the
//   engine's code again before it takes over.
// - The engine is recognised by its code bytes (AmkVersion: a hash over the code without
//   the bytes that point to the hack's own data). Anything else: the SPC700 plays, as
//   before.
// - Timing: the timers run as on the SPC700 and the main loop's polling of the timer is
//   kept (every 7 cycles), so a tick starts on the same cycle as on the SPC700. A tick in C
//   takes no time, so its DSP writes all land at the tick's start (on the SPC700 they
//   spread over the ~0.1-2 ms the engine needs): the same writes in the same order, at
//   most a few dozen samples earlier.
//
// AddmusicK: by Kipernal (2012-2014), later versions by others (Vitor Vilela, KevinM,
// KungFuFurby: AddMusicKFF, github.com/KungFuFurby/AddMusicKFF), based on loveemu labo's
// disassembly of the N-SPC engine. Its source is open (the readme invites others to
// work on it); the C ports were written from reading it and the engines the hacks carry,
// and are checked against the emulated SPC700 tick by tick (AMK_DRIVER_VERIFY).
#include "smw_amk_driver.h"

#ifdef SMW_AMK
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "snes/spc.h"
#include "snes/dsp.h"

int g_amk_driver_mode = 1;
// A C tick's DSP writes still due while the 65816 runs the SPC700 in step (song uploads):
// spc.c makes them on their cycles (AmkDrv_DspPending).
volatile bool g_amk_dsp_pending;
// The SPC700 runs (kDrvEmu) stop before the instruction there: the engine's main loop.
uint16_t g_amk_stop_pc = 0xffff;
AmkDrvStats g_amk_drv_stats;

enum {
  kDrvUnknown,   // the SPC700 plays; at the next idle main loop, look for a known engine
  kDrvNone,      // the SPC700 plays: no known engine (until the next upload)
  kDrvC,         // the C driver plays, the SPC700 is parked in the main loop
  kDrvEmu,       // known engine, but the SPC700 runs this tick (back to C when it idles)
};

static struct {
  int state;
  const AmkVersion *ver;
  uint32 cycles;      // apu->cycles when the driver last left the APU
  bool have_cycles;
  uint32 tc;          // C mode: the timers are counted for the cycles before tc
  uint32 poll;        // C mode: the cycle the main loop's next "MOV Y,$FD" starts on
  bool tick_end;      // ... which is where the last tick ends (not an idle loop's poll)
  // The last tick's DSP writes not made yet (s.ctx.dsp_*[pend_i, pend_n)): each on the
  // cycle its instruction starts on (pend_base + s.ctx.dsp_cyc[i]), before the DSP step
  // of that cycle.
  uint16 pend_i, pend_n;
  uint32 pend_base;
  AmkCtx ctx;
  // ARAM before the last C tick: $0000-$03FF (the engine's variables) and the bytes of
  // the version's masks (code the engine changes itself, AddMusicKFF's "gates").
  // (And $FFFF: AMK 1.0.5-1.0.8's $F4 $0E writes it.)
  uint8 backup[0x400], backup_masks[kAmkMaxMasks * 2 + 1];
  // The last C tick read a port after the block's end: run it again at the next block
  // with the 65816's new values (if they differ): ARAM after it (to undo a run again that
  // can't be done in C), its Y.
  bool rerun;
  uint8 rerun_y;
  uint8 after[0x400], after_masks[kAmkMaxMasks * 2 + 1];
  const char *why;    // the last reason a tick went to the SPC700
  bool emu_first;     // kDrvEmu: a tick given to the SPC700, not started yet
  char status[48];
} s;

static const AmkVersion *const kVersionLists[] = { kAmkVersions108, kAmkVersions109 };

// The last tick's DSP writes up to cycle `upto` (all: upto = ~0 from now).
static void FlushPending(Apu *apu, uint32 upto, bool all) {
  AmkCtx *c = &s.ctx;
  while (s.pend_i < s.pend_n && (all || (int32)(s.pend_base + c->dsp_cyc[s.pend_i] - upto) <= 0)) {
    dsp_write(apu->dsp, c->dsp_adr[s.pend_i], c->dsp_val[s.pend_i]);
    s.pend_i++;
  }
  if (s.pend_i >= s.pend_n)
    g_amk_dsp_pending = false;
}

void AmkDrv_Reset(void) {
  s.pend_i = s.pend_n = 0;
  g_amk_dsp_pending = false;
  s.rerun = false;
  s.state = kDrvUnknown;
  s.ver = NULL;
  s.have_cycles = false;
}

bool AmkDrv_InC(void) {
  return s.state == kDrvC;
}

const char *AmkDrv_Status(void) {
  switch (s.state) {
  case kDrvC: case kDrvEmu:
    snprintf(s.status, sizeof(s.status), "%s", s.ver->name + (strncmp(s.ver->name, "AMK ", 4) ? 0 : 4));
    return s.status;
  case kDrvNone: return "SPC700";
  default: return "?";
  }
}

// --- Recognising the engine ---

static uint32 HashCode(const uint8 *ram, const AmkVersion *v) {
  uint32 h = 2166136261u;
  const uint16 *m = v->masks;
  for (uint32 a = 0x400; a < v->code_end; a++) {
    if (*m && a == *m) {  // the masks are in order: skip this operand (2 bytes)
      a++, m++;
      continue;
    }
    h = (h ^ ram[a]) * 16777619u;
  }
  return h;
}

// The engine in ARAM (wherever the SPC700 is): a known version's main loop where it has
// it, and its code.
static const AmkVersion *FindVersion(const uint8 *ram) {
  for (size_t i = 0; i < sizeof(kVersionLists) / sizeof(kVersionLists[0]); i++) {
    for (const AmkVersion *v = kVersionLists[i]; v->name; v++) {
      const uint8 *m = ram + v->main_loop;
      if (m[0] == 0xeb && m[1] == 0xfd && m[2] == 0xf0 && m[3] == 0xfc && HashCode(ram, v) == v->hash)
        return v;
    }
  }
  return NULL;
}

const char *AmkDrv_EngineName(const uint8 *engine, size_t len) {
  static uint8 ram[0x2000];  // ARAM up to past the longest known version's code
  memset(ram, 0, sizeof(ram));
  memcpy(ram + 0x400, engine, len < sizeof(ram) - 0x400 ? len : sizeof(ram) - 0x400);
  const AmkVersion *v = FindVersion(ram);
  return v ? v->name : NULL;
}

// --- Timers (as spc.c / apu_cycle count them) ---

static void TimersAdvance(Apu *apu, uint32 n) {
  for (int i = 0; i < 3; i++) {
    Timer *t = &apu->timer[i];
    uint32 left = t->cycles;
    if (n <= left) {
      t->cycles = left - n;
      continue;
    }
    int shift = i == 2 ? 4 : 7;  // 16 or 128 cycles per tick
    uint32 period = 1u << shift;
    uint32 ticks = ((n - left - 1) >> shift) + 1;
    uint32 last = left + ((ticks - 1) << shift);
    t->cycles = period - (n - last);
    if (t->enabled) {
      uint32 first = ((t->target - t->divider - 1) & 0xff) + 1;
      if (ticks < first) {
        t->divider += ticks;
      } else {
        uint32 every = t->target ? t->target : 256, rest = ticks - first, incs = 1;
        if (rest >= every) {
          incs += rest / every;
          rest %= every;
        }
        t->divider = rest;
        t->counter = (t->counter + incs) & 0xf;
      }
    }
  }
}

static inline void TimersTo(Apu *apu, uint32 cyc) {
  if (cyc != s.tc) {
    TimersAdvance(apu, cyc - s.tc);
    s.tc = cyc;
  }
}

// --- The SPC700 parked in the main loop ---

// The SPC700 waits in the main loop: "MOV Y,$FD" at main_loop (or the BEQ after it, Y 0).
static bool AtIdle(Apu *apu, const AmkVersion *v) {
  Spc *spc = apu->spc;
  if (spc->sp != 0xcf || spc->p)
    return false;
  return spc->pc == v->main_loop || (spc->pc == v->main_loop + 2 && spc->y == 0 && spc->z);
}

// From the SPC700 waiting in the main loop (apu->cycles is the first cycle not run, the
// timers counted up to it) to C mode.
static void EnterC(Apu *apu) {
  Spc *spc = apu->spc;
  s.tc = apu->cycles;
  s.poll = apu->cycles + apu->cpuCyclesLeft + ((uint32)APU_CYCLES_LEFT_HI(apu) << 8) +
           (spc->pc == s.ver->main_loop ? 0 : 4);
  s.tick_end = false;
  s.state = kDrvC;
}

// End of a block in C mode: the SPC700 as if it had waited in the main loop all along (the
// song upload code of the 65816 may run it next).
static void Park(Apu *apu) {
  Spc *spc = apu->spc;
  uint32 cyc = apu->cycles;
  TimersTo(apu, cyc);
  uint32 k;
  if (s.tick_end) {  // a tick runs on past the block: the MOV next, when it ends
    k = s.poll - cyc;
    spc->pc = s.ver->main_loop;
    if (k > 0xffff)
      k = 0xffff;  // (a tick takes far less)
    apu->cpuCyclesLeft = (uint8)k;
    APU_CYCLES_LEFT_HI(apu) = (uint8)(k >> 8);
    spc->y = 0, spc->z = true, spc->n = false, spc->sp = 0xcf, spc->p = false;
    return;
  }
  s.poll -= (s.poll - cyc) / 7 * 7;  // the same polls, the next in [cyc, cyc + 7)
  k = s.poll - cyc;
  if (k >= 4) {  // in the MOV: the BEQ next
    spc->pc = s.ver->main_loop + 2;
    apu->cpuCyclesLeft = k - 4, APU_CYCLES_LEFT_HI(apu) = 0;
  } else {       // in the BEQ: the MOV next
    spc->pc = s.ver->main_loop;
    apu->cpuCyclesLeft = k, APU_CYCLES_LEFT_HI(apu) = 0;
  }
  spc->y = 0, spc->z = true, spc->n = false, spc->sp = 0xcf, spc->p = false;
}

// --- A tick in C ---

static void SaveRam(const uint8 *ram, uint8 *low, uint8 *masks) {
  memcpy(low, ram, 0x400);
  for (const uint16 *m = s.ver->masks; *m; m++, masks += 2)
    masks[0] = ram[*m], masks[1] = ram[(uint16)(*m + 1)];
  masks[0] = ram[0xffff];
}

static void RestoreRam(uint8 *ram, const uint8 *low, const uint8 *masks) {
  memcpy(ram, low, 0x400);
  for (const uint16 *m = s.ver->masks; *m; m++, masks += 2)
    ram[*m] = masks[0], ram[(uint16)(*m + 1)] = masks[1];
  ram[0xffff] = masks[0];
}

// A tick in C wrote ARAM (only where SaveRam keeps it: $0000-$03FF, the masks' bytes,
// $FFFF): the SPC700's decoded code there is decoded again (spc.c's decode cache).
static void DcWrote(Apu *apu) {
#ifdef SPC_DECODE_CACHE
  if (!g_spc_dc_any)  // (nothing decoded: the SPC700 hasn't run since the last upload)
    return;
  spc_dcWroteRange(apu, 0, 0x400);
  for (const uint16 *m = s.ver->masks; *m; m++) {
    SPC_DC_WROTE(apu, *m);
    SPC_DC_WROTE(apu, (uint16)(*m + 1));
  }
  SPC_DC_WROTE(apu, 0xffff);
#else
  (void)apu;
#endif
}

static inline uint8 PortAt(AmkCtx *c, int i, uint32 cyc) {
  if ((int32)(c->tick_start + cyc - c->block_end) >= 0) {
    c->late_ports |= 1 << i;
    if (c->ports_next_known)
      return c->ports_next[i];
  }
  return c->ports_now[i];
}

uint8 AmkPortIn(AmkCtx *c, int i) {
  i &= 3;
  uint8 v;
  if (c->nport_reads < 8)
    c->port_read_cyc[c->nport_reads++] = c->cyc;
  while ((v = PortAt(c, i, c->cyc)) != PortAt(c, i, c->cyc + 4))
    c->cyc += 12;  // MOV 4, CBNE 6 + 2 taken: the MOV again
  return v;
}

void AmkCtx_Unsupported(AmkCtx *c, const char *why) {
  s.why = why;
  longjmp(c->unsupported, 1);
}

static void BeginTick(AmkCtx *c, Apu *apu) {
  c->ram = apu->ram;
  c->apu = apu;
  c->ver = s.ver;
  c->ndsp = 0;
  c->cyc = 0;
  memcpy(c->ports_now, apu->inPorts, 4);
  c->ports_next_known = false;
  c->late_ports = 0;
  c->nport_reads = 0;
  c->block_end = c->tick_start + 0x40000000;  // (no end unless RunC sets one)
  memset(c->dsp_written, 0, sizeof(c->dsp_written));
  c->ports_written = 0;
  c->dsp_adr_set = false;
}

// The tick's results: ARAM is written already; the ports now, the DSP writes on their
// cycles (pending, from poll on), or now if the port doesn't count cycles.
static void Commit(AmkCtx *c, Apu *apu, uint32 poll) {
  s.pend_i = 0, s.pend_n = c->ndsp, s.pend_base = poll;
  if (!c->cyc)
    FlushPending(apu, 0, true);
  if (c->dsp_adr_set) {
    apu->dspAdr = c->last_dsp_adr;
    apu->ram[0xf2] = c->last_dsp_adr;
  }
  if (c->ndsp)
    apu->ram[0xf3] = c->dsp_val[c->ndsp - 1];
  for (int i = 0; i < 4; i++) {
    if (c->ports_written & (1 << i))
      apu->outPorts[i] = apu->ram[0xf4 + i] = c->ports_out[i];
  }
}

// The C port's tick from the poll on cycle poll: its cycles (0: the port doesn't count
// them), or -1: it can't (ARAM is as before, nothing written).
static int TickC(Apu *apu, uint8 y, uint32 poll, uint32 block_end) {
  AmkCtx *c = &s.ctx;
  BeginTick(c, apu);
  c->tick_start = poll, c->block_end = block_end;
  SaveRam(apu->ram, s.backup, s.backup_masks);
  if (setjmp(c->unsupported)) {
    RestoreRam(apu->ram, s.backup, s.backup_masks);
    g_amk_drv_stats.ticks_emulated++;
    return -1;
  }
#ifdef APU_PROFILE_HOOK  // the 3DS's DEBUG page: every tick timed (~8 per block)
  uint32_t t0 = g_apu_prof.on ? ApuProf_Ticks() : 0;
#endif
  s.ver->tick(c, y);
  Commit(c, apu, poll);
  DcWrote(apu);
  if (c->late_ports) {
    s.rerun = true, s.rerun_y = y;
    SaveRam(apu->ram, s.after, s.after_masks);
  }
#ifdef APU_PROFILE_HOOK
  if (t0) {
    uint32_t dt = ApuProf_Ticks() - t0;
    if (dt < kApuProfMaxTicks)
      g_apu_prof.drv_ticks += dt;
  }
#endif
  g_amk_drv_stats.ticks_c++;
  return (int)c->cyc;
}

#ifdef AMK_DRIVER_VERIFY
// The tick in C, then the same tick on the SPC700 from the same state (in no time: the
// timers stand still, the DSP doesn't run), both compared: ARAM (but the stack the
// SPC700 used and $F0-$FF), the DSP writes in order, the ports. The SPC700's result is
// kept. Prints what differs.
static uint8 v_before[0x10000], v_after_c[0x10000];
static const char *v_whys[32];

static void VerifyPrintf(int *shown, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#include <stdarg.h>
static void VerifyPrintf(int *shown, const char *fmt, ...) {
  if (*shown >= 12)
    return;
  va_list va;
  va_start(va, fmt);
  vfprintf(stderr, fmt, va);
  va_end(va);
  (*shown)++;
}

// For tools/amk-driver/fuzz.sh: AMK_DRV_SNAP=PREFIX writes the APU's state every 1500 ticks
// in C (PREFIX-NNN.snap: ARAM, the 128 DSP registers, the 4 input ports; the SPC700 waits
// in the main loop then). Local analysis only: they hold the hack's data.
static void Snapshot(Apu *apu) {
  static const char *prefix;
  static int n, checked;
  if (!checked)
    prefix = getenv("AMK_DRV_SNAP"), checked = 1;
  if (!prefix || !*prefix || g_amk_drv_stats.ticks_c % 1500)
    return;
  char fn[512];
  snprintf(fn, sizeof(fn), "%s-%03d.snap", prefix, n++);
  FILE *f = fopen(fn, "wb");
  if (!f)
    return;
  fwrite(apu->ram, 1, 0x10000, f);
  for (int r = 0; r < 128; r++)
    fputc(dsp_read(apu->dsp, r), f);
  fwrite(apu->inPorts, 1, 4, f);
  fclose(f);
}

static int TickVerify(Apu *apu, uint8 y, uint32 poll) {
  AmkCtx *c = &s.ctx;
  Spc *spc = apu->spc;
  // The engine's code no longer the version's (made-up data or an echo buffer moved over
  // it, tools/amk-driver/fuzz.sh): what the SPC700 does now isn't the engine's; it runs it.
  if (HashCode(apu->ram, s.ver) != s.ver->hash) {
    static bool said;
    if (!said)
      fprintf(stderr, "AMK verify: tick %u: the engine's code changed before it: to the SPC700\n",
              g_amk_drv_stats.verify_ticks), said = true;
    g_amk_drv_stats.ticks_emulated++;
    return -1;
  }
  memcpy(v_before, apu->ram, sizeof(v_before));
  SaveRam(apu->ram, s.backup, s.backup_masks);
  uint8 ports_before[4];
  memcpy(ports_before, apu->outPorts, 4);
  BeginTick(c, apu);
  if (setjmp(c->unsupported)) {
    // What TickC restores must be all the port wrote.
    RestoreRam(apu->ram, s.backup, s.backup_masks);
    for (uint32 a = 0; a < 0x10000; a++) {
      if (apu->ram[a] != v_before[a]) {
        fprintf(stderr, "AMK verify: tick %u (%s, %s): the C port wrote ARAM $%04x that an unsupported tick doesn't restore\n",
                g_amk_drv_stats.verify_ticks, s.ver->name, s.why, a);
        break;
      }
    }
    memcpy(apu->ram, v_before, sizeof(v_before));
    g_amk_drv_stats.ticks_emulated++;
    for (int i = 0; i < 32; i++) {  // each reason once
      if (v_whys[i] == s.why) break;
      if (!v_whys[i]) {
        v_whys[i] = s.why;
        fprintf(stderr, "AMK verify: tick %u song %02x: to the SPC700: %s\n",
                g_amk_drv_stats.verify_ticks, apu->ram[6], s.why);
        break;
      }
    }
    return -1;
  }
  s.ver->tick(c, y);
  memcpy(v_after_c, apu->ram, sizeof(v_after_c));
  memcpy(apu->ram, v_before, sizeof(v_before));
  // AMK_VERIFY_DUMP=PREFIX: the state before the first differing ticks into PREFIX-N.tick
  // (as a snapshot, then the timer's count: drv_fuzz --replay runs that tick again).
  static const char *dump;
  static int dump_checked, dumped;
  static uint8 dsp_before[128];
  if (!dump_checked)
    dump = getenv("AMK_VERIFY_DUMP"), dump_checked = 1, dump = dump && *dump ? dump : NULL;
  if (dump && dumped < 4) {
    for (int r = 0; r < 128; r++)
      dsp_before[r] = dsp_read(apu->dsp, r);
  }
  // The SPC700, from "MOV Y,$FD" (the counter = y) until it's back there.
  Timer saved_timer = apu->timer[0];
  apu->timer[0].counter = y;
  uint16 pc0 = spc->pc;
  uint8 a0 = spc->a, x0 = spc->x, y0 = spc->y;
  spc->pc = s.ver->main_loop, spc->sp = 0xcf, spc->p = false;
  apu->hist.count = 0;
  static Dsp dsp_saved;  // the SPC700's DSP writes are made again below, each on its cycle
  dsp_saved = *apu->dsp;
  uint8 min_sp = 0xcf;
  int steps = 0;
  uint32 ecyc = 0;           // the SPC700's cycles, as AmkCtx.cyc counts them
  static uint32 wcyc[256];   // ... at the instruction of each DSP write
  uint32 eport[8];
  int neport = 0;
  do {
    int k = apu->hist.count;
    uint32 start = ecyc;
    uint8 op = apu->ram[spc->pc];  // "MOV A,$F4+X" (the engine's port reads)
    if (op == 0xf4 && apu->ram[(uint16)(spc->pc + 1)] == 0xf4 && neport < 8)
      eport[neport++] = ecyc;
    ecyc += spc_runOpcode(spc);
    for (; k < (int)apu->hist.count; k++)
      wcyc[k] = start;
    if (spc->sp < min_sp) min_sp = spc->sp;
  } while (spc->pc != s.ver->main_loop && ++steps < 1000000);
  saved_timer.counter = 0;
  apu->timer[0] = saved_timer;
  uint16 pc_end = spc->pc;
  spc->pc = pc0, spc->a = a0, spc->x = x0, spc->y = y0, spc->z = true, spc->n = false;
  int shown = 0, bad = 0;
  uint32 t = g_amk_drv_stats.verify_ticks++;
  if (steps >= 1000000) {
    VerifyPrintf(&shown, "AMK verify: tick %u: the SPC700 didn't come back to the main loop (at $%04x)\n", t, pc_end);
    bad++;
  }
  for (uint32 a = 0; a < 0x10000; a++) {
    if ((a >= 0xf0 && a < 0x100) || (a > 0x100u + min_sp && a < 0x1d0))
      continue;
    if (apu->ram[a] != v_after_c[a]) {
      VerifyPrintf(&shown, "AMK verify: tick %u song %02x: ARAM $%04x: C %02x, SPC700 %02x (before %02x)\n",
                   t, v_before[6], a, v_after_c[a], apu->ram[a], v_before[a]);
      bad++;
    }
  }
  int n = apu->hist.count;
  if (n == 256)
    VerifyPrintf(&shown, "AMK verify: tick %u: more than 256 DSP writes, only those compared\n", t);
  int k = 0;  // writes to $F3 with $F2 >= $80 do nothing (the C ports don't buffer them)
  for (int i = 0; i < n; i++) {
    if (apu->hist.addr[i] < 0x80)
      apu->hist.addr[k] = apu->hist.addr[i], apu->hist.val[k] = apu->hist.val[i], wcyc[k++] = wcyc[i];
  }
  n = k;
  apu->hist.count = n;
  for (int i = 0; i < (n > c->ndsp ? n : c->ndsp); i++) {
    bool in_c = i < c->ndsp, in_s = i < n;
    if (in_c && in_s && c->dsp_adr[i] == apu->hist.addr[i] && c->dsp_val[i] == apu->hist.val[i])
      continue;
    if (!in_c && n == 256)
      break;
    char a[16] = "-", b[16] = "-";
    if (in_c) snprintf(a, sizeof(a), "%02x=%02x", c->dsp_adr[i], c->dsp_val[i]);
    if (in_s) snprintf(b, sizeof(b), "%02x=%02x", apu->hist.addr[i], apu->hist.val[i]);
    VerifyPrintf(&shown, "AMK verify: tick %u song %02x: DSP write %d: C %s, SPC700 %s\n", t, v_before[6], i, a, b);
    bad++;
  }
  if (c->cyc) {  // the port counts cycles: port reads on the same cycles?
    for (int i = 0; i < neport || i < c->nport_reads; i++) {
      if (i >= neport || i >= c->nport_reads || eport[i] != c->port_read_cyc[i]) {
        VerifyPrintf(&shown, "AMK verify: tick %u song %02x: port read %d on cycle: C %d, SPC700 %d\n", t,
                     v_before[6], i, i < c->nport_reads ? (int)c->port_read_cyc[i] : -1, i < neport ? (int)eport[i] : -1);
        bad++;
        break;
      }
    }
  }
  if (c->cyc) {  // the port counts cycles: the same as the SPC700's?
    if (c->cyc != ecyc) {
      VerifyPrintf(&shown, "AMK verify: tick %u song %02x: cycles: C %u, SPC700 %u\n", t, v_before[6], c->cyc, ecyc);
      bad++;
    }
    for (int i = 0; i < n && i < c->ndsp; i++) {
      if (c->dsp_cyc[i] != wcyc[i]) {
        VerifyPrintf(&shown, "AMK verify: tick %u song %02x: DSP write %d (%02x=%02x) on cycle: C %u, SPC700 %u\n",
                     t, v_before[6], i, c->dsp_adr[i], c->dsp_val[i], c->dsp_cyc[i], wcyc[i]);
        bad++;
        break;
      }
    }
  }
  for (int i = 0; i < 4; i++) {
    uint8 cv = (c->ports_written & (1 << i)) ? c->ports_out[i] : ports_before[i];
    if (cv != apu->outPorts[i]) {
      VerifyPrintf(&shown, "AMK verify: tick %u: port %d: C %02x, SPC700 %02x\n", t, i, cv, apu->outPorts[i]);
      bad++;
    }
  }
  if (bad) {
    g_amk_drv_stats.verify_mismatch++;
    if (dump && dumped < 4) {
      char fn[512];
      snprintf(fn, sizeof(fn), "%s-%d.tick", dump, dumped++);
      FILE *f = fopen(fn, "wb");
      if (f) {
        fwrite(v_before, 1, 0x10000, f);
        fwrite(dsp_before, 1, 128, f);
        fwrite(apu->inPorts, 1, 4, f);
        fputc(y, f);
        fclose(f);
        fprintf(stderr, "AMK verify: tick %u: the state before it in %s\n", t, fn);
      }
    }
    if (shown >= 12)
      fprintf(stderr, "AMK verify: tick %u: %d differences in all\n", t, bad);
  }
  g_amk_drv_stats.ticks_c++;
  // Go on as the SPC700 did: its DSP writes on their cycles, the next poll where it ends,
  // so a verify run takes the same course as the SPC700 alone (but for ports that change
  // while a tick runs: it reads them at the tick's start).
  if (apu->hist.count < 256) {
    *apu->dsp = dsp_saved;
    c->ndsp = 0;
    for (uint32 i = 0; i < apu->hist.count; i++) {
      c->dsp_adr[c->ndsp] = apu->hist.addr[i], c->dsp_val[c->ndsp] = apu->hist.val[i];
      c->dsp_cyc[c->ndsp++] = wcyc[i];
    }
    s.pend_i = 0, s.pend_n = c->ndsp, s.pend_base = poll;
  } else {
    s.pend_i = s.pend_n = 0;  // (made already, at the tick's start)
  }
  return (int)ecyc;           // the next poll as on the SPC700
}
#endif

// The new block's ports are in: the last tick read some after the last block's end, with
// the old values. If they changed, run it again from its start with the new values for
// those reads: up to the first of them it does the same (its DSP writes made so far are
// the same ones), from there on what the SPC700 does with the new values.
static void Rerun(Apu *apu) {
  AmkCtx *c = &s.ctx;
  s.rerun = false;
  bool changed = false;
  for (int i = 0; i < 4; i++)
    changed |= (c->late_ports >> i & 1) && apu->inPorts[i] != c->ports_now[i];
  if (!changed)
    return;
  uint8 ports_now[4];
  memcpy(ports_now, c->ports_now, 4);
  uint32 start = c->tick_start, block_end = c->block_end;
  uint16 made = s.pend_i;
#ifdef AMK_DRIVER_VERIFY
  uint8 made_adr[kAmkDspBufSize], made_val[kAmkDspBufSize];
  memcpy(made_adr, c->dsp_adr, made), memcpy(made_val, c->dsp_val, made);
#endif
  RestoreRam(apu->ram, s.backup, s.backup_masks);
  BeginTick(c, apu);
  memcpy(c->ports_next, apu->inPorts, 4);
  memcpy(c->ports_now, ports_now, 4);
  c->ports_next_known = true;
  c->tick_start = start, c->block_end = block_end;
  if (setjmp(c->unsupported)) {  // (e.g. a song upload asked for): the first run stands
    RestoreRam(apu->ram, s.after, s.after_masks);
    s.pend_n = s.pend_i;  // (its last writes are lost; the request is seen next tick)
    return;
  }
  s.ver->tick(c, s.rerun_y);
#ifdef AMK_DRIVER_VERIFY
  if (c->ndsp < made || memcmp(made_adr, c->dsp_adr, made) || memcmp(made_val, c->dsp_val, made))
    fprintf(stderr, "AMK driver: a tick run again with new ports made other DSP writes before them\n");
#endif
  Commit(c, apu, start);
  DcWrote(apu);
  s.pend_i = made;
  if (c->cyc)
    s.poll = start + c->cyc;
  g_amk_drv_stats.reruns++;
}

// C mode until the block is full, or a tick goes to the SPC700 (state kDrvEmu).
static void RunC(Apu *apu) {
  Dsp *dsp = apu->dsp;
  Timer *t = &apu->timer[0];
  while (dsp->sampleOffset < 534) {
    uint32 d = (apu->cycles + 31) & ~31u;  // the next DSP step (instructions up to it first)
    while ((int32)(s.poll - d) <= 0) {
      if (s.pend_i < s.pend_n)  // the last tick's writes all came before this MOV
        FlushPending(apu, 0, true);
      s.tick_end = false;
      TimersTo(apu, s.poll);
      if (t->counter == 0) {  // the next poll that sees the counter go up
        uint32 see;
        if (t->enabled) {
          uint32 first = ((t->target - t->divider - 1) & 0xff) + 1;
          see = s.tc + t->cycles + ((first - 1) << 7) + 1;
        } else {
          see = d + 1;
        }
        if ((int32)(see - s.poll) > 0)
          s.poll += (see - s.poll + 6) / 7 * 7;
        continue;
      }
      uint8 y = t->counter;
      t->counter = 0;
      int cyc;
#ifdef AMK_DRIVER_VERIFY
      if (g_amk_driver_mode == 2)
        cyc = TickVerify(apu, y, s.poll);
      else
#endif
        cyc = TickC(apu, y, s.poll, d + 32 * (533 - dsp->sampleOffset) + 1);
#ifdef AMK_DRIVER_VERIFY
      if (cyc >= 0)
        Snapshot(apu);
#endif
      if (cyc < 0) {  // the SPC700 runs this tick, from this poll
        Spc *spc = apu->spc;
        t->counter = y;
        apu->cycles = s.poll;
        apu->cpuCyclesLeft = 0, APU_CYCLES_LEFT_HI(apu) = 0;
        spc->pc = s.ver->main_loop, spc->sp = 0xcf, spc->p = false;
        s.state = kDrvEmu;
        s.emu_first = true;
        return;
      }
      if (cyc) {  // the next MOV where the tick ends (its DSP writes on their cycles)
        s.poll += cyc;
        s.tick_end = true;
      } else {    // the port doesn't count: as if the tick took no time
        s.poll += 7;
      }
    }
    if (s.pend_i < s.pend_n)
      FlushPending(apu, d, false);
    dsp_cycle(dsp);
    apu->cycles = d + 1;
  }
}

void AmkDrv_BeginExternal(Apu *apu) {
  if (s.state != kDrvC || !g_amk_driver_mode || !s.have_cycles || apu->cycles != s.cycles)
    return;
  if (s.rerun)
    Rerun(apu);
  s.rerun = false;
  Park(apu);  // (where the tick now ends)
  g_amk_dsp_pending = s.pend_i < s.pend_n;  // the rest on their cycles (spc.c)
}

void AmkDrv_DspPending(Apu *apu, uint32 upto) {
  FlushPending(apu, upto, false);
}

void AmkDrv_RenderBlock(Apu *apu) {
  Spc *spc = apu->spc;
  Dsp *dsp = apu->dsp;
  if (g_amk_driver_mode == 0) {
    FlushPending(apu, 0, true);
    s.state = kDrvUnknown;
    s.have_cycles = false;
    spc_runApuBlock(spc);
    return;
  }
  if (s.have_cycles && apu->cycles != s.cycles) {  // the APU ran without us (song upload, state load)
    FlushPending(apu, 0, true);  // (anything still due: late)
    g_amk_dsp_pending = false;
    s.rerun = false;
    s.state = kDrvUnknown;
  }
  if (s.state == kDrvUnknown) {  // after an upload (or a state load): which engine?
    const uint8 *r = apu->ram;
    s.ver = FindVersion(r);
    if (s.ver) {
      s.state = kDrvEmu;  // the SPC700 until it waits in the main loop, then C
      s.emu_first = false;
    } else {
      s.state = kDrvNone;
#ifdef AMK_DRIVER_VERIFY
      // For finding a version's masks (bytes the engine changes itself): ARAM to a file.
      const char *dump = getenv("AMK_DRV_DUMP");
      FILE *f = dump ? fopen(dump, "wb") : NULL;
      if (f) fwrite(r, 1, 0x10000, f), fclose(f);
      fprintf(stderr, "AMK driver: no known engine (SPC700 at $%04x)%s\n", spc->pc, f ? ", ARAM dumped" : "");
#endif
    }
  }
  if (s.state == kDrvNone) {
    spc_runApuBlock(spc);
  } else {
    if (s.rerun && s.state == kDrvC)
      Rerun(apu);
    s.rerun = false;
    while (dsp->sampleOffset < 534) {
      if (s.state == kDrvC) {
        RunC(apu);
      } else if (s.state == kDrvNone) {
        // The engine's code changed in this block (below): the SPC700 alone from here on
        // (with the main loop as a stop it would stop there again and again: a hang).
        spc_runApuBlock(spc);
      } else {  // kDrvEmu: the SPC700 until it is back at the main loop's MOV Y,$FD
        if (s.emu_first || (spc->pc == s.ver->main_loop && !AtIdle(apu, s.ver))) {
          // A tick given to the SPC700 starts at the main loop: past it first (to the next
          // DSP step); also if it's there in a state that isn't the main loop's.
          uint32 d = (apu->cycles + 31) & ~31u;
          spc_runApuCycles(spc, d + 1 - apu->cycles);
          s.emu_first = false;
        } else {
          g_amk_stop_pc = s.ver->main_loop;
          spc_runApuBlock(spc);
          g_amk_stop_pc = 0xffff;
        }
        if (s.state == kDrvEmu && AtIdle(apu, s.ver)) {
          // The engine's code ran there: still the same engine? (Data it jumped into can
          // change it.) Else the SPC700 plays on, until the next upload.
          if (HashCode(apu->ram, s.ver) == s.ver->hash) {
            EnterC(apu);
          } else {
            s.state = kDrvNone;
#ifdef AMK_DRIVER_VERIFY
            fprintf(stderr, "AMK driver: the engine's code changed (SPC700 at $%04x)\n", spc->pc);
#endif
          }
        }
      }
    }
    if (s.state == kDrvC)
      Park(apu);
  }
  s.cycles = apu->cycles;
  s.have_cycles = true;
}

#endif  // SMW_AMK
