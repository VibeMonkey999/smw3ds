// Host front end of the ROM picker's labels (src/platform/3ds/picker_hack.c), for
// tools/picker-labels.sh: for each ROM file, one line
//   FILE <TAB> label <TAB> tag <TAB> tone <TAB> uberasm sprites music engine <TAB> box text (lines joined by " | ")
// with the code the console runs (Picker_LabelRom, Picker_HackTag, Picker_HackText).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/platform/3ds/picker_3ds.h"

typedef struct FileReader {
  FILE *f;
  long header;
} FileReader;

static bool ReadFromFile(void *ctx, uint32_t offset, uint8_t *buf, size_t n) {
  FileReader *r = ctx;
  return fseek(r->f, r->header + (long)offset, SEEK_SET) == 0 && fread(buf, 1, n, r->f) == n;
}

static const char *const kLabels[] = {
  "unknown", "usa", "japan", "europe", "other-region", "hack", "randomizer", "sa1", "allstars",
  "allstars-size", "not-smw", "exlorom", "not-rom", "zip", "unreadable",
};
static const char *const kTones[] = { "dim", "good", "warn", "bad" };
static const char *const kMusic[] = { "smw", "amk-c", "amk-spc", "own" };

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    FILE *f = fopen(argv[i], "rb");
    if (!f) {
      printf("%s\tunreadable\n", argv[i]);
      continue;
    }
    fseek(f, 0, SEEK_END);
    long size = ftell(f);
    FileReader r = { f, (size & 0x7fff) == 0x200 ? 0x200 : 0 };
    uint8_t hdr[0x40];
    PickerHackInfo h;
    PickerLabel label = Picker_LabelRom(ReadFromFile, &r, (uint64_t)size, hdr, &h);
    fclose(f);
    printf("%s\t%s", argv[i], label < sizeof(kLabels) / sizeof(kLabels[0]) ? kLabels[label] : "?");
    if (label == kPickerLabel_Hack) {
      PickerTone tone;
      const char *tag = Picker_HackTag(&h, &tone);
      char text[256];
      snprintf(text, sizeof(text), "%s", Picker_HackText(&h));
      for (char *p = text; (p = strchr(p, '\n'));)
        *p = '|';
      printf("\t%s\t%s\t%d %d %s %s\t%s", tag, kTones[tone], h.uberasm, h.sprites, kMusic[h.music & 3],
             h.amk_engine[0] ? h.amk_engine : "-", text);
    }
    printf("\n");
  }
  return 0;
}
