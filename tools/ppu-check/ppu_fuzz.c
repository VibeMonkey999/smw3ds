// Randomised comparison of the fast PPU renderer against upstream's.
//
// Fills a PPU with random registers, VRAM, CGRAM and OAM, renders a whole frame with
// both renderers and compares the pixels. Reaches combinations real gameplay rarely
// does (mode 7, windows, every color-math mode, mosaic, sprite priority rotation...).
// Linked with an unmodified src/snes/ppu.c (the reference) plus ppu_fast.c.
//
// usage: ppu_fuzz [TRIALS] [SEED]
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "snes/ppu.h"
#include "ppu_fast.h"

bool g_new_ppu = true;
uint32_t g_ppu_cgram_writes;  // normally in ppu.c when built with PPU_FAST_RENDERER

static uint64_t g_rng;
static uint32_t Rand(void) {
  g_rng ^= g_rng << 13, g_rng ^= g_rng >> 7, g_rng ^= g_rng << 17;
  return (uint32_t)(g_rng >> 16);
}

static void RandomBytes(void *p, size_t n) {
  for (size_t i = 0; i < n; i++)
    ((uint8_t *)p)[i] = Rand();
}

int main(int argc, char **argv) {
  int trials = argc > 1 ? atoi(argv[1]) : 2000;
  g_rng = argc > 2 ? strtoull(argv[2], NULL, 0) : 0x1234567887654321ull;
  static uint8_t pix_ref[256 * 4 * 240], pix_fast[256 * 4 * 240];
  Ppu *ref = ppu_init(), *fast = ppu_init();
  int failures = 0;

  for (int t = 0; t < trials; t++) {
    ppu_reset(ref);
    RandomBytes(ref, sizeof(Ppu));
    // Keep what the renderer treats as fixed configuration sane.
    ref->extraLeftCur = ref->extraRightCur = ref->extraLeftRight = 0;
    // Force the cached tables (mosaic, brightness) to be rebuilt from the registers.
    ref->lastMosaicModulo = 0xff;
    ref->lastBrightnessMult = 0xff;
    if (Rand() % 8) ref->inidisp &= 0x7f;            // mostly not force-blanked
    if (Rand() % 2) ref->bgmode = (ref->bgmode & ~7) | 1;  // SMW uses mode 1 most of the time
    if (Rand() % 2) ref->mosaic &= 0x0f;             // mosaic often off
    if (Rand() % 4 == 0) ref->window1left = 0, ref->window1right = 255;
    switch (Rand() % 4) {  // sprite density: sometimes few, sometimes many on screen
    case 0: for (int i = 0; i < 256; i += 2) ref->oam[i] = (ref->oam[i] & 0xff) | 0xf000; break;
    case 1: for (int i = 0; i < 256; i += 2) ref->oam[i] = (ref->oam[i] & 0x00ff) | (Rand() % 240) << 8; break;
    default: break;
    }
    memcpy(fast, ref, sizeof(Ppu));
    PpuBeginDrawing(ref, pix_ref, 256 * 4, 0);
    PpuBeginDrawing(fast, pix_fast, 256 * 4, 0);
    memset(pix_ref, 0x55, sizeof(pix_ref));
    memset(pix_fast, 0x55, sizeof(pix_fast));

    ppu_runLine(ref, 0);
    ppu_runLine(fast, 0);  // line 0 is shared code (mosaic table etc.)
    g_ppu_fast_capture = t & 1;  // odd trials: record the lines, then replay them
    for (int line = 1; line <= 224; line++) {
      ppu_runLine(ref, line);
      PpuFast_RunLine(fast, line);
      if (line == 100 && (Rand() & 1)) {  // mid-frame register + CGRAM change (like HDMA)
        uint8 v = Rand();
        ref->hScroll[1] += v, fast->hScroll[1] += v;
        ref->cgram[Rand() & 255] ^= v;
        g_ppu_cgram_writes++;  // as if written through the CGRAM port (HDMA)
        memcpy(fast->cgram, ref->cgram, sizeof(ref->cgram));
      }
    }
    if (g_ppu_fast_capture)
      PpuFast_RenderCapturedFrame(fast);
    g_ppu_fast_capture = false;
    if (memcmp(pix_ref, pix_fast, 256 * 4 * 224) != 0) {
      int y = 0;
      while (memcmp(pix_ref + y * 1024, pix_fast + y * 1024, 1024) == 0) y++;
      int x = 0;
      while (((uint32_t *)(pix_ref + y * 1024))[x] == ((uint32_t *)(pix_fast + y * 1024))[x]) x++;
      if (failures < 10)
        printf("trial %d: first difference at line %d x %d (mode %d, cgadsub %02x, cgwsel %02x, obsel %02x)\n",
               t, y + 1, x, ref->bgmode & 7, ref->cgadsub, ref->cgwsel, ref->obsel);
      failures++;
    }
    // Both PPUs' state must also have evolved identically (e.g. rangeOver/timeOver flags).
    if (ref->rangeOver != fast->rangeOver || ref->timeOver != fast->timeOver) {
      if (failures < 10) printf("trial %d: sprite overflow flags differ\n", t);
      failures++;
    }
  }
  printf("%s: %d of %d random frames differ\n", failures ? "FAIL" : "OK", failures, trials);
  return failures != 0;
}
