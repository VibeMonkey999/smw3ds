#!/usr/bin/env python3
"""Original icon, banner and banner sound for builds made without your ROM (R12): art
drawn for the port, nothing from the game (no Nintendo characters, logos or sounds), so
these may be committed and shared. Builds made with your ROM use tools/banner/compose.py
instead. Python standard library only (the build runs it, no Pillow needed).

  original.py OUTDIR            -> OUTDIR/icon.png (48x48), icon24.png (24x24),
                                   banner.png (256x128), sound.wav
  original.py OUTDIR --preview  -> also OUTDIR/preview.png: everything at 3x on a sheet
  original.py OUTDIR --logo     -> also OUTDIR/logo.png: the banner's lettering at 3x,
                                   cropped (the README's logo, docs/images/logo.png)

The design (user, 2026-12-04: "SMW 3DS" on the banner, "SMW" on the icon, bold
cartoon lettering): our own lettering, not the game's logo (these builds are shared,
R12). A bold 9-row pixel font drawn here, its corners cut at 45 degrees, each letter
slanted a little differently and in one flat color (red, cyan, yellow, green, the
logo's hues as the user asked, in our own order per letter; a lighter top edge), a
heavy dark outline, a big drop shadow and a
bounce. Banner: "SMW 3DS" on a transparent background. Icon: "SMW" on a deep indigo
night with a few sparkles. The sound is two notes, E5 then B6 ("Mi, si^"), on an
SNES-like marimba with echo.
"""
import math
import os
import struct
import sys
import wave
import zlib

# ---- canvas ----

CLEAR = (0, 0, 0, 0)


class Canvas:
  def __init__(self, w, h, fill=CLEAR):
    self.w, self.h = w, h
    self.px = [[fill] * w for _ in range(h)]

  def get(self, x, y):
    return self.px[y][x] if 0 <= x < self.w and 0 <= y < self.h else CLEAR

  def set(self, x, y, c):
    if 0 <= x < self.w and 0 <= y < self.h:
      self.px[y][x] = c

  def blit(self, src, ox, oy, scale=1):
    """Draw src's opaque pixels at (ox, oy), each as a scale x scale block."""
    for y in range(src.h):
      for x in range(src.w):
        c = src.px[y][x]
        if c[3]:
          for dy in range(scale):
            for dx in range(scale):
              self.set(ox + x * scale + dx, oy + y * scale + dy, c)

  def outlined(self, color, width=1, shadow=None):
    """A copy, `width` pixels bigger on every side, with an outline of `width` pixels
    around the opaque pixels, and optionally a drop shadow (d, color) d pixels down and
    right under everything (the copy then grows by d on the right and bottom)."""
    d = shadow[0] if shadow else 0
    w = width
    src = Canvas(self.w + 2 * w + d, self.h + 2 * w + d)
    src.blit(self, w, w)
    mask = [[any(src.get(x + i, y + j)[3] for i in range(-w, w + 1) for j in range(-w, w + 1))
             for x in range(src.w)] for y in range(src.h)]
    out = Canvas(src.w, src.h)
    if shadow:
      for y in range(src.h):
        for x in range(src.w):
          if any(0 <= y - k < src.h and 0 <= x - k < src.w and mask[y - k][x - k] for k in range(1, d + 1)):
            out.set(x, y, shadow[1])
    for y in range(src.h):
      for x in range(src.w):
        if mask[y][x]:
          out.set(x, y, color)
    out.blit(src, 0, 0)
    return out

  def png(self, path):
    raw = b''.join(b'\0' + bytes(v for c in row for v in c) for row in self.px)

    def chunk(kind, data):
      return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
    with open(path, 'wb') as f:
      f.write(b'\x89PNG\r\n\x1a\n')
      f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', self.w, self.h, 8, 6, 0, 0, 0)))
      f.write(chunk(b'IDAT', zlib.compress(raw, 9)))
      f.write(chunk(b'IEND', b''))


# ---- palette ----

def rgb(h):
  return (h >> 16 & 255, h >> 8 & 255, h & 255, 255)


INK = rgb(0x101018)        # outlines
SHADOW = rgb(0x000000)
# One flat color per letter, each (fill, highlight on the top edge): red, cyan, yellow
# and green, the hues of the game's logo (user, 2026-12-04: "Nintendo doesnt own
# colors"); which letter gets which is our own order.
RED = (rgb(0xf83a3a), rgb(0xff9090))
CYAN = (rgb(0x08d8f8), rgb(0xa0f4ff))
YELLOW = (rgb(0xf5c42a), rgb(0xffe890))
GREEN = (rgb(0x06c600), rgb(0x80f070))
# Icon background: deep indigo, lighter downward, with a few sparkles.
NIGHT = [rgb(0x1c1440), rgb(0x261c58), rgb(0x302470), rgb(0x3c2c88)]
SPARKLE = rgb(0xfff0c0)

# ---- a bold pixel font: 9 rows, 2-pixel strokes ----

FONT = {
  'S': ['.#####',
        '######',
        '##....',
        '#####.',
        '.#####',
        '....##',
        '....##',
        '######',
        '#####.'],
  'M': ['##...##',
        '###.###',
        '#######',
        '##.#.##',
        '##...##',
        '##...##',
        '##...##',
        '##...##',
        '##...##'],
  'W': ['##...##',
        '##...##',
        '##...##',
        '##...##',
        '##...##',
        '##.#.##',
        '#######',
        '###.###',
        '##...##'],
  '3': ['#####.',
        '######',
        '....##',
        '..####',
        '..####',
        '....##',
        '....##',
        '######',
        '#####.'],
  'D': ['#####.',
        '######',
        '##..##',
        '##..##',
        '##..##',
        '##..##',
        '##..##',
        '######',
        '#####.'],
  ' ': ['...'] * 9,
}
ROWS = 9


def glyph(ch, scale, color, cut=0, slant=0.0):
  """One letter, each font pixel scale x scale, in one flat color with a lighter top
  edge. cut: convex corners are cut off at 45 degrees by this many pixels (the
  hand-cut look). slant: rows shift right by this much per pixel up (italic, or back
  with a negative value)."""
  rows = FONT[ch]
  if color is None:
    return Canvas(len(rows[0]) * scale, ROWS * scale)
  gw, fill, light = len(rows[0]), color[0], color[1]

  def on(x, y):
    return 0 <= y < ROWS and 0 <= x < gw and rows[y][x] == '#'
  h = ROWS * scale
  extra = int(abs(slant) * h) + 1
  c = Canvas(gw * scale + extra, h)
  for gy in range(ROWS):
    for gx in range(gw):
      if not on(gx, gy):
        continue
      for py in range(scale):
        for px in range(scale):
          # Cut each convex corner of this font pixel (both sides and the diagonal
          # beyond it empty) at 45 degrees.
          inside = True
          for (dx, dy) in ((-1, -1), (1, -1), (-1, 1), (1, 1)):
            if on(gx + dx, gy) or on(gx, gy + dy) or on(gx + dx, gy + dy):
              continue
            cx = px if dx < 0 else scale - 1 - px
            cy = py if dy < 0 else scale - 1 - py
            if cx + cy < cut:
              inside = False
          if not inside:
            continue
          y = gy * scale + py
          top = not on(gx, gy - 1) and py < max(1, scale // 4)
          x = gx * scale + px + round(slant * (h - 1 - y)) + (extra - 1 if slant < 0 else 0)
          c.set(x, y, light if top else fill)
  return c


def lettering(s, scale, colors, cut=0, slants=(0.0,), bounce=0, gap=1):
  """s in the bold font: letter i in colors[i] (None for a space), slant
  slants[i % len], every other letter `bounce` pixels lower. No outline (see
  Canvas.outlined)."""
  letters = [glyph(ch, scale, colors[i], cut, slants[i % len(slants)]) for i, ch in enumerate(s)]
  w = sum(g.w for g in letters) + gap * (len(s) - 1)
  c = Canvas(w, ROWS * scale + bounce)
  x = 0
  for i, g in enumerate(letters):
    c.blit(g, x, bounce if i % 2 else 0)
    x += g.w + gap
  return c


def night(w, h):
  """Opaque indigo bands, lighter downward, checkerboard where two bands meet, and a
  few sparkles."""
  c = Canvas(w, h)
  for y in range(h):
    i = min(3, y * 4 // h)
    edge = i < 3 and (y + 1) * 4 // h > i
    for x in range(w):
      c.set(x, y, NIGHT[i + 1] if edge and (x + y) % 2 else NIGHT[i])
  for fx, fy, big in ((0.14, 0.14, True), (0.80, 0.10, False), (0.88, 0.80, True), (0.10, 0.84, False),
                      (0.55, 0.06, False)):
    x, y = int(fx * w), int(fy * h)
    c.set(x, y, SPARKLE)
    if big and w >= 32:
      for dx, dy in ((1, 0), (-1, 0), (0, 1), (0, -1)):
        c.set(x + dx, y + dy, NIGHT[3])
  return c


def framed(img):
  """A 1 px INK frame."""
  for x in range(img.w):
    img.set(x, 0, INK)
    img.set(x, img.h - 1, INK)
  for y in range(img.h):
    img.set(0, y, INK)
    img.set(img.w - 1, y, INK)
  return img


def centered(dst, src):
  dst.blit(src, (dst.w - src.w) // 2, (dst.h - src.h) // 2)
  return dst


# ---- the assets ----

def logo_word():
  """"SMW 3DS" as on the banner, outline and shadow included, cropped to its pixels."""
  colors = [YELLOW, RED, CYAN, None, GREEN, YELLOW, RED]
  word = lettering('SMW 3DS', 5, colors, cut=4, slants=(0.08, -0.06, 0.10, 0.0, -0.08, 0.06, -0.10),
                   bounce=4, gap=2)
  return word.outlined(INK, 4, (5, SHADOW))


def banner():
  return centered(Canvas(256, 128), logo_word())


def logo(zoom=3):
  """The README's logo: the banner's lettering on a transparent background, zoom x."""
  word = logo_word()
  out = Canvas(word.w * zoom, word.h * zoom)
  out.blit(word, 0, 0, zoom)
  return out


def icon():
  word = lettering('SMW', 2, [YELLOW, RED, CYAN], cut=2, bounce=2, gap=1)
  return framed(centered(night(48, 48), word.outlined(INK, 1, (2, SHADOW))))


def icon24():
  # At 1x there's room for neither a gap, a bounce nor a shadow: the outline between
  # the letters is the gap.
  word = lettering('SMW', 1, [YELLOW, RED, CYAN], gap=1)
  return framed(centered(night(24, 24), word.outlined(INK, 1)))


def sound(path, rate=32000):
  """1.5 s with its echo: our two notes on a marimba, SNES-like (user, 2026-12-04:
  "Shorter, two notes. Mi, si^", then both an octave lower, then picked this marimba
  over square waves, found CC0 jingles and BRR-compressed versions).

  A short E5 that rings on a little, then B6, an octave and a fifth up. The marimba is
  made from partials (1, 4 and 9.9 times the note, the higher ones dying fast, like a
  wooden bar), all below 15 kHz so nothing folds back as buzz; a gentle low-pass for
  the SNES's soft top end; and an SNES-style echo: a feedback delay whose repeats are
  low-passed each time round."""
  def partial_voice(f, start, length, total):
    """One marimba note: partials (ratio, amplitude, decay per second)."""
    partials = [(1, 1.0, 6.0), (4.0, 0.35, 20.0), (9.9, 0.08, 40.0)]
    n = int(total * rate)
    out = [0.0] * n
    s0 = int(start * rate)
    for i in range(s0, min(n, s0 + int(length * rate))):
      t = (i - s0) / rate
      env = min(1.0, t / 0.003) * min(1.0, (length - t) / 0.05)
      v = 0.0
      for r, a, dec in partials:
        if f * r < 15000:
          v += a * math.exp(-dec * t) * math.sin(2 * math.pi * f * r * t)
      out[i] = v * env
    return out

  def lowpass(x, hz):
    a = 1 - math.exp(-2 * math.pi * hz / rate)
    y, out = 0.0, []
    for v in x:
      y += a * (v - y)
      out.append(y)
    return out

  def echo(x, delay=0.16, feedback=0.42, mix=0.32, tail=0.6, damp=4000):
    d = int(delay * rate)
    n = len(x) + int(tail * rate)
    buf = x + [0.0] * (n - len(x))
    wet = [0.0] * n
    a = 1 - math.exp(-2 * math.pi * damp / rate)
    lp = 0.0
    for i in range(n):
      fb = wet[i - d] if i >= d else 0.0
      src = (buf[i - d] if i >= d else 0.0) + feedback * fb
      lp += a * (src - lp)
      wet[i] = lp
    return [buf[i] + mix * wet[i] for i in range(n)]

  E5, B6 = 659.26, 1975.53                       # mi, si
  first, total = 0.09, 0.9
  mi = partial_voice(E5, 0.0, first + 0.25, total)
  si = partial_voice(B6, first, 0.75, total)
  mix = echo(lowpass([a + b for a, b in zip(mi, si)], 8000))
  peak = max(abs(v) for v in mix)
  out = [int(v / peak * 0.56 * 32767) for v in mix]
  with wave.open(path, 'wb') as w:
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(rate)
    w.writeframes(b''.join(struct.pack('<hh', s, s) for s in out))


def preview(items, path, zoom=3):
  """Everything at zoom x on a grey sheet (to look at, not used by the build)."""
  gap = 8
  w = sum(i.w * zoom for i in items) + gap * (len(items) + 1)
  h = max(i.h for i in items) * zoom + 2 * gap
  sheet = Canvas(w, h, rgb(0x606870))
  x = gap
  for img in items:
    sheet.blit(img, x, gap, zoom)
    x += img.w * zoom + gap
  sheet.png(path)


def main():
  if len(sys.argv) < 2:
    sys.exit(__doc__)
  out = sys.argv[1]
  os.makedirs(out, exist_ok=True)
  i48, i24, b = icon(), icon24(), banner()
  for img, size in ((i48, 48), (i24, 24), (b, None)):
    assert size is None or (img.w, img.h) == (size, size)
  assert (b.w, b.h) == (256, 128)
  i48.png(os.path.join(out, 'icon.png'))
  i24.png(os.path.join(out, 'icon24.png'))
  b.png(os.path.join(out, 'banner.png'))
  sound(os.path.join(out, 'sound.wav'))
  if '--preview' in sys.argv[2:]:
    preview([b, i48, i24], os.path.join(out, 'preview.png'))
  if '--logo' in sys.argv[2:]:
    logo().png(os.path.join(out, 'logo.png'))


if __name__ == '__main__':
  main()
