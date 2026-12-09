"""ROM hack survey (the hack survey notes): how a hack would load and play on the console.

usage (run with python3 -I; tools/hack-survey/build.sh first):
  survey.py DIR...              every step for each hack folder
  survey.py --steps prepare,static,convert,run,ref,sheet DIR...
  survey.py --setup tools/hack-survey/popular.tsv SURVEY   one folder per listed hack, with
                                meta.json and an empty download/ (put the hack's .zip there)
  survey.py --table DIR...      a the hack survey notes table row per hack folder
  survey.py --classify DIR...   the class from the measurement and the person's call:
                                verdict.json "class" (see "classes" below)
  survey.py --accuracy-table DIR...  a the hack survey notes row per hack: class, first difference

The classes (the hack survey notes): TAS verified (Accurate, and a TAS of the same ROM plays
through identically: tools/tas/verify.py), Accurate (measured: accuracy.py), Playable, Some issues, Broken,
Not supported. The last four are a person's call after looking at sheet.png: write it to
DIR/verdict.json, {"playability": "A", "note": "..."} (A-D), then --classify.

A hack folder (<main>/.tools/hacks/survey/<id-shortname>/, git-ignored) holds the download
in download/ (a .zip with a .bps/.ips, or the patch itself), or an already patched hack.sfc.
Downloads are untrusted: zip members are read in memory and only patch files are written,
under plain names, to patch/; nothing from them is ever run. Results in the folder:
  hack.sfc        the patched ROM (header-less), made from the user's USA ROM
  hack.dat        the console's converter output (--lenient, the ROM inside)
  run/, ref/      the C port's run (PC runner, the 3DS game flags) and snes9x's run
  sheet.png       C frames (top row) next to snes9x frames of the same moments (bottom)
  report.json     everything measured
Nothing here may be committed (ROM data).
"""
import json, os, re, struct, subprocess, sys, zipfile, zlib

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, '.tools', 'hack-survey')


def main_checkout():
  try:
    common = subprocess.run(['git', '-C', ROOT, 'rev-parse', '--git-common-dir'], capture_output=True,
                            text=True).stdout.strip()
    return os.path.dirname(os.path.abspath(os.path.join(ROOT, common)))
  except OSError:
    return ROOT


MAIN = main_checkout()
USA_ROM = os.path.join(MAIN, 'roms', 'Super_Mario_World_(U).smc')
SNES9X = os.path.join(MAIN, '.tools', 'snes9x', 'snes9x_libretro.so')
HARNESS = os.path.join(MAIN, '.tools', 'retro_harness')
# Lunar Magic hacks without custom code (and AddmusicK's own sites), for the custom-code
# estimate: what these change in banks $00-$05 is Lunar Magic's (or AddmusicK's).
LM_BASELINE = ['.tools/hacks/redrawn.sfc', '.tools/hacks/enhanced.sfc', '.tools/hacks/web/seven_vanilla.sfc']
AMK_BASELINE = ['.tools/hacks/nsmb.sfc', '.tools/hacks/web/smb3levels.sfc', '.tools/hacks/web/spesh2.sfc']
UBER_HOOKS = [0x9322, 0xA242, 0xA5EE, 0x804E, 0x806B, 0x8176]
FRAMES = 12000


def headerless(r):
  return r[0x200:] if (len(r) & 0x7FFF) == 0x200 else r


def read(p):
  with open(p, 'rb') as f:
    return f.read()


def pc(snes):  # LoROM SNES address -> PC offset
  return ((snes >> 16) & 0x7F) << 15 | (snes & 0x7FFF)


# ---- patches -------------------------------------------------------------------------

def bps_int(d, i):
  v, s = 0, 1
  while True:
    x = d[i]; i += 1
    v += (x & 0x7F) * s
    if x & 0x80:
      return v, i
    s <<= 7
    v += s


def apply_bps(src, p):
  if p[:4] != b'BPS1':
    raise ValueError('not a BPS patch')
  src_crc, dst_crc, patch_crc = struct.unpack('<III', p[-12:])
  if zlib.crc32(p[:-4]) != patch_crc:
    raise ValueError('BPS patch is damaged (its own CRC)')
  i = 4
  ssize, i = bps_int(p, i)
  dsize, i = bps_int(p, i)
  msize, i = bps_int(p, i)
  i += msize
  if ssize != len(src) or zlib.crc32(src) != src_crc:
    raise ValueError('source %d bytes CRC %08x, patch wants %d bytes CRC %08x'
                     % (len(src), zlib.crc32(src), ssize, src_crc))
  out = bytearray(dsize)
  o = sr = tr = 0
  end = len(p) - 12
  while i < end:
    c, i = bps_int(p, i)
    n, cmd = (c >> 2) + 1, c & 3
    if cmd == 0:
      out[o:o + n] = src[o:o + n]; o += n
    elif cmd == 1:
      out[o:o + n] = p[i:i + n]; i += n; o += n
    else:
      d, i = bps_int(p, i)
      d = -(d >> 1) if d & 1 else d >> 1
      if cmd == 2:
        sr += d
        out[o:o + n] = src[sr:sr + n]; sr += n; o += n
      else:
        tr += d
        for _ in range(n):
          out[o] = out[tr]; o += 1; tr += 1
  if zlib.crc32(out) != dst_crc:
    raise ValueError('result CRC differs from the patch\'s target CRC')
  return bytes(out)


def apply_ips(src, p):
  if p[:5] != b'PATCH':
    raise ValueError('not an IPS patch')
  out = bytearray(src)
  i = 5
  while i + 3 <= len(p):
    if p[i:i + 3] == b'EOF' and i + 3 in (len(p), len(p) - 3):
      if i + 6 == len(p):  # truncation extension
        del out[int.from_bytes(p[i + 3:i + 6], 'big'):]
      return bytes(out)
    off = int.from_bytes(p[i:i + 3], 'big'); n = int.from_bytes(p[i + 3:i + 5], 'big'); i += 5
    if n:
      data = p[i:i + n]; i += n
    else:
      rl = int.from_bytes(p[i:i + 2], 'big'); data = p[i + 2:i + 3] * rl; i += 3
    if off + len(data) > len(out):
      out.extend(b'\0' * (off + len(data) - len(out)))
    out[off:off + len(data)] = data
  raise ValueError('IPS patch has no EOF')


def looks_lorom(r):
  if len(r) < 0x8000:
    return False
  if r[0x7F0A0:0x7F0AB] == b'Lunar Magic':
    return True
  c, cc = struct.unpack('<HH', r[0x7FDC:0x7FE0])
  return (c ^ cc) == 0xFFFF and r[0x7FC0:0x7FD0].isascii()


def prepare(d, rep):
  out = os.path.join(d, 'hack.sfc')
  dl = os.path.join(d, 'download')
  if not os.path.isdir(dl):
    if os.path.exists(out):
      rep['patch'] = 'given as a ROM'
      return
    raise RuntimeError('no download/ and no hack.sfc')
  pdir = os.path.join(d, 'patch')
  os.makedirs(pdir, exist_ok=True)
  patches = []  # (name, bytes)
  for f in sorted(os.listdir(dl)):
    data = read(os.path.join(dl, f))
    if data[:4] == b'PK\3\4':
      with zipfile.ZipFile(os.path.join(dl, f)) as z:
        for m in z.infolist():
          base = re.sub(r'[^A-Za-z0-9._-]', '_', os.path.basename(m.filename))
          if base.lower().endswith(('.bps', '.ips')) and m.file_size < 64 << 20:
            patches.append((base, z.read(m)))
          elif base.lower().endswith(('.txt', '.md', '.nfo')) and m.file_size < 1 << 20:
            with open(os.path.join(pdir, base + '.readme'), 'wb') as g:  # read as text only
              g.write(z.read(m))
          elif base.lower().endswith(('.7z', '.rar', '.zip')):
            rep.setdefault('notes', []).append('nested archive %s not opened' % base)
    elif data[:4] == b'BPS1' or data[:5] == b'PATCH':
      patches.append((re.sub(r'[^A-Za-z0-9._-]', '_', f), data))
    elif data[:2] in (b'7z', b'Ra'):
      rep.setdefault('notes', []).append('%s: 7z/rar archive, not supported' % f)
  for name, data in patches:
    with open(os.path.join(pdir, name), 'wb') as g:
      g.write(data)
  rep['patch_files'] = [n for n, _ in patches]
  if not patches:
    raise RuntimeError('no .bps/.ips patch in the download')
  # The main patch: the one popular.tsv names (its "patch" column, part of the file name:
  # a zip with versions or languages), then BPS before IPS, then the biggest (a hack's
  # extras are small).
  want = (rep.get('patch_choice') or '').lower()
  patches.sort(key=lambda t: (not (want and want in t[0].lower()), not t[0].lower().endswith('.bps'), -len(t[1])))
  usa = headerless(read(USA_ROM))
  errors = []
  for name, data in patches:
    try:
      if data[:4] == b'BPS1':
        try:
          r = apply_bps(usa, data); how = 'BPS, header-less ROM'
        except ValueError as e:
          if 'source' not in str(e):
            raise
          r = apply_bps(b'\0' * 0x200 + usa, data); how = 'BPS, ROM with a 512-byte header'
      else:
        a, b = apply_ips(usa, data), apply_ips(b'\0' * 0x200 + usa, data)[0x200:]
        if looks_lorom(a) and (not looks_lorom(b) or a[0x7F0A0:0x7F0AB] == b'Lunar Magic'):
          r, how = a, 'IPS, header-less ROM'
        elif looks_lorom(b):
          r, how = b, 'IPS, ROM with a 512-byte header'
        else:
          raise ValueError('IPS result has no valid ROM header either way')
      r = headerless(r)
      with open(out, 'wb') as g:
        g.write(r)
      rep['patch'] = '%s (%s)' % (name, how)
      if len(patches) > 1:
        rep.setdefault('notes', []).append('%d patches in the download, used %s' % (len(patches), name))
      return
    except ValueError as e:
      errors.append('%s: %s' % (name, e))
  raise RuntimeError('patch does not apply: ' + '; '.join(errors))


# ---- static markers --------------------------------------------------------------------

_masks = None


def masks(usa):
  global _masks
  if _masks is None:
    def changed(p):
      r = headerless(read(os.path.join(MAIN, p)))
      return {i for i in range(0x30000) if r[i] != usa[i]}
    lm = set().union(*[changed(p) for p in LM_BASELINE])
    amk = None
    for p in AMK_BASELINE:
      c = changed(p) - lm
      amk = c if amk is None else amk & c
    _masks = lm | amk
  return _masks


def static(d, rep):
  r = headerless(read(os.path.join(d, 'hack.sfc')))
  usa = headerless(read(USA_ROM))
  s = rep['static'] = {}
  s['size_kb'] = len(r) // 1024
  s['title'] = r[0x7FC0:0x7FD5].decode('latin-1').strip()
  s['map_mode'] = '%02x' % r[0x7FD5]
  s['sa1'] = r[0x7FD5] == 0x23
  s['fastrom'] = bool(r[0x7FD5] & 0x10)
  v = r[0x7F0A0:0x7F0B8]
  s['lm'] = v[20:24].decode('latin-1') if v[:20] == b'Lunar Magic Version ' else (
    'Lunar Magic?' if v[:11] == b'Lunar Magic' else None)
  s['pixi'] = r[0x17FE2:0x17FE6] == b'STSD'
  s['uberasm'] = [('%04x' % a) for a in UBER_HOOKS if r[a - 0x8000] == 0x5C]
  s['amk'] = len(r) > 0x70004 and r[0x70000:0x70004] == b'@AMK'
  # Other music: the game's sound data (bank $0E, before Lunar Magic's area) changed.
  s['music_bytes_changed'] = sum(1 for i in range(0x70000, 0x78000) if r[i] != usa[i]) if not s['amk'] else None
  h = r[0x38E3:0x38E8]
  lz3 = False
  if h[0] == 0x22 and h[4] == 0x60:
    t = pc(h[1] | h[2] << 8 | h[3] << 16)
    lz3 = b'\x29\x7f\x00\x49\xff\xff' in r[t:t + 512]
  s['lz3'] = lz3
  if len(r) >= 0x80000:
    m = masks(usa)
    custom = [i for i in range(0x30000) if r[i] != usa[i] and i not in m]
    s['custom_bytes_00_03'] = sum(1 for i in custom if i < 0x20000)
    s['custom_bytes_04_05'] = sum(1 for i in custom if i >= 0x20000)
    hij = 0
    for i in range(0x30000 - 3):
      if r[i] in (0x22, 0x5C) and (r[i + 3] & 0x7F) >= 0x10 and r[i + 3] not in (0x7E, 0x7F):
        ch = [j for j in range(i, i + 4) if r[j] != usa[j]]
        if ch and any(j not in m for j in ch):
          hij += 1
    s['hijacks'] = hij  # JSL/JML into expanded banks, outside Lunar Magic's/AddmusicK's sites
  # What the console's picker does before converting (main_3ds.c AssetsFromRomPath).
  if s['sa1']:
    s['console'] = 'refused: SA-1'
  elif len(r) == 0x80000:
    s['console'] = 'refused: 512 KB, taken for the unmodified game (its patch fails)'
  elif r[0x7FC0:0x7FD0] != b'SUPER MARIOWORLD' and not s['lm']:
    s['console'] = 'refused: not Super Mario World'
  else:
    s['console'] = 'converted'


# ---- the console's converter ---------------------------------------------------------------

def convert(d, rep):
  c = rep['convert'] = {}
  if rep['static']['console'] != 'converted':
    c['result'] = rep['static']['console']
    return
  p = subprocess.run([os.path.join(TOOLS, 'assets_compile'), os.path.join(d, 'hack.sfc'),
                      os.path.join(d, 'hack.dat'), '--lenient'], capture_output=True, text=True, timeout=120)
  c['exit'] = p.returncode
  c['result'] = p.stdout.strip().splitlines()[0] if p.stdout.strip() else p.stderr.strip()[:300]
  w = [l for l in p.stdout.splitlines() if l.startswith('warnings:')]
  if w:
    c['warnings'] = w[0][:1500]


# ---- runs -------------------------------------------------------------------------------

def modes_summary(trace):
  """trace: list of (frame, mode, translevel, anim). -> what happened, frames of interest."""
  info = {'title': None, 'ow': None, 'levels': [], 'deaths': 0, 'level_frames': 0, 'max_mode': 0}
  prev = prev_anim = None
  ow_done = False
  for f, mode, tl, anim in trace:
    info['max_mode'] = max(info['max_mode'], mode)
    if mode == 0x07 and info['title'] is None:
      info['title'] = f
    if mode == 0x0E and info['ow'] is None:
      info['ow'] = f
    if mode == 0x0E and not ow_done:
      info['ow_len'] = info.get('ow_len', 0) + 1
    ow_done = ow_done or (info.get('ow_len') and mode != 0x0E)  # the first stay is over
    if mode == 0x14:
      info['level_frames'] += 1
      if prev != 0x14:
        info['levels'].append([f, tl, 0])
      info['levels'][-1][2] += 1
      if anim == 9 and prev_anim != 9:
        info['deaths'] += 1
    prev, prev_anim = mode, anim
  return info


def pick_frames(info, total):
  """C/ref frames of the same moments: title, overworld, first levels."""
  shots = []
  if info['title'] is not None:
    shots.append(('title', info['title'] + 90))
  if info['ow'] is not None:  # late in the first stay on the overworld (A leaves it)
    shots.append(('overworld', info['ow'] + max(0, min(info.get('ow_len', 1) - 3, 60))))
  seen = 0
  for f, tl, n in info['levels']:
    if n < 150:
      continue
    shots.append(('level %02x' % tl, f + 120))
    if n > 900:
      shots.append(('level %02x +600' % tl, f + 720))
    seen += 1
    if seen == 3:
      break
  return [(l, f) for l, f in shots if f < total][:8]


def parse_trace(text, prefix='[trace]'):
  out = []
  for line in text.splitlines():
    if line.startswith(prefix):
      p = line.split()
      out.append((int(p[1]), int(p[2], 16), int(p[3], 16), int(p[4], 16)))
  return out


def run(d, rep):
  c = rep['run'] = {}
  dat = os.path.join(d, 'hack.dat')
  if not os.path.exists(dat) or rep.get('convert', {}).get('exit') != 0:
    c['result'] = 'not run (not converted)'
    return
  rd = os.path.join(d, 'run')
  os.makedirs(os.path.join(rd, 'saves'), exist_ok=True)
  for f in os.listdir(os.path.join(rd, 'saves')):
    os.remove(os.path.join(rd, 'saves', f))
  args = [os.path.join(TOOLS, 'runner'), dat, str(FRAMES), 'hashes.txt', '--random', '7:300',
          '--random-menus', '--trace', '100,13bf,71']
  try:
    p = subprocess.run(args, cwd=rd, capture_output=True, text=True, timeout=120)
    c['exit'] = p.returncode
    out, err = p.stdout, p.stderr
  except subprocess.TimeoutExpired as e:
    c['exit'] = 'timeout (hang)'
    out = (e.stdout or b'').decode('latin-1') if isinstance(e.stdout, bytes) else (e.stdout or '')
    err = (e.stderr or b'').decode('latin-1') if isinstance(e.stderr, bytes) else (e.stderr or '')
  trace = parse_trace(out)
  c['frames_run'] = len(trace)
  c['stderr'] = '\n'.join(l for l in err.splitlines()[-5:])[:500]
  info = modes_summary(trace)
  c.update({k: info[k] for k in ('title', 'ow', 'deaths', 'level_frames')})
  c['level_entries'] = len(info['levels'])
  c['translevels'] = sorted({'%02x' % tl for _, tl, _ in info['levels']})
  # Frozen picture: the longest run of one frame hash (a hang in the game shows as one).
  hashes = []
  try:
    with open(os.path.join(rd, 'hashes.txt')) as f:
      hashes = [l.split()[1] for l in f if len(l.split()) > 1]
  except OSError:
    pass
  longest = cur = 0
  for i in range(1, len(hashes)):
    cur = cur + 1 if hashes[i] == hashes[i - 1] else 0
    longest = max(longest, cur)
  c['longest_still'] = longest
  c['distinct_frames'] = len(set(hashes))
  shots = pick_frames(info, len(trace))
  c['shots'] = shots
  if shots:
    sd = os.path.join(rd, 'shots')
    os.makedirs(sd, exist_ok=True)
    for f in os.listdir(os.path.join(rd, 'saves')):
      os.remove(os.path.join(rd, 'saves', f))
    last = max(f for _, f in shots)
    subprocess.run(args[:2] + [str(last + 1), '/dev/null'] + args[4:] +
                   ['--dump', ','.join(str(f) for _, f in shots), '--dump-dir', sd],
                   cwd=rd, capture_output=True, timeout=120)
  ok = c['exit'] == 0
  c['result'] = 'ran %d frames' % len(trace) if ok else 'stopped at frame %d: exit %s %s' % (
    len(trace), c['exit'], c['stderr'].splitlines()[-1] if c['stderr'] else '')


def ref(d, rep):
  """snes9x on the hack with menu presses: the real hack's title, overworld and levels."""
  c = rep['ref'] = {}
  if not os.path.exists(HARNESS) or not os.path.exists(SNES9X):
    c['result'] = 'no snes9x'
    return
  rd = os.path.join(d, 'ref')
  for sub in ('sys', 'save', 'out'):
    os.makedirs(os.path.join(rd, sub), exist_ok=True)
  hack = os.path.join(d, 'hack.sfc')

  def go(frames, presses, shots=None):
    for f in os.listdir(os.path.join(rd, 'save')):
      os.remove(os.path.join(rd, 'save', f))
    a = [HARNESS, '--core', SNES9X, '--game', hack, '--system', os.path.join(rd, 'sys'),
         '--save', os.path.join(rd, 'save'), '--out', os.path.join(rd, 'out'), '--frames', str(frames),
         '--trace', '100,13bf,71']
    for p in presses:
      a += ['--press', p]
    if shots:
      a += ['--shot', ','.join(str(f) for f in shots)]
    p = subprocess.run(a, capture_output=True, text=True, timeout=300)
    return parse_trace(p.stdout)

  t = go(6000, [])
  title = next((f for f, m, _, _ in t if m == 0x07), None)
  c['title'] = title
  if title is None:
    c['result'] = 'no title screen (game mode 7) in 6000 frames'
    return
  # START on the title, then A every 32 frames (file and player select, the intro message,
  # the overworld's level tile; in a level A is a spin jump).
  presses = ['start:%d-%d' % (title + 40, title + 44)]
  for f in range(title + 120, title + 3300, 32):
    presses.append('a:%d-%d' % (f, f + 4))
  frames = title + 4000
  t = go(frames, presses)
  info = modes_summary(t)
  c.update({k: info[k] for k in ('ow', 'deaths', 'level_frames')})
  c['level_entries'] = len(info['levels'])
  c['translevels'] = sorted({'%02x' % tl for _, tl, _ in info['levels']})
  shots = pick_frames(info, frames)
  c['shots'] = shots
  out = os.path.join(rd, 'out')
  for f in os.listdir(out):
    os.remove(os.path.join(out, f))
  if shots:
    go(max(f for _, f in shots) + 2, presses, [f for _, f in shots])
  c['result'] = 'ok'


def sheet(d, rep):
  from PIL import Image, ImageDraw
  rows = []
  for side, pat in (('C port', 'run/shots/frame_%05d.ppm'), ('snes9x', 'ref/out/frame_%05d.png')):
    ims = []
    for label, f in rep.get('run' if side == 'C port' else 'ref', {}).get('shots', []):
      p = os.path.join(d, pat % f)
      if os.path.exists(p):
        ims.append(('%s %s f%d' % (side, label, f), Image.open(p).convert('RGB').crop((0, 0, 256, 224))))
    rows.append(ims)
  cols = max([len(r) for r in rows] + [1])
  W, H = 256, 224 + 12
  im = Image.new('RGB', (cols * W, 2 * H + 14), (40, 40, 40))
  dr = ImageDraw.Draw(im)
  name = rep.get('name', os.path.basename(d))
  dr.text((4, 1), '%s  [%s]' % (name, rep.get('convert', {}).get('result', '')[:120]), fill=(255, 255, 255))
  for y, r in enumerate(rows):
    for x, (label, pic) in enumerate(r):
      dr.text((x * W + 2, 14 + y * H), label, fill=(255, 255, 0))
      im.paste(pic, (x * W, 14 + y * H + 12))
  im.save(os.path.join(d, 'sheet.png'))


def accuracy(d, rep):
  """The Accurate class: the port against the hack's ROM, frame for frame (accuracy.py)."""
  sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
  import accuracy as acc
  rep['accuracy'] = acc.measure(d, rep)


STEPS = {'prepare': prepare, 'static': static, 'convert': convert, 'run': run, 'ref': ref, 'sheet': sheet,
         'accuracy': accuracy}


def survey(d, steps):
  rp = os.path.join(d, 'report.json')
  rep = json.load(open(rp)) if os.path.exists(rp) else {}
  meta = os.path.join(d, 'meta.json')  # name, author, url, popularity (written by hand)
  if os.path.exists(meta):
    rep.update(json.load(open(meta)))
  for s in steps:
    try:
      STEPS[s](d, rep)
    except Exception as e:  # recorded; the next hack goes on
      rep.setdefault('errors', {})[s] = '%s: %s' % (type(e).__name__, e)
      if s == 'prepare':
        break
  with open(rp, 'w') as f:
    json.dump(rep, f, indent=1)
  return rep


def setup(tsv, top):
  for line in open(tsv, encoding='utf-8'):
    if line.startswith('#') or not line.strip():
      continue
    cols = line.rstrip('\n').split('\t') + ['', '']
    rank, slug, name, author, sid, dl, rating, year, typ, pop, version, choice = cols[:12]
    d = os.path.join(top, slug)
    os.makedirs(os.path.join(d, 'download'), exist_ok=True)
    url = 'https://www.smwcentral.net/?p=section&a=details&id=' + sid if sid.isdigit() else None
    with open(os.path.join(d, 'meta.json'), 'w') as f:
      json.dump({'rank': int(rank), 'name': name, 'author': author, 'smwc_id': sid, 'url': url,
                 'downloads': dl, 'rating': rating, 'year': year, 'type': typ, 'popularity': pop, 'version': version, 'patch_choice': choice}, f, indent=1)


# ---- classes ---------------------------------------------------------------------------
# verdict.json (per hack folder; written by --classify, edited by hand):
#   "class"        the class, one of CLASSES (computed: never edit it, use "override")
#   "accurate"     true when the class is "accurate"
#   "playability"  a person's call after looking at sheet.png: "A" playable, "B" some issues,
#                  "C" broken, "D" not supported (before 2026-12-07 this was "class")
#   "note"         what the sheet shows
#   "override"     optional, a person's call that replaces the computed class (a CLASSES
#                  name), with "override_why"; e.g. a difference the measurement can't avoid
#   "accuracy_summary" the measurement in a line (report.json "accuracy"), "measured_on" its commit
#   "tas"          written by tools/tas/verify.py: {"url", "emulator", "frames", "result", "runs":
#                  {entry id: one TAS's run}}; "result" "verified" = a TAS of this very ROM synced
#                  in the reference (snes9x, and the runner's SNES with it) and the port matched it
#                  frame for frame to the TAS's goal
# The class: "override" if set; else "accurate" when the measurement says so (accuracy.py:
# pictures and game RAM identical to the hack's ROM for the whole run, the music the same)
# and the person's call is A (or none yet), and "tas" (TAS verified) when it is also verified
# by a TAS of the same ROM (tas_verified); else the person's call by letter.
CLASSES = ('tas', 'accurate', 'playable', 'issues', 'broken', 'unsupported')
LETTER_CLASS = {'A': 'playable', 'B': 'issues', 'C': 'broken', 'D': 'unsupported'}
CLASS_LABEL = {'tas': 'TAS verified', 'accurate': 'Accurate', 'playable': 'Playable', 'issues': 'Some issues', 'broken': 'Broken',
               'unsupported': 'Not supported'}


def git_head():
  try:
    return subprocess.run(['git', '-C', ROOT, 'rev-parse', '--short', 'HEAD'], capture_output=True,
                          text=True).stdout.strip()
  except OSError:
    return ''


def tas_verified(v):
  """A TAS run of the survey's own hack.sfc (the checksum the movie expects) verified."""
  runs = (v.get('tas') or {}).get('runs', {}) if isinstance(v.get('tas'), dict) else {}
  return any(r.get('result') == 'verified' and r.get('survey_rom') and r.get('rom_match') for r in runs.values())


def classify(d):
  vp = os.path.join(d, 'verdict.json')
  v = json.load(open(vp)) if os.path.exists(vp) else {}
  if v.get('class') in LETTER_CLASS and 'playability' not in v:  # the old format
    v['playability'] = v['class']
  rp = os.path.join(d, 'report.json')
  rep = json.load(open(rp)) if os.path.exists(rp) else {}
  acc = rep.get('accuracy', {})
  letter = v.get('playability')
  if not letter and rep.get('convert', {}).get('result', 'ok').startswith(('refused', 'error')):
    letter = 'D'
  measured = bool(acc.get('accurate'))
  if v.get('override') in CLASSES:
    c = v['override']
  elif measured and letter in (None, 'A'):
    c = 'tas' if tas_verified(v) else 'accurate'
  else:
    c = LETTER_CLASS.get(letter)
  v['class'] = c
  v['accurate'] = c in ('tas', 'accurate')
  if acc:
    v['accuracy_summary'] = acc_summary(acc)
    v['measured_on'] = acc.get('commit', '')
  if measured and letter not in (None, 'A') and not v.get('override'):
    v['accuracy_summary'] += ' (the person\'s call is %s: kept)' % letter
  with open(vp, 'w') as f:
    json.dump(v, f, indent=1)
  return v


def acc_summary(acc):
  """One line: why a hack is or isn't Accurate."""
  if 'first_diff' not in acc:
    return acc.get('result', '')
  f = acc['first_diff']
  aud = acc.get('audio', {}).get('result', '')
  if f is None:
    return 'identical for %d frames; audio %s' % (acc.get('frames_c', 0), aud)
  if acc.get('rom_exit') not in (0, None) and f >= acc.get('frames_rom', 0):
    return 'not measurable: the ROM run stopped at frame %d (%s)' % (acc.get('frames_rom', 0),
                                                                    acc.get('rom_error', '')[:80])
  at = acc.get('at') or {}
  where = []
  if 'mode' in acc['what']:
    where.append('game mode')
  if acc.get('ram_regions') and 'ram' in acc['what']:
    where.append('RAM: ' + ', '.join(acc['ram_regions'][:3]))
  if 'picture' in acc['what']:
    box = acc.get('picture', {}).get('box')
    where.append('picture' + (' (%d,%d)-(%d,%d)' % tuple(box) if box else ''))
  pf, mf = acc.get('first_picture_diff'), acc.get('first_mode_diff')
  # (accuracy.py compares up to the first game-mode difference: the runs go apart there)
  pics = ('first differ at frame %d' % pf if pf is not None else 'identical for the whole run' if mf is None
          else 'identical until the game modes differ (frame %d)' % mf)
  return 'first differs at frame %d (game mode %s, level %s): %s; pictures %s; audio %s' % (
    f, at.get('mode', '?'), at.get('level', '?'), '; '.join(where) or ', '.join(acc['what']), pics, aud)


def accuracy_row(d):
  rep = {}
  for n in ('meta.json', 'report.json', 'verdict.json'):
    p = os.path.join(d, n)
    if os.path.exists(p):
      rep.update(json.load(open(p)))
  acc = rep.get('accuracy') if isinstance(rep.get('accuracy'), dict) else {}
  if not acc:  # verdict.json's summary string replaced report.json's dict in the update
    try:
      acc = json.load(open(os.path.join(d, 'report.json'))).get('accuracy', {})
    except OSError:
      acc = {}
  name = rep.get('name', os.path.basename(d.rstrip('/')).replace('local-', ''))
  lm = rep.get('static', {}).get('lm') or ''
  cls = CLASS_LABEL.get(rep.get('class'), rep.get('class', ''))
  if 'first_diff' not in acc:
    return '| %s | %s | %s | %s | | | %s | | |' % (rep.get('rank', ''), name, lm, cls, acc.get('result', 'not measured'))
  f = acc['first_diff']
  pf, mf = acc.get('first_picture_diff'), acc.get('first_mode_diff')
  n = min(acc.get('frames_c', 0), acc.get('frames_rom', 0))
  at = acc.get('at') or {}
  stopped = acc.get('rom_exit') not in (0, None) and f is not None and f >= acc.get('frames_rom', 0)
  if stopped:
    pics = '-'
  elif pf is not None or mf is not None:
    pics = 'until %d' % min(x for x in (pf, mf) if x is not None)
  else:
    pics = 'all %d' % n
  if f is None:
    first, what = '-', ''
  elif stopped:
    first, what = 'ROM run stops at %d' % f, (acc.get('rom_error') or '').replace('|', '/')
  else:
    first = '%d (mode %s, level %s)' % (f, at.get('mode', '?'), at.get('level', '?'))
    w = []
    if 'mode' in acc['what']:
      w.append('game mode')
    if 'ram' in acc['what']:
      w.append('RAM ' + ', '.join('$%s (%s)' % (r.split(' ', 1)[0], r.split(' ', 1)[1]) for r in acc.get('ram_ranges', [])[:2]))
    if 'picture' in acc['what']:
      w.append('picture')
    what = '; '.join(w)
  aud = acc.get('audio', {})
  a = aud.get('result', '')
  if aud.get('shape_mean') is not None and a not in ('sample-exact',):
    a += ' (shape %.2f)' % aud['shape_mean']
  cause = (acc.get('cause') or '').replace('|', '/')
  return '| %s | %s | %s | %s | %s | %s | %s | %s | %s |' % (rep.get('rank', ''), name, lm, cls, pics, first, what, cause, a)


def table_row(d):
  rep = {}
  for n in ('meta.json', 'report.json', 'verdict.json'):
    p = os.path.join(d, n)
    if os.path.exists(p):
      rep.update(json.load(open(p)))
  s = rep.get('static', {})
  marks = [k for k, v in (('SA-1', s.get('sa1')), ('PIXI', s.get('pixi')), ('UberASM', s.get('uberasm')),
                          ('AMK', s.get('amk')), ('LZ3', s.get('lz3')), ('FastROM', s.get('fastrom'))) if v]
  if s.get('hijacks'):
    marks.append('%d hijacks' % s['hijacks'])
  name = rep.get('name', os.path.basename(d))
  link = '[%s](%s)' % (rep['smwc_id'], rep['url']) if rep.get('url') else rep.get('smwc_id', '')
  conv = rep.get('convert', {}).get('result', '')
  conv = 'ok' if conv.startswith('ok') else conv.replace('|', '/')[:60]
  if not s:
    conv = 'not tested: ' + '; '.join(rep.get('errors', {}).values() or ['no download'])[:60]
  return '| %s | %s | %s | %s | %s | %s | %s | %s | %s | %s |' % (
    rep.get('rank', ''), name, rep.get('author', ''), link, rep.get('downloads', ''), s.get('lm') or '',
    ', '.join(marks), conv, CLASS_LABEL.get(rep.get('class'), rep.get('class', '')), rep.get('note', ''))


def main():
  a = sys.argv[1:]
  if a and a[0] == '--setup':
    setup(a[1], a[2])
    return
  if a and a[0] == '--classify':
    for d in a[1:]:
      v = classify(os.path.abspath(d))
      print('%-26s %-11s %s' % (os.path.basename(d.rstrip('/')), v.get('class'), v.get('accuracy_summary', '')))
    return
  if a and a[0] == '--accuracy-table':
    print('| # | Hack | LM | Class | Pictures identical | First difference (frame) | What differs there | Likely cause | Audio |')
    print('|---|---|---|---|---|---|---|---|---|')
    for d in a[1:]:
      print(accuracy_row(d))
    return
  if a and a[0] == '--table':
    print('| # | Hack | Author | SMWC | Downloads | LM | Markers | Converter | Class | Note |')
    print('|---|---|---|---|---|---|---|---|---|---|')
    for d in a[1:]:
      print(table_row(d))
    return
  steps = list(STEPS)
  if a and a[0] == '--steps':
    steps = a[1].split(','); a = a[2:]
  for d in a:
    rep = survey(os.path.abspath(d), steps)
    s = rep.get('static', {})
    print('%-28s LM %-5s %s | %s | %s | ref: %s' % (
      os.path.basename(d.rstrip('/')), s.get('lm'), ' '.join(
        k for k in ('sa1', 'pixi', 'amk', 'lz3') if s.get(k)) + (' uber' if s.get('uberasm') else ''),
      rep.get('convert', {}).get('result', '')[:90], rep.get('run', {}).get('result'),
      rep.get('ref', {}).get('result')), flush=True)


if __name__ == '__main__':
  main()
