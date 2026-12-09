// Luigi's All-Stars graphics from the Super Mario All-Stars + Super Mario World ROM: the C
// version of assets/extract_luigi.py, so the console can make luigi_assets.dat itself
// (luigi_extract.h; plain C, no libctru: tools/luigi-check.sh builds it on PC). It follows the script step by step (same searches, same checks,
// same output byte for byte: tools/luigi-check.sh); see the script for what each step
// reads and why. Every read is bounds-checked: a bad file gives an error, never a crash.
#include "luigi_extract.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "sha1.h"

static const struct {
  const char *sha1, *name, *title;
} kKnownRoms[] = {
  { "be560f0a8de05e432b34be768198ef3defb13cb6", "Super Mario All-Stars + Super Mario World (Europe)",
    "MARIO_ALLSTARS+WORLD " },
  { "d245e41a2b590f7d63666b0772cbddfb26f254a2", "Super Mario All-Stars + Super Mario World (USA)",
    "ALL_STARS + WORLD    " },
};

enum { kGfx32Base = 0x2000 };  // RAM address of GFX32 ($7E:2000); tile pointers are relative to it

typedef struct Ctx {
  const uint8_t *d;  // the ROM, without a copier header
  size_t n;
  char *err;
  size_t err_size;
  bool failed;
} Ctx;

static bool Fail(Ctx *c, const char *fmt, ...) {
  if (!c->failed && c->err && c->err_size) {
    va_list va;
    va_start(va, fmt);
    vsnprintf(c->err, c->err_size, fmt, va);
    va_end(va);
  }
  c->failed = true;
  return false;
}

static void StripHeader(const uint8_t **rom, size_t *size) {
  if ((*size & 0x7fff) == 0x200)
    *rom += 0x200, *size -= 0x200;
}

bool LuigiExtract_IsRomSize(uint64_t file_size) {
  return file_size == LUIGI_ALLSTARS_ROM_SIZE || file_size == LUIGI_ALLSTARS_ROM_SIZE + 0x200;
}

const char *LuigiExtract_RomNameFromTitle(const uint8_t *header) {
  for (size_t i = 0; i < sizeof(kKnownRoms) / sizeof(kKnownRoms[0]); i++)
    if (!memcmp(header, kKnownRoms[i].title, 21))
      return kKnownRoms[i].name;
  return NULL;
}

bool LuigiExtract_IsRomTitle(const uint8_t *header) {
  return LuigiExtract_RomNameFromTitle(header) != NULL;
}

const char *LuigiExtract_KnownRom(const uint8_t *rom, size_t size) {
  StripHeader(&rom, &size);
  uint8_t digest[20];
  char hex[41];
  Sha1_Digest(rom, size, digest);
  Sha1_ToHex(digest, hex);
  for (size_t i = 0; i < sizeof(kKnownRoms) / sizeof(kKnownRoms[0]); i++)
    if (!strcmp(hex, kKnownRoms[i].sha1))
      return kKnownRoms[i].name;
  return NULL;
}

// ---------------------------------------------------------------------------
// Byte patterns: the script's regular expressions. Each element is a byte, or one of:
enum {
  ANY = -1,       // any byte (regex '.')
  B85_8F = -2,    // 0x85 or 0x8F (the pointer rows $0D85 / $0D8F)
};

static bool Match(const uint8_t *d, size_t n, size_t pos, const int16_t *pat, size_t len) {
  if (pos > n || len > n - pos)
    return false;
  for (size_t i = 0; i < len; i++) {
    uint8_t b = d[pos + i];
    if (pat[i] == ANY || pat[i] == b || (pat[i] == B85_8F && (b == 0x85 || b == 0x8f)))
      continue;
    return false;
  }
  return true;
}

// All non-overlapping matches in d[from, to) (regex findall/finditer). Returns how many
// there are; the first `max` positions go to hits.
static int FindAll(const uint8_t *d, size_t from, size_t to, const int16_t *pat, size_t len,
                   size_t *hits, int max) {
  int count = 0;
  for (size_t p = from; p + len <= to;) {
    if (Match(d, to, p, pat, len)) {
      if (count < max)
        hits[count] = p;
      count++;
      p += len;
    } else {
      p++;
    }
  }
  return count;
}

#define PAT(...) (const int16_t[]){ __VA_ARGS__ }, sizeof((const int16_t[]){ __VA_ARGS__ }) / sizeof(int16_t)

static uint32_t Ea(size_t off) {  // SNES address of a LoROM file offset
  return (uint32_t)((off / 0x8000) << 16 | 0x8000 | (off % 0x8000));
}

// File offset of SNES address ea, with n bytes there that don't cross a bank.
static bool Off(Ctx *c, uint32_t ea, size_t n, size_t *off) {
  if (!(ea & 0x8000))
    return Fail(c, "$%06X is not in ROM", ea);
  if ((ea & 0xffff) + n > 0x10000)
    return Fail(c, "$%06X+%zX crosses a bank", ea, n);
  size_t o = ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff);
  if (o > c->n || n > c->n - o)
    return Fail(c, "$%06X is past the end of the ROM", ea);
  *off = o;
  return true;
}

static uint16_t Le16(const uint8_t *p) {
  return p[0] | p[1] << 8;
}

static const char kNotAllStars[] = "Is this Super Mario All-Stars + Super Mario World?";

// ---------------------------------------------------------------------------
// Luigi's player upload (find_upload_routine and its two layouts)

typedef struct Upload {
  uint32_t routine;  // SNES address
  uint8_t bank;
  uint16_t add;
  int slots;
} Upload;

// Europe: returns 1 found, 0 not this layout, -1 error.
static int FindUploadHook(Ctx *c, Upload *u) {
  size_t hit[1];
  if (FindAll(c->d, 0, c->n, PAT(0xc2, 0x20, 0xad, 0xb3, 0x0d, 0x29, 0xff, 0x00, 0xf0, ANY,
                                 0xa9, ANY, ANY, 0xa2, ANY, 0x86, 0x02), hit, 1) != 1)
    return 0;
  size_t start = hit[0];
  u->add = Le16(c->d + start + 11);
  u->bank = c->d[start + 14];
  size_t end = start + 0x100 < c->n ? start + 0x100 : c->n;
  size_t rows[3];
  int nrows = FindAll(c->d, start, end, PAT(0xb9, B85_8F, 0x0d, 0xae, 0xb3, 0x0d, 0xf0, ANY,
                                            0xc0, ANY, 0xb0, ANY, 0x65, 0x00), rows, 3);
  if (nrows != 2 || c->d[rows[0] + 1] == c->d[rows[1] + 1] || c->d[rows[0] + 9] != c->d[rows[1] + 9]) {
    Fail(c, "unexpected Luigi upload routine at $%06X", Ea(start));
    return -1;
  }
  u->slots = c->d[rows[0] + 9] / 2;  // Y steps by 2 per pointer entry
  u->routine = Ea(start);
  return 1;
}

// USA: returns 1 found, 0 not this layout, -1 error.
static int FindUploadLuigiOnly(Ctx *c, Upload *u) {
  size_t hit[1];
  if (FindAll(c->d, 0, c->n, PAT(0x18, 0x69, ANY, ANY, 0x8d, 0x22, 0x43, 0xa0, ANY, 0x8c, 0x24, 0x43,
                                 0x8e, 0x0b, 0x42, 0xa9, 0x00, 0x60, 0x8d, 0x16, 0x21), hit, 1) != 1)
    return 0;
  size_t start = hit[0];
  u->add = Le16(c->d + start + 2);
  u->bank = c->d[start + 8];
  size_t end = start + 0x100 < c->n ? start + 0x100 : c->n;
  size_t rows[3], banks[5];
  int nrows = FindAll(c->d, start, end, PAT(0xb9, B85_8F, 0x0d, 0x69, ANY, ANY, 0x8d, 0x22, 0x43,
                                            0xa9, 0x40, 0x00, 0x8d, 0x25, 0x43, 0x8e, 0x0b, 0x42,
                                            0xc8, 0xc8, 0xc0, ANY, 0xd0), rows, 3);
  int nbanks = FindAll(c->d, start, end, PAT(0xa0, ANY, 0x8c, 0x24, 0x43), banks, 5);
  bool ok = nrows == 2 && c->d[rows[0] + 1] != c->d[rows[1] + 1] &&
            c->d[rows[0] + 21] == c->d[rows[1] + 21] && nbanks == 4;
  for (int i = 0; ok && i < 2; i++)
    ok = Le16(c->d + rows[i] + 4) == u->add;
  for (int i = 0; ok && i < 4; i++)
    ok = c->d[banks[i] + 1] == (i & 1 ? 0x7e : u->bank);
  if (!ok) {
    Fail(c, "unexpected Luigi upload routine at $%06X", Ea(start));
    return -1;
  }
  u->slots = c->d[rows[0] + 21] / 2;  // Y steps by 2 per pointer entry
  u->routine = Ea(start);
  return 1;
}

static bool FindUploadRoutine(Ctx *c, Upload *u) {
  Upload a, b;
  int ra = FindUploadHook(c, &a);
  if (ra < 0)
    return false;
  int rb = FindUploadLuigiOnly(c, &b);
  if (rb < 0)
    return false;
  if (ra + rb != 1)
    return Fail(c, "Luigi player-upload routine: found %d candidates. %s", ra + rb, kNotAllStars);
  *u = ra ? a : b;
  // It must be called (JSL), or this is not the routine the game uses.
  uint8_t jsl[4] = { 0x22, u->routine & 0xff, (u->routine >> 8) & 0xff, u->routine >> 16 };
  for (size_t p = 0; p + 4 <= c->n; p++)
    if (!memcmp(c->d + p, jsl, 4))
      return true;
  return Fail(c, "no JSL to the Luigi upload routine at $%06X", u->routine);
}

// ---------------------------------------------------------------------------
// The ending's Peach-kiss tile: LDA $0DB3; BEQ; LDA $0301,y; DEC A x n (Europe) or
// SEC; SBC #n (USA) (or INC A x n / CLC; ADC #n); STA $0301,y.

// Length of a match at p (0: none), and the offset it gives.
static size_t MatchPeach(const uint8_t *d, size_t n, size_t p, int *dy) {
  if (!Match(d, n, p, PAT(0xad, 0xb3, 0x0d, 0xf0, ANY, 0xb9, 0x01, 0x03)))
    return 0;
  size_t q = p + 8;
  if (q >= n)
    return 0;
  uint8_t op = d[q];
  size_t k;
  if (op == 0x3a || op == 0x1a) {
    for (k = 0; q + k < n && d[q + k] == op; k++) {}
    *dy = op == 0x3a ? -(int)k : (int)k;
  } else if ((op == 0x38 && q + 1 < n && d[q + 1] == 0xe9) || (op == 0x18 && q + 1 < n && d[q + 1] == 0x69)) {
    if (q + 2 >= n)
      return 0;
    k = 3;
    *dy = op == 0x38 ? -(int)d[q + 2] : (int)d[q + 2];
  } else {
    return 0;
  }
  if (!Match(d, n, q + k, PAT(0x99, 0x01, 0x03)))
    return 0;
  return 8 + k + 3;
}

static bool FindPeachOffset(Ctx *c, int *dy) {
  int count = 0;
  for (size_t p = 0; p < c->n;) {
    int v;
    size_t len = MatchPeach(c->d, c->n, p, &v);
    if (len) {
      if (count++ == 0)
        *dy = v;
      p += len;
    } else {
      p++;
    }
  }
  if (count != 1)
    return Fail(c, "Peach-kiss tweak: expected 1 match in the ROM, found %d. %s", count, kNotAllStars);
  if (*dy < -128 || *dy > 127)
    return Fail(c, "Peach-kiss tile Y offset %d out of range", *dy);
  return true;
}

// ---------------------------------------------------------------------------
// The ROM's own GFX32 (Mario), decompressed (decompress_gfx32, util.decomp)

typedef struct Out {
  uint8_t *p;
  size_t n, cap;
} Out;

static bool Put(Ctx *c, Out *o, uint8_t b) {
  if (o->n == o->cap)
    return Fail(c, "GFX32 decompresses to more than %zu bytes", o->cap);
  o->p[o->n++] = b;
  return true;
}

typedef struct Reader {
  Ctx *c;
  uint32_t ea;
} Reader;

static bool Next(Reader *r, uint8_t *b) {
  size_t off;
  if (!Off(r->c, r->ea, 1, &off))
    return false;
  *b = r->c->d[off];
  r->ea++;
  if ((r->ea & 0xffff) == 0)
    r->ea += 0x8000;
  return true;
}

static bool Decompress(Ctx *c, uint32_t ea, bool offset_is_be, Out *o) {
  Reader r = { c, ea };
  for (;;) {
    uint8_t b, x, y;
    if (!Next(&r, &b))
      return false;
    if (b == 0xff)
      return true;
    unsigned cmd, lx;
    if ((b & 0xe0) != 0xe0) {
      lx = b & 0x1f;
      cmd = b & 0xe0;
    } else {
      cmd = (b << 3) & 0xe0;
      if (!Next(&r, &x))
        return false;
      lx = (b & 3) << 8 | x;
    }
    lx++;
    if (cmd == 0x00) {  // literal
      for (; lx; lx--)
        if (!Next(&r, &x) || !Put(c, o, x))
          return false;
    } else if (cmd & 0x80) {  // copy from the output so far
      if (!Next(&r, &x) || !Next(&r, &y))
        return false;
      size_t offs = offset_is_be ? (size_t)(x << 8 | y) : (size_t)(y << 8 | x);
      for (; lx; lx--, offs++) {
        if (offs >= o->n)
          return Fail(c, "GFX32: LZ copy from past the output");
        if (!Put(c, o, o->p[offs]))
          return false;
      }
    } else if (!(cmd & 0x40)) {  // fill with a byte
      if (!Next(&r, &x))
        return false;
      for (; lx; lx--)
        if (!Put(c, o, x))
          return false;
    } else if (!(cmd & 0x20)) {  // fill with a word (an odd length ends with its first byte)
      if (!Next(&r, &x) || !Next(&r, &y))
        return false;
      for (; lx; lx -= 2) {
        if (!Put(c, o, x))
          return false;
        if (lx == 1)
          break;
        if (!Put(c, o, y))
          return false;
      }
    } else {  // increasing bytes
      if (!Next(&r, &x))
        return false;
      for (; lx; lx--, x++)
        if (!Put(c, o, x))
          return false;
    }
  }
}

static bool DecompressGfx32(Ctx *c, Out *o) {
  size_t hits[2];
  static const int16_t kLoader[] = { 0xc2, 0x10, 0xa0, ANY, ANY, 0x84, 0x8a, 0xa9, ANY, 0x85, 0x8c,
                                     0xa0, 0x00, 0x20, 0x84, 0x00, 0xa9, 0x7e, 0x85, 0x02 };
  int count = FindAll(c->d, 0, c->n, kLoader, sizeof(kLoader) / sizeof(kLoader[0]), hits, 2);
  if (count != 1)
    return Fail(c, "GFX32/33 loader: expected 1 match in the ROM, found %d. %s", count, kNotAllStars);
  uint8_t bank = c->d[hits[0] + 8];
  size_t end = hits[0] + sizeof(kLoader) / sizeof(kLoader[0]);
  size_t tail_end = end + 0x60 < c->n ? end + 0x60 : c->n;
  size_t k;
  if (FindAll(c->d, end, tail_end, PAT(0xa9, 0x00, 0x80, 0x85, 0x8a), &k, 1) < 1)
    return Fail(c, "GFX32 address not found in the loader");
  if (end + 3 > c->n || c->d[end] != 0x20)
    return Fail(c, "no decompressor call after the GFX32/33 loader");
  uint32_t dec = (Ea(end) & 0xff0000) | c->d[end + 1] | c->d[end + 2] << 8;
  size_t dec_off;
  if (!Off(c, dec, 0x100, &dec_off))
    return false;
  // JSR read; XBA; JSR read; [XBA]; TAX; PHY; PLB; LDA [$00],y: the optional XBA makes
  // the copy offset little-endian (Europe); without it, SMW's big-endian order (USA).
  int found = 0;
  bool little = false;
  const uint8_t *w = c->d + dec_off;
  for (size_t p = 0; p + 12 <= 0x100;) {
    size_t len = 0;
    if (w[p] == 0x20 && w[p + 3] == 0xeb && w[p + 4] == 0x20 && w[p + 5] == w[p + 1] &&
        w[p + 6] == w[p + 2]) {
      size_t q = p + 7 + (w[p + 7] == 0xeb);
      if (Match(w, 0x100, q, PAT(0xaa, 0x5a, 0x9b, 0xb7, 0x00))) {
        if (found++ == 0)
          little = w[p + 7] == 0xeb;
        len = q + 5 - p;
      }
    }
    p += len ? len : 1;
  }
  if (found != 1)
    return Fail(c, "LZ copy command not found in the decompressor at $%06X", dec);
  return Decompress(c, (uint32_t)bank << 16 | 0x8000, !little, o);
}

// ---------------------------------------------------------------------------

uint8_t *LuigiExtract_Run(const uint8_t *rom, size_t size, size_t *out_size,
                          char *err, size_t err_size) {
  StripHeader(&rom, &size);
  Ctx c = { rom, size, err, err_size, false };
  if (err && err_size)
    err[0] = 0;
  Upload u;
  Out mario = { malloc(0x10000), 0, 0x10000 };
  uint8_t *out = NULL;
  int peach_dy = 0;
  if (!mario.p) {
    Fail(&c, "out of memory");
    goto done;
  }
  if (!FindUploadRoutine(&c, &u) || !DecompressGfx32(&c, &mario))
    goto done;
  if (mario.n % 32) {
    Fail(&c, "GFX32 is %zX bytes, not whole 4bpp tiles", mario.n);
    goto done;
  }
  uint32_t src = (uint32_t)u.bank << 16 | ((kGfx32Base + u.add) & 0xffff);
  size_t luigi_off;
  if (!Off(&c, src, mario.n, &luigi_off) || !FindPeachOffset(&c, &peach_dy))
    goto done;
  const uint8_t *luigi = rom + luigi_off;

  // Sanity: Luigi's copy shares the non-body tiles (cape, items...) with Mario's GFX32
  // and has his own body tiles. Anything else means the address is wrong.
  size_t tiles = mario.n / 32, same = 0;
  for (size_t t = 0; t < tiles; t++)
    same += !memcmp(mario.p + t * 32, luigi + t * 32, 32);
  if (!(tiles / 5 <= same && same <= tiles * 9 / 10)) {
    Fail(&c, "the Luigi graphics don't look like a GFX32 variant");
    goto done;
  }

  // 'SMWLUIGI', version 1, 2 chunks: 'GFX ' (Luigi's GFX32), 'INFO' (slots, kiss Y, 0).
  size_t gfx_padded = (mario.n + 3) & ~(size_t)3;
  size_t n = 16 + 8 + gfx_padded + 8 + 4;
  out = calloc(1, n);
  if (!out) {
    Fail(&c, "out of memory");
    goto done;
  }
  uint8_t *p = out;
  memcpy(p, "SMWLUIGI\x01\0\0\0\x02\0\0\0", 16), p += 16;
  memcpy(p, "GFX ", 4);
  for (int i = 0; i < 4; i++)
    p[4 + i] = (uint8_t)(mario.n >> (i * 8));
  memcpy(p + 8, luigi, mario.n), p += 8 + gfx_padded;
  memcpy(p, "INFO\x04\0\0\0", 8);
  p[8] = (uint8_t)u.slots, p[9] = (uint8_t)(int8_t)peach_dy;
  *out_size = n;

done:
  free(mario.p);
  return c.failed ? (free(out), NULL) : out;
}
