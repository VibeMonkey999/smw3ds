"""TAS verified (the hack survey notes): a hack's TAS plays through on a SNES and in the port, identically.

usage (python3 -I; tools/tas/build.sh first):
  verify.py ENTRY...           run these entries of tools/tas/tases.json (its "id"s; "all": every one)
  verify.py --recount [ID...]  the pictures of finished runs counted again (result.json "picture_episodes")
  verify.py --verdicts         the hacks' verdict.json "tas" fields again from .tools/tas-runs/*/result.json
                               (after entries ran in parallel)
  verify.py --movie MOVIE --rom ROM [--dat DAT] [--goal G] [--out DIR]   one movie by hand

An entry names a movie (in <main>/.tools/tas/, downloaded by hand or by script, never
committed), the ROM it was made for (a survey folder's hack.sfc, a test hack, the USA ROM),
the ROM's checksum the movie expects, and its goal ("credits": the ending's game modes $1B+;
"mode:XX"; "level:XX": that translevel entered; "end": just the movie's last frame).

Three runs of the movie's input:
  REF    the emulator the movie was made on, or the closest SNES libretro core to it (the
         entry's "core": a folder of <main>/.tools/tas-cores/, or "snes9x" = snes9x 1.63 in
         <main>/.tools/snes9x; tools/tas/tas_libretro.c plays it): the movie frame by frame with
         the SNES's own timing, lag frames included, then "pad" frames without input (the
         credits come after a movie's last input). It must reach the goal: a TAS that doesn't
         sync there can't verify anything. Entry fields for the core: "core_options" {key:
         value} (libretro options), "core_env" {KEY: value} (a local build's switches),
         "time"/"clock" (the values the core's time()/clock() see: bsnes seeds its power-on
         state with them), "input_offset" (n > 0: n empty frames before the movie's first).
  ROM    the runner's SNES (runner --rom ROM --theirs --pure-rom, accuracy.py's ROM side):
         one game frame per runner frame, so it gets the input of each game frame (below).
         Its game RAM (traced bytes) must equal REF's in every game frame: the same game.
  PORT   the port alone (runner DAT: the console's converter's data), the same input; its
         pictures and masked RAM are compared with ROM's frame by frame (accuracy.py's
         comparison: its masks, its exempt player-select screens).

Lag frames. A SNES frame whose NMI finds the game's main loop still busy ($10 != 0 at the
NMI, SMW's $00:816A) is a lag frame: that NMI skips the controller read, the movie's input
of that frame is never seen. The runner and the port have no lag: each of their frames is
one pass of the main loop ending in a normal NMI. So the input of runner frame k is the
movie's input at the (k+1)-th normal NMI in REF: the movie frames j where $10 was 0 at the
end of frame j-1 (the core's frame ends at the start of v-blank, just before the NMI) and
the frame counter $13 moved during frame j (the main loop ran: not the boot, not code with
NMI off). REF's RAM at the end of frame j(k+1)-1 is the state after runner frame k's game
logic (before its NMI): what the sync check compares.
"""
import json, os, subprocess, sys, zlib, hashlib

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(os.path.dirname(HERE))
sys.path.insert(0, os.path.join(ROOT, 'tools', 'hack-survey'))
sys.path.insert(0, HERE)
import accuracy  # noqa: E402  (the masks, the comparison)
import movie as moviefmt  # noqa: E402


def main_checkout():
  try:
    common = subprocess.run(['git', '-C', ROOT, 'rev-parse', '--git-common-dir'], capture_output=True,
                            text=True).stdout.strip()
    return os.path.dirname(os.path.abspath(os.path.join(ROOT, common)))
  except OSError:
    return ROOT


MAIN = main_checkout()
BUILD = os.path.join(ROOT, '.tools', 'tas-build')
SNES9X = os.path.join(MAIN, '.tools', 'snes9x', 'snes9x_libretro.so')
CORES = os.path.join(MAIN, '.tools', 'tas-cores')
PAD = 6000  # frames without input after the movie (SMW's ending: ~3,600 frames from Peach to the credits)


def core_path(name):
  if not name or name == 'snes9x':
    return SNES9X
  if '/' in name:  # DIR/FILE.so under the cores' folder
    return os.path.join(CORES, name)
  return os.path.join(CORES, name, name + '_libretro.so')


def core_args(e):
  """tas_libretro's arguments for an entry's core (see the module's doc)."""
  a = ['--core', core_path(e.get('core'))]
  opts = e.get('core_options')
  if opts is None and e.get('core', 'snes9x') == 'snes9x':
    opts = {'snes9x_up_down_allowed': 'enabled'}
  for k, v in (opts or {}).items():
    a += ['-o', '%s=%s' % (k, v)]
  for k, v in (e.get('core_env') or {}).items():
    a += ['--env', '%s=%s' % (k, v)]
  for k in ('time', 'clock', 'multitap'):
    if k in e:
      a += ['--' + k, str(e[k])]
  return a
TAS_DIR = os.path.join(MAIN, '.tools', 'tas')
USA_ROM = os.path.join(MAIN, 'roms', 'Super_Mario_World_(U).smc')
USA_DAT = os.path.join(MAIN, '.tools', 'hacks', 'ref-usa', 'smw_assets.dat')
# Game RAM compared between REF and ROM per game frame (bytes the NMI doesn't write): the
# frame counters, game mode, translevel, player animation, position and speed, the RNG,
# power-up, the level's timer and coins, lives, Yoshi.
SYNC_TRACE = [0x13, 0x14, 0x100, 0x13BF, 0x71, 0x94, 0x95, 0x96, 0x97, 0x7B, 0x7D, 0x148D, 0x148E, 0x19,
              0xF31, 0xF32, 0xF33, 0xDBF, 0xDBE, 0x187A, 0x1F2E]
NMI_FLAG, FRAME_COUNTER = 0x10, 0x13
CUTSCENE = 0x13C6  # the boss cutscene / ending (8) the game modes $18-$1B show
# The port comparison's trace (accuracy.py's: game mode, translevel, player animation).
PORT_TRACE = '100,13bf,71'


def headerless(d):
  return d[0x200:] if (len(d) & 0x7FFF) == 0x200 else d


def rom_hashes(path):
  d = headerless(open(path, 'rb').read())
  return {'sha1': hashlib.sha1(d).hexdigest(), 'md5': hashlib.md5(d).hexdigest(), 'sha256': hashlib.sha256(d).hexdigest(),
          'crc32': '%08x' % (zlib.crc32(d) & 0xffffffff)}


def run(args, cwd, timeout=7200):
  os.makedirs(os.path.join(cwd, 'saves'), exist_ok=True)
  for f in os.listdir(os.path.join(cwd, 'saves')):
    os.remove(os.path.join(cwd, 'saves', f))
  p = subprocess.run(args, cwd=cwd, capture_output=True, text=True, timeout=timeout, errors='replace')
  return p.returncode, p.stdout, p.stderr


def ref_run(e, rom, movie_in, out, extra=()):
  """REF: the movie on the entry's core; per movie frame the traced bytes."""
  trace = [NMI_FLAG, FRAME_COUNTER] + SYNC_TRACE + [CUTSCENE]
  args = [os.path.join(BUILD, 'tas_libretro')] + core_args(e) + ['--game', rom, '--input', movie_in,
          '--trace', ','.join('%x' % a for a in trace), '--out', out]
  args += list(extra)
  code, o, err = run(args, out)
  rows, polls = [], []
  for l in o.splitlines():
    if l.startswith('[f]'):
      t = l.split()
      n = len(trace)
      rows.append([int(x, 16) for x in t[3:3 + n]])
      polls.append([int(x, 16) for x in t[t.index('p') + 1:]] if 'p' in t else None)
  return code, rows, polls, o, err


def game_frames(rows):
  """The movie frames with a normal NMI (the game read the pads): see the module's doc."""
  js = []
  for j in range(1, len(rows)):
    if rows[j - 1][0] == 0 and rows[j][1] != rows[j - 1][1]:
      js.append(j)
  return js


def game_frames_poll(polls, every_frame=False):
  """The same from the state at each frame's pad read, as v-blank starts (bsnes: the auto-joypad
  read; snes9x 1.43: its movie frame's read). A normal NMI: $10 = 0 there (the main loop waits)
  and $13 moved by the next read (bsnes), or $13 one more at the next read (snes9x 1.43: the
  pass after the NMI begins with INC $13, a lag NMI starts none)."""
  idx = [j for j, p in enumerate(polls) if p is not None]
  if every_frame:  # snes9x 1.43 reads every frame from power-on, a little before the NMI: a pass
    # may end (STZ $10) between the two, so not $10 there; its first read comes before the
    # game's first main-loop pass, as an NMI's would
    return [j for a, j in enumerate(idx[:-1]) if polls[idx[a + 1]][1] == (polls[j][1] + 1) & 0xFF]
  # bsnes reads in the auto-joypad read, the NMI already taken: $10 there is what the NMI sees
  js = [j for a, j in enumerate(idx[:-1]) if polls[j][0] == 0 and polls[idx[a + 1]][1] != polls[j][1]]
  # bsnes reads only in auto-joypad reads, the first one after the game's first main-loop pass
  # (it runs before any NMI, after the boot), so pass k follows the k-th of these NMIs (js[k - 1])
  # and its state is at the next one's read: game frame k's is at js[k] here, as at js[k + 1] - 1
  # by the frame-end rule. One frame before the first keeps the indexing (js[k + 1] for frame k).
  return [js[0] - 1] + js if js else js


def lag_rule(e):
  """'poll' (the state at the frame's pad read: bsnes cores read in the auto-joypad read as
  v-blank starts), 'poll_every_frame' (snes9x 1.43's libretro core reads where 1.43 reads a
  movie frame, as v-blank starts, every frame from power-on) or 'frame_end' (snes9x 1.63's
  libretro core: its frame ends as v-blank starts)."""
  c = e.get('core', 'snes9x')
  return e.get('lag_rule') or ('frame_end' if c == 'snes9x' else 'poll_every_frame' if 'snes9x-143' in c else 'poll')


def goal_reached(goal, modes_levels, cutscenes=None):
  """The first game frame (index) where the goal is reached, or None. "credits": the ending's
  game modes, $1C-$29, or $18-$1B (shared with the castles' cutscenes) with $13C6 = 8 (the
  ending's "cutscene")."""
  if goal in (None, 'end'):
    return len(modes_levels) - 1 if modes_levels else None
  kind, _, v = goal.partition(':')
  for i, (m, lv) in enumerate(modes_levels):
    if kind == 'credits' and (0x1C <= m <= 0x29 or (0x18 <= m <= 0x1B and cutscenes and cutscenes[i] == 8)):
      return i
    if kind == 'mode' and m == int(v, 16):
      return i
    if kind == 'level' and lv == int(v, 16) and m == 0x14:
      return i
  return None


def verify(e, out):
  """One entry: {'id', 'movie', 'rom', 'dat', 'goal', 'url', ...}. Returns the result dict."""
  os.makedirs(out, exist_ok=True)
  res = {k: e[k] for k in ('id', 'url', 'emulator', 'goal', 'hack', 'category') if k in e}
  if e.get('skip'):
    res['result'] = 'not run: ' + e['skip']
    return res
  if e.get('ref_only'):  # REF only: whether the movie syncs; the port can't play it (the reason)
    res['ref_only'] = e['ref_only']
  mv = moviefmt.load(e['movie'])
  info = mv.info
  res['movie'] = os.path.relpath(e['movie'], MAIN)
  res['movie_frames'] = len(mv.frames)
  res['movie_emulator'] = ' '.join(str(info.get(k, '')) for k in ('emulator', 'emulator_version', 'core') if info.get(k))
  h = rom_hashes(e['rom'])
  res['rom'] = os.path.relpath(e['rom'], MAIN)
  res['rom_sha1'] = h['sha1']
  want = e.get('rom_sha1') or info.get('rom_sha1') or ''
  want_crc = e.get('rom_crc32') or info.get('rom_crc32') or ''
  want256 = (info.get('rom_hashes') or {}).get('rom.sha256', '')
  res['rom_match'] = ((want.lower() == h['sha1']) if want else (want256.lower() == h['sha256']) if want256 else
                      (want_crc.lower() == h['crc32']) if want_crc else None)
  if info.get('starts_from_savestate') not in (None, False, 'False') or info.get('from_reset') is False:
    res['result'] = 'not playable: the movie starts from a savestate'
    return res
  movie_in = os.path.join(out, 'movie.in')
  off = int(e.get('input_offset', 0))
  frames = [(0, 0, '')] * max(off, 0) + mv.frames[max(-off, 0):] + [(0, 0, '')] * int(e.get('pad', PAD))
  nmovie = max(off, 0) + len(mv.frames[max(-off, 0):])  # the movie's frames in REF (without the pad)
  mv.frames = frames
  if mv.taps:
    mv.taps = [[0] * 8] * max(off, 0) + mv.taps[max(-off, 0):] + [[0] * 8] * int(e.get('pad', PAD))
  moviefmt.dump(mv, movie_in)
  res['ref_core'] = e.get('core', 'snes9x')
  if info.get('resets') or info.get('powers'):
    res['note'] = 'resets at movie frames %s: the runner has none, the run ends at the first' % (info['resets'] + info['powers'])[:5]
  # REF.
  code, rows, polls, o, err = ref_run(e, e['rom'], movie_in, out, ['--shot', str(nmovie - 1)])
  res['ref_lag_polls'] = sum(1 for l in o.splitlines()[:nmovie + 1] if l.startswith('[f] ') and l.split()[2] == '0')
  if code != 0 or not rows:
    res['result'] = 'REF failed: ' + (err.strip().splitlines() or ['?'])[-1][:200]
    return res
  rule = lag_rule(e)
  js = game_frames_poll(polls, rule == 'poll_every_frame') if rule.startswith('poll') else game_frames(rows)
  res['lag_rule'] = rule
  first_reset = min((info.get('resets') or []) + (info.get('powers') or []) + [len(rows)])
  js = [j for j in js if j < first_reset]
  si = 2  # rows: $10, $13, then SYNC_TRACE
  # REF per game frame k (runner frame k): the state at the end of movie frame js[k+1]-1.
  ref_x = [(polls[js[k + 1]] if rule.startswith('poll') else rows[js[k + 1] - 1]) for k in range(len(js) - 1)]
  ref_k = [r[si:si + len(SYNC_TRACE)] for r in ref_x]
  # snes9x 1.43: a pass still running at the read ($10 != 0) that ends in v-blank and turns the
  # NMI on lets the NMI come late in that v-blank (a level or map load): the state after the pass
  # is never at a read, so that game frame isn't checked against the ROM.
  unseen = {k for k in range(len(ref_x)) if rule == 'poll_every_frame' and ref_x[k][0] != 0}
  res['ref_unseen_frames'] = len(unseen)
  cutscenes = [r[si + len(SYNC_TRACE)] for r in ref_x]
  ix_mode, ix_lvl = SYNC_TRACE.index(0x100), SYNC_TRACE.index(0x13BF)
  res['game_frames'] = len(ref_k)
  res['lag_frames'] = js[-1] - js[0] + 1 - len(js) if js else 0
  ix_anim = SYNC_TRACE.index(0x71)
  deaths = [k for k in range(1, len(ref_k)) if ref_k[k][ix_anim] == 9 and ref_k[k - 1][ix_anim] != 9]
  res['ref_deaths'] = len(deaths)  # a TAS seldom dies: the first one is a hint where it left the movie
  if deaths:
    k = deaths[0]
    res['ref_first_death'] = {'game_frame': k, 'movie_frame': js[k + 1], 'level': '%02x' % ref_k[k][ix_lvl]}
  res['ref_level_frames'] = sum(1 for r in ref_k if r[ix_mode] == 0x14)  # how much of it is play in levels
  res['ref_levels'] = sorted({'%02x' % r[ix_lvl] for r in ref_k if r[ix_mode] == 0x14})
  if e.get('goal') == 'end':  # the movie's last frame (a movie that stops before the credits)
    g = max([k for k in range(len(ref_k)) if js[k + 1] < nmovie] or [0])
  else:
    g = goal_reached(e.get('goal'), [(r[ix_mode], r[ix_lvl]) for r in ref_k], cutscenes)
  last = ref_k[-1] if ref_k else [0] * len(SYNC_TRACE)
  res['ref_end'] = {'mode': '%02x' % last[ix_mode], 'level': '%02x' % last[ix_lvl]}
  res['ref_goal_frame'] = g
  if g is not None:
    res['ref_goal_movie_frame'] = js[g + 1] if g + 1 < len(js) else None
  if e.get('ref_only'):
    res['synced'] = g is not None
    res['result'] = ('REF reaches the goal at game frame %d (movie frame %s); not compared: %s' % (g, res['ref_goal_movie_frame'], e['ref_only'])
                     if g is not None else 'the TAS does not sync in %s (goal %s not reached); not compared: %s' % (
                       e.get('core', 'snes9x'), e.get('goal'), e['ref_only']))
    return res
  logic_in = os.path.join(out, 'game_frames.in')
  with open(logic_in, 'w') as f:
    for k in range(len(js) - 1):
      p1, p2, _ = mv.frames[js[k + 1]]
      f.write('%03x %03x\n' % (p1, p2))
  with open(os.path.join(out, 'game_frames.txt'), 'w') as f:  # runner frame -> movie frame
    f.write('\n'.join('%d %d' % (k, js[k + 1]) for k in range(len(js) - 1)) + '\n')
  unsynced = None
  if g is None:
    unsynced = 'the TAS does not sync in %s (goal %s not reached; it ends in game mode %s, level %s)' % (
      res['ref_core'], e.get('goal'), res['ref_end']['mode'], res['ref_end']['level'])
    res['result'] = unsynced
    if not e.get('compare_unsynced', True):
      res['synced'] = False
      return res
    g = len(ref_k) - 1  # still a long run of TAS-like input: the port against the ROM on it
  n = g + 1  # compare up to the goal
  res['compared_frames'] = n
  # ROM and PORT.
  rep = {}
  hd = e.get('hack_dir')
  if hd and os.path.exists(os.path.join(hd, 'report.json')):
    rep = json.load(open(os.path.join(hd, 'report.json')))
  s = rep.get('static', {})
  lm = s.get('lm') or ''
  skip = accuracy.PORT_ONLY_RAM + (accuracy.AMK_RAM if s.get('amk') else []) + (
    accuracy.LM_OLD_RAM if lm[:1].isdigit() and float(lm) < 3.0 else [])
  runner = os.path.join(BUILD, 'runner')
  base = ['--input', logic_in, '--ram-hash', '--ram-hash-skip', accuracy.skip_arg(skip)]
  romargs = ['--rom', e['rom'], '--theirs', '--pure-rom']
  cargs = ['--player-select-as-snes'] + (['--amk-driver', 'c'] if s.get('amk') else [])
  tdir, cdir = os.path.join(out, 'rom'), os.path.join(out, 'c')
  sync_trace = ','.join('%x' % a for a in SYNC_TRACE)
  et, ot, errt = run([runner, e['dat'], str(n), 'hashes.txt'] + base + romargs + ['--trace', PORT_TRACE + ',' + sync_trace], tdir)
  ec, oc, errc = run([runner, e['dat'], str(n), 'hashes.txt'] + base + cargs + ['--trace', PORT_TRACE + ',' + sync_trace], cdir)
  res['rom_exit'], res['c_exit'] = et, ec
  trt, trc = accuracy.read_trace(ot), accuracy.read_trace(oc)
  for d, o in ((tdir, ot), (cdir, oc)):  # the game mode per frame, for --recount's menu exemption
    with open(os.path.join(d, 'trace.txt'), 'w') as f:
      f.write(''.join(l + '\n' for l in o.splitlines() if l.startswith('[trace]')))
  # The sync check: ROM against REF, the traced game RAM per game frame.
  sync_diff = None
  for k in range(n):
    a = trt.get(k)
    if a is None:
      sync_diff = k
      break
    if len(a) < 3 + len(SYNC_TRACE):  # a short trace line: the run stopped there
      sync_diff = k
      res['sync_diff_bytes'] = ['the ROM run\'s trace ends']
      break
    if k in unseen:
      continue
    if a[3:] != ref_k[k]:
      sync_diff = k
      res['sync_diff_bytes'] = ['$%X: ref %02x rom %02x' % (SYNC_TRACE[i], ref_k[k][i], a[3 + i])
                                for i in range(len(SYNC_TRACE)) if ref_k[k][i] != a[3 + i]][:8]
      break
  res['rom_synced_frames'] = n if sync_diff is None else sync_diff
  res['synced'] = sync_diff is None
  ht, hc = accuracy.read_hashes(os.path.join(tdir, 'hashes.txt')), accuracy.read_hashes(os.path.join(cdir, 'hashes.txt'))
  trt2 = {k: v[:3] for k, v in trt.items()}
  trc2 = {k: v[:3] for k, v in trc.items()}
  f, what, exempt, firsts = accuracy.first_divergence(hc, ht, trc2, trt2)
  compared = min(len(hc), len(ht))
  if f is None and compared < n:
    f, what = compared, ['the %s run stopped' % ('ROM' if len(ht) < len(hc) else 'port')]
  res['exempt_frames'] = exempt
  res['picture_episodes'] = picture_episodes(hc, ht, trc2, trt2)
  res['first_diff'] = f
  res['what'] = what
  if f is not None and f < compared:
    tc = trc2.get(f, [0, 0, 0])
    res['at'] = {'mode': '%02x' % tc[0], 'level': '%02x' % tc[1], 'movie_frame': js[f + 1] if f + 1 < len(js) else None}
    ra, rb = os.path.join(out, 'ram_c.bin'), os.path.join(out, 'ram_rom.bin')
    run([runner, e['dat'], str(f + 1), '/dev/null'] + base + cargs + ['--dump', str(f), '--dump-dir', cdir, '--dump-ram', ra], cdir)
    run([runner, e['dat'], str(f + 1), '/dev/null'] + base + romargs + ['--dump', str(f), '--dump-dir', tdir, '--dump-ram', rb], tdir)
    for fn in (ra, rb):  # the stripe buffer past its end mark isn't compared (--ram-hash-skip's "stripe")
      try:
        m = bytearray(open(fn, 'rb').read())
        end = 0x1837D + (m[0x1837B] | m[0x1837C] << 8) + 1
        m[end:0x1977B] = bytes(0x1977B - end)
        open(fn, 'wb').write(m)
      except (OSError, IndexError):
        pass
    acc = {}
    accuracy.ram_where(acc, out, skip)
    res.update({k: acc[k] for k in ('ram_bytes', 'ram_ranges', 'ram_regions') if k in acc})
    res['picture'] = accuracy.picture_diff(os.path.join(cdir, 'frame_%05d.ppm' % f), os.path.join(tdir, 'frame_%05d.ppm' % f))
  if f is not None or res['picture_episodes']['count']:  # every C/ROM difference over the whole input
    # (past rom_synced_frames it's no longer the TAS's route, but still the same input for both)
    res['compare_mode'] = compare_scan(runner, e, logic_in, n, os.path.join(out, 'cmp'),
                                       lm[:1].isdigit() and float(lm) < 3.0)
  port = ('port == ROM in all %d game frames' % n if f is None else
          'the port differs at game frame %d (movie frame %s): %s' % (f, (res.get('at') or {}).get('movie_frame'), ', '.join(what)))
  res['port_result'] = port
  leaves = None
  if not res['synced']:
    leaves = 'the runner\'s SNES leaves REF at game frame %d (movie frame %d)' % (
      sync_diff, js[sync_diff + 1] if sync_diff + 1 < len(js) else -1)
  if unsynced:
    res['synced'] = False
    res['result'] = unsynced + '; on the input as REF plays it: ' + (leaves + '; ' if leaves else '') + port
  elif leaves:
    res['result'] = leaves + '; ' + port
  elif f is None:
    res['result'] = 'verified'
  else:
    res['result'] = port
  return res


def picture_episodes(hc, ht, trc, trt):
  """Every frame where the port's picture differs from the ROM's (not just the first: after a
  RAM difference that changes nothing visible, the pictures say whether play went another way),
  as episodes of nearby frames; the file and player select left out, as accuracy.py does (the
  port's own three rows), and the frame after them (its picture is drawn from their state)."""
  menu, was, fr = [False, False], False, []
  for k in range(min(len(hc), len(ht))):
    for i, tr in ((0, trc), (1, trt)):
      m = tr.get(k, [0])[0]
      menu[i] = m in accuracy.EXEMPT_MODES or (m == 0x0B and menu[i])
    skip = menu[0] or menu[1] or was
    was = menu[0] or menu[1]
    if not skip and hc[k][1] != ht[k][1]:
      fr.append(k)
  eps = []
  for f in fr:
    if eps and f <= eps[-1][1] + 3:
      eps[-1][1] = f
    else:
      eps.append([f, f])
  return {'frames': len(fr), 'episodes': eps[:40], 'count': len(eps)}


# Old Lunar Magic hacks in compare mode: the RAM lm.c keeps for itself (lm-compare.sh's KEEP list).
LM_OLD_KEEP = '45-56,f9-fa,bee-d76,13d7-13d9,1936-1938,695-6b7,18310-18330,1c000-1c100'


def compare_scan(runner, e, logic_in, n, cwd, old_lm=False):
  """Compare mode (--rom: each frame the C code and the ROM's from the same state) over the game
  frames: every frame where they differ, not just the first (after a difference both go on from the
  ROM's state). Episodes of nearby frames; the menus and the stripe buffer left out (the port's own
  player select)."""
  import re
  code, o, err = run([runner, e['dat'], str(n), '/dev/null', '--input', logic_in, '--rom', e['rom'],
                      '--trace', '100,13bf'] + (['--keep-mine', LM_OLD_KEEP] if old_lm else []), cwd)
  text = o + err
  mode = {int(m.group(1)): (m.group(2), m.group(3)) for m in re.finditer(r'\[trace\] (\d+) ([0-9a-f]{2}) ([0-9a-f]{2})', text)}
  lines = text.splitlines()
  eps, cur, i = [], None, 0
  while i < len(lines):
    m = re.search(r'@(\d+): (Memory|VRAM)', lines[i])
    i += 1
    if not m:
      continue
    f, kind, addrs = int(m.group(1)), m.group(2), []
    while i < len(lines) and lines[i].startswith('0x'):
      addrs.append(lines[i].split(':')[0])
      i += 1
    md = mode.get(f, ('??', '??'))
    if md[0] in ('08', '09', '0a', '0b') or mode.get(f - 1, ('',))[0] in ('08', '09', '0a', '0b'):
      continue
    if kind == 'Memory':
      addrs = [a for a in addrs if not 0x1837B <= int(a, 16) < 0x1977B]
    if not addrs:
      continue
    if cur and f <= cur['last'] + 3:
      cur['last'] = f
    else:
      cur = {'first': f, 'last': f, 'mode': md[0], 'level': md[1], 'kind': kind, 'addresses': addrs[:8]}
      eps.append(cur)
  return {'exit': code, 'episodes': eps[:50], 'count': len(eps)}


def load_entries():
  p = os.path.join(HERE, 'tases.json')
  return json.load(open(p)) if os.path.exists(p) else []


def resolve(e):
  """Paths of an entry: 'movie' under <main>/.tools/tas, 'hack' a survey folder or a test
  hack name or 'usa'."""
  e = dict(e)
  e['movie'] = os.path.join(TAS_DIR, e['movie'])
  hk = e.get('hack', 'usa')
  if hk == 'usa':
    e['rom'], e['dat'] = USA_ROM, USA_DAT
  elif os.path.isdir(os.path.join(MAIN, '.tools', 'hacks', 'survey', hk)):
    d = os.path.join(MAIN, '.tools', 'hacks', 'survey', hk)
    e['rom'], e['dat'], e['hack_dir'] = os.path.join(d, 'hack.sfc'), os.path.join(d, 'hack.dat'), d
  else:
    e['rom'] = os.path.join(MAIN, '.tools', 'hacks', hk + '.sfc')
    e['dat'] = os.path.join(MAIN, '.tools', 'hacks', 'survey', 'local-' + hk, 'hack.dat')
    e['hack_dir'] = os.path.join(MAIN, '.tools', 'hacks', 'survey', 'local-' + hk)
  if 'rom_file' in e:  # another version of the hack than the survey's (the one the TAS was made on)
    e['rom'] = os.path.join(TAS_DIR, e['rom_file'])
    e['dat'] = os.path.join(TAS_DIR, e['dat_file'])
  return e


def write_verdict(e, res):
  """The hack's verdict.json "tas" field (survey.py --classify reads it)."""
  d = e.get('hack_dir')
  if not d or not os.path.isdir(d):
    return
  vp = os.path.join(d, 'verdict.json')
  v = json.load(open(vp)) if os.path.exists(vp) else {}
  t = v.get('tas') if isinstance(v.get('tas'), dict) else {}
  runs = t.get('runs', {})
  runs[res['id']] = {k: res.get(k) for k in ('url', 'movie_emulator', 'movie_frames', 'game_frames', 'goal',
                                             'rom_match', 'synced', 'first_diff', 'result')}
  # Another version of the hack than the survey's hack.sfc (rom_file): it says nothing about it.
  runs[res['id']]['survey_rom'] = 'rom_file' not in e
  ok = [r for r in runs.values() if r.get('result') == 'verified' and r['survey_rom'] and r.get('rom_match')]
  best = ok[0] if ok else list(runs.values())[0]
  t = {'url': best.get('url'), 'emulator': best.get('movie_emulator'), 'frames': best.get('movie_frames'),
       'result': best.get('result'), 'runs': runs}
  v['tas'] = t
  with open(vp, 'w') as f:
    json.dump(v, f, indent=1)


def main():
  a = sys.argv[1:]
  if not a:
    print(__doc__)
    sys.exit(2)
  if a[0] == '--movie':
    opts = dict(zip(a[0::2], a[1::2]))
    e = {'id': os.path.basename(opts['--movie']), 'movie': os.path.abspath(opts['--movie']), 'rom': opts['--rom'],
         'dat': opts.get('--dat', USA_DAT), 'goal': opts.get('--goal', 'end')}
    out = opts.get('--out', os.path.join(ROOT, '.tools', 'tas-runs', e['id']))
    print(json.dumps(verify(e, out), indent=1))
    return
  entries = load_entries()
  if a[0] == '--recount':  # picture_episodes of finished runs again, into their result.json
    for i in a[1:] or [x['id'] for x in entries]:
      d = os.path.join(ROOT, '.tools', 'tas-runs', i)
      rp = os.path.join(d, 'result.json')
      if not os.path.exists(rp) or not os.path.exists(os.path.join(d, 'c', 'hashes.txt')):
        continue
      r = json.load(open(rp))
      tr = [accuracy.read_trace(open(os.path.join(d, x, 'trace.txt')).read()) if os.path.exists(os.path.join(d, x, 'trace.txt'))
            else {} for x in ('c', 'rom')]
      r['picture_episodes'] = picture_episodes(accuracy.read_hashes(os.path.join(d, 'c', 'hashes.txt')),
                                               accuracy.read_hashes(os.path.join(d, 'rom', 'hashes.txt')), tr[0], tr[1])
      json.dump(r, open(rp, 'w'), indent=1)
      print('%-22s %s' % (i, r['picture_episodes']))
    return
  if a[0] == '--verdicts':  # write the verdict.json "tas" fields again from the runs' result.json
    for x in entries:
      rp = os.path.join(ROOT, '.tools', 'tas-runs', x['id'], 'result.json')
      if os.path.exists(rp):
        write_verdict(resolve(x), json.load(open(rp)))
    return
  ids = [x['id'] for x in entries] if a == ['all'] else a
  for i in ids:
    e = resolve([x for x in entries if x['id'] == i][0])
    out = os.path.join(ROOT, '.tools', 'tas-runs', i)
    res = verify(e, out)
    with open(os.path.join(out, 'result.json'), 'w') as f:
      json.dump(res, f, indent=1)
    write_verdict(e, res)
    print('%-22s %s' % (i, res.get('result')), flush=True)


if __name__ == '__main__':
  main()
