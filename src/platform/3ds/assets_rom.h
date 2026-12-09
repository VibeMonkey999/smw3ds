// smw_assets.dat from the player's own Super Mario World (USA) ROM (assets_rom.c).
// Plain C, no libctru.
#pragma once
#include <stdbool.h>
#include <stddef.h>
#include "../../types.h"

// Super Mario World (USA) without a copier header: its well-known CRC-32.
#define kSmwUsaRomCrc32 0xB19ED489u

// CRC-32 (zlib's).
uint32 AssetsCrc32(const uint8 *p, size_t n);

// The unmodified USA ROM, with or without a 512-byte SMC header.
bool AssetsIsUsaRom(const uint8 *rom, size_t rom_size);

// Super Mario World (USA), with or without a 512-byte SMC header. Returns the assets file
// (malloc'd, *length bytes), or NULL with a message in *error.
uint8 *AssetsFromRom(const uint8 *rom, size_t rom_size, size_t *length, const char **error);

// The game's LZ2 format with every read and write checked: the decompressed size, 0 on
// bad data or more than dst_cap bytes.
size_t Lz2Decompress(const uint8 *src, const uint8 *src_end, uint8 *dst, size_t dst_cap);
