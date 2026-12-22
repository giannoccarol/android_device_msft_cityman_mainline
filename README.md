# LineageOS 24 on the mainline kernel for the Lumia 950 XL (cityman)

Device tree of `lineage_cityman_mainline`: Android 17 on a mainline-based
kernel, separate from the
[3.10 release](https://github.com/giannoccarol/android_device_msft_cityman). It
starts from davigamer987's OnePlus 2 tree, the same SoC (MSM8994), cut down to
what a first boot needs.

Work in progress: Android boots to the home screen with display, touch, GPU,
Wi-Fi, CPU scaling, audio and charging at 1.5 A from USB-C. Bluetooth turns on
but has not been used yet. Vibration, sensors and automatic brightness are in
the tree and have not been tried on a phone. No cameras or suspend. There is
nothing to install here.

**This branch adds the modem** (calls, data, messages, GPS). It builds and has
never been started: do not flash it. It needs the kernel branch `wip-modem` and
the options of the modem in the kernel configuration. The remote storage of the
modem is opened read only.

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
  (`radio`), the GNSS HAL (`gnss`) and the call audio (`audio/call_audio`) of
  this branch are theirs as well.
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
- **Mesa** and freedreno (Rob Clark, Ilia Mirkin and contributors),
  **drm_hwcomposer** (Roman Stratiienko, Robert Foss and contributors),
  **minigbm** (ChromiumOS), **tinyhal** (Richard Fitzgerald, Cirrus Logic),
  **v4l2_codec2** (Google).
- **Qualcomm** and **linux-firmware** for the Wi-Fi, Bluetooth and GPU firmware.
- **LineageOS** and the **Android Open Source Project**.

The full list for the kernel is in its
[README](https://github.com/giannoccarol/linux/blob/lineage-24-cityman/.github/README.md).
