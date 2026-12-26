#!/bin/bash
#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#
# Makes the ISP state of the two cameras from the one of the OnePlus 2's rear
# camera, and the lens shading tables from the calibration of the modules:
# generate.sh DIR DCC, with DIR the camera folder of davigamer987's
# msm8994-mainline/android_device_oneplus_oneplus2_mainline and DCC the
# camera-dcc folder of android_vendor_msft_cityman.
set -e
cd "$(dirname "$0")"
BASE="$1/ov13860-4224x3120.bin"
gen() { python3 -I gen-isp-records.py "$BASE" "$@"; }

# Black of R, Gb, Gr and B at 14 bits, measured on frames of 0.1 ms

# Rear, IMX230: at the highest gain of the sensor, where it shows the most. The 16:9 mode
# reads the middle 3008 of 3744 lines.
BLACK=1031,1031,1023,1029
WB=1.97,1.76
gen ipa/imx230-5344x3744.bin 5344x3744 RGGB $BLACK $WB imx230.mesh
gen ipa/imx230-5344x3008.bin 5344x3008 RGGB $BLACK $WB imx230.mesh 0,0.0983,1,0.8034
gen ipa/imx230-2672x1872.bin 2672x1872 RGGB $BLACK $WB imx230.mesh

# Front, VS6955. It never goes below 64 of 1023, so the mean of a dark frame is higher than
# its black. Eight pixels of every line are not picture.
BLACK=1024,1024,1024,1024
WB=1.70,1.60
gen ipa/vs6955-2600x1944.bin 2600x1944 GRBG $BLACK $WB vs6955.mesh
gen ipa/vs6955-1304x972.bin 1304x972 GRBG $BLACK $WB vs6955.mesh

# Lens shading: colour temperature = illuminant of the calibration file, and for
# the rear camera the light of the factory's measurement. 18 and 19 are lamps
# with a narrow spectrum, 0, 3 and 6 daylight from warm to cold.
lsc() { python3 -I gen-calibration.py lsc "$@"; }
lsc ipa/imx230.lsc "$2/0AEACA05.dcc" imx230.falloff 0.75 \
	2300=18 3000=18 4100=19 5000=0:1 6500=3:1 7500=6:1
lsc ipa/vs6955.lsc "$2/0A214000.dcc" vs6955.mesh 0.85 \
	2300=18 3000=18 4100=19 5000=0 6500=3 7500=6

# Noise reduction and sharpening of the finished pictures
cpp() { python3 -I gen-calibration.py cpp "$@"; }
cpp ipa/imx230-cpp.yaml imx230.noise "$2/0AEACA05.dcc" "rear camera (IMX230)"
cpp ipa/vs6955-cpp.yaml vs6955.noise "$2/0A214000.dcc" "front camera (VS6955)"
