"""Shows the GPU-vs-CPU renderer comparison images written by the COMPARE=1 build.

usage: python3 compare_view.py COMPARE_DIR OUT.png [INDEX...]
Each row: CPU frame | GPU frame | difference (white = channel difference > 16).
"""
import sys, os, glob
from PIL import Image, ImageChops, ImageDraw

d, out = sys.argv[1], sys.argv[2]
idx = sys.argv[3:] or sorted({os.path.basename(p).split('_')[0] for p in glob.glob(d + '/*_cpu.raw')})
rows = []
def load(path):
    raw = open(path, 'rb').read()
    # RGBA8 as stored by the 3DS: little-endian 0xRRGGBBAA -> bytes A, B, G, R
    im = Image.frombytes('RGBA', (256, 224), raw)
    a, b, g, r = im.split()
    return Image.merge('RGB', (r, g, b))
for i in idx:
    cpu, gpu = load(f'{d}/{i}_cpu.raw'), load(f'{d}/{i}_gpu.raw')
    diff = ImageChops.difference(cpu, gpu).convert('L').point(lambda v: 255 if v > 16 else 0)
    n = sum(1 for v in diff.getdata() if v)
    row = Image.new('RGB', (768, 238), (40, 40, 40))
    ImageDraw.Draw(row).text((2, 0), f'{i}: {n} px differ', fill=(255, 255, 0))
    for k, im in enumerate((cpu, gpu, diff.convert('RGB'))):
        row.paste(im, (k * 256, 14))
    rows.append(row)
sheet = Image.new('RGB', (768, 238 * len(rows)))
for k, r in enumerate(rows):
    sheet.paste(r, (0, k * 238))
sheet.save(out)
