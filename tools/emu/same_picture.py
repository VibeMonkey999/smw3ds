#!/usr/bin/env python3
"""Checks that two emulator screenshots show the same picture (fast start).

    same_picture.py A.png B.png [MAX_DIFF]

Exit 0 if the top screens (the upper 400x240) or the bottom screens (320x240 below them)
differ by at most MAX_DIFF (default 6) on average per channel (0-255), else 1. The
overworld animates a little (water, Mario), so not pixel for pixel; a state that didn't
load shows the boot or title screen instead, which differs on both screens (35+).
Either screen is enough because test options change one of them: 3D (TEST_STEREO) moves
the top screen's layers (15.9 for the left eye, 2026-11-17) but leaves the bottom alone.
"""
import sys

from PIL import Image, ImageChops, ImageStat

TOP = (0, 0, 400, 240)
BOTTOM = (40, 240, 360, 480)


def mean_diff(a, b, box):
    diff = ImageStat.Stat(ImageChops.difference(a.crop(box), b.crop(box))).mean
    return sum(diff) / len(diff)


def main():
    a, b = (Image.open(p).convert('RGB') for p in sys.argv[1:3])
    limit = float(sys.argv[3]) if len(sys.argv) > 3 else 6.0
    if a.size != b.size:
        print('same_picture: sizes differ', a.size, b.size, file=sys.stderr)
        return 1
    diffs = [mean_diff(a, b, TOP)]
    if a.height >= BOTTOM[3]:
        diffs.append(mean_diff(a, b, BOTTOM))
    if min(diffs) > limit:
        print('same_picture: mean difference %s > %.1f' % (' / '.join('%.1f' % d for d in diffs), limit),
              file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())
