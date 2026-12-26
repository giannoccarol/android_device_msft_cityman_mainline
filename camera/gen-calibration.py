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

  gen-calibration.py colours CALIBRATION.dcc

The colour matrices by light, which of them each white takes and when the colours fade, as
the "lights", "whites" and "desaturation" of the Ccm algorithm.

  gen-calibration.py cpp OUT.yaml NOISE CALIBRATION.dcc NAME

Noise reduction and sharpening of the finished pictures by gain, for the post-processor
(CPP). NOISE: what was measured on pictures without a filter. From the calibration comes the
strength of the sharpening. NAME: what the camera is, for the first line of the file.
"""
import struct
import sys

import numpy as np

ROWS, COLS = 13, 17

# The noise reduction, in times the noise: how much two pixels may differ and still be
# averaged, how much of a detail is taken for noise, and the part to take away of it. The
# best of many tried in the CPP, on pictures of a known scene and on frames of the camera.
FILTER = {"luma": (10, 3, 0.8), "chroma": (12, 3, 1)}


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


def colours(dcc):
    names = {0: "D50", 3: "D65", 6: "D75", 11: "LED", 18: "CWF", 19: "TL84", 20: "A"}

    def row(values, form="%.4f"):
        return "[ " + ", ".join(form % v for v in values) + " ]"

    # The whites and, past the limits of the greys and 38 bytes, those the matrices go by
    s = section(dcc, 4)
    n = s[0]
    curve = [struct.unpack_from("<HHH", s, 1 + 6 * i) for i in range(n)]
    pos = 1 + 14 * n + 38
    limits = [[struct.unpack_from("<HH", s, pos + 4 * (i + n * k)) for i in range(n)]
              for k in range(2)]

    # Two matrices for each light, alike in this block, then from which gain or amount of
    # light, to which and by how many percent the colours fade: digital and analogue gain,
    # each for pictures and for videos, seven bytes for other cases, and lux
    s = section(dcc, 2)
    count = s[0]
    lights = s[1:1 + count]
    matrices = [struct.unpack_from("<9i", s, 1 + count + 36 * i) for i in range(count)]
    pos = 1 + 73 * count
    fades = [struct.unpack_from("<HHB", s, pos + 5 * i + (7 if i > 3 else 0)) for i in range(6)]
    pos += 37

    # The widths, in percent, then the groups of the lights and, for each white, the light
    # of the side of magenta, that of the side of green, and the weights of both
    least, most, strength, points, _ = s[pos:pos + 5]
    assert points == n
    groups = s[pos + 5:pos + 5 + count]
    pos += 5 + count
    choice = [s[pos + n * k:pos + n * (k + 1)] for k in range(4)]

    # The closer two whites are, the wider
    steps = np.hypot(*np.diff([w[:2] for w in curve], axis=0).T)
    bend = 1 - strength / 100
    far = np.minimum((steps - steps.min()) / np.ptp(steps), bend) / bend
    widths = (least + (most - least) * (1 - far)) / 100

    print("      lights:")
    for i in range(count):
        print("        - group: %d   # %s\n          ccm: %s" % (
            groups[i], names[lights[i]], row(v / 65536 for v in matrices[i])))
    print("      whites:")
    for i, (_, _, ct) in enumerate(curve):
        print("        - ct: %d\n          ratios: %s\n          lights: %s\n          width: %.2f" % (
            ct, row(v / 256 for v in (*limits[0][i], *limits[1][i])),
            row((choice[0][i], choice[2][i], choice[1][i], choice[3][i]), "%d"),
            widths[min(i, n - 2)]))
    print("      desaturation:")
    for k, kind in enumerate(("still", "video")):
        print("        %s:" % kind)
        for name, (low, high, amount), scale in (("analogue", fades[2 + k], 256),
                                                 ("digital", fades[k], 256), ("lux", fades[4 + k], 1)):
            print("          %s: %s" % (name, row((low / scale, high / scale, amount / 100), "%g")))


def gain_steps(dcc):
    """The steps of exposure time, and of analogue and digital gain, of the tables"""
    s = section(dcc, 1)
    exposures, analogue = s[6], s[7]
    pos = 8 + 2 * exposures
    again = [v / 256 for v in struct.unpack_from("<%dH" % analogue, s, pos)]
    pos += 2 * analogue + 2
    dgain = [v / 256 for v in struct.unpack_from("<%dH" % s[pos], s, pos + 1)]
    return exposures, again, dgain


def cpp(out, noise, dcc, name):
    def row(values, form):
        return "[ " + ", ".join(form % v for v in values) + " ]"

    lines = ["# SPDX-License-Identifier: CC0-1.0", "%YAML 1.1", "---",
             "# Lumia 950 XL %s: noise reduction and sharpening of the finished" % name,
             "# pictures in the CPP, made by gen-calibration.py. The gains are analogue times digital.",
             "version: 1",
             "# The noise of the pictures without a filter: standard deviations of the details, in",
             "# levels of 255, from the finest scale to the coarsest", "noise:"]
    for line in open(noise):
        if line.startswith("#"):
            continue
        gain, *values = map(float, line.split())
        assert len(values) == 12
        lines.append("  - gain: %g" % gain)
        for i, plane in enumerate(("y", "cb", "cr")):
            lines.append("    %s: %s" % (plane, row(values[4 * i:4 * i + 4], "%.2f")))
    lines += ["# How much two pixels may differ and still be averaged, and how much of a detail is",
              "# taken for noise, both in times the noise; and the part to take away of it"]
    for plane, values in FILTER.items():
        lines.append("%s:" % plane)
        lines += ["  %s: %g" % x for x in zip(("reach", "threshold", "strength"), values)]

    # The sharpening: rows of exposure time, a byte per gain, of which there is a table for the
    # analogue gain alone and one for the digital gain on top of the highest analogue one. The
    # rows up to 100 ms are the same: that is what the automatic exposure uses.
    s = section(dcc, 11)
    exposures, again, dgain = gain_steps(dcc)
    size = exposures * len(again), exposures * len(dgain)
    pos = 0
    parts = {}
    for kind, n, width, extra in (("still", size[0], len(again), 1), ("video", size[0], len(again), 3),
                                  ("still", size[1], len(dgain), 1), ("video", size[1], len(dgain), 1)):
        parts.setdefault(kind, []).append(s[pos:pos + width])
        pos += n + extra
    lines += ["# Strength of the sharpening by gain: gain and strength", "sharpness:"]
    for kind in ("still", "video"):
        points = list(zip(again, parts[kind][0]))
        points += [(again[-1] * d, v) for d, v in zip(dgain, parts[kind][1]) if d > 1]
        lines.append("  %s: [ %s ]" % (kind, ", ".join("%g, %.3f" % (g, 3 * v / 255) for g, v in points)))
    open(out, "w").write("\n".join(lines) + "\n")


if __name__ == "__main__":
    {"lsc": lsc, "whites": whites, "colours": colours, "cpp": cpp}[sys.argv[1]](*sys.argv[2:])
