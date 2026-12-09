#!/usr/bin/env python3
"""AddmusicK engines in ROM hacks: which version, as the C driver recognises them.

  tools/amk-driver/amk_versions.py HACK.sfc ...        (default: the test hacks in <main>/.tools/hacks)
  tools/amk-driver/amk_versions.py --dump DIR HACK...  also writes each engine (ARAM $0400-) to DIR
                                                       (local analysis only: never commit those)

For each AddmusicK hack (the "@AMK" header at $0E8000): its engine (the first block of the
upload at $0F8000, at ARAM $0400), the main loop ("MOV Y,$FD; BEQ"), the end of the code
(the IPL-like receive routine's "JMP [$14+X]"), the operands in the code that point to the
hack's own data after it (masks: song and sound effect tables), and the FNV-1a hash over
the code without them: the numbers an AmkVersion in src/smw_amk_drv_*.c needs. Hacks whose
code matches one of the C driver's versions (its hash over the code without that version's
masks, which also cover bytes the engine changes itself at run time, found with an
AMK_DRIVER_VERIFY build's AMK_DRV_DUMP) print its name ("known"); the others "unknown".
AMK_HASH_WITH="AMK 1.0.9": also print each hack's hash with that version's masks (after
adding masks to it).
"""
import glob, os, re, sys, collections
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from spcdis import T

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

def main_checkout():
    try:
        import subprocess
        gd = subprocess.check_output(['git', '-C', ROOT, 'rev-parse', '--path-format=absolute', '--git-common-dir'], text=True).strip()
        return os.path.dirname(gd)
    except Exception:
        return ROOT

def pc(a):
    return ((a >> 16) & 0x7f) << 15 | (a & 0x7fff)

def load(p):
    d = open(p, 'rb').read()
    if len(d) % 0x8000 == 512:
        d = d[512:]
    return d

def engine(d):
    if len(d) < 0x80000 or d[0x70000:0x70004] != b'@AMK':
        return None
    o = pc(0x0F8000)
    ln = d[o] | d[o + 1] << 8
    ad = d[o + 2] | d[o + 3] << 8
    if ad != 0x400:
        return None
    return d[o + 4:o + 4 + ln]

def fnv(e, code_end, masks):
    h = 2166136261
    mset = set(masks)
    a = 0x400
    while a < code_end:
        if a in mset:
            a += 2
            continue
        h = ((h ^ e[a - 0x400]) * 16777619) & 0xffffffff
        a += 1
    return h

def analyse(e):
    s = e.find(bytes.fromhex('8faaf48fbbf5'))
    if s < 0:
        return None
    end = e.find(bytes.fromhex('1f1400'), s)
    ml = e.find(bytes.fromhex('ebfdf0fc'))
    if end < 0 or ml < 0:
        return None
    code_end = 0x400 + end + 3
    masks = []
    a = 0
    while a < end + 3:
        n, f = T[e[a]]
        if '!a' in f and n == 3:
            w = e[a + 1] | e[a + 2] << 8
            if code_end <= w < 0x400 + len(e) + 0x8000:
                masks.append(0x400 + a + 1)
        a += n
    return dict(main_loop=0x400 + ml, code_end=code_end, masks=masks, hash=fnv(e, code_end, masks))

def known_versions():
    """The C driver's versions: (name, main_loop, code_end, hash, masks)."""
    out = []
    for f in sorted(glob.glob(os.path.join(ROOT, 'src', 'smw_amk_drv_*.c'))):
        for m in re.finditer(r'\{\s*"([^"]+)",\s*0x([0-9a-fA-F]+),\s*0x([0-9a-fA-F]+),\s*0x([0-9a-fA-F]+),\s*\{([^}]*)\}', open(f).read()):
            masks = [int(x, 16) for x in re.findall(r'0x([0-9a-fA-F]+)', m.group(5))]
            out.append((m.group(1), int(m.group(2), 16), int(m.group(3), 16), int(m.group(4), 16), masks))
    return out

def match_known(e, r, known):
    """The C version whose hash (with its own masks; the engine's self-modified bytes too) fits."""
    for name, ml, ce, h, masks in known:
        if ml == r['main_loop'] and ce == r['code_end'] and fnv(e, ce, masks) == h:
            return name
    return None

def main():
    args = sys.argv[1:]
    dump = None
    if args[:1] == ['--dump']:
        dump = args[1]
        args = args[2:]
        os.makedirs(dump, exist_ok=True)
    if not args:
        M = os.path.join(main_checkout(), '.tools', 'hacks')
        args = sorted(glob.glob(M + '/*.sfc') + glob.glob(M + '/web/*.sfc') + glob.glob(M + '/survey/*/hack.sfc'))
    known = known_versions()
    groups = collections.defaultdict(list)
    seen = set()
    for p in args:
        d = load(p)
        e = engine(d)
        if e is None or e in seen:
            continue
        seen.add(e)
        name = p.split('/')[-2] if p.endswith('hack.sfc') else os.path.basename(p)
        r = analyse(e)
        if r is None:
            print(f'{name:28s} engine of {len(e)} bytes: no main loop / receive routine found')
            continue
        if dump:
            open(os.path.join(dump, name + '.bin'), 'wb').write(e)
        k = match_known(e, r, known)
        tag = f'known: {k}' if k else 'unknown'
        print(f"{name:28s} main_loop=${r['main_loop']:04x} code_end=${r['code_end']:04x} hash=0x{r['hash']:08x} {tag}")
        groups[(r['hash'], r['main_loop'], r['code_end'], tuple(r['masks']), k)].append(name)
        for vname, ml, ce, h, masks in known:  # the hash with a C version's masks (when adding masks)
            if ml == r['main_loop'] and ce == r['code_end'] and vname == os.environ.get('AMK_HASH_WITH'):
                print(f'   with the masks of {vname}: 0x{fnv(e, ce, masks):08x}')
    print()
    for (h, ml, ce, masks, k), names in sorted(groups.items(), key=lambda x: -len(x[1])):
        print(f"{len(names):2d} hacks, {k or 'unknown'}: {' '.join(names)}")
        print(f'   {{ "?", 0x{ml:04x}, 0x{ce:04x}, 0x{h:08x}, {{ ' + ', '.join(f'0x{m:04x}' for m in masks) + ' }, ... },')

if __name__ == '__main__':
    main()
