// Luigi's All-Stars graphics from the Super Mario All-Stars + Super Mario World ROM,
// on the console: the C version of assets/extract_luigi.py (same output, byte for byte;
// tools/luigi-check.sh). The format of luigi_assets.dat is in that script's docstring.
#ifndef SMW_LUIGI_EXTRACT_H_
#define SMW_LUIGI_EXTRACT_H_

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

// Both known ROMs (Europe, USA) are 2.5 MB; a file may have a 512-byte copier header.
#define LUIGI_ALLSTARS_ROM_SIZE 0x280000

// The file sizes worth looking at (cheap test before reading a file).
bool LuigiExtract_IsRomSize(uint64_t file_size);
// The game title in the ROM's internal header matches a known All-Stars + World ROM.
// `header` is the file's bytes from 0x7FC0 (after a copier header) on, at least 21 of them.
bool LuigiExtract_IsRomTitle(const uint8_t *header);
// The name of the known ROM with that title ("... (USA)", "... (Europe)"), or NULL: what
// the file says it is (the picker's label); LuigiExtract_KnownRom checks it.
const char *LuigiExtract_RomNameFromTitle(const uint8_t *header);
// The name of the known ROM with this content (copier header allowed), or NULL.
const char *LuigiExtract_KnownRom(const uint8_t *rom, size_t size);
// luigi_assets.dat made from the ROM (copier header allowed); malloc'd, NULL on error
// (the reason in err). Doesn't check the SHA-1: any ROM whose code matches works.
uint8_t *LuigiExtract_Run(const uint8_t *rom, size_t size, size_t *out_size,
                          char *err, size_t err_size);

#endif  // SMW_LUIGI_EXTRACT_H_
