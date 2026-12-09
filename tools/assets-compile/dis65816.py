#!/usr/bin/env python3
"""A small 65816 disassembler for reading Lunar Magic's hooks in a ROM hack (research only).

  python3 -I tools/assets-compile/dis65816.py ROM ADDR [COUNT] [--m8|--m16] [--x8|--x16]
  python3 -I tools/assets-compile/dis65816.py ROM --hex ADDR N
  python3 -I tools/assets-compile/dis65816.py ROM --find HEXBYTES      (LoROM addresses)

ADDR is a SNES address (hex, LoROM: $BB:8000-$FFFF; FastROM banks $80+ are the same bytes).
REP/SEP are followed for the immediate sizes; JSR/JSL/JMP/BRA targets are printed. A
512-byte copier header is skipped. Nothing here is specific to a ROM; it reads only the
file given.
"""
import sys

MODES = {
  'imp': 0, 'acc': 0, 'imm8': 1, 'immM': -1, 'immX': -2, 'dp': 1, 'dpx': 1, 'dpy': 1,
  'idp': 1, 'idpx': 1, 'idpy': 1, 'ildp': 1, 'ildpy': 1, 'abs': 2, 'absx': 2, 'absy': 2,
  'long': 3, 'longx': 3, 'iabs': 2, 'iabsx': 2, 'ilabs': 2, 'rel': 1, 'rell': 2, 'sr': 1,
  'isry': 1, 'mv': 2, 'pea': 2, 'pei': 1, 'per': 2,
}
FMT = {
  'imp': '', 'acc': 'A', 'imm8': '#${:02X}', 'immM': '#${}', 'immX': '#${}', 'dp': '${:02X}',
  'dpx': '${:02X},x', 'dpy': '${:02X},y', 'idp': '(${:02X})', 'idpx': '(${:02X},x)',
  'idpy': '(${:02X}),y', 'ildp': '[${:02X}]', 'ildpy': '[${:02X}],y', 'abs': '${:04X}',
  'absx': '${:04X},x', 'absy': '${:04X},y', 'long': '${:06X}', 'longx': '${:06X},x',
  'iabs': '(${:04X})', 'iabsx': '(${:04X},x)', 'ilabs': '[${:04X}]', 'sr': '${:02X},s',
  'isry': '(${:02X},s),y', 'pea': '#${:04X}', 'pei': '(${:02X})',
}

def _table():
  t = {}
  grp = [('ORA', 0x00), ('AND', 0x20), ('EOR', 0x40), ('ADC', 0x60), ('STA', 0x80),
         ('LDA', 0xA0), ('CMP', 0xC0), ('SBC', 0xE0)]
  for name, b in grp:
    for off, m in [(1, 'idpx'), (3, 'sr'), (5, 'dp'), (7, 'ildp'), (9, 'immM'), (0xD, 'abs'),
                   (0xF, 'long'), (0x11, 'idpy'), (0x12, 'idp'), (0x13, 'isry'), (0x15, 'dpx'),
                   (0x17, 'ildpy'), (0x19, 'absy'), (0x1D, 'absx'), (0x1F, 'longx')]:
      t[b + off] = (name, m)
  del t[0x89]
  t[0x89] = ('BIT', 'immM')
  rmw = [('ASL', 0x00), ('ROL', 0x20), ('LSR', 0x40), ('ROR', 0x60)]
  for name, b in rmw:
    t[b + 6], t[b + 0xA], t[b + 0xE], t[b + 0x16], t[b + 0x1E] = (
      (name, 'dp'), (name, 'acc'), (name, 'abs'), (name, 'dpx'), (name, 'absx'))
  more = {
    0x00: ('BRK', 'imm8'), 0x02: ('COP', 'imm8'), 0x04: ('TSB', 'dp'), 0x08: ('PHP', 'imp'),
    0x0B: ('PHD', 'imp'), 0x0C: ('TSB', 'abs'), 0x10: ('BPL', 'rel'), 0x14: ('TRB', 'dp'),
    0x18: ('CLC', 'imp'), 0x1A: ('INC', 'acc'), 0x1B: ('TCS', 'imp'), 0x1C: ('TRB', 'abs'),
    0x20: ('JSR', 'abs'), 0x22: ('JSL', 'long'), 0x24: ('BIT', 'dp'), 0x28: ('PLP', 'imp'),
    0x2B: ('PLD', 'imp'), 0x2C: ('BIT', 'abs'), 0x30: ('BMI', 'rel'), 0x34: ('BIT', 'dpx'),
    0x38: ('SEC', 'imp'), 0x3A: ('DEC', 'acc'), 0x3B: ('TSC', 'imp'), 0x3C: ('BIT', 'absx'),
    0x40: ('RTI', 'imp'), 0x42: ('WDM', 'imm8'), 0x44: ('MVP', 'mv'), 0x48: ('PHA', 'imp'),
    0x4B: ('PHK', 'imp'), 0x4C: ('JMP', 'abs'), 0x50: ('BVC', 'rel'), 0x54: ('MVN', 'mv'),
    0x58: ('CLI', 'imp'), 0x5A: ('PHY', 'imp'), 0x5B: ('TCD', 'imp'), 0x5C: ('JML', 'long'),
    0x60: ('RTS', 'imp'), 0x62: ('PER', 'per'), 0x64: ('STZ', 'dp'), 0x68: ('PLA', 'imp'),
    0x6B: ('RTL', 'imp'), 0x6C: ('JMP', 'iabs'), 0x70: ('BVS', 'rel'), 0x74: ('STZ', 'dpx'),
    0x78: ('SEI', 'imp'), 0x7A: ('PLY', 'imp'), 0x7B: ('TDC', 'imp'), 0x7C: ('JMP', 'iabsx'),
    0x80: ('BRA', 'rel'), 0x82: ('BRL', 'rell'), 0x84: ('STY', 'dp'), 0x86: ('STX', 'dp'),
    0x88: ('DEY', 'imp'), 0x8A: ('TXA', 'imp'), 0x8B: ('PHB', 'imp'), 0x8C: ('STY', 'abs'),
    0x8E: ('STX', 'abs'), 0x90: ('BCC', 'rel'), 0x94: ('STY', 'dpx'), 0x96: ('STX', 'dpy'),
    0x98: ('TYA', 'imp'), 0x9A: ('TXS', 'imp'), 0x9B: ('TXY', 'imp'), 0x9C: ('STZ', 'abs'),
    0x9E: ('STZ', 'absx'), 0xA0: ('LDY', 'immX'), 0xA2: ('LDX', 'immX'), 0xA4: ('LDY', 'dp'),
    0xA6: ('LDX', 'dp'), 0xA8: ('TAY', 'imp'), 0xAA: ('TAX', 'imp'), 0xAB: ('PLB', 'imp'),
    0xAC: ('LDY', 'abs'), 0xAE: ('LDX', 'abs'), 0xB0: ('BCS', 'rel'), 0xB4: ('LDY', 'dpx'),
    0xB6: ('LDX', 'dpy'), 0xB8: ('CLV', 'imp'), 0xBA: ('TSX', 'imp'), 0xBB: ('TYX', 'imp'),
    0xBC: ('LDY', 'absx'), 0xBE: ('LDX', 'absy'), 0xC0: ('CPY', 'immX'), 0xC2: ('REP', 'imm8'),
    0xC4: ('CPY', 'dp'), 0xC6: ('DEC', 'dp'), 0xC8: ('INY', 'imp'), 0xCA: ('DEX', 'imp'),
    0xCB: ('WAI', 'imp'), 0xCC: ('CPY', 'abs'), 0xCE: ('DEC', 'abs'), 0xD0: ('BNE', 'rel'),
    0xD4: ('PEI', 'pei'), 0xD6: ('DEC', 'dpx'), 0xD8: ('CLD', 'imp'), 0xDA: ('PHX', 'imp'),
    0xDB: ('STP', 'imp'), 0xDC: ('JML', 'ilabs'), 0xDE: ('DEC', 'absx'), 0xE0: ('CPX', 'immX'),
    0xE2: ('SEP', 'imm8'), 0xE4: ('CPX', 'dp'), 0xE6: ('INC', 'dp'), 0xE8: ('INX', 'imp'),
    0xEA: ('NOP', 'imp'), 0xEB: ('XBA', 'imp'), 0xEC: ('CPX', 'abs'), 0xEE: ('INC', 'abs'),
    0xF0: ('BEQ', 'rel'), 0xF4: ('PEA', 'pea'), 0xF6: ('INC', 'dpx'), 0xF8: ('SED', 'imp'),
    0xFA: ('PLX', 'imp'), 0xFB: ('XCE', 'imp'), 0xFC: ('JSR', 'iabsx'), 0xFE: ('INC', 'absx'),
  }
  t.update(more)
  assert len(t) == 256, len(t)
  return t

OPS = _table()


class Rom:
  def __init__(self, path):
    d = open(path, 'rb').read()
    self.d = d[512:] if len(d) % 0x8000 == 512 else d

  def pc(self, a):
    return ((a & 0x7f0000) >> 1) | (a & 0x7fff)

  def byte(self, a):
    if not (a & 0x8000):
      raise IndexError('not a ROM address: %06X' % a)
    p = self.pc(a)
    if p >= len(self.d):
      raise IndexError('past the end: %06X' % a)
    return self.d[p]

  def bytes(self, a, n):
    return bytes(self.byte(a + i) for i in range(n))


def dis(rom, a, count, m8=True, x8=True, out=print):
  for _ in range(count):
    try:
      op = rom.byte(a)
    except IndexError as e:
      out(str(e))
      return
    name, mode = OPS[op]
    n = MODES[mode]
    if n == -1:
      n = 1 if m8 else 2
    elif n == -2:
      n = 1 if x8 else 2
    arg = 0
    for i in range(n):
      arg |= rom.byte(a + 1 + i) << (8 * i)
    raw = ' '.join('%02X' % rom.byte(a + i) for i in range(n + 1))
    if mode == 'rel':
      s = '$%06X' % ((a & 0xff0000) | ((a + 2 + (arg - 256 if arg >= 128 else arg)) & 0xffff))
    elif mode == 'rell':
      s = '$%06X' % ((a & 0xff0000) | ((a + 3 + arg) & 0xffff))
    elif mode == 'per':
      s = '$%04X' % ((a + 3 + arg) & 0xffff)
    elif mode == 'mv':
      s = '$%02X,$%02X' % (arg >> 8, arg & 0xff)
    elif mode in ('immM', 'immX'):
      s = '#$%0*X' % (n * 2, arg)
    else:
      s = FMT[mode].format(arg) if FMT[mode] else ''
    if name in ('JSR', 'JMP') and mode == 'abs':
      s += '   -> $%06X' % ((a & 0xff0000) | arg)
    out('%06X  %-12s %s %s' % (a, raw, name, s))
    if name == 'REP':
      m8 = m8 and not (arg & 0x20)
      x8 = x8 and not (arg & 0x10)
    elif name == 'SEP':
      m8 = m8 or bool(arg & 0x20)
      x8 = x8 or bool(arg & 0x10)
    a = (a & 0xff0000) | ((a + n + 1) & 0xffff)
    if name in ('RTS', 'RTL', 'RTI', 'STP') and count > 400:
      return


def main(argv):
  if len(argv) < 3:
    print(__doc__)
    return 2
  rom = Rom(argv[1])
  if argv[2] == '--hex':
    a, n = int(argv[3], 16), int(argv[4], 0)
    for i in range(0, n, 16):
      print('%06X  %s' % (a + i, ' '.join('%02X' % rom.byte(a + i + j) for j in range(min(16, n - i)))))
    return 0
  if argv[2] == '--find':
    pat = bytes.fromhex(argv[3])
    i = rom.d.find(pat)
    while i >= 0:
      print('%06X' % ((i // 0x8000) << 16 | 0x8000 | (i & 0x7fff)))
      i = rom.d.find(pat, i + 1)
    return 0
  a = int(argv[2], 16)
  count = int(argv[3], 0) if len(argv) > 3 and not argv[3].startswith('--') else 40
  m8 = '--m16' not in argv
  x8 = '--x16' not in argv
  dis(rom, a, count, m8, x8)
  return 0


if __name__ == '__main__':
  sys.exit(main(sys.argv))
