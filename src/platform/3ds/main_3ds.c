// 3DS front end: replaces the SDL parts of src/main.c (which isn't compiled on 3DS).
//
// Boot, the main loop (frame pacing, renderers), and the glue to the settings, input,
// save states and the bottom-screen menu (settings_3ds.h, menu_3ds.h).
#include <3ds.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "types.h"
#include "assets/smw_assets.h"
#include "snes/ppu.h"
#include "snes/snes.h"
#include "snes/cpu.h"
#include "smw_rtl.h"
#include "common_cpu_infra.h"
#include "config.h"
#include "util.h"
#include "smw_spc_player.h"
#include "smw_amk.h"
#include "smw_amk_driver.h"
#include "smw_uberasm.h"
#include "smw_randomizer.h"

#include "platform_3ds.h"
#include "assets_rom.h"
#include "assets_compile.h"
#include "picker_3ds.h"
#include "gpu_3ds.h"
#include "ppu_fast.h"
#include "gpu_ppu.h"
#include "stereo_3ds.h"
#include "test_level.h"
#include "settings_3ds.h"
#include "menu_3ds.h"
#include "menu_theme_3ds.h"
#include <citro3d.h>

#ifdef PPU_FAST_PROFILE
uint64_t PpuFast_ProfileClock(void) {
  return svcGetSystemTick();
}
#endif

// ---------------------------------------------------------------------------
// Globals that src/main.c normally provides to the rest of the game.
bool g_debug_flag;
bool g_want_dump_memmap_flags;
bool g_new_ppu = true;
bool g_other_image = true;
struct SpcPlayer *g_spc_player;
int g_got_mismatch_count;
Config g_config;  // upstream's settings (src/config.c isn't built); ours are in smw.ini (settings_3ds.c)

const uint8 *g_asset_ptrs[kNumberOfAssets];
uint32 g_asset_sizes[kNumberOfAssets];

// libctru's default main-thread stack is only 32 KB; upstream code was written for PC
// stacks, so give it room.
u32 __stacksize__ = 256 * 1024;

// The linear heap (GPU textures, vertices, framebuffers, audio): libctru's default is
// 32 MB of an Old 3DS's 64, leaving the heap (the game data, a hack's conversion) ~25 MB.
// The program uses ~8 MB of it at start and up to 8 MB more for the GPU renderer's layer
// slots (gpu_ppu.c: 8 of up to 2 x 512 KB textures; ~11 MB seen in SMWCP1). 24 MB keeps a
// margin over that and gives the heap 8 MB more (issue 20261207-210339). libctru takes the
// rest of the application memory for the heap.
u32 __ctru_linear_heap_size = 24 * 1024 * 1024;

extern Snes *g_snes;
extern Ppu *g_my_ppu;

static bool g_gfx_ready;
static bool g_menu_active;  // the menu owns the bottom screen (errors take it back)
static bool g_picker_active;  // so does the ROM picker

static void PrintVersion(void) {
  printf("SMW 3DS v%s (build %s)\n", g_smw3ds_version, g_smw3ds_git_rev);
}

// Shows a message on the bottom screen and waits for START (or HOME) before quitting.
static void WaitForStart(void) {
  printf("\nPress START to exit.\n");
  while (aptMainLoop()) {
    hidScanInput();
    if (hidKeysDown() & KEY_START)
      break;
    gfxFlushBuffers();
    gspWaitForVBlank();
  }
}

void NORETURN Die(const char *error) {
  if (!g_gfx_ready) {
    gfxInitDefault();
    consoleInit(GFX_BOTTOM, NULL);
    g_gfx_ready = true;
    PrintVersion();
  } else if (g_menu_active) {
    g_menu_active = false;
    Menu_Shutdown();
    Ui_ReleaseScreen();
    PrintVersion();
  } else if (g_picker_active) {
    g_picker_active = false;
    Ui_ReleaseScreen();
    PrintVersion();
  }
  printf("\x1b[31mError:\x1b[0m %s\n", error);
  WaitForStart();
  exit(1);
}

// A failed assert() in the game code would call abort(), which freezes the whole console
// (only holding POWER gets out). Show it and go back to the Homebrew Launcher instead.
void __assert_func(const char *file, int line, const char *func, const char *expr) {
  const char *name = strrchr(file, '/');
  char msg[256];
  snprintf(msg, sizeof(msg), "assertion \"%s\" failed\n%s:%d, %s()", expr, name ? name + 1 : file,
           line, func ? func : "?");
  Die(msg);
}

void Warning(const char *error) {
  printf("Warning: %s\n", error);
}

void MkDir(const char *s) {
  mkdir(s, 0755);
}

// ---------------------------------------------------------------------------
// Assets (same file format and checks as src/main.c)

static bool VerifyAssetsFile(const uint8 *data, size_t length) {
  static const char kAssetsSig[] = { kAssets_Sig };
  if (length < 16 + 32 + 32 + 8 + kNumberOfAssets * 4 ||
      memcmp(data, kAssetsSig, 48) != 0 ||
      *(uint32 *)(data + 80) != kNumberOfAssets)
    return false;
  return true;
}

// Where the game data comes from (R12): smw_assets.dat inside the .3dsx / .cia (RomFS,
// builds made with tools/stage-sd.sh --with-rom), smw_assets.dat in the data folder, or the player's
// ROM, converted on the console (assets_rom.c; a hack: AssetsFromHack). The source picked in the ROM picker (picker_3ds.c) is remembered in smw.ini
// and loaded at the next start; until one is picked, the first one found, in that order
// (as before the picker; the ROM then as smw.sfc / smw.smc in the data folder).
static bool g_romfs_ready;
static uint8 *g_assets_data;  // the loaded smw_assets.dat (g_asset_ptrs point into it)
static size_t g_assets_size;

static uint8 *ReadDataFile(const char *name, size_t *length) {
  char path[64];
  snprintf(path, sizeof(path), "romfs:/%s", name);
  uint8 *data = g_romfs_ready ? ReadWholeFile(path, length) : NULL;
  return data ? data : ReadWholeFile(name, length);
}

static bool FileExists(const char *path) {
  struct stat st;
  return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

// Takes `data` (malloc'd) as the game data. NULL, or why not (then it's freed and the
// game data loaded before, if any, stays).
static const char *UseAssets(uint8 *data, size_t length) {
  if (!VerifyAssetsFile(data, length)) {
    free(data);
    return "this game data is from another version of the program.";
  }
  static const uint8 *ptrs[kNumberOfAssets];
  static uint32 sizes[kNumberOfAssets];
  uint32 offset = 88 + kNumberOfAssets * 4 + *(uint32 *)(data + 84);
  for (size_t i = 0; i < kNumberOfAssets; i++) {
    uint32 size = *(uint32 *)(data + 88 + i * 4);
    offset = (offset + 3) & ~3;
    if ((uint64)offset + size > length) {
      free(data);
      return "the game data is damaged.";
    }
    sizes[i] = size;
    ptrs[i] = data + offset;
    offset += size;
  }
  memcpy(g_asset_ptrs, ptrs, sizeof(ptrs));
  memcpy(g_asset_sizes, sizes, sizeof(sizes));
  free(g_assets_data);
  g_assets_data = data, g_assets_size = length;
  return NULL;
}

// A whole file in memory (malloc'd), or NULL: *no_memory says whether for want of memory
// (util.c's ReadWholeFile ends the program then: a ROM too big for what's free must only
// be refused).
static uint8 *ReadFileOrNull(const char *path, size_t *length, bool *no_memory) {
  *no_memory = false;
  FILE *f = fopen(path, "rb");
  if (!f)
    return NULL;
  uint8 *data = NULL;
  long size = fseek(f, 0, SEEK_END) == 0 ? ftell(f) : -1;
  if (size >= 0 && fseek(f, 0, SEEK_SET) == 0) {
    data = malloc((size_t)size + 1);
    *no_memory = data == NULL;
    if (data && fread(data, 1, (size_t)size, f) != (size_t)size) {
      free(data);
      data = NULL;
    }
  }
  fclose(f);
  if (data)
    data[size] = 0, *length = (size_t)size;
  return data;
}

// CHANGE ROM (Main_ChangeRom): before a hack is converted, the game data in use is freed,
// and with it what was made from it for the running game (the padded ROM copies of
// smw_amk.c / smw_uberasm.c): two 4 MB hacks' data and the converter's buffers didn't fit
// in an Old 3DS's heap at once (issue 20261207-210339). The paused game can't go on with
// the old data gone: if the new one doesn't load, the old one is loaded again and the game
// restarts (with UNDO RESET, as after RESET GAME).
static bool g_changing;       // Main_ChangeRom's picker is up
static bool g_data_released;  // ...and it freed the game data in use
static bool g_data_reloaded;  // ...which was loaded again after a failure (game restart due)
static bool g_data_none;      // ...which didn't fit any more either: no game data loaded
static bool g_quit_now;       // the main loop ends (no game data to go back to)

static void ReleaseGameData(void) {
  if (!g_changing || !g_assets_data)
    return;
  Amk_ReleaseRom();
  Uber_ReleaseRom();
  free(g_assets_data);
  g_assets_data = NULL, g_assets_size = 0;
  memset(g_asset_ptrs, 0, sizeof(g_asset_ptrs));
  memset(g_asset_sizes, 0, sizeof(g_asset_sizes));
  g_data_released = true;
  Mem_Log("change: old data freed");
}

static const char *NoMemory(const char *what, size_t rom_size) {
  static char msg[128];
  snprintf(msg, sizeof(msg), "not enough memory to %s (%u KB free, the ROM is %u KB).", what,
           (unsigned)(Mem_HeapFree() / 1024), (unsigned)(rom_size / 1024));
  return msg;
}

static bool g_hack_converted;  // the last AssetsFromHack made the data (LoadSource)
static char g_hack_note[64];   // its parts the converter left out (menu message), or ""

static bool ReadFromMemory(void *ctx, uint32_t offset, uint8_t *buf, size_t n) {
  const MemBlk *m = ctx;
  if (offset > m->size || n > m->size - offset)
    return false;
  memcpy(buf, m->ptr + offset, n);
  return true;
}

// A ROM hack (Phase 6 C; any size but the unmodified game's 512 KB: Lunar Magic expands
// the ROM; or an SMW Randomizer ROM, 512 KB with its version and seed on the title
// screen): converted here by the C version of compile_resources.py (assets_compile.c),
// what `restool.py -f` makes on a PC, the ROM inside as kRom like restool's default (the
// glitch fidelity reads it). Not kept on the SD card: the result (2.5-4.7 MB for the test
// hacks) is bigger than the ROM, so reading it back would take longer than reading the
// ROM, and the conversion itself is milliseconds.
static const char *AssetsFromHack(const uint8 *rom, size_t rom_size) {
  static char error[160];
  size_t header = (rom_size & 0x7fff) == 0x200 ? 0x200 : 0;
  MemBlk m = { rom + header, rom_size - header };
  if (m.size < 0x80000)
    return "too small for Super Mario World.";
  PickerHackInfo hack;
  bool lm = Picker_ReadHackInfo(ReadFromMemory, &m, m.size, &hack);
  Picker_ReadRandomizer(ReadFromMemory, &m, &hack);
  if (m.ptr[0x7FD5] == 0x23)
    return "an SA-1 hack: its code runs on the SA-1 chip, which this port can't do.";
  if (memcmp(m.ptr + 0x7FC0, "SUPER MARIOWORLD", 16) != 0 && !lm)
    return "not Super Mario World.";
  char err[256];
  size_t length = 0;
  AssetsCompileInfo info;
  u64 start = osGetTime();
  // Lenient: what the port can't read (a background, a level's animations) is left out
  // instead of refusing the whole hack; LZ3 graphics are taken (written as LZ2).
  ReleaseGameData();
  Mem_Log("convert: before");
  uint8 *data = AssetsCompile(rom, rom_size, true, true, &length, &info, err, sizeof(err));
  Mem_Log("convert: %s (converter peak %u KB)", data ? "done" : "failed", (unsigned)(info.heap_peak / 1024));
  if (!data) {
    printf("Converting the hack failed: %s\n", err);
    if (!strcmp(err, "out of memory"))
      return NoMemory("convert it", rom_size);
    // The converter's message, cut to fit the picker's box with "Can't use it: " before it.
    if (strlen(err) > 100)
      memcpy(err + 97, "...", 4);
    snprintf(error, sizeof(error), "%s", err[0] ? err : "the hack's data can't be read.");
    return error;
  }
  g_hack_converted = true;
  // The menu shows what was left out once the game runs (two lines of 38 characters).
  char parts[64] = "";
  int n = 0;
  if (info.skipped_levels)
    n += snprintf(parts + n, sizeof(parts) - n, "%s%d LEVELS", n ? ", " : "", info.skipped_levels);
  if (info.skipped_backgrounds && n < (int)sizeof(parts))
    n += snprintf(parts + n, sizeof(parts) - n, "%s%d BACKGROUNDS", n ? ", " : "", info.skipped_backgrounds);
  if (info.skipped_exanims && n < (int)sizeof(parts))
    n += snprintf(parts + n, sizeof(parts) - n, "%s%d ANIMATIONS", n ? ", " : "", info.skipped_exanims);
  if (parts[0])
    snprintf(g_hack_note, sizeof(g_hack_note), "HACK: NOT READ: %s", parts);
  if (hack.rando_seed[0])
    printf("SMW Randomizer v%s ROM, seed %s\n", hack.rando_version, hack.rando_seed);
  static const char *const kMusic[] = { "", ", AddmusicK in C", ", AddmusicK on the SPC700", ", own music" };
  printf("Hack converted: %d ms, %u bytes, Lunar Magic %s%s%s%s%s, skipped: %d levels, %d bgs, %d exanims\n",
         (int)(osGetTime() - start), (unsigned)length, hack.lm_version[0] ? hack.lm_version : "-",
         hack.sprites ? ", custom sprites" : "", hack.uberasm ? ", UberASM" : "", kMusic[hack.music & 3],
         info.lz3 ? ", LZ3" : "", info.skipped_levels, info.skipped_backgrounds, info.skipped_exanims);
  return UseAssets(data, length);
}

static const char *AssetsFromRomPath(const char *path) {
  size_t rom_size, length;
  u64 start = osGetTime();
  bool no_memory;
  uint8 *rom = ReadFileOrNull(path, &rom_size, &no_memory);
  if (!rom && no_memory && g_changing && g_assets_data) {
    ReleaseGameData();  // (then the new data's turn: it fits where the old one was)
    rom = ReadFileOrNull(path, &rom_size, &no_memory);
  }
  if (!rom) {
    struct stat st;
    return no_memory ? NoMemory("read it", stat(path, &st) == 0 ? (size_t)st.st_size : 0)
                     : "the file can't be read.";
  }
  printf("Read %s: %u bytes, %d ms\n", path, (unsigned)rom_size, (int)(osGetTime() - start));
  Mem_Log("load: ROM read (%u KB)", (unsigned)(rom_size / 1024));
  size_t header = (rom_size & 0x7fff) == 0x200 ? 0x200 : 0;
  // Hacks, and SMW Randomizer ROMs (USA-sized, but changed: the USA ROM's CRC refuses
  // them; the converter takes them like a hack and smw_randomizer.c does their code).
  if (rom_size - header != 0x80000 || Randomizer_Detect(rom + header, rom_size - header, NULL)) {
    const char *error = AssetsFromHack(rom, rom_size);
    free(rom);
    return error;
  }
  const char *error = NULL;
  start = osGetTime();
  uint8 *data = AssetsFromRom(rom, rom_size, &length, &error);
  free(rom);
  if (!data)
    return error;
  printf("Game data from %s: %d ms\n", path, (int)(osGetTime() - start));
  return UseAssets(data, length);
}

static PickerSource g_loaded_source = (PickerSource)-1;  // where the data in use came from
static char g_loaded_path[sizeof(g_settings.rom)];      // the ROM file's, for kPickerSource_Rom

static const char *LoadSourceNow(PickerSource source, const char *path) {
  size_t length = 0;
  uint8 *data;
  switch (source) {
  case kPickerSource_BuiltIn:
    data = g_romfs_ready ? ReadWholeFile("romfs:/smw_assets.dat", &length) : NULL;
    return data ? UseAssets(data, length) : "this program has no game data inside.";
  case kPickerSource_DataFile:
    data = ReadWholeFile("smw_assets.dat", &length);
    return data ? UseAssets(data, length) : "there's no smw_assets.dat in the data folder.";
  case kPickerSource_Rom:
    return AssetsFromRomPath(path);
  default:
    return "not game data.";
  }
}

static bool g_loaded_hack;  // the data in use was converted from a hack

static const char *LoadSource(PickerSource source, const char *path) {
  g_hack_converted = false;
  g_hack_note[0] = 0;
  Mem_Log("load: start");
  const char *error = LoadSourceNow(source, path);
  Mem_Log("load: %s", error ? "refused" : "loaded");
  if (error && g_data_released && !g_assets_data) {
    // The data in use was freed for this one (ReleaseGameData): the one before again
    // (it fit before; the game restarts with it when the picker closes, Main_ChangeRom).
    static char why[256];
    snprintf(why, sizeof(why), "%s The game before restarts when you go back.", error);
    char path_before[sizeof(g_loaded_path)];
    snprintf(path_before, sizeof(path_before), "%s", g_loaded_path);
    bool hack = g_loaded_hack;
    g_hack_converted = false;
    const char *again = LoadSourceNow(g_loaded_source, path_before);
    Mem_Log("load: the one before %s", again ? "refused" : "loaded again");
    if (again) {
      // (Its ROM was read and converted at start with less in use; now the game's own state
      // takes ~1 MB more. Seen only with the heap cut far below a console's, memcap.txt.)
      // No game data now: the picker stays up for another pick; leaving it ends the program.
      snprintf(why, sizeof(why), "%s The game before doesn't fit now either: pick another (START: quit).", error);
      g_loaded_hack = false;
      g_data_reloaded = false;
      g_data_none = true;
      return why;
    }
    g_loaded_hack = hack;
    g_data_released = false;
    g_data_reloaded = true;
    return why;
  }
  if (!error) {
    g_data_none = false;
    g_loaded_hack = g_hack_converted;
    g_loaded_source = source;
    snprintf(g_loaded_path, sizeof(g_loaded_path), "%s",
             source == kPickerSource_BuiltIn ? "built-in" :
             source == kPickerSource_DataFile ? "smw_assets.dat" : path);
  }
  return error;
}

// The save folder for the data just loaded (saves_3ds.c): the unmodified game's, or the
// ROM's own, from the ROM inside the data (kRom). True if it changed.
static bool UseSaveFolder(void) {
  u64 start = osGetTime();
  bool changed = Saves_UseData(kRom, kRom_SIZE, g_loaded_path, g_loaded_hack);
  printf("Save folder chosen: %d ms\n", (int)(osGetTime() - start));
  return changed;
}

const char *Main_RomSourceName(void) {
  return g_loaded_source == kPickerSource_BuiltIn ? "BUILT-IN" :
         g_loaded_source == kPickerSource_DataFile ? "DATA FILE" : "ROM FILE";
}

// FNV-1a over the game data (CHANGE ROM: is the new data the same as the old?).
static uint64 DataHash(const uint8 *p, size_t n) {
  uint64 h = 0xcbf29ce484222325ull ^ n;
  for (size_t i = 0; i < n; i++)
    h = (h ^ p[i]) * 0x100000001b3ull;
  return h;
}

// The picked source, remembered in smw.ini for the next start.
static void RememberSource(PickerSource picked, const char *path) {
  snprintf(g_settings.rom, sizeof(g_settings.rom), "%s",
           picked == kPickerSource_BuiltIn ? kSettingsRomBuiltIn :
           picked == kPickerSource_DataFile ? kSettingsRomDataFile : path);
  Settings_Changed();
}

static PickerSource SourceOfSetting(const char *rom) {
  return !strcmp(rom, kSettingsRomBuiltIn) ? kPickerSource_BuiltIn :
         !strcmp(rom, kSettingsRomDataFile) ? kPickerSource_DataFile : kPickerSource_Rom;
}

// Loads the game data: the remembered source, else the first one found, else (or with
// `force_picker`) the ROM picker. False: the player quit in the picker.
static bool LoadAssets(bool force_picker) {
  bool has_builtin = g_romfs_ready && FileExists("romfs:/smw_assets.dat");
  bool has_datafile = FileExists("smw_assets.dat");
  const char *rom = g_settings.rom;
  char why[256] = "";
  if (!force_picker && rom[0]) {
    PickerSource source = SourceOfSetting(rom);
    const char *error = LoadSource(source, rom);
    if (!error)
      return true;
    const char *name = strrchr(rom, '/');
    snprintf(why, sizeof(why), "%s didn't load: %s",
             source == kPickerSource_BuiltIn ? "The built-in game data" :
             source == kPickerSource_DataFile ? "smw_assets.dat" : name ? name + 1 : rom, error);
  } else if (!force_picker) {
    // Not picked yet.
    const char *error = NULL, *what = NULL;
    if (has_builtin)
      error = LoadSource(kPickerSource_BuiltIn, NULL), what = "The built-in game data";
    else if (has_datafile)
      error = LoadSource(kPickerSource_DataFile, NULL), what = "smw_assets.dat";
    else if (FileExists("smw.sfc"))
      error = LoadSource(kPickerSource_Rom, SMW3DS_DATA_DIR "/smw.sfc"), what = "smw.sfc";
    else if (FileExists("smw.smc"))
      error = LoadSource(kPickerSource_Rom, SMW3DS_DATA_DIR "/smw.smc"), what = "smw.smc";
    else
      what = NULL;
    if (what && !error)
      return true;
    if (what)
      snprintf(why, sizeof(why), "%s didn't load: %s", what, error);
  }

  PickerSource picked;
  char path[sizeof(g_settings.rom)];
  Ui_InitFallbackFont();
  g_picker_active = true;
  bool ok = Picker_Run(kPickerMode_Game, why[0] ? why : NULL, SourceOfSetting(rom) == kPickerSource_Rom && rom[0] ? rom : NULL,
                       has_builtin, has_datafile, LoadSource, &picked, path, sizeof(path));
  g_picker_active = false;
  if (!ok)
    return false;
  RememberSource(picked, path);
  Settings_SaveNow();  // (no writer thread yet: written now)
  return true;
}

// The settings the game code reads (smw_rtl.h). A ROM hack plays as its own ROM (the
// user, 2026-12-05: "Luigi turned off in rom hacks. Same with halloween palette."): its
// own Luigi graphics, never the All-Stars art, and the Special World's passed look as on
// the SNES (the option's "on"). The settings stay as they are, for the unmodified game.
// Every frame, at start and after CHANGE ROM (the game's first frame with the new data).
static void ApplyGameOptions(void) {
  bool hack = Main_IsRomHack();
  g_smw_special_look_option = g_settings.special_look || hack;
  g_smw_luigi_allstars_option = g_settings.allstars_luigi && !hack;
}

// CHANGE ROM on the menu's GAME page (R12): the ROM picker over the paused game; the
// picked source is loaded in place of the current game data (LoadSource: the old data
// stays if it fails), and the game starts again from power-on with it, like a reset
// (States_Restart). The RomFS is opened again while the picker is up (the built-in data).
// True: another source was loaded.
bool Main_ChangeRom(char *msg, size_t msg_size) {
  msg[0] = 0;
  Mem_Log("change: picker opens");
  g_romfs_ready = R_SUCCEEDED(romfsInit());
  bool has_builtin = g_romfs_ready && FileExists("romfs:/smw_assets.dat");
  bool has_datafile = FileExists("smw_assets.dat");
  const char *rom = g_settings.rom;
  uint64 old_hash = DataHash(g_assets_data, g_assets_size);
  PickerSource picked;
  char path[sizeof(g_settings.rom)];
  g_changing = true;
  g_data_released = g_data_reloaded = g_data_none = false;
  bool ok = Picker_Run(kPickerMode_Change,
                       "The game restarts with the one you pick (save files stay). START: back to the menu.",
                       SourceOfSetting(rom) == kPickerSource_Rom && rom[0] ? rom : NULL, has_builtin,
                       has_datafile, LoadSource, &picked, path, sizeof(path));
  g_changing = false;
  if (!ok) {
    if (g_romfs_ready)
      romfsExit();
    g_romfs_ready = false;
    if (g_data_none) {  // nothing to go back to: the program ends (as quitting the picker at start)
      g_quit_now = true;
      return false;
    }
    // The data in use was loaded again after a failed load (LoadSource): the game from
    // power-on with it, the one before on the SAVE page's UNDO RESET.
    if (g_data_reloaded && !Video_Closing()) {
      g_rtl_game_info->initialize();
      States_Restart(true, msg, msg_size);
      ApplyGameOptions();
      snprintf(msg, msg_size, "COULDN'T LOAD THE OTHER ROM. GAME RESTARTED (SAVE PAGE: UNDO RESET)");
      Mem_Log("change: restarted with the one before");
      return true;
    }
    return false;
  }
  // The new data's save folder; another one (a hack, or back from one): its battery save
  // in place of the old game's (none there yet: empty, as on a new cartridge), so the
  // old game's files never show up in, or get written to, the other folder.
  if (UseSaveFolder()) {
    memset(g_sram, 0, g_sram_size);
    RtlReadSram();
  }
  if (g_romfs_ready)
    romfsExit();
  g_romfs_ready = false;
  RememberSource(picked, path);
  // What the game takes from the data at start (upstream's initialize: the Lunar Magic
  // flag; nothing else without a ROM), then the game from power-on. The same data again
  // (the same ROM picked, or the USA ROM for the built-in data): the SAVE page's UNDO
  // RESET still brings back the game from before; other data: no undo (the game's state
  // doesn't fit other levels).
  g_rtl_game_info->initialize();
  bool same = DataHash(g_assets_data, g_assets_size) == old_hash;
  States_Restart(same, msg, msg_size);
  Mem_Log("change: restarted");
  ApplyGameOptions();  // (a hack or not: the Luigi look and the Special World's)
  if (g_hack_note[0] && strstr(msg, "RESTARTED"))
    snprintf(msg, msg_size, "GAME RESTARTED. %s", g_hack_note);
  return true;
}

bool Main_IsRomHack(void) {
  return !Saves_IsUnmodifiedGame();  // the ROM inside the data isn't the unmodified game's
}

// Optional: Luigi's All-Stars graphics (assets/extract_luigi.py, format in its docstring).
// The data folder's luigi_assets.dat first (the menu's LUIGI ROM writes that one, also in
// a build with one inside), then the program's; neither: made from the All-Stars ROM if
// the search finds it on the SD card (luigi_rom_3ds.c). Missing or unusable: Luigi is the
// original palette swap and nothing else changes (the menu's LUIGI ROM can make it).
static void LoadLuigiAssets(void) {
  size_t length = 0;
  uint8 *data = ReadWholeFile("luigi_assets.dat", &length);
  if (!data && g_romfs_ready)
    data = ReadWholeFile("romfs:/luigi_assets.dat", &length);
  if (!data)
    data = LuigiRom_MakeAssets(&length);
  if (data && !LuigiRom_Use(data, length))
    printf("luigi_assets.dat is not usable; Luigi keeps his original look.\n");
}

MemBlk FindInAssetArray(int asset, int idx) {
  return FindIndexInMemblk((MemBlk){ g_asset_ptrs[asset], g_asset_sizes[asset] }, idx);
}

const uint8 *FindPtrInAsset(int asset, uint32 addr) {
  return FindAddrInMemblk((MemBlk){ g_asset_ptrs[asset], g_asset_sizes[asset] }, addr);
}

// ---------------------------------------------------------------------------
// Frame-time statistics (shown on the menu's debug page)

// The last frame that missed a vblank (present to present) and where its time went
// (DEBUG page, lines 16-18): the dips are single frames, which averages hide, and they
// stay on the page until the next one, so a photo can be taken any time.
typedef struct WorstFrame {
  uint64 period;                     // since the previous frame's present
  uint64 logic, ppu, present;        // this frame's game logic, PPU, GpuPpu_Draw
  uint64 wait, tex, early, frame_end;  // of present (GpuPpuStats)
  uint64 early_part[5], eye[2];
  // The time outside GpuPpu_Draw, game logic and PPU, split: M the previous frame's menu,
  // theme and settings work after its present (and the once-a-second stats), A the APT
  // check at the loop's top (aptMainLoop), I input, cheats and the rest before the PPU.
  uint64 o_menu, o_apt, o_input;
  float gpu;                         // GPU time of the frame before (what `wait` waited for)
  int vblanks;                       // vblanks since the previous frame (1: on time)
} WorstFrame;

typedef struct FrameStats {
  uint64 logic, ppu, present, busy_max;
  uint64 present_wait, present_tex;  // of present: C3D_FrameBegin's wait, texture writes
  uint64 present_early, present_gpu;  // the GPU's early start, Video_PresentGpu (incl. frame end)
  uint64 early_part[5], bottom_upload, eye[2];  // (GpuPpuStats: the EARLY line)
  float gpu_draw, gpu_draw_max;  // GPU time per frame (citro3d), ms
  uint64 window_start;
  int frames;        // frames drawn
  int logic_frames;  // game frames run (drawn + skipped)
  int gpu_frames;    // frames drawn by the GPU renderer
  int missed;        // drawn frames that took more than one vblank
  int tiles, tiles_max, flush_overflows;  // BG tiles decoded by the GPU renderer
} FrameStats;

static WorstFrame g_last_miss;     // (GPU renderer frames; period 0: none yet)
static uint64 g_last_miss_tick;
// Missed frames while the menu is hidden with LIVE off (no numbers drawn: the overlay's own
// cost left out), since it was last hidden that way; shown when the DEBUG page is back.
static int g_hidden_missed, g_hidden_frames;

static double TicksToMs(uint64 t);

static void PrintMissLines(void) {
  const WorstFrame *w = &g_last_miss;
  char hidden[24];
  snprintf(hidden, sizeof(hidden), "H%d/%dS", g_hidden_missed, g_hidden_frames / 60);
  if (!w->period) {
    Menu_DebugLine(16, "MISS -");
    Menu_DebugLine(17, "");
    Menu_DebugLine(18, "%s", hidden);
    return;
  }
  double other = TicksToMs(w->period) - TicksToMs(w->logic + w->ppu + w->present);
  Menu_DebugLine(16, "MISS %dS AGO %.1f MS %dVB GPU%.1f",
                 (int)(TicksToMs(svcGetSystemTick() - g_last_miss_tick) / 1000), TicksToMs(w->period),
                 w->vblanks, w->gpu);
  Menu_DebugLine(17, "G%.1f P%.1f W%.1f T%.1f S%.1f F%.1f B%.1f", TicksToMs(w->logic),
                 TicksToMs(w->ppu), TicksToMs(w->wait), TicksToMs(w->tex),
                 TicksToMs(w->early_part[0] + w->early_part[4]), TicksToMs(w->frame_end),
                 TicksToMs(w->early_part[2]));
  Menu_DebugLine(18, "O%.1f=M%.1f+A%.1f+I%.1f C%.1f/%.1f %s", other > 0 ? other : 0.0,
                 TicksToMs(w->o_menu), TicksToMs(w->o_apt), TicksToMs(w->o_input),
                 TicksToMs(w->eye[0]), TicksToMs(w->eye[1]), hidden);
}

// "MARIO START!" (and the other level-load messages): a SNES spends 40-42 frames loading
// the level with it on screen (measured with snes9x on the US ROM: 40 for Yoshi's Island 1,
// 42 for Yoshi's Island 2). The C version loads instantly, so hold the message as long.
bool g_smw_load_message_shown;
enum { kLoadMessageFrames = 41 };

// SNES slowdown that the C version doesn't have, where it changes how something looks
// (the overworld path reveal: smw_04.c). Extra frames to keep the picture on screen.
int g_smw_lag_frames;

#ifdef GPU_PPU_COMPARE
// make COMPARE_FROM=a COMPARE_TO=b: only in game frames a..b (every GPU frame there,
// unless COMPARE_EVERY is given too); e.g. start comparing once a test level is reached.
#ifndef GPU_PPU_COMPARE_FROM
#define GPU_PPU_COMPARE_FROM 0
#define GPU_PPU_COMPARE_TO 0x7fffffff
#ifndef GPU_PPU_COMPARE_EVERY
#define GPU_PPU_COMPARE_EVERY 20
#endif
#endif
#ifndef GPU_PPU_COMPARE_EVERY
#define GPU_PPU_COMPARE_EVERY 1
#endif
// Debug build (make COMPARE=1): every 60th GPU frame, also draw it with the CPU renderer,
// read the GPU result back and count differing pixels. Both images are written to
// sdmc:/3ds/smw3ds/compare/ (raw RGBA8 256x224; tools/emu/compare_view.py shows them).
static int g_compare_counter, g_compare_index;
static int g_cmp_diff_pixels, g_cmp_max_delta, g_cmp_rows_flipped;

static void CompareRenderers(enum DisplayMode mode) {
  static uint32 gpu_px[256 * 256];
  uint32 *buf = linearAlloc(256 * 256 * 4);
  if (!buf)
    return;
  GpuPpu_ReadBack(buf, 0);
  memcpy(gpu_px, buf, sizeof(gpu_px));
  static uint32 extra[2][256 * 256];
  GpuPpu_ReadBack(buf, 1);
  memcpy(extra[0], buf, sizeof(extra[0]));
  GpuPpu_ReadBack(buf, 2);
  memcpy(extra[1], buf, sizeof(extra[1]));
  linearFree(buf);
  PpuFast_RenderCapturedFrame(g_my_ppu);  // the CPU version into the CPU frame buffer
  const uint32 *cpu_px = (const uint32 *)Video_GetPixelBuffer();
  // The read-back may come out upside down; compare both ways and keep the better one.
  int best = -1;
  for (int flip = 0; flip < 2; flip++) {
    int diff = 0, maxd = 0;
    for (int y = 0; y < 224; y++) {
      const uint32 *g = &gpu_px[(flip ? 255 - y : y) * 256];
      const uint32 *c = &cpu_px[y * 256];
      for (int x = 0; x < 256; x++) {
        int d = 0;
        for (int sh = 8; sh < 32; sh += 8) {
          int dd = abs((int)(g[x] >> sh & 0xff) - (int)(c[x] >> sh & 0xff));
          if (dd > d) d = dd;
        }
        if (d > 16) diff++;
        if (d > maxd) maxd = d;
      }
    }
    if (best < 0 || diff < best) {
      best = diff;
      g_cmp_diff_pixels = diff, g_cmp_max_delta = maxd, g_cmp_rows_flipped = flip;
    }
  }
  mkdir("compare", 0755);
  char name[64];
  snprintf(name, sizeof(name), "compare/%03d_cpu.raw", g_compare_index);
  FILE *f = fopen(name, "wb");
  if (f) { fwrite(cpu_px, 4, 256 * 224, f); fclose(f); }
  snprintf(name, sizeof(name), "compare/%03d_gpu.raw", g_compare_index);
  f = fopen(name, "wb");
  if (f) {
    for (int y = 0; y < 224; y++)
      fwrite(&gpu_px[(g_cmp_rows_flipped ? 255 - y : y) * 256], 4, 256, f);
    fclose(f);
  }
  for (int e = 0; e < 2; e++) {
    snprintf(name, sizeof(name), "compare/%03d_%s.raw", g_compare_index, e ? "sub" : "obj");
    f = fopen(name, "wb");
    if (f) {
      for (int y = 0; y < 224; y++)
        fwrite(&extra[e][(g_cmp_rows_flipped ? 255 - y : y) * 256], 4, 256, f);
      fclose(f);
    }
  }
  snprintf(name, sizeof(name), "compare/%03d_bands.txt", g_compare_index);
  f = fopen(name, "w");
  if (f) { GpuPpu_DumpBands(f); GpuPpu_DumpSprites(f, g_my_ppu); fclose(f); }
  g_compare_index++;
  (void)mode;
}
#endif

// The 3DS top screen refreshes at ~59.83 Hz; the game runs one frame per refresh.
static const double kDisplayHz = 59.8261;

// GPU test (DEBUG page, RENDERER: TEST): the GPU renderer's frame with one part left out at
// a time (g_gpu_skip), each for kGpuTestFrames drawn frames; the GPU time per frame
// (citro3d's, of the previous frame) averaged after a warm-up. Shown on the DEBUG page.
// The difference to ALL is what that part costs. Best on a still scene.
static const struct { int skip; const char *name; } kGpuTests[] = {
  { 0, "ALL" }, { kGpuSkip_RightEye, "-REYE" }, { kGpuSkip_Pictures, "-PICS" },
  { kGpuSkip_Bottom, "-BOT" }, { kGpuSkip_Sub, "-SUB" }, { kGpuSkip_MainLayers, "-MAIN" },
  { kGpuSkip_Math, "-MATH" }, { kGpuSkip_DepthBlur, "-BLUR" },
  { kGpuTest_NoTopTransfer, "NOXF" }, { kGpuTest_NoTopTransfer | kGpuTest_VramTransfer, "VXF" },
  { kGpuTest_NoTopTransfer | kGpuTest_WideTransfer, "WXF" }, { kGpuTest_NoBottomTransfer, "BXF" },
};
// Every step without the GPU's early start: the GPU time is then the whole frame's, not
// only what is left after the CPU's last submit.
#define GPU_TEST_SKIP(i) (kGpuTests[i].skip | kGpuTest_NoEarlyStart)
enum { kGpuTestCount = sizeof(kGpuTests) / sizeof(kGpuTests[0]), kGpuTestWarmup = 10, kGpuTestFrames = 50 };
static struct {
  int step, frame;  // step -1: not running
  float sum[kGpuTestCount];
  bool done;
} GT = { .step = -1 };

void GpuTest_Start(void) {
  memset(&GT, 0, sizeof(GT));
  g_gpu_skip = GPU_TEST_SKIP(0);
}

bool GpuTest_Running(void) {
  return GT.step >= 0 && !GT.done;
}

static void GpuTest_Frame(float gpu_ms) {
  if (!GpuTest_Running())
    return;
  if (GT.frame >= kGpuTestWarmup)
    GT.sum[GT.step] += gpu_ms;
  if (++GT.frame < kGpuTestFrames)
    return;
  GT.frame = 0;
  if (++GT.step == kGpuTestCount) {
    GT.done = true;
    g_gpu_skip = 0;
  } else {
    g_gpu_skip = GPU_TEST_SKIP(GT.step);
  }
}

// Lines 15-17 of the DEBUG page while the test runs or after it: false = not shown.
static bool GpuTest_Lines(void) {
  if (GT.step < 0)
    return false;
  if (!GT.done) {
    Menu_DebugLine(15, "GPU TEST %d/%d: %s", GT.step + 1, (int)kGpuTestCount, kGpuTests[GT.step].name);
    Menu_DebugLine(16, "");
    Menu_DebugLine(17, "");
    return true;
  }
  char line[3][48] = { "", "", "" };
  for (int i = 0; i < kGpuTestCount; i++) {
    char item[16];
    snprintf(item, sizeof(item), "%s %.1f ", kGpuTests[i].name,
             GT.sum[i] / (kGpuTestFrames - kGpuTestWarmup));
    strncat(line[i / 4], item, sizeof(line[0]) - strlen(line[i / 4]) - 1);
  }
  for (int i = 0; i < 3; i++)
    Menu_DebugLine(15 + i, "%s", line[i]);
  return true;
}

static double TicksToMs(uint64 t) {
  return (double)t * 1000.0 / SYSCLOCK_ARM11;
}

// The debug page (menu_3ds.c draws it, one changed line per frame). Formatted once a
// second; the game state lines are read from the game's RAM.
static void PrintStats(FrameStats *s, bool is_new3ds, enum DisplayMode mode, bool audio_ok) {
  uint64 now = svcGetSystemTick();
  double window_ms = TicksToMs(now - s->window_start);
  double n = s->frames;
  uint64 audio = Audio_TakeBusyTicks();
  const uint8 *ram = g_snes->ram;

  Menu_DebugLine(0, "SMW 3DS V%s (%s) %s 3DS", g_smw3ds_version, g_smw3ds_git_rev,
                 is_new3ds ? "NEW" : "OLD");
  Menu_DebugLine(1, "FPS %6.2f  SPEED %3.0f%%  MISSED %d", n * 1000.0 / window_ms,
                 s->logic_frames * 1000.0 / window_ms / kDisplayHz * 100.0, s->missed);
  // (The SPC700 / DSP split of line 8, and an AddmusicK hack's 65816 routine per frame,
  // which runs inside GAME LOGIC.)
  uint32_t spc_block, dsp_block, drv_block, cpu65;
  Audio_TakeApuSplit(&spc_block, &dsp_block, &drv_block, &cpu65);
  if (g_amk_active)
    Menu_DebugLine(2, "GAME LOGIC   %6.2f MS 65816 %.2f", TicksToMs(s->logic) / s->logic_frames,
                   TicksToMs(cpu65) / s->logic_frames);
  else
    Menu_DebugLine(2, "GAME LOGIC   %6.2f MS", TicksToMs(s->logic) / s->logic_frames);
  Menu_DebugLine(3, "PPU RENDER   %6.2f MS", TicksToMs(s->ppu) / n);
  int core = Audio_GetCore();
  // Audio: the average per frame and the longest block (ms), the core, underruns since the
  // start (the output ran dry: a crackle or gap) and the fewest blocks queued ahead / the
  // queue's blocks (16.7 ms each). On the main core (MAIN) the times include nothing but
  // the work (the thread outranks the game); on core 1 also the waits of its time share.
  uint32_t audio_max, underruns, audio_wake;
  int ahead;
  Audio_TakeBlockStats(&audio_max, &ahead, &underruns, &audio_wake);
  if (!audio_ok)
    Menu_DebugLine(4, "AUDIO        %6.2f MS (NO DSP FIRMWARE)", TicksToMs(audio) / n);
  else
    Menu_DebugLine(4, "AUDIO %.2f MAX %.1f %s UND %u Q%d/%d", TicksToMs(audio) / n, TicksToMs(audio_max),
                   core == 1 ? "CORE1" : core == 2 ? "CORE2" : "MAIN",
                   (unsigned)underruns, ahead,
                   Audio_GetBufferCount());
  // W: waiting for the previous frame's GPU drawing and the frame pacing (C3D_FrameBegin);
  // T: texture writes; E: starting the GPU early (3D: flush, split, queue run); P: the
  // pictures, bottom screen and frame end (Video_PresentGpu); the rest builds the layers'
  // GPU commands.
  Menu_DebugLine(5, "PRESENT %5.2f W%.1f T%.1f E%.1f P%.1f", TicksToMs(s->present) / n,
                 TicksToMs(s->present_wait) / n, TicksToMs(s->present_tex) / n,
                 TicksToMs(s->present_early) / n, TicksToMs(s->present_gpu) / n);
  // (Budget 16.7 ms.) LOCK WAIT: the game thread's longest wait for a lock the audio
  // thread held (ms; only expected at a song change).
  double lock_wait = TicksToMs(Audio_TakeGameLockWait());
  Menu_DebugLine(6, "BUSY MAX     %6.2f MS LOCK WAIT %.1f", TicksToMs(s->busy_max), lock_wait);
  Menu_DebugLine(7, "GPU DRAWING  %6.2f MS, MAX %.2f", s->gpu_draw / n, s->gpu_draw_max);
  // MENU: the menu's longest drawing (ms). WAKE: the audio thread's longest wait for its
  // core after ndsp asked for more (ms). SPC, DSP: the SPC700's and the DSP's work per
  // 534-sample block (ms; sampled, without waits: the split of AUDIO's MAX on hardware;
  // SPC - with the C sound player, which isn't timed).
  double wake = TicksToMs(audio_wake);
  char spc_text[8] = "-";
  if (spc_block)
    snprintf(spc_text, sizeof(spc_text), "%.2f", TicksToMs(spc_block));
  // With an AddmusicK hack, C: its engine's work in C per block (smw_amk_driver.c; SPC is
  // then only the ticks the SPC700 still runs: song uploads, unknown engines), in place
  // of MENU; at the end which engine plays (1.0.8 etc.: that AddmusicK version in C; SPC700:
  // an engine the C driver doesn't know; ?: not known yet; OFF: [Sound] AmkDriver = spc700).
  if (g_amk_active)
    Menu_DebugLine(8, wake < 100 ? "WAKE %.1f SPC %s C %.2f DSP %.2f %s" : "WAKE %.0f SPC %s C %.2f DSP %.2f %s",
                   wake, spc_text, TicksToMs(drv_block), TicksToMs(dsp_block),
                   g_amk_driver_mode ? AmkDrv_Status() : "OFF");
  else
    Menu_DebugLine(8, wake < 100 ? "MENU %.1f WAKE %.1f SPC %s DSP %.2f" : "MENU %.1f WAKE %.0f SPC %s DSP %.2f",
                   Menu_TakeDrawMaxMs(), wake, spc_text, TicksToMs(dsp_block));
  // APU: which compiled copy of the SPC700 + DSP code runs (AUTO: OS with an AddmusicK
  // hack, else O3; [Sound] ApuCode).
  static const char *const kApuCode[] = { "O3", "O2", "OS" };
  Menu_DebugLine(9, "RENDERER GPU %d%% CPU %d%% %s APU %s", s->gpu_frames * 100 / s->frames,
                 100 - s->gpu_frames * 100 / s->frames, mode == kDisplayMode_Original ? "ORIG" : mode == kDisplayMode_Stretched ? "STRETCH" : "WIDE",
                 kApuCode[Audio_GetApuCode()]);
  // While the GPU renderer draws: E split into S (GPU started after the sprites / after
  // the left eye), L (left picture), B (bottom screen; U its UI upload), S (GPU started
  // after those), and C: the CPU time of building each eye's commands.
  if (g_gpu_ppu_stats.fail_reason && *g_gpu_ppu_stats.fail_reason)
    Menu_DebugLine(10, "CPU BECAUSE: %s", g_gpu_ppu_stats.fail_reason);
  else
    Menu_DebugLine(10, "E S%.1f/%.1f L%.1f B%.1f U%.1f S%.1f C%.1f/%.1f", TicksToMs(s->early_part[0]) / n,
                   TicksToMs(s->early_part[4]) / n, TicksToMs(s->early_part[1]) / n, TicksToMs(s->early_part[2]) / n,
                   TicksToMs(s->bottom_upload) / n, TicksToMs(s->early_part[3]) / n,
                   TicksToMs(s->eye[0]) / n, TicksToMs(s->eye[1]) / n);
  Menu_DebugLine(11, "TILES %d/S MAX %d OVF %d", s->tiles, s->tiles_max, s->flush_overflows);
  Menu_DebugLine(12, "BANDS %d SPRITES %d CALLS %d/FRAME", g_gpu_ppu_stats.bands,
                 g_gpu_ppu_stats.sprite_quads, s->frames ? g_gpu_draw_calls / s->frames : 0);
  g_gpu_draw_calls = 0;
  Menu_DebugLine(13, "FREE KB: HEAP %u LINEAR %u VRAM %u", (unsigned)(Mem_HeapFree() / 1024),
                 (unsigned)(linearSpaceFree() / 1024), (unsigned)(vramSpaceFree() / 1024));
  char stereo[32];
  Stereo_Describe(stereo, sizeof(stereo));
  // GPU fill, K pixels per frame: all = sprites/mosaic + eyes' pictures + top screen +
  // bottom screen (the last four: GPU renderer frames only).
  unsigned nf = s->frames ? (unsigned)s->frames * 1000 : 1;
  Menu_DebugLine(14, "%s FILL %u=%u+%u+%u+%u", stereo, (unsigned)(g_gpu_fill / nf),
                 (unsigned)(g_gpu_fill_part[kFill_Prep] / nf), (unsigned)(g_gpu_fill_part[kFill_Eyes] / nf),
                 (unsigned)(g_gpu_fill_part[kFill_Screen] / nf), (unsigned)(g_gpu_fill_part[kFill_Bottom] / nf));
  g_gpu_fill = 0;
  memset(g_gpu_fill_part, 0, sizeof(g_gpu_fill_part));
  // Game state (RAM addresses: src/variables.h). (The GPU test's results instead, once run.)
  // Lines 16-18: the last frame that missed a vblank (WorstFrame): when, its length in ms
  // and vblanks, the GPU time it waited for; G game logic, P PPU, O the rest outside
  // GpuPpu_Draw (menu, bottom UI, previous frame's tail), W that wait, T textures, S GPU
  // starts before the bottom screen, F the frame end; B bottom screen, S start after it,
  // C each eye's commands; and the misses while hidden with LIVE off. (SD write errors,
  // when there are any, in line 15's place.)
  if (!GpuTest_Lines()) {
    if (BgWrite_Failures())
      Menu_DebugLine(15, "SD WRITE ERRORS %d", BgWrite_Failures());
    else
      Menu_DebugLine(15, "MODE %02X LEVEL %02X MAP %d X %04X Y %04X", ram[0x100], ram[0x13BF],
                     ram[0x1F11], ram[0x94] | ram[0x95] << 8, ram[0x96] | ram[0x97] << 8);
    PrintMissLines();
  }
#ifdef GPU_PPU_COMPARE
  Menu_DebugLine(19, "GPU VS CPU: %d PX DIFFER, MAX %d%s", g_cmp_diff_pixels, g_cmp_max_delta,
                 g_cmp_rows_flipped ? " (FLIPPED)" : "");
#endif
#ifdef PPU_FAST_PROFILE
  // Replaces the lines from row 8 on: only the PROFILE=1 build has these.
  static const char *const kStage[kPpuProf_Count] = {
    "SPRITES", "MAIN BG", "SUB BG", "COMPOSE", "FRAME+HDMA", "GPU BANDS", "GPU DIFF",
    "GPU TILES", "GPU MODE7", "GPU SPRITE", "GPU CMDS", " OBJ", " EYES", "GPU PRESENT", "  BG1", "  BG2", "  BG3", "  OBJ ETC",
    " T UPDATE", " T VISIBLE", " T FILL", " T ATLAS", " T FLUSH" };
  // Every stage also to profile.txt in the data folder (one line per 60 frames), which
  // has room for all of them: only if the file exists at start (tools/emu-test.sh makes
  // it for PROFILE=1 runs). On a 3DS an SD write stalls a frame or two, which would show
  // as missed frames in every scene (2026-11-18).
  static int log_to_file = -1;
  if (log_to_file < 0) {
    FILE *f = fopen(SMW3DS_DATA_DIR "/profile.txt", "r");
    log_to_file = f != NULL;
    if (f)
      fclose(f);
  }
  if (log_to_file) {
    FILE *pf = fopen(SMW3DS_DATA_DIR "/profile.txt", "a");
    if (pf) {
      if (g_amk_active)  // AddmusicK: which engine plays (smw_amk_driver.c), ticks in C / on the SPC700
        fprintf(pf, "AMK=%s TC=%u TS=%u ", g_amk_driver_mode ? AmkDrv_Status() : "OFF",
                (unsigned)g_amk_drv_stats.ticks_c, (unsigned)g_amk_drv_stats.ticks_emulated);
      fprintf(pf, "mode %02X FPS=%.2f MISSED=%d AUDIO=%.2f MAX=%.2f UND=%u Q=%d/%d WAKE=%.1f SPC=%.2f C=%.2f DSP=%.2f A65=%.2f LOGIC=%.2f BUSYMAX=%.2f LOCKW=%.2f",
              ram[0x100], n * 1000.0 / window_ms, s->missed, TicksToMs(audio) / n,
              TicksToMs(audio_max), (unsigned)underruns, ahead, Audio_GetBufferCount(), wake,
              TicksToMs(spc_block), TicksToMs(drv_block), TicksToMs(dsp_block), TicksToMs(cpu65) / s->logic_frames,
              TicksToMs(s->logic) / s->logic_frames, TicksToMs(s->busy_max), lock_wait);
      {  // a hack's UberASM / patched routines on the emulated 65816 (smw_uberasm.c)
        extern uint32 g_uber_prof_ticks, g_uber_prof_steps;
        static uint32 last_ticks, last_steps;
        uint32 ticks = g_uber_prof_ticks - last_ticks, steps = g_uber_prof_steps - last_steps;
        last_ticks = g_uber_prof_ticks, last_steps = g_uber_prof_steps;
        fprintf(pf, " U65=%.3f UI=%u UNS=%.0f", TicksToMs(ticks) / s->logic_frames, steps / s->logic_frames,
                steps ? TicksToMs(ticks) * 1e6 / steps : 0.0);
        // the "no more sprite tile limits" patch's routine, decoded and run in C (not in U65)
        extern uint32 g_uber_prof_oam_ticks, g_uber_prof_oam_steps;
        static uint32 last_oam_ticks, last_oam_steps;
        uint32 oticks = g_uber_prof_oam_ticks - last_oam_ticks, osteps = g_uber_prof_oam_steps - last_oam_steps;
        last_oam_ticks = g_uber_prof_oam_ticks, last_oam_steps = g_uber_prof_oam_steps;
        fprintf(pf, " UOAM=%.3f UOAMI=%u", TicksToMs(oticks) / s->logic_frames, osteps / s->logic_frames);
        // Sprite Tool / PIXI custom sprites (smw_custom_sprites.c; part of U65 and UI)
        extern uint32 g_uber_prof_cs_ticks, g_uber_prof_cs_steps;
        static uint32 last_cs_ticks, last_cs_steps;
        uint32 cticks = g_uber_prof_cs_ticks - last_cs_ticks, csteps = g_uber_prof_cs_steps - last_cs_steps;
        last_cs_ticks = g_uber_prof_cs_ticks, last_cs_steps = g_uber_prof_cs_steps;
        fprintf(pf, " UCS=%.3f UCSI=%u", TicksToMs(cticks) / s->logic_frames, csteps / s->logic_frames);
        // a patch's code at the game's player/item/projectile places (smw_hack_sites.c; part of U65 and UI)
        extern uint32 g_uber_prof_hs_ticks, g_uber_prof_hs_steps;
        static uint32 last_hs_ticks, last_hs_steps;
        uint32 hticks = g_uber_prof_hs_ticks - last_hs_ticks, hsteps = g_uber_prof_hs_steps - last_hs_steps;
        last_hs_ticks = g_uber_prof_hs_ticks, last_hs_steps = g_uber_prof_hs_steps;
        fprintf(pf, " UHS=%.3f UHSI=%u", TicksToMs(hticks) / s->logic_frames, hsteps / s->logic_frames);
      }
      for (int i = 0; i < kPpuProf_Count; i++)
        fprintf(pf, " %s=%.2f", kStage[i], TicksToMs(g_ppu_fast_profile[i]) / n);
      fprintf(pf, " TILES/S=%d MAX=%d BANDS=%d\n", s->tiles, s->tiles_max, g_gpu_ppu_stats.bands);
      fclose(pf);
    }
  }
  // Only the stages that took time (the CPU renderer's are 0 with the GPU renderer's).
  // The per-pass buckets (BG1, BG2, BG3, the rest) share the last row.
  int row = 8;
  for (int i = 0; i < kPpuProf_PassBg1; i++) {
    if (g_ppu_fast_profile[i] && row < kMenuDebugLines - 1)
      Menu_DebugLine(row++, " PPU %-10s %6.2f MS", kStage[i], TicksToMs(g_ppu_fast_profile[i]) / n);
    g_ppu_fast_profile[i] = 0;
  }
  Menu_DebugLine(row++, " PASS BG1 %.2f BG2 %.2f BG3 %.2f +%.2f",
                 TicksToMs(g_ppu_fast_profile[kPpuProf_PassBg1]) / n, TicksToMs(g_ppu_fast_profile[kPpuProf_PassBg2]) / n,
                 TicksToMs(g_ppu_fast_profile[kPpuProf_PassBg3]) / n, TicksToMs(g_ppu_fast_profile[kPpuProf_PassOther]) / n);
  for (int i = kPpuProf_PassBg1; i < kPpuProf_Count; i++)
    g_ppu_fast_profile[i] = 0;
  while (row < kMenuDebugLines)
    Menu_DebugLine(row++, "");
#endif

  memset(s, 0, sizeof(*s));
  s->window_start = now;
}

// ---------------------------------------------------------------------------

static void InitConfigDefaults(void) {
  memset(&g_config, 0, sizeof(g_config));
  g_config.new_renderer = true;
  g_config.no_sprite_limits = true;
  g_config.enable_audio = true;
  g_config.audio_freq = 32000;
  g_config.audio_channels = 2;
  g_config.audio_samples = 512;
  g_config.enable_gamepad[0] = true;
}

// Save-state hotkeys (input_3ds.c decides when one was pressed).
static void HandleHotkey(int hotkey) {
  Settings *s = &g_settings;
  char msg[48];
  switch (hotkey) {
  case kHotkey_SaveState:
    States_Save(s->state_slot, msg, sizeof(msg));
    break;
  case kHotkey_LoadState:
    States_Load(s->state_slot, msg, sizeof(msg));
    break;
  case kHotkey_SlotDown:
  case kHotkey_SlotUp:
    s->state_slot += hotkey == kHotkey_SlotUp ? 1 : -1;
    s->state_slot = s->state_slot < 1 ? kStateSlots : s->state_slot > kStateSlots ? 1 : s->state_slot;
    snprintf(msg, sizeof(msg), "STATE SLOT %d", s->state_slot);
    Settings_Changed();
    break;
  default:
    return;
  }
  Menu_ShowMessage(msg);
  Menu_Redraw();  // the STATES page shows the slot and its date
}

// smw.ini [Menu] TestPoke = N:ADDR=VAL,... (tests only, e.g. tools/emu-test.sh uberhack's
// UBER_POKE): WRAM byte ADDR (hex) = VAL (hex) before the Nth game frame in a level (game
// mode $14), e.g. 300:1426=1 a message box, 300:71=9 a death.
static void TestPoke_BeforeFrame(uint8 *ram) {
  static int level_frames;
  if (ram[0x100] != 0x14)
    return;
  level_frames++;
  for (const char *p = g_settings.test_poke; *p;) {
    char *e;
    long n = strtol(p, &e, 10);
    if (*e != ':')
      break;
    unsigned long adr = strtoul(e + 1, &e, 16);
    if (*e != '=')
      break;
    unsigned long val = strtoul(e + 1, &e, 16);
    if (n == level_frames && adr < 0x20000)
      ram[adr] = (uint8)val;
    if (*e != ',')
      break;
    p = e + 1;
  }
}

int main(int argc, char **argv) {
  (void)argc, (void)argv;

  gfxInitDefault();
  consoleInit(GFX_BOTTOM, NULL);
  g_gfx_ready = true;
  PrintVersion();  // on screen during start-up and on any error screen

  bool is_new3ds = false;
  APT_CheckNew3DS(&is_new3ds);
  osSetSpeedupEnable(true);  // 804 MHz + L2 cache on New 3DS; no effect on Old 3DS

  // The data folder holds smw.ini and saves/ (saves_3ds.c: per ROM) (and smw_assets.dat for builds without the
  // game data inside). Made on the first start, so installing needs only the .3dsx/.cia.
  MkDir("sdmc:/3ds");
  MkDir(SMW3DS_DATA_DIR);
  if (chdir(SMW3DS_DATA_DIR) != 0)
    Die("Can't open or create the folder\n" SMW3DS_DATA_DIR " on the SD card.");

  Mem_SimulateConsole();
  Mem_Log("start");
  Audio_InitLock();
  InitConfigDefaults();
  Settings_SetNew3ds(is_new3ds);
  Settings_Load();   // smw.ini (with the ROM picked last)
  g_uber_off = g_settings.uberasm_off;
  g_cblk_off = g_settings.custom_blocks_off;
  g_amk_c_off = g_settings.amk_c_off;
#ifdef CPU_DECODE_CACHE
  g_cpu_dc_off = g_settings.cpu_cache_off;
#endif
#ifdef SPC_DECODE_CACHE
  g_spc_dc_off = g_settings.spc_cache_off;
#endif
#ifdef DMA_FAST
  g_dma_fast_off = g_settings.dma_fast_off;
#endif
  // SELECT held while the game starts: the ROM picker, whatever was picked before.
  hidScanInput();
  bool force_picker = (hidKeysHeld() & KEY_SELECT) != 0;
  if (!Video_Init())  // (the ROM picker draws with the GPU)
    Die("Failed to initialise the GPU.");
  g_romfs_ready = R_SUCCEEDED(romfsInit());  // fails if this build has no RomFS
  if (!LoadAssets(force_picker)) {
    if (g_romfs_ready)
      romfsExit();
    Video_Shutdown();
    gfxExit();
    return 0;
  }
  UseSaveFolder();    // (before Luigi: no extraction for a hack)
  LoadLuigiAssets();
  if (g_romfs_ready)
    romfsExit();  // both files are read into memory and stay there
  Ui_Init();         // the menu font, from the assets
  BgWrite_Init();

  // Always run only the C reimplementation. Passing no ROM puts the runtime in RM_MINE,
  // even if smw_assets.dat was built with the ROM included.
  if (SnesInit(NULL, 0) == NULL)
    Die("Failed to initialise the game.");

  bool gpu_ppu_ok = GpuPpu_Init();
  if (!gpu_ppu_ok)
    printf("GPU renderer unavailable, using the CPU renderer.\n");
  PpuBeginDrawing(g_snes->ppu, Video_GetPixelBuffer(), Video_GetPixelPitch(), 0);
  PpuBeginDrawing(g_my_ppu, Video_GetPixelBuffer(), Video_GetPixelPitch(), 0);

  g_spc_player = SmwSpcPlayer_Create();
  g_spc_player->initialize(g_spc_player);
  g_ppu_fast_capture = true;  // record lines during the frame, draw at the end

  RtlReadSram();  // from the save folder (UseSaveFolder made it)

  Audio_SetCoreChoice(g_settings.audio_core);  // ([Sound] AudioCore, a test: AUTO by default)
  g_amk_driver_mode = g_settings.amk_driver_c;  // ([Sound] AmkDriver, a test: C by default)
  Audio_SetApuCode(g_settings.apu_code);        // ([Sound] ApuCode, a test: AUTO by default)
  bool audio_ok = Audio_Init();

  States_Init();
  Video_SetSmooth(g_settings.smooth);
  Audio_SetVolume(g_settings.sound ? g_settings.volume : 0);
  Audio_SetMix(g_settings.music_volume, g_settings.sfx_volume);
  Menu_Init();
  g_menu_active = true;
  Watchdog_Start(g_snes->ram);
  if (!audio_ok)
    Menu_ShowMessage("NO SOUND: DSP FIRMWARE MISSING");
  else if (g_hack_note[0])
    Menu_ShowMessage(g_hack_note);

  ApplyGameOptions();  // (before the first frame)
  Mem_Log("game: first frame");
  FrameStats stats = { 0 };
  stats.window_start = svcGetSystemTick();
  bool quit = false;

  // Frame pacing with frame skipping. The game logic must run once per display refresh
  // to play at the right speed. When drawing a frame takes longer than one refresh
  // (Old 3DS in busy scenes), extra game frames are run without drawing them, so the
  // game keeps full speed and only the picture rate drops (e.g. to 30 fps).
  // Like upstream's turbo mode, skipped frames don't run the PPU at all.
  //
  // The clock is the top screen's vblank counter: one game frame is due per vblank. (An
  // earlier version timed this with the CPU tick counter and an assumed refresh rate; on
  // hardware that drifted against the real vblanks and skipped frames it didn't need to.)
  const int kMaxSkippedInARow = 3;
  u32 vblank_base = C3D_FrameCounter(0);  // vblank count at which game frame 0 was due
  u32 logic_frames = 0;

  u32 last_vblank = 0;
  int paused_mode = -1, paused_smooth = -1;

  uint64 t_end_prev = 0, t3_prev = 0;  // (the previous frame's: WorstFrame's O split)
  while (!quit && aptMainLoop()) {
    uint64 t_body = svcGetSystemTick();
    hidScanInput();
    u32 held = hidKeysHeld(), down = hidKeysDown();

    // Menu open: the game is paused and the menu has the buttons.
    if (Menu_IsOpen()) {
      if (Input_Capturing()) {  // assigning a button: the input module collects it
        int unused;
        Input_Update(held, &unused);
      }
      if (Menu_Update(down, held))
        quit = true;
      Settings_Update();
      // CHANGE ROM left no game data (Main_ChangeRom), or the program was closed while the
      // ROM picker had the screen (its loop saw it): out now, before a frame or a wait for a
      // vblank, which would never end (the GPU is the HOME Menu's).
      if (g_quit_now || Video_Closing())
        break;
      if (Menu_IsOpen()) {
        // Show display-mode changes on the paused picture (drawn again from the
        // captured frame by the CPU renderer; same pixels as the GPU one).
        if (paused_mode != g_settings.display_mode || paused_smooth != g_settings.smooth) {
          if (paused_mode >= 0) {
            PpuFast_RenderCapturedFrame(g_my_ppu);
            Video_Present((enum DisplayMode)g_settings.display_mode);
          }
          paused_mode = g_settings.display_mode, paused_smooth = g_settings.smooth;
        }
        // The menu changed: a frame with only the bottom screen (it paces to vblank).
        if (Ui_ScreenChanged())
          Video_PresentBottomOnly();
        else
          gspWaitForVBlank();
      } else {
        // Back to the game: from now on, without catching up on the paused time, and
        // without the buttons that closed the menu.
        Input_SwallowHeld(held);
        vblank_base = C3D_FrameCounter(0) - logic_frames;
        last_vblank = 0;
        memset(&stats, 0, sizeof(stats));
        stats.window_start = svcGetSystemTick();
        paused_mode = -1;
      }
      t_end_prev = t3_prev = 0;
      continue;
    }

    int hotkey;
    uint32 joypad = Input_Update(held, &hotkey);
    if (hotkey >= 0)
      HandleHotkey(hotkey);
    enum DisplayMode mode = (enum DisplayMode)g_settings.display_mode;
    // Widescreen: the game widens its view (smw_wide.h) only while the GPU renderer has
    // its wide targets (the CPU renderer draws the SNES's 256 pixels).
    g_wide_setting = mode == kDisplayMode_Widescreen && gpu_ppu_ok && g_settings.gpu_renderer &&
                     GpuPpu_SetWideTargets(true);
    if (!g_wide_setting && gpu_ppu_ok)
      GpuPpu_SetWideTargets(false);

    uint64 logic_ticks = 0;
    Watchdog_FrameBegin();
    for (int skipped = 0;; skipped++) {
      uint64 a = svcGetSystemTick();
#ifdef SMW3DS_TEST_LEVEL
      {
        // test_level.txt in the data folder (hex) overrides the build's level, so one
        // test build reaches any level (tools/emu-test.sh RUN_LEVEL=...).
        static int test_level = -1;
        if (test_level < 0) {
          test_level = SMW3DS_TEST_LEVEL;
          FILE *f = fopen(SMW3DS_DATA_DIR "/test_level.txt", "r");
          unsigned v;
          if (f && fscanf(f, "%x", &v) == 1)
            test_level = (int)v;
          if (f)
            fclose(f);
        }
        TestLevel_BeforeFrame(g_snes->ram, test_level);
      }
#endif
#ifdef SMW3DS_TEST_EXIT
      TestExit_BeforeFrame(g_snes->ram, SMW3DS_TEST_EXIT);
#endif
#ifdef SMW3DS_TEST_OW
      TestOverworld_BeforeFrame(g_snes->ram, SMW3DS_TEST_OW);
#endif
#ifdef SMW3DS_TEST_SUBMAP
      TestSubmap_BeforeFrame(g_snes->ram);
#endif
#ifdef SMW3DS_TEST_POWERUP
      TestPowerup_BeforeFrame(g_snes->ram, SMW3DS_TEST_POWERUP);
#endif
#ifdef SMW3DS_TEST_MIDWAY
      TestMidway_BeforeFrame(g_snes->ram);
#endif
#ifdef SMW3DS_TEST_RIDE
      TestRide_BeforeFrame(g_snes->ram, SMW3DS_TEST_RIDE);
#endif
      Cheats_BeforeFrame(g_snes->ram[0x100]);
      if (g_settings.test_poke[0])
        TestPoke_BeforeFrame(g_snes->ram);
#ifdef SMW3DS_TEST_HANG
      // An endless loop in game frame SMW3DS_TEST_HANG (the watchdog's test, emu-test.sh hang).
      if (logic_frames == SMW3DS_TEST_HANG)
        for (volatile int forever = 1; forever;) {}
#endif
#ifdef SMW3DS_TEST_FLY
      RtlRunFrame(TestFly_Input(g_snes->ram, joypad) | 1u << 30);
#else
      RtlRunFrame(joypad | 1u << 30);  // bit 30: controller 1 connected
#endif
      uint64 b = svcGetSystemTick();
      logic_ticks += b - a;
      logic_frames++;
      stats.logic_frames++;
      if (logic_frames % 3600 == 0)
        Mem_Log("game: minute %d", (int)(logic_frames / 3600));
      if (!audio_ok)
        Audio_PumpWithoutOutput();
      // Frames due so far; run more (undrawn) only if we're a whole frame behind.
      int32 behind = (int32)(C3D_FrameCounter(0) - vblank_base - logic_frames);
      if (behind < 1 || skipped == kMaxSkippedInARow || g_smw_lag_frames)
        break;
    }
    uint64 t1 = svcGetSystemTick();
    g_rtl_game_info->draw_ppu_frame();
    Watchdog_FrameEnd();
#ifdef PPU_FAST_PROFILE
    g_ppu_fast_profile[kPpuProf_DrawFrame] += svcGetSystemTick() - t1;
#endif
    Stereo_BeginFrame(g_snes->ram);  // 3D slider and depth rules for this frame
    bool gpu = gpu_ppu_ok && g_settings.gpu_renderer && GpuPpu_Prepare(g_my_ppu);
    if (!gpu)
      PpuFast_RenderCapturedFrame(g_my_ppu);
    uint64 t2 = svcGetSystemTick();
    if (gpu)
      GpuPpu_Draw(mode);
    else
      Video_Present(mode);
    stats.gpu_frames += gpu;
    if (gpu) {
      stats.present_wait += g_gpu_ppu_stats.wait_ticks;
      stats.present_tex += g_gpu_ppu_stats.tex_ticks;
      stats.present_early += g_gpu_ppu_stats.early_ticks;
      stats.present_gpu += g_gpu_ppu_stats.present_ticks;
      for (int i = 0; i < 5; i++)
        stats.early_part[i] += g_gpu_ppu_stats.early_part[i];
      stats.bottom_upload += g_gpu_ppu_stats.bottom_upload_ticks;
      stats.eye[0] += g_gpu_ppu_stats.eye_ticks[0], stats.eye[1] += g_gpu_ppu_stats.eye_ticks[1];
      stats.tiles += g_gpu_ppu_stats.tiles_decoded;
      stats.tiles_max = IntMax(stats.tiles_max, g_gpu_ppu_stats.tiles_decoded);
      stats.flush_overflows += g_gpu_ppu_stats.flush_overflow;
    }
#ifdef GPU_PPU_COMPARE
#ifdef GPU_PPU_COMPARE_IN_AIR
    // Compare every GPU frame while the player is in the air in a level (jumps, cape
    // flight), and log each such frame's renderer to compare/log.txt.
    if (g_snes->ram[0x100] == 0x14 && (g_snes->ram[0x72] || g_snes->ram[0x1407])) {
      mkdir("compare", 0755);
      FILE *lf = fopen("compare/log.txt", "a");
      if (lf) {
        fprintf(lf, "%d idx %d %s %s pose %02x fly %d\n", (int)logic_frames,
                gpu ? g_compare_index : -1, gpu ? "gpu" : "cpu", gpu ? "" : g_gpu_ppu_stats.fail_reason,
                g_snes->ram[0x13E0], g_snes->ram[0x1407]);
        fclose(lf);
      }
      if (gpu)
        CompareRenderers(mode);
    }
#else
    // Every GPU_PPU_COMPARE_EVERY-th GPU frame within game frames FROM..TO.
    if (gpu && logic_frames >= GPU_PPU_COMPARE_FROM && logic_frames <= GPU_PPU_COMPARE_TO &&
        ++g_compare_counter % GPU_PPU_COMPARE_EVERY == 0)
      CompareRenderers(mode);
#endif
    {
      // Per-frame log in the emulator's log (svcOutputDebugString), for the harness.
      char msg[96];
      int len = snprintf(msg, sizeof(msg), "frame %d renderer %s %s", (int)logic_frames,
                         gpu ? "gpu" : "cpu", gpu ? "" : g_gpu_ppu_stats.fail_reason);
      svcOutputDebugString(msg, len);
    }
#endif
    uint64 t3 = svcGetSystemTick();

    // Frames to keep this picture on screen without running the game: the level-load
    // message, or SNES lag that is part of an animation. Not counted as missed frames.
    int hold = g_smw_lag_frames;
    g_smw_lag_frames = 0;
    if (g_smw_load_message_shown) {
      g_smw_load_message_shown = false;
      hold = kLoadMessageFrames - 1;
    }
    if (hold) {
      for (int i = 0; i < hold && aptMainLoop(); i++)
        gspWaitForVBlank();
      vblank_base = C3D_FrameCounter(0) - logic_frames;
    }

    // Re-anchor: if we're ahead (only possible right after start) or hopelessly behind
    // (e.g. after the HOME menu), continue from now instead of catching up.
    int32 behind = (int32)(C3D_FrameCounter(0) - vblank_base - logic_frames);
    if (behind < 0 || behind > 8)
      vblank_base = C3D_FrameCounter(0) - logic_frames;

    stats.logic += logic_ticks;
    stats.ppu += t2 - t1;
    stats.present += t3 - t2;
    float gpu_ms = C3D_GetDrawingTime();  // GPU time of the previous frame
    if (gpu)
      GpuTest_Frame(gpu_ms);
    stats.gpu_draw += gpu_ms;
    if (gpu_ms > stats.gpu_draw_max)
      stats.gpu_draw_max = gpu_ms;
    if (logic_ticks + (t2 - t1) > stats.busy_max)
      stats.busy_max = logic_ticks + (t2 - t1);
    {
      u32 vb = C3D_FrameCounter(0);
      bool last_vblank_before = last_vblank != 0;
      int vblanks = last_vblank ? (int)(vb - last_vblank) : 0;
      if (last_vblank && vb - last_vblank > 1 + (u32)hold)
        stats.missed += vb - last_vblank - 1 - hold;
      last_vblank = vb;
      // A missed frame (WorstFrame). Not across held frames (load message, SNES lag: they
      // wait on purpose) or a pause (menu, HOME: more than 5 vblanks).
      static uint64 prev_t3;
      uint64 period = prev_t3 ? t3 - prev_t3 : 0;
      prev_t3 = hold ? 0 : t3;
      bool hidden = !Menu_IsOpen() && !g_settings.debug_live;
      static bool was_hidden;
      if (hidden && !was_hidden)
        g_hidden_missed = g_hidden_frames = 0;
      was_hidden = hidden;
      if (hidden) {
        g_hidden_frames++;
        if (last_vblank_before && vblanks > 1 + hold && vblanks <= 5)
          g_hidden_missed += vblanks - 1 - hold;
      }
      if (gpu && period && !hold && vblanks >= 2 && vblanks <= 5) {
        g_last_miss_tick = svcGetSystemTick();
        WorstFrame *w = &g_last_miss;
        w->period = period, w->vblanks = vblanks, w->gpu = gpu_ms;
        w->logic = logic_ticks, w->ppu = t2 - t1, w->present = t3 - t2;
        w->wait = g_gpu_ppu_stats.wait_ticks, w->tex = g_gpu_ppu_stats.tex_ticks;
        w->early = g_gpu_ppu_stats.early_ticks, w->frame_end = g_gpu_ppu_stats.present_ticks;
        memcpy(w->early_part, g_gpu_ppu_stats.early_part, sizeof(w->early_part));
        memcpy(w->eye, g_gpu_ppu_stats.eye_ticks, sizeof(w->eye));
        w->o_menu = t_end_prev && t3_prev ? t_end_prev - t3_prev : 0;
        w->o_apt = t_end_prev ? t_body - t_end_prev : 0;
        w->o_input = t1 - t_body > logic_ticks ? t1 - t_body - logic_ticks : 0;
      }
    }
    if (++stats.frames == 60) {
      PrintStats(&stats, is_new3ds, mode, audio_ok);
      // The audio work split (line 8) costs a little: only while it's on screen.
#ifdef PPU_FAST_PROFILE
      Audio_SetProfiling(true);
#else
      Audio_SetProfiling(Menu_StatsShown());
#endif
    }

    // Bottom screen and settings, after the frame is on its way.
    Menu_SetSpecialWorldUnlocked((g_snes->ram[0x1EA2 + 73] & 0x80) != 0);
    Menu_SetOnOverworld(g_snes->ram[0x100] == 0x0E);
    // Layer 2 is part of the level: level modes ($1925) 1 (layer 2 level) and 2, 4, 6, 8,
    // 0x1F (with layer 2 interaction). Not $5B bit 7: tide water sets it too.
    uint8 level_mode = g_snes->ram[0x1925];
    Menu_SetGameMode(g_snes->ram[0x100], g_snes->ram[0x1F11],
                     level_mode == 1 || level_mode == 2 || level_mode == 4 || level_mode == 6 ||
                     level_mode == 8 || level_mode == 0x1F,
                     g_snes->ram[0x1DE9]);  // counter_enemy_rollcall_screen
    {
      // The top screen's black that isn't a transition. In a level (game mode 0x14) all
      // of it is the level's own (a ghost house's open exit door, a castle's doorway
      // behind the opening gate, the keyhole's growing black keyhole, a message box's
      // black window, any large black part of a room) except during the goal (end-level
      // timer $1493 nonzero: the palette fade, then the closing circle). On the
      // overworld (0x0E) likewise (the save prompt's black window, a path being
      // revealed) except while switching maps (overworld process $13D9 = 10: the box
      // closing and opening). Also not masked: a message box ($1426, nonzero from the
      // hit block until the box has closed), the fade out (0x0F) of the no-Yoshi
      // entrance scene before a castle or ghost house (player state $71 = 0x0A: the
      // doorway stays black while the rest dims), and Bowser's castle's dark room (a
      // spotlight sprite, 0xC6, in one of the 12 slots).
      uint8 mode = g_snes->ram[0x100];
      bool unmasked = (mode == 0x14 && !g_snes->ram[0x1493]) ||
                      (mode == 0x0E && g_snes->ram[0x13D9] != 10) ||
                      g_snes->ram[0x1426] != 0 || (mode == 0x0F && g_snes->ram[0x71] == 0x0A);
      for (int i = 0; i < 12; i++)
        unmasked |= g_snes->ram[0x9E + i] == 0xC6 && g_snes->ram[0x14C8 + i] != 0;
      MenuTheme_SetUnmasked(unmasked);
      // A path being revealed on the overworld (overworld process $13D9 = 1, event process
      // $1B86 = 3 or 4): each new layer-2 tile is first written with palettes 0-3, which
      // fade in from black while sprites cover it on the top screen; the bottom shows only
      // layer 2 (a black square): it keeps the picture from before the reveal.
      MenuTheme_SetHeld(mode == 0x0E && g_snes->ram[0x13D9] == 1 &&
                        (g_snes->ram[0x1B86] == 3 || g_snes->ram[0x1B86] == 4));
      // The level's end (end-level timer $1493): the game writes COURSE CLEAR and the tally
      // into layer 3, which is the picture in levels whose layer 2 is part of the level.
      MenuTheme_SetLevelEnd(mode == 0x14 && g_snes->ram[0x1493] != 0);
      MenuTheme_SetSkyFlash(g_snes->ram[0x190D] == 0);  // spra0_bowser_end_of_battle_flag
    }
    ApplyGameOptions();
    if (Menu_Update(down, held) || g_quit_now)
      quit = true;
    Settings_Update();
    if (Menu_IsOpen())
      paused_mode = -1;  // just opened: the picture on screen is the current one
    t_end_prev = svcGetSystemTick(), t3_prev = t3;
  }

  Watchdog_Exiting();  // whatever hangs from here on, the program still ends
  Settings_SaveNow();
  BgWrite_Shutdown();  // finishes the files still being written
  Menu_Shutdown();
  Audio_Shutdown();
  Video_Shutdown();
  gfxExit();
  return 0;
}
