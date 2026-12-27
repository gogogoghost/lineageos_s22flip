# SPDX-License-Identifier: Apache-2.0

S22FLIP_DEVICE_PATH := device/cat/s22flip
MAINLINE_COMMON_PATH := device/mainline/common

PRODUCT_IS_GO := true
PRODUCT_SHIPPING_API_LEVEL := 30
PRODUCT_USE_DYNAMIC_PARTITIONS := true

TARGET_AUDIO_HAL := mainline
TARGET_AUDIO_MAINLINE_UCM_PROFILES := none
TARGET_AUDIO_POLICY := cuttlefish
TARGET_AUDIO_EFFECT_HAL := legacy
TARGET_GATEKEEPER_HAL := software-aidl
TARGET_GRAPHICS := mesa
TARGET_GRAPHICS_ALLOCATOR_HAL := minigbm-upstream
TARGET_GRAPHICS_COMPOSER_HAL := drm_hwcomposer
TARGET_HEALTH_HAL := default-aidl
TARGET_LIGHT_HAL := lineage
TARGET_MEDIA_C2_HAL := v4l2_codec2
TARGET_V4L2_CODEC2_USE_EXAMPLE_CONFIGURATION := false
TARGET_MEMTRACK_HAL := default-aidl
TARGET_MINIGBM_PLATFORM := gbm_mesa
TARGET_POWER_HAL := default-aidl
TARGET_SECURITY_KEYMINT_HAL := default
TARGET_USB_GADGET_HAL := mainline
TARGET_USB_HAL := lineage-basic

$(call inherit-product, $(MAINLINE_COMMON_PATH)/mainline_common.mk)

PRODUCT_PACKAGES += \
    libgbm_mesa_wrapper \
    linux_firmware_qcom-a300 \
    libqrtr \
    qrtr-cfg \
    qrtr-lookup \
    rmtfs \
    tqftpserv \
    s22flip-qmi \
    s22flip-voice \
    s22flip-coverd \
    s22flip-camtest \
    s22flip-venustest \
    android.hardware.radio-service.s22flip \
    android.hardware.camera.provider-service.s22flip \
    Camera2 \
    S22FlipRemovePackages
DEVICE_PACKAGE_OVERLAYS += $(S22FLIP_DEVICE_PATH)/overlay

PRODUCT_COPY_FILES += \
    $(S22FLIP_DEVICE_PATH)/configs/fstab.s22flip:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.s22flip \
    $(S22FLIP_DEVICE_PATH)/configs/fstab.s22flip:$(TARGET_COPY_OUT_RAMDISK)/fstab.s22flip \
    $(S22FLIP_DEVICE_PATH)/configs/init.s22flip.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.s22flip.rc \
    $(S22FLIP_DEVICE_PATH)/configs/s22flip-hw-init.sh:$(TARGET_COPY_OUT_VENDOR)/bin/s22flip-hw-init.sh \
    $(S22FLIP_DEVICE_PATH)/configs/init.recovery.s22flip.rc:$(TARGET_COPY_OUT_RECOVERY)/root/init.recovery.s22flip.rc \
    external/linux-firmware-mainline/firmware/qcom/a300_pm4.fw:$(TARGET_COPY_OUT_RECOVERY)/root/vendor/firmware/qcom/a300_pm4.fw \
    external/linux-firmware-mainline/firmware/qcom/a300_pfp.fw:$(TARGET_COPY_OUT_RECOVERY)/root/vendor/firmware/qcom/a300_pfp.fw \
    $(S22FLIP_DEVICE_PATH)/configs/s22flip-keypad.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/s22flip-keypad.kl \
    $(S22FLIP_DEVICE_PATH)/configs/media_codecs_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml \
    $(S22FLIP_DEVICE_PATH)/configs/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml \
    $(S22FLIP_DEVICE_PATH)/configs/ucm2/cat-s22flip.conf:$(TARGET_COPY_OUT_VENDOR)/etc/alsa/ucm2/conf.d/cats22flip/cats22flip.conf \
    $(S22FLIP_DEVICE_PATH)/configs/ucm2/HiFi.conf:$(TARGET_COPY_OUT_VENDOR)/etc/alsa/ucm2/conf.d/cats22flip/HiFi.conf \
    $(S22FLIP_DEVICE_PATH)/configs/ucm2/cat-s22flip.conf:$(TARGET_COPY_OUT_VENDOR)/etc/alsa/ucm2/conf.d/cat-s22flip/cat-s22flip.conf \
    $(S22FLIP_DEVICE_PATH)/configs/ucm2/HiFi.conf:$(TARGET_COPY_OUT_VENDOR)/etc/alsa/ucm2/conf.d/cat-s22flip/HiFi.conf \
    $(foreach f,$(wildcard .local/fw/aw881xx_acf.bin),$(f):$(TARGET_COPY_OUT_VENDOR)/firmware/$(notdir $(f))) \
    frameworks/native/data/etc/android.hardware.telephony.calling.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.calling.xml \
    frameworks/native/data/etc/android.hardware.telephony.data.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.data.xml \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.gsm.xml \
    frameworks/native/data/etc/android.hardware.telephony.messaging.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.messaging.xml \
    frameworks/native/data/etc/android.hardware.telephony.radio.access.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.radio.access.xml \
    frameworks/native/data/etc/android.hardware.telephony.subscription.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.subscription.xml \
    frameworks/native/data/etc/android.hardware.camera.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml \
    $(foreach ko,$(wildcard $(S22FLIP_DEVICE_PATH)/prebuilt-modules/*.ko),$(ko):$(TARGET_COPY_OUT_VENDOR)/lib/modules/$(notdir $(ko)))

PRODUCT_AAPT_CONFIG := normal mdpi
PRODUCT_AAPT_PREF_CONFIG := mdpi
PRODUCT_PRODUCT_PROPERTIES += \
    ro.sf.lcd_density=160 \
    ro.surface_flinger.supports_background_blur=0 \
    sys.use_memfd=true \
    dalvik.vm.dex2oat-Xmx=256m \
    dalvik.vm.image-dex2oat-Xmx=256m \
    dalvik.vm.dex2oat-threads=2 \
    dalvik.vm.background-dex2oat-threads=1 \
    ro.logd.size=64K
PRODUCT_VENDOR_PROPERTIES += \
    vendor.light.backlight.disable=false \
    vendor.mesa.libgl.always.software=0 \
    vendor.audio.mainline.wait_for_cards_ms=60000 \
    ro.vendor.v4l2_codec2.decode_concurrent_instances=2 \
    ro.vendor.v4l2_codec2.encode_concurrent_instances=2 \
    ro.vendor.v4l2_codec2.encoder.supported.h264=true \
    ro.vendor.v4l2_codec2.decoder.supported.h264=true \
    ro.vendor.v4l2_codec2.decoder.supported.vp8=true \
    ro.vendor.v4l2_codec2.decoder.supported.hevc=true \
    debug.stagefright.c2-poolmask=0xf50000
