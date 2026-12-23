#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Block state of the VFE 4.6 for a sensor mode, from the one of another sensor.

The records of the OnePlus 2's rear camera (davigamer987,
msm8994-mainline/android_device_oneplus_oneplus2_mainline, camera/ov13860-*.bin)
hold every static register and table of the ISP. What depends on the sensor is
replaced here: black level (linearisation), tone curve, lens shading mesh, frame geometry.
The geometry is the one of libcamera's Base::writeGeometry().

  gen-isp-records.py BASE.bin OUT.bin WIDTHxHEIGHT ORDER BLACK WB MESH.txt [CROP]

ORDER: colours of the first two lines, as RGGB. BLACK: R,Gr,Gb,B at 14 bits. WB: the R,B gains of daylight, where the white
balance starts from. MESH.txt: 4 x 221 gains (R, Gr, Gb, B; 13 rows of
17). CROP: X,Y,W,H, the part of the mesh the mode reads, in fractions of it.
"""
import struct
import sys

WRITE, MASK, DMI32, DMI64 = 0, 1, 3, 4


def load(path):
    data = open(path, "rb").read()
    version, size = struct.unpack_from("<II", data)
    recs, pos = [], 8
    while pos + 12 <= 8 + size:
        kind, off, count = struct.unpack_from("<III", data, pos)
        recs.append([kind, off, list(struct.unpack_from("<%dI" % count, data, pos + 12))])
        pos += 12 + 4 * count
    return version, recs


def save(path, version, recs):
    body = b"".join(struct.pack("<III%dI" % len(w), k, o, len(w), *w) for k, o, w in recs)
    open(path, "wb").write(struct.pack("<II", version, len(body)) + body)


class Regs:
    def __init__(self, recs):
        self.recs = recs

    def write(self, off, words):
        for i, word in enumerate(words):
            o = off + 4 * i
            for kind, base, data in self.recs:
                if kind == WRITE and base <= o < base + 4 * len(data):
                    data[(o - base) // 4] = word
                    break
            else:
                raise SystemExit("register %#x is not in the base records" % o)

    def mask(self, off, mask, value):
        for kind, base, data in self.recs:
            if kind == MASK and base == off:
                data[0] |= mask
                data[1] = (data[1] & ~mask) | value
                return
        raise SystemExit("mask %#x is not in the base records" % off)

    def table(self, bank, words):
        for kind, base, data in self.recs:
            if kind in (DMI32, DMI64) and base & 0xff == bank:
                assert len(data) == len(words)
                data[:] = words
                return
        raise SystemExit("table %#x is not in the base records" % bank)


def linearisation(regs, black):
    """Black level subtraction: 8 knees from the black level up, slope 1, the
    last segment stretched to full scale. Two knees a word, the first one high"""
    knees = []
    for b in black:
        step = (16383 - b) / 8
        knees.append([b] + [int(round((b + step * i) / 4)) * 4 for i in range(1, 8)])
    words = []
    for k in knees:
        words += [k[i] << 16 | k[i + 1] for i in range(0, 8, 2)]
    regs.write(0x40c, words)
    lut = [0, 0] * 4
    for seg in range(8):
        for k in knees:
            base = k[seg] - k[0]
            slope = 512
            if seg == 7:
                slope = int(round((16383 - base) * 512 / (16383 - k[7])))
            lut += [slope << 16 | base, 0]
    regs.table(0x01, lut)
    regs.table(0x02, lut)


def colour_order(regs, order):
    """Demux: a nibble a pixel, the first one low, for the even and odd lines"""
    code = {"R": 0x9, "G": 0xc, "B": 0xa}
    a, b, c, d = (code[x] for x in order)
    regs.write(0x4a0, [b << 4 | a, d << 4 | c])


def white_balance(regs, red, blue):
    """Gains at Q7, and the copies the demosaic works with"""
    r, b = int(round(red * 128)), int(round(blue * 128))
    regs.write(0x490, [0x800080, 0x800080])
    regs.write(0x63c, [b << 16 | 0x80, r])
    regs.write(0x5e0, [1 << 31 | b << 15 | 9 << 9 | r,
                       int(round(128 / blue)) << 15 | int(round(128 / red))])


# Tone curve: linear light in, output of 255. Above the middle as the 3.10 build;
# the one of the base falls to black below 4 % and hides whatever is in the shade.
TONE = [(0, 0), (.005, 6), (.01, 13), (.02, 26), (.04, 47), (.08, 78), (.18, 122),
        (.35, 171), (.5, 199), (.7, 227), (.85, 243), (1, 255)]


def tone_curve(regs):
    """512 steps of value | (next - value) << 14, the same for the three colours
    and both banks. Monotone cubic (Fritsch-Carlson) through the points."""
    x, y = zip(*TONE)
    n = len(x)
    h = [b - a for a, b in zip(x, x[1:])]
    d = [(b - a) / w for a, b, w in zip(y, y[1:], h)]
    m = [d[0]] + [3 * (h[i - 1] + h[i]) / ((2 * h[i] + h[i - 1]) / d[i - 1] + (h[i] + 2 * h[i - 1]) / d[i])
                  for i in range(1, n - 1)] + [d[-1]]
    out = []
    for step in range(513):
        v = step / 512
        i = next(k for k in range(n - 1) if v <= x[k + 1])
        t = (v - x[i]) / h[i]
        out.append(round(((2 * t**3 - 3 * t * t + 1) * y[i] + (t**3 - 2 * t * t + t) * h[i] * m[i] +
                          (3 * t * t - 2 * t**3) * y[i + 1] + (t**3 - t * t) * h[i] * m[i + 1]) / 255 * 16383))
    assert all(b >= a for a, b in zip(out, out[1:]))
    for bank in range(0x2f, 0x35):
        regs.table(bank, [a | (b - a) << 14 for a, b in zip(out, out[1:])])


def shading(regs, mesh, crop):
    def at(ch, x, y):
        x, y = min(max(x, 0), 16), min(max(y, 0), 12)
        i, j = min(int(x), 15), min(int(y), 11)
        u, v = x - i, y - j
        m = mesh[ch]
        return ((m[j * 17 + i] * (1 - u) + m[j * 17 + i + 1] * u) * (1 - v) +
                (m[(j + 1) * 17 + i] * (1 - u) + m[(j + 1) * 17 + i + 1] * u) * v)
    cx, cy, cw, ch_ = crop
    t = [[min(8191, int(round(1024 * at(c, 16 * (cx + cw * i / 16), 12 * (cy + ch_ * j / 12)))))
          for j in range(13) for i in range(17)] for c in range(4)]
    red = [g << 13 | r for r, g in zip(t[0], t[1])]
    blue = [g << 13 | b for b, g in zip(t[3], t[2])]
    for bank, words in ((0x1d, red), (0x21, red), (0x1e, blue), (0x22, blue)):
        regs.table(bank, words)


def ceildiv(a, b):
    return (a + b - 1) // b


def phase(ratio):
    for reso in range(3, -1, -1):
        mult = int(ratio * (1 << (14 + reso)))
        if mult < 1 << 19:
            return mult | reso << 28
    return 0


def geometry(regs, w, h):
    for i in range(3, -1, -1):
        sw = ceildiv(ceildiv(ceildiv(w, 16), 1 << i), 2)
        sh = ceildiv(ceildiv(ceildiv(h, 12), 1 << i), 2)
        bw, bh = sw << i, sh << i
        ow, oh = 16 * bw - w // 2, 12 * bh - h // 2
        if i == 0 or (sw >= 9 and sh >= 9 and ow < bw and oh < bh):
            break
    offx, offy = ow // 2, oh // 2
    dx, dy = (1 << 20) // sw, (1 << 20) // sh
    sgx, px, sgy, py = offx // sw, offx % sw, offy // sh, offy % sh
    regs.write(0x5a4, [(bw - 1) | (bh - 1) << 16, (sh - 1) | dy << 12 | i << 30,
                       (sw - 1) | dx << 12, 0, 0, 0, (py * dy) << 12 & 0xffffffff,
                       px | py << 12 | min(sgx, 7) << 24 | min(sgy, 7) << 28, 0, 0])
    x18, x1c = round(w / 12), round(h / 9)
    sx, sy = (1 << 18) // x18, (1 << 18) // x1c
    regs.write(0x6e0, [(w - 1) | 319 << 16, phase(w / 320), 0, 0, w - 1,
                       (h - 1) | 239 << 16, phase(h / 240), 0, 0, h - 1])
    regs.write(0x710, [sx | sx << 16, sy | sy << 16, x18, x1c | x1c << 16])
    bew, beh = (w // 32) & ~1, (h // 24) & ~1
    regs.write(0x9bc, [((w - 32 * bew) // 2 & ~1) | ((h - 24 * beh) // 2 & ~1) << 16,
                       31 | 23 << 16, (bew - 1) | (beh - 1) << 16])
    bfw, bfh = (w // 15) & ~1, (h * 4 // 45) & ~1
    bfo = ((w // 2 - 3 * bfw // 2) & ~1) | ((h // 2 - 3 * bfh // 2) & ~1) << 16
    one = phase(1.0)
    regs.write(0x9e8, [bfo, 2 | 2 << 16, (bfw - 1) | (bfh - 1) << 16])
    regs.write(0xa18, [(w - 1) | (w - 1) << 16, one, 0, 0, w - 1,
                       (h - 1) | (h - 1) << 16, one, 0, 0, h - 1,
                       bfo, (bfw - 1) | (bfh - 1) << 16])
    bgw, bgh = (w // 64) & ~1, (h // 48) & ~1
    regs.write(0xa68, [((w - 64 * bgw) // 2 & ~1) | ((h - 48 * bgh) // 2 & ~1) << 16, 63 | 47 << 16, (bgw - 1) | (bgh - 1) << 16])
    regs.write(0xa84, [0, (w // 2 - 1) | (h // 2 - 1) << 16])
    rsh, rsw = ceildiv(h, 1024), w // 4
    regs.write(0xa8c, [0, 3 | (h // rsh - 1) << 16, (rsw - 1) | (rsh - 1) << 16])
    csw = ceildiv(w, 1280)
    regs.write(0xa98, [0, w // csw - 1, (csw - 1) | (h - 1) << 16])
    ihw, ihh = (w // 2) & ~15, (h // 2) & ~15
    regs.write(0xaa4, [0, (ihw - 1) | (ihh - 1) << 16])
    log2 = lambda n: 0 if n <= 1 else (n - 1).bit_length()
    regs.mask(0x9b8, 0xf << 9 | 0xf << 14 | 0xf << 26,
              max(0, log2(rsw) - 4) << 9 | max(0, log2(h) - 4) << 14 |
              max(0, log2(ihw * ihh) - 18) << 26)


def main():
    if len(sys.argv) not in (8, 9):
        raise SystemExit(__doc__)
    base, out, size, order, black, wb, mesh = sys.argv[1:8]
    version, recs = load(base)
    regs = Regs(recs)
    w, h = map(int, size.split("x"))
    geometry(regs, w, h)
    colour_order(regs, order)
    linearisation(regs, [int(x) for x in black.split(",")])
    tone_curve(regs)
    white_balance(regs, *[float(x) for x in wb.split(",")])
    v = [float(x) for x in open(mesh).read().split()]
    assert len(v) == 4 * 221
    crop = [float(x) for x in sys.argv[8].split(",")] if len(sys.argv) > 8 else (0, 0, 1, 1)
    shading(regs, [v[221 * c:221 * (c + 1)] for c in range(4)], crop)
    save(out, version, recs)


if __name__ == "__main__":
    main()
