#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

DEVICE_PATH := device/msft/cityman_mainline

# First bring-up on the mainline kernel: permissive, root console. Parts of the
# OnePlus 2 tree this one starts from (camera, modem, sensors, audio, trusted
# apps) come back one at a time, with the Lumia's own hardware.
TARGET_INITIAL_BRINGUP := true
TARGET_ENABLE_FBKEYBOARD := false

# Inherit options from mainline/qcom-common
TARGET_QCOM_SOC := msm8994
TARGET_SUPPORTS_32_BIT_APPS := false
TARGET_GRAPHICS := mesa
TARGET_GRAPHICS_COMPOSER_HAL := drm_hwcomposer
TARGET_HEALTH_HAL := default-aidl
TARGET_AUDIO_HAL := default-aidl
TARGET_SENSORS_HAL := none
TARGET_HAS_VIBRATOR := false
TARGET_SUPPORTS_SUSPEND := false
TARGET_USES_TIMEKEEP := false
# Power: libperfmgr power HAL (boosts on touch and app launch, CPU limits in low
# power and sustained performance modes)
TARGET_POWER_HAL := perfmgr-lineage
include device/mainline/qcom-common/optional/options.mk

# Inherit from mainline/qcom-common
$(call inherit-product, device/mainline/qcom-common/mainline_qcom-common.mk)

# AAPT
PRODUCT_AAPT_CONFIG := normal
PRODUCT_AAPT_PREF_CONFIG := 560dpi

# Boot animation
TARGET_SCREEN_HEIGHT := 2560
TARGET_SCREEN_WIDTH := 1440
TARGET_BOOTANIMATION_HALF_RES := true

# Dalvik heap
$(call inherit-product, frameworks/native/build/phone-xhdpi-2048-dalvik-heap.mk)

# Firmware (prebuilt/firmware: linux-firmware, not kept in git). ath10k is built
# in and asks for its files before /vendor is mounted, so they go in the
# ramdisk; board.bin is the calibration of the Lumia's module. Bluetooth asks
# when the HAL opens the controller.
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/prebuilt/firmware/ath10k/QCA6174/hw3.0/firmware-6.bin:$(TARGET_COPY_OUT_RAMDISK)/lib/firmware/ath10k/QCA6174/hw3.0/firmware-6.bin \
    vendor/msft/cityman/proprietary/vendor/firmware/bdwlan30.bin:$(TARGET_COPY_OUT_RAMDISK)/lib/firmware/ath10k/QCA6174/hw3.0/board.bin \
    $(DEVICE_PATH)/prebuilt/firmware/qca/nvm_00440302.bin:$(TARGET_COPY_OUT_VENDOR)/firmware/qca/nvm_00440302.bin \
    $(DEVICE_PATH)/prebuilt/firmware/qca/rampatch_00440302.bin:$(TARGET_COPY_OUT_VENDOR)/firmware/qca/rampatch_00440302.bin

# Overlays
DEVICE_PACKAGE_OVERLAYS += \
    $(DEVICE_PATH)/overlays/overlay

# IRQ balancing: device interrupts spread over the Cortex-A53 cores
PRODUCT_PACKAGES += \
    rebalance_interrupts-vendor
PRODUCT_SOONG_NAMESPACES += \
    hardware/google/pixel
PRODUCT_COPY_FILES += \
    $(DEVICE_PATH)/init/rebalance_interrupts-vendor.cityman.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/rebalance_interrupts-vendor.cityman.rc

# HIDL
PRODUCT_PACKAGES += \
    vndservicemanager

# Init
PRODUCT_PACKAGES += \
    cityman_bootguard \
    fstab.cityman_mainline \
    fstab.cityman_mainline.ramdisk \
    init.cityman_mainline.rc \
    ueventd.cityman_mainline.rc \
    zram.rc

# Kernel: built apart (kernels/k6/build.sh, VARIANT=android), DTB appended
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false

# Page size: the kernel uses 4 KB pages. Same values as device/msft/cityman, see
# TARGET_CPU_VARIANT
PRODUCT_MAX_PAGE_SIZE_SUPPORTED := 4096
PRODUCT_NO_BIONIC_PAGE_SIZE_MACRO := false

# Permissions
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml

# No radio HAL yet
PRODUCT_VENDOR_PROPERTIES += \
    ro.radio.noril=1

# Scoped Storage
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# Screen density: 1440x2560 at 5.7"
PRODUCT_VENDOR_PROPERTIES += \
    ro.sf.lcd_density=560

# Shipping API level and VINTF target level
TARGET_FOLLOWS_LATEST_SHIPPING_API_LEVEL := true
TARGET_FOLLOWS_LATEST_VINTF_TARGET_LEVEL := true

# Dynamic partitions inside the system partition (no A/B); super.img is
# written over the system partition, the 3.10 ROM's vendor stays untouched
PRODUCT_USE_DYNAMIC_PARTITIONS := true
PRODUCT_BUILD_SUPER_PARTITION := true

# Soong namespaces
PRODUCT_SOONG_NAMESPACES += \
    $(DEVICE_PATH)
