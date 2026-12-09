// The ROM picker (R12, Phase 6 A): a file browser from the SD card's root, shown at start
// before any game data is loaded (no data found, the remembered ROM didn't load, or
// SELECT held while the game starts). The same browser picks the All-Stars ROM for
// Luigi's look from the bottom menu (Phase 6 B, kPickerMode_Luigi), and another game ROM
// from the menu's CHANGE ROM (kPickerMode_Change).
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum PickerMode {
  kPickerMode_Game,   // at start: the Super Mario World ROM (or game data) to play
  kPickerMode_Luigi,  // from the menu (the game paused): the All-Stars ROM for Luigi's look
  kPickerMode_Change, // from the menu (CHANGE ROM, the game paused): another game to play
} PickerMode;

typedef enum PickerSource {
  kPickerSource_Rom,       // a ROM file (path)
  kPickerSource_BuiltIn,   // smw_assets.dat inside the program (RomFS)
  kPickerSource_DataFile,  // smw_assets.dat in the data folder
  kPickerSource_Scan,      // Luigi mode: SCAN SD (the folders the search at start looks in)
} PickerSource;

// Loads the game data (Luigi mode: makes Luigi's look) from the picked source: NULL when
// it's done, else a message the picker shows (it stays open).
typedef const char *PickerLoadFn(PickerSource source, const char *path);

// What the ROM's internal header says (cheap: 21 bytes read; the full check is when the
// ROM is loaded: the patch's CRC-32).
typedef enum PickerLabel {
  kPickerLabel_Unknown,
  kPickerLabel_Usa,        // Super Mario World (USA), 512 KB
  kPickerLabel_Japan,
  kPickerLabel_Europe,
  kPickerLabel_OtherRegion,
  kPickerLabel_Hack,       // Super Mario World's title, another size (Lunar Magic expands it)
  kPickerLabel_Randomizer, // a USA ROM changed by the SMW Randomizer (its title screen says so)
  kPickerLabel_Sa1,
  kPickerLabel_AllStars,   // Super Mario All-Stars + Super Mario World (Luigi's look)
  kPickerLabel_AllStarsSize,  // its title, but not the known ROMs' size
  kPickerLabel_NotSmw,
  kPickerLabel_ExLoRom,    // not SMW at the LoROM header's place, and over 4 MB: ExLoROM
  kPickerLabel_NotRom,     // too small to be a SNES ROM
  kPickerLabel_Zip,        // .zip / .7z
  kPickerLabel_Unreadable,
} PickerLabel;
// From the file's size and the 64 bytes at its header + 0x7FC0 (LoROM header).
PickerLabel Picker_LabelFromHeader(uint64_t file_size, const uint8_t *hdr, size_t hdr_len);

// What a hack carries besides its data (Phase 6 C), read from fixed places of the ROM
// (header-less PC offsets) with the checks the game makes when the data is loaded
// (picker_hack.c), so the labels say what the port does with it.
typedef enum PickerMusic {
  kPickerMusic_Smw,     // the C sound player (SMW's engine)
  kPickerMusic_AmkC,    // AddmusicK, a version the C driver plays (amk_engine)
  kPickerMusic_AmkSpc,  // AddmusicK, an engine the C driver doesn't know: the SPC700 plays it
  kPickerMusic_Own,     // a sound system of the hack's own (an older tool): the SPC700
} PickerMusic;
typedef struct PickerHackInfo {
  char lm_version[8];  // "3.33" from "Lunar Magic Version 3.33" at 0x7F0A0; "" without
  bool uberasm;        // UberASM's hooks (smw_uberasm.c Uber_Init): its code runs
  bool sprites;        // Sprite Tool / PIXI's sprite loader (smw_custom_sprites.c CSpr_Init)
  uint8_t music;       // PickerMusic (smw_amk.c Amk_RomKind, smw_amk_driver.c)
  char amk_engine[16]; // kPickerMusic_AmkC: "AMK 1.0.8"
  char rando_version[8];  // SMW Randomizer ROMs: "2.2" and the seed, "5EED0009"
  char rando_seed[9];
} PickerHackInfo;
// `read(ctx, offset, buf, n)` reads n bytes at the header-less offset; false past the end.
typedef bool PickerReadFn(void *ctx, uint32_t offset, uint8_t *buf, size_t n);
// True when the ROM has "Lunar Magic" at 0x7F0A0 (also a hack with its own title).
// rom_size: header-less.
bool Picker_ReadHackInfo(PickerReadFn *read, void *ctx, uint64_t rom_size, PickerHackInfo *info);
// The label of a ROM file of file_size bytes (with or without a copier header): its header
// (LoROM, 0x7FC0) and, for hacks, Picker_ReadHackInfo. hdr: 0x40 bytes for the caller (All-Stars
// ROM names). Not the randomizer (Picker_ReadRandomizer, for a kPickerLabel_Usa).
PickerLabel Picker_LabelRom(PickerReadFn *read, void *ctx, uint64_t file_size, uint8_t hdr[0x40],
                            PickerHackInfo *info);

// A hack's tag on its row (9 characters at most) and the text in the box: what runs, what
// may not. tone: how it's coloured.
typedef enum PickerTone { kPickerTone_Dim, kPickerTone_Good, kPickerTone_Warn, kPickerTone_Bad } PickerTone;
const char *Picker_HackTag(const PickerHackInfo *h, PickerTone *tone);
const char *Picker_HackText(const PickerHackInfo *h);
// True for an SMW Randomizer ROM (a 512 KB USA ROM whose title screen and file select the
// randomizer rewrote, smw_randomizer.c): fills info's rando_version and rando_seed.
bool Picker_ReadRandomizer(PickerReadFn *read, void *ctx, PickerHackInfo *info);

// Shows the picker until a source loads (returns true) or the player quits (START:
// false). `message`: why it's open (NULL: none). `start_dir`: the folder it opens in
// (NULL or missing: the SD root). Game mode: takes the bottom screen and gives it back,
// and draws the top screen too. Luigi mode (called from the menu, which has the bottom
// screen): only the bottom screen, the top keeps the paused game; SCAN SD at the root
// instead of the game data entries; B at the root goes back too; the menu's font is
// back afterwards. Change mode: Game mode's entries and labels, Luigi mode's screens and
// keys (the menu's font afterwards is the newly loaded game's).
bool Picker_Run(PickerMode mode, const char *message, const char *start_dir, bool has_builtin, bool has_datafile,
                PickerLoadFn *load, PickerSource *picked, char *picked_path, size_t picked_path_size);
