
#ifndef CPU_H
#define CPU_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include "saveload.h"

typedef struct Cpu Cpu;

struct Cpu {
  // reference to memory handler, for reading//writing
  void* mem;
  uint8_t memType; // used to define which type mem is
  // registers
  uint16_t a;
  uint16_t x;
  uint16_t y;
  uint16_t sp;
  uint16_t pc;
  uint16_t dp; // direct page (D)
  uint8_t k; // program bank (PB)
  uint8_t db; // data bank (B)
  // flags
  bool c;
  bool z;
  bool v;
  bool n;
  bool i;
  bool d;
  bool xf;
  bool mf;
  bool e;
  // interrupts
  bool irqWanted;
  bool nmiWanted;
  // power state (WAI/STP)
  bool waiting;
  bool stopped;
  // internal use
  uint8_t cyclesUsed; // indicates how many cycles an opcode used
  uint16_t spBreakpoint;
  bool in_emu;
};

extern struct Cpu *g_cpu;
bool HookedFunctionRts(int is_long);

Cpu* cpu_init(void* mem, int memType);
void cpu_free(Cpu* cpu);
void cpu_reset(Cpu* cpu);
int cpu_runOpcode(Cpu* cpu);
uint8_t cpu_getFlags(Cpu *cpu);
void cpu_setFlags(Cpu *cpu, uint8_t val);
void cpu_saveload(Cpu *cpu, SaveLoadInfo *sli);

#if defined(SMW_UBERASM) || defined(SMW_AMK)
// The program bank K after a long jump or return (JSL, JML, RTL, RTI): banks $80-$FD as
// their mirrors $00-$7D (the C's hooks and the hack drivers' checks take those), but $FE and
// $FF as they are: a 4 MiB LoROM's last 64 KiB of ROM ($3F0000+) is reachable only there
// ($7E/$7F are WRAM), and a hack's JSL $FEA270 runs its code there (Uncharted World).
// Without the flags: upstream's & 0x7f, every bank $80-$FF as $00-$7F.
#define CPU_PROGRAM_BANKS_FE_FF
static inline uint8_t cpu_programBank(uint8_t k) {
  return k >= 0xfe ? k : k & 0x7f;
}
#define CPU_PROGRAM_BANK(k) cpu_programBank(k)
#define CPU_BAD_PROGRAM_BANK(k) (((k) & 0x80) && (k) < 0xfe)
#else
#define CPU_PROGRAM_BANK(k) ((k) & 0x7f)
#define CPU_BAD_PROGRAM_BANK(k) ((k) & 0x80)
#endif

#if (defined(SMW_UBERASM) || defined(SMW_AMK)) && !defined(CPU_DECODE_CACHE_OFF) && !defined(CPU_FAST_MEM_OFF) && \
    !defined(SNES_EMULATE_OPEN_BUS)
// A ROM hack's own 65816 code (smw_uberasm.c, smw_amk.c) runs from a cache of decoded ROM
// instructions (cpu_decode.h): the same results as cpu_runOpcode, one step at a time.
// CPU_DECODE_CACHE_OFF: not built; g_cpu_dc_off (smw.ini [Menu] CpuCache = off, or
// SMW_CPU_CACHE=0 in the environment, PC tools): cpu_dcRun runs cpu_runOpcode (A/B checks).
#define CPU_DECODE_CACHE
// A driver's filter marks the addresses where its checks before an instruction could act:
// kCpuDcStop: a run stops there; kCpuDcStopSp: when S >= stops->sp, but not in the address
// ranges stops->from/to (except at an RTS/RTL). tick_fn(ctx, step) runs before the
// instruction of every step that is a multiple of tick (the driver's per-step timing).
enum { kCpuDcStop = 1, kCpuDcStopSp = 2 };
typedef struct CpuDcStops {
  int sp;
  uint32_t from[2], to[2];
  int tick;
  void (*tick_fn)(void *ctx, int step);
  void *ctx;
} CpuDcStops;
extern bool g_cpu_dc_off;
void cpu_dcFlush(void);  // the ROM changed (another hack): decode it again
void cpu_dcSetFilter(uint8_t (*filter)(uint32_t addr));
void cpu_dcStats(uint32_t *ins, uint32_t *blocks, uint32_t *max_ins, uint32_t *flushes, uint32_t *bytes);  // (peak use)
// Runs 1 to max_steps instructions (the first one unchecked), the address of each in
// ring[(ring_pos + n) & 15]; returns how many, their cycles in *cycles.
int cpu_dcRun(Cpu *cpu, int max_steps, const CpuDcStops *stops, uint32_t *ring, int ring_pos, int *cycles);
#ifdef CPU_DC_CHECK  // PC tools: whether the driver's checks act before the instruction at step
void cpu_dcCheckHook(bool (*acts)(void *ctx, const Cpu *cpu, int step), void *ctx);
#endif
#endif
#endif
