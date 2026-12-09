"""The Accurate class of the hack survey (the hack survey notes): the port against the hack's ROM.

usage (python3 -I; tools/hack-survey/build.sh first):
  accuracy.py DIR...            measure each hack folder (hack.sfc, hack.dat from survey.py),
                                write DIR/accuracy/ and the "accuracy" part of DIR/report.json
  accuracy.py --refresh DIR...  recompute the derived fields (region names, cause) from the files
  (survey.py's "accuracy" step does the same as accuracy.py DIR)

Two runs of the survey's input (12,000 frames, --random 7:300 --random-menus, from power-on)
in the PC runner with the 3DS game flags:
  C     the port alone (hack.dat: the console's converter; the hack's UberASM, patches and
        AddmusicK routines run as on the console)
  ROM   the hack's own ROM alone on the runner's SNES (--rom hack.sfc --theirs --pure-rom)
Per frame: the picture's hash and a hash of the 128 KiB of WRAM without the port-only RAM
(PORT_ONLY_RAM). The random input is a function of RAM, so both runs get the same input until
they differ. The first frame where the picture or the RAM differs is the divergence; both
runs are made again up to that frame to say what differs (WRAM regions, the picture's rows).
Port-only screens (EXEMPT_MODES: the port's player select) are not compared; the comparison
picks up again when both have left them.

Audio (the music the port plays against the ROM's):
  AddmusicK hacks: the port's C AddmusicK driver (--amk-driver c, the 3DS default where the
    engine is known) against the hack's own SPC700 engine on the emulated SPC700
    (--amk-driver off: its code, uploaded by its own 65816 routines). Sample-exact or not.
  other hacks: the C sound player against the hack's ROM's sound driver on the emulated
    SPC700 (the ROM run), until the first difference: sample-exact, else per second the
    correlation of 24 log-band spectra ("shape"); "same music" by the thresholds below.
The class (survey.py --classify): Accurate = no difference in the whole run, the same music.
"""
import json, os, subprocess, sys
import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TOOLS = os.path.join(ROOT, '.tools', 'hack-survey')
FRAMES = 12000
ARGS = ['--random', '7:300', '--random-menus'] + [a for a in os.environ.get('ACC_EXTRA', '').split() if a]
# WRAM that isn't game state: compare mode's own list (SmwFixSnapshotForCompare: scratch
# bytes and the stack), the port's Luigi flag (kSmwRam_luigi, an unused byte) and upstream's
# my_flags ($7F9C7C, kSmwRam_my_flags: the controllers plugged in, written by RtlRunFrame
# before each frame, no 65816 code writes it; a hack's power-on that clears bank $7F shows it
# for one frame on the ROM side, issue 20261208-121300).
PORT_ONLY_RAM = [(0x0, 0x10), (0x65, 0x71), (0x8A, 0x90), (0x10B, 0x200), (0x1436, 0x143A),
                 (0x14B0, 0x14C1), (0x17BB, 0x17BC), (0x1C00B, 0x1C00C), (0x19C7F, 0x19C80),
                 (0x18C5, 0x18C6), (0x1DFF, 0x1E00), (0x19C7C, 0x19C7D)]
# AddmusicK hacks: the ROM run uploads and runs the hack's own AddmusicK (its SPC700 in step
# with the 65816 since 2026-12-08), so only its copy of the SPC700's ports $7FB004-$7FB007
# (read from $2140-$2143 every frame: when the SPC700 answers, which the runner's SPC700 and
# the port's C driver do at another cycle; as $1DFF and $18C5 above) isn't compared (issue
# 20261208-110000).
AMK_RAM = [(0x1B004, 0x1B008)]
# Old Lunar Magic (before 3.00): the RAM only lm.c (Lunar Magic 3.33's code in C) uses; the
# old ROM code never writes it (lm-compare.sh's KEEP list); and the other way round, the old
# versions' ExAnimation state at $7EC100-$7EC10F (1.6x-2.x code in bank $06/$0F/$13), which
# lm.c keeps where 3.33 does. Their animations are in the pictures.
LM_OLD_RAM = [(0x45, 0x56), (0xF9, 0xFA), (0xBEE, 0xD76), (0x13D7, 0x13D9), (0x1936, 0x1938),
              (0x695, 0x6B7), (0x18310, 0x18330), (0x1C000, 0x1C100), (0xC100, 0xC110)]
# Lunar Magic 3.40 and later: their layer 2 Map16 pointer cache ($7FBC00-$7FC6FF: per tile the
# Map16 bytes * 8, for the whole background, built at the level load) where lm.c (3.33's code)
# keeps a plain copy of the column being drawn, and 3.33's $7F8327 (unused by 3.40+): the same
# tiles in another format, the port draws from its own (the pictures are compared); issue
# 20261208-110121-lunar-magic-3-40-hacks-the-layer-2-map16-pointer.
LM_NEW_RAM = [(0x1BC00, 0x1C700), (0x18327, 0x18329)]
# A hack whose player draw runs emulated in the port (its own version of PlayerDraw: the C
# run says "patched the game's player draw routine"): the cape and 8x8 tile DMA pointers
# $0D89/$0D93/$0D99, which the draw makes from the scratch bytes $0C/$0D even when it doesn't
# set them (no cape): what the C code before it left there, on the ROM the game's own leftovers
# (scratch isn't game state). They point at tiles that aren't drawn; a pointer that matters
# shows in the picture, which is compared (issue 20261208-120600).
PLAYER_DRAW_RAM = [(0xD89, 0xD8B), (0xD93, 0xD95), (0xD99, 0xD9B)]
PLAYER_DRAW_SAYS = "patched the game's player draw routine"
# The port's player select (MARIO GAME / LUIGI GAME / 2 PLAYER GAME): game modes $08-$0A and the
# fade-out ($0B) after them are not compared.
EXEMPT_MODES = (0x08, 0x09, 0x0A)
# Audio: seconds after the first BOOT_SECONDS (the ROM run's SPC700 program upload at power-on,
# silent there; the C sound player needs none) whose 24-band log spectra correlate (shape);
# "same music": mean shape >= SHAPE_MEAN_OK and at most SHAPE_BELOW_MAX of the seconds below
# SHAPE_OK. Calibrated on the unmodified game (C sound player against the game's N-SPC driver
# on the SPC700, 12,000 identical frames: mean 0.992, 2 of 198 seconds below 0.9: sound
# effects a frame apart).
BOOT_SECONDS = 2
SHAPE_OK = 0.9
SHAPE_MEAN_OK = 0.95
SHAPE_BELOW_MAX = 0.05
# What a WRAM address is, for the report.
REGIONS = [
  (0x0000, 0x0100, 'direct page'), (0x0100, 0x0200, 'game mode / stack page'),
  (0x0200, 0x0420, 'OAM buffer'), (0x0420, 0x0700, 'OAM ext / misc'),
  (0x0700, 0x0905, 'palette buffer'), (0x0905, 0x0F30, 'misc / status bar tiles'),
  (0x0F30, 0x0F5E, 'timer / status bar'), (0x0F5E, 0x1300, 'misc'),
  (0x1300, 0x1500, 'player / level vars'), (0x1500, 0x17BB, 'sprite tables'),
  (0x17BB, 0x1900, 'extended / minor sprites'), (0x1900, 0x1DF9, 'level / misc'),
  (0x1DF9, 0x1E02, 'sound ports'), (0x1E02, 0x2000, 'overworld / save'),
  (0x2000, 0xAD00, 'graphics buffers $7E2000'), (0xAD00, 0xB900, 'decompression buffer $7EAD00'),
  (0xB900, 0xC100, 'layer 2 tiles $7EB900'), (0xC100, 0xC800, '$7EC100-$7EC7FF'),
  (0xC800, 0x10000, 'level tiles (lo) $7EC800'), (0x10000, 0x18000, '$7F0000-$7F7FFF'),
  (0x18000, 0x1837B, '$7F8000-$7F837A'), (0x1837B, 0x1977B, 'stripe buffer $7F837B'),
  (0x1977B, 0x1C800, '$7F977B-$7FC7FF (hack RAM)'), (0x1C800, 0x20000, 'level tiles (hi) $7FC800'),
]


# Known causes of a first difference, by WRAM address (the first bytes that differ), for the
# report: what the port doesn't do of the hack there.
CAUSES = [
  (0x15EA, 0x15F6, 'OAM slots: a sprite tile patch other than the "no more sprite tile limits" one the port runs'),
  (0x1AB10, 0x1ACA0, 'PIXI / Sprite Tool sprite tables ($7FAB10..): its sprite loader, not run in the port'),
  (0x1B400, 0x1B600, 'Retry System RAM ($7FB400..): its own initialisation, not run in the port'),
  (0x1BC00, 0x1C400, 'Lunar Magic 3.4x+ layer 2 tile tables ($7FBC00..): lm.c is 3.33\'s code'),
  (0xAD00, 0xC100, 'graphics decompression / tile buffers ($7EAD00..)'),
]


def guess_cause(acc):
  if acc.get('first_diff') is None:
    return ''
  if acc.get('rom_exit') not in (0, None) and acc['first_diff'] >= acc.get('frames_rom', 0):
    return 'not measurable: the ROM run stops: ' + (acc.get('rom_error') or '?').split(' (')[0]
  if acc['first_diff'] == 0:
    if 'picture' in acc.get('what', []):
      return 'its own power-on or Nintendo Presents picture (frame 0)'
    return 'its power-on code: RAM set at power-on (frame 0)'
  mode = (acc.get('at') or {}).get('mode')
  if mode in ('11', '16', '17') and any(r.startswith('0AD') for r in acc.get('ram_ranges', [])):
    return 'MARIO START / GAME OVER letters: old Lunar Magic leaves other bytes in the decompression buffer'
  if 'mode' in acc.get('what', []):
    return 'game mode'
  for r in acc.get('ram_ranges', []) if 'ram' in acc.get('what', []) else []:
    lo = int(r.split('-')[0], 16)
    for a, b, why in CAUSES:
      if a <= lo < b:
        return why
  if 'picture' in acc.get('what', []):
    return 'picture'
  return 'RAM: ' + ', '.join(acc.get('ram_regions', [])[:2])


def region(a):
  for lo, hi, n in REGIONS:
    if lo <= a < hi:
      return n
  return '?'


def skip_arg(ranges):
  return ','.join(['%x-%x' % r for r in ranges] + ['stripe'])


def rom_error(code, out, err):
  """Why the ROM run stopped, in words."""
  if code == 'timeout':
    return 'hangs (no end in 240 s: a loop the runner\'s SNES never leaves)'
  hook = [l for l in out.splitlines() if l.startswith('Bad hook at')]
  if hook:
    a = int(hook[-1].split()[-1].rstrip('!'), 16)
    return 'BRK at $%02X:%04X (a hook byte or never-written RAM: code the runner\'s SNES didn\'t set up)' % (a >> 16, a & 0xFFFF)
  alone = [l for l in out.splitlines() if l.startswith('ROM alone:')]
  if alone:
    return alone[-1][len('ROM alone: '):]
  last = (err.strip().splitlines() or [''])[-1]
  if 'cpu_doOpcode' in last:
    return 'the runner\'s CPU check (stack below $0150 or code in banks $80+)'
  if 'ppu_read' in last:
    return 'a PPU register read the runner\'s PPU doesn\'t have'
  return last.split('/')[-1][:120]


def runner(args, cwd, timeout=240):  # a 12,000-frame run takes 10-60 s; more is a hang
  os.makedirs(os.path.join(cwd, 'saves'), exist_ok=True)
  for f in os.listdir(os.path.join(cwd, 'saves')):
    os.remove(os.path.join(cwd, 'saves', f))
  try:
    # stdout line-buffered: an assert's message before it ("Bad hook at ...") isn't lost
    p = subprocess.run(['stdbuf', '-oL', os.path.join(TOOLS, 'runner')] + args, cwd=cwd, capture_output=True,
                       text=True, timeout=timeout, errors='replace')
    return p.returncode, p.stdout, p.stderr
  except subprocess.TimeoutExpired:
    return 'timeout', '', ''


def read_hashes(p):
  out = []
  try:
    for l in open(p):
      t = l.split()
      if len(t) >= 3:
        out.append((int(t[0]), t[1], t[2]))
  except OSError:
    pass
  return out


def read_trace(text):
  tr = {}
  for l in text.splitlines():
    if l.startswith('[trace]'):
      t = l.split()
      tr[int(t[1])] = [int(x, 16) for x in t[2:]]
  return tr


def read_wav(p):
  try:
    d = open(p, 'rb').read()
  except OSError:
    return None
  i = d.find(b'data')
  if i < 0:
    return None
  return np.frombuffer(d[i + 8:], dtype='<i2').reshape(-1, 2).astype(np.float64)


def audio_compare(a, b, upto):
  """Per second (32,040 samples): exact? RMS and spectrum shape correlation."""
  if a is None or b is None:
    return {'result': 'no audio'}
  n = min(len(a), len(b), upto * 534)
  a, b = a[:n], b[:n]
  if n == 0:
    return {'result': 'no frames to compare'}
  exact = bool(np.array_equal(a, b))
  first = None
  if not exact:
    d = np.nonzero(np.any(a != b, axis=1))[0]
    first = int(d[0] // 534)
  sec = 32040
  shapes, quiet = [], 0
  skip = sec * BOOT_SECONDS
  edges = np.geomspace(40, 16000, 25)
  for s in range(skip, n - sec + 1, sec):
    x, y = a[s:s + sec].mean(axis=1), b[s:s + sec].mean(axis=1)
    rx, ry = np.sqrt((x * x).mean()), np.sqrt((y * y).mean())
    if rx < 30 and ry < 30:
      quiet += 1
      continue
    fx, fy = np.abs(np.fft.rfft(x)), np.abs(np.fft.rfft(y))
    fr = np.fft.rfftfreq(sec, 1 / 32040)
    bx = np.array([fx[(fr >= lo) & (fr < hi)].sum() for lo, hi in zip(edges, edges[1:])])
    by = np.array([fy[(fr >= lo) & (fr < hi)].sum() for lo, hi in zip(edges, edges[1:])])
    lx, ly = np.log1p(bx), np.log1p(by)
    if lx.std() == 0 or ly.std() == 0:
      shapes.append(0.0)
    else:
      shapes.append(float(np.corrcoef(lx, ly)[0, 1]))
  r = {'frames': n // 534, 'exact': exact, 'first_diff_frame': first, 'seconds': len(shapes) + quiet,
       'quiet_seconds': quiet}
  if shapes:
    r['shape_min'] = round(min(shapes), 3)
    r['shape_mean'] = round(sum(shapes) / len(shapes), 3)
    r['seconds_below'] = sum(1 for s in shapes if s < SHAPE_OK)
  same = shapes and sum(shapes) / len(shapes) >= SHAPE_MEAN_OK and r['seconds_below'] <= SHAPE_BELOW_MAX * len(shapes)
  r['result'] = 'sample-exact' if exact else (
    'same music' if same else 'differs' if shapes else 'too short to judge' if n < skip + sec else 'silent')
  return r


def first_divergence(hc, ht, trc, trt):
  """The first frame whose game mode, picture or RAM differs, outside the exempt screens;
  also the first of each kind (the random input follows RAM, so later frames are comparable
  only while the game mode and the inputs' RAM agree)."""
  n = min(len(hc), len(ht))
  exempt = 0
  first = {'mode': None, 'picture': None, 'ram': None}
  menu = [False, False]  # in the file/player select or its fade-out ($0B after $0A)
  for i in range(n):
    fc, pc_, rc = hc[i]
    ft, pt, rt = ht[i]
    mc = trc.get(fc, [0])[0]
    mt = trt.get(ft, [0])[0]
    for k, m in ((0, mc), (1, mt)):
      menu[k] = m in EXEMPT_MODES or (m == 0x0B and menu[k])
    if menu[0] or menu[1]:
      exempt += 1
      continue
    for k, bad in (('mode', mc != mt), ('picture', pc_ != pt), ('ram', rc != rt)):
      if bad and first[k] is None:
        first[k] = fc
    if first['mode'] is not None:
      break
  f = min([v for v in first.values() if v is not None], default=None)
  what = [k for k, v in first.items() if v == f and f is not None]
  return f, what, exempt, first


def stripe_end(ram):
  """The stripe image buffer's end: $7F837D + its length at $7F837B + 1 (the runner's
  --ram-hash-skip token "stripe" hashes the bytes from here to $7F977A as zeros)."""
  return 0x1837D + (int(ram[0x1837B]) | int(ram[0x1837C]) << 8) + 1


def ram_diff(a, b, skip):
  m = np.ones(0x20000, bool)
  for lo, hi in skip:
    m[lo:hi] = False
  a, b = a.copy(), b.copy()
  for r in (a, b):  # as the hash: each dump's stripe bytes past its own end mark as zeros
    e = stripe_end(r)
    if e < 0x1977B:
      r[e:0x1977B] = 0
  d = np.nonzero((a != b) & m)[0]
  out = []
  for x in d:
    x = int(x)
    if out and x - out[-1][1] <= 16:
      out[-1][1] = x + 1
    else:
      out.append([x, x + 1])
  return len(d), out


def picture_diff(pa, pb):
  try:
    from PIL import Image
    a = np.asarray(Image.open(pa).convert('RGB'), dtype=np.int16)[:224, :256]
    b = np.asarray(Image.open(pb).convert('RGB'), dtype=np.int16)[:224, :256]
  except Exception as e:
    return {'error': str(e)}
  d = np.any(a != b, axis=2)
  if not d.any():
    return {'pixels': 0}
  ys, xs = np.nonzero(d)
  return {'pixels': int(d.sum()), 'box': [int(xs.min()), int(ys.min()), int(xs.max()), int(ys.max())]}


def ram_where(acc, out, skip):
  """What differs in WRAM at the first difference (the two runs' dumps in out/)."""
  try:
    a = np.fromfile(os.path.join(out, 'ram_c.bin'), np.uint8)
    b = np.fromfile(os.path.join(out, 'ram_rom.bin'), np.uint8)
    nb, ranges = ram_diff(a, b, skip)
  except (OSError, ValueError):
    return
  acc['ram_bytes'] = nb
  acc['ram_ranges'] = ['%05X-%05X %s' % (lo, hi - 1, region(lo)) for lo, hi in ranges[:12]]
  regs = {}
  for lo, hi in ranges:
    regs[region(lo)] = regs.get(region(lo), 0) + hi - lo
  acc['ram_regions'] = sorted(regs, key=lambda k: -regs[k])


def refresh(d, acc):
  """Recompute what is derived from a measurement's files (region names, the cause)."""
  if acc.get('first_diff') is not None and acc.get('skipped_ram') and 'ram' in acc.get('what', []):
    skip = [tuple(int(x, 16) for x in r.split('-')) for r in acc['skipped_ram'].split(',') if '-' in r]
    ram_where(acc, os.path.join(d, 'accuracy'), skip)
  if 'first_diff' in acc:
    acc['cause'] = guess_cause(acc)
  return acc


def measure(d, rep):
  acc = {}
  try:  # the sources measured (the runner is built from this tree)
    acc['commit'] = subprocess.run(['git', '-C', ROOT, 'log', '-1', '--format=%h %cs'], capture_output=True,
                                   text=True).stdout.strip()
  except OSError:
    pass
  acc['run'] = '%d frames, %s' % (FRAMES, ' '.join(ARGS))
  hack, dat = os.path.join(d, 'hack.sfc'), os.path.join(d, 'hack.dat')
  conv = rep.get('convert', {})
  if not os.path.exists(dat) or conv.get('exit') != 0:
    acc['result'] = 'not measured (not converted)'
    return acc
  s = rep.get('static', {})
  amk = bool(s.get('amk'))
  lm = s.get('lm') or ''
  old_lm = lm[:1].isdigit() and float(lm) < 3.0
  new_lm = lm[:1].isdigit() and float(lm) >= 3.4
  out = os.path.join(d, 'accuracy')
  cdir, tdir = os.path.join(out, 'c'), os.path.join(out, 'rom')
  _, says, _ = runner([dat, '1', '/dev/null'], cdir)  # what the port runs of the hack's code
  player_draw = PLAYER_DRAW_SAYS in says
  skip = PORT_ONLY_RAM + (AMK_RAM if amk else []) + (LM_OLD_RAM if old_lm else []) + \
         (LM_NEW_RAM if new_lm else []) + (PLAYER_DRAW_RAM if player_draw else [])
  acc['skipped_ram'] = skip_arg(skip)
  base = ARGS + ['--ram-hash', '--ram-hash-skip', skip_arg(skip), '--trace', '100,13bf,71']
  romargs = ['--rom', hack, '--theirs', '--pure-rom']
  cargs = [dat, str(FRAMES), 'hashes.txt'] + base + ['--wav', 'audio.wav']
  if amk:
    cargs += ['--amk-driver', 'c']
  ec, oc, errc = runner(cargs, cdir)
  et, ot, errt = runner([dat, str(FRAMES), 'hashes.txt'] + base + romargs + ['--wav', 'audio.wav'], tdir)
  acc['c_exit'], acc['rom_exit'] = ec, et
  if et != 0:
    acc['rom_error'] = rom_error(et, ot, errt)
  hc, ht = read_hashes(os.path.join(cdir, 'hashes.txt')), read_hashes(os.path.join(tdir, 'hashes.txt'))
  trc, trt = read_trace(oc), read_trace(ot)
  acc['frames_c'], acc['frames_rom'] = len(hc), len(ht)
  f, what, exempt, firsts = first_divergence(hc, ht, trc, trt)
  acc['exempt_frames'] = exempt
  acc['first_mode_diff'], acc['first_picture_diff'], acc['first_ram_diff'] = firsts['mode'], firsts['picture'], firsts['ram']
  for name, text in (('c', oc), ('rom', ot)):
    with open(os.path.join(out, name, 'trace.txt'), 'w') as g:
      g.write('\n'.join(l for l in text.splitlines() if l.startswith('[trace]')))
  compared = min(len(hc), len(ht))
  if f is None and compared < FRAMES:
    f = compared
    what = ['the %s run stopped (exit %s)' % (('ROM', et) if len(ht) < len(hc) else ('C', ec))]
  acc['first_diff'] = f
  acc['what'] = what
  if f is not None:
    tc = trc.get(f, [0, 0, 0])
    acc['at'] = {'mode': '%02x' % tc[0], 'level': '%02x' % tc[1], 'player_anim': '%02x' % tc[2]}
    # Where: both runs again to that frame, WRAM and the picture.
    pf = firsts['picture']
    if pf is not None and pf != f and pf < compared and 'timeout' not in (acc['rom_exit'], acc['c_exit']):  # the first picture difference too
      runner([dat, str(pf + 1), '/dev/null'] + base + ['--dump', str(pf), '--dump-dir', out + '/c'], cdir)
      runner([dat, str(pf + 1), '/dev/null'] + base + romargs + ['--dump', str(pf), '--dump-dir', out + '/rom'], tdir)
      acc['picture_at_first_picture_diff'] = picture_diff(os.path.join(cdir, 'frame_%05d.ppm' % pf),
                                                          os.path.join(tdir, 'frame_%05d.ppm' % pf))
      tp = trc.get(pf, [0, 0, 0])
      acc['at_first_picture_diff'] = {'mode': '%02x' % tp[0], 'level': '%02x' % tp[1]}
    if f < compared and acc['rom_exit'] != 'timeout' and acc['c_exit'] != 'timeout':
      ra, rb = os.path.join(out, 'ram_c.bin'), os.path.join(out, 'ram_rom.bin')
      runner([dat, str(f + 1), '/dev/null'] + base + ['--dump', str(f), '--dump-dir', out + '/c',
                                                       '--dump-ram', ra], cdir)
      runner([dat, str(f + 1), '/dev/null'] + base + romargs + ['--dump', str(f), '--dump-dir', out + '/rom',
                                                                 '--dump-ram', rb], tdir)
      ram_where(acc, out, skip)
      acc['picture'] = picture_diff(os.path.join(cdir, 'frame_%05d.ppm' % f), os.path.join(tdir, 'frame_%05d.ppm' % f))
  else:
    acc['at'] = None
  # Audio.
  upto = f if f is not None else compared
  if amk:
    # The 3DS's C AddmusicK driver against the hack's engine on the SPC700, same C run.
    eo, _, _ = runner([dat, str(FRAMES), '/dev/null'] + ARGS + ['--amk-driver', 'off', '--wav', 'audio_spc.wav'], cdir)
    acc['audio'] = audio_compare(read_wav(os.path.join(cdir, 'audio.wav')), read_wav(os.path.join(cdir, 'audio_spc.wav')), FRAMES)
    acc['audio']['against'] = 'the hack\'s AddmusicK engine on the SPC700 (same C run)'
  else:
    acc['audio'] = audio_compare(read_wav(os.path.join(cdir, 'audio.wav')), read_wav(os.path.join(tdir, 'audio.wav')), upto)
    acc['audio']['against'] = 'the ROM\'s sound driver on the SPC700 (ROM run, until the divergence)'
  # The class part: identical to the end (exempt screens aside) and the music the same.
  aud = acc['audio'].get('result', '')
  acc['identical'] = f is None
  acc['audio_ok'] = aud in ('sample-exact', 'same music', 'silent')
  acc['accurate'] = acc['identical'] and acc['audio_ok']
  acc['cause'] = guess_cause(acc)
  acc['result'] = ('identical for %d frames' % compared if f is None else
                   'differs at frame %d (%s)' % (f, ', '.join(what))) + '; audio: ' + aud
  return acc


def main():
  if sys.argv[1:2] == ['--refresh']:
    for d in sys.argv[2:]:
      rp = os.path.join(os.path.abspath(d), 'report.json')
      if not os.path.exists(rp):
        continue
      rep = json.load(open(rp))
      if 'accuracy' in rep:
        refresh(os.path.abspath(d), rep['accuracy'])
        with open(rp, 'w') as f:
          json.dump(rep, f, indent=1)
    return
  for d in sys.argv[1:]:
    d = os.path.abspath(d)
    rp = os.path.join(d, 'report.json')
    rep = json.load(open(rp)) if os.path.exists(rp) else {}
    acc = measure(d, rep)
    if os.path.exists(rp):  # read again: survey.py may have written it meanwhile
      rep = json.load(open(rp))
    rep['accuracy'] = acc
    with open(rp, 'w') as f:
      json.dump(rep, f, indent=1)
    print('%-26s %s' % (os.path.basename(d), acc.get('result')), flush=True)


if __name__ == '__main__':
  main()
