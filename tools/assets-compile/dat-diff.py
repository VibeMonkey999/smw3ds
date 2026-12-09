#!/usr/bin/env python3
# dat-diff.py A.dat B.dat [--lm-newer]: the assets that differ between two smw_assets.dat
# files (name, sizes); exit 0 when none do. --lm-newer: B may also have what only the lenient
# pass writes, longer than A's and starting with it: kLmFeatures' extension ("LMX1" chunks,
# assets_compile.c LmFeaturesExtension; a hack saved with Lunar Magic 3.33 can have some of
# those options too, e.g. the intro-level save) and kLmModifyMap16Ids (all Map16 pages). Notes
# for those (tools/assets-check.sh prints them). Also the level data (kLevelData_Layer1/2) may
# differ level by level where one level's bytes start with the other's: the lenient mode counts
# the objects' bytes as lm.c reads them in a level's length (assets_compile.c CalcLevelLen:
# Lunar Magic 3.x's extended object 2, objects 0x27/0x29), restool.py fewer, so it can stop at
# an $FF inside an object or go on past the level's end.
import struct
import sys


def read(path):
    d = open(path, 'rb').read()
    n, key_len = struct.unpack_from('<II', d, 80)
    sizes = struct.unpack_from('<%dI' % n, d, 88)
    o = 88 + 4 * n
    names = d[o:o + key_len].split(b'\0')[:n]
    o += key_len
    out = {}
    for name, size in zip(names, sizes):
        o = (o + 3) & ~3
        out[name.decode()] = d[o:o + size]
        o += size
    return out


def entries(d):
    # A packed array's items (util.c FindIndexInMemblk), None if it isn't one.
    end = len(d)
    if end < 2:
        return None
    end -= 2
    f = struct.unpack_from('<H', d, end)[0]
    mx = f & 0xfff
    index = None
    if f & 0x4000:
        end -= 2
        nmx = struct.unpack_from('<H', d, end)[0]
        w = 2 if nmx >= 256 else 1
        end -= (mx + 1) * w
        index = [struct.unpack_from('<H' if w == 2 else '<B', d, end + i * w)[0] for i in range(mx + 1)]
        mx = nmx
    w = 2 if f & 0x8000 else 4
    if mx * w > end:
        return None
    offs = [0] + [struct.unpack_from('<H' if w == 2 else '<I', d, i * w)[0] for i in range(mx)]
    items = [d[mx * w + offs[i]:(mx * w + offs[i + 1]) if i < mx else end] for i in range(mx + 1)]
    return [items[i] for i in index] if index is not None else items


def levels_extended(x, y):
    # The number of levels whose bytes differ, if each such level's bytes start with the other's.
    try:
        ex, ey = entries(x), entries(y)
    except (struct.error, IndexError):
        return None
    if ex is None or ey is None or len(ex) != len(ey):
        return None
    n = 0
    for p, q in zip(ex, ey):
        if p != q:
            if not (p.startswith(q) or q.startswith(p)):
                return None
            n += 1
    return n


a, b = read(sys.argv[1]), read(sys.argv[2])
lm_newer = '--lm-newer' in sys.argv[3:]
bad = notes = 0
for k in sorted(set(a) | set(b)):
    x, y = a.get(k), b.get(k)
    if x == y:
        continue
    if lm_newer and k in ('kLmFeatures', 'kLmModifyMap16Ids') and x is not None and \
            y is not None and len(y) > len(x) and y[:len(x)] == x:
        if k == 'kLmFeatures' and y[len(x):len(x) + 4] == b'LMX1':
            tags, o = [], len(x) + 8
            while o + 8 <= len(y):
                tags.append(y[o:o + 4].decode('latin-1'))
                o += 8 + struct.unpack_from('<I', y, o + 4)[0]
            print('note: kLmFeatures + LMX1 %s' % ' '.join(tags))
            notes += 1
        continue  # kLmModifyMap16Ids: always (AddActAsTable), no note
    if lm_newer and k in ('kLevelData_Layer1', 'kLevelData_Layer2') and x is not None and y is not None:
        n = levels_extended(x, y)
        if n:
            print('note: %s: %d levels longer or shorter (objects\' sizes)' % (k, n))
            notes += 1
            continue
    print('%s: %s != %s bytes' % (k, None if x is None else len(x), None if y is None else len(y)))
    bad += 1
sys.exit(1 if bad else 0)
