// Random-state check of the DSP's DSP_FAST path (src/snes/dsp.c) against upstream's.
//
// Built by tools/amk-audio-check.sh from two copies of dsp.c in one binary: the reference
// (no DSP_FAST, its functions renamed ref_*) and the fast one. Both get the same random
// ARAM (BRR blocks, a sample directory, an echo buffer) and the same random register
// writes (key on/off, pitch, ADSR/GAIN, volumes, echo, noise, pitch modulation, FLG), then
// each sample is compared: the output, the whole DSP state and ARAM (the echo writes).
//
// usage: dsp_fuzz EPISODES [SEED]       exit 1 on the first difference
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>
#include "snes/dsp.h"

Dsp *ref_dsp_init(uint8_t *ram);
void ref_dsp_reset(Dsp *dsp);
void ref_dsp_cycle(Dsp *dsp);
void ref_dsp_write(Dsp *dsp, uint8_t adr, uint8_t val);
void ref_dsp_getSamples(Dsp *dsp, int16_t *sampleData, int samplesPerFrame);

static uint32_t g_rng;
static uint32_t Rand(void) {
  g_rng ^= g_rng << 13;
  g_rng ^= g_rng >> 17;
  g_rng ^= g_rng << 5;
  return g_rng;
}

static uint8_t g_ram_ref[0x10000], g_ram_fast[0x10000];
static int g_loud;  // this episode: loud samples and volumes (the clamps saturate)

static Dsp *Make(Dsp *(*init)(uint8_t *), void (*reset)(Dsp *), uint8_t *ram) {
  Dsp *d = init(ram);
  memset(d, 0, sizeof(*d));  // padding bytes too, for the memcmp below
  d->apu_ram = ram;
  reset(d);
  return d;
}

// A random register write, biased to values that make the voices sound.
static void RandomWrite(uint8_t *adr, uint8_t *val) {
  uint32_t r = Rand();
  int ch = r & 7;
  uint8_t v = Rand() >> 8;
  switch ((r >> 3) % 20) {
    case 0: *adr = 0x4c; *val = v & Rand(); break;              // KON
    case 1: *adr = 0x5c; *val = (Rand() & 3) ? 0 : v; break;  // KOF
    case 2: *adr = ch << 4 | 2; *val = v; break;               // pitch
    case 3: *adr = ch << 4 | 3; *val = v & 0x3f; break;
    case 4: *adr = ch << 4 | 4; *val = v & 15; break;          // SRCN
    case 5: *adr = ch << 4 | 5; *val = v; break;               // ADSR
    case 6: *adr = ch << 4 | 6; *val = v; break;
    case 7: *adr = ch << 4 | 7; *val = v; break;               // GAIN
    case 8: *adr = ch << 4 | (v & 1); *val = g_loud ? ((Rand() & 1) ? 0x7f : 0x80) : Rand(); break;  // voice volume
    case 9: *adr = (Rand() & 1) ? 0x0c : 0x1c; *val = Rand(); break;  // master volume
    case 10: *adr = (Rand() & 1) ? 0x2c : 0x3c; *val = (Rand() & 1) ? 0 : Rand(); break;  // echo volume
    case 11: *adr = 0x0d; *val = (Rand() & 1) ? 0 : Rand(); break;  // feedback
    case 12: *adr = ch << 4 | 0xf; *val = (Rand() & 1) ? 0 : Rand(); break;  // FIR
    case 13: *adr = 0x4d; *val = v; break;                      // EON
    case 14: *adr = 0x6c; *val = (Rand() % 8 == 0) ? v : (v & 0x3f); break;  // FLG (reset rarely)
    case 15: *adr = 0x2d; *val = v & 0xfe; break;               // PMON
    case 16: *adr = 0x3d; *val = (Rand() & 3) ? 0 : v; break;   // NON
    case 17: *adr = 0x6d; *val = 0x80 + (v & 0x3f); break;      // ESA
    case 18: *adr = 0x7d; *val = v & 0xf; break;                // EDL
    default: *adr = v & 0x7f; *val = Rand(); break;             // anything
  }
}

int main(int argc, char **argv) {
  int episodes = argc > 1 ? atoi(argv[1]) : 200;
  g_rng = argc > 2 ? (uint32_t)strtoul(argv[2], NULL, 0) : 12345;
  if (!g_rng) g_rng = 1;
  long cycles = 0;
  for (int e = 0; e < episodes; e++) {
    // ARAM: random bytes (BRR data: headers with every shift, filter and end/loop flag),
    // a sample directory at $3C00 pointing into $4000-$7FFF.
    for (int i = 0; i < 0x10000; i++) g_ram_ref[i] = Rand() >> 16;
    g_loud = e & 1;
    if (g_loud)  // BRR headers at $4000 + 9n: the largest shifts
      for (int i = 0x4000; i < 0x8000; i += 9) g_ram_ref[i] = (Rand() & 1 ? 0xc0 : 0xb0) | (g_ram_ref[i] & 0x0f);
    for (int i = 0; i < 16; i++) {
      uint16_t start = 0x4000 + (Rand() % 0x400) * 9, loop = start + (Rand() % 8) * 9;
      g_ram_ref[0x3c00 + i * 4] = start, g_ram_ref[0x3c01 + i * 4] = start >> 8;
      g_ram_ref[0x3c02 + i * 4] = loop, g_ram_ref[0x3c03 + i * 4] = loop >> 8;
    }
    memcpy(g_ram_fast, g_ram_ref, sizeof(g_ram_ref));
    Dsp *a = Make(ref_dsp_init, ref_dsp_reset, g_ram_ref);
    Dsp *b = Make(dsp_init, dsp_reset, g_ram_fast);
#ifdef DSP_VOICE_GAIN
    for (int i = 0; i < 8; i++) {
      int g = (Rand() & 1) ? 256 : (int)(Rand() % 300);
      a->voiceGain[i] = b->voiceGain[i] = g;
    }
#endif
    uint8_t init[][2] = { { 0x5d, 0x3c }, { 0x6c, 0x20 }, { 0x0c, 0x7f }, { 0x1c, 0x7f } };
    for (int i = 0; i < 4; i++) ref_dsp_write(a, init[i][0], init[i][1]), dsp_write(b, init[i][0], init[i][1]);
    int len = 2000 + Rand() % 20000, every = 1 + Rand() % 200;
    for (int t = 0; t < len; t++) {
      if (Rand() % every == 0) {
        uint8_t adr, val;
        RandomWrite(&adr, &val);
        ref_dsp_write(a, adr, val), dsp_write(b, adr, val);
      }
      ref_dsp_cycle(a), dsp_cycle(b);
      cycles++;
      if (memcmp(&a->ram, &b->ram, sizeof(Dsp) - offsetof(Dsp, ram)) != 0 ||
          ((t & 63) == 0 && memcmp(g_ram_ref, g_ram_fast, sizeof(g_ram_ref)) != 0)) {
        printf("dsp_fuzz: DIFFERENT after episode %d, sample %d (seed %u)\n", e, t,
               argc > 2 ? (unsigned)strtoul(argv[2], NULL, 0) : 12345u);
        return 1;
      }
      if (a->sampleOffset == 534) {
        int16_t sa[534 * 2], sb[534 * 2];
        ref_dsp_getSamples(a, sa, 534), dsp_getSamples(b, sb, 534);
        if (memcmp(sa, sb, sizeof(sa)) != 0) {
          printf("dsp_fuzz: DIFFERENT block output, episode %d\n", e);
          return 1;
        }
      }
    }
    if (memcmp(g_ram_ref, g_ram_fast, sizeof(g_ram_ref)) != 0) {
      printf("dsp_fuzz: DIFFERENT ARAM at the end of episode %d\n", e);
      return 1;
    }
    free(a), free(b);
  }
  printf("dsp_fuzz: %d episodes, %ld samples: the same\n", episodes, cycles);
  return 0;
}
