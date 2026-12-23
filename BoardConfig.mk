# OpenUI, tucana (sm6150 / SDMMAGPIE). Particiones: las de la GPT de la MIUI R, que no se toca nunca.
DEVICE_PATH := device/xiaomi/tucana

# Arquitectura
TARGET_ARCH := arm64
TARGET_ARCH_VARIANT := armv8-2a-dotprod
TARGET_CPU_ABI := arm64-v8a
TARGET_CPU_VARIANT := cortex-a55
TARGET_2ND_ARCH := arm
TARGET_2ND_ARCH_VARIANT := armv8-2a
TARGET_2ND_CPU_ABI := armeabi-v7a
TARGET_2ND_CPU_ABI2 := armeabi
TARGET_2ND_CPU_VARIANT := cortex-a55

# Plataforma
TARGET_BOARD_PLATFORM := sm6150
TARGET_BOOTLOADER_BOARD_NAME := sm6150
TARGET_NO_BOOTLOADER := true
AB_OTA_UPDATER := false

# Kernel, compilado dentro de m (DV16; device/xiaomi/tucana-kernel)
TARGET_KERNEL_SOURCE := kernel/xiaomi/tucana
TARGET_KERNEL_CONFIG := vendor/sdmsteppe-perf_defconfig vendor/tucana.config
TARGET_KERNEL_DTB := qcom/sdmmagpie.dtb
TARGET_KERNEL_DTBO := qcom/tucana-sdmmagpie-overlay.dtbo
# OpenUI (H4, h4-2a; kernel step 27a, D7): the 30 signed modules of techpack/audio go to
# /vendor/lib/modules. boot.img and vendor.img must come from the same build: the signing key is
# the one of that kernel build. Wi-Fi as a module comes with step 28 (D8).
# h4-3a: plus snd-soc-tfa98xx.ko, the speaker amplifier (sound/soc/codecs, CONFIG_SND_SOC_TFA98XX=m
# in tucana.config): 31 in all.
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
# modules.load: the 27 that tucana needs, dependencies first (build/make writes them in this order;
# their dependency closure is these same 27). Nothing loads them at boot: init.target.rc runs
# modprobe on this list only when asked to. Left out, installed but not loaded: pinctrl_wcd, usf,
# wcd_spi and wglink, which nothing on tucana uses. machine_dlkm imports symbols of wcd934x,
# wsa881x and wsa_macro, so those load although the board has no such hardware.
# No file_contexts entry for /vendor/lib/modules: vendor_modprobe may only load vendor_file.
# h4-3a: snd-soc-tfa98xx (TFA9874 speaker amplifier, i2c-2 0x34) goes right before machine_dlkm
# and has to stay before it: machine_dlkm gives PRI_MI2S_RX the amplifier as codec only if its
# I2C driver is already bound when the card is put together, and falls back to the stub codec
# otherwise. Nothing imports its symbols, so taking this one line out is the way back to the stub.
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
# h5b: /vendor/lib/modules/modules.options, read by the modprobe of init.target.rc (libmodprobe takes
# it from the directory of the --all list). Today only the daily AMPGAIN cap of the speaker
# amplifier, 22 instead of the driver default 11; see the file.
BOARD_VENDOR_KERNEL_MODULES_OPTIONS_FILE := $(DEVICE_PATH)/configs/modules.options

# OpenUI (H4, h4-3b): the audio HAL of CLO (vendor/qcom/opensource/audio-hal/primary-hal), built as
# audio.primary.sm6150. Its msmsteppe.mk is NOT inherited (it brings kernel module names, HIDL 2.0-6.0
# packages and properties of the QTI reference board); what the HAL does is chosen at run time by the
# vendor.audio.feature.* properties of device.mk. Only two build switches:
#   BOARD_USES_ALSA_AUDIO              without it hal/Android.mk defines nothing.
#   AUDIO_FEATURE_ENABLED_INSTANCE_ID  adds instance_id to acdb_audio_cal_cfg_t, the structure the HAL
#                                      hands to libacdbloader. MIUI's loader (h4-3c) was built with it
#                                      (msmsteppe.mk); it changes nothing while there is no loader.
# Left unset on purpose: AUDIO_FEATURE_ENABLED_DLKM (asks for audio_kernel_headers, which only CLO's
# kernel build defines; the UAPI headers come from KERNEL_OBJ/usr, tucana-kernel/build/tasks/kernel.mk),
# BOARD_SUPPORTS_SOUND_TRIGGER, DYNAMIC_LOG, QAP, PM_SUPPORT, AHAL_EXT, EXT_HDMI (closed libraries),
# EXTENDED_COMPRESS_FORMAT, GEF, FM_TUNER_EXT, GKI.
BOARD_USES_ALSA_AUDIO := true
AUDIO_FEATURE_ENABLED_INSTANCE_ID := true

# OpenUI (H4, h4-3c): the audio service, and with it the HAL it loads, in 64 bits.
# hardware/interfaces/audio/common/all-versions/default/service/Android.bp builds
# android.hardware.audio.service with compile_multilib "prefer32" unless this variable is set, and
# then "64": the same /vendor/bin/hw/android.hardware.audio.service and the same .rc, a 64-bit ELF.
# Everything it loads was already built for arm64 next to the 32-bit copy and is in /vendor/lib64:
# android.hardware.audio@7.1-impl, android.hardware.audio.effect@7.0-impl, audio.primary.sm6150,
# audio.primary.default (the stub), audio.r_submix.default, libsndmonitor and the soundfx
# libraries of audio_effects.xml. MIUI ran it in 32 bits; nothing of ours needs that, and the
# ACDB loader of MIUI exists in both (proprietary-files.txt takes the 64-bit one).
$(call soong_config_set_bool,android_hardware_audio,run_64bit,true)

# boot.img v2 con el dtb dentro; sin offsets propios (V2). Ramdisk en gzip: el kernel no tiene RD_LZ4.
BOARD_KERNEL_BASE := 0x00000000
BOARD_KERNEL_PAGESIZE := 4096
BOARD_KERNEL_IMAGE_NAME := Image.gz
BOARD_KERNEL_SEPARATED_DTBO := true
BOARD_INCLUDE_DTB_IN_BOOTIMG := true
BOARD_BOOTIMG_HEADER_VERSION := 2
BOARD_MKBOOTIMG_ARGS := --header_version $(BOARD_BOOTIMG_HEADER_VERSION)

# Cmdline de stock sin buildvariant, mas boot_devices: con K2, /dev/block/by-name solo existe para el
# dispositivo de arranque, y el ABL de tucana no lo manda.
BOARD_KERNEL_CMDLINE := androidboot.hardware=qcom androidboot.memcg=1 lpm_levels.sleep_disabled=1
BOARD_KERNEL_CMDLINE += video=vfb:640x400,bpp=32,memsize=3072000 msm_rtb.filter=0x237
BOARD_KERNEL_CMDLINE += service_locator.enable=1 swiotlb=1 androidboot.usbcontroller=a600000.dwc3
BOARD_KERNEL_CMDLINE += loop.max_part=7 androidboot.boot_devices=soc/1d84000.ufshc
ifneq ($(TARGET_BUILD_VARIANT),user)
# OpenUI (S6, h3-5): SELinux enforcing. OPENUI_SELINUX_PERMISSIVE=true in the build environment brings
# back a permissive userdebug image, for debugging (it also applies to recovery and R1).
ifeq ($(OPENUI_SELINUX_PERMISSIVE),true)
BOARD_KERNEL_CMDLINE += androidboot.selinux=permissive
endif
# Sin el limite de /dev/kmsg (10 lineas cada 5 s por fichero abierto): si no, init y ueventd se quedan sin
# registro en dmesg y en pstore, que es lo unico que queda de un arranque fallido sin adb (R1).
BOARD_KERNEL_CMDLINE += printk.devkmsg=on
# Y todo a las consolas, sea cual sea el console_loglevel: init.qcom.sh lo baja a 4 en late_start, y sin esto
# la consola de pstore pierde las lineas INFO de init ("starting service", "exited with status") justo
# cuando empiezan a fallar servicios. No hay consola serie ni fbcon (tty0 va sobre dummycon): no cuesta nada.
BOARD_KERNEL_CMDLINE += ignore_loglevel
# bpfloader rc without reboot_on_failure (Connectivity fork), kept as a safety net: a bpfloader
# failure lets the boot go on with adb instead of a reboot loop (V12). Programs load since kernel
# step 24.
$(call soong_config_set_bool,openui,bpfloader_no_reboot,true)
endif

# Particiones estaticas (DV15 hasta la medida de B1). product y system_ext, dentro de system.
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

# AVB: un solo vbmeta; en desarrollo, flags 2 y claves de prueba (DV18). En no A/B la recovery no se
# encadena en vbmeta y necesita sus propias BOARD_AVB_RECOVERY_*.
BOARD_AVB_ENABLE := true
BOARD_AVB_MAKE_VBMETA_IMAGE_ARGS += --flags 2
BOARD_AVB_RECOVERY_KEY_PATH := external/avb/test/data/testkey_rsa4096.pem
BOARD_AVB_RECOVERY_ALGORITHM := SHA256_RSA4096
BOARD_AVB_RECOVERY_ROLLBACK_INDEX := 1
BOARD_AVB_RECOVERY_ROLLBACK_INDEX_LOCATION := 1

# Recovery de AOSP con fstab propio (el de LineageOS lleva avb=vbmeta_system, que tucana no tiene).
TARGET_RECOVERY_FSTAB := $(DEVICE_PATH)/rootdir/etc/recovery.fstab
TARGET_RECOVERY_PIXEL_FORMAT := RGBX_8888

# Panel de 1080x2340: 440, como la MIUI de stock (ro.sf.lcd_density de su system) y LineageOS. Da
# ro.sf.lcd_density y elige los recursos xxhdpi y la fuente 18x32 de la recovery.
TARGET_SCREEN_DENSITY := 440

# Vendor de la MIUI R: sin ella ro.vendor.build.security_patch queda vacia.
VENDOR_SECURITY_PATCH := 2022-08-01
# qcrild de la MIUI; sin ella el QSSI compila el rild de AOSP.
ENABLE_VENDOR_RIL_SERVICE := true

# VINTF (DV14, h4-4m): target-level 6 with kernel level 5. Level 7 is not possible with the 4.14:
# from T on, assemble_vintf refuses an explicit kernel level in the manifest
# (kEnforceDeviceManifestNoKernelLevel) and level 7 only has 5.10/5.15 kernel requirements.
# QTI framework matrix plus ours, when there is a HAL.
DEVICE_MANIFEST_FILE := $(DEVICE_PATH)/configs/vintf/manifest.xml
# Matriz de framework de QTI (HAL vendor.qti que puede ofrecer el vendor) y matriz de device de QTI
# (lo que el vendor pide al system), como sm6150.mk. La de vendor-common repite los mismos HAL.
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += vendor/qcom/opensource/core-utils/vendor_framework_compatibility_matrix.xml
DEVICE_FRAMEWORK_COMPATIBILITY_MATRIX_FILE += $(DEVICE_PATH)/configs/vintf/framework_compatibility_matrix.xml
DEVICE_MATRIX_FILE := device/qcom/common/compatibility_matrix.xml

# Pantalla (DV19, V7, V8): hardware/qcom/display es el arbol sm8150 de LineageOS, en Android.bp. Sus
# opciones son variables de soong (qtidisplay); los valores, los de LA.UM para sm6150
# (config/display-board.mk). udfps (FOD_ZPOS) sigue apagada hasta que el kernel exponga el z-order
# de la capa del FOD.
SOONG_CONFIG_NAMESPACES += qtidisplay
SOONG_CONFIG_qtidisplay += drmpp gralloc4 wide_color
SOONG_CONFIG_qtidisplay_drmpp := true
SOONG_CONFIG_qtidisplay_gralloc4 := true
SOONG_CONFIG_qtidisplay_wide_color := true

# Cifrado (V12): tucana usa FBE con wrappedkey (fstab.default). Sin FDE por hardware, vold no pide
# libcryptfs_hw, cuya interfaz vendor.qti.hardware.cryptfshw@1.0 no esta en el arbol.
TARGET_HW_DISK_ENCRYPTION := false
TARGET_HW_DISK_ENCRYPTION_PERF := false

# Video OMX (V6, V7): fuera hasta tener libqdMetaData de vendor y los blobs de video (libMpeg4SwEncoder).
# Interruptor propio del fork hardware/qcom/media. Desde h5a se queda: el video por hardware va por
# Codec2 (hal/codec2, device.mk), no por OMX.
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

# SELinux (V11). system_ext y product: la de QTI del QSSI. vendor: los directorios de sepolicy_vndr
# (fork de LA.UM) desde aqui, sin su SEPolicy.mk, que repite la politica de plataforma del QSSI.
# Sin los directorios de test de userdebug.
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

BUILD_BROKEN_USES_BUILD_COPY_HEADERS := true
BUILD_BROKEN_DUP_RULES := true
