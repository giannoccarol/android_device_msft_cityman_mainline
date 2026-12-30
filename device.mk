#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

DEVICE_PATH := device/msft/cityman_mainline

# Inherit options from mainline/qcom-common
TARGET_QCOM_SOC := msm8994
TARGET_SUPPORTS_32_BIT_APPS := true
TARGET_SUPPORTS_OMX_SERVICE := false
TARGET_GRAPHICS := mesa
TARGET_GRAPHICS_COMPOSER_HAL := drm_hwcomposer
TARGET_HEALTH_HAL := default-aidl
# Audio: tinyhal with a 64-bit HAL service, installed here for arm64 only (see
# Audio below), so not mainline/common's tinyhal option
TARGET_AUDIO_HAL := tinyhal-64
TARGET_AUDIO_HAL_TYPE := hidl
TARGET_AUDIO_POLICY := common-handheld-7.0
# Sensors: this device's own HAL over i2c-dev (see Sensors below)
TARGET_SENSORS_HAL := none
# Vibrator: the PMI8994 haptics, with davigamer987's HAL (see Vibrator below)
TARGET_VIBRATOR_HAL := pmi8994
TARGET_SUPPORTS_SUSPEND := true
# Video: Venus through the V4L2 Codec2 HAL, with this SoC's codec list
TARGET_MEDIA_C2_HAL := v4l2_codec2
TARGET_V4L2_CODEC2_USE_EXAMPLE_CONFIGURATION := false
# Power: libperfmgr power HAL (boosts on touch and app launch, CPU limits in low
# power and sustained performance modes)
TARGET_POWER_HAL := perfmgr-lineage
# Camera: libcamera on the hardware image processor (camera/README.md)
TARGET_CAMERA_PROVIDER_HAL := libcamera
# Keystore: the software Keymaster of the 3.10 build (see Keystore below)
TARGET_SECURITY_KEYMINT_HAL := none
# Wi-Fi: wpa_supplicant with the settings of the 3.10 build (wifi/*.conf)
TARGET_HOSTAPD_AND_WPA_SUPPLICANT_FORM := apex-mainline_common
$(call soong_config_set_string_list,mainline_common_apex_wpa_supplicant,include_prebuilts,\
    wpa_supplicant.conf.prebuilt \
    cityman_wpa_supplicant_overlay.conf \
    cityman_p2p_supplicant_overlay.conf)
# No keyboard drawn on the framebuffer: it is there for the first starts of a port
TARGET_ENABLE_FBKEYBOARD := false
include device/mainline/qcom-common/optional/options.mk

# Inherit from mainline/qcom-common
$(call inherit-product, device/mainline/qcom-common/mainline_qcom-common.mk)

# Camera
PRODUCT_PACKAGES += \
    camss_ipa_proxy \
    ipa_camss

PRODUCT_COPY_FILES += \
    $(foreach f,$(notdir $(wildcard $(DEVICE_PATH)/camera/ipa/*)),\
        $(DEVICE_PATH)/camera/ipa/$(f):$(TARGET_COPY_OUT_VENDOR)/etc/libcamera/ipa/camss/$(f)) \
    $(DEVICE_PATH)/camera/cityman-camera-features.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/cityman-camera-features.xml \
    frameworks/native/data/etc/android.hardware.camera.flash-autofocus.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.flash-autofocus.xml \
    vendor/msft/cityman/proprietary/vendor/firmware/cpp_firmware_v1_8_0.fw:$(TARGET_COPY_OUT_VENDOR)/firmware/qcom/msm8994/cpp_firmware_v1_8_0.fw

# Preview buffers take the packed layout the camera writes, so the frames are
# not copied
PRODUCT_VENDOR_PROPERTIES += \
    vendor.minigbm.packed_camera_scanout=true

# AAPT
PRODUCT_AAPT_CONFIG := normal
PRODUCT_AAPT_PREF_CONFIG := 560dpi

# Audio: the ADSP firmware and the calibration databases are the ones of the
# 3.10 build
PRODUCT_PACKAGES += \
    acdb.rc \
    acdbtool \
    android.hardware.audio.service \
    android.hardware.audio.effect@7.0-impl:64 \
    android.hardware.audio@7.1-impl:64 \
    audio.primary.tinyhal:64 \
    manifest_mainline_common_audio-hal_tinyhal.xml

$(call soong_config_set,android_hardware_audio,run_64bit,true)

PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.audio.primary=tinyhal

PRODUCT_SOONG_NAMESPACES += \
    external/tinyhal

PRODUCT_COPY_FILES += \
    frameworks/av/media/libeffects/data/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml \
    $(DEVICE_PATH)/audio/audio.cityman_mainline.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio.cityman_mainline.xml \
    frameworks/native/data/etc/android.hardware.audio.low_latency.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.audio.low_latency.xml \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.mdt:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.mdt \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b00:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b00 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b01:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b01 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b02:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b02 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b03:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b03 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b04:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b04 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b06:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b06 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b08:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b08 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b09:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b09 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b10:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b10 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b11:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b11 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b12:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b12 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b14:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b14 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b16:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b16 \
    vendor/msft/cityman/proprietary/vendor/firmware/adsp.b17:$(TARGET_COPY_OUT_VENDOR)/firmware/adsp.b17 \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_Bluetooth_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_Bluetooth_cal.acdb \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_General_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_General_cal.acdb \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_Global_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_Global_cal.acdb \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_Handset_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_Handset_cal.acdb \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_Hdmi_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_Hdmi_cal.acdb \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_Headset_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_Headset_cal.acdb \
    vendor/msft/cityman/proprietary/vendor/etc/acdbdata/cityman/Cityman_Speaker_cal.acdb:$(TARGET_COPY_OUT_VENDOR)/etc/acdbdata/cityman/Cityman_Speaker_cal.acdb

# Apps of the 3.10 build: performance profiles and camera button (CitymanParts),
# and the Arco camera app (prebuilt release, updatable from GitHub)
PRODUCT_PACKAGES += \
    Arco \
    CitymanKeyHandler \
    CitymanParts

# Aurora Store: apps from Google Play without a Google account
PRODUCT_PACKAGES += \
    AuroraStore

# Bluetooth: low energy accessories
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml

# Boot animation
TARGET_SCREEN_HEIGHT := 2560
TARGET_SCREEN_WIDTH := 1440
TARGET_BOOTANIMATION_HALF_RES := true

# Charging control (lineage_health): charge_behaviour on the charger;
# inhibit-charge keeps the phone running from USB with the battery idle
PRODUCT_PACKAGES += \
    vendor.lineage.health-service.default

$(call soong_config_set,lineage_health,charging_control_charging_path,/sys/class/power_supply/qcom-smbchg-usb/charge_behaviour)
$(call soong_config_set,lineage_health,charging_control_charging_enabled,auto)
$(call soong_config_set,lineage_health,charging_control_charging_disabled,inhibit-charge)
$(call soong_config_set_bool,lineage_health,charging_control_supports_bypass,true)
$(call soong_config_set_bool,lineage_health,charging_control_supports_toggle,true)
$(call soong_config_set_bool,lineage_health,charging_control_supports_deadline,false)
$(call soong_config_set_bool,lineage_health,charging_control_supports_limit,false)

# Control groups: no memory controller. The kernel starts without the accounting
# of the memory of each app (lumia-octagon.bconf), as the 3.10 kernel, which
# never had it: a quarter of the cost of a page fault
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/cgroups.json:$(TARGET_COPY_OUT_VENDOR)/etc/cgroups.json

# The power HAL asks for the scheduler profiles of the Pixels on every hint
# session. This kernel has nothing behind them: empty, so they are not errors
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/task_profiles.json:$(TARGET_COPY_OUT_VENDOR)/etc/task_profiles.json

# The code of the apps that runs when they start and scroll, recorded on the
# phone (profiles/collect.sh), is compiled with the build. Without it they are
# interpreted until the first night of charging
PRODUCT_DEX_PREOPT_PROFILE_DIR := $(DEVICE_PATH)/profiles

# Dalvik heap
$(call inherit-product, frameworks/native/build/phone-xhdpi-2048-dalvik-heap.mk)
# The values of properties/vendor.prop, from the 3.10 ROM. Without this the init
# library writes its own over them (512 KB free after a collection, not 2 MB)
$(call soong_config_set_bool,mainline_common_libinit,set_dalvik_heap,false)

# Ethernet, with an adapter on the USB port
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.ethernet.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.ethernet.xml

# Firmware (prebuilt/firmware: linux-firmware, not kept in git). ath10k is built
# in and asks for its files before /vendor is mounted, so they go in the
# ramdisk, and so does Venus; board.bin is the calibration of the Lumia's module.
# It asks again, from /vendor, once cityman_addresses has given it its address.
# Venus asks again when its firmware has stopped and has to be started anew.
# Bluetooth asks when the HAL opens the controller, and once at boot: with the
# files in the ramdisk the driver sees that the address is a placeholder.
PRODUCT_COPY_FILES += \
    $(foreach d,$(TARGET_COPY_OUT_RAMDISK)/lib/firmware $(TARGET_COPY_OUT_VENDOR)/firmware,\
        $(DEVICE_PATH)/prebuilt/firmware/ath10k/QCA6174/hw3.0/firmware-6.bin:$(d)/ath10k/QCA6174/hw3.0/firmware-6.bin \
        vendor/msft/cityman/proprietary/vendor/firmware/bdwlan30.bin:$(d)/ath10k/QCA6174/hw3.0/board.bin \
        vendor/msft/cityman/proprietary/vendor/firmware/venus.mbn:$(d)/venus.mbn) \
    external/wireless-regdb/regulatory.db:$(TARGET_COPY_OUT_RAMDISK)/lib/firmware/regulatory.db \
    external/wireless-regdb/regulatory.db.p7s:$(TARGET_COPY_OUT_RAMDISK)/lib/firmware/regulatory.db.p7s \
    $(foreach f,nvm_00440302.bin rampatch_00440302.bin,\
        $(DEVICE_PATH)/prebuilt/firmware/qca/$(f):$(TARGET_COPY_OUT_RAMDISK)/lib/firmware/qca/$(f) \
        $(DEVICE_PATH)/prebuilt/firmware/qca/$(f):$(TARGET_COPY_OUT_VENDOR)/firmware/qca/$(f))

# Wi-Fi and Bluetooth addresses of this phone
PRODUCT_PACKAGES += \
    cityman_addresses

# NFC: NXP's own service for the PN547, with the settings of the 3.10 build. No
# firmware library is installed, so the service never writes the chip.
PRODUCT_PACKAGES += \
    android.hardware.nfc@1.2-service \
    Tag

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/nfc/libnfc-nci.conf:$(TARGET_COPY_OUT_VENDOR)/etc/libnfc-nci.conf \
    $(DEVICE_PATH)/nfc/libnfc-nxp.conf:$(TARGET_COPY_OUT_VENDOR)/etc/libnfc-nxp.conf \
    frameworks/native/data/etc/android.hardware.nfc.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.xml \
    frameworks/native/data/etc/android.hardware.nfc.hce.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.hce.xml \
    frameworks/native/data/etc/android.hardware.nfc.hcef.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.hcef.xml \
    frameworks/native/data/etc/com.nxp.mifare.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/com.nxp.mifare.xml

# Iris unlock: the infrared camera and its light, as a face sensor for Android
$(call inherit-product, vendor/cityman-iris/iris.mk)

# Overlays
DEVICE_PACKAGE_OVERLAYS += \
    $(DEVICE_PATH)/overlays/overlay

PRODUCT_PACKAGES += \
    CitymanWifiOverlay

# Wi-Fi, with Wi-Fi Direct and Passpoint
PRODUCT_PACKAGES += \
    android.hardware.wifi-service
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/cityman_wifi_flags.rc:$(TARGET_COPY_OUT_SYSTEM_EXT)/etc/init/cityman_wifi_flags.rc \
    frameworks/native/data/etc/android.hardware.wifi.direct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.direct.xml \
    frameworks/native/data/etc/android.hardware.wifi.passpoint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.passpoint.xml

# IRQ balancing: device interrupts spread over the Cortex-A53 cores
PRODUCT_PACKAGES += \
    rebalance_interrupts-vendor
PRODUCT_SOONG_NAMESPACES += \
    hardware/google/pixel
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/rebalance_interrupts-vendor.cityman.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/rebalance_interrupts-vendor.cityman.rc

# GNSS: the modem's GNSS engine through QMI LOC
PRODUCT_PACKAGES += \
    android.hardware.gnss-service.qmi \
    gps_debug.conf.cityman

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.location.gps.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.location.gps.xml

# Graphics: OpenGL ES 3.1 and Vulkan 1.3 (see BoardConfig.mk).
# Some games refuse to start without the Extension Pack even if they then use
# Vulkan. Mesa has only a part of it on the A430: geometry and tessellation
# shaders, sample shading and advanced blending are missing.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.opengles.aep.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.opengles.aep.xml \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml

PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.vulkan=freedreno \
    ro.opengles.version=196609

# HIDL
PRODUCT_PACKAGES += \
    vndservicemanager

# Init
PRODUCT_PACKAGES += \
    fstab.cityman_mainline \
    fstab.cityman_mainline.ramdisk \
    init.cityman_mainline.rc \
    ueventd.cityman_mainline.rc \
    zram.rc

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/cityman_cache.rc:$(TARGET_COPY_OUT_SYSTEM_EXT)/etc/init/cityman_cache.rc

# Kernel: built apart (kernels/k6/build.sh, VARIANT=android), DTB appended
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false

# The modules of the system are compressed, as in the 3.10 build: it makes the
# first start of every update 45 seconds longer, but without those 240 MB the
# Google apps of a 3.10 build may not fit

# apexd mounts the modules after /data. The other way leaves a mark in /metadata
# which outlives this ROM, and a build with compressed modules never starts from
# there
PRODUCT_SYSTEM_PROPERTIES += \
    apexd.config.use_fiemap=false

# Keystore: the software Keymaster of the 3.10 build. After an update from that
# build its keys can still be used, first of all the one behind the PIN
PRODUCT_PACKAGES += \
    android.hardware.keymaster@3.0-impl \
    android.hardware.keymaster@3.0-service

# Protected video: the Widevine library of the 3.10 build (L3, in software),
# behind the service that library was made for, with the two libraries it needs
# (drm/). The service is a 32-bit one. ClearKey comes from its own APEX
PRODUCT_PACKAGES += \
    android.hardware.drm@1.0-impl \
    android.hardware.drm@1.0-service \
    libcrypto_shim.vendor \
    libprotobuf-cpp-lite-cityman-drm

PRODUCT_COPY_FILES += \
    vendor/msft/cityman/proprietary/vendor/lib/mediadrm/libwvdrmengine.so:$(TARGET_COPY_OUT_VENDOR)/lib/mediadrm/libwvdrmengine.so

# Modem: the firmware of the 3.10 build and the remote EFS storage, read only
# (mainline/qcom-common installs none for msm8994)
PRODUCT_PACKAGES += \
    qrtr-cfg \
    rmtfs \
    rmtfs.rc

PRODUCT_COPY_FILES += \
    vendor/msft/cityman/proprietary/system/etc/firmware/mba.b00:$(TARGET_COPY_OUT_VENDOR)/firmware/mba.b00 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b00:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b00 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b01:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b01 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b03:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b03 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b04:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b04 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b05:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b05 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b06:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b06 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b07:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b07 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b08:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b08 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b09:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b09 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b10:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b10 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b11:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b11 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b12:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b12 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b13:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b13 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b14:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b14 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b18:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b18 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b19:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b19 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b20:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b20 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.b22:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.b22 \
    vendor/msft/cityman/proprietary/system/etc/firmware/modem.mdt:$(TARGET_COPY_OUT_VENDOR)/firmware/modem.mdt

# Power: the performance profiles, linked into the power HAL
$(call soong_config_set,power_libperfmgr,mode_extension_lib,//$(DEVICE_PATH)/power:libperfmgr-ext-cityman)

# Page size: the kernel uses 4 KB pages. Same values as device/msft/cityman, see
# TARGET_CPU_VARIANT
PRODUCT_MAX_PAGE_SIZE_SUPPORTED := 4096
PRODUCT_NO_BIONIC_PAGE_SIZE_MACRO := false

# Permissions
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml

# Scoped Storage
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# Screen density: 1440x2560 at 5.7"
PRODUCT_VENDOR_PROPERTIES += \
    ro.sf.lcd_density=564

# Sensors: the HAL of the 3.10 build, with its thresholds and calibration, behind
# the AIDL multihal
PRODUCT_PACKAGES += \
    android.hardware.sensors-service.multihal \
    android.hardware.sensors@2.0-subhal-impl-1.0 \
    sensors.cityman_mainline

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/sensors/hals.conf:$(TARGET_COPY_OUT_VENDOR)/etc/sensors/hals.conf \
    frameworks/native/data/etc/android.hardware.sensor.accelerometer.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.accelerometer.xml \
    frameworks/native/data/etc/android.hardware.sensor.ambient_temperature.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.ambient_temperature.xml \
    frameworks/native/data/etc/android.hardware.sensor.barometer.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.barometer.xml \
    frameworks/native/data/etc/android.hardware.sensor.compass.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.compass.xml \
    frameworks/native/data/etc/android.hardware.sensor.gyroscope.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.gyroscope.xml \
    frameworks/native/data/etc/android.hardware.sensor.light.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.light.xml \
    frameworks/native/data/etc/android.hardware.sensor.proximity.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.proximity.xml

# Shipping API level: the last one with a HIDL audio HAL, see vintf/manifest.xml
PRODUCT_SHIPPING_API_LEVEL := 33

# Telephony: the QMI radio HAL, and the call audio on the ADSP
PRODUCT_PACKAGES += \
    android.hardware.radio-service.qmi \
    call_audio.conf \
    cityman_call_audio

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.gsm.xml \
    frameworks/native/data/etc/android.hardware.telephony.ims.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.ims.xml \
    frameworks/native/data/etc/android.software.sip.voip.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.sip.voip.xml

# VoLTE: phh's IMS stack (krazey's fork), as on the 3.10 build
PRODUCT_PACKAGES += \
    PhhIms

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/radio/privapp-permissions-me.phh.ims.xml:$(TARGET_COPY_OUT_SYSTEM)/etc/permissions/privapp-permissions-me.phh.ims.xml

# Dynamic partitions inside the system partition (no A/B); super.img is
# written over the system partition, the 3.10 ROM's vendor stays untouched
PRODUCT_USE_DYNAMIC_PARTITIONS := true
PRODUCT_BUILD_SUPER_PARTITION := true

# Soong namespaces
PRODUCT_SOONG_NAMESPACES += \
    $(DEVICE_PATH)

# Thermal: the Pixel thermal HAL only reports, with the thresholds of the 3.10
# build, and lets Android shut down; the limits are in the kernel's device tree
PRODUCT_PACKAGES += \
    android.hardware.thermal-service.pixel
PRODUCT_SOONG_NAMESPACES += \
    hardware/google/pixel/pixelstats \
    hardware/google/pixel/thermal

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/thermal/thermal_info_config.json:$(TARGET_COPY_OUT_VENDOR)/etc/thermal_info_config.json

# USB accessory mode (Android Auto over the cable)
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml

# Vibrator
PRODUCT_PACKAGES += \
    android.hardware.vibrator-service.pmi8994

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/vibrator/excluded-input-devices.xml:$(TARGET_COPY_OUT_VENDOR)/etc/excluded-input-devices.xml \
    $(DEVICE_PATH)/vibrator/haptic_feedback_customization.xml:$(TARGET_COPY_OUT_VENDOR)/etc/haptic_feedback_customization.xml

# Video
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/media/media_codecs_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml \
    $(DEVICE_PATH)/media/media_profiles_cityman.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_cityman.xml

# Camcorder profiles, under their own name: the common ones stop at 720p
PRODUCT_VENDOR_PROPERTIES += \
    ro.media.xml_variant.profiles=_cityman

PRODUCT_VENDOR_PROPERTIES += \
    debug.stagefright.c2-poolmask=0xf50000 \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=4 \
    ro.vendor.v4l2_codec2.encode_concurrent_instances=4 \
    ro.vendor.v4l2_codec2.decoder.merge_csd=true \
    ro.vendor.v4l2_codec2.decoder.supported.h264=true \
    ro.vendor.v4l2_codec2.decoder.supported.hevc=true \
    ro.vendor.v4l2_codec2.decoder.supported.vp8=true \
    ro.vendor.v4l2_codec2.encoder.supported.h264=true
