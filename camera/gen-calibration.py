#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""Tuning data from the calibration file of a camera module (camera-dcc/ in
android_vendor_msft_cityman).

  gen-calibration.py lsc OUT.lsc CALIBRATION.dcc BASE STRENGTH CT=ID[:TABLE] ...

Lens shading tables for the Lsc algorithm of libcamera's camss IPA. The file has a table
of R, Gr, Gb and B responses over the picture for each illuminant, 200 being 1.0. BASE is
what they are relative to, as text: either tables of 9 rows of 11 R,G,B responses (the
falloff the factory measured, kept in the memory of the module), of which TABLE picks one,
or a mesh of 13 rows of 17 gains of which the green ones are the falloff of the luminance.
STRENGTH: the share of the luminance falloff to correct; the colour always is in full.

  gen-calibration.py whites CALIBRATION.dcc

The colour of white by colour temperature, and the limits of what may be a grey, as the
"whites" list of the Awb algorithm: the R/G and B/G ratios of the sensor.
"""
import struct
import sys

import numpy as np

ROWS, COLS = 13, 17


def section(path, number, block=6):
    """One section of one block of the calibration file"""
    d = open(path, "rb").read()
    sizes = [struct.unpack_from(">HI", d, 0x38 + 6 * i) for i in range(d[0x34])]
    pos = 0x38 + 6 * len(sizes)
    for ident, size in sizes:
        if ident == block:
            break
        pos += size
    else:
        raise SystemExit("%s: no block %d" % (path, block))
    count, pos = (d[pos + 3], pos + 4) if d[pos] == 0 else (d[pos + 5], pos + 6)
    for _ in range(count):
        ident = d[pos]
        size, header = ((struct.unpack_from("<I", d, pos + 1)[0], 6) if ident == 0x10 else
                        (struct.unpack_from("<H", d, pos + 1)[0], 4))
        if ident == number:
            return d[pos + header:pos + size]
        pos += size
    raise SystemExit("%s: no section %d" % (path, number))


def resample(table, rows=ROWS, cols=COLS):
    h, w = table.shape
    y, x = np.meshgrid(np.linspace(0, h - 1, rows), np.linspace(0, w - 1, cols), indexing="ij")
    y0, x0 = np.minimum(y.astype(int), h - 2), np.minimum(x.astype(int), w - 2)
    v, u = y - y0, x - x0
    return ((table[y0, x0] * (1 - u) + table[y0, x0 + 1] * u) * (1 - v) +
            (table[y0 + 1, x0] * (1 - u) + table[y0 + 1, x0 + 1] * u) * v)


def smooth(table, order=6):
    """The tables are 8 bits and measured once: a polynomial takes the noise away"""
    h, w = table.shape
    y, x = np.meshgrid(np.linspace(-1, 1, h), np.linspace(-1, 1, w), indexing="ij")
    terms = np.stack([x**i * y**j for i in range(order + 1) for j in range(order + 1 - i)], -1)
    return terms @ np.linalg.lstsq(terms.reshape(h * w, -1), table.ravel(), rcond=None)[0]


def shading_tables(path):
    s = section(path, 3)
    w, h = struct.unpack_from("<HH", s)
    count = s[13]
    data = np.frombuffer(s, np.uint8, w * h * 4 * count, 14 + count).reshape(count, h, w, 4)
    return {ident: data[i] / 200.0 for i, ident in enumerate(s[14:14 + count])}


def load_base(path):
    v = np.array([float(x) for line in open(path) for x in line.split("#")[0].split()])
    if v.size == 4 * ROWS * COLS:
        green = 1 / v.reshape(4, ROWS, COLS)[1]
        return [np.stack([green] * 3)]
    return [np.stack([resample(smooth(t[:, :, c])) for c in range(3)])
            for t in v.reshape(-1, 9, 11, 3)]


def lsc(out, dcc, base, strength, *sets):
    tables, bases, strength = shading_tables(dcc), load_base(base), float(strength)
    data = struct.pack("<I", len(sets))
    centre = (ROWS // 2, COLS // 2)
    for spec in sets:
        ct, ident = spec.split("=")
        ident, _, which = ident.partition(":")
        t, b = tables[int(ident)], bases[int(which or 0)]
        # Responses of R, Gr, Gb and B
        r = [resample(smooth(t[:, :, c])) * b[(0, 1, 1, 2)[c]] for c in range(4)]
        r = [x / x[centre] for x in r]
        green = (r[1] + r[2]) / 2
        level = 1 + (1 / green - 1) * strength
        gains = [level * green / x for x in r]
        low = min(g.min() for g in gains)
        gains = [np.clip(np.rint(g / min(low, 1) * 1024), 0, 8191).astype("<u2") for g in gains]
        data += struct.pack("<I", int(ct)) + b"".join(g.tobytes() for g in gains)
        g = np.array(gains) / 1024.0
        print("%s K, illuminant %s: green %.2f at most, corners R/G %s B/G %s" % (
            ct, ident, g[1].max(), (g[0] / g[1])[[0, 0, -1, -1], [0, -1, 0, -1]].round(2),
            (g[3] / g[2])[[0, 0, -1, -1], [0, -1, 0, -1]].round(2)))
    open(out, "wb").write(data)


def whites(dcc):
    s = section(dcc, 4)
    n = s[0]
    curve = [struct.unpack_from("<HHH", s, 1 + 6 * i) for i in range(n)]
    pos = 1 + 6 * n
    limits = [[struct.unpack_from("<HH", s, pos + 4 * (i + n * k)) for i in range(n)]
              for k in range(2)]
    for i, (r, b, ct) in enumerate(curve):
        line = ", ".join("%.4f" % (v / 256) for v in (r, b, *limits[0][i], *limits[1][i]))
        print("        - ct: %d\n          ratios: [ %s ]" % (ct, line))


if __name__ == "__main__":
    {"lsc": lsc, "whites": whites}[sys.argv[1]](*sys.argv[2:])
