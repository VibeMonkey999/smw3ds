// SHA-1 (FIPS 180-4), for recognising ROMs by their checksum (src/sha1.h).
#include "sha1.h"

#include <string.h>

static uint32_t Rol(uint32_t x, int n) {
  return (x << n) | (x >> (32 - n));
}

static void Sha1_Block(uint32_t h[5], const uint8_t *p) {
  uint32_t w[80];
  for (int i = 0; i < 16; i++)
    w[i] = (uint32_t)p[i * 4] << 24 | (uint32_t)p[i * 4 + 1] << 16 |
           (uint32_t)p[i * 4 + 2] << 8 | p[i * 4 + 3];
  for (int i = 16; i < 80; i++)
    w[i] = Rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
  uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
  for (int i = 0; i < 80; i++) {
    uint32_t f, k;
    if (i < 20)
      f = (b & c) | (~b & d), k = 0x5A827999;
    else if (i < 40)
      f = b ^ c ^ d, k = 0x6ED9EBA1;
    else if (i < 60)
      f = (b & c) | (b & d) | (c & d), k = 0x8F1BBCDC;
    else
      f = b ^ c ^ d, k = 0xCA62C1D6;
    uint32_t t = Rol(a, 5) + f + e + k + w[i];
    e = d, d = c, c = Rol(b, 30), b = a, a = t;
  }
  h[0] += a, h[1] += b, h[2] += c, h[3] += d, h[4] += e;
}

void Sha1_Init(Sha1 *s) {
  static const uint32_t kInit[5] = { 0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476, 0xC3D2E1F0 };
  memcpy(s->h, kInit, sizeof(kInit));
  s->length = 0;
  s->used = 0;
}

void Sha1_Update(Sha1 *s, const void *data, size_t size) {
  const uint8_t *p = data;
  s->length += size;
  if (s->used) {
    size_t n = 64 - s->used < size ? 64 - s->used : size;
    memcpy(s->block + s->used, p, n);
    s->used += n, p += n, size -= n;
    if (s->used < 64)
      return;
    Sha1_Block(s->h, s->block);
    s->used = 0;
  }
  for (; size >= 64; p += 64, size -= 64)
    Sha1_Block(s->h, p);
  memcpy(s->block, p, size);
  s->used = size;
}

void Sha1_Final(Sha1 *s, uint8_t digest[20]) {
  uint64_t bits = s->length * 8;
  uint8_t pad[72] = { 0x80 };
  size_t n = (s->used < 56 ? 56 : 120) - s->used;
  for (int i = 0; i < 8; i++)
    pad[n + i] = (uint8_t)(bits >> (56 - i * 8));
  Sha1_Update(s, pad, n + 8);
  for (int i = 0; i < 20; i++)
    digest[i] = (uint8_t)(s->h[i / 4] >> (24 - (i % 4) * 8));
}

void Sha1_Digest(const void *data, size_t size, uint8_t digest[20]) {
  Sha1 s;
  Sha1_Init(&s);
  Sha1_Update(&s, data, size);
  Sha1_Final(&s, digest);
}

void Sha1_ToHex(const uint8_t digest[20], char hex[41]) {
  static const char kHex[] = "0123456789abcdef";
  for (int i = 0; i < 20; i++)
    hex[i * 2] = kHex[digest[i] >> 4], hex[i * 2 + 1] = kHex[digest[i] & 15];
  hex[40] = 0;
}
