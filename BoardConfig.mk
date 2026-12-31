# OpenUI for tucana (sm6150 / SDMMAGPIE). The partitions are the stock ones of MIUI for Android 11.
DEVICE_PATH := device/xiaomi/tucana

# Architecture
TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-2a-dotprod
TARGET_CPU_ABI := arm64-v8a
TARGET_CPU_VARIANT := cortex-a55
TARGET_2ND_ARCH := arm
TARGET_2ND_ARCH_VARIANT := armv8-2a
TARGET_2ND_CPU_ABI := armeabi-v7a
TARGET_2ND_CPU_ABI2 := armeabi
TARGET_2ND_CPU_VARIANT := cortex-a55

# Platform
TARGET_BOARD_PLATFORM := sm6150
TARGET_BOOTLOADER_BOARD_NAME := sm6150
TARGET_NO_BOOTLOADER := true
AB_OTA_UPDATER := false

# Kernel, built as part of the system build (device/xiaomi/tucana-kernel).
TARGET_KERNEL_SOURCE := kernel/xiaomi/tucana
TARGET_KERNEL_CONFIG := vendor/sdmsteppe-perf_defconfig vendor/tucana.config
TARGET_KERNEL_DTB := qcom/sdmmagpie.dtb
TARGET_KERNEL_DTBO := qcom/tucana-sdmmagpie-overlay.dtbo
# Signed modules for /vendor/lib/modules: the 30 of techpack/audio, the speaker amplifier
# (snd-soc-tfa98xx) and Wi-Fi (wlan). boot.img and vendor.img must come from the same build: the
# signing key belongs to that kernel build.
TARGET_KERNEL_MODULES := \
    adsp_loader_dlkm.ko \
    apr_dlkm.ko \
    bolero_cdc_dlkm.ko \
    hdmi_dlkm.ko \
    machine_dlkm.ko \
    mbhc_dlkm.ko \
    native_dlkm.ko \
    pinctrl_lpi_dlkm.ko \
    pinctrl_wcd_dlkm.ko \
    platform_dlkm.ko \
    q6_dlkm.ko \
    q6_notifier_dlkm.ko \
    q6_pdr_dlkm.ko \
    rx_macro_dlkm.ko \
    snd-soc-tfa98xx.ko \
    snd_event_dlkm.ko \
    stub_dlkm.ko \
    swr_ctrl_dlkm.ko \
    swr_dlkm.ko \
    tx_macro_dlkm.ko \
    usf_dlkm.ko \
    va_macro_dlkm.ko \
    wcd934x_dlkm.ko \
    wcd937x_dlkm.ko \
    wcd937x_slave_dlkm.ko \
    wcd9xxx_dlkm.ko \
    wcd_core_dlkm.ko \
    wcd_spi_dlkm.ko \
    wglink_dlkm.ko \
    wlan.ko \
    wsa881x_dlkm.ko \
    wsa_macro_dlkm.ko
include device/xiaomi/tucana-kernel/kernel-board.mk
# modules.load: the 27 audio modules that tucana needs, dependencies first. init.target.rc runs
# modprobe on this list; wlan is loaded on its own. pinctrl_wcd, usf, wcd_spi and wglink are not
# used on tucana. machine_dlkm imports symbols of wcd934x, wsa881x and wsa_macro, so those load
# although the board has no such hardware.
# No file_contexts entry for /vendor/lib/modules: vendor_modprobe may only load vendor_file.
# snd-soc-tfa98xx has to stay before machine_dlkm, which gives PRI_MI2S_RX the amplifier as codec
# only if its I2C driver is already bound, and falls back to the stub codec otherwise.
BOARD_VENDOR_KERNEL_MODULES_LOAD := $(addprefix $(KERNEL_MODULES_OUT)/, \
    q6_pdr_dlkm.ko \
    q6_notifier_dlkm.ko \
    snd_event_dlkm.ko \
    apr_dlkm.ko \
    adsp_loader_dlkm.ko \
    q6_dlkm.ko \
    platform_dlkm.ko \
    native_dlkm.ko \
    pinctrl_lpi_dlkm.ko \
    swr_dlkm.ko \
    swr_ctrl_dlkm.ko \
    wcd_core_dlkm.ko \
    wcd9xxx_dlkm.ko \
    mbhc_dlkm.ko \
    wsa881x_dlkm.ko \
    wcd934x_dlkm.ko \
    stub_dlkm.ko \
    hdmi_dlkm.ko \
    bolero_cdc_dlkm.ko \
    va_macro_dlkm.ko \
    rx_macro_dlkm.ko \
    tx_macro_dlkm.ko \
    wsa_macro_dlkm.ko \
    wcd937x_dlkm.ko \
    wcd937x_slave_dlkm.ko \
    snd-soc-tfa98xx.ko \
    machine_dlkm.ko)
# Read by the modprobe of init.target.rc from the directory of the --all list: the AMPGAIN cap of
# the speaker amplifier.
BOARD_VENDOR_KERNEL_MODULES_OPTIONS_FILE := $(DEVICE_PATH)/configs/modules.options

# Audio HAL of CLO (vendor/qcom/opensource/audio-hal/primary-hal), built as audio.primary.sm6150.
# Its msmsteppe.mk is not inherited: it brings packages and properties of the QTI reference board.
# The features are chosen at run time by the properties of device.mk; only two build switches:
#   BOARD_USES_ALSA_AUDIO              without it hal/Android.mk defines nothing.
#   AUDIO_FEATURE_ENABLED_INSTANCE_ID  adds instance_id to acdb_audio_cal_cfg_t, the structure
#                                      handed to libacdbloader, which was built with it.
# AUDIO_FEATURE_ENABLED_DLKM stays unset: it asks for audio_kernel_headers, which only CLO's
# kernel build defines.
BOARD_USES_ALSA_AUDIO := true
AUDIO_FEATURE_ENABLED_INSTANCE_ID := true

# The audio service, and the HAL it loads, in 64 bits: without this variable
# android.hardware.audio.service is built with compile_multilib "prefer32".
$(call soong_config_set_bool,android_hardware_audio,run_64bit,true)

# boot.img v2 with the dtb inside. gzip ramdisk: the kernel does not have RD_LZ4.
BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_PAGESIZE := 4096
BOARD_KERNEL_IMAGE_NAME := Image.gz
BOARD_KERNEL_SEPARATED_DTBO := true
BOARD_INCLUDE_DTB_IN_BOOTIMG := true
BOARD_BOOTIMG_HEADER_VERSION := 2
BOARD_MKBOOTIMG_ARGS := --header_version $(BOARD_BOOTIMG_HEADER_VERSION)

# Stock cmdline without buildvariant, plus boot_devices: /dev/block/by-name only exists for the boot
# device, and the bootloader of tucana does not pass it.
BOARD_KERNEL_CMDLINE := androidboot.hardware=qcom androidboot.memcg=1 lpm_levels.sleep_disabled=1
BOARD_KERNEL_CMDLINE += video=vfb:640x400,bpp=32,memsize=3072000 msm_rtb.filter=0x237
BOARD_KERNEL_CMDLINE += service_locator.enable=1 swiotlb=1 androidboot.usbcontroller=a600000.dwc3
BOARD_KERNEL_CMDLINE += loop.max_part=7 androidboot.boot_devices=soc/1d84000.ufshc
# No page table isolation: system calls are about 16 % faster. Arm lists only Cortex-A75 as affected by
# Meltdown; these cores derive from Cortex-A76 and Cortex-A55. It also makes KASLR weaker.
BOARD_KERNEL_CMDLINE += kpti=off
ifneq ($(TARGET_BUILD_VARIANT),user)
# SELinux enforcing. OPENUI_SELINUX_PERMISSIVE=true in the build environment gives a permissive
# debug image (also in recovery).
ifeq ($(OPENUI_SELINUX_PERMISSIVE),true)
BOARD_KERNEL_CMDLINE += androidboot.selinux=permissive
endif
# No rate limit on /dev/kmsg: with it the messages of init and ueventd are lost from dmesg and from
# pstore, the only trace of a failed boot without adb.
BOARD_KERNEL_CMDLINE += printk.devkmsg=on
# Everything goes to the consoles: init.qcom.sh lowers console_loglevel to 4 in late_start, and the
# pstore console would lose the INFO lines of init. There is no serial console to slow down.
BOARD_KERNEL_CMDLINE += ignore_loglevel
endif

# Static partitions. product and system_ext live inside system.
BOARD_FLASH_BLOCK_SIZE := 262144
BOARD_BOOTIMAGE_PARTITION_SIZE := 134217728
BOARD_RECOVERYIMAGE_PARTITION_SIZE := 134217728
BOARD_DTBOIMG_PARTITION_SIZE := 33554432
# Built from TARGET_KERNEL_DTBO in device/xiaomi/tucana-kernel/build/tasks/kernel.mk.
BOARD_PREBUILT_DTBOIMAGE := $(OUT_DIR)/target/product/tucana/obj/KERNEL_DTBO/dtbo-raw.img
BOARD_INCLUDE_RECOVERY_DTBO := true
BOARD_CACHEIMAGE_PARTITION_SIZE := 402653184
BOARD_SYSTEMIMAGE_PARTITION_SIZE := 4831838208
BOARD_VENDORIMAGE_PARTITION_SIZE := 2147483648
BOARD_CACHEIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_SYSTEMIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_VENDORIMAGE_FILE_SYSTEM_TYPE := ext4
BOARD_USERDATAIMAGE_FILE_SYSTEM_TYPE := f2fs
TARGET_COPY_OUT_VENDOR := vendor
TARGET_USERIMAGES_USE_EXT4 := true
TARGET_USERIMAGES_USE_F2FS := true
BOARD_USES_METADATA_PARTITION := true

# AVB: a single vbmeta. Without A/B the recovery is not chained in it and needs its own
# BOARD_AVB_RECOVERY_*. Debug builds turn verification off (flags 2) and use the public test key.
# User builds verify, with the private key (RSA 4096, PEM) that OPENUI_AVB_KEY_PATH points to in the
# build environment.
BOARD_AVB_ENABLE := true
ifneq ($(TARGET_BUILD_VARIANT),user)
BOARD_AVB_MAKE_VBMETA_IMAGE_ARGS += --flags 2
BOARD_AVB_RECOVERY_KEY_PATH := external/avb/test/data/testkey_rsa4096.pem
else
ifeq ($(wildcard $(OPENUI_AVB_KEY_PATH)),)
$(error A user build of tucana needs its own AVB key: set OPENUI_AVB_KEY_PATH to an RSA 4096 private key in PEM format)
endif
BOARD_AVB_ALGORITHM := SHA256_RSA4096
BOARD_AVB_KEY_PATH := $(OPENUI_AVB_KEY_PATH)
BOARD_AVB_RECOVERY_KEY_PATH := $(OPENUI_AVB_KEY_PATH)
endif
BOARD_AVB_RECOVERY_ALGORITHM := SHA256_RSA4096
BOARD_AVB_RECOVERY_ROLLBACK_INDEX := 1
BOARD_AVB_RECOVERY_ROLLBACK_INDEX_LOCATION := 1

# AOSP recovery with our own fstab.
TARGET_RECOVERY_FSTAB := $(DEVICE_PATH)/rootdir/etc/recovery.fstab
TARGET_RECOVERY_PIXEL_FORMAT := RGBX_8888

# 1080x2340 panel: 440, as in stock. It sets ro.sf.lcd_density and selects the xxhdpi resources and
# the 18x32 font of the recovery.
TARGET_SCREEN_DENSITY := 440

# Of the stock vendor blobs; without it ro.vendor.build.security_patch is empty.
VENDOR_SECURITY_PATCH := 2022-08-01
# qcrild of MIUI; without it the QSSI builds the rild of AOSP.
ENABLE_VENDOR_RIL_SERVICE := true

# VINTF: target-level 5 with kernel level 5. Level 7 is not possible with a 4.14 kernel: from
# Android 13 on assemble_vintf refuses an explicit kernel level in the manifest, and level 7 only
# has 5.10 and 5.15 kernel requirements.
DEVICE_MANIFEST_FILE := $(DEVICE_PATH)/configs/vintf/manifest.xml
# QTI framework matrix (vendor.qti HALs that the vendor may offer) plus ours, and QTI device matrix
# (what the vendor asks of the system), as in sm6150.mk.
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += vendor/qcom/opensource/core-utils/vendor_framework_compatibility_matrix.xml
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += $(DEVICE_PATH)/configs/vintf/framework_compatibility_matrix.xml
DEVICE_MATRIX_FILE := device/qcom/common/compatibility_matrix.xml

# Display: hardware/qcom/display is LineageOS' sm8150 tree. Its options are soong variables
# (qtidisplay), with the values that LA.UM uses for sm6150 (config/display-board.mk). udfps
# (FOD_ZPOS) stays off: the kernel does not expose the z-order of the FOD layer.
SOONG_CONFIG_NAMESPACES += qtidisplay
SOONG_CONFIG_qtidisplay += drmpp gralloc4 wide_color
SOONG_CONFIG_qtidisplay_drmpp := true
SOONG_CONFIG_qtidisplay_gralloc4 := true
SOONG_CONFIG_qtidisplay_wide_color := true

# Turnip, the open-source Vulkan driver, over KGSL (external/mesa).
BOARD_MESA3D_USES_MESON_BUILD := true
BOARD_MESA3D_VULKAN_DRIVERS := freedreno
BOARD_MESA3D_MESON_ARGS := -Dfreedreno-kmds=kgsl -Dgbm=disabled

# tucana uses FBE with wrapped keys (fstab.default). Without hardware FDE vold does not ask for
# libcryptfs_hw, whose interface vendor.qti.hardware.cryptfshw@1.0 is not in the tree.
TARGET_HW_DISK_ENCRYPTION := false
TARGET_HW_DISK_ENCRYPTION_PERF := false

# No OMX video: hardware video goes through Codec2 (hal/codec2, device.mk). Switch of our fork of
# hardware/qcom/media.
TARGET_DISABLE_OMX_VIDEO := true

# Open-source Wi-Fi stack (WCN3980 / qcacld-3.0 over /dev/wlan, AIDL Wifi/Supplicant/Hostapd).
BOARD_WLAN_DEVICE := qcwcn
BOARD_HOSTAPD_DRIVER := NL80211
BOARD_HOSTAPD_PRIVATE_LIB := lib_driver_cmd_$(BOARD_WLAN_DEVICE)
BOARD_WPA_SUPPLICANT_DRIVER := NL80211
BOARD_WPA_SUPPLICANT_PRIVATE_LIB := lib_driver_cmd_$(BOARD_WLAN_DEVICE)
WIFI_DRIVER_DEFAULT := qca_cld3
WIFI_DRIVER_STATE_CTRL_PARAM := "/dev/wlan"
WIFI_DRIVER_STATE_OFF := "OFF"
WIFI_DRIVER_STATE_ON := "ON"
WIFI_HIDL_FEATURE_AWARE := true
WIFI_HIDL_FEATURE_DUAL_INTERFACE := true
WIFI_HIDL_UNIFIED_SUPPLICANT_SERVICE_RC_ENTRY := true
WPA_SUPPLICANT_VERSION := VER_0_8_X

# SELinux. system_ext and product: the policy of QTI in the QSSI. vendor: the directories of
# sepolicy_vndr are listed here because its SEPolicy.mk repeats the platform policy of the QSSI.
# The test directories of debug builds are left out.
TARGET_SEPOLICY_DIR := msmsteppe
include device/qcom/sepolicy/SEPolicy.mk
BOARD_VENDOR_SEPOLICY_DIRS += \
    device/qcom/sepolicy_vndr/generic/vendor/common \
    device/qcom/sepolicy_vndr/generic/vendor/common/attribute \
    device/qcom/sepolicy_vndr/generic/vendor/msmsteppe \
    device/qcom/sepolicy_vndr/qva/vendor/ssg \
    device/qcom/sepolicy_vndr/qva/vendor/common \
    device/qcom/sepolicy_vndr/qva/vendor/msmsteppe \
    $(DEVICE_PATH)/sepolicy/vendor

# The name, the model number and the heap of each variant, set by init at boot.
$(call soong_config_set,libinit,vendor_init_lib,libinit_tucana)

-include vendor/sony/dolby/BoardConfigDolby.mk

BUILD_BROKEN_USES_BUILD_COPY_HEADERS := true
BUILD_BROKEN_DUP_RULES := true
BUILD_BROKEN_ELF_PREBUILT_PRODUCT_COPY_FILES := true
