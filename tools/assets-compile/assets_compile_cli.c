// Host front end of src/platform/3ds/assets_compile.c, for tools/assets-check.sh:
//   assets_compile ROM OUT [--no-include-rom]
// writes smw_assets.dat like `restool.py --rom ROM -f` (exit 1 when the ROM can't be
// converted, the reason on stdout; 2 on a usage or file error).
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "../../src/platform/3ds/assets_compile.h"

static unsigned char *ReadAll(const char *path, size_t *size) {
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  fseek(f, 0, SEEK_END);
  long n = ftell(f);
  fseek(f, 0, SEEK_SET);
  unsigned char *p = malloc(n ? n : 1);
  if (p && fread(p, 1, n, f) != (size_t)n)
    free(p), p = NULL;
  fclose(f);
  *size = n;
  return p;
}

int main(int argc, char **argv) {
  bool include_rom = true, lenient = false, lenient_pass = false;
  for (int i = 3; i < argc; i++) {
    if (!strcmp(argv[i], "--no-include-rom"))
      include_rom = false;
    else if (!strcmp(argv[i], "--lenient"))
      lenient = true;
    else if (!strcmp(argv[i], "--lenient-pass"))  // only the lenient pass (assets-check.sh)
      lenient = lenient_pass = true;
    else
      argc = 0;
  }
  if (argc < 3) {
    fprintf(stderr, "usage: %s ROM OUT [--no-include-rom] [--lenient | --lenient-pass]\n", argv[0]);
    return 2;
  }
  size_t size;
  unsigned char *rom = ReadAll(argv[1], &size);
  if (!rom) {
    fprintf(stderr, "can't read %s\n", argv[1]);
    return 2;
  }
  char err[200];
  size_t out_size = 0;
  AssetsCompileInfo info;
  clock_t t0 = clock();
  unsigned char *out = lenient_pass
      ? AssetsCompileLenientPass(rom, size, include_rom, &out_size, &info, err, sizeof(err))
      : AssetsCompile(rom, size, include_rom, lenient, &out_size, &info, err, sizeof(err));
  double ms = (clock() - t0) * 1000.0 / CLOCKS_PER_SEC;
  free(rom);
  if (!out) {
    printf("error: %s\n", err);
    return 1;
  }
  if (!lenient) {  // the same line as before the lenient mode (assets-check.sh shows it)
    printf("ok: %zu bytes, %.0f ms%s%s", out_size, ms, info.lunar_magic ? ", Lunar Magic 3.33" : "",
           info.half_map16 ? ", half map16" : "");
    if (info.skipped_levels)
      printf(", %d levels left out", info.skipped_levels);
  } else {
    printf("ok: %zu bytes, %.0f ms", out_size, ms);
    if (info.lunar_magic)
      printf(", Lunar Magic %d.%02d", info.lm_version / 100, info.lm_version % 100);
    printf("%s%s", info.half_map16 ? ", half map16" : "", info.fast_rom ? ", FastROM" : "");
    if (info.lz3)
      printf(", LZ3 graphics");
    if (info.skipped_backgrounds)
      printf(", %d layer 2 entries made empty", info.skipped_backgrounds);
    if (info.skipped_exanims)
      printf(", %d levels' animations left out", info.skipped_exanims);
    if (info.skipped_levels)
      printf(", %d levels empty", info.skipped_levels);
    if (info.fell_back)
      printf(", fell back: 0x%x\nwarnings: %s", (unsigned)info.fell_back, info.warnings);
  }
  printf("\n");
  FILE *f = fopen(argv[2], "wb");
  if (!f || fwrite(out, 1, out_size, f) != out_size || fclose(f) != 0) {
    fprintf(stderr, "can't write %s\n", argv[2]);
    return 2;
  }
  free(out);
  return 0;
}
