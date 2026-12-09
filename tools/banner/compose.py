#!/usr/bin/env python3
"""Makes the .cia banner (256x128) and icon (48x48, 24x24) from the PPU dumps written by
tools/banner/capture.sh, i.e. from the game's own graphics on your ROM.

  compose.py all            -> banner, icon and sound below (used by tools/stage-sd.sh --with-rom)
  compose.py banner         -> .tools/banner/banner.png (transparent background)
  compose.py icon           -> .tools/banner/icon.png (48x48) and icon24.png (24x24)
  compose.py sound          -> .tools/banner/sound.wav: the coin sound ("Nintendo Presents")
  compose.py icon-preview   -> .tools/banner/icon-preview.png: mushroom on each background

The design:
- Banner: the title logo without its "TM", big Mario's victory pose centered below it,
  transparent background.
- Icon: the mushroom at 2x on the cream overworld border with four of its symbols in the
  corners (icon-preview no. 9). The 24x24 small icon is the same scaled down.

ROM-derived output: only under .tools/ (ignored by git), never commit it.
"""
import os
import sys

from PIL import Image, ImageDraw

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from ppustate import PpuState  # noqa: E402

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), '..', '..'))
OUT = os.path.join(ROOT, '.tools', 'banner')
_cache = {}


def dump(name):
  if name not in _cache:
    run, frame = name.split('/')
    _cache[name] = PpuState(os.path.join(OUT, 'dumps', run, f'frame_{int(frame):05d}.ppu'))
  return _cache[name]


def frame_image(name):
  run, frame = name.split('/')
  return Image.open(os.path.join(OUT, 'dumps', run, f'frame_{int(frame):05d}.ppm')).convert('RGBA')


def trim(img):
  return img.crop(img.getbbox())


def sprites(name, indexes):
  """Only the given OAM entries, cropped to their pixels."""
  return trim(dump(name).sprite_layer(lambda sp: sp['index'] in indexes))


def logo():
  return trim(dump('title/180').bg_screen(2).crop((16, 16, 240, 120)))


def victory_mario():
  return sprites('level/3110', {68, 69})


def mushroom():
  return sprites('level/3110', {56})  # the item box's mushroom ($0DC2 = 1)


def components(img):
  """Bounding boxes (x0, y0, x1, y1) of the 8-connected groups of opaque pixels."""
  px = img.load()
  opaque = {(x, y) for y in range(img.height) for x in range(img.width) if px[x, y][3]}
  seen, boxes = set(), []
  for start in sorted(opaque):
    if start in seen:
      continue
    seen.add(start)
    stack, xs, ys = [start], [], []
    while stack:
      x, y = stack.pop()
      xs.append(x)
      ys.append(y)
      for q in ((x + dx, y + dy) for dx in (-1, 0, 1) for dy in (-1, 0, 1)):
        if q in opaque and q not in seen:
          seen.add(q)
          stack.append(q)
    boxes.append((min(xs), min(ys), max(xs) + 1, max(ys) + 1))
  return boxes


def without_tm(img):
  """The logo is "SUPER", "MARIO WORLD" and a small separate "TM" at the top right:
  erase the TM (the small group of pixels at the right edge) and trim."""
  boxes = components(img)
  tm = [b for b in boxes if b[2] == img.width and b[3] - b[1] < img.height // 4]
  out = img.copy()
  for b in tm:
    out.paste((0, 0, 0, 0), b)
  return trim(out)


def banner():
  img = Image.new('RGBA', (256, 128), (0, 0, 0, 0))
  lg, mario = without_tm(logo()), victory_mario()
  gap = 6
  top = (128 - (lg.height + gap + mario.height)) // 2
  img.alpha_composite(lg, ((256 - lg.width) // 2, top))
  img.alpha_composite(mario, ((256 - mario.width) // 2, top + lg.height + gap))
  return img


# ---- icon backgrounds (48x48, opaque: the SMDH icon has no alpha) ----

def solid(color):
  return lambda: Image.new('RGBA', (48, 48), color)


def tiled(src, box):
  """Repeat the (seamless) pattern cell `box` of image src over 48x48."""
  cell = src.crop(box)
  img = Image.new('RGBA', (48, 48))
  for y in range(0, 48, cell.height):
    for x in range(0, 48, cell.width):
      img.paste(cell, (x, y))
  return img


def backdrop_rows(name):
  """Skies are often HDMA gradients or fixed-color math (not in the PPU dump): take each
  line's color from the rendered frame, at a pixel where no layer covers the backdrop."""
  s = dump(name)
  frame = frame_image(name)
  layers = [s.bg_screen(i) for i in range(3)] + [s.sprite_layer()]
  rows, last = [], (0, 0, 0, 255)
  for y in range(224):
    for x in range(0, 256, 3):
      if all(l.getpixel((x, y))[3] == 0 for l in layers):
        last = frame.getpixel((x, y))
        break
    rows.append(last)
  return rows


def title_sky_rows():
  return backdrop_rows('title/240')


def rows_image(rows):
  img = Image.new('RGBA', (256, len(rows)))
  d = ImageDraw.Draw(img)
  for y, c in enumerate(rows):
    d.line([(0, y), (255, y)], fill=c)
  return img


def title_scene():
  """Title screen without logo and sprites: sky, hills (BG2), BG1."""
  s = dump('title/240')
  img = rows_image(title_sky_rows())
  img.alpha_composite(s.bg_screen(1))
  img.alpha_composite(s.bg_screen(0))
  return img


def item_box_frame(size=48):
  """The status bar's item box (BG3), resized to size x size by stretching its straight
  edges only (the corners keep their pixels): a 9-slice."""
  s = dump('level/3110')
  bar = s.bg_screen(2).crop((112, 0, 152, 48))
  px = bar.load()
  blue = [(x, y) for y in range(bar.height) for x in range(bar.width)
          if px[x, y][3] and px[x, y][2] > 150 and px[x, y][0] < 120]
  x0, y0 = min(x for x, _ in blue) - 1, min(y for _, y in blue) - 1  # incl. black outline
  x1, y1 = max(x for x, _ in blue) + 2, max(y for _, y in blue) + 2
  box = bar.crop((x0, y0, x1, y1))
  c = 8  # corner size
  out = Image.new('RGBA', (size, size), (0, 0, 0, 0))
  w, h = box.size
  for (sx0, sx1, dx0, dx1) in ((0, c, 0, c), (c, w - c, c, size - c), (w - c, w, size - c, size)):
    for (sy0, sy1, dy0, dy1) in ((0, c, 0, c), (c, h - c, c, size - c), (h - c, h, size - c, size)):
      part = box.crop((sx0, sy0, sx1, sy1)).resize((dx1 - dx0, dy1 - dy0), Image.NEAREST)
      out.alpha_composite(part, (dx0, dy0))
  return out


def overworld_symbols():
  """Cream overworld border with its real 8x8 symbol tiles (BG3) in the four corners
  around the 32x32 mushroom. (The border's symbols are scattered, not a tiling.)"""
  bg3 = dump('level/1660').bg_layer(2)
  cream = bg3.getpixel((0, 0))
  tiles = {}
  for tx in range(64):  # distinct symbol tiles in the top tile row, left to right
    cell = bg3.crop((tx * 8, 0, tx * 8 + 8, 8))
    if cell.getextrema()[0][0] != cell.getextrema()[0][1]:
      tiles.setdefault(cell.tobytes(), cell)
  sym = list(tiles.values())
  img = Image.new('RGBA', (48, 48), cream)
  for i, pos in enumerate(((0, 0), (40, 0), (0, 40), (40, 40))):
    img.alpha_composite(sym[i % len(sym)], pos)
  return img


def icon_backgrounds():
  title = title_scene()
  rows = title_sky_rows()
  level = dump('level/3110')
  level_sky = backdrop_rows('level/3110')
  ow = dump('level/1660')
  ring = item_box_frame()

  def with_frame(under):
    def f():
      img = under()
      img.alpha_composite(ring)
      return img
    return f

  def level_hills():
    img = rows_image(level_sky)
    img.alpha_composite(level.bg_screen(1))
    return img.crop((80, 60, 128, 108))  # a hilltop against the tan sky

  def gradient():
    return rows_image(rows[:160]).resize((48, 48), Image.BILINEAR)

  ring_blue = max(set(ring.getdata()), key=lambda c: (c[3] > 0) * (c[2] - c[0]))
  return [
    ('white', solid((255, 255, 255, 255))),
    ('black', solid((0, 0, 0, 255))),
    ('title sky (flat)', solid(rows[100])),
    ('title sky gradient', gradient),
    ('title hills', lambda: title.crop((88, 112, 136, 160))),
    ('grass and dirt', lambda: title.crop((96, 168, 144, 216))),
    ('Yoshi\'s Island 1 sky (tan)', solid(level_sky[100])),
    ('Yoshi\'s Island 1 hills', level_hills),
    ('overworld border + symbols', overworld_symbols),
    ('overworld border (plain)', solid(ow.bg_layer(2).getpixel((0, 0)))),
    ('overworld water', lambda: tiled(ow.bg_layer(1), (208, 0, 224, 16))),  # seamless cell
    ('item box blue', solid(ring_blue)),
    ('item box on black', with_frame(solid((0, 0, 0, 255)))),
    ('item box on title sky', with_frame(solid(rows[100]))),
    ('item box on white', with_frame(solid((255, 255, 255, 255)))),
    ('item box on YI1 tan', with_frame(solid(level_sky[100]))),
  ]


def icon(background, f=2):
  img = background().convert('RGBA')
  m = scale(mushroom(), f)
  img.alpha_composite(m, ((48 - m.width) // 2, (48 - m.height) // 2))
  return img


def scale(img, f):
  return img.resize((round(img.width * f), round(img.height * f)), Image.NEAREST)


def icon_preview():
  items = [(name, icon(bg)) for name, bg in icon_backgrounds()]
  cols, pad, lh = 4, 14, 14
  cw = 48 * 3 + 8 + 48 + 8 + 24
  ch = lh + 48 * 3
  sheet = Image.new('RGBA', (pad + cols * (cw + pad), 30 + ((len(items) + cols - 1) // cols) * (ch + pad)),
                    (40, 40, 44, 255))
  d = ImageDraw.Draw(sheet)
  d.text((pad, 8), 'ICON: mushroom x2 on each background. 3x zoom | real size 48x48 | small icon 24x24',
         fill=(255, 255, 255, 255))
  for i, (name, img) in enumerate(items):
    x = pad + (i % cols) * (cw + pad)
    y = 30 + (i // cols) * (ch + pad)
    d.text((x, y), f'{i + 1}. {name}', fill=(255, 220, 120, 255))
    sheet.alpha_composite(scale(img, 3), (x, y + lh))
    sheet.alpha_composite(img, (x + 48 * 3 + 8, y + lh))
    sheet.alpha_composite(img.resize((24, 24), Image.LANCZOS), (x + 48 * 3 + 8 + 48 + 8, y + lh))
  return sheet


def coin_sound():
  """The coin sound from the start of dumps/intro.wav (32 kHz stereo 16-bit), from its
  first non-silent sample until it has died away, with a 5 ms fade-out."""
  import struct
  import wave
  with wave.open(os.path.join(OUT, 'dumps', 'intro.wav')) as w:
    n = w.getnframes()
    s = struct.unpack(f'<{n * 2}h', w.readframes(n))
  frames = [(s[2 * i], s[2 * i + 1]) for i in range(n)]
  start = next(i for i, (l, r) in enumerate(frames) if l or r)
  end = max(i for i, (l, r) in enumerate(frames) if abs(l) > 8 or abs(r) > 8) + 1
  out = frames[start:end]
  fade = 32000 * 5 // 1000
  for i in range(fade):
    k = (fade - i) / fade
    l, r = out[len(out) - fade + i]
    out[len(out) - fade + i] = (int(l * k), int(r * k))
  path = os.path.join(OUT, 'sound.wav')
  with wave.open(path, 'wb') as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(32000)
    w.writeframes(struct.pack(f'<{len(out) * 2}h', *[v for f in out for v in f]))
  print(path, f'{len(out) / 32000:.2f} s')


def save(img, name):
  path = os.path.join(OUT, name)
  img.save(path)
  print(path)


def make_icon():
  img = icon(overworld_symbols).convert('RGB')
  save(img, 'icon.png')
  save(img.resize((24, 24), Image.LANCZOS), 'icon24.png')


if __name__ == '__main__':
  commands = {
    'banner': lambda: save(banner(), 'banner.png'),
    'icon': make_icon,
    'sound': coin_sound,
    'icon-preview': lambda: save(icon_preview().convert('RGB'), 'icon-preview.png'),
  }
  commands['all'] = lambda: [commands[c]() for c in ('banner', 'icon', 'sound')]
  if len(sys.argv) != 2 or sys.argv[1] not in commands:
    print(__doc__)
    sys.exit(2)
  commands[sys.argv[1]]()
