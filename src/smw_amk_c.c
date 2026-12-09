// ---------------------------------------------------------------------------------------
// NOT UNDER THE MIT LICENSE. This file is a translation into C of AddmusicK's code and is
// excluded from the project's MIT License (see LICENSE.txt, "Exceptions").
// AddmusicK: by Kipernal; AddMusicKFF by KungFuFurby and others (KevinM, Vitor Vilela,
// HertzDevil and the other AddmusicK contributors); based on loveemu labo's disassembly of
// the N-SPC engine (itself based on C.Bongo's). AddmusicK has no formal license; this file
// is distributed on the terms its community practises: free, non-commercial use and
// redistribution only, with this credit kept and the source code available. No commercial
// use. If an AddmusicK author objects, it will be removed (the port then runs the hack's
// own AddmusicK code instead).
// ---------------------------------------------------------------------------------------
// AddmusicK's 65816 side in C (SMW_AMK; the development notes 2026-12-05, issue 20261205-183242).
//
// smw_amk.c runs a hack's AddmusicK routines on upstream's 65816 emulation. A song change
// there costs 600,000-1,100,000 emulated instructions (1.3-1.6 s of stall in Azahar's Old
// 3DS): the upload of a song and its samples byte by byte, in handshakes with the SPC700.
// Here it is C:
// - Uploads: UploadSPCData ($008079) and UploadSPCDataDynamic ($0080F7), the same 155 bytes
//   in every AddmusicK hack, done in C when the 65816 code calls them or the C routine
//   below does: the block goes straight into the emulated SPC700's ARAM while the SPC700
//   waits in its receiver (the IPL ROM, or AddmusicK's copy of its loop in the engine: the
//   same 50 bytes), and the SPC700 is then put where its own loop would be after the last
//   byte, with the ports and the carry flag the 65816's end-of-block command would give it;
//   from there it runs its own code again (Start, the jump to the next receiver or the
//   engine). The 65816's side: its registers, $05/$06 and the bytes the routine leaves on
//   the stack, as its code would. The SNES time of the transfer goes to the DSP and the
//   timers (ApuIdle), not to the SPC700 (it only loops).
// - The main loop routine ($0E8020, every frame): read from the ROM at load by a parser of
//   its known shapes (ParseMain), then done in C (MainC). Unknown shapes stay emulated.
// The SPC700 ends in the state the emulated upload leaves (ARAM, registers, DSP registers,
// ports), at another point of its timers' and the DSP's cycle (the song starts sooner).
// tools/amk-c-check.sh compares the two ways (AMK_CHECK below).
#include "smw_amk.h"

#ifdef SMW_AMK
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "common_rtl.h"
#include "common_cpu_infra.h"
#include "snes/snes.h"
#include "snes/cpu.h"
#include "snes/apu.h"
#include "snes/spc.h"
#include "snes/dsp.h"
#include "assets/smw_assets.h"

bool g_amk_c_off;          // tests: the hack's own 65816 code for everything (the reference)
extern bool g_apu_catchup_by_cpu;  // snes.c
static bool s_upload_c;    // AddmusicK's upload routines found: uploads in C

static uint8 RomByteC(uint32 addr) {
  uint32 o = ((addr >> 16) & 0x7f) << 15 | (addr & 0x7fff);
  return o < kRom_SIZE ? kRom[o] : 0;
}

// $008079-$008113: UploadSPCData, UploadSPCDataDynamic (AddmusicK's patch2.asm), the same
// in all 36 AddmusicK hacks of the survey.
static const uint8 kUploadRoutines[155] = {
  0x08, 0xc2, 0x30, 0xa0, 0x00, 0x00, 0xa9, 0xaa, 0xbb, 0xcd, 0x40, 0x21, 0xd0, 0xfb, 0xe2, 0x20,
  0xa9, 0xcc, 0x48, 0xc2, 0x20, 0xb7, 0x00, 0x85, 0x05, 0xc8, 0xc8, 0xaa, 0xb7, 0x00, 0xc8, 0xc8,
  0x8d, 0x42, 0x21, 0xe2, 0x20, 0xe0, 0x01, 0x00, 0xa9, 0x00, 0x2a, 0x8d, 0x41, 0x21, 0x69, 0x7f,
  0x68, 0x8d, 0x40, 0x21, 0xcd, 0x40, 0x21, 0xd0, 0xfb, 0x70, 0x1b, 0x28, 0x6b, 0xc2, 0x20, 0xa5,
  0x03, 0x8d, 0x42, 0x21, 0xa5, 0x05, 0x1a, 0x29, 0xff, 0x00, 0x8d, 0x40, 0x21, 0xe2, 0x20, 0xcd,
  0x40, 0x21, 0xd0, 0xfb, 0x28, 0x6b, 0xb7, 0x00, 0xc8, 0xeb, 0xa9, 0x00, 0x80, 0x0b, 0xeb, 0xb7,
  0x00, 0xc8, 0xeb, 0xcd, 0x40, 0x21, 0xd0, 0xfb, 0x1a, 0xc2, 0x20, 0x8d, 0x40, 0x21, 0xe2, 0x20,
  0xca, 0xd0, 0xeb, 0xcd, 0x40, 0x21, 0xd0, 0xfb, 0x69, 0x03, 0xf0, 0xfc, 0x80, 0xbf, 0x08, 0xc2,
  0x30, 0xa0, 0x00, 0x00, 0xa9, 0xaa, 0xbb, 0xcd, 0x40, 0x21, 0xd0, 0xfb, 0xe2, 0x20, 0xa9, 0xcc,
  0x48, 0xc2, 0x20, 0xa5, 0x05, 0xaa, 0xa5, 0x07, 0x4c, 0x99, 0x80,
};

// The SPC700's receiver from its "mov $F4,#$AA" (R): the IPL ROM at $FFC9 writes through
// ($00)+y, AddmusicK's copy (its ReuploadPos, e.g. $17C8) through ($14)+y. The SPC700
// waits for the 65816's $CC at R+6/R+9 (Wait) and starts on a command at R+38 (Start).
enum { kRxWait = 6, kRxWait2 = 9, kRxStart = 38, kRxLen = 50 };
static const uint8 kReceiver[kRxLen] = {
  0x8f, 0xaa, 0xf4, 0x8f, 0xbb, 0xf5, 0x78, 0xcc, 0xf4, 0xd0, 0xfb, 0x2f, 0x19, 0xeb, 0xf4, 0xd0,
  0xfc, 0x7e, 0xf4, 0xd0, 0x0b, 0xe4, 0xf5, 0xcb, 0xf4, 0xd7, 0x00, 0xfc, 0xd0, 0xf3, 0xab, 0x01,
  0x10, 0xef, 0x7e, 0xf4, 0x10, 0xeb, 0xba, 0xf6, 0xda, 0x00, 0xba, 0xf4, 0xc4, 0xf4, 0xdd, 0x5d,
  0xd0, 0xdb,
};

// ---------------------------------------------------------------------------------------
// Tests (AMK_CHECK, PC only: tools/amk-c-check.sh): snapshots of the SPC700 at the moments
// it jumps out of a receiver (the next receiver, the engine), to compare the C upload with
// the emulated one from the same starting state.
#ifdef AMK_CHECK
typedef struct AmkSpcSnap {
  uint16 pc;
  uint8 a, x, y, sp, psw;
  uint8 in_ports[4], out_ports[4], dsp_regs[0x80];
  uint8 timer_on[3], timer_target[3], rom_readable, dsp_adr;
  uint8 ram[0x10000];
} AmkSpcSnap;
enum { kMaxSnaps = 8, kMaxWatch = 8 };
static AmkSpcSnap *s_snaps;
static int s_nsnaps;
static uint16 s_watch[kMaxWatch];
static bool s_watch_taken[kMaxWatch];
static int s_nwatch;
static uint16 s_rx_wait[4];        // the receivers' Wait (R+6): there the watches are armed
static int s_nrx;
static bool s_record;              // recording snapshots (the check runs a path)

static uint8 SpcPsw(Spc *spc) {
  return spc->n << 7 | spc->v << 6 | spc->p << 5 | spc->b << 4 | spc->h << 3 | spc->i << 2 |
         spc->z << 1 | spc->c;
}

static void TakeSnap(void) {
  if (s_nsnaps >= kMaxSnaps)
    return;
  Apu *apu = g_snes->apu;
  Spc *spc = apu->spc;
  AmkSpcSnap *s = &s_snaps[s_nsnaps++];
  memset(s, 0, sizeof(*s));
  s->pc = spc->pc, s->a = spc->a, s->x = spc->x, s->y = spc->y, s->sp = spc->sp, s->psw = SpcPsw(spc);
  memcpy(s->in_ports, apu->inPorts, 4);
  memcpy(s->out_ports, apu->outPorts, 4);
  memcpy(s->dsp_regs, apu->dsp->ram, 0x80);
  // The DSP's own outputs (ENVX, OUTX of each voice, ENDX) change with the time it ran:
  // not compared (a released voice fades out while the emulated upload takes its time).
  for (int v = 0; v < 8; v++)
    s->dsp_regs[v << 4 | 8] = s->dsp_regs[v << 4 | 9] = 0;
  s->dsp_regs[0x7c] = 0;
  for (int i = 0; i < 3; i++)
    s->timer_on[i] = apu->timer[i].enabled, s->timer_target[i] = apu->timer[i].target;
  s->rom_readable = apu->romReadable, s->dsp_adr = apu->dspAdr;
  memcpy(s->ram, apu->ram, 0x10000);
}

// After every APU cycle of a checked run.
static void CheckHook(void) {
  if (!s_record)
    return;
  uint16 pc = g_snes->apu->spc->pc;
  for (int i = 0; i < s_nrx; i++)
    if (pc == s_rx_wait[i] || pc == s_rx_wait[i] + kRxWait2 - kRxWait) {
      for (int j = 0; j < s_nwatch; j++)
        s_watch_taken[j] = false;
      return;
    }
  for (int i = 0; i < s_nwatch; i++)
    if (pc == s_watch[i] && !s_watch_taken[i]) {
      s_watch_taken[i] = true;
      TakeSnap();
    }
}

static void AddRxWait(uint16 pc) {
  for (int j = 0; j < s_nwatch; j++)  // arms the watches (the SPC700 is in a receiver)
    s_watch_taken[j] = false;
  for (int i = 0; i < s_nrx; i++)
    if (s_rx_wait[i] == pc)
      return;
  if (s_nrx < 4)
    s_rx_wait[s_nrx++] = pc;
}

static void Watch(uint16 pc) {
  for (int i = 0; i < s_nwatch; i++)
    if (s_watch[i] == pc)
      return;
  if (s_nwatch < kMaxWatch)
    s_watch_taken[s_nwatch] = false, s_watch[s_nwatch++] = pc;
}

// The emulated path's APU catch-up, one cycle at a time (RunRom in smw_amk.c): the same
// cycles as snes_catchupApu at the next port access, with the hook after each.
void AmkC_CheckCatchup(void) {
  Snes *snes = g_snes;
  int n = (int)snes->apuCatchupCycles;
  for (int i = 0; i < n; i++) {
    apu_cycle(snes->apu);
    CheckHook();
  }
  snes->apuCatchupCycles -= n;
}
#define CHECK_HOOK() CheckHook()
#else
#define CHECK_HOOK()
#endif

// ---------------------------------------------------------------------------------------
// The SPC700 side.

static void ApuRun(uint32 n) {
#ifdef AMK_APU_REFERENCE
  Apu *apu = g_snes->apu;
  for (uint32 i = 0; i < n; i++) {
    apu_cycle(apu);
    CHECK_HOOK();
  }
#else
  spc_runApuCycles(g_snes->apu->spc, n);
#endif
}

static uint8 SpcPeek(Apu *apu, uint16 a) {
  if (apu->romReadable && a >= 0xffc0)
    return apu_cpuRead(apu, a);  // the IPL ROM
  return apu->ram[a];
}

// A receiver's Wait at pc (R+6 or R+9)? Its start R in *r.
static bool IsReceiverWait(Apu *apu, uint16 pc, uint16 *r) {
  for (int k = 0; k < 2; k++) {
    uint16 base = (uint16)(pc - (k ? kRxWait2 : kRxWait));
    uint8 zp = SpcPeek(apu, (uint16)(base + 26));
    if (zp != 0x00 && zp != 0x14)
      continue;
    int i = 0;
    for (; i < kRxLen; i++) {
      uint8 want = i == 26 || i == 41 ? zp : i == 31 ? zp + 1 : kReceiver[i];
      if (SpcPeek(apu, (uint16)(base + i)) != want)
        break;
    }
    if (i == kRxLen) {
      *r = base;
      return true;
    }
  }
  return false;
}

// Runs the APU until the SPC700 waits in a receiver for the 65816's $CC (its ports show
// $BBAA, as the 65816's "CMP $2140" waits for). Its start in *r.
static bool WaitReceiver(uint16 *r) {
  Apu *apu = g_snes->apu;
  enum { kStep = 64, kLimit = 4000000 };  // ~4 s of SPC700 time (it may loop a little longer)
  for (uint32 n = 0; n < kLimit; n += kStep) {
    if (apu->outPorts[0] == 0xaa && apu->outPorts[1] == 0xbb && IsReceiverWait(apu, apu->spc->pc, r)) {
#ifdef AMK_CHECK
      AddRxWait(*r + kRxWait);
#endif
      return true;
    }
    ApuRun(kStep);
  }
  return false;
}

// Runs the APU until the SPC700 echoes v on port 0 (what the 65816 waits for).
static bool WaitEcho(uint8 v) {
  Apu *apu = g_snes->apu;
  for (uint32 n = 0; n < 100000; n += 8) {
    if (apu->outPorts[0] == v)
      return true;
    ApuRun(8);
  }
  return false;
}

// The timers for n APU cycles, as n apu_cycle calls count them (the same as spc.c's
// spc_timersAdvance).
static void TimersAdvance(Apu *apu, uint32 n) {
  for (int i = 0; i < 3; i++) {
    Timer *t = &apu->timer[i];
    uint32 left = t->cycles;
    if (n <= left) {
      t->cycles = left - n;
      continue;
    }
    int shift = i == 2 ? 4 : 7;  // 16 or 128 cycles per tick
    uint32 period = 1u << shift;
    uint32 ticks = ((n - left - 1) >> shift) + 1;
    uint32 last = left + ((ticks - 1) << shift);
    t->cycles = period - (n - last);
    if (t->enabled) {
      uint32 first = ((t->target - t->divider - 1) & 0xff) + 1;  // ticks to the next count
      if (ticks < first) {
        t->divider += ticks;
      } else {
        uint32 every = t->target ? t->target : 256, rest = ticks - first, incs = 1;
        if (rest >= every) {
          incs += rest / every;
          rest %= every;
        }
        t->divider = rest;
        t->counter = (t->counter + incs) & 0xf;
      }
    }
  }
}

// A DSP with every voice released and silent and no echo writes: nothing changes in a
// sample but the echo buffer position (and the FIR's reads of it), the noise and the
// even/odd flag.
static bool DspQuiet(Dsp *d) {
  if (d->echoWrites)
    return false;
  for (int ch = 0; ch < 8; ch++)
    if (d->channel[ch].adsrState != 4 || d->channel[ch].gain != 0 || d->channel[ch].keyOn)
      return false;
  return true;
}

static void EchoStep(Dsp *d) {  // dsp_cycle's echo read and position
  const uint8 *ram = d->apu_ram;
  uint16 adr = d->echoBufferAdr + d->echoBufferIndex * 4;
  int fi = d->firBufferIndex;
  d->firBufferL[fi] = (int16)(ram[adr] + (ram[(uint16)(adr + 1)] << 8)) >> 1;
  d->firBufferR[fi] = (int16)(ram[(uint16)(adr + 2)] + (ram[(uint16)(adr + 3)] << 8)) >> 1;
  d->firBufferIndex = (fi + 1) & 7;
  d->echoBufferIndex++;
  if (--d->echoRemain == 0)
    d->echoRemain = d->echoDelay, d->echoBufferIndex = 0;
}

// k samples of a quiet DSP.
static void DspIdle(Dsp *d, uint32 k) {
  if (d->noiseRate)
    for (uint32 i = 0; i < k; i++)
      if (++d->noiseCounter >= d->noiseRate) {
        int bit = (d->noiseSample & 1) ^ ((d->noiseSample >> 1) & 1);
        d->noiseSample = ((d->noiseSample >> 1) & 0x3fff) | (bit << 14);
        d->noiseSample = ((int16)((d->noiseSample & 0x7fff) << 1)) >> 1;
        d->noiseCounter = 0;
      }
  if (k & 1)
    d->evenCycle = !d->evenCycle;
  uint32 skip = k > 8 ? k - 8 : 0;
  d->firBufferIndex = (d->firBufferIndex + skip) & 7;
  if (skip < d->echoRemain) {
    d->echoBufferIndex += skip, d->echoRemain -= skip;
  } else {
    skip = (skip - d->echoRemain) % d->echoDelay;
    d->echoBufferIndex = skip, d->echoRemain = d->echoDelay - skip;
  }
  for (uint32 i = k - (k > 8 ? 8 : k); i < k; i++)
    EchoStep(d);
}

// The time the SNES takes to send a block of len bytes, while the SPC700 only loops in its
// receiver (no effect but the time): the DSP and the timers run on for it. Measured on the
// emulated uploads (nsmb: 25-26 APU cycles per byte and ~1,000-1,400 per block with the
// 65816's work between blocks). It matters: AddmusicK sets the echo delay to 0 before an
// upload and relies on the DSP having finished its old (up to 240 ms) echo buffer pass by
// the time the new song turns echo writes on; without the time the DSP wrote the new
// song's echo over its code (omh crashed). The DSP runs as usual until it has its block of
// samples and the voices AddmusicK released have faded out (256 samples), then only what
// still changes.
static void ApuIdle(uint32 n) {
  Apu *apu = g_snes->apu;
  Dsp *d = apu->dsp;
  uint32 c = apu->cycles;
  uint32 steps = ((c + n + 31) >> 5) - ((c + 31) >> 5), i = 0;  // DSP steps: cycles divisible by 32
  for (; i < steps; i++) {
    if (d->sampleOffset >= 534 && DspQuiet(d))  // a block of samples there (as emulated)
      break;
    dsp_cycle(d);
  }
  DspIdle(d, steps - i);
  TimersAdvance(apu, n);
  apu->cycles = c + n;
}

static uint32 TransferCycles(uint32 len) {
  return 25 * len + 1000;
}

// One byte as the receiver's "mov ($zp)+y,a" writes it (I/O registers at $F0-$FF).
static inline void SpcPoke(Apu *apu, uint16 a, uint8 v) {
  if ((a & 0xfff0) == 0x00f0)
    apu_cpuWrite(apu, a, v);
  else
    apu->ram[a] = v;
#ifdef SPC_DECODE_CACHE
  SPC_DC_WROTE(apu, a);  // over the SPC700's decoded code (spc.c)
#endif
}

// The 65816 bus for the routine's "LDA [$00],y" (ROM, WRAM, anything else as emulated).
static uint8 BusRead(uint32 a) {
  a &= 0xffffff;
  uint8 bank = a >> 16;
  uint16 lo = (uint16)a;
  if ((bank & 0x7f) < 0x7e && lo >= 0x8000)
    return RomByteC(a);
  if (bank == 0x7e || bank == 0x7f)
    return g_ram[a & 0x1ffff];  // (not g_ram - 0x7e0000: a 3DSX loader refuses that relocation)
  if ((bank & 0x7f) < 0x40 && lo < 0x2000)
    return g_ram[lo];
  return snes_read(g_snes, a);
}

bool AmkC_UploadReady(void) {
  return s_upload_c;
}

// One call of UploadSPCData ($008079, dynamic false) or UploadSPCDataDynamic ($0080F7) in C,
// the APU in step (RtlApuBeginSync): the SPC700's side, and the 65816's in RAM ($05/$06,
// the routine's PHP and PHA at s and s - 1, p being the flags at the call). The registers
// it returns with in *a and *y (X is 0). False: the SPC700 didn't take it (nothing done).
static bool Upload(bool dynamic, uint16 s, uint8 p, uint16 *a, uint16 *y_out) {
  Apu *apu = g_snes->apu;
  Spc *spc = apu->spc;
  uint32 src = g_ram[0] | g_ram[1] << 8 | g_ram[2] << 16;
  uint16 y = 0, len, dest;
  if (dynamic) {
    len = g_ram[5] | g_ram[6] << 8, dest = g_ram[7] | g_ram[8] << 8;
  } else {
    len = BusRead(src) | BusRead(src + 1) << 8, dest = BusRead(src + 2) | BusRead(src + 3) << 8;
    y = 4;
  }
  uint16 r = 0xffff;
  if (!WaitReceiver(&r)) {
    printf("AddmusicK: the SPC700 isn't waiting for an upload (pc %04x)\n", spc->pc);
    return false;
  }
  // The data, in the order the receiver writes it.
  for (uint32 i = 0; i < len; i++)
    SpcPoke(apu, (uint16)(dest + i), BusRead(src + (uint16)(y + i)));
  ApuIdle(TransferCycles(len));
  // The 65816's last command: a jump (port 1 = 0) to $03 after a block, or to the
  // block's address when it is empty (sent instead of a transfer). After a block the
  // receiver reaches Start from its "cmp y,$F4" with y = len and port 0 = len + 1.
  uint8 port0 = len ? (uint8)(len + 1) : 0xcc;
  uint16 jump = len ? (uint16)(g_ram[3] | g_ram[4] << 8) : dest;
  apu->inPorts[0] = port0, apu->inPorts[1] = 0;
  apu->inPorts[2] = (uint8)jump, apu->inPorts[3] = jump >> 8;
  spc->pc = r + kRxStart;
  spc->c = len ? (uint8)len == 0xff : true;
#ifdef AMK_CHECK
  if (jump != r)
    Watch(jump);
#endif
  if (!WaitEcho(port0)) {
    printf("AddmusicK: the SPC700 didn't take the upload's end at $%04x\n", jump);
    return false;
  }
  g_ram[s] = p, g_ram[s - 1] = 0xcc;
  if (!dynamic)
    g_ram[5] = (uint8)len, g_ram[6] = len >> 8;
  *a = len ? (uint8)(len + 1) : (dest & 0xff00) | 0xcc;
  *y_out = y + len;
  return true;
}

// After the SPC700's echo of an upload's last command the 65816 spends ~15 or more APU
// cycles (its poll, PLP, RTL, the next instructions) before it writes a port again, and
// by then the receiver has cleared the input ports ("mov $f1,#$31", 10 cycles after the
// echo): a write that came sooner would be lost. So the C path lets the receiver get there
// first. (The emulated path's timing varies by a few cycles with the 65816's poll; where
// a hack writes right after an upload it is that close: 7statues, avventure.)
static void WaitPortsCleared(void) {
  Apu *apu = g_snes->apu;
  for (int n = 0; n < 400 && (apu->inPorts[2] | apu->inPorts[3]); n += 2)
    ApuRun(2);
}

// The 65816 is at UploadSPCData ($008079) or UploadSPCDataDynamic ($0080F7), called by a
// JSL from the hack's code (smw_amk.c's RunRom); the APU runs in step. Does the routine
// and its RTL; false: not done (the emulated routine runs).
bool AmkC_UploadCall(Cpu *cpu) {
  uint16 s = cpu->sp;
  if (cpu->e || cpu->dp != 0 || s < 0x0100 || s > 0x1ffc)
    return false;
#ifdef AMK_CHECK
  AmkC_CheckCatchup();
#else
  snes_catchupApu(g_snes);  // the APU up to now, as at the routine's first port read
#endif
  uint8 p = cpu_getFlags(cpu);
  uint16 a, y;
  if (!Upload(cpu->pc == 0x80F7, s, p, &a, &y))
    return false;
  WaitPortsCleared();
  cpu->a = a, cpu->x = 0, cpu->y = y;
  cpu_setFlags(cpu, p);  // PLP
  cpu->pc = (uint16)((g_ram[s + 1] | g_ram[s + 2] << 8) + 1);  // RTL
  cpu->k = cpu_programBank(g_ram[s + 3]);
  cpu->sp = s + 3;
  return true;
}

// ---------------------------------------------------------------------------------------
// AddmusicK's main-loop routine (MainLabel at $0E8020, patch.asm, called every frame by the
// JML at $008075) in C. AddmusicK versions and each hack's settings change its code, so
// it is read from the ROM at load: a parser goes through it part by part, each part one
// of the known shapes (AddmusicK 1.0.x as in nsmb and the 1.0.8+ code as in allday, with
// their options), and takes the numbers it uses (song numbers, ARAM addresses, tables)
// from it; all of it must match, or the routine stays emulated (with uploads in C).
// The C below then does what that code does, statement by statement: the game's RAM
// (also the scratch $00-$10 and the stack bytes the 65816 code leaves), the ports, $4200.

enum {
  P_TRICK, P_TRICKER, P_G1, P_SONGS, P_PSW, P_STAR, P_RMODE, P_BACKUP, P_MPTRS, P_DEFRET,
  P_EXPRET, P_SGP0, P_SGP1, P_SGP2, P_SRCN, P_SRCN2, P_LPTRS, P_SPTRS, P_SRCNRET, P_SRCNLO,
  P_SRCNBANK, P_TMODE, P_LMODE, P_V, P_TGT, P_STZ, P_SPECIAL, P_BACKUP2,
  P_COUNT
};
static const char *const kParamNames[P_COUNT] = {
  "trick", "tricker", "g1", "songs", "psw", "star", "rmode", "backup", "mptrs", "defret",
  "expret", "sgp0", "sgp1", "sgp2", "srcn", "srcn2", "lptrs", "sptrs", "srcnret", "srcnlo",
  "srcnbank", "tmode", "lmode", "v", "tgt", "stz", "special", "backup2",
};

enum { kMaxLabels = 64, kMaxRefs = 160, kListMax = 12 };
typedef struct Parse {
  uint32 pc;  // the SNES address being read (bank << 16 | addr)
  struct { const char *name; uint32 at; } lab[kMaxLabels];
  struct { const char *name; uint32 at; uint8 kind; } ref[kMaxRefs];  // kind 1: rel8 at, 2: abs16
  int nlab, nref;
  uint32 val[P_COUNT];
  uint32 have;  // params captured (bits)
} Parse;

// One shape: hex bytes; "*" any byte; "=name" (".w", ".l") a number, the same wherever it
// is used again; ">label" a branch to a label; "@label" a JMP/JSR to one; ":label" defines
// one here; "%name" a branch whose target goes into the number name (lists).
static bool Lit(Parse *p, const char *pat) {
  char tok[24];
  while (*pat) {
    while (*pat == ' ')
      pat++;
    if (!*pat)
      break;
    int n = 0;
    while (pat[n] && pat[n] != ' ' && n < 23)
      tok[n] = pat[n], n++;
    tok[n] = 0;
    pat += n;
    if (tok[0] == ':') {
      if (p->nlab == kMaxLabels) return false;
      char *nm = strdup(tok + 1);
      p->lab[p->nlab].name = nm, p->lab[p->nlab++].at = p->pc;
    } else if (tok[0] == '>' || tok[0] == '@') {
      if (p->nref == kMaxRefs) return false;
      p->ref[p->nref].name = strdup(tok + 1);
      p->ref[p->nref].at = p->pc, p->ref[p->nref++].kind = tok[0] == '>' ? 1 : 2;
      p->pc += tok[0] == '>' ? 1 : 2;
    } else if (tok[0] == '=' || tok[0] == '%') {
      char *dot = strchr(tok, '.');
      int size = dot ? (dot[1] == 'w' ? 2 : 3) : 1;
      if (dot) *dot = 0;
      int i = 0;
      while (i < P_COUNT && strcmp(kParamNames[i], tok + 1))
        i++;
      if (i == P_COUNT) return false;
      uint32 v;
      if (tok[0] == '%') {
        v = (p->pc & 0xff0000) | (uint16)(p->pc + 1 + (int8)RomByteC(p->pc));
        size = 1;
      } else {
        v = RomByteC(p->pc);
        if (size > 1) v |= RomByteC(p->pc + 1) << 8;
        if (size > 2) v |= RomByteC(p->pc + 2) << 16;
      }
      if (p->have >> i & 1 && i != P_V && i != P_TGT && i != P_STZ && p->val[i] != v)
        return false;
      p->val[i] = v, p->have |= 1u << i;
      p->pc += size;
    } else if (tok[0] == '*') {
      p->pc++;
    } else {
      if (RomByteC(p->pc) != (uint8)strtol(tok, NULL, 16))
        return false;
      p->pc++;
    }
  }
  return true;
}

static Parse *s_try_save;
// Lit, or nothing changed.
static bool Try(Parse *p, const char *pat) {
  memcpy(s_try_save, p, sizeof(Parse));
  if (Lit(p, pat))
    return true;
  for (int i = s_try_save->nlab; i < p->nlab; i++) free((void *)p->lab[i].name);
  for (int i = s_try_save->nref; i < p->nref; i++) free((void *)p->ref[i].name);
  memcpy(p, s_try_save, sizeof(Parse));
  return false;
}

static uint32 Label(Parse *p, const char *name) {
  for (int i = 0; i < p->nlab; i++)
    if (!strcmp(p->lab[i].name, name))
      return p->lab[i].at;
  return 0;
}

typedef struct AmkMain {
  bool ok;
  uint32 bank;            // the routine's bank << 16 (K as upstream's CPU keeps it: 7 bits)
  bool trick;             // !PSwitchStarRestart: !Trick at the start, the restart check, ...
  bool restart_check, pd_trick, lvl_stz, reload, reload_any, reload_cmp, backup_long, wai,
       new_loop, srcn_ret_set, dir_upload, w4212, special_new, powstar, pow_nop;
  bool quickie;  // Quickie World 1/2's own song restore through $7FB00A
  uint8 backup2;  // a second store of the song: 0 none, 1 abs, 2 long (P_BACKUP2)
  uint8 noupload_wait, dir_wait;  // 1: NOPs (3 / 11), 2: "LDA $2141 : BNE -", 0: nothing
  uint8 n_cur, n_new, n_sp, n_stz, n_skip;
  uint8 cur[kListMax], new_[kListMax], sp_val[kListMax], skip[kListMax];
  bool sp_zero[kListMax];  // HandleSpecialSongs' list: to the zeroing (else return)
  uint32 sp_tgt[kListMax];
  uint16 stz[8];
  uint32 val[P_COUNT];
  // where the JSR / JSL instructions are (their pushed return addresses)
  uint16 at_jsr_special, at_jsl_song, at_jsl_sample, at_jsl_srcn, at_jsl_dir, at_jsr_skip_pow,
      at_jsr_skip_star;
} AmkMain;
static AmkMain s_main;

static uint16 Pos(Parse *p) {
  return (uint16)p->pc;
}

static bool ParseSpecial(Parse *p, AmkMain *m) {
  p->pc = m->bank | (uint16)p->val[P_SPECIAL];
  if (!Lit(p, "AD 00 01 C9 =tmode F0 >sp_zero AD FB 1D"))
    return false;
  m->n_sp = 0;
  while (m->n_sp < kListMax && Try(p, "C9 =v F0 %tgt"))
    m->sp_val[m->n_sp] = p->val[P_V], m->sp_tgt[m->n_sp++] = p->val[P_TGT];
  m->powstar = Try(p, "AD AD 14 0D AE 14 0D 0C 19 D0 >sp_pow AD 90 14 C9 1E B0 >sp_star F0 >sp_restore");
  if (!Lit(p, ":sp_ret 60 :sp_zero"))  // the zeroing: STZ abs..., RTS
    return false;
  m->n_stz = 0;
  while (m->n_stz < 8 && Try(p, "9C =stz.w"))
    m->stz[m->n_stz++] = p->val[P_STZ];
  if (!Lit(p, "60"))
    return false;
  if (!m->powstar)
    return true;
  if (Try(p, ":sp_pow AD 90 14 D0 >sp_star A9 =psw 8D FB 1D 60 :sp_star A9 =star 8D FB 1D 60")) {
    m->special_new = false;
  } else if (Try(p, ":sp_pow AD 90 14 D0 >sp_star EA EA EA EA EA 60 :sp_star A9 =star 8D FB 1D 60")) {
    m->special_new = false, m->pow_nop = true;  // the P-switch song NOPed out (ysq)
  } else if (Lit(p, ":sp_pow AD 93 14 0D 34 14 0D AB 14 D0 >sp_ret2")) {
    m->special_new = true;
    m->at_jsr_skip_pow = Pos(p);
    if (!Lit(p, "20 @sp_skip B0 >sp_ret2 AD 90 14 C9 1E B0 >sp_star AD FB 1D C9 =psw F0 >sp_ret2 "
                "AF 00 B0 7F C9 =psw D0 >sp_setpow 9C FB 1D 60 :sp_setpow A9 =psw 8D FB 1D :sp_ret2 60 60 "
                ":sp_star"))
      return false;
    m->at_jsr_skip_star = Pos(p);
    if (!Lit(p, "20 @sp_skip B0 >sp_ret3 AD FB 1D C9 =star F0 >sp_ret3 AF 00 B0 7F C9 =star D0 >sp_setstar "
                "9C FB 1D 60 :sp_setstar A9 =star 8D FB 1D :sp_ret3 60"))
      return false;
  } else {
    return false;
  }
  if (!(m->backup_long ? Lit(p, ":sp_restore AF =backup.l 8D FB 1D 60")
                       : Lit(p, ":sp_restore AD =backup.w 8D FB 1D 60")))
    return false;
  if (m->special_new) {
    if (!Lit(p, ":sp_skip AF 00 B0 7F"))
      return false;
    m->n_skip = 0;
    while (m->n_skip < kListMax && Try(p, "C9 =v F0 >sp_skipret"))
      m->skip[m->n_skip++] = p->val[P_V];
    if (!Lit(p, "18 :sp_skipret 60"))
      return false;
  }
  return true;
}

// Reads the routine; m->ok if every part is one of the known shapes.
static void ParseMain(AmkMain *m) {
  memset(m, 0, sizeof(*m));
  Parse *p = calloc(1, sizeof(Parse));
  s_try_save = calloc(1, sizeof(Parse));
  if (!p || !s_try_save)
    goto done;
  // The JML at $008075 goes to MainLabel, after the 32-byte header at $0E8000.
  uint32 to = RomByteC(0x8076) | RomByteC(0x8077) << 8 | RomByteC(0x8078) << 16;
  if ((to & 0x7fffff) != 0x0E8020)
    goto done;
  m->bank = 0x0E0000;
  p->pc = to;
  if (!Lit(p, "64 10 08 8B 4B AB"))
    goto done;
  m->trick = Try(p, "AF =trick.l F0 >tr_done AF 00 B0 7F 8D 42 21 A9 00 8F =trick.l :tr_done");
  m->quickie = !m->trick && Try(p, "AF 0A B0 7F F0 >q_a 30 >q_a AD FB 1D 8F 0A B0 7F :q_a");
  m->at_jsr_special = Pos(p);
  if (!Lit(p, "20 =special.w C2 20 AD 40 21 8F 04 B0 7F AD 42 21 8F 06 B0 7F E2 20 "
              "AD FA 1D 8D 41 21 AD F9 1D 8D 40 21 AD FC 1D 8D 43 21 9C F9 1D 9C FA 1D 9C FC 1D "
              "AD FB 1D F0 >nomusic CF 00 B0 7F D0 >change"))
    goto done;
  if (m->quickie && !Lit(p, "AF 0A B0 7F D0 >change"))
    goto done;
  m->restart_check = Try(p, "C9 =g1 90 >change :end 9C FB 1D");
  if (!m->restart_check && !Lit(p, ":end"))
    goto done;
  if (!Lit(p, "58 AB 28 5C 6B 80 *"))
    goto done;
  if (m->quickie && !Lit(p, "A9 =psw 8D FB 1D 8F 0A B0 7F 6B"))  // (a JSL target elsewhere)
    goto done;
  if (!Lit(p, ":nomusic A9 00 8F 01 B0 7F 80 >end :fade 8D 42 21 80 >end :playdirect"))
    goto done;
  m->pd_trick = Try(p, "CF 00 B0 7F F0 >trickplay 8D 42 21 8F 00 B0 7F 80 >end "
                       ":trickplay A9 01 8F =trick.l A9 =tricker 8D 42 21 80 >end");
  if (m->quickie) {
    if (!Lit(p, "AF 0A B0 7F F0 >q_b CD FB 1D F0 >q_c :q_d A9 00 8F 0A B0 7F :q_b AD FB 1D 8D 42 21 "
                "8F 00 B0 7F 80 >end :q_c CF 00 B0 7F D0 >q_d A9 80 8F 0A B0 7F AD DA 0D 8D 42 21 80 >end"))
      goto done;
  } else if (!m->pd_trick && !Lit(p, "8D 42 21 8F 00 B0 7F 80 >end")) {
    goto done;
  }
  if (m->pd_trick != m->trick || m->restart_check != m->trick)
    goto done;
  // ChangeMusic: $1DFA from Yoshi, then the level end songs.
  if (!Lit(p, ":change AD 7A 18 F0 02 A9 FF 38 E9 FD 8D FA 1D AF 00 B0 7F"))
    goto done;
  for (m->n_cur = 0;;) {
    if (m->n_cur < kListMax && Try(p, "C9 =v F0 >levelend")) {
      m->cur[m->n_cur++] = p->val[P_V];
      continue;
    }
    if (!Lit(p, "C9 =v D0 >okay"))
      goto done;
    m->cur[m->n_cur++] = p->val[P_V];
    break;
  }
  if (!Lit(p, ":levelend AD FB 1D"))
    goto done;
  m->n_new = 0;
  while (m->n_new < kListMax && Try(p, "C9 =v F0 >okay"))
    m->new_[m->n_new++] = p->val[P_V];
  if (!Lit(p, "AD 00 01 C9 =lmode 90 >okay"))
    goto done;
  m->lvl_stz = Try(p, "9C FB 1D");
  if (!Try(p, "80 >end") && !Lit(p, "4C @end"))
    goto done;
  if (!Lit(p, ":okay AD FB 1D C9 =g1 90 >playdirect C9 FF"))
    goto done;
  if (!Try(p, "F0 >fade") && !Lit(p, "D0 03 4C @fade"))
    goto done;
  // Back from the P-switch or star song into a new level: the song again, no upload.
  m->reload = Try(p, "AF 00 B0 7F C9 =psw F0 >rl_yes C9 =star D0 >rl_no :rl_yes AD 00 01 C9 =rmode 90 >rl_no AD FB 1D");
  if (!m->reload)  // no P-switch or star song (both 0): whatever the song was
    m->reload = m->reload_any = Try(p, "AD 00 01 C9 =rmode 90 >rl_no AD FB 1D");
  if (m->reload) {
    m->reload_cmp = Try(p, "CD DA 0D D0 >rl_no");
    if (!Lit(p, "8F 00 B0 7F"))
      goto done;
    // MusicBackup: $0DDA or $7FB008
    if (Try(p, "8D =backup.w"))
      m->backup_long = false;
    else if (Try(p, "8F =backup.l"))
      m->backup_long = true;
    else
      goto done;
    if (!Lit(p, "4C @spcnormal :rl_no"))
      goto done;
  }
  if (!Lit(p, "AD FB 1D 8F 00 B0 7F"))
    goto done;
  if (Try(p, "8D =backup.w"))
    m->backup_long = false;
  else if (Try(p, "8F =backup.l"))
    m->backup_long = true;
  else
    goto done;
  m->backup2 = Try(p, "8D =backup2.w") ? 1 : Try(p, "8F =backup2.l") ? 2 : 0;
  if (!m->backup_long && p->val[P_BACKUP] != 0x0DDA)
    goto done;
  if (!Lit(p, "AD FB 1D C9 =songs 90 05 A9 FF 4C @fade A9 FF 8D 41 21"))
    goto done;
  m->wai = Try(p, "AD 00 01 C9 0E D0 01 CB");
  if (!Lit(p, "78 9C 00 42 C2 30 AD FB 1D 29 FF 00 85 00 0A 18 65 00 AA E2 20 "
              "BD =mptrs.w 85 00 E8 BD =mptrs.w 85 01 E8 BD =mptrs.w 85 02 "
              "C2 10 A2 =defret.w AF 01 B0 7F D0 03 A2 =expret.w 86 03 E2 10"))
    goto done;
  m->at_jsl_song = Pos(p);
  if (!Lit(p, "22 79 80 * AF 01 B0 7F F0 >samples"))
    goto done;
  m->noupload_wait = Try(p, "EA EA EA") ? 1 : Try(p, "AD 41 21 D0 FB") ? 2 : 0;
  if (!Lit(p, "4C @spcnormal :samples C2 20 A0 02 A7 00 85 09 B7 00 18 65 09 EB EB F0 07 18 69 00 01 29 00 FF "
              "85 09 E2 20 A9 =sgp0 85 0D A9 =sgp1 85 0E A9 =sgp2 85 0F "
              "AD FB 1D C2 30 29 FF 00 0A A8 B7 0D 85 0D E2 30 A7 0D 8F 09 B0 7F"))
    goto done;
  if (Try(p, "85 0B 64 0C C2 20 29 FF 00 0A 0A 18 65 09 85 07 C2 30 A2 00 00 A0 00 00 C6 0D "
             ":loop E4 0B F0 >nomore DA 8A 0A 0A AA A8 C8 C8 A5 07 9F =srcn.l E6 0D E6 0D A7 0D 85 00 0A AA "
             "BD =lptrs.w 18 65 07 BB 9F =srcn.l A5 00 0A 18 65 00 AA BD =sptrs.w 85 00 E8 E8 E2 20 "
             "BD =sptrs.w 85 02 C2 20 A9 =expret.w 85 03 A7 00 85 05 F0 0A E6 00 E6 00 E2 30")) {
    m->new_loop = false;
    m->at_jsl_sample = Pos(p);
    if (!Lit(p, "22 F7 80 * C2 30 A5 07 18 65 05 85 07 FA E8 80 >loop :nomore A5 09 85 07 A5 0B 0A 0A 85 05"))
      goto done;
  } else if (Try(p, "C2 20 29 FF 00 0A 85 0B 0A 18 65 09 85 07 C2 30 A2 00 00 A0 00 00 E6 0D "
                    ":loop C4 0B F0 >nomore 5A 98 0A AA B7 0D 85 00 :dup 88 88 30 >notdup D7 0D D0 >dup "
                    "86 00 98 0A AA A8 BF =srcn.l A6 00 9F =srcn.l BB BF =srcn2.l A6 00 9F =srcn2.l 80 >next "
                    ":notdup 9B 0A AA BD =lptrs.w 18 65 07 BB 9F =srcn2.l A5 07 9F =srcn.l A5 00 0A 18 65 00 AA "
                    "BD =sptrs.w 85 00 E8 E8 E2 20 BD =sptrs.w 85 02 C2 20 A9 =expret.w 85 03 A7 00 85 05 "
                    "F0 0A E6 00 E6 00 E2 30")) {
    m->new_loop = true;
    m->at_jsl_sample = Pos(p);
    if (!Lit(p, "22 F7 80 * C2 30 A5 07 18 65 05 85 07 :next 7A C8 C8 80 >loop "
                ":nomore A5 09 85 07 A5 0B 0A 85 05"))
      goto done;
    if (p->val[P_SRCN2] != p->val[P_SRCN] + 2)
      goto done;
  } else {
    goto done;
  }
  m->srcn_ret_set = Try(p, "A9 =srcnret.w 85 03");
  if (!Lit(p, "A9 =srcnlo.w 85 00 E2 20 A9 =srcnbank 85 02"))
    goto done;
  if (p->val[P_SRCNLO] != (p->val[P_SRCN] & 0xffff) || p->val[P_SRCNBANK] != p->val[P_SRCN] >> 16)
    goto done;
  m->at_jsl_srcn = Pos(p);
  if (!Lit(p, "22 F7 80 *"))
    goto done;
  if (Try(p, "EA EA EA EA EA EA EA EA EA EA EA C2 20 A9 =defret.w 8D 42 21 E2 20 A5 08 8D 41 21 "
             "A9 CC 8D 40 21 A5 08 CD 41 21 D0 FB 4C @skipspc")) {
    m->dir_upload = false;
  } else if (Try(p, "A5 08 85 0C A9 5D 85 0B 64 02 C2 20 7B 18 69 0B 00 85 00 A9 02 00 85 05 "
                    "A9 F2 00 85 07 A9 =defret.w 85 03")) {
    m->dir_upload = true;
    m->at_jsl_dir = Pos(p);
    if (!Lit(p, "22 F7 80 * E2 20"))
      goto done;
    m->dir_wait = Try(p, "EA EA EA EA EA EA EA EA EA EA EA") ? 1 : Try(p, "AD 41 21 D0 FB") ? 2 : 0;
    if (!m->dir_wait || !Lit(p, "4C @skipspc"))
      goto done;
  } else {
    goto done;
  }
  if (!m->dir_upload && !m->srcn_ret_set)
    goto done;
  // never reached: the SPC700 out of its loop (patch.asm keeps it)
  if (!Lit(p, "C2 20 64 09 A9 =defret.w 85 0B A9 09 00 85 00 E2 30 A9 * 85 02 22 79 80 *"))
    goto done;
  if (!Try(p, "EA EA EA EA EA EA EA EA") && !Try(p, "AD 41 21 D0 FB"))
    goto done;
  if (!Lit(p, ":spcnormal E2 30 A9 00 8F 01 B0 7F :skipspc A9 =g1 8D 42 21"))
    goto done;
  m->w4212 = Try(p, "AD 12 42 10 FB AD 12 42 30 FB");
  if (!Lit(p, "A9 81 8D 00 42 4C @end"))
    goto done;
  if ((p->val[P_SPECIAL] & 0xffff) != Pos(p))  // HandleSpecialSongs right after
    goto done;
  memcpy(m->val, p->val, sizeof(m->val));
  if (!ParseSpecial(p, m))
    goto done;
  memcpy(m->val, p->val, sizeof(m->val));
  // HandleSpecialSongs' list: each to the zeroing or the return.
  for (int i = 0; i < m->n_sp; i++) {
    if (m->sp_tgt[i] == Label(p, "sp_zero")) m->sp_zero[i] = true;
    else if (m->sp_tgt[i] == Label(p, "sp_ret")) m->sp_zero[i] = false;
    else goto done;
  }
  // Every branch and jump goes where the shape says.
  for (int i = 0; i < p->nref; i++) {
    uint32 l = Label(p, p->ref[i].name), at = p->ref[i].at, t;
    if (!l)
      goto done;
    if (p->ref[i].kind == 1)
      t = (at & 0xff0000) | (uint16)(at + 1 + (int8)RomByteC(at));
    else
      t = (at & 0xff0000) | RomByteC(at) | RomByteC(at + 1) << 8;
    if (t != l)
      goto done;
  }
  m->ok = true;
done:
  if (!m->ok && p)
    printf("AddmusicK: its main loop code isn't a known shape (at $%06x): emulated.\n", (unsigned)p->pc);
  if (p) {
    for (int i = 0; i < p->nlab; i++) free((void *)p->lab[i].name);
    for (int i = 0; i < p->nref; i++) free((void *)p->ref[i].name);
  }
  free(p);
  free(s_try_save);
  s_try_save = NULL;
}

// ---------------------------------------------------------------------------------------
// The routine in C. V holds the 65816's registers and flags as its code would have them,
// where they end up in RAM (the flags pushed by PHP, X and Y by PHX/PHY, the stack).
typedef struct Vcpu {
  uint16 a, x, y, s;
  uint8 db;
  bool n, v, m, xf, d, i, z, c;
} Vcpu;
static Vcpu V;
static bool s_c_sync;  // the APU runs in step (an upload began)

static uint8 VP(void) {
  return V.n << 7 | V.v << 6 | V.m << 5 | V.xf << 4 | V.d << 3 | V.i << 2 | V.z << 1 | V.c;
}
static void Push(uint8 b) {
  g_ram[V.s] = b;
  V.s--;
}
static void Push16(uint16 w) {
  Push(w >> 8);
  Push((uint8)w);
}
static void ZN(uint16 v, bool byte) {
  if (byte)
    V.z = !(uint8)v, V.n = v >> 7 & 1;
  else
    V.z = !v, V.n = v >> 15;
}

static uint8 Rd(uint32 a) {
  a &= 0xffffff;
  uint16 lo = (uint16)a;
  if ((a >> 16 & 0x7f) < 0x40 && lo >= 0x2140 && lo < 0x2180)  // APU ports, as snes_readBBus
    return s_c_sync ? g_snes->apu->outPorts[lo & 3] : 0;
  return BusRead(a);
}
static uint16 RdW(uint32 a) {
  return Rd(a) | Rd(a + 1) << 8;
}
static void Wr(uint32 a, uint8 v) {
  a &= 0xffffff;
  uint8 bank = a >> 16 & 0x7f;
  uint16 lo = (uint16)a;
  if (bank == 0x7e || bank == 0x7f) {
    g_ram[a & 0x1ffff] = v;
  } else if (bank < 0x40 && lo < 0x2000) {
    g_ram[lo] = v;
  } else if (bank < 0x40 && lo >= 0x2140 && lo < 0x2144) {
    RtlApuWrite(lo, v);
  } else if (bank < 0x40 && lo == 0x4200) {  // as snes.c (the NMI enable RunRom puts back)
    Snes *snes = g_snes;
    snes->autoJoyRead = v & 1;
    if (!snes->autoJoyRead) snes->autoJoyTimer = 0;
    snes->hIrqEnabled = v & 0x10, snes->vIrqEnabled = v & 0x20;
    if (!snes->hIrqEnabled && !snes->vIrqEnabled) snes->inIrq = false;
  }
}
static uint32 Abs(uint16 a) {
  return (uint32)V.db << 16 | a;
}
static uint16 RdM(uint32 a) {
  return V.m ? Rd(a) : RdW(a);
}
static void WrM(uint32 a, uint16 v) {
  Wr(a, (uint8)v);
  if (!V.m)
    Wr(a + 1, v >> 8);
}
static void WrX(uint32 a, uint16 v) {
  Wr(a, (uint8)v);
  if (!V.xf)
    Wr(a + 1, v >> 8);
}
static void Lda(uint16 v) {
  if (V.m) V.a = (V.a & 0xff00) | (uint8)v, ZN(v, true);
  else V.a = v, ZN(v, false);
}
static void Ldx(uint16 v) {
  V.x = V.xf ? (uint8)v : v;
  ZN(V.x, V.xf);
}
static void Ldy(uint16 v) {
  V.y = V.xf ? (uint8)v : v;
  ZN(V.y, V.xf);
}
static void Cmp(uint16 v) {
  if (V.m) {
    uint8 a = (uint8)V.a;
    V.c = a >= (uint8)v, ZN((uint8)(a - v), true);
  } else {
    V.c = V.a >= v, ZN((uint16)(V.a - v), false);
  }
}
static void Cpx(uint16 r, uint16 v) {
  if (V.xf)
    V.c = (uint8)r >= (uint8)v, ZN((uint8)(r - v), true);
  else
    V.c = r >= v, ZN((uint16)(r - v), false);
}
static void Adc(uint16 v) {
  if (V.m) {
    uint8 a = (uint8)V.a;
    int r = a + (uint8)v + V.c;
    V.v = (~(a ^ v) & (a ^ r) & 0x80) != 0, V.c = r > 0xff;
    V.a = (V.a & 0xff00) | (uint8)r, ZN((uint8)r, true);
  } else {
    int r = V.a + v + V.c;
    V.v = (~(V.a ^ v) & (V.a ^ r) & 0x8000) != 0, V.c = r > 0xffff;
    V.a = (uint16)r, ZN((uint16)r, false);
  }
}
static void Sbc8(uint8 v) {  // 8-bit A only (SEC : SBC #$FD)
  uint8 a = (uint8)V.a;
  int r = a + (uint8)~v + V.c;
  V.v = ((a ^ (uint8)~v) & 0x80) == 0 && ((a ^ r) & 0x80) != 0, V.c = r > 0xff;
  V.a = (V.a & 0xff00) | (uint8)r, ZN((uint8)r, true);
}
static void AslA(void) {
  if (V.m) {
    uint8 a = (uint8)V.a;
    V.c = a >> 7, a <<= 1, V.a = (V.a & 0xff00) | a, ZN(a, true);
  } else {
    V.c = V.a >> 15, V.a <<= 1, ZN(V.a, false);
  }
}
static void AndA(uint16 v) {
  if (V.m) V.a &= 0xff00 | v, ZN((uint8)V.a, true);
  else V.a &= v, ZN(V.a, false);
}
static void OraA(uint16 v) {
  if (V.m) V.a |= (uint8)v, ZN((uint8)V.a, true);
  else V.a |= v, ZN(V.a, false);
}
static void IncM(uint32 a) {  // INC/DEC on memory, width m
  uint16 v = RdM(a) + 1;
  WrM(a, v), ZN(v, V.m);
}
static void DecM(uint32 a) {
  uint16 v = RdM(a) - 1;
  WrM(a, v), ZN(v, V.m);
}
static void Inx(void) { V.x = V.xf ? (uint8)(V.x + 1) : V.x + 1, ZN(V.x, V.xf); }
static void Iny(void) { V.y = V.xf ? (uint8)(V.y + 1) : V.y + 1, ZN(V.y, V.xf); }
static void Dey(void) { V.y = V.xf ? (uint8)(V.y - 1) : V.y - 1, ZN(V.y, V.xf); }
static void Tax(void) { V.x = V.xf ? (uint8)V.a : V.a, ZN(V.x, V.xf); }
static void Tay(void) { V.y = V.xf ? (uint8)V.a : V.a, ZN(V.y, V.xf); }
static void Txa(void) { Lda(V.x); }
static void Tya(void) { Lda(V.y); }
static void Tyx(void) { V.x = V.y, ZN(V.x, V.xf); }
static void Txy(void) { V.y = V.x, ZN(V.y, V.xf); }
static void Xba(void) { V.a = (uint16)(V.a << 8 | V.a >> 8), ZN((uint8)V.a, true); }
static void Rep(uint8 f) {
  if (f & 0x20) V.m = false;
  if (f & 0x10) V.xf = false;
  if (f & 0x01) V.c = false;
}
static void Sep(uint8 f) {
  if (f & 0x20) V.m = true;
  if (f & 0x10) V.xf = true, V.x &= 0xff, V.y &= 0xff;
}
static uint32 Long3(uint32 dp) {  // [dp]: the 24-bit pointer at dp
  return g_ram[dp] | g_ram[dp + 1] << 8 | g_ram[dp + 2] << 16;
}

static void Sync(void) {
  if (!s_c_sync) {
    RtlApuBeginSync();
    s_c_sync = true;
  }
}

// The APU until cond (the 65816 waiting in a loop reading a port).
static bool RunUntilPort(int port, uint8 v, bool equal) {
  Apu *apu = g_snes->apu;
  for (uint32 n = 0; n < 2000000; n += 8) {
    if ((apu->outPorts[port] == v) == equal)
      return true;
    ApuRun(8);
  }
  return false;
}

// JSL to an upload routine at `at` (the JSL's address) in C. After the SPC700's echo the
// 65816 spends at least ~14 APU cycles before it touches a port again, by then the
// receiver has cleared the input ports ("mov $f1,#$31"); so here too.
static bool CallUpload(bool dynamic, uint16 at) {
  Sync();
  Push(s_main.bank >> 16);
  Push16(at + 3);
  uint16 s = V.s, a, y;
  if (!Upload(dynamic, s, VP(), &a, &y))
    return false;
  V.a = a, V.x = 0, V.y = V.xf ? (uint8)y : y;
  V.s = s + 3;
  WaitPortsCleared();
  return true;
}

static uint32 Backup(void) {
  return s_main.backup_long ? s_main.val[P_BACKUP] : Abs((uint16)s_main.val[P_BACKUP]);
}

// SkipPowStar (1.0.8+): C set if the current song is a level end one.
static void SkipPowStar(uint16 at_jsr) {
  Push16(at_jsr + 2);
  Lda(Rd(0x7FB000));
  for (int i = 0; i < s_main.n_skip; i++) {
    Cmp(s_main.skip[i]);
    if (V.z) goto ret;
  }
  V.c = false;
ret:
  V.s += 2;
}

static void HandleSpecialSongs(void) {
  AmkMain *m = &s_main;
  Push16(m->at_jsr_special + 2);
  Lda(Rd(Abs(0x0100)));
  Cmp(m->val[P_TMODE]);
  if (V.z) goto zero;
  Lda(Rd(Abs(0x1DFB)));
  for (int i = 0; i < m->n_sp; i++) {
    Cmp(m->sp_val[i]);
    if (V.z) {
      if (m->sp_zero[i]) goto zero;
      goto ret;
    }
  }
  if (m->powstar) {
    Lda(Rd(Abs(0x14AD)));
    OraA(Rd(Abs(0x14AE)));
    OraA(Rd(Abs(0x190C)));
    if (!V.z) goto pow;
    Lda(Rd(Abs(0x1490)));
    Cmp(0x1E);
    if (V.c) goto star;
    if (V.z) goto restore;
  }
  goto ret;
zero:
  for (int i = 0; i < m->n_stz; i++)
    Wr(Abs(m->stz[i]), 0);
  goto ret;
pow:
  if (!m->special_new) {
    Lda(Rd(Abs(0x1490)));
    if (!V.z) goto star;
    if (!m->pow_nop) {
      Lda(m->val[P_PSW]);
      Wr(Abs(0x1DFB), (uint8)V.a);
    }
    goto ret;
  }
  Lda(Rd(Abs(0x1493)));
  OraA(Rd(Abs(0x1434)));
  OraA(Rd(Abs(0x14AB)));
  if (!V.z) goto ret;
  SkipPowStar(m->at_jsr_skip_pow);
  if (V.c) goto ret;
  Lda(Rd(Abs(0x1490)));
  Cmp(0x1E);
  if (V.c) goto star;
  Lda(Rd(Abs(0x1DFB)));
  Cmp(m->val[P_PSW]);
  if (V.z) goto ret;
  Lda(Rd(0x7FB000));
  Cmp(m->val[P_PSW]);
  if (V.z) {
    Wr(Abs(0x1DFB), 0);
    goto ret;
  }
  Lda(m->val[P_PSW]);
  Wr(Abs(0x1DFB), (uint8)V.a);
  goto ret;
star:
  if (!m->special_new) {
    Lda(m->val[P_STAR]);
    Wr(Abs(0x1DFB), (uint8)V.a);
    goto ret;
  }
  SkipPowStar(m->at_jsr_skip_star);
  if (V.c) goto ret;
  Lda(Rd(Abs(0x1DFB)));
  Cmp(m->val[P_STAR]);
  if (V.z) goto ret;
  Lda(Rd(0x7FB000));
  Cmp(m->val[P_STAR]);
  if (V.z) {
    Wr(Abs(0x1DFB), 0);
    goto ret;
  }
  Lda(m->val[P_STAR]);
  Wr(Abs(0x1DFB), (uint8)V.a);
  goto ret;
restore:
  Lda(Rd(Backup()));
  Wr(Abs(0x1DFB), (uint8)V.a);
ret:
  V.s += 2;  // RTS
}

// The sample upload loop and the SRCN table (from "samples:" on). False: the SPC700
// didn't take an upload.
static bool UploadSamples(void) {
  AmkMain *m = &s_main;
  Rep(0x20);
  Ldy(2);
  Lda(RdW(Long3(0)));
  WrM(0x09, V.a);
  Lda(RdW(Long3(0) + V.y));
  V.c = false;
  Adc(RdW(0x09));
  Xba(), Xba();
  if (!V.z) {
    V.c = false;
    Adc(0x0100);
    AndA(0xFF00);
  }
  WrM(0x09, V.a);
  Sep(0x20);
  Lda(m->val[P_SGP0]), Wr(0x0D, (uint8)V.a);
  Lda(m->val[P_SGP1]), Wr(0x0E, (uint8)V.a);
  Lda(m->val[P_SGP2]), Wr(0x0F, (uint8)V.a);
  Lda(Rd(Abs(0x1DFB)));
  Rep(0x30);
  AndA(0x00FF);
  AslA();
  Tay();
  Lda(RdW(Long3(0x0D) + V.y));
  WrM(0x0D, V.a);
  Sep(0x30);
  Lda(Rd(Long3(0x0D)));
  Wr(0x7FB009, (uint8)V.a);
  uint32 srcn = m->val[P_SRCN];
  if (!m->new_loop) {
    Wr(0x0B, (uint8)V.a);
    Wr(0x0C, 0);
    Rep(0x20);
    AndA(0x00FF);
    AslA(), AslA();
    V.c = false;
    Adc(RdW(0x09));
    WrM(0x07, V.a);
    Rep(0x30);
    Ldx(0), Ldy(0);
    DecM(0x0D);
    for (;;) {
      Cpx(V.x, RdW(0x0B));
      if (V.z) break;
      Push16(V.x);  // PHX
      Txa(), AslA(), AslA(), Tax(), Tay(), Iny(), Iny();
      Lda(RdW(0x07));
      WrM(srcn + V.x, V.a);
      IncM(0x0D), IncM(0x0D);
      Lda(RdW(Long3(0x0D)));
      WrM(0x00, V.a);
      AslA(), Tax();
      Lda(RdW(Abs((uint16)(m->val[P_LPTRS] + V.x))));
      V.c = false;
      Adc(RdW(0x07));
      Tyx();
      WrM(srcn + V.x, V.a);
      goto upload_old;
    next_old:
      V.s += 2, V.x = RdW(V.s - 1);  // PLX
      ZN(V.x, false);
      Inx();
    }
  } else {
    Rep(0x20);
    AndA(0x00FF);
    AslA();
    WrM(0x0B, V.a);
    AslA();
    V.c = false;
    Adc(RdW(0x09));
    WrM(0x07, V.a);
    Rep(0x30);
    Ldx(0), Ldy(0);
    IncM(0x0D);
    for (;;) {
      Cpx(V.y, RdW(0x0B));
      if (V.z) break;
      Push16(V.y);  // PHY
      Tya(), AslA(), Tax();
      Lda(RdW(Long3(0x0D) + V.y));
      WrM(0x00, V.a);
      for (;;) {  // duplicate?
        Dey(), Dey();
        if (V.n) break;
        Cmp(RdW(Long3(0x0D) + V.y));
        if (!V.z) continue;
        WrX(0x00, V.x);
        Tya(), AslA(), Tax(), Tay();
        Lda(RdW(srcn + V.x));
        Ldx(RdW(0x00));
        WrM(srcn + V.x, V.a);
        Tyx();
        Lda(RdW(srcn + 2 + V.x));
        Ldx(RdW(0x00));
        WrM(srcn + 2 + V.x, V.a);
        goto next_new;
      }
      Txy(), AslA(), Tax();
      Lda(RdW(Abs((uint16)(m->val[P_LPTRS] + V.x))));
      V.c = false;
      Adc(RdW(0x07));
      Tyx();
      WrM(srcn + 2 + V.x, V.a);
      Lda(RdW(0x07));
      WrM(srcn + V.x, V.a);
      goto upload_new;
    next_new:
      V.s += 2, V.y = RdW(V.s - 1);  // PLY
      ZN(V.y, false);
      Iny(), Iny();
    }
  }
  goto nomore;
upload_old:
upload_new:
  // The sample: its pointer (SamplePtrs), its length first, then the data.
  Lda(RdW(0x00));
  AslA();
  V.c = false;
  Adc(RdW(0x00));
  Tax();
  Lda(RdW(Abs((uint16)(m->val[P_SPTRS] + V.x))));
  WrM(0x00, V.a);
  Inx(), Inx();
  Sep(0x20);
  Lda(Rd(Abs((uint16)(m->val[P_SPTRS] + V.x))));
  Wr(0x02, (uint8)V.a);
  Rep(0x20);
  Lda(m->val[P_EXPRET]);
  WrM(0x03, V.a);
  Lda(RdW(Long3(0x00)));
  WrM(0x05, V.a);
  if (!V.z) {
    IncM(0x00), IncM(0x00);
    Sep(0x30);
    if (!CallUpload(true, m->at_jsl_sample))
      return false;
  }
  Rep(0x30);
  Lda(RdW(0x07));
  V.c = false;
  Adc(RdW(0x05));
  WrM(0x07, V.a);
  if (m->new_loop)
    goto next_new;
  goto next_old;
nomore:
  Lda(RdW(0x09));
  WrM(0x07, V.a);
  Lda(RdW(0x0B));
  AslA();
  if (!m->new_loop)
    AslA();
  WrM(0x05, V.a);
  if (m->srcn_ret_set)
    Lda(m->val[P_SRCNRET]), WrM(0x03, V.a);
  Lda(srcn & 0xffff);
  WrM(0x00, V.a);
  Sep(0x20);
  Lda(srcn >> 16);
  Wr(0x02, (uint8)V.a);
  return CallUpload(true, m->at_jsl_srcn);
}

// A song change: the song (and its samples) uploaded. Returns true at SPCNormal (the
// caller goes on there), false at SkipSPCNormal; *bad: the SPC700 didn't take it.
static bool ChangeSong(bool *bad) {
  AmkMain *m = &s_main;
  Lda(0xFF);
  Wr(Abs(0x2141), 0xFF);
  if (m->wai) {
    Lda(Rd(Abs(0x0100)));
    Cmp(0x0E);  // WAI on the overworld: no interrupts here
  }
  V.i = true;  // SEI
  Wr(Abs(0x4200), 0);
  Rep(0x30);
  Lda(RdM(Abs(0x1DFB)));
  AndA(0x00FF);
  WrM(0x00, V.a);
  AslA();
  V.c = false;
  Adc(RdW(0x00));
  Tax();
  Sep(0x20);
  for (int i = 0; i < 3; i++) {
    if (i) Inx();
    Lda(Rd(Abs((uint16)(m->val[P_MPTRS] + V.x))));
    Wr(i, (uint8)V.a);
  }
  Rep(0x10);
  Ldx(m->val[P_DEFRET]);
  Lda(Rd(0x7FB001));
  if (V.z)
    Ldx(m->val[P_EXPRET]);
  WrX(0x03, V.x);
  Sep(0x10);
  if (!CallUpload(false, m->at_jsl_song))
    goto bad;
  Lda(Rd(0x7FB001));
  if (!V.z) {
    if (m->noupload_wait == 2 && !RunUntilPort(1, 0, true))
      goto bad;
    return true;  // JMP SPCNormal
  }
  if (!UploadSamples())
    goto bad;
  if (!m->dir_upload) {
    // The DIR page to the SPC700's own routine (at the SRCN upload's return address).
    Rep(0x20);
    Lda(m->val[P_DEFRET]);
    WrM(Abs(0x2142), V.a);
    Sep(0x20);
    Lda(Rd(0x08));
    Wr(Abs(0x2141), (uint8)V.a);
    Lda(0xCC);
    Wr(Abs(0x2140), 0xCC);
    Lda(Rd(0x08));
    if (!RunUntilPort(1, (uint8)V.a, true))
      goto bad;
    Cmp(Rd(Abs(0x2141)));
    return false;  // JMP SkipSPCNormal
  }
  // DIR as a 2-byte upload to $00F2 (DSPADDR $5D, the page).
  Lda(Rd(0x08));
  Wr(0x0C, (uint8)V.a);
  Lda(0x5D);
  Wr(0x0B, 0x5D);
  Wr(0x02, 0);
  Rep(0x20);
  Lda(0x0000);  // TDC (D = 0)
  V.c = false;
  Adc(0x000B);
  WrM(0x00, V.a);
  Lda(0x0002), WrM(0x05, V.a);
  Lda(0x00F2), WrM(0x07, V.a);
  Lda(m->val[P_DEFRET]), WrM(0x03, V.a);
  if (!CallUpload(true, m->at_jsl_dir))
    goto bad;
  Sep(0x20);
  if (m->dir_wait == 2) {
    if (!RunUntilPort(1, 0, true))
      goto bad;
    Lda(Rd(Abs(0x2141)));
  }
  return false;  // JMP SkipSPCNormal
bad:
  *bad = true;
  return false;
}

// One frame of MainLabel. False: the SPC700 didn't take an upload (music off).
static bool MainC(void) {
  AmkMain *m = &s_main;
  Snes *snes = g_snes;
  Cpu *cpu = snes->cpu;
  uint8 k = m->bank >> 16;
  bool bad = false;
  V.a = cpu->a, V.x = cpu->x, V.y = cpu->y;
  V.n = cpu->n, V.v = cpu->v, V.z = cpu->z, V.c = cpu->c;
  V.m = V.xf = V.i = true, V.d = false;
  V.s = 0x1ff, V.db = 0;
  s_c_sync = false;
  uint8 saved_version = snes->runningWhichVersion;
  snes->runningWhichVersion = 1;  // RtlApuWrite: the emulated game's port writes
  snes->apuCatchupCycles = 0;
  g_apu_catchup_by_cpu = true;

  Wr(0x10, 0);
  Push(VP());          // PHP
  Push(V.db);          // PHB
  Push(k), V.s++;      // PHK : PLB
  V.db = k, ZN(k, true);
  if (m->quickie) {
    Lda(Rd(0x7FB00A));
    if (!V.z && !V.n)
      Lda(Rd(Abs(0x1DFB))), Wr(0x7FB00A, (uint8)V.a);
  }
  if (m->trick) {
    Lda(Rd(m->val[P_TRICK]));
    if (!V.z) {
      Lda(Rd(0x7FB000));
      Wr(Abs(0x2142), (uint8)V.a);
      Lda(0);
      Wr(m->val[P_TRICK], 0);
    }
  }
  HandleSpecialSongs();
  Rep(0x20);
  Lda(RdW(Abs(0x2140))), WrM(0x7FB004, V.a);
  Lda(RdW(Abs(0x2142))), WrM(0x7FB006, V.a);
  Sep(0x20);
  Lda(Rd(Abs(0x1DFA))), Wr(Abs(0x2141), (uint8)V.a);
  Lda(Rd(Abs(0x1DF9))), Wr(Abs(0x2140), (uint8)V.a);
  Lda(Rd(Abs(0x1DFC))), Wr(Abs(0x2143), (uint8)V.a);
  Wr(Abs(0x1DF9), 0), Wr(Abs(0x1DFA), 0), Wr(Abs(0x1DFC), 0);
  Lda(Rd(Abs(0x1DFB)));
  if (V.z) {  // NoMusic
    Lda(0);
    Wr(0x7FB001, 0);
    goto end;
  }
  Cmp(Rd(0x7FB000));
  if (V.z && !(m->restart_check && (Cmp(m->val[P_G1]), !V.c)) && !(m->quickie && (Lda(Rd(0x7FB00A)), !V.z)))
    goto end;
  // ChangeMusic
  Lda(Rd(Abs(0x187A)));
  if (!V.z) Lda(0xFF);
  V.c = true;
  Sbc8(0xFD);
  Wr(Abs(0x1DFA), (uint8)V.a);
  Lda(Rd(0x7FB000));
  {
    bool level_end = false;
    for (int i = 0; i < m->n_cur; i++) {
      Cmp(m->cur[i]);
      if (V.z) {
        level_end = true;
        break;
      }
    }
    if (level_end) {
      Lda(Rd(Abs(0x1DFB)));
      bool okay = false;
      for (int i = 0; i < m->n_new && !okay; i++)
        Cmp(m->new_[i]), okay = V.z;
      if (!okay) {
        Lda(Rd(Abs(0x0100)));
        Cmp(m->val[P_LMODE]);
        if (V.c) {
          if (m->lvl_stz)
            Wr(Abs(0x1DFB), 0);
          goto end;
        }
      }
    }
  }
  // Okay
  Lda(Rd(Abs(0x1DFB)));
  Cmp(m->val[P_G1]);
  if (!V.c) {  // PlayDirect: a global song
    if (m->quickie) {
      Lda(Rd(0x7FB00A));
      if (!V.z) {
        Cmp(Rd(Abs(0x1DFB)));
        if (V.z && (Cmp(Rd(0x7FB000)), V.z)) {  // back to the level's song: no upload
          Lda(0x80);
          Wr(0x7FB00A, 0x80);
          Lda(Rd(Abs(0x0DDA)));
          Wr(Abs(0x2142), (uint8)V.a);
          goto end;
        }
        Lda(0);
        Wr(0x7FB00A, 0);
      }
      Lda(Rd(Abs(0x1DFB)));
    }
    if (m->pd_trick) {
      Cmp(Rd(0x7FB000));
      if (V.z) {
        Lda(1);
        Wr(m->val[P_TRICK], 1);
        Lda(m->val[P_TRICKER]);
        Wr(Abs(0x2142), (uint8)V.a);
        goto end;
      }
    }
    Wr(Abs(0x2142), (uint8)V.a);
    Wr(0x7FB000, (uint8)V.a);
    goto end;
  }
  Cmp(0xFF);
  if (V.z)
    goto fade;
  if (m->reload) {
    if (!m->reload_any)
      Lda(Rd(0x7FB000)), Cmp(m->val[P_PSW]);
    if (m->reload_any || V.z || (Cmp(m->val[P_STAR]), V.z)) {
      Lda(Rd(Abs(0x0100)));
      Cmp(m->val[P_RMODE]);
      if (V.c) {
        Lda(Rd(Abs(0x1DFB)));
        if (!m->reload_cmp || (Cmp(Rd(Abs(0x0DDA))), V.z)) {
          Wr(0x7FB000, (uint8)V.a);
          Wr(Backup(), (uint8)V.a);
          goto spcnormal;
        }
      }
    }
  }
  Lda(Rd(Abs(0x1DFB)));
  Wr(0x7FB000, (uint8)V.a);
  Wr(Backup(), (uint8)V.a);
  if (m->backup2)
    Wr(m->backup2 == 2 ? m->val[P_BACKUP2] : Abs((uint16)m->val[P_BACKUP2]), (uint8)V.a);
  Lda(Rd(Abs(0x1DFB)));
  Cmp(m->val[P_SONGS]);
  if (V.c) {
    Lda(0xFF);
    goto fade;
  }
  if (ChangeSong(&bad))
    goto spcnormal;
  if (bad)
    goto out;
  goto skipspc;
fade:
  Wr(Abs(0x2142), (uint8)V.a);
  goto end;
spcnormal:
  Sep(0x30);
  Lda(0);
  Wr(0x7FB001, 0);
skipspc:
  Lda(m->val[P_G1]);
  Wr(Abs(0x2142), (uint8)V.a);
  Lda(0x81);
  Wr(Abs(0x4200), 0x81);
end:
  if (m->restart_check)
    Wr(Abs(0x1DFB), 0);
out:
  if (s_c_sync)
    RtlApuEndSync();
  g_apu_catchup_by_cpu = false;
  snes->runningWhichVersion = saved_version;
  return !bad;
}

bool AmkC_MainReady(void) {
  return s_main.ok && s_upload_c;
}

bool AmkC_MainLoop(void) {
  return MainC();
}

void AmkC_Init(void) {
  s_upload_c = false;
  s_main.ok = false;
  const char *off = getenv("SMW_AMK_EMULATED");  // PC tools: the same build, all emulated
  if (g_amk_c_off || (off && *off == '1'))
    return;
  for (int i = 0; i < (int)sizeof(kUploadRoutines); i++)
    if (RomByteC(0x8079 + i) != kUploadRoutines[i])
      return;
  s_upload_c = true;
  ParseMain(&s_main);
  printf("AddmusicK: %s in C.\n", s_main.ok ? "its main loop routine and uploads" : "its uploads");
}

// ---------------------------------------------------------------------------------------
// The check (AMK_CHECK): each routine run twice from the same state, the C way and the
// emulated way; the game's RAM, the ports and the SPC700 snapshots must be the same.
#ifdef AMK_CHECK
typedef struct AmkState {
  uint8 wram[0x20000];
  Apu apu;
  Spc spc;
  Dsp dsp;
  Cpu cpu;
  Snes snes;
  uint8 queue[128];
} AmkState;
void RtlApuQueueState(uint8 *buf, bool restore);  // common_rtl.c (AMK_CHECK)

static void SaveState(AmkState *st) {
  Snes *snes = g_snes;
  memcpy(st->wram, g_ram, sizeof(st->wram));
  st->apu = *snes->apu, st->spc = *snes->apu->spc, st->dsp = *snes->apu->dsp;
  st->cpu = *snes->cpu, st->snes = *snes;
  RtlApuQueueState(st->queue, false);
}

static void LoadState(const AmkState *st) {
  Snes *snes = g_snes;
  memcpy(g_ram, st->wram, sizeof(st->wram));
  *snes->apu = st->apu, *snes->apu->spc = st->spc, *snes->apu->dsp = st->dsp;
  *snes->cpu = st->cpu, *snes = st->snes;
#ifdef SPC_DECODE_CACHE
  spc_dcFlush();  // (ARAM replaced)
#endif
  RtlApuQueueState((uint8 *)st->queue, true);
}

static AmkState *s_st0, *s_stc;
static AmkSpcSnap *s_snaps_c;
static int s_check_runs, s_check_bad, s_check_uploads;
static const char *s_check_what;

static void ReportDiff(const char *what, const uint8 *a, const uint8 *b, int n, int base) {
  int shown = 0, count = 0;
  printf("amk-check: %s %d: %s differs:", s_check_what, s_check_runs, what);
  for (int i = 0; i < n; i++)
    if (a[i] != b[i]) {
      count++;
      if (shown++ < 12)
        printf(" %05x c=%02x e=%02x", base + i, a[i], b[i]);
    }
  printf(" (%d bytes)\n", count);
}

static bool SnapsEqual(const AmkSpcSnap *c, const AmkSpcSnap *e, int i) {
  if (!memcmp(c, e, sizeof(*c)))
    return true;
  char what[64];
  snprintf(what, sizeof(what), "SPC700 snapshot %d (pc %04x/%04x)", i, c->pc, e->pc);
  ReportDiff(what, (const uint8 *)c, (const uint8 *)e, offsetof(AmkSpcSnap, ram), 0);
  ReportDiff("ARAM", c->ram, e->ram, 0x10000, 0);
  return false;
}

// After a run: the APU on (as the audio thread will run it) until the SPC700 has reached
// every jump target it is on its way to, so those snapshots are taken (the last upload's
// jump into the engine often comes after the routine returned).
static void FinishWatches(void) {
  for (int n = 0; n < 200000; n++) {
    bool open = false;
    for (int i = 0; i < s_nwatch; i++)
      open |= !s_watch_taken[i];
    if (!open)
      return;
    apu_cycle(g_snes->apu);
    CheckHook();
  }
}

// AMK_FUZZ=seed (tools/amk-c-check.sh): before each frame's check, random values in the
// RAM the routine decides by (song requests, the current song, the P-switch and star
// timers, the game mode...), so its rare paths run too; the game mode is put back after.
static uint32 s_fuzz;
static uint8 FuzzRand(uint32 n) {
  s_fuzz = s_fuzz * 1103515245 + 12345;
  return (uint8)((s_fuzz >> 16) % n);
}
static uint8 FuzzSong(void) {
  uint32 songs = s_main.ok && s_main.val[P_SONGS] > 1 ? s_main.val[P_SONGS] : 0x40;
  uint8 r = FuzzRand(20);
  return r == 0 ? 0xFF : r == 1 ? (uint8)(songs + FuzzRand(4)) : (uint8)(1 + FuzzRand(songs - 1));
}
static void Fuzz(void) {
  static const uint8 kModes[] = { 0x07, 0x0E, 0x0F, 0x10, 0x12, 0x13, 0x14 };
  static const uint8 kStar[] = { 0, 0, 0x1E, 0x1F, 0x50, 1 };
  // Not in the first 5 seconds (the engine starting); what can start an upload (the song
  // numbers) at most every 150 frames: the engine needs a moment after a song's start
  // before it answers the next upload request (both ways alike).
  static int last_song;
  if (s_check_runs < 300 || FuzzRand(3))
    return;
  if (s_check_runs - last_song >= 150 && FuzzRand(2)) {
    last_song = s_check_runs;
    uint8 r = FuzzRand(3);
    g_ram[0x1DFB] = r == 0 ? g_ram[0x1B000] : FuzzSong();
    if (!FuzzRand(4)) g_ram[0x1B000] = FuzzSong();
    if (!FuzzRand(4)) g_ram[0x1B001] = FuzzRand(2);
    if (!FuzzRand(4)) g_ram[0x1B008] = FuzzRand(3) ? FuzzRand(2) : FuzzSong();
    if (!FuzzRand(4)) g_ram[0x1B00A] = FuzzRand(2) ? 0 : FuzzRand(2) ? 0x80 : g_ram[0x1DFB];
    if (!FuzzRand(4)) g_ram[0x0DDA] = FuzzSong();
    if (!FuzzRand(3)) g_ram[0x1490] = kStar[FuzzRand(sizeof(kStar))];  // star, P-switch songs
    if (!FuzzRand(3)) g_ram[0x14AD] = FuzzRand(3) ? 0 : FuzzRand(255);
    if (!FuzzRand(5)) g_ram[0x14AE] = FuzzRand(2), g_ram[0x190C] = FuzzRand(2);
  }
  if (!FuzzRand(10)) g_ram[0x1493] = FuzzRand(2), g_ram[0x1434] = FuzzRand(2), g_ram[0x14AB] = FuzzRand(2);
  if (!FuzzRand(6)) g_ram[0x0100] = kModes[FuzzRand(sizeof(kModes))];
  if (!FuzzRand(8)) g_ram[0x187A] = FuzzRand(2);
  if (!FuzzRand(6)) g_ram[0x1DF9] = FuzzRand(40), g_ram[0x1DFC] = FuzzRand(40);
}

// Runs run(c) twice, c = true (the C path) and false (emulated, the reference), from the
// same state, compares them, and leaves the C path's result.
bool AmkC_Check(const char *what, bool (*run)(bool c)) {
  Snes *snes = g_snes;
  if (!s_st0) {
    s_st0 = malloc(sizeof(AmkState)), s_stc = malloc(sizeof(AmkState));
    s_snaps = malloc(sizeof(AmkSpcSnap) * kMaxSnaps), s_snaps_c = malloc(sizeof(AmkSpcSnap) * kMaxSnaps);
  }
  s_check_what = what;
  s_check_runs++;
  static int fuzz_on = -1;
  if (fuzz_on < 0) {
    const char *f = getenv("AMK_FUZZ");
    fuzz_on = f && *f;
    s_fuzz = f ? (uint32)atoi(f) : 0;
  }
  uint8 mode = g_ram[0x0100];
  if (fuzz_on && !strcmp(what, "frame"))
    Fuzz();
  SaveState(s_st0);
  // The C path first: it says where the SPC700 jumps (the watch list for both).
  s_nwatch = 0, s_nsnaps = 0, s_nrx = 0, s_record = true;
  bool ok_c = run(true);
  FinishWatches();
  s_record = false;
  int nc = s_nsnaps;
  memcpy(s_snaps_c, s_snaps, sizeof(AmkSpcSnap) * nc);
  SaveState(s_stc);
  LoadState(s_st0);
  for (int i = 0; i < s_nwatch; i++)
    s_watch_taken[i] = true;
  s_nsnaps = 0, s_record = true;
  bool saved_upload = s_upload_c;
  s_upload_c = false;
  bool ok_e = run(false);
  FinishWatches();
  s_upload_c = saved_upload;
  s_record = false;
  bool ok = true;
  if (nc)
    s_check_uploads++;
  if (!ok_c && !ok_e) {  // the SPC700 doesn't answer either way (the hack's own crash): music off
    printf("amk-check: %s %d: no answer from the SPC700, C and emulated alike\n", what, s_check_runs);
    LoadState(s_stc);
    g_ram[0x0100] = mode;
    return false;
  }
  if (ok_c != ok_e) {
    printf("amk-check: %s %d: C %s, emulated %s\n", what, s_check_runs, ok_c ? "done" : "failed",
           ok_e ? "done" : "failed");
    ok = false;
  }
  if (nc != s_nsnaps) {
    printf("amk-check: %s %d: %d SPC700 snapshots in C, %d emulated\n", what, s_check_runs, nc, s_nsnaps);
    ok = false;
  }
  for (int i = 0; i < nc && i < s_nsnaps; i++)
    ok &= SnapsEqual(&s_snaps_c[i], &s_snaps[i], i);
  if (memcmp(s_stc->wram, g_ram, sizeof(s_stc->wram))) {
    ReportDiff("WRAM", s_stc->wram, g_ram, 0x20000, 0);
    ok = false;
  }
  uint8 q[128];
  RtlApuQueueState(q, false);
  if (memcmp(q, s_stc->queue, 4) || memcmp(s_stc->apu.inPorts, snes->apu->inPorts, 4)) {
    printf("amk-check: %s %d: ports differ: queued %02x %02x %02x %02x / %02x %02x %02x %02x, "
           "APU in %02x %02x %02x %02x / %02x %02x %02x %02x\n", what, s_check_runs,
           s_stc->queue[0], s_stc->queue[1], s_stc->queue[2], s_stc->queue[3], q[0], q[1], q[2], q[3],
           s_stc->apu.inPorts[0], s_stc->apu.inPorts[1], s_stc->apu.inPorts[2], s_stc->apu.inPorts[3],
           snes->apu->inPorts[0], snes->apu->inPorts[1], snes->apu->inPorts[2], snes->apu->inPorts[3]);
    ok = false;
  }
  if (s_stc->snes.nmiEnabled != snes->nmiEnabled || s_stc->snes.autoJoyRead != snes->autoJoyRead ||
      s_stc->snes.hIrqEnabled != snes->hIrqEnabled || s_stc->snes.vIrqEnabled != snes->vIrqEnabled) {
    printf("amk-check: %s %d: $4200 state differs\n", what, s_check_runs);
    ok = false;
  }
  if (!ok)
    s_check_bad++;
  LoadState(s_stc);  // go on with the C path's result
  g_ram[0x0100] = mode;
  return ok_c;
}

void AmkC_CheckSummary(void) {
  printf("amk-check: %d runs, %d with an upload, %d different\n", s_check_runs, s_check_uploads, s_check_bad);
}
#endif  // AMK_CHECK

#endif  // SMW_AMK
