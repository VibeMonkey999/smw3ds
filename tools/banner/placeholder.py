#!/usr/bin/env python3
"""Plain placeholder banner (256x128 PNG) and banner sound (WAV) for builds without
your ROM, so the .cia still builds. Python standard library only.

  placeholder.py OUTDIR     -> OUTDIR/banner.png, OUTDIR/sound.wav
"""
import os
import struct
import sys
import wave
import zlib


def png(path, width, height, pixel):
  """pixel(x, y) -> (r, g, b, a)"""
  raw = b''.join(b'\0' + bytes(c for x in range(width) for c in pixel(x, y)) for y in range(height))

  def chunk(kind, data):
    return struct.pack('>I', len(data)) + kind + data + struct.pack('>I', zlib.crc32(kind + data))
  with open(path, 'wb') as f:
    f.write(b'\x89PNG\r\n\x1a\n')
    f.write(chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 6, 0, 0, 0)))
    f.write(chunk(b'IDAT', zlib.compress(raw, 9)))
    f.write(chunk(b'IEND', b''))


def main():
  out = sys.argv[1]
  os.makedirs(out, exist_ok=True)
  # A rounded red panel on a transparent background.
  def banner(x, y):
    cx, cy = min(max(x, 40), 215), min(max(y, 24), 103)
    inside = (x - cx) ** 2 + (y - cy) ** 2 <= 16 ** 2
    return (200, 40, 40, 255) if inside else (0, 0, 0, 0)
  png(os.path.join(out, 'banner.png'), 256, 128, banner)
  with wave.open(os.path.join(out, 'sound.wav'), 'wb') as w:  # 0.1 s of silence
    w.setnchannels(2)
    w.setsampwidth(2)
    w.setframerate(32000)
    w.writeframes(b'\0' * 3200 * 4)


if __name__ == '__main__':
  main()
