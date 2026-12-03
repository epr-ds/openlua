#!/usr/bin/env python3
"""Generate the synthetic PGF fixtures used by test/host/test_pgf.c.

The fixture is a revision 2 PGF that exercises the software decoder without
shipping a real (copyrighted) OneLua game font:

  glyph  char  shape  flags                purpose
  -----  ----  -----  -------------------  ---------------------------------
    0     ' '    -    H rows               empty glyph with its own advance
   33     'A'   6x8   H rows               row-major RLE + H-row shadow
   34     'B'   6x8   H rows               atlas packing, reuses A's shadow
   35     'C'   4x5   V rows               column-major RLE + V-row shadow
   36     'D'   6x8   H rows + index bits  metric table lookup
   69-72  'E'-'H' -    H rows               127x4 shadow-only records
   'Z'    -      -    -                    char map points outside the font

Pixels of 'A'/'B'/'D' are (x + y) & 15, pixels of 'C' are (y * 4 + x) & 15.
Advances are 6px except space (4px) and 'D' (5px, indexed table).

Shadow bitmaps are stored inside their owner character record at the byte
offset in its 14-bit size field, exactly like real PGFs.  A's shadow is
4x3 H rows, C's is 3x4 V rows; shadowScale is 32 (2x oversampling).

The shadow-only 'E'-'H' records each own a 127x4 shadow.  They exercise
the loader text height: the wide shadow cells wrap OneLua's 512px
finalize layout, so the reported height is the last row's height (4),
not the tallest glyph's ink height (8).

Usage:  python3 tools/gen_pgf_fixture.py assets
"""

import os
import struct
import sys

FIRST = 32
LAST = 126
COUNT = LAST - FIRST + 1

HDR_SIZE = 392

# Glyphs that carry a bitmap.  Every other code point is empty.
BITMAP_CHARS = {ord('A'), ord('B'), ord('C'), ord('D')}
VERTICAL_CHARS = {ord('C')}

# Advance-metric table indexes: 'D' is 5px, space is 4px, everything else 6px.
ADV_INDEX = {ord('D'): 0, ord(' '): 2}
DEFAULT_ADV_INDEX = 1

# shadowMap: shadowID -> character code that owns the shadow bitmap.
SHADOW_MAP = [ord('A'), ord('C'), 0,
              ord('E'), ord('F'), ord('G'), ord('H')]
SHADOW_SCALE = 32                     # bitmap metrics are 2x oversampled
SHADOW_IDS = {ord('A'): 0, ord('B'): 0, ord('C'): 1,
              ord('E'): 3, ord('F'): 4, ord('G'): 5, ord('H'): 6}
DEFAULT_SHADOW_ID = 2                 # maps to code 0 -> no shadow

WIDE_SHADOW = (127, 4, -3, 5, 0x01,
               [((x + y) * 7) & 15 for y in range(4) for x in range(127)])

# (w, h, left, top, flags, samples in RLE stream order)
SHADOW_BITMAPS = {
    ord('A'): (4, 3, -1, 5, 0x01,
               [((x + y * 4) * 3) & 15 for y in range(3) for x in range(4)]),
    ord('C'): (3, 4, 2, 6, 0x02,
               [((x * 4 + y) * 5) & 15 for x in range(3) for y in range(4)]),
    ord('E'): WIDE_SHADOW,
    ord('F'): WIDE_SHADOW,
    ord('G'): WIDE_SHADOW,
    ord('H'): WIDE_SHADOW,
}


class BitWriter:
    def __init__(self):
        self.bits = []

    def put(self, value, n):
        for i in range(n):
            self.bits.append((value >> i) & 1)

    def put_signed(self, value, n):
        if value < 0:
            value += 1 << n
        self.put(value, n)

    def align(self):
        while len(self.bits) % 8:
            self.bits.append(0)

    def bytes(self):
        self.align()
        out = bytearray(len(self.bits) // 8)
        for i, bit in enumerate(self.bits):
            out[i >> 3] |= bit << (i & 7)
        return bytes(out)


def glyph_record(code):
    if code in BITMAP_CHARS:
        if code == ord('C'):
            w, h = 4, 5
            pixels = [(y * 4 + x) & 15 for x in range(w) for y in range(h)]
        else:
            w, h = 6, 8
            pixels = [(x + y) & 15 for y in range(h) for x in range(w)]
    else:
        w = h = 0
        pixels = None

    # Every metric comes from the tables, so the 9-bit shadow id (which the
    # original parser only consumes when the advance-metric flag is set)
    # follows the fixed 64-bit header for every record, just like a real
    # PGF that uses indexed advances.
    flags = 0x04 | 0x08 | 0x10 | 0x20
    flags |= 0x02 if code in VERTICAL_CHARS else 0x01

    shadow = SHADOW_BITMAPS.get(code)
    # Fixed header (64 bits) + four 8-bit metric indexes + one byte per RLE
    # pixel.  In real PGFs this same field points at the shadow record.
    v = 12 + (w * h if pixels else 0) if shadow else 0

    bw = BitWriter()
    bw.put(v, 14)            # shadow record offset / uncompressed size
    bw.put(w, 7)
    bw.put(h, 7)
    bw.put_signed(1, 7)      # left bearing
    bw.put_signed(7, 7)      # top bearing
    bw.put(flags, 6)
    bw.put(0, 2)             # shadow flags
    bw.put(0, 2)
    bw.put(0, 3)
    bw.put(SHADOW_IDS.get(code, DEFAULT_SHADOW_ID), 9)  # shadow glyph id

    # Four 8-bit indexes into the metric tables.
    bw.put(0, 8)             # dimension
    bw.put(0, 8)             # x bearing
    bw.put(0, 8)             # y bearing
    bw.put(ADV_INDEX.get(code, DEFAULT_ADV_INDEX), 8)

    if pixels:
        for value in pixels:
            bw.put(0xF, 4)   # one-pixel run
            bw.put(value, 4)

    if shadow:
        sw, sh, sleft, stop, sflags, samples = shadow
        assert len(bw.bits) % 8 == 0 and len(bw.bits) // 8 == v
        bw.put(0, 14)            # uncompressed shadow bitmap size (unused)
        bw.put(sw, 7)
        bw.put(sh, 7)
        bw.put_signed(sleft, 7)
        bw.put_signed(stop, 7)
        bw.put(sflags, 6)
        for value in samples:
            bw.put(0xF, 4)
            bw.put(value, 4)

    data = bw.bytes()
    while len(data) % 4:
        data += b'\0'
    return data


def header():
    h = bytearray(HDR_SIZE)
    struct.pack_into('<HH', h, 0, 0, HDR_SIZE)
    h[4:8] = b'PGF0'
    struct.pack_into('<ii', h, 8, 2, 6)           # revision, version
    struct.pack_into('<iiii', h, 16, COUNT, COUNT, 8, 16)
    h[32:36] = bytes((4, 4, 4, 0))                # pad, bpp, pad
    struct.pack_into('<iiii', h, 36, 648, 648, 8192, 8192)
    h[53:53 + 12] = b'OpenLua Test'
    h[117:117 + 7] = b'Regular'
    struct.pack_into('<HH', h, 182, FIRST, LAST)
    struct.pack_into('<iiiiii', h, 212, 1024, -128, 512, 1024, -256, 960)
    struct.pack_into('<ii', h, 236, 384, 384)     # max advance
    struct.pack_into('<ii', h, 244, 1024, 1024)   # max size
    struct.pack_into('<HH', h, 252, 6, 8)         # max glyph w/h
    h[258:262] = bytes((1, 1, 1, 3))              # metric table lengths
    struct.pack_into('<ii', h, 364, len(SHADOW_MAP), 8)  # shadow map len/bpe
    struct.pack_into('<i', h, 372, 0)             # unused
    struct.pack_into('<i', h, 376, SHADOW_SCALE)  # shadow oversampling
    return h


def metric_tables():
    # One dimension/x/y entry; three advance entries ('D', default, space).
    out = bytearray()
    for hval, vval in ((0, 0), (64, 64), (448, 448),
                       (320, 320), (384, 384), (256, 256)):
        out += struct.pack('<ii', hval, vval)
    return out


def build():
    records = []
    pointers = []
    offset = 0

    for code in range(FIRST, LAST + 1):
        rec = glyph_record(code)
        pointers.append(offset // 4)
        records.append(rec)
        offset += len(rec)

    assert offset % 4 == 0

    # Char map: glyph index == code - FIRST, except 'Z' which points past the
    # glyph table so the decoder must treat it as absent.
    charmap = bytearray(range(COUNT))
    charmap[ord('Z') - FIRST] = 0xFF

    data = bytearray()
    data += header()
    data += metric_tables()
    data += bytes(SHADOW_MAP)
    while len(data) % 4:
        data += b'\0'
    data += charmap
    while len(data) % 4:
        data += b'\0'
    for ptr in pointers:
        data += struct.pack('<H', ptr)            # pointer in 4-byte units
    while len(data) % 4:
        data += b'\0'
    data += b''.join(records)
    return bytes(data)


def main():
    outdir = sys.argv[1] if len(sys.argv) > 1 else 'assets'
    data = build()

    full = os.path.join(outdir, 'test.pgf')
    with open(full, 'wb') as fp:
        fp.write(data)

    # Revision 3 must be rejected (the decoder only supports revision 2).
    rev3 = bytearray(data[:HDR_SIZE])
    struct.pack_into('<i', rev3, 8, 3)
    with open(os.path.join(outdir, 'test-rev3.pgf'), 'wb') as fp:
        fp.write(rev3)

    # Truncated header must be rejected too.
    with open(os.path.join(outdir, 'test-truncated.pgf'), 'wb') as fp:
        fp.write(data[:100])

    print('wrote %s (%d bytes)' % (full, len(data)))


if __name__ == '__main__':
    main()
