/*
 * Copyright (C) 2021 The Android Open Source Project
 * Copyright (C) 2026 The OpenUI Project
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

// Based on hardware/interfaces/usb/aidl/default (IUsb V3). The type-c class layer is replaced by
// the Android dual_role_usb class of the msm-4.14 kernel (drivers/usb/phy/class-dual-role.c), which
// the PD policy engine registers as /sys/class/dual_role_usb/otg_default.

#pragma once

#include <aidl/android/hardware/usb/BnUsb.h>
#include <aidl/android/hardware/usb/IUsbCallback.h>
#include <pthread.h>

#include <memory>
#include <string>

namespace aidl {
namespace android {
namespace hardware {
namespace usb {

using ::ndk::ScopedAStatus;
using ::std::shared_ptr;
using ::std::string;

struct Usb : public BnUsb {
    Usb();

    ScopedAStatus enableContaminantPresenceDetection(const string& in_portName, bool in_enable,
                                                     int64_t in_transactionId) override;
    ScopedAStatus queryPortStatus(int64_t in_transactionId) override;
    ScopedAStatus setCallback(const shared_ptr<IUsbCallback>& in_callback) override;
    ScopedAStatus switchRole(const string& in_portName, const PortRole& in_role,
                             int64_t in_transactionId) override;
    ScopedAStatus enableUsbData(const string& in_portName, bool in_enable,
                                int64_t in_transactionId) override;
    ScopedAStatus enableUsbDataWhileDocked(const string& in_portName,
                                           int64_t in_transactionId) override;
    ScopedAStatus limitPowerTransfer(const string& in_portName, bool in_limit,
                                     int64_t in_transactionId) override;
    ScopedAStatus resetUsbPort(const string& in_portName, int64_t in_transactionId) override;

    // Reads the ports and sends notifyPortStatusChange to the callback, if any.
    void reportPortStatus();

    shared_ptr<IUsbCallback> mCallback;
    // Protects mCallback
    pthread_mutex_t mLock;
    // Serialises role switches
    pthread_mutex_t mRoleSwitchLock;

  private:
    pthread_t mPoll;
};

}  // namespace usb
}  // namespace hardware
}  // namespace android
}  // namespace aidl
