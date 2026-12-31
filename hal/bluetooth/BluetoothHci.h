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

#pragma once

#include <aidl/android/hardware/bluetooth/BnBluetoothHci.h>
#include <aidl/android/hardware/bluetooth/IBluetoothHciCallbacks.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "BtSleep.h"

namespace aidl::android::hardware::bluetooth {

class TucanaBluetoothHci : public BnBluetoothHci,
                           private ::openui::bluetooth::InBandSleep::Link {
  public:
    TucanaBluetoothHci();
    ~TucanaBluetoothHci() override;

    ::ndk::ScopedAStatus initialize(
            const std::shared_ptr<IBluetoothHciCallbacks>& in_callback) override;
    ::ndk::ScopedAStatus sendHciCommand(const std::vector<uint8_t>& in_command) override;
    ::ndk::ScopedAStatus sendAclData(const std::vector<uint8_t>& in_data) override;
    ::ndk::ScopedAStatus sendScoData(const std::vector<uint8_t>& in_data) override;
    ::ndk::ScopedAStatus sendIsoData(const std::vector<uint8_t>& in_data) override;
    ::ndk::ScopedAStatus close() override;

  private:
    static void onClientDied(void* cookie);
    void handleClientDied();

    bool powerUpAndDownloadLocked();
    void teardownLocked();
    void rxLoop();
    void signalRxStop();
    void kickRx();

    // InBandSleep::Link, called with mTxLock held.
    bool write(const uint8_t* data, size_t len) override;
    void setClock(bool on) override;

    bool sendH4Packet(uint8_t pktType, const std::vector<uint8_t>& payload);

    std::mutex mStateLock;
    std::mutex mTxLock;
    ::openui::bluetooth::InBandSleep mSleep{this};  // Guarded by mTxLock.
    std::shared_ptr<IBluetoothHciCallbacks> mCallback;
    ::ndk::ScopedAIBinder_DeathRecipient mDeathRecipient;

    int mPowerFd = -1;
    int mUartFd = -1;
    int mWakeFd = -1;
    bool mInitialized = false;
    std::atomic_bool mStopRx{false};
    std::thread mRxThread;
};

}  // namespace aidl::android::hardware::bluetooth
