// The decode cache for a ROM hack's own 65816 code (CPU_DECODE_CACHE, cpu.h): included by
// cpu.c only, after its addressing modes and operations, which it uses.
//
// cpu_runOpcode fetches every opcode and operand byte through cpu_read, and the drivers
// (smw_uberasm.c's RunCode, smw_amk.c's RunRomSp) run their checks before each instruction:
// ~250 x86 instructions per 65816 instruction. Here ROM code is decoded once into DcIns
// (opcode, length, operand bytes, the driver's stop flags, a link to a fixed jump target),
// in blocks up to the next jump, cached by bank:address and the M/X widths (the operand
// sizes depend on them), and run in a loop: cpu_dcRun runs up to max_steps instructions and
// stops before one where the driver's checks could act (its filter marked the address when
// the block was decoded; CpuDcStops: the stack rule, the driver's tick every 16th step).
//
// Exactness: the instructions themselves are cpu_doOpcode's statements, generated
// (tools/cpu-decode/gen.py -> cpu_decode_ops.h) with the operand bytes from the DcIns
// instead of fetched; WRAM and ROM accesses from a page table of what cpu_read/cpu_write map
// there, the rest through them (I/O through snes_read/snes_write); the fetches still count
// in cpuMemOps/cpuCyclesLeft, the cycles are cpu_runOpcode's. RTI, MVN, MVP, XCE (and the
// debug address $03FDE0) run through cpu_runOpcode; BRK, COP, WAI, STP, RAM code, emulation
// mode, S below $160 end a run (the drivers take them as before). CPU_DC_CHECK (PC tools,
// SMW_CPU_CACHE_CHECK=1): every run twice, the second time through cpu_runOpcode with the
// same I/O, compared (cpu_decode_check.h); tools/cpu-decode/check.sh.
//
// Memory: kDcMaxIns decoded instructions (12 bytes each) and kDcSlots block slots (8 bytes),
// 112 KB, allocated at the first run, and the page tables (16 KB on the 3DS); when full, all
// of it is dropped and decoded again.

typedef struct DcIns {
  uint8_t op;     // the opcode
  uint8_t len;    // its bytes
  uint8_t flags;  // kCpuDcStop, kCpuDcStopSp (the driver's filter), kDcSlow, kDcEnd, kDcNone
  uint8_t b3;     // operand byte 3
  uint16_t pc;    // its address (in the block's bank)
  uint16_t w;     // operand bytes 1-2
  uint32_t link;  // a jump with a fixed target (LINK_OPS, gen.py): its DcIns + 1, once looked up
} DcIns;
#define DC_B1(i) ((uint8_t)(i)->w)
#define DC_B2(i) ((uint8_t)((i)->w >> 8))
#define DC_B3(i) ((i)->b3)
#define DC_W1(i) ((i)->w)

#include <limits.h>

#define DC_INLINE static inline __attribute__((always_inline))
// The operations (ADC, LDA, ROL, ...: cpu_decode_ops.h) out of line: the run loop's switch
// stays ~35 KB of ARM code instead of ~95 KB (the Old 3DS's 16 KB instruction cache; ~5%
// more x86 instructions per instruction on PC). DC_OPFN=...: another choice (A/B).
#ifndef DC_OPFN
#define DC_OPFN static __attribute__((noinline))
#endif

// Memory: cpu_read/cpu_write's WRAM and ROM paths from a table of 8 KB pages (2048 for the
// 24-bit address space; built by dc_ready: what those paths map there, linearly), inline,
// the access counted in *acc (added to cpuMemOps/cpuCyclesLeft at the end of a run);
// anything else (SRAM: cart->ram changes between runs; I/O) through cpu_read/cpu_write.
static const uint8_t *g_dc_rpage[2048];
static uint8_t *g_dc_wpage[2048];

DC_INLINE uint8_t dc_read(Cpu *cpu, uint32_t *acc, uint32_t adr) {
  const uint8_t *p = g_dc_rpage[(adr >> 13) & 0x7ff];
  if (p) {
    (*acc)++;
    uint8_t v = p[adr & 0x1fff];
    DCC_FAST_READ(adr, v);
    return v;
  }
  return cpu_read(cpu, adr);
}

DC_INLINE void dc_write(Cpu *cpu, uint32_t *acc, uint32_t adr, uint8_t val) {
  uint8_t *p = g_dc_wpage[(adr >> 13) & 0x7ff];
  if (p) {
    (*acc)++;
    DCC_STORE(p[adr & 0x1fff], adr, val);
    return;
  }
  cpu_write(cpu, adr, val);
}

#include "cpu_decode_ops.h"

enum {
  kDcMaxIns = 8192,       // decoded instructions
  kDcSlotBits = 11,       // block slots (a hash of the start address and widths)
  kDcSlots = 1 << kDcSlotBits,
  kDcBlockMax = 48,       // instructions in a block (then it continues in the next one)
  kDcSpMin = 0x160,       // S below this after an instruction ends a run (RunCode's stack check)
  // DcIns.flags (and kCpuDcStop, kCpuDcStopSp from the filter)
  kDcSlow = 0x10,         // run through cpu_runOpcode
  kDcEnd = 0x20,          // not an instruction: the block ends, the next one is looked up
  kDcNone = 0x40,         // not an instruction: nothing at this address can be cached
};

typedef struct DcSlot {
  uint32_t key;  // 0x80000000 | M << 25 | X << 24 | bank << 16 | address; 0: empty
  uint32_t idx;  // its first DcIns
} DcSlot;

static DcIns *g_dc_ins;
static DcSlot *g_dc_slot;
static uint32_t g_dc_used, g_dc_blocks, g_dc_gen, g_dc_peak_used, g_dc_peak_blocks;
static const uint8_t *g_dc_rom;
static uint32_t g_dc_rom_size;
static uint8_t (*g_dc_filter)(uint32_t addr);
static DcIns *g_dc_hint;   // where the last run stopped (the next run usually starts there)
static uint32_t g_dc_hint_key;
static bool g_dc_env_read;
bool g_cpu_dc_off;
uint32_t g_cpu_dc_flushes;  // the cache was full (statistics)

#ifdef CPU_DC_CHECK
static void dcc_init(void);
#endif

static void dc_clear(void) {
  if (g_dc_slot)
    memset(g_dc_slot, 0, kDcSlots * sizeof(DcSlot));
  g_dc_used = g_dc_blocks = 0;
  g_dc_hint = NULL;
  g_dc_gen++;  // links into the old blocks are gone
}

void cpu_dcStats(uint32_t *ins, uint32_t *blocks, uint32_t *max_ins, uint32_t *flushes, uint32_t *bytes) {
  *ins = g_dc_peak_used, *blocks = g_dc_peak_blocks, *max_ins = kDcMaxIns, *flushes = g_cpu_dc_flushes;
  *bytes = g_dc_ins ? kDcMaxIns * sizeof(DcIns) + kDcSlots * sizeof(DcSlot) : 0;
}

void cpu_dcFlush(void) {
  dc_clear();
  g_dc_rom = NULL, g_dc_rom_size = 0;
}

void cpu_dcSetFilter(uint8_t (*filter)(uint32_t addr)) {
  g_dc_filter = filter;
  cpu_dcFlush();
}

static void dc_buildPages(Snes *snes) {
  Cart *cart = snes->cart;
  for (uint32_t i = 0; i < 2048; i++) {
    uint32_t bank = i >> 3, a = (i & 7) << 13;
    const uint8_t *r = NULL;
    uint8_t *w = NULL;
    if ((bank & 0xfe) == 0x7e)
      r = w = snes->ram + ((bank & 1) << 16 | a);
    else if (a & 0x8000)
      r = cart->rom + (((bank & 0x7f) << 15 | (a & 0x7fff)) & (cart->romSize - 1));
    else if (a < 0x2000 && !(bank & 0x40))
      r = w = snes->ram + a;
    g_dc_rpage[i] = r, g_dc_wpage[i] = w;
  }
}

// The cache is for this cart's ROM (allocated at the first run; a new ROM: decoded anew).
static bool dc_ready(Snes *snes) {
  Cart *cart = snes->cart;
  if (cart->type != 1 || !cart->rom || cart->romSize < 0x8000 || (cart->romSize & (cart->romSize - 1)))
    return false;
  if (cart->rom == g_dc_rom && cart->romSize == g_dc_rom_size)
    return true;
  if (!g_dc_env_read) {  // PC tools: SMW_CPU_CACHE=0, the old path (A/B)
    const char *env = getenv("SMW_CPU_CACHE");
    g_dc_env_read = true;
    if (env && *env == '0')
      g_cpu_dc_off = true;
#ifdef CPU_DC_CHECK
    dcc_init();
#endif
    if (g_cpu_dc_off)
      return false;
  }
  if (!g_dc_ins) {
    g_dc_ins = malloc(kDcMaxIns * sizeof(DcIns));
    g_dc_slot = calloc(kDcSlots, sizeof(DcSlot));
    if (!g_dc_ins || !g_dc_slot) {
      free(g_dc_ins), free(g_dc_slot);
      g_dc_ins = NULL, g_dc_slot = NULL;
      g_cpu_dc_off = true;
      return false;
    }
  }
  dc_clear();
  dc_buildPages(snes);
  g_dc_rom = cart->rom, g_dc_rom_size = cart->romSize;
  return true;
}

static inline uint8_t dc_romByte(uint32_t bank, uint16_t adr) {  // cpu_read's ROM path
  return g_dc_rom[((bank & 0x7f) << 15 | (adr & 0x7fff)) & (g_dc_rom_size - 1)];
}

static DcIns *dc_lookup(Cpu *cpu);

// Decodes the block at key into a new slot: up to a jump, a change of the register widths,
// an instruction run through cpu_runOpcode, kDcBlockMax instructions or the end of the ROM
// part of the bank; a kDcNone entry when its first instruction can't be cached.
static DcIns *dc_decode(Cpu *cpu, uint32_t key, DcSlot *slot) {
  if (g_dc_used + kDcBlockMax + 1 > kDcMaxIns || g_dc_blocks >= kDcSlots / 4 * 3) {
    dc_clear();  // full: everything again
    g_cpu_dc_flushes++;
    return dc_lookup(cpu);
  }
  uint32_t bank = key >> 16 & 0xff;  // $00-$7D, $FE/$FF (dc_lookup)
  uint16_t pc = (uint16_t)key;
  bool m = key >> 25 & 1, x = key >> 24 & 1;
  DcIns *first = g_dc_ins + g_dc_used, *p = first;
  for (int n = 0;; n++) {
    if (n == kDcBlockMax || pc < 0x8000) {
      p->op = 0, p->len = 0, p->flags = kDcEnd, p->pc = pc, p->link = 0;
      p++;
      break;
    }
    uint8_t op = dc_romByte(bank, pc);
    uint8_t l = kDcLen[op];
    unsigned len = (l & 7) + ((l & 0x40) && !m) + ((l & 0x20) && !x);
    if (DC_EXIT_OP(op) || pc + len > 0x10000) {
      p->op = 0, p->len = 0, p->flags = n ? kDcEnd : kDcNone, p->pc = pc, p->link = 0;
      p++;
      break;
    }
    p->op = op, p->len = (uint8_t)len, p->pc = pc;
    p->w = len > 1 ? dc_romByte(bank, pc + 1) | (len > 2 ? dc_romByte(bank, pc + 2) << 8 : 0) : 0;
    p->b3 = len > 3 ? dc_romByte(bank, pc + 3) : 0;
    p->flags = g_dc_filter ? g_dc_filter(bank << 16 | pc) & (kCpuDcStop | kCpuDcStopSp) : 0;
    p->link = 0;
    if (DC_SLOW_OP(op) || (bank << 16 | pc) == 0x3FDE0)  // cpu_doOpcode's debug address
      p->flags |= kDcSlow;
    p++;
    if ((p[-1].flags & kDcSlow) || DC_ENDS_BLOCK(op))
      break;
    pc += len;
  }
  slot->key = key, slot->idx = (uint32_t)(first - g_dc_ins);
  g_dc_used = (uint32_t)(p - g_dc_ins);
  g_dc_blocks++;
  if (g_dc_used > g_dc_peak_used)  // (statistics)
    g_dc_peak_used = g_dc_used, g_dc_peak_blocks = g_dc_blocks;
  return first->flags & kDcNone ? NULL : first;
}

// The decoded instruction at the CPU's k:pc for its M/X widths, or NULL (not ROM, emulation
// mode, not cacheable). K is $00-$7F or $FE/$FF (cpu.h's CPU_PROGRAM_BANK): $FE/$FF:8000+ is
// the ROM's (a 4 MiB LoROM's last 64 KiB), its own keys, never WRAM $7E/$7F's (not cached).
static inline DcIns *dc_lookup(Cpu *cpu) {
  uint32_t pc = cpu->pc, k = cpu->k;
  if (pc < 0x8000 || (k & 0xfe) == 0x7e || ((k & 0x80) && k < 0xfe) || cpu->e)
    return NULL;
  uint32_t key = 0x80000000u | (uint32_t)cpu->mf << 25 | (uint32_t)cpu->xf << 24 | k << 16 | pc;
  uint32_t h = (key * 0x9E3779B1u) >> (32 - kDcSlotBits);
  for (;;) {
    DcSlot *s = &g_dc_slot[h];
    if (s->key == key) {
      DcIns *i = g_dc_ins + s->idx;
      return i->flags & kDcNone ? NULL : i;
    }
    if (!s->key)
      return dc_decode(cpu, key, s);
    h = (h + 1) & (kDcSlots - 1);
  }
}

static inline uint32_t dc_key(Cpu *cpu) {
  return 0x80000000u | (uint32_t)cpu->mf << 25 | (uint32_t)cpu->xf << 24 | (uint32_t)cpu->k << 16 | cpu->pc;
}

// A kCpuDcStopSp instruction: does the driver's check act here?
static inline bool dc_stopSp(const CpuDcStops *st, const Cpu *cpu, const DcIns *ins, uint32_t kbank) {
  if (!st || cpu->sp < st->sp)
    return false;
  if (ins->op == 0x60 || ins->op == 0x6b)
    return true;
  uint32_t a = kbank | ins->pc;
  return !(a >= st->from[0] && a < st->to[0]) && !(a >= st->from[1] && a < st->to[1]);
}

static int dc_run(Cpu *cpu, int max_steps, const CpuDcStops *stops, uint32_t *ring, int ring_pos, int *cycles) {
  Snes *snes = (Snes*) cpu->mem;
  DcIns *ins;
  if (g_dc_hint && g_dc_hint_key == dc_key(cpu))
    ins = g_dc_hint;
  else if (!(ins = dc_lookup(cpu)))
    goto single;
  uint32_t kbank = (uint32_t)cpu->k << 16;
  int steps = 0, cyc = 0;
  uint32_t acc = 0;  // memory accesses (cpuMemOps), opcode and operand fetches included
  // The driver's ticks (a step that is a multiple of stops->tick): limit is the next step
  // where a tick or the end of max_steps comes.
  int tick = stops ? stops->tick : 0;
  int tick_at = tick ? tick - ring_pos % tick : INT_MAX;
  int limit = max_steps < tick_at ? max_steps : tick_at;
  g_dc_hint = NULL;
  for (;;) {
    uint8_t f = ins->flags;
    if (f) {
      if (f & kDcEnd)
        goto dc_find;
      if (steps && ((f & kCpuDcStop) || ((f & kCpuDcStopSp) && dc_stopSp(stops, cpu, ins, kbank)))) {
        g_dc_hint = ins, g_dc_hint_key = dc_key(cpu);
        break;
      }
    }
    if (steps == limit) {
      if (steps == max_steps) {
        g_dc_hint = ins, g_dc_hint_key = dc_key(cpu);
        break;
      }
#ifdef CPU_DC_CHECK
      if (g_dcc_mode)
        dcc_log(ring_pos + steps, 0, 5);
#endif
      stops->tick_fn(stops->ctx, ring_pos + steps);
      tick_at += tick;
      limit = max_steps < tick_at ? max_steps : tick_at;
    }
    ring[(ring_pos + steps) & 15] = kbank | ins->pc;  // (the first one: the driver's, the same)
    steps++;
    if (f & kDcSlow) {
      cpu->pc = ins->pc;
      cyc += cpu_runOpcode(cpu);
      if (cpu->sp < kDcSpMin)  // (RTI)
        break;
      goto dc_find;
    }
#ifdef CPU_DC_CHECK
    if (g_dcc_mode)  // the opcode and operand fetches cpu_runOpcode logs
      for (int i = 0; i < ins->len; i++)
        dcc_log(kbank | (uint16_t)(ins->pc + i), i == 0 ? ins->op : i == 3 ? ins->b3 : (uint8_t)(ins->w >> (8 * (i - 1))), 1);
#endif
    cpu->pc = ins->pc + ins->len;
    acc += ins->len;
    cpu->cyclesUsed = cyclesPerOpcode[ins->op];
#define DC_NEXT { cyc += cpu->cyclesUsed; ins++; continue; }
#define DC_SPCHECK if (cpu->sp < kDcSpMin) { cyc += cpu->cyclesUsed; break; }
#define DC_RETURN { cyc += cpu->cyclesUsed; goto dc_out; }
    switch (ins->op) {
#define DC_OPS_CASES
#include "cpu_decode_ops.h"
#undef DC_OPS_CASES
    default:
      assert(0);
    }
    // DC_SPCHECK's break: out of the switch, then out of the run
    break;
#undef DC_NEXT
#undef DC_SPCHECK
#undef DC_RETURN
  dc_link:  // a fixed target: linked after the first lookup
    cyc += cpu->cyclesUsed;
    kbank = (uint32_t)cpu->k << 16;
    if (ins->link) {
      ins = g_dc_ins + ins->link - 1;
      continue;
    } else {
      DcIns *from = ins;
      uint32_t gen = g_dc_gen;
      if (!(ins = dc_lookup(cpu)))
        break;
      if (gen == g_dc_gen)  // (not if the lookup emptied the full cache)
        from->link = (uint32_t)(ins - g_dc_ins) + 1;
      continue;
    }
  dc_jump:
    cyc += cpu->cyclesUsed;
  dc_find:
    if (!(ins = dc_lookup(cpu)))
      break;
    kbank = (uint32_t)cpu->k << 16;
  }
dc_out:
  snes->cpuMemOps += acc;
  snes->cpuCyclesLeft += acc * 8;
  if (cycles)
    *cycles = cyc;
  return steps;
single: {
    ring[ring_pos & 15] = (uint32_t)cpu->k << 16 | cpu->pc;
    int c = cpu_runOpcode(cpu);
    if (cycles)
      *cycles = c;
    return 1;
  }
}


#ifdef CPU_DC_CHECK
static bool (*g_dcc_hook)(void *ctx, const Cpu *cpu, int step);
static void *g_dcc_hook_ctx;
static uint64_t g_dcc_runs, g_dcc_steps, g_dcc_bad, g_dcc_unchecked;

void cpu_dcCheckHook(bool (*acts)(void *ctx, const Cpu *cpu, int step), void *ctx) {
  g_dcc_hook = acts, g_dcc_hook_ctx = ctx;
}

static void dcc_print(void) {
  fprintf(stderr, "[cpu cache check] %llu runs, %llu instructions compared: %llu differ (%llu not compared: too many accesses)\n",
          (unsigned long long)g_dcc_runs, (unsigned long long)g_dcc_steps, (unsigned long long)g_dcc_bad,
          (unsigned long long)g_dcc_unchecked);
}

static void dcc_init(void) {
  const char *env = getenv("SMW_CPU_CACHE_CHECK");
  if (env && *env == '1' && !g_dcc_on) {
    g_dcc_on = true;
    atexit(&dcc_print);
  }
}

static bool dcc_sameCpu(const Cpu *a, const Cpu *b) {
  return a->a == b->a && a->x == b->x && a->y == b->y && a->sp == b->sp && a->pc == b->pc && a->dp == b->dp &&
         a->k == b->k && a->db == b->db && a->c == b->c && a->z == b->z && a->v == b->v && a->n == b->n &&
         a->i == b->i && a->d == b->d && a->xf == b->xf && a->mf == b->mf && a->e == b->e &&
         a->irqWanted == b->irqWanted && a->nmiWanted == b->nmiWanted && a->waiting == b->waiting &&
         a->stopped == b->stopped && a->cyclesUsed == b->cyclesUsed && a->spBreakpoint == b->spBreakpoint;
}

static int dcc_run(Cpu *cpu, int max_steps, const CpuDcStops *stops, uint32_t *ring, int ring_pos, int *cycles) {
  Snes *snes = (Snes*) cpu->mem;
  if (max_steps > kDccMaxSteps)  // (the driver calls again: the same results, each part compared)
    max_steps = kDccMaxSteps;
  Cpu c0 = *cpu;
  uint8_t ops0 = snes->cpuMemOps, left0 = snes->cpuCyclesLeft;
  uint32_t ring0[16], ring1[16];
  memcpy(ring0, ring, sizeof(ring0));
  g_dcc_n[0] = g_dcc_n[1] = 0, g_dcc_undo_n = 0, g_dcc_overflow = g_dcc_mismatch = false;
  g_dcc_mode = 1;
  int cyc1 = 0;
  int steps = dc_run(cpu, max_steps, stops, ring, ring_pos, &cyc1);
  g_dcc_mode = 0;
  if (cycles)
    *cycles = cyc1;
  if (g_dcc_overflow && !g_dcc_fake_io) {
    g_dcc_unchecked++;
    return steps;
  }
  Cpu c1 = *cpu;
  uint8_t ops1 = snes->cpuMemOps, left1 = snes->cpuCyclesLeft;
  memcpy(ring1, ring, sizeof(ring1));
  for (int i = g_dcc_undo_n - 1; i >= 0; i--)
    *g_dcc_undo_ptr[i] = g_dcc_undo_old[i];
  *cpu = c0;
  snes->cpuMemOps = ops0, snes->cpuCyclesLeft = left0;
  memcpy(ring, ring0, sizeof(ring0));
  g_dcc_mode = 2;
  int cyc2 = 0, past = -1;
  for (int i = 0; i < steps; i++) {
    ring[(ring_pos + i) & 15] = (uint32_t)cpu->k << 16 | cpu->pc;
    if (i) {
      if (past < 0 && (i >= max_steps || (g_dcc_hook && g_dcc_hook(g_dcc_hook_ctx, cpu, ring_pos + i))))
        past = i;
      if (stops && stops->tick && (ring_pos + i) % stops->tick == 0)  // where the driver's tick comes
        dcc_log(ring_pos + i, 0, 5);
    }
    cyc2 += cpu_runOpcode(cpu);
  }
  g_dcc_mode = 0;
  g_dcc_runs++, g_dcc_steps += steps;
  bool same = !g_dcc_mismatch && !g_dcc_overflow && past < 0 && dcc_sameCpu(&c1, cpu) && cyc1 == cyc2 &&
              ops1 == snes->cpuMemOps && left1 == snes->cpuCyclesLeft && !memcmp(ring1, ring, sizeof(ring1)) &&
              g_dcc_n[0] == g_dcc_n[1];
  int first = -1;
  for (int i = 0; same && i < g_dcc_n[0]; i++) {
    const DccAcc *a = &g_dcc_log[0][i], *b = &g_dcc_log[1][i];
    if (a->adr != b->adr || a->val != b->val || a->kind != b->kind)
      same = false, first = i;
  }
  if (!same) {
    if (g_dcc_bad++ < 50) {
      fprintf(stderr, "[cpu cache check] run at $%02x:%04x (M%d X%d, %d steps) differs:%s%s%s%s%s%s%s",
              c0.k, c0.pc, c0.mf, c0.xf, steps, past >= 0 ? " ran past the driver's check" : "",
              dcc_sameCpu(&c1, cpu) ? "" : " registers", cyc1 == cyc2 ? "" : " cycles",
              g_dcc_n[0] == g_dcc_n[1] && first < 0 ? "" : " accesses", g_dcc_overflow ? " (overflow)" : "",
              ops1 == snes->cpuMemOps && left1 == snes->cpuCyclesLeft ? "" : " counters",
              memcmp(ring1, ring, sizeof(ring1)) ? " ring" : "");
      if (past >= 0)
        fprintf(stderr, " (step %d)", past);
      if (first >= 0)
        fprintf(stderr, " (access %d: %06x=%02x/%d vs %06x=%02x/%d)", first, g_dcc_log[0][first].adr,
                g_dcc_log[0][first].val, g_dcc_log[0][first].kind, g_dcc_log[1][first].adr, g_dcc_log[1][first].val,
                g_dcc_log[1][first].kind);
      fprintf(stderr, "\n  decoded: A=%04x X=%04x Y=%04x S=%04x PC=%02x:%04x D=%04x B=%02x P=%02x cyc %d\n"
              "  plain:   A=%04x X=%04x Y=%04x S=%04x PC=%02x:%04x D=%04x B=%02x P=%02x cyc %d\n",
              c1.a, c1.x, c1.y, c1.sp, c1.k, c1.pc, c1.dp, c1.db, cpu_getFlags(&c1), cyc1,
              cpu->a, cpu->x, cpu->y, cpu->sp, cpu->k, cpu->pc, cpu->dp, cpu->db, cpu_getFlags(cpu), cyc2);
    }
  }
  if (cycles)
    *cycles = cyc2;
  return steps;
}
#endif

int cpu_dcRun(Cpu *cpu, int max_steps, const CpuDcStops *stops, uint32_t *ring, int ring_pos, int *cycles) {
  Snes *snes = (Snes*) cpu->mem;
  // What cpu_runOpcode does differently before an instruction (an interrupt, STP's stop, a
  // C function's return breakpoint, cpu_doOpcode's assert) or no cache: one step there.
  if (g_cpu_dc_off || cpu->stopped || cpu->spBreakpoint || cpu->nmiWanted || (cpu->irqWanted && !cpu->i) ||
      (cpu->sp < 0x150 && cpu->sp != 0x100) || !dc_ready(snes)) {
    ring[ring_pos & 15] = (uint32_t)cpu->k << 16 | cpu->pc;
    int c = cpu_runOpcode(cpu);
    if (cycles)
      *cycles = c;
    return 1;
  }
#ifdef CPU_DC_CHECK
  if (g_dcc_on)
    return dcc_run(cpu, max_steps, stops, ring, ring_pos, cycles);
#endif
  return dc_run(cpu, max_steps, stops, ring, ring_pos, cycles);
}
