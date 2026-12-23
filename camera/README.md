# Cameras

libcamera with the hardware image processor of the MSM8994 (CAMSS, VFE 4.6), as made by davigamer987 for the
OnePlus 2 (https://github.com/msm8994-mainline). The Lumia parts are the two sensors, the lens and what is here.

| File | What it is | Source |
| --- | --- | --- |
| `ipa/imx230.yaml`, `ipa/vs6955.yaml` | exposure, white balance, colours and focus | colour matrices, colours of white and limits of the greys from the calibration of the camera modules; layout and the other values from davigamer987 |
| `ipa/imx230-*.bin`, `ipa/vs6955-*.bin` | state of the image processor for each sensor mode | made by `generate.sh` from `ov13860-4224x3120.bin` of davigamer987, with the black level, lens shading, colour order and size of our sensors, and a tone curve that keeps the shadows |
| `ipa/ov13860-*.bin` | noise reduction for each gain | davigamer987, unchanged |
| `ipa/imx230.lsc`, `ipa/vs6955.lsc` | lens shading for each colour temperature | made by `generate.sh` from the calibration of the camera modules (`camera-dcc/` in `android_vendor_msft_cityman`) |
| `camera_hal.yaml` | what the Android side can't learn from the driver: orientation, lens, flash, and the colours and black level that raw converters need | matrices made by `gen-colours.py` from the two tuning files |
| `imx230.falloff` | falloff of the rear module, measured at the factory | read from the memory of one module |
| `imx230.mesh`, `vs6955.mesh` | lens shading gains the image processor starts from, 13 rows of 17 for R, Gr, Gb, B; the green ones of the front camera are also the falloff `vs6955.lsc` starts from | tuning files of the 3.10 build |

`gen-calibration.py` reads the calibration files: the shading tables, and the colours of white that the white balance
goes by (the `whites` lists of the two tuning files).
