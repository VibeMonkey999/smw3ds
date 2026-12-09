// The SPC700 + DSP code compiled once more under other names (apu_code_o2.c,
// apu_code_os.c; the Makefile gives each its own -O level), for a hardware test: does
// smaller code run faster on the Old 3DS's ARM11, whose instruction cache is 16 KB?
// At -O3 the SPC700's opcode switch is ~31 KB and the DSP step ~11.5 KB (its 8 voices
// unrolled), and an audio block alternates between the two 534 times (every 32 SPC700
// cycles), so neither stays cached; at -O2 they are ~15 and ~3.4 KB, at -Os ~7 and ~3.
// Azahar doesn't model the caches, so only a hardware test can tell (issue
// 20261205-115307). Every external name of spc.c and dsp.c gets the copy's prefix
// (APU_CODE_PREFIX); their state is the same structs (Apu, Spc, Dsp), so blocks can switch
// between the copies at any time. A copy's own statics are spc.c's timer and idle-loop
// bookkeeping, set up at the start of each run (s_idle_pc is only a hint).
#define APU_CODE_COPY 1
#define APU_CODE_CAT2(p, n) p##_##n
#define APU_CODE_CAT(p, n) APU_CODE_CAT2(p, n)
#define APU_CODE_NAME(n) APU_CODE_CAT(APU_CODE_PREFIX, n)

#define spc_init APU_CODE_NAME(spc_init)
#define spc_free APU_CODE_NAME(spc_free)
#define spc_reset APU_CODE_NAME(spc_reset)
#define spc_saveload APU_CODE_NAME(spc_saveload)
#define spc_runOpcode APU_CODE_NAME(spc_runOpcode)
#define spc_runApuBlock APU_CODE_NAME(spc_runApuBlock)
#define spc_runApuCycles APU_CODE_NAME(spc_runApuCycles)
#define dsp_init APU_CODE_NAME(dsp_init)
#define dsp_free APU_CODE_NAME(dsp_free)
#define dsp_reset APU_CODE_NAME(dsp_reset)
#define dsp_saveload APU_CODE_NAME(dsp_saveload)
#define dsp_cycle APU_CODE_NAME(dsp_cycle)
#define dsp_read APU_CODE_NAME(dsp_read)
#define dsp_write APU_CODE_NAME(dsp_write)
#define dsp_getSamples APU_CODE_NAME(dsp_getSamples)

#include "../../snes/spc.c"
#include "../../snes/dsp.c"
