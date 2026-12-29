/*
 * Copyright (C) 2026 OpenUI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "android.hardware.gnss-service.tucana"

#include "TucanaGnss.h"

#include <android/binder_manager.h>
#include <android/binder_process.h>
#include <log/log.h>

using aidl::android::hardware::gnss::TucanaGnss;

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(2);
    ABinderProcess_startThreadPool();

    auto gnss = ndk::SharedRefBase::make<TucanaGnss>();
    const std::string instance = std::string() + TucanaGnss::descriptor + "/default";
    binder_status_t status = AServiceManager_addService(gnss->asBinder().get(), instance.c_str());
    if (status != STATUS_OK) {
        ALOGE("Failed to register %s: %d", instance.c_str(), status);
        return EXIT_FAILURE;
    }

    ALOGI("Registered %s", instance.c_str());
    ABinderProcess_joinThreadPool();
    return EXIT_FAILURE;
}
