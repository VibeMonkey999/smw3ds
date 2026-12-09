#!/usr/bin/env python3
"""Checks that a ROM-free build (tools/stage-sd.sh, the default) holds nothing from the ROM.

  check.py [--rom ROM] [--elf smw3ds.elf] --3dsx F.3dsx [--cia F.cia] [--bannertool PATH]

Without --rom (a build without the ROM, e.g. on a CI runner), only steps 1-3 run. Without
--elf (a downloaded release, tools/release/verify.sh), step 4 still refuses every ROM piece
outside the program and only counts the ones inside it.

Standard library only. For the .3dsx and the .cia:
  1. RomFS: none (or one without files). The game converts the player's ROM itself
     (src/platform/3ds/assets_rom.c); since 1.1.0 no data file goes inside.
  2. Icon: both SMDH icons are tools/banner/original.py's icon() and icon24(), pixel for
     pixel (RGB565); the .cia's ExeFS icon is the .3dsx's SMDH.
  3. Banner (.cia): the same bytes as bannertool makes from original.py's banner and
     sound (with --bannertool), and a CBMD whose CGFX is LZ11 (decompressed for step 4).
  4. ROM pieces: every 32-byte piece of the ROM with at least 10 different byte values
     (fills and simple patterns left out) is looked for in the files. Outside the program
     (RomFS, SMDH, banner, headers, certificates, ticket, logo...): none may be found.
     In the program (the .3dsx's code, rodata and data segments, the .cia's decompressed
     .code): only pieces that are also in --elf, which is compiled from the source code
     (upstream's C code has tables from the game; they are counted, not refused).
Exits 1 on the first failed check.
"""
import argparse
import os
import struct
import subprocess
import sys
import tempfile
import zlib

WIN = 32          # bytes per ROM piece
MIN_DISTINCT = 10  # different byte values a piece needs to count


def fail(msg):
  print('FAIL: ' + msg, file=sys.stderr)
  sys.exit(1)


def ok(msg):
  print('OK: ' + msg)


def u16(b, o): return struct.unpack_from('<H', b, o)[0]
def u32(b, o): return struct.unpack_from('<I', b, o)[0]
def u64(b, o): return struct.unpack_from('<Q', b, o)[0]
def align(v, a): return (v + a - 1) // a * a


# ---- ROM pieces ----

def rom_pieces(rom):
  if len(rom) % 0x8000 == 0x200:
    rom = rom[0x200:]
  s = set()
  for i in range(len(rom) - WIN + 1):
    w = rom[i:i + WIN]
    if len(set(w)) >= MIN_DISTINCT:
      s.add(w)
  return s


def find_pieces(data, pieces):
  """Offsets of ROM pieces in data (the first of each run of overlapping hits)."""
  hits, last = [], -WIN
  for i in range(len(data) - WIN + 1):
    if data[i:i + WIN] in pieces:
      if i >= last + WIN:
        hits.append(i)
      last = i
  return hits


# ---- ELF (32-bit little-endian): the bytes of its allocated sections ----

def elf_program(elf):
  if elf[:4] != b'\x7fELF' or elf[4] != 1:
    fail('--elf: not a 32-bit ELF file')
  shoff, shentsize, shnum = u32(elf, 0x20), u16(elf, 0x2E), u16(elf, 0x30)
  parts = []
  for i in range(shnum):
    sh = shoff + i * shentsize
    typ, flags, off, size = u32(elf, sh + 4), u32(elf, sh + 8), u32(elf, sh + 16), u32(elf, sh + 20)
    if typ == 1 and flags & 2:  # PROGBITS, ALLOC
      parts.append(elf[off:off + size])
  return parts


# ---- RomFS level 3 (the .3dsx's RomFS, and inside the .cia's IVFC) ----

def romfs_files(lv3):
  if u32(lv3, 0) != 0x28:
    fail('RomFS: unexpected level-3 header size %#x' % u32(lv3, 0))
  ftab, fsize, data_off = u32(lv3, 0x1C), u32(lv3, 0x20), u32(lv3, 0x24)
  files, o = {}, ftab
  while o < ftab + fsize:
    doff, dsize, nlen = u64(lv3, o + 8), u64(lv3, o + 16), u32(lv3, o + 0x1C)
    name = lv3[o + 0x20:o + 0x20 + nlen].decode('utf-16-le')
    files[name] = lv3[data_off + doff:data_off + doff + dsize]
    o += 0x20 + align(nlen, 4)
  return files


def check_no_romfs(what, lv3):
  """lv3: the RomFS's level 3, or None when there is no RomFS."""
  files = romfs_files(lv3) if lv3 else {}
  if files:
    fail('%s has a RomFS with %s: the ROM-free build has none' % (what, sorted(files)))
  ok('%s: no RomFS' % what)


# ---- SMDH icons (RGB565, 8x8 tiles, Morton order inside a tile) ----

def smdh_icon(smdh, off, size):
  px = [[None] * size for _ in range(size)]
  i = 0
  for ty in range(0, size, 8):
    for tx in range(0, size, 8):
      for m in range(64):
        x = (m & 1) | (m >> 1 & 2) | (m >> 2 & 4)
        y = (m >> 1 & 1) | (m >> 2 & 2) | (m >> 3 & 4)
        px[ty + y][tx + x] = u16(smdh, off + i * 2)
        i += 1
  return px


def check_icons(smdh):
  if smdh[:4] != b'SMDH':
    fail('no SMDH')
  sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'banner'))
  import original
  for name, canvas, off in (('icon (48x48)', original.icon(), 0x24C0),
                            ('icon (24x24)', original.icon24(), 0x2040)):
    got = smdh_icon(smdh, off, canvas.w)
    for y in range(canvas.h):
      for x in range(canvas.w):
        r, g, b, _ = canvas.px[y][x]
        if got[y][x] != (r >> 3) << 11 | (g >> 2) << 5 | b >> 3:
          fail('SMDH %s differs from tools/banner/original.py at (%d,%d)' % (name, x, y))
  ok('SMDH icons == tools/banner/original.py (48x48 and 24x24)')


# ---- .3dsx ----

def check_3dsx(path, pieces, elf_hits):
  d = open(path, 'rb').read()
  if d[:4] != b'3DSX' or u16(d, 4) < 0x2C:
    fail('%s: not a .3dsx with an extended header' % path)
  hdr = u16(d, 4)
  smdh_off, smdh_size, fs_off = u32(d, 0x20), u32(d, 0x24), u32(d, 0x28)
  check_icons(d[smdh_off:smdh_off + smdh_size])
  check_no_romfs('.3dsx', d[fs_off:] if fs_off else None)
  # The program: the segments and their relocations, between the header and the SMDH.
  prog = (hdr, smdh_off)
  scan('.3dsx', d, [prog], pieces, elf_hits)
  return d[smdh_off:smdh_off + smdh_size]


def scan(what, data, program_ranges, pieces, elf_hits, extra=()):
  """ROM pieces in data: none outside program_ranges, only ELF ones inside (elf_hits None:
  no --elf, the ones inside are only counted). pieces None: no --rom, nothing to scan."""
  if pieces is None:
    return
  n_prog = 0
  for i in find_pieces(data, pieces):
    in_prog = any(a <= i and i + WIN <= b for a, b in program_ranges)
    if not in_prog:
      fail('%s: a piece of the ROM at file offset %#x, outside the program' % (what, i))
    if elf_hits is not None and data[i:i + WIN] not in elf_hits:
      fail('%s: a piece of the ROM at %#x that the compiled program (--elf) does not have' % (what, i))
    n_prog += 1
  for name, blob, is_prog in extra:
    for i in find_pieces(blob, pieces):
      if not is_prog:
        fail('%s %s: a piece of the ROM at offset %#x' % (what, name, i))
      if elf_hits is not None and blob[i:i + WIN] not in elf_hits:
        fail('%s %s: a piece of the ROM at %#x that the compiled program doesn\'t have' % (what, name, i))
      n_prog += 1
  if elf_hits is None:
    ok('%s: no ROM piece outside the program; %d inside it (upstream\'s tables in the C code; '
       'not compared without --elf)' % (what, n_prog))
  else:
    ok('%s: no ROM piece outside the program; %d inside it, all in the program compiled from '
       'the source (upstream\'s tables)' % (what, n_prog))


# ---- .cia ----

def blz_decompress(data):
  """ExeFS .code compression (backward LZ77, as makerom's)."""
  top_bottom, extra = struct.unpack_from('<II', data, len(data) - 8)
  top, bottom = top_bottom & 0xFFFFFF, top_bottom >> 24
  out = bytearray(data) + bytearray(extra)
  src, dst, end = len(data) - bottom, len(out), len(data) - top
  while src > end:
    src -= 1
    flags = data[src]
    for _ in range(8):
      if src <= end:
        break
      if flags & 0x80:
        src -= 2
        v = data[src] | data[src + 1] << 8
        n, disp = (v >> 12) + 3, (v & 0xFFF) + 3
        for _ in range(n):
          dst -= 1
          out[dst] = out[dst + disp]
      else:
        src -= 1
        dst -= 1
        out[dst] = data[src]
      flags = flags << 1 & 0xFF
  if dst != end:
    fail('.cia: .code didn\'t decompress cleanly')
  return bytes(out)


def lz11_decompress(d):
  if d[0] != 0x11:
    fail('banner: CGFX is not LZ11')
  size, i, out = u32(d, 0) >> 8, 4, bytearray()
  while len(out) < size:
    flags = d[i]
    i += 1
    for bit in range(8):
      if len(out) >= size:
        break
      if not flags & 0x80 >> bit:
        out.append(d[i])
        i += 1
        continue
      ind = d[i] >> 4
      if ind == 0:
        n = ((d[i] & 0xF) << 4 | d[i + 1] >> 4) + 0x11
        disp = ((d[i + 1] & 0xF) << 8 | d[i + 2]) + 1
        i += 3
      elif ind == 1:
        n = ((d[i] & 0xF) << 12 | d[i + 1] << 4 | d[i + 2] >> 4) + 0x111
        disp = ((d[i + 2] & 0xF) << 8 | d[i + 3]) + 1
        i += 4
      else:
        n = ind + 1
        disp = ((d[i] & 0xF) << 8 | d[i + 1]) + 1
        i += 2
      for _ in range(n):
        out.append(out[-disp])
  return bytes(out)


def check_cia(path, pieces, elf_hits, smdh_3dsx, bannertool):
  d = open(path, 'rb').read()
  hdr, cert, tik, tmd, meta = u32(d, 0), u32(d, 8), u32(d, 12), u32(d, 16), u32(d, 20)
  o = align(hdr, 64)
  o = align(o + cert, 64)
  o = align(o + tik, 64)
  content = align(o + tmd, 64)
  ncch = content
  if d[ncch + 0x100:ncch + 0x104] != b'NCCH':
    fail('.cia: content 0 is not a plain NCCH (encrypted?)')
  if not d[ncch + 0x18F] & 4:
    fail('.cia: the NCCH is encrypted (no NoCrypto flag): its contents can\'t be checked')
  exefs = ncch + u32(d, ncch + 0x1A0) * 0x200
  romfs = ncch + u32(d, ncch + 0x1B0) * 0x200
  has_romfs = u32(d, ncch + 0x1B0) and u32(d, ncch + 0x1B4)

  # ExeFS: .code (the program), icon, banner, logo.
  sections, code_range = {}, None
  for k in range(10):
    name = d[exefs + k * 16:exefs + k * 16 + 8].rstrip(b'\0').decode()
    off, size = u32(d, exefs + k * 16 + 8), u32(d, exefs + k * 16 + 12)
    if name:
      a = exefs + 0x200 + off
      sections[name] = d[a:a + size]
      if name == '.code':
        code_range = (a, a + size)
  for need in ('.code', 'icon', 'banner'):
    if need not in sections:
      fail('.cia ExeFS has no %s' % need)
  if sections['icon'] != smdh_3dsx:
    fail('.cia ExeFS icon differs from the .3dsx\'s SMDH')
  ok('.cia icon == the .3dsx\'s SMDH')

  bnr = sections['banner']
  if bnr[:4] != b'CBMD':
    fail('.cia banner is not a CBMD')
  if bannertool:
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'banner'))
    with tempfile.TemporaryDirectory() as tmp:
      subprocess.run([sys.executable, '-I', os.path.join(os.path.dirname(os.path.abspath(__file__)),
                      '..', 'banner', 'original.py'), tmp], check=True, stdout=subprocess.DEVNULL)
      subprocess.run([bannertool, 'makebanner', '-i', os.path.join(tmp, 'banner.png'),
                      '-a', os.path.join(tmp, 'sound.wav'), '-o', os.path.join(tmp, 'b.bnr')],
                     check=True, stdout=subprocess.DEVNULL)
      want = open(os.path.join(tmp, 'b.bnr'), 'rb').read()
    # makerom pads the ExeFS section; compare the banner's own bytes.
    if bnr[:len(want)] != want or bnr[len(want):].strip(b'\0'):
      fail('.cia banner differs from bannertool\'s banner of tools/banner/original.py')
    ok('.cia banner and banner sound == bannertool on tools/banner/original.py')
  cgfx_off = u32(bnr, 8)
  cwav_off = u32(bnr, 0x84)
  cgfx = lz11_decompress(bnr[cgfx_off:cwav_off or len(bnr)])

  code = blz_decompress(sections['.code'])
  if has_romfs:
    lv3_ivfc = d[romfs:romfs + u32(d, ncch + 0x1B4) * 0x200]
    if lv3_ivfc[:4] != b'IVFC':
      fail('.cia RomFS: no IVFC header')
    lv3_off = align(0x60 + u32(lv3_ivfc, 8), 1 << u32(lv3_ivfc, 0x4C))
    check_no_romfs('.cia', lv3_ivfc[lv3_off:])
  else:
    check_no_romfs('.cia', None)
  # The raw file (minus the compressed .code), then the decompressed parts.
  raw = d[:code_range[0]] + bytes(code_range[1] - code_range[0]) + d[code_range[1]:]
  scan('.cia', raw, [], pieces, elf_hits,
       extra=[('.code (decompressed)', code, True), ('banner CGFX (decompressed)', cgfx, False)])


def main():
  ap = argparse.ArgumentParser(description=__doc__.split('\n')[0])
  ap.add_argument('--rom')
  ap.add_argument('--elf')
  ap.add_argument('--3dsx', dest='tdsx', required=True)
  ap.add_argument('--cia')
  ap.add_argument('--bannertool')
  a = ap.parse_args()
  pieces = elf_hits = None
  if a.rom:
    pieces = rom_pieces(open(a.rom, 'rb').read())
  if pieces is not None and a.elf:
    elf_hits = set()
    for part in elf_program(open(a.elf, 'rb').read()):
      for i in find_pieces(part, pieces):
        for j in range(i, min(i + 4096, len(part) - WIN + 1)):  # the whole run of hits
          w = part[j:j + WIN]
          if w not in pieces:
            break
          elf_hits.add(w)
    print('ROM: %d pieces of %d bytes; %d of them in the program compiled from the source'
          % (len(pieces), WIN, len(elf_hits)))
  elif pieces is not None:
    print('ROM: %d pieces of %d bytes (no --elf: pieces inside the program are only counted)'
          % (len(pieces), WIN))
  else:
    print('no --rom: RomFS, icons and banner only, no scan for ROM pieces')
  smdh = check_3dsx(a.tdsx, pieces, elf_hits)
  if a.cia:
    check_cia(a.cia, pieces, elf_hits, smdh, a.bannertool)
  if pieces is None:
    print('ROM-free build checked without the ROM: RomFS, icons, banner (scan for ROM pieces skipped)')
  elif elf_hits is None:
    print('ROM-free build checked: nothing from the ROM outside the program')
  else:
    print('ROM-free build checked: nothing from the ROM outside the program compiled from the source')


if __name__ == '__main__':
  main()
