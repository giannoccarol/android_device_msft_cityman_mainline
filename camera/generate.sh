#!/bin/bash
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Makes the ISP state of the two cameras from the one of the OnePlus 2's rear
# camera: generate.sh DIR, with DIR the camera folder of davigamer987's
# msm8994-mainline/android_device_oneplus_oneplus2_mainline.
set -e
cd "$(dirname "$0")"
BASE="$1/ov13860-4224x3120.bin"
BLACK=1024,1024,1024,1024
gen() { python3 -I gen-isp-records.py "$BASE" "$@"; }

# Rear, IMX230. The 16:9 mode reads the middle 3008 of 3744 lines.
WB=1.97,1.76
gen ipa/imx230-5344x3744.bin 5344x3744 RGGB $BLACK $WB imx230.mesh
gen ipa/imx230-5344x3008.bin 5344x3008 RGGB $BLACK $WB imx230.mesh 0,0.0983,1,0.8034
gen ipa/imx230-2672x1872.bin 2672x1872 RGGB $BLACK $WB imx230.mesh

# Front, VS6955. Eight pixels of every line are not picture.
WB=1.70,1.60
gen ipa/vs6955-2600x1944.bin 2600x1944 GRBG $BLACK $WB vs6955.mesh
gen ipa/vs6955-1304x972.bin 1304x972 GRBG $BLACK $WB vs6955.mesh
