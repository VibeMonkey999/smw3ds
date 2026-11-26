// Glitch fidelity: ROM bytes for table reads past the end of a table (see
// SMW_ROM_TABLE in smw_rtl.h and docs/CHEATS.md). Only built with SMW_GLITCH_FIDELITY.
//
// The ROM comes from smw_assets.dat (kRom), which restool.py fills from your own
// ROM unless it's run with --no-include-rom. Without it these reads give 0.
#include "types.h"
#include "smw_rtl.h"
#include "assets/smw_assets.h"

#ifdef SMW_GLITCH_FIDELITY

uint8 SmwRomByte(uint32 snes_addr) {
  // LoROM: banks of 32 KB at $8000-$FFFF. Anything else isn't ROM (the SNES would read
  // RAM or registers there): 0.
  if (!(snes_addr & 0x8000))
    return 0;
  uint32 offset = ((snes_addr >> 16) & 0x7F) * 0x8000 + (snes_addr & 0x7FFF);
  return offset < kRom_SIZE ? kRom[offset] : 0;
}

uint16 SmwRomWord(uint32 snes_addr) {
  // Indexed table reads: the 65816 adds the index to the 24-bit address, so the second
  // byte may be in the next bank.
  return SmwRomByte(snes_addr) | SmwRomByte(snes_addr + 1) << 8;
}

#endif  // SMW_GLITCH_FIDELITY
