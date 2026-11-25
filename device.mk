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

# Sin USERFAULTFD hasta el paso 24: el GC de ART no puede usar uffd (V10).
PRODUCT_ENABLE_UFFD_GC := false

# KeyMint (DV7 (i), H1): el de software de AOSP en C++ (libkeymint), con SecureClock, SharedSecret y RKP
# en el mismo proceso. keystore2 es critical y entra en panico sin un IKeyMintDevice/default. No es
# seguro: las claves viven en ese proceso (CDD 9.11). En H2, el keymaster 4.x de la MIUI, con qseecomd y
# su TA. Trae su rc (class early_hal), sus fragmentos VINTF y su etiqueta en la politica de plataforma.
PRODUCT_PACKAGES += \
    android.hardware.security.keymint-service

# Gatekeeper (H1): el de software de AOSP, HIDL 1.0 (FCM 5). Sin el, gatekeeperd arranca pero no se
# puede poner PIN, patron ni contrasena. Su etiqueta va en sepolicy/vendor/file_contexts. En H2, el de
# la MIUI con su TA.
PRODUCT_PACKAGES += \
    android.hardware.gatekeeper@1.0-service.software

# BPF (V12, D17): NetBpfLoad y el bpfloader de plataforma ven el kernel como 5.4.299 (parche de LineageOS
# en el fork de Connectivity). Con el 4.14 de hoy siguen fallando: los programas necesitan el BPF que trae
# el paso 24 del kernel. 5.4 y no 5.10: con 5.10 el bpfloader de plataforma exigiria programas que el
# backport no tiene. Va en product, como en LineageOS.
PRODUCT_PRODUCT_PROPERTIES += \
    ro.bpf.kver_override=5.4.299

# RescueParty, mientras dure T2: su ultimo nivel reinicia a la recovery borrando /data, y en userdebug
# solo se desactiva solo con el USB activo. En T2 la recovery del telefono es la de MIUI, que no se
# flashea. Quitar para publicar (V21).
PRODUCT_SYSTEM_PROPERTIES += \
    persist.sys.disable_rescue=true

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

# Salud (DV21): el HAL AIDL de ejemplo de AOSP (libhealth_aidl_impl) hasta el propio. Sin IHealth,
# BatteryService no arranca y system_server cae en cada arranque. Trae su rc, el modo charger y su
# fragmento VINTF; su etiqueta esta en la politica de plataforma.
PRODUCT_PACKAGES += \
    android.hardware.health-service.example

# Power (H1): el HAL AIDL de ejemplo de AOSP (IPower V6, getSupportInfo completo) hasta el propio
# sobre libperfmgr. Sin IPower declarado, HintManagerService deja SupportInfo en null y system_server
# cae en cada arranque. Trae su rc, su fragmento VINTF y su etiqueta en la politica de plataforma.
# No anadir a la vez android.hardware.power-service de vendor/qcom/opensource/power: tambien declara
# IPower/default.
PRODUCT_PACKAGES += \
    android.hardware.power-service.example

# Audio (H1, V17): el servicio HIDL de AOSP con el primary stub de libhardware (audio.primary.default,
# sin sonido) y r_submix. Sin HAL de audio, AudioFlinger::onFirstRef usa un DevicesFactoryHal nulo y
# audioserver cae en bucle. En H4 se anade audio.primary.sm6150 (hw_get_module lo prefiere a .default)
# y la configuracion de APM de CLO; el servicio y el manifest siguen igual. La politica de APM es la
# generica de AOSP (primary + r_submix); sus prebuilt_etc estan en un soong_namespace, y sin anadirlo
# m los ignora sin error y APM cae a su configuracion interna (solo primary). Sin audio_effects.xml de
# vendor, el HAL de efectos lee el de /system (framework-audio_effects.xml, 7 bibliotecas de soundfx).
PRODUCT_SOONG_NAMESPACES += frameworks/av/services/audiopolicy/config
PRODUCT_PACKAGES += \
    android.hardware.audio.service \
    android.hardware.audio@7.1-impl \
    android.hardware.audio.effect@7.0-impl \
    audio.primary.default \
    audio.r_submix.default \
    audio_policy_configuration.xml \
    primary_audio_policy_configuration.xml \
    r_submix_audio_policy_configuration.xml \
    audio_policy_volumes.xml \
    default_volume_tables.xml \
    surround_sound_configuration_5_0.xml

# Pantalla (V8): composer 2.4 de AOSP en passthrough, que carga hwcomposer.qcom; mapper, allocator y
# gralloc de hardware/qcom/display. Las tres bibliotecas de commonsys/display las cargan tambien los
# blobs. libsdedrm.so, que el HWC abre al arrancar, va con los blobs de MIUI.
PRODUCT_PACKAGES += \
    android.hardware.graphics.composer@2.4-service \
    android.hardware.graphics.mapper@3.0-impl-qti-display \
    android.hardware.graphics.mapper@4.0-impl-qti-display \
    vendor.qti.hardware.display.allocator-service \
    gralloc.qcom \
    hwcomposer.qcom \
    libqdMetaData \
    libgralloc.qti \
    libdisplayconfig.qti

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

# Blobs de la MIUI R (V6): la lista, en proprietary-files.txt; los ficheros, en el repo privado
# vendor/xiaomi/tucana, que genera extract-files.py.
$(call inherit-product, vendor/xiaomi/tucana/tucana-vendor.mk)
