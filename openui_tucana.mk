# OpenUI para el Xiaomi Mi Note 10 (tucana). System del QSSI 16 sin qssi.mk, que trae A/B virtual,
# SHIPPING_API_LEVEL 34 y ningun vendor (V4 de docs/vendor-android16.md).
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
# base.mk (QSSI) hereda build/target/product/verity.mk, que ya no existe en A16, si BOARD_AVB_ENABLE
# no es true. El producto se evalua antes que BoardConfig.mk: se fija aqui con el mismo valor.
BOARD_AVB_ENABLE := true
# OpenUI (h4-4m): no OMX service. base_vendor.mk adds android.hardware.media.omx@1.0-service (a
# 32-bit only binary, compile_multilib "32") for API <= 33 unless this is false; on tucana it ran
# but hwservicemanager refused IOmxStore (not in the VINTF manifest) and OmxInfoBuilder found no
# service: media goes through Codec2 (com.android.media.swcodec). Same switch and same place as
# core_64_bit_only.mk: a product makefile, before base_vendor.mk is read.
TARGET_SUPPORTS_OMX_SERVICE := false
# Nombre de plataforma de QTI para sm6150. Solo lo define device/qcom/sm6150/sm6150.mk, que no se hereda.
# base.mk lo mete en QCOM_BOARD_PLATFORMS; sin el, is-vendor-board-platform,QCOM sale falso: los forks de
# LA.UM se saltan sus HAL y vendor_bootjars.mk reincluye dex_preopt.mk, que A16 rechaza.
MSMSTEPPE := sm6150
$(call inherit-product, device/qcom/qssi/common64.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/non_ab_device.mk)
# Casefold y projid en /data: pide CONFIG_UNICODE=y en el kernel (paso 26).
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
$(call inherit-product, device/xiaomi/tucana/device.mk)

# System sounds (h5a). CLO's device/qcom/qssi/base.mk leaves OriginalAudio.mk
# commented out, so the image had no media/audio at all: no lock, unlock,
# touch or charging sounds, and the default notification, ringtone and alarm
# named by handheld_system.mk (OnTheHunt, Ring_Synth_04, Alarm_Classic) did
# not exist. AllAudio.mk is AOSP's full set (Apache 2.0) and has all three.
$(call inherit-product, frameworks/base/data/sounds/AllAudio.mk)

PRODUCT_NAME := openui_tucana
PRODUCT_DEVICE := tucana
PRODUCT_BRAND := Xiaomi
PRODUCT_MODEL := Mi Note 10
PRODUCT_MANUFACTURER := Xiaomi

# OpenUI (h4-4m): ART's userfaultfd GC (CMC). The kernel has what ART 16 probes for
# (mark_compact.cc, KernelSupportsUffd): MREMAP_DONTUNMAP, UFFD_USER_MODE_ONLY, UFFD_FEATURE_SIGBUS
# and MMAP_TRYLOCK (kernel step 24). Explicit true: with "default" the build decides by kernel
# version (post_process_props.py) and a 4.14 gets false. It has to be set in the product makefile
# itself: a single-value variable from an inherited makefile (device.mk) loses to the one
# default_art_config.mk sets earlier in the inheritance ("default"). The first boot is longer
# (odrefresh compiles again). Fallback without rebuilding:
# setprop persist.device_config.runtime_native_boot.force_disable_uffd_gc true, and reboot.
PRODUCT_ENABLE_UFFD_GC := true

# Con API 28 el 4.14 no se comprueba al arrancar: que check_vintf lo mire al compilar (DV14).
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := true
