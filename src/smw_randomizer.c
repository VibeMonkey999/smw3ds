// SMW Randomizer ROMs (SMW_RANDOMIZER; the development notes, 2026-12-04).
//
// The SMW Randomizer (authorblues.github.io/smwrandomizer, v2.2, JavaScript) changes a
// USA ROM in two ways: data (level order, sublevels, exits, overworld, names, palettes,
// enemies in level data...), which the converter extracts like any ROM's and the C game
// then uses as it is; and 65816 code: small patches in the game's routines, many of them
// reading tables the randomizer writes into free ROM space (no-Yoshi intros per level,
// water/slippery per sublevel, ...). The C game never runs ROM code, so this file does
// those patches in C, reading the randomizer's tables from the ROM inside the data
// (kRom), with small hooks in smw_0x.c. Each feature checks that its patch is in the ROM
// (the bytes the randomizer writes at the hook), so options that weren't chosen keep the
// game's behavior.
//
// Only active when the data's ROM is a randomizer ROM (g_rando); with SMW_RANDOMIZER off
// the hooks compile to the original code.
#include "smw_randomizer.h"

#ifdef SMW_RANDOMIZER
#include <stdio.h>
#include <string.h>
#include "smw_rtl.h"
#include "variables.h"
#include "funcs.h"
#include "assets/smw_assets.h"

bool g_rando;

// ---- detection ----

// The title screen's font: 0-9, A-Z, then . , * - ! (the randomizer's charToTitleNum).
static int TitleChar(uint8 tile) {
  if (tile < 10)
    return '0' + tile;
  if (tile < 36)
    return 'A' + tile - 10;
  switch (tile) {
  case 36: return '.';
  case 39: return '-';
  case 0x76: return '@';
  case 0xFC: return ' ';
  }
  return 0;
}

static bool IsHex(int c) {
  return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
}

// title: kRandomizerTitleLen bytes from kRandomizerTitlePc; file: kRandomizerFileLen
// bytes from kRandomizerFilePc. The randomizer writes "V<version> @<seed>-<checksum>"
// centered in the title screen's 19-tile line and "1P RANDOMIZER" over "1 PLAYER GAME".
bool Randomizer_DetectParts(const uint8 *title, const uint8 *file, RandomizerInfo *info) {
  static const char kFile[] = "1P RANDOMIZER";
  for (int i = 0; i < 13; i++)
    if (TitleChar(file[i * 2]) != kFile[i])
      return false;
  char s[20];
  for (int i = 0; i < 19; i++) {
    int c = TitleChar(title[i * 2]);
    if (!c)
      return false;
    s[i] = (char)c;
  }
  s[19] = 0;
  const char *p = s;
  while (*p == ' ')
    p++;
  if (*p++ != 'V')
    return false;
  const char *at = strchr(p, '@');
  if (!at || at - p < 2 || at[-1] != ' ' || at - 1 - p >= (int)sizeof(info->version))
    return false;
  for (int i = 0; i < 8; i++)
    if (!IsHex(at[1 + i]))
      return false;
  if (at[9] != '-')
    return false;
  if (info) {
    memcpy(info->version, p, at - 1 - p);
    info->version[at - 1 - p] = 0;
    memcpy(info->seed, at + 1, 8);
    info->seed[8] = 0;
  }
  return true;
}

bool Randomizer_Detect(const uint8 *rom, size_t size, RandomizerInfo *info) {
  if (size != 0x80000)  // the randomizer takes the USA ROM only and doesn't expand it
    return false;
  return Randomizer_DetectParts(rom + kRandomizerTitlePc, rom + kRandomizerFilePc, info);
}

// ---- ROM access ----

uint8 Rando_RomByte(uint32 snes_addr) {
  if (!(snes_addr & 0x8000))
    return 0;
  uint32 o = ((snes_addr >> 16) & 0x7f) << 15 | (snes_addr & 0x7fff);
  return o < kRom_SIZE ? kRom[o] : 0;
}

uint16 Rando_RomWord(uint32 snes_addr) {
  return Rando_RomByte(snes_addr) | Rando_RomByte(snes_addr + 1) << 8;
}

bool Rando_RomHas(uint32 snes_addr, const uint8 *bytes, size_t n) {
  for (size_t i = 0; i < n; i++)
    if (Rando_RomByte(snes_addr + i) != bytes[i])
      return false;
  return true;
}

static void Rando_NoYoshiInit(void);
static void Rando_WaterInit(void);
static void Rando_OverworldInit(void);
static void Rando_EnemiesInit(void);
static void Rando_PowerupsInit(void);
static void Rando_BossesInit(void);

void Randomizer_Init(void) {
  RandomizerInfo info;
  g_rando = kRom && Randomizer_Detect(kRom, kRom_SIZE, &info);
  if (g_rando)
    printf("SMW Randomizer v%s ROM, seed %s: its code patches are done in C.\n",
           info.version, info.seed);
  Rando_NoYoshiInit();
  Rando_WaterInit();
  Rando_OverworldInit();
  Rando_EnemiesInit();
  Rando_PowerupsInit();
  Rando_BossesInit();
}

// ---- per feature ----

// [noyoshi] begin
// Level entry and exit (randomizer.js: randomizeNoYoshi; canonicalizeBaseRom, always
// applied; performCopy's translevel constants in code; the infinite lives cheat).
RandoLevelEntry g_rando_level;

#define ROM_HAS(addr, ...) \
  Rando_RomHas(addr, (const uint8[]){ __VA_ARGS__ }, sizeof((const uint8[]){ __VA_ARGS__ }))

static void Rando_NoYoshiInit(void) {
  RandoLevelEntry *e = &g_rando_level;
  memset(e, 0, sizeof(*e));
  e->forced_intro_from = 0x52;
  e->start_lives = 4;
  e->mole_trans = -1;
  if (!g_rando)
    return;
  // The operands of instructions the randomizer changes (only the operand), when the
  // instruction is still there: the USA ROM's values otherwise.
  if (ROM_HAS(0x05DA19, 0xAD, 0xBF, 0x13, 0xC9))  // LDA $13BF / CMP #$52
    e->forced_intro_from = Rando_RomByte(0x05DA1D);
  if (ROM_HAS(0x009E24, 0xA9))  // LDA #$04: lives at the start
    e->start_lives = Rando_RomByte(0x009E25);
  // performCopy, YI2 copied elsewhere: LDY $0DB3 / LDA $1F11,y / TAY -> LDY $13BF / NOP,
  // and CPY #$01 (submap 1) -> CPY #translevel.
  if (ROM_HAS(0x01E2F6, 0xAC, 0xBF, 0x13, 0xEA, 0xA9, 0x68, 0xC0))
    e->mole_trans = Rando_RomByte(0x01E2FD);
  // randomizeNoYoshi: CMP $05D760,x / BEQ / DEX / BPL -> JSR $8E19 / TAX / CPX #$06 / BCC.
  e->intro_table =
      ROM_HAS(0x05DA2C, 0x20, 0x19, 0x8E, 0xAA, 0xE0, 0x06, 0x90, 0x04, 0xEA) &&
      ROM_HAS(0x058E19, 0x5A, 0xA9, 0x06, 0xAC, 0x00, 0x01, 0xC0, 0x1B, 0xB0, 0x14, 0xAD, 0xBF,
              0x13, 0x4A, 0xAA, 0xBD, 0x39, 0x8E, 0xB0, 0x04, 0x29, 0x0F, 0x80, 0x06, 0x29, 0xF0,
              0x4A, 0x4A, 0x4A, 0x4A, 0x7A, 0x60);
  for (int i = 0; i < 5; i++)
    e->intro_tileset[i] = Rando_RomByte(0x05D760 + i);
  for (int t = 0; t < 0x100; t++) {
    uint8 b = Rando_RomByte(0x058E39 + (t >> 1));
    e->intro[t] = (t & 1) ? b >> 4 : b & 0xF;
  }
  // canonicalizeBaseRom: no "TIME UP" when dying in a level whose timer is 0.
  e->timeup_fix =
      ROM_HAS(0x008E21, 0x22, 0xAC, 0xD6, 0x03, 0xEA) && ROM_HAS(0x008E4F, 0xD0, 0x1E) &&
      ROM_HAS(0x008E60, 0xAD, 0x32, 0x0F, 0x0D, 0x33, 0x0F, 0xD0, 0x07, 0xA9, 0xFF, 0xEA, 0x22,
              0xBE, 0xD6, 0x03) &&
      ROM_HAS(0x00D0E6, 0x22, 0xC5, 0xD6, 0x03, 0xEA) &&
      ROM_HAS(0x03D6AC, 0xAD, 0x9B, 0x0D, 0xC9, 0xC1, 0xF0, 0x08, 0xAD, 0x30, 0x0F, 0x30, 0x03,
              0xA9, 0x01, 0x6B, 0xA9, 0x00, 0x6B, 0x8D, 0x30, 0x0F, 0x5C, 0x06, 0xF6, 0x00, 0xA0,
              0x0B, 0xAD, 0x31, 0x0F, 0xAE, 0x30, 0x0F, 0x30, 0x01, 0x1A, 0x6B);
  // canonicalizeBaseRom: "WUSH" screen exits (Lunar Magic's format, bit 1 = secondary exit).
  e->wush = ROM_HAS(0x0DA531, 0x9D, 0xD8, 0x19, 0x60) && ROM_HAS(0x05D7D4, 0x20, 0x67, 0x8E) &&
            ROM_HAS(0x058E67, 0xBD, 0xD8, 0x19, 0x29, 0x02, 0x8D, 0x93, 0x1B, 0x60);
  // canonicalizeBaseRom: layer 2 reset when changing rooms.
  e->layer2_reset = ROM_HAS(0x00970F, 0x20, 0x4D, 0xBA) &&
                    ROM_HAS(0x00BA4D, 0xEE, 0x04, 0x14, 0xA2, 0x03, 0x74, 0x26, 0xCA, 0x10, 0xFB,
                            0x9C, 0x12, 0x14, 0x60);
  // cheat "infinite lives": DEC $0DBE NOPed.
  e->infinite_lives = ROM_HAS(0x00D0D8, 0xEA, 0xEA, 0xEA);
}

int Rando_NoYoshiIntro(uint8 translevel, uint8 layer1_tileset) {
  const RandoLevelEntry *e = &g_rando_level;
  if (translevel >= e->forced_intro_from)
    return 3;
  if (e->intro_table) {  // $05:8E19
    if (misc_game_mode >= 0x1B)  // the ending
      return -1;
    uint8 v = e->intro[translevel];
    return v < 6 ? v : -1;
  }
  for (int x = 4; x >= 0; x--)
    if (layer1_tileset == e->intro_tileset[x])
      return x;
  return -1;
}
#undef ROM_HAS
// [noyoshi] end

// [water] begin
// randomizeFlags (always run, also with default options): a flags byte per sublevel at
// $03:FDE0 (0x200 bytes; bit 7 slippery, bit 4 half-slippery (0x90 = $86 value), bit 0
// water). The game's own flags, entrance action 5 (slippery: ROR $86) and 7 (water:
// STY $85), are replaced by this table, so options slippery/addwater/delwater move them
// to other sublevels. Patches:
// - $05:D8B9 (level load): the sublevel number ($0E, 16 bit) is also stored to $010B.
// - $00:A6D5 (InitializeLevelRAM_00A6CC): JSR $F9F5, which sets $86 = flags & 0xF0 and
//   $85 = flags & 1 for sublevel $010B, instead of LDA $192A; action 5 no longer does
//   ROR $86, and $00:A734 (STY $85 for action 7) is NOPed.
// - $00:9501 (GameMode19_Cutscene_GameMode1BEntry, every frame): JSR $B091 clears $85
//   and $86 (a castle cutscene runs InitializeLevelRAM with the last level's $010B).
// Tide water (setSublevelTide), sprite buoyancy and fixDemo (title demo input) are level
// data the converter reads.
bool g_rando_level_flags;
static bool s_rando_sublevel_store, s_rando_cutscene_clear;

static void Rando_WaterInit(void) {
  // $05:D8BB: STA $010B, then the layer pointers loaded with a 16-bit A.
  static const uint8 kStore[] = { 0x8D, 0x0B, 0x01, 0x0A, 0x18, 0x65, 0x0E, 0xA8 };
  // $00:A6D5: JSR $F9F5; CMP #$00; BEQ; CMP #$05; BNE, and $00:F9F5 reading $03:FDE0,x.
  static const uint8 kJsr[] = { 0x20, 0xF5, 0xF9, 0xC9, 0x00, 0xF0, 0x04, 0xC9, 0x05, 0xD0, 0x36 };
  static const uint8 kSub[] = { 0xC2, 0x10, 0xAE, 0x0B, 0x01, 0xBF, 0xE0, 0xFD, 0x03, 0x29,
                                0xF0, 0x85, 0x86, 0xBF, 0xE0, 0xFD, 0x03, 0x29, 0x01, 0x85,
                                0x85, 0xE2, 0x10, 0xAD, 0x2A, 0x19, 0x60 };
  static const uint8 kNops[] = { 0xEA, 0xEA };
  // $00:9501: JSR $B091; $00:B091: STZ $85; STZ $86; LDA $13C6; RTS.
  static const uint8 kCut[] = { 0x20, 0x91, 0xB0 };
  static const uint8 kCutSub[] = { 0x64, 0x85, 0x64, 0x86, 0xAD, 0xC6, 0x13, 0x60 };
  s_rando_sublevel_store = g_rando && Rando_RomHas(0x05D8BB, kStore, sizeof(kStore));
  g_rando_level_flags = g_rando && Rando_RomHas(0x00A6D5, kJsr, sizeof(kJsr)) &&
                        Rando_RomHas(0x00F9F5, kSub, sizeof(kSub)) &&
                        Rando_RomHas(0x00A734, kNops, sizeof(kNops));
  s_rando_cutscene_clear = g_rando && Rando_RomHas(0x009501, kCut, sizeof(kCut)) &&
                           Rando_RomHas(0x00B091, kCutSub, sizeof(kCutSub));
}

void Rando_WaterLoadLevel(uint16 sublevel) {
  if (s_rando_sublevel_store)
    WORD(g_ram[0x10B]) = sublevel;
}

void Rando_WaterLevelFlags(void) {
  uint16 sublevel = WORD(g_ram[0x10B]);
  uint8 flags = Rando_RomByte(0x03FDE0 + sublevel);
  flag_ice_level = flags & 0xF0;
  flag_underwater_level = flags & 1;
}

void Rando_WaterCutscene(void) {
  if (s_rando_cutscene_clear) {
    flag_underwater_level = 0;
    flag_ice_level = 0;
  }
}
// [water] end

// [overworld] begin
// Overworld, events, save points, message boxes, status bar, credits. The randomizer always
// applies fixOverworldEvents, fixSwitchPalaceEventNumbers, fixMessageBoxes, the bonus star
// counter patch, sp4 and fixBlockPaths; fixSaveLocations and the devmode cheat are options.
// Each is recognized by the bytes it writes (randomizer.js, v2.2).
RandoOw g_rando_ow;

static bool OwRomHas(uint32 addr, const char *hex) {
  uint8 b[64];
  size_t n = 0;
  for (; hex[2 * n] && n < sizeof(b); n++) {
    unsigned v;
    sscanf(hex + 2 * n, "%2x", &v);
    b[n] = (uint8)v;
  }
  return Rando_RomHas(addr, b, n);
}

static void Rando_OverworldInit(void) {
  RandoOw *o = &g_rando_ow;
  memset(o, 0, sizeof(*o));
  if (!g_rando)
    return;
  // fixOverworldEvents: the title screen's JSL $04F675 goes through $04:FFB1, which then
  // JMLs to $7F8000 (ResetSprites): the Boos drawn by the pre-run don't stay in OAM.
  o->title_oam = OwRomHas(0x009AA4, "22b1ff04") && OwRomHas(0x04FFB1, "2275f6045c00807f");
  // The Boos ($04:FD7F, $04:FFB9): only on the submap their ghost house is on ($04:F65C,x)
  // and not drawn while the tile at their starting position is 0x7A; no submap offsets.
  o->boo = OwRomHas(0x04FD7F, "f002a9015d5cf6d02c9b8a850a0a0a18650aaac220bd17f6186910"
                            "0020b9ffe230c97af010bb") &&
           OwRomHas(0x04FFB9, "850ae2204a4a4a4a850ac220bd19f618690800850ce22029f0"
                            "18650aeba50d0a650bebc230aabf00c87e855860");
  o->spr_first = OwRomHas(0x04F6AF, "a2") ? Rando_RomByte(0x04F6B0) : 13;
  o->spr_timer_end = OwRomHas(0x04F801, "e0") ? Rando_RomByte(0x04F802) : 13;
  if (o->spr_first > 16 || o->spr_timer_end > 16 || !o->boo)
    o->spr_first = o->spr_timer_end = 13, o->boo = false;
  for (int x = 0; x < 16; x++) {
    o->spr_prerun[x] = Rando_RomByte(0x04F665 + x);
    o->boo_submap[x] = Rando_RomByte(0x04F65C + x);
    o->boo_pos[x][0] = Rando_RomWord(0x04F617 + 5 * x);
    o->boo_pos[x][1] = Rando_RomWord(0x04F619 + 5 * x);
  }
  o->always_bgm = OwRomHas(0x048E2E, "8008");
  o->castle_crush = OwRomHas(0x04E6C5, "2035a2ea") && OwRomHas(0x04EF22, "2035a2ea") &&
                    OwRomHas(0x04A235, "4829ff00c9f00068900369ff00691000");
  o->castle_crush_ee26 = o->castle_crush && OwRomHas(0x04EE25, "182035a2ea7b837f");
  // fixSwitchPalaceEventNumbers: switch palaces use events 0x71-0x74; loaded up to 0x75
  o->event_max = OwRomHas(0x04D858, "c9") ? Rando_RomByte(0x04D859) : 0x6F;
  // fixSaveLocations
  if (OwRomHas(0x048F8A, "a207adc113dd7f8fd06c"))
    o->save_mode = kRandoSaveOriginal;
  else if (OwRomHas(0x048F8A, "a207adc113dd7f8fd000"))
    o->save_mode = kRandoSaveAll;
  else if (OwRomHas(0x048F8A, "a207adc113dd7f8f806c"))
    o->save_mode = kRandoSaveNone;
  else if (OwRomHas(0x048F8A, "a2") && OwRomHas(0x048F8C, "20b9a1e0") &&
           Rando_RomByte(0x048F90) == Rando_RomByte(0x048F8B) &&
           OwRomHas(0x048F91, "b070ea") &&
           OwRomHas(0x04A1B6, "ca301bbd15a2cd111fd0f5acd60dbdd5a1d91f1fd0eabdf5a1d9211fd0e260"))
    o->save_mode = kRandoSaveMoved, o->save_n = Rando_RomByte(0x048F8B);
  // the bonus star counter shows the number of events done
  o->bonus_exits = OwRomHas(0x008F8F, "ad2e1f");
  // fixBlockPaths: Roy's and Larry's block paths by translevel, not by submap
  if (OwRomHas(0x0392F8, "adbf13eaeaeac9") && OwRomHas(0x039306, "b9") && OwRomHas(0x03930B, "b9")) {
    o->block_paths = true;
    o->block_trans = Rando_RomByte(0x0392FF);
    o->block_tab[0] = Rando_RomWord(0x039307);
    o->block_tab[1] = Rando_RomWord(0x03930C);
  }
  // rewriteCredits: the ending's power-up (0-3, or 199: thanks BrunoValads)
  for (int i = 0; i < 23; i++)
    o->msg_trans[i] = Rando_RomByte(0x05A590 + i);
  for (int i = 0; i < 128; i++)  // 26 tilesets (an invalid one reads what follows)
    o->sprite_gfx[i] = Rando_RomByte(0x00A8C3 + i);
  for (int i = 0; i < 32; i++)
    o->switch_tiles[i] = Rando_RomWord(0x05B29B + 2 * i);
  // cheatOptions' devmode
  o->dev_exit = OwRomHas(0x00A267, "1000") && OwRomHas(0x00A272, "8000");
  o->dev_fly = OwRomHas(0x00CC84, "f035");
  o->dev_roam = OwRomHas(0x049291, "4caf92");
  o->dev_paths = OwRomHas(0x04DA5C, "eaeaeaeaeaeaeaeaea") && OwRomHas(0x04DA9F, "eaeaea") &&
                 OwRomHas(0x04E460, "8008") && OwRomHas(0x04E611, "eaeaeaeaeaeaeaeaea");
  printf("Randomizer overworld: boos %d, save points %d (%d), event max 0x%02X, "
         "devmode %d%d%d%d\n", o->boo, o->save_mode, o->save_n, o->event_max,
         o->dev_exit, o->dev_fly, o->dev_roam, o->dev_paths);
}

// $04:FD79-$04:FDDF with the randomizer's code ($04:FD7F, subroutine $04:FFB9).
void Rando_OwBoo(uint8 k, PointU16 pt) {
  RandoOw *o = &g_rando_ow;
  uint8 x = k;
  bool draw = false;
  if ((ow_players_map[player_current_character] != 0) == o->boo_submap[k & 15]) {
    // the overworld tile under the Boo's starting position ($7EC800: 16x16 tiles in
    // sections of 0x100, two sections per row)
    uint16 bx = o->boo_pos[k & 15][0] + 0x10, by = o->boo_pos[k & 15][1] + 8;
    uint8 lo = (uint8)((by & 0xF0) + ((bx & 0xFF) >> 4));
    uint8 hi = (uint8)(((by >> 8) << 1) + (bx >> 8));
    uint16 idx = hi << 8 | lo;
    uint16 tile = g_ram[0xC800 + idx] | g_ram[0xC800 + idx + 1] << 8;
    g_ram[0x58] = tile, g_ram[0x59] = tile >> 8;  // STA $58 (16-bit)
    if ((uint8)tile == 0x7A)
      x = lo;  // BEQ $FDB4 before TYX: X is the index's low byte (the randomizer's bug)
    else
      draw = true;
  }
  if (draw) {
    uint8 hi = (owspr_xspeed[k] & 0x80) ? 0x34 : 0x44;
    OWSpr04_PiranhaPlant_GenericOverworldSpriteDraw(k, hi << 8 | 0x60, pt);
  }
  uint8 r0 = owspr_table0e25[x]++;
  OWSpr0A_Boo_04FDD2(x + 32, 8, r0);
  OWSpr0A_Boo_04FDD2(misc_which_file_to_erase + 16, 6, r0);
  OWSpr0A_Boo_04FDD2(misc_which_file_to_erase, 4, r0);
}

// $04:8F8A with fixSaveLocations' code: a save point at Mario's position ($04:A1B9)?
bool Rando_OwIsSavePoint(void) {
  RandoOw *o = &g_rando_ow;
  if (o->save_mode == kRandoSaveAll)
    return true;
  if (o->save_mode == kRandoSaveNone)
    return false;
  uint8 y = player_current_characterx4;
  for (int x = o->save_n; x >= 0; x--) {  // entry save_n too (the JSR enters at the LDA)
    if (Rando_RomByte(0x04A215 + x) == ow_players_map[0] &&
        Rando_RomByte(0x04A1D5 + x) == g_ram[0x1F1F + y] &&
        Rando_RomByte(0x04A1F5 + x) == g_ram[0x1F21 + y])
      return x < o->save_n;
  }
  return false;
}

// The event tables have 0x70 entries in the ROM (and the data); the switch palaces' events
// 0x71-0x74 read what follows them in the ROM, as the game does.
uint16 Rando_OwEventTileLoc(uint8 ev) {
  return ev < 0x70 ? kChangingLayer1OverworldTiles_Layer1TileLocation[ev]
                   : Rando_RomWord(0x04D85D + 2 * ev);
}

uint16 Rando_OwEventTileVram(uint8 ev) {
  return ev < 0x70 ? kOwEventProcess01_DestroyTileAnimation_DATA_04D93D[ev]
                   : Rando_RomWord(0x04D93D + 2 * ev);
}

// PlayerState00's debug code that the devmode cheat turns on ($00:CC84 BEQ instead of BRA):
// mode 1: P-meter and flight timer full; mode 2: free movement with the d-pad (Y faster),
// invincible, the rest of PlayerState00 skipped (returns true).
bool Rando_DevFly(void) {
  uint8 m = g_ram[0x1E01];  // debug_free_movement
  if (!m)
    return false;
  if (!(m >> 1)) {
    player_pmeter = 0x70;
    timer_wait_before_cape_flight_begins = 0x70;
    return false;
  }
  timer_player_hurt = 0xFF;
  uint8 y = (io_controller_hold1 & 3) << 2;
  if (io_controller_hold1 & 0x40)
    y |= 2;
  player_xpos += Rando_RomWord(0x00CC5C + y);
  y = io_controller_hold1 & 0xC;
  if (io_controller_hold1 & 0x40)
    y |= 2;
  player_ypos += Rando_RomWord(0x00CC5C + y);
  return true;
}
// [overworld] end

// [enemies] begin
// randomizeEnemyProperties (always applied, also with the default "enemyprop" option):
// Yoshi's shell powers become a byte of bits (randomizer.js: "--fr cjfs": $01 stomp, $02
// wings, $04 jump high, $08 coin factory, $10 run fast, $20 spit fire) from the 16-byte
// table at $01:F137 (Yoshi color * 4 + shell color, shuffled by the "normal"/"chaos"
// options), $FF for a disco shell ($01:F172). Its code at $05:D665-$05:D6F0 keeps the
// byte in unused RAM $18F6 (set each frame while a shell is in Yoshi's mouth, $01:F195,
// cleared at the start of Yoshi's routine, $01:EBD3), and the player's and Yoshi's code
// reads it: $00:D663 (jump), $00:D744 (walk/run speed), $01:F26A (spit fire).
// randomizeEnemies: the sprite Lakitu throws ($01:EA32). pogyo: hammer bros' item
// ($02:DAC4), ball 'n' chain speed ($02:D634/$02:D63A), Fishin' Lakitu's bait (tile and
// palette $02:E6AD/$02:E6B7; hurts instead of a 1-up, $02:E6E4), the "Nintendo presents"
// and overworld-move sounds ($00:93C0, $04:969F).
static bool s_yoshi_powers;
static uint8 s_yoshi_power_table[16], s_yoshi_ability_index[8], s_yoshi_disco_powers;
uint8 g_rando_lakitu_throw = 0x14;
uint8 g_rando_hammer_item = 4;
int8 g_rando_chain_speed[2] = { -2, 2 };  // bit 4 of the x position clear, set
uint8 g_rando_bait_tile = 0x24, g_rando_bait_prop = 0x3a;
bool g_rando_bait_hurts;

#define rando_yoshi_power_bits g_ram[0x18F6]

static bool RomImm(uint32 addr, uint8 opcode, uint8 *v) {  // "<opcode> #imm" at addr
  if (Rando_RomByte(addr) != opcode)
    return false;
  *v = Rando_RomByte(addr + 1);
  return true;
}

static void Rando_EnemiesInit(void) {
  s_yoshi_powers = false;
  g_rando_lakitu_throw = 0x14;
  g_rando_hammer_item = 4;
  g_rando_chain_speed[0] = -2, g_rando_chain_speed[1] = 2;
  g_rando_bait_tile = 0x24, g_rando_bait_prop = 0x3a;
  g_rando_bait_hurts = false;
  if (!g_rando)
    return;
  static const uint8 kJump[] = { 0x22, 0x81, 0xD6, 0x05 };
  static const uint8 kRun[] = { 0x22, 0xB8, 0xD6, 0x05, 0xB0, 0x05, 0x4C, 0x6B, 0xD7 };
  static const uint8 kClear[] = { 0x22, 0x77, 0xD6, 0x05 };
  static const uint8 kSet[] = { 0x22, 0x65, 0xD6, 0x05, 0x22, 0xA0, 0xD6, 0x05, 0x4C, 0xA1, 0xF1 };
  static const uint8 kFire[] = { 0xAD, 0xF6, 0x18, 0x29, 0x20, 0xF0, 0x6E, 0x80, 0x09 };
  static const uint8 kSetSub[] = { 0x48, 0x29, 0x02, 0x8D, 0x1E, 0x14, 0x68, 0x48, 0x29, 0x01, 0x8D, 0xE7, 0x18 };
  static const uint8 kCoinSub[] = { 0xAD, 0xF6, 0x18, 0x29, 0x08, 0xF0, 0x10, 0x22, 0x62, 0xC0, 0x01 };
  s_yoshi_powers = Rando_RomHas(0x00D663, kJump, sizeof(kJump)) && Rando_RomHas(0x00D744, kRun, sizeof(kRun)) &&
                   Rando_RomHas(0x01EBD3, kClear, sizeof(kClear)) && Rando_RomHas(0x01F195, kSet, sizeof(kSet)) &&
                   Rando_RomHas(0x01F26A, kFire, sizeof(kFire)) && Rando_RomHas(0x05D665, kSetSub, sizeof(kSetSub)) &&
                   Rando_RomHas(0x05D6A0, kCoinSub, sizeof(kCoinSub)) && Rando_RomByte(0x01F171) == 0xA9;
  if (s_yoshi_powers) {
    for (int i = 0; i < 16; i++)
      s_yoshi_power_table[i] = Rando_RomByte(0x01F137 + i);
    for (int i = 0; i < 8; i++)  // indexed by palette 0-7; 6 and 7 read the code after it, as the ROM
      s_yoshi_ability_index[i] = Rando_RomByte(0x01F145 + i);
    s_yoshi_disco_powers = Rando_RomByte(0x01F172);
  }
  uint8 v;
  if (RomImm(0x01EA31, 0xA9, &v))
    g_rando_lakitu_throw = v;
  if (RomImm(0x02DAC3, 0xA9, &v))
    g_rando_hammer_item = v;
  if (RomImm(0x02D633, 0xA0, &v) && Rando_RomByte(0x02D639) == 0xA0)
    g_rando_chain_speed[0] = (int8)Rando_RomByte(0x02D63A), g_rando_chain_speed[1] = (int8)v;
  if (RomImm(0x02E6AC, 0xA9, &v) && Rando_RomByte(0x02E6B6) == 0xA9)
    g_rando_bait_tile = v, g_rando_bait_prop = Rando_RomByte(0x02E6B7);
  static const uint8 kBaitHurts[] = { 0xEA, 0xEA, 0xEA, 0x22, 0x54, 0xF1, 0x00 };
  g_rando_bait_hurts = Rando_RomHas(0x02E6E4, kBaitHurts, sizeof(kBaitHurts));
}

// $01:EBD3: start of Yoshi's routine ($05:D677).
void Rando_YoshiClearPowers(void) {
  if (s_yoshi_powers)
    rando_yoshi_power_bits = 0;
}

// $01:F195 (k: Yoshi, j: the sprite in his mouth), after the original code set the wings
// and stomp flags: the randomizer's table instead ($05:D665), then the coin factory
// ($05:D6A0: sparkles around Yoshi, a coin every 8 frames).
void Rando_YoshiShellPowers(uint8 k, uint8 j) {
  if (!s_yoshi_powers)
    return;
  uint8 p = s_yoshi_disco_powers;
  if (!spr_table187b[j]) {
    uint8 i = 4 * s_yoshi_ability_index[(spr_table15f6[k] >> 1) & 7] |
              s_yoshi_ability_index[(spr_table15f6[j] >> 1) & 7];
    p = i < 16 ? s_yoshi_power_table[i] : Rando_RomByte(0x01F137 + i);
  }
  yoshi_yoshi_has_wings = p & 2;
  yoshi_stomp_ground_flag = p & 1;
  rando_yoshi_power_bits = p;
  if (p & 8) {
    SpawnSparklesSpriteEntry(k);  // JSL $01:C062, the randomizer's JSR $B14E; RTL
    if (!(counter_local_frames & 7))
      GiveCoins_MultipleCoins(1);
  }
}

// $01:F26A: Yoshi spits out sprite j (k: Yoshi) as fireballs?
bool Rando_YoshiSpitsFire(uint8 j, uint8 k) {
  if (s_yoshi_powers)
    return (rando_yoshi_power_bits & 0x20) != 0;
  return (spr_table15f6[j] & 0xE) == 8 || (spr_table15f6[k] & 0xE) == 8;
}

// $00:D663, a jump ($05:D681): jump high on Yoshi.
void Rando_PlayerJumped(void) {
  if (s_yoshi_powers && (rando_yoshi_power_bits & 4) && player_riding_yoshi_flag) {
    player_yspeed -= 0x18;
    io_sound_ch3 = 8;
  }
}

// $00:D744, walking/running ($05:D6B8): the top speed m, 14 more on Yoshi with the run-fast
// power (and dust behind him, JSL $00:FF93 = JSR $FE4A).
uint8 Rando_PlayerMaxSpeed(uint8 m) {
  if (s_yoshi_powers && (rando_yoshi_power_bits & 0x10) && player_riding_yoshi_flag) {
#ifdef SMW_FIX_UPSTREAM_BUGS
    g_turn_smoke_carry = m >> 7;  // $05:D6D3/D6D8: CLC : ADC #$0E or SEC : SBC #$0E
#endif
    m = (m & 0x80) ? m - 0x0E : m + 0x0E;
    SpawnPlayerTurnAroundSmoke();
  }
  return m;
}

// "LDA #imm; STA $1DF9-$1DFC" at addr (16-bit A: wide, the high byte goes to the next
// port): the store the ROM does there. False: not the randomizer's, the caller stores.
bool Rando_SoundStore(uint32 addr, bool wide) {
  if (!g_rando || Rando_RomByte(addr) != 0xA9)
    return false;
  uint32 st = addr + (wide ? 3 : 2);
  uint16 target = Rando_RomWord(st + 1);
  if (Rando_RomByte(st) != 0x8D || target < 0x1DF9 || target > 0x1DFC)
    return false;
  g_ram[target] = Rando_RomByte(addr + 1);
  if (wide)
    g_ram[target + 1] = Rando_RomByte(addr + 2);
  return true;
}
// [enemies] end

// [powerups] begin
// randomizer.powerup.js. Data the converter extracts (level sprites and objects, the hammer's
// graphics, Mario's grey palette) needs nothing here. Tables in code banks that the C game
// has as constants are read from the ROM at the hooks (with g_rando; an option that wasn't
// chosen leaves them as they are): ?-block contents $00:F080, goal items $00:FADF, flying
// [?] contents $01:AE88, roulette items $01:C313, Yoshi's egg item $01:F0F6, Peach's item
// $03:A8E4/E9/EE, Yoshi-block sprite $02:88A1, baby Yoshi's grown status $01:A2C1, the
// fireball's speeds $00:FE94/$00:FEC5, sprite properties $07:F26C.., the title demo
// $00:9C1F. The code patches below are checked here.
RandoPowerups g_rando_pw;
static uint8 s_demo_input[70];

static void Rando_PowerupsInit(void) {
  memset(&g_rando_pw, 0, sizeof(g_rando_pw));
  g_rando_pw.roulette_shift = 6;
  if (!g_rando)
    return;
  RandoPowerups *p = &g_rando_pw;
  // addHammerSuit (randomizePowerups, 50%): $02:9FC8 the fireball's movement (no block
  // collision, no bounce: it falls), $02:9FDA its new drawing routine (tile $26, flipped
  // every 4 frames), $02:A03E calls it, $02:A0E6 BRA: it isn't used up on a sprite,
  // $00:FECE JSR $FF97: Mario's X speed is added to its own.
  static const uint8 kMove1[] = { 0xBD, 0x3D, 0x17, 0x30, 0x04, 0xC9 };
  static const uint8 kMove2[] = { 0x10, 0x07, 0x18, 0x69 };
  static const uint8 kMove3[] = { 0x9D, 0x3D, 0x17, 0xEA, 0x80, 0x39 };
  static const uint8 kDraw[] = {
    0x20, 0xA7, 0xA1, 0xA9, 0x02, 0x99, 0x20, 0x04, 0x98, 0x0A, 0x0A, 0xA8, 0xA9, 0x26, 0x99, 0x02,
    0x02, 0xA5, 0x14, 0x4A, 0x4A, 0x29, 0x03, 0xAA, 0xBD, 0x0B, 0xA0, 0x45, 0x00, 0x05, 0x64, 0x99,
    0x03, 0x02, 0xA6, 0x01, 0xF0, 0x07, 0x29, 0xCF, 0x09, 0x10, 0x99, 0x03, 0x02, 0xAE, 0xE9, 0x15,
    0x60, 0x04, 0x44, 0xC4, 0x84 };
  static const uint8 kSpeed[] = {
    0x18, 0x65, 0x7B, 0x4A, 0x4A, 0x4A, 0x4A, 0xC9, 0x08, 0x90, 0x02, 0x49, 0xF0, 0x9D, 0x47, 0x17,
    0x60 };
  static const uint8 kJsrDraw[] = { 0x20, 0xDA, 0x9F }, kJsrSpeed[] = { 0x20, 0x97, 0xFF };
  static const uint8 kLdaTile[] = { 0xA9 }, kNopTile[] = { 0xEA }, kBra[] = { 0x80 };
  p->hammer = Rando_RomHas(0x029FC8, kMove1, sizeof(kMove1)) &&
              Rando_RomHas(0x029FCF, kMove2, sizeof(kMove2)) &&
              Rando_RomHas(0x029FD4, kMove3, sizeof(kMove3)) &&
              Rando_RomHas(0x029FDA, kDraw, sizeof(kDraw)) &&
              Rando_RomHas(0x02A03E, kJsrDraw, 3) && Rando_RomHas(0x02A0E6, kBra, 1) &&
              Rando_RomHas(0x02A081, kLdaTile, 1) && Rando_RomHas(0x02A083, kNopTile, 1) &&
              Rando_RomHas(0x00FECE, kJsrSpeed, 3) && Rando_RomHas(0x00FF97, kSpeed, sizeof(kSpeed));
  p->hammer_maxspd = Rando_RomByte(0x029FCE);
  p->hammer_grav = Rando_RomByte(0x029FD3);
  p->hammer_tile = Rando_RomByte(0x02A082);
  p->hammer_size = Rando_RomByte(0x02A0A1);
  // randomizePowerups: the roulette's LSR A x6 at $01:C327 become NOPs.
  p->roulette_shift = 0;
  for (int i = 0; i < 6; i++)
    p->roulette_shift += Rando_RomByte(0x01C327 + i) == 0x4A;
  // removeCape: NOPs over the super koopa's JSL $02A9E4 (free slot) and JSL $07F7D2.
  static const uint8 kNop4[] = { 0xEA, 0xEA, 0xEA, 0xEA };
  p->koopa_nocape = Rando_RomHas(0x02EAF2, kNop4, 4) && Rando_RomHas(0x02EB19, kNop4, 4);
  // removeAllPowerups
  p->berry_nomushroom = Rando_RomByte(0x01F0F0) == 0x80;
  p->midpoint_nogrow = Rando_RomByte(0x00F2E2) == 0x80;
  static const uint8 kEraseRts[] = { 0x9E, 0xC8, 0x14, 0x60 };
  p->invis_mushroom_gone = Rando_RomHas(0x03C30F, kEraseRts, 4);
  // removeYoshi: rom[0x1C067] = 2 hits the opcode of LDA #$08, not its operand: COP #$08
  // (the COP vector is an RTI), so STA $14C8,x stores the A of LDA #$35 before it.
  p->baby_yoshi_cop = Rando_RomByte(0x03C067) == 0x02;
  for (int i = 0; i < 70; i++)
    s_demo_input[i] = Rando_RomByte(0x009C1F + i);
  printf("Randomizer power-ups:%s roulette >>%d%s%s%s%s%s\n", p->hammer ? " hammer suit," : "",
         p->roulette_shift, p->koopa_nocape ? ", no super koopa feather" : "",
         p->berry_nomushroom ? ", no berry mushroom" : "", p->midpoint_nogrow ? ", small midpoint" : "",
         p->invis_mushroom_gone ? ", no invisible mushroom" : "",
         p->baby_yoshi_cop ? ", baby Yoshi COP" : "");
}

const uint8 *Rando_DemoInput(void) {
  return s_demo_input;
}

// $00:FECB: LDA $FE94,y, and with the hammer JSR $FF97: (speed + Mario's X speed) >> 4,
// sign-extended from 4 bits.
uint8 Rando_SpawnFireballXSpeed(uint8 dir) {
  uint8 a = Rando_RomByte(0x00FE94 + dir);
  if (g_rando_pw.hammer) {
    a = (uint8)(a + player_xspeed) >> 4;
    if (a >= 8)
      a ^= 0xF0;
  }
  return a;
}

// $02:9FC8 with the hammer, after the sprite contact check: gravity up to the limit, no
// block collision, then $02:A013 (X), $02:B560 (Y) and $02:A02C (draw).
void Rando_HammerMove(uint8 k) {
  uint8 ys = ext_spr_yspeed[k];
  if (sign8(ys) || sign8(ys - g_rando_pw.hammer_maxspd))
    ext_spr_yspeed[k] = ys + g_rando_pw.hammer_grav;
  SetHiLo(&ext_spr_xpos_hi[k], &ext_spr_xpos_lo[k],
          PAIR16(ext_spr_xpos_hi[k], ext_spr_xpos_lo[k]) + (int8)ext_spr_xspeed[k]);
  UpdateExtendedSpritePosition_Y(k);
  ExtSpr05_MarioFireball_02A02C(k);
}

// $02:9FDA: JSR $A1A7 (the fireball's tile), then 16x16, tile $26, X/Y flips turning every
// 4 frames. When $A1A7 erased the sprite (off screen) it returned without Y = OAM index / 4
// and $01 = its layer: the ROM then writes these at the wrong places, done the same here.
void Rando_HammerDraw(uint8 k, uint8 j) {
  static const uint8 kFlip[4] = { 0x04, 0x44, 0xC4, 0x84 };  // $02:A00B
  GenericExtendedSpriteGFXRt_FireballEntry(k, j);
  uint8 r0 = (uint8)(ext_spr_xspeed[k] & 0x80 ^ 0x80) >> 1, r1, y;
  if (ext_spr_spriteid[k]) {
    y = j >> 2;
    r1 = ext_spr_table1779[k];
    sprites_oamtile_size_buffer[y] |= 2;  // (keeps a wide view's X bit)
  } else {
    y = j;
    r1 = ext_spr_xpos_lo[k] - (uint8)mirror_current_layer1_xpos;
    g_ram[0x420 + y] = 2;
  }
  y = (uint8)(y << 2);
  g_ram[0x202 + y] = 0x26;
  uint8 a = sprites_tile_priority | r0 ^ kFlip[(counter_local_frames >> 2) & 3];
  if (r1)
    a = a & 0xCF | 0x10;
  g_ram[0x203 + y] = a;
}

// $02:EAF2 with removeCape's NOPs: no free slot is searched, so the feather goes to "slot"
// Y = the super koopa's sprite number (from $01:A960; BMI on CPY #$72's N flag), writing
// into other sprite tables and the stack page, and it isn't initialized.
void Rando_SuperKoopaNoCape(uint8 k) {
  uint8 y = spr_spriteid[k];
  if ((uint8)(y - 0x72) & 0x80)
    return;
  g_ram[0x14C8 + y] = 8;
  g_ram[0x9E + y] = 0x77;
  g_ram[0xE4 + y] = spr_xpos_lo[k];
  g_ram[0x14E0 + y] = spr_xpos_hi[k];
  g_ram[0xD8 + y] = spr_ypos_lo[k];
  g_ram[0x14D4 + y] = spr_ypos_hi[k];
  g_ram[0x154C + y] = 0x30;
  g_ram[0xAA + y] = 0xD0;
}

// $07:F7A0 from the ROM's tables (addHammerSuit clears "fireball can't kill" for some).
void Rando_SpritePropertyTables(uint8 k, uint8 id) {
  spr_property_bits1656[k] = Rando_RomByte(0x07F26C + id);
  spr_property_bits1662[k] = Rando_RomByte(0x07F335 + id);
  spr_property_bits166e[k] = Rando_RomByte(0x07F3FE + id);
  spr_property_bits167a[k] = Rando_RomByte(0x07F4C7 + id);
  spr_property_bits1686[k] = Rando_RomByte(0x07F590 + id);
  spr_property_bits190f[k] = Rando_RomByte(0x07F659 + id);
}

// $01:8133 past the 13 statuses: JSL $0086DF jumps to the word at $01:8137 + 2 * status.
// removeYoshi's grown Yoshi has status $35 (see baby_yoshi_cop): $01:F875, which only
// makes it face Mario; it draws nothing and touches nothing. Others: nothing (not seen).
void Rando_SpriteStatusPastTable(uint8 k, uint8 status) {
  if (Rando_RomWord(0x018137 + 2 * status) == 0xF875)
    Spr012_Unused_Init(k);
}
// [powerups] end

// [bosses] begin
RandoBosses g_rando_boss;

// The immediate operand of the instruction `op` at snes_addr, or `def` when another
// instruction is there (a ROM the randomizer didn't make in the usual way).
static uint8 Rando_Imm8(uint32 snes_addr, uint8 op, uint8 def) {
  return Rando_RomByte(snes_addr) == op ? Rando_RomByte(snes_addr + 1) : def;
}

static void Rando_RomCopy(uint8 *dst, uint32 snes_addr, size_t n) {
  for (size_t i = 0; i < n; i++)
    dst[i] = Rando_RomByte(snes_addr + i);
}

// A table the code at snes_addr reads with `LDA abs,x/y` (op): where its operand points
// (same bank), or 0 when another instruction is there.
static uint32 Rando_TableAt(uint32 snes_addr, uint8 op) {
  if (Rando_RomByte(snes_addr) != op)
    return 0;
  return (snes_addr & 0xFF0000) | Rando_RomWord(snes_addr + 1);
}

static void Rando_BossesInit(void) {
  RandoBosses *b = &g_rando_boss;
  memset(b, 0, sizeof(*b));
  if (!g_rando)
    return;
  // randomizeBossDifficulty: hit counts and pushes are instruction operands.
  b->kid_stomps = Rando_Imm8(0x01CFCC, 0xC9, 3);       // CMP #$03
  b->kid_fireballs = Rando_Imm8(0x01D3FE, 0xC9, 12);   // CMP #$0C
  b->iggy_stomp_push = Rando_Imm8(0x01FCFF, 0xA9, 0x18);  // LDA #$18 : STA $154C,x
  b->iggy_fire_push = Rando_Imm8(0x01FD45, 0xA9, 0x10);   // LDA #$10
  b->bigboo_hits = Rando_Imm8(0x0381A1, 0xC9, 3);      // CMP #$03
  b->bowser_hits1 = Rando_Imm8(0x03A10A, 0xA9, 2);     // LDA #$02 : STA $187B,x
  b->bowser_hits2 = Rando_Imm8(0x03A682, 0xA9, 2);
  b->wendy_hits = Rando_Imm8(0x03CE19, 0xC9, 3);
  b->wendy_last_hit = Rando_Imm8(0x03CED3, 0xC9, 2);
  // Reznor's platform: LDA $36 : CLC : ADC #$0001 (16-bit A); the randomizer may make it
  // SEC : SBC #n (turning the other way) and change n.
  b->reznor_step = 1;
  uint16 n = Rando_RomWord(0x0398C9);
  if (Rando_RomByte(0x0398C7) == 0x18 && Rando_RomByte(0x0398C8) == 0x69)
    b->reznor_step = n;
  else if (Rando_RomByte(0x0398C7) == 0x38 && Rando_RomByte(0x0398C8) == 0xE9)
    b->reznor_step = -n;
  // randomizePipeBosses: Wendy/Lemmy's pipes (the table and the room's pipe objects) and,
  // with moving lava, where Mario enters the room.
  Rando_RomCopy(b->lemmy_ypos, 0x03CC40, 8);
  Rando_RomCopy(b->entrance_xlo, 0x05D750, 8);
  // castle object 34: JSR $AA0D (page 0) or $AA08 (page 1) : LDA #tile, twice
  static const uint8 kPipePage0[] = { 0x20, 0x0D, 0xAA, 0xA9, 0x9D, 0x20, 0x5B, 0xA9,
                                      0x20, 0x0D, 0xAA, 0xA9, 0x9E };
  static const uint8 kPipePage1[] = { 0x20, 0x08, 0xAA, 0xA9 };
  b->pipe_tile[0] = 0x9D, b->pipe_tile[1] = 0x9E;
  if (!Rando_RomHas(0x0DC5F7, kPipePage0, sizeof(kPipePage0)) &&
      Rando_RomHas(0x0DC5F7, kPipePage1, sizeof(kPipePage1)) &&
      Rando_RomHas(0x0DC5FF, kPipePage1, sizeof(kPipePage1))) {
    b->pipe_page1 = true;
    b->pipe_tile[0] = Rando_RomByte(0x0DC5FB);
    b->pipe_tile[1] = Rando_RomByte(0x0DC603);
  }
  // performCopy: the stage that took Chocolate Island 2's or the Sunken Ghost Ship's place
  // gets their translevel tests (CMP #$24 at $05:DAE4, CMP #$0018 at $04:8DD7);
  // randomizeCI2 shuffles CI2's rooms (layer 1 and sprite pointers).
  b->ci2_translevel = Rando_Imm8(0x05DAE4, 0xC9, 0x24);
  b->sgs_translevel = Rando_Imm8(0x048DD7, 0xC9, 0x18);
  for (int i = 0; i < 9; i++)
    b->ci2_sprites[i] = Rando_RomWord(0x05DB1A + 2 * i);
  // randomizeKeyLocations: the exploding block/bubble init ($01:83A4) calls $02:CC12, which
  // gives index 4 (a key) when the sprite's extra bits are set in a horizontal level; the
  // bubble's tables (now at $02:CBFE+) and the sprite they release get a 5th entry, and
  // $02:CC33 makes a released key carryable. The sprite loader keeps keys like goal tapes.
  static const uint8 kInit[] = { 0x22, 0x12, 0xCC, 0x02, 0xB9 };  // JSL $02CC12 : LDA abs,y
  static const uint8 kRelease[] = { 0x22, 0x33, 0xCC, 0x02 };     // JSL $02CC33
  static const uint8 kLoader[] = { 0x20, 0xEC, 0xB5, 0xEA };      // JSR $B5EC : NOP
  static const uint8 kCc12[] = { 0xA5, 0x5B, 0x4A, 0xB0, 0x12, 0xBD, 0xD4, 0x14, 0x29, 0x0C };
  static const uint8 kCc33[] = { 0xC9 };
  static const uint8 kB5ec[] = { 0xA5, 0x05, 0xC9, 0x7B, 0xF0, 0x02, 0xC9 };
  uint32 t_explode = Rando_TableAt(0x0183A8, 0xB9);
  uint32 t_prop = Rando_TableAt(0x02D8CF, 0xBD), t_tile1 = Rando_TableAt(0x02D8DC, 0xBD);
  uint32 t_tile2 = Rando_TableAt(0x02D8E1, 0xBD), t_spr = Rando_TableAt(0x02D97A, 0xB9);
  if (Rando_RomHas(0x0183A4, kInit, sizeof(kInit)) && Rando_RomHas(0x02CC12, kCc12, sizeof(kCc12)) &&
      Rando_RomHas(0x02D980, kRelease, sizeof(kRelease)) &&
      Rando_RomHas(0x02E467, kRelease, sizeof(kRelease)) && Rando_RomHas(0x02CC33, kCc33, 1) &&
      Rando_RomHas(0x02A922, kLoader, sizeof(kLoader)) && Rando_RomHas(0x02B5EC, kB5ec, sizeof(kB5ec)) &&
      t_explode && t_prop && t_tile1 && t_tile2 && t_spr) {
    b->keys = true;
    b->key_sprite = Rando_RomByte(0x02CC34);
    Rando_RomCopy(b->explode_spr, t_explode, 5);
    Rando_RomCopy(b->bubble_prop, t_prop, 5);
    Rando_RomCopy(b->bubble_tile[0], t_tile1, 5);
    Rando_RomCopy(b->bubble_tile[1], t_tile2, 5);
    Rando_RomCopy(b->bubble_spr, t_spr, 5);
  }
  // randomizeEndGameText: Peach's message (CPY #$54 at $03:AEBA, the tables it reads).
  b->peach_letters = Rando_Imm8(0x03AEBA, 0xC0, 84);
  if (b->peach_letters > 84)
    b->peach_letters = 84;
  Rando_RomCopy(b->peach_time, 0x03AE5B, 84);
  for (int i = 0; i < 168; i++)
    b->peach_text[i] = Rando_RomWord(0x03D524 + 2 * i);
  // rewriteCredits: LDA #$01 : STA $19 at the start of the ending.
  b->ending_powerup = Rando_Imm8(0x0C9FF8, 0xA9, 1);
}

uint8 Rando_ExplodingBlockInit(uint8 k) {
  const RandoBosses *b = &g_rando_boss;
  uint8 i;
  if (!(misc_level_layout_flags & 1) && (spr_ypos_hi[k] & 0xC)) {
    spr_ypos_hi[k] &= 1;
    i = 4;
  } else {
    i = (spr_xpos_lo[k] >> 4) & 3;
  }
  spr_table00c2[k] = b->explode_spr[i];
  return i;
}

void Rando_KeySpriteInit(uint8 k, uint8 id) {
  if (id == g_rando_boss.key_sprite)
    spr_current_status[k] = 9;
  InitializeNormalSpriteRAMTables(k);
}
// [bosses] end

#endif  // SMW_RANDOMIZER
