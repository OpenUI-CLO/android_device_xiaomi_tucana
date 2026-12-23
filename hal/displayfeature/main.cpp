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

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

#include <string>

using aidl::vendor::openui::displayfeature::DisplayFeature;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(1);
    std::shared_ptr<DisplayFeature> svc = ndk::SharedRefBase::make<DisplayFeature>();

    const std::string instance = std::string(DisplayFeature::descriptor) + "/default";
    binder_status_t status =
            AServiceManager_addService(svc->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        ALOGE("Failed to register %s: %d", instance.c_str(), status);
        return 1;
    }

    ALOGI("Registered %s", instance.c_str());
    ABinderProcess_joinThreadPool();
    return 1;
}
