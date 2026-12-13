#!/usr/bin/env python3
# Compares two tools/wide-spawns.sh runs' loaded.txt: per level, the sprite list entries
# that loaded in run A and never in run B (same seeds, e.g. the 256-wide picture vs the
# wide view: sprites the SNES shows that the wide view never loads).
#   python3 -I tools/wide-spawns-cmp.py .tools/spawns-256/loaded.txt .tools/spawns-wide/loaded.txt
import sys

def read(path):
    d = {}
    for line in open(path):
        w = line.split()
        if len(w) >= 2:
            d[(w[0], w[1])] = set(map(int, w[2:]))
    return d

a, b = read(sys.argv[1]), read(sys.argv[2])
total = 0
for key in sorted(a):
    if key in b:
        missing = sorted(a[key] - b[key])
        if missing:
            total += len(missing)
            print('%s seed %s: %d (entries %s)' % (key[0], key[1], len(missing), ' '.join(map(str, missing))))
print('total', total)
