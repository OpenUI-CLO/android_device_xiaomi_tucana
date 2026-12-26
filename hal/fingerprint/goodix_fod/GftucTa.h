/*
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

#pragma once

#include <cstdint>
#include <mutex>

struct QSEECom_handle;

namespace openui::goodix {

// QSEECom + ION transport for the gftuc optical fingerprint Trusted Application.
class GftucTa {
  public:
    GftucTa() = default;
    ~GftucTa();

    GftucTa(const GftucTa&) = delete;
    GftucTa& operator=(const GftucTa&) = delete;

    // Starts gftuc, allocates the 2 MiB ION carveout workspace, and fetches the
    // Keymaster auth-token HMAC key into gftuc.
    int start();
    void stop();
    bool isRunning() const { return mHandle != nullptr; }

    // Sends a command buffer to gftuc via QSEECom_send_modified_cmd and copies
    // the TA response back into buf in place. Returns 0 on transport+TA success.
    int sendCommand(void* buf, uint32_t len);

  private:
    struct IonBuf {
        int fd = -1;
        void* addr = nullptr;
        uint32_t size = 0;
    };

    bool allocIon(uint32_t size, IonBuf* out);
    void freeIon(IonBuf* buf);
    int provisionHmacKey();

    std::mutex mLock;
    QSEECom_handle* mHandle = nullptr;
    int mIonFd = -1;
    IonBuf mCarveout{};
    IonBuf mCmdBuf{};
    uint32_t mToken = 0;
};

}  // namespace openui::goodix
