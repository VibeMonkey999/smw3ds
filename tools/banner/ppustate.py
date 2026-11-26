"""Reads PPU state dumps written by `ppu_check --dump-ppu` and draws single BG layers or
sprites from them (with transparency), for making the .cia banner and icon.

The dumps come from running the game on your ROM's assets, so anything drawn from
them is ROM-derived: write it only to ignored paths (.tools/, dist/), never commit it.
"""
import struct

from PIL import Image

SPRITE_SIZES = [(8, 16), (8, 32), (8, 64), (16, 32), (16, 64), (32, 64), (16, 32), (16, 32)]


class PpuState:
  def __init__(self, path):
    d = open(path, 'rb').read()
    if d[:8] != b'SMWPPU1\0':
      raise ValueError(f'{path}: not a PPU dump')
    p = 8
    (self.inidisp, self.obsel, self.bgmode, self.mosaic, *rest) = d[p:p + 10]
    self.bgxsc = rest[:4]
    self.screen_enabled = rest[4:6]
    p += 10
    w = struct.unpack_from('<9H', d, p)
    p += 18
    self.bg_tile_adr, self.hscroll, self.vscroll = w[0], w[1:5], w[5:9]
    self.cgram = struct.unpack_from('<256H', d, p); p += 512
    self.oam = struct.unpack_from('<256H', d, p); p += 512
    self.high_oam = d[p:p + 32]; p += 32
    self.vram = struct.unpack_from('<32768H', d, p)

  def color(self, i):
    c = self.cgram[i]
    return ((c & 31) * 255 // 31, (c >> 5 & 31) * 255 // 31, (c >> 10 & 31) * 255 // 31, 255)

  def tile_pixels(self, word_adr, bpp):
    """8x8 color indexes (0 = transparent) of the tile at VRAM word address word_adr."""
    rows = []
    for y in range(8):
      row = []
      for x in range(8):
        bit = 7 - x
        v = 0
        for plane in range(bpp):
          word = self.vram[(word_adr + (plane >> 1) * 8 + y) & 0x7fff]
          v |= ((word >> (8 * (plane & 1) + bit)) & 1) << plane
        row.append(v)
      rows.append(row)
    return rows

  def bg_layer(self, layer, bpp=None, priority=None):
    """Whole 512x512-or-smaller tilemap of a BG layer (8x8 tiles), unscrolled, RGBA.
    priority: None = all tiles, 0/1 = only tiles with that priority bit."""
    if bpp is None:
      bpp = 2 if layer >= 2 else 4
    xsc = self.bgxsc[layer]
    map_adr = (xsc & 0xfc) << 8
    tile_adr = (self.bg_tile_adr >> (layer * 4) & 0xf) << 12
    wide, high = xsc & 1, xsc >> 1 & 1
    w, h = 32 * (1 + wide), 32 * (1 + high)
    img = Image.new('RGBA', (w * 8, h * 8), (0, 0, 0, 0))
    px = img.load()
    words_per_tile = 4 * bpp
    for ty in range(h):
      for tx in range(w):
        screen = (tx >> 5) + (ty >> 5) * (1 + wide)
        e = self.vram[(map_adr + screen * 0x400 + (ty & 31) * 32 + (tx & 31)) & 0x7fff]
        if priority is not None and (e >> 13 & 1) != priority:
          continue
        tile, pal, hflip, vflip = e & 0x3ff, e >> 10 & 7, e >> 14 & 1, e >> 15 & 1
        pix = self.tile_pixels(tile_adr + tile * words_per_tile, bpp)
        base = pal * (1 << bpp)
        for y in range(8):
          for x in range(8):
            v = pix[7 - y if vflip else y][7 - x if hflip else x]
            if v:
              px[tx * 8 + x, ty * 8 + y] = self.color(base + v)
    return img

  def bg_screen(self, layer, **kw):
    """The 256x224 visible part of a layer, using its scroll registers."""
    full = self.bg_layer(layer, **kw)
    sx, sy = self.hscroll[layer] % full.width, self.vscroll[layer] % full.height
    tiled = Image.new('RGBA', (full.width * 2, full.height * 2))
    for oy in (0, full.height):
      for ox in (0, full.width):
        tiled.paste(full, (ox, oy))
    return tiled.crop((sx, sy + 1, sx + 256, sy + 225))  # SNES line 0 shows vscroll+1

  def sprites(self):
    """All 128 OAM entries as dicts (x, y, tile, attr, size, palette, prio, flips)."""
    small, big = SPRITE_SIZES[self.obsel >> 5]
    out = []
    for i in range(128):
      lo, hi = self.oam[i * 2], self.oam[i * 2 + 1]
      hb = self.high_oam[i >> 2] >> ((i & 3) * 2)
      x = (lo & 0xff) | (hb & 1) << 8
      if x >= 256:
        x -= 512
      out.append(dict(index=i, x=x, y=lo >> 8, tile=hi & 0xff | (hi >> 8 & 1) << 8,
                      pal=hi >> 9 & 7, prio=hi >> 12 & 3, hflip=hi >> 14 & 1,
                      vflip=hi >> 15 & 1, size=big if hb & 2 else small))
    return out

  def sprite_image(self, s):
    """One OAM entry drawn as an RGBA image of its size."""
    size = s['size']
    base1 = (self.obsel & 7) << 13
    base2 = base1 + (((self.obsel & 0x18) + 8) << 9)
    img = Image.new('RGBA', (size, size), (0, 0, 0, 0))
    px = img.load()
    n = size // 8
    for cy in range(n):
      for cx in range(n):
        t = s['tile'] & 0xff
        t = (t & 0xf0) + ((t + cx) & 0x0f)
        t = ((t + cy * 16) & 0xff)
        adr = (base2 if s['tile'] & 0x100 else base1) + t * 16
        pix = self.tile_pixels(adr, 4)
        for y in range(8):
          for x in range(8):
            v = pix[y][x]
            if v:
              px[cx * 8 + x, cy * 8 + y] = self.color(128 + s['pal'] * 16 + v)
    if s['hflip']:
      img = img.transpose(Image.FLIP_LEFT_RIGHT)
    if s['vflip']:
      img = img.transpose(Image.FLIP_TOP_BOTTOM)
    return img

  def sprite_layer(self, keep=lambda s: True):
    """All (kept) sprites drawn on a 256x224 transparent image, OAM order (lower index on
    top, like the SNES)."""
    m = 64  # margin, so sprites partly off screen can be pasted
    img = Image.new('RGBA', (256 + 2 * m, 256 + 2 * m), (0, 0, 0, 0))
    for s in reversed(self.sprites()):
      if not keep(s):
        continue
      y = s['y'] + 1
      if y >= 240:
        y -= 256
      img.alpha_composite(self.sprite_image(s), (s['x'] + m, y + m))
    return img.crop((m, m, m + 256, m + 224))
