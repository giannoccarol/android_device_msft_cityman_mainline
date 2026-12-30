# Cameras

libcamera with the hardware image processor of the MSM8994 (CAMSS, VFE 4.6), as made by davigamer987 for the
OnePlus 2 (https://github.com/msm8994-mainline). The Lumia parts are the two sensors, the lens and what is here.

| File | What it is | Source |
| --- | --- | --- |
| `ipa/imx230.yaml`, `ipa/vs6955.yaml` | exposure, white balance, colours, tones and focus | from the calibration of the camera modules: colour matrices and which of them each white takes, colours of white, limits of the greys, how bright a scene is to be, the tables of the tone curves; layout and the other values from davigamer987 |
| `ipa/imx230-*x*.bin`, `ipa/vs6955-*x*.bin` | state of the image processor for each sensor mode | made by `generate.sh` from `ov13860-4224x3120.bin` of davigamer987, with the black level, lens shading, colour order and size of our sensors, the tone curve of the calibration, and the noise filters of the raw picture off |
| `ipa/imx230-cpp.yaml`, `ipa/vs6955-cpp.yaml` | noise reduction and sharpening of the finished pictures, in the post-processor (CPP) | made by `generate.sh`: the noise from the two `.noise` files, the strength of the sharpening from the calibration |
| `imx230.noise`, `vs6955.noise` | noise of the two cameras by gain, on four scales of the picture | measured on the phone, on pairs of pictures without a filter |
| `ipa/imx230.lsc`, `ipa/vs6955.lsc` | lens shading for each colour temperature | made by `generate.sh` from the falloff of the camera and the calibration of its module (`camera-dcc/` in `android_vendor_msft_cityman`), whose tables are the gains to have on top of that falloff under each light. The one of the rear camera is still made the way before, when they were taken for responses: `imx230-new.lsc` waits for a comparison with pictures |
| `camera_hal.yaml` | what the Android side can't learn from the driver: orientation, lens, flash, and the colours and black level that raw converters need | matrices made by `gen-colours.py` from the two tuning files |
| `imx230.falloff` | falloff of the rear module, measured at the factory | read from the memory of one module |
| `vs6955.falloff` | falloff of the front camera by daylight | the green from `vs6955.mesh`, the colours measured on the phone, on pictures of a white ceiling: this module has nothing from the factory in its memory |
| `imx230.mesh`, `vs6955.mesh` | lens shading gains the image processor starts from, 13 rows of 17 for R, Gr, Gb, B | tuning files of the 3.10 build |

`gen-calibration.py` reads the calibration files: the shading tables, the colours of white that the white balance goes
by and the colour matrices by light (the `whites` and `lights` lists of the two tuning files), the sharpening.

## How a picture is made

- **Exposure**: for the bright parts of the scene, with the mean between limits, so that a window or a lamp keeps its
  detail. The exposure grows to 1/25 s, then the gain of the sensor to 4, the exposure to 1/20 s and the gain to 8
  (1/33 and 1/25 s with the front camera); videos stay at their rate.
- **Colours**: a mix of the matrices the module was measured with, by where the white is among those of the calibration.
  They fade when there is so little light that most of them would be noise.
- **Tones**: light to the power 0.45. Pictures and their preview have a curve for the scene on top, which opens the
  shadows and stretches what there is; videos don't, and neither do exposures by hand.
- **Noise and sharpness**: the post-processor averages the neighbours of a pixel which don't differ by more than 10
  times the noise (12 for the colours) on four scales, and takes 80 % away of the details below 3 times the noise (all
  of them for the colours). The sharpening comes after. The numbers were chosen on pictures of a known scene and on
  frames of the two cameras, passed through the filter of the phone with many settings.
