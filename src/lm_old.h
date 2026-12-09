// Lunar Magic before 3.00 (1.6x-2.5x): what those versions' code does differently from
// Lunar Magic 3.33's, which src/lm.c does in C (lm_old.c). Only in SMW_LM_OLD builds (the
// 3DS, tools/hack-survey, tools/wide-pc.sh); the PC build stays upstream's.
#ifndef SMW_LM_OLD_H_
#define SMW_LM_OLD_H_

#include "types.h"

// Chunk "LMOL" after kLmFeatures (the console converter's lenient mode, LmOldChunk in
// src/platform/3ds/assets_compile_lmold.h): the hack was saved with Lunar Magic before 3.00.
typedef struct LmOld {
  uint8 version, pad;
  uint8 lm_version[2];  // e.g. 253
  uint8 flags[4];       // kLmOld_* (assets_compile_lmold.h)
} LmOld;
enum {
  kLmOld_Map16Form1 = 1 << 0,  // Map16 in 1.6x's layout (converted; information only)
  // Levels (bits 1-7, lm_old.c "Levels"):
  kLmOld_LevelLoad = 1 << 1,        // the level load of 1.6x-2.5x (no 3.33 hooks at $05:D9A1,
                                    // $05:DA17, $00:9708; $13CD is the game's midway screen)
  kLmOld_MidwayNeeds13CD = 1 << 2,  // $00:F2DB BEQ: the midway tile sets the midpoint only when
                                    // $13CD isn't 0 (the game's check; 2.3x+ NOP it)
  kLmOld_GameTilemaps = 1 << 3,     // 1.6x: the game's level tilemap code ($05:80BF, $05:86F7,
                                    // $05:8DA4, the NMI's upload unhooked), LM's Map16 lookup
  kLmOld_ExtObj2 = 1 << 4,          // 2.52+: extended object 2 ($0D:E1B0, LmOld_ExtendedObject)
  kLmOld_BgMap16Moved = 1 << 5,     // 1.6x: the game's background Map16 moved (kLmCustomMap16Bg 0)
  kLmOld_GenTileHi0 = 1 << 6,       // $00:C096 AND #$00: a generated page 0 tile's high byte is 0
  kLmOld_GenTileHi1 = 1 << 7,       // $00:C0E7 LDA #$01: a generated page 1 tile's high byte is 1
  // Graphics (bits 8-15):
  kLmOld_Gfx4BgSlots = 1 << 8,  // the level's own BG/FG files ("Super GFX bypass"): only
                                // the 4 standard slots (3.33: 6 with its NMI hook at $00:81E2)
  kLmOld_LettersGfx00 = 1 << 9,  // $00:A871 LDY #$00 : JSL (3.x: BRA): GFX file 00 decompressed
                                 // after the MARIO START letters, its SP1 tiles kept
  kLmOld_Sp1Restore = 1 << 10,   // $00:A436 LDA $1935 : BEQ (3.x: BRA): those tiles put back in
                                 // VRAM after MARIO START, $1935 cleared
  kLmOld_Exanim16 = 1 << 16,   // ExAnimation in 1.6x's format (LmOld_ExanimInit/Upload)
  // Levels, continued (bits 29-31):
  kLmOld_DirectMap16 = 1 << 29,  // 1.6x's direct Map16 objects 0x22/0x23 ($0D:F08A): the tile's
                                 // low byte in $5A, the game's screen crossing ($0D:A95B...)
  kLmOld_Obj27 = 1 << 30,        // 1.6x's object 0x27 ($0D:F150): `hi lo`, any high byte
  kLmOld_GameObjCrossing = 1u << 31,  // $0D:A963 the game's `ADC #$01B0`: an object crossing
                                      // to the next screen moves 0x1B0 also in vertical levels
};

// The hack's chunk, NULL for the unmodified game and Lunar Magic 3.00+ hacks.
const LmOld *LmOld_Chunk(void);
// Its flags (kLmOld_*), 0 without the chunk.
uint32 LmOld_Flags(void);

// ExAnimation. Lunar Magic 1.6x's format (kLmOld_Exanim16): the level load's part (true: done,
// lm.c's 3.33 code doesn't run) and the NMI's upload (true: done).
bool LmOld_ExanimInit(void);
bool LmOld_ExanimUpload(void);
// 3.33's global animations (chunk "LMEA"): set up as 3.33's level load does; false without
// them (lm.c turns them off).
bool LmOld_ExanimGlobalInit(void);
// The alternate graphics pointer number i ($03:BCC0) into *out; false without chunk "LMEA".
bool LmOld_ExanimAltGfx(uint8 i, LongPtr *out);
// Lunar Magic 3.33's ExAnimation types 0x14-0x1B (palette RAM; 1.8x-3.x have them, lm.c's
// table asserts), from LmFunc_10C713.
struct ParseTileAnimCtx;
struct ExAnimationInfo;
void LmOld_ExanimPaletteType(struct ParseTileAnimCtx *ctx, uint8 cmd, struct ExAnimationInfo *exinfo, uint8 a);
// Lunar Magic's overworld ExAnimation (chunk "LMOX"), its hooks: the overworld load at
// $04:8086 (OwTileAnimations_ShiftWaterTiles), every frame at $04:80E0 (OwTileAnimations), the
// NMI's upload at $00:A4E3; true: done (it calls the game's part back). OW_ANIM_PART(n): the
// game's animation parts 1-3 at $04:80E0 (Lunar Magic's code enters at $04:80E6 or $04:8123;
// the $14 form also changed the game's `LDA $13` / `AND $13` there to $14).
bool LmOld_OwExanimLoad(void);
bool LmOld_OwExanimFrame(void);
bool LmOld_OwExanimUpload(void);
bool LmOld_OwGameAnimPart(int n);
uint8 LmOld_OwGameAnimFrames(void);  // the frame counter the game's part uses ($13 or $14)
// ---- Levels ----
// Shared game code (smw_*.c) includes this header with or without SMW_LM_OLD:
//   LM_333       code only Lunar Magic 3.00+ has: every 1.x/2.x ROM has the game's code at
//                those places (lm_old.c "Levels" lists them), so an older hack runs the game's
//                (not GenerateTile's high byte: LM_GENTILE_HI0/1)
//   LM_TILEMAPS  Lunar Magic's level tilemap code (1.8x+), the game's for 1.6x
//   LM_GENTILE_HI0/1  GenerateTile's high byte of a page 0/1 tile (sub_C077 $00:C096,
//                GenericPage01Tile $00:C0E7): Lunar Magic's code (the whole byte: a page 2/3
//                tile becomes page 0/1) where the hack's ROM has it; 1.43-2.53 hacks have it
//                too, the converter reads it from the bytes (kLmOld_GenTileHi0/1)
#ifdef SMW_LM_OLD
#define LM_333 (g_lunar_magic && !LmOld_Chunk())
#define LM_TILEMAPS (g_lunar_magic && !(LmOld_Flags() & kLmOld_GameTilemaps))
#define LM_GENTILE_HI(f) (g_lunar_magic && (!LmOld_Chunk() || (LmOld_Flags() & (f))))
#define LM_GENTILE_HI0 LM_GENTILE_HI(kLmOld_GenTileHi0)
#define LM_GENTILE_HI1 LM_GENTILE_HI(kLmOld_GenTileHi1)
// 1.6x with the game's tilemaps: its background Map16 when the hack moved it (NULL: the
// game's), *size its bytes.
const uint8 *LmOld_BgMap16(uint32 *size);
#else
#define LM_333 g_lunar_magic
#define LM_TILEMAPS g_lunar_magic
#define LM_GENTILE_HI0 g_lunar_magic
#define LM_GENTILE_HI1 g_lunar_magic
#endif
// 1.6x-2.5x's level load (kLmOld_LevelLoad).
static inline bool LmOld_LevelLoad(void) { return (LmOld_Flags() & kLmOld_LevelLoad) != 0; }
// $05:D97D's helper at $05:DD30 (3.33: LmHook_ExpandLvlHdr): the level's own start position.
void LmOld_ExpandLvlHdr(uint16 j);
// $05:D9E8 (STA $01 : NOP: the midway entrance takes the main entrance's path): in a vertical
// level the midway screen is a Y screen. False: horizontal, the caller sets the X screen.
bool LmOld_MidwayEntrance(uint8 screen);
// $05:8605 (chunk "LMLX"): an object's first two bytes, decoded when its level data is XOR'ed
// (p: the object in the level's layer 1 or 2 data, the level number in $FE - 1).
void LmOld_LevelObjectBytes(const uint8 *p, uint8 *b0, uint8 *b1);
// An extended object the game doesn't have: true if this version's ($0D:A10F table).
bool LmOld_ExtendedObject(uint8 k);
// 1.6x's direct Map16 object (kLmOld_DirectMap16, lm.c LmHandleDirectMapObjsInner): tile
// r1:r0, r2 + 1 wide, r3 + 1 high, with the game's object routines; true: done.
bool LmOld_DirectMap16(uint8 r0, uint8 r1, uint8 r2, uint8 r3);
// The MARIO START screen's SP1 tiles ($00:A871 kLmOld_LettersGfx00, $00:A436 kLmOld_Sp1Restore):
// the game keeps them at $0BF6, where lm.c has its screen tables; here they're the port's own.
void LmOld_BufferSp1Tiles(void);
void LmOld_RestoreSp1Tiles(void);

// ---- Overworld, title, menus, messages (kLmOld_ bits 20-27, chunk "LOOW") ----
// Lunar Magic 1.43-2.53's overworld code where it differs from 3.33's (the converter reads it
// from the hack's code bytes; assets_compile_lmold.h has the forms per version).
enum {
  kLmOld_EventNoCallerCheck = 1 << 20,  // 2.01-2.21: the event hook buffers layer 2 tiles from every caller
  kLmOld_EventNoLayer2Hook = 1 << 21,   // 2.01-2.21: no event hook in the layer 2 load loop ($04:DCA5)
  kLmOld_EventDoubleTile = 1 << 22,     // $04:DA98 BNE: the game's double write, also with the hook
  kLmOld_StarWarpFirst = 1 << 23,       // old star/pipe hook: a tile without an entry warps by entry 0
  kLmOld_GameMenuColors = 1 << 24,      // $00:9B1C/$00:9CD3: the game's menu colours, not $0701
  kLmOld_EventCallerCheck = 1 << 25,    // 2.30+: the event hook's caller check and $04:DCA5 hook
  kLmOld_IntroSubmapRom = 1 << 26,      // $01:E762 JSL $03BCA0: the intro's submap from $00:9EF0
  kLmOld_IntroNoSubmap = 1 << 27,       // $01:E762 NOPs: the intro message sets no submap
  kLmOld_IntroSubmapP1Only = 1 << 28,   // $03:BCA0 without STA $1FB8: $1F11 only
};
// Chunk "LOOW": the event loops' lengths and the game's $04:ECD3 table as the hack has it.
typedef struct LmOldOw {
  uint8 version;
  uint8 layer1_events, layer2_events;  // $04:D858 / $04:DCA9 CMP operands; 0: the C code's
  uint8 flags;                         // kLmOldOw_*
  uint8 tile_gfx[176];                 // $04:ECD3: the changing layer 1 tiles' 8x8 tiles
} LmOldOw;
enum {
  kLmOldOw_NoDestroyTileHooks = 1 << 0,  // a 3.x hack: the destroy tile table moved, no hooks
};
const LmOldOw *LmOld_Ow(void);
// kLmFeature_DestroyTileAnims, but off where the ROM lacks Lunar Magic's animation hooks.
bool LmOld_DestroyTileAnims(void);
// The number of events the layer 1 / layer 2 load loops go through (def: the C code's).
uint8 LmOld_EventCount(bool layer2, uint8 def);
// The intro message ended ($01:E762): true if the hack's code was done (submap set or not),
// false: the game's (submap 1).
bool LmOld_IntroMessageEnded(void);

#endif  // SMW_LM_OLD_H_
