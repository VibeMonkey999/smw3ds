// Player settings (smw.ini), controls, save states and the bottom-screen menu.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "platform_3ds.h"

// SNES joypad buttons, in the bit order RtlRunFrame expects (bit n = button n).
enum SnesButton {
  kSnesBtn_B, kSnesBtn_Y, kSnesBtn_Select, kSnesBtn_Start,
  kSnesBtn_Up, kSnesBtn_Down, kSnesBtn_Left, kSnesBtn_Right,
  kSnesBtn_A, kSnesBtn_X, kSnesBtn_L, kSnesBtn_R,
  kSnesBtn_Count,
};

enum Hotkey {
  kHotkey_SaveState, kHotkey_LoadState, kHotkey_SlotDown, kHotkey_SlotUp,
  kHotkey_Count,
};

enum { kStateSlots = 10 };
enum { kItemFavorites = 16, kLevelFavorites = 16 };

typedef struct Settings {
  int display_mode;        // enum DisplayMode
  bool smooth;             // linear filtering in Stretched mode
  bool stereo;             // stereoscopic 3D (with the 3D slider up)
  bool depth_dim, depth_blur;  // 3D: backgrounds dimmed / blurred by their depth
  bool gpu_renderer;       // false: always the CPU renderer
  bool sound;
  int volume;              // 0..100 % (everything)
  int music_volume;        // 0..100 %
  int sfx_volume;          // 0..100 % (sound effects)
  int audio_core;          // [Sound] AudioCore: kAudioCore_* (a test; written back only if not auto)
  int apu_code;            // [Sound] ApuCode: kApuCode_* (a test; written back only if not auto)
  bool amk_driver_c;       // [Sound] AmkDriver: c (true, the default) or spc700 (a test)
  uint32_t map[kSnesBtn_Count];  // 3DS keys (KEY_*) that press each SNES button
  bool circle_pad;         // Circle Pad moves like the D-pad
  int deadzone;            // Circle Pad dead zone, % of full tilt
  // Hotkeys: hold hotkey_mod (may be 0) and press hotkey_key (one key; 0 = unused).
  uint32_t hotkey_mod[kHotkey_Count];
  uint32_t hotkey_key[kHotkey_Count];
  int state_slot;          // 1..kStateSlots
  bool special_look;       // Special World "passed" look (once unlocked)
  bool allstars_luigi;     // Luigi's All-Stars art (if luigi_assets.dat is there), else original
  int menu_page;           // the menu page shown last (enum in menu_3ds.c)
  bool debug_live;         // hiding the menu (any page) keeps the DEBUG stats on screen
  bool uberasm_off;        // [Menu] UberAsm = off: a hack's UberASM doesn't run (tests only, not saved)
  bool amk_c_off;          // [Menu] AmkC = off: AddmusicK's 65816 routines emulated, not C (tests only, not saved)
  bool cpu_cache_off;      // [Menu] CpuCache = off: a hack's 65816 code without the decode cache (tests only, not saved)
  bool dma_fast_off;       // [Menu] DmaFast = off: DMA ($420B) through the per-cycle loop (tests only, not saved)
  bool spc_cache_off;      // [Menu] SpcCache = off: the emulated SPC700 without its decode cache (tests only, not saved)
  bool custom_blocks_off;  // [Menu] CustomBlocks = off: a hack's custom blocks don't run (tests only, not saved)
  char test_poke[64];      // [Menu] TestPoke = N:ADDR=VAL,...: WRAM pokes in the Nth level frame (tests only, not saved)
  bool menu_while_playing; // the menu doesn't pause the game (touch only); off by default
  int menu_theme;          // the menu's look (menu_theme_3ds.h); default LEVEL
  bool screen_off;         // while playing: bottom screen off (default: the theme's picture)
  // CHEATS page: item-box values and GO TO levels (level numbers) kept as favorites, in
  // the order they were added.
  uint8_t item_favorites[kItemFavorites];
  int num_item_favorites;
  uint8_t level_favorites[kLevelFavorites];
  int num_level_favorites;
  // CHEATS page, kept between sessions: the ON/OFF cheats (kSmwCheat_*, only those in
  // kCheatSettingFlags), applied to the game's RAM before every frame (cheats_3ds.c),
  // and the values last picked in its rows (the item box is also the locked value).
  uint8_t cheat_flags;
  int cheat_power, cheat_item, cheat_yoshi, cheat_lives;
  int cheat_goto;          // GO TO: the level gone to last (level number), -1 none
  bool cheat_debug_controls;  // DEBUG CONTROLS: with DEBUG MODE on, its controls on this screen while playing
  // Where the game data came from (picker_3ds.c): a ROM's path ("sdmc:/roms/smw.sfc"),
  // kSettingsRomBuiltIn, kSettingsRomDataFile, or "" (not picked yet: the first source
  // found, as before the picker).
  char rom[512];
} Settings;
#define kSettingsRomBuiltIn "built-in"   // smw_assets.dat inside the program (RomFS)
#define kSettingsRomDataFile "data-folder"  // smw_assets.dat in the data folder
// The cheats that are settings (the ON/OFF rows of the CHEATS page).
enum { kCheatSettingFlags = 0x7F };
enum { kMenuPages = 7 };

extern Settings g_settings;

// settings_3ds.c
void Settings_SetNew3ds(bool is_new3ds);  // before Settings_Load: the defaults differ
bool Settings_IsNew3ds(void);
void Settings_Defaults(Settings *s);
void Settings_DefaultButtons(Settings *s);  // button map and Circle Pad
void Settings_DefaultHotkeys(Settings *s);
// "SELECT+R", "ZL" or "-" for a hotkey.
void Settings_HotkeyText(const Settings *s, int hotkey, char *out, size_t n);
void Settings_Load(void);       // smw.ini in the data folder; defaults for anything missing
void Settings_Changed(void);    // call after changing g_settings: saved a moment later
void Settings_Update(void);     // once per frame (writes smw.ini when due)
void Settings_SaveNow(void);    // at exit
// 3DS key names: "A", "ZL", "D-UP", ... for the menu.
uint32_t Settings_RemappableKeys(void);
const char *Settings_KeyName(uint32_t key);
// Keys as text, e.g. "L, ZL" (sep ", ") or "SELECT+R" (sep "+"); "-" if none.
void Settings_KeysToText(uint32_t keys, const char *sep, char *out, size_t n);
extern const char *const kSnesButtonNames[kSnesBtn_Count];
extern const char *const kHotkeyNames[kHotkey_Count];

// input_3ds.c: 3DS keys -> SNES joypad, with remapping, Circle Pad and hotkeys.
// Returns the SNES joypad bits; *hotkey = the hotkey pressed this frame, or -1.
uint32_t Input_Update(uint32_t held, int *hotkey);
// Capture for remapping: until it ends, no input reaches the game. It ends when keys
// were pressed and all are released again; Input_CaptureDone then gives all the keys
// pressed and the one pressed last (a hotkey's button; the others are its modifier).
void Input_BeginCapture(void);
// Keys held now reach the game only after they're released (e.g. START that closed the menu).
void Input_SwallowHeld(uint32_t held);
void Input_CancelCapture(void);
bool Input_Capturing(void);
bool Input_CaptureDone(uint32_t *keys, uint32_t *last);

// states_3ds.c: save states in <save folder>/state<N>.sav (saves_3ds.c: per ROM). The
// functions write a short result message for the menu ("SAVED IN SLOT 3", "SLOT 3 IS
// EMPTY", ...).
void States_Init(void);
bool States_Save(int slot, char *msg, size_t n);
bool States_Load(int slot, char *msg, size_t n);
// Reset the game (title screen; the save files stay). Undoable like a load.
bool States_Reset(char *msg, size_t n);
// CHANGE ROM, after the new game data is loaded: the game from power-on (like a reset),
// the undo copy of the game before only with `keep_undo` (the same data as before).
bool States_Restart(bool keep_undo, char *msg, size_t n);
bool States_CanUndoLoad(void);
bool States_UndoIsReset(void);  // the undo would go back to before a reset (not a load)
bool States_UndoLoad(char *msg, size_t n);
// "EMPTY", or when it was saved ("2026-11-14 18:30").
void States_Describe(int slot, char *out, size_t n);

// bgwrite_3ds.c: files written by a background thread (takes ownership of malloc'd data).
void BgWrite_Init(void);
bool BgWrite_Submit(const char *path, void *data, size_t size);
bool BgWrite_Busy(void);
void BgWrite_WaitIdle(void);
int BgWrite_Failures(void);
void BgWrite_Shutdown(void);
