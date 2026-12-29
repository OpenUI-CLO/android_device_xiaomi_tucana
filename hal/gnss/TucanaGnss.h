/*
 * Copyright (C) 2026 OpenUI
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/android/hardware/gnss/BnGnss.h>
#include <aidl/android/hardware/gnss/BnGnssPsds.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <set>
#include <thread>
#include <vector>

namespace aidl::android::hardware::gnss {

class TucanaGnss : public BnGnss {
  public:
    TucanaGnss();
    ~TucanaGnss() override;

    ndk::ScopedAStatus setCallback(const std::shared_ptr<IGnssCallback>& callback) override;
    ndk::ScopedAStatus start() override;
    ndk::ScopedAStatus stop() override;
    ndk::ScopedAStatus close() override;

    ndk::ScopedAStatus injectTime(int64_t timeMs, int64_t timeReferenceMs,
                                  int uncertaintyMs) override;
    ndk::ScopedAStatus injectLocation(const GnssLocation& location) override;
    ndk::ScopedAStatus injectBestLocation(const GnssLocation& location) override;
    ndk::ScopedAStatus deleteAidingData(GnssAidingData aidingDataFlags) override;
    ndk::ScopedAStatus setPositionMode(const PositionModeOptions& options) override;
    ndk::ScopedAStatus startSvStatus() override;
    ndk::ScopedAStatus stopSvStatus() override;
    ndk::ScopedAStatus startNmea() override;
    ndk::ScopedAStatus stopNmea() override;

    ndk::ScopedAStatus getExtensionPsds(std::shared_ptr<IGnssPsds>* out) override;
    ndk::ScopedAStatus getExtensionGnssConfiguration(
            std::shared_ptr<IGnssConfiguration>* out) override;
    ndk::ScopedAStatus getExtensionGnssPowerIndication(
            std::shared_ptr<IGnssPowerIndication>* out) override;
    ndk::ScopedAStatus getExtensionGnssMeasurement(
            std::shared_ptr<IGnssMeasurementInterface>* out) override;
    ndk::ScopedAStatus getExtensionGnssBatching(std::shared_ptr<IGnssBatching>* out) override;
    ndk::ScopedAStatus getExtensionGnssGeofence(std::shared_ptr<IGnssGeofence>* out) override;
    ndk::ScopedAStatus getExtensionGnssNavigationMessage(
            std::shared_ptr<IGnssNavigationMessageInterface>* out) override;
    ndk::ScopedAStatus getExtensionAGnss(std::shared_ptr<IAGnss>* out) override;
    ndk::ScopedAStatus getExtensionAGnssRil(std::shared_ptr<IAGnssRil>* out) override;
    ndk::ScopedAStatus getExtensionGnssDebug(std::shared_ptr<IGnssDebug>* out) override;
    ndk::ScopedAStatus getExtensionGnssVisibilityControl(
            std::shared_ptr<visibility_control::IGnssVisibilityControl>* out) override;
    ndk::ScopedAStatus getExtensionGnssAntennaInfo(
            std::shared_ptr<IGnssAntennaInfo>* out) override;
    ndk::ScopedAStatus getExtensionMeasurementCorrections(
            std::shared_ptr<measurement_corrections::IMeasurementCorrectionsInterface>* out)
            override;
    ndk::ScopedAStatus getExtensionGnssAssistanceInterface(
            std::shared_ptr<gnss_assistance::IGnssAssistanceInterface>* out) override;

  private:
    bool ensureQmiConnectedLocked(std::unique_lock<std::mutex>& lock);
    void onLocServerUpLocked(uint32_t node, uint32_t port);
    bool sendStartLocked();
    bool sendQmiReqLocked(uint16_t msgId, const uint8_t* tlvs, size_t tlvLen);
    void rxThreadLoop(int fd);

    void handlePositionReportInd(const uint8_t* tlvs, size_t len);
    void handleGnssSvInfoInd(const uint8_t* tlvs, size_t len);
    void handleNmeaInd(const uint8_t* tlvs, size_t len);
    void handleEngineStateInd(const uint8_t* tlvs, size_t len);
    void handleInjectTimeReqInd();
    void handleInjectPredictedOrbitsReqInd();
    void handleStatusInd(const char* name, const uint8_t* tlvs, size_t len);

    friend class TucanaGnssPsds;
    bool injectPredictedOrbitsData(const std::vector<uint8_t>& data);
    void setPsdsCallback(const std::shared_ptr<IGnssPsdsCallback>& cb);

    std::mutex mLock;
    std::condition_variable mLocCv;
    std::shared_ptr<IGnssCallback> mCallback;
    std::shared_ptr<IGnssPsdsCallback> mPsdsCallback;
    std::shared_ptr<IGnssPsds> mPsds;
    int mSock = -1;
    uint32_t mLocNode = 0;
    uint32_t mLocPort = 0;
    bool mLocFound = false;
    uint16_t mTxnId = 1;
    uint8_t mSessionId = 1;
    uint32_t mMinIntervalMs = 1000;
    bool mSingleShot = false;

    std::atomic<bool> mNavigating{false};
    std::atomic<bool> mSvStatusEnabled{false};
    std::atomic<bool> mNmeaEnabled{false};
    std::thread mRxThread;

    std::mutex mUsedSvLock;
    std::set<uint16_t> mUsedSvIds;
};

}  // namespace aidl::android::hardware::gnss
