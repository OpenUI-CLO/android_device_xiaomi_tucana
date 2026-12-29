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

#pragma once

#include <aidl/vendor/openui/displayfeature/BnDisplayFeature.h>

#include <mutex>
#include <string>

namespace aidl::vendor::openui::displayfeature {

class DisplayFeature : public BnDisplayFeature {
  public:
    DisplayFeature();

    ::ndk::ScopedAStatus isFeatureSupported(int32_t feature,
                                            bool* _aidl_return) override;
    ::ndk::ScopedAStatus getFeature(int32_t feature,
                                    int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus setFeature(int32_t feature, int32_t value) override;
    ::ndk::ScopedAStatus setDozeBacklight(int32_t level) override;
    ::ndk::ScopedAStatus getDozeBacklight(int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus getPanelInfo(std::string* _aidl_return) override;

    binder_status_t dump(int fd, const char** args, uint32_t numArgs) override;

  private:
    void refreshPanelInfoLocked();
    bool writeDispParam(uint32_t param);
    bool applyDcDimmingLocked(bool enable);
    bool applyHbmLocked(bool enable);
    bool applyColorModeLocked(int32_t mode);
    bool applyDozeModeLocked(int32_t mode);

    std::mutex mLock;
    std::string mPanelInfo;
    bool mSupportsHbm = false;
    bool mSupportsDc = false;
    bool mSupportsDoze = false;
    bool mHbmEnabled = false;
    bool mDcEnabled = false;
    int32_t mColorMode = COLOR_MODE_DEFAULT;
    int32_t mDozeMode = DOZE_MODE_OFF;
};

}  // namespace aidl::vendor::openui::displayfeature
