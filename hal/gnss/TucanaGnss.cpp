/*
 * Copyright (C) 2026 OpenUI
 *
 * Clean-room AIDL IGnss HAL speaking Qualcomm QMI LOC v2 (service 16) over QRTR.
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "TucanaGnss"

#include "TucanaGnss.h"

#include <libqrtr.h>
#include <log/log.h>
#include <poll.h>
#include <time.h>
#include <unistd.h>

#include <chrono>
#include <cstring>

namespace aidl::android::hardware::gnss {

namespace {

constexpr uint32_t kQrtrSvcLoc = 16;

constexpr uint16_t kQmiLocRegEventsReq = 0x0021;
constexpr uint16_t kQmiLocStartReq = 0x0022;
constexpr uint16_t kQmiLocStopReq = 0x0023;
constexpr uint16_t kQmiLocEventPosReportInd = 0x0024;
constexpr uint16_t kQmiLocEventGnssSvInfoInd = 0x0025;
constexpr uint16_t kQmiLocEventNmeaInd = 0x0026;
constexpr uint16_t kQmiLocEventInjectTimeReqInd = 0x0028;
constexpr uint16_t kQmiLocEventInjectPredictedOrbitsReqInd = 0x0029;
constexpr uint16_t kQmiLocEventEngineStateInd = 0x002B;
constexpr uint16_t kQmiLocInjectPredictedOrbitsDataReq = 0x0035;
constexpr uint16_t kQmiLocInjectUtcTimeReq = 0x0038;
constexpr uint16_t kQmiLocInjectPositionReq = 0x0039;
constexpr uint16_t kQmiLocDeleteAssistDataReq = 0x0044;
constexpr uint16_t kQmiLocSetOperationModeReq = 0x004A;

constexpr uint64_t kEventMaskPositionReport = 0x00000001ULL;
constexpr uint64_t kEventMaskGnssSvInfo = 0x00000002ULL;
constexpr uint64_t kEventMaskNmea = 0x00000004ULL;
constexpr uint64_t kEventMaskInjectTimeReq = 0x00000010ULL;
constexpr uint64_t kEventMaskInjectPredictedOrbitsReq = 0x00000020ULL;
constexpr uint64_t kEventMaskEngineState = 0x00000100ULL;

constexpr size_t kMaxPredictedOrbitsPartLen = 1024;

struct __attribute__((packed)) QmiHdr {
    uint8_t type;
    uint16_t txn_id;
    uint16_t msg_id;
    uint16_t msg_len;
};

struct __attribute__((packed)) QmiLocSvInfoWire {
    uint32_t validMask;
    uint32_t system;
    uint16_t gnssSvId;
    uint8_t healthStatus;
    uint32_t svStatus;
    uint8_t svInfoMask;
    float elevation;
    float azimuth;
    float snr;
};

static_assert(sizeof(QmiLocSvInfoWire) == 28, "QmiLocSvInfoWire must be 28 bytes");

void appendTlv(std::vector<uint8_t>& out, uint8_t type, const void* data, uint16_t len) {
    out.push_back(type);
    out.push_back(static_cast<uint8_t>(len & 0xFF));
    out.push_back(static_cast<uint8_t>((len >> 8) & 0xFF));
    const auto* p = static_cast<const uint8_t*>(data);
    out.insert(out.end(), p, p + len);
}

int64_t boottimeNs() {
    struct timespec ts {};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

int64_t realtimeMs() {
    struct timespec ts {};
    clock_gettime(CLOCK_REALTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000LL + ts.tv_nsec / 1000000LL;
}

GnssConstellationType mapConstellation(uint32_t sys, uint16_t rawSvId, int32_t* outSvid) {
    switch (sys) {
        case 1:  // GPS
            *outSvid = rawSvId;
            return GnssConstellationType::GPS;
        case 2:  // GALILEO
            *outSvid = (rawSvId >= 301 && rawSvId <= 336) ? (rawSvId - 300) : rawSvId;
            return GnssConstellationType::GALILEO;
        case 3:  // SBAS
            *outSvid = rawSvId;
            return GnssConstellationType::SBAS;
        case 5:  // GLONASS
            *outSvid = (rawSvId >= 65 && rawSvId <= 96) ? (rawSvId - 64) : rawSvId;
            return GnssConstellationType::GLONASS;
        case 6:  // BDS
            *outSvid = (rawSvId >= 201 && rawSvId <= 263) ? (rawSvId - 200) : rawSvId;
            return GnssConstellationType::BEIDOU;
        case 7:  // QZSS
            *outSvid = rawSvId;
            return GnssConstellationType::QZSS;
        case 8:  // NAVIC / IRNSS
            *outSvid = (rawSvId >= 401 && rawSvId <= 420) ? (rawSvId - 400) : rawSvId;
            return GnssConstellationType::IRNSS;
        default:
            *outSvid = rawSvId;
            return GnssConstellationType::UNKNOWN;
    }
}

}  // namespace

TucanaGnss::TucanaGnss() = default;

TucanaGnss::~TucanaGnss() {
    close();
}

bool TucanaGnss::ensureQmiConnectedLocked(std::unique_lock<std::mutex>& lock) {
    if (mSock >= 0 && mLocFound) {
        return true;
    }
    if (mSock < 0) {
        mSock = qrtr_open(0);
        if (mSock < 0) {
            ALOGE("qrtr_open failed: %d", errno);
            return false;
        }
        if (qrtr_new_lookup(mSock, kQrtrSvcLoc, 0, 0) < 0) {
            ALOGE("qrtr_new_lookup(LOC) failed: %d", errno);
            qrtr_close(mSock);
            mSock = -1;
            return false;
        }
        mRxThread = std::thread(&TucanaGnss::rxThreadLoop, this, mSock);
    }

    // Only the RX thread reads the socket: wait up to 2 s for it to see NEW_SERVER(16).
    const int fd = mSock;
    mLocCv.wait_for(lock, std::chrono::seconds(2), [&] { return mLocFound || mSock != fd; });
    if (mSock != fd || !mLocFound) {
        ALOGE("QMI LOC service (16) not found on QRTR");
        return false;
    }
    return true;
}

void TucanaGnss::onLocServerUpLocked(uint32_t node, uint32_t port) {
    mLocNode = node;
    mLocPort = port;
    mLocFound = true;
    mLocCv.notify_all();

    // Register for Position, SV info, NMEA, Time/PSDS requests, and Engine State indications
    uint64_t mask = kEventMaskPositionReport | kEventMaskGnssSvInfo |
                    kEventMaskNmea | kEventMaskInjectTimeReq |
                    kEventMaskInjectPredictedOrbitsReq | kEventMaskEngineState;
    std::vector<uint8_t> tlvs;
    appendTlv(tlvs, 0x01, &mask, sizeof(mask));
    sendQmiReqLocked(kQmiLocRegEventsReq, tlvs.data(), tlvs.size());

    // Set standalone operation mode (4 = eQMI_LOC_OPER_MODE_STANDALONE_V02)
    uint32_t opMode = 4;
    tlvs.clear();
    appendTlv(tlvs, 0x01, &opMode, sizeof(opMode));
    sendQmiReqLocked(kQmiLocSetOperationModeReq, tlvs.data(), tlvs.size());

    // A modem that restarted knows nothing of the session that was running.
    if (mNavigating.load() && sendStartLocked()) {
        ALOGI("GNSS session restarted after a QMI LOC restart");
    }
}

bool TucanaGnss::sendStartLocked() {
    std::vector<uint8_t> tlvs;
    appendTlv(tlvs, 0x01, &mSessionId, sizeof(mSessionId));
    uint32_t recurrence = mSingleShot ? 2 : 1;
    appendTlv(tlvs, 0x10, &recurrence, sizeof(recurrence));
    uint32_t acc = 3;  // HIGH
    appendTlv(tlvs, 0x11, &acc, sizeof(acc));
    uint32_t inter = 1;  // INTERMEDIATE_REPORT_ON
    appendTlv(tlvs, 0x12, &inter, sizeof(inter));
    uint32_t interval = mMinIntervalMs < 100 ? 1000 : mMinIntervalMs;
    appendTlv(tlvs, 0x13, &interval, sizeof(interval));
    return sendQmiReqLocked(kQmiLocStartReq, tlvs.data(), tlvs.size());
}

bool TucanaGnss::sendQmiReqLocked(uint16_t msgId, const uint8_t* tlvs, size_t tlvLen) {
    if (mSock < 0 || !mLocFound) {
        return false;
    }
    std::vector<uint8_t> pkt(sizeof(QmiHdr) + tlvLen);
    QmiHdr hdr{};
    hdr.type = QMI_REQUEST;
    hdr.txn_id = mTxnId++;
    if (mTxnId == 0) mTxnId = 1;
    hdr.msg_id = msgId;
    hdr.msg_len = static_cast<uint16_t>(tlvLen);
    std::memcpy(pkt.data(), &hdr, sizeof(hdr));
    if (tlvLen > 0 && tlvs != nullptr) {
        std::memcpy(pkt.data() + sizeof(hdr), tlvs, tlvLen);
    }
    int ret = qrtr_sendto(mSock, mLocNode, mLocPort, pkt.data(),
                          static_cast<unsigned int>(pkt.size()));
    if (ret < 0) {
        ALOGE("qrtr_sendto(0x%04x) failed: %d", msgId, errno);
        return false;
    }
    return true;
}

void TucanaGnss::rxThreadLoop(int fd) {
    std::vector<uint8_t> buf(16384);
    while (true) {
        {
            // close() takes the socket away and joins this thread before it closes the fd.
            std::lock_guard<std::mutex> g(mLock);
            if (mSock != fd) break;
        }

        struct pollfd pfd = {.fd = fd, .events = POLLIN, .revents = 0};
        int ret = poll(&pfd, 1, 500);
        if (ret < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ret == 0) continue;

        struct sockaddr_qrtr sq {};
        socklen_t sl = sizeof(sq);
        ssize_t n = recvfrom(fd, buf.data(), buf.size(), 0,
                             reinterpret_cast<struct sockaddr*>(&sq), &sl);
        if (n <= 0) continue;

        struct qrtr_packet pkt {};
        if (qrtr_decode(&pkt, buf.data(), static_cast<size_t>(n), &sq) < 0) continue;
        if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == kQrtrSvcLoc) {
            std::lock_guard<std::mutex> g(mLock);
            // Keep the first one if another node offers the service too.
            if (mSock != fd || (mLocFound && pkt.node != mLocNode)) continue;
            ALOGI("Connected to QMI LOC v%u at node=%u port=%u", pkt.version, pkt.node, pkt.port);
            onLocServerUpLocked(pkt.node, pkt.port);
            continue;
        }
        if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == kQrtrSvcLoc) {
            std::lock_guard<std::mutex> g(mLock);
            if (mLocFound && pkt.node == mLocNode && pkt.port == mLocPort) {
                ALOGW("QMI LOC service went away");
                mLocFound = false;
            }
            continue;
        }
        if (pkt.type != QRTR_TYPE_DATA || pkt.data_len < sizeof(QmiHdr)) continue;

        const auto* hdr = reinterpret_cast<const QmiHdr*>(pkt.data);
        const auto* tlvs = reinterpret_cast<const uint8_t*>(pkt.data) + sizeof(QmiHdr);
        size_t tlvLen = pkt.data_len - sizeof(QmiHdr);
        if (tlvLen > hdr->msg_len) tlvLen = hdr->msg_len;

        if (hdr->type == QMI_RESPONSE) {
            // Check standard QMI result TLV (0x02: u16 result, u16 error)
            size_t p = 0;
            while (p + 3 <= tlvLen) {
                uint8_t t = tlvs[p];
                uint16_t l = static_cast<uint16_t>(tlvs[p + 1]) |
                             (static_cast<uint16_t>(tlvs[p + 2]) << 8);
                p += 3;
                if (p + l > tlvLen) break;
                if (t == 0x02 && l == 4) {
                    uint16_t res = 0, err = 0;
                    std::memcpy(&res, tlvs + p, 2);
                    std::memcpy(&err, tlvs + p + 2, 2);
                    if (res != 0) {
                        ALOGW("QMI RESP msg=0x%04x failed: result=%u error=%u",
                              hdr->msg_id, res, err);
                    }
                    break;
                }
                p += l;
            }
            continue;
        }
        if (hdr->type != QMI_INDICATION) continue;

        switch (hdr->msg_id) {
            case kQmiLocEventPosReportInd:
                handlePositionReportInd(tlvs, tlvLen);
                break;
            case kQmiLocEventGnssSvInfoInd:
                handleGnssSvInfoInd(tlvs, tlvLen);
                break;
            case kQmiLocEventNmeaInd:
                handleNmeaInd(tlvs, tlvLen);
                break;
            case kQmiLocEventInjectTimeReqInd:
                handleInjectTimeReqInd();
                break;
            case kQmiLocEventInjectPredictedOrbitsReqInd:
                handleInjectPredictedOrbitsReqInd();
                break;
            case kQmiLocEventEngineStateInd:
                handleEngineStateInd(tlvs, tlvLen);
                break;
            case kQmiLocInjectPredictedOrbitsDataReq:
                handleStatusInd("InjectPSDS", tlvs, tlvLen);
                break;
            case kQmiLocInjectUtcTimeReq:
                handleStatusInd("InjectTime", tlvs, tlvLen);
                break;
            case kQmiLocDeleteAssistDataReq:
                handleStatusInd("DeleteAssistData", tlvs, tlvLen);
                break;
            case kQmiLocSetOperationModeReq:
                handleStatusInd("SetOpMode", tlvs, tlvLen);
                break;
            default:
                break;
        }
    }
}

void TucanaGnss::handlePositionReportInd(const uint8_t* tlvs, size_t len) {
    uint32_t sessionStatus = 0xFFFFFFFF;
    GnssLocation loc{};
    loc.gnssLocationFlags = 0;
    bool hasLat = false, hasLon = false;
    std::set<uint16_t> usedSvs;

    size_t pos = 0;
    while (pos + 3 <= len) {
        uint8_t t = tlvs[pos];
        uint16_t l = static_cast<uint16_t>(tlvs[pos + 1]) |
                     (static_cast<uint16_t>(tlvs[pos + 2]) << 8);
        pos += 3;
        if (pos + l > len) break;
        const uint8_t* v = tlvs + pos;
        pos += l;

        switch (t) {
            case 0x01:
                if (l == 4) std::memcpy(&sessionStatus, v, 4);
                break;
            case 0x10:
                if (l == 8) {
                    std::memcpy(&loc.latitudeDegrees, v, 8);
                    hasLat = true;
                }
                break;
            case 0x11:
                if (l == 8) {
                    std::memcpy(&loc.longitudeDegrees, v, 8);
                    hasLon = true;
                }
                break;
            case 0x12:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.horizontalAccuracyMeters = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_HORIZONTAL_ACCURACY;
                }
                break;
            case 0x18:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.speedMetersPerSec = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_SPEED;
                }
                break;
            case 0x19:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.speedAccuracyMetersPerSecond = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_SPEED_ACCURACY;
                }
                break;
            case 0x1A:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.altitudeMeters = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_ALTITUDE;
                }
                break;
            case 0x1C:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.verticalAccuracyMeters = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_VERTICAL_ACCURACY;
                }
                break;
            case 0x20:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.bearingDegrees = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_BEARING;
                }
                break;
            case 0x21:
                if (l == 4) {
                    float f = 0;
                    std::memcpy(&f, v, 4);
                    loc.bearingAccuracyDegrees = f;
                    loc.gnssLocationFlags |= GnssLocation::HAS_BEARING_ACCURACY;
                }
                break;
            case 0x25:
                if (l == 8) {
                    uint64_t ts = 0;
                    std::memcpy(&ts, v, 8);
                    loc.timestampMillis = static_cast<int64_t>(ts);
                }
                break;
            case 0x2C:
                if (l >= 1) {
                    uint8_t count = v[0];
                    for (uint8_t i = 0; i < count && (1 + (i + 1) * 2 <= l); ++i) {
                        uint16_t sv = 0;
                        std::memcpy(&sv, v + 1 + i * 2, 2);
                        usedSvs.insert(sv);
                    }
                }
                break;
            default:
                break;
        }
    }

    const size_t usedCount = usedSvs.size();
    {
        std::lock_guard<std::mutex> ug(mUsedSvLock);
        mUsedSvIds = std::move(usedSvs);
    }

    static int64_t lastPosLogMs = 0;
    int64_t nowMs = realtimeMs();
    if (nowMs - lastPosLogMs >= 5000) {
        lastPosLogMs = nowMs;
        ALOGI("PosReport: status=%u hasLat=%d hasLon=%d acc=%.1fm usedSvs=%zu",
              sessionStatus, hasLat ? 1 : 0, hasLon ? 1 : 0,
              loc.horizontalAccuracyMeters, usedCount);
    }

    // Only report valid fixes (sessionStatus 0=SUCCESS or 1=IN_PROGRESS with lat/lon)
    if ((sessionStatus != 0 && sessionStatus != 1) || !hasLat || !hasLon) {
        return;
    }

    loc.gnssLocationFlags |= GnssLocation::HAS_LAT_LONG;
    if (loc.timestampMillis == 0) {
        loc.timestampMillis = realtimeMs();
    }
    loc.elapsedRealtime.flags =
            ElapsedRealtime::HAS_TIMESTAMP_NS | ElapsedRealtime::HAS_TIME_UNCERTAINTY_NS;
    loc.elapsedRealtime.timestampNs = boottimeNs();
    loc.elapsedRealtime.timeUncertaintyNs = 1000000.0;  // 1 ms

    std::shared_ptr<IGnssCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        cb = mCallback;
    }
    if (cb != nullptr) {
        cb->gnssLocationCb(loc);
    }
}

void TucanaGnss::handleGnssSvInfoInd(const uint8_t* tlvs, size_t len) {
    if (!mSvStatusEnabled.load()) return;

    std::vector<IGnssCallback::GnssSvInfo> svList;
    std::set<uint16_t> usedCopy;
    {
        std::lock_guard<std::mutex> ug(mUsedSvLock);
        usedCopy = mUsedSvIds;
    }

    auto signalMaskToFreqHz = [](uint64_t sigMask) -> int64_t {
        if (sigMask & 0x00000001ULL) return 1575420000LL;  // GPS L1 C/A
        if (sigMask & 0x00000002ULL) return 1575420000LL;  // GPS L1C
        if (sigMask & 0x00000004ULL) return 1227600000LL;  // GPS L2C
        if (sigMask & 0x00000008ULL) return 1176450000LL;  // GPS L5
        if (sigMask & 0x00000010ULL) return 1602000000LL;  // GLONASS G1
        if (sigMask & 0x00000020ULL) return 1246000000LL;  // GLONASS G2
        if (sigMask & 0x00000040ULL) return 1575420000LL;  // Galileo E1
        if (sigMask & 0x00000080ULL) return 1176450000LL;  // Galileo E5a
        if (sigMask & 0x00000100ULL) return 1207140000LL;  // Galileo E5b
        if (sigMask & 0x00000200ULL) return 1561098000LL;  // BeiDou B1I
        if (sigMask & 0x00000400ULL) return 1575420000LL;  // BeiDou B1C
        if (sigMask & 0x00000800ULL) return 1207140000LL;  // BeiDou B2I
        if (sigMask & 0x00001000ULL) return 1176450000LL;  // BeiDou B2a
        if (sigMask & 0x00002000ULL) return 1575420000LL;  // QZSS L1 C/A
        if (sigMask & 0x00010000ULL) return 1176450000LL;  // QZSS L5
        if (sigMask & 0x00020000ULL) return 1575420000LL;  // SBAS L1
        if (sigMask & 0x00040000ULL) return 1176450000LL;  // NavIC L5
        return 0;
    };

    auto parseEntry = [&](const QmiLocSvInfoWire& w) {
        IGnssCallback::GnssSvInfo info{};
        int32_t svid = 0;
        info.constellation = mapConstellation(w.system, w.gnssSvId, &svid);
        info.svid = svid;
        // QMI LOC v02 qmiLocSvInfoValidMaskT_v02:
        //   0x01=SYSTEM, 0x02=SVID, 0x04=HEALTH, 0x08=PROCESS_STATUS,
        //   0x10=SVINFO_MASK, 0x20=ELEVATION, 0x40=AZIMUTH, 0x80=SNR
        info.cN0Dbhz = (w.validMask & 0x80) ? w.snr : 0.0f;
        info.basebandCN0DbHz = info.cN0Dbhz;
        info.elevationDegrees = (w.validMask & 0x20) ? w.elevation : 0.0f;
        info.azimuthDegrees = (w.validMask & 0x40) ? w.azimuth : 0.0f;
        info.carrierFrequencyHz = 0;
        int32_t flags = static_cast<int32_t>(IGnssCallback::GnssSvFlags::NONE);
        if (w.validMask & 0x10) {
            if (w.svInfoMask & 0x01)
                flags |= static_cast<int32_t>(IGnssCallback::GnssSvFlags::HAS_EPHEMERIS_DATA);
            if (w.svInfoMask & 0x02)
                flags |= static_cast<int32_t>(IGnssCallback::GnssSvFlags::HAS_ALMANAC_DATA);
        }
        if (usedCopy.count(w.gnssSvId) > 0) {
            flags |= static_cast<int32_t>(IGnssCallback::GnssSvFlags::USED_IN_FIX);
        }
        info.svFlag = flags;
        svList.push_back(info);
    };

    std::vector<uint64_t> signalTypes;
    size_t pos = 0;
    while (pos + 3 <= len) {
        uint8_t t = tlvs[pos];
        uint16_t l = static_cast<uint16_t>(tlvs[pos + 1]) |
                     (static_cast<uint16_t>(tlvs[pos + 2]) << 8);
        pos += 3;
        if (pos + l > len) break;
        const uint8_t* v = tlvs + pos;
        pos += l;

        if (t == 0x10 && l >= 1) {
            // svList: u8 count + count * 28B
            uint8_t count = v[0];
            for (uint8_t i = 0; i < count && (1 + (i + 1) * sizeof(QmiLocSvInfoWire) <= l); ++i) {
                QmiLocSvInfoWire w{};
                std::memcpy(&w, v + 1 + i * sizeof(QmiLocSvInfoWire), sizeof(w));
                parseEntry(w);
            }
        } else if (t == 0x11 && l >= 1 && svList.empty()) {
            // expandedSvList: u8 count + count * 29B (28B svInfo + 1B gloFrequency)
            uint8_t count = v[0];
            constexpr size_t kStride = sizeof(QmiLocSvInfoWire) + 1;
            for (uint8_t i = 0; i < count && (1 + (i + 1) * kStride <= l); ++i) {
                QmiLocSvInfoWire w{};
                std::memcpy(&w, v + 1 + i * kStride, sizeof(w));
                parseEntry(w);
            }
        } else if (t == 0x12 && l >= 1) {
            // gnssSignalTypeList: u8 count + count * u64
            uint8_t count = v[0];
            for (uint8_t i = 0; i < count && (1 + (i + 1) * sizeof(uint64_t) <= l); ++i) {
                uint64_t mask = 0;
                std::memcpy(&mask, v + 1 + i * sizeof(uint64_t), sizeof(mask));
                signalTypes.push_back(mask);
            }
        }
    }

    for (size_t i = 0; i < svList.size() && i < signalTypes.size(); ++i) {
        int64_t freq = signalMaskToFreqHz(signalTypes[i]);
        if (freq > 0) {
            svList[i].carrierFrequencyHz = freq;
            svList[i].svFlag |= static_cast<int32_t>(
                    IGnssCallback::GnssSvFlags::HAS_CARRIER_FREQUENCY);
        }
    }

    static int64_t lastLogMs = 0;
    int64_t nowMs = realtimeMs();
    if (!svList.empty() && (nowMs - lastLogMs >= 10000)) {
        lastLogMs = nowMs;
        int withSnr = 0;
        float maxSnr = 0.0f;
        for (const auto& s : svList) {
            if (s.cN0Dbhz > 0.0f) {
                ++withSnr;
                if (s.cN0Dbhz > maxSnr) maxSnr = s.cN0Dbhz;
            }
        }
        ALOGI("SV report: %zu visible, %d with CN0>0 (max=%.1f dB-Hz)",
              svList.size(), withSnr, maxSnr);
    }

    std::shared_ptr<IGnssCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        cb = mCallback;
    }
    if (cb != nullptr) {
        cb->gnssSvStatusCb(svList);
    }
}

void TucanaGnss::handleNmeaInd(const uint8_t* tlvs, size_t len) {
    if (!mNmeaEnabled.load()) return;

    std::string nmea;
    size_t pos = 0;
    while (pos + 3 <= len) {
        uint8_t t = tlvs[pos];
        uint16_t l = static_cast<uint16_t>(tlvs[pos + 1]) |
                     (static_cast<uint16_t>(tlvs[pos + 2]) << 8);
        pos += 3;
        if (pos + l > len) break;
        if (t == 0x01 && l > 0) {
            nmea.assign(reinterpret_cast<const char*>(tlvs + pos), l);
            while (!nmea.empty() && nmea.back() == '\0') nmea.pop_back();
            break;
        }
        pos += l;
    }
    if (nmea.empty()) return;

    std::shared_ptr<IGnssCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        cb = mCallback;
    }
    if (cb != nullptr) {
        cb->gnssNmeaCb(realtimeMs(), nmea);
    }
}

void TucanaGnss::handleEngineStateInd(const uint8_t* tlvs, size_t len) {
    uint32_t state = 0;
    size_t pos = 0;
    while (pos + 3 <= len) {
        uint8_t t = tlvs[pos];
        uint16_t l = static_cast<uint16_t>(tlvs[pos + 1]) |
                     (static_cast<uint16_t>(tlvs[pos + 2]) << 8);
        pos += 3;
        if (pos + l > len) break;
        if (t == 0x01 && l == 4) {
            std::memcpy(&state, tlvs + pos, 4);
            break;
        }
        pos += l;
    }

    std::shared_ptr<IGnssCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        cb = mCallback;
    }
    if (cb != nullptr) {
        if (state == 1) {
            cb->gnssStatusCb(IGnssCallback::GnssStatusValue::ENGINE_ON);
        } else if (state == 2) {
            cb->gnssStatusCb(IGnssCallback::GnssStatusValue::ENGINE_OFF);
        }
    }
}

void TucanaGnss::handleInjectTimeReqInd() {
    std::shared_ptr<IGnssCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        cb = mCallback;
    }
    if (cb != nullptr) {
        ALOGI("Modem requested UTC time injection");
        cb->gnssRequestTimeCb();
    }
}

void TucanaGnss::handleStatusInd(const char* name, const uint8_t* tlvs, size_t len) {
    uint32_t status = 0xFFFFFFFF;
    uint16_t partNum = 0;
    bool hasPart = false;
    size_t pos = 0;
    while (pos + 3 <= len) {
        uint8_t t = tlvs[pos];
        uint16_t l = static_cast<uint16_t>(tlvs[pos + 1]) |
                     (static_cast<uint16_t>(tlvs[pos + 2]) << 8);
        pos += 3;
        if (pos + l > len) break;
        if (t == 0x01 && l == 4) {
            std::memcpy(&status, tlvs + pos, 4);
        } else if (t == 0x10 && l == 2) {
            std::memcpy(&partNum, tlvs + pos, 2);
            hasPart = true;
        }
        pos += l;
    }
    if (status != 0) {
        if (hasPart) {
            ALOGW("%s IND status=%u part=%u", name, status, partNum);
        } else {
            ALOGW("%s IND status=%u", name, status);
        }
    } else if (!hasPart) {
        ALOGI("%s IND status=0 (OK)", name);
    }
}

void TucanaGnss::handleInjectPredictedOrbitsReqInd() {
    std::shared_ptr<IGnssPsdsCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        cb = mPsdsCallback;
    }
    if (cb != nullptr) {
        ALOGI("Modem requested PSDS/XTRA predicted orbits download");
        cb->downloadRequestCb(PsdsType::LONG_TERM);
    }
}

void TucanaGnss::setPsdsCallback(const std::shared_ptr<IGnssPsdsCallback>& cb) {
    std::lock_guard<std::mutex> g(mLock);
    mPsdsCallback = cb;
}

bool TucanaGnss::injectPredictedOrbitsData(const std::vector<uint8_t>& data) {
    if (data.empty()) return false;
    std::unique_lock<std::mutex> g(mLock);
    if (!ensureQmiConnectedLocked(g)) return false;

    const uint32_t totalSize = static_cast<uint32_t>(data.size());
    const uint16_t totalParts = static_cast<uint16_t>(
            (data.size() + kMaxPredictedOrbitsPartLen - 1) / kMaxPredictedOrbitsPartLen);
    const uint32_t formatType = 0;  // eQMI_LOC_PREDICTED_ORBITS_XTRA_V02

    for (uint16_t part = 1; part <= totalParts; ++part) {
        size_t offset = static_cast<size_t>(part - 1) * kMaxPredictedOrbitsPartLen;
        uint16_t partLen = static_cast<uint16_t>(
                std::min(kMaxPredictedOrbitsPartLen, data.size() - offset));

        std::vector<uint8_t> tlvs;
        tlvs.reserve(32 + partLen);
        appendTlv(tlvs, 0x01, &totalSize, sizeof(totalSize));
        appendTlv(tlvs, 0x02, &totalParts, sizeof(totalParts));
        appendTlv(tlvs, 0x03, &part, sizeof(part));

        // TLV 0x04: QMI_IDL_FLAGS_SZ_IS_16 -> u16 length prefix + partLen bytes
        uint16_t tlv04Len = static_cast<uint16_t>(2 + partLen);
        tlvs.push_back(0x04);
        tlvs.push_back(static_cast<uint8_t>(tlv04Len & 0xFF));
        tlvs.push_back(static_cast<uint8_t>((tlv04Len >> 8) & 0xFF));
        tlvs.push_back(static_cast<uint8_t>(partLen & 0xFF));
        tlvs.push_back(static_cast<uint8_t>((partLen >> 8) & 0xFF));
        tlvs.insert(tlvs.end(), data.begin() + offset, data.begin() + offset + partLen);

        appendTlv(tlvs, 0x10, &formatType, sizeof(formatType));

        if (!sendQmiReqLocked(kQmiLocInjectPredictedOrbitsDataReq, tlvs.data(), tlvs.size())) {
            ALOGE("Failed to send PSDS/XTRA part %u/%u", part, totalParts);
            return false;
        }
        // Small pacing gap so modem QRTR RX queue does not drop chunks
        usleep(3000);
    }
    ALOGI("Injected %u bytes of PSDS/XTRA data (%u parts) to modem", totalSize, totalParts);
    return true;
}

class TucanaGnssPsds : public BnGnssPsds {
  public:
    explicit TucanaGnssPsds(TucanaGnss* parent) : mParent(parent) {}

    ndk::ScopedAStatus injectPsdsData(PsdsType /*psdsType*/,
                                      const std::vector<uint8_t>& psdsData) override {
        if (!mParent->injectPredictedOrbitsData(psdsData)) {
            return ndk::ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_GENERIC);
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus setCallback(const std::shared_ptr<IGnssPsdsCallback>& callback) override {
        mParent->setPsdsCallback(callback);
        ALOGI("GNSS PSDS callback registered");
        return ndk::ScopedAStatus::ok();
    }

  private:
    TucanaGnss* mParent;
};

ndk::ScopedAStatus TucanaGnss::setCallback(const std::shared_ptr<IGnssCallback>& callback) {
    if (callback == nullptr) {
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }
    {
        std::unique_lock<std::mutex> g(mLock);
        mCallback = callback;
        ensureQmiConnectedLocked(g);
    }

    int32_t caps = IGnssCallback::CAPABILITY_SCHEDULING |
                   IGnssCallback::CAPABILITY_SINGLE_SHOT |
                   IGnssCallback::CAPABILITY_ON_DEMAND_TIME;
    callback->gnssSetCapabilitiesCb(caps);

    IGnssCallback::GnssSystemInfo sysInfo{};
    sysInfo.yearOfHw = 2019;
    sysInfo.name = "OpenUI QMI LOC v2 (sm6150)";
    callback->gnssSetSystemInfoCb(sysInfo);

    ALOGI("GNSS callback registered");
    callback->gnssRequestTimeCb();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::start() {
    std::shared_ptr<IGnssCallback> cb;
    {
        std::unique_lock<std::mutex> g(mLock);
        if (!ensureQmiConnectedLocked(g) || !sendStartLocked()) {
            return ndk::ScopedAStatus::fromServiceSpecificError(ERROR_GENERIC);
        }
        mNavigating.store(true);
        cb = mCallback;
    }
    ALOGI("GNSS session started (sessionId=%u interval=%ums)", mSessionId, mMinIntervalMs);
    if (cb != nullptr) {
        cb->gnssStatusCb(IGnssCallback::GnssStatusValue::SESSION_BEGIN);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::stop() {
    std::shared_ptr<IGnssCallback> cb;
    {
        std::lock_guard<std::mutex> g(mLock);
        if (mNavigating.exchange(false) && mSock >= 0 && mLocFound) {
            std::vector<uint8_t> tlvs;
            appendTlv(tlvs, 0x01, &mSessionId, sizeof(mSessionId));
            sendQmiReqLocked(kQmiLocStopReq, tlvs.data(), tlvs.size());
        }
        cb = mCallback;
    }
    ALOGI("GNSS session stopped");
    if (cb != nullptr) {
        cb->gnssStatusCb(IGnssCallback::GnssStatusValue::SESSION_END);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::close() {
    stop();
    std::thread rx;
    int fd;
    {
        std::lock_guard<std::mutex> g(mLock);
        fd = mSock;
        mSock = -1;
        mLocFound = false;
        mCallback.reset();
        rx = std::move(mRxThread);
    }
    mLocCv.notify_all();
    if (fd >= 0) shutdown(fd, SHUT_RDWR);
    if (rx.joinable()) {
        rx.join();
    }
    if (fd >= 0) qrtr_close(fd);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::injectTime(int64_t timeMs, int64_t timeReferenceMs,
                                          int uncertaintyMs) {
    std::unique_lock<std::mutex> g(mLock);
    if (!ensureQmiConnectedLocked(g)) return ndk::ScopedAStatus::ok();
    // timeMs was true at timeReferenceMs (elapsedRealtime), which may be hours ago.
    uint64_t utc = static_cast<uint64_t>(timeMs + boottimeNs() / 1000000LL - timeReferenceMs);
    uint32_t unc = uncertaintyMs > 0 ? static_cast<uint32_t>(uncertaintyMs) : 1000;
    std::vector<uint8_t> tlvs;
    appendTlv(tlvs, 0x01, &utc, sizeof(utc));
    appendTlv(tlvs, 0x02, &unc, sizeof(unc));
    sendQmiReqLocked(kQmiLocInjectUtcTimeReq, tlvs.data(), tlvs.size());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::injectLocation(const GnssLocation& location) {
    if (!(location.gnssLocationFlags & GnssLocation::HAS_LAT_LONG)) {
        return ndk::ScopedAStatus::ok();
    }
    std::unique_lock<std::mutex> g(mLock);
    if (!ensureQmiConnectedLocked(g)) return ndk::ScopedAStatus::ok();
    std::vector<uint8_t> tlvs;
    double lat = location.latitudeDegrees;
    double lon = location.longitudeDegrees;
    appendTlv(tlvs, 0x10, &lat, sizeof(lat));
    appendTlv(tlvs, 0x11, &lon, sizeof(lon));
    if (location.gnssLocationFlags & GnssLocation::HAS_HORIZONTAL_ACCURACY) {
        float acc = static_cast<float>(location.horizontalAccuracyMeters);
        appendTlv(tlvs, 0x12, &acc, sizeof(acc));
    }
    sendQmiReqLocked(kQmiLocInjectPositionReq, tlvs.data(), tlvs.size());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::injectBestLocation(const GnssLocation& location) {
    return injectLocation(location);
}

ndk::ScopedAStatus TucanaGnss::deleteAidingData(GnssAidingData aidingDataFlags) {
    std::unique_lock<std::mutex> g(mLock);
    if (!ensureQmiConnectedLocked(g)) return ndk::ScopedAStatus::ok();
    uint8_t deleteAll = (aidingDataFlags == GnssAidingData::ALL) ? 1 : 0;
    std::vector<uint8_t> tlvs;
    appendTlv(tlvs, 0x01, &deleteAll, sizeof(deleteAll));
    if (!deleteAll) {
        // Without the optional fields the modem has nothing to delete.
        const auto wants = [flags = static_cast<uint32_t>(aidingDataFlags)](GnssAidingData bit) {
            return (flags & static_cast<uint32_t>(bit)) != 0;
        };
        const uint8_t svInfo = (wants(GnssAidingData::EPHEMERIS) ? 0x01 : 0) |
                               (wants(GnssAidingData::ALMANAC) ? 0x02 : 0);
        if (svInfo != 0) {
            // deleteSvInfoList: u8 count + count * {u16 svId, u32 system, u8 mask}, all GPS SVs
            const uint32_t gps = 1;
            std::vector<uint8_t> list{32};
            for (uint16_t sv = 1; sv <= 32; ++sv) {
                const auto* id = reinterpret_cast<const uint8_t*>(&sv);
                const auto* sys = reinterpret_cast<const uint8_t*>(&gps);
                list.insert(list.end(), id, id + sizeof(sv));
                list.insert(list.end(), sys, sys + sizeof(gps));
                list.push_back(svInfo);
            }
            appendTlv(tlvs, 0x10, list.data(), static_cast<uint16_t>(list.size()));
        }
        uint64_t gnssData = 0;
        if (wants(GnssAidingData::SVDIR)) gnssData |= 0x00000001ULL;
        if (wants(GnssAidingData::SVSTEER)) gnssData |= 0x00000002ULL;
        if (wants(GnssAidingData::POSITION)) gnssData |= 0x00000400ULL;
        if (wants(GnssAidingData::TIME)) gnssData |= 0x00000800ULL;
        if (wants(GnssAidingData::IONO)) gnssData |= 0x00001000ULL;
        if (wants(GnssAidingData::UTC)) gnssData |= 0x00002000ULL;
        if (wants(GnssAidingData::HEALTH)) gnssData |= 0x00004000ULL;
        if (wants(GnssAidingData::SADATA)) gnssData |= 0x00008000ULL;
        if (wants(GnssAidingData::RTI)) gnssData |= 0x00010000ULL;
        if (gnssData != 0) appendTlv(tlvs, 0x11, &gnssData, sizeof(gnssData));
        if (wants(GnssAidingData::CELLDB_INFO)) {
            const uint32_t cellDb = 0x000003FF;
            appendTlv(tlvs, 0x12, &cellDb, sizeof(cellDb));
        }
    }
    sendQmiReqLocked(kQmiLocDeleteAssistDataReq, tlvs.data(), tlvs.size());
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::setPositionMode(const PositionModeOptions& options) {
    std::lock_guard<std::mutex> g(mLock);
    const uint32_t interval =
            options.minIntervalMs > 0 ? static_cast<uint32_t>(options.minIntervalMs) : 1000;
    const bool singleShot = options.recurrence == GnssPositionRecurrence::RECURRENCE_SINGLE;
    const bool changed = interval != mMinIntervalMs || singleShot != mSingleShot;
    mMinIntervalMs = interval;
    mSingleShot = singleShot;
    // With CAPABILITY_SCHEDULING the framework changes a running session only through this call.
    // A second Start with the same session id replaces its options, no Stop needed.
    if (changed && mNavigating.load() && sendStartLocked()) {
        ALOGI("GNSS session updated (sessionId=%u interval=%ums)", mSessionId, mMinIntervalMs);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::startSvStatus() {
    mSvStatusEnabled.store(true);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::stopSvStatus() {
    mSvStatusEnabled.store(false);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::startNmea() {
    mNmeaEnabled.store(true);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::stopNmea() {
    mNmeaEnabled.store(false);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus TucanaGnss::getExtensionPsds(std::shared_ptr<IGnssPsds>* out) {
    std::lock_guard<std::mutex> g(mLock);
    if (mPsds == nullptr) {
        mPsds = ndk::SharedRefBase::make<TucanaGnssPsds>(this);
    }
    *out = mPsds;
    return ndk::ScopedAStatus::ok();
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssConfiguration(
        std::shared_ptr<IGnssConfiguration>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssPowerIndication(
        std::shared_ptr<IGnssPowerIndication>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssMeasurement(
        std::shared_ptr<IGnssMeasurementInterface>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssBatching(std::shared_ptr<IGnssBatching>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssGeofence(std::shared_ptr<IGnssGeofence>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssNavigationMessage(
        std::shared_ptr<IGnssNavigationMessageInterface>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionAGnss(std::shared_ptr<IAGnss>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionAGnssRil(std::shared_ptr<IAGnssRil>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssDebug(std::shared_ptr<IGnssDebug>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssVisibilityControl(
        std::shared_ptr<visibility_control::IGnssVisibilityControl>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssAntennaInfo(
        std::shared_ptr<IGnssAntennaInfo>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionMeasurementCorrections(
        std::shared_ptr<measurement_corrections::IMeasurementCorrectionsInterface>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}
ndk::ScopedAStatus TucanaGnss::getExtensionGnssAssistanceInterface(
        std::shared_ptr<gnss_assistance::IGnssAssistanceInterface>* out) {
    *out = nullptr;
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace aidl::android::hardware::gnss
