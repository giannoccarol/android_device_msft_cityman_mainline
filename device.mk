#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

DEVICE_PATH := device/oneplus/oneplus2_mainline

# Inherit options from mainline/qcom-common
TARGET_QCOM_SOC := msm8994
TARGET_INITIAL_BRINGUP := true
TARGET_GRAPHICS := mesa
# GNSS: the modem's GNSS engine through QMI LOC
PRODUCT_PACKAGES += \
    android.hardware.gnss-service.oneplus2 \
    gps_debug.conf.oneplus2

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.location.gps.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.location.gps.xml

# Sensors: the ADSP sensor core with this device's own HAL (see Sensors below)
TARGET_SENSORS_HAL := none
# The real battery: the bring-up default is the Cuttlefish fake (85%, on AC)
TARGET_HEALTH_HAL := default-aidl
TARGET_SUPPORTS_SUSPEND := true
# Audio: tinyhal with a 64-bit HAL service, installed here for arm64 only
# (the 32-bit libtinycompress does not build against this kernel's arm64
# UAPI headers), so not mainline/common's tinyhal option
TARGET_AUDIO_HAL := tinyhal-64
TARGET_AUDIO_HAL_TYPE := hidl
TARGET_AUDIO_POLICY := common-handheld-7.0
# Video: Venus through the V4L2 Codec2 HAL, with this SoC's codec list
TARGET_MEDIA_C2_HAL := v4l2_codec2
TARGET_V4L2_CODEC2_USE_EXAMPLE_CONFIGURATION := false
# Vibrator: the PMI8994 haptics, on/off only as stock
TARGET_VIBRATOR_HAL := oneplus2
# Camera: camss raw capture, libcamera's simple pipeline and software ISP
TARGET_CAMERA_PROVIDER_HAL := libcamera
# Camcorder profiles of the stock device (media/Android.bp)
TARGET_PROVIDES_MEDIA_PROFILES := true
# Security: keymaster, gatekeeper and fingerprint run as TrustZone apps
TARGET_SUPPORTS_HARDWARE_BACKED_SECURITY := true
# Display: drm_hwcomposer on atomic KMS.  The bring-up default, drmfb-composer,
# blocks SurfaceFlinger in every present until the GPU and the last flip are done
TARGET_GRAPHICS_COMPOSER_HAL := drm_hwcomposer
# Power: libperfmgr power HAL (boosts on touch and app launch, CPU limits in
# low power and sustained performance modes; stock used Qualcomm's perfd)
TARGET_POWER_HAL := perfmgr-lineage
include device/mainline/qcom-common/optional/options.mk

# Inherit from mainline/qcom-common
$(call inherit-product, device/mainline/qcom-common/mainline_qcom-common.mk)

# Camera
PRODUCT_PACKAGES += \
    android.hardware.camera.flash.oneplus2.xml \
    firmware_qcom_msm8994_cpp_firmware_v1_8_0.fw \
    firmware_rohm_bu63165-oneplus2.bin \
    camss_ipa_proxy \
    ipa_camss \
    libcamera_ipa_camss_ov13860.yaml \
    libcamera_ipa_camss_ov13860-4224x3120.bin \
    libcamera_ipa_camss_ov13860-1920x1080.bin \
    libcamera_ipa_camss_ov13860-3840x2160.bin \
    libcamera_ipa_camss_ov13860-1280x720.bin \
    libcamera_ipa_camss_ov13860-4096x2160.bin \
    libcamera_ipa_camss_ov5648.yaml \
    libcamera_ipa_camss_ov5648-2592x1944.bin \
    libcamera_ipa_camss_ov5648-1600x1200.bin \
    libcamera_ipa_camss_ov5648-1920x1080.bin \
    libcamera_ipa_camss_ov5648-1296x972.bin \
    libcamera_ipa_camss_ov5648-1280x960.bin \
    libcamera_ipa_camss_ov5648-1280x720.bin \
    libcamera_ipa_camss_ov5648-640x480.bin \
    libcamera_ipa_camss_ov13860-cpp-wnr.bin \
    libcamera_ipa_camss_ov5648-cpp-wnr.bin \
    libcamera_ipa_camss_ov13860-dn-0.bin \
    libcamera_ipa_camss_ov13860-dn-1.bin \
    libcamera_ipa_camss_ov13860-dn-2.bin \
    libcamera_ipa_camss_ov13860-dn-3.bin \
    libcamera_ipa_camss_ov13860-dn-4.bin \
    libcamera_ipa_camss_ov13860-dn-5.bin \
    libcamera_ipa_camss_ov5648-dn-0.bin \
    libcamera_ipa_camss_ov5648-dn-1.bin \
    libcamera_ipa_camss_ov5648-dn-2.bin \
    libcamera_ipa_camss_ov5648-dn-3.bin \
    libcamera_ipa_camss_ov5648-dn-4.bin \
    libcamera_ipa_camss_ov5648-dn-5.bin \
    ipa_softisp \
    libcamera_ipa_softisp_ov13860.yaml \
    libcamera_ipa_softisp_uncalibrated.yaml \
    softisp_ipa_proxy

# AAPT
PRODUCT_AAPT_CONFIG := normal
PRODUCT_AAPT_PREF_CONFIG := xxhdpi

# Audio
PRODUCT_PACKAGES += \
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
    $(DEVICE_PATH)/audio/audio.oneplus2_mainline.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio.oneplus2_mainline.xml

# The screen rotation goes to the audio HAL, for stereo speakers
PRODUCT_PRODUCT_PROPERTIES += \
    ro.audio.monitorRotation=true

# Boot animation
TARGET_SCREEN_HEIGHT := 1920
TARGET_SCREEN_WIDTH := 1080

# Dalvik heap
$(call inherit-product, frameworks/native/build/phone-xhdpi-4096-dalvik-heap.mk)

# HIDL
PRODUCT_PACKAGES += \
    vndservicemanager

# Init
PRODUCT_PACKAGES += \
    fstab.oneplus2_mainline \
    fstab.oneplus2_mainline.ramdisk \
    init.oneplus2_mainline.rc \
    init.recovery.oneplus2_mainline.rc \
    oneplus2_set_bdaddr \
    oneplus2_setup_wifi \
    oneplus2_thermald \
    ueventd.oneplus2_mainline.rc \
    zram.rc

# Kernel
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false
PRODUCT_PACKAGES += \
    modules.load.normal

# Firmware
PRODUCT_PACKAGES += \
    firmware_ath10k_QCA6174_hw3.0_board.bin \
    firmware_ath10k_QCA6174_hw3.0_firmware-6.bin \
    firmware_qca_nvm_00440302.bin \
    firmware_qca_rampatch_00440302.bin \
    firmware_qcom_msm8994_oneplus_oneplus2_adsp.mbn \
    firmware_qcom_msm8994_oneplus_oneplus2_mba.mbn \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.mdt \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b00 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b01 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b03 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b04 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b05 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b06 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b07 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b08 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b09 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b10 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b11 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b12 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b13 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b14 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b18 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b19 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b20 \
    firmware_qcom_msm8994_oneplus_oneplus2_modem.b22

$(call soong_config_set,mainline_common_libinit,set_properties_from,devicetree)

# Overlays
DEVICE_PACKAGE_OVERLAYS += \
    $(DEVICE_PATH)/overlays/overlay

# Key layouts
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/keylayout/fpc1020.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/fpc1020.kl

# Permissions
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml \
    frameworks/native/data/etc/android.hardware.telephony.ims.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.ims.xml \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml

# Modem: remote EFS storage (mainline/qcom-common installs none for msm8994)
PRODUCT_PACKAGES += \
    qrtr-cfg \
    rmtfs \
    rmtfs.rc

# IMS: the AOSP IMS stack (Android 17) as the MMTEL ImsService, with ImsMedia
# for RTP and call audio
PRODUCT_PACKAGES += \
    ImsMediaService \
    ImsStack \
    libimsmedia \
    preinstalled-packages-imsmedia.xml

# Wi-Fi calling: IWLAN data/network service (IKEv2 to the ePDG) and the
# qualified networks service that moves IMS between LTE and Wi-Fi
PRODUCT_PACKAGES += \
    Iwlan \
    QualifiedNetworksService

# Alert slider
PRODUCT_PACKAGES += \
    OnePlus2KeyHandler

# Vibrator
PRODUCT_PACKAGES += \
    android.hardware.vibrator-service.oneplus2

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/vibrator/haptic_feedback_customization.xml:$(TARGET_COPY_OUT_VENDOR)/etc/haptic_feedback_customization.xml

# Video
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/media/media_codecs_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml

PRODUCT_PACKAGES += \
    media_profiles.oneplus2.xml

PRODUCT_VENDOR_PROPERTIES += \
    ro.media.xml_variant.profiles=_oneplus2

PRODUCT_VENDOR_PROPERTIES += \
    debug.stagefright.c2-poolmask=0xf50000 \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=4 \
    ro.vendor.v4l2_codec2.encode_concurrent_instances=4 \
    ro.vendor.v4l2_codec2.decoder.merge_csd=true \
    ro.vendor.v4l2_codec2.decoder.supported.h264=true \
    ro.vendor.v4l2_codec2.decoder.supported.hevc=true \
    ro.vendor.v4l2_codec2.decoder.supported.vp8=true \
    ro.vendor.v4l2_codec2.encoder.supported.h264=true

# Telephony: the QMI radio HAL, and the call audio on the ADSP
PRODUCT_PACKAGES += \
    android.hardware.radio-service.qmi \
    call_audio.conf \
    oneplus2_call_audio

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.gsm.xml

# Sensors: the ADSP sensor core, its registry server and the HAL for it,
# loaded by the multihal through the 1.0 subhal
PRODUCT_PACKAGES += \
    android.hardware.sensors-service.multihal \
    android.hardware.sensors@2.0-subhal-impl-1.0 \
    sensors.qssc \
    sns-reg \
    sns-reg-generator \
    sns-reg.rc

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/sensors/hals.conf:$(TARGET_COPY_OUT_VENDOR)/etc/sensors/hals.conf \
    frameworks/native/data/etc/android.hardware.sensor.accelerometer.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.accelerometer.xml \
    frameworks/native/data/etc/android.hardware.sensor.compass.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.compass.xml \
    frameworks/native/data/etc/android.hardware.sensor.gyroscope.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.gyroscope.xml \
    frameworks/native/data/etc/android.hardware.sensor.light.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.light.xml \
    frameworks/native/data/etc/android.hardware.sensor.proximity.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.proximity.xml \
    frameworks/native/data/etc/android.hardware.sensor.stepcounter.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.stepcounter.xml \
    frameworks/native/data/etc/android.hardware.sensor.stepdetector.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.stepdetector.xml

PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.sensors=qssc

# Audio calibration: the stock tuning databases, extracted with
# extract-files.py (from a stock dump or a OnePlus 2 vendor repo)
$(call inherit-product-if-exists, vendor/oneplus/oneplus2_mainline/oneplus2_mainline-vendor.mk)

PRODUCT_PACKAGES += \
    acdb.rc \
    acdbtool

# Scoped Storage
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# Camera buffers with composer usage (the preview SurfaceView) take the packed
# layout the camera writes, so the camera HAL uses them directly instead of
# copying each frame.
PRODUCT_VENDOR_PROPERTIES += \
    vendor.minigbm.packed_camera_scanout=true

# Screen density: 1080x1920 at 5.5"
PRODUCT_VENDOR_PROPERTIES += \
    ro.sf.lcd_density=480

# Shipping API level
PRODUCT_SHIPPING_API_LEVEL := 33

# Dynamic partitions in the system partition (no A/B); super.img is
# written over the system partition
PRODUCT_USE_DYNAMIC_PARTITIONS := true
PRODUCT_BUILD_SUPER_PARTITION := true

# Soong namespaces
PRODUCT_SOONG_NAMESPACES += \
    $(DEVICE_PATH) \
    kernel/mainline/configs

# Security: the QSEE apps (kmota, fingerprints), on libQSEEComAPI and the
# kernel's /dev/qseecom
PRODUCT_PACKAGES += \
    android.hardware.biometrics.fingerprint-service.lineage \
    fingerprint.oneplus2 \
    android.hardware.gatekeeper@1.0-service.oneplus2 \
    android.hardware.keymaster@3.0-impl \
    android.hardware.keymaster@3.0-service \
    keystore.oneplus2 \
    libQSEEComAPI \
    qseecom_loader \
    qsee_listeners

PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.fingerprint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.fingerprint.xml

PRODUCT_VENDOR_PROPERTIES += \
    persist.vendor.fingerprint.type=home \
    ro.hardware.fingerprint=oneplus2 \
    ro.hardware.keystore=oneplus2


# Thermal: the Pixel thermal HAL with the stock thermal-engine limits on the
# skin thermistor (quiet_therm): GPU and CPU caps, big cores parked, and the
# screen brightness capped through the display thermal throttling map
PRODUCT_PACKAGES += \
    android.hardware.thermal-service.pixel

PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/thermal/thermal_info_config.json:$(TARGET_COPY_OUT_VENDOR)/etc/thermal_info_config.json \
    $(DEVICE_PATH)/thermal/display_default.xml:$(TARGET_COPY_OUT_VENDOR)/etc/displayconfig/default.xml

# Touch: gestures, capacitive key disabler and swapper (vendor.lineage.touch)
PRODUCT_PACKAGES += \
    vendor.lineage.touch-service.oneplus2

# IRQ balancing: device interrupts spread over the A53 cores once boot is
# done, as the stock msm_irqbalance configuration did (PRIO=1,1,1,1,0,0,0,0)
PRODUCT_PACKAGES += \
    rebalance_interrupts-vendor
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/rebalance_interrupts-vendor.oneplus2.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/rebalance_interrupts-vendor.oneplus2.rc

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

# memfd instead of ashmem (no /dev/ashmem in the mainline kernel); set by
# init from the system build.prop, vendor_init may not set it
PRODUCT_SYSTEM_PROPERTIES += \
    sys.use_memfd=true
