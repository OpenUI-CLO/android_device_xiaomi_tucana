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

#define LOG_TAG "OpenUISensors"

#include "Sensors.h"
#include "PbWire.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <hardware_legacy/power.h>
#include <linux/input.h>
#include <log/log.h>
#include <poll.h>
#include <signal.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#include <utils/SystemClock.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <string>
#include "EllipticProximity.h"

namespace aidl::android::hardware::sensors {

using ::ndk::ScopedAStatus;
using ::openui::sensors::PbReader;
using ::openui::sensors::PbWriter;
using ::openui::sensors::SscTransport;

namespace {

constexpr float kGravityEarth = 9.80665f;
constexpr float kDegToRad = 0.017453292519943295f;
constexpr int kDiscoveryWaitTimeoutSec = 25;
constexpr const char* kPalmSysfsPath = "/sys/devices/virtual/touch/touch_dev/palm_sensor";
constexpr int32_t kSensorTypePalm = 33171025;
constexpr const char* kEllipticDevPath = "/dev/elliptic0";
constexpr const char* kUltrasoundSockName = "openui_ultrasound";
constexpr const char* kTouchDevPath = "/dev/xiaomi-touch";
constexpr unsigned int kTouchIocSetMode = 0x5400;
constexpr int32_t kTouchAodEnable = 11;
constexpr size_t kTouchArgs = 256;  // The driver copies its whole buffer.
// The first samples of the gravity may still be settling.
constexpr int kPocketGravitySamples = 3;
constexpr const char* kPocketWakeLockName = "OpenUISensorsHAL_POCKET";
using ::openui::sensors::classifyProximity;
using ::openui::sensors::decodeEllipticProximity;
using ::openui::sensors::kProxFarLimitCm;
using ::openui::sensors::kProxFarValueCm;
using ::openui::sensors::kProxNearLimitCm;
using ::openui::sensors::kProxNearValueCm;

int64_t steadyMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now().time_since_epoch())
            .count();
}

int connectUltrasoundCtl() {
    int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;

    struct sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    const size_t nameLen = std::strlen(kUltrasoundSockName);
    addr.sun_path[0] = '\0';
    std::memcpy(&addr.sun_path[1], kUltrasoundSockName, nameLen);
    const socklen_t addrLen =
            static_cast<socklen_t>(offsetof(struct sockaddr_un, sun_path) + 1 + nameLen);

    if (connect(fd, reinterpret_cast<struct sockaddr*>(&addr), addrLen) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool sendUltrasoundCmd(int fd, char cmd, int timeoutMs) {
    if (send(fd, &cmd, 1, MSG_NOSIGNAL) != 1) return false;
    struct pollfd pfd{.fd = fd, .events = POLLIN};
    if (poll(&pfd, 1, timeoutMs) <= 0 || !(pfd.revents & POLLIN)) return false;
    char ack = 0;
    return read(fd, &ack, 1) == 1 && ack == 'K';
}

void palmWakeSignalHandler(int /*sig*/) {}

bool writeSysfsChar(const char* path, char c) {
    int fd = open(path, O_WRONLY | O_CLOEXEC);
    if (fd < 0) return false;
    char buf[2] = {c, '\n'};
    ssize_t n = write(fd, buf, sizeof(buf));
    close(fd);
    return n == static_cast<ssize_t>(sizeof(buf));
}

SensorStatus toSensorStatus(uint32_t s) {
    switch (s) {
        case 1:
            return SensorStatus::ACCURACY_LOW;
        case 2:
            return SensorStatus::ACCURACY_MEDIUM;
        case 3:
            return SensorStatus::ACCURACY_HIGH;
        default:
            return SensorStatus::UNRELIABLE;
    }
}

bool parseFloatEventPayload(const uint8_t* data, size_t len, float* outVals, int maxVals,
                            int* outCount, uint32_t* outStatus) {
    PbReader r(data, len);
    PbReader::Field f;
    int n = 0;
    uint32_t st = 0;
    while (r.next(&f)) {
        if (f.num == 1 && f.wire == 5 && n < maxVals) {
            outVals[n++] = f.asFloat();
        } else if (f.num == 1 && f.wire == 2) {
            for (size_t off = 0; off + 4 <= f.blen && n < maxVals; off += 4) {
                float v = 0.0f;
                std::memcpy(&v, f.bytes + off, 4);
                outVals[n++] = v;
            }
        } else if (f.num == 2 && f.wire == 0) {
            st = static_cast<uint32_t>(f.uval);
        }
    }
    *outCount = n;
    *outStatus = st;
    return n > 0;
}

bool parseCalEventPayload(const uint8_t* data, size_t len, float bias[3], uint8_t* outStatus) {
    PbReader r(data, len);
    PbReader::Field f;
    int n = 0;
    uint32_t st = 0;
    while (r.next(&f)) {
        if (f.num == 1 && f.wire == 5 && n < 3) {
            bias[n++] = f.asFloat();
        } else if (f.num == 1 && f.wire == 2) {
            for (size_t off = 0; off + 4 <= f.blen && n < 3; off += 4) {
                float v = 0.0f;
                std::memcpy(&v, f.bytes + off, 4);
                bias[n++] = v;
            }
        } else if (f.num == 4 && f.wire == 0) {
            st = static_cast<uint32_t>(f.uval);
        }
    }
    if (n == 3) {
        *outStatus = static_cast<uint8_t>(st);
        return true;
    }
    return false;
}

int32_t rateToDelayUs(float hz, int32_t fallbackUs) {
    if (hz <= 0.0f) return fallbackUs;
    int32_t us = static_cast<int32_t>(std::lround(1000000.0 / static_cast<double>(hz)));
    return us > 0 ? us : fallbackUs;
}

float uaToMa(int32_t ua, float fallbackMa) {
    return ua > 0 ? static_cast<float>(ua) / 1000.0f : fallbackMa;
}

Event makeFlushCompleteEvent(int32_t handle) {
    Event ev{};
    ev.timestamp = 0;
    ev.sensorHandle = handle;
    ev.sensorType = SensorType::META_DATA;
    Event::EventPayload::MetaData meta{};
    meta.what = Event::EventPayload::MetaData::MetaDataEventType::META_DATA_FLUSH_COMPLETE;
    ev.payload.set<Event::EventPayload::meta>(meta);
    return ev;
}

}  // namespace

TucanaSensors::TucanaSensors() {
    struct StreamDef {
        StreamId id;
        const char* dataType;
        bool onChange;
        bool oneShot;
        bool wakeup;
        bool calStream;
    };
    static constexpr StreamDef kDefs[] = {
            {STREAM_ACCEL, "accel", false, false, false, false},
            {STREAM_GYRO, "gyro", false, false, false, false},
            {STREAM_GYRO_CAL, "gyro_cal", true, false, false, true},
            {STREAM_MAG, "mag", false, false, false, false},
            {STREAM_MAG_CAL, "mag_cal", true, false, false, true},
            {STREAM_LIGHT, "ambient_light", true, false, false, false},
            {STREAM_GRAVITY, "gravity", false, false, false, false},
            {STREAM_ROTV, "rotv", false, false, false, false},
            {STREAM_GAME_RV, "game_rv", false, false, false, false},
            {STREAM_GEOMAG_RV, "geomag_rv", false, false, false, false},
            {STREAM_ORI, "ori", false, false, false, false},
            {STREAM_DEVICE_ORIENT, "device_orient", true, false, false, false},
            {STREAM_PEDOMETER, "pedometer", true, false, false, false},
            {STREAM_SIG_MOTION, "sig_motion", true, true, true, false},
            {STREAM_TILT, "tilt", true, false, true, false},
            {STREAM_PICKUP, "pickup", true, true, true, false},
            {STREAM_AOD, "Aod", true, false, true, false},
    };
    for (const auto& d : kDefs) {
        auto& s = mStreams[d.id];
        s.dataType = d.dataType;
        s.onChange = d.onChange;
        s.oneShot = d.oneShot;
        s.wakeup = d.wakeup;
        s.calStream = d.calStream;
    }

    struct sigaction sa{};
    sa.sa_handler = palmWakeSignalHandler;
    sigemptyset(&sa.sa_mask);
    sa.sa_flags = 0;  // Intentionally omit SA_RESTART so SIGUSR1 unblocks read().
    sigaction(SIGUSR1, &sa, nullptr);

    mWakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    mProxWakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    mUdfpsWakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    mWorkerThread = std::thread(&TucanaSensors::workerLoop, this);
    mPalmThread = std::thread(&TucanaSensors::palmLoop, this);
    mProxThread = std::thread(&TucanaSensors::proxLoop, this);
    mUdfpsThread = std::thread(&TucanaSensors::udfpsLoop, this);
}

TucanaSensors::~TucanaSensors() {
    mStopUdfps = true;
    mTapEnabled = false;
    setUdfpsEnabled(false);
    if (mUdfpsThread.joinable()) {
        mUdfpsThread.join();
    }
    if (mUdfpsWakeFd >= 0) {
        close(mUdfpsWakeFd);
        mUdfpsWakeFd = -1;
    }
    mStopProx = true;
    setProxEnabled(false);
    if (mProxThread.joinable()) {
        mProxThread.join();
    }
    if (mProxWakeFd >= 0) {
        close(mProxWakeFd);
        mProxWakeFd = -1;
    }
    mStopPalm = true;
    setPalmEnabled(false);
    setProxEnabled(false);
    mPalmCv.notify_all();
    if (mPalmThread.joinable()) {
        pthread_kill(mPalmThread.native_handle(), SIGUSR1);
        mPalmThread.join();
    }
    mStopWorker = true;
    signalWorker();
    if (mWorkerThread.joinable()) {
        mWorkerThread.join();
    }
    if (mReadWakeLockRun.exchange(false)) {
        {
            std::lock_guard<std::mutex> lock(mWakeLockLock);
        }
        mWakeLockCv.notify_all();
        if (mWakeLockThread.joinable()) {
            mWakeLockThread.join();
        }
    }
    {
        std::lock_guard<std::mutex> lock(mWriteLock);
        deleteEventFlagLocked();
    }
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        closeAllStreamsLocked();
    }
    if (mWakeFd >= 0) {
        close(mWakeFd);
        mWakeFd = -1;
    }
    if (mHasWakeLock) {
        release_wake_lock(kWakeLockName);
        mHasWakeLock = false;
    }
}

void TucanaSensors::signalWorker() {
    if (mWakeFd >= 0) {
        uint64_t one = 1;
        ssize_t r = write(mWakeFd, &one, sizeof(one));
        (void)r;
    }
}

void TucanaSensors::discoverSensors(const SscEndpoint& ep) {
    ALOGI("Discovering ADSP SSC sensors at QRTR %u:%u", ep.node, ep.port);

    // At cold boot, QMI service 400 comes up slightly before the ADSP finishes
    // loading the sensor registry and probing physical/fusion sensors. Wait
    // until core physical + fusion sensors are registered. Each round takes up to ~1 s if the ADSP
    // does not answer; getSensorsList() gives up after kDiscoveryWaitTimeoutSec.
    const int64_t startNs = SscTransport::boottimeNs();
    const int64_t readyDeadlineNs = startNs + 14 * 1000000000LL;
    const int64_t retryDeadlineNs = startNs + 16 * 1000000000LL;
    for (int attempt = 0; SscTransport::boottimeNs() < readyDeadlineNs && !mStopWorker.load();
         ++attempt) {
        std::vector<Suid> accelS, alsS, rotvS;
        bool hasAccel = SscTransport::querySuids(ep, "accel", &accelS, 300) && !accelS.empty();
        bool hasAls = SscTransport::querySuids(ep, "ambient_light", &alsS, 300) && !alsS.empty();
        bool hasRotv = SscTransport::querySuids(ep, "rotv", &rotvS, 300) && !rotvS.empty();
        if (hasAccel && hasAls && hasRotv) {
            if (attempt > 0) {
                ALOGI("ADSP SSC sensors ready after %d wait cycles", attempt);
            }
            break;
        }
        usleep(150000);
    }

    int foundCount = 0;
    for (int i = 0; i < STREAM_COUNT; ++i) {
        auto& st = mStreams[i];
        std::vector<Suid> suids;
        SscAttributes attrs{};
        bool found = false;
        // A lost answer would leave the sensor out until the next boot.
        for (int attempt = 0; attempt < 3 && !found; ++attempt) {
            if (attempt > 0 && SscTransport::boottimeNs() >= retryDeadlineNs) break;
            suids.clear();
            attrs = SscAttributes{};
            if (!SscTransport::querySuids(ep, st.dataType, &suids, 500) || suids.empty()) {
                ALOGW("SSC data_type '%s' not found", st.dataType.c_str());
            } else if (!SscTransport::queryAttributes(ep, suids[0], &attrs, 500)) {
                ALOGW("SSC attributes query failed for '%s'", st.dataType.c_str());
            } else {
                found = true;
            }
        }
        if (!found) continue;
        if (!attrs.available) {
            ALOGW("SSC sensor '%s' reported unavailable", st.dataType.c_str());
            continue;
        }
        st.suid = suids[0];
        st.attrs = std::move(attrs);
        st.present = true;
        foundCount++;
    }

    {
        std::lock_guard<std::mutex> lock(mStateLock);
        mEndpoint = ep;
        mEndpointUp = true;
        if (mSensors.empty()) {
            buildSensorCatalogLocked();
        }
        mDiscoveryDone = true;
        for (int i = 0; i < STREAM_COUNT; ++i) {
            mStreams[i].dirty = true;
        }
    }
    mDiscoveryCv.notify_all();
    ALOGI("SSC discovery complete: %d streams, %zu Android sensors exposed", foundCount,
          mSensors.size());
}

void TucanaSensors::buildSensorCatalogLocked() {
    auto addSensor = [&](StreamId sid, SensorKind kind, SensorType type,
                         const std::string& typeStr, const std::string& nameOverride,
                         float maxRange, float resolution, float powerMa, int32_t minDelayUs,
                         int32_t maxDelayUs, int32_t fifoRes, int32_t fifoMax, int32_t flags,
                         const std::string& perm = "") {
        const auto& st = mStreams[sid];
        if (!st.present) return;

        SensorEntry e{};
        e.kind = kind;
        e.stream = sid;
        e.isWakeUp = (flags & SensorInfo::SENSOR_FLAG_BITS_WAKE_UP) != 0;
        e.isOneShot = (flags & SensorInfo::SENSOR_FLAG_BITS_MASK_REPORTING_MODE) ==
                      SensorInfo::SENSOR_FLAG_BITS_ONE_SHOT_MODE;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = nameOverride.empty() ? st.attrs.name : nameOverride;
        info.vendor = st.attrs.vendor.empty() ? "OpenUI" : st.attrs.vendor;
        info.version = st.attrs.version > 0 ? st.attrs.version : 1;
        info.type = type;
        info.typeAsString = typeStr;
        info.maxRange = maxRange;
        info.resolution = resolution;
        info.power = powerMa;
        info.minDelayUs = minDelayUs;
        info.maxDelayUs = maxDelayUs;
        info.fifoReservedEventCount = fifoRes;
        info.fifoMaxEventCount = fifoMax;
        info.requiredPermission = perm;
        info.flags = flags;

        mSensors[info.sensorHandle] = std::move(e);
    };

    // 1 & 2: Accelerometer (calibrated + uncalibrated)
    if (mStreams[STREAM_ACCEL].present) {
        const auto& a = mStreams[STREAM_ACCEL].attrs;
        float rangeG = a.hasSelectedRange ? std::fabs(a.selectedRangeMax) : 8.0f;
        float resMg = a.hasSelectedResolution ? a.selectedResolution : 0.244f;
        float maxRange = rangeG * kGravityEarth;
        float res = resMg * 0.001f * kGravityEarth;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 2404);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 40000));
        float pwr = uaToMa(a.activeCurrentUa, 0.17f);
        int32_t fifo = a.fifoSize > 0 ? a.fifoSize : 0;

        addSensor(STREAM_ACCEL, SensorKind::ACCEL, SensorType::ACCELEROMETER,
                  "android.sensor.accelerometer", a.name + " Accelerometer", maxRange, res, pwr,
                  minUs, maxUs, fifo, fifo, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
        addSensor(STREAM_ACCEL, SensorKind::ACCEL_UNCAL, SensorType::ACCELEROMETER_UNCALIBRATED,
                  "android.sensor.accelerometer_uncalibrated",
                  a.name + " Accelerometer Uncalibrated", maxRange, res, pwr, minUs, maxUs, fifo,
                  fifo, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 3 & 4: Gyroscope (calibrated via gyro_cal + uncalibrated)
    if (mStreams[STREAM_GYRO].present) {
        const auto& a = mStreams[STREAM_GYRO].attrs;
        float rangeDps = a.hasSelectedRange ? std::fabs(a.selectedRangeMax) : 1000.0f;
        float resDps = a.hasSelectedResolution ? a.selectedResolution : 0.035f;
        float maxRange = rangeDps * kDegToRad;
        float res = resDps * kDegToRad;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 2404);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 40000));
        float pwr = uaToMa(a.activeCurrentUa, 0.55f);
        int32_t fifo = a.fifoSize > 0 ? a.fifoSize : 0;

        addSensor(STREAM_GYRO, SensorKind::GYRO, SensorType::GYROSCOPE,
                  "android.sensor.gyroscope", a.name + " Gyroscope", maxRange, res, pwr, minUs,
                  maxUs, fifo, fifo, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
        addSensor(STREAM_GYRO, SensorKind::GYRO_UNCAL, SensorType::GYROSCOPE_UNCALIBRATED,
                  "android.sensor.gyroscope_uncalibrated", a.name + " Gyroscope Uncalibrated",
                  maxRange, res, pwr, minUs, maxUs, fifo, fifo,
                  SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 5 & 6: Magnetometer (calibrated via mag_cal + uncalibrated)
    if (mStreams[STREAM_MAG].present) {
        const auto& a = mStreams[STREAM_MAG].attrs;
        float maxRange = a.hasSelectedRange ? std::fabs(a.selectedRangeMax) : 4912.0f;
        float res = a.hasSelectedResolution ? a.selectedResolution : 0.15f;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 10000);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 100000));
        float pwr = uaToMa(a.activeCurrentUa, 1.1f);

        addSensor(STREAM_MAG, SensorKind::MAG, SensorType::MAGNETIC_FIELD,
                  "android.sensor.magnetic_field", a.name + " Magnetometer", maxRange, res, pwr,
                  minUs, maxUs, 0, 0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
        addSensor(STREAM_MAG, SensorKind::MAG_UNCAL, SensorType::MAGNETIC_FIELD_UNCALIBRATED,
                  "android.sensor.magnetic_field_uncalibrated",
                  a.name + " Magnetometer Uncalibrated", maxRange, res, pwr, minUs, maxUs, 0, 0,
                  SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 7: Ambient Light
    if (mStreams[STREAM_LIGHT].present) {
        const auto& a = mStreams[STREAM_LIGHT].attrs;
        float maxRange = (!a.ranges.empty() && a.ranges.back().second > 0.0f)
                                 ? a.ranges.back().second
                                 : 65535.0f;
        float res = (!a.resolutions.empty() && a.resolutions[0] > 0.0f) ? a.resolutions[0] : 0.1f;
        float pwr = uaToMa(a.activeCurrentUa, 0.09f);

        addSensor(STREAM_LIGHT, SensorKind::LIGHT, SensorType::LIGHT, "android.sensor.light",
                  a.name + " Ambient Light", maxRange, res, pwr, 0, 0, 0, 0,
                  SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE);
    }

    // 8 & 9: Gravity & Linear Acceleration (both carried in SSC gravity stream)
    if (mStreams[STREAM_GRAVITY].present) {
        const auto& a = mStreams[STREAM_GRAVITY].attrs;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 5000);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 200000));
        float pwr = uaToMa(a.activeCurrentUa, 0.515f);

        addSensor(STREAM_GRAVITY, SensorKind::GRAVITY, SensorType::GRAVITY,
                  "android.sensor.gravity", "Gravity", 19.6133f, 0.0023928f, pwr, minUs, maxUs, 0,
                  0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
        addSensor(STREAM_GRAVITY, SensorKind::LINEAR_ACCEL, SensorType::LINEAR_ACCELERATION,
                  "android.sensor.linear_acceleration", "Linear Acceleration", 78.4532f, 0.0023928f,
                  pwr, minUs, maxUs, 0, 0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 10: Rotation Vector
    if (mStreams[STREAM_ROTV].present) {
        const auto& a = mStreams[STREAM_ROTV].attrs;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 5000);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 200000));
        float pwr = uaToMa(a.activeCurrentUa, 1.415f);

        addSensor(STREAM_ROTV, SensorKind::ROTV, SensorType::ROTATION_VECTOR,
                  "android.sensor.rotation_vector", "Rotation Vector", 1.0f, 1e-4f, pwr, minUs,
                  maxUs, 0, 0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 11: Game Rotation Vector
    if (mStreams[STREAM_GAME_RV].present) {
        const auto& a = mStreams[STREAM_GAME_RV].attrs;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 5000);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 200000));
        float pwr = uaToMa(a.activeCurrentUa, 0.515f);

        addSensor(STREAM_GAME_RV, SensorKind::GAME_RV, SensorType::GAME_ROTATION_VECTOR,
                  "android.sensor.game_rotation_vector", "Game Rotation Vector", 1.0f, 1e-4f, pwr,
                  minUs, maxUs, 0, 0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 12: Geomagnetic Rotation Vector
    if (mStreams[STREAM_GEOMAG_RV].present) {
        const auto& a = mStreams[STREAM_GEOMAG_RV].attrs;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 10000);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 200000));
        float pwr = uaToMa(a.activeCurrentUa, 1.05f);

        addSensor(STREAM_GEOMAG_RV, SensorKind::GEOMAG_RV, SensorType::GEOMAGNETIC_ROTATION_VECTOR,
                  "android.sensor.geomagnetic_rotation_vector", "Geomagnetic Rotation Vector", 1.0f,
                  1e-4f, pwr, minUs, maxUs, 0, 0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 13: Orientation (legacy)
    if (mStreams[STREAM_ORI].present) {
        const auto& a = mStreams[STREAM_ORI].attrs;
        int32_t minUs = rateToDelayUs(a.maxRateHz, 5000);
        int32_t maxUs = std::max(minUs, rateToDelayUs(a.minRateHz, 1000000));
        float pwr = uaToMa(a.activeCurrentUa, 1.4f);

        addSensor(STREAM_ORI, SensorKind::ORI, SensorType::ORIENTATION,
                  "android.sensor.orientation", "Orientation", 360.0f, 0.1f, pwr, minUs, maxUs, 0,
                  0, SensorInfo::SENSOR_FLAG_BITS_CONTINUOUS_MODE);
    }

    // 14: Device Orientation
    if (mStreams[STREAM_DEVICE_ORIENT].present) {
        addSensor(STREAM_DEVICE_ORIENT, SensorKind::DEVICE_ORIENT, SensorType::DEVICE_ORIENTATION,
                  "android.sensor.device_orientation", "Device Orientation", 3.0f, 1.0f, 0.17f, 0,
                  0, 0, 0, SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE);
    }

    // 15 & 16: Step Counter & Step Detector
    if (mStreams[STREAM_PEDOMETER].present) {
        const auto& a = mStreams[STREAM_PEDOMETER].attrs;
        float pwr = uaToMa(a.activeCurrentUa, 0.15f);
        const std::string perm = "android.permission.ACTIVITY_RECOGNITION";

        addSensor(STREAM_PEDOMETER, SensorKind::STEP_COUNTER, SensorType::STEP_COUNTER,
                  "android.sensor.step_counter", "Step Counter", 1e7f, 1.0f, pwr, 0, 0, 0, 0,
                  SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE, perm);
        addSensor(STREAM_PEDOMETER, SensorKind::STEP_DETECTOR, SensorType::STEP_DETECTOR,
                  "android.sensor.step_detector", "Step Detector", 1.0f, 1.0f, pwr, 0, 0, 0, 0,
                  SensorInfo::SENSOR_FLAG_BITS_SPECIAL_REPORTING_MODE, perm);
    }

    // 17: Significant Motion (one-shot wake-up)
    if (mStreams[STREAM_SIG_MOTION].present) {
        const auto& a = mStreams[STREAM_SIG_MOTION].attrs;
        float pwr = uaToMa(a.activeCurrentUa, 0.025f);
        addSensor(STREAM_SIG_MOTION, SensorKind::SIG_MOTION, SensorType::SIGNIFICANT_MOTION,
                  "android.sensor.significant_motion", "Significant Motion", 1.0f, 1.0f, pwr, -1, 0,
                  0, 0,
                  SensorInfo::SENSOR_FLAG_BITS_WAKE_UP |
                          SensorInfo::SENSOR_FLAG_BITS_ONE_SHOT_MODE);
    }

    // 18: Tilt Detector (special wake-up)
    if (mStreams[STREAM_TILT].present) {
        const auto& a = mStreams[STREAM_TILT].attrs;
        float pwr = uaToMa(a.activeCurrentUa, 0.025f);
        addSensor(STREAM_TILT, SensorKind::TILT, SensorType::TILT_DETECTOR,
                  "android.sensor.tilt_detector", "Tilt Detector", 1.0f, 1.0f, pwr, 0, 0, 0, 0,
                  SensorInfo::SENSOR_FLAG_BITS_WAKE_UP |
                          SensorInfo::SENSOR_FLAG_BITS_SPECIAL_REPORTING_MODE);
    }

    // 19: Pick Up Gesture (one-shot wake-up)
    if (mStreams[STREAM_PICKUP].present) {
        addSensor(STREAM_PICKUP, SensorKind::PICKUP, SensorType::PICK_UP_GESTURE,
                  "android.sensor.pick_up_gesture", "Pick Up Gesture", 1.0f, 1.0f, 0.17f, -1, 0, 0,
                  0,
                  SensorInfo::SENSOR_FLAG_BITS_WAKE_UP |
                          SensorInfo::SENSOR_FLAG_BITS_ONE_SHOT_MODE);
    }

    // 20: Touch Palm Sensor (/sys/devices/virtual/touch/touch_dev/palm_sensor)
    if (access(kPalmSysfsPath, R_OK | W_OK) == 0) {
        SensorEntry e{};
        e.kind = SensorKind::PALM;
        e.stream = STREAM_COUNT;
        e.isWakeUp = true;
        e.isOneShot = false;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = "Xiaomi Palm Sensor";
        info.vendor = "Xiaomi";
        info.version = 1;
        info.type = static_cast<SensorType>(kSensorTypePalm);
        info.typeAsString = "com.xiaomi.sensor.palm";
        info.maxRange = 1.0f;
        info.resolution = 1.0f;
        info.power = 0.01f;
        info.minDelayUs = 0;
        info.maxDelayUs = 0;
        info.fifoReservedEventCount = 0;
        info.fifoMaxEventCount = 0;
        info.flags = SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE |
                     SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;

        mPalmHandle = info.sensorHandle;
        mSensors[info.sensorHandle] = std::move(e);
    } else {
        ALOGW("Touch palm sensor node %s unavailable: %s", kPalmSysfsPath, strerror(errno));
    }

    // 21: Ultrasound Proximity (/dev/elliptic0 + audio HAL RX1/TX4 engine)
    if (access(kEllipticDevPath, R_OK) == 0) {
        SensorEntry e{};
        e.kind = SensorKind::PROXIMITY;
        e.stream = STREAM_COUNT;
        e.isWakeUp = true;
        e.isOneShot = false;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = "OpenUI Ultrasound Proximity";
        info.vendor = "OpenUI";
        info.version = 1;
        info.type = SensorType::PROXIMITY;
        info.typeAsString = "android.sensor.proximity";
        info.maxRange = kProxFarValueCm;
        info.resolution = kProxFarValueCm;
        info.power = 0.5f;
        info.minDelayUs = 0;
        info.maxDelayUs = 0;
        info.fifoReservedEventCount = 0;
        info.fifoMaxEventCount = 0;
        info.flags = SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE |
                     SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;

        mProxHandle = info.sensorHandle;
        mSensors[info.sensorHandle] = std::move(e);
    } else {
        ALOGW("Ultrasound proximity node %s unavailable: %s", kEllipticDevPath, strerror(errno));
    }

    // 22: AoD auto-brightness bucket sensor backed by STREAM_LIGHT (tcs3701).
    if (mStreams[STREAM_LIGHT].present) {
        SensorEntry e{};
        e.kind = SensorKind::DOZE_BRIGHTNESS;
        e.stream = STREAM_LIGHT;
        e.isWakeUp = true;
        e.isOneShot = false;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = "OpenUI Doze Brightness";
        info.vendor = "OpenUI";
        info.version = 1;
        info.type = static_cast<SensorType>(
                static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 1);
        info.typeAsString = "org.openui.sensor.doze_brightness";
        info.maxRange = 4.0f;
        info.resolution = 1.0f;
        info.power = 0.2f;
        info.minDelayUs = 0;
        info.maxDelayUs = 0;
        info.fifoReservedEventCount = 0;
        info.fifoMaxEventCount = 0;
        info.flags = SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE |
                     SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;

        mSensors[info.sensorHandle] = std::move(e);
    }

    // 23: Screen-off / AoD UDFPS trigger sensor backed by touch BTN_INFO (0x152).
    {
        SensorEntry e{};
        e.kind = SensorKind::UDFPS_LONG_PRESS;
        e.stream = STREAM_COUNT;
        e.isWakeUp = true;
        e.isOneShot = true;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = "OpenUI UDFPS Long Press";
        info.vendor = "OpenUI";
        info.version = 1;
        info.type = static_cast<SensorType>(
                static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 2);
        info.typeAsString = "org.openui.sensor.udfps_long_press";
        info.maxRange = 1.0f;
        info.resolution = 1.0f;
        info.power = 0.1f;
        info.minDelayUs = -1;
        info.maxDelayUs = 0;
        info.fifoReservedEventCount = 0;
        info.fifoMaxEventCount = 0;
        info.flags = SensorInfo::SENSOR_FLAG_BITS_ONE_SHOT_MODE |
                     SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;

        mUdfpsHandle = info.sensorHandle;
        mSensors[info.sensorHandle] = std::move(e);
    }

    // 24: Pocket sensor for the lock screen and the AoD: the ultrasound only when it is dark.
    if (mProxHandle >= 0 && mStreams[STREAM_LIGHT].present) {
        SensorEntry e{};
        e.kind = SensorKind::POCKET;
        e.stream = STREAM_LIGHT;
        e.isWakeUp = true;
        e.isOneShot = false;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = "OpenUI Pocket";
        info.vendor = "OpenUI";
        info.version = 1;
        info.type = static_cast<SensorType>(
                static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 3);
        info.typeAsString = "org.openui.sensor.pocket";
        info.maxRange = kProxFarValueCm;
        info.resolution = kProxFarValueCm;
        info.power = 0.2f;
        info.minDelayUs = 0;
        info.maxDelayUs = 0;
        info.fifoReservedEventCount = 0;
        info.fifoMaxEventCount = 0;
        info.flags = SensorInfo::SENSOR_FLAG_BITS_ON_CHANGE_MODE |
                     SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;

        mPocketHandle = info.sensorHandle;
        mSensors[info.sensorHandle] = std::move(e);
    }

    // 25: One tap with the screen off or in the AoD, from the touch controller (KEY_GOTO).
    {
        SensorEntry e{};
        e.kind = SensorKind::TAP;
        e.stream = STREAM_COUNT;
        e.isWakeUp = true;
        e.isOneShot = true;

        auto& info = e.info;
        info.sensorHandle = handleFor(e.kind);
        info.name = "OpenUI Tap";
        info.vendor = "OpenUI";
        info.version = 1;
        info.type = static_cast<SensorType>(
                static_cast<int32_t>(SensorType::DEVICE_PRIVATE_BASE) + 4);
        info.typeAsString = "org.openui.sensor.tap";
        info.maxRange = 1.0f;
        info.resolution = 1.0f;
        info.power = 0.1f;
        info.minDelayUs = -1;
        info.maxDelayUs = 0;
        info.fifoReservedEventCount = 0;
        info.fifoMaxEventCount = 0;
        info.flags = SensorInfo::SENSOR_FLAG_BITS_ONE_SHOT_MODE |
                     SensorInfo::SENSOR_FLAG_BITS_WAKE_UP;

        mTapHandle = info.sensorHandle;
        mSensors[info.sensorHandle] = std::move(e);
    }
}

void TucanaSensors::completeFlushesLocked(int sid) {
    std::vector<Event> events;
    for (auto& [h, e] : mSensors) {
        if (e.stream != sid) continue;
        for (; e.pendingFlushes > 0; --e.pendingFlushes) {
            events.push_back(makeFlushCompleteEvent(h));
        }
    }
    postEvents(events, false);
}

void TucanaSensors::closeAllStreamsLocked() {
    for (int i = 0; i < STREAM_COUNT; ++i) {
        completeFlushesLocked(i);
        if (mStreams[i].fd >= 0) {
            close(mStreams[i].fd);
            mStreams[i].fd = -1;
        }
        mStreams[i].running = false;
        mStreams[i].activeRateHz = 0.0f;
        mStreams[i].activeBatchUs = 0;
        mStreams[i].dirty = false;
    }
}

void TucanaSensors::leaveLightQuietLocked() {
    mLightQuiet = false;
    mLightDarkSinceNs = 0;
}

void TucanaSensors::updateLightQuietLocked(float lux, bool* needReconcile) {
    constexpr int64_t kDarkNs = 5000000000LL;
    if (lux >= PocketGate::kNotPitchDarkLux) {
        if (mLightQuiet) *needReconcile = true;
        leaveLightQuietLocked();
        return;
    }
    if (mLightQuiet || !mStreams[STREAM_AOD].present) return;
    const int64_t nowNs = SscTransport::boottimeNs();
    if (lux >= PocketGate::kPitchDarkLux) {
        mLightDarkSinceNs = 0;
    } else if (mLightDarkSinceNs == 0) {
        mLightDarkSinceNs = nowNs;
    } else if (nowNs - mLightDarkSinceNs >= kDarkNs) {
        mLightQuiet = true;
        mAodStarted = false;
        *needReconcile = true;
    }
}

bool TucanaSensors::reconcileStreamsLocked() {
    if (!mEndpointUp) return true;
    bool allRunning = true;

    bool want[STREAM_COUNT] = {};
    float wantRate[STREAM_COUNT] = {};
    uint32_t wantBatchUs[STREAM_COUNT] = {};
    bool hasBatch[STREAM_COUNT] = {};
    bool wantWakeup[STREAM_COUNT] = {};

    for (const auto& [h, e] : mSensors) {
        if (!e.enabled) continue;
        if (e.kind == SensorKind::PALM || e.kind == SensorKind::PROXIMITY ||
            e.stream >= STREAM_COUNT) continue;
        int sid = e.stream;
        want[sid] = true;
        if (e.isWakeUp) wantWakeup[sid] = true;

        if (!mStreams[sid].onChange) {
            int64_t periodNs = std::max<int64_t>(e.samplingPeriodNs, 1000000LL);
            float hz = static_cast<float>(1e9 / static_cast<double>(periodNs));
            if (hz > wantRate[sid]) wantRate[sid] = hz;
        }

        uint32_t batchUs = e.maxReportLatencyNs > 0
                                   ? static_cast<uint32_t>(std::min<int64_t>(
                                             e.maxReportLatencyNs / 1000LL, 60000000LL))
                                   : 0;
        if (!hasBatch[sid] || batchUs < wantBatchUs[sid]) {
            wantBatchUs[sid] = batchUs;
            hasBatch[sid] = true;
        }
    }

    if (!want[STREAM_LIGHT] || !wantWakeup[STREAM_LIGHT]) leaveLightQuietLocked();
    if (mLightQuiet) {
        want[STREAM_AOD] = true;
        // Only once the other one is listening.
        if (mStreams[STREAM_AOD].running) wantWakeup[STREAM_LIGHT] = false;
    }

    if (mPocketDark.load()) want[STREAM_TILT] = true;
    if (mPocketGravity.load() > 0) {
        want[STREAM_GRAVITY] = true;
        wantWakeup[STREAM_GRAVITY] = true;
    }

    // Automatically run calibration helpers whenever gyro or mag is active.
    if (want[STREAM_GYRO] && mStreams[STREAM_GYRO_CAL].present) {
        want[STREAM_GYRO_CAL] = true;
    }
    if (want[STREAM_MAG] && mStreams[STREAM_MAG_CAL].present) {
        want[STREAM_MAG_CAL] = true;
    }

    for (int i = 0; i < STREAM_COUNT; ++i) {
        auto& st = mStreams[i];
        if (!st.present) continue;

        if (!want[i]) {
            if (st.fd >= 0) {
                close(st.fd);
                st.fd = -1;
                completeFlushesLocked(i);
            }
            st.running = false;
            st.activeRateHz = 0.0f;
            st.activeBatchUs = 0;
            st.dirty = false;
            continue;
        }

        float reqRate = wantRate[i];
        if (!st.onChange) {
            float minR = st.attrs.minRateHz > 0.0f ? st.attrs.minRateHz : 5.0f;
            float maxR = st.attrs.maxRateHz > 0.0f ? st.attrs.maxRateHz : 200.0f;
            reqRate = std::clamp(reqRate, minR, maxR);
        }
        uint32_t reqBatchUs = wantBatchUs[i];
        const bool wakeup = st.wakeup || wantWakeup[i];
        bool needSend = !st.running || st.fd < 0 || st.dirty ||
                        (!st.onChange && std::fabs(reqRate - st.activeRateHz) > 0.01f) ||
                        (reqBatchUs != st.activeBatchUs) || wakeup != st.activeWakeup;
        if (!needSend) continue;

        if (st.fd < 0) {
            st.fd = SscTransport::openQrtrSocket();
            if (st.fd < 0) {
                allRunning = false;
                continue;
            }
        }

        bool ok = false;
        if (st.onChange) {
            ok = SscTransport::sendClientRequest(st.fd, mEndpoint, st.suid,
                                                 ::openui::sensors::kMsgStdOnChangeConfig, nullptr,
                                                 0, wakeup, reqBatchUs);
        } else {
            PbWriter cfg;
            cfg.putFloat(1, reqRate);
            ok = SscTransport::sendClientRequest(st.fd, mEndpoint, st.suid,
                                                 ::openui::sensors::kMsgStdSensorConfig, cfg.data(),
                                                 cfg.size(), wakeup, reqBatchUs);
        }

        if (ok) {
            st.running = true;
            st.activeRateHz = reqRate;
            st.activeBatchUs = reqBatchUs;
            st.activeWakeup = wakeup;
            st.dirty = false;
        } else {
            close(st.fd);
            st.fd = -1;
            st.running = false;
            completeFlushesLocked(i);
            allRunning = false;
        }
    }
    return allRunning;
}

void TucanaSensors::handleStreamEvent(StreamId sid, const SscEvent& ev) {
    using namespace ::openui::sensors;

    // Handle calibration streams first.
    if (sid == STREAM_GYRO_CAL || sid == STREAM_MAG_CAL) {
        if (ev.msgId == kMsgCalEvent && ev.payload) {
            float bias[3] = {};
            uint8_t status = 0;
            if (parseCalEventPayload(ev.payload, ev.payloadLen, bias, &status)) {
                std::lock_guard<std::mutex> lock(mStateLock);
                CalData& dst = (sid == STREAM_GYRO_CAL) ? mGyroCal : mMagCal;
                std::memcpy(dst.bias, bias, sizeof(bias));
                dst.status = status;
                dst.valid = true;
            }
        }
        return;
    }

    int64_t tsNs = ev.timestampTicks != 0 ? SscTransport::ticksToBoottimeNs(ev.timestampTicks)
                                          : SscTransport::boottimeNs();
    std::vector<Event> outEvents;
    std::vector<Event> outWakeEvents;
    bool needReconcile = false;

    // Handle flush completion indication from ADSP.
    if (ev.msgId == kMsgStdFlushEvent) {
        std::lock_guard<std::mutex> lock(mStateLock);
        completeFlushesLocked(sid);
        return;
    }

    auto emitFor = [&](SensorEntry& e, const Event& baseEv) {
        Event copy = baseEv;
        copy.sensorHandle = e.info.sensorHandle;
        copy.sensorType = e.info.type;
        if (copy.timestamp <= e.lastTimestampNs) {
            copy.timestamp = e.lastTimestampNs + 1;
        }
        e.lastTimestampNs = copy.timestamp;
        if (e.isWakeUp) {
            outWakeEvents.push_back(copy);
        } else {
            outEvents.push_back(copy);
        }
        if (e.isOneShot) {
            e.enabled = false;
            needReconcile = true;
        }
    };

    {
        std::lock_guard<std::mutex> lock(mStateLock);

        if (sid == STREAM_PEDOMETER) {
            if (ev.msgId == kMsgPedometerStepEvent && ev.payload) {
                PbReader r(ev.payload, ev.payloadLen);
                PbReader::Field f;
                uint32_t stepCount = 0;
                bool hasStep = false;
                while (r.next(&f)) {
                    if (f.num == 1 && f.wire == 0) {
                        stepCount = static_cast<uint32_t>(f.uval);
                        hasStep = true;
                    }
                }
                if (hasStep) {
                    int64_t delta = 0;
                    if (mHasLastStepCount) {
                        delta = stepCount >= mLastStepCount
                                        ? static_cast<int64_t>(stepCount - mLastStepCount)
                                        : static_cast<int64_t>(stepCount);
                    } else {
                        delta = stepCount;
                        mHasLastStepCount = true;
                    }
                    mLastStepCount = stepCount;
                    mStepCounterBase += delta;

                    for (auto& [h, e] : mSensors) {
                        if (!e.enabled || e.stream != sid) continue;
                        if (e.kind == SensorKind::STEP_COUNTER) {
                            Event ae{};
                            ae.timestamp = tsNs;
                            ae.payload.set<Event::EventPayload::stepCount>(mStepCounterBase);
                            emitFor(e, ae);
                        } else if (e.kind == SensorKind::STEP_DETECTOR && delta > 0) {
                            Event ae{};
                            ae.timestamp = tsNs;
                            ae.payload.set<Event::EventPayload::scalar>(1.0f);
                            emitFor(e, ae);
                        }
                    }
                }
            }
        } else if (sid == STREAM_DEVICE_ORIENT) {
            float androidOrient = -1.0f;
            if (ev.msgId == kMsgDeviceOrientEvent && ev.payload) {
                PbReader r(ev.payload, ev.payloadLen);
                PbReader::Field f;
                int32_t state = -1;
                while (r.next(&f)) {
                    if (f.num == 1 && f.wire == 0) state = static_cast<int32_t>(f.uval);
                }
                // Qualcomm SEE sns_device_orient_event_type:
                // -1=UNKNOWN (flat), 0=0deg, 1=90deg CCW, 2=180deg, 3=270deg CCW.
                // Matches Android TYPE_DEVICE_ORIENTATION (0..3) directly.
                if (state >= 0 && state <= 3) {
                    androidOrient = static_cast<float>(state);
                }
            } else if ((ev.msgId == kMsgStdSensorEvent ||
                        ev.msgId == kMsgStdSensorRecurrentEvent) &&
                       ev.payload) {
                float vals[4] = {};
                int nv = 0;
                uint32_t st = 0;
                if (parseFloatEventPayload(ev.payload, ev.payloadLen, vals, 4, &nv, &st) &&
                    nv >= 1 && vals[0] >= 0.0f && vals[0] <= 3.0f) {
                    androidOrient = vals[0];
                }
            }
            if (androidOrient >= 0.0f) {
                for (auto& [h, e] : mSensors) {
                    if (!e.enabled || e.stream != sid) continue;
                    Event ae{};
                    ae.timestamp = tsNs;
                    ae.payload.set<Event::EventPayload::scalar>(androidOrient);
                    emitFor(e, ae);
                }
            }
        } else if (sid == STREAM_SIG_MOTION) {
            if (ev.msgId == kMsgSigMotionEvent || ev.msgId == kMsgStdSensorEvent) {
                for (auto& [h, e] : mSensors) {
                    if (!e.enabled || e.stream != sid) continue;
                    Event ae{};
                    ae.timestamp = tsNs;
                    ae.payload.set<Event::EventPayload::scalar>(1.0f);
                    emitFor(e, ae);
                }
            }
        } else if (sid == STREAM_AOD) {
            float vals[4] = {};
            int nv = 0;
            uint32_t st = 0;
            if (ev.msgId == kMsgAodEvent && ev.payload &&
                parseFloatEventPayload(ev.payload, ev.payloadLen, vals, 4, &nv, &st) && nv >= 1) {
                if (mAodStarted && mLightQuiet && vals[0] != kAodDark) {
                    leaveLightQuietLocked();
                    needReconcile = true;
                }
                mAodStarted = true;
            }
        } else if (sid == STREAM_TILT || sid == STREAM_PICKUP) {
            if (ev.msgId == kMsgTiltEvent || ev.msgId == kMsgStdSensorEvent ||
                ev.msgId == kMsgStdSensorRecurrentEvent) {
                if (sid == STREAM_TILT) {
                    updatePocket([](PocketGate& g) { return g.onMotion(); });
                }
                for (auto& [h, e] : mSensors) {
                    if (!e.enabled || e.stream != sid) continue;
                    Event ae{};
                    ae.timestamp = tsNs;
                    ae.payload.set<Event::EventPayload::scalar>(1.0f);
                    emitFor(e, ae);
                }
            }
        } else if ((ev.msgId == kMsgStdSensorEvent || ev.msgId == kMsgStdSensorRecurrentEvent) &&
                   ev.payload) {
            float vals[16] = {};
            int nv = 0;
            uint32_t st = 0;
            if (parseFloatEventPayload(ev.payload, ev.payloadLen, vals, 16, &nv, &st)) {
                if (sid == STREAM_LIGHT && nv >= 1) updateLightQuietLocked(vals[0], &needReconcile);
                if (sid == STREAM_GRAVITY && nv >= 3 && mPocketGravity.load() > 0 &&
                    --mPocketGravity == 0) {
                    const float z = vals[2];
                    const auto r =
                            updatePocket([z](PocketGate& g) { return g.onPosture(z); });
                    auto it = mSensors.find(mPocketHandle);
                    if (r.report && it != mSensors.end() && it->second.enabled) {
                        ALOGI("Pocket by darkness and posture: %d (z %.1f)", r.near, z);
                        Event ae{};
                        ae.timestamp = ::android::elapsedRealtimeNano();
                        Event::EventPayload::Data data{};
                        data.values[0] = r.near ? kProxNearValueCm : kProxFarValueCm;
                        ae.payload.set<Event::EventPayload::data>(data);
                        emitFor(it->second, ae);
                    }
                    needReconcile = true;
                }
                for (auto& [h, e] : mSensors) {
                    if (!e.enabled || e.stream != sid) continue;
                    Event ae{};
                    ae.timestamp = tsNs;

                    switch (e.kind) {
                        case SensorKind::ACCEL: {
                            if (nv < 3) continue;
                            Event::EventPayload::Vec3 v{};
                            v.x = vals[0];
                            v.y = vals[1];
                            v.z = vals[2];
                            v.status = toSensorStatus(st);
                            ae.payload.set<Event::EventPayload::vec3>(v);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::ACCEL_UNCAL: {
                            if (nv < 3) continue;
                            Event::EventPayload::Uncal u{};
                            u.x = vals[0];
                            u.y = vals[1];
                            u.z = vals[2];
                            ae.payload.set<Event::EventPayload::uncal>(u);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::GYRO: {
                            if (nv < 3) continue;
                            Event::EventPayload::Vec3 v{};
                            v.x = vals[0] - (mGyroCal.valid ? mGyroCal.bias[0] : 0.0f);
                            v.y = vals[1] - (mGyroCal.valid ? mGyroCal.bias[1] : 0.0f);
                            v.z = vals[2] - (mGyroCal.valid ? mGyroCal.bias[2] : 0.0f);
                            v.status = toSensorStatus(mGyroCal.valid ? mGyroCal.status : st);
                            ae.payload.set<Event::EventPayload::vec3>(v);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::GYRO_UNCAL: {
                            if (nv < 3) continue;
                            Event::EventPayload::Uncal u{};
                            u.x = vals[0];
                            u.y = vals[1];
                            u.z = vals[2];
                            u.xBias = mGyroCal.valid ? mGyroCal.bias[0] : 0.0f;
                            u.yBias = mGyroCal.valid ? mGyroCal.bias[1] : 0.0f;
                            u.zBias = mGyroCal.valid ? mGyroCal.bias[2] : 0.0f;
                            ae.payload.set<Event::EventPayload::uncal>(u);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::MAG: {
                            if (nv < 3) continue;
                            Event::EventPayload::Vec3 v{};
                            v.x = vals[0] - (mMagCal.valid ? mMagCal.bias[0] : 0.0f);
                            v.y = vals[1] - (mMagCal.valid ? mMagCal.bias[1] : 0.0f);
                            v.z = vals[2] - (mMagCal.valid ? mMagCal.bias[2] : 0.0f);
                            v.status = toSensorStatus(mMagCal.valid ? mMagCal.status : st);
                            ae.payload.set<Event::EventPayload::vec3>(v);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::MAG_UNCAL: {
                            if (nv < 3) continue;
                            Event::EventPayload::Uncal u{};
                            u.x = vals[0];
                            u.y = vals[1];
                            u.z = vals[2];
                            u.xBias = mMagCal.valid ? mMagCal.bias[0] : 0.0f;
                            u.yBias = mMagCal.valid ? mMagCal.bias[1] : 0.0f;
                            u.zBias = mMagCal.valid ? mMagCal.bias[2] : 0.0f;
                            ae.payload.set<Event::EventPayload::uncal>(u);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::LIGHT: {
                            if (nv < 1) continue;
                            ae.payload.set<Event::EventPayload::scalar>(std::max(0.0f, vals[0]));
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::DOZE_BRIGHTNESS: {
                            if (nv < 1) continue;
                            const float lux = std::max(0.0f, vals[0]);
                            const int bucket = (lux < 3.0f)     ? 1
                                               : (lux < 40.0f)  ? 2
                                               : (lux < 400.0f) ? 3
                                                                : 4;
                            if (bucket != mLastDozeBucket) {
                                mLastDozeBucket = bucket;
                                Event::EventPayload::Data data{};
                                data.values[0] = static_cast<float>(bucket);
                                ae.payload.set<Event::EventPayload::data>(data);
                                emitFor(e, ae);
                            }
                            break;
                        }
                        case SensorKind::POCKET: {
                            if (nv < 1) continue;
                            const float lux = std::max(0.0f, vals[0]);
                            const auto r = updatePocket(
                                    [lux](PocketGate& g) { return g.onLight(lux, steadyMs()); });
                            if (r.report) {
                                Event::EventPayload::Data data{};
                                data.values[0] = r.near ? kProxNearValueCm : kProxFarValueCm;
                                ae.payload.set<Event::EventPayload::data>(data);
                                emitFor(e, ae);
                            }
                            break;
                        }
                        case SensorKind::GRAVITY: {
                            if (nv < 3) continue;
                            Event::EventPayload::Vec3 v{};
                            v.x = vals[0];
                            v.y = vals[1];
                            v.z = vals[2];
                            v.status = toSensorStatus(st);
                            ae.payload.set<Event::EventPayload::vec3>(v);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::LINEAR_ACCEL: {
                            if (nv < 6) continue;
                            Event::EventPayload::Vec3 v{};
                            v.x = vals[3];
                            v.y = vals[4];
                            v.z = vals[5];
                            v.status = toSensorStatus(st);
                            ae.payload.set<Event::EventPayload::vec3>(v);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::ROTV:
                        case SensorKind::GEOMAG_RV: {
                            if (nv < 4) continue;
                            Event::EventPayload::Data d{};
                            d.values[0] = vals[0];
                            d.values[1] = vals[1];
                            d.values[2] = vals[2];
                            d.values[3] = vals[3];
                            d.values[4] = (nv >= 5 && vals[4] > 0.0f) ? vals[4] : -1.0f;
                            ae.payload.set<Event::EventPayload::data>(d);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::GAME_RV: {
                            if (nv < 4) continue;
                            Event::EventPayload::Vec4 v{};
                            v.x = vals[0];
                            v.y = vals[1];
                            v.z = vals[2];
                            v.w = vals[3];
                            ae.payload.set<Event::EventPayload::vec4>(v);
                            emitFor(e, ae);
                            break;
                        }
                        case SensorKind::ORI: {
                            if (nv < 3) continue;
                            Event::EventPayload::Vec3 v{};
                            v.x = vals[0];
                            v.y = vals[1];
                            v.z = vals[2];
                            v.status = toSensorStatus(st);
                            ae.payload.set<Event::EventPayload::vec3>(v);
                            emitFor(e, ae);
                            break;
                        }
                        default:
                            break;
                    }
                }
            }
        }

        if (needReconcile) {
            reconcileStreamsLocked();
        }
    }

    if (!outEvents.empty()) postEvents(outEvents, false);
    if (!outWakeEvents.empty()) postEvents(outWakeEvents, true);
}

void TucanaSensors::workerLoop() {
    std::vector<uint8_t> rxBuf(65536);

    int monitorFd = -1;
    auto ensureMonitor = [&]() {
        if (monitorFd >= 0) return;
        monitorFd = SscTransport::openQrtrSocket();
        if (monitorFd >= 0) {
            if (!SscTransport::sendLookup(monitorFd, 400, 0)) {
                close(monitorFd);
                monitorFd = -1;
            }
        }
    };

    ensureMonitor();

    while (!mStopWorker.load()) {
        if (monitorFd < 0) {
            usleep(250000);
            ensureMonitor();
            continue;
        }

        std::vector<struct pollfd> pfds;
        std::vector<int> pfdStreamIds;

        pfds.push_back({mWakeFd, POLLIN, 0});
        pfdStreamIds.push_back(-1);

        pfds.push_back({monitorFd, POLLIN, 0});
        pfdStreamIds.push_back(-2);

        int timeoutMs = 500;
        {
            std::lock_guard<std::mutex> lock(mStateLock);
            const bool allRunning = reconcileStreamsLocked();
            // Nothing else wakes this thread to try a failed stream again.
            if (mEndpointUp) timeoutMs = allRunning ? -1 : 1000;
            for (int i = 0; i < STREAM_COUNT; ++i) {
                if (mStreams[i].fd >= 0) {
                    pfds.push_back({mStreams[i].fd, POLLIN, 0});
                    pfdStreamIds.push_back(i);
                }
            }
        }

        int pr = poll(pfds.data(), pfds.size(), timeoutMs);
        if (pr < 0) {
            if (errno == EINTR) continue;
            ALOGE("poll() failed: %s", strerror(errno));
            usleep(100000);
            continue;
        }
        if (pr == 0) {
            if (!mEndpointUp) {
                // Re-send lookup in case qrtr-ns started after our first attempt.
                SscTransport::sendLookup(monitorFd, 400, 0);
            }
            continue;
        }

        for (size_t idx = 0; idx < pfds.size(); ++idx) {
            if ((pfds[idx].revents & (POLLIN | POLLERR | POLLHUP)) == 0) continue;
            int sid = pfdStreamIds[idx];
            if (sid == -1) {
                uint64_t val = 0;
                ssize_t r = read(mWakeFd, &val, sizeof(val));
                (void)r;
            } else if (sid == -2) {
                bool delSrv = false;
                SscEndpoint newEp{};
                SscTransport::recvAndDispatch(monitorFd, rxBuf.data(), rxBuf.size(), nullptr,
                                              &delSrv, &newEp);
                if (delSrv) {
                    ALOGW("ADSP SSC service removed (SSR); closing active streams");
                    std::lock_guard<std::mutex> lock(mStateLock);
                    mEndpointUp = false;
                    closeAllStreamsLocked();
                } else if (newEp.valid()) {
                    bool alreadyUp = false;
                    {
                        std::lock_guard<std::mutex> lock(mStateLock);
                        alreadyUp = mEndpointUp && mEndpoint.node == newEp.node &&
                                    mEndpoint.port == newEp.port;
                    }
                    if (!alreadyUp) {
                        discoverSensors(newEp);
                    }
                }
            } else {
                {
                    // initialize() or an event handled above may have closed it since poll().
                    std::lock_guard<std::mutex> lock(mStateLock);
                    if (mStreams[sid].fd != pfds[idx].fd) continue;
                }
                SscTransport::recvAndDispatch(
                        pfds[idx].fd, rxBuf.data(), rxBuf.size(),
                        [&](const SscEvent& ev) {
                            handleStreamEvent(static_cast<StreamId>(sid), ev);
                        });
            }
        }
    }

    if (monitorFd >= 0) close(monitorFd);
}

void TucanaSensors::postEvents(const std::vector<Event>& events, bool wakeup) {
    if (events.empty()) return;
    std::lock_guard<std::mutex> lock(mWriteLock);
    if (!mEventQueue || !mEventQueueFlag) return;

    if (mEventQueue->write(events.data(), events.size())) {
        mEventQueueFlag->wake(
                static_cast<uint32_t>(BnSensors::EVENT_QUEUE_FLAG_BITS_READ_AND_PROCESS));
        if (wakeup) {
            updateWakeLock(static_cast<int32_t>(events.size()), 0);
        }
    } else {
        static uint32_t sDropped = 0;  // under mWriteLock
        if (sDropped++ % 100 == 0) {
            ALOGW("Event queue full: dropped %zu %s event(s) of sensor %d (%u drops so far)",
                  events.size(), wakeup ? "wake-up" : "non-wake-up", events[0].sensorHandle,
                  sDropped);
        }
    }
}

void TucanaSensors::deleteEventFlagLocked() {
    if (mEventQueueFlag != nullptr) {
        EventFlag::deleteEventFlag(&mEventQueueFlag);
        mEventQueueFlag = nullptr;
    }
}

void TucanaSensors::wakeLockLoop() {
    while (mReadWakeLockRun.load()) {
        constexpr int64_t kReadTimeoutNs = 500 * 1000 * 1000;
        {
            // There is nothing to release until an event takes the wake lock.
            std::unique_lock<std::mutex> lock(mWakeLockLock);
            mWakeLockCv.wait(lock, [this]() { return mHasWakeLock || !mReadWakeLockRun.load(); });
        }
        if (!mReadWakeLockRun.load()) break;
        int32_t handled = 0;
        if (mWakeLockQueue) {
            mWakeLockQueue->readBlocking(
                    &handled, 1, 0,
                    static_cast<uint32_t>(WAKE_LOCK_QUEUE_FLAG_BITS_DATA_WRITTEN), kReadTimeoutNs);
        }
        updateWakeLock(0, handled);
    }
}

void TucanaSensors::updateWakeLock(int32_t eventsWritten, int32_t eventsHandled) {
    std::lock_guard<std::mutex> lock(mWakeLockLock);
    mOutstandingWakeUpEvents =
            std::max<int32_t>(0, mOutstandingWakeUpEvents + eventsWritten - eventsHandled);

    if (eventsWritten > 0) {
        mAutoReleaseWakeLockTimeMs =
                ::android::uptimeMillis() + static_cast<int64_t>(WAKE_LOCK_TIMEOUT_SECONDS) * 1000;
    }

    if (!mHasWakeLock && mOutstandingWakeUpEvents > 0) {
        if (acquire_wake_lock(PARTIAL_WAKE_LOCK, kWakeLockName) == 0) {
            mHasWakeLock = true;
            mWakeLockCv.notify_all();
        }
    } else if (mHasWakeLock) {
        if (::android::uptimeMillis() > mAutoReleaseWakeLockTimeMs) {
            mOutstandingWakeUpEvents = 0;
        }
        if (mOutstandingWakeUpEvents == 0 && release_wake_lock(kWakeLockName) == 0) {
            mHasWakeLock = false;
        }
    }
}

void TucanaSensors::setPalmEnabled(bool enabled) {
    {
        // Under the lock palmLoop() waits with, see setProxEnabled().
        std::lock_guard<std::mutex> lock(mPalmCvLock);
        mPalmEnabled.store(enabled);
    }
    if (!writeSysfsChar(kPalmSysfsPath, enabled ? '1' : '0')) {
        ALOGW("Failed to write %c to %s: %s", enabled ? '1' : '0', kPalmSysfsPath,
              strerror(errno));
    }
    if (enabled) {
        // Emit initial uncovered state per on-change sensor contract.
        Event ev{};
        bool haveHandle = false;
        {
            std::lock_guard<std::mutex> lock(mStateLock);
            auto it = mSensors.find(mPalmHandle);
            if (it != mSensors.end() && it->second.enabled) {
                ev.sensorHandle = mPalmHandle;
                ev.sensorType = it->second.info.type;
                ev.timestamp = SscTransport::boottimeNs();
                if (ev.timestamp <= it->second.lastTimestampNs) {
                    ev.timestamp = it->second.lastTimestampNs + 1;
                }
                it->second.lastTimestampNs = ev.timestamp;
                Event::EventPayload::Data d{};
                d.values[0] = 0.0f;
                ev.payload.set<Event::EventPayload::data>(d);
                haveHandle = true;
            }
        }
        if (haveHandle) {
            postEvents({ev}, true);
        }
        mPalmCv.notify_all();
    } else {
        mPalmCv.notify_all();
        if (mPalmThread.joinable()) {
            pthread_kill(mPalmThread.native_handle(), SIGUSR1);
        }
    }
}

void TucanaSensors::palmLoop() {
    while (!mStopPalm.load()) {
        {
            std::unique_lock<std::mutex> lock(mPalmCvLock);
            mPalmCv.wait(lock, [this]() { return mStopPalm.load() || mPalmEnabled.load(); });
        }
        if (mStopPalm.load()) break;

        while (!mStopPalm.load() && mPalmEnabled.load()) {
            int fd = open(kPalmSysfsPath, O_RDONLY | O_CLOEXEC);
            if (fd < 0) {
                ALOGE("open(%s) failed: %s", kPalmSysfsPath, strerror(errno));
                usleep(250000);
                continue;
            }
            char buf[16] = {};
            ssize_t n = read(fd, buf, sizeof(buf) - 1);
            int savedErrno = errno;
            close(fd);

            if (n < 0) {
                if (savedErrno == EINTR) continue;
                ALOGE("read(%s) failed: %s", kPalmSysfsPath, strerror(savedErrno));
                usleep(250000);
                continue;
            }
            if (n == 0 || !mPalmEnabled.load()) continue;

            float val = (buf[0] == '1') ? 1.0f : 0.0f;
            Event ev{};
            bool shouldPost = false;
            {
                std::lock_guard<std::mutex> lock(mStateLock);
                auto it = mSensors.find(mPalmHandle);
                if (it != mSensors.end() && it->second.enabled) {
                    ev.sensorHandle = mPalmHandle;
                    ev.sensorType = it->second.info.type;
                    ev.timestamp = SscTransport::boottimeNs();
                    if (ev.timestamp <= it->second.lastTimestampNs) {
                        ev.timestamp = it->second.lastTimestampNs + 1;
                    }
                    it->second.lastTimestampNs = ev.timestamp;
                    Event::EventPayload::Data d{};
                    d.values[0] = val;
                    ev.payload.set<Event::EventPayload::data>(d);
                    shouldPost = true;
                }
            }
            if (shouldPost) {
                postEvents({ev}, true);
            }
        }
    }
}

void TucanaSensors::signalProx() {
    if (mProxWakeFd >= 0) {
        uint64_t one = 1;
        ssize_t r = write(mProxWakeFd, &one, sizeof(one));
        (void)r;
    }
}

void TucanaSensors::setProxEnabled(bool enabled) {
    {
        // Under the lock proxLoop() waits with, so the wakeup cannot fall between its check and wait.
        std::lock_guard<std::mutex> lock(mProxCvLock);
        mProxEnabled.store(enabled);
    }
    mProxCv.notify_all();
    signalProx();
}

void TucanaSensors::setPocketEnabled(bool enabled) {
    {
        std::lock_guard<std::mutex> lock(mProxCvLock);
        mPocketEnabled = enabled;
        mPocketMeasure.store(false);
        mPocketDark.store(false);
        mPocketGravity.store(0);
        if (enabled) mPocketGate.start(steadyMs());
    }
    mProxCv.notify_all();
    signalProx();
}

PocketGate::Result TucanaSensors::updatePocket(
        const std::function<PocketGate::Result(PocketGate&)>& step) {
    PocketGate::Result r;
    {
        std::lock_guard<std::mutex> lock(mProxCvLock);
        if (!mPocketEnabled) return r;
        r = step(mPocketGate);
        if (r.measure) mPocketMeasure.store(true);
        if (r.posture) mPocketGravity.store(kPocketGravitySamples);
        const bool darkChanged = mPocketDark.exchange(mPocketGate.dark()) != mPocketGate.dark();
        if (darkChanged || r.posture) signalWorker();
        ++mPocketUpdates;
    }
    mProxCv.notify_all();
    if (r.measure) signalProx();
    return r;
}

void TucanaSensors::postPocket(bool near) {
    Event ev{};
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        auto it = mSensors.find(mPocketHandle);
        if (it == mSensors.end() || !it->second.enabled) return;
        ev.sensorHandle = mPocketHandle;
        ev.sensorType = it->second.info.type;
        ev.timestamp = std::max(SscTransport::boottimeNs(), it->second.lastTimestampNs + 1);
        it->second.lastTimestampNs = ev.timestamp;
        Event::EventPayload::Data data{};
        data.values[0] = near ? kProxNearValueCm : kProxFarValueCm;
        ev.payload.set<Event::EventPayload::data>(data);
    }
    postEvents({ev}, true);
}

void TucanaSensors::proxLoop() {
    constexpr int kPocketSettleMs = 600;
    constexpr int kPocketStartTries = 3;
    constexpr int kProxRetryMinMs = 250;
    constexpr int kProxRetryMaxMs = 2000;
    int backoffMs = kProxRetryMinMs;
    int failStreak = 0;
    // Back off while the audio HAL or the ADSP is not ready; wake at once if proximity is disabled.
    auto retryLater = [&](const std::string& what, int err) {
        if (failStreak++ % 10 == 0) {
            ALOGW("Ultrasound proximity: %s failed: %s (attempt %d, next in %d ms)", what.c_str(),
                  err ? strerror(err) : "no ack", failStreak, backoffMs);
        }
        std::unique_lock<std::mutex> lock(mProxCvLock);
        mProxCv.wait_for(lock, std::chrono::milliseconds(backoffMs),
                         [this]() {
                             return mStopProx.load() ||
                                    (!mProxEnabled.load() && !mPocketMeasure.load());
                         });
        backoffMs = backoffMs * 2 > kProxRetryMaxMs ? kProxRetryMaxMs : backoffMs * 2;
    };

    auto finishPocket = [this](bool near) {
        mPocketMeasure.store(false);
        const auto r = updatePocket(
                [near](PocketGate& g) { return g.onMeasured(near, steadyMs()); });
        if (r.report) postPocket(r.near);
    };
    // A measurement for the pocket sensor alone keeps the SoC awake until the ultrasound stops.
    struct WakeLock {
        bool held = false;
        void set(bool on) {
            if (on == held) return;
            held = on;
            if (on) {
                acquire_wake_lock(PARTIAL_WAKE_LOCK, kPocketWakeLockName);
            } else {
                release_wake_lock(kPocketWakeLockName);
            }
        }
        ~WakeLock() { set(false); }
    } wakeLock;

    while (!mStopProx.load()) {
        const bool idle = !mProxEnabled.load() && !mPocketMeasure.load();
        if (idle) {
            failStreak = 0;
            backoffMs = kProxRetryMinMs;
            bool expired = false;
            {
                std::unique_lock<std::mutex> lock(mProxCvLock);
                const bool wasEnabled = mPocketEnabled;
                const uint32_t updates = mPocketUpdates;
                auto ready = [&]() {
                    return mStopProx.load() || mProxEnabled.load() || mPocketMeasure.load() ||
                           mPocketEnabled != wasEnabled || mPocketUpdates != updates;
                };
                wakeLock.set(mPocketEnabled && mPocketGate.settling());
                const int64_t waitMs = mPocketEnabled ? mPocketGate.timeoutMs(steadyMs()) : -1;
                if (waitMs < 0) {
                    mProxCv.wait(lock, ready);
                } else {
                    expired = !mProxCv.wait_for(lock, std::chrono::milliseconds(waitMs), ready);
                }
            }
            if (expired) updatePocket([](PocketGate& g) { return g.onTimer(steadyMs()); });
            continue;
        }
        wakeLock.set(!mProxEnabled.load());
        if (!mProxEnabled.load() && failStreak >= kPocketStartTries) {
            finishPocket(false);
            continue;
        }

        int ellipticFd = open(kEllipticDevPath, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (ellipticFd < 0) {
            retryLater("open " + std::string(kEllipticDevPath), errno);
            continue;
        }

        int ctrlFd = connectUltrasoundCtl();
        if (ctrlFd < 0) {
            int err = errno;
            close(ellipticFd);
            retryLater("connect @" + std::string(kUltrasoundSockName), err);
            continue;
        }
        if (!sendUltrasoundCmd(ctrlFd, '1', 2000)) {
            close(ctrlFd);
            close(ellipticFd);
            retryLater("start command", 0);
            continue;
        }
        if (failStreak > 0) {
            ALOGI("Ultrasound proximity started after %d failed attempt(s)", failStreak);
        }
        failStreak = 0;
        backoffMs = kProxRetryMinMs;

        bool hasReported = false;
        float lastDist = kProxFarValueCm;
        auto postProx = [this](float dist) {
            Event ev{};
            bool shouldPost = false;
            {
                std::lock_guard<std::mutex> lock(mStateLock);
                auto it = mSensors.find(mProxHandle);
                if (it != mSensors.end() && it->second.enabled) {
                    ev.sensorHandle = mProxHandle;
                    ev.sensorType = SensorType::PROXIMITY;
                    ev.timestamp = SscTransport::boottimeNs();
                    if (ev.timestamp <= it->second.lastTimestampNs) {
                        ev.timestamp = it->second.lastTimestampNs + 1;
                    }
                    it->second.lastTimestampNs = ev.timestamp;
                    ev.payload.set<Event::EventPayload::scalar>(dist);
                    shouldPost = true;
                }
            }
            if (shouldPost) {
                postEvents({ev}, true);
            }
        };

        int64_t firstReportMs = 0;
        while (!mStopProx.load() && (mProxEnabled.load() || mPocketMeasure.load())) {
            if (hasReported && firstReportMs == 0) firstReportMs = steadyMs();
            int64_t settleMs = -1;
            if (hasReported && mPocketMeasure.load()) {
                settleMs = firstReportMs + kPocketSettleMs - steadyMs();
                if (settleMs <= 0) {
                    finishPocket(lastDist == kProxNearValueCm);
                    continue;
                }
            }
            struct pollfd pfds[3] = {
                    {.fd = mProxWakeFd, .events = POLLIN},
                    {.fd = ellipticFd, .events = POLLIN},
                    {.fd = ctrlFd, .events = POLLIN},
            };
            int timeoutMs = hasReported ? static_cast<int>(settleMs) : 800;
            int rc = poll(pfds, 3, timeoutMs);
            if (rc < 0) {
                if (errno == EINTR) continue;
                ALOGE("Ultrasound proximity: poll failed: %s", strerror(errno));
                break;
            }
            if (rc == 0 && !hasReported) {
                hasReported = true;
                lastDist = kProxFarValueCm;
                postProx(lastDist);
                continue;
            }
            if (pfds[0].revents & POLLIN) {
                uint64_t val = 0;
                (void)read(mProxWakeFd, &val, sizeof(val));
            }
            if (pfds[1].revents & POLLIN) {
                uint8_t frame[512];
                // /dev/elliptic0 ignores O_NONBLOCK; read exactly one frame per POLLIN.
                ssize_t n = read(ellipticFd, frame, sizeof(frame));
                if (n > 0) {
                    float mm = 0.0f;
                    if (decodeEllipticProximity(frame, static_cast<size_t>(n), &mm)) {
                        float cm = mm / 10.0f;
                        float dist = classifyProximity(cm, hasReported, lastDist);
                        if (!hasReported || dist != lastDist) {
                            hasReported = true;
                            lastDist = dist;
                            ALOGI("Ultrasound proximity: %.1f cm (raw %.1f mm)", dist, mm);
                            postProx(dist);
                        }
                    }
                }
            }
            if (pfds[2].revents & (POLLHUP | POLLERR | POLLIN)) {
                char dummy = 0;
                if (read(ctrlFd, &dummy, 1) <= 0) {
                    ALOGW("Ultrasound audio control channel closed; reconnecting");
                    break;
                }
            }
        }

        (void)sendUltrasoundCmd(ctrlFd, '0', 500);
        close(ctrlFd);
        close(ellipticFd);
    }
}

void TucanaSensors::signalUdfps() {
    if (mUdfpsWakeFd >= 0) {
        uint64_t one = 1;
        (void)write(mUdfpsWakeFd, &one, sizeof(one));
    }
}

void TucanaSensors::setUdfpsEnabled(bool enabled) {
    {
        std::lock_guard<std::mutex> lock(mUdfpsCvLock);
        mUdfpsEnabled = enabled;
    }
    mUdfpsCv.notify_all();
    signalUdfps();
}

void TucanaSensors::setTapEnabled(bool enabled) {
    int fd = open(kTouchDevPath, O_RDWR | O_CLOEXEC);
    int32_t arg[kTouchArgs] = {kTouchAodEnable, enabled ? 1 : 0};
    if (fd < 0 || ioctl(fd, kTouchIocSetMode, arg) != 0) {
        ALOGE("Tap gesture %d: %s", enabled, strerror(errno));
    }
    if (fd >= 0) close(fd);
    {
        std::lock_guard<std::mutex> lock(mUdfpsCvLock);
        mTapEnabled = enabled;
    }
    mUdfpsCv.notify_all();
    signalUdfps();
}

void TucanaSensors::fireTouchTrigger(int32_t handle, std::atomic_bool* enabled, float x, float y,
                                     float radius) {
    Event out{};
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        auto it = mSensors.find(handle);
        // The framework has just disabled it.
        if (it == mSensors.end() || !it->second.enabled) return;
        it->second.enabled = false;
        // Under the lock, so that it cannot undo a new activate().
        *enabled = false;
        out.sensorType = it->second.info.type;
    }
    out.timestamp = ::android::elapsedRealtimeNano();
    out.sensorHandle = handle;
    Event::EventPayload::Data data{};
    data.values[0] = x;
    data.values[1] = y;
    data.values[3] = radius;
    data.values[4] = radius;
    out.payload.set<Event::EventPayload::data>(data);
    ALOGI("%s trigger fired", handle == mTapHandle ? "Tap" : "UDFPS screen-off/AoD");
    postEvents({out}, true);
}

void TucanaSensors::udfpsLoop() {
    static constexpr uint16_t kKeyFod = 0x152;  // BTN_INFO
    static constexpr float kFodX = 540.0f;
    static constexpr float kFodY = 1810.0f;
    static constexpr float kFodRadius = 95.0f;

    auto openTouchInput = []() -> int {
        DIR* dir = opendir("/dev/input");
        if (!dir) return -1;
        int found = -1;
        while (dirent* e = readdir(dir)) {
            if (std::strncmp(e->d_name, "event", 5) != 0) continue;
            std::string path = std::string("/dev/input/") + e->d_name;
            int fd = open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
            if (fd < 0) continue;
            char name[80] = {};
            if (ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name) > 0 &&
                (std::strcmp(name, "goodix_ts") == 0 || std::strcmp(name, "fts_ts") == 0 ||
                 std::strcmp(name, "fts") == 0)) {
                found = fd;
                break;
            }
            close(fd);
        }
        closedir(dir);
        return found;
    };

    while (!mStopUdfps) {
        {
            std::unique_lock<std::mutex> lock(mUdfpsCvLock);
            mUdfpsCv.wait(lock, [this]() { return mStopUdfps.load() || mUdfpsEnabled.load() ||
                                            mTapEnabled.load(); });
        }
        if (mStopUdfps) break;

        int fd = openTouchInput();
        if (fd < 0) {
            usleep(500000);
            continue;
        }

        // Drain any stale events queued before arming.
        input_event ev{};
        while (read(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
        }

        pollfd pfds[2]{};
        pfds[0].fd = mUdfpsWakeFd;
        pfds[0].events = POLLIN;
        pfds[1].fd = fd;
        pfds[1].events = POLLIN;

        while (!mStopUdfps && (mUdfpsEnabled || mTapEnabled)) {
            int r = poll(pfds, 2, -1);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (pfds[0].revents & POLLIN) {
                uint64_t val = 0;
                (void)read(mUdfpsWakeFd, &val, sizeof(val));
            }
            if (pfds[1].revents & POLLIN) {
                while (read(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
                    if (ev.type == EV_KEY && ev.code == KEY_GOTO && ev.value == 1) {
                        fireTouchTrigger(mTapHandle, &mTapEnabled, 0.0f, 0.0f, 0.0f);
                    }
                    if (ev.type == EV_KEY && ev.code == kKeyFod && ev.value == 1) {
                        fireTouchTrigger(mUdfpsHandle, &mUdfpsEnabled, kFodX, kFodY, kFodRadius);
                        break;
                    }
                }
            }
        }
        close(fd);
    }
}

ScopedAStatus TucanaSensors::getSensorsList(std::vector<SensorInfo>* _aidl_return) {
    std::unique_lock<std::mutex> lock(mStateLock);
    if (!mDiscoveryDone) {
        ALOGI("Waiting up to %ds for ADSP SSC discovery...", kDiscoveryWaitTimeoutSec);
        mDiscoveryCv.wait_for(lock, std::chrono::seconds(kDiscoveryWaitTimeoutSec),
                              [this]() { return mDiscoveryDone; });
    }
    _aidl_return->clear();
    _aidl_return->reserve(mSensors.size());
    for (const auto& [h, e] : mSensors) {
        _aidl_return->push_back(e.info);
    }
    ALOGI("getSensorsList returning %zu sensors", _aidl_return->size());
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaSensors::initialize(
        const MQDescriptor<Event, SynchronizedReadWrite>& in_eventQueueDescriptor,
        const MQDescriptor<int32_t, SynchronizedReadWrite>& in_wakeLockDescriptor,
        const std::shared_ptr<ISensorsCallback>& in_sensorsCallback) {
    ALOGI("Initializing OpenUI Sensors HAL");

    setPalmEnabled(false);
    setProxEnabled(false);
    setPocketEnabled(false);
    setUdfpsEnabled(false);
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        for (auto& [h, e] : mSensors) {
            e.enabled = false;
            e.pendingFlushes = 0;
        }
        closeAllStreamsLocked();
    }

    if (mReadWakeLockRun.exchange(false)) {
        {
            std::lock_guard<std::mutex> lock(mWakeLockLock);
        }
        mWakeLockCv.notify_all();
        if (mWakeLockThread.joinable()) {
            mWakeLockThread.join();
        }
    }

    ScopedAStatus status = ScopedAStatus::ok();
    {
        std::lock_guard<std::mutex> lock(mWriteLock);
        mCallback = in_sensorsCallback;
        mEventQueue = std::make_unique<AidlMessageQueue<Event, SynchronizedReadWrite>>(
                in_eventQueueDescriptor, true);
        deleteEventFlagLocked();
        if (EventFlag::createEventFlag(mEventQueue->getEventFlagWord(), &mEventQueueFlag) !=
            ::android::OK) {
            status = ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        mWakeLockQueue = std::make_unique<AidlMessageQueue<int32_t, SynchronizedReadWrite>>(
                in_wakeLockDescriptor, true);
        if (!mCallback || !mEventQueue || !mWakeLockQueue || !mEventQueueFlag) {
            status = ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
    }

    if (status.isOk()) {
        mReadWakeLockRun = true;
        mWakeLockThread = std::thread(&TucanaSensors::wakeLockLoop, this);
    }
    return status;
}

ScopedAStatus TucanaSensors::activate(int32_t in_sensorHandle, bool in_enabled) {
    bool isPalm = false;
    bool palmChanged = false;
    bool isProx = false;
    bool proxChanged = false;
    bool isUdfps = false;
    bool udfpsChanged = false;
    bool isTap = false;
    bool pocketChanged = false;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        auto it = mSensors.find(in_sensorHandle);
        if (it == mSensors.end()) {
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        if (it->second.kind == SensorKind::PALM) {
            isPalm = true;
            if (it->second.enabled != in_enabled) {
                it->second.enabled = in_enabled;
                palmChanged = true;
            }
        } else if (it->second.kind == SensorKind::PROXIMITY) {
            isProx = true;
            if (it->second.enabled != in_enabled) {
                it->second.enabled = in_enabled;
                proxChanged = true;
            }
        } else if (it->second.kind == SensorKind::UDFPS_LONG_PRESS) {
            isUdfps = true;
            if (it->second.enabled != in_enabled) {
                it->second.enabled = in_enabled;
                udfpsChanged = true;
            }
        } else if (it->second.kind == SensorKind::TAP) {
            isTap = true;
            it->second.enabled = in_enabled;
        } else if (it->second.enabled != in_enabled) {
            if (it->second.kind == SensorKind::DOZE_BRIGHTNESS && in_enabled) {
                mLastDozeBucket = -1;
            }
            pocketChanged = it->second.kind == SensorKind::POCKET;
            it->second.enabled = in_enabled;
            mStreams[it->second.stream].dirty = true;
        }
    }
    if (isPalm) {
        if (palmChanged) {
            setPalmEnabled(in_enabled);
        }
    } else if (isProx) {
        if (proxChanged) {
            setProxEnabled(in_enabled);
        }
    } else if (isUdfps) {
        if (udfpsChanged) {
            setUdfpsEnabled(in_enabled);
        }
    } else if (isTap) {
        // Always: a tap disables the sensor here, but not in the touch controller.
        setTapEnabled(in_enabled);
    } else {
        if (pocketChanged) {
            setPocketEnabled(in_enabled);
        }
        signalWorker();
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaSensors::batch(int32_t in_sensorHandle, int64_t in_samplingPeriodNs,
                                   int64_t in_maxReportLatencyNs) {
    if (in_samplingPeriodNs <= 0 || in_maxReportLatencyNs < 0) {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    bool isLocal = false;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        auto it = mSensors.find(in_sensorHandle);
        if (it == mSensors.end()) {
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        it->second.samplingPeriodNs = in_samplingPeriodNs;
        it->second.maxReportLatencyNs = in_maxReportLatencyNs;
        if (it->second.kind == SensorKind::PALM || it->second.kind == SensorKind::PROXIMITY ||
            it->second.kind == SensorKind::UDFPS_LONG_PRESS ||
            it->second.kind == SensorKind::TAP) {
            isLocal = true;
        } else if (it->second.enabled) {
            mStreams[it->second.stream].dirty = true;
        }
    }
    if (!isLocal) {
        signalWorker();
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaSensors::flush(int32_t in_sensorHandle) {
    bool sendImmediate = false;
    bool wakeup = false;
    {
        std::lock_guard<std::mutex> lock(mStateLock);
        auto it = mSensors.find(in_sensorHandle);
        if (it == mSensors.end()) {
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        if (!it->second.enabled || it->second.isOneShot) {
            return ScopedAStatus::fromServiceSpecificError(
                    static_cast<int32_t>(BnSensors::ERROR_BAD_VALUE));
        }
        wakeup = it->second.isWakeUp;
        if (it->second.kind == SensorKind::PALM || it->second.stream >= STREAM_COUNT) {
            sendImmediate = true;
        } else {
            auto& st = mStreams[it->second.stream];
            if (st.running && st.fd >= 0 && !st.onChange && mEndpointUp) {
                it->second.pendingFlushes++;
                if (!SscTransport::sendClientRequest(st.fd, mEndpoint, st.suid,
                                                     ::openui::sensors::kMsgStdFlushReq, nullptr, 0,
                                                     st.activeWakeup)) {
                    it->second.pendingFlushes--;
                    sendImmediate = true;
                }
            } else {
                sendImmediate = true;
            }
        }
    }
    if (sendImmediate) {
        postEvents({makeFlushCompleteEvent(in_sensorHandle)}, wakeup);
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaSensors::setOperationMode(ISensors::OperationMode in_mode) {
    if (in_mode == ISensors::OperationMode::NORMAL) {
        return ScopedAStatus::ok();
    }
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus TucanaSensors::injectSensorData(const Event& /* in_event */) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus TucanaSensors::registerDirectChannel(const ISensors::SharedMemInfo& /* in_mem */,
                                                   int32_t* _aidl_return) {
    *_aidl_return = 0;
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus TucanaSensors::unregisterDirectChannel(int32_t /* in_channelHandle */) {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

ScopedAStatus TucanaSensors::configDirectReport(int32_t /* in_sensorHandle */,
                                                int32_t /* in_channelHandle */,
                                                ISensors::RateLevel /* in_rate */,
                                                int32_t* _aidl_return) {
    *_aidl_return = 0;
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace aidl::android::hardware::sensors
