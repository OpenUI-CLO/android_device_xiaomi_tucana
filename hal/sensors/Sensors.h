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

#include "DozeBucket.h"
#include "PocketGate.h"
#include "SscTransport.h"

#include <aidl/android/hardware/common/fmq/SynchronizedReadWrite.h>
#include <aidl/android/hardware/sensors/BnSensors.h>
#include <fmq/AidlMessageQueue.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace aidl::android::hardware::sensors {

using ::aidl::android::hardware::common::fmq::MQDescriptor;
using ::aidl::android::hardware::common::fmq::SynchronizedReadWrite;
using ::android::AidlMessageQueue;
using ::android::hardware::EventFlag;
using ::openui::sensors::PocketGate;
using ::openui::sensors::SscAttributes;
using ::openui::sensors::SscEndpoint;
using ::openui::sensors::SscEvent;
using ::openui::sensors::Suid;

class TucanaSensors : public BnSensors {
  public:
    TucanaSensors();
    ~TucanaSensors() override;

    ::ndk::ScopedAStatus activate(int32_t in_sensorHandle, bool in_enabled) override;
    ::ndk::ScopedAStatus batch(int32_t in_sensorHandle, int64_t in_samplingPeriodNs,
                               int64_t in_maxReportLatencyNs) override;
    ::ndk::ScopedAStatus configDirectReport(int32_t in_sensorHandle, int32_t in_channelHandle,
                                            ISensors::RateLevel in_rate,
                                            int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus flush(int32_t in_sensorHandle) override;
    ::ndk::ScopedAStatus getSensorsList(std::vector<SensorInfo>* _aidl_return) override;
    ::ndk::ScopedAStatus initialize(
            const MQDescriptor<Event, SynchronizedReadWrite>& in_eventQueueDescriptor,
            const MQDescriptor<int32_t, SynchronizedReadWrite>& in_wakeLockDescriptor,
            const std::shared_ptr<ISensorsCallback>& in_sensorsCallback) override;
    ::ndk::ScopedAStatus injectSensorData(const Event& in_event) override;
    ::ndk::ScopedAStatus registerDirectChannel(const ISensors::SharedMemInfo& in_mem,
                                               int32_t* _aidl_return) override;
    ::ndk::ScopedAStatus setOperationMode(ISensors::OperationMode in_mode) override;
    ::ndk::ScopedAStatus unregisterDirectChannel(int32_t in_channelHandle) override;

  private:
    enum StreamId : int {
        STREAM_ACCEL = 0,
        STREAM_GYRO,
        STREAM_GYRO_CAL,
        STREAM_MAG,
        STREAM_MAG_CAL,
        STREAM_LIGHT,
        STREAM_GRAVITY,
        STREAM_ROTV,
        STREAM_GAME_RV,
        STREAM_GEOMAG_RV,
        STREAM_ORI,
        STREAM_DEVICE_ORIENT,
        STREAM_PEDOMETER,
        STREAM_SIG_MOTION,
        STREAM_TILT,
        STREAM_PICKUP,
        STREAM_AOD,
        STREAM_COUNT,
    };

    // The handle comes from the position: add new kinds at the end.
    enum class SensorKind {
        ACCEL,
        ACCEL_UNCAL,
        GYRO,
        GYRO_UNCAL,
        MAG,
        MAG_UNCAL,
        LIGHT,
        GRAVITY,
        LINEAR_ACCEL,
        ROTV,
        GAME_RV,
        GEOMAG_RV,
        ORI,
        DEVICE_ORIENT,
        STEP_COUNTER,
        STEP_DETECTOR,
        SIG_MOTION,
        TILT,
        PICKUP,
        PALM,
        PROXIMITY,
        DOZE_BRIGHTNESS,
        UDFPS_LONG_PRESS,
        POCKET,
        TAP,
    };

    // Does not depend on which sensors the ADSP reported. The framework of a running system keeps
    // its handles after the HAL restarts.
    static constexpr int32_t handleFor(SensorKind kind) { return static_cast<int32_t>(kind) + 1; }

    struct StreamState {
        std::string dataType;
        Suid suid{};
        SscAttributes attrs{};
        bool present = false;
        bool onChange = false;
        bool oneShot = false;
        bool wakeup = false;
        bool calStream = false;

        int fd = -1;
        bool running = false;
        float activeRateHz = 0.0f;
        uint32_t activeBatchUs = 0;
        bool activeWakeup = false;
        bool dirty = false;
    };

    struct SensorEntry {
        SensorInfo info{};
        SensorKind kind = SensorKind::ACCEL;
        StreamId stream = STREAM_ACCEL;
        bool enabled = false;
        bool isWakeUp = false;
        bool isOneShot = false;
        int64_t samplingPeriodNs = 200000000LL;
        int64_t maxReportLatencyNs = 0;
        int64_t lastTimestampNs = 0;
        int32_t pendingFlushes = 0;
    };

    struct CalData {
        float bias[3] = {0.0f, 0.0f, 0.0f};
        uint8_t status = 0;
        bool valid = false;
    };

    void workerLoop();
    void signalWorker();
    void discoverSensors(const SscEndpoint& ep);
    void buildSensorCatalogLocked();
    // Returns false if a wanted stream could not be started.
    bool reconcileStreamsLocked();
    // Ends the flushes that the ADSP will not answer, or has just answered.
    void completeFlushesLocked(int sid);
    void closeAllStreamsLocked();
    void handleStreamEvent(StreamId sid, const SscEvent& ev);
    void postEvents(const std::vector<Event>& events, bool wakeup);
    void deleteEventFlagLocked();
    void wakeLockLoop();
    void updateWakeLock(int32_t eventsWritten, int32_t eventsHandled);
    void palmLoop();
    void setPalmEnabled(bool enabled);
    void proxLoop();
    void setProxEnabled(bool enabled);
    void signalProx();
    // The pocket sensor: the light, the tilt and short measurements in proxLoop().
    void setPocketEnabled(bool enabled);
    void postPocket(bool near);
    PocketGate::Result updatePocket(const std::function<PocketGate::Result(PocketGate&)>& step);
    void udfpsLoop();
    void setUdfpsEnabled(bool enabled);
    void signalUdfps();
    void setTapEnabled(bool enabled);
    void fireTouchTrigger(int32_t handle, std::atomic_bool* enabled, float x, float y, float radius);

    static constexpr const char* kWakeLockName = "OpenUISensorsHAL_WAKEUP";

    std::mutex mStateLock;
    std::condition_variable mDiscoveryCv;
    bool mDiscoveryDone = false;
    bool mEndpointUp = false;
    SscEndpoint mEndpoint{};

    StreamState mStreams[STREAM_COUNT];
    std::map<int32_t, SensorEntry> mSensors;
    int32_t mPalmHandle = -1;
    int32_t mProxHandle = -1;
    int32_t mUdfpsHandle = -1;
    int32_t mTapHandle = -1;
    int32_t mPocketHandle = -1;
    int mLastDozeBucket = -1;

    // In the dark the light sensor reports its noise, and each report wakes up the SoC. While
    // mLightQuiet is set it may not, and the "Aod" sensor of the ADSP, which only reports when the
    // light comes back, does it instead.
    void updateLightQuietLocked(float lux, bool* needReconcile);
    void leaveLightQuietLocked();
    int64_t mLightDarkSinceNs = 0;
    bool mLightQuiet = false;
    bool mAodStarted = false;  // It has sent the state it starts with.

    CalData mGyroCal{};
    CalData mMagCal{};
    int64_t mStepCounterBase = 0;
    uint32_t mLastStepCount = 0;
    bool mHasLastStepCount = false;

    int mWakeFd = -1;
    std::atomic_bool mStopWorker{false};
    std::thread mWorkerThread;

    std::atomic_bool mPalmEnabled{false};
    std::atomic_bool mStopPalm{false};
    std::mutex mPalmCvLock;
    std::condition_variable mPalmCv;
    std::thread mPalmThread;

    int mProxWakeFd = -1;
    std::atomic_bool mProxEnabled{false};
    std::atomic_bool mStopProx{false};
    std::mutex mProxCvLock;
    std::condition_variable mProxCv;
    PocketGate mPocketGate;       // Guarded by mProxCvLock.
    bool mPocketEnabled = false;  // Guarded by mProxCvLock.
    uint32_t mPocketUpdates = 0;  // Guarded by mProxCvLock.
    std::atomic_int mPocketGravity{0};  // Samples still to read.
    std::atomic_bool mPocketMeasure{false};
    std::atomic_bool mPocketDark{false};
    std::thread mProxThread;

    int mUdfpsWakeFd = -1;
    std::atomic_bool mUdfpsEnabled{false};
    std::atomic_bool mTapEnabled{false};
    std::atomic_bool mStopUdfps{false};
    std::mutex mUdfpsCvLock;
    std::condition_variable mUdfpsCv;
    std::thread mUdfpsThread;

    std::mutex mWriteLock;
    std::unique_ptr<AidlMessageQueue<Event, SynchronizedReadWrite>> mEventQueue;
    std::unique_ptr<AidlMessageQueue<int32_t, SynchronizedReadWrite>> mWakeLockQueue;
    EventFlag* mEventQueueFlag = nullptr;
    std::shared_ptr<ISensorsCallback> mCallback;

    std::mutex mWakeLockLock;
    std::condition_variable mWakeLockCv;
    int32_t mOutstandingWakeUpEvents = 0;
    int64_t mAutoReleaseWakeLockTimeMs = 0;
    bool mHasWakeLock = false;
    std::atomic_bool mReadWakeLockRun{false};
    std::thread mWakeLockThread;
};

}  // namespace aidl::android::hardware::sensors
