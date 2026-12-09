
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <assert.h>
#include "snes.h"
#include "cpu.h"
#include "apu.h"
#include "dma.h"
#include "ppu.h"
#include "cart.h"
#include "../tracing.h"
#include "../variables.h"
#include "../common_rtl.h"

extern bool g_is_uploading_apu;
void RtlSetUploadingApu(bool uploading);

int snes_frame_counter;
static const double apuCyclesPerMaster = (32040 * 32) / (1364 * 262 * 60.0);

static uint8_t snes_readReg(Snes* snes, uint16_t adr);
static void snes_writeReg(Snes* snes, uint16_t adr, uint8_t val);

#ifdef DMA_FAST
// DMA_FAST (with SMW_UBERASM: the 3DS, the hack survey's runner): a general-purpose DMA
// ($420B: a hack's code, the C game's WriteReg) in one loop over its channels' bytes
// instead of `while (dma_cycle(dma)) {}`, which took 4 calls per byte for its timer: the
// same reads and writes in the same order (channel 0 first, each to its end), the same
// channel registers after each byte, the same end state (both timers 0: their steps are
// even, an odd one would never end there either; dmaBusy false). Reads of WRAM and LoROM
// ROM straight from the arrays (snes_read reads the same bytes; I/O through it), and a
// mode-1 transfer to $2118/$2119 with VMAIN's increment on the high byte and no remapping
// writes each pair of bytes as one VRAM word (ppu_write's two writes do exactly that).
// DMA_FAST_OFF: not built; g_dma_fast_off (smw.ini [Menu] DmaFast = off, or SMW_DMA_FAST=0
// in the environment, PC tools): the per-cycle loop (A/B checks).
bool g_dma_fast_off;
extern bool g_fail;

static const uint8_t kDmaFastOffsets[8][4] = {
  {0, 0, 0, 0}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1},
  {0, 1, 2, 3}, {0, 1, 0, 1}, {0, 0, 0, 0}, {0, 0, 1, 1}
};

// The A-bus byte at bank:adr when snes_read would only read memory there (WRAM, the
// low-RAM mirror, LoROM ROM), else -1.
static inline int snes_dmaPlainRead(Snes *snes, uint8_t bank, uint16_t adr) {
  if ((bank & 0xfe) == 0x7e)
    return snes->ram[(bank & 1) << 16 | adr];
  bool sys = bank < 0x40 || (bank >= 0x80 && bank < 0xc0);
  if (sys && adr < 0x2000)
    return snes->ram[adr];
  Cart *cart = snes->cart;
  if (cart->type == 1 && cart->rom && (adr >= 0x8000 || ((bank & 0x7f) >= 0x40 && (bank & 0x7f) < 0x70)))
    return cart->rom[(((bank & 0x7f) << 15) | (adr & 0x7fff)) & (cart->romSize - 1)];
  return -1;
}

static void snes_runDmaFast(Snes *snes) {
  Dma *dma = snes->dma;
  if (dma->dmaTimer & 1) {  // (never)
    while (dma_cycle(dma)) {}
    return;
  }
  while (dma->hdmaTimer > 0)
    dma->hdmaTimer -= 2;
  if (!dma->dmaBusy)
    return;
  Ppu *ppu = g_ppu;
  for (int i = 0; i < 8; i++) {
    DmaChannel *ch = &dma->channel[i];
    if (!ch->dmaActive)
      continue;
    do {
      if (!ch->fromB && (ch->aBank & 0x80) && !(ch->aAdr & 0x8000) && !g_fail) {
        printf("Warning! DMA from addr 0x%x\n", ch->aBank << 16 | ch->aAdr);
        g_fail = true;
      }
      if (ch->mode == 1 && !(ch->offIndex & 1) && ch->bAdr == 0x18 && !ch->fromB && !ch->fixed &&
          ch->size != 1 && ppu->vramRemapMode == 0 && ppu->vramIncrementOnHigh) {
        // a VRAM word: $2118 (no increment), then $2119 (VMAIN's increment)
        int lo = snes_dmaPlainRead(snes, ch->aBank, ch->aAdr);
        int hi = lo < 0 ? -1 : snes_dmaPlainRead(snes, ch->aBank, (uint16_t)(ch->aAdr + (ch->decrement ? -1 : 1)));
        if (hi >= 0 && !(ch->aBank & 0x80 && !((uint16_t)(ch->aAdr + (ch->decrement ? -1 : 1)) & 0x8000) && !g_fail)) {
          uint16_t vramAdr = ppu->vramPointer;
          ppu->vram[vramAdr & 0x7fff] = (uint16_t)(lo | hi << 8);
#ifdef PPU_VRAM_DIRTY
          PpuVramDirty(vramAdr);
#endif
          ppu->vramPointer += ppu->vramIncrement;
          ch->aAdr += ch->decrement ? -2 : 2;
          ch->size -= 2;  // (not 1: 0 is 0x10000 bytes)
          ch->offIndex = (ch->offIndex + 2) & 3;
          continue;
        }
      }
      uint8_t bAdr = ch->bAdr + kDmaFastOffsets[ch->mode][ch->offIndex++];
      if (ch->fromB) {
        snes_write(snes, (ch->aBank << 16) | ch->aAdr, snes_readBBus(snes, bAdr));
      } else {
        int v = snes_dmaPlainRead(snes, ch->aBank, ch->aAdr);
        snes_writeBBus(snes, bAdr, v >= 0 ? (uint8_t)v : snes_read(snes, (ch->aBank << 16) | ch->aAdr));
      }
      ch->offIndex &= 3;
      if (!ch->fixed)
        ch->aAdr += ch->decrement ? -1 : 1;
      ch->size--;
    } while (ch->size != 0);
    ch->offIndex = 0;
    ch->dmaActive = false;
  }
  dma->dmaTimer = 0;
  dma->dmaBusy = false;
}

#ifdef DMA_FAST_CHECK
// PC check builds (EXTRA_FLAGS=-DDMA_FAST_CHECK tools/hack-survey/build.sh): each DMA both
// ways from the same state, compared (WRAM, the PPU with VRAM/CGRAM/OAM and its dirty bits,
// the DMA unit); DMAs to the APU ports or from the B bus (side effects outside these) only
// the fast way. Counts printed at exit.
static uint64_t g_dfc_runs, g_dfc_bytes, g_dfc_bad, g_dfc_skipped;
static void snes_dfcPrint(void) {
  fprintf(stderr, "[dma-fast-check] %llu DMAs compared (%llu bytes), %llu differ, %llu not compared\n",
          (unsigned long long)g_dfc_runs, (unsigned long long)g_dfc_bytes, (unsigned long long)g_dfc_bad,
          (unsigned long long)g_dfc_skipped);
}
static void snes_checkDmaFast(Snes *snes) {
  static bool init;
  static uint8_t *ram_a;
  static Ppu ppu_a;
  static Dma dma_a;
  static uint32_t dirty_a[0x8000 / 8 / 32];
  if (!init)
    init = true, atexit(snes_dfcPrint), ram_a = malloc(0x20000);
  bool plain = true;
  uint32_t bytes = 0;
  for (int i = 0; i < 8; i++) {
    DmaChannel *ch = &snes->dma->channel[i];
    if (ch->dmaActive) {
      plain &= !ch->fromB && (uint8_t)(ch->bAdr + 3) < 0x40;
      bytes += ch->size ? ch->size : 0x10000;
    }
  }
  if (!plain) {
    g_dfc_skipped++;
    snes_runDmaFast(snes);
    return;
  }
  Dma dma0 = *snes->dma;
  Ppu ppu0 = *g_ppu;
  bool fail0 = g_fail;
#ifdef PPU_VRAM_DIRTY
  uint32_t dirty0[0x8000 / 8 / 32];
  memcpy(dirty0, g_ppu_vram_dirty, sizeof(dirty0));
#endif
  memcpy(ram_a, snes->ram, 0x20000);
  while (dma_cycle(snes->dma)) {}  // the per-cycle loop: result A
  bool fail_a = g_fail;
  dma_a = *snes->dma, ppu_a = *g_ppu;
#ifdef PPU_VRAM_DIRTY
  memcpy(dirty_a, g_ppu_vram_dirty, sizeof(dirty_a));
  memcpy(g_ppu_vram_dirty, dirty0, sizeof(dirty0));
#endif
  uint8_t *t = ram_a;  // (A's RAM kept, the state before back)
  ram_a = malloc(0x20000);
  memcpy(ram_a, snes->ram, 0x20000);
  memcpy(snes->ram, t, 0x20000);
  free(t);
  *snes->dma = dma0, *g_ppu = ppu0, g_fail = fail0;
  snes_runDmaFast(snes);  // result B
  bool same = g_fail == fail_a && !memcmp(&dma_a, snes->dma, sizeof(Dma)) && !memcmp(&ppu_a, g_ppu, sizeof(Ppu)) &&
              !memcmp(ram_a, snes->ram, 0x20000);
#ifdef PPU_VRAM_DIRTY
  same &= !memcmp(dirty_a, g_ppu_vram_dirty, sizeof(dirty_a));
#endif
  g_dfc_runs++, g_dfc_bytes += bytes;
  if (!same && g_dfc_bad++ < 20)
    fprintf(stderr, "[dma-fast-check] DMA %llu differs\n", (unsigned long long)g_dfc_runs);
}
#endif
#endif

Snes* snes_init(uint8_t *ram) {
  Snes* snes = malloc(sizeof(Snes));
  snes->ram = ram;
  snes->debug_cycles = false;
  snes->debug_apu_cycles = false;
  snes->runningWhichVersion = 0;
#ifdef DMA_FAST
  const char *dma_env = getenv("SMW_DMA_FAST");  // PC tools: SMW_DMA_FAST=0, the per-cycle loop (A/B)
  if (dma_env && *dma_env == '0')
    g_dma_fast_off = true;
#endif

  snes->cpu = cpu_init(snes, 0);
  snes->apu = apu_init();
  snes->dma = dma_init(snes);
  snes->ppu = ppu_init();
  snes->cart = cart_init(snes);
  snes->input1_currentState = 0;
  snes->input2_currentState = 0;
  return snes;
}

void snes_free(Snes* snes) {
  cpu_free(snes->cpu);
  apu_free(snes->apu);
  dma_free(snes->dma);
  ppu_free(snes->ppu);
  cart_free(snes->cart);
  free(snes);
}

void snes_saveload(Snes *snes, SaveLoadInfo *sli) {
  cpu_saveload(snes->cpu, sli);
  apu_saveload(snes->apu, sli);
  dma_saveload(snes->dma, sli);
  ppu_saveload(snes->ppu, sli);
  cart_saveload(snes->cart, sli);

  sli->func(sli, &snes->hPos, offsetof(Snes, openBus) + 1 - offsetof(Snes, hPos));
  sli->func(sli, snes->ram, 0x20000);
  sli->func(sli, &snes->ramAdr, 4);

  snes->runningWhichVersion = 0;
  snes->cpu->e = 0;
}

void snes_reset(Snes* snes, bool hard) {
  cart_reset(snes->cart); // reset cart first, because resetting cpu will read from it (reset vector)
  cpu_reset(snes->cpu);
  apu_reset(snes->apu);
  dma_reset(snes->dma);
  ppu_reset(snes->ppu);
  if (hard)
    memset(snes->ram, 0, 0x20000);
  snes->ramAdr = 0;
  snes->hPos = 0;
  snes->vPos = 0;
  snes->frames = 0;
  snes->cpuCyclesLeft = 52; // 5 reads (8) + 2 IntOp (6)
  snes->cpuMemOps = 0;
  snes->apuCatchupCycles = 0.0;
  snes->hIrqEnabled = false;
  snes->vIrqEnabled = false;
  snes->nmiEnabled = false;
  snes->hTimer = 0x1ff;
  snes->vTimer = 0x1ff;
  snes->inNmi = false;
  snes->inIrq = false;
  snes->inVblank = false;
  memset(snes->portAutoReadX, 0, sizeof(snes->portAutoReadX));
  snes->autoJoyRead = false;
  snes->autoJoyTimer = 0;
  snes->ppuLatch = false;
  snes->multiplyA = 0xff;
  snes->multiplyResult = 0xfe01;
  snes->divideA = 0xffff;
  snes->divideResult = 0x101;
  snes->fastMem = false;
  snes->openBus = 0;
}

void snes_handle_pos_stuff(Snes *snes) {
  // check for h/v timer irq's
  if (snes->vIrqEnabled && snes->hIrqEnabled) {
    if (snes->vPos == (snes->vTimer + 1) && snes->hPos == (4 * snes->hTimer)) {
      snes->inIrq = true;
      snes->cpu->irqWanted = true; // request IRQ on CPU
    }
  } else if (snes->vIrqEnabled && !snes->hIrqEnabled) {
    if (snes->vPos == (snes->vTimer + 1) && snes->hPos == 1024) {
      snes->inIrq = true;
      snes->cpu->irqWanted = true; // request IRQ on CPU
    }
  } else if (!snes->vIrqEnabled && snes->hIrqEnabled) {
    if (snes->hPos == (4 * snes->hTimer)) {
      snes->inIrq = true;
      snes->cpu->irqWanted = true; // request IRQ on CPU
    }
  }

  if (snes->hPos == 0) {
    // end of hblank, do most vPos-tests
    bool startingVblank = false;
    if (snes->vPos == 0) {
      // end of vblank
      snes->inVblank = false;
      snes->inNmi = false;
      dma_initHdma(snes->dma);
    } else if (snes->vPos == 225) {
      // ask the ppu if we start vblank now or at vPos 240 (overscan)
      startingVblank = !ppu_checkOverscan(g_ppu);
    } else if (snes->vPos == 240) {
      // if we are not yet in vblank, we had an overscan frame, set startingVblank
      if (!snes->inVblank) startingVblank = true;
    }
    if (startingVblank) {
      // if we are starting vblank
      ppu_handleVblank(g_ppu);
      snes->inVblank = true;
      snes->inNmi = true;
      if (snes->nmiEnabled) {
        //snes->cpu->nmiWanted = true; // request NMI on CPU
      }
      if (snes->autoJoyRead) {
        // TODO: this starts a little after start of vblank
        snes->autoJoyTimer = 0;
      }
    }
  } else if (snes->hPos == 512) {
    // render the line halfway of the screen for better compatibility
    if (!snes->inVblank && !snes->disableRender) {
      ppu_runLine(g_ppu, snes->vPos);
    }
  } else if (snes->hPos == 1024) {
    // start of hblank
    if (!snes->inVblank)
      dma_doHdma(snes->dma);
  }
  // handle autoJoyRead-timer
  //if (snes->autoJoyTimer > 0) snes->autoJoyTimer -= 2;
  // increment position
  // TODO: exact frame timing (line 240 on odd frame is 4 cycles shorter,
  //   even frames in interlace is 1 extra line)
  snes->hPos += 2;
  if (snes->hPos == 1364) {
    snes->hPos = 0;
    snes->vPos++;
    if (snes->vPos == 262) {
      snes->vPos = 0;
      snes->frames++;
//      snes_catchupApu(snes); // catch up the apu at the end of the frame
    }
  }
}

#define IS_ADR(x) (x == 0xfffff)

void snes_runCpu(Snes *snes) {
  uint32_t pc = snes->cpu->k << 16 | snes->cpu->pc;

  if (snes->debug_cycles) {
    char line[80];
    getProcessorStateCpu(snes, line);
    puts(line);
    line[0] = 0;
  }
  snes->cpuMemOps = 0;
  cpu_runOpcode(snes->cpu);
}

void snes_catchupApu(Snes* snes) {
  if (snes->apuCatchupCycles > 10000)
    snes->apuCatchupCycles = 10000;

  int catchupCycles = (int) snes->apuCatchupCycles;

#if defined(SMW_AMK) && !defined(AMK_APU_REFERENCE)
  // AddmusicK hacks' song uploads (smw_amk.c): the same as the loop below, for less work.
  spc_runApuCycles(snes->apu->spc, catchupCycles);
#else
  for(int i = 0; i < catchupCycles; i++) {
    apu_cycle(snes->apu);
  }
#endif
  snes->apuCatchupCycles -= (double) catchupCycles;
}

#ifdef SMW_AMK
// smw_amk.c runs a hack's 65816 code against the real SPC700 and adds the APU cycles for
// each instruction itself, so the APU keeps the SNES's pace through tight handshakes (the
// fixed 32 cycles per port read let the SPC700 answer and move on between two polls).
bool g_apu_catchup_by_cpu;
// A hack's NMI sound code (smw_amk.c, Amk_NmiSound) outside an upload: its port reads see
// what the SPC700 on the audio thread wrote last (the C game's RtlApuReadReg does the same).
bool g_apu_live_port_reads;
#endif

#ifdef SMW_UBERASM
extern bool g_uber_running;  // smw_uberasm.c: a hack's UberASM code runs
uint8_t Uber_ApuRead(int port);  // its APU port reads and writes (an SPC700 upload)
bool Uber_ApuWrite(int port, uint8_t val);
#endif

#ifdef SMW_LM_OLD
uint32_t g_hvbjoy_reads;  // (the ROM alone, smw_cpu_infra.c: reads of $4212)
// The ROM alone: gives the SPC700 the time it's owed before a port access (smw_cpu_infra.c).
void (*g_apu_port_access)(Snes *snes);
#endif

uint8_t snes_readBBus(Snes* snes, uint8_t adr) {
#ifdef SMW_UBERASM
  // A hack's code that reads a write-only PPU register (mimdr's overworld init reads
  // $2111 with a 16-bit index) gets open bus, as on the console, instead of an assert.
  if (adr < 0x34 && g_uber_running)
    return snes->openBus;
#endif
#ifdef SMW_LM_OLD
  // Compare mode, the ROM side: the same for a hack's ROM code, and for B-bus addresses
  // nothing answers ($2184+): 7 Golden Statues' custom block code reads [$13],y, the frame
  // counters as a pointer, i.e. $00:21xx now and then (on the console open bus too).
  if ((adr < 0x34 || adr >= 0x84) && snes->runningWhichVersion == 1)
    return snes->openBus;
#endif
  if(adr < 0x40) {
    return ppu_read(g_ppu, adr);
  }
  if(adr < 0x80) {
//    assert(0);
#ifdef SMW_LM_OLD
    if (g_apu_port_access)
      g_apu_port_access(snes);
#endif
#ifdef SMW_UBERASM
    if (g_uber_running && !g_is_uploading_apu)
      return Uber_ApuRead(adr & 3);
#endif
    if (!g_is_uploading_apu)
#ifdef SMW_AMK
      return g_apu_live_port_reads ? snes->apu->outPorts[adr & 0x3] : 0;
#else
      return 0;
#endif
#ifdef SMW_AMK
    if (!g_apu_catchup_by_cpu)
#endif
    snes->apuCatchupCycles = 32;
    snes_catchupApu(snes); // catch up the apu before reading
    return snes->apu->outPorts[adr & 0x3];
  }
  if(adr == 0x80) {
    uint8_t ret = snes->ram[snes->ramAdr++];
    snes->ramAdr &= 0x1ffff;
    return ret;
  }

#ifdef SMW_UBERASM
  if (g_uber_running)
    return snes->openBus;
#endif
#ifndef SNES_EMULATE_OPEN_BUS
  assert(0);
#endif
  return snes->openBus;
}

void snes_writeBBus(Snes* snes, uint8_t adr, uint8_t val) {
  if(adr < 0x40) {
    ppu_write(g_ppu, adr, val);
    return;
  }
  if(adr < 0x80) {
#ifdef SMW_LM_OLD
    if (g_apu_port_access)
      g_apu_port_access(snes);
#endif
#ifdef SMW_UBERASM
    if (g_uber_running && !g_is_uploading_apu && Uber_ApuWrite(adr & 3, val))
      return;
#endif
    RtlApuWrite(0x2100 + adr, val);
    return;
  }
  switch(adr) {
    case 0x80: {
      snes->ram[snes->ramAdr++] = val;
      snes->ramAdr &= 0x1ffff;
      break;
    }
    case 0x81: {
      snes->ramAdr = (snes->ramAdr & 0x1ff00) | val;
      break;
    }
    case 0x82: {
      snes->ramAdr = (snes->ramAdr & 0x100ff) | (val << 8);
      break;
    }
    case 0x83: {
      snes->ramAdr = (snes->ramAdr & 0x0ffff) | ((val & 1) << 16);
      break;
    }
  }
}

static uint16_t SwapInputBits(uint16_t x) {
  uint16_t r = 0;
  for (int i = 0; i < 16; i++, x >>= 1)
    r = r * 2 + (x & 1);
  return r;
}

static uint8_t snes_readReg(Snes* snes, uint16_t adr) {
  switch(adr) {
    case 0x4210: {
      uint8_t val = 0x2; // CPU version (4 bit)
      val |= snes->inNmi << 7;

      return val | (snes->openBus & 0x70);
    }
    case 0x4211: {
      uint8_t val = snes->inIrq << 7;
      snes->inIrq = false;
      snes->cpu->irqWanted = false;
      return val | (snes->openBus & 0x7f);
    }
    case 0x4212: {
#ifdef SMW_LM_OLD
      g_hvbjoy_reads++;  // (the ROM alone, smw_cpu_infra.c: a vblank wait ends a frame)
#endif
      uint8_t val = (snes->autoJoyTimer > 0);
      val |= (snes->hPos >= 1024) << 6;
      val |= snes->inVblank << 7;
      return val | (snes->openBus & 0x3e);
    }
    case 0x4213:
      return snes->ppuLatch << 7; // IO-port
    case 0x4214:
      return snes->divideResult & 0xff;
    case 0x4215:
      return snes->divideResult >> 8;
    case 0x4216:
      return snes->multiplyResult & 0xff;
    case 0x4217:
      return snes->multiplyResult >> 8;
    case 0x4218:
      return SwapInputBits(snes->input1_currentState) & 0xff;
    case 0x4219:
      return SwapInputBits(snes->input1_currentState) >> 8;
    case 0x421a:
      return SwapInputBits(snes->input2_currentState) & 0xff;
    case 0x421b:
      return SwapInputBits(snes->input2_currentState) >> 8;
    case 0x421c:
    case 0x421e:
    case 0x421d:
    case 0x421f:
      return 0;

    default: {
      return snes->openBus;
    }
  }
}

static void snes_writeReg(Snes* snes, uint16_t adr, uint8_t val) {
  switch(adr) {
    case 0x4200: {
      snes->autoJoyRead = val & 0x1;
      if(!snes->autoJoyRead) snes->autoJoyTimer = 0;
      snes->hIrqEnabled = val & 0x10;
      snes->vIrqEnabled = val & 0x20;
      snes->nmiEnabled = val & 0x80;
      if(!snes->hIrqEnabled && !snes->vIrqEnabled) {
        snes->inIrq = false;
        snes->cpu->irqWanted = false;
      }
      // TODO: enabling nmi during vblank with inNmi still set generates nmi
      //   enabling virq (and not h) on the vPos that vTimer is at generates irq (?)
      break;
    }
    case 0x4201: {
      if(!(val & 0x80) && snes->ppuLatch) {
        // latch the ppu
        ppu_read(g_ppu, 0x37);
      }
      snes->ppuLatch = val & 0x80;
      break;
    }
    case 0x4202: {
      snes->multiplyA = val;
      break;  
    }
    case 0x4203: {
      snes->multiplyResult = snes->multiplyA * val;
      break;
    }
    case 0x4204: {
      snes->divideA = (snes->divideA & 0xff00) | val;
      break;
    }
    case 0x4205: {
      snes->divideA = (snes->divideA & 0x00ff) | (val << 8);
      break;
    }
    case 0x4206: {
      if(val == 0) {
        snes->divideResult = 0xffff;
        snes->multiplyResult = snes->divideA;
      } else {
        snes->divideResult = snes->divideA / val;
        snes->multiplyResult = snes->divideA % val;
      }
      break;
    }
    case 0x4207: {
      snes->hTimer = (snes->hTimer & 0x100) | val;
      break;
    }
    case 0x4208: {
      snes->hTimer = (snes->hTimer & 0x0ff) | ((val & 1) << 8);
      break;
    }
    case 0x4209: {
      snes->vTimer = (snes->vTimer & 0x100) | val;
      break;
    }
    case 0x420a: {
      snes->vTimer = (snes->vTimer & 0x0ff) | ((val & 1) << 8);
      break;
    }
    case 0x420b: {
      if (val == 2) {
        uint32_t t = snes->dma->channel[1].aBank << 16 | snes->dma->channel[1].aAdr;
        int data = snes_read(snes, t) | snes_read(snes, t + 1) << 8;

        if (0)printf("DMA: 0x%x -> 0x%x (ppu 0x%x), 0x%x bytes, data 0x%x\n",
               t, snes->dma->channel[1].bAdr,
               snes->ppu->vramPointer, snes->dma->channel[1].size, data);
      }
      dma_startDma(snes->dma, val, false);
#ifdef DMA_FAST
#ifdef DMA_FAST_CHECK
      if (!g_dma_fast_off) {
        snes_checkDmaFast(snes);
        break;
      }
#endif
      if (!g_dma_fast_off) {
        snes_runDmaFast(snes);
        break;
      }
#endif
      while (dma_cycle(snes->dma)) {}
      break;
    }
    case 0x420c: {
      dma_startDma(snes->dma, val, true);
      break;
    }
    case 0x420d: {
      snes->fastMem = val & 0x1;
      break;
    }
    default: {
      break;
    }
  }
}

uint8_t snes_read(Snes* snes, uint32_t adr) {
  uint8_t bank = adr >> 16;
  adr &= 0xffff;
  if(bank == 0x7e || bank == 0x7f) {
    return snes->ram[((bank & 1) << 16) | adr]; // ram
  }
  if(bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) {
    if(adr < 0x2000) {
      return snes->ram[adr]; // ram mirror
    }
    if(adr >= 0x2100 && adr < 0x2200) {
      return snes_readBBus(snes, adr & 0xff); // B-bus
    }
    if (adr == 0x4016 || adr == 0x4017) {
      // joypad read disabled
      return 0;
    }
    if(adr >= 0x4200 && adr < 0x4220 || adr >= 0x4218 && adr < 0x4220) {
      return snes_readReg(snes, adr); // internal registers
    }
    if(adr >= 0x4300 && adr < 0x4380) {
      return dma_read(snes->dma, adr); // dma registers
    }
  }
  // read from cart
  return cart_read(snes->cart, bank, adr);
}

void LogWrite(Snes *snes, uint32_t adr, uint8_t val) {
  printf("@%d: Write to 0x%x = 0x%.2x: 0x%x: r18=0x%x: r20=0x%x: a = 0x%x, x = 0x%x, y = 0x%x, c = %d\n",
         snes_frame_counter, adr, val, snes->cpu->k << 16 | snes->cpu->pc,
         snes->ram[0x12] | snes->ram[0x13] << 8, 
          snes->ram[0x14] | snes->ram[0x15] << 8,
         snes->cpu->a, snes->cpu->x, snes->cpu->y, snes->cpu->c);
}

void snes_write(Snes* snes, uint32_t adr, uint8_t val) {
  uint8_t bank = adr >> 16;
  adr &= 0xffff;
  if(bank == 0x7e || bank == 0x7f) {
    uint32_t addr = ((bank & 1) << 16) | adr; 
    snes->ram[addr] = val; // ram
    if (IS_ADR(addr)) {
      LogWrite(snes, adr, val);
    }
  }
  if(bank < 0x40 || (bank >= 0x80 && bank < 0xc0)) {
    if(adr < 0x2000) {
      snes->ram[adr] = val; // ram mirror
      if (IS_ADR(adr)) {
        LogWrite(snes, adr, val);
      }
    }
    if(adr >= 0x2100 && adr < 0x2200) {
      snes_writeBBus(snes, adr & 0xff, val); // B-bus
    }
    if(adr >= 0x4200 && adr < 0x4220) {
      snes_writeReg(snes, adr, val); // internal registers
    }
    if(adr >= 0x4300 && adr < 0x4380) {
      dma_write(snes->dma, adr, val); // dma registers
    }
  }
  // write to cart
  cart_write(snes->cart, bank, adr, val);
}


uint8_t snes_cpuRead(Snes* snes, uint32_t adr) {
  snes->cpuMemOps++;
  snes->cpuCyclesLeft += 8;
#ifdef SNES_EMULATE_OPEN_BUS
  // Like LakeSnes: the last value on the data bus, read back from unmapped addresses.
  // Only for checks (tools/glitch-check.sh): the cloud/orb glitches jump into open bus.
  return snes->openBus = snes_read(snes, adr);
#else
  return snes_read(snes, adr);
#endif
}

void snes_cpuWrite(Snes* snes, uint32_t adr, uint8_t val) {
  snes->cpuMemOps++;
  snes->cpuCyclesLeft += 8;
#ifdef SNES_EMULATE_OPEN_BUS
  snes->openBus = val;  // the value stays on the data bus (open bus)
#endif
  snes_write(snes, adr, val);
}

