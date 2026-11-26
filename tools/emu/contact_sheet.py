"""Combine harness screenshots into one labelled image (top screens only by default).

usage: python3 contact_sheet.py OUT.png FRAME.png... [--full]
"""
import sys
from PIL import Image, ImageDraw

args = [a for a in sys.argv[1:] if not a.startswith('--')]
full = '--full' in sys.argv
out, files = args[0], args[1:]
imgs = []
for f in files:
    im = Image.open(f).convert('RGB')
    if not full:
        im = im.crop((0, 0, 400, 240))
    imgs.append((f.rsplit('_', 1)[-1].split('.')[0], im))
cols = 3 if not full else 4
w, h = imgs[0][1].size
rows = (len(imgs) + cols - 1) // cols
sheet = Image.new('RGB', (cols * w, rows * (h + 14)), (40, 40, 40))
d = ImageDraw.Draw(sheet)
for i, (label, im) in enumerate(imgs):
    x, y = (i % cols) * w, (i // cols) * (h + 14)
    d.text((x + 4, y + 1), 'frame ' + label.lstrip('0'), fill=(255, 255, 0))
    sheet.paste(im, (x, y + 14))
sheet.save(out)
