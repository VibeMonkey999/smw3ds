#!/usr/bin/env python3
"""Extract the All-Stars Luigi graphics into luigi_assets.dat.

Usage: python3 assets/extract_luigi.py --rom "$PWD/roms/<All-Stars + SMW>.sfc" [-o luigi_assets.dat]

Super Mario All-Stars + Super Mario World keeps SMW's player graphics (GFX32,
compressed, identical to the US game) and adds an uncompressed copy of that file
with Luigi's own art. Its player-upload routine (SMW $00:A300, a JSL to new code)
DMAs the player's body tiles from that copy when $0DB3 (current character) is
Luigi, and everything else (cape, extra tiles) from RAM as usual. The USA ROM has
the same data at the same address but a different routine: SMW's upload stays
inline and branches on $0DB3 to a JSL'd Luigi-only copy of it. Nothing in the
ROM is hardcoded here: the routine is found by its code (either layout), and the copy's address,
the number of slots that use it and the ending's Peach-kiss offset are read from
the instructions.

luigi_assets.dat (little-endian):
  'SMWLUIGI'  u32 version (1)  u32 chunk count
  per chunk:  4-byte id, u32 size, data, padded to 4 bytes
  'GFX ': Luigi's GFX32, same layout and size as Mario's (RAM $7E:2000..., so the
          game's tile pointers index it directly: data[ptr - 0x2000])
  'INFO': u8 body slots (pointer entries per row that use 'GFX ', the extra 8x8
          tile always does), i8 Peach-kiss tile Y offset in the ending, u16 0
The palettes are not included: All-Stars uses the US game's Luigi palette.

Never commit or share the output: it is data from your ROM.
"""
import argparse
import hashlib
import os
import re
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import util  # noqa: E402  (decompressor shared with restool)

KNOWN_SHA1 = {
    'be560f0a8de05e432b34be768198ef3defb13cb6': 'Super Mario All-Stars + Super Mario World (Europe)',
    'd245e41a2b590f7d63666b0772cbddfb26f254a2': 'Super Mario All-Stars + Super Mario World (USA)',
}
GFX32_BASE = 0x2000  # RAM address of GFX32 ($7E:2000); tile pointers are relative to it


class Rom:
    def __init__(self, path):
        data = open(path, 'rb').read()
        if (len(data) & 0x7fff) == 0x200:  # copier header
            data = data[0x200:]
        self.data = data

    def off(self, ea):
        """LoROM file offset of a SNES address."""
        assert ea & 0x8000, '%06X is not in ROM' % ea
        return ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff)

    def ea(self, off):
        return (off // 0x8000) << 16 | 0x8000 | (off % 0x8000)

    def byte(self, ea):
        return self.data[self.off(ea)]

    def read(self, ea, n):
        o = self.off(ea)
        if (ea & 0xffff) + n > 0x10000:
            raise ValueError('%06X+%X crosses a bank' % (ea, n))
        return self.data[o:o + n]

    def title(self):
        return self.data[0x7fc0:0x7fd5].decode('ascii', 'replace').strip()


def find_one(rom, pattern, what):
    hits = [m for m in re.finditer(pattern, rom.data, re.DOTALL)]
    if len(hits) != 1:
        raise SystemExit('error: %s: expected 1 match in the ROM, found %d. '
                         'Is this Super Mario All-Stars + Super Mario World?' % (what, len(hits)))
    return hits[0]


def find_upload_routine(rom):
    """Luigi's player upload, in either ROM's layout: (routine, bank, pointer offset, body slots)."""
    found = [r for r in (find_upload_hook(rom), find_upload_luigi_only(rom)) if r]
    if len(found) != 1:
        raise SystemExit('error: Luigi player-upload routine: found %d candidates. '
                         'Is this Super Mario All-Stars + Super Mario World?' % len(found))
    ea = found[0][0]
    # It must be called (JSL), or this is not the routine the game uses.
    if rom.data.find(bytes([0x22, ea & 0xff, (ea >> 8) & 0xff, ea >> 16])) < 0:
        raise SystemExit('error: no JSL to the Luigi upload routine at $%06X' % ea)
    return found[0]


def find_upload_hook(rom):
    """Europe: SMW's upload is JSL'd to new code for both players.
    REP #$20; LDA $0DB3; AND #$00FF; BEQ; LDA #add; LDX #bank; STX $02 ..."""
    hits = list(re.finditer(rb'\xc2\x20\xad\xb3\x0d\x29\xff\x00\xf0.\xa9(..)\xa2(.)\x86\x02',
                            rom.data, re.DOTALL))
    if len(hits) != 1:
        return None
    m = hits[0]
    add = struct.unpack('<H', m.group(1))[0]
    bank = m.group(2)[0]
    start = m.start()
    # Per row (top $0D85, bottom $0D8F): LDA ptr,y; LDX $0DB3; BEQ; CPY #n; BCS; ADC $00
    rows = re.findall(rb'\xb9([\x85\x8f])\x0d\xae\xb3\x0d\xf0.\xc0(.)\xb0.\x65\x00',
                      rom.data[start:start + 0x100], re.DOTALL)
    if sorted(r[0][0] for r in rows) != [0x85, 0x8f] or rows[0][1] != rows[1][1]:
        raise SystemExit('error: unexpected Luigi upload routine at $%06X' % rom.ea(start))
    slots = rows[0][1][0] // 2  # Y steps by 2 per pointer entry
    return rom.ea(start), bank, add, slots


def find_upload_luigi_only(rom):
    """USA: SMW's upload stays inline (LDA $0D99; LDY $0DB3; BNE luigi) and Luigi's
    branch JSLs a copy of it. Extra tile: CLC; ADC #add; STA $4322; LDY #bank;
    STY $4324; STX $420B; LDA #$6000; STA $2116; then per row, the first n/2 slots:
    LDA ptr,y; ADC #add; ...; INY; INY; CPY #n; BNE, the rest from $7E."""
    hits = list(re.finditer(rb'\x18\x69(..)\x8d\x22\x43\xa0(.)\x8c\x24\x43\x8e\x0b\x42'
                            rb'\xa9\x00\x60\x8d\x16\x21', rom.data, re.DOTALL))
    if len(hits) != 1:
        return None
    m = hits[0]
    add = struct.unpack('<H', m.group(1))[0]
    bank = m.group(2)[0]
    start = m.start()
    rows = re.findall(rb'\xb9([\x85\x8f])\x0d\x69(..)\x8d\x22\x43\xa9\x40\x00\x8d\x25\x43'
                      rb'\x8e\x0b\x42\xc8\xc8\xc0(.)\xd0', rom.data[start:start + 0x100], re.DOTALL)
    banks = re.findall(rb'\xa0(.)\x8c\x24\x43', rom.data[start:start + 0x100], re.DOTALL)
    if (sorted(r[0][0] for r in rows) != [0x85, 0x8f] or rows[0][2] != rows[1][2]
            or any(struct.unpack('<H', r[1])[0] != add for r in rows)
            or [b[0] for b in banks] != [bank, 0x7e, bank, 0x7e]):
        raise SystemExit('error: unexpected Luigi upload routine at $%06X' % rom.ea(start))
    slots = rows[0][2][0] // 2  # Y steps by 2 per pointer entry
    return rom.ea(start), bank, add, slots


def find_peach_offset(rom):
    """Ending: LDA $0DB3; BEQ; LDA $0301,y; DEC A x n (Europe) or SEC; SBC #n (USA);
    STA $0301,y (Peach's kiss tile, Spr07C)."""
    m = find_one(rom, rb'\xad\xb3\x0d\xf0.\xb9\x01\x03(\x3a+|\x1a+|\x38\xe9.|\x18\x69.)\x99\x01\x03',
                 'Peach-kiss tweak')
    op = m.group(1)
    if op[0] in (0x38, 0x18):
        return -op[2] if op[0] == 0x38 else op[2]
    return -len(op) if op[0] == 0x3a else len(op)


def decompress_gfx32(rom):
    """The ROM's own GFX32 (Mario): SMW $00:B888 loads GFX33 from bank:LLHH, then GFX32 from bank:8000."""
    m = find_one(rom, rb'\xc2\x10\xa0..\x84\x8a\xa9(.)\x85\x8c\xa0\x00\x20\x84\x00\xa9\x7e\x85\x02',
                 'GFX32/33 loader')
    bank = m.group(1)[0]
    tail = rom.data[m.end():m.end() + 0x60]
    k = tail.find(b'\xa9\x00\x80\x85\x8a')  # LDA #$8000 : STA $8A
    if k < 0:
        raise SystemExit('error: GFX32 address not found in the loader')
    ea = bank << 16 | 0x8000
    # The loader goes on with JSR decompressor (GFX33). Its LZ copy command reads the offset with
    # JSR read; XBA; JSR read; [XBA]; TAX: the European ROM's extra XBA makes it
    # little-endian, the USA ROM keeps SMW's big-endian order.
    if tail[0] != 0x20:
        raise SystemExit('error: no decompressor call after the GFX32/33 loader')
    dec = rom.ea(m.end()) & 0xff0000 | tail[1] | tail[2] << 8
    lz = re.findall(rb'\x20(..)\xeb\x20\1(\xeb?)\xaa\x5a\x9b\xb7\x00', rom.read(dec, 0x100), re.DOTALL)
    if len(lz) != 1:
        raise SystemExit('error: LZ copy command not found in the decompressor at $%06X' % dec)
    return bytes(util.decomp(ea, rom.byte, offset_is_be=not lz[0][1]))


def main():
    ap = argparse.ArgumentParser(description='Extract the All-Stars Luigi graphics into luigi_assets.dat')
    ap.add_argument('-r', '--rom', required=True, help='Super Mario All-Stars + Super Mario World ROM')
    ap.add_argument('-o', '--output', default='luigi_assets.dat')
    args = ap.parse_args()

    rom = Rom(args.rom)
    sha1 = hashlib.sha1(rom.data).hexdigest()
    print('ROM: %s (%s)' % (rom.title(), KNOWN_SHA1.get(sha1, 'unknown version, sha1 ' + sha1)))

    routine, bank, add, slots = find_upload_routine(rom)
    mario = decompress_gfx32(rom)
    if len(mario) % 32:
        raise SystemExit('error: GFX32 is %X bytes, not whole 4bpp tiles' % len(mario))
    src = bank << 16 | ((GFX32_BASE + add) & 0xffff)
    luigi = rom.read(src, len(mario))
    peach_dy = find_peach_offset(rom)

    # Sanity: Luigi's copy shares the non-body tiles (cape, items...) with Mario's GFX32
    # and has his own body tiles. Anything else means the address is wrong.
    tiles = len(mario) // 32
    same = sum(mario[t * 32:t * 32 + 32] == luigi[t * 32:t * 32 + 32] for t in range(tiles))
    print('upload routine $%06X: Luigi GFX at $%06X, %X bytes, %d body slots per row' %
          (routine, src, len(luigi), slots))
    print('tiles: %d, %d shared with Mario, %d Luigi\'s own; Peach-kiss tile Y %+d' %
          (tiles, same, tiles - same, peach_dy))
    if not (tiles // 5 <= same <= tiles * 9 // 10):
        raise SystemExit('error: the Luigi graphics don\'t look like a GFX32 variant')

    chunks = [(b'GFX ', luigi), (b'INFO', struct.pack('<BbH', slots, peach_dy, 0))]
    out = bytearray(b'SMWLUIGI' + struct.pack('<II', 1, len(chunks)))
    for cid, data in chunks:
        out += cid + struct.pack('<I', len(data)) + data
        out += b'\0' * (-len(out) % 4)
    with open(args.output, 'wb') as f:
        f.write(out)
    print('wrote %s (%d bytes)' % (args.output, len(out)))


if __name__ == '__main__':
    main()
