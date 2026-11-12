#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

DEVICE_PATH := device/oneplus/oneplus2_mainline

# Inherit options from mainline/qcom-common
TARGET_QCOM_SOC := msm8994
TARGET_INITIAL_BRINGUP := true
TARGET_GRAPHICS := mesa
TARGET_GRAPHICS_VULKAN := none
TARGET_SENSORS_HAL := iio
# The real battery: the bring-up default is the Cuttlefish fake (85%, on AC)
TARGET_HEALTH_HAL := default-aidl
TARGET_SUPPORTS_SUSPEND := false
include device/mainline/qcom-common/optional/options.mk

# Inherit from mainline/qcom-common
$(call inherit-product, device/mainline/qcom-common/mainline_qcom-common.mk)

# AAPT
PRODUCT_AAPT_CONFIG := normal
PRODUCT_AAPT_PREF_CONFIG := xxhdpi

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
    ueventd.oneplus2_mainline.rc \
    use_memfd.rc \
    zram.rc

# Kernel
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := false
PRODUCT_PACKAGES += \
    modules.load.normal

$(call soong_config_set,mainline_common_libinit,set_properties_from,devicetree)

# Overlays
DEVICE_PACKAGE_OVERLAYS += \
    $(DEVICE_PATH)/overlays/overlay

# Permissions
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml

# Scoped Storage
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)

# Screen density: 1080x1920 at 5.5"
PRODUCT_VENDOR_PROPERTIES += \
    ro.sf.lcd_density=480

# Shipping API level
PRODUCT_SHIPPING_API_LEVEL := 33

# Soong namespaces
PRODUCT_SOONG_NAMESPACES += \
    $(DEVICE_PATH) \
    kernel/mainline/configs
