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

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace openui::sensors {

struct Suid {
    uint64_t lo = 0;
    uint64_t hi = 0;

    bool valid() const { return lo != 0 || hi != 0; }
    bool operator==(const Suid& o) const { return lo == o.lo && hi == o.hi; }
};

inline constexpr Suid kSuidLookup = {0xababababababababULL, 0xababababababababULL};

// Qualcomm SEE standard message IDs (public wire constants).
inline constexpr uint32_t kMsgStdAttrReq = 1;
inline constexpr uint32_t kMsgStdFlushReq = 2;
inline constexpr uint32_t kMsgStdAttrEvent = 128;
inline constexpr uint32_t kMsgStdFlushEvent = 129;
inline constexpr uint32_t kMsgStdErrorEvent = 130;

inline constexpr uint32_t kMsgSuidReq = 512;
inline constexpr uint32_t kMsgSuidEvent = 768;

inline constexpr uint32_t kMsgStdSensorConfig = 513;
inline constexpr uint32_t kMsgStdOnChangeConfig = 514;
inline constexpr uint32_t kMsgStdSensorPhysicalConfigEvent = 768;
inline constexpr uint32_t kMsgStdSensorEvent = 1025;
// "Aod": 3 in the dark, 5 when some light comes back, 4 with more.
inline constexpr uint32_t kMsgAodEvent = 1024;
inline constexpr float kAodDark = 3.0f;
inline constexpr uint32_t kMsgStdSensorRecurrentEvent = 1026;
inline constexpr uint32_t kMsgCalEvent = 1022;

inline constexpr uint32_t kMsgSigMotionEvent = 772;
inline constexpr uint32_t kMsgTiltEvent = 774;
inline constexpr uint32_t kMsgPedometerConfigEvent = 775;
inline constexpr uint32_t kMsgDeviceOrientEvent = 776;
inline constexpr uint32_t kMsgPedometerStepEvent = 1028;

// Parsed subset of sns_std_attr_event.
struct SscAttributes {
    std::string name;
    std::string vendor;
    std::string type;
    bool available = false;
    int32_t version = 1;
    int32_t fifoSize = 0;
    int32_t activeCurrentUa = 0;
    int32_t streamType = 0;  // 0=STREAMING, 1=ON_CHANGE, 2=SINGLE_OUTPUT
    float minRateHz = 0.0f;
    float maxRateHz = 0.0f;
    float selectedResolution = 0.0f;
    float selectedRangeMin = 0.0f;
    float selectedRangeMax = 0.0f;
    bool hasSelectedResolution = false;
    bool hasSelectedRange = false;
    std::vector<float> rates;
    std::vector<float> resolutions;
    std::vector<std::pair<float, float>> ranges;
};

struct SscEvent {
    Suid suid;
    uint32_t msgId = 0;
    uint64_t timestampTicks = 0;
    const uint8_t* payload = nullptr;
    size_t payloadLen = 0;
};

struct SscEndpoint {
    uint32_t node = 0;
    uint32_t port = 0;
    bool valid() const { return node != 0 || port != 0; }
};

class SscTransport {
  public:
    static int openQrtrSocket();
    static bool sendLookup(int sock, uint32_t service = 400, uint32_t instance = 0);
    static bool lookupEndpoint(SscEndpoint* out, int timeoutMs);

    static bool sendClientRequest(int sock, const SscEndpoint& ep, const Suid& suid,
                                  uint32_t msgId, const uint8_t* innerPayload, size_t innerLen,
                                  bool wakeup, uint32_t batchPeriodUs = 0,
                                  uint32_t flushPeriodUs = 0);

    // Receives one QRTR packet and dispatches any embedded sns_client_event records.
    // Returns: >0 events dispatched, 0 non-indication (e.g. QMI resp), -1 error/ctrl.
    static int recvAndDispatch(int sock, uint8_t* buf, size_t bufSize,
                               const std::function<void(const SscEvent&)>& cb,
                               bool* outDelServer = nullptr, SscEndpoint* outNewServer = nullptr);

    static bool querySuids(const SscEndpoint& ep, const std::string& dataType,
                           std::vector<Suid>* outSuids, int timeoutMs = 1000);
    static bool queryAttributes(const SscEndpoint& ep, const Suid& suid, SscAttributes* outAttrs,
                                int timeoutMs = 1000);

    // Converts an ADSP QTimer tick timestamp (cntvct_el0 domain) to CLOCK_BOOTTIME ns.
    static int64_t ticksToBoottimeNs(uint64_t ticks);
    static int64_t boottimeNs();

  private:
    static std::atomic<uint16_t> sNextTxnId;
};

}  // namespace openui::sensors
