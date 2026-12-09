#!/usr/bin/env python3
"""LZ3 graphics in the console's smw_assets.dat maker (assets_compile.c, lenient mode).

restool.py can't read Lunar Magic's LC_LZ3 graphics, so tools/assets-check.sh can't compare
those with it. This makes a test ROM from the USA ROM instead: its 50 GFX files and GFX32/33
compressed again as LZ3 by a small encoder here (every LZ3 command used), and Lunar Magic's
hook at $00:B8E3 (JSL to a routine with the LZ3 relative-offset code). Then:
  - the C side (--lenient) must say "LZ3", write kGfx32/33 as the USA ROM's, and every
    kGraphicsPtrs entry must decompress with upstream's LZ2 decompressor (util.decomp, the
    game's) to the USA ROM's file;
  - without --lenient, the C side must not look at LZ3 (it refuses the test ROM like before);
  - MUTANTS copies with random bytes changed in the LZ3 streams: the C side refuses one
    exactly when the reference decoder here fails on some stream, and otherwise writes what
    it decodes. No crash (tools/assets-check.sh builds the C side with sanitizers).
usage: lz3-check.py ASSETS_COMPILE_BIN USA_ROM WORK_DIR [MUTANTS]
"""
import multiprocessing
import os
import random
import struct
import subprocess
import sys

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '../../assets'))
import util  # noqa: E402  (upstream's LZ2 decompressor)

REV = bytes(int('{:08b}'.format(i)[::-1], 2) for i in range(256))


def off(ea):
  return ((ea >> 16) & 0x7f) * 0x8000 + (ea & 0x7fff)


def lz3_decomp(rom, ea):
  """Reference LC_LZ3 decoder (as Lunar Magic's routine in ~omh~); raises on bad data."""
  out, r = bytearray(), ea

  def nx():
    nonlocal r
    v = rom[off(r)]
    r += 1
    if (r & 0xffff) == 0:
      r += 0x8000
    return v
  while True:
    b = nx()
    if b == 0xff:
      return bytes(out)
    if (b & 0xe0) == 0xe0:
      cmd, n = (b >> 2) & 7, ((b & 3) << 8 | nx()) + 1
      if cmd == 7:
        raise ValueError('bad command')
    else:
      cmd, n = b >> 5, (b & 0x1f) + 1
    if cmd == 0:
      out += bytes(nx() for _ in range(n))
    elif cmd in (1, 3):
      out += bytes([nx() if cmd == 1 else 0]) * n
    elif cmd == 2:
      v = (nx(), nx())
      out += bytes(v[i & 1] for i in range(n))
    else:
      o = nx()
      o = len(out) - (o & 0x7f) - 1 if o & 0x80 else o << 8 | nx()
      if o < 0 or o >= len(out) or (cmd == 6 and o + 1 < n):
        raise ValueError('bad copy')
      for i in range(n):
        out.append(out[o + i] if cmd == 4 else REV[out[o + i]] if cmd == 5 else out[o - i])


def lz3_comp(d):
  """Greedy LZ3 encoder: fills, forward copies (relative and absolute), bit-reversed and
  backward copies, literals; long headers past 32 bytes."""
  out, lit, i, n = bytearray(), bytearray(), 0, len(d)
  seen = ({}, {}, {})  # forward, bit-reversed, backward: first two bytes -> positions
  upto = 0

  def hdr(cmd, ln):
    if ln <= 32:
      out.append(cmd << 5 | (ln - 1))
    else:
      out.extend((0xe0 | cmd << 2 | (ln - 1) >> 8, (ln - 1) & 0xff))

  def flush():
    for k in range(0, len(lit), 1024):
      hdr(0, len(lit[k:k + 1024]))
      out.extend(lit[k:k + 1024])
    lit.clear()
  while i < n:
    for j in range(upto, i):  # positions before i can be copied from
      if j + 1 < n:
        seen[0].setdefault((d[j], d[j + 1]), []).append(j)
        seen[1].setdefault((REV[d[j]], REV[d[j + 1]]), []).append(j)
      if j >= 1:
        seen[2].setdefault((d[j], d[j - 1]), []).append(j)
    upto = i
    lim = min(1024, n - i)
    run = 1
    while run < lim and d[i + run] == d[i]:
      run += 1
    best = (run, (3 if d[i] == 0 else 1, d[i]))
    if i + 1 < n:
      w = 2
      while w < lim and d[i + w] == d[i + (w & 1)]:
        w += 1
      if w > best[0]:
        best = (w, (2, d[i], d[i + 1]))
      for cmd, table in zip((4, 5, 6), seen):
        for j in table.get((d[i], d[i + 1]), [])[-16:]:
          k = 0
          while k < lim and (d[j + k] if cmd == 4 else REV[d[j + k]] if cmd == 5 else
                             d[j - k] if j - k >= 0 else -1) == d[i + k]:
            k += 1
          if k > best[0] and (cmd != 4 or i - j <= 128 or j <= 0x7fff):
            best = (k, (cmd, j))
    ln, what = best
    if ln < 3 or what is None:
      lit.append(d[i])
      i += 1
      continue
    flush()
    cmd = what[0]
    hdr(cmd, ln)
    if cmd in (1, 2):
      out.extend(what[1:])
    elif cmd >= 4:
      j = what[1]
      out.extend([0x80 | (i - j - 1)] if i - j <= 128 else [j >> 8, j & 0xff])
    i += ln
  flush()
  out.append(0xff)
  return bytes(out)


def read_dat(path):
  d = open(path, 'rb').read()
  n, kl = struct.unpack_from('II', d, 80)
  o = 88
  sizes = struct.unpack_from('%dI' % n, d, o)
  o += 4 * n
  names = d[o:o + kl].split(b'\0')[:n]
  o += kl
  r = {}
  for nm, sz in zip(names, sizes):
    o = (o + 3) & ~3
    r[nm.decode()] = d[o:o + sz]
    o += sz
  return r


def unpack(b):  # compile_resources.py's pack_arrays, backwards
  if not b:
    return []
  fl = struct.unpack_from('H', b, len(b) - 2)[0]
  n, end = (fl & 0xfff) + 1, len(b) - 2
  fst, nuniq = list(range(n)), n
  if fl & 0x4000:
    nu = struct.unpack_from('H', b, end - 2)[0]
    end -= 2
    w = 1 if nu <= 255 else 2
    fst = list(struct.unpack_from(('%dB' if w == 1 else '%dH') % n, b, end - w * n))
    end -= w * n
    nuniq = nu + 1
  ow = 2 if fl & 0x8000 else 4
  offs = [0] + list(struct.unpack_from(('%dH' if ow == 2 else '%dI') % (nuniq - 1), b, 0))
  base = ow * (nuniq - 1)
  offs.append(end - base)
  items = [b[base + offs[k]:base + offs[k + 1]] for k in range(nuniq)]
  return [items[k] for k in fst]


def lz2_decomp(data):
  return bytes(util.decomp(0x8000, lambda e: data[e - 0x8000]))


def run(binary, rom_path, out_path, lenient=True):
  args = [binary, rom_path, out_path] + (['--lenient'] if lenient else [])
  p = subprocess.run(args, capture_output=True, text=True)
  return p.returncode, (p.stdout + p.stderr).strip()


MUT = None  # (binary, test ROM, streams, work dir), in each pool worker


def set_mut(v):
  global MUT
  MUT = v


def check_mutant(job):
  """One mutant: ('same' | 'refused', '') or ('fail', why). Kept on disk when it fails."""
  binary, rom, streams, work = MUT
  m, changes = job
  b = bytearray(rom)
  for o, v in changes:
    b[o] = v
  path = os.path.join(work, 'mut-%03d.sfc' % m)
  open(path, 'wb').write(b)
  code, msg = run(binary, path, path + '.dat')
  ref, ref_err = [], None
  try:
    ref = [lz3_decomp(b, ea) for ea, _ in streams]
  except (ValueError, IndexError) as e:
    ref_err = e
  result = ('refused', '')
  if code > 1:
    result = ('fail', 'mutant %d: the C side crashed (exit %d): %s' % (m, code, msg[-300:]))
  elif (code == 0) != (ref_err is None):
    result = ('fail', 'mutant %d: C %s, reference %s' % (m, msg, ref_err or 'ok'))
  elif code == 0:
    a = read_dat(path + '.dat')
    items = unpack(a['kGraphicsPtrs'])
    if [lz2_decomp(x) for x in items] != ref[:50] or (a['kGfx32'], a['kGfx33']) != tuple(ref[50:]):
      result = ('fail', 'mutant %d: output differs from the reference decoder' % m)
    else:
      result = ('same', '')
  if result[0] != 'fail':
    for p in (path, path + '.dat'):
      if os.path.exists(p):
        os.remove(p)
  return result


def main():
  binary, usa_path, work = sys.argv[1:4]
  mutants = int(sys.argv[4]) if len(sys.argv) > 4 else 60
  os.makedirs(work, exist_ok=True)
  usa = open(usa_path, 'rb').read()
  if len(usa) & 0x7fff == 0x200:
    usa = usa[0x200:]
  w16 = lambda ea: usa[off(ea)] | usa[off(ea) + 1] << 8
  gfx_ptrs = [usa[off(0xB9f6) + i] << 16 | usa[off(0xB9c4) + i] << 8 | usa[off(0xB992) + i]
              for i in range(50)]
  files = [bytes(util.decomp(p, lambda e: usa[off(e)])) for p in gfx_ptrs]
  g32_ea, g33_ea = 0x80000 | w16(0xB8D8), 0x80000 | w16(0xB88B)
  g32 = bytes(util.decomp(g32_ea, lambda e: usa[off(e)]))
  g33 = bytes(util.decomp(g33_ea, lambda e: usa[off(e)]))

  # The test ROM: 1 MB, the LZ3 streams in banks $10-$1E, GFX32/33 in place in bank $08
  # (their pointers keep bank $08), the hook at $00:B8E3 to a stub in bank $1F.
  rom = bytearray(usa + bytes(0x80000 - len(usa) + 0x80000))
  streams, ea = [], 0x108000
  for i, f in enumerate(files):
    s = lz3_comp(f)
    if (ea & 0x7fff) + len(s) > 0x8000:
      ea = (ea & 0xff0000) + 0x18000
    rom[off(ea):off(ea) + len(s)] = s
    rom[off(0xB992) + i], rom[off(0xB9c4) + i], rom[off(0xB9f6) + i] = ea & 0xff, ea >> 8 & 0xff, ea >> 16
    streams.append((ea, len(s)))
    ea += len(s)
  s32, s33 = lz3_comp(g32), lz3_comp(g33)
  lo = min(g32_ea, g33_ea)
  if (lo & 0x7fff) + len(s32) + len(s33) > 0x8000:
    raise SystemExit('lz3-check: GFX32/33 as LZ3 don\'t fit into bank $08')
  rom[off(lo):off(lo) + len(s32)] = s32
  rom[off(lo) + len(s32):off(lo) + len(s32) + len(s33)] = s33
  rom[off(0xB8D8):off(0xB8D8) + 2] = struct.pack('<H', lo & 0xffff)
  rom[off(0xB88B):off(0xB88B) + 2] = struct.pack('<H', (lo + len(s32)) & 0xffff)
  streams += [(lo, len(s32)), (lo + len(s32), len(s33))]
  stub = 0x1FF000
  rom[off(stub):off(stub) + 10] = b'\xc2\x21\x29\x7f\x00\x49\xff\xff\x6b\x00'
  rom[off(0xB8E3):off(0xB8E3) + 5] = bytes((0x22, stub & 0xff, stub >> 8 & 0xff, stub >> 16, 0x60))
  test_rom = os.path.join(work, 'lz3.sfc')
  open(test_rom, 'wb').write(rom)
  used = [0] * 8
  for ea, n in streams:  # what the encoder used (the check should see every command)
    r = ea
    while rom[off(r)] != 0xff:
      b = rom[off(r)]
      long = (b & 0xe0) == 0xe0
      cmd, ln = ((b >> 2) & 7, ((b & 3) << 8 | rom[off(r + 1)]) + 1) if long else (b >> 5, (b & 0x1f) + 1)
      used[cmd] += 1
      r += 2 if long else 1
      r += {0: ln, 1: 1, 2: 2, 3: 0}.get(cmd, 0)
      if cmd >= 4:
        r += 1 if rom[off(r)] & 0x80 else 2
  fail = []
  if not all(used[:7]):
    fail.append('the test ROM doesn\'t use every LZ3 command: %s' % used)

  code, msg = run(binary, test_rom, os.path.join(work, 'lz3.dat'))
  if code != 0 or 'LZ3' not in msg:
    fail.append('lenient: %s' % msg)
  else:
    a = read_dat(os.path.join(work, 'lz3.dat'))
    items = unpack(a['kGraphicsPtrs'])
    bad = [i for i in range(50) if lz2_decomp(items[i]) != files[i]]
    if bad:
      fail.append('kGraphicsPtrs entries that don\'t decompress to the USA ROM\'s: %s' % bad)
    if a['kGfx32'] != g32 or a['kGfx33'] != g33:
      fail.append('kGfx32/33 differ from the USA ROM\'s')
  code2, msg2 = run(binary, test_rom, os.path.join(work, 'strict.dat'), lenient=False)
  if code2 > 1 or 'LZ3' in msg2:
    fail.append('without --lenient, LZ3 must not be used: %s' % msg2)
  print('lz3: test ROM %s (LZ3 commands used %s); lenient: %s; strict: %s' %
        ('ok' if not fail else 'FAILED', used[:7], msg, msg2))

  rnd = random.Random(1234)
  jobs = []
  for m in range(mutants):
    changes = []
    for _ in range(rnd.choice((1, 1, 2, 4))):
      ea, n = rnd.choice(streams)
      o = off(ea) + rnd.randrange(n)
      changes.append((o, rnd.choice((rnd.randrange(256), rom[o] ^ 0x80, rom[o] ^ 0x1f, 0xff, 0xe0,
                                     0x80, 0xfc, 0x00))))
    jobs.append((m, changes))
  with multiprocessing.Pool(initializer=set_mut, initargs=((binary, bytes(rom), streams, work),)) as pool:
    results = pool.map(check_mutant, jobs)
  counts = {'same': 0, 'refused': 0}
  for kind, msg in results:
    if kind in counts:
      counts[kind] += 1
    else:
      fail.append(msg)
  print('lz3 mutants: %d decoded the same, %d refused by both' % (counts['same'], counts['refused']))
  for f in fail:
    print('FAIL: lz3: ' + f)
  sys.exit(1 if fail else 0)


if __name__ == '__main__':
  main()
