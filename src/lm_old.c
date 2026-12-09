// Lunar Magic before 3.00 (1.6x-2.5x) hacks: where those versions' code differs from Lunar
// Magic 3.33's (src/lm.c), from what the console's converter found in the ROM (chunk "LMOL"
// after kLmFeatures, src/platform/3ds/assets_compile_lmold.h; most of the old formats are
// converted to 3.33's there). Only in SMW_LM_OLD builds.
#ifdef SMW_LM_OLD
#ifndef SMW_LM_NEWER
#error "SMW_LM_OLD needs SMW_LM_NEWER (the kLmFeatures extension, LmExtChunk)"
#endif
#include "smw_rtl.h"
#include "variables.h"
#include "assets/smw_assets.h"
#include "lm_newer_ow.h"
#include "lm_old.h"
#include "funcs.h"
#include <string.h>

const LmOld *LmOld_Chunk(void) {
  static const uint8 *s_feat;
  static const LmOld *s_chunk;
  if (s_feat != kLmFeatures) {  // the assets can change (another ROM)
    uint32 n = 0;
    const uint8 *p = LmExtChunk("LMOL", &n);
    s_chunk = p && n >= sizeof(LmOld) && p[0] == 1 ? (const LmOld *)p : NULL;
    s_feat = kLmFeatures;
  }
  return g_lunar_magic ? s_chunk : NULL;
}

uint32 LmOld_Flags(void) {
  const LmOld *o = LmOld_Chunk();
  return o ? o->flags[0] | o->flags[1] << 8 | o->flags[2] << 16 | (uint32)o->flags[3] << 24 : 0;
}

// ---- ExAnimation (kLmOld_ bits 16-19) ----
// The asset number behind kLmExanimBlob, taken from smw_assets.h (as lm.c does).
#define FindPtrInAsset(asset, addr) (asset)
enum { kLmOldAsset_ExanimBlob = kLmExanimBlob(0) };
#undef FindPtrInAsset

// The ROM address `addr` inside kLmExanimBlob with `need` bytes after it, else NULL.
static const uint8 *LmOld_ExanimData(uint32 addr, uint32 need) {
  const uint8 *p = kLmExanimBlob(addr), *base = g_asset_ptrs[kLmOldAsset_ExanimBlob];
  uint32 size = g_asset_sizes[kLmOldAsset_ExanimBlob];
  return p && p >= base && (uint32)(p - base) <= size && size - (uint32)(p - base) >= need ? p : NULL;
}

// Lunar Magic 1.6x's level load hook ($05:83AD; assets_compile_lmold.h has the format): the
// level's pointer into $7F:C000-C002, $7F:C003-C004 = 0xFFFF, $7F:C00A = 0x42 when it has
// animations.
bool LmOld_ExanimInit(void) {
  if (!(LmOld_Flags() & kLmOld_Exanim16))
    return false;
  uint8 *r = g_ram + 0x1c000;
  uint16 fe = lunar_magic_FE;  // REP #$30 : LDA $FE
  if (!fe) {
    r[0xa] = 0;
    return true;
  }
  uint32 i = (uint32)(uint16)(fe - 1) * 3;
  const uint8 *t = kLmLvlExAnim + i;
  uint32 v = i + 3 <= kLmLvlExAnim_SIZE ? t[0] | t[1] << 8 | t[2] << 16 : 0;
  r[3] = r[4] = 0xff;
  r[0] = v, r[1] = v >> 8, r[2] = v >> 16;
  r[0xa] = (v >> 16) ? 0x42 : 0;
  return true;
}

// Lunar Magic 1.6x's upload ($00:A418, in the NMI after the game's animated tiles): every 8
// frames the next of 16 frames of every entry.
bool LmOld_ExanimUpload(void) {
  if (!(LmOld_Flags() & kLmOld_Exanim16))
    return false;
  uint8 *r = g_ram + 0x1c000;
  if (r[0xa] != 0x42)
    return true;
  uint8 a = counter_local_frames & 0x18;
  if (a == r[3])
    return true;
  r[3] = a;
  uint8 frame = (uint8)(++r[4] & 0xf) * 2;
  if (!r[2])
    return true;
  uint16 dp0 = r[0] | r[1] << 8;  // [$00]: the data (the bank in $02)
  g_ram[2] = r[2];
  const uint8 *p = LmOld_ExanimData(r[2] << 16 | dp0, 1);
  if (!p)
    return true;
  int n = p[0] & 0x3f;
  dp0++, p++;
  // X is 8 bits: DEX : BEQ (n = 0 would run 256 times; the converter never sees one)
  for (int k = n ? n : 256; k--; dp0 += 35) {
    const uint8 *e = LmOld_ExanimData(r[2] << 16 | dp0, 35);
    if (!e)
      break;
    uint8 type = e[0];
    WORD(g_ram[0xd76]) = WORD(e[0]);
    WORD(g_ram[0xd78]) = WORD(e[1]);
    if (!(type & 0xf))
      continue;  // off
    uint8 y = frame;
    if ((type & 0xf) != 1)
      y = (y & 0xf) | (g_ram[0x14ac + (type & 0xf) - 1] ? 0x10 : 0);
    uint16 src = WORD(e[3 + y]), dst = WORD(e[1]);
    WORD(g_ram[0xd7a]) = src;
    if (!(type & 0xf0)) {  // a colour: CGADD = dest, the frame word
      RtlUpdatePalette((const uint16 *)(e + 3 + y), dst & 0xff, 1);
      continue;
    }
    uint8 hi = type & 0xf0;
    uint16 size = hi == 0x30 ? 0x20 : hi == 0x40 || hi == 0x50 ? 0x40 : hi;
    if (hi == 0x30 || hi == 0x40)
      WORD(g_ram[0xd76]) = 0;  // STZ $0D76: the second row
    dst &= 0x7fff;
    if (dst + size / 2 <= 0x8000)
      SmwCopyToVram(dst, g_ram + src, size);
    if (!g_ram[0xd76] && dst + 0x100 + size / 2 <= 0x8000)
      SmwCopyToVram(dst + 0x100, g_ram + (uint16)(src + 0x40), size);
  }
  WORD(g_ram[0]) = dp0;
  return true;
}

// Chunk "LMEA" (assets_compile_lmold.h, OldExanimExtras): uint8 version (1), uint8 0, uint16 n,
// uint32 the global animations' pointer (0: none), n 24-bit alternate graphics pointers.
static const uint8 *LmOld_ExanimChunk(uint32 *n) {
  static const uint8 *s_feat, *s_chunk;
  static uint32 s_n;
  if (s_feat != kLmFeatures) {  // the assets can change (another ROM)
    uint32 size = 0;
    const uint8 *p = LmExtChunk("LMEA", &size);
    s_chunk = p && size >= 8 && p[0] == 1 && size >= 8u + 3u * (p[2] | p[3] << 8) ? p : NULL;
    s_n = s_chunk ? p[2] | p[3] << 8 : 0;
    s_feat = kLmFeatures;
  }
  *n = s_n;
  return g_lunar_magic ? s_chunk : NULL;
}

bool LmOld_ExanimAltGfx(uint8 i, LongPtr *out) {
  uint32 n;
  const uint8 *p = LmOld_ExanimChunk(&n);
  if (!p)
    return false;
  // LDA $03BCC0,x : STA $7FC010 : LDA $03BCC1,x : STA $7FC011 (past the converted ones: 0)
  const uint8 *t = p + 8 + i * 3;
  *out = i < n ? (LongPtr){.addr = t[0] | t[1] << 8, .bank = t[2]} : (LongPtr){0};
  return true;
}

// 3.33's level load, the global part ($10:C9CE-$10:CA36): the header's custom trigger masks and
// manual triggers, $7F:C016-C018 = the slot table, $7F:C00E = 2 * slots, $7F:C013 = the
// alternate graphics; no slots: $C016/$C017/$C00E = 0 and bit 4 of $7F:C00A (off).
bool LmOld_ExanimGlobalInit(void) {
  uint32 n;
  const uint8 *c = LmOld_ExanimChunk(&n);
  uint32 g = c ? c[4] | c[5] << 8 | c[6] << 16 : 0;
  const uint8 *p = g ? LmOld_ExanimData(g, 8) : NULL;
  if (!p || !LmOld_ExanimData(g, 8 + __builtin_popcount(WORD(p[6]))))
    return false;
  lm_custom_triggers = lm_custom_triggers & WORD(p[2]) | WORD(p[4]);
  uint16 m = WORD(p[6]);
  const uint8 *q = p + 8;
  for (int i = 0; i < 16; i++, m >>= 1)
    if (m & 1)
      lm_exanim_manual_triggers[i] = *q++;
  lm_ptr16 = (LongPtr){.addr = (uint16)(g + (q - p)), .bank = g >> 16};
  if (!p[0]) {
    lm_ptr16.addr = 0;
    lm_varE = 0;
    lm_varA |= 0x10;
    return true;
  }
  lm_varE = p[0] * 2;
  LmOld_ExanimAltGfx(p[1], &(&lm_ptr10)[1]);
  return true;
}

// ---- Lunar Magic's overworld ExAnimation (chunk "LMOX", assets_compile.c LmOwExanim) ----
// Its code at $04:8086 / $04:80E0 / $00:A4E3 in C: the level's engine (the slots, LmFunc_10C713,
// lm.c's upload) with the submap's animations and flags, the game's animations as one part of it.
typedef struct LmOwExanim {
  uint8 version, counter;  // the frame counter: $13 or $14
  uint8 nmi_dst[2];        // the game's tiles' VRAM address ($0750, $7750)
  uint8 global[4];         // the global animations (0: none)
  uint8 flags[8];          // per submap, as $7F:C00A
  uint8 ptr[7][4];         // per submap (0: none)
} LmOwExanim;

static const LmOwExanim *LmOld_OwExanimChunk(void) {
  static const uint8 *s_feat;
  static const LmOwExanim *s_chunk;
  if (s_feat != kLmFeatures) {  // the assets can change (another ROM)
    uint32 n = 0;
    const uint8 *p = LmExtChunk("LMOX", &n);
    s_chunk = p && n >= sizeof(LmOwExanim) && p[0] == 1 && (p[1] == 0x13 || p[1] == 0x14) ? (const LmOwExanim *)p : NULL;
    s_feat = kLmFeatures;
  }
  return g_lunar_magic ? s_chunk : NULL;
}

void LmFunc_UploadOneLevelAnimation(ExAnimationInfo *anim);  // lm.c

static uint8 s_ow_game_part;  // inside the game's code called from Lunar Magic's: 1 at $04:80E6 / $04:808C, 2 at $04:8123
// The overworld's slots are being parsed: its palette types (0x14-0x1B) keep the colours in
// $0703 only (a level's in $0703 and $0905), and 0x15 / 0x17 are 0x14 / 0x16 (no $1493 test).
static bool s_ow_exanim;

static void LmOld_OwClearSlots(void) {
  ExAnimationInfo *e = &ex_anim_info_0;
  for (int i = 0; i < 8; i++)
    e[i].hdr_size = 0;
}

// A header at `a` ($bb:aaaa): the custom trigger masks and manual triggers, then *table = the
// slot offsets, *n2 = 2 * slots, *alt = the alternate graphics; false: none (no data or no slots).
static bool LmOld_OwExanimHeader(uint32 a, LongPtr *table, uint16 *n2, LongPtr *alt) {
  const uint8 *p = a ? LmOld_ExanimData(a, 8) : NULL;
  if (!p || !LmOld_ExanimData(a, 8 + __builtin_popcount(WORD(p[6]))))
    return false;
  lm_custom_triggers = lm_custom_triggers & WORD(p[2]) | WORD(p[4]);
  uint16 m = WORD(p[6]);
  const uint8 *q = p + 8;
  for (int i = 0; i < 16; i++, m >>= 1)
    if (m & 1)
      lm_exanim_manual_triggers[i] = *q++;
  if (!p[0])
    return false;
  *table = (LongPtr){.addr = (uint16)(a + (q - p)), .bank = a >> 16};
  *n2 = p[0] * 2;
  if (!LmOld_ExanimAltGfx(p[1], alt))
    *alt = (LongPtr){0};
  return true;
}

// One table's slots for this frame (frame & 7): slot offsets from the table's start.
static void LmOld_OwExanimSlots(LongPtr r0, uint16 n2, uint8 frame, uint16 r8, uint8 r10, uint16 k) {
  for (uint16 y = 2 * (frame & 7); y < n2; y += 16, k++) {
    uint32 a = (uint32)r0.bank << 16 | r0.addr;
    const uint8 *t = LmOld_ExanimData(a + y, 2);
    uint16 v = t ? WORD(t[0]) : 0;  // past the data: an empty slot
    if (v)
      LmFunc_10C713((LongPtr){.bank = r0.bank, .addr = (uint16)(r0.addr + v)}, r8 + (y >> 1), r10, k);
  }
}

static void LmOld_OwExanimRun(const LmOwExanim *o) {  // x+$500
  uint8 t = g_ram[o->counter];
  if (t == lm_var3) {
    LmOld_OwClearSlots();
    lm_var4 = 0;
    return;
  }
  lm_var3 = t;
  if (!(lm_varA & 0x40)) {  // the game's animations: all of them every 8th frame, else the last part
    lm_var4 = 0x80;
    s_ow_game_part = (t & 7) == 0 ? 1 : 2;
    OwTileAnimations();
    s_ow_game_part = 0;
  }
  uint8 a = lm_varA;
  if ((a & 0x30) == 0x30)
    return;
  LmOld_OwClearSlots();
  s_ow_exanim = true;
  if (!(a & 0x10))
    LmOld_OwExanimSlots(lm_ptr16, lm_varE, t, 0xC0A0, 1, 4);
  if (!(a & 0x20))
    LmOld_OwExanimSlots(lm_ptr0, lm_varC, t, 0xC080, 0, 0);
  s_ow_exanim = false;
}

static void LmOld_OwExanimNmi(const LmOwExanim *o) {  // x+$1F0
  if (lm_var4 & 0x80)  // LDA $7FC003 (16-bit) : BPL
    SmwCopyToVram(o->nmi_dst[0] | o->nmi_dst[1] << 8, g_ram + 0xaf6, 0x160);
  ExAnimationInfo *e = &ex_anim_info_0;
  for (int i = 4; i < 12; i++)
    LmFunc_UploadOneLevelAnimation(&e[i & 7]);
  if (!(lm_varA & 0x80)) {
    UploadLevelAnimations_YellowFlash(0x6D);
    UploadLevelAnimations_RedFlash(0x7D, 16);
  }
}

bool LmOld_OwExanimLoad(void) {  // $04:8086 -> x
  const LmOwExanim *o = LmOld_OwExanimChunk();
  if (!o || s_ow_game_part)
    return false;
  uint8 submap = ow_players_map[player_current_character];
  lm_var3 = 0xff;
  lm_var4 = 0;
  lm_varA = 0;
  lm_one_shot_triggers = 0;  // $C0F8-$C0FB
  LmOld_OwClearSlots();
  for (int i = 0; i < 32; i++)
    lm_exanim_frame_ctr[i] = 0xffff;
  if (submap < 7)  // (the ROM reads on past its 7 bytes)
    lm_varA |= o->flags[submap];
  if (!LmOld_OwExanimHeader(o->global[0] | o->global[1] << 8 | o->global[2] << 16, &lm_ptr16, &lm_varE, &(&lm_ptr10)[1])) {
    lm_ptr16 = (LongPtr){0};  // STZ $C016 : STZ $C017
    lm_varE = 0;
    lm_varA |= 0x10;
  }
  const uint8 *lp = submap < 7 ? o->ptr[submap] : NULL;
  if (!LmOld_OwExanimHeader(lp ? lp[0] | lp[1] << 8 | lp[2] << 16 : 0, &lm_ptr0, &lm_varC, &lm_ptr10)) {
    lm_ptr0 = (LongPtr){0};
    lm_varC = 0;
    lm_varA |= 0x20;
  }
  if (!(lm_varA & 0x40)) {  // the game's water tiles ($04:808C)
    s_ow_game_part = 1;
    OwTileAnimations_ShiftWaterTiles();
    s_ow_game_part = 0;
  }
  // The first 8 frames' animations at once, the game's off (bits 7/6).
  uint8 *ctr = g_ram + o->counter, saved_ctr = *ctr, saved_a = lm_varA;
  lm_varA |= 0xc0;
  for (*ctr = 0; *ctr < 8; ++*ctr) {
    LmOld_OwExanimRun(o);
    ExAnimationInfo *e = &ex_anim_info_0;
    uint16 any = 0;
    for (int i = 0; i < 8; i++)
      any |= e[i].hdr_size;
    if (any)
      LmOld_OwExanimNmi(o);  // (outside game mode 0x0C in a forced blank: the same in C)
  }
  if (o->counter == 0x13) {  // the $13 form puts it back
    *ctr = saved_ctr;
    lm_var3 = saved_ctr - 1;
  }
  lm_varA = saved_a;
  return true;
}

bool LmOld_OwExanimFrame(void) {  // $04:80E0 -> x+$500
  const LmOwExanim *o = LmOld_OwExanimChunk();
  if (!o || s_ow_game_part)
    return false;
  LmOld_OwExanimRun(o);
  return true;
}

bool LmOld_OwExanimUpload(void) {  // $00:A4E3 -> x+$1F0
  const LmOwExanim *o = LmOld_OwExanimChunk();
  if (!o)
    return false;
  LmOld_OwExanimNmi(o);
  return true;
}

bool LmOld_OwGameAnimPart(int n) {
  if (s_ow_game_part == 2)
    return false;  // from $04:8123: only the last part
  if (s_ow_game_part == 1 && n == 1)
    return true;   // from $04:80E6: the first part without the counter test
  return (LmOld_OwGameAnimFrames() & 7) == 0;
}

uint8 LmOld_OwGameAnimFrames(void) {  // ($04:8101, $04:810C, $04:813A: the hook's counter)
  const LmOwExanim *o = s_ow_game_part ? LmOld_OwExanimChunk() : NULL;
  return o ? g_ram[o->counter] : counter_global_frames;
}

int CheckExanimTrigger(ParseTileAnimCtx *ctx, uint8 a);  // lm.c

// Bytes of kLmExanimBlob from p to its end (0 outside it).
static uint32 LmOld_ExanimLeft(const uint8 *p) {
  const uint8 *base = g_asset_ptrs[kLmOldAsset_ExanimBlob];
  uint32 size = g_asset_sizes[kLmOldAsset_ExanimBlob];
  return p && p >= base && (uint32)(p - base) < size ? size - (uint32)(p - base) : 0;
}

// The frame counter of types 1-0x17 (3.33's $10:CF43): the frame, -1 when the trigger code
// returns from the type's routine.
static int LmOld_ExanimFrame(ParseTileAnimCtx *ctx, uint8 a) {
  int trigger = CheckExanimTrigger(ctx, a);
  if (trigger < 0)
    return -1;
  uint8 limit = *ctx->p, v = *ctx->r8;
  v = (v >= limit) ? 0xff : v;
  *ctx->r8 = ++v;
  return (uint8)(v + (trigger ? limit + 1 : 0));
}

// Lunar Magic 3.33's ExAnimation types 0x14-0x1B ($10:D028-$10:D259; 1.8x-2.5x the same
// code). An entry: type, trigger, frame count / speed (ctx->p), word dest (x: colour
// x & 0xFF, x >> 8 & 0x7F more colours, bit 15 the frames are offsets into the alternate
// graphics ($7F:C010/C013) instead of $7E addresses), frames (words) from entry + 5.
//   0x14 colours: frame = the colour (one) or the colours' address; written to the palette
//        mirrors $0703 and $0905, uploaded from $00:0905. 0x15: 0x14 while $1493 is 0.
//   0x16 background colour: the frame into $0701 and $0903. 0x17: 0x16 while $1493 is 0.
//   0x18/0x1A rotate the colours right/left every (count + 1)th step, only while the
//        trigger is on (none: always); 0x19/0x1B right/left, the other way while it's on.
void LmOld_ExanimPaletteType(ParseTileAnimCtx *ctx, uint8 cmd, ExAnimationInfo *exinfo, uint8 a) {
  const uint8 *e = ctx->porg;
  uint32 left = LmOld_ExanimLeft(e);
  if (cmd > 0x1b || left < 5)
    return;  // 0x1C+ jump past 3.33's table (0x1C: an RTS)
  bool ow = s_ow_exanim;  // the overworld's: $0703 only
  if ((cmd == 0x15 || cmd == 0x17) && g_ram[0x1493] && !ow)
    return;
  uint16 x = WORD(e[3]);
  uint8 ci = x & 0xff;
  uint16 *m0703 = (uint16 *)(g_ram + 0x703 + ci * 2), *m0905 = (uint16 *)(g_ram + 0x905 + ci * 2);
  if (cmd <= 0x17) {
    int f = LmOld_ExanimFrame(ctx, a);
    if (f < 0 || left < 5u + f * 2 + 2)
      return;
    uint16 fw = WORD(e[5 + f * 2]);
    if (cmd >= 0x16) {
      WORD(g_ram[0x701]) = fw;
      if (!ow)
        WORD(g_ram[0x903]) = fw;
      return;
    }
    exinfo->dst = x;
    exinfo->src = (LongPtr){.addr = (ow ? 0x703 : 0x905) + ci * 2, .bank = 0};
    if (!(x & 0x7f00)) {
      exinfo->hdr_size = 0x8001;
      *m0703 = fw;
      if (!ow)
        *m0905 = fw;
      return;
    }
    int n = ((x >> 8) & 0x7f) + 1;
    exinfo->hdr_size = n | 0x8000;
    const uint8 *src;
    if (!(x & 0x8000)) {
      src = g_ram + fw;  // MVN from $7E
    } else {
      LongPtr b = (&lm_ptr10)[ctx->r10];
      uint16 addr = b.addr + fw;
      src = b.bank == 0x7e || b.bank == 0x7f ? g_ram + (b.bank - 0x7e) * 0x10000 + addr :
            (b.bank & 0x7f) == 0 && addr < 0x2000 ? g_ram + addr :
            LmOld_ExanimData(b.bank << 16 | addr, n * 2);
      if (!src || (src >= g_ram && src < g_ram + 0x20000 && src + n * 2 > g_ram + 0x20000))
        return;
    }
    memmove(m0703, src, n * 2);
    if (!ow)
      memmove(m0905, src, n * 2);
    return;
  }
  // 0x18-0x1B
  int t = 0;
  if (a && (t = CheckExanimTrigger(ctx, a)) < 0)
    return;
  bool right;
  switch (cmd) {
  case 0x18: if (a && !t) return; right = true; break;
  case 0x19: right = !(a && t); break;
  case 0x1a: if (a && !t) return; right = false; break;
  default: right = a && t; break;
  }
  uint8 v = *ctx->r8 + 1;
  if (v < *ctx->p) {
    *ctx->r8 = v;
    return;
  }
  *ctx->r8 = 0xff;
  int n = ((x >> 8) & 0x7f) + 1;
  exinfo->dst = x;
  exinfo->hdr_size = n | 0x8000;
  exinfo->src = (LongPtr){.addr = (ow ? 0x703 : 0x905) + ci * 2, .bank = 0};
  if (n < 2)
    return;  // the ROM would move 64 KB (MVP with a count of -1)
  for (int k = 0; k < (ow ? 1 : 2); k++) {
    uint16 *c = k ? m0905 : m0703, keep;
    if (right) {
      keep = c[n - 1], memmove(c + 1, c, (n - 1) * 2), c[0] = keep;
    } else {
      keep = c[0], memmove(c, c + 1, (n - 1) * 2), c[n - 1] = keep;
    }
  }
}
// ---- Levels ----
// Lunar Magic 1.6x-2.5x load a level with the game's code and a few small hooks (the same
// bytes in every version from 1.62 to 2.53): $05:D7CE -> $05:DC50 (screen exit flags $19D8),
// $05:D836 -> $05:DC80 (secondary exits: $05:FE00), $05:D8B1 -> $05:DCD0, $05:D8E2 ->
// $0E:F550 ($FE), $05:D8F5 -> $0E:F300 (sprite bank $0E:F100), $05:D97D -> $05:DD30
// ($05:DE00), $05:D9E8 (midway), $05:DBC2 -> $03:BB00, $00:A6CC -> $05:DD00. 3.33's hooks at
// $05:D9A1 (level heights), $05:D9C3 (LDA $13CD), $05:DA17 (layer positions), $00:9708 and
// the $13CD clear at $0E:F560 aren't there: $13CD stays the game's midway screen.

void LmOld_ExpandLvlHdr(uint16 j) {
  // $05:DD30: $192A |= $DE00 & $C0 (slippery, water); bit 5: the level's own start position,
  // X = bit 3, $05:F200 bits 0-2, Y = $05:F000 bits 0-3, both screens = bit 4 (the X screen
  // in a vertical level, the Y screen in a horizontal one: the other comes from $05:F600).
  uint8 v = j < kLm5DE00_SIZE ? kLm5DE00[j] : 0;
  misc_level_header_entrance_settings |= v & 0xC0;
  if (v & 0x20) {
    HIBYTE(player_xpos) = HIBYTE(player_ypos) = (v >> 4) & 1;
    LOBYTE(player_ypos) = kLevelInfo_05F000[j] << 4;
    LOBYTE(player_xpos) = (kLevelInfo_05F200[j] << 4 & 0x70) | (v & 8) << 4;
  }
}

bool LmOld_MidwayEntrance(uint8 screen) {
  if (!(misc_level_layout_flags & 1))
    return false;
  screen &= 0x1F;  // $05:D9EC-$05:DA14, the main entrance's vertical path
  HIBYTE(player_ypos) = screen;
  HIBYTE(mirror_current_layer1_ypos) = screen;
  if (flag_layer2_vert_scroll_level_setting != 3)
    HIBYTE(mirror_current_layer2_ypos) = screen;
  flag_layer1_vert_scroll_level_setting = 1;
  return true;
}

void LmOld_LevelObjectBytes(const uint8 *p, uint8 *b0, uint8 *b1) {
  static const uint8 *s_feat, *s_x;
  if (s_feat != kLmFeatures) {
    uint32 n = 0;
    const uint8 *x = LmExtChunk("LMLX", &n);
    s_x = x && n >= 4 + 128 && x[0] == 1 ? x : NULL;
    s_feat = kLmFeatures;
  }
  uint16 lvl = lunar_magic_FE - 1;
  if (!s_x || !g_lunar_magic || !lunar_magic_FE || lvl >= 512)
    return;
  int layer = misc_current_layer_being_processed & 1;
  MemBlk blk = layer ? kLevelData_Layer2(lvl) : kLevelData_Layer1(lvl);
  if (p < blk.ptr || p >= blk.ptr + blk.size || !(s_x[4 + layer * 64 + (lvl >> 3)] >> (lvl & 7) & 1))
    return;  // other data (an entrance scene, Chocolate Island 2) or a bank below T
  *b0 ^= s_x[2];
  *b1 ^= s_x[3];
}

bool LmOld_ExtendedObject(uint8 k) {
  if (k != 2 || !(LmOld_Flags() & kLmOld_ExtObj2))
    return false;
  uint8 x = loadlvl_R10 & 0x1F;  // $0D:E1B0: a screen exit with the whole flags byte
  misc_subscreen_exit_entrance_number_lo[x] = ptr_layer1_data[0];
  misc_subscreen_exit_properties[x] = ptr_layer1_data[1];
  ptr_layer1_data += 2;
  return true;
}

// Lunar Magic 1.6x's direct Map16 objects 0x22/0x23 ($0D:F08A: `LDA #$00/#$01 : STA $01`) and
// 0x27 ($0D:F150: `LDA [$65] : STA $01`), the tile's low byte `STA $5A` ($0D:F096), then:
//   JSR $A6B1 : LDY $57 : - LDA $01 : STA [$6E],y : LDA $5A : JSR $A95B : DEX : CPX #$FF : BNE - :
//   JSR $A6BA : JSR $A97D : LDX $00 : DEC $02 : BPL -
// the game's own object routines; 3.x's code (lm.c) has its own screen crossing, which in a
// vertical level goes to the screen on the right (+0x100), the game's (+0x1B0) elsewhere.
bool LmOld_DirectMap16(uint8 r0, uint8 r1, uint8 r2, uint8 r3) {
  if (!(LmOld_Flags() & kLmOld_DirectMap16))
    return false;
  blocks_object_number = r0;
  PreserveLevelDataPointerInObjects();
  uint8 j = blocks_sub_scr_pos;
  do {
    uint8 x = r2;
    do {
      uint8 *p = ptr_lo_map16_data + j;
      if ((uintptr_t)(p - g_ram) < 0x10000)  // (SMW_LM_HARDENING's test: not past g_ram)
        p[0x10000] = r1, p[0] = r0;
      j = HandleHorizontalSubScreenCrossingForCurrentObject_Entry2(j);
    } while (x-- != 0);
    RestoreLevelDataPointerInObjects();
    j = HandleVerticalSubScreenCrossingForCurrentObject_HorizontalLevel();
  } while ((int8)--r3 >= 0);
  return true;
}

// $00:A871 `LDY #$00 : JSL $0EFC00` (the game's `JSL $00BA28`, then Lunar Magic's 4bpp->3bpp
// pass, as LmHook_GraphicsDecompress): GFX file 00 into $7EAD00, then the SP1 tiles at its
// +$06F0 and +$0870, 3bpp to 4bpp, to $0BF6-$0D75 ($00:A876-$00:A8BE); $00:A436 puts them back
// at VRAM $64A0/$65A0 when $1935 is set. lm.c's level load keeps its screen tables at $0BF6,
// so the port keeps them here (a save state between the two loses them: no upload then).
static uint16 s_sp1[0xc0];
static bool s_sp1_ok;
void LmOld_BufferSp1Tiles(void) {
  LmHook_GraphicsDecompress(0);
  const uint8 *p0 = g_ram + 0xb3f0;
  uint16 v3 = 0;
  do {
    for (int i = 0; i < 8; i++, v3 += 2, p0 += 2)
      s_sp1[v3 >> 1] = WORD(p0[0]);
    for (int i = 0; i < 8; i++, v3 += 2, p0 += 1)
      s_sp1[v3 >> 1] = p0[0];
    if (v3 == 192)
      p0 = &g_ram[0xb570];
  } while (v3 < 0x180);
  s_sp1_ok = true;
}

void LmOld_RestoreSp1Tiles(void) {
  if (!s_sp1_ok)
    return;
  SmwCopyToVram(0x64a0, (const uint8 *)s_sp1, 0xc0);
  SmwCopyToVram(0x65a0, (const uint8 *)s_sp1 + 0xc0, 0xc0);
}

// ---- Overworld, title, menus, messages ----
const LmOldOw *LmOld_Ow(void) {
  static const uint8 *s_feat;
  static const LmOldOw *s_ow;
  if (s_feat != kLmFeatures) {
    uint32 n = 0;
    const uint8 *p = LmExtChunk("LOOW", &n);
    s_ow = p && n >= sizeof(LmOldOw) && p[0] == 1 ? (const LmOldOw *)p : NULL;
    s_feat = kLmFeatures;
  }
  return g_lunar_magic ? s_ow : NULL;
}

// restool.py (and the strict converter) turn kLmFeature_DestroyTileAnims on when the table at
// $04:E69C moved, but Lunar Magic writes its animation hooks ($04:E6C5, $04:EDDD, $04:EEC3,
// $04:EEF1) only when it saves the overworld in a way that needs them: 3.0x hacks and 3.33's
// enhanced / Return to Dinosaur Land re-save have the moved table and the game's code. The
// lenient converter marks those (kLmOldOw_NoDestroyTileHooks; 1.x/2.x hacks get the flag off).
bool LmOld_DestroyTileAnims(void) {
  const LmOldOw *o = LmOld_Ow();
  return HAS_LM_FEATURE(kLmFeature_DestroyTileAnims) && !(o && (o->flags & kLmOldOw_NoDestroyTileHooks));
}

bool LmOld_IntroMessageEnded(void) {
  uint32 f = LmOld_Flags();
  if (f & kLmOld_IntroNoSubmap)
    return true;
  if (!(f & kLmOld_IntroSubmapRom))
    return false;
  ow_players_map[0] = kInitializeSaveData_InitialOWPlayerPos[0];  // $00:9EF0
  if (!(f & kLmOld_IntroSubmapP1Only))
    ow_save_buffer[111] = kInitializeSaveData_InitialOWPlayerPos[0];  // $1FB8
  return true;
}

uint8 LmOld_EventCount(bool layer2, uint8 def) {
  const LmOldOw *o = LmOld_Ow();
  uint8 n = o ? (layer2 ? o->layer2_events : o->layer1_events) : 0;
  return n ? n : def;
}
const uint8 *LmOld_BgMap16(uint32 *size) {
  if (!(LmOld_Flags() & kLmOld_BgMap16Moved))
    return NULL;
  MemBlk blk = kLmCustomMap16Bg(0);
  *size = (uint32)blk.size;
  return blk.size >= 8 ? blk.ptr : NULL;
}
#endif  // SMW_LM_OLD
