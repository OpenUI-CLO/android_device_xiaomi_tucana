/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstddef>
#include <cstdint>
#include <mutex>
#include <string>

struct QSEECom_handle;

namespace openui::fpc {

// Owns the FPC platform sysfs power resources, the QSEECom session to fpctuc,
// ION shared buffers, Keymaster HMAC provisioning, and host-side DB I/O.
class FpctucTa {
  public:
    FpctucTa() = default;
    ~FpctucTa();

    FpctucTa(const FpctucTa&) = delete;
    FpctucTa& operator=(const FpctucTa&) = delete;

    // Discover the FPC platform sysfs directory without opening the TA.
    static bool findSysfsPath(std::string* outPath);

    int start();
    void stop();
    bool isRunning() const { return mHandle != nullptr; }

    // Execute a command in the default shared buffer (up to 112 bytes).
    int sendCommand(void* cmd, size_t len);

    // Execute a sensor (target 10) command with automatic retry on SPI busy.
    int sendSensorCommand(void* cmd, size_t len);

    // Execute a variable-length command with header + trailing blob at offset 0x0c.
    int sendBlobCommand(uint32_t target, uint32_t cmdId,
                        const void* inData, uint32_t inLen,
                        void* outData, uint32_t outLen);

    // Host-side encrypted template DB persistence (<dir>/user.db).
    int loadTemplateDb(const std::string& dbPath);
    int storeTemplateDb(const std::string& dbPath);

  private:
    struct SharedBuf {
        int ionFd = -1;
        int dmabufFd = -1;
        void* vaddr = nullptr;
        uint32_t alignedSize = 0;
    };

    int enableHwResources();
    void disableHwResources();
    int provisionKeymasterHmac();

    bool allocShared(uint32_t minSize, SharedBuf* out);
    void freeShared(SharedBuf* buf);
    int transferLocked(SharedBuf* buf);
    int sendCommandLocked(void* cmd, size_t len);

    std::mutex mLock;
    std::string mSysfsPath;
    int mVregFd = -1;
    int mPrepareFd = -1;
    bool mHwEnabled = false;

    QSEECom_handle* mHandle = nullptr;
    SharedBuf mDefaultBuf;
};

}  // namespace openui::fpc
