// Host front end of src/platform/3ds/luigi_extract.c, for tools/luigi-check.sh:
//   luigi_extract ROM OUT      luigi_assets.dat from the All-Stars ROM (exit 1 on error)
//   luigi_extract --sha1 FILE  the file's SHA-1 (whole file), to check src/platform/3ds/sha1.c
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../../src/platform/3ds/luigi_extract.h"
#include "../../src/platform/3ds/sha1.h"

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
  if (argc != 3) {
    fprintf(stderr, "usage: %s ROM OUT | --sha1 FILE\n", argv[0]);
    return 2;
  }
  bool sha1 = !strcmp(argv[1], "--sha1");
  size_t size;
  unsigned char *data = ReadAll(sha1 ? argv[2] : argv[1], &size);
  if (!data) {
    fprintf(stderr, "can't read the file\n");
    return 2;
  }
  if (sha1) {
    unsigned char d[20];
    char hex[41];
    Sha1_Digest(data, size, d);
    Sha1_ToHex(d, hex);
    printf("%s\n", hex);
    free(data);
    return 0;
  }
  const char *name = LuigiExtract_KnownRom(data, size);
  printf("ROM: %s\n", name ? name : "unknown version");
  char err[160];
  size_t out_size = 0;
  unsigned char *out = LuigiExtract_Run(data, size, &out_size, err, sizeof(err));
  free(data);
  if (!out) {
    printf("error: %s\n", err);
    return 1;
  }
  FILE *f = fopen(argv[2], "wb");
  if (!f || fwrite(out, 1, out_size, f) != out_size || fclose(f) != 0) {
    fprintf(stderr, "can't write %s\n", argv[2]);
    return 2;
  }
  printf("wrote %s (%zu bytes)\n", argv[2], out_size);
  free(out);
  return 0;
}
