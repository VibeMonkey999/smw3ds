#ifndef SMW_SMW_RTL_H_
#define SMW_SMW_RTL_H_
#include "common_rtl.h"
// The Special World "passed" look (autumn palettes, mask Koopas, ...) is switched on by
// bit 7 of ow_level_tile_settings[73], which is also Funky's "beaten" bit (save data).
// site: the ROM address of the game's instruction that tests it there. With SMW_LM_NEWER a
// Lunar Magic hack's own level per site (its "Special World passed" level, lm_newer_ow.c);
// with SMW_SPECIAL_WORLD_LOOK_OPTION the platform can turn the look off without touching
// that bit (src/smw_special_look.c); without both, this is the original test.
#ifdef SMW_LM_NEWER
bool LmSpecialWorldPassed(uint32 site);
#define SMW_SPECIAL_WORLD_PASSED(site) LmSpecialWorldPassed(site)
#else
#define SMW_SPECIAL_WORLD_PASSED(site) ((ow_level_tile_settings[73] & 0x80) != 0)
#endif
#ifdef SMW_SPECIAL_WORLD_LOOK_OPTION
bool SmwSpecialWorldLook(bool passed);
extern bool g_smw_special_look_option;  // set by the platform; default true
#define SMW_SPECIAL_WORLD_LOOK(site) SmwSpecialWorldLook(SMW_SPECIAL_WORLD_PASSED(site))
#else
#define SMW_SPECIAL_WORLD_LOOK(site) SMW_SPECIAL_WORLD_PASSED(site)
#endif
// Continuous cheats (docs/CHEATS.md): a flags byte in RAM that no game code uses, next to
// upstream's my_flags. Small hooks test it; with SMW_CHEATS undefined (PC) they are
// constant false, and with the byte at 0 the game behaves exactly as without them.
enum {
  kSmwRam_cheat_flags = 0x19C7D,
  kSmwCheat_InfiniteTime = 1,   // the level timer doesn't count down
  kSmwCheat_InfiniteLives = 2,  // dying doesn't cost a life
  kSmwCheat_Invincible = 4,     // enemies and hazards don't hurt (pits, lava, crushing still kill)
  kSmwCheat_MoonJump = 8,       // holding a jump button in the air keeps rising
  kSmwCheat_ItemBoxLock = 0x10, // the item box stays at kSmwRam_cheat_item_box (dropping keeps it)
  kSmwCheat_SuperSpeed = 0x20,  // the player moves twice as far sideways each frame
  kSmwCheat_DebugMode = 0x40,   // the ROM's debug code at $00:CC84: hold L, press A in a level
  // Not a menu toggle: set by Cheat_UnlockAllLevels, cleared when the reloaded overworld
  // has its paths (SMW_CHEAT_OW_LAYER1_LOADED), which then opens every walkable direction.
  kSmwCheat_OpenPathsPending = 0x80,
  // The value the item-box lock holds (also unused RAM, after the flags byte).
  kSmwRam_cheat_item_box = 0x19C7E,
};
#ifdef SMW_CHEATS
#define SMW_CHEAT_ON(f) ((g_ram[kSmwRam_cheat_flags] & (f)) != 0)
// Moon jump: after the in-air physics, while B or A is held, rise at a fixed speed.
#define SMW_CHEAT_MOON_JUMP() do { \
    if (SMW_CHEAT_ON(kSmwCheat_MoonJump) && player_in_air_flag && \
        ((io_controller_hold1 | io_controller_hold2) & 0x80) && (int8)player_yspeed > -0x30) \
      player_yspeed = (uint8)-0x30; \
  } while (0)
// Item-box lock: in a level, every frame (before the status bar and the SELECT drop) and
// right after a drop, the box gets the locked value back, so it can be dropped again and
// power-up swaps don't change it. Not once Bowser is beaten (his item box is emptied for
// the ending; the flag is cleared with the level RAM).
#define SMW_CHEAT_ITEM_BOX_LOCK() do { \
    if (SMW_CHEAT_ON(kSmwCheat_ItemBoxLock) && !spra0_bowser_end_of_battle_flag) \
      player_current_item_box = g_ram[kSmwRam_cheat_item_box]; \
  } while (0)
// Super speed: in normal play, one more movement step before the game's own, with its own
// level collision, so the player covers twice the ground each frame. On the ground the
// step is the game's own (X and the floor's Y speed: slopes are followed as in a normal
// frame); in the air and climbing only X, so jumps keep their height. Speeds, P-meter
// and poses stay as in the game. Not while walking on walls (X speed moves vertically there).
void Cheat_SuperSpeedStep(void);
#define SMW_CHEAT_SUPER_SPEED() do { \
    if (SMW_CHEAT_ON(kSmwCheat_SuperSpeed) && !player_wall_walk_status) \
      Cheat_SuperSpeedStep(); \
  } while (0)
// Debug mode: PlayerState00's debug code that the ROM skips with a BRA at $00:CC84.
// Holding L and pressing A steps debug_free_movement ($1E01) through 0-2 (the game does
// that anyway); 1: P-meter and cape flight always full, 2: free movement with the d-pad
// (Y faster), invincible, the rest of PlayerState00 skipped (Cheat_DebugMovement true).
bool Cheat_DebugMovement(void);
#define SMW_CHEAT_DEBUG_MOVEMENT() (SMW_CHEAT_ON(kSmwCheat_DebugMode) && Cheat_DebugMovement())
void Cheat_OverworldLayer1Loaded(void);
// End of LoadOverworldLayer1AndEvents: layer 1 now has every path the events reveal.
#define SMW_CHEAT_OW_LAYER1_LOADED() do { \
    if (SMW_CHEAT_ON(kSmwCheat_OpenPathsPending)) \
      Cheat_OverworldLayer1Loaded(); \
  } while (0)
#else
#define SMW_CHEAT_ON(f) 0
#define SMW_CHEAT_MOON_JUMP() do {} while (0)
#define SMW_CHEAT_ITEM_BOX_LOCK() do {} while (0)
#define SMW_CHEAT_SUPER_SPEED() do {} while (0)
#define SMW_CHEAT_DEBUG_MOVEMENT() 0
#define SMW_CHEAT_OW_LAYER1_LOADED() do {} while (0)
#endif
// Glitch fidelity (docs/CHEATS.md): invalid values (power-up, item box, Yoshi color,
// the cloud/orb glitches) index some tables past their end. The SNES then reads the next
// ROM bytes; these C tables are sized arrays, so the C version would read neighbouring C
// data. With SMW_GLITCH_FIDELITY an out-of-range index reads the same ROM byte as the
// SNES (from the ROM in the assets; src/smw_glitch.c), and a function-pointer table
// indexed out of range calls nothing (the SNES would jump into arbitrary code). Without
// the flag these are the plain table reads.
#ifdef SMW_GLITCH_FIDELITY
uint8 SmwRomByte(uint32 snes_addr);
uint16 SmwRomWord(uint32 snes_addr);
#define SMW_ROM_TABLE(table, count, idx, rom_addr) \
  ((unsigned)(idx) < (unsigned)(count) ? (table)[idx] : SmwRomByte((uint32)((rom_addr) + (int)(idx))))
#define SMW_ROM_TABLE16(table, count, idx, rom_addr) \
  ((unsigned)(idx) < (unsigned)(count) ? (table)[idx] : SmwRomWord((uint32)((rom_addr) + 2 * (int)(idx))))
#define SMW_FUNC_PTR_OK(idx, count) ((unsigned)(idx) < (unsigned)(count))
#else
#define SMW_ROM_TABLE(table, count, idx, rom_addr) ((table)[idx])
#define SMW_ROM_TABLE16(table, count, idx, rom_addr) ((table)[idx])
#define SMW_FUNC_PTR_OK(idx, count) 1
#endif
// Luigi in a 1-player game (src/smw_luigi.c): player_current_character stays 0, so all
// per-player data is Mario's slot as in a 1-player Mario game; only what the player sees
// asks SMW_PLAYER_LOOK() (0 Mario, 1 Luigi). Without SMW_LUIGI, the original test.
#ifdef SMW_LUIGI
enum { kSmwRam_luigi = 0x19C7F };  // bit 0: playing a 1-player game as Luigi (unused RAM)
extern bool g_smw_luigi_allstars_option;  // set by the platform; default true
uint8 SmwPlayerLook(void);
uint16 SmwOwPlayerPalette(void);
void SmwLuigi_StatusBarName(void);
void SmwLuigi_FileSelectName(uint8 file);
void SmwLuigi_EraseFile(uint8 file);
void SmwLuigi_ShowPlayerSelect(void);
uint8 SmwLuigi_PlayerSelected(uint8 row);
void SmwLuigi_MarioOnly(void);  // a hack without the player select: Mario
int SmwLuigi_MenuCharacter(void);  // 0/1, or < 0: no 1-player game to change (-3: a hack without a player select)
void SmwLuigi_SetCharacter(bool luigi);
void SmwLuigi_SetAllStarsData(const uint8 *gfx, uint32 size, int body_slots, int kiss_dy);
bool SmwLuigi_HasAllStarsData(void);
const uint8 *SmwPlayerGfxSrc(uint16 ptr, int slot, int len);
int SmwLuigiKissDy(void);
#define SMW_PLAYER_LOOK() SmwPlayerLook()
#define SMW_PLAYER_GFX_SRC(ptr, slot, len) SmwPlayerGfxSrc((ptr), (slot), (len))
#define SMW_OW_PLAYER_PALETTE() SmwOwPlayerPalette()
#else
#define SMW_PLAYER_LOOK() player_current_character
#define SMW_PLAYER_GFX_SRC(ptr, slot, len) (g_ram + (ptr))
#define SMW_OW_PLAYER_PALETTE() 0
#endif
#include "smw_wide.h"  // widescreen: WIDE_L, WIDE_R (0 without SMW_WIDESCREEN)
#ifdef SMW_LOAD_MESSAGE_HOOK
extern bool g_smw_load_message_shown;  // set when "MARIO START!" etc. is drawn
#endif
#ifdef SMW_LAG_FRAMES_HOOK
// Frames a real SNES would lag (not run the game, keep the picture) after this game
// frame, for slowdown that is part of how an animation looks. The platform holds the
// current picture that many extra frames and resets this to 0.
extern int g_smw_lag_frames;
#endif
#include "snes/snes_regs.h"

extern bool g_lunar_magic;
extern int g_dbg_ctr_mine;

PointU16 *get_PointU16(PointU16 *pt, uint8 off);
static inline OamEnt *get_OamEnt(OamEnt *base, uint16 off) { return (OamEnt *)((uint8 *)base + off); }

void SmwVectorReset();
void SmwRunOneFrameOfGame_Internal();
void SmwVectorNMI();
void SmwVectorIRQ();
void SmwSavePlaythroughSnapshot();

void SmwCopyToVram(uint16 vram_addr, const uint8 *src, int n);
void SmwClearVram(uint16 vram_addr, uint16 value, int n);
void SmwCopyToVramPitch32(uint16 vram_addr, const uint8 *src, int n);
void SmwCopyToVramLow(uint16 vram_addr, const uint8 *src, int n);
void SmwCopyFromVram(uint16 vram_addr, uint8 *dst, int n);

void SmwDrawPpuFrame(void);
void SmwRunOneFrameOfGame(void);

extern bool g_did_finish_level_hook;

void AddSprXPos(uint8 k, uint16 x);
void AddSprYPos(uint8 k, uint16 y);
void AddSprXYPos(uint8 k, uint16 x, uint16 y);
uint16 GetSprXPos(uint8 k);
uint16 GetSprYPos(uint8 k);
void SetSprXPos(uint8 k, uint16 x);
void SetSprYPos(uint8 k, uint16 y);
void SetSprXYPos(uint8 k, uint16 x, uint16 y);

#pragma pack (push, 1)
typedef struct OwExits {
  uint16 field_0;
  uint16 field_2;
  uint8 field_4;
} OwExits;

typedef struct SpriteSlotData {
  uint8 field_0;
  uint16 field_1;
  uint16 field_3;
} SpriteSlotData;

typedef struct LevelTileAnimations {
  uint16 field_0;
  uint16 field_2;
  uint16 field_4;
} LevelTileAnimations;

#pragma pack (pop)

typedef struct GenTileArgs {
  uint8 r6, r7;
  uint16 r8;
  uint16 r12, r14;
  uint16 r10;
  uint8 *ptr_lo_map16_data;
} GenTileArgs;

const uint8 *GetSpriteListPtr();
uint8 GetCurrentSlope(int i);

#endif  // SMW_SMW_RTL_H_