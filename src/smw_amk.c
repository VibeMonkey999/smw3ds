// AddmusicK (AMK) music for ROM hacks (SMW_AMK; the development notes, 2026-12-04).
//
// Most Lunar Magic hacks replace SMW's sound driver with AddmusicK's: its own SPC700
// engine, songs and samples, uploaded by its own 65816 code. The C sound player
// (smw_spc_player.c) only knows SMW's driver, so for those hacks the music runs the way
// the SNES runs it:
// - the SPC700 side is the real thing: upstream's SPC700 + DSP emulation (src/snes/apu.c,
//   spc.c, dsp.c) runs AMK's engine from ARAM, on the audio thread instead of the C player
//   (Amk_RenderAudio, through RtlRenderAudio);
// - the 65816 side is the hack's own code too: the few routines AMK hooks into the game
//   (the engine upload at power-on, $008052, and its main-loop routine, $008075, which
//   sends sound effects and music requests and uploads a song and its samples when the
//   song changes) run on upstream's 65816 emulation (src/snes/cpu.c) against the game's
//   RAM (g_ram, which the C game keeps in the SNES layout) and the hack's ROM (kRom from
//   smw_assets.dat). Everything else stays C.
// The 65816 code talks to the SPC700 in handshakes (wait for $BBAA, send a byte, wait for
// the echo...). While it does, the APU runs in step with it, as during upstream's own
// uploads: RtlApuBeginSync (the audio thread leaves the APU alone and plays silence) until
// the routine returns. A normal frame (no upload) only writes the ports, like the NMI.
//
// The C game writes SMW's song numbers; AMK numbers them differently and patches every
// place in the game that writes one. Amk_Song gives the hack's number for such a place
// (AMK_SONG at the C sites, smw_amk.h).
//
// Hacks with a sound system of their own that isn't AddmusicK (an older music tool: songs
// and samples uploaded by the hack's own code in the NMI, e.g. Windows Mario World;
// the development notes 2026-12-07) are recognised by a jump in the NMI's music request code
// ($008179-$00818E). They run the same way: the engine upload at power-on ($008052), the
// game's sample and music bank uploads ($0080FD, $00810E, $008148, $008159: the hack's
// versions of them) and the NMI's sound part ($008179-$0081A9, music requests, song
// uploads and sound effects) on the 65816 emulation, the hack's engine on the SPC700.
// One such tool (testsmc, avsmw, msq, smwcp1, drmario, srp2, kaizo3; the development notes
// 2026-12-07, "the older music tool's hooks") also hooks six places of the game's code with
// JSLs: those run the hack's code too, from the C game's places (Amk_ToolHook). Another
// tool's per-level sample banks (testsmc, avsmw, msq, drmario; the development notes 2026-12-08,
// "the sample bank tool") JSLs at the level load and the overworld load: the same way.
#include "smw_amk.h"

#ifdef SMW_AMK
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "common_rtl.h"
#include "common_cpu_infra.h"
#include "snes/snes.h"
#include "snes/cpu.h"
#include "snes/apu.h"
#include "snes/spc.h"
#include "snes/dsp.h"
#include "assets/smw_assets.h"
#include "variables.h"
#include "smw_amk_driver.h"

bool g_amk_active;
bool g_amk_addmusick;
extern bool g_apu_catchup_by_cpu, g_apu_live_port_reads;  // snes.c
static bool g_amk_broken;    // a routine didn't return: no more 65816 runs (silence)
static uint8 *g_amk_rom_copy;  // the ROM padded to a power of two (cart mirroring), or NULL
static bool g_amk_cart_set;    // g_snes->cart reads the ROM (only the 65816 runs here use it)
static uint32 g_amk_tool;      // the older music tool's hook code (FindOwBankTool), or 0
static uint32 g_amk_bank_tool; // the sample bank tool's entries (FindSampleBankTool), or 0
static bool g_amk_run_upload;  // the last run reached the upload routine ($008079)
static uint32 g_amk_run_end;   // ... and stopped there

enum {
  kAmkHeaderPc = 0x70000,     // $0E8000: "@AMK", version, pointers (AMK's patch.asm)
  kNmiSound = 0x8179,         // the NMI's music requests ($1DFB) and sound effects
  kNmiSoundEnd = 0x81AA,      // ... up to LDA #$80 : STA $2100
  kAmkMaxSteps = 30000000,    // 65816 instructions per routine before giving up
  kAmkAsyncSteps = 4000,      // a normal frame's routine is a few hundred instructions;
                              // longer means it waits for the SPC700: run them in step
};

static uint32 RomOffset(uint32 addr) {
  return ((addr >> 16) & 0x7f) << 15 | (addr & 0x7fff);
}

static uint8 RomByte(uint32 addr) {
  uint32 o = RomOffset(addr);
  return o < kRom_SIZE ? kRom[o] : 0;
}

// SMW's NMI music request code, $008179-$00818E (LDA $1DFB ... STZ $1DFB).
static const uint8 kNmiMusicCode[] = {
  0xAD, 0xFB, 0x1D, 0xD0, 0x08, 0xAC, 0x42, 0x21, 0xCC, 0xFF, 0x1D, 0xD0, 0x09, 0x8D, 0x42, 0x21,
  0x8D, 0xFF, 0x1D, 0x9C, 0xFB, 0x1D,
};

// A sound system of the hack's own: a JML/JSL/JMP/JSR written over the NMI's music request
// code (where SMW sends $1DFB to the SPC700), and the end of the NMI's sound part as SMW's
// (the stop of Amk_NmiSound's run).
// b: the ROM's bytes from $00:8000 (kAmkBank0Bytes of them).
static bool HasOwnNmiSound(const uint8 *b) {
  bool jump = false;
  for (int i = 0; i < (int)sizeof(kNmiMusicCode); i++) {
    uint8 v = b[kNmiSound - 0x8000 + i];
    if (v != kNmiMusicCode[i] && (v == 0x5C || v == 0x22 || v == 0x4C || v == 0x20))
      jump = true;
  }
  return jump && b[kNmiSoundEnd - 0x8000] == 0xA9 && b[kNmiSoundEnd - 0x8000 + 1] == 0x80 &&
         b[kNmiSoundEnd - 0x8000 + 2] == 0x8D;
}

// A hack whose SPC700 uploads are its own code: SMW's upload routine and engine pointer
// ($008079-$0080F6) changed (an older music tool's 65816 side: e.g. a reader that crosses
// banks, the engine from elsewhere), or a JML after the engine upload ($008055: a second
// upload, the tool's patch to the engine). The music the C sound player would play (SMW's
// banks from their usual places) isn't the hack's (the development notes 2026-12-07).
static bool HasOwnUploads(const uint8 *b) {
  uint32 h = 2166136261u;  // FNV-1a of SMW's bytes there
  for (uint32 a = 0x8079; a < 0x80F7; a++)
    h = (h ^ b[a - 0x8000]) * 16777619u;
  return h != 0xd7670bb1u || b[0x55] == 0x5C;
}

AmkRomKind Amk_RomKind(const uint8 *bank0, size_t rom_size, bool amk_header) {
  if (rom_size < 0x80000 || rom_size > 0x800000 || bank0[0x52] != 0x20)
    return kAmkRom_None;
  if (amk_header && bank0[0x75] == 0x5C)
    return kAmkRom_AddmusicK;
  return HasOwnNmiSound(bank0) || HasOwnUploads(bank0) ? kAmkRom_Own : kAmkRom_None;
}

// The older music tool with level songs of its own and a second bank of overworld songs
// (the development notes 2026-12-07): JSLs into one block of its code (around $00A64F's target)
// at $0096C7 (the title's song), $009740 (end of a sublevel load: a song $20 and up uploaded
// on its own and played as $21, else SMW's level bank; the game's JSR $8134 before it is
// NOPed), $00A161 (after LoadOverworld: the bank of the overworld's song; songs $0A and up
// are in the second bank, the first is SMW's overworld bank, still uploaded by $00810E),
// $00A64F (level load with a star or P-switch running), $048DDA (LoadOverworld's "no song
// after this level" test: that bank uploaded first) and $049AA5 (a submap switch: the bank
// of the new submap's song). Recognised by those JSLs and the block's bytes (FNV-1a, without
// its addresses: its free RAM, its own routines and tables, the second bank's place).
enum { kToolBefore = 0x9A, kToolSize = 0x9A + 0xDA };
static const uint16 kToolVarBytes[] = {  // offsets from the block's start (target - $9A)
  0x20, 0x21, 0x28, 0x29, 0x34, 0x35, 0x3C, 0x3D, 0x3E, 0x41, 0x42, 0x43, 0x47, 0x48, 0x4E, 0xA3, 0xA4,
  0xC2, 0xC3, 0xC4, 0xC6, 0xC7, 0xC8, 0xE3, 0xE4, 0xEA, 0xEB, 0xEC, 0xFF, 0x100, 0x11C, 0x11D, 0x120,
  0x121, 0x122, 0x145, 0x146, 0x147, 0x158, 0x15C, 0x160,
};
static const struct { uint32 site; int16 off; } kToolSites[] = {  // a JSL to $00A64F's target + off
  { 0x96C7, 0x4E }, { 0x9740, -0x9A }, { 0xA161, 0x37 }, { 0xA64F, 0x00 }, { 0x48DDA, 0x97 }, { 0x49AA5, 0x58 },
};

static uint32 RomLong(uint32 addr) {
  return RomByte(addr) | RomByte(addr + 1) << 8 | RomByte(addr + 2) << 16;
}

static uint32 FindOwBankTool(void) {
  uint32 b = RomLong(0xA650);
  for (int i = 0; i < (int)(sizeof(kToolSites) / sizeof(kToolSites[0])); i++)
    if (RomByte(kToolSites[i].site) != 0x22 || RomLong(kToolSites[i].site + 1) != b + kToolSites[i].off)
      return 0;
  if ((b & 0xffff) < 0x8000 + kToolBefore || (b & 0xffff) > 0x10000 - (kToolSize - kToolBefore))
    return 0;
  uint32 h = 2166136261u;
  for (uint32 i = 0, j = 0; i < kToolSize; i++) {
    if (j < sizeof(kToolVarBytes) / sizeof(kToolVarBytes[0]) && kToolVarBytes[j] == i) {
      j++;
      continue;
    }
    h = (h ^ RomByte(b - kToolBefore + i)) * 16777619u;
  }
  return h == 0xd9e2aa61u ? b : 0;
}

// A routine that keeps the loaded bank in $7F837A: CMP $7F837A and STA $7F837A in its first
// 128 bytes.
static bool UsesBankRam(uint32 r) {
  bool cmp = false, sta = false;
  for (uint32 i = 0; i < 128; i++) {
    if (RomByte(r + i + 1) == 0x7A && RomByte(r + i + 2) == 0x83 && RomByte(r + i + 3) == 0x7F) {
      cmp |= RomByte(r + i) == 0xCF;
      sta |= RomByte(r + i) == 0x8F;
    }
  }
  return cmp && sta;
}

// A music tool's sample banks per level (testsmc, avsmw, msq, drmario; the development notes
// 2026-12-08): the loaded bank's number in $7F837A, switched by JSLs into a table of BRLs
// (T, T + 3, T + 6, ...): at $05D8E6 to T (LoadLevel, the level number in $0E: LDA #$0000 :
// SEP #$20 replaced, a NOP after it; a bank from its table by level) and at $00A0B9 to T + 3
// (the overworld load: STZ $0DDA : LDX $0DB3 replaced, two NOPs; a bank by the submap,
// $1F11). Each uploads bank:8008 through the game's $00811D when the bank isn't $7F837A's.
// (Its $00800A JSL to T + 6 sets $7F837A = 0 at power-on and reset: the port's reset clears
// WRAM, the same.) Recognised by the JSLs and NOPs and the two routines' $7F837A code.
static uint32 FindSampleBankTool(void) {
  uint32 t = RomLong(0x5D8E7);
  if (RomByte(0x5D8E6) != 0x22 || RomByte(0x5D8EA) != 0xEA || RomByte(0xA0B9) != 0x22 || RomLong(0xA0BA) != t + 3 ||
      RomByte(0xA0BD) != 0xEA || RomByte(0xA0BE) != 0xEA || (t & 0xffff) < 0x8000 || (t & 0xffff) > 0xfff8)
    return 0;
  for (uint32 e = t; e <= t + 3; e += 3) {
    if (RomByte(e) != 0x82)  // BRL
      return 0;
    uint32 r = (e & 0xff0000) | (uint16)(e + 3 + (RomByte(e + 1) | RomByte(e + 2) << 8));
    if ((r & 0xffff) < 0x8000 || !UsesBankRam(r))
      return 0;
  }
  return t;
}

void Amk_ReleaseRom(void) {
  g_amk_active = false;
#ifdef CPU_DECODE_CACHE
  cpu_dcFlush();  // (its pointers into the old ROM)
#endif
  if (g_amk_cart_set) {  // other data now (CHANGE ROM): the old ROM may be gone
    g_snes->cart->type = 0, g_snes->cart->rom = NULL, g_snes->cart->romSize = 0;
    g_amk_cart_set = false;
  }
  free(g_amk_rom_copy);
  g_amk_rom_copy = NULL;
}

void Amk_Init(void) {
  Amk_ReleaseRom();
  g_amk_addmusick = false;
  g_amk_broken = false;
  g_amk_tool = 0;
  g_amk_bank_tool = 0;
  AmkDrv_Reset();
  // The ROM must be in the data (restool.py includes it unless --no-include-rom), with
  // AMK's header, its main-loop hook (JML at $008075) and engine upload (JSR at $008052).
  // Else a sound system of its own (HasOwnNmiSound), with the engine upload's JSR.
  // (Amk_RomKind: the ROM picker asks the same.)
  if (kRom_SIZE < 0x80000 || kRom_SIZE > 0x800000)
    return;
  AmkRomKind kind = Amk_RomKind(kRom, kRom_SIZE, memcmp(kRom + kAmkHeaderPc, "@AMK", 4) == 0);
  if (kind == kAmkRom_None)
    return;
  bool amk = kind == kAmkRom_AddmusicK;
  Cart *cart = g_snes->cart;
  uint32 size = 0x80000;
  while (size < kRom_SIZE)
    size <<= 1;
  const uint8 *rom = kRom;
  if (size != kRom_SIZE) {  // the cart mirrors with a power-of-two mask
    g_amk_rom_copy = calloc(1, size);
    if (!g_amk_rom_copy)
      return;
    memcpy(g_amk_rom_copy, kRom, kRom_SIZE);
    rom = g_amk_rom_copy;
  }
  cart->type = 1;  // LoROM
  cart->rom = (uint8 *)rom;  // read only: cart_write only writes SRAM
  cart->romSize = size;
  g_amk_cart_set = true;
  g_amk_active = true;
  g_amk_addmusick = amk;
  if (!amk) {
    g_amk_tool = FindOwBankTool();
    g_amk_bank_tool = FindSampleBankTool();
    printf("A sound system of the hack's own (its NMI's music code or its SPC700 uploads%s%s): its engine plays its music.\n",
           g_amk_tool ? ", a second overworld bank" : "", g_amk_bank_tool ? ", sample banks per level" : "");
    return;
  }
  AmkC_Init();
  printf("AddmusicK %d found: the hack's own sound engine plays its music.\n", kRom[kAmkHeaderPc + 4]);
}

// The registers a run starts with where the code relies on them (else 8-bit A and X).
typedef struct AmkRegs {
  uint16 a, x;
  bool m16, x16;
} AmkRegs;

// Runs the hack's 65816 code from pc until it reaches stop (bank $00 or its FastROM mirror
// $80; or any address in [stop, stop_end)). synced: the caller runs the APU in step already (power-on upload); else from when
// the code waits for the SPC700 until it returns. sp: the stack pointer to start with.
// regs: A, X and their sizes, or NULL.
static bool RunRomRegs(uint32 pc, uint32 stop, uint32 stop_end, bool synced, uint16 sp, const AmkRegs *regs) {
  bool sync = synced;
  Snes *snes = g_snes;
  Cpu *cpu = snes->cpu;
  Cpu saved_cpu = *cpu;
  uint8 saved_version = snes->runningWhichVersion;
  bool saved_vblank = snes->inVblank, saved_nmi = snes->nmiEnabled;
  // RtlApuWrite queues port writes for the audio thread when this says "the emulated game
  // runs" and the real APU plays (g_use_my_apu_code false).
  snes->runningWhichVersion = 1;
  cpu->k = cpu_programBank(pc >> 16), cpu->pc = (uint16)pc;  // the CPU keeps banks $80-$FD as $00-$7D
  cpu->e = false, cpu->mf = cpu->xf = true, cpu->i = true, cpu->d = false;
  cpu->dp = 0, cpu->db = 0, cpu->sp = sp;
  if (regs) {
    cpu->a = regs->a, cpu->x = regs->x, cpu->mf = !regs->m16, cpu->xf = !regs->x16;
    if (cpu->xf)
      cpu->x &= 0xff;
  }
  g_amk_run_upload = false;
  cpu->nmiWanted = cpu->irqWanted = false, cpu->waiting = cpu->stopped = false;
  // The scanline counter ($2137/$213D, which upstream's PPU doesn't count): advanced by
  // the instructions' time (~7 master cycles per CPU cycle, 1,364 per line), from the
  // start of vblank, for code that waits for a line (Windows Mario World after an upload).
  uint16 saved_vcount = g_ppu->vCount;
  uint32 master = 225 * 1364;
  g_apu_catchup_by_cpu = true;
  snes->apuCatchupCycles = 0;
  bool ok = false;
  uint32 last_pcs[16] = { 0 };
  int step;
  for (step = 0; step < kAmkMaxSteps; step++) {
    uint32 addr = (uint32)cpu->k << 16 | cpu->pc;
    last_pcs[step & 15] = addr;
    if ((addr & 0x7fffff) - stop < stop_end - stop) {
      ok = true;
      g_amk_run_end = addr & 0x7fffff;
      break;
    }
    if ((addr & 0x7fffff) == 0x8079)  // SMW's upload routine (the hack's version)
      g_amk_run_upload = true;
    // AddmusicK's upload routines in C (smw_amk_c.c), with the APU in step.
    if (cpu->k == 0 && (cpu->pc == 0x8079 || cpu->pc == 0x80F7) && g_amk_addmusick && AmkC_UploadReady()) {
      if (!sync) {
        RtlApuBeginSync();
        sync = true;
      }
      if (AmkC_UploadCall(cpu))
        continue;
    }
    uint8 op = snes_read(snes, addr);
    if (op == 0xCB) {  // WAI (before an upload on the overworld): no interrupts here
      cpu->pc++;
      continue;
    }
    if (op == 0xDB || op == 0x00)  // STP, BRK: not AMK's code
      break;
    if (!sync && step == kAmkAsyncSteps) {
      RtlApuBeginSync();
      sync = true;
    }
    if ((step & 63) == 0)  // $4212 polls (wait for vblank and its end) see both
      snes->inVblank = !snes->inVblank;
#ifdef CPU_DECODE_CACHE
    int cycles;  // one instruction (the checks above and the timing below are per instruction)
    cpu_dcRun(cpu, 1, NULL, last_pcs, step, &cycles);
#else
    int cycles = cpu_runOpcode(cpu);
#endif
    master += cycles * 7;
    g_ppu->vCount = (master / 1364) % 262;
    // The APU's share of these CPU cycles (~7 master cycles each at SlowROM/WRAM speed;
    // 1.024 MHz APU / 21.477 MHz master), caught up at the next port access.
    if (sync) {
      snes->apuCatchupCycles += cycles * (7 * 1024000.0 / 21477272.0);
#ifdef AMK_CHECK
      AmkC_CheckCatchup();  // the same cycles, one at a time (snapshots, smw_amk_c.c)
#endif
    }
  }
  g_apu_catchup_by_cpu = false;
  g_ppu->vCount = saved_vcount;
  if (sync && !synced)
    RtlApuEndSync();
  snes->inVblank = saved_vblank, snes->nmiEnabled = saved_nmi;
  snes->runningWhichVersion = saved_version;
  *cpu = saved_cpu;
  if (!ok) {
    printf("%s: the routine at $%06x didn't return (%d steps, last at", g_amk_addmusick ? "AddmusicK" : "Hack sound", (unsigned)pc, step);
    for (int i = 1; i <= 16; i++)
      printf(" %06x", (unsigned)last_pcs[(step + i) & 15]);
    Apu *apu = snes->apu;
    printf("); music off. SPC700 at %04x, ports in %02x %02x %02x %02x out %02x %02x %02x %02x\n",
           apu->spc->pc, apu->inPorts[0], apu->inPorts[1], apu->inPorts[2], apu->inPorts[3],
           apu->outPorts[0], apu->outPorts[1], apu->outPorts[2], apu->outPorts[3]);
  }
  return ok;
}

static bool RunRomSp(uint32 pc, uint32 stop, uint32 stop_end, bool synced, uint16 sp) {
  return RunRomRegs(pc, stop, stop_end, synced, sp, NULL);
}

static bool RunRom(uint32 pc, uint32 stop, bool synced) {
  return RunRomSp(pc, stop, stop + 1, synced, 0x1ff);  // the game's stack, as in its main loop
}

static bool RunRomRange(uint32 pc, uint32 stop, uint32 stop_end) {
  return RunRomSp(pc, stop, stop_end, true, 0x1ff);
}

// A routine the C game calls (JSR), until its RTS: it returns to $00:0000 (its return
// address $FFFF on the stack), where nothing runs.
static bool RunRomCall(uint32 pc, bool synced) {
  uint8 s0 = g_ram[0x1fe], s1 = g_ram[0x1ff];
  g_ram[0x1fe] = 0xff, g_ram[0x1ff] = 0xff;
  bool ok = RunRomSp(pc, 0x0000, 0x0001, synced, 0x1fd);
  g_ram[0x1fe] = s0, g_ram[0x1ff] = s1;
  return ok;
}

// The APU on its own after an upload, as through the rest of the SNES's frame (~20,000
// APU cycles): the engine starts (and clears its ports) before the game's next request.
static void RunApuAfterUpload(void) {
#ifdef AMK_APU_REFERENCE
  for (int i = 0; i < 20000; i++)
    apu_cycle(g_snes->apu);
#else
  spc_runApuCycles(g_snes->apu->spc, 20000);  // the same, for less work (spc.c)
#endif
}

static bool UploadEngine(bool c) {
  (void)c;  // the C path: RunRom's upload routines in C unless AmkC_Check turned them off
  RtlApuBeginSync();
  apu_reset(g_snes->apu);  // the IPL ROM, waiting for the upload
  // The reset routine's JSR UploadSPCEngine (patch2.asm), until it returns; a JML there
  // (an older tool's second upload, HasOwnUploads): until its code is back in the reset
  // routine after it.
  bool ok = RomByte(0x8055) == 0x5C && !g_amk_addmusick ? RunRomRange(0x8052, 0x8056, 0x8079)
                                                         : RunRom(0x8052, 0x8055, true);
  // The engine's own start before the game's first request: the rest of the reset
  // routine and the first frame on the SNES.
  RunApuAfterUpload();
  RtlApuEndSync();
  return ok;
}

bool Amk_UploadEngine(void) {
  if (!g_amk_active)
    return false;
#ifdef AMK_CHECK
  bool ok = g_amk_addmusick ? AmkC_Check("power-on", UploadEngine) : UploadEngine(true);
#else
  bool ok = UploadEngine(true);
#endif
  if (!ok)
    g_amk_broken = true;
  AmkDrv_Reset();  // the C driver looks at the new engine (smw_amk_driver.c)
  return true;
}

static bool MainLoopEnd(bool c) {
  if (c && AmkC_MainReady()) {  // AddmusicK's routine in C (smw_amk_c.c)
    if (AmkC_MainLoop())
      return true;
    printf("AddmusicK: music off.\n");
    return false;
  }
  // From the hook (JML MainLabel) until AMK jumps back to the wait-for-NMI loop.
  return RunRom(0x8075, 0x806B, false);
}

void Amk_MainLoopEnd(void) {
  if (!g_amk_addmusick || g_amk_broken)
    return;
#ifdef APU_PROFILE_HOOK  // the 3DS's DEBUG page: the time of AddmusicK's 65816 side
  uint32_t t0 = ApuProf_Ticks();
#endif
#ifdef AMK_CHECK
  bool ok = AmkC_Check("frame", MainLoopEnd);
#else
  bool ok = MainLoopEnd(true);
#endif
  if (!ok)
    g_amk_broken = true;  // no more 65816 runs (silence)
#ifdef APU_PROFILE_HOOK
  g_apu_prof.cpu65_ticks += ApuProf_Ticks() - t0;
#endif
}

uint8 Amk_Song(uint32 addr, uint8 v) {
  if (g_amk_addmusick)
    return RomByte(addr);
  // A sound system of the hack's own: its number where the hack still loads one there.
  uint8 op = RomByte(addr - 1);
  return g_amk_active && (op == 0xA9 || op == 0xA0 || op == 0xA2) ? RomByte(addr) : v;
}

// Sound system of the hack's own: SMW's bank uploads (HandleSPCUploads_StrtSPCMscUpld)
// are the hack's routines at the same places: entry $0080FD (samples), $00810E (overworld
// songs), $008148 (level songs, after the C game's test), $008159 (credits). AddmusicK
// skips them.
void Amk_BankUpload(uint32 entry) {
  if (g_amk_addmusick || g_amk_broken)
    return;
  RtlApuBeginSync();
  if (!RunRomCall(entry, true))
    g_amk_broken = true;
  // The engine reads the cleared ports before the next request: SMW's N-SPC only acts on
  // a port value that differs from the last one it read, and the upload's $FF on port 1
  // is still that until it reads the 0 (else the hack's next $FF is lost).
  RunApuAfterUpload();
  RtlApuEndSync();
}

// Sound system of the hack's own: the NMI's sound part, $008179 until $0081AA (music
// requests and song uploads, the sound effect ports). AddmusicK sends these from its main
// loop routine (Amk_MainLoopEnd).
void Amk_NmiSound(void) {
  if (g_amk_addmusick || g_amk_broken)
    return;
#ifdef APU_PROFILE_HOOK  // the 3DS's DEBUG page: the time of the hack's 65816 side
  uint32_t t0 = ApuProf_Ticks();
#endif
  // The hack's code may set the IRQ and joypad bits of $4200 (NMITIMEN) for its upload;
  // the C game keeps its own.
  Snes *snes = g_snes;
  bool h = snes->hIrqEnabled, v = snes->vIrqEnabled, joy = snes->autoJoyRead;
  g_apu_live_port_reads = true;  // e.g. the echo of a song request on port 2 (snes.c)
  if (!RunRom(kNmiSound, kNmiSoundEnd, false))
    g_amk_broken = true;  // no more 65816 runs (silence)
  g_apu_live_port_reads = false;
  snes->hIrqEnabled = h, snes->vIrqEnabled = v, snes->autoJoyRead = joy;
#ifdef APU_PROFILE_HOOK
  g_apu_prof.cpu65_ticks += ApuProf_Ticks() - t0;
#endif
}

// The older music tool's hooks (FindOwBankTool), at the C game's place for site: the
// hack's code from there until it is back in the game, with the APU in step (it may upload
// a bank, then the engine starts as after Amk_BankUpload). Where the code is (a fake frame
// for the RTL of its JSL): $0096C3 the title's song (LDA #song : CMP #$0A : JSL), instead
// of the C game's upload and song; $00A161 after the C game's LoadOverworld (the JSL's code
// calls $048D91 first: from after that call); $00A64F the level load's music backup (a = A);
// $048DD7 LoadOverworld's level test (a = the translevel; ends at $048DDE: the song as
// usual, or $048E47: none); $049AA5 a submap switch (a = $1F11,x, x = the player);
// $009740 the end of a sublevel load (the level's song). Also the sublevel load's music
// before it, $00971A-$00973F (the tool NOPs its AND #$BF; the hacks change the intro's
// welcome song).
// The sample bank tool's (FindSampleBankTool): $05D8E6 in LoadLevel (a = the level, into $0E
// as the game's code has it; 16-bit A and X/Y: its PHY/PLY), $00A0B9 in the overworld load
// (instead of the C game's STZ $0DDA).
// Returns where it ended, 0: not run (no such tool; the C game does its own).
uint32 Amk_ToolHook(uint32 site, uint16 a, uint16 x) {
  bool bank_site = site == 0x5D8E6 || site == 0xA0B9;
  if (!(bank_site ? g_amk_bank_tool : g_amk_tool) || g_amk_broken)
    return 0;
  AmkRegs regs = { a, x, false, false };
  uint32 pc = site, stop, stop_end;
  uint16 sp = 0x1ff;
  switch (site) {
  case 0x96C3: stop = 0x96CB; break;
  case 0x971A: stop = 0x9740; break;
  case 0x9740: stop = 0x9744; break;
  case 0xA161: pc = g_amk_tool + 0x3B, stop = 0xA165, sp = 0x1fc; break;
  case 0xA64F: stop = 0xA654; break;
  case 0x48DD7: stop = 0x48DDE, stop_end = 0x48E48, regs.m16 = regs.x16 = true; break;
  case 0x49AA5: stop = 0x49AA9, regs.m16 = regs.x16 = true; break;
  case 0x5D8E6: stop = 0x5D8EB, regs.m16 = regs.x16 = true, g_ram[0xE] = (uint8)a, g_ram[0xF] = a >> 8; break;
  case 0xA0B9: stop = 0xA0BF; break;
  default: return 0;
  }
  if (site != 0x48DD7)
    stop_end = stop + 1;
  uint8 saved_stack[3];
  memcpy(saved_stack, g_ram + 0x1fd, 3);
  if (sp == 0x1fc)  // the JSL's return address ($00A164)
    g_ram[0x1fd] = (uint8)(stop - 1), g_ram[0x1fe] = (uint8)((stop - 1) >> 8), g_ram[0x1ff] = (uint8)(stop >> 16);
  // The code may set $4200's IRQ and joypad bits around an upload (the submap switch); the
  // C game keeps its own.
  Snes *snes = g_snes;
  bool h = snes->hIrqEnabled, v = snes->vIrqEnabled, joy = snes->autoJoyRead;
  RtlApuBeginSync();
  bool ok = RunRomRegs(pc, stop, stop_end, true, sp, &regs);
  if (ok && g_amk_run_upload)
    RunApuAfterUpload();
  RtlApuEndSync();
  snes->hIrqEnabled = h, snes->vIrqEnabled = v, snes->autoJoyRead = joy;
  if (sp == 0x1fc)
    memcpy(g_ram + 0x1fd, saved_stack, 3);
  if (!ok) {
    g_amk_broken = true;  // no more 65816 runs (silence)
    return 0;
  }
  return g_amk_run_end;
}

bool Amk_ToolNop(uint32 addr) {
  return g_amk_tool && RomByte(addr) == 0xEA;
}

bool Amk_OwSongAfterLevel(uint8 translevel, bool song) {
  uint32 end = Amk_ToolHook(0x48DD7, translevel, 0);
  return end ? end != 0x48E47 : song;
}

uint8 Amk_SongTable(uint32 addr, uint8 v) {
  return g_amk_tool ? RomByte(addr) : v;
}

// A sound or music port mirror, or the music backup: the only targets accepted.
static bool IsSoundRam(uint16 a) {
  return (a >= 0x1DF9 && a <= 0x1DFC) || a == 0x0DDA;
}

void Amk_Store(uint32 addr, uint8 *dst, uint8 v) {
  if (!g_amk_active) {
    *dst = v;
    return;
  }
  uint8 ld = RomByte(addr), st = RomByte(addr + 2);
  uint16 target = RomByte(addr + 3) | RomByte(addr + 4) << 8;
  // LDA/LDY/LDX #imm, then STA/STY/STX abs, or STZ abs (FF's welcome song)
  if ((ld == 0xA9 || ld == 0xA0 || ld == 0xA2) && (st == 0x8D || st == 0x8C || st == 0x8E || st == 0x9C) &&
      IsSoundRam(target))
    g_ram[target] = st == 0x9C ? 0 : RomByte(addr + 1);
  else if (!g_amk_addmusick)  // a sound system of the hack's own: SMW's request, if not its own
    *dst = v;
}

// A hack that hex-edited one of SMW's sound effects (Amk_Sfx's sites: the hurry-up, the menu
// cursor's select, the hurt, the fireball, the Bob-omb, the cape, the bullet generator, Bowser's
// fall, the overworld's thunder; the development notes 2026-12-07): another number for its engine's
// sound, another port, or the store NOPed (smwcp1's and drmario's overworld without thunder).
// Its value only where the bytes are still a load and a store (a JSL there is code the C game
// doesn't run: SMW's sound, as before).
void Amk_Sfx(uint32 addr, uint8 *dst, uint8 v) {
  if (!g_amk_active) {
    *dst = v;
    return;
  }
  uint8 ld = RomByte(addr), st = RomByte(addr + 2);
  uint16 target = RomByte(addr + 3) | RomByte(addr + 4) << 8;
  if ((ld == 0xA9 || ld == 0xA0 || ld == 0xA2) && (st == 0x8D || st == 0x8C || st == 0x8E) && IsSoundRam(target))
    g_ram[target] = RomByte(addr + 1);
  else if (!(st == 0xEA && RomByte(addr + 3) == 0xEA && RomByte(addr + 4) == 0xEA))  // NOPed: no sound
    *dst = v;
}

// GameMode11_LoadSublevel_0096D5, from $009723 on (the intro's welcome song, the level's
// song from the backup, Bowser's): AMK NOPs the "$40 and up: no restart" test and the
// AND #$BF (its song numbers go above $40), and may branch over the Bowser song.
void Amk_SublevelMusic(void) {
  if (misc_intro_level_flag == 0xE9)
    Amk_Store(0x9723, &misc_music_register_backup, 0x13);
  uint8 v = misc_music_register_backup;
  if (RomByte(0x972B) == 0xC9 && v >= RomByte(0x972C)) {  // the original test kept
    misc_music_register_backup = v & 0xBF;
    return;
  }
  if (RomByte(0x9734) == 0xD0 && misc_nmito_use_flag == 0xC1)  // BNE: the Bowser song
    v = RomByte(0x9737);
  io_music_ch1 = v;
  if (RomByte(0x973B) == 0x29)  // the AND kept
    v &= RomByte(0x973C);
  misc_music_register_backup = v;
}

// PlayerDraw, the star running out ($00E2EB): the level's song back, or the P-switch's.
void Amk_StarEnded(void) {
  if (RomByte(0xE2EB) != 0xAD)  // FF: branched over, AMK's main loop restores the song
    return;
  uint8 t = misc_music_register_backup;
  if (RomByte(0xE2EE) == 0xC9) {  // the original test and mask kept
    if (t == 0xFF)
      return;
    misc_music_register_backup = t &= 0x7F;
  }
  if (spr45_directional_coins_despawn_timer | timer_silver_pswitch | timer_blue_pswitch)
    t = RomByte(0xE304);
  io_music_ch1 = t;
}

// A P-switch pressed ($01AAFD): its sound, then its song unless the backup's bit 7 says
// a star is running (AMK branches over that test, or makes it a sound effect).
void Amk_PSwitchPressed(void) {
  Amk_Store(0x1AAFD, &io_sound_ch1, 11);
  if (RomByte(0x1AB02) == 0xAD && (misc_music_register_backup & 0x80))
    return;
  Amk_Store(0x1AB07, &io_music_ch1, 14);
}

// Pause and unpause ($00A231): AMK pauses the music on $1DFA instead of a sound.
void Amk_Pause(bool paused) {
  uint8 v = RomByte(paused ? 0xA23E : 0xA232);
  uint16 target = RomByte(0xA240) | RomByte(0xA241) << 8;
  if (RomByte(0xA23F) == 0x8C && IsSoundRam(target))
    g_ram[target] = v;
}

// START+SELECT out of a level ($00A286): AMK (KevinM's edit) jumps to a sound there.
void Amk_LevelExitedWithSelect(void) {
  if (RomByte(0xA286) != 0x4C)  // JMP
    return;
  uint32 to = RomByte(0xA287) | RomByte(0xA288) << 8;
  if (RomByte(to) == 0x8D)  // STA $0100 (the original instruction), then the sound
    Amk_Store(to + 3, &io_sound_ch2, 0);
}

// End of the overworld's walk/exit routines ($049882, $049AC2): AMK jumps from there to
// the submap-switch music code ($04DBD7), so a new submap's song starts after any exit,
// not only after a pipe or star (FF's tweaks.asm, "OWMusicHijack").
void Amk_OwMusic(uint32 at) {
  if (!g_amk_addmusick || RomByte(at) != 0x4C)  // JMP: the hijack
    return;
  uint8 v0 = (uint8)player_current_characterx4 >> 2;
  if (RomByte(0x4DBDD) == 0xAD && flag_two_player_game && !flag_change_submap_music_on_player_switch &&
      ow_players_map[v0] == ow_players_map[v0 ^ 1])
    return;
  io_music_ch1 = RomByte(0x4DBC8 + ow_players_map[v0]);
  flag_change_submap_music_on_player_switch = 0;
}

void Amk_RenderAudio(int16 *audio_buffer, int samples) {
  Apu *apu = g_snes->apu;
#ifdef DSP_VOICE_GAIN
  // The music volume setting for every voice: which voices AMK's engine gives to sound
  // effects isn't known here (the C player's SFX volume doesn't apply to these hacks).
  extern int g_spc_music_gain;
  for (int v = 0; v < 8; v++)
    apu->dsp->voiceGain[v] = g_spc_music_gain;
#endif
  // The APU until the DSP has the block's 534 samples: AddmusicK's engine in C where it
  // is a known version (smw_amk_driver.c), else the SPC700 (spc.c: the same cycle for
  // cycle as upstream's apu_cycle loop, with far less work per SPC700 instruction).
#ifdef AMK_APU_REFERENCE  // upstream's loop (tools/amk-audio-check.sh compares the two)
  while (apu->dsp->sampleOffset < 534)
    apu_cycle(apu);
#else
  AmkDrv_RenderBlock(apu);
#endif
  dsp_getSamples(apu->dsp, audio_buffer, samples);
}

#endif  // SMW_AMK
