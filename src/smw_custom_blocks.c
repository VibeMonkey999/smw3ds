// Custom blocks of ROM hacks (SMW_UBERASM; the development notes 2026-12-07 "Custom blocks").
//
// A hack's custom blocks are Map16 tiles with their own 65816 code, inserted by GPS, Block
// Tool Super Deluxe (BTSD) or the older Blocktool. They hook the game the same way: the
// game reads a block's Map16 number in four places (the player's $00F4DD, a sprite's $019533,
// the cape's $02961A, an extended sprite's $02A6EB), each a JSL into a stub of Lunar Magic's
// ($06F660, $06F700, $06F760, $06F7A0) that
//   JSR $06F608: the "acts like" lookup ($1693 = low byte, Y = high byte; $03/$04 = the
//                last custom tile of the acts-like chain) and A = the byte at $08,s, the
//                low byte of the return address of the game's call one level further up,
//                which tells which of the player's/sprite's interactions this is,
//   CMP #ret : BEQ slot ...: per interaction a 16-byte slot ($06F690 + $10 * n), JMP $F602
//                in the unmodified stub,
//   $06F602:     TYA : JML $00F545 (the game's special blocks, then back to the game).
// The tools put their code into the slots (GPS: PHB : PHX : REP #$30 : LDA #offset : JSL
// dispatcher : PLX : PLB : JMP $F602; BTSD: LDA #offset : JSL dispatcher : NOP : NOP : JMP
// $F602; Blocktool: JSL per interaction) or after the CMP chain (GPS's wall-run offsets); the
// dispatcher looks the tile up in its own tables and JMLs to the block's code at the
// interaction's offset (MarioBelow, MarioAbove, MarioSide, SpriteV, SpriteH, Cape, Fireball,
// TopCorner, BodyInside, HeadInside, WallFeet, WallBody). The block's code changes what the
// tile acts like ($1693 / Y), Mario's or the sprite's state, the level (all in g_ram, which
// the C game keeps in the SNES layout), or calls the game's routines.
//
// Here the C game's lookup (CBLK_LOOKUP) does Lunar Magic's acts-like lookup in C as before
// (LmFunc20), then, where the hack's stub sends that interaction to a slot that isn't the
// unmodified one, runs the slot on the emulated 65816 (smw_uberasm.c: Uber_BlockCode) with
// the stack and registers the ROM has there: the game's return addresses of that call
// (CBLK_SITE at the C's call), A as Lunar Magic leaves it, X, Y, the data bank, the scratch
// RAM the game's code wrote ($00-$02 or $05-$07: the tile's address, $0A-$0D a sprite's
// point, $0F the layer, $03/$04 the tile), until it is back at $06F602; then the game's
// $00F545 in C as before with the A/Y the block's code left. The CMP chain itself is
// followed in C (CMP/branches/JMP/JML/LDA dp or sr), and where the slot is GPS's or BTSD's,
// their dispatcher's table is read in C first: a tile without code there costs no emulation
// (GPS's STA $05 of the offset is done as the dispatcher does it). Nothing here is specific
// to a hack: the stubs, slots and dispatchers are read from the hack's ROM.
#include "smw_custom_blocks.h"

#ifdef SMW_UBERASM
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "funcs.h"
#include "variables.h"
#include "smw_rtl.h"
#include "smw_uberasm.h"
#include "assets/smw_assets.h"

bool g_cblk_on;
bool g_cblk_off;
uint32 g_cblk_site;
const PointU16 *g_cblk_pt;
uint32 g_cblk_calls[3];

// The game's calls that reach a lookup (CBLK_SITE: the JSR's address; its return address is
// site + 2), the next return address the ROM has on the stack, and the lookup's JSL.
typedef struct CblkSite {
  uint32 site;   // the JSR (the C's CBLK_SITE), or 0: the lookup's kind alone
  uint8 kind;
} CblkSite;

static const CblkSite kCblkSites[] = {
  // The player's block code: JSR $F44D ($00F44D: INX : INX, the point, JSR $F465) or JSR
  // $F461 (JSR $F465 : RTS); $00F465 pushes and pulls X before its JSL $00F4DD.
  { 0x00EB37, kCblk_Player },  // RunPlayerBlockCode: wall-run feet (GPS's WallFeet)
  { 0x00EFE8, kCblk_Player },  // RunPlayerBlockCode_00EFE8: wall-run body (GPS's WallBody)
  { 0x00EBAF, kCblk_Player },  // body inside
  { 0x00EC24, kCblk_Player },  // side
  { 0x00EC3A, kCblk_Player },  // head inside
  { 0x00EC8A, kCblk_Player },  // below (the head hits it)
  { 0x00ECC7, kCblk_Player },  // (JSR $F461)
  { 0x00ED4A, kCblk_Player },  // above (the feet)
  { 0x00ED73, kCblk_Player },  // (JSR $F461)
  { 0x00EDE9, kCblk_Player },  // top corner
  // A sprite's object collision: JSR $944D / $9441 (into $01944D), which JSRs $019523 in a
  // vertical level ($0194B0) and goes on into it in a horizontal one; there the next return
  // address up is the call of the routine the JSR is in (CBLK_CALL).
  { 0x01921C, kCblk_Sprite },  // the slope check (Y = $3C), in $019211
  { 0x019291, kCblk_Sprite },  // horizontal, in $01928E
  { 0x0192D0, kCblk_Sprite },  // vertical, in $0192C9
  // An extended sprite's: JSR $A56E, then $02A56E's JSR $A611 (layer 1 at $02A5BC; layer 2
  // at $02A5F2, after pushing its X/Y position: 4 PHAs).
  { 0x029CE8, kCblk_ExtSprite },  // the cloud coin
  { 0x029F0E, kCblk_ExtSprite },  // the breath bubble
  { 0x029FD8, kCblk_ExtSprite },  // Mario's fireball
};
enum { kCblkSiteCount = sizeof(kCblkSites) / sizeof(kCblkSites[0]) };

// Per kind: the lookup's JSL, the JSR it is in (its return address, layer 1 / layer 2) and
// the data bank of the game's code there.
static const uint32 kCblkJsl[4] = { 0x00F4DD, 0x019533, 0x02961A, 0x02A6EB };
static const uint32 kCblkMidRet[4][2] = {
  { 0x00F463, 0x00F463 }, { 0x0194B2, 0x0194B2 }, { 0x02950F, 0x02953A }, { 0x02A5BE, 0x02A5F4 },
};
static const uint8 kCblkBank[4] = { 0x00, 0x01, 0x02, 0x02 };

enum { kLmNew, kLmOld };  // Lunar Magic's $06F608: tests $0D9B (2.x+) or $1925 (1.6x)
static uint8 g_cblk_lm;
static uint16 g_cblk_min_tile;  // Blocktool's patched lookup: tools' code only from this tile on
static uint32 g_cblk_stub[4];   // the stub (JSR $F608 first) per kind, or 0: none / unmodified
enum { kStubEnd = 0x06F602, kOwnFrom = 0x06F603, kOwnTo = 0x06F800 };

// Slots seen (by the address the CMP chain leads to) and what was found there.
enum { kSlotOther, kSlotGps, kSlotGpsOld, kSlotBtsd, kSlotBlocktool };
typedef struct CblkSlot {
  uint32 addr;
  uint8 type;
  uint16 imm;      // GPS: the offset its LDA #imm gives the dispatcher (STA $05)
  uint32 table;    // the dispatcher's per-tile bank table (0: none); Blocktool: its bank
  uint16 bt[4];    // Blocktool: the tile list, the code list, the count, the flag list ($7EBD00-07)
} CblkSlot;
static CblkSlot g_cblk_slots[24];
static int g_cblk_nslots;
static bool g_cblk_slot_full_reported;

// Counts (SMW_UBER_STATS=1: printed at exit, PC tools).
static bool g_cblk_stats;
static uint64 g_cblk_n_lookups, g_cblk_n_slot, g_cblk_n_fast, g_cblk_n_run[4], g_cblk_n_resolve_fail;
static uint32 g_cblk_reported[8];
// SMW_CBLK_CHECK=1 (PC tools): every lookup at a hack's stub also runs all of it emulated
// (Lunar Magic's lookup, the chain, the slot, from the same RAM) and the two are compared.
static bool g_cblk_check;
static uint64 g_cblk_n_checked, g_cblk_n_check_bad, g_cblk_n_check_mode;

static uint8 Rom(uint32 addr) {
  return Uber_RomByte(addr & 0x7fffff);
}

static uint16 RomW(uint32 addr) {
  return Rom(addr) | Rom(addr + 1) << 8;
}

static uint32 RomL(uint32 addr) {
  return (RomW(addr) | Rom(addr + 2) << 16) & 0x7fffff;
}

static bool RomIs(uint32 addr, const uint8 *bytes, int n) {
  for (int i = 0; i < n; i++)
    if (Rom(addr + i) != bytes[i])
      return false;
  return true;
}

static void PrintStats(void) {
  if (!g_cblk_n_lookups)
    return;
  fprintf(stderr, "[uber]   custom blocks: %llu lookups, %llu reached a tool's slot, %llu without code there"
          " (read in C), run: player %llu, sprite %llu, cape %llu, extended sprite %llu; %llu CMP chains run emulated\n",
          (unsigned long long)g_cblk_n_lookups, (unsigned long long)g_cblk_n_slot, (unsigned long long)g_cblk_n_fast,
          (unsigned long long)g_cblk_n_run[0], (unsigned long long)g_cblk_n_run[1], (unsigned long long)g_cblk_n_run[2],
          (unsigned long long)g_cblk_n_run[3], (unsigned long long)g_cblk_n_resolve_fail);
  if (g_cblk_check)
    fprintf(stderr, "[uber]   custom blocks check: %llu lookups compared with Lunar Magic's code run emulated, %llu differ"
            " (%llu not compared: boss room tests differ)\n", (unsigned long long)g_cblk_n_checked,
            (unsigned long long)g_cblk_n_check_bad, (unsigned long long)g_cblk_n_check_mode);
}

void Cblk_Off(void) {
  g_cblk_on = false;
  g_cblk_site = 0, g_cblk_pt = NULL;
  memset(g_cblk_stub, 0, sizeof(g_cblk_stub));
  g_cblk_nslots = 0;
  g_cblk_slot_full_reported = false;
  memset(g_cblk_reported, 0, sizeof(g_cblk_reported));
}

// Every address the CMP chain from addr can end at (both ways at each branch, any A): true
// if all of them are the stub's end (no tool's code at this lookup).
static bool ChainUnmodified(uint32 addr, int depth) {
  for (int n = 0; n < 64; n++) {
    if (addr == kStubEnd)
      return true;
    uint8 op = Rom(addr);
    if (op == 0xEA) {
      addr++;
    } else if (op == 0xC9 || op == 0xA9 || op == 0xA5 || op == 0xA3) {  // CMP #, LDA #/dp/sr
      addr += 2;
    } else if (op == 0x4C) {
      addr = (addr & 0xff0000) | RomW(addr + 1);
    } else if (op == 0x5C) {
      addr = RomL(addr + 1);
    } else if (op == 0x80) {
      addr = (addr & 0xff0000) | (uint16)(addr + 2 + (int8)Rom(addr + 1));
    } else if (op == 0xF0 || op == 0xD0 || op == 0x90 || op == 0xB0 || op == 0x10 || op == 0x30) {
      if (depth > 32 || !ChainUnmodified((addr & 0xff0000) | (uint16)(addr + 2 + (int8)Rom(addr + 1)), depth + 1))
        return false;
      addr += 2;
    } else {
      return false;
    }
  }
  return false;
}

bool Cblk_Init(void) {
  Cblk_Off();
  const char *off = getenv("SMW_CUSTOM_BLOCKS_OFF");  // PC tools: the same build without them
  if (g_cblk_off || (off && *off == '1'))
    return false;
  // Lunar Magic's acts-like routine: 2.x+ (LDY $0D9B : BPL) or 1.6x (TAY : LDA $1925), both
  // ending STA $1693 : XBA : TAY : LDA $08,s : RTS, and TYA at $06F602.
  static const uint8 kNew[] = { 0xAC, 0x9B, 0x0D, 0x10 }, kOld[] = { 0xA8, 0xAD, 0x25, 0x19 };
  static const uint8 kEnd[] = { 0x8D, 0x93, 0x16, 0xEB, 0xA8, 0xA3, 0x08, 0x60 };
  if (RomIs(0x06F608, kNew, 4))
    g_cblk_lm = kLmNew;
  else if (RomIs(0x06F608, kOld, 4))
    g_cblk_lm = kLmOld;
  else
    return false;
  // Blocktool's version ends LDA $08,s : PHA : REP #$20 : LDA $03 : CMP #min : SEP #$20 :
  // BCC + : PLA : RTS : + PLA : BRA $06F600 (PLA : PLA: back to the game below that tile).
  static const uint8 kMin1[] = { 0xA3, 0x08, 0x48, 0xC2, 0x20, 0xA5, 0x03, 0xC9 };
  static const uint8 kMin2[] = { 0xE2, 0x20, 0x90, 0x02, 0x68, 0x60, 0x68, 0x80, 0xB7 };
  g_cblk_min_tile = 0;
  if (RomIs(0x06F631, kEnd, 5) && RomIs(0x06F636, kMin1, sizeof(kMin1)) && RomIs(0x06F640, kMin2, sizeof(kMin2)) &&
      RomW(0x06F600) == 0x6868)
    g_cblk_min_tile = RomW(0x06F63E);
  else if (!RomIs(0x06F631, kEnd, sizeof(kEnd)))
    return false;
  if (Rom(kStubEnd) != 0x98)
    return false;
  int n = 0;
  for (int k = 0; k < 4; k++) {
    if (Rom(kCblkJsl[k]) != 0x22)
      continue;
    uint32 stub = RomL(kCblkJsl[k] + 1);
    if (Rom(stub) != 0x20 || RomW(stub + 1) != 0xF608 || (stub >> 16) != 0x06)
      continue;
    if (!ChainUnmodified(stub + 3, 0))
      g_cblk_stub[k] = stub, n++;
  }
  if (!n)
    return false;
  g_cblk_on = true;
  const char *env = getenv("SMW_UBER_STATS");
  const char *chk = getenv("SMW_CBLK_CHECK");
  g_cblk_check = chk && *chk == '1';
  if (g_cblk_check && !(env && *env == '1'))
    env = "1";
  if (env && *env == '1' && !g_cblk_stats) {
    g_cblk_stats = true;
    atexit(&PrintStats);
  }
  printf("Custom blocks: the hack's block code runs (%s%s%s%s).\n", g_cblk_stub[0] ? " player" : "",
         g_cblk_stub[1] ? " sprites" : "", g_cblk_stub[2] ? " cape" : "", g_cblk_stub[3] ? " extended sprites" : "");
  return true;
}

// What a slot is: GPS's (PHB : PHX : REP #$30 : LDA #imm : JSL d : PLX : PLB : JMP $F602,
// d = STA $05 : [BIT $03 : BVS] : LDX $03 : LDA t,x : AND #$00FF : BEQ) or BTSD's (LDA #imm :
// JSL d : NOP : NOP : JMP $F602, d = PHP : REP #$10 : PHX : PHA : LDX $03 : LDA t,x : BNE),
// else run as it is.
static const CblkSlot *Slot(uint32 addr) {
  for (int i = 0; i < g_cblk_nslots; i++)
    if (g_cblk_slots[i].addr == addr)
      return &g_cblk_slots[i];
  CblkSlot s = { addr, kSlotOther, 0, 0, { 0 } };
  static const uint8 kGpsSlot[] = { 0x8B, 0xDA, 0xC2, 0x30, 0xA9 }, kGpsEnd[] = { 0xFA, 0xAB, 0x4C, 0x02, 0xF6 };
  static const uint8 kBtsdEnd[] = { 0xEA, 0xEA, 0x4C, 0x02, 0xF6 };
  static const uint8 kGpsNew[] = { 0x85, 0x05, 0x24, 0x03, 0x70 }, kGpsOld[] = { 0x85, 0x05, 0xA6, 0x03, 0xBF };
  static const uint8 kAnd[] = { 0x29, 0xFF, 0x00, 0xF0 };
  static const uint8 kBtsd[] = { 0x08, 0xC2, 0x10, 0xDA, 0x48, 0xA6, 0x03, 0xBF };
  if (RomIs(addr, kGpsSlot, 5) && Rom(addr + 7) == 0x22 && RomIs(addr + 11, kGpsEnd, 5)) {
    uint32 d = RomL(addr + 8);
    if (RomIs(d, kGpsNew, 5) && Rom(d + 6) == 0xA6 && Rom(d + 7) == 0x03 && Rom(d + 8) == 0xBF && RomIs(d + 12, kAnd, 4))
      s.type = kSlotGps, s.imm = RomW(addr + 5), s.table = RomL(d + 9);
    else if (RomIs(d, kGpsOld, 5) && RomIs(d + 8, kAnd, 4))
      s.type = kSlotGpsOld, s.imm = RomW(addr + 5), s.table = RomL(d + 5);
  } else if (Rom(addr) == 0xA9 && Rom(addr + 2) == 0x22 && RomIs(addr + 6, kBtsdEnd, 5)) {
    uint32 d = RomL(addr + 3);
    if (RomIs(d, kBtsd, sizeof(kBtsd)) && Rom(d + 11) == 0xD0)
      s.type = kSlotBtsd, s.table = RomL(d + 8);
  }
  // Blocktool: JSL d : JMP $F602, d = REP #$20, the four lists' words to $7EBD00-$7EBD07
  // (LDA # : STA long), JSR search : NOP : RTL; the search looks for $03 in the tile list
  // (a flag word of 0: for the page $04 alone) and leaves its pointers in $00 and $05.
  static const uint8 kBtSearch[] = {
    0xDA, 0x5A, 0x8B, 0x4B, 0xAB, 0xC2, 0x30, 0xAF, 0x06, 0xBD, 0x7E, 0x85, 0x05, 0xAF, 0x04, 0xBD, 0x7E, 0x29,
    0xFF, 0x00, 0xAA, 0xA9, 0x00, 0x00, 0xA8, 0xAF, 0x00, 0xBD, 0x7E, 0x85, 0x00, 0xB1, 0x05, 0xF0, 0x08, 0xB1,
    0x00, 0xC5, 0x03, 0xF0, 0x19, 0x80, 0x0C, 0xC8, 0xE2, 0x20, 0xB1, 0x00, 0x88, 0xC5, 0x04, 0xC2, 0x20, 0xF0,
    0x0B, 0xC8, 0xC8, 0xCA, 0xD0, 0xE3, 0xE2, 0x30, 0xAB, 0x7A, 0xFA, 0x60,
  };
  static const uint8 kJmpEnd[] = { 0x4C, 0x02, 0xF6 };
  if (s.type == kSlotOther && Rom(addr) == 0x22 && RomIs(addr + 4, kJmpEnd, 3)) {
    uint32 d = RomL(addr + 1);
    bool ok = Rom(d) == 0xC2 && Rom(d + 1) == 0x20 && Rom(d + 30) == 0x20 && Rom(d + 33) == 0xEA && Rom(d + 34) == 0x6B;
    for (int i = 0; i < 4 && ok; i++) {
      static const uint8 kSta[] = { 0x8F, 0x00, 0xBD, 0x7E };
      ok = Rom(d + 2 + 7 * i) == 0xA9 && Rom(d + 5 + 7 * i) == kSta[0] && Rom(d + 6 + 7 * i) == 2 * i &&
           RomIs(d + 7 + 7 * i, kSta + 2, 2);
      s.bt[i] = RomW(d + 3 + 7 * i);
    }
    // (lists inside the bank's ROM half: the search's 24-bit (dp),y reads stay in the ROM)
    uint32 len = 2u * (s.bt[2] & 0xff);
    ok = ok && s.bt[0] >= 0x8000 && s.bt[3] >= 0x8000 && s.bt[0] + len <= 0x10000 && s.bt[3] + len <= 0x10000;
    if (ok && (s.bt[2] & 0xff) && RomIs((d & 0xff0000) | RomW(d + 31), kBtSearch, sizeof(kBtSearch)))
      s.type = kSlotBlocktool, s.table = d & 0xff0000;
  }
  if (g_cblk_nslots < (int)(sizeof(g_cblk_slots) / sizeof(g_cblk_slots[0]))) {
    g_cblk_slots[g_cblk_nslots] = s;
    return &g_cblk_slots[g_cblk_nslots++];
  }
  if (!g_cblk_slot_full_reported) {
    g_cblk_slot_full_reported = true;
    printf("Custom blocks: more slots than expected; the others run as they are.\n");
  }
  static CblkSlot other;
  other = s;
  return &other;
}

// A tool's table byte for the tile (LDA t,x with X = the 16-bit tile number): the bank of
// the block's code, 0: none. -1: not in the ROM (then the dispatcher runs).
static int TableByte(uint32 table, uint16 tile) {
  uint32 a = table + tile;
  if (!(a & 0x8000) || (a >> 16) != (table >> 16))
    return -1;
  return Rom(a);
}

// Follows the CMP chain from addr with A = a and the stack (push, n: S+1 is push[n - 1]; LDA #
// starts a slot: BTSD's):
// where it leads (kStubEnd: no tool's code), with A and the carry there; 0: an instruction
// it doesn't follow (then the chain runs emulated from its start).
static uint32 FollowChain(uint32 addr, uint8 *a, bool *carry, const uint8 *push, int n) {
  bool z = false, neg = false, c = *carry;
  for (int i = 0; i < 64; i++) {
    if (addr == kStubEnd)
      break;
    uint8 op = Rom(addr), v = Rom(addr + 1);
    int8 rel = (int8)v;
    uint32 next = (addr & 0xff0000) | (uint16)(addr + 2 + rel);
    switch (op) {
    case 0xEA: addr++; continue;
    case 0xC9: z = *a == v, neg = (uint8)(*a - v) >> 7, c = *a >= v; addr += 2; continue;
    case 0xA5: *a = g_ram[v]; z = !*a, neg = *a >> 7; addr += 2; continue;
    case 0xA3:
      if (v < 1 || v > n)
        return 0;
      *a = push[n - v]; z = !*a, neg = *a >> 7; addr += 2; continue;
    case 0xF0: addr = z ? next : addr + 2; continue;
    case 0xD0: addr = !z ? next : addr + 2; continue;
    case 0xB0: addr = c ? next : addr + 2; continue;
    case 0x90: addr = !c ? next : addr + 2; continue;
    case 0x30: addr = neg ? next : addr + 2; continue;
    case 0x10: addr = !neg ? next : addr + 2; continue;
    case 0x80: addr = next; continue;
    case 0x4C: addr = (addr & 0xff0000) | RomW(addr + 1); continue;
    case 0x5C: addr = RomL(addr + 1); continue;
    default:
      *carry = c;
      return addr;
    }
  }
  *carry = c;
  return addr == kStubEnd ? addr : 0;
}

static void PushWord(uint8 *push, int *n, uint32 ret) {
  push[(*n)++] = ret >> 8;
  push[(*n)++] = (uint8)ret;
}

static void Report(uint32 what, const char *fmt, uint32 v) {
  for (int i = 0; i < 8; i++) {
    if (g_cblk_reported[i] == what)
      return;
    if (!g_cblk_reported[i]) {
      g_cblk_reported[i] = what;
      printf(fmt, (unsigned)v);
      return;
    }
  }
}

// The return address of the game's call, or 0: a call the C doesn't say (CBLK_SITE).
static uint32 OuterCall(int kind, uint32 site) {
  if (kind == kCblk_Cape)
    return 0x029507;  // JSR $950B (the only call)
  for (int i = 0; i < kCblkSiteCount; i++)
    if (kCblkSites[i].site == site && kCblkSites[i].kind == kind)
      return site;
  return 0;
}

// The stack as the ROM has it at the stub: the outer JSR's return, (an extended sprite's
// layer 2 pass: its position before the layer's offset, 4 PHAs), the JSR the lookup is in,
// the lookup's JSL; a sprite in a horizontal level: the call of the routine the outer JSR
// is in, the outer JSR, the JSL. Returns the number of bytes.
static int StubStack(uint8 *push, int kind, uint32 outer, uint8 x, uint8 layer) {
  int n = 0;
  if (kind == kCblk_Sprite && !(misc_level_layout_flags & (uint8)(misc_scratch7e185e + 1))) {
    uint32 up = outer == 0x0192D0 ? g_cblk_calls[1] : outer == 0x019291 && g_cblk_calls[2] ? g_cblk_calls[2] :
                g_cblk_calls[0];
    if (up)
      PushWord(push, &n, up + 2);
    PushWord(push, &n, outer + 2);
    uint32 jsl_ret = kCblkJsl[kind] + 3;
    push[n++] = jsl_ret >> 16;
    PushWord(push, &n, jsl_ret);
    return n;
  }
  PushWord(push, &n, outer + 2);
  if (kind == kCblk_ExtSprite && layer) {
    uint16 ox = PAIR16(ext_spr_xpos_hi[x], ext_spr_xpos_lo[x]) - misc_second_level_layer_xpos;
    uint16 oy = PAIR16(ext_spr_ypos_hi[x], ext_spr_ypos_lo[x]) - misc_second_level_layer_ypos;
    push[n++] = (uint8)ox, push[n++] = ox >> 8, push[n++] = (uint8)oy, push[n++] = oy >> 8;
  }
  PushWord(push, &n, kCblkMidRet[kind][layer ? 1 : 0]);
  uint32 jsl_ret = kCblkJsl[kind] + 3;
  push[n++] = jsl_ret >> 16;
  PushWord(push, &n, jsl_ret);
  return n;
}

// The scratch RAM the game's code wrote before the lookup: the tile's address ([$00] for the
// player, [$05] else, after INC of the bank byte: $7F), a sprite's point ($0A-$0D), the layer.
static void GameScratch(int kind, uint16 ptr, uint8 layer, const PointU16 *pt) {
  if (kind == kCblk_Player) {
    g_ram[0] = (uint8)ptr, g_ram[1] = ptr >> 8, g_ram[2] = 0x7F;
  } else {
    g_ram[5] = (uint8)ptr, g_ram[6] = ptr >> 8, g_ram[7] = 0x7F;
  }
  if (kind == kCblk_Sprite && pt) {
    WORD(g_ram[0x0A]) = pt->x, WORD(g_ram[0x0C]) = pt->y;
  }
  if (kind >= kCblk_Cape)
    g_ram[0x0F] = layer;  // (the ROM's $0F; Lunar Magic's newer fireball stub reads it)
}

// What the run's end means: $06F602 (TYA : JML $00F545), $00F545 itself (A as the code left
// it), back from it (1.6x: JSL $00F545 : RTL): A final. *done: the game's $00F545 ran.
static uint8 RunEnd(uint32 back, const UberBlockCall *bc, uint32 jsl_ret, uint8 a, bool *done) {
  *done = false;
  if (back == kStubEnd)
    return (uint8)bc->y_out;
  if (back == 0x00F545)
    return (uint8)bc->a_out;
  if (back == jsl_ret + 1) {
    *done = true;
    return (uint8)bc->a_out;
  }
  if (back)
    Report(back, "Custom blocks: the block code went on at $%06x; taken as the stub's end.\n", back);
  return back ? (uint8)bc->y_out : a;
}

static uint8 Lookup(int kind, uint8 hi, uint16 ptr, uint8 x, uint8 layer, uint32 site, const PointU16 *pt) {
  uint16 tile = blocks_currently_processed_map16_tile_lo | hi << 8;
  uint8 a = hi;
  if (g_lunar_magic)
    a = LmFunc20_ModifyMap16IDForSpecialBlocks(a);  // $06F608's lookup ($1693, Y = a)
  uint32 stub = g_cblk_stub[kind];
  if (!stub || !g_uber_active || !g_lunar_magic)
    return ModifyMap16IDForSpecialBlocks(a);
  // Lunar Magic skips the tools' code in boss rooms ($0D9B bit 7; 1.6x: modes 9, B, 10).
  if (g_lunar_magic && (g_cblk_lm == kLmNew ? (misc_nmito_use_flag & 0x80) :
                        (misc_level_mode_setting == 9 || misc_level_mode_setting == 11 || misc_level_mode_setting == 16)))
    return ModifyMap16IDForSpecialBlocks(a);
  // The game's call (CBLK_SITE), checked against the kind (the cape has one).
  uint32 outer = OuterCall(kind, site);
  if (!outer)  // a call the C doesn't say: the game's way (no tool's code)
    return ModifyMap16IDForSpecialBlocks(a);
  if (g_cblk_stats)
    g_cblk_n_lookups++;
  uint8 push[16];
  int n = StubStack(push, kind, outer, x, layer);
  uint32 jsl_ret = kCblkJsl[kind] + 3;
  // A as $06F608 leaves it: LDA $08,s with its own return address on top.
  uint8 a_chain = push[n - 6];
  if (kind >= kCblk_Cape)
    g_ram[0x0F] = layer;
  bool carry = false;
  uint8 a_slot = a_chain;
  uint32 slot = FollowChain(stub + 3, &a_slot, &carry, push, n);
  if (slot == kStubEnd)
    return ModifyMap16IDForSpecialBlocks(a);
  // The tile $06F608 left in $03/$04: the last one of the acts-like chain (Y there).
  uint16 ytile = tile;
  for (int i = 0; i < 0x200; i++) {
    if ((uint32)ytile >= kLmModifyMap16Ids_SIZE / 2)
      return ModifyMap16IDForSpecialBlocks(a);
    uint16 t = kLmModifyMap16Ids[ytile];
    if (t < 0x200)
      break;
    ytile = t;
  }
  WORD(g_ram[3]) = ytile;
  if (ytile < g_cblk_min_tile)
    return ModifyMap16IDForSpecialBlocks(a);
  if (g_cblk_stats)
    g_cblk_n_slot++;
  uint32 target = slot;
  if (!slot) {  // the chain has more than CMPs and branches: run it all
    target = stub + 3, a_slot = a_chain;
    if (g_cblk_stats)
      g_cblk_n_resolve_fail++;
  } else {
    const CblkSlot *s = Slot(slot);
    if (s->type == kSlotBlocktool) {
      // The search (DB = its bank): no entry for the tile
      // or its page: the four words and the two pointers as it leaves them.
      uint32 bank = s->table;
      bool found = false;
      for (uint16 i = 0, y = 0; i < (s->bt[2] & 0xff) && !found; i++, y += 2) {
        uint16 flag = RomW(bank | (s->bt[3] + y)), t = RomW(bank | (s->bt[0] + y));
        found = flag ? t == ytile : (t >> 8) == (ytile >> 8);
      }
      if (!found) {
        for (int i = 0; i < 4; i++)
          WORD(g_ram[0xBD00 + 2 * i]) = s->bt[i];
        WORD(g_ram[0]) = s->bt[0], WORD(g_ram[5]) = s->bt[3];
        if (g_cblk_stats)
          g_cblk_n_fast++;
        return ModifyMap16IDForSpecialBlocks(a);
      }
    } else if (s->type != kSlotOther) {
      int b = (s->type == kSlotGps && (ytile & 0x4000)) ? 0 : TableByte(s->table, ytile);
      if (b == 0) {  // no code for this tile: what the dispatcher does on its way back
        if (s->type != kSlotBtsd)
          WORD(g_ram[5]) = s->imm;  // GPS: STA $05 (16-bit)
        if (g_cblk_stats)
          g_cblk_n_fast++;
        return ModifyMap16IDForSpecialBlocks(a);
      }
    }
  }
  GameScratch(kind, ptr, layer, pt);
  if (g_cblk_stats)
    g_cblk_n_run[kind]++;
  UberBlockCall bc = {
    .target = target, .a = a_slot, .x = x, .y = a, .db = kCblkBank[kind], .carry = carry,
    .push = push, .npush = n, .own_from = kOwnFrom, .own_to = kOwnTo,
  };
  uint32 back = Uber_BlockCode(&bc);
  bool done;
  a = RunEnd(back, &bc, jsl_ret, a, &done);
  return done ? a : ModifyMap16IDForSpecialBlocks(a);
}

// SMW_CBLK_CHECK: the whole lookup emulated from the stub (Lunar Magic's $06F608 too), the
// game's $00F545 in C after it as above.
static uint8 LookupEmulated(int kind, uint8 hi, uint8 x, uint8 layer, uint32 outer) {
  uint8 push[16];
  int n = StubStack(push, kind, outer, x, layer);
  uint32 jsl_ret = kCblkJsl[kind] + 3;
  UberBlockCall bc = {
    .target = g_cblk_stub[kind], .a = hi, .x = x, .y = hi, .db = kCblkBank[kind],
    .push = push, .npush = n, .own_from = kOwnFrom, .own_to = kOwnTo,
  };
  uint32 back = Uber_BlockCode(&bc);
  bool done;
  uint8 a = RunEnd(back, &bc, jsl_ret, hi, &done);
  return done ? a : ModifyMap16IDForSpecialBlocks(a);
}

uint8 Cblk_Lookup(int kind, uint8 hi, uint16 ptr, uint8 x, uint8 layer) {
  uint32 site = g_cblk_site;
  const PointU16 *pt = g_cblk_pt;
  g_cblk_site = 0, g_cblk_pt = NULL;
  uint32 outer = OuterCall(kind, site);
  if (!g_cblk_check || !g_cblk_stub[kind] || !g_uber_active || !g_lunar_magic || !outer)
    return Lookup(kind, hi, ptr, x, layer, site, pt);
  // Both ways from the same RAM (the game's scratch as the ROM has it before its JSL); the
  // C's way stays. Lunar Magic 2.x+ and the C test different boss room flags ($0D9B, $1925).
  bool lm_skip = g_cblk_lm == kLmNew && (misc_nmito_use_flag & 0x80);
  bool c_skip = misc_level_mode_setting == 9 || misc_level_mode_setting == 11 || misc_level_mode_setting == 16;
  if (lm_skip != c_skip) {
    g_cblk_n_check_mode++;
    return Lookup(kind, hi, ptr, x, layer, site, pt);
  }
  GameScratch(kind, ptr, layer, pt);
  static uint8 before[0x20000], mine[0x20000];
  memcpy(before, g_ram, sizeof(before));
  uint8 a_emu = LookupEmulated(kind, hi, x, layer, outer);
  uint8 emu_03 = g_ram[3], emu_04 = g_ram[4];
  memcpy(mine, g_ram, sizeof(mine));  // (the emulated way's RAM)
  memcpy(g_ram, before, sizeof(before));
  uint64 slots = g_cblk_n_slot;
  uint8 a = Lookup(kind, hi, ptr, x, layer, site, pt);
  // No tool's code reached: the C's way doesn't write $03/$04 (Lunar Magic's STY $03).
  bool no_slot = g_cblk_n_slot == slots;
  g_cblk_n_checked++;
  int first = -1;
  for (int i = 0; i < (int)sizeof(mine) && first < 0; i++) {
    if ((i >= 0x100 && i < 0x200) || (no_slot && (i == 3 || i == 4)))
      continue;  // the stack page
    if (g_ram[i] != mine[i])
      first = i;
  }
  if ((a != a_emu || first >= 0) && g_cblk_n_check_bad++ < 20)
    printf("Custom blocks check: kind %d site $%06x tile $%02x%02x x %02x: A %02x (emulated %02x), RAM differs first"
           " at %d $%05x (%02x, emulated %02x)\n", kind, (unsigned)outer, hi, before[0x1693], x, a, a_emu, first >= 0,
           first, first >= 0 ? g_ram[first] : 0, first >= 0 ? mine[first] : 0);
  (void)emu_03, (void)emu_04;
  return a;
}

#endif  // SMW_UBERASM
