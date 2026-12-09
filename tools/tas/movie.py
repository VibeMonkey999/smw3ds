"""SNES movie files (TASes) to per-frame input, for tools/tas/verify.py (the hack survey notes, "TAS verified").

usage (python3 -I):
  movie.py info MOVIE            the header: emulator, ROM checksum, frames, resets
  movie.py dump MOVIE OUT.txt    one line per movie frame: "P1 P2 [r|p]" (tas_libretro --input)

Formats, from their public documentation (TASVideos "EmulatorResources"):
  .smv   snes9x 1.43 (version 1), 1.51 (4), 1.52+ (5): a binary header, frames + 1 input
         samples of 2 bytes per controller in the mask (1st byte: R L X A in bits 4-7, 2nd:
         Right Left Down Up Start Select Y B in bits 0-7); a sample with FF FF on every
         controller is a soft reset. Only reset-anchored movies (option bit 0) are played.
  .bk2   BizHawk: a zip; "Input Log.txt" has a LogKey ("#Reset|Power|#P1 Up|P1 Down|...") and
         one "|..|UDLR...|" line per frame, '.' = not pressed; Header.txt: SHA1, Core, emulator.
  .lsmv  lsnes: a zip; "input" has one line per subframe, a frame begins with 'F' in the
         first (system) field; gamepad fields are "BYsSudlrAXLR" ('.' = not pressed); the
         system field's 'R' is a reset. Subframes inside a frame are ORed (the SNES latches
         the pads once per frame for auto-joypad reads).
Bit order out: bit 0 B, 1 Y, 2 Select, 3 Start, 4 Up, 5 Down, 6 Left, 7 Right, 8 A, 9 X, 10 L,
11 R: the runner's (RtlRunFrame) and libretro's joypad ids.
"""
import io, json, struct, sys, zipfile

NAMES = ['B', 'Y', 'Select', 'Start', 'Up', 'Down', 'Left', 'Right', 'A', 'X', 'L', 'R']


class Movie:
  def __init__(self):
    self.frames = []      # (p1, p2, flag) flag '' / 'r' (soft reset before the frame) / 'p' (power)
    self.taps = None      # lsnes multitap16 on both ports: per frame the 8 pads (1-4 port 1, 5-8 port 2)
    self.info = {}


def _smv(data):
  m = Movie()
  if data[:4] != b'SMV\x1a':
    raise ValueError('not an SMV file')
  ver, uid, rerecords, nframes = struct.unpack_from('<IIII', data, 4)
  mask, opts, sync2, sync = data[0x14], data[0x15], data[0x16], data[0x17]
  ss_off, in_off = struct.unpack_from('<II', data, 0x18)
  ctrls = [i for i in range(5) if mask >> i & 1]
  info = {'format': 'smv', 'emulator': 'snes9x', 'smv_version': ver,
          'emulator_version': {1: '1.43', 4: '1.51', 5: '1.52+'}.get(ver, '?'),
          'rerecords': rerecords, 'frames': nframes, 'controllers': [c + 1 for c in ctrls],
          'from_reset': bool(opts & 1), 'pal': bool(opts & 2), 'sync_options': '%02x %02x' % (sync, sync2)}
  sample = 2 * len(ctrls)
  hdr = 0x20 if ver == 1 else 0x40
  if ver != 1:
    nsamples = struct.unpack_from('<I', data, 0x20)[0]
    info['samples'] = nsamples
    pt = data[0x24], data[0x25]
    info['port_types'] = list(pt)
    extra = {2: 5, 3: 6, 4: 11}
    sample += sum(extra.get(t, 0) for t in pt)
  if sync & 1 and sync & 0x40:  # the ROM info block right before the savestate
    r = data[ss_off - 30:ss_off]
    info['rom_crc32'] = '%08x' % struct.unpack_from('<I', r, 3)[0]
    info['rom_name'] = r[7:30].split(b'\0')[0].decode('latin-1').strip()
  meta = data[hdr:ss_off - (30 if sync & 0x41 == 0x41 else 0)]
  try:
    info['metadata'] = meta.decode('utf-16-le').rstrip('\0')
  except UnicodeDecodeError:
    pass
  count = (nframes + 1) if ver == 1 else info['samples'] + 1
  for i in range(count):
    o = in_off + i * sample
    if o + sample > len(data):
      break
    pads = []
    raw = data[o:o + 2 * len(ctrls)]
    if len(raw) and all(b == 0xFF for b in raw):
      m.frames.append((0, 0, 'r'))
      continue
    for c in range(len(ctrls)):
      lo, hi = raw[2 * c], raw[2 * c + 1]
      v = hi << 8 | lo  # 0x8000 B .. 0x0100 Right, 0x80 A, 0x40 X, 0x20 L, 0x10 R
      out = 0
      for b in range(12):
        if v >> (15 - b) & 1:
          out |= 1 << b
      pads.append(out)
    pads += [0, 0]
    p1 = pads[ctrls.index(0)] if 0 in ctrls else 0
    p2 = pads[ctrls.index(1)] if 1 in ctrls else 0
    m.frames.append((p1, p2, ''))
  m.info = info
  return m


def _bk2(z):
  m = Movie()
  hdr = {}
  for l in z.read('Header.txt').decode('utf-8', 'replace').splitlines():
    k, _, v = l.partition(' ')
    hdr[k] = v.strip()
  info = {'format': 'bk2', 'emulator': 'BizHawk', 'emulator_version': hdr.get('emuVersion', hdr.get('OriginalEmuVersion', '?')),
          'core': hdr.get('Core', '?'), 'rom_sha1': hdr.get('SHA1', '').lower(), 'rom_name': hdr.get('GameName', ''),
          'rerecords': int(hdr.get('rerecordCount', '0') or 0), 'platform': hdr.get('Platform', ''),
          'starts_from_savestate': hdr.get('StartsFromSavestate', 'False'),
          'starts_from_saveram': hdr.get('StartsFromSaveRam', 'False')}
  for n in z.namelist():
    if n.lower() == 'syncsettings.json':
      try:
        info['sync_settings'] = json.loads(z.read(n).decode('utf-8', 'replace'))
      except ValueError:
        pass
  log = z.read('Input Log.txt').decode('utf-8', 'replace').splitlines()
  keys = []
  for l in log:
    if l.startswith('LogKey:'):
      for grp in l[7:].split('#'):
        keys.append([k for k in grp.split('|') if k])
      keys = [g for g in keys if g]
  for l in log:
    if not l.startswith('|'):
      continue
    groups = l.strip().strip('|').split('|')
    p = [0, 0]
    flag = ''
    for gi, g in enumerate(groups):
      names = keys[gi] if gi < len(keys) else []
      if len(g) != len(names):  # analog fields (not on a SNES pad): skip
        continue
      for ch, name in zip(g, names):
        if ch == '.' or ch == ' ':
          continue
        if name == 'Reset':
          flag = 'r'
        elif name == 'Power':
          flag = 'p'
        elif name[:1] == 'P' and ' ' in name:
          pl, btn = name.split(' ', 1)
          pi = int(pl[1:]) - 1 if pl[1:].isdigit() else -1
          if 0 <= pi < 2 and btn in NAMES:
            p[pi] |= 1 << NAMES.index(btn)
    m.frames.append((p[0], p[1], flag))
  info['frames'] = len(m.frames)
  info['log_key'] = keys
  m.info = info
  return m


LSNES_PAD = 'BYsSudlrAXLR'


def _lsmv(z):
  m = Movie()
  names = z.namelist()
  def txt(n):
    return z.read(n).decode('utf-8', 'replace').strip() if n in names else ''
  info = {'format': 'lsmv', 'emulator': 'lsnes', 'gametype': txt('gametype'), 'core': txt('coreversion'),
          'emulator_version': txt('systemid'), 'port1': txt('port1'), 'port2': txt('port2'),
          'rerecords': txt('rerecords'), 'starts_from_savestate': 'savestate' in names}
  settings = {n[8:]: txt(n) for n in names if n.startswith('setting.')}  # e.g. alttimings (poll timings)
  if settings:
    info['settings'] = settings
  if 'starttime.second' in names:
    info['starttime'] = txt('starttime.second')
  for n in names:
    if n.endswith('.sha256') or n.endswith('sha256') or n in ('romhash', 'slotahash'):
      info.setdefault('rom_hashes', {})[n] = txt(n)
  cur = None
  taps, tap = [], None
  for l in z.read('input').decode('utf-8', 'replace').splitlines():
    if not l:
      continue
    fields = l.split('|')
    sysf = fields[0]
    if sysf.startswith('F'):
      if cur is not None:
        m.frames.append(tuple(cur))
        taps.append(tap)
      cur, tap = [0, 0, ''], [0] * 8
    elif cur is None:
      cur, tap = [0, 0, ''], [0] * 8
    if 'R' in sysf[1:2]:
      cur[2] = 'r'
    pads = fields[1:]
    if len(pads) == 8:  # multitap16 on both ports: pads 1-4 on port 1, 5-8 on port 2
      for pi, f in enumerate(pads):  # 16-button pads (gamepad16): bits 12-15, read by code run from the pads
        for i, ch in enumerate(f.strip()[:16]):
          if ch not in '. ':
            tap[pi] |= 1 << i
      pads = [pads[0], pads[4]]
    for pi, f in enumerate(pads[:2]):
      f = f.strip()
      for i, ch in enumerate(f[:12]):
        if ch not in '. ':
          cur[pi] |= 1 << i  # BYsSudlrAXLR: the same order as the runner's bits
  if cur is not None:
    m.frames.append(tuple(cur))
    taps.append(tap)
  if any(any(t[1:4]) or any(t[5:]) for t in taps):  # pads other than each port's first used
    m.taps = taps
  info['frames'] = len(m.frames)
  m.info = info
  return m


def load(path):
  data = open(path, 'rb').read()
  if data[:4] == b'SMV\x1a':
    m = _smv(data)
  else:
    z = zipfile.ZipFile(io.BytesIO(data))
    n = z.namelist()
    if 'Input Log.txt' in n:
      m = _bk2(z)
    elif 'input' in n:
      m = _lsmv(z)
    else:
      raise ValueError('unknown movie format: ' + path)
  m.info['resets'] = [i for i, f in enumerate(m.frames) if f[2] == 'r']
  m.info['powers'] = [i for i, f in enumerate(m.frames) if f[2] == 'p']
  opp = sum(1 for p1, p2, _ in m.frames if (p1 & 0x30) == 0x30 or (p1 & 0xC0) == 0xC0)
  m.info['opposing_dpad_frames'] = opp
  if m.taps:
    m.info['multitap_pads_used'] = True
  return m


def dump(m, out):
  """tas_libretro's --input: "P1 P2 [r|p]", or with m.taps the 8 multitap pads "P1 .. P8 [r|p]"."""
  with open(out, 'w') as f:
    for i, (p1, p2, fl) in enumerate(m.frames):
      pads = m.taps[i] if m.taps else (p1, p2)
      f.write(' '.join('%03x' % p for p in pads) + (' ' + fl if fl else '') + '\n')


def main():
  if len(sys.argv) >= 3 and sys.argv[1] == 'info':
    m = load(sys.argv[2])
    print(json.dumps(m.info, indent=1, default=str))
  elif len(sys.argv) >= 4 and sys.argv[1] == 'dump':
    dump(load(sys.argv[2]), sys.argv[3])
  else:
    print(__doc__)
    sys.exit(2)


if __name__ == '__main__':
  main()
