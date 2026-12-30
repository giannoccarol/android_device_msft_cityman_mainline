# LineageOS 24 on the mainline kernel for the Lumia 950 XL (cityman)

Device tree of `lineage_cityman_mainline`: Android 17 on Linux 7.3. It takes the
place of the
[build with the 3.10 kernel](https://github.com/giannoccarol/android_device_msft_cityman),
which it updates without losing the data. It starts from davigamer987's OnePlus 2
tree, the same SoC (MSM8994), with the hardware of the Lumia in the place of the
OnePlus. The builds are in the
[releases](https://github.com/giannoccarol/android_device_msft_cityman_mainline/releases).

Display, touch, GPU (OpenGL ES 3.1 and Vulkan 1.3), Wi-Fi, mobile data, calls over
VoLTE, messages, audio, sensors, vibration, charging at 1.5 A from USB-C and on a Qi
pad, NFC, hardware video decoding and encoding, protected video with Widevine L3,
thermal limits, double tap to wake, the always-on display, system suspend and the
microSD card work, with SELinux enforcing. The animations are as smooth as those of the
3.10 build on the same phone, and most apps open sooner. Both cameras take pictures and
videos, tuned by the calibration of their own modules, still to be judged by daylight.
With the phone held sideways videos are turned by the display hardware and not by the
GPU. The Wi-Fi stays connected while the phone sleeps, and works as a hotspot on 2.4 and
5 GHz. The USB port transfers files, shares the network and takes accessories. The GPS
gets a fix outdoors. Settings tells how much charge the battery still holds, once the
phone has seen a charge from half or less up to the top.

The infrared camera unlocks the phone by the iris of the eyes, with
[cityman-iris](https://github.com/giannoccarol/cityman-iris): a guided registration that
shows what the camera sees, a page to try it, the lock screen, and the apps that accept a
biometric of the weak class. Banks and payments do not. From the request to the answer it
takes about a tenth of a second when the first picture is good. So far it has been tried
with the eyes of one person, indoors. Nothing checks that the eye is a living one.

The ROM runs on the RM-1116 too, which shows both of its SIM slots. Calls on the second
one had no sound until the build of 28 December 2026, and nobody with two cards has tried
the correction yet. Written but not tried with the real thing: wired and Bluetooth
headsets, wall chargers, USB devices, monitors and docks on the USB-C port, streaming
apps.

An update from the 3.10 build of the same Android keeps the data, from the recovery or
from the Updater app, and so does an update of this one. The Google apps stay if they
fit: the zip measures them before it writes anything. Going back to the 3.10 build needs
a Format Data. The remote storage of the modem (the EFS partitions) is opened read only.

[Aurora Store](prebuilts/AuroraStore/README.md) comes with the build: it installs the apps of
Google Play without a Google account and without the Google apps. The browser is
[Firefox](browser/README.md), in a partition of its own.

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
- `profiles`: the code each app uses when it starts, recorded on the phone with
  `profiles/collect.sh` and compiled with the build.
- `installer`: the zip for the recovery. It checks the phone, brings an old LK
  and TWRP up to date, and keeps the Google apps through an update.
- `vendor/cityman-iris`: the iris unlock, that is the service that runs the infrared
  camera and its light, the pages in Settings and the recognition engine.
- `browser`: the browser, downloaded from Mozilla with `browser/fetch.sh` and put in
  the zip apart from the system.
- `drm`: protobuf as it was in Android 8.1, which the Widevine library of the
  3.10 build needs, and the script that builds it.
- Keys: a build tree with its own in `vendor/lineage-priv/keys`, made as in the
  [guide of LineageOS](https://wiki.lineageos.org/signing_builds), signs the system
  with them, and the published builds do since the second one of 2026-12-26. Without
  them the public test keys of Android are used. An update from one to the other
  keeps the data. The zip itself is always signed with the test key, the only one
  that the Updater app of the earlier builds takes.

## Credits

This tree is mostly the work of others:

- **davigamer987** (`dvg987`), [msm8994-mainline](https://github.com/msm8994-mainline):
  the OnePlus 2 device tree this one is a fork of, the kernel base, and the
  changes to Mesa for the Adreno 4xx (`gles-a4xx`, with the Vulkan driver
  `fd4vk`), qcom-common, minigbm, v4l2_codec2, tinyhal and the LineageOS
  interfaces used by the build. The
  audio of this tree is also theirs: the sound drivers of the WCD9330 and the
  MSM8994, `acdbtool` and the layout of the audio routes. So is the vibration:
  the PMI8994 haptics driver and the HAL in `vibrator`. The QMI radio HAL
  (`radio`), the GNSS HAL (`gnss`), the call audio (`audio/call_audio`), the list
  of video codecs, the double tap setup and most of the SELinux rules are theirs
  as well. So are the cameras: the CAMSS drivers with the hardware image
  processor and the CPP, the libcamera pipeline and algorithms, and the tuning
  ours starts from (see [camera](camera/README.md)), and the CPU shares of the
  apps in the background.
- **phhusson** (Pierre-Hugues Husson) and **krazey** for the IMS stack
  ([PhhIms](https://github.com/krazey/ims)) that brings VoLTE.
- The **libcamera** project (Laurent Pinchart, Jacopo Mondi, Kieran Bingham and
  contributors) and its Android camera HAL.
- **AuroraOSS** (Rahul Patel, `whyorean`, and contributors) for Aurora Store, GPL-3.0-or-later,
  which comes with the build ([prebuilts/AuroraStore](prebuilts/AuroraStore/README.md)).
- **Mozilla** and the contributors of [Firefox](https://github.com/mozilla-firefox/firefox),
  MPL-2.0, which comes with the build as they publish it ([browser](browser/README.md)).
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
- The Wi-Fi HAL in `wifi/hal` is the one of the Android emulator (**AOSP**), with
  the country passed on to the kernel.
- **sonic011gamer**, **EpicLPer**, djokcho, j0sh1x and
  [Android4Lumia950](https://github.com/Android4Lumia950): the Lumia kernel
  bring-up, 3.10 and mainline, and the firmware package. EpicLPer also tried this
  ROM on an RM-1116, found that it did not declare the OpenGL ES Extension Pack,
  which some games ask for, and with the measures on that phone showed where the
  GPU stopped and which settings keep it going.
- **NXP** for the NFC service of the PN547 and the interface of its kernel driver;
  **Google** for the Pixel thermal HAL and for protobuf, in `drm` as it is in
  [AOSP](https://android.googlesource.com/platform/external/protobuf) at
  `android-8.1.0_r1` ([licence](drm/LICENSE.protobuf)).
- **Mesa** and freedreno (Rob Clark, Ilia Mirkin and contributors),
  **drm_hwcomposer** (Roman Stratiienko, Robert Foss and contributors),
  **minigbm** (ChromiumOS), **tinyhal** (Richard Fitzgerald, Cirrus Logic),
  **v4l2_codec2** (Google), **timekeep** (Sony Mobile, kept by LineageOS).
- **Qualcomm** and **linux-firmware** for the Wi-Fi, Bluetooth and GPU firmware.
- **LineageOS** and the **Android Open Source Project**.

The full list for the kernel is in its
[README](https://github.com/giannoccarol/linux/blob/lineage-24-cityman/.github/README.md).
