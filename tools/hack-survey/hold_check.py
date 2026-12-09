"""A hack's code that runs its own frame loop holds the frame (smw_uberasm.c, the development notes
2026-12-07 "Hacks' own frame loops"): the C port against the hack's ROM, frame for frame.

usage: python3 -I tools/hack-survey/hold_check.py [HACK.sfc]   (tools/hack-survey/build.sh first)

No survey hack runs such code before custom sprites do (SMWCP1's, Dr. Mario World's and SRP2's
cutscenes are custom sprites), so this makes one: a copy of an UberASM 1.x hack (default:
Akogare Mario World from the survey folders) whose global main ($00806B) gets 53 bytes of test
code in front of it: in a level, SELECT pressed, a loop of 60 frames that waits for the NMI
(LDA $10 : BEQ), moves layer 1 ($1462) each frame and counts $13, then the hack's own code.
Both runs (the port, and the ROM alone on the runner's SNES) get the same presses; the pictures
must be the same in every frame but the player select's and its fade's (the port's own MARIO/LUIGI
GAME menu), and the port must say it held the game for those frames.
The copy and its converted data go to a temporary folder (nothing from the ROM is kept).
"""
import os, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, '.tools', 'hack-survey')
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import survey  # noqa: E402  (MAIN: the main checkout, where the survey folders are)

DEFAULT = os.path.join(survey.MAIN, '.tools', 'hacks', 'survey', '18612-akogare', 'hack.sfc')
FRAMES = 900
PRESSES = ['start:230-234', 'a:310-314', 'a:340-344'] + ['a:%d-%d' % (f, f + 3) for f in range(450, 651, 25)] + \
          ['select:720-721']


def pc(a):
  return ((a >> 16) & 0x7F) << 15 | (a & 0x7FFF)


def make(rom):
  """The test copy: free space ($00 bytes) found at the end of the ROM, the JML at $00806B to it."""
  r = bytearray(rom)
  g = pc(0x806B)
  if r[g] != 0x5C:
    raise SystemExit('no UberASM global main (JML at $00806B) in this hack')
  back = bytes(r[g + 1:g + 4])
  code = bytearray([0x8B, 0x4B, 0xAB,                    # PHB : PHK : PLB
                    0xAD, 0x00, 0x01, 0xC9, 0x14, 0xD0, 0,  # LDA $0100 : CMP #$14 : BNE skip
                    0xA5, 0x16, 0x29, 0x20, 0xF0, 0,        # LDA $16 : AND #$20 : BEQ skip
                    0xA9, 0x3C, 0x8F, 0xF0, 0xFF, 0x7F])     # LDA #60 : STA $7FFFF0
  loop = len(code)
  code += bytes([0xA5, 0x10, 0xF0, 0xFC,                 # - LDA $10 : BEQ -
                 0x64, 0x10, 0xE6, 0x13,                 # STZ $10 : INC $13
                 0xAF, 0xF0, 0xFF, 0x7F, 0x8D, 0x62, 0x14,  # LDA $7FFFF0 : STA $1462
                 0xAF, 0xF0, 0xFF, 0x7F, 0x3A, 0x8F, 0xF0, 0xFF, 0x7F, 0xD0, 0])  # DEC it : BNE loop
  code[-1] = (loop - len(code)) & 0xFF
  skip = len(code)
  code += bytes([0xAB, 0x5C]) + back                     # skip: PLB : JML (the hack's global main)
  code[9], code[15] = skip - 10, skip - 16
  for bank in range(len(r) // 0x8000 - 1, 0x10, -1):
    o = bank * 0x8000
    if not any(r[o:o + 256]):
      r[o:o + len(code)] = code
      r[g + 1:g + 4] = bytes([0x00, 0x80, bank])
      return bytes(r)
  raise SystemExit('no free space found')


def run(dat, sfc, cwd, rom_side):
  os.makedirs(os.path.join(cwd, 'saves'), exist_ok=True)
  args = [os.path.join(TOOLS, 'runner'), dat, str(FRAMES), 'hashes.txt', '--trace', '100,1462,13']
  for p in PRESSES:
    args += ['--press', p]
  if rom_side:
    args += ['--rom', sfc, '--theirs', '--pure-rom']
  p = subprocess.run(args, cwd=cwd, capture_output=True, text=True, timeout=300)
  hashes = [l.split()[1] for l in open(os.path.join(cwd, 'hashes.txt'))]
  modes = {}
  for l in p.stdout.splitlines():
    t = l.split()
    if t[:1] == ['[trace]']:
      modes[int(t[1])] = t[2:]
  return p.returncode, p.stdout, hashes, modes


def main():
  src = sys.argv[1] if len(sys.argv) > 1 else DEFAULT
  with open(src, 'rb') as f:
    rom = survey.headerless(f.read())
  with tempfile.TemporaryDirectory(prefix='hold-check-') as tmp:
    sfc, dat = os.path.join(tmp, 'hack.sfc'), os.path.join(tmp, 'hack.dat')
    with open(sfc, 'wb') as f:
      f.write(make(rom))
    c = subprocess.run([os.path.join(TOOLS, 'assets_compile'), sfc, dat, '--lenient'], capture_output=True, text=True)
    if c.returncode:
      raise SystemExit('converter: ' + c.stdout + c.stderr)
    ec, out, hc, mc = run(dat, sfc, os.path.join(tmp, 'c'), False)
    er, _, hr, mr = run(dat, sfc, os.path.join(tmp, 'rom'), True)
  held = [l for l in out.splitlines() if 'held the game' in l]
  moved = [f for f in sorted(mc) if f - 1 in mc and mc[f][1] != mc[f - 1][1]]
  diff = [f for f in range(min(len(hc), len(hr))) if hc[f] != hr[f] and mc.get(f, ['00'])[0] not in ('0a', '0b')]
  trace_diff = [f for f in range(FRAMES) if mc.get(f) != mr.get(f)]
  print('runs: exit %s / %s, %d / %d frames' % (ec, er, len(hc), len(hr)))
  print('held: %s' % (held[0] if held else 'NO'))
  print('layer 1 moved by the test code in frames %s-%s (%d)' % (moved[0], moved[-1], len(moved)) if moved else
        'the test code never ran')
  print('pictures differing outside the player select: %d %s' % (len(diff), diff[:10]))
  print('traced RAM ($0100, $1462, $13) differing: %d %s' % (len(trace_diff), trace_diff[:10]))
  ok = ec == 0 and er == 0 and held and len(moved) >= 59 and not diff and not trace_diff
  print('OK' if ok else 'FAILED')
  sys.exit(0 if ok else 1)


if __name__ == '__main__':
  main()
