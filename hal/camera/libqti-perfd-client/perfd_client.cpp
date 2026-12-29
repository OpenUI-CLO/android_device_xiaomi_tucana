/*
 * Copyright (C) 2026 OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Clean-room vendor shim for libqti-perfd-client.so.
 * Routes QTI PerfLock requests (used by CamX/CHI and other vendor HALs)
 * to our AIDL android.hardware.power.IPower/default V6 HAL.
 */

#define LOG_TAG "libqti-perfd-client"

#include <aidl/android/hardware/power/Boost.h>
#include <aidl/android/hardware/power/IPower.h>
#include <aidl/android/hardware/power/Mode.h>
#include <android/binder_manager.h>
#include <log/log.h>

#include <algorithm>
#include <atomic>
#include <mutex>
#include <unordered_set>

namespace {

using ::aidl::android::hardware::power::Boost;
using ::aidl::android::hardware::power::IPower;
using ::aidl::android::hardware::power::Mode;

constexpr const char* kPowerServiceName = "android.hardware.power.IPower/default";

std::mutex gLock;
std::shared_ptr<IPower> gPower;
std::unordered_set<int> gActiveSustainedHandles;
std::atomic<int> gNextHandle{1};

std::shared_ptr<IPower> getPowerHalLocked() {
    if (gPower != nullptr && AIBinder_isAlive(gPower->asBinder().get())) {
        return gPower;
    }
    ndk::SpAIBinder binder(AServiceManager_checkService(kPowerServiceName));
    if (binder.get() == nullptr) {
        gPower.reset();
        return nullptr;
    }
    gPower = IPower::fromBinder(binder);
    return gPower;
}

}  // namespace

extern "C" {

int perf_lock_acq(int handle, int duration, int /*list*/[], int /*numArgs*/) {
    int outHandle = handle;
    if (outHandle <= 0) {
        outHandle = gNextHandle.fetch_add(1, std::memory_order_relaxed);
        if (outHandle <= 0) {
            outHandle = 1;
        }
    }

    std::lock_guard<std::mutex> guard(gLock);
    auto power = getPowerHalLocked();
    if (power == nullptr) {
        return outHandle;
    }

    if (duration > 0) {
        int32_t boostMs = std::clamp(duration, 50, 5000);
        power->setBoost(Boost::INTERACTION, boostMs);
    } else {
        bool wasEmpty = gActiveSustainedHandles.empty();
        gActiveSustainedHandles.insert(outHandle);
        if (wasEmpty) {
            power->setMode(Mode::LAUNCH, true);
        }
    }
    return outHandle;
}

int perf_lock_rel(int handle) {
    if (handle <= 0) {
        return 0;
    }
    std::lock_guard<std::mutex> guard(gLock);
    if (gActiveSustainedHandles.erase(handle) > 0 && gActiveSustainedHandles.empty()) {
        auto power = getPowerHalLocked();
        if (power != nullptr) {
            power->setMode(Mode::LAUNCH, false);
        }
    }
    return 0;
}

int perf_hint(int /*hint*/, const char* /*pkg*/, int duration, int /*type*/) {
    std::lock_guard<std::mutex> guard(gLock);
    auto power = getPowerHalLocked();
    if (power != nullptr) {
        int32_t boostMs = duration > 0 ? std::clamp(duration, 50, 5000) : 500;
        power->setBoost(Boost::INTERACTION, boostMs);
    }
    return 0;
}

}  // extern "C"
