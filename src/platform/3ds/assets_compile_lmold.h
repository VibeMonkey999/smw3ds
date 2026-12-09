// Lunar Magic before 3.00 (1.6x-2.5x), the converter's lenient mode only; included once by
// assets_compile.c (static functions, its helpers). The C game (src/lm.c) does what Lunar
// Magic 3.33's code does, so the data of an older version is written in 3.33's form where
// that gives the same behaviour, and what 3.33's code can't express goes to lm.c as options
// in chunk "LMOL" (src/lm_old.c, SMW_LM_OLD). Lunar Magic upgrades a part of the ROM only when
// that part is saved again, so each part is recognized by its code bytes, not by the version
// string (a 2.41 hack can have 1.6x's Map16 code).

// Chunk "LMOL" (lm_old.c): uint8 version (1), uint8 0, uint16 the Lunar Magic version,
// uint32 flags (kLmOld_*).
enum {
  kLmOld_Map16Form1 = 1 << 0,  // Map16 in 1.6x's layout (information only; OldMap16)
  kLmOld_Exanim16 = 1 << 16,   // ExAnimation in 1.6x's format (OldExanim16, lm_old.c plays it)
  // Levels (OldLoadLevel; lm_old.h):
  kLmOld_LevelLoad = 1 << 1,        // 1.6x-2.5x's level load: $13CD is the game's midway screen
  kLmOld_MidwayNeeds13CD = 1 << 2,  // $00:F2DB BEQ: the midway tile needs $13CD != 0
  kLmOld_GameTilemaps = 1 << 3,     // 1.6x: the game's level tilemap code
  kLmOld_ExtObj2 = 1 << 4,          // 2.52+: extended object 2 (a screen exit, 2 more bytes)
  kLmOld_BgMap16Moved = 1 << 5,     // 1.6x: the game's background Map16 moved ($05:8DA1/8DC8)
  kLmOld_GenTileHi0 = 1 << 6,       // $00:C096 AND #$00: a generated page 0 tile's high byte (OldGenTile)
  kLmOld_GenTileHi1 = 1 << 7,       // $00:C0E7 LDA #$01: a generated page 1 tile's high byte
  kLmOld_DirectMap16 = 1 << 29,     // 1.6x's direct Map16 objects 0x22/0x23 (OldLevelCode)
  kLmOld_Obj27 = 1 << 30,           // 1.6x's object 0x27
  kLmOld_GameObjCrossing = 1u << 31,  // $0D:A963 the game's ADC #$01B0 (objects' screen crossing)
  // MARIO START (bits 9-10, OldLevelCode):
  kLmOld_LettersGfx00 = 1 << 9,     // $00:A871 LDY #$00 : JSL: GFX file 00 after the letters
  kLmOld_Sp1Restore = 1 << 10,      // $00:A436 LDA $1935 : BEQ: its SP1 tiles put back
};

static void LmOldChunk(Ctx *c, Buf *b) {
  PutBytes(c, b, (const uint8_t *)"LMOL", 4);
  Put32(c, b, 8);
  Put8(c, b, 1);
  Put8(c, b, 0);
  Put16(c, b, c->info.lm_version > 0 && c->info.lm_version < 0x10000 ? c->info.lm_version : 0);
  Put32(c, b, c->lm_old_flags);
}

// ---- Levels (from the level load to the level's end) ----
// Lunar Magic 1.43-2.53 load a level with the game's code and small hooks whose code is the
// same in every version (helpers in $05:DC50-$05:DDA0, $0E:F300-$0E:F570, $03:BB00):
//   $05:D7CE JSL $05DC50  screen exit flags $19D8 (bit 0 level high bit, 1 secondary exit,
//                         2 "Lunar Magic exit", 3 water -> $192A bit 6). 2.52+: bits 4-7 also
//                         go into the level number like 3.33 (always 0: $0D:A531 AND #$0F)
//   $05:D836 JSL $05DC80  secondary exit flags $05:FE00 (2.52+: TYX first, the helper reads
//                         $05:FE00,x): $192A |= f & $87, level high bit = bit 3, bit 6: own
//                         position, X = bit 4, $05:FC00 bits 5-7, Y = $05:FA00 bits 0-3, both
//                         screens = bit 5 (3.33 takes the Y screen from $05:DC85)
//   $05:D8B1 JSL $05DCD0  main entrance's level high byte = translevel >= $25 (as 3.33's)
//   $05:D8E2 JSL $0EF550  $FE = level + 1 (as 3.33's)
//   $05:D8F5 JSL $0EF300  sprite list bank from $0E:F100 (as 3.33's)
//   $05:D97D JSL $05DD30  $05:DE00: bits 7-6 slippery/water, bit 5 own start position, X =
//                         bit 3, $05:F200 bits 0-2, Y = $05:F000 bits 0-3, both screens =
//                         bit 4 (3.33: X screen 0, Y screen from $06:FC00); bits 0-2 unused
//   $05:D9E8 STA $01 : NOP  the midway entrance takes the main entrance's path (as 3.33's)
//   $00:A6CC JSL $05DD00  $192A bits 7-6 -> slippery/water (as 3.33's)
// 3.33's level-load hooks $05:D7B9, D7E2-D81C (secondary exit tables moved), D9A1 (level
// heights, layer 2 positions), D9C3 (LDA $13CD), DA17, DA8A, DB5F and $00:9708 aren't there,
// and $0E:F560 doesn't clear $13CD: before 3.00 $13CD is the game's midway screen
// ($05:F400 >> 4) and levels have the game's sizes. Written in 3.33's form here:
//   kLm10B8BC 0 (height 0x1B0), kLmLevelData5DC8A 0 (kLmLevelData3FE00: $03:FE00 when the
//   ExAnimation hook reads it, else 0), kLm5DE00 = $05:DE00 & $F8,
//   kLm6FC00 = its Y screen, kLm6FE00 = the midway screen (lm.c writes it to $13CD; with
//   kLmOld_LevelLoad lm_old.c keeps the game's $13CD instead), kLmLevelData5DC85 = a secondary
//   exit's Y screen ($05:FE00 bit 5 when bit 6 is set), secondary exits at the game's
//   $05:F800-$05:FE00.
static void OldLoadLevel(Ctx *c) {
  int64_t p = Get24(c, 0x6F624);
  if (RB(c, 0x6F623) == 0xbf && p != 0xffffff)  // the "acts like" lookup, in every version
    AddActAsTable(c, "kLmModifyMap16Ids", p, 4096);
  else
    AddEmpty(c, "kLmModifyMap16Ids");
  // $05:D97D JSL $05DD30: LSR : STA $192A : LDA $DE00,y : TAX : AND #$C0 : ORA $192A ...
  bool de00 = RB(c, 0x5D97D) == 0x22 && (Get24(c, 0x5D97E) & 0x7fffff) == 0x5DD30 &&
              BytesAre(c, 0x5DD30, "\x4a\x8d\x2a\x19\xb9\x00\xde", 7);
  // $05:D836 [TYX :] JSL $05DC80: [LDA <$05FE00>,x :] TAX : AND #$87 : ORA $192A
  int64_t d836 = RB(c, 0x5D836) == 0xbb ? 0x5D837 : 0x5D836;
  int64_t dc80 = (Get24(c, d836 + 1) & 0x7fffff), fe00_at = 0x5FE00;
  bool fe00 = RB(c, d836) == 0x22 && dc80 == 0x5DC80 &&
              (BytesAre(c, dc80, "\xaa\x29\x87\x0d\x2a\x19", 6) ||
               (RB(c, dc80) == 0xbf && BytesAre(c, dc80 + 4, "\xaa\x29\x87\x0d\x2a\x19", 6)));
  if (fe00 && RB(c, dc80) == 0xbf)
    fe00_at = SlowBank(Get24(c, dc80 + 1));
  // 2.52+ (as 3.33): the other secondary-exit tables can move too, $05:D7E2/D7EA/D81C
  // TYX : JSL $0DE190/E197/E19E, each LDA long,x : STA : RTL (the script's $0D:E191...).
  int64_t sec[3] = {0x5F800, 0x5FA00, 0x5FC00};
  static const int64_t kSecHook[3] = {0x5D7E2, 0x5D7EA, 0x5D81C};
  for (int i = 0; i < 3; i++) {
    int64_t t = 0xDE190 + 7 * i;
    if (RB(c, kSecHook[i]) == 0xbb && RB(c, kSecHook[i] + 1) == 0x22 &&
        (Get24(c, kSecHook[i] + 2) & 0x7fffff) == t && RB(c, t) == 0xbf)
      sec[i] = SlowBank(Get24(c, t + 1));
  }
  // 3.33's hooks not there: $05:D9A1 the game's LDA $5B, $05:D9C3 STA $13CD, $05:DA17 SEP #$30
  bool game_load = BytesAre(c, 0x5D9A1, "\xa5\x5b", 2) && BytesAre(c, 0x5D9C3, "\x8d\xcd\x13", 3) &&
                   BytesAre(c, 0x5DA17, "\xe2\x30", 2);
  if (!de00 || !fe00 || !game_load)
    Throw(c, "unknown level load code (Lunar Magic %d.%02d)", c->info.lm_version / 100,
          c->info.lm_version % 100);
  Buf *b5de00 = NewBuf(c), *b6fc00 = NewBuf(c), *b6fe00 = NewBuf(c), *b5dc85 = NewBuf(c);
  Buf *z = NewBuf(c);
  for (int i = 0; i < 512; i++) {
    unsigned v = RB(c, 0x5DE00 + i) & 0xf8, f = RB(c, fe00_at + i);
    Put8(c, b5de00, v);
    Put8(c, b6fc00, v & 0x20 ? (v >> 4) & 1 : 0);
    Put8(c, b6fe00, RB(c, 0x5F400 + i) >> 4);
    Put8(c, b5dc85, f & 0x40 ? (f >> 5) & 1 : 0);
    Put8(c, z, 0);
  }
  Add(c, "kLm5DE00", b5de00);
  Add(c, "kLm6FC00", b6fc00);
  Add(c, "kLm6FE00", b6fe00);
  Add(c, "kLm10B8BC", z);
  // The ExAnimation level-load routine ($05:83AD JSL; 1.82-2.5x as 3.33's: hook+$45 `LDA
  // $03FE00,x : AND #$00FF : ORA $7FC00A`) reads the level's ExAnimation flags (bit 7: no
  // yellow flashing colour, 6: no game animations, 5/4: no level/global ExAnimation).
  static const int kXh[] = {0xe2, 0x30, 0x8b, 0xa2}, kXh45[] = {0xbf, 0x00, 0xfe, -1, 0x29, 0xff, 0x00,
                                                                0x0d, 0x0a, 0xc0};
  int64_t xh = RomByteOr(c, 0x583AD) == 0x22 ? RomByteOr(c, 0x583AE) | RomByteOr(c, 0x583AF) << 8 |
                                                  (int64_t)RomByteOr(c, 0x583B0) << 16 : -1;
  bool xh_ok = xh >= 0 && (RomByteOr(c, xh + 0x48) & 0x7f) == 0x03;  // $03:FE00 or $83:FE00
  for (int i = 0; i < 4 && xh_ok; i++)
    xh_ok = RomByteOr(c, xh + i) == kXh[i];
  for (int i = 0; i < 10 && xh_ok; i++)
    xh_ok = kXh45[i] < 0 || RomByteOr(c, xh + 0x45 + i) == kXh45[i];
  if (xh_ok)
    AddU8(c, "kLmLevelData3FE00", 0x3FE00, 512);
  else
    Add(c, "kLmLevelData3FE00", z);
  Add(c, "kLmLevelData5DC85", b5dc85);
  Add(c, "kLmLevelData5DC8A", z);
  AddU8(c, "kLm5FE00", fe00_at, 0x200);
  AddU8(c, "kLevelInfo_05F800", sec[0], 0x200);
  AddU8(c, "kLevelInfo_05FA00", sec[1], 0x200);
  AddU8(c, "kLevelInfo_05FC00", sec[2], 0x200);
  c->lm_flags |= kLmFeature_LoadLevel;
  c->lm_old_flags |= kLmOld_LevelLoad;
  if (BytesAre(c, 0xF2DB, "\xf0\x03", 2))  // LDA $13CD : BEQ: the game's midway check
    c->lm_old_flags |= kLmOld_MidwayNeeds13CD;
  // Level tilemaps: 1.8x+ hook $05:80BF/$05:80C3 (initial tilemaps), $05:86F7 (scrolling),
  // $05:8DA4 (BG Map16), the NMI's upload ($00:81E2), like 3.33; 1.6x has the game's code
  // there and only its Map16 lookup ($05:8A65... JSL $06F540) is Lunar Magic's.
  if (BytesAre(c, 0x586F7, "\xe2\x20\xa5\x5b", 4) && BytesAre(c, 0x580BF, "\x22\xec\x88\x05", 4))
    c->lm_old_flags |= kLmOld_GameTilemaps;
}

// Level data XOR'ed: some hacks of every version (1.43-2.53 here, also a 3.33 one) hook the
// object reader at $05:8605 (STA $0A : INY) with JSL $0DF100:
//   LDX $67 : CPX #T : BCC + : EOR #K0 : + STA $0A : INY : LDA [$65],y : CPX #T : BCC + :
//   EOR #K1 : + RTL
// i.e. in level data whose pointer's bank byte is T or more ($10, or $90 in FastROM hacks)
// the first two bytes of every object are XOR'ed with K0, K1 (per ROM); the header, the end
// mark $FF and the objects' further bytes are as they are. The C game reads them through
// LmOld_LevelObjectBytes (chunk "LMLX": version 1, T, K0, K1, then a bit per level whose
// layer 1 data, then layer 2 data, is in such a bank: 64 + 64 bytes).
// 2.52+ (and 3.x) have extended object 2 at $0D:E1B0 ($0D:A115 in the table at $0D:A10F):
// REP #$20 : LDA [$65] : INC $65 : INC $65 : SEP #$20 : STA $19B8,x : XBA : STA $19D8,x
// (x = the screen), a screen exit with the whole flags byte; older versions have none. Its 2
// more bytes count in the level data's length (CalcLevelLen; lenient mode, 3.x hacks too).
static bool LevelExtObj2(Ctx *c) {
  return (Get24(c, 0xDA115) & 0x7fffff) == 0xDE1B0 &&
         BytesAre(c, 0xDE1B0, "\xa5\x0a\x29\x1f\xaa\xc2\x20\xa7\x65\xe6\x65\xe6\x65\xe2\x20"
                              "\x9d\xb8\x19\xeb\x9d\xd8\x19\x60", 23);
}

// GenerateTile's high byte (sub_C077, GenericPage01Tile; lm_old.h LM_GENTILE_HI0/1): Lunar
// Magic changes the game's `AND #$FE` at $00:C096 to `AND #$00` and `ORA #$01` at $00:C0E7 to
// `LDA #$01`, so a changed page 2/3 tile becomes a page 0/1 tile (the game keeps the other
// bits). Every 1.43-2.53 hack in the survey has both, as 3.x; read from the bytes, the game's
// code where a hack has something else there.
static void OldGenTile(Ctx *c) {
  if (BytesAre(c, 0xC096, "\x29\x00", 2))
    c->lm_old_flags |= kLmOld_GenTileHi0;
  if (BytesAre(c, 0xC0E7, "\xa9\x01", 2))
    c->lm_old_flags |= kLmOld_GenTileHi1;
}

// The game's code that Lunar Magic 3.x changes and older versions keep, read from the bytes
// (the hacks of the survey: Kaizo 1-3, Primal, Return to Dinosaur Land, TSRP, Brutal Mario, ...):
//   $00:A871 `LDY #$00 : JSL` (3.x: `BRA` at $00:A873): after the MARIO START letters ($00:A82D)
//     GFX file 00 is decompressed again and its SP1 tiles kept at $0BF6 (kLmOld_LettersGfx00;
//     1.6x-2.x call `JSL $0EFC00`, the game's decompression and their 4bpp->3bpp pass);
//   $00:A436 `LDA $1935 : BEQ` (3.x: `BRA` at $00:A439): the NMI puts them back at VRAM
//     $64A0/$65A0 after MARIO START and clears $1935 (kLmOld_Sp1Restore; SMWCP1 and Le
//     avventure di Mario have the first and 3.x's BRA here);
//   $0D:F08A 1.6x's direct Map16 objects 0x22/0x23 (in the object table at $0D:A4B8):
//     `LDA #$00 : BRA : LDA #$01 : STA $01 : LDY #$00 : LDA [$65],y : STA $5A ...` with the
//     game's routines $0D:A6B1/$A95B/$A6BA/$A97D (2.x and 3.x: their own, the tile in $00);
//     0x27 at $0D:F150 `LDY #$00 : LDA [$65],y : STA $01 : INY : JMP $F094` (3.x: 2-5 bytes);
//   $0D:A963 the game's `LDA $6B : CLC : ADC #$B0 ... ADC #$01` (3.x: the level's height):
//     an object crossing into the next screen moves 0x1B0, in vertical levels too.
static const char kOldDirectMap16[] =
  "A9008002A9018501A000B765855AC8981865658565A566690085"
  "66A559290F8500AAAD59004A4A4A4A850220B1A6AC5700A501976EA55A205BA9CAE0FFD0F220BAA6207DA9A600C60210E660";
static void OldLevelCode(Ctx *c) {
  if (RomCode(c, 0xA871, "A00022"))
    c->lm_old_flags |= kLmOld_LettersGfx00;
  if (RomCode(c, 0xA436, "AD3519F0"))
    c->lm_old_flags |= kLmOld_Sp1Restore;
  if (RomCode(c, 0xDF08A, kOldDirectMap16) && (Get24(c, 0xDA4B8) & 0x7fffff) == 0xDF08A &&
      (Get24(c, 0xDA4BB) & 0x7fffff) == 0xDF08E) {
    c->lm_old_flags |= kLmOld_DirectMap16;
    if (RomCode(c, 0xDF150, "A000B7658501C84C94F0") && (Get24(c, 0xDA4C7) & 0x7fffff) == 0xDF150)
      c->lm_old_flags |= kLmOld_Obj27;
  }
  if (RomCode(c, 0xDA963, "A56B1869B0856B856EA56C6901"))
    c->lm_old_flags |= kLmOld_GameObjCrossing;
}

static void OldLevelXor(Ctx *c) {
  if (LevelExtObj2(c))
    c->lm_extobj2 = true, c->lm_old_flags |= kLmOld_ExtObj2;
  if (RB(c, 0x58605) != 0x22 || !BytesAre(c, 0x58609, "\xea", 1))
    return;
  int64_t f = Get24(c, 0x58606) & 0x7fffff;
  if (!BytesAre(c, f, "\xa6\x67\xe0", 3) || !BytesAre(c, f + 4, "\x90\x02\x49", 3) ||
      !BytesAre(c, f + 8, "\x85\x0a\xc8\xb7\x65\xe0", 6) || RB(c, f + 14) != RB(c, f + 3) ||
      !BytesAre(c, f + 15, "\x90\x02\x49", 3) || RB(c, f + 19) != 0x6b)
    return;  // another patch's code there: the objects as they are
  c->lm_old_lvxor[0] = RB(c, f + 3);
  c->lm_old_lvxor[1] = RB(c, f + 7);
  c->lm_old_lvxor[2] = RB(c, f + 18);
}

static void OldLevelXorChunk(Ctx *c, Buf *b) {
  if (!(c->lm_old_lvxor[1] | c->lm_old_lvxor[2]))
    return;
  PutBytes(c, b, (const uint8_t *)"LMLX", 4);
  Put32(c, b, 4 + 128);
  Put8(c, b, 1);
  PutBytes(c, b, c->lm_old_lvxor, 3);
  for (int layer = 0; layer < 2; layer++)
    for (int i = 0; i < 512; i += 8) {
      unsigned v = 0;
      for (int k = 0; k < 8; k++)
        v |= (RB(c, (layer ? 0x5E600 : 0x5E000) + (i + k) * 3 + 2) >= c->lm_old_lvxor[0]) << k;
      Put8(c, b, v);
    }
}

// Map16. The lookup at $06:F540 (A = tile * 2; the tile's 8 bytes at [$0A]) comes in three
// forms:
//   1.6x (also later hacks whose Map16 wasn't saved again, e.g. a 2.41 one):
//     TAY : CMP #$0400 : BCC game : CMP #$0800 : BCS hi : LDA #$<b1>00 ...
//     tiles 0x200-0x2FF: $<b1>:8000 + tileset * 0x800 (page 2 is tileset-specific),
//     0x300-0x3FF: $<b1>:F800, 0x400-0xFFF: $<b2>:8000 (b1 at $06:F54D, b2 at $06:F57B;
//     the "acts like" table follows at $<b2>:E000, so 16 pages at most);
//   1.8x-2.4x: 3.33's code without its first ASL : BCS (the script's "half Map16"), and
//   2.5x: 3.33's; both without the tileset-specific page 2 (CMP #$0000) unless it's on.
// The last two are what the script reads; the first is written in their form: kMap16_0 holds
// tiles 0x200-0xFFF (0x200-0x2FF unused: kMap16_TS has them), kMap16_TS the whole bank b1.
static void OldMap16(Ctx *c) {
  static const char *const kNames[9] = {"kMap16_0", "kMap16_1", "kMap16_2", "kMap16_3", "kMap16_4",
                                        "kMap16_5", "kMap16_6", "kMap16_7", "kMap16_TS"};
  if (BytesAre(c, 0x6F540, "\xa8\xc9\x00\x04\x90\x40\xc9\x00\x08\xb0\x2e\xa9\x00", 13) &&
      BytesAre(c, 0x6F579, "\xa9\x00", 2) && RB(c, 0x6F54E) == 0x85 && RB(c, 0x6F57C) == 0x85) {
    int64_t b1 = RB(c, 0x6F54D) & 0x7f, b2 = RB(c, 0x6F57B) & 0x7f;
    Buf *m = NewBuf(c);
    for (int i = 0; i < 0x400; i++)  // tiles 0x200-0x2FF (kMap16_TS)
      Put16(c, m, 0);
    GetWords(c, m, b1 << 16 | 0xF800, 0x400);  // tiles 0x300-0x3FF
    GetWords(c, m, b2 << 16 | 0x8000, 0x3000);  // tiles 0x400-0xFFF
    Add(c, kNames[0], m);
    for (int i = 1; i < 8; i++)
      AddEmpty(c, kNames[i]);
    AddU16(c, kNames[8], b1 << 16 | 0x8000, 0x4000);
    c->lm_old_flags |= kLmOld_Map16Form1;
    return;
  }
  if (RB(c, 0x6F540) != 0xc9)
    Throw(c, "unknown Map16 code at 0x06F540 (Lunar Magic %d.%02d)", c->info.lm_version / 100,
          c->info.lm_version % 100);
  // 1.8x+: the script's code (half or full Map16)
  int64_t arr[9] = {0};
  int64_t B = 0x06F500;
  bool half = RB(c, 0x6F54B) != 0xB0;
  B -= half ? 2 : 0;
  arr[0] = (int64_t)RB(c, B + 0x57) << 16 | ((Word(c, B + 0x53) + 0x1000) & 0xFFFF);
  arr[1] = (int64_t)RB(c, B + 0x60) << 16 | (Word(c, B + 0x5C) ^ 0x8000);
  arr[2] = (int64_t)RB(c, B + 0x6B) << 16 | ((Word(c, B + 0x67) + 1) & 0xFFFF);
  arr[3] = (int64_t)RB(c, B + 0x74) << 16 | ((Word(c, B + 0x70) + 0x8001) & 0xFFFF);
  if (!half) {
    arr[4] = (int64_t)RB(c, B + 0x98) << 16 | Word(c, B + 0x94);
    arr[5] = (int64_t)RB(c, B + 0xA1) << 16 | ((Word(c, B + 0x9D) + 0x8000) & 0xFFFF);
    arr[6] = (int64_t)RB(c, B + 0xAC) << 16 | ((Word(c, B + 0xA8) + 1) & 0xFFFF);
    arr[7] = (int64_t)RB(c, B + 0xB5) << 16 | ((Word(c, B + 0xB1) + 0x8001) & 0xFFFF);
  } else {
    c->info.half_map16 = true;
  }
  arr[8] = (int64_t)RB(c, B + 0x8A) << 16 | ((Word(c, B + 0x86) + 0x1000) & 0xFFFF);
  for (int i = 0; i < 9; i++)
    AddU16(c, kNames[i], arr[i], RatsSize(c, arr[i]) / 2);
}

// ---- Graphics (kLmOld_ bits 8-15) ----

// The decompressor's entry $00:B8DE (REP #$10 : LDY #$0000) replaced with
// JSL $0D:F1A0 : NOP, which does PHP : REP #$30 : LDA $8A : EOR #$kkkk : STA $8A : PLP :
// REP #$10 : LDY #$0000 : RTL: every compressed file's address (GFX files, GFX32/33, ExGFX,
// the overworld's layer 1) is stored XOR'ed with a key of the hack's own (the bank byte $8C
// isn't). Seen in hacks saved with 1.43-2.53, each with another key; the ROM's pointers
// are undone here (the game's decompressor reads converted data).
static unsigned OldDecompXor(Ctx *c) {
  if (!BytesAre(c, 0xB8DE, "\x22\xa0\xf1\x0d", 4) || RB(c, 0xB8E2) != 0xea)
    return 0;
  if (!BytesAre(c, 0xDF1A0, "\x08\xc2\x30\xa5\x8a\x49", 6) ||
      !BytesAre(c, 0xDF1A8, "\x85\x8a\x28\xc2\x10\xa0\x00\x00\x6b", 9))
    return 0;
  return (unsigned)Word(c, 0xDF1A6);
}

// Level graphics files ("Super GFX bypass"). Every version from 1.6x hooks the level load at
// $05:83B8 (JSL $0F:F7F0), which reads the level's 32 bytes at B + level * 32 (B: the long
// address at $0F:F7FF) and sets $7FC009 to 0x42 when they're used; $0F:F840 then
// decompresses slot n from there instead of the game's file (the upload hook $00:AA6B,
// JSL $0F:F160). 3.33 (also 2.30+; what lm.c does): 16 slots from B + level * 32, bit 15
// of slot 0 = on (then 0x42, else 0x41), the top 4 bits of each slot more settings; slot 0
// the file for $FB (the AN2 slot, $0F:F780), 1 one decompressed during the level load when
// $7FC00B bit 0, 2-7 the 6 BG/FG files (VRAM $2800 $2000 $1800 $1000 $0800 $0000; 2-3 only
// with the NMI hook at $00:81E2), 8-11 the 4 sprite files. Before:
//   1.6x: B + level * 32 one word (bit 15 = on), the slots from B + 2 + level * 32: 0-3
//     the 4 BG/FG files (as the game's slots, VRAM $1800 ... $0000), 4-7 the sprites,
//     8 the AN2 file; no level-load slot, no extra BG slots; 0xFF in $7FC009 when off.
//   1.8x-2.2x: the same word, slots from B + 2: 0 the level-load one, 2-7 BG/FG and 8-11
//     the sprites as 3.33, 12 the AN2 file; no setting bits.
// Written here in 3.33's form (setting bits 0: what the game does without them; 0x41 and
// 0xFF then do the same in lm.c). Values in every version: 0x7F none, < 0x80 the game's
// GFX file, < 0x100 ExGFX ($0F:F600), else Super ExGFX (OldSuperExgfx).
enum {
  kLmOld_Gfx4BgSlots = 1 << 8,  // the level's own BG/FG files: the 4 standard slots only
};

static int OldLvlInfoForm(Ctx *c) {
  if (!BytesAre(c, 0x583B8, "\x22\xf0\xf7\x0f", 4) ||
      !BytesAre(c, 0xFF7F0, "\x08\xc2\x30\xa5\xfe\xf0", 6) ||
      !BytesAre(c, 0xFF7F7, "\x3a\x0a\x0a\x0a\x0a\x0a\xaa\xbf", 8) ||
      (RB(c, 0xFF802) != 0x29 && RB(c, 0xFF802) != 0x89) ||
      !BytesAre(c, 0xFF803, "\x00\x80\xf0", 3) || !BytesAre(c, 0xFF807, "\x8a\x18\x69", 3) ||
      Word(c, 0xFF80A) != ((Get24(c, 0xFF7FF) + 2) & 0xffff))
    return 0;
  if (BytesAre(c, 0xFF160, "\xa3\x04\xc9\x0a\xf0\x1f\xc9\x4b", 8) &&
      BytesAre(c, 0xFF185, "\x8a\x18\x69\x04", 4))
    return 1;
  if (BytesAre(c, 0xFF160, "\xa3\x04\xc9\x0a\xf0\x58\xc9\x4b", 8) &&
      BytesAre(c, 0xFF1BE, "\x8a\x18\x69\x08", 4))
    return 2;
  return 0;
}

// kLmLvlInfo in 3.33's form; false (nothing added) when the ROM has none of the old forms.
static bool OldLvlInfo(Ctx *c) {
  // the 3.33 slot n: the old one (-1: none, 0x7F)
  static const int8_t kForm1[16] = {8, -1, -1, -1, 0, 1, 2, 3, 4, 5, 6, 7, -1, -1, -1, -1};
  static const int8_t kForm2[16] = {12, 0, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, -1, -1, -1, -1};
  int form = OldLvlInfoForm(c);
  if (!form)
    return false;
  const int8_t *map = form == 1 ? kForm1 : kForm2;
  int64_t base = Get24(c, 0xFF7FF);
  Buf *b = NewBuf(c);
  for (int i = 0; i < 512 + 8; i++) {  // 3.33's size; 0x200-0x207 (the overworld's) unused
    unsigned on = i < 512 ? Word(c, base + i * 32) & 0x8000 : 0;
    for (int n = 0; n < 16; n++) {
      unsigned v = map[n] < 0 || i >= 512 ? 0x7f : Word(c, base + 2 + i * 32 + map[n] * 2) & 0xfff;
      Put16(c, b, n == 0 ? v | on : v);
    }
  }
  Add(c, "kLmLvlInfo", b);
  // lm.c only takes differences to this address; B + 2 makes its pointer ($7FC006) the one
  // the old code keeps there (the level's slots), which compare mode sees as the same RAM.
  c->lm_lvl_info_addr = (uint32_t)base + 2;
  c->lm_lvl_info_addr_other = 0;
  if (form == 1 || RB(c, 0x81E2) != 0x5c)  // 3.33's 2 extra BG slots need its NMI hook
    c->lm_old_flags |= kLmOld_Gfx4BgSlots;
  return true;
}

// Super ExGFX (files 0x100-0xFFF): 3.33 and 1.8x+ keep the table's address at $0F:F937; 1.6x
// only in its code ($0F:F872 LDA long,x after CMP #$0100 : BCC at $0F:F863).
static int64_t OldSuperExgfx(Ctx *c) {
  int64_t p = Get24(c, 0xFF937);
  if (p == 0xffffff && BytesAre(c, 0xFF863, "\xc9\x00\x01\x90", 4) && RB(c, 0xFF872) == 0xbf)
    p = Get24(c, 0xFF873);
  return p;
}

// ---- ExAnimation (kLmOld_ bits 16-19) ----
// Lunar Magic 1.6x's ExAnimation (also in later hacks whose animations weren't saved again,
// e.g. a 2.41 one; 1.8x-2.5x have 3.33's code, ExanimSize). Two hooks, the same bytes in every
// 1.6x hack seen (FastROM ones: REP #$B0, the table in a bank $80+):
//   $05:83AD JSL init (level load, replaces SEP #$30 : STZ $1933):
//     REP #$30 : LDA $FE : BEQ none : X = ($FE - 1) * 3 : LDA #$FFFF : STA $7FC003 (also $C004,
//     the frame counter) : $7F:C000-C002 = tbl[X] (24-bit, operand at init + 0x1A) :
//     $7F:C00A = bank ? 0x42 : 0 : SEP #$30 : STZ $1933 : RTL
//   $00:A418 JSL upload (the NMI's level animation upload, after the game's own tiles;
//     replaces SEP #$20 : LDA #$64), 0x100 bytes before the init: if $7F:C00A == 0x42 and
//     $14 & 0x18 != $7F:C003: $7F:C003 = $14 & 0x18, ++$7F:C004, and every entry uploads frame
//     $7F:C004 & 15 (one counter for all entries, every 8 frames).
// A level's data: byte n (& 0x3F) entries of 35 bytes: byte type, word VRAM dest, 16 frames
// (words: $7E:xxxx addresses of the decompressed graphics, or a colour).
//   type & 0x0F: 0 off, 1 always, 2-15 a trigger: frames (counter & 7) + 8 while $14AC + type - 1
//     is set ($14AD blue P-switch, $14AE silver, $14AF on/off: 3.33's triggers 1-3);
//   type & 0xF0: 0 a colour (CGRAM[dest & 0xFF] = the frame word), 0x30 2 x 0x20 bytes (8x16:
//     the second row to dest + 0x100 from frame + 0x40), 0x40 2 x 0x40 (16x16), 0x50 0x40 bytes
//     (16x8), any other (type & 0xF0) bytes.
// 3.33's format can't say this (a counter per slot, the slots spread over the 8 frames, no
// 0x30 or odd sizes), so the data is kept as it is: kLmLvlExAnim = the hook's table (raw
// 24-bit values), kLmExanimBlob = the levels' data, kLmFeature_Exanim off; lm_old.c plays it.
static bool OldExanim16Code(Ctx *c, int64_t hook) {
  // The routines' bytes (the 1.6x hacks seen differ only in the table address and REP #$30/$B0).
  static const char kInit[] = "\xa5\xfe\xf0\x26\x48\x3a\x85\xfe\x0a\x18\x65\xfe\xaa\x68\x85\xfe"
                              "\xa9\xff\xff\x8f\x03\xc0\x7f\xbf";
  static const char kInitEnd[] = "\x29\x00\xff\xe2\x20\xf0\x02\xa9\x42\x8f\x0a\xc0\x7f\xe2\x30\x9c\x33\x19\x6b";
  static const char kUpload[] = "\xe2\x20\xaf\x0a\xc0\x7f\xc9\x42\xd0\x0a\xa5\x14\x29\x18\xcf\x03\xc0\x7f"
                                "\xd0\x03\xa9\x64\x6b\x8f\x03\xc0\x7f";
  // the sizes (CPX #$40 : BEQ : CPX #$30 : BEQ : CPX #$50 : BNE : LDA #$0040) and the second row
  static const char kSizes[] = "\xe0\x40\xf0\x10\xe0\x30\xf0\x09\xe0\x50\xd0\x0b\xa9\x40\x00";
  static const char kRow2[] = "\xac\x76\x0d\xd0\x1a\x8d\x25\x43\xad\x78\x0d\x18\x69\x00\x01";
  uint8_t b[0x40];
  int64_t up = hook - 0x100;
  int64_t i = ((hook >> 16) & 0x7f) * 0x8000 + (hook & 0x7fff);
  if (!(hook & 0x8000) || (hook & 0x7fff) < 0x100 || (hook & 0x7fff) > 0x7fff - 0x3c ||
      i + 0x3c > (int64_t)c->rom_size || RB(c, 0xA418) != 0x22 ||
      (Get24(c, 0xA419) & 0x7fffff) != (up & 0x7fffff))
    return false;
  GetArr(c, b, hook, 0x3c);
  if (b[0] != 0xc2 || (b[1] & 0x30) != 0x30 || memcmp(b + 2, kInit, 24) ||
      memcmp(b + 0x1D, "\x8f\x00\xc0\x7f\xbf", 5) || memcmp(b + 0x25, "\x8f\x01\xc0\x7f", 4) ||
      memcmp(b + 0x29, kInitEnd, 19))
    return false;
  if (!BytesAre(c, up, kUpload, 27) || !BytesAre(c, up + 0x7a, kSizes, 15) ||
      !BytesAre(c, up + 0xb7, kRow2, 15))
    return false;
  return true;
}

// The 1.6x data into kLmLvlExAnim/kLmExanimBlob (*prs, *pn: the blob's ranges); false when the
// hooks aren't 1.6x's (then the caller reads 3.33's format).
static bool OldExanim16(Ctx *c, int64_t hook, Buf *lvl, Range **prs, int *pn) {
  if (!OldExanim16Code(c, hook))
    return false;
  int64_t tbl = Get24(c, hook + 0x1A);
  Buf *rb = NewBuf(c);
  Reserve(c, rb, 512 * sizeof(Range));
  Range *rs = (Range *)rb->p;
  int n = 0, last = 0;
  for (int i = 0; i < 512; i++) {
    int64_t p = Get24(c, tbl + i * 3);
    Pack24(c, lvl, p);
    if (p)
      last = i + 1;
    if (p >> 16) {  // the init's AND #$FF00: a bank, the level has animations
      int64_t end = p + 1 + (RB(c, p) & 0x3f) * 35;
      RB(c, end - 1);  // inside the ROM
      rs[n].a = p, rs[n].b = end, n++;
    }
  }
  lvl->n = last * 3;
  *prs = rs, *pn = n;
  c->lm_old_flags |= kLmOld_Exanim16;
  return true;
}

// Lunar Magic 3.33's ExAnimation (1.8x-2.5x: the same code) beyond what lm.c read, the lenient
// mode (any version):
//   the global animations, played in every level next to the level's (lm.c's global loop,
//   ex_anim_info_4-7): the init's LDA #$bb00 : BEQ none : STA $01 : STA $7FC017 : LDA #$aaaa :
//   STA $00 at hook + 0x5A / 0x64 ($bb:aaaa, 0 = none); a level's header and slots.
//   The overworld's animations (assets_compile.c LmOwExanim, chunk "LMOX"): the same headers.
//   The alternate graphics: header byte 1 picks a 24-bit pointer at $03:BCC0 + 3 * byte into
//   $7F:C010 (level) / $7F:C013 (global); a slot whose dest has bit 15 set takes its frames as
//   offsets from it (the uncompressed graphics in the ROM) instead of $7E addresses.
// Chunk "LMEA" (lm_old.c): uint8 version (1), uint8 0, uint16 n, uint32 the global pointer
// (0: none), n 24-bit pointers ($03:BCC0's first n); written only when something uses them.
static bool OldRomOk(Ctx *c, int64_t ea, int64_t n) {  // n bytes at ea inside one ROM bank
  int64_t i = ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff);
  return n > 0 && (ea & 0x8000) && (ea & 0xffff) + n <= 0x10000 && i + n <= (int64_t)c->rom_size &&
         (ea >> 16) != 0x7e && (ea >> 16) != 0x7f;
}

static void OldAddRange(Ctx *c, Buf *rb, int64_t a, int64_t b) {
  Reserve(c, rb, sizeof(Range));
  Range *r = (Range *)(rb->p + rb->n);
  r->a = a, r->b = b;
  rb->n += sizeof(Range);
}

// The ROM graphics the slots at header p take frames from (dest bit 15).
static void OldExanimRomSources(Ctx *c, int64_t p, Buf *rb) {
  // bytes per row (lm.c's kParseTileAnimFunc_1_Tab; 0x10-0x12: two rows)
  static const uint16_t kRow[0x13] = {0, 0x20, 0x40, 0x60, 0x80, 0xA0, 0xC0, 0xE0, 0x100, 0x180,
                                      0x200, 0x280, 0x300, 0x380, 0x400, 0x10, 0x20, 0x40, 0x80};
  if (!OldRomOk(c, p, 8))
    return;
  int num = RB(c, p), fb = RB(c, p + 1), trig = Word(c, p + 6);
  if (!OldRomOk(c, 0x3BCC0 + fb * 3, 3))
    return;
  int64_t alt = Get24(c, 0x3BCC0 + fb * 3), q = p + 8 + __builtin_popcount(trig);
  if (!OldRomOk(c, q, num * 2))
    return;
  for (int i = 0; i < num; i++) {
    int off = Word(c, q + i * 2);
    int64_t e = q + off;
    if (!off || !OldRomOk(c, e, 5))
      continue;
    int tp = RB(c, e), limit = RB(c, e + 2), x = Word(c, e + 3), size;
    if (!(x & 0x8000))
      continue;
    if (tp >= 1 && tp <= 0x12)
      size = kRow[tp] * (tp >= 0x10 ? 2 : 1);
    else if (tp >= 0x13 && tp <= 0x15 && (x & 0x7f00))
      size = (((x >> 8) & 0x7f) + 1) * 2;
    else
      continue;
    int frames = (limit + 1) * (RB(c, e + 1) ? 2 : 1);
    if (!OldRomOk(c, e + 5, frames * 2))
      continue;
    for (int f = 0; f < frames; f++) {
      int64_t src = (alt & 0xff0000) | ((alt + Word(c, e + 5 + f * 2)) & 0xffff);
      if (OldRomOk(c, src, size))
        OldAddRange(c, rb, src, src + size);
    }
  }
}

// After the levels (rs, n: their ranges): the global animations, the alternate graphics.
static void OldExanimExtras(Ctx *c, int64_t hook, Buf *lvl, Range **prs, int *pn) {
  Buf *rb = NewBuf(c);
  for (int i = 0; i < *pn; i++)
    OldAddRange(c, rb, (*prs)[i].a, (*prs)[i].b);
  int64_t global = 0, sz;
  if (OldRomOk(c, hook + 0x5A, 0x10) && RB(c, hook + 0x5A) == 0xa9 && RB(c, hook + 0x5D) == 0xf0 &&
      RB(c, hook + 0x64) == 0xa9 && RB(c, hook + 0x67) == 0x85) {
    global = (int64_t)Word(c, hook + 0x5B) << 8 | Word(c, hook + 0x65);
    global &= 0xffffff;
    if (global && (!OldRomOk(c, global, 8) || !TryExanimSize(c, global, &sz))) {
      Warn(c, kAcFeature_ExAnim, "global ExAnimation: %s", c->err ? c->err : "not in the ROM");
      global = 0;
    }
    if (global)
      OldAddRange(c, rb, global, global + sz), OldExanimRomSources(c, global, rb);
  }
  int maxfb = -1;
  for (size_t i = 0; i + 3 <= lvl->n; i += 3) {
    int64_t p = lvl->p[i] | lvl->p[i + 1] << 8 | (int64_t)lvl->p[i + 2] << 16;
    if (p) {
      OldExanimRomSources(c, p, rb);
      maxfb = RB(c, p + 1) > maxfb ? RB(c, p + 1) : maxfb;
    }
  }
  if (global)
    maxfb = RB(c, global + 1) > maxfb ? RB(c, global + 1) : maxfb;
  LmOwExanim(c, rb, &maxfb);  // the overworld's (its data and alternate graphics too)
  *prs = (Range *)rb->p, *pn = (int)(rb->n / sizeof(Range));
  // the chunk: only when the global animations or the alternate graphics are there
  bool alt = false;
  for (int i = 0; i <= maxfb && OldRomOk(c, 0x3BCC0 + i * 3, 3); i++)
    alt |= Get24(c, 0x3BCC0 + i * 3) != 0;
  if (!global && !alt)
    return;
  Buf *b = c->lm_exanim_chunk = NewBuf(c);
  Put8(c, b, 1);
  Put8(c, b, 0);
  int n = 0;
  while (n <= maxfb && OldRomOk(c, 0x3BCC0 + n * 3, 3))
    n++;
  Put16(c, b, n);
  Put32(c, b, (uint32_t)global);
  for (int i = 0; i < n; i++)
    Pack24(c, b, Get24(c, 0x3BCC0 + i * 3));
}

static void LmOldExanimChunk(Ctx *c, Buf *x) {
  if (!c->lm_exanim_chunk)
    return;
  PutBytes(c, x, (const uint8_t *)"LMEA", 4);
  Put32(c, x, (uint32_t)c->lm_exanim_chunk->n);
  PutBytes(c, x, c->lm_exanim_chunk->p, c->lm_exanim_chunk->n);
}

// ---------------------------------------------------------------------------------------------
// Overworld, title, menus, messages (kLmOld_ bits 20-27; chunk "LOOW"; runtime in lm_old.c).
// What Lunar Magic 1.43-2.53 hacks have here (60 survey hacks):
// the same code as 3.33 behind the title demo hook ($00:9C6F, from 1.62), the overworld
// palette hook ($00:AD32, from 1.82), message boxes ($05:B1A3 -> $03:BB90) and level names
// ($04:8E81 -> $03:BB20) (both from 1.43), the initial save data ($00:9F19 -> $05:DD80: the
// same 96 bytes at $05:DDA0; 1.43-2.43 copy them with PHB/PLB, 2.52+ with long addressing),
// the save prompt option ($03:BA26) and the overworld layer 1 (the $04:D813 JML, LZ2 at
// $04:D803/$04:D808). What differs is converted here:
//  * Event extension ($04:E9F7 JSL, kLmEventStuff1-4), three forms:
//      1.43-1.90 (and hacks whose events weren't saved again, e.g. a 2.43 one): no hook; the
//        game's silent event tile loop (LDX #count-1 at $04:E9F2) over tables moved to RATS
//        blocks of exactly that many entries (the script reads them);
//      2.01-2.21: the hook, but its routine buffers the layer 2 tiles from every caller (no
//        `LDA $09,s : CMP #$AB`), there's no hook in the layer 2 event loop ($04:DCA5 is still
//        `INC $0F : LDA $0F`) and $04:DA98 is still `BNE` (the 22nd changing layer 1 tile is
//        written to the tile right of it too, as the game does): kLmOld_Event* below;
//      2.30+: 3.33's code (DCA5 hook, caller check, `BRA` at $04:DA98).
//    2.01-2.41 leave `LDX #$00 : CMP $008000,x` at $04:E9F1 and $008000 in the silent tile
//    reads ($04:EA27/$04:EA32/$04:EA38): those tables don't exist (the hook replaces the
//    loop that reads them), so the game's tables are written instead of a warning.
//  * Event loop lengths: $04:D858 (layer 1) and $04:DCA9 (layer 2) `CMP #$78` (120 events)
//    from 1.62, `CMP #$77` in 1.43; the C code loops 111 / 120 (chunk "LOOW").
//  * Destroyed tiles: Lunar Magic moves the destroy tile tables ($04:E69C, $04:EEC9) in
//    every version, but its animation hooks ($04:E6C5, $04:EDDD, $04:EEC3, $04:EEF1) came
//    with 3.x (none in a 1.x/2.x hack). The script turns kLmFeature_DestroyTileAnims on
//    when the table moved; for these hacks it stays off (the game's animation, which draws
//    the tiles from $04:ECD3: 22 x 8 bytes that 14 of the old hacks changed, chunk "LOOW").
//  * Overworld layer 1 / events (LZ2 behind the $04:D813/$04:D832 JMLs): the source is set
//    `LDX #addr : STX $8A : LDA #bank : STA $8C` (what the script reads: $04:D803/$04:D808,
//    $04:D822/$04:D827) or, in some 1.43-2.53 hacks (rdl, archipelago, tsrp, windows, srp2,
//    invictus, megamario; also one 3.33 hack), `LDA #bank : STA $8C : LDX #addr : STX $8A`
//    (bank at $04:D803/$04:D822, address at $04:D807/$04:D826): OldOverworld.
//  * Menu colours ($00:9B1C, $00:9CD3): OldMenuFlags.
//  * The intro message's submap ($01:E762): OldIntroFlags.
//  * Star/pipe warps: 2.21-2.40 hacks may have hooks at $04:8509/$04:8566 in an older form
//    (8-bit `LDX #n*2` at hook+$0F, LDA long at hook+$13/+$23 and hook2+$06/+$18, $1DF6 = a
//    byte offset as in the game; a tile without an entry warps by entry 0:
//    kLmOld_StarWarpFirst). 2.43+ and 3.x: 3.33's form. Others: the game's tables.
enum {
  kLmOld_EventNoCallerCheck = 1 << 20,  // 2.01-2.21: the hook buffers layer 2 tiles from every caller
  kLmOld_EventNoLayer2Hook = 1 << 21,   // 2.01-2.21: no event hook in the layer 2 load loop
  kLmOld_EventDoubleTile = 1 << 22,     // $04:DA98 BNE: the game's double write, also with the hook
  kLmOld_StarWarpFirst = 1 << 23,       // old star/pipe hook: no entry -> entry 0
  kLmOld_GameMenuColors = 1 << 24,      // $00:9B1C/$00:9CD3 still LDA #: the game's menu colours
  kLmOld_EventCallerCheck = 1 << 25,    // 2.30+: the hook's caller check and the $04:DCA5 hook
  kLmOld_IntroSubmapRom = 1 << 26,      // $01:E762 JSL $03BCA0: the intro's submap from $00:9EF0
  kLmOld_IntroNoSubmap = 1 << 27,       // $01:E762 NOPs: the intro message sets no submap
  kLmOld_IntroSubmapP1Only = 1 << 28,   // $03:BCA0 without STA $1FB8: $1F11 only
};

// The submap after the intro message ($01:E762 in the message sprite, the game: STA $1F11 :
// STA $1FB8 with A = 1). Lunar Magic 1.62-2.53 (and 3.0x): `JSL $03BCA0 : NOP : NOP`, which
// is `LDA $009EF0 : STA $1F11 : STA $1FB8 : RTL` every time (3.3x checks $0109 first: an intro
// level; lm_newer_ow.c); or six NOPs (1.6x-3.1x hacks, also 2.31's with no $03:BCA0 routine):
// nothing set.
static void OldIntroFlags(Ctx *c) {
  if (BytesAre(c, 0x1E762, "\xea\xea\xea\xea\xea\xea", 6))
    c->lm_old_flags |= kLmOld_IntroNoSubmap;
  else if (RB(c, 0x1E762) == 0x22 && BytesAre(c, 0x1E763, "\xa0\xbc", 2) &&
           (RB(c, 0x1E765) & 0x7f) == 0x03 && BytesAre(c, 0x1E766, "\xea\xea", 2) &&
           BytesAre(c, 0x3BCA0, "\xaf\xf0\x9e", 3) && (RB(c, 0x3BCA3) & 0x7f) == 0 &&
           BytesAre(c, 0x3BCA4, "\x8d\x11\x1f", 3)) {
    // also FastROM ($83:BCA0, LDA $809EF0: avsmw), and `STA $1F11 : RTL` without $1FB8
    // (akogare, babykaizo: 2.53)
    if (BytesAre(c, 0x3BCA7, "\x8d\xb8\x1f\x6b", 4))
      c->lm_old_flags |= kLmOld_IntroSubmapRom;
    else if (RB(c, 0x3BCA7) == 0x6b)
      c->lm_old_flags |= kLmOld_IntroSubmapRom | kLmOld_IntroSubmapP1Only;
  }
}

// Lunar Magic loads the erase-file / file-select background colour from $0701 (`LDA $0701`
// at $00:9B1C and $00:9CD3); hacks whose title wasn't saved again keep the game's `LDA #`
// (seen in 1.62, 2.41, 2.53 hacks, and in 3.x ones: lm.c's g_lunar_magic test is the
// script's).
static void OldMenuFlags(Ctx *c) {
  if (RB(c, 0x9B1C) == 0xa9 && RB(c, 0x9CD3) == 0xa9)
    c->lm_old_flags |= kLmOld_GameMenuColors;
}

// The event hook's routine: 2.01-2.21's form (no caller check) and the code around it.
static void OldEventStuffFlags(Ctx *c, int64_t hook) {
  if (BytesAre(c, hook + 0x37, "\x29\x01\xf0\x13\x5a\x08\xa4\x00\x4b", 9))
    c->lm_old_flags |= kLmOld_EventNoCallerCheck;
  if (BytesAre(c, 0x4DCA5, "\xe6\x0f\xa5\x0f", 4))
    c->lm_old_flags |= kLmOld_EventNoLayer2Hook;
  if (RB(c, 0x4DA98) == 0xd0)
    c->lm_old_flags |= kLmOld_EventDoubleTile;
  // 2.30+ (3.33's code): layer 2 tiles from every caller but $04:DAA9 (its return address
  // $AB at $09,s), and from the DCA5 hook once per event. upstream's lm.c has from_where the
  // other way round (layer 2 tiles only from $04:DAA9) and calls the hook per layer 2 tile.
  if (BytesAre(c, hook + 0x3B, "\xa3\x09\xc9\xab", 4) && RB(c, 0x4DCA5) == 0x22)
    c->lm_old_flags |= kLmOld_EventCallerCheck;
}

// The silent event tile tables when the event hook replaces the loop that reads them
// (2.01-2.41: placeholders at $00:8000): the game's tables, as for a ROM without moved ones.
// false: the script's reads (no hook, or the hook with real pointers, e.g. 2.5x).
static bool OldSilentEventTiles(Ctx *c) {
  if (RB(c, 0x4E9F7) != 0x22 || SlowBank(Get24(c, 0x4E9F4)) != 0x8000)
    return false;
  AddU8(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles", 0x4E8E4, 44);
  AddU8(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles_TileLayer", 0x4E910, 44);
  AddU16(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles_TileNum", 0x4E994, 44);
  AddU16(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles_TilemapLocation", 0x4E93C, 44);
  return true;
}

// Lunar Magic's destroy tile animation hooks (3.x only): kLmFeature_DestroyTileAnims needs them.
static bool OldDestroyTileHooks(Ctx *c) {
  return RB(c, 0x4E6C5) == 0x22 && RB(c, 0x4EDDD) == 0x22;
}

// Star/pipe warps in the 2.21-2.40 form; false if the hooks aren't that form.
static bool OldStarPipeWarp(Ctx *c) {
  if (RB(c, 0x48509) != 0x22 || RB(c, 0x48566) != 0x22)
    return false;
  int64_t p = Get24(c, 0x4850A), q = Get24(c, 0x48567);
  if (!BytesAre(c, p, "\xac\xb3\x0d\xb9\x11\x1f\x85\x01\x64\x00\xc2\x20\xac\xd6\x0d\xa2", 16) ||
      !BytesAre(c, p + 0x11, "\xca\xca\xbf", 3) || RB(c, p + 0x23) != 0xbf ||
      !BytesAre(c, q, "\xac\xd6\x0d\xae\xf6\x1d\xbf", 7) || RB(c, q + 0x18) != 0xbf)
    return false;
  int64_t n = RB(c, p + 0x10) / 2;
  AddU16(c, "kOwStarPipeWarp_SrcX_048431", Get24(c, p + 0x14), n);
  AddU16(c, "kOwStarPipeWarp_SrcY_048467", Get24(c, p + 0x24), n);
  AddU16(c, "kOwStarPipeWarp_DstX_04849D", Get24(c, q + 0x07), n);
  AddU16(c, "kOwStarPipeWarp_DstY_0484D3", Get24(c, q + 0x19), n);
  c->lm_old_flags |= kLmOld_StarWarpFirst;
  return true;
}

// Chunk "LOOW" (lm_old.c, LmOldOw): uint8 version (1), uint8 layer 1 event count ($04:D858's
// CMP, 0: the C code's), uint8 layer 2 event count ($04:DCA9's), uint8 flags (bit 0: the
// destroy tile table moved without Lunar Magic's animation hooks, a 3.x hack), the 176 bytes
// at $04:ECD3 (the changing layer 1 tiles' 8x8 tiles, 22 x 4 words). Also for 3.x hacks
// without those hooks (the game's animation code, as in old hacks; event counts 0 there).
static uint8_t OldEventCount(Ctx *c, int64_t cmp) {
  return RB(c, cmp) == 0xc9 && RB(c, cmp + 2) == 0xd0 ? RB(c, cmp + 1) : 0;
}

static void OldOwChunk(Ctx *c, Buf *b) {
  PutBytes(c, b, (const uint8_t *)"LOOW", 4);
  Put32(c, b, 4 + 176);
  Put8(c, b, 1);
  Put8(c, b, c->lm_old ? OldEventCount(c, 0x4D858) : 0);
  Put8(c, b, c->lm_old ? OldEventCount(c, 0x4DCA9) : 0);
  Put8(c, b, !c->lm_old && c->lm_no_destroy_hooks ? 1 : 0);
  uint8_t t[176];
  GetArr(c, t, 0x4ECD3, 176);
  PutBytes(c, b, t, 176);
}

// add_overworld for the second order of the source address (LDA #bank first, at lda; the
// address at lda + 5). OldOverworld: false if the code is the script's order.
static void OldOwLz2(Ctx *c, const char *name, int64_t jml, int64_t lda) {
  Buf *b = NewBuf(c);
  if (RB(c, jml) == 0x5c)
    GetCompData(c, b, (int64_t)RB(c, lda + 1) << 16 | Word(c, lda + 5));
  Add(c, name, b);
}

static bool OldOverworld(Ctx *c) {
  if (!BytesAre(c, 0x4D802, "\xa9", 1) || !BytesAre(c, 0x4D804, "\x85\x8c\xa2", 3) ||
      !BytesAre(c, 0x4D809, "\x86\x8a", 2))
    return false;
  OldOwLz2(c, "kOwLayer1AndEvents", 0x4d813, 0x4D802);
  if (RB(c, 0x4d832) == 0x5c && !(BytesAre(c, 0x4D821, "\xa9", 1) &&
                                  BytesAre(c, 0x4D823, "\x85\x8c\xa2", 3)))
    Throw(c, "overworld events: unknown code at 0x04D821");
  OldOwLz2(c, "kOwLayer1AndEvents2", 0x4d832, 0x4D821);
  return true;
}

// Background Map16 of 1.6x (the game's tilemap code, kLmOld_GameTilemaps): no table at
// $0E:FD50 (all $FF), but some hacks move the game's background Map16 ($0D:9100, the
// layer 2 background tiles) by changing the game's own code at $05:8DA1 (LDA #$9100 :
// STA $0A) and $05:8DC8 (LDY #$840D: bank $0D into $0C), e.g. primal $6F:8018, smwbeta
// $17:8030, srp1 $F7:862B, each in a RATS block. Written as kLmCustomMap16Bg's entry 0
// (its other entries stay empty: 1.6x has no per-tileset table); lm_old.c / the game's
// BufferScrollingTiles_Layer2_Background read it from there. Returns its address and size,
// -1 when the game's is used.
static int64_t OldBgMap16(Ctx *c, int64_t *size) {
  if (!c->lm_old || !(c->lm_old_flags & kLmOld_GameTilemaps) || RomByteOr(c, 0x58DA1) != 0xa9 ||
      RomByteOr(c, 0x58DA4) != 0x85 || RomByteOr(c, 0x58DC8) != 0xa0 || RomByteOr(c, 0x58DCA) != 0x84)
    return -1;
  int64_t ea = (int64_t)(RomByteOr(c, 0x58DC9) & 0x7f) << 16 | RomWordOr(c, 0x58DA2);
  if (ea == 0x0D9100 || !(ea & 0x8000))
    return -1;
  int64_t n = 0x10000 - (ea & 0xffff);  // to the bank's end, or the RATS block's
  if (RomMatch(c, ea - 8, "53 54 41 52")) {
    int64_t r = RomWordOr(c, ea - 4) + 1 - 8;  // the block starts with the RATS tag's 8 bytes
    if (r > 0 && r < n)
      n = r;
  }
  if (n < 8 || RomByteOr(c, ea + n - 1) < 0)
    return -1;
  *size = n & ~7;
  return ea;
}
