#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

DEVICE_PATH := device/msft/cityman_mainline

# Inherit from mainline/qcom-common
include device/mainline/qcom-common/BoardConfigMainlineQcomCommon.mk

# Graphics allocator: minigbm for msm only
$(call soong_config_set,minigbm_upstream,platform,msm)

# A/B
AB_OTA_UPDATER := false

# Architecture: same CPU variant as device/msft/cityman, so both products share
# their native objects when they are built in one tree
TARGET_CPU_VARIANT := cortex-a53
TARGET_2ND_CPU_VARIANT := cortex-a53

# Boot parameters. The LK reads 512 characters: the parameters that never change
# are built into the kernel (lumia-octagon.bconf), and this kernel is built
# without Rust. The screen shows the boot logo in place of the kernel messages,
# which stay in dmesg and pstore: no console on tty0, and the kernel skips the
# logo with a loglevel of 4 or less. With 7 pstore gets them all, and the next
# start has the whole log of one that failed. rodata=noalias keeps the kernel's
# memory in large blocks, as the 3.10 kernel does.
BOARD_KERNEL_CMDLINE := \
    $(MAINLINE_COMMON_ANDROIDBOOT_PARAMS) \
    $(filter-out binder.impl=rust,$(MAINLINE_COMMON_KERNEL_PARAMS)) \
    $(MAINLINE_QCOM_SOC_ANDROIDBOOT_PARAMS) \
    androidboot.hardware=cityman_mainline \
    androidboot.verifiedbootstate=orange \
    binder.impl=c \
    fbcon=logo-pos:center,logo-count:1 \
    loglevel=7 \
    panic=-1 \
    rodata=noalias

# Filesystem
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true

# Graphics: OpenGL ES from freedreno, and Vulkan from its driver for the Adreno
# 4xx (fd4vk), in place of turnip, which needs an Adreno 6xx or newer
BOARD_MESA3D_VULKAN_DRIVERS += freedreno
BOARD_MESA3D_MESON_ARGS += -Dfreedreno-vk-a4xx=true

# Kernel: prebuilt Image.gz with the cityman DTB appended. lk2nd loads the
# Image at 0 and the DTB at 0x2500000 and ignores the header addresses.
TARGET_FORCE_PREBUILT_KERNEL := true
TARGET_KERNEL_MIXED_MODE := false
TARGET_PREBUILT_KERNEL := $(DEVICE_PATH)/prebuilt/Image.gz-dtb

# Partitions: the GPT of the 3.10 ROM, unchanged. The system partition holds
# super: system and vendor are logical. The space left in super goes to system,
# for what the user installs from the recovery: the largest package of Google
# apps in use, MindTheGapps, asks for 712 MB.
BOARD_BOOTIMAGE_PARTITION_SIZE := 35651584
BOARD_USERDATAIMAGE_PARTITION_SIZE := 11649679360
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_SYSTEMIMAGE_EXTFS_INODE_COUNT := -1
BOARD_SYSTEMIMAGE_PARTITION_RESERVED_SIZE := 788529152
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_VENDORIMAGE_PARTITION_RESERVED_SIZE := 8388608
TARGET_COPY_OUT_VENDOR := vendor

BOARD_SUPER_PARTITION_BLOCK_DEVICES := system
BOARD_SUPER_PARTITION_METADATA_DEVICE := system
BOARD_SUPER_PARTITION_SYSTEM_DEVICE_SIZE := 3221225472
BOARD_SUPER_PARTITION_SIZE := $(BOARD_SUPER_PARTITION_SYSTEM_DEVICE_SIZE)
BOARD_SUPER_PARTITION_GROUPS := cityman_dynpart
BOARD_CITYMAN_DYNPART_SIZE := $(shell expr $(BOARD_SUPER_PARTITION_SIZE) - 4194304)
BOARD_CITYMAN_DYNPART_PARTITION_LIST := system vendor

# The cache partition is /metadata, as in the 3.10 build. /cache is a folder and
# not a link into /data: the Updater app may not follow that
BOARD_USES_METADATA_PARTITION := true
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_CACHEIMAGE_PARTITION_SIZE := 100663296

# Platform
TARGET_BOARD_PLATFORM := msm8994

# Properties
TARGET_PRODUCT_PROP += $(DEVICE_PATH)/properties/product.prop
TARGET_VENDOR_PROP += $(DEVICE_PATH)/properties/vendor.prop

# Ramdisk
BOARD_RAMDISK_USE_LZ4 := true

# Recovery: TWRP stays in its partition
TARGET_NO_RECOVERY := true
TARGET_RECOVERY_FSTAB := $(DEVICE_PATH)/fstab/fstab.cityman_mainline

# SELinux
BOARD_VENDOR_SEPOLICY_DIRS += $(DEVICE_PATH)/sepolicy/vendor
SYSTEM_EXT_PRIVATE_SEPOLICY_DIRS += $(DEVICE_PATH)/sepolicy/private
SYSTEM_EXT_PUBLIC_SEPOLICY_DIRS += $(DEVICE_PATH)/sepolicy/public
include vendor/cityman-iris/BoardConfigIris.mk

# Wi-Fi: the HAL of AOSP on plain nl80211 (wifi/hal), and the driver commands that
# wpa_supplicant and hostapd leave to the device (wifi/driver_cmd). One station
# with Wi-Fi Direct, or an access point, as in the 3.10 build
BOARD_WLAN_DEVICE := desktop
BOARD_HOSTAPD_PRIVATE_LIB := lib_driver_cmd_nl80211
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_nl80211
WIFI_HAL_INTERFACE_COMBINATIONS := {{{STA}, 1}, {{P2P}, 1}}, {{{AP}, 1}}

# VINTF
DEVICE_MANIFEST_FILE := $(DEVICE_PATH)/vintf/manifest.xml

# venus.mbn is firmware, and an ELF file: not for this check
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true
