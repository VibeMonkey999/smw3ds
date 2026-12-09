// The SPC700 decode cache's fuzzer (tools/spc-decode/check.sh): random ARAM code and random
// APU states (timers, ports, DSP with the echo buffer over the code, the IPL ROM mapped or
// not, a stop address, idle loops, code that writes over itself), run by spc_runApuCycles /
// spc_runApuBlock twice from the same state: on one APU with the decode cache in its check
// mode (SPC_DC_CHECK: every decoded instruction compared with spc_runOpcode's, every decoded
// instruction against ARAM at each run) in half the runs and alone in the others, on another
// APU with the cache off (the plain loop).
// After every run the two are compared: registers, ARAM, the timers, ports, DSP state, the
// cycles, the idle-loop hint. And when the run has no stop address, both with a third APU
// run by upstream's apu_cycle loop (no idle loops skipped, no decoding: spc_runApu's
// "the same, cycle for cycle"). Between runs, ports change and ARAM is written from outside
// (as an upload in C does, SPC_DC_WROTE).
//   fuzz TRIALS SEED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "snes/apu.h"
#include "snes/spc.h"
#include "snes/dsp.h"

// smw_amk_driver.c's side of spc.c (not linked)
volatile bool g_amk_dsp_pending;
uint16_t g_amk_stop_pc = 0xffff;
void AmkDrv_DspPending(Apu *apu, uint32_t upto) { (void)apu, (void)upto; }
void getProcessorStateSpc(Apu *apu, char *line) { (void)apu, line[0] = 0; }
uint16_t *sdc_idlePcPtr(void);
void sdc_setOn(bool on);

static uint32_t g_seed;
static uint32_t Rand(void) {
  g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5;
  return g_seed;
}
static uint32_t R(uint32_t n) { return Rand() % n; }

// Instructions that make runs interesting: loads/stores near the code (self-modifying),
// timer polls (both idle loop shapes), port and DSP I/O, calls and returns, branches.
static int Plant(uint8_t *r, uint16_t pc, uint16_t code_lo, uint16_t code_len) {
  uint16_t near = code_lo + R(code_len);
  switch (R(17)) {
  case 0: r[pc] = 0xc5, r[pc + 1] = near, r[pc + 2] = near >> 8; return 3;          // MOV !near,A (over code)
  case 1: r[pc] = 0xd5, r[pc + 1] = near, r[pc + 2] = near >> 8; return 3;          // MOV !near+X,A
  case 2: r[pc] = 0xe4 + (R(3) == 0 ? 7 : R(2) * 0x14), r[pc + 1] = 0xfd + R(3), r[pc + 2] = 0xf0, r[pc + 3] = 0xfc; return 4;  // MOV r,$FD; BEQ (idle)
  case 3: r[pc] = (uint8_t[]){0xe5, 0xec, 0xe9}[R(3)], r[pc + 1] = 0xfd + R(3), r[pc + 2] = 0, r[pc + 3] = 0xf0, r[pc + 4] = 0xfb; return 5;  // MOV r,!$00FD; BEQ (idle)
  case 4: r[pc] = 0x8f, r[pc + 1] = Rand(), r[pc + 2] = 0xf2; return 3;             // MOV $F2,#reg
  case 5: r[pc] = 0xc4, r[pc + 1] = 0xf3; return 2;                                  // MOV $F3,A
  case 6: r[pc] = 0xe4, r[pc + 1] = 0xf4 + R(4); return 2;                           // MOV A,$F4+
  case 7: r[pc] = 0xc4, r[pc + 1] = 0xf4 + R(4); return 2;                           // MOV $F4+,A
  case 8: r[pc] = 0x3f, r[pc + 1] = near, r[pc + 2] = near >> 8; return 3;          // CALL near
  case 9: r[pc] = 0x6f; return 1;                                                    // RET
  case 10: r[pc] = 0x8f, r[pc + 1] = R(2) ? 0x80 | Rand() : Rand() & 0x7f, r[pc + 2] = 0xf1; return 3;  // MOV $F1,#: IPL ROM, timers
  case 11: r[pc] = 0xda, r[pc + 1] = near & 0xff; return 2;                          // MOVW dp,YA
  case 12: r[pc] = 0xaf; return 1;                                                   // MOV (X)+,A
  case 13: r[pc] = 0x5f, r[pc + 1] = near, r[pc + 2] = near >> 8; return 3;         // JMP near
  case 14: r[pc] = 0x8f, r[pc + 1] = Rand(), r[pc + 2] = (uint8_t)near; return 3;   // MOV dp,#
  case 15: r[pc] = 0x6e, r[pc + 1] = (uint8_t)(pc + 2), r[pc + 2] = R(8) - 4; return 3;  // DBNZ on its own offset (page 0)
  default: r[pc] = 0x2f, r[pc + 1] = (uint8_t)(R(16) - 8); return 2;                 // BRA short
  }
}

static void Randomize(Apu *a) {
  uint8_t *r = a->ram;
  for (int i = 0; i < 0x10000; i++)
    r[i] = Rand();
  // A code area (sometimes page 0, near the I/O page, or the top with the IPL ROM area).
  int where = R(8);
  uint16_t lo = where == 0 ? 0x00 : where == 1 ? 0xffa0 : where == 2 ? 0x00c0 : 0x200 + R(0xf000);
  uint16_t len = 0x40 + R(0x100);
  if ((uint32_t)lo + len > 0x10000) len = 0x10000 - lo;
  for (uint32_t pc = lo; pc + 6 < (uint32_t)lo + len;)
    pc += R(3) ? 1 + R(3) : Plant(r, pc, lo, len);
  for (uint32_t pc = lo; pc < (uint32_t)lo + len; pc++)  // fewer SLEEP/STOP (they end the decoded runs)
    if ((r[pc] == 0xef || r[pc] == 0xff) && R(8))
      r[pc] = Rand() & 0x7e;
  Spc *s = a->spc;
  s->a = Rand(), s->x = Rand(), s->y = Rand(), s->sp = Rand();
  s->pc = lo + R(len);
  s->c = R(2), s->z = R(2), s->v = R(2), s->n = R(2), s->i = R(2), s->h = R(2), s->p = R(8) == 0, s->b = R(2);
  s->stopped = false;
  a->romReadable = R(2);
  a->dspAdr = Rand();
  a->cycles = Rand();
  a->cpuCyclesLeft = R(4);
  APU_CYCLES_LEFT_HI(a) = 0;
  for (int i = 0; i < 4; i++) a->inPorts[i] = Rand(), a->outPorts[i] = Rand();
  for (int i = 0; i < 3; i++) {
    Timer *t = &a->timer[i];
    t->cycles = R(i == 2 ? 16 : 128) + 1, t->divider = Rand(), t->target = R(4) ? R(16) : Rand();
    t->counter = R(4) ? 0 : R(16), t->enabled = R(4) != 0;
  }
  dsp_reset(a->dsp);
  for (int reg = 0; reg < 0x80; reg++)
    dsp_write(a->dsp, reg, Rand());
  if (R(2)) {  // echo writes over the code
    dsp_write(a->dsp, 0x6d, lo >> 8);  // ESA
    dsp_write(a->dsp, 0x7d, R(2));     // EDL
    dsp_write(a->dsp, 0x6c, Rand() & ~0x20);  // FLG: echo writes on
  }
  dsp_write(a->dsp, 0x6c, a->dsp->ram[0x6c] & 0x7f);  // (no soft reset)
  a->hist.count = 0;
  g_amk_stop_pc = R(3) ? 0xffff : lo + R(len);
  *sdc_idlePcPtr() = R(2) ? 0xffff : lo + R(len);
}

static void Copy(Apu *d, const Apu *s) {  // the state, not the pointers
  memcpy(d->ram, s->ram, sizeof(d->ram));
  memcpy(&d->romReadable, &s->romReadable, sizeof(Apu) - offsetof(Apu, romReadable));
  Spc *ds = d->spc;
  memcpy(&ds->a, &s->spc->a, sizeof(Spc) - offsetof(Spc, a));
  uint8_t *ram = d->dsp->apu_ram;
  memcpy(d->dsp, s->dsp, sizeof(Dsp));
  d->dsp->apu_ram = ram;
}

static int g_bad, g_bad_ref;
static uint64_t g_ref_runs;
static bool Same(const Apu *a, const Apu *b, uint16_t idle_a, uint16_t idle_b, int trial, int run) {
  const char *what = NULL;
  bool ref = idle_a == 0x1234 && idle_b == 0x1234;  // (the reference: no hint)
  const Spc *x = a->spc, *y = b->spc;
  if (memcmp(&x->a, &y->a, offsetof(Spc, cyclesUsed) - offsetof(Spc, a)))
    what = "registers";
  else if (memcmp(a->ram, b->ram, sizeof(a->ram)))
    what = "ARAM";
  else if (memcmp(&a->romReadable, &b->romReadable, sizeof(Apu) - offsetof(Apu, romReadable)))
    what = "APU state (timers, ports, cycles)";
  else if (memcmp((const uint8_t *)a->dsp + sizeof(uint8_t *), (const uint8_t *)b->dsp + sizeof(uint8_t *),
                  sizeof(Dsp) - sizeof(uint8_t *)))
    what = "DSP state";
  else if (idle_a != idle_b)
    what = "idle-loop hint";
  if (!what)
    return true;
  if (ref)
    g_bad_ref++;
  if (g_bad++ < 20) {
    fprintf(stderr, "trial %d run %d: %s%s differs (decoded PC=%04x A=%02x X=%02x Y=%02x S=%02x cycles %u, plain PC=%04x A=%02x X=%02x Y=%02x S=%02x cycles %u)\n",
            trial, run, ref ? "(vs apu_cycle) " : "", what, x->pc, x->a, x->x, x->y, x->sp, a->cycles, y->pc, y->a, y->x, y->y, y->sp, b->cycles);
    if (!strcmp(what, "ARAM"))
      for (int i = 0, n = 0; i < 0x10000 && n < 8; i++)
        if (a->ram[i] != b->ram[i])
          fprintf(stderr, "  $%04x: decoded %02x plain %02x\n", i, a->ram[i], b->ram[i]), n++;
  }
  return false;
}

int main(int argc, char **argv) {
  int trials = argc > 1 ? atoi(argv[1]) : 10000;
  g_seed = argc > 2 ? (uint32_t)atoi(argv[2]) * 2654435761u + 1 : 1;
  setenv("SMW_SPC_CACHE_CHECK", "1", 1);
  Apu *a = apu_init(), *b = apu_init(), *c = apu_init();
  apu_reset(a), apu_reset(b), apu_reset(c);
  uint64_t runs = 0;
  for (int t = 0; t < trials; t++) {
    Randomize(a);
    spc_dcFlush();  // (ARAM replaced)
    Copy(b, a);
    Copy(c, a);
    bool use_ref = g_amk_stop_pc == 0xffff;  // (apu_cycle has no stop)
    uint16_t idle_a = *sdc_idlePcPtr(), idle_b = idle_a;
    int nruns = 1 + R(6);
    for (int r = 0; r < nruns; r++, runs++) {
      bool block = R(4) == 0;
      uint32_t n = 1 + R(R(4) ? 200 : 3000);
      if (block)
        a->dsp->sampleOffset = b->dsp->sampleOffset = c->dsp->sampleOffset = 534 - 1 - R(40);
      *sdc_idlePcPtr() = idle_a, g_spc_dc_off = false;
      sdc_setOn(R(2));  // (half the runs decoded alone: only the comparison below checks them)
      if (block) spc_runApuBlock(a->spc); else spc_runApuCycles(a->spc, n);
      idle_a = *sdc_idlePcPtr();
      *sdc_idlePcPtr() = idle_b, g_spc_dc_off = true;
      if (block) spc_runApuBlock(b->spc); else spc_runApuCycles(b->spc, n);
      idle_b = *sdc_idlePcPtr();
      if (!Same(a, b, idle_a, idle_b, t, r))
        break;
      if (a->spc->pc == 0xffff)  // (spc_runApu stops there: g_amk_stop_pc's "none" is $FFFF)
        use_ref = false;
      if (use_ref) {  // upstream's loop: n cycles, or until the block is full
        if (block) {
          while (c->dsp->sampleOffset < 534) apu_cycle(c);
        } else {
          for (uint32_t i = 0; i < n; i++) apu_cycle(c);
        }
        g_ref_runs++;
        if (!Same(a, c, 0x1234, 0x1234, t, r)) {
          use_ref = false;
          continue;
        }
      }
      // Between runs: the 65816 side changes ports; an upload in C writes ARAM.
      if (R(2))
        for (int i = 0; i < 4; i++) a->inPorts[i] = b->inPorts[i] = c->inPorts[i] = Rand();
      if (R(4) == 0) {
        int k = 1 + R(R(4) ? 8 : 300);
        bool range = R(2);  // (as the C driver: the bytes, then spc_dcWroteRange over them)
        uint16_t at0 = a->spc->pc - 4 + R(12), at = at0;
        for (int i = 0; i < k; i++, at++) {
          if ((at & 0xfff0) == 0x00f0) continue;
          a->ram[at] = b->ram[at] = c->ram[at] = Rand();
          if (!range)
            SPC_DC_WROTE(a, at);
        }
        if (range)
          spc_dcWroteRange(a, at0, (uint32_t)k);
      }
    }
  }
  g_spc_dc_off = false;
  uint32_t peak, max, flushes, kills, revives, bytes;
  uint64_t steps, plain;
  spc_dcStats(&peak, &max, &flushes, &kills, &revives, &steps, &plain, &bytes);
  fprintf(stderr, "[spc fuzz] %d trials, %llu runs: %d differ, %llu also with apu_cycle: %d differ (decoded instructions "
          "written over: %u, decoded again in place: %u)\n", trials, (unsigned long long)runs, g_bad - g_bad_ref,
          (unsigned long long)g_ref_runs, g_bad_ref, kills, revives);
  return g_bad != 0;
}
