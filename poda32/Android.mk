# Pruning of 32-bit vendor code that nothing on tucana runs (poda32.txt).
# main.mk (product-installed-modules) filters the overridden names out of the raw product package
# lists before it resolves :32/:64, so an override of "foo" drops both copies of foo, and "foo:64"
# in PRODUCT_PACKAGES brings the 64-bit copy back. LOCAL_OVERRIDES_MODULES is only honoured for the
# EXECUTABLES, SHARED_LIBRARIES and ETC classes (base_rules.mk): an ETC module.
LOCAL_PATH := $(call my-dir)

include $(CLEAR_VARS)
LOCAL_MODULE := openui_poda32
LOCAL_MODULE_CLASS := ETC
LOCAL_VENDOR_MODULE := true
LOCAL_MODULE_RELATIVE_PATH := openui
LOCAL_SRC_FILES := poda32.txt
LOCAL_LICENSE_KINDS := legacy_notice
LOCAL_LICENSE_CONDITIONS := notice
# OMX core of QTI (device/qcom/qssi/base.mk, MM_CORE): nothing loads it without the OMX service.
LOCAL_OVERRIDES_MODULES := \
    libstagefrighthw \
    libOmxCore \
    libmm-omxcore
# CAS 1.2 (base_vendor.mk, prefer32) and the clearkey plugins of mediacas and mediadrm, which no
# installed HAL loads. The CAS service itself overrides com.android.hardware.cas, which stays out:
# the phone has no CAS (broadcast TV descrambling only).
LOCAL_OVERRIDES_MODULES += \
    android.hardware.cas@1.2-service \
    libclearkeycasplugin \
    libdrmclearkeyplugin
# AOSP's libril and reference RIL (base_vendor.mk). qcrild and the RIL of MIUI are 64-bit and need
# libril, which comes back as libril:64 (device.mk).
LOCAL_OVERRIDES_MODULES += \
    libril \
    libreference-ril
# Legacy libhardware modules of handheld_vendor.mk and base_vendor.mk. local_time, power and
# vibrator: nothing loads them (power and vibrator are our AIDL HALs), so they go in both
# bitnesses. gralloc.default comes back as gralloc.default:64 (device.mk), as a precaution.
LOCAL_OVERRIDES_MODULES += \
    local_time.default \
    power.default \
    vibrator.default \
    gralloc.default
# Audio: the service and the HAL are 64-bit (BoardConfig.mk, run_64bit). These come back as :64 in
# device.mk; only their 32-bit copies go.
LOCAL_OVERRIDES_MODULES += \
    audio.primary.default \
    libbundlewrapper \
    libdownmix \
    libdynproc \
    libeffectproxy \
    libeffects \
    libhapticgenerator \
    libldnhncr \
    libreverbwrapper \
    libvisualizer \
    libaudiopreprocessing \
    android.hidl.memory@1.0-impl.vendor
include $(BUILD_PREBUILT)
