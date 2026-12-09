// Luigi's All-Stars look made on the console (Phase 6 B, R12) from the Super Mario
// All-Stars + Super Mario World ROM (luigi_extract.c, the C version of
// assets/extract_luigi.py), kept as luigi_assets.dat in the data folder, so the 2.5 MB ROM
// is read only once (about a second).
//
// Two ways to the ROM:
// - Picked: the GAME page's LUIGI ROM row opens the ROM picker in its Luigi mode
//   (picker_3ds.c): the player browses to the ROM, or uses SCAN SD at its root. The new
//   luigi_assets.dat replaces the one there was.
// - The search (SCAN SD, and at start when there's no luigi_assets.dat at all): a few
//   folders where a player is likely to keep the ROM, and the picked game ROM's folder.
//   Cheap tests first, so other files cost next to nothing: the folders are listed (not
//   searched below them), only .sfc/.smc files of the ROM's exact size are opened, and
//   only those whose header has an All-Stars + World title are read whole.
// Either way the ROM must be a known one (SHA-1), and never while a ROM hack is loaded.
#include <3ds.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#include "luigi_extract.h"
#include "picker_3ds.h"
#include "platform_3ds.h"
#include "settings_3ds.h"
#include "types.h"
#include "smw_rtl.h"  // SmwLuigi_SetAllStarsData

// Where a player is likely to keep the ROM (the picked game ROM's folder is added).
static const char *const kFolders[] = {
  SMW3DS_DATA_DIR, "sdmc:/", "sdmc:/roms", "sdmc:/roms/snes",
};
enum { kNumFolders = sizeof(kFolders) / sizeof(kFolders[0]) };

static uint8_t *g_data;  // the luigi_assets.dat in use (SmwLuigi_SetAllStarsData points into it)

static bool HasRomExtension(const char *name) {
  size_t n = strlen(name);
  return n > 4 && (!strcasecmp(name + n - 4, ".sfc") || !strcasecmp(name + n - 4, ".smc"));
}

// The file, read whole, if it is a known All-Stars + World ROM. NULL otherwise, and why
// in `why` (if given).
static uint8_t *ReadAllStarsRom(const char *path, size_t *size, const char **name, const char **why) {
  const char *dummy;
  if (!why)
    why = &dummy;
  *size = 0, *name = NULL;
  struct stat st;
  if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
    *why = "the file can't be read.";
    return NULL;
  }
  if (!LuigiExtract_IsRomSize(st.st_size)) {
    *why = "not the All-Stars + World ROM's size.";
    return NULL;
  }
  FILE *f = fopen(path, "rb");
  if (!f) {
    *why = "the file can't be read.";
    return NULL;
  }
  size_t header = st.st_size & 0x200;
  uint8_t title[21];
  uint8_t *data = NULL;
  *why = "the file can't be read.";
  if (fseek(f, header + 0x7fc0, SEEK_SET) == 0 && fread(title, 1, sizeof(title), f) == sizeof(title)) {
    if (!LuigiExtract_IsRomTitle(title))
      *why = "its header isn't Super Mario All-Stars + World.";
    else if (fseek(f, 0, SEEK_SET) != 0)
      ;
    else if ((data = malloc(st.st_size)) == NULL)
      *why = "not enough memory to read it.";
    else if (fread(data, 1, st.st_size, f) != (size_t)st.st_size)
      ;
    else if ((*name = LuigiExtract_KnownRom(data, st.st_size)) == NULL)
      *why = "not an unmodified All-Stars + World ROM (its SHA-1 is unknown).";
    else
      *size = st.st_size;
  }
  if (data && *size != (size_t)st.st_size) {
    free(data);
    data = NULL;
  }
  fclose(f);
  return data;
}

// luigi_assets.dat made from the ROM at `path` (NULL: why in `err`).
static uint8_t *MakeFromPath(const char *path, size_t *length, const char **rom_name, char *err, size_t err_size) {
  u64 start = osGetTime();
  size_t rom_size = 0;
  const char *why = NULL;
  uint8_t *rom = ReadAllStarsRom(path, &rom_size, rom_name, &why);
  if (!rom) {
    snprintf(err, err_size, "%s", why);
    return NULL;
  }
  printf("Luigi's All-Stars look from\n%s\n(%s)\n", path, *rom_name);
  char why_not[160];
  uint8_t *dat = LuigiExtract_Run(rom, rom_size, length, why_not, sizeof(why_not));
  free(rom);
  if (!dat) {
    printf("Not usable: %s\n", why_not);
    snprintf(err, err_size, "its Luigi graphics can't be read (%s).", why_not);
    return NULL;
  }
  printf("made in %llu ms\n", (unsigned long long)(osGetTime() - start));
  return dat;
}

// The folders the search looks in: kFolders, and the picked game ROM's folder.
static int SearchFolders(const char *folders[kNumFolders + 1], char *rom_dir, size_t rom_dir_size) {
  int n = 0;
  for (int i = 0; i < kNumFolders; i++)
    folders[n++] = kFolders[i];
  const char *rom = g_settings.rom;
  const char *slash = strrchr(rom, '/');
  if (!strncmp(rom, "sdmc:/", 6) && slash && (size_t)(slash - rom) < rom_dir_size) {
    snprintf(rom_dir, rom_dir_size, "%.*s", (int)(slash - rom), rom);  // without the '/'
    if (!strcmp(rom_dir, "sdmc:"))
      return n;  // the SD root: in the list
    for (int i = 0; i < kNumFolders; i++)
      if (!strcasecmp(rom_dir, kFolders[i]))
        return n;
    folders[n++] = rom_dir;
  }
  return n;
}

// The search: the first known All-Stars ROM in the folders that gives Luigi's look.
// NULL: none (why in `err`).
static uint8_t *Search(size_t *length, const char **rom_name, char *err, size_t err_size) {
  const char *folders[kNumFolders + 1];
  char rom_dir[512];
  int num_folders = SearchFolders(folders, rom_dir, sizeof(rom_dir));
  snprintf(err, err_size, "No All-Stars + World ROM in 3ds/smw3ds, the SD root, roms/ or roms/snes/.");
  for (int i = 0; i < num_folders; i++) {
    DIR *dir = opendir(folders[i]);
    if (!dir)
      continue;
    struct dirent *e;
    while ((e = readdir(dir)) != NULL) {
      if (!HasRomExtension(e->d_name))
        continue;
      char path[640];
      size_t n = strlen(folders[i]);
      snprintf(path, sizeof(path), "%s%s%s", folders[i], folders[i][n - 1] == '/' ? "" : "/", e->d_name);
      // Only files that look like it are read whole (size, then the header's title).
      struct stat st;
      if (stat(path, &st) != 0 || !LuigiExtract_IsRomSize(st.st_size))
        continue;
      char why[160];
      uint8_t *dat = MakeFromPath(path, length, rom_name, why, sizeof(why));
      if (dat) {
        closedir(dir);
        return dat;
      }
      if (*rom_name)  // a known ROM that didn't give the graphics: say so (else keep looking quietly)
        snprintf(err, err_size, "Found %s, but %s", e->d_name, why);
      *rom_name = NULL;
    }
    closedir(dir);
  }
  return NULL;
}

// Keeps it as luigi_assets.dat in the data folder (in place of the one there was).
static bool Save(const uint8_t *dat, size_t length) {
  static const char kTmp[] = SMW3DS_DATA_DIR "/luigi_assets.tmp", kDat[] = SMW3DS_DATA_DIR "/luigi_assets.dat";
  FILE *f = fopen(kTmp, "wb");
  bool saved = f && fwrite(dat, 1, length, f) == length;
  if (f && fclose(f) != 0)
    saved = false;
  if (saved) {
    remove(kDat);
    saved = rename(kTmp, kDat) == 0;
  }
  if (!saved)
    remove(kTmp);  // no half-written file next time
  return saved;
}

bool LuigiRom_Use(uint8_t *data, size_t length) {
  const uint8_t *gfx = NULL, *info = NULL;
  uint32_t gfx_size = 0, info_size = 0;
  if (length >= 16 && !memcmp(data, "SMWLUIGI", 8) && *(uint32_t *)(data + 8) == 1) {
    uint32_t count = *(uint32_t *)(data + 12);
    size_t off = 16;
    for (uint32_t i = 0; i < count && off + 8 <= length; i++) {
      uint32_t size = *(uint32_t *)(data + off + 4);
      if (size > length - off - 8)
        break;
      if (!memcmp(data + off, "GFX ", 4))
        gfx = data + off + 8, gfx_size = size;
      else if (!memcmp(data + off, "INFO", 4))
        info = data + off + 8, info_size = size;
      off += 8 + ((size + 3) & ~3u);
    }
  }
  if (!gfx || !info || info_size < 2 || gfx_size < 0x1000) {
    free(data);
    return false;
  }
  // (Between frames: the game reads the new graphics from the next one on.)
  SmwLuigi_SetAllStarsData(gfx, gfx_size, info[0], (int8_t)info[1]);
  free(g_data);
  g_data = data;
  return true;
}

uint8_t *LuigiRom_MakeAssets(size_t *length) {
  if (Main_IsRomHack())
    return NULL;
  char err[200];
  const char *rom_name = NULL;
  uint8_t *dat = Search(length, &rom_name, err, sizeof(err));
  if (dat)
    printf("%s\n", Save(dat, *length) ? "kept as luigi_assets.dat" : "(couldn't save it)");
  return dat;
}

// ---------------------------------------------------------------------------
// LUIGI ROM in the menu

static char *g_pick_msg;
static size_t g_pick_msg_size;

static const char *PickLoad(PickerSource source, const char *path) {
  static char err[200];
  size_t length = 0;
  const char *rom_name = NULL;
  uint8_t *dat = source == kPickerSource_Scan ? Search(&length, &rom_name, err, sizeof(err))
                                              : MakeFromPath(path, &length, &rom_name, err, sizeof(err));
  if (!dat)
    return err;
  bool saved = Save(dat, length);
  if (!LuigiRom_Use(dat, length))
    return "the graphics made from it aren't usable.";
  snprintf(g_pick_msg, g_pick_msg_size, saved ? "LUIGI'S ALL-STARS LOOK MADE (%s)" :
           "LUIGI'S LOOK MADE (%s), BUT COULDN'T SAVE IT ON THE SD CARD",
           rom_name && strstr(rom_name, "(Europe)") ? "EUROPE" : "USA");
  return NULL;
}

bool LuigiRom_Pick(char *msg, size_t msg_size) {
  msg[0] = 0;
  if (Main_IsRomHack()) {
    snprintf(msg, msg_size, "NOT WHILE A ROM HACK IS LOADED");
    return false;
  }
  g_pick_msg = msg, g_pick_msg_size = msg_size;
  PickerSource picked;
  char path[8];
  return Picker_Run(kPickerMode_Luigi,
                    "Pick your Super Mario All-Stars + World ROM, or SCAN SD. START: back to the menu.",
                    NULL, false, false, PickLoad, &picked, path, sizeof(path));
}
