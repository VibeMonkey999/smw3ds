// smw_assets.dat from the player's own Super Mario World (USA) ROM.
//
// The ROM is recognized by its CRC-32 (with or without an SMC header) and converted by the
// C version of compile_resources.py (assets_compile.c, also used for ROM hacks), in strict
// mode with the ROM inside: the same bytes as `restool.py` makes on a PC
// (tools/assets-check.sh). Nothing from the game is in the program or the build; until
// 2026-12-09 a patch made from the ROM (smw_assets.bps) did this job.
#include "assets_rom.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "assets_compile.h"

enum {
  kRomSize = 0x80000,
};

uint32 AssetsCrc32(const uint8 *p, size_t n) {
  static uint32 table[256];
  if (!table[1]) {
    for (uint32 i = 0; i < 256; i++) {
      uint32 c = i;
      for (int k = 0; k < 8; k++)
        c = (c >> 1) ^ (0xEDB88320u & -(c & 1));
      table[i] = c;
    }
  }
  uint32 crc = 0xFFFFFFFFu;
  while (n--)
    crc = (crc >> 8) ^ table[(crc ^ *p++) & 0xff];
  return ~crc;
}

bool AssetsIsUsaRom(const uint8 *rom, size_t rom_size) {
  if ((rom_size & 0x7fff) == 0x200)  // SMC header
    rom += 0x200, rom_size -= 0x200;
  return rom_size == kRomSize && AssetsCrc32(rom, rom_size) == kSmwUsaRomCrc32;
}

// The game's LZ2 format (DecompressTo in smw_00.c), with every read and write checked.
// Returns the decompressed size, 0 on bad data. (Also the menu font's, ui_3ds.c: a hack's
// graphics are untrusted.)
size_t Lz2Decompress(const uint8 *src, const uint8 *src_end, uint8 *dst,
                            size_t dst_cap) {
  size_t n = 0;
  for (;;) {
    if (src >= src_end)
      return 0;
    uint8 tag = *src++;
    if (tag == 0xff)
      return n;
    uint8 cmd = tag & 0xe0;
    size_t len;
    if (cmd == 0xe0) {
      if (src >= src_end)
        return 0;
      cmd = (tag << 3) & 0xe0;
      len = ((tag & 3) << 8 | *src++) + 1;
    } else {
      len = (tag & 0x1f) + 1;
    }
    if (len > dst_cap - n)
      return 0;
    if (cmd == 0x00) {             // literal
      if ((size_t)(src_end - src) < len)
        return 0;
      memcpy(dst + n, src, len);
      src += len, n += len;
    } else if (cmd & 0x80) {       // copy from earlier output
      if (src_end - src < 2)
        return 0;
      size_t from = src[0] << 8 | src[1];
      src += 2;
      if (from >= n)
        return 0;
      while (len--)
        dst[n++] = dst[from++];
    } else {
      if (src >= src_end)
        return 0;
      uint8 b = *src++;
      if (cmd == 0x20) {           // fill
        memset(dst + n, b, len);
        n += len;
      } else if (cmd == 0x40) {    // fill with a 16-bit pattern
        if (src >= src_end)
          return 0;
        uint8 b2 = *src++;
        for (size_t i = 0; i < len; i++)
          dst[n++] = i & 1 ? b2 : b;
      } else {                     // 0x60: increasing bytes
        while (len--)
          dst[n++] = b++;
      }
    }
  }
}

uint8 *AssetsFromRom(const uint8 *rom, size_t rom_size, size_t *length, const char **error) {
  if ((rom_size & 0x7fff) == 0x200)  // SMC header
    rom += 0x200, rom_size -= 0x200;
  if (rom_size != kRomSize) {
    *error = "Not Super Mario World (USA): wrong size.";
    return NULL;
  }
  if (AssetsCrc32(rom, rom_size) != kSmwUsaRomCrc32) {
    *error = "Not Super Mario World (USA), or a changed copy.";
    return NULL;
  }
  static char err[160];
  AssetsCompileInfo info;
  uint8 *data = AssetsCompile(rom, rom_size, true, false, length, &info, err, sizeof(err));
  if (!data)
    *error = !strcmp(err, "out of memory") ? "Out of memory." : err;
  return data;
}
