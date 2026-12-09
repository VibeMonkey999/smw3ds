// AddmusicK's SPC700 sound driver in C (SMW_AMK; src/smw_amk_driver.c).
#ifndef SMW_AMK_DRIVER_H_
#define SMW_AMK_DRIVER_H_

#include "types.h"

#ifdef SMW_AMK
#include <stdbool.h>
#include <setjmp.h>
#include <stddef.h>
#include "snes/apu.h"

// --- For smw_amk.c and the tools ---

// How AddmusicK hacks' audio is made: 0 = the emulated SPC700 only (as before the C
// driver), 1 = the C driver where the hack's engine is a known AddmusicK version (the
// default), 2 = the C driver checked against the emulated SPC700 at every tick (PC tools,
// AMK_DRIVER_VERIFY builds: the emulated SPC700's result is kept and differences are
// printed).
extern int g_amk_driver_mode;

// The hack's engine was uploaded (or the APU reset): look for a known version again.
void AmkDrv_Reset(void);
// One audio block (534 samples) of the APU: the C driver where it can, else the SPC700.
void AmkDrv_RenderBlock(Apu *apu);
// The 65816 is about to run the APU in step (RtlApuBeginSync), with new port values: a
// tick in C that runs on past the last block takes them (run again if it read them late)
// and makes its remaining DSP writes now.
void AmkDrv_BeginExternal(Apu *apu);
// Which engine plays: "1.0.8" (that AddmusicK version in C), "SPC700" (an engine the C
// driver doesn't know: emulated), "?" (not known yet: emulated, e.g. after a song upload).
const char *AmkDrv_Status(void);
// The C driver plays now (the SPC700 parked in the main loop).
bool AmkDrv_InC(void);
// The known version an engine is ("AMK 1.0.8"; the C driver plays it), NULL if none: engine,
// len bytes as uploaded to ARAM $0400 (the first block at $0F:8000). For the ROM picker.
const char *AmkDrv_EngineName(const uint8 *engine, size_t len);

// Counters for tools and the DEBUG page.
typedef struct AmkDrvStats {
  uint32 ticks_c;          // timer ticks the C driver ran
  uint32 ticks_emulated;   // ticks the C driver gave to the SPC700 (unsupported there)
  uint32 verify_ticks;     // AMK_DRIVER_VERIFY: ticks compared
  uint32 verify_mismatch;  // ... and how many differed
  uint32 reruns;           // ticks run again with the next block's port values
} AmkDrvStats;
extern AmkDrvStats g_amk_drv_stats;

// --- For the version ports (smw_amk_drv_*.c) ---

// A known AddmusicK engine: recognised by its code bytes (FNV-1a over [0x400, code_end)
// without the operand bytes at masks[], which hold addresses of the hack's own data:
// song and sound effect tables after the code).
enum { kAmkMaxMasks = 32 };
typedef struct AmkCtx AmkCtx;
typedef struct AmkVersion {
  const char *name;
  uint16 main_loop;     // "MOV Y,$FD; BEQ" at the top of the main loop
  uint16 code_end;
  uint32 hash;
  uint16 masks[kAmkMaxMasks];  // each masks 2 bytes; 0 ends the list
  // The engine's main loop from after "MOV Y,$FD; BEQ" (Y = ticks, 1-15) until it waits
  // again. Calls AmkCtx_Unsupported for anything the port doesn't do.
  void (*tick)(AmkCtx *c, uint8 y);
  uint32 flags;         // the port's own variant flags
} AmkVersion;

enum { kAmkDspBufSize = 512 };
struct AmkCtx {
  uint8 *ram;               // ARAM: the engine's variables are its own, in place
  Apu *apu;
  const AmkVersion *ver;
  // SPC700 cycles the engine has spent in this tick so far, from the start of the main
  // loop's "MOV Y,$FD" (AMK_CYCLES): when a DSP write happens, the start of the writing
  // instruction; at the end, the start of the next "MOV Y,$FD" (after the BRA back). The
  // framework applies each DSP write on its own cycle and starts the next poll there, so
  // ticks run late and merge (Y > 1) as on the SPC700. A port that doesn't count (0 at
  // the end): its writes all at the tick's start, the next poll 7 cycles later.
  uint32 cyc;
  // DSP writes of this tick, applied when it ends (so an unsupported tick can be undone).
  uint16 ndsp;
  uint8 dsp_adr[kAmkDspBufSize], dsp_val[kAmkDspBufSize];
  uint32 dsp_cyc[kAmkDspBufSize];  // cyc at each write
  uint8 dsp_written[128 / 8];  // registers written this tick (reads see the new value)
  uint8 dsp_shadow[128];
  uint8 ports_out[4];
  // Port reads on their cycles (AmkPortIn): the 65816's new values come with the next
  // audio block, from cycle block_end (the tick's cycles count from tick_start) on.
  uint32 tick_start, block_end;
  uint8 ports_now[4], ports_next[4];
  bool ports_next_known;
  uint8 late_ports;         // bit i: port i read at or after block_end
  uint8 nport_reads;        // (verify builds compare their cycles)
  uint32 port_read_cyc[8];
  uint8 ports_written;      // bit i: port i written this tick
  uint8 last_dsp_adr;       // $F2 as the SPC700 would leave it
  bool dsp_adr_set;
  jmp_buf unsupported;
};

// The tick can't be done in C: undo it, the SPC700 runs it (doesn't return).
void AmkCtx_Unsupported(AmkCtx *c, const char *why) __attribute__((noreturn));

static inline uint8 AmkDspRead(AmkCtx *c, uint8 reg) {
  reg &= 0x7f;
  if (c->dsp_written[reg >> 3] & (1 << (reg & 7)))
    return c->dsp_shadow[reg];
  return dsp_read(c->apu->dsp, reg);
}

static inline void AmkDspWrite(AmkCtx *c, uint8 reg, uint8 val) {
  // $F2 = reg, $F3 = val; the SPC700 only writes the DSP for registers below $80.
  c->last_dsp_adr = reg, c->dsp_adr_set = true;
  if (reg >= 0x80)
    return;
  if (c->ndsp >= kAmkDspBufSize)
    AmkCtx_Unsupported(c, "too many DSP writes");
  c->dsp_adr[c->ndsp] = reg, c->dsp_val[c->ndsp] = val, c->dsp_cyc[c->ndsp] = c->cyc, c->ndsp++;
  c->dsp_written[reg >> 3] |= 1 << (reg & 7);
  c->dsp_shadow[reg] = val;
}

// The SPC700 cycles of the instructions just done (cycle counting, see AmkCtx.cyc).
#define AMK_CYCLES(c, n) ((c)->cyc += (n))

// $F4+i as the engine's "MOV A,$F4+X; CBNE $F4+X,back" starting on cycle c->cyc reads it
// (both reads agree; if the 65816's next value arrives between them, it loops: 12 more
// cycles, added to c->cyc). Reads after the block's end get the next block's value; while
// it isn't known yet, the tick is run again when it is (smw_amk_driver.c).
uint8 AmkPortIn(AmkCtx *c, int i);

// $F4-$F7 written (the 65816 reads them).
static inline void AmkPortOut(AmkCtx *c, int i, uint8 v) {
  c->ports_out[i & 3] = v;
  c->ports_written |= 1 << (i & 3);
}

static inline uint16 AmkWord(const uint8 *ram, uint16 a) {
  return ram[a] | ram[(uint16)(a + 1)] << 8;
}

extern const AmkVersion kAmkVersions108[];  // smw_amk_drv_108.c: AddmusicK 1.0.5-1.0.8
extern const AmkVersion kAmkVersions109[];  // smw_amk_drv_109.c: AddmusicK 1.0.9-1.0.11

#endif  // SMW_AMK
#endif  // SMW_AMK_DRIVER_H_
