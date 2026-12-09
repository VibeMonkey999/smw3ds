// Lunar Magic 3.40+ hacks: overworld behaviour the newer versions changed. The C code never
// runs the hack's code, so what Lunar Magic's hooks do is done here from what the console's
// converter found in the ROM (chunk "LMOW" after kLmFeatures, src/platform/3ds/assets_compile.c).
// Only in SMW_LM_NEWER builds.
#ifdef SMW_LM_NEWER
#include "funcs.h"
#include "smw_rtl.h"
#include "variables.h"
#include "assets/smw_assets.h"
#include "lm_newer_ow.h"
#include <string.h>

static const LmNewerOw *LmNewerOwChunk(void) {
  static const uint8 *s_feat;
  static const LmNewerOw *s_chunk;
  if (s_feat != kLmFeatures) {  // the assets can change (another ROM)
    uint32 n = 0;
    const uint8 *p = LmExtChunk("LMOW", &n);
    s_chunk = p && n >= sizeof(LmNewerOw) && p[0] == 1 ? (const LmNewerOw *)p : NULL;
    s_feat = kLmFeatures;
  }
  return g_lunar_magic ? s_chunk : NULL;
}

static uint8 LmNewerOwFlags(void) {
  const LmNewerOw *o = LmNewerOwChunk();
  return o ? o->flags : 0;
}

// $0F:F9E0 (see LmNewerOwBg12nba / LmNewerLayer3Slots in the converter). The layer 3 part,
// $0F:F9F8-$0F:FA7E: for X = 3..0, slot 12 + X ($0F:F84E: the file from the info word, 0x7F
// = none) decompressed to $7E:AD00 and 0x800 bytes of it to VRAM $4C00 - $400 * X.
void LmNewer_UpdateBG12NBA(const uint16 *info) {
  uint8 f = LmNewerOwFlags();
  if ((f & kLmNewerOw_Bg12nba77) && misc_game_mode == 0x0C)
    WriteReg(BG12NBA, 0x77);
  if (!(f & kLmNewerOw_Layer3Slots))
    return;
  static const uint16 kGameFiles[4] = { 0x2b, 0x2a, 0x29, 0x28 };  // $0F:FA87
  bool own = info && (info[0] & 0x4000);  // LDA [$8A] : ASL : BPL (the game's)
  for (int x = 3; x >= 0; x--) {
    uint16 a = own ? info[12 + x] & 0xfff : kGameFiles[x];
    if (a == 0x7f)
      continue;
    LmGraphicsDecompress(a);
    SmwCopyToVram(0x4c00 - 0x400 * x, g_ram + 0xad00, 0x800);
  }
}

// The overworld layer 1 Map16 that Lunar Magic 3.40+ moved (LmNewerOwMap16 in the converter):
// the game's code gets the new address at $04:DC3A ($0FBE pointers) and $04:DCBB (submap
// switch), and kMap16Data_OverworldLayer1 holds the moved table (up to 512 tiles).
uint16 LmNewer_OwMap16Base(void) {
  const LmNewerOw *o = LmNewerOwChunk();
  uint16 ea = o ? o->ow_map16[0] | o->ow_map16[1] << 8 : 0;
  return ea ? ea : 0xd000;
}

const uint16 *LmNewer_OwMap16Tile(uint16 addr) {
  static const uint16 kNone[4];
  uint16 off = addr - LmNewer_OwMap16Base();
  if ((uint32)off + 8 > kMap16Data_OverworldLayer1_SIZE)
    return kNone;  // past the table (the console would read the bytes after it)
  return (const uint16 *)((const uint8 *)kMap16Data_OverworldLayer1 + off);
}

// Lunar Magic's hook at $01:E763 (JSL to its code, $03:BCA0 in the tested hacks):
//   LDA $0109 : BEQ + : LDA $009EF0 : STA $1F11 : STA $1FB8 [: JSL $009BC9] : + RTL
// (the game: STA $1F11 : STA $1FB8 with A = 1, in and outside the intro level).
// The save ($00:9BC9, written for the overworld) doesn't keep X, so back in the sprite code
// `STZ $14C8,x` clears the byte at $14C8 + the X it leaves (0x3A / 0xC9 / 0x58 for files A /
// B / C: the end of the backup copy, 8-bit) instead of the message sprite's status, which
// stays alive, and the sprite loop goes on from that X: slots 0x39..0 for file A (tables past
// slot 11 read as slots: their OAM indexes overwrite $15F6.., the palettes of slots 0-11),
// none for B (0xC9: negative). As on the console's ROM, so the game plays the same from there.
static int g_sprite_loop_x = -1;

int8 LmNewer_SpriteLoopX(int8 i) {
  if (g_sprite_loop_x >= 0)
    i = (int8)g_sprite_loop_x, g_sprite_loop_x = -1;
  return i;
}

bool LmNewer_IntroMessageEnded(uint8 *k) {
  static const uint8 kSaveGameEndX[3] = {0x3a, 0xc9, 0x58};
  const LmNewerOw *o = LmNewerOwChunk();
  if (!o || !(o->flags & kLmNewerOw_IntroHook))
    return false;
  if (misc_intro_level_flag || (o->flags & kLmNewerOw_IntroEveryTime)) {
    ow_players_map[0] = o->intro_submap;
    ow_save_buffer[111] = o->intro_submap;  // $1FB8: Luigi's submap
    if (o->flags & kLmNewerOw_IntroSave) {
      SaveGame();
      if (misc_current_save_file < 3)
        *k = kSaveGameEndX[misc_current_save_file], g_sprite_loop_x = *k;
    }
  }
  return true;
}
// Lunar Magic 3.40+'s sprite init table ($01:817D): the throw block (0x53) gets the key's
// init ($01:8435), the game's is an RTS.
bool LmNewer_SpriteInit(uint8 k) {
  if (spr_spriteid[k] == 0x53 && (LmNewerOwFlags() & kLmNewerOw_ThrowBlockKeyInit)) {
    Spr080_Key_Init(k);
    return true;
  }
  return false;
}
bool LmNewer_SkipOwBorder(void) {
  return (LmNewerOwFlags() & kLmNewerOw_BorderHook) && (lm_var1a & 0x80);
}

// Chunk "GTAB": uint32 address, uint32 n, n bytes and zeros to a multiple of 4, ... Level loads and
// the title screen only, so the walk over the chunk each time costs nothing.
static const uint8 *GameTableIn(uint32 addr, const void *orig, uint32 n) {
  uint32 size = 0;
  const uint8 *p = LmExtChunk("GTAB", &size);
  while (p && size >= 8) {
    uint32 a = p[0] | p[1] << 8 | p[2] << 16 | (uint32)p[3] << 24;
    uint32 m = p[4] | p[5] << 8 | p[6] << 16 | (uint32)p[7] << 24;
    if (m > size - 8)
      break;
    if (addr >= a && addr + n <= a + m)
      return p + 8 + (addr - a);
    m = (m + 3) & ~3u;  // the padding
    if (m > size - 8)
      break;
    p += 8 + m, size -= 8 + m;
  }
  return (const uint8 *)orig;
}
const uint8 *LmGameTable(uint32 addr, const void *orig, uint32 n) {
  return g_lunar_magic ? GameTableIn(addr, orig, n) : (const uint8 *)orig;
}

uint8 LmGamePatch(uint8 *demo_input) {  // (also every frame: the chunk is looked up once per assets)
  static const uint8 *s_feat, *s_chunk;
  if (s_feat != kLmFeatures) {
    uint32 n = 0;
    const uint8 *p = LmExtChunk("GPAT", &n);
    s_chunk = p && n >= 4 && p[0] == 1 ? p : NULL;
    s_feat = kLmFeatures;
  }
  if (!g_lunar_magic || !s_chunk)
    return 0;
  if (demo_input)
    *demo_input = s_chunk[2];
  return s_chunk[1];
}

// ---- The Walljump/Note Block Glitch Fix (lolcats439; kLmGamePatch_WalljumpFix) ----
// The game pushes Mario out of a wall by a pixel at the end of the collision code ($00:EA16,
// by $77's bits 0/1), a frame after it found the wall; in that frame he is inside the block,
// which lets him wall-jump. The patch skips that push and does it where the wall is found.
void LmNewer_WalljumpPushOut(void) {  // its NoClipping
  if (player_blocked_flags & 3)
    player_xpos += (player_blocked_flags & 2) ? 1 : -1;  // $00:E90D,x
}

uint8 LmNewer_WalljumpBlockSide(uint8 a) {  // its Block
  if (a == 0x11 && (int8)player_xspeed < 0)
    a = 0x12;  // inside a block, moving left: blocked on the left (the note block glitch)
  player_blocked_flags |= a;
  if ((player_ypos & 0xF0) == (blocks_ypos & 0xF0)) {  // (the low bytes)
    LmNewer_WalljumpPushOut();
  } else {  // Mario's head isn't in the block: to the block's edge
    uint8 x = (player_blocked_flags & 3) >> 1;
    if ((uint8)misc_current_layer_being_processed == 0 && (player_blocked_flags & 3) == 3 && (a & 3) == 1)
      x = 0;  // crushed between layer 1 (on the right) and layer 2
    player_xpos = (player_xpos & 0xFFF0) | (x ? 0x0D : 0x02);  // $00:E911,x
  }
  return a;
}

void LmNewer_WalljumpLowGap(void) {  // its BigMarioStuckInOneBlockHighSpace
  if (!(player_blocked_flags & 1)) {
    player_xpos--;
    if (player_blocked_flags & 2)
      player_xpos--;
  }
}

// Every sprite init reads these (smw_07.c), so the chunk is looked up once per assets.
uint8 LmSpriteTweaker(int t, const uint8 *orig, uint8 id) {
  static const uint8 *s_feat, *s_tab[6];
  static uint32 s_feat_size;
  if (s_feat != kLmFeatures || s_feat_size != kLmFeatures_SIZE) {  // the assets can change (another ROM)
    s_feat = kLmFeatures, s_feat_size = kLmFeatures_SIZE;
    for (int i = 0; i < 6; i++)
      s_tab[i] = GameTableIn(0x07F26C + 0xC9 * i, NULL, 0xC9);
  }
  return g_lunar_magic && s_tab[t] && id <= 0xC8 ? s_tab[t][id] : orig[id];
}

const uint8 *LmGameTableFast(int slot, uint32 addr, const void *orig, uint32 n) {
  static const uint8 *s_feat, *s_p[kLmGameCode_N];
  static uint32 s_feat_size;
  static bool s_ok[kLmGameCode_N];
  if (!g_lunar_magic)
    return (const uint8 *)orig;
  if (s_feat != kLmFeatures || s_feat_size != kLmFeatures_SIZE) {  // the assets can change (another ROM)
    s_feat = kLmFeatures, s_feat_size = kLmFeatures_SIZE;
    memset(s_ok, 0, sizeof(s_ok));
  }
  if (!s_ok[slot])
    s_p[slot] = GameTableIn(addr, NULL, n), s_ok[slot] = true;
  return s_p[slot] ? s_p[slot] : (const uint8 *)orig;
}

// ---- Hex edits of the game's code (chunk "GTAB": the converter's kGameTables) ----
// Each reads the instruction's bytes as the hack has them and does what they do where they're
// a known form; anything else there (other code, a hack's JML) keeps the game's behaviour.

// InitializeLevelLayer3 ($00:9FB8): layer 3's Y, `LDA #$70`/`#$40` (tides), `#$C0` (layer 3
// with layer 1's half X), `#$D0` (fixed). NSMW1, MIMDR 0x20 more each; GPW2 0x80 at $00:9FDF.
uint8 LmNewer_Layer3Y(int i, uint8 orig) {
  static const uint32 kAddr[4] = { 0x009FD9, 0x009FDE, 0x00A003, 0x00A015 };
  const uint8 op[2] = { 0xA9, orig };
  const uint8 *p = LmGameTable(kAddr[i & 3], op, 2);
  return p[0] == 0xA9 ? p[1] : orig;
}

// Random overworld clouds ($04:F708): X = layer 1 X + `ADC $F6D8,y`; Baby Kaizo World, NSMW2,
// Uncharted: `SBC #$0040` (after CLC: layer 1 X - 0x41, each cloud left of the screen).
int LmNewer_OwCloudX(int x) {
  static const uint8 kOrig[3] = { 0x79, 0xD8, 0xF6 };
  const uint8 *p = LmGameTable(0x04F78E, kOrig, 3);
  return p[0] == 0xE9 ? -(int)((p[1] | p[2] << 8) + 1) : x;
}

// GameMode04_PrepareTitleScreen: `LDA #$33 : STA $41 : LDA #$00 : STA $42 : LDA #$23 : STA $43 :
// LDA #$12 : STA $44` at $00:9AAD, then `JSR $9443` (the circle). ~omh~ and SMWCP2 `JMP $9AC0`
// over all of it; Dr. Mario World `LDA #$03` for $42 (W34SEL: layer 3 in window 1 too).
static const uint8 kTitleWindow[16] = {
  0xA9, 0x33, 0x85, 0x41, 0xA9, 0x00, 0x85, 0x42, 0xA9, 0x23, 0x85, 0x43, 0xA9, 0x12, 0x85, 0x44
};
bool LmNewer_TitleWindowSkipped(void) {
  const uint8 *p = LmGameTable(0x009AAD, kTitleWindow, 16);
  return p[0] == 0x4C && p[1] == 0xC0 && p[2] == 0x9A;
}
uint8 LmNewer_TitleWindow(int i, uint8 orig) {
  const uint8 *p = LmGameTable(0x009AAD, kTitleWindow, 16) + 4 * (i & 3);
  return p[0] == 0xA9 && p[2] == 0x85 && p[3] == 0x41 + (i & 3) ? p[1] : orig;
}

// GameMode06_CircleEffect: when $1DF5 runs out, `LDA $1433 : CLC : ADC #$04 ...` at $00:9436
// grows the circle; ~omh~ and SMWCP2 `JMP $9417` (INC $0100): the next mode at once.
bool LmNewer_TitleCircleSkipped(void) {
  static const uint8 kOrig[3] = { 0xAD, 0x33, 0x14 };
  const uint8 *p = LmGameTable(0x009436, kOrig, 3);
  return p[0] == 0x4C && p[1] == 0x17 && p[2] == 0x94;
}

// GameMode12_PrepareLevel ($00:9860): `STZ $7D` at $00:986A; Magical Dragons NOPs it (Mario
// keeps his Y speed into the level).
bool LmNewer_KeepYSpeedIntoLevel(void) {
  static const uint8 kOrig[2] = { 0x64, 0x7D };
  const uint8 *p = LmGameTable(0x00986A, kOrig, 2);
  return p[0] == 0xEA && p[1] == 0xEA;
}

// The fire flower's direction ($01:C349): `LDA $14 : AND #$08 : LSR : LSR : LSR : STA $157C,x`.
// Archipelago, SMWCP2, SMW Beta `AND #$00` (never turns), ~omh~ `AND #$04 : NOP : LSR : LSR`
// (every 4 frames): AND #imm, then LSR/ASL/NOP up to the STA.
uint8 LmNewer_FireFlowerFlip(uint8 frames) {
  static const uint8 kOrig[6] = { 0x29, 0x08, 0x4A, 0x4A, 0x4A, 0x9D };
  const uint8 *p = LmGameTableFast(kLmGameCode_FireFlower, 0x01C34B, kOrig, 6);
  if (p[0] != 0x29)
    return (frames & 8) >> 3;
  uint8 a = frames & p[1];
  for (int i = 2; i < 6 && p[i] != 0x9D; i++) {
    if (p[i] == 0x4A)
      a >>= 1;
    else if (p[i] == 0x0A)
      a <<= 1;
    else if (p[i] != 0xEA)
      return (frames & 8) >> 3;  // other code
  }
  return a;
}

// GameMode01_ShowNintendoPresents: `DEC $1DF5 : BNE` at $00:940F; SMWCP2 `LDA $1DF5`: its
// UberASM game mode code counts and clears $1DF5, the game's code only waits for 0.
bool LmNewer_PresentsWaits(void) {
  static const uint8 kOrig[3] = { 0xCE, 0xF5, 0x1D };
  const uint8 *p = LmGameTable(0x00940F, kOrig, 3);
  return p[0] == 0xAD && p[1] == 0xF5 && p[2] == 0x1D;
}

// SetKeepGameModeActiveTimer_OneFrame: `LDA #$01` at $00:9F29 into $0DB1, the frames between a
// fade's steps (and every caller's); SMWCP2 `LDA #$00`: a step every frame.
uint8 LmNewer_FadeTimer(void) {
  static const uint8 kOrig[2] = { 0xA9, 0x01 };
  const uint8 *p = LmGameTableFast(kLmGameCode_FadeTimer, 0x009F29, kOrig, 2);
  return p[0] == 0xA9 ? p[1] : 1;
}

// GameModeXX_FadeInOrOut: `DEC $0DB1 : BPL $9F6E (RTS)`, the BPL at $00:9F72; SRP1 NOPs it,
// NSMW1 `ORA ($FA)` for it: no branch, a fade steps every frame.
bool LmNewer_FadeNoWait(void) {
  static const uint8 kOrig[2] = { 0x10, 0xFA };
  const uint8 *p = LmGameTableFast(kLmGameCode_FadeWait, 0x009F72, kOrig, 2);
  return (p[0] == 0xEA && p[1] == 0xEA) || p[0] == 0x12;
}

// HandleStandardLevelCameraScroll_00F7F4: `LDX $1404 : BNE +7 : LDX $72 : BNE out : INC $1404`
// at $00:F875 (scroll up to Mario only once he's on the ground). True: the game's in-air test
// (out when in the air, then $1404 set). Avventure, YSQ, NSMW1, AVSMW, 7 Statues, MSQ `BRA` for
// the BNE (over both: the camera follows Mario up in the air); SMWCP2 NOPs for `LDX : BNE`
// (the in-air test every time).
bool LmNewer_VScrollTest(uint8 flag) {
  static const uint8 kOrig[5] = { 0xAE, 0x04, 0x14, 0xD0, 0x07 };
  const uint8 *p = LmGameTableFast(kLmGameCode_VScroll, 0x00F875, kOrig, 5);
  if (p[0] == 0xAE && p[1] == 0x04 && p[2] == 0x14 && p[3] == 0x80 && p[4] == 0x07)
    return false;
  if (p[0] == 0xEA && p[1] == 0xEA && p[2] == 0xEA && p[3] == 0xEA && p[4] == 0xEA)
    return true;
  return !flag;
}

// The ground physics' run test `LDY #$00 : BIT $15 : BVC $D737` ($00:D713); YSQ `BVC $00`:
// the Y-held path (run speeds, P-meter) always.
bool LmNewer_AutoRun(void) {
  static const uint8 kOrig[4] = { 0x24, 0x15, 0x50, 0x1E };
  const uint8 *p = LmGameTableFast(kLmGameCode_AutoRun, 0x00D715, kOrig, 4);
  return p[0] == 0x24 && p[1] == 0x15 && p[2] == 0x50 && p[3] == 0x00;
}

uint16 LmGameTableWord(uint32 addr, const uint16 *orig, uint32 n, int i) {
  const uint8 *p = (uint32)i < n ? LmGameTable(addr, orig, n * 2) : (const uint8 *)orig;
  return p == (const uint8 *)orig ? orig[i] : p[2 * i] | p[2 * i + 1] << 8;  // (past n: as the C read)
}

// Game mode 10: LDA $13C1 : CMP #$56 : BEQ $96AB at $0096A1 (no MARIO START from tile 0x56).
// Hacks changed it: a BRA over the test to the letters (nsmw1, mimdr: their own screen there
// on every tile), NOPs for the BEQ (ysq, srp2: the letters on every tile), a BRA for it (storks,
// xalabaias, drmario: on none). Other code there: the game's test.
bool LmNewer_LoadingLettersTile(uint8 tile) {
  static const uint8 kOrig[7] = { 0xAD, 0xC1, 0x13, 0xC9, 0x56, 0xF0, 0x03 };
  const uint8 *p = LmGameTable(0x0096A1, kOrig, 7);
  if (p[0] == 0x80 && (p[1] == 0x05 || p[1] == 0x08))  // BRA $96A8 (letters) or $96AB (none)
    return p[1] == 0x05;
  if (p[0] == 0xAD && p[1] == 0xC1 && p[2] == 0x13 && p[3] == 0xC9) {
    if (p[5] == 0xEA && p[6] == 0xEA)
      return true;
    if (p[5] == 0x80 && p[6] == 0x03)
      return false;
    if ((p[5] == 0xF0 || p[5] == 0xD0) && p[6] == 0x03)
      return (tile == p[4]) == (p[5] == 0xD0);
  }
  return tile != 0x56;
}

// ---- Lunar Magic's "Special World passed" level (chunk "GTAB") ----
// The game tests bit 7 of $1EEB (level 0x49's "beaten" bit: Funky) for the autumn look at six
// places; Lunar Magic lets a hack pick another level and writes that level's address into
// those instructions (SMWCP1: $1EB5), and some hacks changed single sites (a BRA over one, an
// older Lunar Magic's address left at another). The converter keeps the hack's instructions
// where they differ from the game's ("GTAB": from pre bytes before the instruction); here:
// the byte each site tests.
static const struct { uint32 site; uint8 pre, op; uint16 addr; } kLmSpecialSites[] = {
  {0x00AA73, 0, 0xAD, 0x1EEB},  // LDA $1EEB : BPL  the GFX01 -> GFX31 swap (UploadGraphicsFiles)
  {0x00AD2A, 0, 0xAD, 0x1EEA},  // LDA $1EEA : BPL  (16-bit, bit 15) the overworld palettes, Lunar Magic's too
  {0x019825, 0, 0xAD, 0x1EEB},  // stunned shells without eyes
  {0x01B9CC, 0, 0xAD, 0x1EEB},  // the net Koopas' tiles
  {0x02A985, 1, 0xAC, 0x1EEB},  // PHY : LDY $1EEB : BPL  sprite load: green/red Koopas -> yellow/blue
  {0x0CAE0E, 0, 0xAD, 0x1EEB},  // the credits' enemy names
};
enum { kLmSpecialSiteCount = sizeof(kLmSpecialSites) / sizeof(kLmSpecialSites[0]), kLmSpecialNever = 0xFFFF };

bool LmSpecialWorldPassed(uint32 site) {
  static const uint8 *s_feat;
  static uint16 s_addr[kLmSpecialSiteCount];  // the byte whose bit 7 each site tests
  if (s_feat != kLmFeatures) {  // the assets can change (another ROM)
    for (int i = 0; i < kLmSpecialSiteCount; i++) {
      int pre = kLmSpecialSites[i].pre;
      uint8 orig[4] = { 0x5A, kLmSpecialSites[i].op, (uint8)kLmSpecialSites[i].addr, kLmSpecialSites[i].addr >> 8 };
      const uint8 *p = LmGameTable(kLmSpecialSites[i].site - pre, orig + 1 - pre, 3 + pre);
      uint16 a = p[pre + 1] | p[pre + 2] << 8;
      if (p[0] == 0x80)  // a BRA over the test: never
        s_addr[i] = kLmSpecialNever;
      else if (p[pre] == kLmSpecialSites[i].op && a < 0x2000)  // (low WRAM in any of these banks)
        s_addr[i] = a + (kLmSpecialSites[i].site == 0x00AD2A);
      else  // other code: the game's
        s_addr[i] = 0x1EEB;
    }
    s_feat = kLmFeatures;
  }
  uint16 a = 0x1EEB;
  for (int i = 0; i < kLmSpecialSiteCount; i++)
    if (kLmSpecialSites[i].site == site)
      a = g_lunar_magic ? s_addr[i] : 0x1EEB;
  return a != kLmSpecialNever && (g_ram[a] & 0x80);
}

// ---- Lunar Magic's layer 3 settings (chunk "LMOW" bit 7) ----
// The level's graphics info gives $145E (lm_word_7E145E: bit 0 the advanced settings, bit 1
// scroll a copy in $1B78/$1B7A, bits 3-7 + $7FC01C the Y offset) and $145F (scroll rate X in
// the low nibble, Y in the high one: 0 none, 1 1:1, 2 1/2, 3 1/4, 4 1/32, 5 6/5, 6-15 constant
// speeds), $7FC01A (lm_var1a: bits 0-1 the X offset, 2 colour math on layer 3, 3 layer 3 on
// the subscreen, 7 the tilemap came from ExGFX: no game layer 3 image).
#define LM_W(a) (*(uint16 *)(g_ram + (a)))
static const int16 kLmL3Speed[16] = {  // $C2:F123,x for 6-15 (2.3x-3.x the same)
  0, 0, 0, 0, 0, 0, 0x40, 0x80, 0x100, 0x200, -0x40, -0x80, -0x100, -0x200, 0x20, -0x20 };

static bool LmLayer3SettingsOn(void) {
  return g_lunar_magic && (LmNewerOwFlags() & kLmNewerOw_Layer3Settings);
}

static void LmL3Auto(uint16 *pos, uint16 speed_addr, uint16 sub_addr, int8 disp) {
  if (flag_sprites_locked)
    return;
  int16 sp = LM_W(speed_addr);
  uint16 sum = (uint16)((sp < 0 ? -sp : sp) + (LM_W(sub_addr) & 0xff));
  *pos += (uint16)((sp < 0 ? -(int)(sum >> 8) : (int)(sum >> 8)) + disp);
  LM_W(sub_addr) = sum & 0xff;
}

static void LmL3ScrollX(int idx) {  // $C2:F0ED,x
  uint16 x = mirror_current_layer1_xpos, o = misc_layer3_xdisp;
  switch (idx) {
  case 0: mirror_layer3_xpos = o; break;
  case 1: mirror_layer3_xpos = o + x; break;
  case 2: mirror_layer3_xpos = o + (x >> 1); break;
  case 3: mirror_layer3_xpos = o + (x >> 2); break;
  case 4: mirror_layer3_xpos = o + (x >> 5); break;
  case 5: mirror_layer3_xpos = o + x + x / 5; break;
  default: LmL3Auto(&mirror_layer3_xpos, 0x1458, 0x145C, misc_layer1_xdisp); break;
  }
}

static void LmL3ScrollY(int idx) {  // $C2:F10D,x
  uint16 y = mirror_current_layer1_ypos, o = LM_W(0x146C);
  switch (idx) {
  case 0: mirror_layer3_ypos = o; break;
  case 1: mirror_layer3_ypos = o + y; break;  // (tide levels: Lunar Magic clamps, not done)
  case 2: mirror_layer3_ypos = o + (y >> 1); break;
  case 3: mirror_layer3_ypos = o + (y >> 2); break;
  case 4: mirror_layer3_ypos = o + (y >> 5); break;
  case 5: mirror_layer3_ypos = o + y + y / 5; break;
  default: LmL3Auto(&mirror_layer3_ypos, 0x145A, 0x1460, misc_layer1_ydisp); break;
  }
}

uint8 LmNewer_Layer3Settings(uint8 a) {
  if (!LmLayer3SettingsOn())
    return a;
  if (lm_word_7E145E & 1) {
    uint8 f = lm_var1a;
    if (f & 4)
      mirror_color_math_select_and_enable |= 4;
    else
      mirror_color_math_select_and_enable &= ~4;
    if (f & 8) {
      mirror_main_screen_layers &= ~4, mirror_sub_screen_layers |= 4;
      RtlPpuWrite(TM, mirror_main_screen_layers), RtlPpuWrite(TS, mirror_sub_screen_layers);
      RtlPpuWrite(TMW, mirror_main_screen_layers), RtlPpuWrite(TSW, mirror_sub_screen_layers);
    }
    uint16 ox = (f & 3) << 6;
    misc_layer3_xdisp = ox == 0xc0 ? 0x100 : ox;
    uint16 t = (uint16)(lm_var1c << 8 | (lm_word_7E145E & 0xf8)) << 2;
    LM_W(0x146C) = (uint16)((int16)t >> 1);
    uint8 rates = lm_word_7E145E >> 8;
    int hx = rates & 15, vy = rates >> 4;
    LmL3ScrollX(hx >= 6 ? 0 : hx);
    LmL3ScrollY(!flag_layer3_tide_level && vy >= 6 ? 0 : vy);
    if (lm_word_7E145E & 2)
      LM_W(0x1B78) = mirror_layer3_xpos, LM_W(0x1B7A) = mirror_layer3_ypos;
    if (misc_game_mode != 0x1d) {
      LM_W(0x1460) = 0;
      if (hx >= 6)
        misc_layer3_xspeed = kLmL3Speed[hx];
      if (vy >= 6)
        misc_layer3_yspeed = kLmL3Speed[vy];
      flag_disable_layer3_scroll = 0;
    } else {
      flag_disable_layer3_scroll = 1;
    }
  }
  return (lm_var1a & 0x80) ? 0 : a;
}

bool LmNewer_ScrollLayer3(void) {
  if (!LmLayer3SettingsOn() || (misc_level_tileset_setting & 0x80) || !(lm_word_7E145E & 1))
    return false;
  uint8 rates = lm_word_7E145E >> 8;
  int hx = rates & 15, vy = rates >> 4;
  if (!(lm_word_7E145E & 2)) {
    if (hx)
      LmL3ScrollX(hx);
    if (vy)
      LmL3ScrollY(vy);
  } else {
    uint16 sx = mirror_layer3_xpos, sy = mirror_layer3_ypos;
    if (hx)
      mirror_layer3_xpos = LM_W(0x1B78), LmL3ScrollX(hx), LM_W(0x1B78) = mirror_layer3_xpos, mirror_layer3_xpos = sx;
    if (vy)
      mirror_layer3_ypos = LM_W(0x1B7A), LmL3ScrollY(vy), LM_W(0x1B7A) = mirror_layer3_ypos, mirror_layer3_ypos = sy;
  }
  return true;
}

#endif  // SMW_LM_NEWER
