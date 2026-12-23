# Lanzado con Android 9 (API 28): hwservicemanager y retrofit admitidos (DV14).
$(call inherit-product, $(SRC_TARGET_DIR)/product/product_launched_with_p.mk)

# Un solo fstab (V10). El ABL de tucana manda androidboot.fstab_suffix=default (T1 n.o 1).
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rootdir/etc/fstab.default:$(TARGET_COPY_OUT_RAMDISK)/fstab.default \
    $(LOCAL_PATH)/rootdir/etc/fstab.default:$(TARGET_COPY_OUT_VENDOR)/etc/fstab.default

# init del dispositivo (V10): init.qcom.rc, de device/qcom/common, importa /vendor/etc/init/hw/init.target.rc.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rootdir/etc/init.target.rc:$(TARGET_COPY_OUT_VENDOR)/etc/init/hw/init.target.rc

# Recovery depurable con adb aunque la interfaz no arranque (init lee /system/etc/init del ramdisk).
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/rootdir/etc/init.recovery.adb.rc:$(TARGET_COPY_OUT_RECOVERY)/root/system/etc/init/init.recovery.adb.rc

# OpenUI (h4-4m): PRODUCT_ENABLE_UFFD_GC (ART's userfaultfd GC) is set in openui_tucana.mk, not
# here: as an inherited single-value variable it lost to default_art_config.mk ("default").

# Keymaster y gatekeeper (H2, DV7 y DV30): los de QTI de la MIUI R, con qseecomd y la TA km4 (van en
# proprietary-files.txt y se declaran en configs/vintf/manifest.xml). Sustituyen al KeyMint y al
# gatekeeper de software de H1, y los dos a la vez: el keymaster real rechazaria los tokens del
# gatekeeper de software. keystore2 los usa por km_compat.
# keystore2 elige la estrategia de la clave de nivel de arranque por la version del keymaster y no debe
# cambiarla una vez lanzado (boot_level_keys.rs). Se fija la del 4.0, para poder pasar al 4.1 sin formatear.
PRODUCT_VENDOR_PROPERTIES += \
    ro.keystore.boot_level_key.strategy=TRUSTED_ENVIRONMENT:MAX_USES_PER_BOOT
# La feature la ponia el KeyMint de software, con un 400 falso. Ahora, la del keymaster 4.0.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/permissions/android.hardware.hardware_keystore.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.hardware_keystore.xml

# BPF (V12, D17): NetBpfLoad and the platform bpfloader see the kernel as 5.4.299 (LineageOS patch in
# the Connectivity fork). Their programs load since kernel step 24, which brought the 5.10 BPF
# backport (bpf.progs_loaded=1 on the phone). 5.4 and not 5.10: with 5.10 the platform bpfloader
# would require programs the backport does not have. In product, as in LineageOS.
PRODUCT_PRODUCT_PROPERTIES += \
    ro.bpf.kver_override=5.4.299

# OpenUI (h4-4m): schedtune for the 4.14 kernel (no uclamp). libprocessgroup mounts /dev/stune from
# the vendor cgroups.json, init.target.rc creates its five groups, and the vendor task profiles add
# a schedtune group to A16's cpu ones (a vendor profile replaces the actions of the system profile
# of the same name, so the cpu action is repeated). AudioAppPerformance (schedtune audio-app) and
# the writepid of vendor.audio-hal (init.qcom.rc) start to work as they are.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/cgroups.json:$(TARGET_COPY_OUT_VENDOR)/etc/cgroups.json \
    $(LOCAL_PATH)/configs/task_profiles.json:$(TARGET_COPY_OUT_VENDOR)/etc/task_profiles.json

# RescueParty, mientras dure T2: su ultimo nivel reinicia a la recovery borrando /data, y en userdebug
# solo se desactiva solo con el USB activo. En T2 la recovery del telefono es la de MIUI, que no se
# flashea. Quitar para publicar (V21).
PRODUCT_SYSTEM_PROPERTIES += \
    persist.sys.disable_rescue=true

# OpenUI (S5): persist.backup.ntpServer (device/qcom/qssi/common64.mk) is a system property read by
# NtpTrustedTime in system_server. From vendor/build.prop vendor_init cannot set it (default_prop,
# neverallow outside init) and vendor cannot label a non-vendor name. Same place as QSSI's system.prop.
PRODUCT_VENDOR_PROPERTY_BLACKLIST += persist.backup.ntpServer
PRODUCT_SYSTEM_PROPERTIES += \
    persist.backup.ntpServer=0.pool.ntp.org

# Sin ella, con API 28 vold usa el formato 1 de dm-default-key y /data no monta (DV17).
PRODUCT_VENDOR_PROPERTIES += \
    ro.crypto.dm_default_key.options_format.version=2

# USB (V10). init.qcom.usb.rc pone sys.usb.controller y sys.usb.configfs a partir de
# vendor.usb.controller; sin ella el gadget de configfs no se enlaza al UDC. Y en builds que no son
# user init.qcom.usb.sh elige diag,serial_cdev,rmnet,dpl,qdss,adb si persist.vendor.usb.config esta
# vacia: se fija en adb hasta que haya IPA (H6), y queda la composicion de AOSP.
PRODUCT_VENDOR_PROPERTIES += \
    vendor.usb.controller=a600000.dwc3 \
    persist.vendor.usb.config=adb

# HAL de USB propio (H3, hal/usb): IUsb V3, del ejemplo de AOSP, sobre /sys/class/dual_role_usb (el
# policy engine de PD registra otg_default; el kernel no tiene la clase typec). El de CLO
# (usb@1.2-service-qti) solo lee typec, y su vendor_product.mk no lo instala con 4.14. El gadget sigue
# sin HAL: UsbHandlerLegacy con init.qcom.usb.rc. Sin usb.host, UsbHostManager no se crea (ni OTG ni
# audio USB).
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

# Own-source DisplayFeature AIDL V1 HAL (hal/displayfeature) over DRM disp_param/doze_backlight.
PRODUCT_PACKAGES += \
    vendor.openui.displayfeature-service.tucana

# Power (H3, DV23, hal/power): HAL propio, IPower V6 sin ADPF y sin libperfmgr. Sustituye al de
# ejemplo de AOSP de H1. Sin IPower declarado, HintManagerService deja SupportInfo en null y
# system_server cae en cada arranque (H1): el nuestro devuelve siempre un SupportInfo completo, con
# usesSessions=false, y las sesiones como no soportadas. Los boosts y modos van por msm_performance
# y el nivel de kgsl (sched_boost no: solo root lo escribe). Para volver al de ejemplo, revertir los
# commits de hal/power.
# No anadir a la vez android.hardware.power-service de vendor/qcom/opensource/power: tambien declara
# IPower/default.
PRODUCT_PACKAGES += \
    android.hardware.power-service.tucana

# Memtrack propio (H3, hal/memtrack): IMemtrack V1, del ejemplo de AOSP con la cuenta de kgsl de
# libmemtrack de LA.UM (/sys/class/kgsl/kgsl/proc/<pid>: gpumem_mapped, gpumem_unmapped e
# imported_mem). Sin el, dumpsys meminfo da GL y Graphics a 0. sepolicy_vndr ya deja leer esos nodos.
PRODUCT_PACKAGES += \
    android.hardware.memtrack-service.tucana

# Video por hardware (h5a, via rapida): Codec2 HIDL @1.2 IComponentStore/default propio
# (hal/codec2, 64 bits) que sirve el almacen de QTI de la MIUI R (libqcodec2 y libC2D2, en
# tucana-vendor.mk). Sin OMX (TARGET_DISABLE_OMX_VIDEO, TARGET_SUPPORTS_OMX_SERVICE). Los xml solo
# listan c2.qti.*, sin alias OMX ni secure, con rank 256 para ir antes que los de software de la APEX
# (512); por eso no hace falta debug.stagefright.ccodec (el 4 por defecto ya los usa todos). La via
# abierta (almacen propio sobre external/v4l2_codec2) cambiaria solo hal/codec2/VendorStore*.cpp.
PRODUCT_PACKAGES += \
    vendor.openui.media.c2@1.2-service
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/media/media_codecs_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_c2.xml \
    $(LOCAL_PATH)/configs/media/media_codecs_performance_c2.xml:$(TARGET_COPY_OUT_VENDOR)/etc/media_codecs_performance_c2.xml

# Vibrador (H3, K6, V10): el HAL AIDL de CLO (fork openui/a16 de vendor/qcom/opensource/vibrator), en
# IVibrator V1 y con el input drv260x:haptics del driver de Xiaomi. Trae su rc y su fragmento VINTF;
# la etiqueta esta en sepolicy_vndr qva (file_contexts y hal_vibrator.te). No se hereda
# vibrator-vendor-product.mk: copiaria el excluded-input-devices.xml de CLO, con otros nombres. El
# nuestro saca drv260x:haptics de InputManager para que solo lo abra el HAL.
PRODUCT_PACKAGES += \
    vendor.qti.hardware.vibrator.service
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/excluded-input-devices.xml:$(TARGET_COPY_OUT_VENDOR)/etc/excluded-input-devices.xml

# Termica (H3, K5, DV24): el HAL HIDL 2.0 de CLO (fork openui/a16 de vendor/qcom/opensource/thermal-hal),
# con xo_therm como piel y los umbrales de la bateria de tucana; las matrices de los target-level 5 y 6
# piden thermal 2.0 (h4-4m: target-level 6). Solo informa al framework: la mitigacion la siguen haciendo las zonas del kernel. Trae su
# rc y su fragmento VINTF (1.0 y 2.0); la etiqueta esta en sepolicy_vndr generic (file_contexts).
# El AIDL queda para T3.
PRODUCT_PACKAGES += \
    android.hardware.thermal@2.0-service.qti

# Audio (H1, V17): el servicio HIDL de AOSP con el primary stub de libhardware (audio.primary.default,
# sin sonido) y r_submix. Sin HAL de audio, AudioFlinger::onFirstRef usa un DevicesFactoryHal nulo y
# audioserver cae en bucle. En H4 se anade audio.primary.sm6150 (hw_get_module lo prefiere a .default)
# y la configuracion de APM de CLO; el servicio y el manifest siguen igual. La politica de APM es la
# generica de AOSP (primary + r_submix); sus prebuilt_etc estan en un soong_namespace, y sin anadirlo
# m los ignora sin error y APM cae a su configuracion interna (solo primary).
# OpenUI (S5): audio_effects.xml goes on vendor. The effects HAL (hal_audio_default) may not read
# /system/etc (neverallow, private/domain.te). It is AOSP's generic one; its 7 soundfx libraries are
# already in /vendor/lib*/soundfx. CLO's replaces it in H4.
# OpenUI (h4-4m): the libraries of the service in 64 bits only (:64), the bitness of the service
# since h4-3c; the 64-bit files are the same as before. audio.primary.default is also in
# handheld_vendor.mk: overridden in poda32/ and brought back here as :64.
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
PRODUCT_COPY_FILES += \
    frameworks/av/media/libeffects/data/audio_effects.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_effects.xml

# OpenUI (H4, h4-3b): the real audio HAL, audio.primary.sm6150 (primary-hal of CLO, see
# BoardConfig.mk), next to the stub. hw_get_module() tries ro.hardware.audio.primary first and
# then ro.hardware, ro.product.board and ro.board.platform (sm6150): with the first one unset the
# real HAL is loaded, and init.target.rc sets it to "default" (the stub of h4-3a) when the audio
# of the kernel is not turned on or when persist.vendor.openui.audio_hal_stub=1. The service is
# 64-bit since h4-3c (BoardConfig.mk, run_64bit): the libraries that count are the ones of
# /vendor/lib64/hw, audio.primary.sm6150.so and the stub audio.primary.default.so.
#   - libsndmonitor: dlopen()ed by the HAL (snd_mon feature) to follow the state of the card and
#     of the ADSP through /proc/asound.
#   - mixer_paths_idp.xml and audio_platform_info_intcodec.xml: the names the HAL looks for with
#     the card "sm6150-idp-snd-card". Generated from the ones of CLO: configs/audio/tools.
#     mixer_paths_idp_acdb.xml is the one it loads instead in a boot with the calibration: the
#     same file without the capture gain of the microphone paths, and with the earpiece gain
#     of stock (G_6_DB) in the handset path.
#   - primary_audio_policy_configuration.xml: ours instead of the generic one of AOSP (the
#     speaker, the 3.5 mm jack and the microphones, one mixed PCM output and one input; the
#     reasons are in the file). audio_policy_configuration.xml
#     and the volume tables are still the generic ones.
# Level: the speaker has no protection yet, so the HAL scales every stream itself (speaker guard,
# hal/audio_hw.c) on top of the cap of the amplifier driver (configs/modules.options):
# persist.vendor.openui.spk_guard_db, 0 to 60 dB of attenuation, 0 when unset, and never less
# than 24 dB when the cap cannot be read or is above 31. There is no boot sound in this product.
# Calibration (h4-3c): libacdbloader and the .acdb files of MIUI come with the blobs
# (proprietary-files.txt) and the HAL only loads them with persist.vendor.openui.audio_acdb=1,
# which nothing here sets: this image boots without calibration, as h4-3b did. With the property
# the guard has a figure per kind of output, each 60 dB unless set and read once per boot:
# persist.vendor.openui.guard_acdb_spk_db (12 to 60), guard_acdb_ear_db and guard_acdb_hph_db
# (0 to 60); any other output stays at 60 dB (init.target.rc).
PRODUCT_PACKAGES += \
    audio.primary.sm6150:64 \
    libsndmonitor:64
# stagefright (frameworks/av/cmds/stagefright) is the only program of a userdebug image that
# plays a file through AudioFlinger from the shell ("stagefright -a -o x.wav"), and no package
# list brings it. The speaker tests use it to check the path of Android. Debug builds only.
PRODUCT_PACKAGES_DEBUG += \
    stagefright
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/audio/mixer_paths_idp.xml:$(TARGET_COPY_OUT_VENDOR)/etc/mixer_paths_idp.xml \
    $(LOCAL_PATH)/configs/audio/mixer_paths_idp_acdb.xml:$(TARGET_COPY_OUT_VENDOR)/etc/mixer_paths_idp_acdb.xml \
    $(LOCAL_PATH)/configs/audio/audio_platform_info_intcodec.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_platform_info_intcodec.xml \
    $(LOCAL_PATH)/configs/audio/audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/audio_policy_configuration.xml \
    frameworks/av/services/audiopolicy/config/bluetooth_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/bluetooth_audio_policy_configuration.xml \
    $(LOCAL_PATH)/configs/audio/primary_audio_policy_configuration.xml:$(TARGET_COPY_OUT_VENDOR)/etc/primary_audio_policy_configuration.xml
# Key layout of the headset buttons (input device "sm6150-idp-snd-card Button Jack"): only the
# hook key, see the file.
PRODUCT_COPY_FILES += \
    $(LOCAL_PATH)/configs/keylayout/sm6150-idp-snd-card_Button_Jack.kl:$(TARGET_COPY_OUT_VENDOR)/usr/keylayout/sm6150-idp-snd-card_Button_Jack.kl
# The features of the HAL are chosen at run time with these properties (audio_extn_feature_init;
# a missing one counts as false). The ones that matter are spelled out: no speaker protection of
# the HAL (it needs the ADSP module and its calibration: h4-3f), no TFA extension of CLO (an
# out-of-tree HAL for other NXP amplifiers), no WSA881x and no VBAT.
# deepbuffer_as_primary: the only output of the policy has the PRIMARY flag alone, and for that
# the HAL takes USECASE_AUDIO_PLAYBACK_LOW_LATENCY (pcm 13, MultiMedia5), a front end that has
# never been opened on this phone. With this property the primary output is the deep buffer one:
# pcm 0, MultiMedia1, 'PRI_MI2S_RX Audio Mixer MultiMedia1', what h4-3a played with tinyplay.
# The low latency front end comes back when it has been tried by hand.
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
    vendor.audio.feature.keep_alive.enable=false
# OpenUI: AudioService sends the display rotation to the audio HAL only with this. The HAL keeps
# its optional stereo with the earpiece (persist.vendor.openui.stereo_ear) to landscape.
PRODUCT_VENDOR_PROPERTIES += \
    ro.audio.monitorRotation=true

# Pantalla (V8): composer 2.4 de AOSP en passthrough, que carga hwcomposer.qcom; mapper, allocator y
# gralloc de hardware/qcom/display. Las tres bibliotecas de commonsys/display las cargan tambien los
# blobs. libsdedrm.so, que el HWC abre al arrancar, va con los blobs de MIUI.
# OpenUI (h4-4m): hwcomposer.qcom and libdisplayconfig.qti only in 64 bits, where the composer
# service loads them. The mappers, libqdMetaData, libgralloc.qti and gralloc.qcom keep both copies:
# 32-bit apps map buffers through the 32-bit mapper, and the 32-bit Adreno (eglSubDriverAndroid,
# vulkan.adreno) opens gralloc.qcom with hw_get_module("gralloc") (ro.hardware=qcom).
PRODUCT_PACKAGES += \
    android.hardware.graphics.composer@2.4-service \
    android.hardware.graphics.mapper@3.0-impl-qti-display \
    android.hardware.graphics.mapper@4.0-impl-qti-display \
    vendor.qti.hardware.display.allocator-service \
    gralloc.qcom \
    hwcomposer.qcom:64 \
    libqdMetaData \
    libgralloc.qti \
    libdisplayconfig.qti:64

# GPU (DV29): Adreno de la MIUI R. El cargador EGL de A16 solo busca libEGL_<ro.hardware.egl>.so en
# /vendor/lib*/egl; sin la propiedad no carga ningun driver aunque los blobs esten. Valores de stock.
PRODUCT_VENDOR_PROPERTIES += \
    ro.hardware.egl=adreno \
    ro.hardware.vulkan=adreno \
    ro.opengles.version=196610 \
    debug.renderengine.backend=skiaglthreaded

# Bibliotecas compartidas de QTI (H1): SystemUI, Settings y TeleService piden com.qti.extphone.extphonelib,
# y TeleService y Telecom ims-ext-common, como uses-library obligatoria. Sin ellas PackageManager las deja
# sin la biblioteca en su classloader (intento 1: updateAllSharedLibrariesLPw failed). Solo las anade
# device/qcom/common/base.mk, que no se hereda. telephony-ext sigue fuera de PRODUCT_BOOT_JARS.
PRODUCT_PACKAGES += \
    extphonelib \
    extphonelib.xml \
    ims-ext-common \
    ims_ext_common.xml

# Overlay de framework-res (H1): gota (cutout) y radios de esquina de tucana, medidos en la MIUI R
# (DevicesAndroidOverlay.apk, mismo panel), y brillo automatico apagado hasta que haya sensor de luz
# (el overlay de qcom/common lo pone a true). RRO estatico en /vendor/overlay.
PRODUCT_PACKAGES += \
    FrameworksResTucana

# IPA (H3, h3-2): ipacm entra por dependencias, pero su IPACM_cfg.xml no (ipacm_vendor_product.mk no se
# hereda). Es el de CLO, igual byte a byte al de la MIUI.
PRODUCT_PACKAGES += \
    IPACM_cfg.xml

# OpenUI (H3, h3-3): hvdcp_opti (MIUI R blob, rootdir/etc/init.target.rc) without its standard PD and
# PPS modules. We only want it for the QG gauge, SOH and the connector thermal protection (CTM): the
# pack is not genuine and the phone is charged from a 5 W charger, so it must not negotiate higher
# PDOs through usbpd0/select_pdo. The names are the ones the blob reads (its strings); std_pd gets its
# label from sepolicy/vendor/property_contexts. Leave hvdcp_opti.disallowed, qg.disable and
# soh.disable alone: they would stop the gauge. No cp/tb: neither module registers on tucana (no
# parallel or charge_pump_master psy). log_level stays at its default so it does not flood dmesg.
PRODUCT_VENDOR_PROPERTIES += \
    persist.vendor.std_pd.disallowed=1 \
    persist.vendor.pps.disallowed=1

# OpenUI (H4, h4-1): QRTR name service and service locator, built from source (qrtr/ and pd-mapper/,
# copies of device/linaro/dragonboard/shared/utils with the msm-4.14 changes). The kernel has no
# in-kernel name service (net/qrtr has no ns.c): without qrtr-ns no QMI lookup resolves, and without
# pd-mapper audio waits 20 minutes for the service locator. vendor.qrtr-ns is in init.qcom.rc;
# vendor.pd_mapper comes with pd-mapper (pd-mapper.rc). Both are labelled by sepolicy_vndr.
# qrtr-lookup is a debug tool that lists the registered services.
PRODUCT_PACKAGES += \
    qrtr-ns \
    qrtr-lookup \
    pd-mapper \
    rmtfs \
    tqftpserv

# OpenUI (H4, h4-2a3): sns_reg_config, the file that tells the sensors PD of the ADSP where its
# registry is. The PD asks for /vendor/etc/sensors/sns_reg_config through "adsprpcd sensorspd"; in
# h4-2a2, without it, the PD was left with an empty registry path, tried /../sns_reg_version on the
# read-only root and asserted (SNS_REG_INIT, sns_registry_sensor.c:94), taking the ADSP down every
# 1.7 s. The file is ours (configs/sensors), not a copy from the private repo: it is ten lines of
# key=value that the firmware of the ADSP defines, so the keys and paths cannot differ from the
# stock ones. No comments inside it: nothing says the parser of the PD skips them.
#   version=1    compared with registry/sns_reg_version in persist; a different value makes the PD
#                parse every .json again. 1 is what MIUI wrote there, so nothing is rebuilt.
#   file=<name>  the sysfs node of each key of the "config" block of the .json files (all 37 match
#                on hw_platform TUCANA and soc_id 365, which is what our kernel reports).
#   file=output  the parsed registry, in the persist partition: the PD reads AND writes it.
#   property=    two flag files of stock; nothing we ship creates them.
# There is no file=input: the firmware defaults to /vendor/etc/sensors/config, the .json files of
# MIUI (proprietary-files.txt). Both are plain files that nothing reads until the daemon of the
# sensors PD runs, and that is behind vendor.openui.sensorspd (init.target.rc). Label:
# vendor_configs_file, from /vendor/etc(/.*)? of the platform file_contexts, readable by every domain.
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

# NFC (H8): open-source NXP SN100x NCI HAL and HIDL 1.2 service (vendor/nxp/opensource).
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
    OpenUIFod \
    privapp_whitelist_org.openui.fod \
    SystemUIOverlayTucana
PRODUCT_COPY_FILES += \
    frameworks/native/data/etc/android.hardware.fingerprint.xml:$(TARGET_COPY_OUT_VENDOR)/etc/permissions/android.hardware.fingerprint.xml

# OpenUI (h4-4m): 32-bit pruning of vendor (poda32/, poda32.txt). The OMX service goes with
# TARGET_SUPPORTS_OMX_SERVICE (openui_tucana.mk); the rest are overrides of openui_poda32. Adreno
# and the mappers of 32 bits stay, for 32-bit apps.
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

# Blobs de la MIUI R (V6): la lista, en proprietary-files.txt; los ficheros, en el repo privado
# vendor/xiaomi/tucana, que genera extract-files.py.
$(call inherit-product, vendor/xiaomi/tucana/tucana-vendor.mk)
