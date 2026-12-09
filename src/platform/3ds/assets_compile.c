// The C version of assets/compile_resources.py (with util.py's ROM reader and decompressor),
// see assets_compile.h. Written to follow the script line by line: same reads in the same
// cases, so it fails exactly where the script raises. A Python exception is a longjmp here
// (Throw); the one `try` in the script (a level that fails to decode is left out) is
// TryLevel. Addresses are int64_t with Python's integer semantics (arithmetic >>, & on
// two's complement), so even garbage pointers in a hack behave like in the script.
#include "assets_compile.h"

#include <setjmp.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "assets/smw_assets.h"

// Python lists and bytes can grow without bound; a decompressed graphics file can't be
// bigger than this here (the game's are 4 KB, Lunar Magic's ExGFX at most 64 KB).
#define kMaxDecompressed (16 << 20)

typedef struct Buf {
  uint8_t *p;
  size_t n, cap;
  bool owned;
} Buf;

// A Python list of byte strings: the items' bytes one after the other, and per item its
// offset and length (two uint32 in `spans`).
typedef struct List {
  Buf *data, *spans;
} List;

typedef struct Range {
  int64_t a, b;
} Range;

typedef struct Ctx {
  const uint8_t *rom;
  size_t rom_size;
  bool lm;
  bool lenient;  // AssetsCompile's lenient mode (assets_compile.h)
  bool lz3;      // the graphics are LC_LZ3 (lenient mode only, RomUsesLz3)
  Buf *lz3_scratch;
  jmp_buf *jb, top;
  char *err;
  size_t err_size;
  Buf **bufs;  // every Buf made, freed at the end
  int n_bufs, cap_bufs;
  const char *names[kNumberOfAssets];
  Buf *assets[kNumberOfAssets];
  int n_assets;
  AssetsCompileInfo info;
  char errbuf[200];  // when the caller passes no err (the lenient mode's warnings need it)
  size_t heap_now, heap_peak;  // bytes malloc'd by this pass (AssetsCompileInfo.heap_peak)
  // Lenient mode:
  bool empty_sprites[0x200];  // sprite lists replaced by the empty one at $07:C3EE
  bool bg_7f;
  bool walk;
  bool full_act_as;  // AssetsCompile's lenient mode, both passes: AddActAsTable  // RB: $xx:0000-7FFF is $xx:8000-FFFF (only while walking level or sprite data)  // Lunar Magic 3.51+ layer 2: bank $7F marks the game's BGs, flag 8 a BG
  // LmFeatures
  uint32_t lm_flags, lm_lvl_info_addr, lm_lvl_info_addr_other, lm_hacks;
  uint32_t lm_newer_ow_map16;  // lenient: the moved overworld Map16 (LmNewerOwMap16), 0: $05:D000
  bool lm_old;            // lenient: Lunar Magic before 3.00 (assets_compile_lmold.h)
  uint32_t lm_old_flags;  // its runtime options (chunk "LMOL", kLmOld_*)
  uint8_t lm_old_lvxor[3];  // levels: objects' first 2 bytes XOR [1], [2] in banks >= [0]
                            // ($05:8605, OldLevelXor; [1] = [2] = 0: none)
  bool lm_extobj2;          // lenient: extended object 2 (2.52+, 2 more bytes; LevelExtObj2)
  bool lm_obj27, lm_obj29;  // lenient: objects 0x27/0x29 take 2-5 more bytes (2.0x+/3.x; CalcLevelLen)
  bool obj2d;               // lenient: object 0x2D takes 2 more bytes (a custom object's hook, CalcLevelLen)
  bool lm_no_destroy_hooks; // lenient, 3.x: kLmFeature_DestroyTileAnims without its hooks
  unsigned decomp_xor;    // lenient: the decompressor's source address is XOR'ed (OldDecompXor)
  Buf *lm_exanim_chunk;   // lenient: global ExAnimation, alternate graphics (chunk "LMEA")
  Buf *lm_ow_exanim_chunk;  // lenient: the overworld's ExAnimation (chunk "LMOX", LmOwExanim)
                               // (chunk "LMOW")
} Ctx;

#if defined(__GNUC__)
__attribute__((noreturn, format(printf, 2, 3)))
#endif
static void Throw(Ctx *c, const char *fmt, ...) {
  if (c->err && c->err_size) {
    va_list va;
    va_start(va, fmt);
    vsnprintf(c->err, c->err_size, fmt, va);
    va_end(va);
  }
  longjmp(*c->jb, 1);
}

#if defined(__GNUC__)
__attribute__((noreturn))
#endif
static void OutOfMemory(Ctx *c) {
  if (c->err && c->err_size)
    snprintf(c->err, c->err_size, "out of memory");
  longjmp(c->top, 1);  // not caught by TryLevel
}

// ---- Buffers ----

static Buf *NewBuf(Ctx *c) {
  if (c->n_bufs == c->cap_bufs) {
    int cap = c->cap_bufs ? c->cap_bufs * 2 : 256;
    Buf **p = realloc(c->bufs, cap * sizeof(Buf *));
    if (!p)
      OutOfMemory(c);
    c->heap_now += (cap - c->cap_bufs) * sizeof(Buf *);
    c->bufs = p, c->cap_bufs = cap;
  }
  Buf *b = calloc(1, sizeof(Buf));
  if (!b)
    OutOfMemory(c);
  b->owned = true;
  c->heap_now += sizeof(Buf);
  return c->bufs[c->n_bufs++] = b;
}

static void Reserve(Ctx *c, Buf *b, size_t extra) {
  if (b->n + extra <= b->cap)
    return;
  size_t cap = b->cap ? b->cap : 64;
  while (cap < b->n + extra)
    cap *= 2;
  uint8_t *p = realloc(b->p, cap);
  if (!p)
    OutOfMemory(c);
  c->heap_now += cap - b->cap;
  if (c->heap_now > c->heap_peak)
    c->heap_peak = c->heap_now;
  b->p = p, b->cap = cap;
}

static void Put8(Ctx *c, Buf *b, unsigned v) {
  Reserve(c, b, 1);
  b->p[b->n++] = (uint8_t)v;
}

static void Put16(Ctx *c, Buf *b, unsigned v) {
  Put8(c, b, v & 0xff);
  Put8(c, b, (v >> 8) & 0xff);
}

static void Put32(Ctx *c, Buf *b, uint32_t v) {
  Put16(c, b, v & 0xffff);
  Put16(c, b, v >> 16);
}

static void PutBytes(Ctx *c, Buf *b, const uint8_t *p, size_t n) {
  if (!n)
    return;
  Reserve(c, b, n);
  memcpy(b->p + b->n, p, n);
  b->n += n;
}

// struct.pack('H') / pack_24: values out of range raise.
static void PackH(Ctx *c, Buf *b, int64_t v) {
  if (v < 0 || v > 0xffff)
    Throw(c, "16-bit value out of range (%lld)", (long long)v);
  Put16(c, b, (unsigned)v);
}

static void Pack24(Ctx *c, Buf *b, int64_t v) {
  if (v < 0 || v >= (1 << 24))
    Throw(c, "24-bit value out of range (%lld)", (long long)v);
  Put8(c, b, v & 0xff), Put8(c, b, (v >> 8) & 0xff), Put8(c, b, (v >> 16) & 0xff);
}

static List NewList(Ctx *c) {
  List l = {NewBuf(c), NewBuf(c)};
  Reserve(c, l.data, 1);  // never NULL, also when every item is empty
  return l;
}

static int ListLen(const List *l) {
  return (int)(l->spans->n / 8);
}

static uint32_t Rd32(const uint8_t *p) {
  return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24;
}

static const uint8_t *ListItem(const List *l, int i, size_t *len) {
  const uint8_t *s = l->spans->p + i * 8;
  *len = Rd32(s + 4);
  return l->data->p + Rd32(s);
}

// Ends the item whose bytes were appended to l->data since offset `start`.
static void ListEnd(Ctx *c, List *l, size_t start) {
  Put32(c, l->spans, (uint32_t)start);
  Put32(c, l->spans, (uint32_t)(l->data->n - start));
}

static void ListAddEmpty(Ctx *c, List *l) {
  ListEnd(c, l, l->data->n);
}

// ---- util.py: the ROM reader ----

static uint8_t RB(Ctx *c, int64_t ea) {
  if (!(ea & 0x8000)) {
    if (!c->walk)
      Throw(c, "read from 0x%llx, not a ROM address", (long long)ea);
    ea |= 0x8000;  // lenient: level data that runs over the end of a bank goes on in the next
  }
  int64_t i = ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff);
  if (i >= (int64_t)c->rom_size)
    Throw(c, "read from 0x%06llx, past the end of the ROM", (long long)ea);
  return c->rom[i];
}

static int Word(Ctx *c, int64_t ea) {
  return RB(c, ea) + RB(c, ea + 1) * 256;
}

static int64_t Get24(Ctx *c, int64_t ea) {
  return RB(c, ea) + RB(c, ea + 1) * 256 + RB(c, ea + 2) * 65536;
}

// get_bytes: n bytes from addr, skipping the low half of each bank.
static void GetBytes(Ctx *c, Buf *out, int64_t addr, int64_t n) {
  if (n <= 0)
    return;
  Reserve(c, out, (size_t)n);
  for (int64_t i = 0; i < n; i++) {
    out->p[out->n++] = RB(c, addr);
    addr += 1;
    if ((addr & 0x8000) == 0)
      addr += 0x8000;
  }
}

static void GetWords(Ctx *c, Buf *out, int64_t addr, int64_t n) {
  for (int64_t i = 0; i < n; i++) {
    Put16(c, out, Word(c, addr));
    addr += 2;
    if ((addr & 0x8000) == 0)
      addr += 0x8000;
  }
}

static void GetArr(Ctx *c, uint8_t *dst, int64_t addr, int n) {
  for (int i = 0; i < n; i++) {
    dst[i] = RB(c, addr);
    addr += 1;
    if ((addr & 0x8000) == 0)
      addr += 0x8000;
  }
}

static void ListAddRom(Ctx *c, List *l, int64_t ea, int64_t n) {
  size_t start = l->data->n;
  GetBytes(c, l->data, ea, n);
  ListEnd(c, l, start);
}

// util.decomp (LZ2) with return_length: the decompressed bytes go to out (may be NULL);
// returns (reader end - ea) & 0x7fff.
static int64_t Decomp(Ctx *c, int64_t ea, Buf *out) {
  int64_t r = ea;
  size_t len = 0;
  size_t base = out ? out->n : 0;
#define NEXT() (tmp = RB(c, r), r += 1, ((r & 0xffff) == 0 ? (r += 0x8000) : 0), tmp)
#define EMIT(v) do { \
    if (len >= kMaxDecompressed) Throw(c, "decompressed data too big at 0x%06llx", (long long)ea); \
    if (out) Put8(c, out, (v)); \
    len++; } while (0)
  unsigned tmp;
  for (;;) {
    unsigned b = NEXT();
    if (b == 0xff)
      return (r - ea) & 0x7fff;
    unsigned cmd, lx;
    if ((b & 0xe0) != 0xe0) {
      lx = b & 0x1f;
      cmd = b & 0xe0;
    } else {
      cmd = (b << 3) & 0xe0;
      lx = ((b & 3) << 8) | NEXT();
    }
    lx += 1;
    if (cmd == 0x00) {
      while (lx) {
        unsigned v = NEXT();
        EMIT(v);
        lx--;
      }
    } else if (cmd & 0x80) {
      unsigned offs = NEXT() << 8;
      offs |= NEXT();
      while (lx) {
        if (offs >= len)
          Throw(c, "bad copy in compressed data at 0x%06llx", (long long)ea);
        unsigned v = out ? out->p[base + offs] : 0;
        EMIT(v);
        offs++;
        lx--;
      }
    } else if ((cmd & 0x40) == 0) {
      unsigned v = NEXT();
      while (lx) {
        EMIT(v);
        lx--;
      }
    } else if ((cmd & 0x20) == 0) {
      unsigned b1 = NEXT(), b2 = NEXT();
      while (lx) {
        EMIT(b1);
        if (lx == 1)
          break;
        EMIT(b2);
        lx -= 2;
      }
    } else {
      unsigned v = NEXT();
      while (lx) {
        EMIT(v);
        v = (v + 1) & 0xff;
        lx--;
      }
    }
  }
#undef NEXT
#undef EMIT
}

// ---- Lunar Magic's LC_LZ3 (lenient mode) ----
// Lunar Magic can store the graphics (GFX files, GFX32/33, ExGFX) and the overworld's
// layer 1 and events in LC_LZ3 instead of SMW's LC_LZ2. It then replaces the decompressor's
// first read at $00:B8E3 (JSR $B983) with JSL <its LZ3 routine> : RTS. LZ3 has the same
// headers as LZ2 (cmd in bits 7-5, length-1 in bits 4-0; 111cccll llllllll: 10-bit length;
// $FF ends) but other commands: 0 literal, 1 byte fill, 2 word fill, 3 zero fill, 4 copy,
// 5 copy with each byte's bits reversed, 6 copy backwards. A copy's offset is one byte
// 1nnnnnnn (relative: n+1 bytes back) or two bytes 0hhhhhhh llllllll (absolute,
// big-endian).
//
// The game only decompresses LZ2 (DecompressTo), so each LZ3 file is decompressed here and
// written as an LZ2 stream that decompresses to the same bytes: literals, fills and forward
// copies map one to one (zero fill = byte fill of 0); bit-reversed and backward copies
// become literals. Nothing in the game code changes, and LZ2 is the faster of the two.

// Lunar Magic's hook at $00:B8E3, and in the routine it calls, the relative copy offset
// (AND #$007F : EOR #$FFFF), which only an LZ3 decompressor has. SA-1 hacks also hook
// $00:B8E3 (the SA-1 decompresses LZ2), so the hook alone isn't enough. Reads past the ROM
// are no match, never an error.
static int RomByteOr(Ctx *c, int64_t ea) {
  if (!(ea & 0x8000))
    return -1;
  int64_t i = ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff);
  return i < (int64_t)c->rom_size ? c->rom[i] : -1;
}

static bool RomUsesLz3(Ctx *c) {
  if (RomByteOr(c, 0xB8E3) != 0x22 || RomByteOr(c, 0xB8E7) != 0x60)
    return false;
  int lo = RomByteOr(c, 0xB8E4), hi = RomByteOr(c, 0xB8E5), bank = RomByteOr(c, 0xB8E6);
  if (lo < 0 || hi < 0 || bank < 0)
    return false;
  int64_t r = bank << 16 | hi << 8 | lo;
  static const uint8_t kRelativeOffset[] = {0x29, 0x7f, 0x00, 0x49, 0xff, 0xff};
  for (int i = 0; i < 0x200; i++) {
    int k = 0;
    while (k < (int)sizeof(kRelativeOffset) && RomByteOr(c, r + i + k) == kRelativeOffset[k])
      k++;
    if (k == (int)sizeof(kRelativeOffset))
      return true;
  }
  return false;
}

// One LZ2 command header (cmd 0x00 literal, 0x20 byte fill, 0x40 word fill, 0x80 copy).
static void Lz2Header(Ctx *c, Buf *b, unsigned cmd, unsigned n) {
  if (n <= 32) {
    Put8(c, b, cmd | (n - 1));
  } else {
    Put8(c, b, 0xe0 | cmd >> 3 | (n - 1) >> 8);
    Put8(c, b, (n - 1) & 0xff);
  }
}

// out->p[from, to) as LZ2 literals.
static void Lz2Literals(Ctx *c, Buf *lz2, const Buf *out, size_t from, size_t to) {
  while (from < to) {
    unsigned n = to - from > 1024 ? 1024 : (unsigned)(to - from);
    Lz2Header(c, lz2, 0x00, n);
    PutBytes(c, lz2, out->p + from, n);
    from += n;
  }
}

// Decompresses the LZ3 data at ea, appending to out (not NULL); writes the same bytes as
// an LZ2 stream to lz2 (may be NULL). Bad data throws, like Decomp; the output is capped
// at kMaxDecompressed.
static void Lz3Decomp(Ctx *c, int64_t ea, Buf *out, Buf *lz2) {
  int64_t r = ea;
  size_t base = out->n, lit = base;  // lit: start of the bytes not yet in lz2
#define NEXT() (tmp = RB(c, r), r += 1, ((r & 0xffff) == 0 ? (r += 0x8000) : 0), tmp)
#define LEN() (out->n - base)
  unsigned tmp;
  for (;;) {
    unsigned b = NEXT();
    if (b == 0xff)
      break;
    unsigned cmd, n;
    if ((b & 0xe0) != 0xe0) {
      cmd = b >> 5;
      n = b & 0x1f;
    } else {
      cmd = (b >> 2) & 7;
      n = ((b & 3) << 8) | NEXT();
      if (cmd == 7)
        Throw(c, "bad command in LZ3 data at 0x%06llx", (long long)ea);
    }
    n += 1;
    if (LEN() + n > kMaxDecompressed)
      Throw(c, "decompressed data too big at 0x%06llx", (long long)ea);
    Reserve(c, out, n);
    uint8_t *d = out->p + out->n;
    size_t pos = LEN();
    if (cmd == 0) {  // literal
      for (unsigned i = 0; i < n; i++)
        d[i] = NEXT();
      out->n += n;
      continue;  // stays in the pending literal run
    }
    unsigned lz2_cmd = 0, v1 = 0, v2 = 0;
    size_t offs = 0;
    if (cmd == 1 || cmd == 3) {  // byte fill, zero fill
      v1 = cmd == 1 ? NEXT() : 0;
      memset(d, v1, n);
      lz2_cmd = 0x20;
    } else if (cmd == 2) {  // word fill
      v1 = NEXT(), v2 = NEXT();
      for (unsigned i = 0; i < n; i++)
        d[i] = i & 1 ? v2 : v1;
      lz2_cmd = 0x40;
    } else {  // copies: 4 forward, 5 bit-reversed, 6 backward
      unsigned o = NEXT();
      if (o & 0x80) {
        if ((o & 0x7f) + 1 > pos)
          Throw(c, "bad copy in LZ3 data at 0x%06llx", (long long)ea);
        offs = pos - (o & 0x7f) - 1;
      } else {
        offs = o << 8 | NEXT();
        if (offs >= pos)
          Throw(c, "bad copy in LZ3 data at 0x%06llx", (long long)ea);
      }
      if (cmd == 6 && offs + 1 < n)
        Throw(c, "bad copy in LZ3 data at 0x%06llx", (long long)ea);
      const uint8_t *s = out->p + base;
      for (unsigned i = 0; i < n; i++) {
        if (cmd == 4) {
          d[i] = s[offs + i];  // may read what this copy wrote: byte by byte
        } else if (cmd == 5) {
          unsigned v = s[offs + i];
          v = (v & 0xf0) >> 4 | (v & 0x0f) << 4;
          v = (v & 0xcc) >> 2 | (v & 0x33) << 2;
          d[i] = (uint8_t)((v & 0xaa) >> 1 | (v & 0x55) << 1);
        } else {
          d[i] = s[offs - i];
        }
      }
      // LZ2 copies take a 16-bit offset.
      lz2_cmd = cmd == 4 && offs + n - 1 <= 0xffff ? 0x80 : 0;
    }
    out->n += n;
    if (!lz2 || lz2_cmd == 0)
      continue;  // a literal in LZ2
    Lz2Literals(c, lz2, out, lit, base + pos);
    lit = out->n;
    Lz2Header(c, lz2, lz2_cmd, n);
    if (lz2_cmd == 0x80)
      Put8(c, lz2, (unsigned)(offs >> 8)), Put8(c, lz2, offs & 0xff);
    else if (lz2_cmd == 0x20)
      Put8(c, lz2, v1);
    else
      Put8(c, lz2, v1), Put8(c, lz2, v2);
  }
  if (lz2) {
    Lz2Literals(c, lz2, out, lit, out->n);
    Put8(c, lz2, 0xff);
  }
#undef NEXT
#undef LEN
}

// get_comp_data: the compressed bytes themselves.
static void GetCompData(Ctx *c, Buf *out, int64_t ea) {
  ea ^= c->decomp_xor;  // lenient, OldDecompXor; 0 otherwise
  if (c->lz3) {  // as LZ2, see Lz3Decomp
    c->lz3_scratch->n = 0;
    Lz3Decomp(c, ea, c->lz3_scratch, out);
    return;
  }
  int64_t n = Decomp(c, ea, NULL);
  GetBytes(c, out, ea, n);
}

static void ListAddCompData(Ctx *c, List *l, int64_t ea) {
  size_t start = l->data->n;
  GetCompData(c, l->data, ea);
  ListEnd(c, l, start);
}

// ---- Lenient mode: guards ----
// LENIENT_TRY(c, kAcFeature_X) { ...the script's code... } LENIENT_FALLBACK(c) ...what a ROM
// without that feature gets... LENIENT_END: in the lenient mode an exception inside the
// guarded code drops the assets it added, restores the feature flags and runs the fallback.
// In the strict mode the guard does nothing (the exception goes on, as in the script).
typedef struct Guard {
  jmp_buf jb;
  jmp_buf *saved;
  int n_assets;
  uint32_t lm_flags;
  uint32_t feature;
} Guard;

static void Warn(Ctx *c, uint32_t feature, const char *fmt, ...) {
  c->info.fell_back |= feature;
  char msg[160];
  va_list va;
  va_start(va, fmt);
  vsnprintf(msg, sizeof(msg), fmt, va);
  va_end(va);
  char *w = c->info.warnings;
  size_t n = strlen(w), cap = sizeof(c->info.warnings);
  if (n + 3 < cap)
    snprintf(w + n, cap - n, "%s%s", n ? "; " : "", msg);
}

static void GuardEnter(Ctx *c, Guard *g, uint32_t feature) {
  g->saved = c->jb;
  g->n_assets = c->n_assets;
  g->lm_flags = c->lm_flags;
  g->feature = feature;
  if (c->lenient)
    c->jb = &g->jb;
}

static void GuardFailed(Ctx *c, Guard *g, const char *what) {
  c->jb = g->saved;
  c->n_assets = g->n_assets;
  c->lm_flags = g->lm_flags;
  Warn(c, g->feature, "%s: %s", what, c->err ? c->err : "");
}

static void LenientCheckLayout(Ctx *c, uint32_t feature);

#define LENIENT_TRY(c, feature) { Guard g_; GuardEnter(c, &g_, feature); if (!setjmp(g_.jb)) { \
    if (c->lenient) LenientCheckLayout(c, feature);
#define LENIENT_FALLBACK(c, what) c->jb = g_.saved; } else { GuardFailed(c, &g_, what);
#define LENIENT_END } }

// FastROM: Lunar Magic 3.40+ can move the game to banks $80-$FF; the same ROM byte.
static int64_t SlowBank(int64_t ea) {
  return (ea >= 0x800000 && ea < 0xfe0000) ? ea - 0x800000 : ea;
}

// util.decomp into out (kGfx32/33), or Lz3Decomp.
static void DecompGfx(Ctx *c, int64_t ea, Buf *out) {
  ea ^= c->decomp_xor;
  if (c->lz3)
    Lz3Decomp(c, ea, out, NULL);
  else
    Decomp(c, ea, out);
}

// ---- compile_resources.py: assets and packing ----

static void Add(Ctx *c, const char *name, Buf *data) {
  if (c->n_assets == kNumberOfAssets)
    Throw(c, "more assets than smw_assets.h has");
  c->names[c->n_assets] = name;
  c->assets[c->n_assets++] = data;
}

static void AddU8(Ctx *c, const char *name, int64_t addr, int64_t n) {
  Buf *b = NewBuf(c);
  GetBytes(c, b, addr, n);
  Add(c, name, b);
}

static void AddU16(Ctx *c, const char *name, int64_t addr, int64_t n) {
  Buf *b = NewBuf(c);
  GetWords(c, b, addr, n);
  Add(c, name, b);
}

static void AddEmpty(Ctx *c, const char *name) {
  Add(c, name, NewBuf(c));
}

static uint32_t Fnv(const uint8_t *p, size_t n) {
  uint32_t h = 2166136261u;
  while (n--)
    h = (h ^ *p++) * 16777619u;
  return h;
}

// pack_arrays: identical items stored once, the index size picked from the data size.
static void AddPacked(Ctx *c, const char *name, const List *l) {
  Buf *r = NewBuf(c);
  int n = ListLen(l);
  if (n == 0) {
    Add(c, name, r);
    return;
  }
  if (n > 4096)
    Throw(c, "%s: more than 4096 items", name);
  Buf *scratch = NewBuf(c);
  Reserve(c, scratch, (size_t)n * (sizeof(int64_t) + 2 * sizeof(int) + sizeof(uint32_t)));
  int64_t *ends = (int64_t *)scratch->p;
  int *fst = (int *)(ends + n), *uniq = fst + n;
  uint32_t *hash = (uint32_t *)(uniq + n);
  int u = 0;
  int64_t offs = 0;
  for (int i = 0; i < n; i++) {
    size_t li;
    const uint8_t *pi = ListItem(l, i, &li);
    uint32_t h = Fnv(pi, li);
    int k = -1;
    for (int j = 0; j < u && k < 0; j++) {
      size_t lj;
      const uint8_t *pj = ListItem(l, uniq[j], &lj);
      if (hash[j] == h && lj == li && !memcmp(pi, pj, li))
        k = j;
    }
    if (k < 0) {
      k = u;
      uniq[u] = i, hash[u] = h;
      offs += li;
      ends[u++] = offs;
    }
    fst[i] = k;
  }
  int n_offs = u - 1;  // del all_offs[-1]
  unsigned flags = n - 1;
  if (n_offs == 0 || ends[n_offs - 1] < 65536) {
    for (int i = 0; i < n_offs; i++)
      Put16(c, r, (unsigned)ends[i]);
    flags |= 0x8000;
  } else {
    for (int i = 0; i < n_offs; i++)
      Put32(c, r, (uint32_t)ends[i]);
  }
  for (int j = 0; j < u; j++) {
    size_t lj;
    const uint8_t *pj = ListItem(l, uniq[j], &lj);
    PutBytes(c, r, pj, lj);
  }
  if (u != n) {
    for (int i = 0; i < n; i++) {
      if (n_offs <= 255)
        Put8(c, r, fst[i]);
      else
        Put16(c, r, fst[i]);
    }
    Put16(c, r, n_offs);
    flags |= 0x4000;
  }
  Put16(c, r, flags);
  Add(c, name, r);
}

static int CmpRange(const void *x, const void *y) {
  const Range *a = x, *b = y;
  if (a->a != b->a)
    return a->a < b->a ? -1 : 1;
  return a->b < b->b ? -1 : a->b > b->b;
}

// pack_blob: the ranges sorted and merged, then their ROM bytes.
static void AddBlob(Ctx *c, const char *name, Range *rs, int n) {
  if (n)
    qsort(rs, n, sizeof(Range), CmpRange);
  int m = 0;
  for (int i = 0; i < n; i++) {
    if (m && rs[i].a <= rs[m - 1].b) {
      if (rs[i].b > rs[m - 1].b)
        rs[m - 1].b = rs[i].b;
    } else {
      rs[m++] = rs[i];
    }
  }
  Buf *r = NewBuf(c);
  PackH(c, r, m);
  int64_t off = 2 + (int64_t)m * 6;
  for (int i = 0; i < m; i++)
    Pack24(c, r, rs[i].a);
  for (int i = 0; i < m; i++) {
    Pack24(c, r, off);
    off += rs[i].b - rs[i].a;
  }
  for (int i = 0; i < m; i++)
    GetBytes(c, r, rs[i].a, rs[i].b - rs[i].a);
  Add(c, name, r);
}

static int64_t GetStripeLen(Ctx *c, int64_t ea) {
  int64_t org = ea;
  for (;;) {
    unsigned b = RB(c, ea);
    if (b & 0x80)
      return ea + 1 - org;
    RB(c, ea + 1);
    unsigned p2 = RB(c, ea + 2), p3 = RB(c, ea + 3);
    ea += 4;
    if (p2 & 0x40)
      ea += 2;
    else
      ea += ((p2 << 8 | p3) & 0x3fff) + 1;
  }
}

static int64_t RatsSize(Ctx *c, int64_t p) {
  if (p == 0)
    return 0;
  p -= 8;
  if ((p & 0x8000) == 0)
    p -= 0x8000;
  uint8_t tag[4];
  GetArr(c, tag, p, 4);
  if (memcmp(tag, "STAR", 4))
    Throw(c, "no RATS tag at 0x%llx", (long long)p);
  return Word(c, p + 4) + 1;
}

static void AddRatsU8(Ctx *c, const char *name, int64_t p) {
  int64_t n = RatsSize(c, p);
  AddU8(c, name, p, n);
}

// unpack_rle: only the length is used.
static int64_t RleLen(Ctx *c, int64_t ea) {
  int64_t org = ea;
  while (Word(c, ea) != 0xffff) {
    unsigned x = RB(c, ea++);
    if (x & 0x80) {
      RB(c, ea++);
    } else {
      for (unsigned i = 0; i < (x & 0x7f) + 1; i++)
        RB(c, ea++);
    }
  }
  return ea + 2 - org;
}

static int64_t RleOfSizeLen(Ctx *c, int64_t ea, int64_t size) {
  int64_t org = ea, n = 0;
  while (n < size) {
    unsigned x = RB(c, ea++);
    if (x & 0x80) {
      RB(c, ea++);
    } else {
      for (unsigned i = 0; i < (x & 0x7f) + 1; i++)
        RB(c, ea++);
    }
    n += (x & 0x7f) + 1;
  }
  return ea - org;
}

static int64_t CalcLevelLen(Ctx *c, int64_t ea) {
  int64_t org = ea;
  // lenient, Lunar Magic before 3.00: the objects' bytes as the hook at $05:8605 reads them
  bool x = (c->lm_old_lvxor[1] | c->lm_old_lvxor[2]) && ((ea >> 16) & 0xff) >= c->lm_old_lvxor[0];
  ea += 5;
  for (;;) {
    unsigned b0 = RB(c, ea++);
    if (b0 == 0xff)
      break;
    unsigned b1 = RB(c, ea++);
    unsigned b2 = RB(c, ea++);
    if (x)
      b0 ^= c->lm_old_lvxor[1], b1 ^= c->lm_old_lvxor[2];
    unsigned obj_id = (b1 >> 4) | ((b0 & 0x60) >> 1);
    if (obj_id == 0 && b2 == 0)
      ea += 1;
    else if (obj_id == 0 && b2 == 2 && c->lm_extobj2)
      ea += 2;
    else if ((obj_id == 0x27 && c->lm_obj27) || (obj_id == 0x29 && c->lm_obj29)) {
      unsigned t = RB(c, ea);  // as lm.c's LmStdObj27/29 read them
      ea += 2;
      if (t & 0x80) {
        ea++;
        if (t & 0x40) {
          ea++;
          if (b2 & 0x80)
            ea++;
        }
      }
    }
    else if (obj_id == 0x2D && c->obj2d)
      ea += 2;
    else if (obj_id == 0x22 || obj_id == 0x23)
      ea += 1;
    else if (obj_id == 0x27)
      ea += 2;
  }
  return ea - org;
}

// The script's try/except around one level: false if it raised (the level is left out).
static bool TryLevel(Ctx *c, List *l, int64_t addr, int i, int bank) {
  jmp_buf jb;
  jmp_buf *saved = c->jb;
  if (setjmp(jb)) {
    c->jb = saved;
    c->walk = false;
    return false;
  }
  c->jb = &jb;
  int64_t ea = bank < 0 ? Get24(c, addr + i * 3) : (Word(c, addr + i * 2) | (int64_t)bank << 16);
  c->walk = c->lenient;
  int64_t ln = CalcLevelLen(c, ea);
  c->walk = false;
  ListAddRom(c, l, ea, ln);
  c->jb = saved;
  return true;
}

// ---- Lenient mode: levels that fail to decode ----
static int64_t SpriteDataLen(Ctx *c, int64_t ea);

// An empty level in place of one that fails to decode: its 5 header bytes when they can be
// read (zeros otherwise), then the end mark.
static void LenientEmptyLevel(Ctx *c, List *l, int64_t ea) {
  size_t start = l->data->n;
  for (int k = 0; k < 5; k++) {
    int64_t a = ea + k;
    int64_t i = ((a >> 16) & 0x7f) * 0x8000 + (a & 0x7fff);
    Put8(c, l->data, (a & 0x8000) && i < (int64_t)c->rom_size ? c->rom[i] : 0);
  }
  Put8(c, l->data, 0xff);
  ListEnd(c, l, start);
}

// The lenient AddPackedLevelBg's one entry: false (and nothing added) if it raised (a level
// whose layer 2 can't be read, or a hack that put code where the table was, like ~omh~'s
// credits).
static bool TryLevelBg(Ctx *c, List *l, int64_t ea, unsigned fl) {
  jmp_buf jb;
  jmp_buf *saved = c->jb;
  size_t data_n = l->data->n, spans_n = l->spans->n;
  if (setjmp(jb)) {
    c->jb = saved;
    c->walk = false;
    l->data->n = data_n, l->spans->n = spans_n;
    return false;
  }
  c->jb = &jb;
  c->walk = true;
  int64_t ln = (fl & 2) ? RleLen(c, ea) : CalcLevelLen(c, ea);
  c->walk = false;
  ListAddRom(c, l, ea, ln);
  c->jb = saved;
  return true;
}

// The lenient add_sprites' one level: the length of its sprite list, -1 if it raised.
static int64_t TrySpriteDataLen(Ctx *c, int64_t ea) {
  jmp_buf jb;
  jmp_buf *saved = c->jb;
  if (setjmp(jb)) {
    c->jb = saved;
    c->walk = false;
    return -1;
  }
  c->jb = &jb;
  c->walk = true;
  int64_t n = SpriteDataLen(c, ea);
  c->walk = false;
  c->jb = saved;
  return n;
}

static void AddPackedLevels(Ctx *c, const char *name, int64_t addr, int num, int bank) {
  List l = NewList(c);
  for (int i = 0; i < num; i++) {
    size_t data_n = l.data->n, spans_n = l.spans->n;
    if (!TryLevel(c, &l, addr, i, bank)) {
      l.data->n = data_n, l.spans->n = spans_n;
      c->info.skipped_levels++;
      if (c->lenient) {
        Warn(c, kAcFeature_Levels, "%s %x: %s", name, i, c->err);
        LenientEmptyLevel(c, &l, bank < 0 ? Get24(c, addr + i * 3) : (Word(c, addr + i * 2) | (int64_t)bank << 16));
      }
    }
  }
  AddPacked(c, name, &l);
}

enum { kBgNone, kBgChoc, kBgEnd };

static void AddPackedLevelBg(Ctx *c, const char *name, const char *name_isbg, int64_t addr,
                             int num, int mode) {
  List l = NewList(c);
  Buf *fls = NewBuf(c);
  for (int i = 0; i < num; i++) {
    int64_t ea;
    if (mode == kBgNone)
      ea = Get24(c, addr + i * 3);
    else if (mode == kBgChoc)
      ea = Word(c, addr + i * 2) | 0xff0000;
    else
      ea = Word(c, addr + i * 2) | (i != 12 ? 0xff0000 : 0xc0000);
    unsigned fl = (num == 0x200 && c->lm) ? RB(c, 0xEF310 + i) : 0;
    if (c->bg_7f && (ea & 0xff0000) == 0x7f0000)
      ea |= 0xff0000;
    if (c->bg_7f && (fl & 8))
      fl |= 2;  // lm.c and the game test bit 1 only
    if ((ea & 0xff0000) == 0xff0000) {
      ea = (ea & 0xffff) | 0xc0000;
      fl = ((ea & 0xffff) >= 0xE8FE) << 4 | 2;
    }
    if (c->lenient && !TryLevelBg(c, &l, ea, fl)) {
      Warn(c, kAcFeature_Levels, "%s %x: %s", name, i, c->err);
      Put8(c, fls, 2);  // an empty background (RLE: just the end mark)
      PutBytes(c, l.data, (const uint8_t *)"\xff\xff", 2);
      ListEnd(c, &l, l.data->n - 2);
      c->info.skipped_backgrounds++;
      continue;
    }
    Put8(c, fls, fl);
    if (c->lenient)
      continue;  // added by TryLevelBg
    int64_t ln = (fl & 2) ? RleLen(c, ea) : CalcLevelLen(c, ea);
    ListAddRom(c, &l, ea, ln);
  }
  AddPacked(c, name, &l);
  Add(c, name_isbg, fls);
}

static int64_t SpriteDataLen(Ctx *c, int64_t ea) {
  int64_t org = ea;
  ea += 1;
  while (RB(c, ea) != 0xff)
    ea += 3;
  return ea + 1 - org;
}

static int64_t PtrAt(Ctx *c, int64_t addr, int64_t bank_addr) {
  return bank_addr < 0 ? Get24(c, addr) : (Word(c, addr) | (int64_t)RB(c, bank_addr) << 16);
}

// do_u16 / do_u8: a table Lunar Magic may have moved (then its size is in a RATS tag).
static bool DoU16Script(Ctx *c, const char *name, int64_t addr, int64_t org_addr, int64_t org_size,
                        int64_t bank_addr) {
  int64_t p = PtrAt(c, addr, bank_addr);
  int64_t sz = p != org_addr ? RatsSize(c, p) / 2 : org_size;
  AddU16(c, name, p, sz);
  if (!(p == org_addr || c->lm))
    Throw(c, "%s: moved, but no Lunar Magic", name);
  return p != org_addr;
}

static bool DoU8Script(Ctx *c, const char *name, int64_t addr, int64_t org_addr, int64_t org_size,
                       int64_t bank_addr) {
  int64_t p = PtrAt(c, addr, bank_addr);
  int64_t sz = p != org_addr ? RatsSize(c, p) : org_size;
  AddU8(c, name, p, sz);
  if (!(p == org_addr || c->lm))
    Throw(c, "%s: moved, but no Lunar Magic", name);
  return p != org_addr;
}

// The lenient do_u16 / do_u8: a FastROM pointer to the game's table is the game's table; a
// moved table that can't be read: the game's table (at org_addr, where the hack still has it).
static bool DoTable(Ctx *c, bool u16, const char *name, int64_t addr, int64_t org_addr,
                    int64_t org_size, int64_t bank_addr) {
  if (!c->lenient)
    return (u16 ? DoU16Script : DoU8Script)(c, name, addr, org_addr, org_size, bank_addr);
  volatile bool moved = false;
  LENIENT_TRY(c, kAcFeature_EventTiles)
    if (SlowBank(PtrAt(c, addr, bank_addr)) == org_addr)
      (u16 ? AddU16 : AddU8)(c, name, org_addr, org_size);
    else
      moved = (u16 ? DoU16Script : DoU8Script)(c, name, addr, org_addr, org_size, bank_addr);
  LENIENT_FALLBACK(c, name)
    (u16 ? AddU16 : AddU8)(c, name, org_addr, org_size);
  LENIENT_END
  return moved;
}

static bool DoU16(Ctx *c, const char *name, int64_t addr, int64_t org_addr, int64_t org_size,
                  int64_t bank_addr) {
  return DoTable(c, true, name, addr, org_addr, org_size, bank_addr);
}

static bool DoU8(Ctx *c, const char *name, int64_t addr, int64_t org_addr, int64_t org_size,
                 int64_t bank_addr) {
  return DoTable(c, false, name, addr, org_addr, org_size, bank_addr);
}

enum {
  kLmFeature_LmEnabled = 1 << 0,
  kLmFeature_Exanim = 1 << 1,
  kLmFeature_SkipOverworldDecompress = 1 << 2,
  kLmFeature_OverworldTiles4bpp = 1 << 3,
  kLmFeature_Copy512colors = 1 << 4,
  kLmFeature_WeirdPalette = 1 << 5,
  kLmFeature_SkipLoadPaletteHook = 1 << 6,
  kLmFeature_GfxUpload = 1 << 7,
  kLmFeature_LoadLevel = 1 << 8,
  kLmFeature_4bppgfx = 1 << 9,
  kLmFeature_CustomTitleScreenDemo = 1 << 10,
  kLmFeature_CustomDisplayMessage = 1 << 11,
  kLmFeature_DontSetYposForIntroMarch = 1 << 12,
  kLmFeature_OwPalette = 1 << 13,
  kLmFeature_LevelNamesPatch = 1 << 14,
  kLmFeature_DestroyTileAnims = 1 << 15,
  kLmFeature_EventStuff = 1 << 16,
  kLmFeature_MusicRegTweak = 1 << 17,
  kLmFeature_TideWaterTweak = 1 << 18,
  kLmFeature_EnemyCollTweak = 1 << 19,
  kLmFeature_Ow4bppGfx = 1 << 20,
  kLmFeature_DontResetOwPlayersMap = 1 << 21,
  kLmFeature_NonStdGfxAA8D = 1 << 22,
  kLmFeature_TimerTweaks = 1 << 23,
  kLmFeature_NoDefaultSavePrompts = 1 << 24,
};
enum { kHack_Walljump = 1 << 0 };

static bool BytesAre(Ctx *c, int64_t addr, const char *want, int n) {
  uint8_t b[32];
  GetArr(c, b, addr, n);
  if (c->lenient && n == 4 && (b[0] == 0x22 || b[0] == 0x5c) && b[3] >= 0x80 && b[3] < 0xfe)
    b[3] -= 0x80;  // JSL / JML to a FastROM bank: the same routine
  return !memcmp(b, want, n);
}

// The checks the script makes when it is imported.
static void CheckLunarMagic(Ctx *c) {
  c->lm = BytesAre(c, 0xFF0A0, "Lunar", 5);
  if (!c->lm)
    return;
  static const char kVersion[] = "Lunar Magic Version 3.33";
  uint8_t s[24];
  GetArr(c, s, 0xFF0A0, 24);
  if (s[20] >= '0' && s[20] <= '9' && s[21] == '.' && s[22] >= '0' && s[22] <= '9' &&
      s[23] >= '0' && s[23] <= '9' && !memcmp(s, kVersion, 20))
    c->info.lm_version = (s[20] - '0') * 100 + (s[22] - '0') * 10 + (s[23] - '0');
  // Lenient: Lunar Magic 1.x/2.x keep some data in other formats or places; those parts are
  // read by assets_compile_lmold.h and written in 3.33's form.
  if (c->lenient && c->info.lm_version && c->info.lm_version < 300)
    c->lm_old = true;
  if (memcmp(s, kVersion, 24)) {
    char v[25];
    for (int i = 0; i < 24; i++)
      v[i] = s[i] >= 0x20 && s[i] < 0x7f ? s[i] : '?';
    v[24] = 0;
    if (!c->lenient)
      Throw(c, "Lunar Magic version: 3.33 needed, found \"%s\"", v);
  }
  if (!c->lm_old && RB(c, 0x6F540) != 0xc9)  // lm_old: OldMap16 tells the formats apart
    Throw(c, "the map16 format is wrong (save the hack in Lunar Magic 3.33)");
}

// The lenient ExGfx's one file: false (and nothing added) if it raised.
static bool TryCompData(Ctx *c, List *l, int64_t ea) {
  jmp_buf jb;
  jmp_buf *saved = c->jb;
  size_t data_n = l->data->n, spans_n = l->spans->n;
  if (setjmp(jb)) {
    c->jb = saved;
    l->data->n = data_n, l->spans->n = spans_n;
    return false;
  }
  c->jb = &jb;
  ListAddCompData(c, l, ea);
  c->jb = saved;
  return true;
}

// Lenient: a stripe image that can't be read (a hack's code or data over the game's, e.g. its
// credits' images at $0C:B636 and $0D:F300) is an empty one (the end mark $FF).
static void LenientStripe(Ctx *c, List *l, int64_t p, const char *what, int i) {
  jmp_buf jb;
  jmp_buf *saved = c->jb;
  volatile int64_t n = -1;
  if (!setjmp(jb)) {
    c->jb = &jb;
    n = GetStripeLen(c, p);
  }
  c->jb = saved;
  if (n >= 0) {
    ListAddRom(c, l, p, n);
    return;
  }
  Warn(c, kAcFeature_Stripes, "%s %x: %s", what, i, c->err);
  size_t start = l->data->n;
  Put8(c, l->data, 0xff);
  ListEnd(c, l, start);
}

static void ExGfx(Ctx *c, const char *name, int64_t addr, int size) {
  List l = NewList(c);
  if (c->lm && addr != 0xffffff) {
    int last = 0;  // items up to the last non-empty one (the script pops empty ones)
    for (int i = 0; i < size; i++) {
      int64_t p = Get24(c, addr + i * 3);
      int64_t q = p ^ c->decomp_xor;  // lenient: OldDecompXor (XOR'ed 0 / 0xFFFFFF: no file)
      if (p != 0 && p != 0xffffff && q != 0 && q != 0xffffff) {
        if (!c->lenient) {
          ListAddCompData(c, &l, p);
        } else if (!TryCompData(c, &l, p)) {  // TryCompData adds the item itself
          Warn(c, kAcFeature_ExGfx, "%s %x: %s", name, i, c->err);
          ListAddEmpty(c, &l);
          continue;
        }
        size_t len;
        ListItem(&l, i, &len);
        if (len)
          last = i + 1;
      } else {
        ListAddEmpty(c, &l);
      }
    }
    l.spans->n = last * 8;
  }
  AddPacked(c, name, &l);
}

static int64_t OneExanimEnd(Ctx *c, int64_t p) {
  unsigned tp = RB(c, p);
  unsigned trigger = RB(c, p + 1);
  // lenient: also 3.33's palette types 0x14-0x17 (the same layout) and 0x18-0x1B (no
  // frames; lm_old.c plays them)
  if (tp >= 1 && (tp <= 0x13 || (c->lenient && tp <= 0x17))) {
    unsigned limit = RB(c, p + 2);
    p += 5;
    p += (int64_t)(limit + 1) * 2 * (trigger == 0 ? 1 : 2);
    return p;
  }
  if (tp >= 0x18 && tp <= 0x1b && c->lenient)
    return p + 5;
  if (tp == 0 && c->lenient)  // an unused slot (Lunar Magic 3.4x+ keeps them): lm.c reads 2 bytes
    return p + 2;
  Throw(c, "exanim type %x not supported", tp);
}

static int64_t ExanimSize(Ctx *c, int64_t p) {
  int64_t org = p;
  // lenient: the count is the first byte (the second picks the alternate graphics, $03:BCC0;
  // the script reads a word), and an offset 0 is an empty slot (lm.c skips it)
  int num = c->lenient ? RB(c, p) : Word(c, p);
  int trig = Word(c, p + 6);
  p += 8;
  for (int i = 0; i < 16; i++)
    if (trig & (1 << i))
      p += c->lenient ? 1 : 2;  // a byte per manual trigger (lm.c, 3.33's code); the script: 2
  int64_t max_p = p;
  for (int i = 0; i < num; i++) {
    int pd = Word(c, p + i * 2);
    if (!pd && c->lenient)
      continue;
    int64_t e = OneExanimEnd(c, p + pd);
    if (e > max_p)
      max_p = e;
  }
  return max_p - org;
}

// The script reads some pointers from fixed offsets inside Lunar Magic's routines. Lunar
// Magic 2.53-3.63 keep every one of them in the same place, so the
// lenient pass checks the instruction in front of each pointer: a version that moved them
// makes that feature fall back instead of reading something else.
static void Expect(Ctx *c, int64_t addr, unsigned opcode) {
  if (RB(c, addr) != opcode)
    Throw(c, "unknown Lunar Magic code at 0x%06llx", (long long)addr);
}

static bool OldExanim16Code(Ctx *c, int64_t hook);  // assets_compile_lmold.h

static void LenientCheckLayout(Ctx *c, uint32_t feature) {
  switch (feature) {
  case kAcFeature_LoadLevel:
    if (RB(c, 0x5D9A1) == 0x22) {
      Expect(c, Get24(c, 0x5D9A2) + 0x5B, 0xbf);  // LDA long,x: level heights (kLm10B8BC)
      static const int kLdas[] = {0x5DC80, 0x5DC85, 0x5DC8A, 0xDE190, 0xDE197, 0xDE19E, 0x6F623};
      for (int i = 0; i < 7; i++)
        Expect(c, kLdas[i], 0xbf);
    }
    break;
  case kAcFeature_ExAnim:
    if (c->lm && RB(c, 0x583AD) == 0x22 && !(c->lm_old && OldExanim16Code(c, Get24(c, 0x583AE))))
      Expect(c, Get24(c, 0x583AE) + 0xE9, 0xbf);
    break;
  case kAcFeature_OwPalette:
    if (RB(c, 0xAD32) == 0x22) {
      int64_t h = Get24(c, 0xAD33);
      Expect(c, h + 0x11, 0x69), Expect(c, h + 0x1C, 0x54);  // ADC #addr, MVN banks
    }
    break;
  case kAcFeature_Message:
    if (RB(c, 0x5B1A3) == 0x22)
      Expect(c, 0x3BC0A, 0xbf);
    break;
  case kAcFeature_TitleDemo:
    if (RB(c, 0x9c6f) == 0x22)
      Expect(c, Get24(c, 0x9c70) + 0x22, 0xbf);
    break;
  case kAcFeature_LevelNames:
    if (RB(c, 0x48E81) == 0x22)
      Expect(c, 0x3BB56, 0xbf);
    break;
  case kAcFeature_LvlInfo:
    if (c->lm && RB(c, 0xA140) == 0x22)
      Expect(c, 0xFF7FE, 0xbf), Expect(c, 0xFFAB8, 0x69), Expect(c, 0xFFAC1, 0xa9);
    break;
  case kAcFeature_EventStuff:
    if (RB(c, 0x4E9F7) == 0x22) {
      int64_t h = Get24(c, 0x4E9F8);
      Expect(c, h + 0x0C, 0xbf), Expect(c, h + 0x21, 0xbf);
      Expect(c, h + 0x27, 0xbf), Expect(c, h + 0x33, 0xbf);
    }
    break;
  case kAcFeature_StarPipe:
    if (RB(c, 0x48509) == 0x22) {
      int64_t h = Get24(c, 0x4850A);
      if (c->lm_old && RB(c, h + 0x11) == 0xca)
        break;  // 2.21-2.40's form (8-bit LDX), OldStarPipeWarp checks it
      Expect(c, h + 0x0F, 0xa2), Expect(c, h + 0x16, 0xbf), Expect(c, h + 0x26, 0xbf);
      if (RB(c, 0x48566) == 0x22) {
        h = Get24(c, 0x48567);
        Expect(c, h + 0x0B, 0xbf), Expect(c, h + 0x1D, 0xbf);
      }
    }
    break;
  case kAcFeature_ExGfx:
    if (c->lm && Get24(c, 0xFF937) != 0xffffff)
      Expect(c, 0xFF936, 0xbf);  // Super ExGFX table
    break;
  }
}

// Lenient mode: kLmModifyMap16Ids ("acts like" of each Map16 tile) for every page Lunar
// Magic has, not only the script's 4096 entries (pages 0x00-0x0F; tiles of pages 0x10+
// would act as nothing). Lunar Magic's lookup at $06:F61E: X = tile * 2;
// LDA <table 1>,x for tiles 0x0000-0x3FFF (the 32 KB from $xx:8000); since 3.3x, BMI to
// LDA <table 2>,x for 0x4000-0x7FFF ($06:F63A; X >= $8000, so its table starts at
// operand + $8000; $FF8000 there: none). Starts with the script's 4096 words, so the first
// 8 KB are the strict file's; a part that can't be read is left off (lm.c treats a tile past
// the end like the hack's first 4096 would: as nothing). Signature as AddU16.
static void AddActAsTable(Ctx *c, const char *name, int64_t p, int64_t n) {
  Buf *b = NewBuf(c);
  GetWords(c, b, p, n);  // as the script; throws as it does
  if (RB(c, 0x6F623) == 0xbf && (p & 0xffff) == 0x8000) {
    jmp_buf jb;
    jmp_buf *saved = c->jb;
    volatile size_t keep = b->n;
    if (!setjmp(jb)) {
      c->jb = &jb;
      GetWords(c, b, p + n * 2, 0x4000 - n);
      keep = b->n;
      int64_t q = Get24(c, 0x6F63A);
      if (RB(c, 0x6F621) == 0x30 && RB(c, 0x6F639) == 0xbf && (q & 0xffff) == 0 &&
          q + 0x8000 < 0x1000000)
        GetWords(c, b, q + 0x8000, 0x4000);
      keep = b->n;
    }
    c->jb = saved;
    b->n = keep;
  }
  Add(c, name, b);
}

// What the lenient pass needs to know about the hack before reading it.
static void LenientSetup(Ctx *c) {
  uint8_t b[3];
  c->info.fast_rom = (c->rom_size > 0x7fd5 && (c->rom[0x7fd5] & 0x10));
  if (c->rom_size > 0x7fd5 && c->rom[0x7fd5] == 0x23)
    Throw(c, "SA-1 ROM (not supported)");
  GetArr(c, b, 0xEF510, 3);
  c->bg_7f = c->lm && !memcmp(b, "\x38\xe9\x7f", 3);  // SEC : SBC #$7F (3.33: CMP #$FF)
}

// Lenient mode: a level's animations the port can't play (an exanim type it doesn't
// know) are left out instead of refusing the ROM.
static bool TryExanimSize(Ctx *c, int64_t p, int64_t *size) {
  jmp_buf jb;
  jmp_buf *saved = c->jb;
  if (setjmp(jb)) {
    c->jb = saved;
    return false;
  }
  c->jb = &jb;
  *size = ExanimSize(c, p);
  c->jb = saved;
  return true;
}

// The overworld's layer 1 Map16 (the lenient mode only). The game reads it at $05:D000 (772
// words, tiles 0-0xC0); Lunar Magic 3.40+ hacks may move it into a block of its own (RATS tag,
// up to 0x1000 bytes: 512 tiles), then the code that points at it changes:
//   $04:DC3A LDA #$D000 (the $0FBE pointer table, 8 bytes a tile) and
//   $04:DCBB LDX #$D000 : STX $65 : $04:DCC0 LDA #$05 : STA $67 (the submap switch)
// get the new address (seen: allday $16:EC85, smuch1 $40:821F, magdragons $17:A9A0, uncharted
// $90:9ECB). Returns its address and size in bytes, or -1 when it's where the game has it.
static int64_t LmNewerOwMap16(Ctx *c, int64_t *size) {
  if (RomByteOr(c, 0x4DC3A) != 0xa9 || RomByteOr(c, 0x4DCBB) != 0xa2 || RomByteOr(c, 0x4DCC0) != 0xa9)
    return -1;
  int lo = RomByteOr(c, 0x4DC3B), hi = RomByteOr(c, 0x4DC3C), bank = RomByteOr(c, 0x4DCC1);
  if (lo < 0 || hi < 0 || bank < 0 || RomByteOr(c, 0x4DCBC) != lo || RomByteOr(c, 0x4DCBD) != hi)
    return -1;
  int64_t ea = (int64_t)bank << 16 | hi << 8 | lo;
  if ((ea & 0x7fffff) == 0x5d000 || !(ea & 0x8000))
    return -1;
  static const uint8_t kStar[4] = {'S', 'T', 'A', 'R'};
  for (int i = 0; i < 4; i++)
    if (RomByteOr(c, ea - 8 + i) != kStar[i])
      return -1;
  int64_t n = (RomByteOr(c, ea - 4) | RomByteOr(c, ea - 3) << 8) + 1;
  if (n > 0x1000)
    n = 0x1000;
  n &= ~1;
  if (n < 772 * 2 || RomByteOr(c, ea + n - 1) < 0 || ((ea + n - 1) & 0xffff) < (ea & 0xffff))
    return -1;  // too small, past the ROM's end or over a bank end: the game's
  *size = n;
  return ea;
}

// Lunar Magic's intro-level hook (the lenient mode only): $01:E763 JSLs to (3.33, 3.40+)
//   LDA $0109 : BEQ + : LDA $009EF0 : STA $1F11 : STA $1FB8 [: JSL $009BC9] : + RTL
// when the intro level's message ends: Mario's and Luigi's submap from $00:9EF0 (Lunar
// Magic's "submap after the intro"; the game always puts them on 1, Yoshi's Island), and in
// hacks that turn it on (3.40+, also smb3levels' 3.33), the game is saved there (JSL $009BC9;
// RTL in its place when off). Returns bits 0-7 the submap, 8 save, 31 set (chunk "LMOW"); 0
// when the hook does what the game does (submap 1, no save).
// Lunar Magic 3.0x (as 1.62-2.53, assets_compile_lmold.h OldIntroFlags) has `JSL $03BCA0 :
// NOP : NOP` at $01:E762 instead: `LDA $009EF0 : STA $1F11 : STA $1FB8 : RTL` every time the
// message sprite ends (no $0109 check): bit 10 too, also for submap 1, since lm.c's default
// for 3.x hacks is 3.3x's (only in the intro level). Old hacks: OldIntroFlags.
static uint32_t LmNewerIntroHook(Ctx *c) {
  if (!c->lm_old && RomByteOr(c, 0x1E762) == 0x22 && RomByteOr(c, 0x1E766) == 0xea &&
      RomByteOr(c, 0x1E767) == 0xea) {
    int64_t t = RomByteOr(c, 0x1E763) | RomByteOr(c, 0x1E764) << 8 | (int64_t)RomByteOr(c, 0x1E765) << 16;
    static const int kPat30[] = {0xaf, -1, -1, -1, 0x8d, 0x11, 0x1f, 0x8d, 0xb8, 0x1f, 0x6b};
    for (int i = 0; i < (int)(sizeof(kPat30) / sizeof(kPat30[0])); i++)
      if (RomByteOr(c, t + i) < 0 || (kPat30[i] >= 0 && RomByteOr(c, t + i) != kPat30[i]))
        return 0;
    int64_t src = RomByteOr(c, t + 1) | RomByteOr(c, t + 2) << 8 | (int64_t)RomByteOr(c, t + 3) << 16;
    int submap = RomByteOr(c, src);
    return submap < 0 ? 0 : 1u << 31 | 1u << 10 | (uint32_t)submap;
  }
  if (RomByteOr(c, 0x1E763) != 0x22)
    return 0;
  int64_t t = RomByteOr(c, 0x1E764) | RomByteOr(c, 0x1E765) << 8 | (int64_t)RomByteOr(c, 0x1E766) << 16;
  static const int kPat[] = {0xad, 0x09, 0x01, 0xf0, -1, 0xaf, -1, -1, -1,
                             0x8d, 0x11, 0x1f, 0x8d, 0xb8, 0x1f};
  for (int i = 0; i < (int)(sizeof(kPat) / sizeof(kPat[0])); i++)
    if (RomByteOr(c, t + i) < 0 || (kPat[i] >= 0 && RomByteOr(c, t + i) != kPat[i]))
      return 0;
  int64_t src = RomByteOr(c, t + 6) | RomByteOr(c, t + 7) << 8 | (int64_t)RomByteOr(c, t + 8) << 16;
  int submap = RomByteOr(c, src);
  int64_t e = t + 15;
  bool save = RomByteOr(c, e) == 0x22 && RomByteOr(c, e + 1) == 0xc9 && RomByteOr(c, e + 2) == 0x9b &&
              (RomByteOr(c, e + 3) & 0x7f) == 0 && RomByteOr(c, e + 4) == 0x6b;
  if (submap < 0 || (!save && RomByteOr(c, e) != 0x6b) || (submap == 1 && !save))
    return 0;
  return 1u << 31 | (save ? 1u << 8 : 0) | (uint32_t)submap;
}

// Lunar Magic 3.40+ (all the tested 3.40-3.63 hacks, no 3.33 one): the throw block's (sprite
// 0x53) init pointer at $01:8223 is the key's init ($01:8435: LDA #$09 : STA $14C8,x, so it
// is carryable from the start) instead of the game's RTS ($01:85C2). Nonzero then (chunk
// "LMOW").
static uint32_t LmNewerSpriteInits(Ctx *c) {
  return RomByteOr(c, 0x18223) == 0x35 && RomByteOr(c, 0x18224) == 0x84 ? 1u << 9 : 0;
}

// Lunar Magic's routine at $0F:F9E0 (lm.c LmFunc_UpdateBG12NBA), called after the graphics
// upload (UploadGraphicsFiles' hook $0F:F780; 2.3x-3.63, not in 1.x):
//   LDA $0100 : CMP #$12 : BEQ + : CMP #$0C : BEQ ++ : CMP #$04 : BEQ + : RTS
//   ++ BEQ/BNE + : LDA #$77 : STA $210B
//   + RTS/CLC
//   LDA $7FC009 : ... (the layer 3 slots, up to $0F:FA7E RTS)
// Two options in it, bits of chunk "LMOW" (nonzero when on):
// - bit 4, `BNE` at $0F:F9F0 (never taken there; `BEQ` when off, as in upstream's 3.33 hacks):
//   on the overworld load (game mode 0x0C) BG1/BG2 tiles start at VRAM $7000 (BG12NBA 0x77),
//   so the overworld's tile numbers 0x000-0x0FF are the sprite graphics at $7000 and
//   0x100-0x3FF the BG graphics at $0000-$2FFF (14059 NSMW1, 14495 JUMP, 19720 JUMP½, 21541
//   NSMW2, 30718 SMWCP2, uncharted, omh).
// - bit 5, `CLC` at $0F:F9F7 instead of `RTS`: then on every graphics upload the 4 layer 3
//   slots (LG1-LG4, 0x800 bytes each) are decompressed and uploaded to VRAM $4000/$4400/
//   $4800/$4C00: the level's own (words 15-12 of its graphics info, when bit 14 of word 0 is
//   set and $7FC009 is 0x41/0x42), else the game's files 0x28-0x2B (table at $0F:FA87); file
//   0x7F leaves its slot as it is. Title logos and overworld/level layer 3 graphics (17289
//   Grand Poo World, Super Dram World 1/2, Invictus, Baby Kaizo, ...).
static const uint8_t kLmF9e0[] = {0xad, 0x00, 0x01, 0xc9, 0x12, 0xf0, 0x10, 0xc9, 0x0c, 0xf0, 0x05,
                                  0xc9, 0x04, 0xf0, 0x08, 0x60, 0xf0, 0x05, 0xa9, 0x77, 0x8d, 0x0b,
                                  0x21};
static bool LmF9e0Routine(Ctx *c, uint8_t *branch) {  // the routine, either branch
  uint8_t b[sizeof(kLmF9e0)];
  GetArr(c, b, 0xFF9E0, sizeof(b));
  *branch = b[16];
  return !memcmp(b, kLmF9e0, 16) && !memcmp(b + 17, kLmF9e0 + 17, sizeof(b) - 17);
}
static uint32_t LmNewerOwBg12nba(Ctx *c) {
  uint8_t br;
  return LmF9e0Routine(c, &br) && br == 0xd0 ? 1u << 11 : 0;
}
// Lunar Magic's hook at $00:A153 (game mode 0x0C, the game's `LDA #$06 : STA $12` before
// `JSR $85D2`, the overworld border's stripe image): `JSL` to
//   LDA $7FC01A : BMI + : LDA #$06 : STA $12 : RTL : + REP #$21 : PLA : ADC #$0003 : PHA :
//   SEP #$20 : RTL
// skips the border when the overworld's layer 3 tilemap came from ExGFX ($7FC01A bit 7, lm.c
// lm_var1a): NSMW1's "LIVES:" bar, SMWCP2's and NSMW2's borders. Written only by some hacks
// (35 of the surveyed, none of 1.x; enhanced, allday, bulgarian keep the game's code).
// Nonzero then (chunk "LMOW" bit 6).
static uint32_t LmNewerOwBorderHook(Ctx *c) {
  static const uint8_t kCode[] = {0xaf, 0x1a, 0xc0, 0x7f, 0x30, 0x05, 0xa9, 0x06, 0x85, 0x12, 0x6b,
                                  0xc2, 0x21, 0x68, 0x69, 0x03, 0x00, 0x48, 0xe2, 0x20, 0x6b};
  if (RomByteOr(c, 0xA153) != 0x22)
    return 0;
  int64_t t = RomByteOr(c, 0xA154) | RomByteOr(c, 0xA155) << 8 | (int64_t)RomByteOr(c, 0xA156) << 16;
  for (int i = 0; i < (int)sizeof(kCode); i++)
    if (RomByteOr(c, t + i) != kCode[i])
      return 0;
  return 1u << 13;
}

// Lunar Magic's layer 3 settings (2.3x-3.x; not in upstream's 3.33 test hacks): `JSL` at
// $00:A01F (InitializeLevelLayer3's `LDA $1BE3`) to `LDA $145E : LSR : BCS ..` and at $05:C40C
// (ScrollLayer3) to `LDA $1931 : BMI .. : LDA $145E`: with bit 0 of $145E (the level's
// "advanced layer 3 settings") layer 3's position, scroll rates and screens come from the
// level's graphics info (lm_newer_ow.c LmNewer_Layer3Settings). Nonzero then (chunk "LMOW"
// bit 7).
static bool JslTo(Ctx *c, int64_t at, const uint8_t *code, int n) {
  if (RomByteOr(c, at) != 0x22)
    return false;
  int64_t t = RomByteOr(c, at + 1) | RomByteOr(c, at + 2) << 8 | (int64_t)RomByteOr(c, at + 3) << 16;
  for (int i = 0; i < n; i++)
    if (RomByteOr(c, t + i) != code[i])
      return false;
  return true;
}
static uint32_t LmNewerLayer3Settings(Ctx *c) {
  static const uint8_t kInit[] = {0xad, 0x5e, 0x14, 0x4a, 0xb0, 0x10, 0xaf, 0x1a, 0xc0, 0x7f, 0x30, 0x07,
                                  0xad, 0xe3, 0x1b, 0x3a, 0xaa, 0xe8, 0x6b};
  static const uint8_t kScroll[] = {0xad, 0x31, 0x19, 0x30, 0x06, 0xad, 0x5e, 0x14, 0x4a, 0xb0, 0x10};
  return JslTo(c, 0xA01F, kInit, sizeof(kInit)) && JslTo(c, 0x5C40C, kScroll, sizeof(kScroll)) ?
         1u << 14 : 0;
}

static uint32_t LmNewerLayer3Slots(Ctx *c) {
  // the code after $0F:F9F7 as every tested 2.3x-3.63 ROM has it (to the RTS at $0F:FA7E),
  // the VRAM addresses ($0F:FA7F) and the game's files ($0F:FA87)
  static const uint8_t kCode[] = {
    0xaf, 0x09, 0xc0, 0x7f, 0xaa, 0xaf, 0x06, 0xc0, 0x7f, 0x48, 0x85, 0x8a, 0xc2, 0x20, 0xaf, 0x07,
    0xc0, 0x7f, 0x48, 0x85, 0x8b, 0xe0, 0x42, 0xf0, 0x15, 0xe0, 0x41, 0xf0, 0x11, 0xa9, 0x6f, 0xfa,
    0x8f, 0x06, 0xc0, 0x7f, 0xe2, 0x20, 0x4b, 0x68, 0x8f, 0x08, 0xc0, 0x7f, 0x80, 0x07, 0xa7, 0x8a,
    0x0a, 0x10, 0xea, 0xe2, 0x20, 0xa2, 0x03, 0x8a, 0x18, 0x69, 0x0c, 0x20, 0x4e, 0xf8, 0xeb, 0xf0,
    0x34};
  static const uint8_t kTables[] = {0x00, 0x4c, 0x00, 0x48, 0x00, 0x44, 0x00, 0x40,
                                    0x2b, 0x00, 0x2a, 0x00, 0x29, 0x00, 0x28, 0x00};
  uint8_t b[sizeof(kCode)], br;
  if (!LmF9e0Routine(c, &br) || RomByteOr(c, 0xFF9F7) != 0x18)
    return 0;
  GetArr(c, b, 0xFF9F8, sizeof(b));
  if (memcmp(b, kCode, sizeof(b)))
    return 0;
  GetArr(c, b, 0xFFA7F, sizeof(kTables));
  return memcmp(b, kTables, sizeof(kTables)) ? 0 : 1u << 12;
}

// ---- Lenient mode: extensions after kLmFeatures ----
// What lm.c needs from a newer Lunar Magic that restool.py's kLmFeatures (16 bytes) doesn't
// carry. Only the lenient pass appends it, so the strict file stays the script's. Format,
// after the 16 bytes: "LMX1", uint16 Lunar Magic version (e.g. 340, 0: unknown; for
// information only, the code is recognized by its bytes), uint16 0, then chunks: 4-byte tag,
// uint32 size, `size` bytes (little endian). lm.c skips chunks it doesn't know.
//
// Chunk "L2SC" (layer 2 scroll, Lunar Magic 3.40+, which rewrote it; lm.c: SMW_LM_NEWER):
//   uint8 version (1), uint8 flags (bit 0: the level-load and camera code below,
//   bit 1: the hook at $05:BCA5, constant layer 2 speed in layer 2 interaction levels,
//   bit 2: the hook at $00:9708 sets $1417 itself for constant vertical speeds,
//   bit 3: the hook at $00:E966, Mario's interaction with layer 2 as a level layer uses
//   the layer 2 displacement of the frame before),
//   uint16 0, uint8 load[32], uint8 cam_h[32], uint8 cam_v[32] (per layer 2 scroll setting
//   0-31: 0-15 = layer 1 position >> n, 0x80 = x + x/5, 0x40 = constant speed, 0xFF = layer 2
//   left alone), uint16 speed[32] (1/256 pixel per frame), uint8 per_level[512] (the table at
//   $06:FA00: bit 7 set = the level's own scroll settings, bits 0-4 vertical, bit 6 = bit 4
//   of horizontal, its low bits are $05:F000's high nibble).

// RomByteOr (LZ3 above): -1, no exception, where there is no ROM byte.
static int RomWordOr(Ctx *c, int64_t ea) {
  int a = RomByteOr(c, ea), b = RomByteOr(c, ea + 1);
  return a < 0 || b < 0 ? -1 : a | b << 8;
}

static int64_t RomLongOr(Ctx *c, int64_t ea) {
  int a = RomWordOr(c, ea), b = RomByteOr(c, ea + 2);
  return a < 0 || b < 0 ? -1 : a | (int64_t)b << 16;
}

// The bytes at ea match `pat` (hex, "??" = any byte, spaces ignored).
static bool RomMatch(Ctx *c, int64_t ea, const char *pat) {
  for (const char *p = pat; *p; ) {
    if (*p == ' ') {
      p++;
      continue;
    }
    int v = RomByteOr(c, ea++);
    if (v < 0)
      return false;
    if (p[0] != '?') {
      unsigned want;
      if (sscanf(p, "%2x", &want) != 1 || (unsigned)v != want)
        return false;
    }
    p += 2;
  }
  return true;
}

// The first match of `pat` in [ea, ea + n), -1 if none.
static int64_t RomFind(Ctx *c, int64_t ea, int n, const char *pat) {
  for (int i = 0; i < n; i++)
    if (RomMatch(c, ea + i, pat))
      return ea + i;
  return -1;
}

// A JSL/JML at ea: its target, -1 if it's not one.
static int64_t RomJumpLong(Ctx *c, int64_t ea, int op) {
  return RomByteOr(c, ea) == op ? RomLongOr(c, ea + 1) : -1;
}

// What an entry of Lunar Magic's layer 2 scroll function tables does (see "L2SC").
// kind 0: the level-load table (JSR, n x LSR : RTS), 1: the camera's horizontal one, 2: vertical.
static int L2ScrollEntry(Ctx *c, int64_t ea, int kind) {
  static const char *const kShiftEnd[3] = {"60", "85 1E BB", "18 6D 17 14 85 20"};
  static const char *const kNone[3] = {NULL, "BB A5 1C 7C", "5C C2 F7 ??"};
  static const char *const kDiv5[3] = {
    "48 3B C9 00 30 68 B0 12 A2 05 8D 04 42 8E 06 42 EB EB 18 18 E2 00 6D 14 42 60",
    "A2 05 8D 04 42 8E 06 42 EB EB 18 18 E2 00 6D 14 42 4C",
    "A2 05 8D 04 42 8E 06 42 18 18 18 6D 17 14 18 6D 14 42 4C"};
  static const char *const kConst[3] = {NULL,
    "A6 5B 10 05 AE 03 14 F0 ?? A6 9D D0 ?? AE 43 14 8A 18 6D 4A 14 AA 8E 43 14 29 00 FF 10 03 09 FF 00 EB 18 6D 52 14 8D 52 14 18 65 1A",
    "A6 5B 10 05 AE 03 14 F0 ?? A6 9D D0 ?? AE 45 14 8A 18 6D 4C 14 AA 8E 45 14 29 00 FF 10 03 09 FF 00 EB 18 6D 17 14 8D 17 14 18 65 1C"};
  int n = 0;
  while (n < 16 && RomByteOr(c, ea + n) == 0x4a)
    n++;
  if (RomMatch(c, ea + n, kShiftEnd[kind]))
    return n;
  if (kNone[kind] && RomMatch(c, ea, kNone[kind]))
    return 0xff;
  if (RomMatch(c, ea, kDiv5[kind]))
    return 0x80;
  if (kConst[kind] && RomMatch(c, ea, kConst[kind]))
    return 0x40;
  return -1;
}

// Lunar Magic 3.40+'s layer 2 scroll code, recognized by its bytes; false if it isn't there.
static bool LmNewerL2Scroll(Ctx *c, Buf *b) {
  // Level load (JSL at $05:DA17): the $06:FA00 override, speeds, then the initial position.
  int64_t ld = RomJumpLong(c, 0x5DA17, 0x22);
  if (ld < 0 || !RomMatch(c, ld,
      "E2 30 C2 11 A6 0E BF 00 FA ?? 10 12 69 40 29 1F 8D 14 14 BF 00 F0 ?? 6A 4A 4A 4A 8D 13 14"
      " E2 10 C2 20 A9 00 80 04 5A 4A 8D E6 0B AD 13 14 0A AA EB A8 BF ?? ?? ?? 8D 4A 14 9C 52 14"
      " 30 03 A9 00 00 AA 8E 43 14 BB BF ?? ?? ?? 8D 4C 14 30 03 A9 00 00 AA 8E 45 14 A5 5B 4A B0"))
    return false;
  int64_t per_level = RomLongOr(c, ld + 7), f000 = RomLongOr(c, ld + 20);
  int64_t speed = RomLongOr(c, ld + 51);
  if (SlowBank(f000) != 0x5F000 || SlowBank(per_level) != 0x6FA00 || RomLongOr(c, ld + 71) != speed)
    return false;
  int64_t pos = RomFind(c, ld, 0x180,
      "AD D7 13 38 E9 F0 00 2C F4 0B 50 04 18 69 10 00 FC ?? ?? 49 FF FF 38 65 20 8D 17 14 BB A5 1C FC");
  if (pos < 0 || RomFind(c, ld, 0x180, "E9 0E 00 2C F4 0B 80 01 1A 0A 0A 0A 0A 85 20 9B D0 03") < 0 ||
      RomFind(c, ld, 0x180, "A5 5E 29 00 FF 38 E9 00 01 2C F4 0B 80") < 0 ||
      RomFind(c, ld, 0x180, "0A 0A 0A 0A 89 00 01 F0 0D 09 00 FF C9 00 FF D0 08 A9 00 00 80 06 29 F0 00"
                            " 18 65 1C 85 20 A5 1C FC") < 0)
    return false;
  int64_t load_tab = (ld & 0xff0000) | RomWordOr(c, pos + 17);
  // Camera (JML at $00:F79D): per-frame tables for horizontal and vertical.
  int64_t cam = RomJumpLong(c, 0xF79D, 0x5C);
  if (cam < 0 || !RomMatch(c, cam, "AD 13 14 0A AA EB A8 A5 1A 7C ?? ?? 4A 4A 4A 4A 4A 4A 85 1E BB A5 1C 7C"))
    return false;
  int64_t cam_h = (cam & 0xff0000) | RomWordOr(c, cam + 10);
  int64_t cam_v = (cam & 0xff0000) | RomWordOr(c, cam + 24);
  uint8_t ent[3][32];
  for (int i = 0; i < 32; i++) {
    int64_t tabs[3] = {load_tab, cam_h, cam_v};
    for (int k = 0; k < 3; k++) {
      int w = RomWordOr(c, tabs[k] + 2 * i);
      int v = w < 0 ? -1 : L2ScrollEntry(c, (tabs[k] & 0xff0000) | w, k);
      if (v < 0)
        return false;
      ent[k][i] = (uint8_t)v;
    }
  }
  // $05:BCA5 (scroll sprites, layer 2): constant speed in layer 2 interaction levels.
  int64_t bca5 = RomJumpLong(c, 0x5BCA5, 0x5C);
  bool hook = bca5 >= 0 && RomMatch(c, bca5,
      "AD 3F 14 D0 12 AD 13 14 C9 10 B0 18 AD 14 14 C9 10 B0 53 5C 49 BC ?? A4 9D D0 F8 A2 04 8E 56 14"
      " 5C B4 BC ?? A5 5B 10 EB A5 9D 0D 03 14 0D 93 14 D0 E1 C2 21 AE 43 14 8A 6D 4A 14 AA 8E 43 14"
      " 29 00 FF 10 03 09 FF 00 EB C2 11 AA 6D 52 14 8D 52 14 8A 18 6D 66 14 8D 66 14 E2 30 AD 14 14"
      " C9 10 B0 12 C2 20 80 35 A5 5B 10 3B A5 9D 0D 03 14 0D 93 14 D0 31 C2 21 AE 45 14 8A 6D 4C 14"
      " AA 8E 45 14 29 00 FF 10 03 09 FF 00 EB C2 11 AA 6D 17 14 8D 17 14 8A 18 6D 68 14 8D 68 14"
      " A5 20 18 6D 88 18 85 20 E2 30 5C 49 BC ??");
  // $00:9708 (level load, before $00:A796): constant vertical speeds skip $00:A796.
  int64_t gm11 = RomJumpLong(c, 0x9708, 0x22);
  bool gm11_hook = gm11 >= 0 && RomMatch(c, gm11,
      "A7 65 29 1F 1A 85 5E A9 40 2C CD 13 9C CD 13 50 06 64 76 08 A9 C0 28 85 F9 10 10 C2 21 A9 80 00"
      " 8D 2A 14 68 69 03 00 48 E2 20 6B AD 14 14 C9 10 90 F8 C2 20 A5 20 E5 1C 8D 17 14 80 DE");
  // $00:E966 (Mario and layer 2 as a level layer): last frame's layer 2 displacement.
  int64_t e966 = RomJumpLong(c, 0xE966, 0x5C);
  bool e966_hook = e966 >= 0 && RomMatch(c, e966,
      "C2 30 A5 94 38 E5 26 85 94 A5 96 38 E5 28 85 96 AE EC 0B AD BE 17 8D EC 0B 8E BE 17 AE E8 0B"
      " AC EA 0B A5 26 8D E8 0B A5 28 8D EA 0B 2C E6 0B 70 0A 86 26 84 28 E2 30 5C 78 E9 ?? A9 00 40"
      " 1C E6 0B 9C BE 17 80 EF");
  Buf *d = NewBuf(c);
  Put8(c, d, 1);  // version
  Put8(c, d, 1 | (hook ? 2 : 0) | (gm11_hook ? 4 : 0) | (e966_hook ? 8 : 0));
  Put16(c, d, 0);
  for (int k = 0; k < 3; k++)
    PutBytes(c, d, ent[k], 32);
  for (int i = 0; i < 32; i++) {
    int w = RomWordOr(c, speed + 2 * i);
    if (w < 0)
      return false;
    Put16(c, d, w);
  }
  for (int i = 0; i < 512; i++) {
    int v = RomByteOr(c, per_level + i);
    if (v < 0)
      return false;
    Put8(c, d, v);
  }
  PutBytes(c, b, (const uint8_t *)"L2SC", 4);
  Put32(c, b, (uint32_t)d->n);
  PutBytes(c, b, d->p, d->n);
  return true;
}

// Chunk "LMOW" (overworld and sprites, Lunar Magic 3.40+, some also 3.33; src/lm_newer_ow.c):
//   uint8 version (1), uint8 flags (bit 0: the intro-level hook, LmNewerIntroHook; bit 1: it
//   saves the game; bit 2: the throw block's init is the key's, LmNewerSpriteInits; bit 3: the
//   intro hook is 3.0x's, every time the message sprite ends; bit 4: BG1/BG2 tiles at VRAM
//   $7000 on the overworld, LmNewerOwBg12nba; bit 5: the layer 3 slots, LmNewerLayer3Slots;
//   bit 6: the overworld border's hook, LmNewerOwBorderHook; bit 7: the layer 3 settings,
//   LmNewerLayer3Settings),
//   uint8 the
//   submap after the intro level, uint8 0, uint32 the overworld layer 1 Map16's address
//   (LmNewerOwMap16; 0: $05:D000, the game's). Only when one of them differs from the game.
static void LmNewerOwChunk(Ctx *c, Buf *b) {
  uint32_t intro = LmNewerIntroHook(c), inits = LmNewerSpriteInits(c), nba = LmNewerOwBg12nba(c);
  uint32_t lg = LmNewerLayer3Slots(c), border = LmNewerOwBorderHook(c), l3 = LmNewerLayer3Settings(c);
  if (!intro && !inits && !nba && !lg && !border && !l3 && !c->lm_newer_ow_map16)
    return;
  PutBytes(c, b, (const uint8_t *)"LMOW", 4);
  Put32(c, b, 8);
  Put8(c, b, 1);
  Put8(c, b, (intro ? 1 : 0) | (intro & 0x100 ? 2 : 0) | (inits ? 4 : 0) | (intro & 0x400 ? 8 : 0) |
             (nba ? 16 : 0) | (lg ? 32 : 0) | (border ? 64 : 0) | (l3 ? 128 : 0));
  Put8(c, b, intro & 0xff);
  Put8(c, b, 0);
  Put32(c, b, c->lm_newer_ow_map16);
}

// Chunk "MIDW" (midway entrances, Lunar Magic 2.2x-3.6x; src/lm_midway.c): a level's midway
// entrance with its own settings ("separate settings for midway entrance"). Lunar Magic puts a
// JSL at $05:D9E3 (the game's `LSR #4 : STA $01` of the midway screen) and one at $05:D979 (a
// screen exit to a main entrance whose flag bit 3 is set: its midway entrance, if it has its
// own settings) only in hacks that use it, with 3 or 4 tables of 512 levels:
//   t1 bit 5: own settings (else only bit 4: the midway screen's bit 4), bit 3: X screen
//      (vertical level), bits 7, 6, 2-0 -> $192A (slippery, water, entrance action);
//   t2: bits 4-7 Y, bits 0-3 X within the 16x16 tile grid ($96, $94);
//   t3: bits 0-1 layer 2 Y, 2-3 layer 1 Y ($05:D70C/$05:D708 as $05:F400), 6-7 -> $13CD,
//      bit 5: the midway entrance is another level's (t2 = its number's low byte, bit 0 high);
//   t4: bits 0-5 Y screen ($97), bits 0-6 -> $04 with $06:FC00's bit 7 (initial layer 2).
// Form 1 (2.2x-3.33 hacks, 3 tables): no t4 ($97 = $95 = t1 bit 3), $13CD/$04/$02 untouched,
// no other level. Form 2 (3.33 hacks saved later, every 3.4x-3.6x hack seen): all of it.
//   uint8 version (1), uint8 flags (bit 0: form 2, bit 1: the screen exit hook at $05:D979),
//   uint16 0, uint8 t1[512], t2[512], t3[512], t4[512] (form 1: zeros).
static void LmMidwayChunk(Ctx *c, Buf *b) {
  int64_t hook = RomJumpLong(c, 0x5D9E3, 0x22);
  if (hook < 0)
    return;
  static const char kForm2[] =
      "4A 4A 4A 4A C2 11 48 A6 0E BF ?? ?? ?? A8 29 10 03 01 83 01 98 89 20 F0 64 29 08 4A 4A 4A"
      " 85 95 98 29 C7 8D 2A 19 BF ?? ?? ?? A8 29 F0 85 96 98 0A 0A 0A 0A 85 94 BF 00 FC ?? 29 80"
      " 85 04 BF 00 FE ?? 29 3F 8D CD 13 BF ?? ?? ?? 29 7F 04 04 29 3F 85 97 A9 00 EB BF ?? ?? ??"
      " 85 02 89 20 D0 1F A8 29 03 AA BF 0C D7 ?? 85 20 98 29 0C 4A 4A AA BF 08 D7 ?? 85 1C 98 29"
      " C0 0C CD 13 38 68 6B AD 1A 14 18 D0 F8 9C 2A 19 84 0E A5 02 29 01 85 0F FA FA 5C B7 D8 ??";
  static const char kForm1[] =
      "4A 4A 4A 4A C2 11 48 A6 0E BF ?? ?? ?? A8 29 10 03 01 83 01 98 89 20 F0 3A 29 08 4A 4A 4A"
      " 85 97 85 95 98 29 C7 8D 2A 19 BF ?? ?? ?? A8 29 F0 85 96 98 0A 0A 0A 0A 85 94 BF ?? ?? ??"
      " A8 29 03 AA BF 0C D7 ?? 85 20 98 29 0C 4A 4A AA BF 08 D7 ?? 85 1C 38 68 6B";
  // The screen exit hook, its JSL to the same routine at +15 (form 2) / +17 (form 1).
  static const char kExit2[] =
      "2C 2A 19 50 1A 48 AD 1A 14 F0 13 B9 00 F4 22 ?? ?? ?? A4 0E 90 08 FA FA 85 01 5C A1 D9 ??"
      " 68 29 38 4A 4A 6B";
  static const char kExit1[] =
      "48 AD 1A 14 F0 1A AD 2A 19 89 40 F0 13 B9 00 F4 22 ?? ?? ?? 90 0A FA FA 85 01 A4 0E 5C A1"
      " D9 ?? 68 29 38 4A 4A 6B";
  bool form2 = RomMatch(c, hook, kForm2);
  if (!form2 && !RomMatch(c, hook, kForm1))
    return;  // another form (e.g. a hack that put an RTL there): the game's way
  // The table addresses: the LDA long,x operands.
  int64_t t[4] = {RomLongOr(c, hook + 10), RomLongOr(c, hook + (form2 ? 39 : 41)),
                  RomLongOr(c, hook + (form2 ? 87 : 57)), form2 ? RomLongOr(c, hook + 72) : -1};
  int64_t exit = RomJumpLong(c, 0x5D979, 0x22);
  bool exit_hook = exit >= 0 && (form2 ? RomMatch(c, exit, kExit2) && RomLongOr(c, exit + 15) == hook
                                       : RomMatch(c, exit, kExit1) && RomLongOr(c, exit + 17) == hook);
  Buf *d = NewBuf(c);
  Put8(c, d, 1);
  Put8(c, d, (form2 ? 1 : 0) | (exit_hook ? 2 : 0));
  Put16(c, d, 0);
  for (int k = 0; k < 4; k++) {
    for (int i = 0; i < 512; i++) {
      int v = k == 3 && !form2 ? 0 : RomByteOr(c, t[k] + i);
      if (v < 0)
        return;  // a table past the ROM's end: no chunk
      Put8(c, d, v);
    }
  }
  PutBytes(c, b, (const uint8_t *)"MIDW", 4);
  Put32(c, b, (uint32_t)d->n);
  PutBytes(c, b, d->p, d->n);
}

static void LmOwExanim(Ctx *c, Buf *rb, int *maxfb);  // (below: it needs RomCode)
static bool RomCode(Ctx *c, int64_t ea, const char *pat);  // (below)
#include "assets_compile_lmold.h"  // Lunar Magic before 3.00 (the lenient mode only)

// ---- Lenient mode: the game's own tables and code a hack hex-edited ----
// Bytes of the game that the C code keeps as static arrays or code (it never reads the ROM),
// changed by a hack without Lunar Magic: they show as the vanilla game's in C. Lunar Magic
// itself doesn't write them.
//
// Chunk "GTAB" (lm_newer_ow.c LmGameTable): entries of uint32 SNES address, uint32 n, n
// bytes, zeros to a multiple of 4; only the tables that differ from the game's:
static const struct { uint32_t addr; uint8_t n; uint8_t game[201]; } kGameTables[] = {
  // LoadLevel ($05:D8B9..): layer 1 / layer 2 start Y by the header's bits (NSMW1: 0x20, 0x80,
  // 0xE0, 0x20 and 0x80, 0xB0, 0xE0, 0x20, its levels and title start 0x20 lower)
  {0x05D708, 4, {0x00, 0x60, 0xc0, 0x00}},
  {0x05D70C, 4, {0x60, 0x90, 0xc0, 0x00}},
  // the layer 2 scroll settings by $05:F000's high nibble: 16 entries in the ROM, 8-15 zero
  {0x05D710, 16, {0x03, 0x01, 0x01, 0x00, 0x00, 0x02, 0x02, 0x01}},
  {0x05D720, 16, {0x02, 0x02, 0x01, 0x00, 0x01, 0x02, 0x01, 0x00}},
  // Mario's start position by the header
  {0x05D730, 16, {0x00, 0x30, 0x60, 0x80, 0xa0, 0xb0, 0xc0, 0xe0, 0x10, 0x30, 0x50, 0x60, 0x70, 0x90}},
  {0x05D740, 16, {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 1, 1, 1, 1}},
  {0x05D750, 8, {0x10, 0x80, 0x00, 0xe0, 0x10, 0x70, 0x00, 0xe0}},
  {0x05D758, 8, {0, 0, 0, 0, 1, 1, 1, 1}},
  // the title screen's palettes ($00:ADA6: 8 colours each; Invictus' grey border and logo)
  {0x00B62C, 16, {0x7f, 0x43, 0x00, 0x00, 0x60, 0x7f, 0x3f, 0x17, 0x7f, 0x43, 0x00, 0x00, 0xff, 0x1c, 0x20, 0x03}},
  {0x00B63C, 16, {0x7f, 0x43, 0x00, 0x00, 0x20, 0x03, 0x60, 0x7f, 0x7f, 0x43, 0xbf, 0x5b, 0x7b, 0x32, 0xe7, 0x08}},
  // the overworld's life counter stripe ($05:DBF2: VRAM address and tiles; NSMW2 53 7B: at
  // the bottom, 7 Statues 53 63)
  {0x05DBC9, 9, {0x50, 0x88, 0x00, 0x03, 0xfe, 0x38, 0xfe, 0x38, 0xff}},
  // the lives of a new game, `LDA #$04` at $00:9E24 (JUMP 0x0B, JUMP½ 0x18, Akogare 0x62)
  {0x009E24, 2, {0xa9, 0x04}},
  // a new game's intro level, `LDA #$E9` at $00:9CB0 into $0109 (SMWCP2 0: no intro level)
  {0x009CB0, 2, {0xa9, 0xe9}},
  // the death message's second word (OVER, UP) starts at X 0x78, `LDA #$78` at $00:97A1
  // (GameMode17_ShowDeathMessage; the Bulgarian and Spanish translations 0x80: one word)
  {0x0097A1, 2, {0xa9, 0x78}},
  // the overworld's layer 1/2 start position per submap ($00:A087; Uncharted: X 0xFFF0)
  {0x00A06B, 14, {0x00, 0x00, 0xef, 0xff, 0xef, 0xff, 0xef, 0xff, 0xf0, 0x00, 0xf0, 0x00, 0xf0, 0x00}},
  {0x00A079, 14, {0x00, 0x00, 0xd8, 0xff, 0x80, 0x00, 0x28, 0x01, 0xd8, 0xff, 0x80, 0x00, 0x28, 0x01}},
  // the fades' mosaic write `LDA #$03 : ORA $0DB0 : STA $2106` at $00:9F66: the layers in the
  // mosaic (TSRP 2 0: no mosaic, SMWCP2 7: layer 3 too; `BRA` over it: 'the, refused;
  // `RTS`: chunk "GPAT" bit 1)
  {0x009F66, 2, {0xa9, 0x03}},
  // game mode 10's tile without MARIO START, `LDA $13C1 : CMP #$56 : BEQ $96AB` at $0096A1
  // (nsmw1, mimdr: a BRA over it; ysq, srp2: NOPs for the BEQ; storks, drmario: a BRA for it)
  {0x0096A1, 7, {0xad, 0xc1, 0x13, 0xc9, 0x56, 0xf0, 0x03}},
  // the "Special World passed" tests (bit 7 of $1EEB, Funky beaten: the autumn look): Lunar
  // Magic writes the address of the hack's own level for it there (SMWCP1 $1EB5; the palette's
  // 16-bit LDA one byte lower), some hacks a BRA over one (lm_newer_ow.c LmSpecialWorldPassed)
  {0x00AA73, 3, {0xad, 0xeb, 0x1e}},
  {0x00AD2A, 3, {0xad, 0xea, 0x1e}},
  {0x019825, 3, {0xad, 0xeb, 0x1e}},
  {0x01B9CC, 3, {0xad, 0xeb, 0x1e}},
  {0x02A984, 4, {0x5a, 0xac, 0xeb, 0x1e}},  // (PHY first: avventure's BRA over it)
  {0x0CAE0E, 3, {0xad, 0xeb, 0x1e}},
  // the layer 3 image's kind per tileset and layer 3 setting ($00:9FB8 InitializeLevelLayer3, 3 a
  // tileset): below 0x80 tide water; 0xC0 (and 0x80) layer 3 fixed ($13D5) and its colour math
  // off; 0x81 in tilesets 1/3 half layer 1's scroll, colour math off, other tilesets leave both
  // as they are. 7 Statues: 0x81 for tileset 2, setting 3 (its airship's translucent clouds that
  // scroll; the game's 0xC0 draws them opaque)
  {0x009F88, 48, {0x01, 0x02, 0xc0, 0x01, 0x80, 0x81, 0x01, 0x02, 0xc0, 0x01, 0x02, 0x81, 0x01, 0x02, 0x80, 0x01,
                  0x02, 0x81, 0x01, 0x02, 0x81, 0x01, 0x02, 0xc0, 0x01, 0x02, 0xc0, 0x01, 0x02, 0x81, 0x01, 0x02,
                  0x80, 0x01, 0x02, 0x80, 0x01, 0x02, 0x80, 0x01, 0x02, 0x81, 0x01, 0x02, 0x81, 0x01, 0x02, 0x80}},
  // the graphics files of each sprite / FG-BG tileset ($00:A9DA UploadGraphicsFiles, 4 a set):
  // hacks of Lunar Magic before 3.00 put ExGFX files (0x80+) in the overworld's rows 0x11-0x17
  // (Archipelago, SMWCP1, TSRP 2: Lunar Magic loads them through its upload hook) and some
  // in level tilesets (Brutal Mario); 3.x hacks take their own per-submap files instead
  {0x00A8C3, 104, {0x00, 0x01, 0x13, 0x02, 0x00, 0x01, 0x12, 0x03, 0x00, 0x01, 0x13, 0x05, 0x00, 0x01, 0x13, 0x04,
                   0x00, 0x01, 0x13, 0x06, 0x00, 0x01, 0x13, 0x09, 0x00, 0x01, 0x13, 0x04, 0x00, 0x01, 0x06, 0x11,
                   0x00, 0x01, 0x13, 0x20, 0x00, 0x01, 0x13, 0x0f, 0x00, 0x01, 0x13, 0x23, 0x00, 0x01, 0x0d, 0x14,
                   0x00, 0x01, 0x24, 0x0e, 0x00, 0x01, 0x0a, 0x22, 0x00, 0x01, 0x13, 0x0e, 0x00, 0x01, 0x13, 0x14,
                   0x00, 0x00, 0x00, 0x08, 0x10, 0x0f, 0x1c, 0x1d, 0x00, 0x01, 0x24, 0x22, 0x00, 0x01, 0x25, 0x22,
                   0x00, 0x22, 0x13, 0x2d, 0x00, 0x01, 0x0f, 0x22, 0x00, 0x26, 0x2e, 0x22, 0x21, 0x0b, 0x25, 0x0a,
                   0x00, 0x0d, 0x24, 0x22, 0x2c, 0x30, 0x2d, 0x0e}},
  {0x00A92B, 104, {0x14, 0x17, 0x19, 0x15, 0x14, 0x17, 0x1b, 0x18, 0x14, 0x17, 0x1b, 0x16, 0x14, 0x17, 0x0c, 0x1a,
                   0x14, 0x17, 0x1b, 0x08, 0x14, 0x17, 0x0c, 0x07, 0x14, 0x17, 0x0c, 0x16, 0x14, 0x17, 0x1b, 0x15,
                   0x14, 0x17, 0x19, 0x16, 0x14, 0x17, 0x0d, 0x1a, 0x14, 0x17, 0x1b, 0x08, 0x14, 0x17, 0x1b, 0x18,
                   0x14, 0x17, 0x19, 0x1f, 0x14, 0x17, 0x0d, 0x07, 0x14, 0x17, 0x19, 0x1a, 0x14, 0x17, 0x14, 0x14,
                   0x0e, 0x0f, 0x17, 0x17, 0x1c, 0x1d, 0x08, 0x1e, 0x1c, 0x1d, 0x08, 0x1e, 0x1c, 0x1d, 0x08, 0x1e,
                   0x1c, 0x1d, 0x08, 0x1e, 0x1c, 0x1d, 0x08, 0x1e, 0x1c, 0x1d, 0x08, 0x1e, 0x1c, 0x1d, 0x08, 0x1e,
                   0x14, 0x17, 0x19, 0x2c, 0x19, 0x17, 0x1b, 0x18}},
  // the bounce sprites' tiles ($02:91F1, by type 1-7; JUMP, JUMP 1/2, Storks: the ? block's 0x40)
  {0x0291F1, 7, {0x40, 0x6b, 0x2a, 0x42, 0xea, 0x8a, 0x40}},
  // Hex edits of the game's code (lm_newer_ow.c: each read where its bytes are a known form):
  // layer 3's Y in InitializeLevelLayer3, `LDA #imm` at $00:9FD9/9FDE/A003/A015 (NSMW1, MIMDR
  // 0x20 lower, GPW2 0x80 at $9FDF)
  {0x009FD9, 2, {0xa9, 0x70}},
  {0x009FDE, 2, {0xa9, 0x40}},
  {0x00A003, 2, {0xa9, 0xc0}},
  {0x00A015, 2, {0xa9, 0xd0}},
  // the random overworld clouds' X `ADC $F6D8,y` at $04:F78E (Baby Kaizo World, NSMW2,
  // Uncharted: `SBC #$0040`, each from the left)
  {0x04F78E, 3, {0x79, 0xd8, 0xf6}},
  // the title screen's window setup at $00:9AAD (~omh~, SMWCP2: `JMP $9AC0` over it and the
  // circle; Dr. Mario World: W34SEL 3) and mode 06's circle at $00:9436 (`JMP $9417`)
  {0x009AAD, 16, {0xa9, 0x33, 0x85, 0x41, 0xa9, 0x00, 0x85, 0x42, 0xa9, 0x23, 0x85, 0x43, 0xa9, 0x12, 0x85, 0x44}},
  {0x009436, 3, {0xad, 0x33, 0x14}},
  // `STZ $7D` at $00:986A, a level's start (Magical Dragons: NOPs)
  {0x00986A, 2, {0x64, 0x7d}},
  // the fire flower's direction `AND #$08 : LSR : LSR : LSR : STA` at $01:C34B (Archipelago,
  // SMWCP2, SMW Beta `AND #$00`; ~omh~ `AND #$04 : NOP`)
  {0x01C34B, 6, {0x29, 0x08, 0x4a, 0x4a, 0x4a, 0x9d}},
  // Nintendo Presents' `DEC $1DF5` at $00:940F (SMWCP2: `LDA`), the fades' `LDA #$01` into
  // $0DB1 at $00:9F29 (SMWCP2 0) and their `BPL` at $00:9F72 (SRP1 NOPs, NSMW1 `ORA ($FA)`)
  {0x00940F, 3, {0xce, 0xf5, 0x1d}},
  {0x009F29, 2, {0xa9, 0x01}},
  {0x009F72, 2, {0x10, 0xfa}},
  // the camera's scroll up to Mario `LDX $1404 : BNE` at $00:F875 (6 hacks `BRA`, SMWCP2 NOPs)
  {0x00F875, 5, {0xae, 0x04, 0x14, 0xd0, 0x07}},
  // the run test `BIT $15 : BVC $D737` at $00:D715 (YSQ `BVC $00`: always run)
  {0x00D715, 4, {0x24, 0x15, 0x50, 0x1e}},
  // the sprites' property ("tweaker") bytes by sprite number, InitSpriteTables ($07:F7A0)
  // copies them to $1656/$1662/$166E/$167A/$1686/$190F, $15F6 = $166E & 0x0F ($07:F78B); the
  // silver P-switch test reads $190F's at $02:A9A7. Hacks edit them (Tweaker; 24 of the survey's
  // 55 converted hacks, e.g. Archipelago's springboard 0x2F: $166E 0x38, palette 4, the game's
  // 0x3A, palette 5)
  {0x07F26C, 201, {0x70, 0x70, 0x70, 0x70, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x10, 0x00, 0x10,
                   0x10, 0x10, 0x14, 0x00, 0x00, 0x00, 0x00, 0x10, 0x10, 0x11, 0x81, 0x10, 0x10, 0x80, 0x11, 0x11,
                   0x82, 0x00, 0x13, 0x13, 0x13, 0x13, 0x01, 0x00, 0x00, 0x00, 0x81, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x05, 0x80, 0x00, 0x00, 0x00, 0x07, 0x07, 0x07, 0x00, 0x00, 0x30,
                   0x30, 0x00, 0x00, 0x00, 0x00, 0x08, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10, 0x00, 0x10, 0x10, 0x8c,
                   0x8c, 0x10, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x01, 0x01, 0x01, 0x0b, 0x0b, 0x0b, 0x0b, 0x00,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x10, 0x19, 0x30,
                   0x0a, 0x10, 0x10, 0x30, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00, 0x00, 0x10,
                   0x00, 0x00, 0x10, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x00, 0x0d, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x70, 0x10, 0x0e,
                   0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xff, 0x00, 0x00}},
  {0x07F335, 201, {0x00, 0x00, 0x00, 0x00, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x00, 0x0a, 0x00,
                   0x00, 0x00, 0x08, 0x00, 0x00, 0x00, 0x00, 0x80, 0x80, 0x81, 0x01, 0x80, 0x80, 0x00, 0x81, 0x81,
                   0x00, 0x00, 0x81, 0x81, 0x81, 0x81, 0x06, 0x00, 0x07, 0x06, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00,
                   0x37, 0x00, 0x37, 0x00, 0x00, 0x09, 0x01, 0x00, 0x00, 0x00, 0x0e, 0x0e, 0x0e, 0x00, 0x00, 0x00,
                   0x00, 0x0f, 0x0f, 0x10, 0x14, 0x00, 0x0d, 0x80, 0x00, 0x1d, 0x00, 0x80, 0x80, 0x80, 0x80, 0x00,
                   0x00, 0x80, 0x02, 0x0c, 0x03, 0x05, 0x04, 0x05, 0x04, 0x00, 0x00, 0x04, 0x05, 0x04, 0x05, 0x00,
                   0x1d, 0x0c, 0x04, 0x04, 0x12, 0x20, 0x21, 0x2c, 0x34, 0x04, 0x04, 0x04, 0x04, 0x0c, 0x16, 0x00,
                   0x17, 0x80, 0x80, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x1e, 0x35, 0x00, 0x00, 0x00,
                   0x0c, 0x00, 0x00, 0x0c, 0x0c, 0x00, 0x00, 0x3a, 0x08, 0x08, 0x00, 0x00, 0x00, 0x00, 0x1c, 0x08,
                   0x38, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x0d, 0x00, 0x0d, 0x80, 0x1d, 0x00, 0x00, 0xb6,
                   0x24, 0x23, 0x3b, 0x1f, 0x22, 0x00, 0x27, 0x00, 0x00, 0x28, 0x00, 0x2a, 0x2b, 0x2b, 0x00, 0x00,
                   0x00, 0x0c, 0x00, 0x2d, 0x00, 0x00, 0x00, 0x2e, 0x2e, 0x0c, 0x1d, 0x2f, 0x0c, 0x00, 0x80, 0x30,
                   0x32, 0x31, 0x00, 0x00, 0x33, 0x07, 0xff, 0x00, 0x0c}},
  {0x07F3FE, 201, {0x0a, 0x08, 0x06, 0x04, 0x0a, 0x08, 0x06, 0x04, 0x0a, 0x0a, 0x08, 0x08, 0x04, 0x17, 0x32, 0x04,
                   0x04, 0x1d, 0x3d, 0x09, 0x09, 0x45, 0x45, 0x85, 0x85, 0x0b, 0x08, 0x01, 0x12, 0x15, 0x09, 0x4f,
                   0x1c, 0x24, 0x0b, 0x09, 0x0b, 0x09, 0x33, 0x33, 0xfd, 0x2b, 0x08, 0x35, 0x3b, 0x3a, 0x19, 0x3a,
                   0x13, 0x13, 0x13, 0x34, 0x39, 0x2a, 0x15, 0xf3, 0xfd, 0xfd, 0x37, 0x37, 0x37, 0xc7, 0x30, 0x05,
                   0x15, 0x37, 0x37, 0x37, 0x33, 0x30, 0x8b, 0x85, 0x1d, 0x3b, 0x3b, 0x09, 0x34, 0x01, 0x01, 0x08,
                   0x08, 0x09, 0x20, 0x30, 0x20, 0xe3, 0xe3, 0xe3, 0xe3, 0xe3, 0xe3, 0xe1, 0xe1, 0xeb, 0xeb, 0xe3,
                   0xe3, 0xe3, 0xe1, 0xe1, 0xa3, 0xa3, 0xa3, 0xa3, 0xa3, 0xe3, 0xf0, 0xe3, 0xf3, 0x3f, 0x3f, 0x0f,
                   0x35, 0x0b, 0x09, 0x07, 0x08, 0x0a, 0x20, 0x24, 0x0a, 0x3a, 0x3a, 0x20, 0x20, 0x21, 0x28, 0x20,
                   0x20, 0x00, 0x20, 0x20, 0x20, 0x20, 0xf5, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x20, 0x30, 0x3b,
                   0xf3, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x0b, 0x9b, 0x93, 0x00, 0x30, 0x31, 0x31, 0x31,
                   0xfb, 0xfb, 0xbb, 0xe3, 0xf3, 0x35, 0x35, 0x39, 0x35, 0x35, 0x7d, 0x07, 0x37, 0x37, 0x3d, 0x3f,
                   0x3f, 0x30, 0x31, 0x31, 0x31, 0x04, 0x35, 0x3b, 0x3b, 0x36, 0x7b, 0x3b, 0x33, 0x06, 0x0b, 0x11,
                   0xf5, 0xf5, 0xcb, 0xcd, 0xf3, 0x3f, 0xff, 0x20, 0x38}},
  {0x07F4C7, 201, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x18, 0x02, 0x18,
                   0x00, 0x00, 0x81, 0x00, 0x01, 0x99, 0x99, 0x00, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02,
                   0x00, 0xc2, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x01, 0x83, 0x00, 0x00, 0x9a, 0x1e, 0x01, 0xbe,
                   0x81, 0x81, 0x81, 0x02, 0x18, 0x87, 0x02, 0x01, 0x01, 0x01, 0x01, 0x01, 0x01, 0x00, 0x3e, 0x01,
                   0x01, 0x82, 0x82, 0x82, 0x01, 0x02, 0x81, 0x00, 0x00, 0xa2, 0x82, 0x01, 0x00, 0x00, 0x00, 0x00,
                   0x00, 0x00, 0xa2, 0x08, 0x02, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2,
                   0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0x22, 0x22, 0x22, 0x22, 0xa2, 0xa2, 0xa2, 0xa2, 0xe2, 0x01, 0x01,
                   0x01, 0x01, 0x01, 0x01, 0xc2, 0xc2, 0xc2, 0xc2, 0xc2, 0x82, 0x82, 0xa2, 0xa2, 0x9a, 0x80, 0x82,
                   0x3e, 0xc2, 0x82, 0x82, 0x82, 0x92, 0x80, 0x82, 0x82, 0x82, 0x02, 0x02, 0x02, 0x02, 0xa2, 0xa2,
                   0x01, 0xf9, 0xf9, 0xf9, 0xf9, 0xf9, 0xf9, 0xf9, 0xf9, 0x01, 0x01, 0x01, 0xa2, 0x81, 0x00, 0x01,
                   0x80, 0x00, 0x19, 0xa2, 0x01, 0x01, 0x01, 0x00, 0x00, 0x81, 0x01, 0x81, 0x81, 0x81, 0x00, 0x01,
                   0x01, 0xa2, 0x00, 0x00, 0x00, 0x00, 0x00, 0xa2, 0xa2, 0xa2, 0xa2, 0xa2, 0xa0, 0x01, 0x01, 0xa1,
                   0xa2, 0xa2, 0x01, 0x01, 0xa2, 0xa3, 0xff, 0x82, 0xa2}},
  {0x07F590, 201, {0x00, 0x00, 0x00, 0x00, 0x02, 0x02, 0x02, 0x02, 0x42, 0x52, 0x52, 0x52, 0x52, 0x00, 0x09, 0x00,
                   0x40, 0x00, 0x01, 0x00, 0x00, 0x10, 0x10, 0x90, 0x90, 0x01, 0x10, 0x10, 0x90, 0x00, 0x11, 0x01,
                   0x01, 0x08, 0x00, 0x00, 0x00, 0x00, 0x01, 0x01, 0x19, 0x80, 0x00, 0x39, 0x09, 0x09, 0x10, 0x0a,
                   0x09, 0x09, 0x09, 0x99, 0x18, 0x29, 0x08, 0x19, 0x19, 0x19, 0x11, 0x11, 0x15, 0x10, 0x0a, 0x40,
                   0x40, 0x8d, 0x8d, 0x8d, 0x11, 0x18, 0x11, 0x80, 0x00, 0x29, 0x29, 0x10, 0x10, 0x10, 0x10, 0x00,
                   0x00, 0x10, 0x29, 0x20, 0x29, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9, 0xa9,
                   0x29, 0x29, 0x3d, 0x3d, 0x3d, 0x3d, 0x3d, 0x3d, 0x3d, 0x29, 0x19, 0x29, 0x29, 0x59, 0x59, 0x18,
                   0x18, 0x10, 0x10, 0x50, 0x28, 0x28, 0x28, 0x28, 0x08, 0x29, 0x29, 0x39, 0x39, 0x29, 0x28, 0x28,
                   0x3a, 0x28, 0x29, 0x31, 0x31, 0x29, 0x00, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29, 0x29,
                   0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x11, 0x10, 0x11, 0x01, 0x39, 0x10, 0x19, 0x19,
                   0x19, 0x19, 0x01, 0x29, 0x98, 0x14, 0x14, 0x10, 0x18, 0x18, 0x18, 0x00, 0x19, 0x19, 0x19, 0x19,
                   0x19, 0x1d, 0x1d, 0x19, 0x19, 0x18, 0x18, 0x19, 0x19, 0x19, 0x1d, 0x19, 0x18, 0x00, 0x10, 0x00,
                   0x99, 0x99, 0x10, 0x90, 0xa9, 0xb9, 0xff, 0x39, 0x19}},
  {0x07F659, 201, {0x00, 0x00, 0x00, 0x00, 0xa0, 0xa0, 0xa0, 0xa0, 0xb0, 0xb0, 0xb0, 0xb0, 0xa0, 0x80, 0x44, 0x80,
                   0x80, 0x80, 0x20, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x20, 0x20, 0x00, 0x00, 0x00, 0x60, 0x20,
                   0x04, 0x04, 0x20, 0x20, 0x20, 0x20, 0x24, 0x04, 0x00, 0x44, 0x20, 0x04, 0x44, 0xc4, 0x00, 0xc4,
                   0x24, 0x24, 0x24, 0x04, 0x04, 0x46, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0xc4, 0x00,
                   0x00, 0x05, 0x05, 0x05, 0x04, 0x44, 0x48, 0x00, 0x00, 0x40, 0x40, 0x40, 0x04, 0x00, 0x00, 0x00,
                   0x00, 0x00, 0x64, 0xc4, 0x64, 0x45, 0x65, 0x45, 0x65, 0x45, 0x45, 0x45, 0x45, 0x65, 0x65, 0x45,
                   0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x45, 0x05, 0x05, 0x44, 0x44, 0x44, 0x44, 0x46, 0x00, 0x00,
                   0x00, 0x10, 0x10, 0x10, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x42, 0x42, 0x40, 0x40, 0x40,
                   0xc0, 0x40, 0x40, 0x40, 0x40, 0x00, 0x00, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x40, 0x01,
                   0x00, 0x48, 0x48, 0x48, 0x48, 0x48, 0x48, 0x48, 0x48, 0x00, 0x40, 0x40, 0x40, 0x00, 0x04, 0x04,
                   0x40, 0x40, 0x00, 0x41, 0x00, 0x00, 0x00, 0x00, 0x00, 0x40, 0x00, 0x00, 0x40, 0x40, 0x00, 0x00,
                   0x00, 0x40, 0x00, 0x00, 0x00, 0x00, 0x00, 0x41, 0x41, 0x40, 0x41, 0x40, 0x00, 0x00, 0x00, 0x20,
                   0x47, 0x45, 0x00, 0x00, 0x41, 0x41, 0xff, 0x40, 0x40}},
};
//
// Chunk "GPAT" (lm_newer_ow.c LmGamePatch): uint8 version (1), uint8 flags, uint8 demo input,
// uint8 0. Flags: bit 0, the title demo's `LDA $9C1D,x` at $00:9C82 is `NOP : LDA #imm`
// (Super Dram World 2): every demo frame has that input and the demo never ends (Mario
// stands); bit 1, the fades' mosaic write ($00:9F66 `LDA #$03 : ORA $0DB0 : STA $2106`) is
// `RTS` (NSMW1); bit 2, the overworld's flying switch blocks (after a switch palace, $04:F290)
// keep their table at $7F:C500 instead of $7E:B900 (`STA $7FC578,x` at $04:F2B6: Lunar Magic
// moves it in most hacks, its own code uses $7E:B900 there); bit 3, the level sprite loader is
// Sprite Tool's or PIXI's (`JSL`/`JML` at $02:A963 and `JML` at $02:A866, the game's `AND #$0D`
// and `CMP #$E7`): a list entry with bit 3 of its first byte set (extra bit 2) and a number
// below $E0 is a custom sprite, shooter ($C0-$CF) or generator ($D0-$DF) whose code the C game
// can't run (smw_02.c LoadOneSprite leaves the shooters and generators out); bit 4, the item
// memory setting 3 fix (RomItemMemory3Fix); bit 5, the Walljump/Note Block Glitch Fix
// (RomWalljumpFix); bit 6, Chocolate Island 2's room switch is off (RomNoCi2Gimmick).
//
// RomCode: the bytes at ea are the pattern's: hex pairs, "??" any byte, "BK" a bank byte $00
// or $80 (FastROM). Reads past the ROM are no match.
static int HexDigit(char h) {
  return h <= '9' ? h - '0' : h - 'A' + 10;
}
static bool RomCode(Ctx *c, int64_t ea, const char *pat) {
  for (; pat[0] && pat[1]; pat += 2, ea++) {
    int v = RomByteOr(c, ea);
    if (v < 0)
      return false;
    if (pat[0] == 'B' && pat[1] == 'K' ? (v & 0x7f) != 0 :
        pat[0] != '?' && v != (HexDigit(pat[0]) << 4 | HexDigit(pat[1])))
      return false;
  }
  return true;
}
// The JSL at ea and its target, or -1.
static int64_t RomJslTarget(Ctx *c, int64_t ea) {
  int op = RomByteOr(c, ea), lo = RomByteOr(c, ea + 1), hi = RomByteOr(c, ea + 2), bank = RomByteOr(c, ea + 3);
  return op == 0x22 && lo >= 0 && hi >= 0 && bank >= 0 ? (int64_t)(bank << 16 | hi << 8 | lo) : -1;
}
// Lunar Magic's overworld ExAnimation (from 2.4x; 12 of the survey's hacks have the hooks, 9
// with animations): $04:8086 `JSL x : RTS` (the overworld load: the game's water tiles there),
// $04:80E0 `JSL x+$500 : RTS` (every frame: the game's tile animations there) and $00:A4E3
// `JSL x+$1F0 : RTS` (the NMI's upload). The same engine as a level's (lm.c, the slots
// $7F:C0C0..), started at the overworld load with the submap ($1F11 of the player $0DB3):
//   flags per submap `LDA long,x : AND #$FF : ORA $C00A` (x+$49; bits as a level's $03:FE00:
//   7 no palette flashes, 6 no game animations, 5/4 no local/global animations), the global
//   animations `LDA #$bb00 : BEQ : ... LDA #$aaaa` (x+$56 / x+$60) and the submap's 24-bit
//   pointer `LDA long+1,x` (x+$D5, 3 * submap; hi and bank 0: none), then the first 8 frames
//   uploaded at once. Two forms: the frame counter $14 (left at 8 after the load; the game's
//   animation code's `LDA $13` / `AND $13` changed to $14 too) or $13 (saved and put back,
//   $7F:C003 = $13 - 1); the game's tiles to VRAM $0750 or $7750
//   (LMOW's BG12NBA 0x77). lm_old.c plays it (LmOld_OwExanim*).
// Chunk "LMOX": uint8 version (1), uint8 the counter (0x13/0x14), uint16 the game tiles' VRAM
// address, uint32 the global pointer (0: none), uint8 flags[7], uint8 0, uint32 pointers[7].
static const char kOwExanimLoad[] =  // x, to the frame loop
  "E230AEB30DBC111F8BA27FDAABA9FF8D03C09C04C09C0AC0C23084039CF8C09CFAC09CC0C09CC7C09CCEC09CD5C09CDC"
  "C09CE3C09CEAC09CF1C0A9FFFFA23E009D80C0CACA10F9A603BF??????29FF000D0AC08D0AC0A900??F06585018D17C0"
  "A9????8500A00200ADFCC03700C8C817008DFCC0C8C8B700A20000C8C84A900CE22048B7009D70C068C220C8E8E01000"
  "90EB981865008D16C0A700AA29FF00F01F0A8D0EC08AEB29FF0085000A6500AABFC0BC??8D13C0BFC1BC??8D14C0800F"
  "9C16C09C17C09C0EC0A910000C0AC0A5030A6503AABF??????F06685018D01C0BF??????8500A00200ADFCC03700C8C8"
  "17008DFCC0C8C8B700A20000C8C84A900CE22048B7009D70C068C220C8E8E0100090EB981865008D00C0A700AA29FF00"
  "F01F0A8D0CC08AEB29FF0085000A6500AABFC0BC??8D10C0BFC1BC??8D11C0800F9C00C09C01C09C0CC0A920000C0AC0"
  "E230AD0AC0AB8940D011C230640364054B620600F413845C8C80??AF0AC07F4809C08F0AC07F";
static const char kOwExanimFrame[] =  // x+$500, to the slot parser's JSRs
  "8BA27FDAABA4??CC03C0D023C2209CC0C09CC7C09CCEC09CD5C09CDCC09CE3C09CEAC09CF1C0E2309C04C0AB64096B8C"
  "03C0AD0AC08940D023A9808D04C0A3018B48AB4B621000F41384A5??2907D0045CE680??5C2381??ABAD0AC02930C930"
  "D004AB64096BC2209CC0C09CC7C09CCEC09CD5C09CDCC09CE3C09CEAC09CF1C0891000D047A5??2907000ACD0EC0B037"
  "A8AE18C086028607AD16C08500A203C210860AE8B700F0135ADA1865008505984A69A0C0850820????FA7A9818691000"
  "A8E8CC0EC090DDAD0AC0E210892000D041A5??2907000ACD0CC0B036A8AE02C086028607AD00C08500A200C210640AB7"
  "00F0135ADA1865008505984A6980C0850820????FA7A9818691000A8E8CC0CC090DDE230AB64096B";
static const char kOwExanimNmi[] =  // x+$1F0: the game's tiles, slot 4's upload
  "0BC220A900435BA2808E1521A901188520A204AF03C07F1015A950??8D1621A9F60A85226424A9600185258E0B4218AF"
  "DCC07FF04F3028A88525AFE0C07F8522AFE1C07F8523AFDEC07F8D16218E0B4210326900018D162184258E0B4280250A";
static const char kOwExanimFlash[] =  // x+$4C2: the palette flashes after slot 3
  "E230AF0AC07F3028A96D8D2121A514291C4AAABD0CB68D2221BD0DB68D2221A97D8D2121BD1CB68D2221BD1DB68D22216B";

static void LmOwExanim(Ctx *c, Buf *rb, int *maxfb) {
  int64_t x = RomJslTarget(c, 0x48086);
  if (x < 0 || RomByteOr(c, 0x4808A) != 0x60 || RomJslTarget(c, 0x480E0) != x + 0x500 ||
      RomByteOr(c, 0x480E4) != 0x60 || RomJslTarget(c, 0xA4E3) != x + 0x1F0 || RomByteOr(c, 0xA4E7) != 0x60 ||
      (x & 0xffff) > 0xf800 || !RomCode(c, x, kOwExanimLoad) || !RomCode(c, x + 0x500, kOwExanimFrame) ||
      !RomCode(c, x + 0x1F0, kOwExanimNmi) || !RomCode(c, x + 0x4C2, kOwExanimFlash))
    return;
  int ctr = RomByteOr(c, x + 0x506);
  int64_t loop = x + 0x16B + 11;  // after LDA $7FC00A : PHA : ORA #$C0 : STA $7FC00A
  bool form14 = ctr == 0x14 && RomCode(c, loop, "6414"), form13 = ctr == 0x13 && RomCode(c, loop, "A513486413");
  static const int kCtrUses[4] = { 0x54B, 0x586, 0x5D2, 0x506 };
  for (int i = 0; i < 4; i++)
    if (RomByteOr(c, x + kCtrUses[i]) != ctr)
      form13 = form14 = false;
  // the game's animations it calls use the same counter (the $14 form changed them)
  if (!RomCode(c, 0x48101, "A5") || RomByteOr(c, 0x48102) != ctr || !RomCode(c, 0x4810C, "A5") ||
      RomByteOr(c, 0x4810D) != ctr || !RomCode(c, 0x4813A, "25") || RomByteOr(c, 0x4813B) != ctr)
    form13 = form14 = false;
  if (!form13 && !form14) {
    Warn(c, kAcFeature_ExAnim, "overworld ExAnimation: an unknown form of its code");
    return;
  }
  int64_t ptrs[8], sz;
  ptrs[0] = (int64_t)RomByteOr(c, x + 0x58) << 16 | Word(c, x + 0x61);  // the global animations
  if (!RomByteOr(c, x + 0x58))
    ptrs[0] = 0;
  int64_t flags = Get24(c, x + 0x4A), tab = Get24(c, x + 0xD6) - 1;
  uint8_t fl[8] = {0};
  for (int i = 0; i < 7; i++) {
    fl[i] = OldRomOk(c, flags + i, 1) ? RB(c, flags + i) : 0;
    ptrs[1 + i] = OldRomOk(c, tab + i * 3, 3) ? Get24(c, tab + i * 3) : 0;
    if (!(ptrs[1 + i] >> 8))
      ptrs[1 + i] = 0;  // hi and bank 0: none
  }
  for (int i = 0; i < 8; i++) {
    if (!ptrs[i])
      continue;
    if (!OldRomOk(c, ptrs[i], 8) || !TryExanimSize(c, ptrs[i], &sz)) {
      Warn(c, kAcFeature_ExAnim, "overworld ExAnimation %d: %s", i - 1, c->err ? c->err : "not in the ROM");
      ptrs[i] = 0;
      continue;
    }
    OldAddRange(c, rb, ptrs[i], ptrs[i] + sz);
    OldExanimRomSources(c, ptrs[i], rb);
    *maxfb = RB(c, ptrs[i] + 1) > *maxfb ? RB(c, ptrs[i] + 1) : *maxfb;
  }
  Buf *b = c->lm_ow_exanim_chunk = NewBuf(c);
  Put8(c, b, 1);
  Put8(c, b, (uint8_t)ctr);
  Put16(c, b, (uint16_t)Word(c, x + 0x1F0 + 0x1A));  // LDA #$0750 : STA $2116
  Put32(c, b, (uint32_t)ptrs[0]);
  PutBytes(c, b, fl, 8);
  for (int i = 0; i < 7; i++)
    Put32(c, b, (uint32_t)ptrs[1 + i]);
}

static void LmOwExanimChunk(Ctx *c, Buf *x) {
  if (!c->lm_ow_exanim_chunk)
    return;
  PutBytes(c, x, (const uint8_t *)"LMOX", 4);
  Put32(c, x, (uint32_t)c->lm_ow_exanim_chunk->n);
  PutBytes(c, x, c->lm_ow_exanim_chunk->p, c->lm_ow_exanim_chunk->n);
}

// The item memory setting 3 fix (very likely Lunar Magic's own: its code layout, only in hacks
// with levels that use setting 3, Lunar Magic 1.82-3.51): at
// $00:C058 (the routine that marks an item collected) `JSL : RTS` to `LDA $13BE : CMP #$03 :
// BEQ + : LDA $19F8,y : ORA $00C005,x : STA $19F8,y : + RTL`, and the four reads of the
// item memory in the level loader's coin / 1-up / dragon coin objects ($0D:A62B, $0D:A916,
// $0D:B318, $0D:B384, `LDY $0E : LDA ($08),y`) `JSL` to `LDA $13BE : CMP #$03 : BEQ + : LDY $0E :
// LDA ($08),y : RTL : + LDA #$00 : RTL`: setting 3 neither marks nor reads (the game's
// setting 3 reads $1B78-$1BF7, other RAM, and writes past its table).
static bool RomItemMemory3Fix(Ctx *c) {
  int64_t t = RomJslTarget(c, 0xC058);
  if (t < 0 || RomByteOr(c, 0xC05C) != 0x60 || !RomCode(c, t, "ADBE13C903F00AB9F8191F05C0BK99F8196B"))
    return false;
  static const int64_t kReads[4] = { 0xDA62B, 0xDA916, 0xDB318, 0xDB384 };
  for (int i = 0; i < 4; i++) {
    t = RomJslTarget(c, kReads[i]);
    if (t < 0 || !RomCode(c, t, "ADBE13C903F005A40EB1086BA9006B"))
      return false;
  }
  return true;
}
// The Walljump/Note Block Glitch Fix (lolcats439, v1.x; SMW Central, also in the Romhack Races
// base ROM, resources/patches/fixes/wall_jump_noteblock_clipping_fix.asm): the push out of a
// wall ($00:EA16, the end of the frame) moved to where the wall is found, so Mario's in-block
// frame that lets him wall-jump is gone. Hooks: $00:E9F6 the screen's side (`JSL : NOP`),
// $00:EA16 `BRA : NOP #10`, $00:EC7E a block's side (`JSL : NOP`), $00:ED1C big Mario in a
// one-block-high gap (`JSL : NOP #4` or `JSL : BRA $02 : NOP #2`); the four routines in the
// LoROM version (not SA-1's `$1933|$6000`), checked byte for byte with the JSR to their common
// push-out routine. Versions with other code (a level check, a RAM switch) are no match.
static bool RomWalljumpFix(Ctx *c) {
  int64_t side = RomJslTarget(c, 0xE9F6), block = RomJslTarget(c, 0xEC7E), big = RomJslTarget(c, 0xED1C);
  if (side < 0 || block < 0 || big < 0 || RomByteOr(c, 0xE9FA) != 0xea || RomByteOr(c, 0xEC82) != 0xea ||
      !RomCode(c, 0xEA16, "800AEAEAEAEAEAEAEAEAEAEA") ||
      !(RomCode(c, 0xED20, "EAEAEAEA") || RomCode(c, 0xED20, "8002"))) {
    return false;
  }
  if (!RomCode(c, block, "C911D008DAA67B1002A912FA04772903A8A50048A59629F08500A59829F0C500D00520????8027"
                         "DAA57729034AAAAD3319C900D00EA5772903C903D006C001D002A200A59429F01F11E9BK8594FA6885006B") ||
      !RomCode(c, side, "DABBBF0AE9BK0477FA20????6B") ||
      !RomCode(c, big, "A5772901D012C220C694E220A5772902F006C220C694E220A57729FC090985776B")) {
    return false;
  }
  int64_t push = (block & 0xff0000) | RomByteOr(c, block + 0x23) | RomByteOr(c, block + 0x24) << 8;
  return push == ((side & 0xff0000) | RomByteOr(c, side + 0x0A) | RomByteOr(c, side + 0x0B) << 8) &&
         RomCode(c, push, "A5772903F0122902DAAAC220A594187F0DE9BK8594E220FA60");
}

// Chocolate Island 2's room switch off: the level loader's `LDA $141A : BEQ : LDA $1425 : BNE :
// LDA $13BF : CMP #$24 : BNE : JSR $DAEF` ($05:DAD7) with a BRA over the JSR, `BRA $DAEB` at
// $05:DAE1 (JUMP, JUMP 1/2) or `BRA` for the `BNE` at $05:DAE6 (18 survey hacks: smwcp1/2, ysq,
// nsmw1/2, drmario..., very likely Lunar Magic's own): the ROM never runs $05:DAEF, which
// picks the room by the sublevel's item memory bits (setting 3 jumps into code).
static bool RomNoCi2Gimmick(Ctx *c) {
  return RomCode(c, 0x5DAD7, "AD1A14F00FAD2514D00A") &&
         (RomCode(c, 0x5DAE1, "8008") || RomCode(c, 0x5DAE1, "ADBF13C9248003"));
}

static void GameTablesChunk(Ctx *c, Buf *b) {
  Buf *x = NewBuf(c);
  for (size_t i = 0; i < sizeof(kGameTables) / sizeof(kGameTables[0]); i++) {
    uint8_t rom[sizeof(kGameTables[0].game)];
    GetArr(c, rom, kGameTables[i].addr, kGameTables[i].n);
    if (!memcmp(rom, kGameTables[i].game, kGameTables[i].n))
      continue;
    Put32(c, x, kGameTables[i].addr);
    Put32(c, x, kGameTables[i].n);
    PutBytes(c, x, rom, kGameTables[i].n);
    while (x->n & 3)
      Put8(c, x, 0);
  }
  if (x->n) {
    PutBytes(c, b, (const uint8_t *)"GTAB", 4);
    Put32(c, b, (uint32_t)x->n);
    PutBytes(c, b, x->p, x->n);
  }
  uint8_t flags = 0, demo = 0;
  if (RB(c, 0x9c6f) != 0x22 && RB(c, 0x9c82) == 0xea && RB(c, 0x9c83) == 0xa9)
    flags |= 1, demo = RB(c, 0x9c84);  // (0x22: Lunar Magic's own title demo hook)
  if (RB(c, 0x9f66) == 0x60)
    flags |= 2;
  if (RB(c, 0x4f2b6) == 0x9f && RB(c, 0x4f2b7) == 0x78 && RB(c, 0x4f2b8) == 0xc5 && RB(c, 0x4f2b9) == 0x7f)
    flags |= 4;
  if ((RB(c, 0x2a963) == 0x22 || RB(c, 0x2a963) == 0x5c) && RB(c, 0x2a866) == 0x5c)
    flags |= 8;
  if (RomItemMemory3Fix(c))
    flags |= 16;
  if (RomWalljumpFix(c))
    flags |= 32;
  if (RomNoCi2Gimmick(c))
    flags |= 64;
  if (flags) {
    PutBytes(c, b, (const uint8_t *)"GPAT", 4);
    Put32(c, b, 4);
    Put8(c, b, 1);
    Put8(c, b, flags);
    Put8(c, b, demo);
    Put8(c, b, 0);
  }
}

// Appends the extension to kLmFeatures' buffer when there's a chunk to put in it.
static void LmFeaturesExtension(Ctx *c, Buf *b) {
  Buf *x = NewBuf(c);
  PutBytes(c, x, (const uint8_t *)"LMX1", 4);
  Put16(c, x, c->info.lm_version > 0 && c->info.lm_version < 0x10000 ? c->info.lm_version : 0);
  Put16(c, x, 0);
  size_t head = x->n;
  if (c->lm)
    LmNewerL2Scroll(c, x);
  if (c->lm)
    LmNewerOwChunk(c, x);
  if (c->lm || c->lm_old)
    LmMidwayChunk(c, x);
  if (c->lm_old)
    LmOldChunk(c, x);
  if (c->lm_old)
    OldLevelXorChunk(c, x);
  LmOldExanimChunk(c, x);
  LmOwExanimChunk(c, x);
  if (c->lm_old || c->lm_no_destroy_hooks)
    OldOwChunk(c, x);
  GameTablesChunk(c, x);
  if (x->n > head)
    PutBytes(c, b, x->p, x->n);
}

static void CompileAll(Ctx *c, bool include_rom) {
  CheckLunarMagic(c);
  if (c->lenient)
    LenientSetup(c);
  if (c->lenient && RomUsesLz3(c))
    c->lz3 = true, c->lz3_scratch = NewBuf(c);
  if (c->lenient)
    c->decomp_xor = OldDecompXor(c);
  bool lm = c->lm;

  {
    uint8_t lo[50], hi[50], bank[50];
    GetArr(c, lo, 0xB992, 50), GetArr(c, hi, 0xB9c4, 50), GetArr(c, bank, 0xB9f6, 50);
    List l = NewList(c);
    for (int i = 0; i < 50; i++)
      ListAddCompData(c, &l, bank[i] << 16 | hi[i] << 8 | lo[i]);
    AddPacked(c, "kGraphicsPtrs", &l);
  }
  {
    Buf *b = NewBuf(c);
    DecompGfx(c, 0x80000 | Word(c, 0xB8D8), b);
    Add(c, "kGfx32", b);
    b = NewBuf(c);
    DecompGfx(c, 0x80000 | Word(c, 0xB88B), b);
    Add(c, "kGfx33", b);
  }
  {
    List l = NewList(c);
    ListAddEmpty(c, &l);
    for (int i = 1; i < 86; i++) {
      int64_t p = Get24(c, 0x84D0 + i * 3);
      if (c->lenient)
        LenientStripe(c, &l, p, "stripe image", i);
      else
        ListAddRom(c, &l, p, GetStripeLen(c, p));
    }
    AddPacked(c, "kLoadStripeImagePtrs", &l);
    l = NewList(c);
    for (int i = 0; i < 45; i++) {
      int64_t p = Get24(c, 0x59000 + i * 3);
      if (c->lenient)
        LenientStripe(c, &l, p, "layer 3 image", i);
      else
        ListAddRom(c, &l, p, GetStripeLen(c, p));
    }
    AddPacked(c, "kLayer3ImagePtrs", &l);
  }

  AddU8(c, "kSpcCreditsMusicBank", 0x3e400, 6624);
  AddU8(c, "kSpcLevelMusicBank", 0xEAED6, 16899);
  {
    Buf *b = NewBuf(c);
    GetBytes(c, b, 0xe8000, 6321);
    Put8(c, b, 0), Put8(c, b, 0);
    Add(c, "kSpcEngine", b);
  }
  AddU8(c, "kSpcSamples", 0xf8000, 28538);
  AddU8(c, "kSpcOverworldMusicBank", 0xe98b1, 5667);

  {
    int64_t n = 0, ea = c->lenient && c->lm ? LmNewerOwMap16(c, &n) : -1;
    if (ea >= 0)
      AddU16(c, "kMap16Data_OverworldLayer1", ea, (int)(n / 2)), c->lm_newer_ow_map16 = (uint32_t)ea;
    else
      AddU16(c, "kMap16Data_OverworldLayer1", 0x05d000, 772);
  }
  AddU16(c, "kMap16Data", 0xd8000, (0xA100 - 0x8000) / 2);
  AddU16(c, "kMap16Data_Castle", 0xdbc00, 712);
  AddU16(c, "kMap16Data_Rope", 0xdc800, 712);
  AddU16(c, "kMap16Data_Underground", 0xdd400, 712);
  AddU16(c, "kMap16Data_GhostHouse", 0xde300, 712);

  AddU16(c, "kGlobalPalettes_Sky", 0x00B0A0, 16);
  AddU16(c, "kGlobalPalettes_Background", 0x00B0B0, 96);
  AddU16(c, "kGlobalPalettes_Layer3", 0xB170, 16);
  AddU16(c, "kGlobalPalettes_Foreground", 0x00B190, 96);
  AddU16(c, "kGlobalPalettes_Objects", 0x00B250, 60);
  AddU16(c, "kPlayerPalettes", 0x00B2C8, 40);
  AddU16(c, "kGlobalPalettes_Sprites", 0x00B318, 84);
  AddU16(c, "kGlobalPalettes_YoshiBerry", 0x00B674, 21);
  AddU16(c, "kGlobalPalettes_Flashing", 0x00B60C, 16);

  AddU16(c, "kGlobalPalettes_OW_Objects", 0xB528, 42);
  AddU16(c, "kGlobalPalettes_OW_Sprites", 0xB57C, 56);
  AddU16(c, "kGlobalPalettes_B5EC", 0xB5EC, 16);
  AddU16(c, "kGlobalPalettes_OW_Areas", 0xB3D8, 168);
  AddU16(c, "kGlobalPalettes_OW_AreasPassed", 0xB732, 168);
  AddU16(c, "kGlobalPalettes_Bowser", 0xB69E, 56);
  AddU16(c, "kGlobalPalettes_Layer3Smasher", 0xB66C, 4);

  AddU8(c, "kGameMode1B_EndingCinema_Tilemaps", 0xC95C7, 1873);
  AddU16(c, "kGameMode1B_EndingCinema_RowPointers", 0xC9D18, 202);

  AddU8(c, "kLevelInfo_05F000", 0x5f000, 0x200);
  AddU8(c, "kLevelInfo_05F200", 0x5f200, 0x200);
  AddU8(c, "kLevelInfo_05F400", 0x5f400, 0x200);
  AddU8(c, "kLevelInfo_05F600", 0x5f600, 0x200);

  AddU8(c, "kLoadLevel_DATA_05D608", 0x5D608, 0x100);
  AddU8(c, "kDisplayMessage_DATA_05A5D9", 0x5A5D9, 2854);
  AddU8(c, "kOverworldLightningAndRandomCloudSpawning", 0x4F708, 128);
  AddU16(c, "kLevelNames", 0x4A0FC, 256);
  AddU8(c, "kLineGuideSpeedTableData", 0x7F9DB, 536);

  if (c->lm_old)
    OldLevelXor(c), OldGenTile(c), OldLevelCode(c);
  else if (c->lenient && c->lm)
    c->lm_extobj2 = LevelExtObj2(c);  // 3.x: lm.c's Lm_ExtendedObject reads them
  if (c->lenient && c->lm) {
    // Lunar Magic 3.x's objects 0x27 and 0x29 ($0D:F150, $0D:FF50 in the table at $0D:A455):
    // LDY #$01 : LDA [$65] : BIT #$C0 : BNE ...: 2 more bytes, or 3-5 (bits 7, 6 of the first,
    // bit 7 of the size: $0D:F1C0); restool.py counts 2 for 0x27 and none for 0x29. Each on
    // its own: 2.0x-2.2x have 0x27's code but 0x29 is still the game's (windows 2.01: levels
    // with 0x27's longer forms were cut short, the C code read on into the next level).
    int64_t p27 = Get24(c, 0xDA455 + 0x26 * 3) & 0x7fffff, p29 = Get24(c, 0xDA455 + 0x28 * 3) & 0x7fffff;
    c->lm_obj27 = (p27 & 0x8000) && BytesAre(c, p27, "\xa0\x01\xa7\x65\x89\xc0\xd0", 7);
    c->lm_obj29 = (p29 & 0x8000) && BytesAre(c, p29, "\xa0\x01\xa7\x65\x89\xc0\xd0", 7);
    // A custom normal object 0x2D with 2 more bytes (the Retry System's multiple midway object,
    // ObjecTool; jump, jumphalf, dram, akogare, omh...): a JML at $0D:A415 (the standard
    // objects' dispatch) to SEP #$30 : LDA $5A : CMP #$2D : BEQ (reads them at [$65];
    // smw_uberasm.c runs it).
    int64_t p2d = Get24(c, 0xDA416) & 0x7fffff;
    c->obj2d = RB(c, 0xDA415) == 0x5c && (p2d & 0x8000) && BytesAre(c, p2d, "\xe2\x30\xa5\x5a\xc9\x2d\xf0", 7);
  }
  AddPackedLevels(c, "kLevelData_Layer1", 0x5E000, 0x200, -1);
  AddPackedLevels(c, "kEntranceData_Layer1", 0x5d766, 6, -1);
  AddPackedLevels(c, "kChoclateIsland2_Layer1", 0x5DB08, 9, 6);
  AddPackedLevels(c, "kRollCallData_Layer1", 0xCAD58, 13, 0xc);

  AddPackedLevelBg(c, "kLevelData_Layer2", "kLevelData_Layer2_IsBg", 0x5E600, 0x200, kBgNone);
  AddPackedLevelBg(c, "kEntranceData_Layer2", "kEntranceData_Layer2_IsBg", 0x5d778, 6, kBgNone);
  AddPackedLevelBg(c, "kChoclateIsland2_Layer2", "kChoclateIsland2_Layer2_IsBg", 0x5DB2C, 9, kBgChoc);
  AddPackedLevelBg(c, "kRollCallData_Layer2", "kRollCallData_Layer2_IsBg", 0xCAD72, 13, kBgEnd);
  AddPackedLevelBg(c, "kBufferCreditsBackgrounds_Layer2", "kBufferCreditsBackgrounds_Layer2_IsBg",
                   0xc93c1, 7, kBgChoc);

  {  // add_sprites
    uint8_t banks[512];
    if (RB(c, 0x05D8F5) == 0x22)
      GetArr(c, banks, 0xef100, 512);
    else
      memset(banks, 7, sizeof(banks));
    Buf *rb = NewBuf(c);
    Reserve(c, rb, (0x200 + 1 + 9) * sizeof(Range));
    Range *rs = (Range *)rb->p;
    int n = 0;
    for (int i = 0; i < 0x200; i++) {
      int64_t ea = Word(c, 0x5ec00 + i * 2) | (int64_t)banks[i] << 16;
      if (c->lenient) {  // a list that can't be read: the empty list at $07:C3EE instead
        int64_t len = TrySpriteDataLen(c, ea);
        if (len < 0) {
          Warn(c, kAcFeature_Levels, "sprites %x: %s", i, c->err);
          c->info.skipped_levels++;
          c->empty_sprites[i] = true, banks[i] = 7;
        } else {
          rs[n].a = ea, rs[n].b = ea + len, n++;
        }
        continue;
      }
      rs[n].a = ea, rs[n].b = ea + SpriteDataLen(c, ea), n++;
    }
    rs[n].a = 0x7c3ee, rs[n].b = 0x7c3ee + SpriteDataLen(c, 0x7c3ee), n++;
    for (int i = 0; i < 9; i++) {
      int64_t ea = Word(c, 0x5DB1A + i * 2) | 0x70000;
      rs[n].a = ea, rs[n].b = ea + SpriteDataLen(c, ea), n++;
    }
    AddBlob(c, "kLvlSprBlob", rs, n);
    Buf *b = NewBuf(c);
    PutBytes(c, b, banks, 512);
    Add(c, "kLmSpritePtrBankByte", b);
  }

  AddU16(c, "kLoadLevel_SpriteDataPtrs", 0x5EC00, 0x200);
  for (int i = 0; i < 0x200; i++)  // lenient: lists that couldn't be read (add_sprites)
    if (c->empty_sprites[i])
      c->assets[c->n_assets - 1]->p[i * 2] = 0xee, c->assets[c->n_assets - 1]->p[i * 2 + 1] = 0xc3;
  AddU8(c, "kFileSelectText_EraseFile", 0x5B6FE, 203 + 204);
  AddU8(c, "kInitializeMode7TilemapsAndPalettes_TilemapData", 0x3D9DE, 912);

  // add_event_tile_entries
  DoU16(c, "kLayer2EventData_TileEntries", 0x4E49F, 0x4DD8D, 742, -1);
  DoU16(c, "kChangingLayer1OverworldTiles_Layer1TileLocation", 0x4EC8C, 0x4D85D, 112, -1);
  DoU16(c, "kOwEventProcess01_DestroyTileAnimation_DATA_04E587", 0x4EEC9, 0x4E587, 16, -1);
  if (DoU16(c, "kCheckIfDestroyTileEventIsActive_DATA_04E5B6", 0x4E69C, 0x4E5B6, 16, -1) &&
      (!c->lm_old || OldDestroyTileHooks(c))) {
    c->lm_flags |= kLmFeature_DestroyTileAnims;
    // 3.x without the hooks: the flag stays (the strict file is the script's), chunk "LOOW"
    // turns it off in lm.c (kLmOldOw_NoDestroyTileHooks)
    c->lm_no_destroy_hooks = c->lenient && !OldDestroyTileHooks(c);
  }
  DoU16(c, "kOwEventProcess01_DestroyTileAnimation_DATA_04D93D", 0x4EDB8, 0x4D93D, 112, -1);
  if (!(c->lm_old && OldSilentEventTiles(c))) {
  DoU8(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles", 0x4E9F4, 0x4E8E4, 44, -1);
  DoU8(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles_TileLayer", 0x4EA27, 0x4E910, 44, -1);
  DoU16(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles_TileNum", 0x4EA31 + 1, 0x4E994, 44, -1);
  DoU16(c, "kOwEventProcess07_SilentEventsAndEndOfEvent_SilentEventTiles_TilemapLocation", 0x4EA37 + 1, 0x4E93C, 44, -1);
  }
  AddU8(c, "kOwDestruction_TileToIdx_04E5A7", 0x4e5a7, 5);
  AddU8(c, "kOwDestruction_TopTile_04E5AC", 0x4e5ac, 5);
  AddU8(c, "kOwDestruction_BottomTile_04E5B1", 0x4e5b1, 5);
  DoU8(c, "kOwDestruction_TriggerEvent_04E5D6", 0x4E67C, 0x4e5d6, 16, -1);

  LENIENT_TRY(c, kAcFeature_EventStuff)
  {  // add_eventstuff
    Buf *r1 = NewBuf(c), *r2 = NewBuf(c), *r3 = NewBuf(c), *r4 = NewBuf(c);
    if (RB(c, 0x4E9F7) == 0x22) {
      c->lm_flags |= kLmFeature_EventStuff;
      int64_t p = Get24(c, 0x4E9F8);
      int64_t q = Get24(c, p - 0x8008 + 0x8014 + 1);
      GetWords(c, r1, q, RatsSize(c, q) / 2);
      q = Get24(c, p - 0x8008 + 0x8029 + 1);
      GetWords(c, r2, q, RatsSize(c, q) / 2);
      q = Get24(c, p - 0x8008 + 0x802F + 1);
      GetWords(c, r3, q, RatsSize(c, q) / 2);
      q = Get24(c, p - 0x8008 + 0x803B + 1);
      GetBytes(c, r4, q, RatsSize(c, q));
      if (c->lm_old)
        OldEventStuffFlags(c, p);
    }
    Add(c, "kLmEventStuff1", r1);
    Add(c, "kLmEventStuff2", r2);
    Add(c, "kLmEventStuff3", r3);
    Add(c, "kLmEventStuff4", r4);
  }
  LENIENT_FALLBACK(c, "overworld events")
    AddEmpty(c, "kLmEventStuff1"), AddEmpty(c, "kLmEventStuff2");
    AddEmpty(c, "kLmEventStuff3"), AddEmpty(c, "kLmEventStuff4");
  LENIENT_END

  DoU8(c, "kOverworldLayer2EventTilemap_Tiles", 0x4EAF5, 0xc8000, 3328, -1);
  {
    int64_t p = Word(c, 0x4DC72) | (int64_t)RB(c, 0x4DC79) << 16;
    AddU8(c, "kLoadOverworldLayer2AndEventsTilemaps_OverworldLayer2Tilemap", p, RleOfSizeLen(c, p, 0x2000));
    p = Word(c, 0x4DC8d) | (int64_t)RB(c, 0x4DC79) << 16;
    AddU8(c, "kLoadOverworldLayer2AndEventsTilemaps_OverworldLayer2Tilemap_Prop", p, RleOfSizeLen(c, p, 0x2000));
  }
  DoU8(c, "kOverworldLayer2EventTilemap_Prop", 0x4DD45, 0xC8D00, 1642, 0x4DD4a);
  AddU8(c, "kLoadOverworldLayer1AndEvents_DATA_0CF7DF", 0xCF7DF, 0x800);

  {
    Buf *b = NewBuf(c);
    if (include_rom) {
      b->owned = false;
      b->p = (uint8_t *)c->rom, b->n = c->rom_size;
    }
    Add(c, "kRom", b);
  }

  AddU8(c, "kUpdateLevelName_LevelNameStrings", 0x49ac5, 460);
  AddU8(c, "kGameMode25_ShowEnemyRollcallScreen_TileData", 0xCAF11, 1681);

  LENIENT_TRY(c, kAcFeature_Palettes)
  {
    List l = NewList(c);
    if (lm && Get24(c, 0xef577) == 0xf58320) {
      for (int i = 0; i < 0x200; i++) {
        int64_t pp = Get24(c, 0xEF600 + i * 3);
        if (pp)
          ListAddRom(c, &l, pp, 0x202);
        else
          ListAddEmpty(c, &l);
      }
    }
    AddPacked(c, "kLmPalettes", &l);
  }
  LENIENT_FALLBACK(c, "level palettes")
    AddEmpty(c, "kLmPalettes");
  LENIENT_END

  AddU8(c, "kPlayerGFXRt_HeadTilePointerIndex", 0xE00C, 192);
  AddU8(c, "kPlayerGFXRt_BodyTilePointerIndex", 0xE0CC, 192);
  AddU8(c, "kLvlInitialFlags", 0x5DDA0, 96);
  AddU8(c, "kLoadOverworldSprites_SpriteSlotData", 0x4F625, 65);
  AddU8(c, "kChangingLayer1OverworldTiles_TilesThatChange", 0x4DA1D, 22);
  AddU8(c, "kChangingLayer1OverworldTiles_TilesToBecome", 0x4DA33, 22);
  AddU8(c, "kOverworldEventProcess01_DestroyTileAnimation_DATA_04EE7A", 0x4EE7A, 48);
  AddU16(c, "kLevelTileAnimations_FrameData", 0x5B999, 208);
  AddU8(c, "kSetPlayerPose_WalkingPoseCount", 0xDC78, 4);
  AddU8(c, "kDrawLoadingLetters_TileData", 0x90d1, 52);
  AddU8(c, "kDrawLoadingLetters_TileData_BottomTiles", 0x9105, 52);
  AddU8(c, "kDrawLoadingLetters_TileData_TopProp", 0x9139, 52);
  AddU8(c, "kDrawLoadingLetters_TileData_BottomProp", 0x916A, 52);
  AddU16(c, "kOwTileAnimations_WaterTileNumbers", 0x48000, 3);
  AddU16(c, "kOwTileAnimations_TileNumbers", 0x48006, 64);

  LENIENT_TRY(c, kAcFeature_StarPipe)
  if (c->lm_old && OldStarPipeWarp(c)) {
  } else if (RB(c, 0x48509) == 0x22) {  // add_star_pipe_warp
    int64_t p = Get24(c, 0x4850a);
    int64_t n = Word(c, p + 0xe00f - 0xdfff) / 2;
    AddU16(c, "kOwStarPipeWarp_SrcX_048431", Get24(c, p + 0xe016 - 0xdfff), n);
    AddU16(c, "kOwStarPipeWarp_SrcY_048467", Get24(c, p + 0xe026 - 0xdfff), n);
    if (RB(c, 0x48566) != 0x22)
      Throw(c, "star pipe warp: unknown code at 0x048566");
    p = Get24(c, 0x48567);
    AddU16(c, "kOwStarPipeWarp_DstX_04849D", Get24(c, p + 0xe04b - 0xe03f), n);
    AddU16(c, "kOwStarPipeWarp_DstY_0484D3", Get24(c, p + 0xe05d - 0xe03f), n);
  } else {
    AddU16(c, "kOwStarPipeWarp_SrcX_048431", 0x48431, 27);
    AddU16(c, "kOwStarPipeWarp_SrcY_048467", 0x48467, 27);
    AddU16(c, "kOwStarPipeWarp_DstX_04849D", 0x4849d, 27);
    AddU16(c, "kOwStarPipeWarp_DstY_0484D3", 0x484d3, 27);
  }
  LENIENT_FALLBACK(c, "star / pipe warps")
    AddU16(c, "kOwStarPipeWarp_SrcX_048431", 0x48431, 27);
    AddU16(c, "kOwStarPipeWarp_SrcY_048467", 0x48467, 27);
    AddU16(c, "kOwStarPipeWarp_DstX_04849D", 0x4849d, 27);
    AddU16(c, "kOwStarPipeWarp_DstY_0484D3", 0x484d3, 27);
  LENIENT_END

  AddU16(c, "kOwLevelsForcedMusicChange_048D74", 0x48d74, 11);
  AddU8(c, "kOwSubmapMusic_048D8A", 0x48d8a, 7);
  AddU16(c, "kOw_KoopaKidTeleportXYPos_048E49", 0x48e49, 6);
  AddU8(c, "kOwTriggerSaveTiles_048F7F", 0x48f7f, 8);
  AddU16(c, "kOwNoAutoMoveLevels_04906C", 0x4906c, 6);
  AddU8(c, "kOwHardcodedPathLevel_049078", 0x49078, 10);
  AddU16(c, "kOwHardcodedPathChocolateIsland2_049082", 0x49082, 2);
  AddU8(c, "kOwHardcodedPathTiles_049086", 0x49086, 68);
  AddU8(c, "kOwHardcodedPathDirs_0490CA", 0x490ca, 68);
  AddU8(c, "kOwHardcodedPathStartIndex_04910E", 0x4910e, 10);
  AddU8(c, "kOwExitLevelTiles_049426", 0x49426, 10);
  AddU16(c, "kUpdateLevelName_DATA_049C91", 0x49c91, 31);
  AddU16(c, "kUpdateLevelName_DATA_049CCF", 0x49ccf, 15);
  AddU16(c, "kUpdateLevelName_DATA_049CED", 0x49ced, 13);
  AddU8(c, "kOwExitSource_049964", 0x49964, 70);
  AddU8(c, "kOwExitDest_0499AA", 0x499aa, 70);
  AddU8(c, "kOwExitExtra_0499F0", 0x499f0, 28);
  AddU16(c, "kOwExitLayerPosition_049A0C", 0x49a0c, 12);
  AddU8(c, "kOwUnknownTableA_From_04A03C", 0x4a03c, 24);
  AddU16(c, "kOwUnknownTableA_Alpha_04A054", 0x4a054, 24);
  AddU16(c, "kOwUnknownTableA_XY_04A084", 0x4a084, 48);
  AddU8(c, "kOwUnknownTableA_Direction_04A0E4", 0x4a0e4, 24);
  AddU8(c, "kOwDirectionAfterBeatingLevel_04D678", 0x4d678, 113);
  AddU8(c, "kOwSubmapTileset_04DC02", 0x4dc02, 7);
  AddU16(c, "kLayer2EventData_Ptrs_04E359", 0x4e359, 121);

  if (RB(c, 0x5dd80) != 0xff)
    AddU8(c, "kLmInitSaveData", 0x05DDA0, 96);
  else
    AddEmpty(c, "kLmInitSaveData");
  AddU8(c, "kInitializeSaveData_InitialOWPlayerPos", 0x9EF0, 22);
  AddU16(c, "kOWSpr07_Smoke_DATA_04FC1E", 0x4FC1E, 4);
  AddU16(c, "kLoadOverworldSprites_SubmapBooXPosOffset", 0x4F666, 3);
  AddU16(c, "kLoadOverworldSprites_SubmapBooYPosOffset", 0x4F66C, 3);
  AddU8(c, "kLoadLevelHeader_LevelMusicTable", 0x584DB, 8);
  {
    Buf *b = NewBuf(c);
    GetBytes(c, b, 0xC9A7, 8);
    Put8(c, b, RB(c, 0xCA0C));
    Put8(c, b, RB(c, 0xCA13));
    Add(c, "kLevelsThatTriggerCutscenes", b);
  }

  ExGfx(c, "kLmExgfx", 0xFF600, 128);
  LENIENT_TRY(c, kAcFeature_ExGfx)
    ExGfx(c, "kLmSuperExgfx", c->lm_old ? OldSuperExgfx(c) : Get24(c, 0xFF937), 0x1000 - 0x100);
  LENIENT_FALLBACK(c, "Super ExGFX")
    AddEmpty(c, "kLmSuperExgfx");
  LENIENT_END
  {
    Buf *b = NewBuf(c);
    if (lm) {
      GetBytes(c, b, 0xFF200, 1024);
      while (b->n && b->p[b->n - 1] == 0)
        b->n--;
    }
    Add(c, "kLmGraphicsRemapped", b);
  }

  LENIENT_TRY(c, kAcFeature_LoadLevel)
  if (c->lm_old)
    OldLoadLevel(c);
  else
  {  // add_load_level_stuff
    bool ll = RB(c, 0x5D9A1) == 0x22;
    int64_t p = Get24(c, 0x6F624);
    if (ll && p != 0xffffff)
      (c->full_act_as ? AddActAsTable : AddU16)(c, "kLmModifyMap16Ids", p, 4096);
    else
      AddEmpty(c, "kLmModifyMap16Ids");
    if (ll) {
      AddU8(c, "kLm5DE00", 0x5DE00, 512);
      AddU8(c, "kLm6FC00", 0x6FC00, 512);
      AddU8(c, "kLm6FE00", 0x6FE00, 512);
    } else {
      AddEmpty(c, "kLm5DE00"), AddEmpty(c, "kLm6FC00"), AddEmpty(c, "kLm6FE00");
    }
    p = ll ? Get24(c, Get24(c, 0x5D9A2) + 0x10BBDF - 0x10BB83) : 0;
    if (p != 0)
      AddU8(c, "kLm10B8BC", p, 512);
    else
      AddEmpty(c, "kLm10B8BC");
    if (ll) {
      AddU8(c, "kLmLevelData3FE00", 0x3FE00, 512);
      AddU8(c, "kLmLevelData5DC85", Get24(c, 0x5DC86), 512);
      AddU8(c, "kLmLevelData5DC8A", Get24(c, 0x5DC8B), 512);
      AddU8(c, "kLm5FE00", Get24(c, 0x5DC81), 512);
      AddU8(c, "kLevelInfo_05F800", Get24(c, 0xde191), 0x200);
      AddU8(c, "kLevelInfo_05FA00", Get24(c, 0xde198), 0x200);
      AddU8(c, "kLevelInfo_05FC00", Get24(c, 0xde19f), 0x200);
      c->lm_flags |= kLmFeature_LoadLevel;
    } else {
      AddEmpty(c, "kLmLevelData3FE00");
      AddEmpty(c, "kLmLevelData5DC85");
      AddEmpty(c, "kLmLevelData5DC8A");
      AddU8(c, "kLm5FE00", 0x5fe00, 0x200);
      AddU8(c, "kLevelInfo_05F800", 0x5f800, 0x200);
      AddU8(c, "kLevelInfo_05FA00", 0x5fa00, 0x200);
      AddU8(c, "kLevelInfo_05FC00", 0x5fc00, 0x200);
    }
  }
  LENIENT_FALLBACK(c, "level settings")
    AddEmpty(c, "kLmModifyMap16Ids");
    AddEmpty(c, "kLm5DE00"), AddEmpty(c, "kLm6FC00"), AddEmpty(c, "kLm6FE00");
    AddEmpty(c, "kLm10B8BC");
    AddEmpty(c, "kLmLevelData3FE00");
    AddEmpty(c, "kLmLevelData5DC85");
    AddEmpty(c, "kLmLevelData5DC8A");
    AddU8(c, "kLm5FE00", 0x5fe00, 0x200);
    AddU8(c, "kLevelInfo_05F800", 0x5f800, 0x200);
    AddU8(c, "kLevelInfo_05FA00", 0x5fa00, 0x200);
    AddU8(c, "kLevelInfo_05FC00", 0x5fc00, 0x200);
  LENIENT_END

  if (c->lm_old)
    OldMap16(c);
  else
  {  // add_lm_map16
    int64_t arr[9] = {0};
    if (lm) {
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
    }
    static const char *const kNames[9] = {"kMap16_0", "kMap16_1", "kMap16_2", "kMap16_3", "kMap16_4",
                                          "kMap16_5", "kMap16_6", "kMap16_7", "kMap16_TS"};
    for (int i = 0; i < 9; i++)
      AddU16(c, kNames[i], arr[i], RatsSize(c, arr[i]) / 2);
  }

  LENIENT_TRY(c, kAcFeature_ExAnim)
  {  // level exanimation
    Buf *lvl = NewBuf(c);
    Range *rs = NULL;
    int n = 0;
    if (c->lm_old && lm && RB(c, 0x0583AD) == 0x22 && OldExanim16(c, Get24(c, 0x583AE), lvl, &rs, &n)) {
      // Lunar Magic 1.6x's format (assets_compile_lmold.h)
    } else if (lm && RB(c, 0x0583AD) == 0x22) {
      int64_t hook = Get24(c, 0x583AE);
      if (!BytesAre(c, hook, "\xe2\x30\x8b\xa2", 4))
        Throw(c, "the Exanim format is wrong (save the hack in Lunar Magic 3.33)");
      int64_t exanim_ptr = Get24(c, (0x10C24E - 0x10C164) + hook);
      Buf *rb = NewBuf(c);
      Reserve(c, rb, 512 * sizeof(Range));
      rs = (Range *)rb->p;
      int last = 0;
      for (int i = 0; i < 512; i++) {
        int64_t p = Get24(c, exanim_ptr + i * 3);
        int64_t sz = 0;
        if ((p & 0x8000) && c->lenient && !TryExanimSize(c, p, &sz))
          {  // the level without its animations
          Warn(c, kAcFeature_ExAnim, "ExAnimation %x: %s", i, c->err);
          p = 0, c->info.skipped_exanims++;
        }
        int64_t v = (p & 0x8000) == 0 ? 0 : p;
        Pack24(c, lvl, v);
        if (v)
          last = i + 1;
        if (p & 0x8000) {
          if (!c->lenient)
            sz = ExanimSize(c, p);
          rs[n].a = p, rs[n].b = p + sz, n++;
        }
      }
      lvl->n = last * 3;  // remove_trail_zero
      if (c->lenient)  // the global animations, the alternate graphics (assets_compile_lmold.h)
        OldExanimExtras(c, hook, lvl, &rs, &n);
      c->lm_flags |= kLmFeature_Exanim;
    }
    Add(c, "kLmLvlExAnim", lvl);
    AddBlob(c, "kLmExanimBlob", rs, n);
  }
  LENIENT_FALLBACK(c, "ExAnimation")
    AddEmpty(c, "kLmLvlExAnim");
    AddBlob(c, "kLmExanimBlob", NULL, 0);
  LENIENT_END

  c->lm_flags |= lm ? kLmFeature_LmEnabled : 0;
  if (BytesAre(c, 0xA149, "\xea\xea\xea\xea", 4))
    c->lm_flags |= kLmFeature_SkipOverworldDecompress;
  else if (!BytesAre(c, 0xA149, "\x22\x00\xFC\x0E", 4) && !BytesAre(c, 0xA149, "\x22\x28\xBA\x00", 4))
    Throw(c, "unknown overworld code at 0x00A149");
  c->lm_flags |= RB(c, 0x480D0) == 0x60 ? kLmFeature_OverworldTiles4bpp : 0;
  c->lm_flags |= RB(c, 0xA5E1) == 0xea ? kLmFeature_Copy512colors : 0;
  c->lm_flags |= RB(c, 0xAF71) == 0x22 ? kLmFeature_WeirdPalette : 0;
  c->lm_flags |= RB(c, 0xEF570) != 0xc2 ? kLmFeature_SkipLoadPaletteHook : 0;
  c->lm_flags |= !BytesAre(c, 0xAA6B, "\x22\x28\xBA\x00", 4) ? kLmFeature_GfxUpload : 0;
  c->lm_flags |= RB(c, 0xAACE) == 0x10 ? kLmFeature_4bppgfx : 0;
  c->lm_flags |= RB(c, 0x05B15D) == 0xea ? kLmFeature_DontSetYposForIntroMarch : 0;
  c->lm_flags |= RB(c, 0x5855C) == 0x8d ? kLmFeature_MusicRegTweak : 0;
  c->lm_flags |= RB(c, 0xa045) == 0x22 ? kLmFeature_TideWaterTweak : 0;
  c->lm_flags |= RB(c, 0x194B6) == 0x5c ? kLmFeature_EnemyCollTweak : 0;
  c->lm_flags |= !BytesAre(c, 0xA149, "\x22\x28\xBA\x00", 4) ? kLmFeature_Ow4bppGfx : 0;
  c->lm_flags |= RB(c, 0xa0a0) == 0xea ? kLmFeature_DontResetOwPlayersMap : 0;
  c->lm_flags |= RB(c, 0xAA8D) != 0x08 ? kLmFeature_NonStdGfxAA8D : 0;
  c->lm_flags |= RB(c, 0x58E24) == 0x8f ? kLmFeature_TimerTweaks : 0;
  c->lm_flags |= RB(c, 0x3BA26) == 0 ? kLmFeature_NoDefaultSavePrompts : 0;
  c->lm_hacks |= Get24(c, 0xA2A1) != 0x86F122 ? kHack_Walljump : 0;
  if (c->lm_old)
    OldMenuFlags(c), OldIntroFlags(c);

  LENIENT_TRY(c, kAcFeature_OwPalette)
  {  // add_custom_ow_palette
    Buf *b = NewBuf(c);
    if (RB(c, 0xAD32) == 0x22) {
      c->lm_flags |= kLmFeature_OwPalette;
      int64_t p = Get24(c, 0xAD33) - 0x10813F;
      int64_t q = (int64_t)RB(c, p + 0x10815D) << 16 | Word(c, p + 0x108151);
      GetBytes(c, b, q, RatsSize(c, q));
    }
    Add(c, "kLmOverworldPal", b);
  }
  LENIENT_FALLBACK(c, "overworld palettes")
    AddEmpty(c, "kLmOverworldPal");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_Message)
  {  // add_custom_display_message
    bool flag = RB(c, 0x5B1A3) == 0x22;
    c->lm_flags |= flag ? kLmFeature_CustomDisplayMessage : 0;
    if (flag) {
      AddRatsU8(c, "kLmDisplayMessage_Tab0", Get24(c, 0x3BC0B));
      AddU16(c, "kLmDisplayMessage_3BC7F", 0x3BC7F, 8);
      AddU16(c, "kLmDisplayMessage_3BE80", 0x3BE80, 192);
    } else {
      AddEmpty(c, "kLmDisplayMessage_Tab0");
      AddEmpty(c, "kLmDisplayMessage_3BC7F");
      AddEmpty(c, "kLmDisplayMessage_3BE80");
    }
    Buf *b = NewBuf(c);
    if (flag) {
      static const int kAddrs[5] = {0x3BB9A, 0x3BBA1, 0x3BBA6, 0x3BBAB, 0x3BBB0};
      for (int i = 0; i < 5; i++) {
        if (RB(c, kAddrs[i]) != 0xe0)
          Throw(c, "display message: unknown code at 0x%06x", kAddrs[i]);
        Put8(c, b, RB(c, kAddrs[i] + 1));
      }
    }
    Add(c, "kLmDisplayMessage_Tab1", b);
  }
  LENIENT_FALLBACK(c, "message boxes")
    AddEmpty(c, "kLmDisplayMessage_Tab0");
    AddEmpty(c, "kLmDisplayMessage_3BC7F");
    AddEmpty(c, "kLmDisplayMessage_3BE80");
    AddEmpty(c, "kLmDisplayMessage_Tab1");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_TitleDemo)
  // add_custom_title_screen
  c->lm_flags |= RB(c, 0x9c6f) == 0x22 ? kLmFeature_CustomTitleScreenDemo : 0;
  if (c->lm_flags & kLmFeature_CustomTitleScreenDemo)
    AddRatsU8(c, "kLmTitleScreenMoves", Get24(c, Get24(c, 0x9c70) + 0x10F6B0 - 0x10F68D) - 2);
  else
    AddEmpty(c, "kLmTitleScreenMoves");
  LENIENT_FALLBACK(c, "title screen demo")
    AddEmpty(c, "kLmTitleScreenMoves");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_LevelNames)
  // add_level_names_patch
  c->lm_flags |= RB(c, 0x48E81) == 0x22 ? kLmFeature_LevelNamesPatch : 0;
  if (c->lm_flags & kLmFeature_LevelNamesPatch)
    AddRatsU8(c, "kLmLevelNamesPatch", Get24(c, 0x3BB57));
  else
    AddEmpty(c, "kLmLevelNamesPatch");
  LENIENT_FALLBACK(c, "level names")
    AddEmpty(c, "kLmLevelNamesPatch");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_Overworld)
  if (c->lm_old && OldOverworld(c)) {
  } else {  // add_overworld
    Buf *b = NewBuf(c);
    if (RB(c, 0x4d813) == 0x5c)
      GetCompData(c, b, (int64_t)RB(c, 0x4d808) << 16 | Word(c, 0x4d803));
    Add(c, "kOwLayer1AndEvents", b);
    b = NewBuf(c);
    if (RB(c, 0x4d832) == 0x5c)
      GetCompData(c, b, (int64_t)RB(c, 0x4d827) << 16 | Word(c, 0x4d822));
    Add(c, "kOwLayer1AndEvents2", b);
  }
  LENIENT_FALLBACK(c, "overworld")
    AddEmpty(c, "kOwLayer1AndEvents"), AddEmpty(c, "kOwLayer1AndEvents2");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_LvlInfo)
  if (c->lm_old && RB(c, 0xA140) != 0x22 && OldLvlInfo(c)) {
    // 1.6x-2.2x: in 3.33's form
  } else if (lm && RB(c, 0xA140) == 0x22) {
    c->lm_lvl_info_addr_other = (uint32_t)((int64_t)RB(c, 0xFFAC2) << 16 | Word(c, 0xFFAB9));
    c->lm_lvl_info_addr = (uint32_t)Get24(c, 0xFF7FF);
    AddU16(c, "kLmLvlInfo", c->lm_lvl_info_addr, (512 + 8) * 16);
  } else {
    AddEmpty(c, "kLmLvlInfo");
  }
  LENIENT_FALLBACK(c, "level graphics settings")
    c->lm_lvl_info_addr = c->lm_lvl_info_addr_other = 0;
    AddEmpty(c, "kLmLvlInfo");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_Map16Bg)
  {  // add_custom_map16_bg
    List l = NewList(c);
    int64_t old_n = 0, old_ea = OldBgMap16(c, &old_n);
    if (old_ea >= 0) {  // 1.6x: the game's background Map16, moved
      ListAddRom(c, &l, old_ea, old_n);
      c->lm_old_flags |= kLmOld_BgMap16Moved;
    } else if (lm) {
      int last = 0;
      for (int i = 0; i < 16; i++) {
        int64_t p = Get24(c, 0xEFD50 + i * 3);
        if (c->lm_old && p == 0xffffff)
          p = 0;  // 1.6x: no background Map16 table ($0E:FD50 all $FF)
        if (p) {
          int64_t n = 0x8000 - (p & 0x7fff);
          ListAddRom(c, &l, p, n);
          if (n > 0)
            last = i + 1;
        } else {
          ListAddEmpty(c, &l);
        }
      }
      l.spans->n = last * 8;
    }
    AddPacked(c, "kLmCustomMap16Bg", &l);
  }
  LENIENT_FALLBACK(c, "background Map16")
    AddEmpty(c, "kLmCustomMap16Bg");
  LENIENT_END

  LENIENT_TRY(c, kAcFeature_SprExtraSize)
  {  // add_sprite_extra_size
    Buf *b = NewBuf(c);
    if (lm) {
      int64_t p = Get24(c, 0xef30c);
      if (p != 0xffffff)
        GetBytes(c, b, p, 1024);
    }
    Add(c, "kLmSprExtraSize", b);
  }
  LENIENT_FALLBACK(c, "sprite sizes")
    AddEmpty(c, "kLmSprExtraSize");
  LENIENT_END

  {
    Buf *b = NewBuf(c);
    Put32(c, b, c->lm_flags);
    Put32(c, b, c->lm_lvl_info_addr);
    Put32(c, b, c->lm_lvl_info_addr_other);
    Put32(c, b, c->lm_hacks);
    if (c->lenient)
      LmFeaturesExtension(c, b);
    Add(c, "kLmFeatures", b);
  }
}

// write_assets_to_file
static uint8_t *WriteFile(Ctx *c, size_t *length) {
  static const uint8_t kSig[] = {kAssets_Sig};
  _Static_assert(sizeof(kSig) == 48, "kAssets_Sig: 16 bytes + SHA-256");
  if (c->n_assets != kNumberOfAssets)
    Throw(c, "%d assets made, smw_assets.h has %d", c->n_assets, kNumberOfAssets);
  size_t key_len = 0;
  for (int i = 0; i < c->n_assets; i++)
    key_len += strlen(c->names[i]) + 1;
  size_t total = 48 + 32 + 8 + 4 * c->n_assets + key_len;
  for (int i = 0; i < c->n_assets; i++)
    total = ((total + 3) & ~(size_t)3) + c->assets[i]->n;
  // Before the output: the buffers that aren't assets (decompressed graphics, lists and
  // other work) freed, the assets' spare capacity given back. They were as big as the
  // assets themselves: SMWCP1's peak went from 17.3 MB (with the 7.3 MB output) to 10.4
  // (the work before this point). The console's heap must hold this next to the ROM.
  for (int i = 0; i < c->n_bufs; i++) {
    Buf *b = c->bufs[i];
    if (!b->owned || !b->p)
      continue;
    bool asset = false;
    for (int j = 0; j < c->n_assets && !asset; j++)
      asset = c->assets[j] == b;
    if (!asset || !b->n) {
      free(b->p);
      c->heap_now -= b->cap;
      b->p = NULL, b->n = b->cap = 0;
    } else if (b->n < b->cap) {
      uint8_t *p = realloc(b->p, b->n);  // (shrinks in place)
      if (p) {
        c->heap_now -= b->cap - b->n;
        b->p = p, b->cap = b->n;
      }
    }
  }
  uint8_t *out = calloc(1, total ? total : 1);
  if (!out)
    OutOfMemory(c);
  if (c->heap_now + total > c->heap_peak)
    c->heap_peak = c->heap_now + total;
  uint8_t *p = out;
  memcpy(p, kSig, 48), p += 48 + 32;
#define W32(v) (p[0] = (uint8_t)(v), p[1] = (uint8_t)((v) >> 8), p[2] = (uint8_t)((v) >> 16), \
                p[3] = (uint8_t)((uint32_t)(v) >> 24), p += 4)
  W32(c->n_assets);
  W32(key_len);
  for (int i = 0; i < c->n_assets; i++)
    W32(c->assets[i]->n);
#undef W32
  for (int i = 0; i < c->n_assets; i++) {
    size_t n = strlen(c->names[i]) + 1;
    memcpy(p, c->names[i], n), p += n;
  }
  for (int i = 0; i < c->n_assets; i++) {
    p = out + (((size_t)(p - out) + 3) & ~(size_t)3);
    if (c->assets[i]->n)
      memcpy(p, c->assets[i]->p, c->assets[i]->n);
    p += c->assets[i]->n;
  }
  *length = total;
  return out;
}

static uint8_t *Run(Ctx *c, bool include_rom, size_t *length) {
  if (setjmp(c->top))
    return NULL;
  CompileAll(c, include_rom);
  uint8_t *out = WriteFile(c, length);
  if (c->err && c->err_size)
    c->err[0] = 0;  // TryLevel may have left a message
  return out;
}

static uint8_t *CompileOnce(const uint8_t *rom, size_t rom_size, bool include_rom, bool lenient,
                            bool full_act_as, size_t *length, AssetsCompileInfo *info,
                            char *err, size_t err_size) {
  Ctx *c = calloc(1, sizeof(Ctx));
  if (!c) {
    if (err && err_size)
      snprintf(err, err_size, "out of memory");
    return NULL;
  }
  if ((rom_size & 0x7fff) == 0x200)  // SMC header
    rom += 0x200, rom_size -= 0x200;
  c->rom = rom, c->rom_size = rom_size;
  c->lenient = lenient;
  c->full_act_as = full_act_as;
  c->err = err, c->err_size = err_size;
  if (!err || !err_size)
    c->err = c->errbuf, c->err_size = sizeof(c->errbuf);
  c->jb = &c->top;
  if (err && err_size)
    err[0] = 0;
  uint8_t *out = Run(c, include_rom, length);
  if (info)
    *info = c->info, info->lunar_magic = c->lm, info->lz3 = c->lz3, info->heap_peak = c->heap_peak;
  for (int i = 0; i < c->n_bufs; i++) {
    if (c->bufs[i]->owned)
      free(c->bufs[i]->p);
    free(c->bufs[i]);
  }
  free(c->bufs);
  free(c);
  return out;
}

// The lenient mode is the lenient pass (LenientSetup), the strict pass only where that one
// refuses. On every ROM the strict mode converts, the lenient pass gives the strict file but
// for what only it adds (kLmFeatures' "LMX1" chunks: Lunar Magic options a 3.33 hack can have
// too, such as the intro level's save; the longer kLmModifyMap16Ids) or refuses it (SA-1):
// tools/assets-check.sh, tools/assets-compile/dat-diff.py.
uint8_t *AssetsCompile(const uint8_t *rom, size_t rom_size, bool include_rom, bool lenient,
                       size_t *length, AssetsCompileInfo *info,
                       char *err, size_t err_size) {
  AssetsCompileInfo i0;
  uint8_t *out = NULL;
  if (lenient)
    out = CompileOnce(rom, rom_size, include_rom, true, true, length, &i0, err, err_size);
  if (!out) {
    char e0[200] = "";
    if (lenient && err && err_size)
      snprintf(e0, sizeof(e0), "%s", err);  // the lenient pass's reason, if both refuse
    out = CompileOnce(rom, rom_size, include_rom, false, lenient, length, &i0, err, err_size);
    if (!out && e0[0])
      snprintf(err, err_size, "%s", e0);
  }
  if (info)
    *info = i0;
  return out;
}

uint8_t *AssetsCompileLenientPass(const uint8_t *rom, size_t rom_size, bool include_rom,
                                  size_t *length, AssetsCompileInfo *info,
                                  char *err, size_t err_size) {
  return CompileOnce(rom, rom_size, include_rom, true, true, length, info, err, err_size);
}
