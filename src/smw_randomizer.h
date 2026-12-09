// SMW Randomizer ROMs (authorblues.github.io/smwrandomizer, v2.2): what the randomizer
// does by patching 65816 code, done in C from the tables it writes (SMW_RANDOMIZER; see
// smw_randomizer.c and the development notes, 2026-12-04).
#ifndef SMW_RANDOMIZER_H_
#define SMW_RANDOMIZER_H_

#include <stdbool.h>
#include <stddef.h>
#include "types.h"

#ifdef SMW_RANDOMIZER
// What the title screen and file select of a randomizer ROM say (no game state needed:
// the 3DS ROM picker uses it too). rom: the headerless ROM.
typedef struct RandomizerInfo {
  char version[8];  // "2.2"
  char seed[9];     // "5EED0009" (8 hex digits)
} RandomizerInfo;
// The ROM offsets Randomizer_Detect reads (a picker can read just these).
enum {
  kRandomizerTitlePc = 0x2B6D7,  // title screen line: "V2.2 @SEED-CHKS", 19 stripe tiles
  kRandomizerTitleLen = 19 * 2,
  kRandomizerFilePc = 0x2B88E,   // file select "1 PLAYER GAME" -> "1P RANDOMIZER"
  kRandomizerFileLen = 13 * 2,
};
bool Randomizer_DetectParts(const uint8 *title, const uint8 *file, RandomizerInfo *info);
bool Randomizer_Detect(const uint8 *rom, size_t size, RandomizerInfo *info);

extern bool g_rando;  // the data's ROM (kRom) is a randomizer ROM

// Data loaded (SmwCpuInitialize): looks at the ROM inside the data.
void Randomizer_Init(void);
// A byte/word of the data's ROM at a SNES address (LoROM), 0 outside it.
uint8 Rando_RomByte(uint32 snes_addr);
uint16 Rando_RomWord(uint32 snes_addr);
// The ROM has these bytes at snes_addr (a randomizer patch is there).
bool Rando_RomHas(uint32 snes_addr, const uint8 *bytes, size_t n);

// ---- per feature (sections of smw_randomizer.c) ----

// [noyoshi] begin
// Level entry and exit: the no-Yoshi intro scenes, and the code patches the randomizer
// always applies there (canonicalizeBaseRom) or per option. Read from the ROM once
// (Rando_NoYoshiInit); hooks in smw_00.c, smw_01.c, smw_04.c, smw_05.c, smw_0d.c.
typedef struct RandoLevelEntry {
  uint8 forced_intro_from;  // $05:DA1D: translevels from here on get intro 3 (0x52; 0x60: never)
  bool intro_table;         // $05:DA2C JSR $8E19: intro per translevel (nibbles at $05:8E39), else
  uint8 intro_tileset[5];   //   by the level's tileset: $05:D760
  uint8 intro[0x100];       //   that table: intro scene 0-5 per translevel, 6+ none
  bool timeup_fix;          // $00:8E21/$00:D0E6: TIME UP only when the timer ran out ($0F30 bit 7)
  bool wush;                // $0D:A531/$05:D7D4: secondary-exit flag per screen exit ($19D8 bit 1)
  bool layer2_reset;        // $00:970F JSR $BA4D: layer 2 offset and $1412 cleared entering a room
  bool infinite_lives;      // $00:D0D8: DEC $0DBE NOPed
  uint8 start_lives;        // $00:9E25 (4; 98 with infinite lives)
  int16 mole_trans;         // $01:E2FD: slow Monty Moles in this translevel (-1: on submap 1)
} RandoLevelEntry;
extern RandoLevelEntry g_rando_level;
// The no-Yoshi intro scene (0-5) LoadLevel uses, -1 for none ($05:DA19-$05:DA37).
// layer1_tileset: the level's layer 1 header byte 4, low nibble.
int Rando_NoYoshiIntro(uint8 translevel, uint8 layer1_tileset);
// [noyoshi] end

// [water] begin
// Per-sublevel slippery/water flags ($03:FDE0): the patch at $00:A6D5 is in the ROM.
extern bool g_rando_level_flags;
// LoadLevel ($05:D8BB): remember the sublevel number ($010B).
void Rando_WaterLoadLevel(uint16 sublevel);
// InitializeLevelRAM_00A6CC ($00:A6D5, only when g_rando_level_flags): $86/$85 from the table.
void Rando_WaterLevelFlags(void);
// GameMode19_Cutscene_GameMode1BEntry ($00:9501): clears $85/$86.
void Rando_WaterCutscene(void);
// [water] end

// [overworld] begin
// Overworld, events, save points, message boxes, status bar, credits (fixOverworldEvents,
// fixSaveLocations, fixSwitchPalaceEventNumbers, fixMessageBoxes, fixBlockPaths, the
// devmode cheat...): what Rando_OverworldInit read from the ROM; the hooks in smw_00.c,
// smw_03.c, smw_04.c, smw_05.c, smw_0c.c look at these (only when g_rando).
typedef struct RandoOw {
  bool title_oam;        // $00:9AA4 JSL $04FFB1: OAM cleared after the title's ow sprites
  bool boo;              // $04:FD7F: Boos only on their house's submap, not on tile 0x7A
  uint8 spr_first;       // $04:F6B0: LoadOverworldSprites pre-runs slots from this one
  uint8 spr_timer_end;   // $04:F802: slots below this count their $0E25 down
  uint8 spr_prerun[16];  // $04:F665,x: how often each slot is pre-run
  uint8 boo_submap[16];  // $04:F65C,x: the Boo's submap (0 main map, 1 a submap)
  uint16 boo_pos[16][2]; // $04:F617/F619 + 5x: the Boo's starting position
  bool always_bgm;       // $04:8E2E BRA: the submap's music after every level
  bool castle_crush;     // $04:E6C5, $04:EF22: JSR $A235 (+0x110 at a section's last row)
  bool castle_crush_ee26;  // $04:EE26: JSR $A235 over the STA $7F837B (index not stored)
  uint8 event_max;       // $04:D859: events 0..event_max-1 loaded with the overworld
  uint8 save_mode;       // $04:8F8A: kRandoSave*
  uint8 save_n;          // moved save points: count, tables at $04:A1D5/A1F5/A215
  bool bonus_exits;      // $00:8F8F: the bonus star counter shows $1F2E (exits done)
  bool block_paths;      // $03:92F8: Roy/Larry block paths picked by translevel
  uint8 block_trans;     // ... CMP #xx
  uint16 block_tab[2];   // $03:9307, $03:930C: the tables (carry set, clear)
  uint8 msg_trans[23];   // $05:A590: message boxes' translevels (bit 7: 2nd message)
  uint8 sprite_gfx[128]; // $00:A8C3: sprite GFX files per tileset (sp4: $00:A8F2)
  uint16 switch_tiles[32];  // $05:B29B: switch palace cutscene blocks (tile, props)
  bool dev_exit;         // devmode: $00:A268/A273 start+select exits any level (A: secret)
  bool dev_fly;          // devmode: $00:CC84 L+A debug flight / free movement
  bool dev_roam;         // devmode: $04:9291 free roaming overworld
  bool dev_paths;        // devmode: $04:DA5C, $04:DA9F, $04:E460, $04:E611 all paths
} RandoOw;
enum { kRandoSaveOriginal, kRandoSaveAll, kRandoSaveNone, kRandoSaveMoved };
extern RandoOw g_rando_ow;
// OWSpr0A_Boo ($04:FD70) after the position update, with the randomizer's code
void Rando_OwBoo(uint8 k, PointU16 pt);
// OwProcess02_HandleLevelBeaten ($04:8F8A): save here? (moved/all/none save points)
bool Rando_OwIsSavePoint(void);
// Events >= 0x70 (switch palaces): the ROM reads past the 0x70-entry tables
uint16 Rando_OwEventTileLoc(uint8 ev);    // $04:D85D,x
uint16 Rando_OwEventTileVram(uint8 ev);   // $04:D93D,x
// $04:A235: castle crush row below (the section's last row: +0x110)
static inline uint16 Rando_OwCastleRow(uint16 a) {
  return (a & 0xFF) >= 0xF0 ? a + 0x110 : a + 0x10;
}
// PlayerState00's debug flight/free movement ($00:CC86); true: skip the rest (free move)
bool Rando_DevFly(void);
// [overworld] end

// [enemies] begin
// Yoshi's shell powers (randomizeEnemyProperties), see smw_randomizer.c.
void Rando_YoshiClearPowers(void);
void Rando_YoshiShellPowers(uint8 k, uint8 j);
bool Rando_YoshiSpitsFire(uint8 j, uint8 k);
void Rando_PlayerJumped(void);
uint8 Rando_PlayerMaxSpeed(uint8 m);
// Values the randomizer writes into code (the original ones without a randomizer ROM).
extern uint8 g_rando_lakitu_throw;      // $01:EA32: Lakitu's thrown sprite (spiny egg)
extern uint8 g_rando_hammer_item;       // $02:DAC4: hammer bro's extended sprite (hammer)
extern int8 g_rando_chain_speed[2];     // $02:D63A/$02:D634: ball 'n' chain rotation
extern uint8 g_rando_bait_tile, g_rando_bait_prop;  // $02:E6AD/$02:E6B7: Fishin' Lakitu's bait
extern bool g_rando_bait_hurts;         // $02:E6E4: touching the bait hurts (JSL $00:F154)
bool Rando_SoundStore(uint32 addr, bool wide);
// [enemies] end

// [powerups] begin
// Power-up options (randomizer.powerup.js: random power-ups with the hammer suit, no cape,
// small only, no Yoshi). The tables they change (block contents, roulette, goal items,
// flying [?]s, sprite properties, Yoshi's egg, Peach's item, title demo...) are read from
// the ROM at the hooks when g_rando; the code patches are checked once at init:
typedef struct RandoPowerups {
  bool hammer;          // addHammerSuit: Mario's fireball is a hammer ($00:FECE, $02:9FC8...)
  uint8 hammer_maxspd;  //   its fall speed limit and gravity ($02:9FCE, $02:9FD3)
  uint8 hammer_grav;
  uint8 hammer_tile;    //   tile and size in the mode 7 rooms ($02:A082, $02:A0A1)
  uint8 hammer_size;
  uint8 roulette_shift; // $01:C327: LSRs of 6 left (randomizePowerups NOPs them: faster)
  bool koopa_nocape;    // removeCape: super koopa's feather spawn without its slot search
  bool berry_nomushroom;  // removeAllPowerups: 10 red berries give no egg ($01:F0F0 BRA)
  bool midpoint_nogrow;   // removeAllPowerups: the midpoint doesn't make Mario big ($00:F2E2)
  bool invis_mushroom_gone;  // removeAllPowerups: invisible mushroom erases itself ($03:C30F)
  bool baby_yoshi_cop;  // removeYoshi: COP over Yoshi's LDA #$08 ($03:C067): status = A
} RandoPowerups;
extern RandoPowerups g_rando_pw;
const uint8 *Rando_DemoInput(void);  // the ROM's title demo input ($00:9C1F, fixDemo)
uint8 Rando_SpawnFireballXSpeed(uint8 dir);
void Rando_HammerMove(uint8 k);
void Rando_HammerDraw(uint8 k, uint8 j);
void Rando_SuperKoopaNoCape(uint8 k);
void Rando_SpritePropertyTables(uint8 k, uint8 id);
void Rando_SpriteStatusPastTable(uint8 k, uint8 status);
// [powerups] end

// [bosses] begin
// Bosses, keys, Chocolate Island 2 and the ending (randomizer.js randomizeBossDifficulty,
// randomizePipeBosses, randomizeKeyLocations, randomizeCI2, performCopy's CI2/Sunken
// Ghost Ship translevels, randomizer.text.js randomizeEndGameText, rewriteCredits):
// constants in the game's code and small code tables the converter doesn't extract, read
// from the ROM once (Randomizer_Init). Only valid while g_rando.
typedef struct RandoBosses {
  uint8 kid_stomps;        // $01:CFCD Morton/Roy/Ludwig: stomps to defeat (3)
  uint8 kid_fireballs;     // $01:D3FF ... fireballs (12)
  uint8 iggy_stomp_push;   // $01:FD00 Iggy/Larry: $154C after a stomp (0x18)
  uint8 iggy_fire_push;    // $01:FD46 ... after a fireball (0x10)
  uint8 bigboo_hits;       // $03:81A2 Big Boo (3)
  uint16 reznor_step;      // $03:98C7 rotation per frame: CLC ADC #n or SEC SBC #n (+1)
  uint8 bowser_hits1;      // $03:A10B Bowser, phase 1 (2)
  uint8 bowser_hits2;      // $03:A683 ... phases 2 and 3 (2)
  uint8 wendy_hits;        // $03:CE1A Wendy/Lemmy (3)
  uint8 wendy_last_hit;    // $03:CED4 ... the hit that despawns the dummies (2)
  uint8 lemmy_ypos[8];     // $03:CC40 Wendy/Lemmy pipe heights
  uint8 entrance_xlo[8];   // $05:D750 level entrance X (setting 2: the Lemmy room)
  bool pipe_page1;         // $0D:C5F7 castle object 34's pipe body: map16 page 1 ...
  uint8 pipe_tile[2];      // $0D:C5FB, $0D:C603 ... tiles (0x9D, 0x9E on page 0)
  uint8 ci2_translevel;    // $05:DAE5 (0x24)
  uint16 ci2_sprites[9];   // $05:DB1A CI2 rooms' sprite data (shuffled with the layer 1)
  uint8 sgs_translevel;    // $04:8DD8 Sunken Ghost Ship (0x18)
  bool keys;               // randomizeKeyLocations: keys in bubbles and exploding blocks
  uint8 key_sprite;        // $02:CC34 the sprite that comes out carryable (0x80)
  uint8 explode_spr[5];    // $01:83AE exploding block contents, [4] = key
  uint8 bubble_prop[5];    // $02:CC03 bubble contents' YXPPCCCT, tiles, sprites
  uint8 bubble_tile[2][5]; // $02:CC08, $02:CC0D
  uint8 bubble_spr[5];     // $02:CBFE
  uint8 peach_letters;     // $03:AEBB the ending's message from Peach: letters (84)
  uint8 peach_time[84];    // $03:AE5B frames per letter
  uint16 peach_text[168];  // $03:D524 X/Y, tile/YXPPCCCT per letter
  uint8 ending_powerup;    // $0C:9FF9 Mario's power-up in the ending (1)
} RandoBosses;
extern RandoBosses g_rando_boss;
// A boss/key/ending constant: the ROM's (randomizer) or the game's. Game files define it
// as just `orig` without SMW_RANDOMIZER.
#define RANDO_BOSS(field, orig) (g_rando ? g_rando_boss.field : (orig))
// Exploding block/bubble/Bowser statue init ($01:83A4): $C2 and the returned index.
uint8 Rando_ExplodingBlockInit(uint8 k);
// A bubble pops or an exploding block shatters into sprite `id` (JSL $02:CC33).
void Rando_KeySpriteInit(uint8 k, uint8 id);
// [bosses] end

#define RANDO_ON g_rando
#else
#define RANDO_ON 0
#define RANDO_BOSS(field, orig) (orig)
#endif  // SMW_RANDOMIZER

#endif  // SMW_RANDOMIZER_H_
