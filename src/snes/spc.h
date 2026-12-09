#ifndef SPC_H
#define SPC_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct Spc Spc;

#include "apu.h"
#include "saveload.h"

struct Spc {
  Apu* apu;
  // registers
  uint8_t a;
  uint8_t x;
  uint8_t y;
  uint8_t sp;
  uint16_t pc;
  // flags
  bool c;
  bool z;
  bool v;
  bool n;
  bool i;
  bool h;
  bool p;
  bool b;
  // stopping
  bool stopped;
  // internal use
  uint8_t cyclesUsed; // indicates how many cycles an opcode used
};

Spc* spc_init(Apu* apu);
void spc_free(Spc* spc);
void spc_reset(Spc* spc);
int spc_runOpcode(Spc* spc);
void spc_saveload(Spc *spc, SaveLoadInfo *sli);
#ifdef SMW_AMK
// AddmusicK hacks (src/smw_amk.c): the APU for 534 samples, or n cycles (as apu_cycle n times)
void spc_runApuBlock(Spc* spc);
void spc_runApuCycles(Spc* spc, uint32_t n);
#ifndef SPC_DECODE_CACHE_OFF
// ... with the SPC700's code in ARAM decoded once (spc_decode.h): the same results.
// SPC_DECODE_CACHE_OFF: not built; g_spc_dc_off (smw.ini [Menu] SpcCache = off, or
// SMW_SPC_CACHE=0 in the environment, PC tools): the plain loop (A/B checks).
#define SPC_DECODE_CACHE
extern bool g_spc_dc_off;
extern bool g_spc_dc_any;               // anything decoded (since the last flush)
extern uint8_t g_spc_dc_code[0x2000];  // a bit per ARAM byte: part of a decoded instruction
void spc_dcInvalidate(const uint8_t *ram, uint16_t adr);
// ARAM written outside the SPC700 (an upload in C, the C driver): SPC_DC_WROTE per byte.
#define SPC_DC_WROTE(apu, adr) do { uint16_t a_ = (adr); \
    if (g_spc_dc_code[a_ >> 3] >> (a_ & 7) & 1) spc_dcInvalidate((apu)->ram, a_); } while (0)
void spc_dcWroteRange(Apu *apu, uint32_t adr, uint32_t n);
void spc_dcFlush(void);  // ARAM replaced as a whole (a state loaded)
void spc_dcStats(uint32_t *peak, uint32_t *max, uint32_t *flushes, uint32_t *kills, uint32_t *revives,
                 uint64_t *steps, uint64_t *plain_steps, uint32_t *bytes);
#endif
#endif

#endif
