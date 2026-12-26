# SPDX-License-Identifier: Apache-2.0

TARGET_REQUIRES_HIDL_CAS_HAL := false

$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit_only.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/full_base_telephony.mk)
$(call inherit-product, device/cat/s22flip/device.mk)
$(call inherit-product, vendor/lineage/config/common_mini_go_phone.mk)

PRODUCT_NAME := lineage_s22flip
PRODUCT_DEVICE := s22flip
PRODUCT_BRAND := CAT
PRODUCT_MANUFACTURER := CAT
PRODUCT_MODEL := CAT S22 Flip
