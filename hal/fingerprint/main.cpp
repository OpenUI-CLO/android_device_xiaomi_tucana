// Copyright (C) 2026 The OpenUI Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#define LOG_TAG "OpenUIFingerprint"

#include "Fingerprint.h"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

#include <string>

using ::aidl::android::hardware::biometrics::fingerprint::Fingerprint;
using ::aidl::android::hardware::biometrics::fingerprint::FodController;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(4);
    ABinderProcess_startThreadPool();

    auto fod = ndk::SharedRefBase::make<FodController>();
    auto fp = ndk::SharedRefBase::make<Fingerprint>(fod);
    if (!fp->init()) {
        ALOGE("Fingerprint HAL initialization failed");
        return 1;
    }

    const std::string fodInstance = std::string(FodController::descriptor) + "/default";
    binder_status_t status =
            AServiceManager_addService(fod->asBinder().get(), fodInstance.c_str());
    if (status != STATUS_OK) {
        ALOGE("Failed to register %s: %d", fodInstance.c_str(), status);
        return 1;
    }

    const std::string fpInstance = std::string(Fingerprint::descriptor) + "/default";
    status = AServiceManager_addService(fp->asBinder().get(), fpInstance.c_str());
    if (status != STATUS_OK) {
        ALOGE("Failed to register %s: %d", fpInstance.c_str(), status);
        return 1;
    }

    ALOGI("Registered %s and %s", fpInstance.c_str(), fodInstance.c_str());
    ABinderProcess_joinThreadPool();
    return 0;
}
