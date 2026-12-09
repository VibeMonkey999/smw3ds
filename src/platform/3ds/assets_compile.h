// smw_assets.dat made on the console from any Super Mario World ROM, Lunar Magic 3.33 hacks
// included: the C version of assets/compile_resources.py run as `restool.py -f` (no hash
// check). Same output byte for byte, and it fails where the script raises
// (tools/assets-check.sh). Plain C, no libctru, so the check builds it on PC. The lenient
// mode (below) takes newer Lunar Magic versions too.
#ifndef SMW_ASSETS_COMPILE_H_
#define SMW_ASSETS_COMPILE_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Lunar Magic features the lenient mode reads separately: one that can't be read falls back
// to what the script makes for a ROM without it (the unmodified game's behaviour, the game's
// data where the hack still has it there), and its bit is set in AssetsCompileInfo.fell_back.
enum {
  kAcFeature_ExGfx = 1 << 0,           // ExGFX / Super ExGFX files (one bad file: empty)
  kAcFeature_EventTiles = 1 << 1,      // overworld event tile tables (moved with RATS tags)
  kAcFeature_EventStuff = 1 << 2,      // Lunar Magic's overworld event extension
  kAcFeature_Palettes = 1 << 3,        // custom level palettes
  kAcFeature_StarPipe = 1 << 4,        // star / pipe warp tables
  kAcFeature_LoadLevel = 1 << 5,       // level heights, entrances, extra level settings
  kAcFeature_ExAnim = 1 << 6,          // ExAnimation
  kAcFeature_OwPalette = 1 << 7,       // custom overworld palettes
  kAcFeature_Message = 1 << 8,         // message boxes
  kAcFeature_TitleDemo = 1 << 9,       // recorded title screen demo
  kAcFeature_LevelNames = 1 << 10,     // level names
  kAcFeature_Overworld = 1 << 11,      // the overworld layer 1 and events
  kAcFeature_LvlInfo = 1 << 12,        // per-level graphics and palette settings
  kAcFeature_Map16Bg = 1 << 13,        // custom background Map16
  kAcFeature_SprExtraSize = 1 << 14,   // sprite extra bytes
  kAcFeature_Levels = 1 << 15,         // a level's layer 1/2 or sprite data (kept as an empty level)
  kAcFeature_GraphicsRemap = 1 << 16,  // graphics file remapping
  kAcFeature_Stripes = 1 << 17,        // stripe images (one that can't be read: drawn as nothing)
};

typedef struct AssetsCompileInfo {
  bool lunar_magic;     // "Lunar Magic Version 3.33" in the ROM (lenient: any version)
  bool half_map16;      // the script's "Warning: Half map16"
  int skipped_levels;   // levels that failed to decode (strict: left out, like the script;
                        // lenient: replaced by an empty level, so later levels keep their index)
  int skipped_backgrounds;  // lenient mode: layer 2 entries that can't be read (made empty)
  int skipped_exanims;  // lenient mode: levels whose animations the port can't play
  bool lz3;             // graphics in Lunar Magic's LC_LZ3, written as LZ2 (lenient mode)
  // Lenient mode only:
  int lm_version;       // e.g. 340 for "Lunar Magic Version 3.40" (0: none or unreadable)
  uint32_t fell_back;   // kAcFeature_* bits of features that fell back
  bool fast_rom;        // the hack's pointers use the FastROM banks ($80-$FF)
  char warnings[256];   // the first reasons, "; " between them
  size_t heap_peak;     // the most heap the converter had at once: its buffers + the output
                        // (bytes; the ROM, the caller's, not counted)
} AssetsCompileInfo;

// `rom` may have a 512-byte copier header. include_rom: the ROM goes into the file as kRom
// (restool's default; --no-include-rom leaves it empty). Returns the file (malloc'd,
// *length bytes), or NULL with the reason in err. info may be NULL.
// lenient: for the console's ROM hacks (Lunar Magic 1.43-3.71, LZ3 graphics): every ROM the
// strict mode converts gives the same file, but for what only the lenient mode adds
// (kLmFeatures' "LMX1" extension for lm.c's SMW_LM_NEWER code, the whole Map16 "acts like"
// table; tools/assets-check.sh). Where the strict mode refuses or leaves levels out, each
// Lunar Magic feature is read where that version keeps it or falls back (info->fell_back,
// info->warnings), a level that fails to decode keeps its index (an empty level), Lunar Magic
// before 3.00 is written in 3.33's form (assets_compile_lmold.h; chunks for SMW_LM_OLD), and
// SA-1 is refused.
uint8_t *AssetsCompile(const uint8_t *rom, size_t rom_size, bool include_rom, bool lenient,
                       size_t *length, AssetsCompileInfo *info,
                       char *err, size_t err_size);

// Only the lenient pass, also where the strict one converts (tools/assets-check.sh: on those
// ROMs it gives the strict file too, so the lenient code paths are checked against restool).
uint8_t *AssetsCompileLenientPass(const uint8_t *rom, size_t rom_size, bool include_rom,
                                  size_t *length, AssetsCompileInfo *info,
                                  char *err, size_t err_size);

#endif  // SMW_ASSETS_COMPILE_H_
