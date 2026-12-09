// The SPC700 decode cache's check mode (SPC_DC_CHECK, PC tools only; SMW_SPC_CACHE_CHECK=1
// turns it on): every decoded instruction (spc_decode.h) runs twice from the same state,
// decoded and then through spc_runOpcode, and the two are compared: registers, the program
// counter, the cycles, every ARAM / I/O access in order (address, value, read or write; the
// opcode and operand fetches aside, which have no effect: the decoded bytes are checked
// against ARAM instead), and the idle loop's address (s_idle_pc). The first run's I/O happens
// (timers, ports, DSP); the second one's I/O reads get the first one's values and its I/O
// writes are only compared; the first one's ARAM writes are undone and made again by the
// second. The second run's state goes on. Before each decoded instruction: its bytes are
// what ARAM (or the IPL ROM) holds now (else a write was missed), it is where the plain run
// went, and the plain loop wouldn't have stopped before it (the run's stop address, the idle
// loop's check). At the start of each run, every decoded instruction against ARAM.
// Included by spc.c before its memory functions (the hooks: SDC_*).

enum { kSdcMax = 64 };
typedef struct SdcAcc {
  uint16_t adr;
  uint8_t val, kind;  // 1 read, 2 write
} SdcAcc;
static SdcAcc g_sdc_log[2][kSdcMax];
static int g_sdc_n[2];
static int g_sdc_mode;  // 0: off, 1: the decoded instruction (log 0), 2: the plain one (log 1)
static bool g_sdc_on, g_sdc_mismatch, g_sdc_overflow;
static uint16_t g_sdc_undo_adr[kSdcMax];
static uint8_t g_sdc_undo_old[kSdcMax];
static int g_sdc_undo_n;
static Spc g_sdc_spc0;
static uint16_t g_sdc_idle0;
static int32_t g_sdc_next_pc = -1, g_sdc_idle_ok = -1;
static uint64_t g_sdc_steps, g_sdc_plain, g_sdc_bad, g_sdc_runs;
static bool g_sdc_rom0;  // the plain run's view of $F1 bit 7 (its fetches)

static void sdc_log(uint16_t adr, uint8_t v, uint8_t kind) {
  int l = g_sdc_mode - 1;
  if (g_sdc_n[l] >= kSdcMax) {
    g_sdc_overflow = true;
    return;
  }
  g_sdc_log[l][g_sdc_n[l]++] = (SdcAcc){ adr, v, kind };
}
#define SDC_LOG(adr, v, kind) do { if (g_sdc_mode) sdc_log(adr, v, kind); } while (0)
#define SDC_UNDO(adr) do { \
    if (g_sdc_mode == 1) { \
      if (g_sdc_undo_n < kSdcMax) g_sdc_undo_adr[g_sdc_undo_n] = (adr), g_sdc_undo_old[g_sdc_undo_n++] = c->ram[adr]; \
      else g_sdc_overflow = true; } } while (0)

// spc_readIo in the plain run: the decoded run's value (and spc_readIo's idle-loop hint).
static uint8_t sdc_replayRead(Spc *spc, uint16_t adr) {
  int i = g_sdc_n[1];
  uint8_t v = 0;
  if (i < g_sdc_n[0] && g_sdc_log[0][i].adr == adr && g_sdc_log[0][i].kind == 1)
    v = g_sdc_log[0][i].val;
  else
    g_sdc_mismatch = true;
  if (s_block_run && adr >= 0xfd && adr <= 0xff && v == 0)
    s_idle_pc = spc_idleHint(spc, adr);
  return v;
}
#define SDC_READIO_REPLAY(spc, adr) if (g_sdc_mode == 2) return sdc_replayRead(spc, adr)
// (a write to $F1 in the plain run: its fetches after it see the IPL ROM as it set it)
#define SDC_WRITEIO_SKIP() if (g_sdc_mode == 2) { if (adr == 0xf1) g_sdc_rom0 = val & 0x80; return; }

// spc_readOpcode in the plain run: the byte, no I/O (a decoded instruction has none there),
// the IPL ROM as it was mapped before the decoded run (which may have written $F1).
static uint8_t sdc_fetch(Spc *spc) {
  uint16_t a = spc->pc++;
  bool rom = spc->apu->romReadable;
  spc->apu->romReadable = g_sdc_rom0;
  uint8_t v = a >= 0xffc0 ? apu_cpuRead(spc->apu, a) : spc->apu->ram[a];
  spc->apu->romReadable = rom;
  return v;
}
#define SDC_FETCH(spc) if (g_sdc_mode == 2) return sdc_fetch(spc)

static void sdc_print(void) {
  fprintf(stderr, "[spc cache check] %llu runs, %llu instructions compared: %llu differ (%llu run plain)\n",
          (unsigned long long)g_sdc_runs, (unsigned long long)g_sdc_steps, (unsigned long long)g_sdc_bad,
          (unsigned long long)g_sdc_plain);
}

static void sdc_init(void) {
  static bool done;
  const char *env = getenv("SMW_SPC_CACHE_CHECK");
  if (env && *env == '1' && !done) {
    g_sdc_on = done = true;
    atexit(&sdc_print);
  }
}

static bool sdc_report(const char *what, uint16_t pc) {
  if (g_sdc_bad++ < 50)
    fprintf(stderr, "[spc cache check] $%04x: %s\n", pc, what);
  return false;
}

static uint8_t sdc_byte(Apu *apu, uint16_t a) {
  return a >= 0xffc0 ? apu_cpuRead(apu, a) : apu->ram[a];
}

static void sdc_before(Spc *spc, uint16_t pc, unsigned len, unsigned op, uint8_t b1, uint8_t b2, uint16_t stop_pc) {
  Apu *apu = spc->apu;
  if (sdc_byte(apu, pc) != op || (len > 1 && sdc_byte(apu, pc + 1) != b1) || (len > 2 && sdc_byte(apu, pc + 2) != b2)) {
    char m[96];
    snprintf(m, sizeof(m), "decoded %02x %02x %02x, ARAM %02x %02x %02x (a missed write)", op, b1, b2,
             sdc_byte(apu, pc), sdc_byte(apu, pc + 1), sdc_byte(apu, pc + 2));
    sdc_report(m, pc);
  }
  if (g_sdc_next_pc >= 0 && g_sdc_next_pc != pc) {
    char m[64];
    snprintf(m, sizeof(m), "decoded run went here, the plain one to $%04x", g_sdc_next_pc);
    sdc_report(m, pc);
  }
  if (pc == stop_pc)
    sdc_report("ran past the run's stop", pc);
  if (pc == s_idle_pc && g_sdc_idle_ok != pc)
    sdc_report("ran past the idle loop's check", pc);
  g_sdc_idle_ok = -1;
  g_sdc_spc0 = *spc;
  g_sdc_spc0.pc = pc;
  g_sdc_idle0 = s_idle_pc;
  g_sdc_rom0 = apu->romReadable;
  g_sdc_n[0] = g_sdc_n[1] = 0, g_sdc_undo_n = 0, g_sdc_mismatch = g_sdc_overflow = false;
  g_sdc_mode = 1;
}

static bool sdc_sameSpc(const Spc *a, const Spc *b) {
  return a->a == b->a && a->x == b->x && a->y == b->y && a->sp == b->sp && a->pc == b->pc && a->c == b->c &&
         a->z == b->z && a->v == b->v && a->n == b->n && a->i == b->i && a->h == b->h && a->p == b->p &&
         a->b == b->b && a->stopped == b->stopped;
}

static void sdc_after(Spc *spc, uint16_t pc, uint16_t next_pc, unsigned cu) {
  g_sdc_mode = 0;
  Spc d = *spc;
  d.pc = next_pc;
  uint16_t idle1 = s_idle_pc;
  for (int i = g_sdc_undo_n - 1; i >= 0; i--)
    spc->apu->ram[g_sdc_undo_adr[i]] = g_sdc_undo_old[i];
  *spc = g_sdc_spc0;
  s_idle_pc = g_sdc_idle0;
  g_sdc_mode = 2;
  int cyc2 = spc_runOpcode(spc);
  g_sdc_mode = 0;
  g_sdc_steps++;
  bool same = !g_sdc_mismatch && !g_sdc_overflow && sdc_sameSpc(&d, spc) && (int)cu == cyc2 &&
              idle1 == s_idle_pc && g_sdc_n[0] == g_sdc_n[1];
  int first = -1;
  for (int i = 0; same && i < g_sdc_n[0]; i++) {
    const SdcAcc *a = &g_sdc_log[0][i], *b = &g_sdc_log[1][i];
    if (a->adr != b->adr || a->val != b->val || a->kind != b->kind)
      same = false, first = i;
  }
  if (!same && g_sdc_bad++ < 50) {
    fprintf(stderr, "[spc cache check] $%04x (op %02x) differs:%s%s%s%s%s\n", pc, g_sdc_spc0.apu->ram[pc],
            sdc_sameSpc(&d, spc) ? "" : " registers", (int)cu == cyc2 ? "" : " cycles",
            idle1 == s_idle_pc ? "" : " idle pc", g_sdc_n[0] == g_sdc_n[1] && first < 0 && !g_sdc_mismatch ? "" : " accesses",
            g_sdc_overflow ? " (overflow)" : "");
    if (first >= 0)
      fprintf(stderr, "  access %d: %04x=%02x/%d vs %04x=%02x/%d\n", first, g_sdc_log[0][first].adr,
              g_sdc_log[0][first].val, g_sdc_log[0][first].kind, g_sdc_log[1][first].adr, g_sdc_log[1][first].val,
              g_sdc_log[1][first].kind);
    fprintf(stderr, "  decoded: A=%02x X=%02x Y=%02x S=%02x PC=%04x NVPBHIZC=%d%d%d%d%d%d%d%d cyc %u idle %04x\n"
            "  plain:   A=%02x X=%02x Y=%02x S=%02x PC=%04x NVPBHIZC=%d%d%d%d%d%d%d%d cyc %d idle %04x\n",
            d.a, d.x, d.y, d.sp, d.pc, d.n, d.v, d.p, d.b, d.h, d.i, d.z, d.c, cu, idle1,
            spc->a, spc->x, spc->y, spc->sp, spc->pc, spc->n, spc->v, spc->p, spc->b, spc->h, spc->i, spc->z, spc->c,
            cyc2, s_idle_pc);
  }
  g_sdc_next_pc = spc->pc;
}

// tools/spc-decode/fuzz.c: spc.c's idle-loop hint (two APUs side by side keep their own).
uint16_t *sdc_idlePcPtr(void) {
  return &s_idle_pc;
}

// tools/spc-decode/fuzz.c: runs with the per-instruction check, and runs without it (the
// decoded path alone, compared with the plain loop on another APU afterwards).
void sdc_setOn(bool on) {
  sdc_init();
  g_sdc_on = on;
}
