#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

DEVICE_PATH := device/oneplus/oneplus2_mainline

# Inherit from mainline/qcom-common
include device/mainline/qcom-common/BoardConfigMainlineQcomCommon.mk

# Graphics allocator: minigbm for msm only (initial bring-up enables every
# platform, whose Intel backend does not build for arm64)
$(call soong_config_set,minigbm_upstream,platform,msm)

# A/B
AB_OTA_UPDATER := false

# SELinux enforcing (the common bring-up flag would make it permissive)
MAINLINE_COMMON_ANDROIDBOOT_PARAMS := $(filter-out androidboot.selinux=permissive,$(MAINLINE_COMMON_ANDROIDBOOT_PARAMS))
# Only the eMMC (MAINLINE_QCOM_SOC_ANDROIDBOOT_PARAMS names it): ueventd takes the
# first androidboot.boot_devices, and stock ueventd does not know "any"
MAINLINE_COMMON_ANDROIDBOOT_PARAMS := $(filter-out androidboot.boot_devices=any,$(MAINLINE_COMMON_ANDROIDBOOT_PARAMS))

# Boot parameters (no UART console: the phone has none, and printing to it
# slows the boot down; the emulator adds its own)
BOARD_KERNEL_CMDLINE := \
    $(MAINLINE_COMMON_ANDROIDBOOT_PARAMS) \
    $(MAINLINE_COMMON_KERNEL_PARAMS) \
    $(MAINLINE_QCOM_SOC_ANDROIDBOOT_PARAMS) \
    androidboot.hardware=oneplus2_mainline \
    androidboot.verifiedbootstate=orange \
    console=tty0 \
    sysctl.vm.max_map_count=1048576 \
    sysctl.kernel.panic_on_rcu_stall=1

# Filesystem
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true

# Graphics: the Adreno 4xx Vulkan driver (fd4vk) as vulkan.freedreno, in
# place of turnip (Adreno 6xx and newer)
BOARD_MESA3D_MESON_ARGS += -Dfreedreno-vk-a4xx=true

# Kernel: Android4Lumia950's MSM8994 mainline tree with the OnePlus 2
TARGET_KERNEL_SOURCE := kernel/oneplus/msm8994-mainline
TARGET_KERNEL_CONFIG := defconfig
TARGET_KERNEL_CONFIG_EXT := \
    kernel/mainline/configs/fragments/android-base-pre/common.config \
    kernel/mainline/configs/fragments/android-base-pre/arm64.config \
    kernel/configs/b/android-6.12/android-base.config \
    kernel/mainline/configs/fragments/android-base-conditional/CONFIG_ARM64-y.config \
    kernel/mainline/configs/fragments/common.config \
    kernel/mainline/configs/fragments/y/fbcon.config \
    kernel/mainline/configs/fragments/n/disable-clang-hardening-features.config \
    kernel/mainline/configs/fragments/n/faster-build-time.config \
    $(DEVICE_PATH)/kconfigs/oneplus2.config
BOARD_KERNEL_APPEND_DTBS := qcom/msm8994-oneplus-oneplus2.dtb

# Kernel modules
BOARD_VENDOR_KERNEL_MODULES_LOAD := \
    $(strip $(shell cat $(DEVICE_PATH)/modprobe/modules.load.normal))
# no audio in recovery (and Lineage's dependency lookup would match qrtr-mhi for qrtr)
RECOVERY_KERNEL_MODULES := \
    $(filter-out qrtr qrtr-smd qcom_q6v5_pas rmtfs_mem rmnet ipa-legacy qcom_q6v5_mss wwan rpmsg_wwan_ctrl apr q6core q6afe-dai q6routing q6asm-dai q6voice-dai slim-qcom-ngd-ctrl snd-soc-%, \
        $(BOARD_VENDOR_KERNEL_MODULES_LOAD))
TARGET_AUTO_COLLECT_KERNEL_MODULE_DEPS := true

# OTA
TARGET_OTA_ASSERT_DEVICE := oneplus2,OnePlus2,oneplus2_mainline

# Partitions: the OnePlus 2's own GPT, unchanged. The system partition
# holds super (dynamic partitions, no A/B): system and vendor are logical
BOARD_BOOTIMAGE_PARTITION_SIZE := 67108864
BOARD_CACHEIMAGE_PARTITION_SIZE := 268435456
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_RECOVERYIMAGE_PARTITION_SIZE := 67108864
BOARD_USERDATAIMAGE_PARTITION_SIZE := 59047394304

BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_SYSTEMIMAGE_EXTFS_INODE_COUNT := -1
BOARD_SYSTEMIMAGE_PARTITION_RESERVED_SIZE := 104857600
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_VENDORIMAGE_EXTFS_INODE_COUNT := -1
BOARD_VENDORIMAGE_PARTITION_RESERVED_SIZE := 67108864
TARGET_COPY_OUT_VENDOR := vendor

BOARD_SUPER_PARTITION_BLOCK_DEVICES := system
BOARD_SUPER_PARTITION_METADATA_DEVICE := system
BOARD_SUPER_PARTITION_SYSTEM_DEVICE_SIZE := 2684354560
BOARD_SUPER_PARTITION_SIZE := $(BOARD_SUPER_PARTITION_SYSTEM_DEVICE_SIZE)
BOARD_SUPER_PARTITION_GROUPS := oneplus2_dynpart
BOARD_ONEPLUS2_DYNPART_SIZE := $(shell expr $(BOARD_SUPER_PARTITION_SIZE) - 4194304)
BOARD_ONEPLUS2_DYNPART_PARTITION_LIST := system vendor

# No metadata partition in the GPT: /metadata (aconfig flag storage, apexd)
# is a tmpfs, mounted by init.oneplus2_mainline.rc
BOARD_ROOT_EXTRA_FOLDERS += metadata

# Platform
TARGET_BOARD_PLATFORM := msm8994

# SELinux
BOARD_VENDOR_SEPOLICY_DIRS += $(DEVICE_PATH)/sepolicy/vendor

# Properties
TARGET_VENDOR_PROP += $(DEVICE_PATH)/properties/vendor.prop

# Ramdisk
BOARD_RAMDISK_USE_LZ4 := true

# Recovery
TARGET_RECOVERY_DENSITY := xxhdpi
TARGET_RECOVERY_FSTAB := $(DEVICE_PATH)/fstab/fstab.oneplus2_mainline

# VINTF
DEVICE_MANIFEST_FILE := $(DEVICE_PATH)/vintf/manifest.xml
