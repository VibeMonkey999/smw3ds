// Saves and save states per ROM (R12): the battery save (smw.srm, upstream's
// RtlReadSram/RtlWriteSram through RTL_SAVE_DIR_HOOK) and the save states
// (states_3ds.c) go to a folder that depends on the game data in use, so a ROM hack
// can't overwrite the unmodified game's saves.
//
//  - The unmodified game: saves/ in the data folder, as before (BUILT-IN, DATA FILE or
//    the USA ROM all give the same data, so they share it).
//  - Anything else: saves/hacks/<name>/, <name> the ROM file's name without its
//    extension ("smw_assets" for a smw_assets.dat, "built-in" for data inside the
//    program), like emulators keep saves by ROM name: a renamed ROM starts with no
//    saves, a new version of a hack under the same name keeps them.
//
// "Unmodified": the ROM inside the data (kRom) is Super Mario World (USA), by its CRC-32
// (assets_rom.c). Only the unmodified game's data holds that ROM: a hack's or a
// randomizer's holds its own, data made without the ROM inside (restool.py
// --no-include-rom) none, so those get their own folder. 512 KB: a few ms with a table.
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>

#include "platform_3ds.h"
#include "assets_rom.h"

static char g_dir[128] = "saves";
static bool g_unmodified = true;

// A folder name from a file name: no folders, no extension, no characters the SD card's
// FAT can't hold, no trailing dots or spaces; at most 64 bytes (UTF-8 kept).
static void FolderName(const char *path, char *out, size_t n) {
  const char *base = path;
  for (const char *s = path; *s; s++)
    if (*s == '/' || *s == '\\' || *s == ':')
      base = s + 1;
  const char *dot = strrchr(base, '.');
  size_t len = dot && dot != base ? (size_t)(dot - base) : strlen(base);
  if (len > 64)
    len = 64;
  if (len >= n)
    len = n - 1;
  size_t j = 0;
  for (size_t i = 0; i < len; i++) {
    unsigned char c = (unsigned char)base[i];
    out[j++] = c < 0x20 || strchr("\"*/:<>?\\|", c) ? '_' : (char)c;
  }
  while (j && (out[j - 1] == '.' || out[j - 1] == ' '))
    j--;
  out[j] = 0;
  if (!j)
    snprintf(out, n, "rom");
}

static void MakeDir(const char *path) {
  if (mkdir(path, 0777) != 0 && errno != EEXIST)
    printf("Can't make the folder %s\n", path);
}

bool Saves_UseData(const uint8_t *rom, size_t rom_size, const char *name, bool hack) {
  g_unmodified = !hack && rom && rom_size == 0x80000 && AssetsCrc32(rom, rom_size) == kSmwUsaRomCrc32;
  char dir[sizeof(g_dir)];
  if (g_unmodified) {
    snprintf(dir, sizeof(dir), "saves");
  } else {
    char folder[80];
    FolderName(name, folder, sizeof(folder));
    snprintf(dir, sizeof(dir), "saves/hacks/%s", folder);
  }
  MakeDir("saves");
  if (!g_unmodified) {
    MakeDir("saves/hacks");
    MakeDir(dir);
  }
  bool changed = strcmp(dir, g_dir) != 0;
  memcpy(g_dir, dir, sizeof(g_dir));
  printf("Saves: %s/%s\n", SMW3DS_DATA_DIR, g_dir);
  return changed;
}

const char *Saves_Dir(void) {
  return g_dir;
}

bool Saves_IsUnmodifiedGame(void) {
  return g_unmodified;
}

// The battery save's folder (common_rtl.c, RTL_SAVE_DIR_HOOK).
const char *RtlSaveDir(void) {
  return g_dir;
}
