// The decode cache's opcode fuzzer (tools/cpu-decode/check.sh): random ROM code and random
// CPU states, each run through cpu_dcRun in the check mode (CPU_DC_CHECK, cpu_decode_check.h):
// decoded, then through cpu_runOpcode from the same state, compared (registers, cycles,
// counters, every access). No bus: I/O reads are made up, I/O writes dropped. A random
// filter and random stop rules, with a hook that says where they should have stopped a run.
//   fuzz TRIALS SEED
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "types.h"
#include "snes/snes.h"
#include "snes/cpu.h"
#include "snes/cart.h"

extern Snes *g_snes;
extern bool g_dcc_fake_io;

static uint32_t g_seed, g_filter_seed;
static uint32_t Rand(void) {
  g_seed ^= g_seed << 13, g_seed ^= g_seed >> 17, g_seed ^= g_seed << 5;
  return g_seed;
}

static uint8_t Filter(uint32_t addr) {  // about 1 in 16 addresses: a stop, 1 in 8: a stack stop
  uint32_t h = (addr ^ g_filter_seed) * 0x9E3779B1u;
  h ^= h >> 15;
  return ((h & 15) == 0 ? kCpuDcStop : 0) | ((h >> 4 & 7) == 0 ? kCpuDcStopSp : 0);
}

static CpuDcStops g_stops;
static void Tick(void *ctx, int step) {  // (its timing is compared: the check logs it)
  (void)ctx, (void)step;
}

static bool WouldAct(void *ctx, const Cpu *cpu, int step) {  // what the stop rules ask for
  (void)ctx;
  uint32_t addr = (uint32_t)cpu->k << 16 | cpu->pc;
  if (cpu->pc < 0x8000 || (cpu->k & 0xfe) == 0x7e || cpu->k >= 0x80)
    return false;  // not ROM: the run ends there anyway
  uint8_t f = Filter(addr);
  if (f & kCpuDcStop)
    return true;
  if ((f & kCpuDcStopSp) && cpu->sp >= g_stops.sp) {
    uint8_t op = g_snes->cart->rom[((cpu->k & 0x7f) << 15 | (cpu->pc & 0x7fff)) & (g_snes->cart->romSize - 1)];
    if (op == 0x60 || op == 0x6b)
      return true;
    if (!(addr >= g_stops.from[0] && addr < g_stops.to[0]) && !(addr >= g_stops.from[1] && addr < g_stops.to[1]))
      return true;
  }
  return false;
}

int main(int argc, char **argv) {
  int trials = argc > 1 ? atoi(argv[1]) : 100000;
  g_seed = argc > 2 ? (uint32_t)atoi(argv[2]) * 2654435761u + 1 : 1;
  setenv("SMW_CPU_CACHE_CHECK", "1", 1);
  static uint8_t ram[0x20000];
  Snes *snes = snes_init(ram);
  g_snes = snes;
  Cart *cart = snes->cart;
  cart->type = 1;
  cart->romSize = 0x80000;
  cart->rom = malloc(cart->romSize);
  cart->ramSize = 0x800;
  cart->ram = calloc(1, cart->ramSize);
  g_dcc_fake_io = true;
  cpu_dcSetFilter(&Filter);
  cpu_dcCheckHook(&WouldAct, NULL);
  Cpu *cpu = snes->cpu;
  uint32_t ring[16] = { 0 };
  long steps = 0;
  for (int t = 0; t < trials; t++) {
    if (t % 256 == 0) {  // new code: mostly random bytes, some runs of common opcodes
      for (uint32_t i = 0; i < cart->romSize; i++)
        cart->rom[i] = (uint8_t)Rand();
      static const uint8_t common[] = { 0xa9, 0xad, 0xbd, 0x8d, 0x9d, 0xc9, 0xd0, 0xf0, 0x80, 0x20, 0x22, 0x60, 0x6b,
                                        0xe8, 0xca, 0x29, 0x18, 0x69, 0x38, 0xe9, 0xc2, 0xe2, 0x48, 0x68, 0xb9, 0xa5 };
      for (uint32_t i = 0; i < cart->romSize; i += 1 + Rand() % 3)
        if (Rand() % 2)
          cart->rom[i] = common[Rand() % sizeof(common)];
      cpu_dcFlush();
      g_filter_seed = Rand();
    }
    for (int i = 0; i < 64; i++)
      ram[Rand() % 0x20000] = (uint8_t)Rand();
    cpu->a = (uint16_t)Rand(), cpu->x = (uint16_t)Rand(), cpu->y = (uint16_t)Rand();
    uint32_t r = Rand();
    cpu->mf = r & 1, cpu->xf = r >> 1 & 1, cpu->c = r >> 2 & 1, cpu->z = r >> 3 & 1, cpu->v = r >> 4 & 1;
    cpu->n = r >> 5 & 1, cpu->i = r >> 6 & 1, cpu->d = (r >> 7 & 15) == 0, cpu->e = false;
    if (cpu->xf)
      cpu->x &= 0xff, cpu->y &= 0xff;
    cpu->sp = Rand() % 16 ? 0x180 + Rand() % 0x80 : 0xff80 + Rand() % 0x80;  // (some wrap around)
    cpu->dp = Rand() % 4 ? 0 : (uint16_t)Rand();
    static const uint8_t banks[] = { 0x00, 0x7e, 0x7f, 0x01, 0x80, 0x70 };
    cpu->db = Rand() % 4 ? banks[Rand() % sizeof(banks)] : (uint8_t)Rand();
    do
      cpu->k = Rand() % 0x80;
    while ((cpu->k & 0xfe) == 0x7e);
    uint8_t op;
    do {  // (the drivers take WAI, STP, BRK, COP themselves: not where a run starts)
      cpu->pc = 0x8000 | (uint16_t)Rand();
      op = cart->rom[((cpu->k & 0x7f) << 15 | (cpu->pc & 0x7fff)) & (cart->romSize - 1)];
    } while (op == 0xcb || op == 0xdb || op == 0x00 || op == 0x02);
    cpu->waiting = cpu->stopped = cpu->irqWanted = cpu->nmiWanted = false;
    cpu->spBreakpoint = 0;
    g_stops.sp = 0x180 + Rand() % 0x90;
    g_stops.tick = Rand() % 2 ? 16 : 0, g_stops.tick_fn = &Tick;
    for (int i = 0; i < 2; i++) {
      g_stops.from[i] = (uint32_t)cpu->k << 16 | (0x8000 + Rand() % 0x8000);
      g_stops.to[i] = g_stops.from[i] + Rand() % 0x400;
    }
    int cycles;
    steps += cpu_dcRun(cpu, 1 + Rand() % 64, &g_stops, ring, Rand() % 16, &cycles);
  }
  printf("fuzz: %d runs, %ld instructions\n", trials, steps);
  return 0;
}
