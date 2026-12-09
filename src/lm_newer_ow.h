// Lunar Magic 3.40+ hacks: overworld behaviour the newer versions changed (lm_newer_ow.c).
// Only in SMW_LM_NEWER builds (the 3DS); the PC build stays upstream's.
#ifndef SMW_LM_NEWER_OW_H_
#define SMW_LM_NEWER_OW_H_

#include "types.h"

// Chunk "LMOW" after kLmFeatures (the console converter's lenient mode, LmNewerOwChunk in
// src/platform/3ds/assets_compile.c), only when a hack needs it.
typedef struct LmNewerOw {
  uint8 version, flags, intro_submap, pad;
  uint8 ow_map16[4];  // the overworld layer 1 Map16's address, 0: $05:D000 (the game's)
} LmNewerOw;
enum {
  kLmNewerOw_IntroHook = 1 << 0,  // the intro-level hook: submap from intro_submap
  kLmNewerOw_IntroSave = 1 << 1,  // ... and the game is saved there
  kLmNewerOw_ThrowBlockKeyInit = 1 << 2,  // sprite 0x53's init is the key's (carryable at once)
  kLmNewerOw_IntroEveryTime = 1 << 3,  // with IntroHook: 3.0x's form, not only in the intro level
  kLmNewerOw_Bg12nba77 = 1 << 4,  // $0F:F9F0 BNE: the overworld load sets BG12NBA to 0x77
  kLmNewerOw_Layer3Slots = 1 << 5,  // $0F:F9F7 CLC: the graphics upload loads LG1-LG4 too
  kLmNewerOw_BorderHook = 1 << 6,  // $00:A153 JSL: no border with an ExGFX layer 3 tilemap
  kLmNewerOw_Layer3Settings = 1 << 7,  // $00:A01F / $05:C40C JSL: the layer 3 settings
};

// Lunar Magic's layer 3 settings ($00:A01F, InitializeLevelLayer3): a = $1BE3 (the level's
// layer 3 image setting); returns the value the game goes on with (0: no layer 3 image).
uint8 LmNewer_Layer3Settings(uint8 a);
// $05:C40C (ScrollLayer3): true when Lunar Magic's code scrolled layer 3 (the game's doesn't).
bool LmNewer_ScrollLayer3(void);

// Lunar Magic's hook at $00:A153 (overworld load): true when the game's border (stripe image
// 6) is skipped because the overworld's layer 3 tilemap came from ExGFX ($7FC01A bit 7).
bool LmNewer_SkipOwBorder(void);

// A chunk after kLmFeatures (lm.c), NULL if there's none with that tag.
const uint8 *LmExtChunk(const char tag[4], uint32 *size);

// The intro level's message ended (Spr03E, $01:E75B, sprite slot *k): true when the hack's own
// hook did the work (submap, save), false when the game's code runs as usual. After a save,
// *k is the X the hack's code leaves (see lm_newer_ow.c).
bool LmNewer_IntroMessageEnded(uint8 *k);

// ProcessNormalSprites' loop ($01:80A7, `LDX #$0B : ... JSR $8127 : DEX : BPL`): the slot it
// goes on from, i or the X such a hook left (once).
int8 LmNewer_SpriteLoopX(int8 i);

// A normal sprite's init (SprStatus01_Init, $01:8172): true when a Lunar Magic 3.40+ hack has
// its own init for it and that ran.
bool LmNewer_SpriteInit(uint8 k);

// Lunar Magic's $0F:F9E0 after the graphics upload (lm.c LmFunc_UpdateBG12NBA), with its two
// options: the overworld load (game mode 0x0C) puts BG1/BG2 tiles at VRAM $7000 (BG12NBA
// 0x77), and the 4 layer 3 slots LG1-LG4 are loaded to VRAM $4000-$4FFF: the level's own
// (info: its 16 graphics words, NULL when $7FC009 isn't 0x41/0x42) or the game's 0x28-0x2B.
void LmNewer_UpdateBG12NBA(const uint16 *info);

// The overworld layer 1 Map16's address as the game's code sees it ($0FBE pointers: base +
// 8 * tile), $D000 or the hack's.
uint16 LmNewer_OwMap16Base(void);
// The 4 words of the overworld Map16 tile at that address (kMap16Data_OverworldLayer1).
const uint16 *LmNewer_OwMap16Tile(uint16 addr);

// The game's own tables and code that a hack hex-edited (the converter's chunks "GTAB" and
// "GPAT", GameTablesChunk in src/platform/3ds/assets_compile.c):
// the n bytes at SNES address addr as the hack has them, else orig (the C game's array).
const uint8 *LmGameTable(uint32 addr, const void *orig, uint32 n);
enum {
  kLmGamePatch_TitleDemoInput = 1 << 0,  // $00:9C82 NOP : LDA #imm: the title demo's input
  kLmGamePatch_NoFadeMosaic = 1 << 1,  // $00:9F66 RTS: fades don't write MOSAIC
  kLmGamePatch_FlyingBlocksAt7FC500 = 1 << 2,  // $04:F290: the flying switch blocks' table moved
  kLmGamePatch_CustomSprites = 1 << 3,  // Sprite Tool / PIXI: entries with extra bit 2 are custom (shooters/generators left out)
  kLmGamePatch_ItemMemory3Fix = 1 << 4,  // item memory setting 3 neither marks nor reads ($00:C058, $0D:A62B..)
  kLmGamePatch_WalljumpFix = 1 << 5,  // the Walljump/Note Block Glitch Fix ($00:E9F6, $00:EA16, $00:EC7E, $00:ED1C)
  kLmGamePatch_NoChocolateIsland2Gimmick = 1 << 6,  // a BRA over the JSR $DAEF at $05:DAE1 or $05:DAE6: CI2's rooms not switched
};
// The flags above (0 without the chunk); *demo_input: the title demo's input.
uint8 LmGamePatch(uint8 *demo_input);
// The Walljump/Note Block Glitch Fix's code (kLmGamePatch_WalljumpFix; smw_00.c calls them
// where the patch's JSLs are): the push out of the wall at once (its NoClipping, $00:E9F6);
// a block's side ($00:EC7E, a = the game's $00:E90A value): sets $77, moves Mario, returns
// the value set; big Mario in a one-block-high gap ($00:ED1C, before $77 = $77 & $FC | 9).
void LmNewer_WalljumpPushOut(void);
uint8 LmNewer_WalljumpBlockSide(uint8 a);
void LmNewer_WalljumpLowGap(void);
// Game mode 10 ($0096A1): whether the screen before a level from overworld tile `tile` shows
// MARIO START (the game: not from tile 0x56), with a hack's own test there ("GTAB").
bool LmNewer_LoadingLettersTile(uint8 tile);
// Word i of a table of n words (LmGameTable; the chunk's bytes needn't be aligned).
uint16 LmGameTableWord(uint32 addr, const uint16 *orig, uint32 n, int i);
// LmGameTable for code that runs every frame: the bytes looked up once per assets (slot: one
// of kLmGameCode_*, each always with the same addr and n).
enum {
  kLmGameCode_VScroll, kLmGameCode_AutoRun, kLmGameCode_FireFlower, kLmGameCode_Bounce,
  kLmGameCode_FadeTimer, kLmGameCode_FadeWait, kLmGameCode_N
};
const uint8 *LmGameTableFast(int slot, uint32 addr, const void *orig, uint32 n);
// Hex edits of the game's code (chunk "GTAB"; each the game's behaviour unless the hack's bytes
// are the form named):
uint8 LmNewer_Layer3Y(int i, uint8 orig);  // $00:9FD9/9FDE/A003/A015 `LDA #imm` (layer 3 Y, i 0-3)
int LmNewer_OwCloudX(int x);  // $04:F78E `SBC #imm` for `ADC $F6D8,y`: x = -(imm + 1)
bool LmNewer_TitleWindowSkipped(void);  // $00:9AAD `JMP $9AC0`: no window setup, no circle
uint8 LmNewer_TitleWindow(int i, uint8 orig);  // $00:9AAD.. `LDA #imm : STA $41+i` (i 0-3)
bool LmNewer_TitleCircleSkipped(void);  // $00:9436 `JMP $9417`: mode 06 ends with its timer
bool LmNewer_KeepYSpeedIntoLevel(void);  // $00:986A `STZ $7D` NOPed
uint8 LmNewer_FireFlowerFlip(uint8 frames);  // $01:C34B `AND #$08 : LSR #3` changed
bool LmNewer_PresentsWaits(void);  // $00:940F `LDA $1DF5` for `DEC`: mode 01 waits for 0
uint8 LmNewer_FadeTimer(void);  // $00:9F2A: the fades' $0DB1 (the game's 1)
bool LmNewer_FadeNoWait(void);  // $00:9F72 `BPL` NOPed: a fade steps every frame
bool LmNewer_VScrollTest(uint8 flag);  // $00:F875: scroll up to Mario (the game: !flag, on ground)
bool LmNewer_AutoRun(void);  // $00:D717 `BVC $00`: the run speeds without Y
// A sprite's property ("tweaker") byte as the hack has it: table t (0-5: $1656, $1662, $166E,
// $167A, $1686, $190F; the game's at $07:F26C + 0xC9 * t), sprite number id; orig is the C
// game's table, read for numbers past 0xC8 as before.
uint8 LmSpriteTweaker(int t, const uint8 *orig, uint8 id);
#ifdef SMW_LM_NEWER  // (smw_07.c, smw_02.c: the C game's table without the flag)
#define LM_SPRITE_TWEAKER(t, orig, id) LmSpriteTweaker(t, orig, id)
#else
#define LM_SPRITE_TWEAKER(t, orig, id) (orig)[id]
#endif

// Lunar Magic's midway entrances with their own settings (src/lm_midway.c, chunk "MIDW").
// From the overworld with the midway flag ($05:D9E3): *screen = the midway screen (bit 4
// added), Mario's position, the layers, $192A, $13CD set when the level has its own settings,
// *r2 = what $02 becomes. Returns -1, or the level to load instead (its midway entrance is
// that level's; LoadLevel goes on at $05:D8B7 with it).
int LmNewer_MidwayEntrance(uint16 level, uint8 *screen, uint8 *r2);
// A screen exit to a level's main entrance with exit flag bit 3 ($192A bit 6, $05:D979): true
// when it goes to the level's midway entrance instead (set as above; LoadLevel goes on at
// $05:D9A1 with *screen as the entrance screen, the level header's settings skipped).
bool LmNewer_MidwayFromExit(uint16 level, uint8 f400, uint8 *screen, uint8 *r2);
// $04 for the layer 2 start position (lm.c LmHook_LoadLevelB): the routine's when it set
// it for this level, else r4 ($06:FC00).
uint8 LmNewer_MidwayR4(uint16 level, uint8 r4);

#endif  // SMW_LM_NEWER_OW_H_
