# Launched with Android 9 (API 28): hwservicemanager and retrofit are allowed.
$(call inherit-product, $(SRC_TARGET_DIR)/product/product_launched_with_p.mk)

# A single fstab: the bootloader of tucana passes androidboot.fstab_suffix=default.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rootdir/etc/fstab.default:$(TARGET_COPY_OUT_RAMDISK)/fstab.default \
    $(LOCAL_PATH)/rootdir/etc/fstab.default:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.default

# init.qcom.rc (device/qcom/common) imports /vendor/etc/init/hw/init.target.rc.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rootdir/etc/init.target.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.target.rc

# adb in the recovery even if its interface does not start (debug builds).
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rootdir/etc/init.recovery.adb.rc:$(TARGET_COPY_OUT_RECOVERY)/root/system/etc/init/init.recovery.adb.rc

# PRODUCT_ENABLE_UFFD_GC (ART's userfaultfd GC) is set in openui_tucana.mk: as a single-value
# variable of an inherited makefile it would lose to default_art_config.mk.

# Keymaster and gatekeeper of QTI (stock blobs) with qseecomd and the km4 TA, declared in
# configs/vintf/manifest.xml. keystore2 uses the keymaster through km_compat.
# keystore2 picks the strategy of the boot level key by the keymaster version, and it must not
# change once in use (boot_level_keys.rs): fixed to the one of 4.0, so that a move to 4.1 does not
# need a format.
PRODUCT_VENDOR_PROPERTIES += \
    ro.keystore.boot_level_key.strategy=TRUSTED_ENVIRONMENT:MAX_USES_PER_BOOT
# Hardware keystore feature of keymaster 4.0.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/permissions/android.hardware.hardware_keystore.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.hardware_keystore.xml

# NetBpfLoad (patch of LineageOS in our Connectivity fork) and the platform bpfloader see the kernel
# as 5.4.299: the kernel has a backport of the 5.10 BPF, but with 5.10 the platform bpfloader would
# require programs that the backport does not have. In product, as in LineageOS.
PRODUCT_PRODUCT_PROPERTIES += \
    ro.bpf.kver_override=5.4.299

# schedtune for the 4.14 kernel (no uclamp). libprocessgroup mounts /dev/stune from the vendor
# cgroups.json, init.target.rc creates its groups, and the vendor task profiles add a schedtune
# group to the cpu ones (a vendor profile replaces the actions of the system profile of the same
# name, so the cpu action is repeated).
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/cgroups.json:$(TARGET_COPY_OUT_VENDOR)/etc/cgroups.json \
    $(LOCAL_PATH)/configs/task_profiles.json:$(TARGET_COPY_OUT_VENDOR)/etc/task_profiles.json

# RescueParty can end in the recovery asking to wipe /data. Off in debug builds only, where a crash
# loop is something to look at with adb.
ifneq ($(TARGET_BUILD_VARIANT),user)
PRODUCT_SYSTEM_PROPERTIES += \
    persist.sys.disable_rescue=true
endif

PRODUCT_SYSTEM_PROPERTIES += \
    ro.surface_flinger.supports_background_blur=1 \
    ro.sf.blurs_are_expensive=0 \
    persist.sys.sf.disable_blurs=0 \
    debug.renderengine.blur_algorithm=kawase2

# The background dexopt keeps SystemUI fully compiled (PRODUCT_DEXPREOPT_SPEED_APPS in
# openui_tucana.mk) instead of recompiling it with a profile.
PRODUCT_SYSTEM_PROPERTIES += \
    dalvik.vm.systemuicompilerfilter=speed

# Heap of a phone with 6 GB: the values of phone-xhdpi-6144-dalvik-heap.mk; libinit raises three of
# them with 8 GB. Set with "=" to win over
# the ones of a 1 GB phone that device/qcom/qssi/common64.mk inherits, which are set with "?=".
PRODUCT_VENDOR_PROPERTIES += \
    dalvik.vm.heapstartsize=16m \
    dalvik.vm.heapgrowthlimit=256m \
    dalvik.vm.heapsize=512m \
    dalvik.vm.heaptargetutilization=0.5 \
    dalvik.vm.heapminfree=8m \
    dalvik.vm.heapmaxfree=32m

# Time SurfaceFlinger has to compose a frame. By default it is a single vsync for its own work and
# the GPU's, and a frame with blur does not fit: while the GPU composes, start 27.6 ms before.
PRODUCT_SYSTEM_PROPERTIES += \
    debug.sf.use_phase_offsets_as_durations=1 \
    debug.sf.early.sf.duration=27600000 \
    debug.sf.early.app.duration=16600000 \
    debug.sf.earlyGl.sf.duration=27600000 \
    debug.sf.earlyGl.app.duration=16600000

# persist.backup.ntpServer (device/qcom/qssi/common64.mk) is a system property read by
# system_server. From vendor/build.prop vendor_init cannot set it (default_prop, neverallow outside
# init), and vendor cannot label a name that is not of vendor.
PRODUCT_VENDOR_PROPERTY_BLACKLIST += persist.backup.ntpServer
PRODUCT_SYSTEM_PROPERTIES += \
    persist.backup.ntpServer=0.pool.ntp.org

# With API 28 vold would use format 1 of dm-default-key, and /data would not mount.
PRODUCT_VENDOR_PROPERTIES += \
    ro.crypto.dm_default_key.options_format.version=2

# init.qcom.usb.rc sets sys.usb.controller and sys.usb.configfs from vendor.usb.controller; without
# it the configfs gadget is not bound to the UDC. In debug builds init.qcom.usb.sh picks a diag
# composition if persist.vendor.usb.config is empty: adb keeps the one of AOSP.
PRODUCT_VENDOR_PROPERTIES += \
    vendor.usb.controller=a600000.dwc3 \
    persist.vendor.usb.config=adb

# Own USB HAL (hal/usb): IUsb V3, from the AOSP example, over /sys/class/dual_role_usb. The kernel
# does not have the typec class that CLO's usb@1.2-service-qti reads. The gadget has no HAL:
# UsbHandlerLegacy with init.qcom.usb.rc. Without usb.host UsbHostManager is not created (no OTG and
# no USB audio).
PRODUCT_PACKAGES += \
    android.hardware.usb-service.tucana
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.usb.accessory.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.accessory.xml \
    frameworks/native/data/etc/android.hardware.usb.host.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.usb.host.xml

# Own-source Health AIDL V4 HAL (hal/health): waits for battery/capacity, fixes Qualcomm
# current_now sign convention (positive=charging), exposes UFS health/disk stats and charger mode.
PRODUCT_PACKAGES += \
    android.hardware.health-service.tucana \
    charger_res_images_vendor

# Own-source ConsumerIR AIDL V1 HAL (hal/ir) over /dev/ir_spi (1.92 MHz SPI bitstream).
PRODUCT_PACKAGES += \
    android.hardware.ir-service.tucana
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.consumerir.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.consumerir.xml

# Own-source GNSS AIDL V6 HAL (hal/gnss) talking directly to modem QMI LOC v2 over QRTR.
PRODUCT_PACKAGES += \
    android.hardware.gnss-service.tucana
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.location.gps.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.location.gps.xml \
    $(LOCAL_PATH)/configs/gps_debug.conf:$(TARGET_COPY_OUT_VENDOR)/etc/gps_debug.conf

# Own-source DisplayFeature AIDL V1 HAL (hal/displayfeature) over DRM disp_param/doze_backlight.
PRODUCT_PACKAGES += \
    vendor.openui.displayfeature-service.tucana

# Own power HAL (hal/power): IPower V6 without ADPF and without libperfmgr. HintManagerService needs
# an IPower that returns a complete SupportInfo, or system_server crashes. Not together with
# android.hardware.power-service of vendor/qcom/opensource/power, which also declares
# IPower/default.
PRODUCT_PACKAGES += \
    android.hardware.power-service.tucana

# Own memtrack HAL (hal/memtrack): IMemtrack V1, the AOSP example with the kgsl accounting of LA.UM's
# libmemtrack. Without it dumpsys meminfo shows GL and Graphics as 0.
PRODUCT_PACKAGES += \
    android.hardware.memtrack-service.tucana

# Hardware video: own Codec2 HIDL @1.2 IComponentStore/default (hal/codec2, 64 bits) over the QTI
# store of MIUI (libqcodec2 and libC2D2, tucana-vendor.mk). The xml files only list c2.qti.*, with
# rank 256 to go before the software codecs of the APEX (512).
PRODUCT_PACKAGES += \
    vendor.openui.media.c2@1.2-service
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/media/media_codecs_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml \
    $(LOCAL_PATH)/configs/media/media_codecs_performance_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_performance_c2.xml \
    $(LOCAL_PATH)/configs/media/media_profiles_V1_0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_profiles_V1_0.xml

PRODUCT_PRODUCT_PROPERTIES += \
    debug.stagefright.c2inputsurface=-1

# Vibrator: the AIDL HAL of CLO (our fork of vendor/qcom/opensource/vibrator), IVibrator V1 over the
# drv260x:haptics input device. vibrator-vendor-product.mk is not inherited: it copies the
# excluded-input-devices.xml of CLO, with other names. Ours keeps InputManager away from
# drv260x:haptics, so that only the HAL opens it.
PRODUCT_PACKAGES += \
    vendor.qti.hardware.vibrator.service
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/excluded-input-devices.xml:$(TARGET_COPY_OUT_VENDOR)/etc/excluded-input-devices.xml

# Thermal: the HIDL 2.0 HAL of CLO (our fork of vendor/qcom/opensource/thermal-hal), with xo_therm
# as skin and the thresholds of the battery of tucana. The matrix of target-level 5 asks for thermal
# 2.0. It only informs the framework: the thermal zones of the kernel do the mitigation.
PRODUCT_PACKAGES += \
    android.hardware.thermal@2.0-service.qti

# HIDL audio service of AOSP, 64-bit libraries only (:64), with r_submix and the stub of libhardware
# (audio.primary.default) as fallback. Without an audio HAL audioserver crashes in a loop.
# handheld_vendor.mk also lists audio.primary.default: overridden in poda32/ and brought back here
# as :64. The policy files are prebuilt_etc of a soong_namespace: if it is not added, the build skips
# them without an error.
PRODUCT_SOONG_NAMESPACES += frameworks/av/services/audiopolicy/config
PRODUCT_PACKAGES += \
    android.hardware.audio.service \
    android.hardware.audio@7.1-impl:64 \
    android.hardware.audio.effect@7.0-impl:64 \
    audio.primary.default:64 \
    audio.r_submix.default:64 \
    r_submix_audio_policy_configuration.xml \
    audio_policy_volumes.xml \
    default_volume_tables.xml \
    surround_sound_configuration_5_0.xml

# The audio HAL, audio.primary.sm6150 (primary-hal of CLO, see BoardConfig.mk), next to the stub.
# hw_get_module() tries ro.hardware.audio.primary first and ro.board.platform (sm6150) last: with
# the first one unset the real HAL is loaded, and init.target.rc sets it to "default" (the stub)
# when the audio of the kernel is off or when persist.vendor.openui.audio_hal_stub=1.
#   - libsndmonitor: dlopen()ed by the HAL (snd_mon feature) to follow the state of the card and
#     of the ADSP through /proc/asound.
#   - mixer_paths_idp.xml and audio_platform_info_intcodec.xml: the names the HAL looks for with
#     the card "sm6150-idp-snd-card". Generated from the ones of CLO: configs/audio/tools.
#     mixer_paths_idp_acdb.xml is the one it loads instead in a boot with the calibration: the
#     same file without the capture gain of the microphone paths, and with the earpiece gain
#     of stock (G_6_DB) in the handset path.
#   - primary_audio_policy_configuration.xml: ours instead of the generic one of AOSP; the reasons
#     are in the file. The volume tables are the generic ones.
# Level: ampgain_cap of the amplifier driver is 255 (configs/modules.options). The HAL adds its own
# attenuation (speaker guard, hal/audio_hw.c), and forces one with a cap above 31 unless the full
# ACDB is loaded and the VI feedback is running.
#   persist.vendor.openui.spk_guard_db: 0 to 60 dB, without the ACDB.
#   persist.vendor.openui.guard_acdb_{spk,ear,hph}_db: 0 to 60 dB, default 0, with the ACDB, read
#   once per boot (init.target.rc); any other output stays at 60 dB.
# Calibration: libacdbloader and the .acdb files are stock blobs (proprietary-files.txt). The HAL
# loads them unless persist.vendor.openui.audio_acdb=0.
PRODUCT_PACKAGES += \
    audio.primary.sm6150:64 \
    libsndmonitor:64
# stagefright plays a file through AudioFlinger from the shell ("stagefright -a -o x.wav"), to check
# the audio path. Debug builds only.
PRODUCT_PACKAGES_DEBUG += \
    stagefright
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/audio/mixer_paths_idp.xml:$(TARGET_COPY_OUT_VENDOR)/etc/mixer_paths_idp.xml \
    $(LOCAL_PATH)/configs/audio/mixer_paths_idp_acdb.xml:$(TARGET_COPY_OUT_VENDOR)/etc/mixer_paths_idp_acdb.xml \
    $(LOCAL_PATH)/configs/audio/audio_platform_info_intcodec.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_platform_info_intcodec.xml \
    $(LOCAL_PATH)/configs/audio/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/bluetooth_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration.xml \
    $(LOCAL_PATH)/configs/audio/primary_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/primary_audio_policy_configuration.xml
# Key layout of the headset buttons (input device "sm6150-idp-snd-card Button Jack").
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/keylayout/sm6150-idp-snd-card_Button_Jack.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/sm6150-idp-snd-card_Button_Jack.kl
# Features of the HAL, read at run time (audio_extn_feature_init; a missing one counts as false).
# No speaker protection of the HAL, no TFA extension of CLO (for other NXP amplifiers), no WSA881x
# and no VBAT.
# deepbuffer_as_primary: the only output of the policy has the PRIMARY flag alone, which the HAL
# maps to the low latency front end (pcm 13, MultiMedia5). With this property it uses the deep
# buffer one (pcm 0, MultiMedia1).
PRODUCT_VENDOR_PROPERTIES += \
    vendor.audio.feature.deepbuffer_as_primary.enable=true \
    vendor.audio.feature.snd_mon.enable=true \
    vendor.audio.feature.spkr_prot.enable=false \
    vendor.audio.spkr_prot.tx.sampling_rate=48000 \
    vendor.audio.feature.external_speaker_tfa.enable=false \
    vendor.audio.feature.external_speaker.enable=false \
    vendor.audio.feature.wsa.enable=false \
    vendor.audio.feature.vbat.enable=false \
    vendor.audio.feature.compress_in.enable=false \
    vendor.audio.feature.compr_cap.enable=false \
    vendor.audio.feature.fm.enable=false \
    vendor.audio.feature.hfp.enable=false \
    vendor.audio.feature.keep_alive.enable=false \
    vendor.audio.feature.fluence.enable=true \
    vendor.audio.feature.multi_voice_session.enable=true \
    vendor.audio.feature.incall_music.enable=true \
    persist.vendor.audio.fluence.speaker=true \
    persist.vendor.audio.fluence.voicecall=true \
    persist.vendor.audio.fluence.voicecomm=true \
    persist.vendor.audio.fluence.voicerec=false \
    ro.config.vc_call_vol_steps=11
# AudioService sends the display rotation to the audio HAL only with this. The HAL keeps its optional
# stereo with the earpiece (persist.vendor.openui.stereo_ear) to landscape.
PRODUCT_VENDOR_PROPERTIES += \
    ro.audio.monitorRotation=true

# Color modes of libsdm-color: accurate sRGB and Display P3 (143261696), and their enhanced versions,
# which are the default (2).
PRODUCT_SYSTEM_PROPERTIES += \
    persist.sys.sf.native_mode=2
PRODUCT_VENDOR_PROPERTIES += \
    ro.surface_flinger.has_wide_color_display=true \
    ro.surface_flinger.wcg_composition_dataspace=143261696

# Display: AOSP composer 2.4 in passthrough, which loads hwcomposer.qcom; mapper, allocator and
# gralloc of hardware/qcom/display. libsdedrm.so, which the HWC opens at start, is a stock blob.
# hwcomposer.qcom and libdisplayconfig.qti only in 64 bits, where the composer service loads them.
# The mappers, libqdMetaData, libgralloc.qti and gralloc.qcom keep both copies: 32-bit apps map
# buffers through the 32-bit mapper, and the 32-bit Adreno opens gralloc.qcom with
# hw_get_module("gralloc").
PRODUCT_PACKAGES += \
    android.hardware.graphics.composer@2.4-service \
    android.hardware.graphics.mapper@3.0-impl-qti-display \
    android.hardware.graphics.mapper@4.0-impl-qti-display \
    vendor.qti.hardware.display.allocator-service \
    gralloc.qcom \
    hwcomposer.qcom:64 \
    libsdm-color:64 \
    libqdMetaData \
    libgralloc.qti \
    libdisplayconfig.qti:64

# GPU: the Adreno driver for OpenGL ES, and Turnip (external/mesa) for Vulkan 1.3. The EGL loader only
# looks for libEGL_<ro.hardware.egl>.so in /vendor/lib*/egl, and the Vulkan loader for
# hw/vulkan.<ro.hardware.vulkan>.so. vulkan.adreno (Vulkan 1.1) stays installed as a fallback.
PRODUCT_PACKAGES += \
    vulkan.freedreno
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.egl=adreno \
    ro.hardware.vulkan=freedreno \
    ro.opengles.version=196610 \
    debug.renderengine.backend=skiaglthreaded

# Telephony, RIL, CNE, DPM and IMS (dual SIM QCRIL, VoLTE, VoWiFi, ViLTE). SystemUI, Settings and
# TeleService ask for com.qti.extphone.extphonelib, and TeleService and Telecom for ims-ext-common,
# as a mandatory uses-library; device/qcom/common/base.mk, the only one that adds them, is not
# inherited.
PRODUCT_PACKAGES += \
    Dialer \
    Stk \
    CarrierConfigOverlayTucana \
    TelephonyOverlayTucana \
    CneApp_libvndfwk_detect_jni_symlink \
    libgui_shim_ims \
    libjson:64 \
    libril:64 \
    extphonelib \
    extphonelib-product \
    extphonelib.xml \
    extphonelib_product.xml \
    ims-ext-common-tucana \
    ims_ext_common_tucana.xml \
    qspa_default.rc \
    qspa_system.rc \
    qti-telephony-hidl-wrapper \
    qti-telephony-hidl-wrapper-prd \
    qti_telephony_hidl_wrapper.xml \
    qti_telephony_hidl_wrapper_prd.xml \
    qti-telephony-utils \
    qti-telephony-utils-prd \
    qti_telephony_utils.xml \
    qti_telephony_utils_prd.xml \
    telephony-ext

PRODUCT_BOOT_JARS += \
    telephony-ext \
    tcmclient

PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/permissions/privapp-permissions-qti.xml:$(TARGET_COPY_OUT_SYSTEM_EXT)/etc/permissions/privapp-permissions-qti.xml \
    $(LOCAL_PATH)/configs/permissions/qti_whitelist.xml:$(TARGET_COPY_OUT_SYSTEM_EXT)/etc/sysconfig/qti_whitelist.xml \
    frameworks/native/data/etc/android.hardware.telephony.cdma.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.cdma.xml \
    frameworks/native/data/etc/android.hardware.telephony.gsm.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.gsm.xml \
    frameworks/native/data/etc/android.hardware.telephony.ims.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.telephony.ims.xml \
    frameworks/native/data/etc/android.software.ipsec_tunnels.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.ipsec_tunnels.xml \
    frameworks/native/data/etc/android.software.sip.voip.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.sip.voip.xml

PRODUCT_VENDOR_PROPERTIES += \
    persist.dbg.volte_avail_ovr=1 \
    persist.dbg.vt_avail_ovr=1 \
    persist.dbg.wfc_avail_ovr=1 \
    persist.radio.multisim.config=dsds \
    persist.rcs.supported=1 \
    persist.vendor.cne.feature=1 \
    persist.vendor.data.iwlan.enable=true \
    persist.vendor.data.mode=concurrent \
    persist.vendor.dpm.feature=1 \
    persist.vendor.dpm.nsrm.bkg.evt=3955 \
    persist.vendor.dpmhalservice.enable=1 \
    persist.vendor.radio.apm_sim_not_pwdn=1 \
    persist.vendor.radio.custom_ecc=1 \
    persist.vendor.radio.data_con_rprt=1 \
    persist.vendor.radio.data_ltd_sys_ind=1 \
    persist.vendor.radio.dynamic_sar=1 \
    persist.vendor.radio.enableadvancedscan=true \
    persist.vendor.radio.force_ltd_sys_ind=1 \
    persist.vendor.radio.force_on_dc=true \
    persist.vendor.radio.manual_nw_rej_ct=1 \
    persist.vendor.radio.procedure_bytes=SKIP \
    persist.vendor.radio.rat_on=combine \
    persist.vendor.radio.report_codec=1 \
    persist.vendor.radio.sib16_support=1 \
    ro.telephony.default_cdma_sub=0 \
    ro.telephony.default_network=22,22 \
    ro.vendor.qti.va_aosp.support=1 \
    telephony.lteOnCdmaDevice=1

# framework-res overlay: cutout and corner radii of tucana, as in stock for the same panel, and the
# auto-brightness curve for the tcs3701 light sensor. Static RRO in /vendor/overlay.
PRODUCT_PACKAGES += \
    FrameworksResTucana

# Settings overlay: three vibration intensity levels.
PRODUCT_PACKAGES += \
    SettingsOverlayTucana

# ipacm comes in as a dependency, but its IPACM_cfg.xml does not (ipacm_vendor_product.mk is not
# inherited).
PRODUCT_PACKAGES += \
    IPACM_cfg.xml

# hvdcp_opti with USB-PD and 30 W PPS for the genuine BM52 battery and the BQ25970 charge pump.
PRODUCT_VENDOR_PROPERTIES += \
    persist.vendor.std_pd.disallowed=0 \
    persist.vendor.pps.disallowed=0

# QRTR name service and service locator, built from source (qrtr/ and pd-mapper/). The kernel has no
# in-kernel name service: without qrtr-ns no QMI lookup resolves, and without pd-mapper the audio
# waits for the service locator. vendor.qrtr-ns is in init.qcom.rc, vendor.pd_mapper in pd-mapper.rc.
# qrtr-lookup is a debug tool that lists the registered services.
PRODUCT_PACKAGES += \
    qrtr-ns \
    qrtr-lookup \
    pd-mapper \
    rmtfs \
    tqftpserv

# sns_reg_config tells the sensors PD of the ADSP, which asks for it through "adsprpcd sensorspd",
# where its registry is; without it the PD asserts and takes the ADSP down. The firmware defines the
# keys, and no comments go inside: nothing says that its parser skips them.
#   version=1    compared with registry/sns_reg_version in persist; a different value makes the PD
#                parse every .json again.
#   file=<name>  the sysfs node of each key of the "config" block of the .json files.
#   file=output  the parsed registry, in the persist partition: the PD reads and writes it.
#   property=    two flag files of stock; nothing here creates them.
# Without file=input the firmware uses /vendor/etc/sensors/config, the stock .json files
# (proprietary-files.txt).
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/sensors/sns_reg_config:$(TARGET_COPY_OUT_VENDOR)/etc/sensors/sns_reg_config

# Own-source Sensors AIDL V3 HAL (hal/sensors) talking directly to the ADSP SSC over QRTR/QMI.
PRODUCT_PACKAGES += \
    android.hardware.sensors-service.tucana
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.sensor.accelerometer.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.accelerometer.xml \
    frameworks/native/data/etc/android.hardware.sensor.compass.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.compass.xml \
    frameworks/native/data/etc/android.hardware.sensor.gyroscope.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.gyroscope.xml \
    frameworks/native/data/etc/android.hardware.sensor.light.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.light.xml \
    frameworks/native/data/etc/android.hardware.sensor.proximity.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.proximity.xml \
    frameworks/native/data/etc/android.hardware.sensor.stepcounter.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.stepcounter.xml \
    frameworks/native/data/etc/android.hardware.sensor.stepdetector.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.sensor.stepdetector.xml

# NFC: open-source NXP SN100x NCI HAL and HIDL 1.2 service (vendor/nxp/opensource).
PRODUCT_PACKAGES += \
    vendor.nxp.hardware.nfc@2.0-service \
    nfc_nci.nqx.default.hw
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.nfc.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.xml \
    frameworks/native/data/etc/android.hardware.nfc.hce.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.hce.xml \
    frameworks/native/data/etc/android.hardware.nfc.hcef.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.nfc.hcef.xml \
    frameworks/native/data/etc/com.android.nfc_extras.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/com.android.nfc_extras.xml \
    frameworks/native/data/etc/com.nxp.mifare.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/com.nxp.mifare.xml \
    vendor/nxp/opensource/halimpl/SN100x/halimpl/libnfc-nci.conf:$(TARGET_COPY_OUT_VENDOR)/etc/libnfc-nci.conf \
    vendor/nxp/opensource/halimpl/SN100x/halimpl/libnfc-nci.conf:$(TARGET_COPY_OUT_VENDOR)/etc/libnfc-nci-NXP.conf \
    $(LOCAL_PATH)/configs/nfc/libnfc-nxp.conf:$(TARGET_COPY_OUT_VENDOR)/etc/libnfc-nxp.conf

# Bluetooth: own-source AIDL V1 HCI HAL (WCN3980 Cherokee) + AOSP AIDL Bluetooth Audio HAL.
PRODUCT_PACKAGES += \
    android.hardware.bluetooth-service.tucana \
    libopenui_btaudio_reg:64 \
    android.hardware.bluetooth.audio-service.tucana \
    android.hardware.bluetooth.audio-impl:64 \
    audio.bluetooth.default:64
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.bluetooth.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth.xml \
    frameworks/native/data/etc/android.hardware.bluetooth_le.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.bluetooth_le.xml
PRODUCT_PRODUCT_PROPERTIES += \
    persist.bluetooth.a2dp_offload.disabled=true \
    bluetooth.profile.asha.central.enabled=true \
    bluetooth.profile.a2dp.source.enabled=true \
    bluetooth.profile.avrcp.target.enabled=true \
    bluetooth.profile.gatt.enabled=true \
    bluetooth.profile.hfp.ag.enabled=true \
    bluetooth.profile.hid.host.enabled=true \
    bluetooth.profile.hid.device.enabled=true \
    bluetooth.profile.map.server.enabled=true \
    bluetooth.profile.opp.enabled=true \
    bluetooth.profile.pan.nap.enabled=true \
    bluetooth.profile.pan.panu.enabled=true \
    bluetooth.profile.pbap.server.enabled=true
PRODUCT_VENDOR_PROPERTIES += \
    ro.bluetooth.a2dp_offload.supported=false

# Wi-Fi (WCN3980 / qcacld-3.0): open-source AOSP AIDL Wifi HAL, wpa_supplicant, hostapd, and RRO.
PRODUCT_PACKAGES += \
    android.hardware.wifi-service \
    wpa_supplicant \
    wpa_cli \
    hostapd \
    libwifi-hal-ctrl \
    libcld80211 \
    wlfw-daemon \
    WCNSS_qcom_cfg.ini_symlink \
    WifiOverlayTucana
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/wifi/WCNSS_qcom_cfg.ini:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/WCNSS_qcom_cfg.ini \
    $(LOCAL_PATH)/configs/wifi/wpa_supplicant.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant.conf \
    $(LOCAL_PATH)/configs/wifi/wpa_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/wpa_supplicant_overlay.conf \
    $(LOCAL_PATH)/configs/wifi/p2p_supplicant_overlay.conf:$(TARGET_COPY_OUT_VENDOR)/etc/wifi/p2p_supplicant_overlay.conf \
    frameworks/native/data/etc/android.hardware.wifi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.xml \
    frameworks/native/data/etc/android.hardware.wifi.direct.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.direct.xml \
    frameworks/native/data/etc/android.hardware.wifi.aware.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.aware.xml \
    frameworks/native/data/etc/android.hardware.wifi.passpoint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.passpoint.xml \
    frameworks/native/data/etc/android.hardware.wifi.rtt.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.wifi.rtt.xml

# Optical UDFPS fingerprint: own-source AIDL V4 HAL + privileged FOD illumination overlay.
PRODUCT_PACKAGES += \
    android.hardware.biometrics.fingerprint-service.tucana \
    fingerprint.goodix_fod \
    fingerprint.fpc_fod \
    OpenUIFod \
    privapp_whitelist_org.openui.fod \
    SystemUIOverlayTucana
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.fingerprint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.fingerprint.xml

# Camera: 64-bit AOSP HIDL 2.4 provider, stock 64-bit CamX/CHI HAL and the OpenUI Camera app.
PRODUCT_PACKAGES += \
    OpenUICamera \
    privapp_whitelist_org.openui.camera \
    Camera2 \
    android.hardware.camera.provider@2.4-service_64 \
    android.hardware.camera.provider@2.4-impl:64 \
    camera.device@1.0-impl:64 \
    camera.device@3.2-impl:64 \
    camera.device@3.3-impl:64 \
    camera.device@3.4-impl:64 \
    camera.device@3.5-impl:64 \
    android.frameworks.sensorservice@1.0.vendor:64 \
    android.hardware.sensors@1.0:64 \
    libjpeg.vendor:64 \
    libpiex_tucana:64 \
    libqti-perfd-client:64
PRODUCT_VENDOR_PROPERTIES += \
    vendor.camera.aux.packagelist=org.openui.camera,org.lineageos.aperture,net.sourceforge.opencamera
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.camera.flash-autofocus.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.flash-autofocus.xml \
    frameworks/native/data/etc/android.hardware.camera.front.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.front.xml \
    frameworks/native/data/etc/android.hardware.camera.full.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.full.xml \
    frameworks/native/data/etc/android.hardware.camera.raw.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.camera.raw.xml

# What the GPU drivers support, with the levels that stock declares except for the Vulkan version. Apps ask PackageManager for it.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.opengles.aep.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.opengles.aep.xml \
    frameworks/native/data/etc/android.hardware.vulkan.level-1.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.level.xml \
    frameworks/native/data/etc/android.hardware.vulkan.version-1_3.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.version.xml \
    frameworks/native/data/etc/android.hardware.vulkan.compute-0.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.vulkan.compute.xml \
    frameworks/native/data/etc/android.software.vulkan.deqp.level-2019-03-01.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.vulkan.deqp.level.xml
# Ten-finger touch panel, and MIDI over USB and Bluetooth.
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.touchscreen.multitouch.jazzhand.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.touchscreen.multitouch.jazzhand.xml \
    frameworks/native/data/etc/android.software.midi.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.software.midi.xml

# 32-bit pruning of vendor (poda32/, poda32.txt). The OMX service goes with
# TARGET_SUPPORTS_OMX_SERVICE (openui_tucana.mk); the rest are overrides of openui_poda32. The
# 32-bit Adreno and mappers stay, for 32-bit apps.
PRODUCT_PACKAGES += \
    openui_poda32
# Overridden in openui_poda32 and brought back in 64 bits only. The audio ones (soundfx libraries of
# audio_effects.xml, libaudiopreprocessing and the HIDL memory implementation) are loaded by the
# 64-bit audio service only; base_vendor.mk and media_vendor.mk list them in both bitnesses.
PRODUCT_PACKAGES += \
    gralloc.default:64 \
    libbundlewrapper:64 \
    libdownmix:64 \
    libdynproc:64 \
    libeffectproxy:64 \
    libeffects:64 \
    libhapticgenerator:64 \
    libldnhncr:64 \
    libreverbwrapper:64 \
    libvisualizer:64 \
    libaudiopreprocessing:64 \
    android.hidl.memory@1.0-impl.vendor:64

# Sony Dolby Atmos (64-bit DAX3 + DolbyManager 10-band GEQ / Presets / QS Tile)
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/audio/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml
PRODUCT_PACKAGES += \
    DolbyManager
$(call inherit-product-if-exists, vendor/sony/dolby/dolby.mk)

# Stock blobs: the list is in proprietary-files.txt, and extract-files.py generates
# vendor/xiaomi/tucana with the files.
$(call inherit-product, vendor/xiaomi/tucana/tucana-vendor.mk)
$(call inherit-product-if-exists, vendor/xiaomi/tucana/camera-vendor.mk)
$(call inherit-product-if-exists, vendor/xiaomi/tucana/drm/drm-vendor.mk)
