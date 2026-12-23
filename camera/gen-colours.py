#!/usr/bin/env python3
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
"""The colours of the raw frames for camera_hal.yaml, from a tuning file.

  gen-colours.py ipa/imx230.yaml

The tuning file has, by colour temperature, the gains that make white of the
sensor's grey and the matrix that takes the colours from there to linear sRGB.
Raw converters want the same thing said in two other ways: the forward matrix,
to XYZ under D50, and the colour transform, from XYZ to the sensor. For the two
lights of the matrices that are furthest apart: A and D65.
"""

import re
import sys

import numpy as np

SRGB_TO_XYZ_D50 = np.array([[0.4360747, 0.3850649, 0.1430804],
                            [0.2225045, 0.7168786, 0.0606169],
                            [0.0139322, 0.0971045, 0.7141733]])
BRADFORD = np.array([[0.8951, 0.2664, -0.1614],
                     [-0.7502, 1.7135, 0.0367],
                     [0.0389, -0.0685, 1.0296]])
D50 = np.array([0.96422, 1.0, 0.82521])
# EXIF number, CCM and gains by temperature, white point
LIGHTS = [(17, 2850, 2856, np.array([1.09850, 1.0, 0.35585])),
          (21, 6500, 6504, np.array([0.95047, 1.0, 1.08883]))]


def adaptation(source, target):
    scale = np.diag((BRADFORD @ target) / (BRADFORD @ source))
    return np.linalg.inv(BRADFORD) @ scale @ BRADFORD


def points(tuning, key):
    """The values of a list of colour temperatures"""
    found = re.findall(rf"- ct: (\d+).*\n\s+{key}: \[([^\]]*)\]", tuning)
    return {int(ct): [float(v) for v in values.split(",")] for ct, values in found}


def gains(tuning, kelvin):
    """Those of red and blue, even steps of reciprocal temperature between points"""
    known = sorted(points(tuning, "gains").items(), reverse=True)
    x = [1e6 / ct for ct, _ in known]
    return [np.exp(np.interp(1e6 / kelvin, x, [np.log(v[i]) for _, v in known])) for i in (0, 1)]


def show(name, matrix):
    rows = [", ".join(f"{v:.4f}" for v in row) for row in matrix]
    print(f"        {name}: [ {', '.join(rows)} ]")


tuning = open(sys.argv[1]).read()
print("    colours:")
for illuminant, ct, kelvin, white in LIGHTS:
    # Rows that add up to one keep the greys grey
    ccm = np.array(points(tuning, "ccm")[ct]).reshape(3, 3)
    ccm /= ccm.sum(axis=1, keepdims=True)
    r, b = gains(tuning, kelvin)
    forward = SRGB_TO_XYZ_D50 @ ccm
    transform = np.diag([1 / r, 1.0, 1 / b]) @ np.linalg.inv(forward) @ adaptation(white, D50)
    print(f"      - illuminant: {illuminant}")
    show("transform", transform)
    show("forward", forward)
