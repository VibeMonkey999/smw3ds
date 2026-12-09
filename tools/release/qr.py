#!/usr/bin/env python3
"""A QR code for a URL, as a PNG (the release's "Install with FBI" code, the README's).

  qr.py URL OUT.png [--scale N]   # N: pixels per module, default 8

Standard library only (no qrcode/Pillow), so the release runner needs nothing extra.
ISO/IEC 18004 Model 2: byte mode, error correction level M, the smallest version (1-40)
that holds the text, all 8 masks scored with the standard penalty rules (the lowest wins),
format and version information, a 4-module quiet zone, black on white. The PNG is 1-bit
grayscale. 8 px per module suits the 3DS's low-resolution camera aimed at a monitor.
Prints the version, mask and size to stderr.
"""
import argparse
import struct
import sys
import zlib

# Level M, versions 1-40 (index 0 unused): EC codewords per block, number of blocks.
ECC_PER_BLOCK = [0, 10, 16, 26, 18, 24, 16, 18, 22, 22, 26, 30, 22, 22, 24, 24, 28, 28, 26,
                 26, 26, 26, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28, 28,
                 28, 28, 28, 28]
NUM_BLOCKS = [0, 1, 1, 1, 2, 2, 4, 4, 4, 5, 5, 5, 8, 9, 9, 10, 10, 11, 13, 14, 16, 17, 17,
              18, 20, 21, 23, 25, 26, 28, 29, 31, 33, 35, 37, 38, 40, 43, 45, 47, 49]
EC_M_FORMAT = 0  # the format information's 2 bits for level M


def raw_codewords(ver):
    """Codewords (data + EC) of a version: the modules left after the function patterns."""
    n = (16 * ver + 128) * ver + 64
    if ver >= 2:
        k = ver // 7 + 2
        n -= (25 * k - 10) * k - 55
        if ver >= 7:
            n -= 36
    return n // 8


def data_codewords(ver):
    return raw_codewords(ver) - ECC_PER_BLOCK[ver] * NUM_BLOCKS[ver]


def alignment_positions(ver):
    if ver == 1:
        return []
    k = ver // 7 + 2
    step = (ver * 8 + k * 3 + 5) // (k * 4 - 4) * 2
    size = ver * 4 + 17
    return [6] + sorted(size - 7 - i * step for i in range(k - 1))


# GF(256) with the polynomial x^8+x^4+x^3+x^2+1 (0x11D), and Reed-Solomon EC codewords.
EXP = [0] * 512
LOG = [0] * 256
_x = 1
for _i in range(255):
    EXP[_i] = _x
    LOG[_x] = _i
    _x <<= 1
    if _x & 0x100:
        _x ^= 0x11D
for _i in range(255, 512):
    EXP[_i] = EXP[_i - 255]


def gf_mul(a, b):
    return 0 if a == 0 or b == 0 else EXP[LOG[a] + LOG[b]]


def rs_generator(n):
    """Coefficients of (x - a^0)(x - a^1)...(x - a^(n-1)), highest first, leading 1 dropped."""
    g = [1]
    for i in range(n):
        g = [c ^ gf_mul(d, EXP[i]) for c, d in zip(g + [0], [0] + g)]
    return g[1:]


def rs_remainder(data, n):
    gen = rs_generator(n)
    rem = [0] * n
    for b in data:
        f = b ^ rem.pop(0)
        rem.append(0)
        rem = [r ^ gf_mul(g, f) for r, g in zip(rem, gen)]
    return rem


def make_codewords(data, ver):
    """Byte-mode segment, terminator, padding; split into blocks with EC; interleaved."""
    cap = data_codewords(ver)
    bits = []

    def put(val, n):
        bits.extend((val >> i) & 1 for i in range(n - 1, -1, -1))
    put(0b0100, 4)
    put(len(data), 8 if ver <= 9 else 16)
    for b in data:
        put(b, 8)
    put(0, min(4, cap * 8 - len(bits)))
    put(0, -len(bits) % 8)
    words = [int(''.join(map(str, bits[i:i + 8])), 2) for i in range(0, len(bits), 8)]
    for i in range(cap - len(words)):
        words.append(0xEC if i % 2 == 0 else 0x11)

    nblocks, necc = NUM_BLOCKS[ver], ECC_PER_BLOCK[ver]
    short_len = cap // nblocks
    nshort = nblocks - cap % nblocks  # short blocks first, the rest one codeword longer
    blocks, pos = [], 0
    for i in range(nblocks):
        n = short_len + (i >= nshort)
        blocks.append(words[pos:pos + n])
        pos += n
    eccs = [rs_remainder(b, necc) for b in blocks]
    out = []
    for i in range(short_len + 1):
        out += [b[i] for b in blocks if i < len(b)]
    for i in range(necc):
        out += [e[i] for e in eccs]
    return out


MASKS = [
    lambda x, y: (x + y) % 2 == 0,
    lambda x, y: y % 2 == 0,
    lambda x, y: x % 3 == 0,
    lambda x, y: (x + y) % 3 == 0,
    lambda x, y: (x // 3 + y // 2) % 2 == 0,
    lambda x, y: x * y % 2 + x * y % 3 == 0,
    lambda x, y: (x * y % 2 + x * y % 3) % 2 == 0,
    lambda x, y: ((x + y) % 2 + x * y % 3) % 2 == 0,
]


class Symbol:
    def __init__(self, ver):
        self.ver = ver
        self.size = n = ver * 4 + 17
        self.dark = [[False] * n for _ in range(n)]
        self.func = [[False] * n for _ in range(n)]
        self.draw_function_patterns()

    def set(self, x, y, dark):
        self.dark[y][x] = dark
        self.func[y][x] = True

    def draw_function_patterns(self):
        n = self.size
        for i in range(n):  # timing patterns (the finders overwrite their ends)
            self.set(6, i, i % 2 == 0)
            self.set(i, 6, i % 2 == 0)
        for cx, cy in ((3, 3), (n - 4, 3), (3, n - 4)):  # finders with their separators
            for dy in range(-4, 5):
                for dx in range(-4, 5):
                    if 0 <= cx + dx < n and 0 <= cy + dy < n:
                        self.set(cx + dx, cy + dy, max(abs(dx), abs(dy)) not in (2, 4))
        pos = alignment_positions(self.ver)
        for cy in pos:
            for cx in pos:
                if (cx, cy) in ((6, 6), (6, n - 7), (n - 7, 6)):
                    continue
                for dy in range(-2, 3):
                    for dx in range(-2, 3):
                        self.set(cx + dx, cy + dy, max(abs(dx), abs(dy)) != 1)
        self.draw_format(0)  # reserve the areas; the real bits come with the mask
        if self.ver >= 7:
            rem = self.ver
            for _ in range(12):
                rem = (rem << 1) ^ ((rem >> 11) * 0x1F25)
            bits = self.ver << 12 | rem
            for i in range(18):
                a, b, d = n - 11 + i % 3, i // 3, (bits >> i) & 1 == 1
                self.set(a, b, d)
                self.set(b, a, d)

    def draw_format(self, mask):
        data = EC_M_FORMAT << 3 | mask
        rem = data
        for _ in range(10):
            rem = (rem << 1) ^ ((rem >> 9) * 0x537)
        bits = (data << 10 | rem) ^ 0x5412
        bit = [(bits >> i) & 1 == 1 for i in range(15)]
        n = self.size
        for i in range(6):
            self.set(8, i, bit[i])
        self.set(8, 7, bit[6])
        self.set(8, 8, bit[7])
        self.set(7, 8, bit[8])
        for i in range(9, 15):
            self.set(14 - i, 8, bit[i])
        for i in range(8):
            self.set(n - 1 - i, 8, bit[i])
        for i in range(8, 15):
            self.set(8, n - 15 + i, bit[i])
        self.set(8, n - 8, True)  # the dark module

    def place(self, codewords):
        """The zigzag: two-module columns from the right, up and down, skipping column 6."""
        n, i, total = self.size, 0, len(codewords) * 8
        right = n - 1
        while right >= 1:
            if right == 6:
                right = 5
            up = (right + 1) & 2 == 0
            for v in range(n):
                y = n - 1 - v if up else v
                for x in (right, right - 1):
                    if not self.func[y][x] and i < total:
                        self.dark[y][x] = (codewords[i >> 3] >> (7 - (i & 7))) & 1 == 1
                        i += 1
            right -= 2

    def apply_mask(self, mask):  # XOR: applying it twice undoes it
        f = MASKS[mask]
        for y in range(self.size):
            for x in range(self.size):
                if not self.func[y][x] and f(x, y):
                    self.dark[y][x] = not self.dark[y][x]

    def penalty(self):
        n, m = self.size, self.dark
        lines = [''.join('1' if d else '0' for d in row) for row in m]
        lines += [''.join('1' if m[y][x] else '0' for y in range(n)) for x in range(n)]
        score = 0
        for s in lines:
            run = 1  # rule 1: 5+ in a row of one colour, 3 + (length - 5)
            for i in range(1, n + 1):
                if i < n and s[i] == s[i - 1]:
                    run += 1
                else:
                    if run >= 5:
                        score += run - 2
                    run = 1
            for pat in ('10111010000', '00001011101'):  # rule 3: finder-like
                i = s.find(pat)
                while i >= 0:
                    score += 40
                    i = s.find(pat, i + 1)
        for y in range(n - 1):  # rule 2: 2x2 blocks of one colour
            for x in range(n - 1):
                if m[y][x] == m[y][x + 1] == m[y + 1][x] == m[y + 1][x + 1]:
                    score += 3
        dark = sum(map(sum, m))  # rule 4: dark share away from 50%, 10 per 5%
        score += 10 * (abs(dark * 100 - n * n * 50) // (n * n * 5))
        return score


def encode(data, mask=None):
    """→ (version, mask, rows of booleans, True = dark). mask=None: the best of 8."""
    for ver in range(1, 41):
        if 4 + (8 if ver <= 9 else 16) + 8 * len(data) <= 8 * data_codewords(ver):
            break  # mode, count and data bits fit
    else:
        raise ValueError('too long for a QR code at level M: %d bytes' % len(data))
    sym = Symbol(ver)
    sym.place(make_codewords(data, ver))
    if mask is None:
        best = None
        for k in range(8):
            sym.apply_mask(k)
            sym.draw_format(k)
            p = sym.penalty()
            if best is None or p < best[0]:
                best = (p, k)
            sym.apply_mask(k)
        mask = best[1]
    sym.apply_mask(mask)
    sym.draw_format(mask)
    return ver, mask, sym.dark


def write_png(path, rows, scale, quiet=4):
    n = len(rows) + 2 * quiet
    w = n * scale
    lines = []
    for y in range(n):
        my = y - quiet
        bits = []
        for x in range(n):
            mx = x - quiet
            dark = 0 <= my < len(rows) and 0 <= mx < len(rows) and rows[my][mx]
            bits += [0 if dark else 1] * scale  # 1-bit grayscale: 0 black, 1 white
        bits += [0] * (-len(bits) % 8)
        line = b'\0' + bytes(int(''.join(map(str, bits[i:i + 8])), 2)
                             for i in range(0, len(bits), 8))
        lines += [line] * scale

    def chunk(kind, body):
        return (struct.pack('>I', len(body)) + kind + body
                + struct.pack('>I', zlib.crc32(kind + body) & 0xFFFFFFFF))
    png = (b'\x89PNG\r\n\x1a\n'
           + chunk(b'IHDR', struct.pack('>IIBBBBB', w, w, 1, 0, 0, 0, 0))
           + chunk(b'IDAT', zlib.compress(b''.join(lines), 9))
           + chunk(b'IEND', b''))
    with open(path, 'wb') as f:
        f.write(png)
    return w


def main():
    ap = argparse.ArgumentParser(description='A QR code (byte mode, level M) as a PNG.')
    ap.add_argument('text', help='what the code holds, e.g. a URL')
    ap.add_argument('out', help='the PNG to write')
    ap.add_argument('--scale', type=int, default=8, help='pixels per module (default 8)')
    a = ap.parse_args()
    if a.scale < 1:
        ap.error('--scale must be 1 or more')
    ver, mask, rows = encode(a.text.encode('utf-8'))
    w = write_png(a.out, rows, a.scale)
    print('%s: version %d (%dx%d modules), level M, mask %d, %dx%d px'
          % (a.out, ver, len(rows), len(rows), mask, w, w), file=sys.stderr)


if __name__ == '__main__':
    main()
