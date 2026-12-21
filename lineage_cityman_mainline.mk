#
# SPDX-FileCopyrightText: The LineageOS Project
# SPDX-License-Identifier: Apache-2.0
#

# 64-bit only: no 32-bit blobs on the mainline kernel
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit_only.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base_telephony.mk)

# Inherit some common Lineage stuff.
$(call inherit-product, vendor/lineage/config/common_full_phone.mk)

# Inherit from device
$(call inherit-product, device/msft/cityman_mainline/device.mk)

PRODUCT_NAME := lineage_cityman_mainline
PRODUCT_DEVICE := cityman_mainline
PRODUCT_BRAND := Microsoft
PRODUCT_MANUFACTURER := Microsoft
PRODUCT_MODEL := Lumia 950 XL
