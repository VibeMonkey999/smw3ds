// The decode cache's check mode (CPU_DC_CHECK, PC tools only; SMW_CPU_CACHE_CHECK=1 turns it
// on): cpu_dcRun runs every run twice from the same state, decoded (cpu_decode.h) and through
// cpu_runOpcode, and compares registers, cycles, counters and every memory access in order
// (address, value; WRAM/ROM/SRAM and I/O). The first run's I/O happens; the second one's
// reads get the first one's values and its writes only compared, and its WRAM/SRAM writes
// follow the first run's undone. The second run's state goes on (the plain emulator's).
// A driver's hook (cpu_dcCheckHook) says whether its checks would have acted before any
// instruction the decoded run ran after its first: it must not have run past them.
// Included by cpu.c (its cpu_read/cpu_write hooks: DCC_*); dcc_run is in cpu_decode.h.

enum { kDccMax = 1 << 16, kDccMaxSteps = 2048 };  // accesses logged per run, instructions per run
typedef struct DccAcc {
  uint32_t adr;
  uint8_t val, kind;  // 1 read, 2 write (WRAM/ROM/SRAM), 3 read, 4 write (the bus: I/O),
                      // 5 the driver's tick (adr: the step)
} DccAcc;
static DccAcc g_dcc_log[2][kDccMax];
static int g_dcc_n[2];
static int g_dcc_mode;            // 0: off, 1: the decoded run (log 0), 2: the plain one (log 1)
static bool g_dcc_on, g_dcc_overflow, g_dcc_mismatch;
bool g_dcc_fake_io;               // the opcode fuzzer (tools/cpu-decode): no bus, made-up reads
static uint8_t *g_dcc_undo_ptr[kDccMax];
static uint8_t g_dcc_undo_old[kDccMax];
static int g_dcc_undo_n;

static void dcc_log(uint32_t adr, uint8_t val, uint8_t kind) {
  int l = g_dcc_mode - 1;
  if (g_dcc_n[l] >= kDccMax) {
    g_dcc_overflow = true;
    return;
  }
  g_dcc_log[l][g_dcc_n[l]++] = (DccAcc){ adr, val, kind };
}

#define DCC_FAST_READ(adr, v) if (g_dcc_mode) dcc_log(adr, v, 1)

static inline void dcc_store(uint8_t *p, uint32_t adr, uint8_t val) {
  if (g_dcc_mode) {
    if (g_dcc_mode == 1 && g_dcc_undo_n < kDccMax)
      g_dcc_undo_ptr[g_dcc_undo_n] = p, g_dcc_undo_old[g_dcc_undo_n++] = *p;
    else if (g_dcc_mode == 1)
      g_dcc_overflow = true;
    dcc_log(adr, val, 2);
  }
  *p = val;
}
#define DCC_STORE(lvalue, adr, val) dcc_store(&(lvalue), adr, val)

static uint8_t dcc_fakeRead(uint32_t adr) {  // the fuzzer's bus: some value, the same per address
  uint32_t h = adr * 0x9E3779B1u;
  return (uint8_t)(h >> 24 ^ h >> 11);
}

static uint8_t dcc_slowRead(Snes *snes, uint32_t adr) {
  uint8_t v;
  if (g_dcc_mode == 2) {  // the first run's value, counted as snes_cpuRead counts
    int i = g_dcc_n[1];
    snes->cpuMemOps++;
    snes->cpuCyclesLeft += 8;
    if (i < g_dcc_n[0] && g_dcc_log[0][i].kind == 3 && g_dcc_log[0][i].adr == adr)
      v = g_dcc_log[0][i].val;
    else
      v = 0, g_dcc_mismatch = true;
  } else if (g_dcc_mode == 1 && g_dcc_fake_io) {
    snes->cpuMemOps++;
    snes->cpuCyclesLeft += 8;
    v = dcc_fakeRead(adr);
  } else {
    v = snes_cpuRead(snes, adr);
  }
  if (g_dcc_mode)
    dcc_log(adr, v, 3);
  return v;
}
#define DCC_SLOW_READ(snes, adr) dcc_slowRead(snes, adr)

static void dcc_slowWrite(Snes *snes, uint32_t adr, uint8_t val) {
  if (g_dcc_mode == 2 || (g_dcc_mode == 1 && g_dcc_fake_io)) {  // not done again / no bus
    snes->cpuMemOps++;
    snes->cpuCyclesLeft += 8;
  } else {
    snes_cpuWrite(snes, adr, val);
  }
  if (g_dcc_mode)
    dcc_log(adr, val, 4);
}
#define DCC_SLOW_WRITE(snes, adr, val) dcc_slowWrite(snes, adr, val)
