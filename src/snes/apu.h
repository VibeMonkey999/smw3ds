
#ifndef APU_H
#define APU_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>

typedef struct Apu Apu;

#include "snes.h"
#include "spc.h"
#include "dsp.h"

typedef struct Timer {
  uint8_t cycles;
  uint8_t divider;
  uint8_t target;
  uint8_t counter;
  bool enabled;
} Timer;

struct Apu {
  Spc* spc;
  Dsp* dsp;
  uint8_t ram[0x10000];
  bool romReadable;
  uint8_t dspAdr;
  uint32_t cycles;
  uint8_t inPorts[6]; // includes 2 bytes of ram
  uint8_t outPorts[4];
  Timer timer[3];
  uint8_t cpuCyclesLeft;
  uint8_t pad[6];


  union {
    struct DspRegWriteHistory hist;
    void *padpad;
  };
};

Apu* apu_init();
void apu_free(Apu* apu);
void apu_reset(Apu* apu);
void apu_cycle(Apu* apu);
uint8_t apu_cpuRead(Apu* apu, uint16_t adr);
void apu_cpuWrite(Apu* apu, uint16_t adr, uint8_t val);
void apu_saveload(Apu *apu, SaveLoadInfo *sli);

#ifdef SMW_AMK
// AddmusicK hacks: the cycles left of the running instruction can be more than 255 when
// the C driver (smw_amk_driver.c) parks the SPC700 in a tick it made: the high byte, in a
// byte that was padding (always 0 otherwise; saved with the state as before).
#define APU_CYCLES_LEFT_HI(apu) ((apu)->pad[0])
#endif

#ifdef APU_PROFILE_HOOK
// The 3DS's DEBUG page: where an audio block's time goes, sampled (one SPC700 stretch
// between two DSP steps, and one DSP step, in every kApuProfEvery timed with the
// platform's tick counter). Running totals; the platform reads the differences.
typedef struct ApuProf {
  volatile bool on;
  uint8_t spc_countdown, dsp_countdown;
  uint32_t spc_ticks, spc_n, dsp_ticks, dsp_n;
  uint32_t spc_taken, dsp_taken;  // timings started (also those dropped as preempted)
  uint32_t blocks;                // audio blocks made (the platform counts them)
  uint32_t drv_ticks;             // AddmusicK's engine in C (smw_amk_driver.c): every tick timed
  uint32_t cpu65_ticks;  // the AddmusicK hack's 65816 routine each frame (game thread)
} ApuProf;
enum { kApuProfEvery = 13, kApuProfMaxTicks = 40000 };  // (longer: the thread was preempted)
extern ApuProf g_apu_prof;
uint32_t ApuProf_Ticks(void);
#endif

#ifdef APU_CODE_VARIANTS
// The 3DS: the SPC700 + DSP code compiled again, smaller (src/platform/3ds/apu_code_*.c),
// for a test of the ARM11's 16 KB instruction cache: 0 = this code (-O3), else a copy.
extern volatile int g_apu_code;
void ApuCode_RunBlock(Spc* spc);
void ApuCode_DspCycle(Dsp* dsp);
#endif
#endif
