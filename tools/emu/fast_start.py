#!/usr/bin/env python3
"""Rewrites an emu-test.sh input script to start from a save state instead of the intro.

    fast_start.py SAVE_FRAME LOAD_FRAME [harness args...]

The full script plays the title, file select and intro message; at SAVE_FRAME the game is
on the overworld (a state saved there by tools/emu-test.sh). The fast run loads that state
at LOAD_FRAME instead, so game frame SAVE_FRAME + n is emulator frame LOAD_FRAME + n:
everything timed before SAVE_FRAME is dropped (the intro's presses, title screenshots),
everything after it moves earlier by SAVE_FRAME - LOAD_FRAME. Other arguments pass through.
Prints the new arguments one per line.
"""
import re
import sys


def main():
    save, load = int(sys.argv[1]), int(sys.argv[2])
    shift = save - load
    args = sys.argv[3:]
    out = []
    i = 0
    while i < len(args):
        a = args[i]
        v = args[i + 1] if i + 1 < len(args) else None
        i += 2
        if a == '--frames':
            out += [a, str(int(v) - shift)]
        elif a == '--shot':
            # Only frames after the load: before it, the screen shows the boot.
            keep = [str(f - shift) for f in map(int, v.split(',')) if f > save]
            if keep:
                out += [a, ','.join(keep)]
        elif a == '--shots':
            lo, hi = map(int, v.split('-'))
            lo = max(lo, save + 1)
            if lo <= hi:
                out += [a, '%d-%d' % (lo - shift, hi - shift)]
        elif a in ('--press', '--touch'):
            m = re.fullmatch(r'(.*):(\d+)-(\d+)', v)
            what, lo, hi = m.group(1), int(m.group(2)), int(m.group(3))
            if hi < save:
                continue  # part of the intro
            lo = max(lo, save)
            out += [a, '%s:%d-%d' % (what, lo - shift, hi - shift)]
        elif a in ('--poke', '--dump-ram'):
            m = re.fullmatch(r'(\d+):(.*)', v)
            f = int(m.group(1))
            if f >= save:
                out += [a, '%d:%s' % (f - shift, m.group(2))]
        elif a == '-v':
            out.append(a)
            i -= 1
        else:
            out += [a, v]
    print('\n'.join(out))


if __name__ == '__main__':
    main()
