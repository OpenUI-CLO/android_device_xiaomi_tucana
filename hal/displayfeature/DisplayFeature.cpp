/*
 * Copyright (C) 2026 OpenUI Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#define LOG_TAG "vendor.openui.displayfeature-service.tucana"

#include "DisplayFeature.h"

#include <android-base/file.h>
#include <android-base/properties.h>
#include <android-base/stringprintf.h>
#include <android-base/strings.h>
#include <log/log.h>

#include <cerrno>
#include <cstdio>
#include <cstring>

namespace aidl::vendor::openui::displayfeature {

namespace {

constexpr const char* kDrmConnectorDir =
        "/sys/devices/platform/soc/ae00000.qcom,mdss_mdp/drm/card0/card0-DSI-1";
constexpr const char* kDispParamPath =
        "/sys/devices/platform/soc/ae00000.qcom,mdss_mdp/drm/card0/card0-DSI-1/disp_param";
constexpr const char* kDozeBacklightPath =
        "/sys/devices/platform/soc/ae00000.qcom,mdss_mdp/drm/card0/card0-DSI-1/doze_backlight";
constexpr const char* kDozeBrightnessPath =
        "/sys/devices/platform/soc/ae00000.qcom,mdss_mdp/drm/card0/card0-DSI-1/doze_brightness";
constexpr const char* kPanelInfoPath =
        "/sys/devices/platform/soc/ae00000.qcom,mdss_mdp/drm/card0/card0-DSI-1/panel_info";
constexpr const char* kThermalHbmDisabledPath =
        "/sys/devices/platform/soc/ae00000.qcom,mdss_mdp/drm/card0/card0-DSI-1/thermal_hbm_disabled";

constexpr const char* kPropDcDimming = "persist.vendor.openui.display.dc_dimming";
constexpr const char* kPropColorMode = "persist.vendor.openui.display.color_mode";

// Panel disp_param codes from drivers/gpu/drm/msm/dsi-staging/dsi_panel_mi.h.
constexpr uint32_t kDispParamHbmOn = 0x10000;
constexpr uint32_t kDispParamHbmOff = 0xF0000;
constexpr uint32_t kDispParamDcOn = 0x40000;
constexpr uint32_t kDispParamDcOff = 0x50000;
constexpr uint32_t kDispParamNormalMode1 = 0x100000;
constexpr uint32_t kDispParamP3 = 0x200000;
constexpr uint32_t kDispParamSrgb = 0x300000;
constexpr uint32_t kDispParamCrcOff = 0xF00000;
constexpr uint32_t kDispParamDozeHbm = 0x600000;
constexpr uint32_t kDispParamDozeLbm = 0x700000;
constexpr uint32_t kDispParamDozeOff = 0x800000;

// Kernel modes, not a level: 1 is AoD bright, 2 is AoD dim and 3 goes back to normal.
constexpr int32_t kMinDozeBacklight = 1;
constexpr int32_t kMaxDozeBacklight = 3;

bool readTrimmed(const char* path, std::string* out) {
    std::string raw;
    if (!android::base::ReadFileToString(path, &raw)) {
        return false;
    }
    *out = android::base::Trim(raw);
    return true;
}

}  // namespace

DisplayFeature::DisplayFeature() {
    (void)kDrmConnectorDir;
    refreshPanelInfoLocked();

    ALOGI("Initialized DisplayFeature for panel '%s' (hbm=%d dc=%d doze=%d)",
          mPanelInfo.c_str(), mSupportsHbm, mSupportsDc, mSupportsDoze);

    // Restore persisted user preferences across reboots.
    const bool savedDc = android::base::GetBoolProperty(kPropDcDimming, false);
    if (savedDc && mSupportsDc) {
        applyDcDimmingLocked(true);
    }

    const int32_t savedColor =
            android::base::GetIntProperty<int32_t>(kPropColorMode, COLOR_MODE_DEFAULT);
    if (savedColor != COLOR_MODE_DEFAULT) {
        applyColorModeLocked(savedColor);
    }
}

void DisplayFeature::refreshPanelInfoLocked() {
    if (!mPanelInfo.empty()) {
        return;
    }
    if (!readTrimmed(kPanelInfoPath, &mPanelInfo)) {
        ALOGW("Could not read %s: %s", kPanelInfoPath, strerror(errno));
    }
    // f4_42_06_0c lacks HBM and AOD command sets in DT; f4_41_06_0a and f4_36_02_0b have all.
    const bool isLimitedPanel = (mPanelInfo.find("42_06_0c") != std::string::npos);
    mSupportsHbm = !isLimitedPanel;
    mSupportsDoze = !isLimitedPanel;
    mSupportsDc = true;
}

bool DisplayFeature::writeDispParam(uint32_t param) {
    // Kernel disp_param_store requires an explicit "0x" prefix.
    const std::string hex = android::base::StringPrintf("0x%x", param);
    if (!android::base::WriteStringToFile(hex, kDispParamPath)) {
        ALOGE("Failed to write %s to %s: %s", hex.c_str(), kDispParamPath, strerror(errno));
        return false;
    }
    return true;
}

bool DisplayFeature::applyHbmLocked(bool enable) {
    if (!writeDispParam(enable ? kDispParamHbmOn : kDispParamHbmOff)) {
        return false;
    }
    mHbmEnabled = enable;
    return true;
}

bool DisplayFeature::applyDcDimmingLocked(bool enable) {
    if (!writeDispParam(enable ? kDispParamDcOn : kDispParamDcOff)) {
        return false;
    }
    mDcEnabled = enable;
    android::base::SetProperty(kPropDcDimming, enable ? "true" : "false");
    return true;
}

bool DisplayFeature::applyColorModeLocked(int32_t mode) {
    uint32_t param = 0;
    switch (mode) {
        case COLOR_MODE_DEFAULT:
            param = kDispParamCrcOff;
            break;
        case COLOR_MODE_NORMAL:
            param = kDispParamNormalMode1;
            break;
        case COLOR_MODE_P3:
            param = kDispParamP3;
            break;
        case COLOR_MODE_SRGB:
            param = kDispParamSrgb;
            break;
        default:
            return false;
    }
    if (!writeDispParam(param)) {
        return false;
    }
    mColorMode = mode;
    android::base::SetProperty(kPropColorMode, std::to_string(mode));
    return true;
}

bool DisplayFeature::applyDozeModeLocked(int32_t mode) {
    uint32_t param = 0;
    switch (mode) {
        case DOZE_MODE_OFF:
            param = kDispParamDozeOff;
            break;
        case DOZE_MODE_LBM:
            param = kDispParamDozeLbm;
            break;
        case DOZE_MODE_HBM:
            param = kDispParamDozeHbm;
            break;
        default:
            return false;
    }
    if (!writeDispParam(param)) {
        return false;
    }
    mDozeMode = mode;
    return true;
}

::ndk::ScopedAStatus DisplayFeature::isFeatureSupported(int32_t feature,
                                                        bool* _aidl_return) {
    std::lock_guard<std::mutex> lock(mLock);
    switch (feature) {
        case FEATURE_HBM:
            *_aidl_return = mSupportsHbm;
            break;
        case FEATURE_DC_DIMMING:
            *_aidl_return = mSupportsDc;
            break;
        case FEATURE_COLOR_MODE:
            *_aidl_return = true;
            break;
        case FEATURE_DOZE_MODE:
            *_aidl_return = mSupportsDoze;
            break;
        default:
            *_aidl_return = false;
            break;
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus DisplayFeature::getFeature(int32_t feature,
                                                int32_t* _aidl_return) {
    std::lock_guard<std::mutex> lock(mLock);
    switch (feature) {
        case FEATURE_HBM:
            *_aidl_return = mHbmEnabled ? 1 : 0;
            return ::ndk::ScopedAStatus::ok();
        case FEATURE_DC_DIMMING:
            *_aidl_return = mDcEnabled ? 1 : 0;
            return ::ndk::ScopedAStatus::ok();
        case FEATURE_COLOR_MODE:
            *_aidl_return = mColorMode;
            return ::ndk::ScopedAStatus::ok();
        case FEATURE_DOZE_MODE:
            *_aidl_return = mDozeMode;
            return ::ndk::ScopedAStatus::ok();
        default:
            return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
}

::ndk::ScopedAStatus DisplayFeature::setFeature(int32_t feature, int32_t value) {
    std::lock_guard<std::mutex> lock(mLock);
    switch (feature) {
        case FEATURE_HBM:
            if (!mSupportsHbm) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
            }
            if (value != 0 && value != 1) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
            }
            return applyHbmLocked(value != 0)
                           ? ::ndk::ScopedAStatus::ok()
                           : ::ndk::ScopedAStatus::fromServiceSpecificError(EIO);

        case FEATURE_DC_DIMMING:
            if (!mSupportsDc) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
            }
            if (value != 0 && value != 1) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
            }
            return applyDcDimmingLocked(value != 0)
                           ? ::ndk::ScopedAStatus::ok()
                           : ::ndk::ScopedAStatus::fromServiceSpecificError(EIO);

        case FEATURE_COLOR_MODE:
            if (value < COLOR_MODE_DEFAULT || value > COLOR_MODE_SRGB) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
            }
            return applyColorModeLocked(value)
                           ? ::ndk::ScopedAStatus::ok()
                           : ::ndk::ScopedAStatus::fromServiceSpecificError(EIO);

        case FEATURE_DOZE_MODE:
            if (!mSupportsDoze) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
            }
            if (value < DOZE_MODE_OFF || value > DOZE_MODE_HBM) {
                return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
            }
            return applyDozeModeLocked(value)
                           ? ::ndk::ScopedAStatus::ok()
                           : ::ndk::ScopedAStatus::fromServiceSpecificError(EIO);

        default:
            return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
}

::ndk::ScopedAStatus DisplayFeature::setDozeBacklight(int32_t level) {
    std::lock_guard<std::mutex> lock(mLock);
    if (!mSupportsDoze) {
        return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }
    if (level < kMinDozeBacklight || level > kMaxDozeBacklight) {
        return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    if (!android::base::WriteStringToFile(std::to_string(level), kDozeBacklightPath)) {
        ALOGE("Failed to write doze_backlight=%d: %s", level, strerror(errno));
        return ::ndk::ScopedAStatus::fromServiceSpecificError(EIO);
    }
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus DisplayFeature::getDozeBacklight(int32_t* _aidl_return) {
    std::lock_guard<std::mutex> lock(mLock);
    std::string raw;
    if (!readTrimmed(kDozeBacklightPath, &raw)) {
        return ::ndk::ScopedAStatus::fromServiceSpecificError(errno);
    }
    *_aidl_return = std::atoi(raw.c_str());
    return ::ndk::ScopedAStatus::ok();
}

::ndk::ScopedAStatus DisplayFeature::getPanelInfo(std::string* _aidl_return) {
    std::lock_guard<std::mutex> lock(mLock);
    refreshPanelInfoLocked();
    *_aidl_return = mPanelInfo;
    return ::ndk::ScopedAStatus::ok();
}

binder_status_t DisplayFeature::dump(int fd, const char** /*args*/, uint32_t /*numArgs*/) {
    std::lock_guard<std::mutex> lock(mLock);
    refreshPanelInfoLocked();
    std::string dozeBl = "unknown";
    std::string dozeBr = "unknown";
    std::string thermHbm = "unknown";
    readTrimmed(kDozeBacklightPath, &dozeBl);
    readTrimmed(kDozeBrightnessPath, &dozeBr);
    readTrimmed(kThermalHbmDisabledPath, &thermHbm);

    std::string out = android::base::StringPrintf(
            "OpenUI DisplayFeature HAL (tucana)\n"
            "  panel: %s\n"
            "  hbm: %s (supported=%d, thermal_hbm_disabled=%s)\n"
            "  dc_dimming: %s (supported=%d)\n"
            "  color_mode: %d\n"
            "  doze_mode: %d (supported=%d, doze_backlight=%s, doze_brightness=%s)\n",
            mPanelInfo.c_str(),
            mHbmEnabled ? "on" : "off", mSupportsHbm, thermHbm.c_str(),
            mDcEnabled ? "on" : "off", mSupportsDc,
            mColorMode,
            mDozeMode, mSupportsDoze, dozeBl.c_str(), dozeBr.c_str());
    android::base::WriteStringToFd(out, fd);
    return STATUS_OK;
}

}  // namespace aidl::vendor::openui::displayfeature
