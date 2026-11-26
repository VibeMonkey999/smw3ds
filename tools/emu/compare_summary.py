"""Lists the GPU-vs-CPU comparison frames that differ (COMPARE=1 emulator runs).

usage: python3 compare_summary.py COMPARE_DIR
"""
import glob, os, sys, warnings
from PIL import Image, ImageChops
warnings.simplefilter('ignore')
d = sys.argv[1]
def load(p):
    im = Image.frombytes('RGBA', (256, 224), open(p, 'rb').read())
    a, b, g, r = im.split()
    return Image.merge('RGB', (r, g, b))
kSize = 256 * 224 * 4
files, incomplete = [], 0
for p in sorted(glob.glob(d + '/*_cpu.raw')):
    i = os.path.basename(p).split('_')[0]
    g = f'{d}/{i}_gpu.raw'
    # The emulator run can end while the last comparison is being written.
    if os.path.getsize(p) != kSize or not os.path.exists(g) or os.path.getsize(g) != kSize:
        incomplete += 1
    else:
        files.append(p)
bad = []
for p in files:
    i = os.path.basename(p).split('_')[0]
    diff = ImageChops.difference(load(p), load(f'{d}/{i}_gpu.raw')).convert('L')
    n = sum(1 for v in diff.getdata() if v > 16)
    if n:
        bad.append((i, n, diff.getbbox()))
print(f'{len(files)} frames compared, {len(bad)} differ' + (': ' + str(bad) if bad else '') +
      (f' ({incomplete} incomplete dump skipped)' if incomplete else ''))
