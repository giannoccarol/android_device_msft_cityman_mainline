# LineageOS 24 on the mainline kernel for the Lumia 950 XL (cityman)

Device tree of `lineage_cityman_mainline`: Android 17 on a mainline-based
kernel, separate from the
[3.10 release](https://github.com/giannoccarol/android_device_msft_cityman). It
starts from davigamer987's OnePlus 2 tree, the same SoC (MSM8994), cut down to
what a first boot needs.

Work in progress: Android boots to the home screen with display, touch, GPU,
Wi-Fi, CPU scaling, audio, sensors, vibration, charging at 1.5 A from USB-C, NFC,
hardware video decoding and encoding, thermal limits, double tap to wake, the
always-on display, system suspend and the microSD card. Both cameras take
pictures and videos, with colours still to be judged in good light. The Wi-Fi
stays connected while the phone sleeps, and works as a hotspot. The modem
starts and the GPS gets a fix outdoors; calls, data and messages have not been
tried yet, and neither has Bluetooth past turning it on. USB host is in, not
tried with a device. No video out. There is nothing to install here.

The remote storage of the modem (the EFS partitions) is opened read only.

## How it is built

- Kernel: [giannoccarol/linux](https://github.com/giannoccarol/linux/tree/lineage-24-cityman),
  branch `lineage-24-cityman`, built apart and copied to
  `prebuilt/Image.gz-dtb` with its device tree appended.
- `prebuilt/firmware`: `ath10k/QCA6174/hw3.0/firmware-6.bin` and
  `qca/{nvm,rampatch}_00440302.bin` from
  [linux-firmware](https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git).
  Neither is kept in this repository.
- `vendor/msft/cityman` for the calibration of the Wi-Fi module, the ADSP
  firmware and the audio calibration databases.
- `system` and `vendor` are logical partitions in a `super` written over the
  `system` partition. The partition table does not change.

## Credits

This tree is mostly the work of others:

- **davigamer987** (`dvg987`), [msm8994-mainline](https://github.com/msm8994-mainline):
  the OnePlus 2 device tree this one is a fork of, the kernel base, and the
  changes to Mesa for the Adreno 4xx (`gles-a4xx`), qcom-common, minigbm,
  v4l2_codec2, tinyhal and the LineageOS interfaces used by the build. The
  audio of this tree is also theirs: the sound drivers of the WCD9330 and the
  MSM8994, `acdbtool` and the layout of the audio routes. So is the vibration:
  the PMI8994 haptics driver and the HAL in `vibrator`. The QMI radio HAL
  (`radio`), the GNSS HAL (`gnss`), the call audio (`audio/call_audio`), the list
  of video codecs, the double tap setup and most of the SELinux rules are theirs
  as well. So are the cameras: the CAMSS drivers with the hardware image
  processor and the CPP, the libcamera pipeline and algorithms, and the tuning
  ours starts from (see [camera](camera/README.md)).
- The **libcamera** project (Laurent Pinchart, Jacopo Mondi, Kieran Bingham and
  contributors) and its Android camera HAL.
- **hraj9258** for the IMX230 register tables and the lens protocol of the
  3.10 work, which the mainline sensor and lens drivers start from.
- **Yumi Yukimura** (me-cafebabe) for the Android builds of `glib`, `libqmi` and
  `libqrtr-glib`; the **libqmi** authors (Aleksander Morgado and contributors);
  **Bjorn Andersson** and Linaro for `rmtfs` and QRTR; **AOSP** for libminradio.
- **LineageOS Mainline**: Yumi Yukimura (0xCAFEBABE), Aaron Kling, Sebastiano
  Barezzi, Azkali Manad, Oliver Scott and the other authors of
  [common](https://github.com/LineageOS/android_device_mainline_common),
  [qcom-common](https://github.com/LineageOS/android_device_mainline_qcom-common),
  the mainline HALs and the kernel configs.
- **sonic011gamer**, **EpicLPer**, djokcho, j0sh1x and
  [Android4Lumia950](https://github.com/Android4Lumia950): the Lumia kernel
  bring-up, 3.10 and mainline, and the firmware package.
- **NXP** for the NFC service of the PN547 and the interface of its kernel driver;
  **Google** for the Pixel thermal HAL.
- **Mesa** and freedreno (Rob Clark, Ilia Mirkin and contributors),
  **drm_hwcomposer** (Roman Stratiienko, Robert Foss and contributors),
  **minigbm** (ChromiumOS), **tinyhal** (Richard Fitzgerald, Cirrus Logic),
  **v4l2_codec2** (Google).
- **Qualcomm** and **linux-firmware** for the Wi-Fi, Bluetooth and GPU firmware.
- **LineageOS** and the **Android Open Source Project**.

The full list for the kernel is in its
[README](https://github.com/giannoccarol/linux/blob/lineage-24-cityman/.github/README.md).
