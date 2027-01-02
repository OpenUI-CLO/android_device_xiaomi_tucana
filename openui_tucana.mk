# OpenUI for the Xiaomi Mi Note 10 (tucana). System of the QSSI 16 without qssi.mk, which brings
# virtual A/B, SHIPPING_API_LEVEL 34 and no vendor.
$(call inherit-product, $(SRC_TARGET_DIR)/product/core_64_bit.mk)
# base.mk (QSSI) inherits build/target/product/verity.mk, which Android 16 does not have, unless
# BOARD_AVB_ENABLE is true. The product is read before BoardConfig.mk: same value here.
BOARD_AVB_ENABLE := true
# No OMX service: media goes through Codec2. base_vendor.mk adds the 32-bit only
# android.hardware.media.omx@1.0-service for API <= 33 unless this is false. It has to be set before
# base_vendor.mk is read, as core_64_bit_only.mk does.
TARGET_SUPPORTS_OMX_SERVICE := false
# QTI platform name for sm6150, which only device/qcom/sm6150/sm6150.mk (not inherited) defines.
# base.mk adds it to QCOM_BOARD_PLATFORMS; without it is-vendor-board-platform,QCOM is false: the
# LA.UM forks skip their HALs and vendor_bootjars.mk includes dex_preopt.mk again, which Android 16
# rejects.
MSMSTEPPE := sm6150
$(call inherit-product, device/qcom/qssi/common64.mk)
$(call inherit-product, $(SRC_TARGET_DIR)/product/non_ab_device.mk)
# Casefold and projid in /data: needs CONFIG_UNICODE=y in the kernel.
$(call inherit-product, $(SRC_TARGET_DIR)/product/emulated_storage.mk)
$(call inherit-product, device/xiaomi/tucana/device.mk)

# System sounds: AllAudio.mk is the full set of AOSP (Apache 2.0). CLO's device/qcom/qssi/base.mk
# leaves OriginalAudio.mk commented out, and without either the default notification, ringtone and
# alarm of handheld_system.mk do not exist.
$(call inherit-product, frameworks/base/data/sounds/AllAudio.mk)

PRODUCT_NAME := openui_tucana
PRODUCT_DEVICE := tucana
PRODUCT_BRAND := Xiaomi
PRODUCT_MODEL := Mi Note 10
PRODUCT_MANUFACTURER := Xiaomi

# ART's userfaultfd GC. The kernel has what ART 16 probes for (mark_compact.cc, KernelSupportsUffd):
# MREMAP_DONTUNMAP, UFFD_USER_MODE_ONLY, UFFD_FEATURE_SIGBUS and MMAP_TRYLOCK. Explicit true: with
# "default" the build decides by kernel version (post_process_props.py), and a 4.14 gets false. In
# the product makefile itself: a single-value variable from an inherited makefile loses to
# default_art_config.mk. To turn it off without a build:
# setprop persist.device_config.runtime_native_boot.force_disable_uffd_gc true, and reboot.
PRODUCT_ENABLE_UFFD_GC := true

# SystemUI ships no profile, and without one dexpreopt only verifies it: compile it.
PRODUCT_DEXPREOPT_SPEED_APPS += SystemUI

# With API 28 a 4.14 kernel is not checked at boot: let check_vintf check it at build time.
PRODUCT_OTA_ENFORCE_VINTF_KERNEL_REQUIREMENTS := true

# Build flags of OpenUI
PRODUCT_RELEASE_CONFIG_MAPS += device/xiaomi/tucana/release/release_config_map.textproto
