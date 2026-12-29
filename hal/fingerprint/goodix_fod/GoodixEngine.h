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

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <hardware/fingerprint.h>
#include <mutex>
#include <thread>

#include "GftucTa.h"
#include "GoodixDevice.h"

namespace openui::goodix {

// Clean-room Goodix Delmar optical fingerprint engine talking directly to
// /dev/goodix_fp and the gftuc Trusted Application.
class GoodixEngine {
  public:
    GoodixEngine() = default;
    ~GoodixEngine();

    GoodixEngine(const GoodixEngine&) = delete;
    GoodixEngine& operator=(const GoodixEngine&) = delete;

    int init();
    void deinit();

    void setNotify(fingerprint_notify_t notify);
    void setBoostCallback(std::function<void(bool)> cb) { mBoostCb = std::move(cb); }
    int setActiveGroup(uint32_t gid, const char* path);
    uint64_t preEnroll();
    int enroll(const hw_auth_token_t* hat, uint32_t gid, uint32_t timeoutSec);
    int postEnroll();
    uint64_t getAuthenticatorId();
    int cancel();
    int enumerate();
    int remove(uint32_t gid, uint32_t fid);
    int authenticate(uint64_t operationId, uint32_t gid);

    // FOD touch / illumination notifications from GoodixFod.
    void onFingerDown();
    void onFingerUp();
    void setUiReady(uint8_t uiState);
    void clearUiReady();

  private:
    enum class Mode {
        Idle,
        Enroll,
        Authenticate,
    };

    void workerLoop();
    void runEnrollCapture(uint32_t op);
    void runAuthCapture(uint32_t op);
    bool isStale(uint32_t op);
    bool waitForUiReady(uint32_t op, int timeoutMs);
    int wakeupSensor();
    void sleepSensor();
    int captureAndRead(uint32_t op, int32_t captureOp, uint32_t retry);
    int updateSensorIds(uint64_t mask);
    int readTemperature();
    uint32_t detectDisplayVendor();
    void onNetlinkEvent(uint8_t msg);

    void notifyMsg(const fingerprint_msg_t& msg);
    void notifyAcquired(int info);
    void notifyError(fingerprint_error_t err);

    GoodixDevice mDevice;
    GftucTa mTa;

    std::atomic<fingerprint_notify_t> mNotify{nullptr};
    std::function<void(bool)> mBoostCb;
    std::mutex mStateLock;
    std::condition_variable mCv;
    std::thread mWorker;
    bool mStopWorker = false;
    bool mInitialized = false;
    bool mSensorAwake = false;

    Mode mMode = Mode::Idle;
    uint32_t mActiveGid = 0;
    uint64_t mActiveOpId = 0;

    bool mFingerDown = false;
    bool mFingerDownPending = false;
    bool mUiTriggeredDown = false;
    bool mUiReady = false;
    uint8_t mUiState = 0;
    // Changes whenever an operation starts or is cancelled, so that a capture still running for the
    // previous one can tell. A flag would be cleared by the next start.
    uint32_t mOpGen = 0;
};

}  // namespace openui::goodix
