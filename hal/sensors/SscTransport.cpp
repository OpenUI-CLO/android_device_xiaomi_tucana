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

#include "SscTransport.h"
#include "PbWire.h"

#include <errno.h>
#include <linux/qrtr.h>
#include <log/log.h>
#include <poll.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <mutex>

namespace openui::sensors {

namespace {

#ifndef AF_QIPCRTR
#define AF_QIPCRTR 42
#endif

constexpr uint32_t kQrtrPortCtrl = 0xfffffffeu;
constexpr uint32_t kQrtrTypeNewServer = 4;
constexpr uint32_t kQrtrTypeDelServer = 5;
constexpr uint32_t kQrtrTypeNewLookup = 10;

constexpr uint32_t kSscQmiServiceId = 400;
constexpr uint16_t kQmiMsgClientReq = 0x0020;
constexpr uint16_t kQmiMsgReportInd = 0x0021;
constexpr uint16_t kQmiMsgJumboReportInd = 0x0022;

struct QrtrCtrlPkt {
    uint32_t cmd;
    uint32_t service;
    uint32_t instance;
    uint32_t node;
    uint32_t port;
} __attribute__((packed));

uint64_t readCntvct() {
    uint64_t v = 0;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, cntvct_el0" : "=r"(v));
#endif
    return v;
}

uint64_t readCntfrq() {
    uint64_t v = 19200000ULL;
#if defined(__aarch64__)
    __asm__ volatile("mrs %0, cntfrq_el0" : "=r"(v));
    if (v == 0) v = 19200000ULL;
#endif
    return v;
}

struct ClockSync {
    std::mutex mu;
    int64_t lastSyncBtNs = 0;
    int64_t refBtNs = 0;
    uint64_t refTicks = 0;
    uint64_t freq = 19200000ULL;
    bool initialized = false;
};

ClockSync& getClockSync() {
    static ClockSync cs;
    return cs;
}

void parseAttrValueData(const uint8_t* bytes, size_t len, int32_t attrId, SscAttributes* out) {
    PbReader vr(bytes, len);
    PbReader::Field vf;
    while (vr.next(&vf)) {
        if (vf.num != 1 || vf.wire != 2) continue;  // sns_std_attr_value.values (repeated data)
        PbReader dr(vf.bytes, vf.blen);
        PbReader::Field df;
        while (dr.next(&df)) {
            if (df.num == 1 && df.wire == 2) {  // subtype (e.g., [min, max] range pair)
                PbReader sr(df.bytes, df.blen);
                PbReader::Field sf;
                std::vector<float> pairVals;
                while (sr.next(&sf)) {
                    if (sf.num != 1 || sf.wire != 2) continue;
                    PbReader sdr(sf.bytes, sf.blen);
                    PbReader::Field sdf;
                    while (sdr.next(&sdf)) {
                        if (sdf.num == 3 && sdf.wire == 5) {
                            pairVals.push_back(sdf.asFloat());
                        }
                    }
                }
                if (pairVals.size() >= 2) {
                    if (attrId == 11) {
                        out->ranges.emplace_back(pairVals[0], pairVals[1]);
                    } else if (attrId == 24) {
                        out->selectedRangeMin = pairVals[0];
                        out->selectedRangeMax = pairVals[1];
                        out->hasSelectedRange = true;
                    }
                }
            } else if (df.num == 2 && df.wire == 2) {  // str
                std::string s = df.asString();
                while (!s.empty() && s.back() == '\0') s.pop_back();
                if (attrId == 0) out->name = s;
                else if (attrId == 1) out->vendor = s;
                else if (attrId == 2) out->type = s;
            } else if (df.num == 3 && df.wire == 5) {  // flt
                float f = df.asFloat();
                if (attrId == 6) {
                    out->rates.push_back(f);
                } else if (attrId == 7) {
                    out->resolutions.push_back(f);
                } else if (attrId == 23) {
                    out->selectedResolution = f;
                    out->hasSelectedResolution = true;
                }
            } else if (df.num == 4 && (df.wire == 1 || df.wire == 0)) {  // sint (sfixed64)
                int64_t sv = df.asSint64();
                if (attrId == 4) out->version = static_cast<int32_t>(sv);
                else if (attrId == 8) out->fifoSize = static_cast<int32_t>(sv);
                else if (attrId == 9) out->activeCurrentUa = std::max<int32_t>(out->activeCurrentUa, static_cast<int32_t>(sv));
                else if (attrId == 16) out->streamType = static_cast<int32_t>(sv);
            } else if (df.num == 5 && df.wire == 0) {  // boolean
                if (attrId == 3) out->available = (df.uval != 0);
            }
        }
    }
}

void parseAttrEvent(const uint8_t* data, size_t len, SscAttributes* out) {
    PbReader r(data, len);
    PbReader::Field f;
    while (r.next(&f)) {
        if (f.num != 1 || f.wire != 2) continue;  // sns_std_attr
        PbReader ar(f.bytes, f.blen);
        PbReader::Field af;
        int32_t attrId = -1;
        const uint8_t* valBytes = nullptr;
        size_t valLen = 0;
        while (ar.next(&af)) {
            if (af.num == 1 && af.wire == 0) attrId = static_cast<int32_t>(af.uval);
            else if (af.num == 2 && af.wire == 2) {
                valBytes = af.bytes;
                valLen = af.blen;
            }
        }
        if (attrId >= 0 && valBytes != nullptr) {
            parseAttrValueData(valBytes, valLen, attrId, out);
        }
    }
    if (!out->rates.empty()) {
        auto [mn, mx] = std::minmax_element(out->rates.begin(), out->rates.end());
        out->minRateHz = *mn;
        out->maxRateHz = *mx;
    }
}

}  // namespace

std::atomic<uint16_t> SscTransport::sNextTxnId{1};

int64_t SscTransport::boottimeNs() {
    struct timespec ts {};
    clock_gettime(CLOCK_BOOTTIME, &ts);
    return static_cast<int64_t>(ts.tv_sec) * 1000000000LL + ts.tv_nsec;
}

int64_t SscTransport::ticksToBoottimeNs(uint64_t ticks) {
    auto& cs = getClockSync();
    int64_t nowBt = boottimeNs();

    int64_t refBt;
    uint64_t refTicks;
    uint64_t freq;
    {
        std::lock_guard<std::mutex> lock(cs.mu);
        if (!cs.initialized || (nowBt - cs.lastSyncBtNs) > 10000000000LL) {
            int64_t bt0 = boottimeNs();
            uint64_t t = readCntvct();
            int64_t bt1 = boottimeNs();
            cs.refBtNs = bt0 + (bt1 - bt0) / 2;
            cs.refTicks = t;
            cs.freq = readCntfrq();
            cs.lastSyncBtNs = bt1;
            cs.initialized = true;
        }
        refBt = cs.refBtNs;
        refTicks = cs.refTicks;
        freq = cs.freq;
    }

    int64_t dtTicks = static_cast<int64_t>(ticks - refTicks);
    int64_t dtNs = static_cast<int64_t>((static_cast<__int128>(dtTicks) * 1000000000LL) /
                                        static_cast<__int128>(freq));
    int64_t res = refBt + dtNs;
    if (res > nowBt + 5000000LL) {
        // Clamp slight clock skew if ADSP tick appears marginally ahead of local read.
        res = nowBt;
    }
    return res;
}

int SscTransport::openQrtrSocket() {
    int sock = socket(AF_QIPCRTR, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (sock < 0) {
        ALOGE("socket(AF_QIPCRTR) failed: %s", strerror(errno));
    }
    return sock;
}

bool SscTransport::sendLookup(int sock, uint32_t service, uint32_t instance) {
    struct sockaddr_qrtr me {};
    socklen_t sl = sizeof(me);
    uint32_t localNode = 1;
    if (getsockname(sock, reinterpret_cast<struct sockaddr*>(&me), &sl) == 0) {
        localNode = me.sq_node;
    }

    struct sockaddr_qrtr ctrl {};
    ctrl.sq_family = AF_QIPCRTR;
    ctrl.sq_node = localNode;
    ctrl.sq_port = kQrtrPortCtrl;

    QrtrCtrlPkt pkt{};
    pkt.cmd = kQrtrTypeNewLookup;
    pkt.service = service;
    pkt.instance = instance;

    if (sendto(sock, &pkt, sizeof(pkt), 0, reinterpret_cast<struct sockaddr*>(&ctrl),
               sizeof(ctrl)) < 0) {
        ALOGW("QRTR NEW_LOOKUP failed: %s", strerror(errno));
        return false;
    }
    return true;
}

bool SscTransport::lookupEndpoint(SscEndpoint* out, int timeoutMs) {
    int sock = openQrtrSocket();
    if (sock < 0) return false;

    if (!sendLookup(sock, kSscQmiServiceId, 0)) {
        close(sock);
        return false;
    }

    bool found = false;
    int64_t deadline = boottimeNs() + static_cast<int64_t>(timeoutMs) * 1000000LL;
    while (true) {
        int64_t remMs = (deadline - boottimeNs()) / 1000000LL;
        if (remMs <= 0) break;

        struct pollfd pfd {};
        pfd.fd = sock;
        pfd.events = POLLIN;
        int pr = poll(&pfd, 1, static_cast<int>(remMs));
        if (pr <= 0) break;

        QrtrCtrlPkt resp{};
        struct sockaddr_qrtr from {};
        socklen_t fl = sizeof(from);
        ssize_t n = recvfrom(sock, &resp, sizeof(resp), 0,
                             reinterpret_cast<struct sockaddr*>(&from), &fl);
        if (n < static_cast<ssize_t>(sizeof(resp)) || from.sq_port != kQrtrPortCtrl) continue;
        if (resp.cmd == kQrtrTypeNewServer) {
            if (resp.service == 0 && resp.node == 0 && resp.port == 0) {
                if (found) break;
                continue;  // Keep waiting for server announcement until timeout.
            }
            if (resp.service == kSscQmiServiceId) {
                out->node = resp.node;
                out->port = resp.port;
                found = true;
                break;
            }
        }
    }

    close(sock);
    return found;
}

bool SscTransport::sendClientRequest(int sock, const SscEndpoint& ep, const Suid& suid,
                                     uint32_t msgId, const uint8_t* innerPayload, size_t innerLen,
                                     bool wakeup, uint32_t batchPeriodUs, uint32_t flushPeriodUs) {
    PbWriter suidW;
    suidW.putFixed64(1, suid.lo);
    suidW.putFixed64(2, suid.hi);

    PbWriter suspW;
    suspW.putUint32(1, 1);                 // SNS_STD_CLIENT_PROCESSOR_APSS
    suspW.putUint32(2, wakeup ? 0 : 1);    // 0=WAKEUP, 1=NO_WAKEUP

    PbWriter reqW;
    if (batchPeriodUs > 0 || flushPeriodUs > 0) {
        PbWriter batchW;
        batchW.putUint32(1, batchPeriodUs);
        if (flushPeriodUs > 0) {
            batchW.putUint32(2, flushPeriodUs);
        }
        reqW.putSubmsg(1, batchW);
    }
    if (innerPayload != nullptr && innerLen > 0) {
        reqW.putBytes(2, innerPayload, innerLen);
    }

    PbWriter clientReq;
    clientReq.putSubmsg(1, suidW);
    clientReq.putFixed32(2, msgId);
    clientReq.putSubmsg(3, suspW);
    clientReq.putSubmsg(4, reqW);

    if (clientReq.size() > 60000) {
        ALOGE("SSC request too large (%zu bytes)", clientReq.size());
        return false;
    }

    std::vector<uint8_t> qmi;
    qmi.reserve(7 + 5 + clientReq.size() + 4);
    qmi.resize(7, 0);

    // TLV 0x01: payload (QMI var-len array with uint16 length prefix)
    uint16_t pbLen = static_cast<uint16_t>(clientReq.size());
    uint16_t tlv1Len = static_cast<uint16_t>(2 + pbLen);
    qmi.push_back(0x01);
    qmi.push_back(static_cast<uint8_t>(tlv1Len & 0xff));
    qmi.push_back(static_cast<uint8_t>(tlv1Len >> 8));
    qmi.push_back(static_cast<uint8_t>(pbLen & 0xff));
    qmi.push_back(static_cast<uint8_t>(pbLen >> 8));
    qmi.insert(qmi.end(), clientReq.data(), clientReq.data() + pbLen);

    // TLV 0x10: use_jumbo_report = 1
    qmi.push_back(0x10);
    qmi.push_back(0x01);
    qmi.push_back(0x00);
    qmi.push_back(0x01);

    uint16_t msgLen = static_cast<uint16_t>(qmi.size() - 7);
    uint16_t txn = sNextTxnId.fetch_add(1);
    qmi[0] = 0x00;  // QMI_REQUEST
    qmi[1] = static_cast<uint8_t>(txn & 0xff);
    qmi[2] = static_cast<uint8_t>(txn >> 8);
    qmi[3] = static_cast<uint8_t>(kQmiMsgClientReq & 0xff);
    qmi[4] = static_cast<uint8_t>(kQmiMsgClientReq >> 8);
    qmi[5] = static_cast<uint8_t>(msgLen & 0xff);
    qmi[6] = static_cast<uint8_t>(msgLen >> 8);

    struct sockaddr_qrtr dst {};
    dst.sq_family = AF_QIPCRTR;
    dst.sq_node = ep.node;
    dst.sq_port = ep.port;

    ssize_t sent = sendto(sock, qmi.data(), qmi.size(), 0,
                          reinterpret_cast<struct sockaddr*>(&dst), sizeof(dst));
    if (sent < 0) {
        ALOGE("sendto(SSC %u:%u msg=%u) failed: %s", ep.node, ep.port, msgId, strerror(errno));
        return false;
    }
    return true;
}

int SscTransport::recvAndDispatch(int sock, uint8_t* buf, size_t bufSize,
                                  const std::function<void(const SscEvent&)>& cb,
                                  bool* outDelServer, SscEndpoint* outNewServer) {
    struct sockaddr_qrtr from {};
    socklen_t fl = sizeof(from);
    ssize_t n = recvfrom(sock, buf, bufSize, MSG_DONTWAIT, reinterpret_cast<struct sockaddr*>(&from),
                         &fl);
    if (n <= 0) return -1;

    if (from.sq_port == kQrtrPortCtrl) {
        if (n >= static_cast<ssize_t>(sizeof(QrtrCtrlPkt))) {
            QrtrCtrlPkt ctrl{};
            std::memcpy(&ctrl, buf, sizeof(ctrl));
            if (ctrl.cmd == kQrtrTypeDelServer && ctrl.service == kSscQmiServiceId) {
                if (outDelServer) *outDelServer = true;
            } else if (ctrl.cmd == kQrtrTypeNewServer && ctrl.service == kSscQmiServiceId &&
                       (ctrl.node != 0 || ctrl.port != 0)) {
                if (outNewServer) {
                    outNewServer->node = ctrl.node;
                    outNewServer->port = ctrl.port;
                }
            }
        }
        return 0;
    }

    if (n < 7) return 0;
    uint8_t flags = buf[0];
    uint16_t msgId = static_cast<uint16_t>(buf[3] | (buf[4] << 8));
    uint16_t msgLen = static_cast<uint16_t>(buf[5] | (buf[6] << 8));

    if (flags != 0x04 || (msgId != kQmiMsgReportInd && msgId != kQmiMsgJumboReportInd)) {
        return 0;
    }

    size_t end = std::min<size_t>(static_cast<size_t>(n), 7 + msgLen);
    size_t pos = 7;
    int dispatched = 0;

    while (pos + 3 <= end) {
        uint8_t tag = buf[pos];
        uint16_t tlvLen = static_cast<uint16_t>(buf[pos + 1] | (buf[pos + 2] << 8));
        pos += 3;
        if (pos + tlvLen > end) break;

        if (tag == 0x02 && tlvLen >= 2) {
            uint16_t arrLen = static_cast<uint16_t>(buf[pos] | (buf[pos + 1] << 8));
            if (2 + arrLen <= tlvLen) {
                PbReader msgR(buf + pos + 2, arrLen);
                PbReader::Field mf;
                Suid msgSuid{};
                while (msgR.next(&mf)) {
                    if (mf.num == 1 && mf.wire == 2) {
                        PbReader sr(mf.bytes, mf.blen);
                        PbReader::Field sf;
                        while (sr.next(&sf)) {
                            if (sf.num == 1 && sf.wire == 1) msgSuid.lo = sf.uval;
                            else if (sf.num == 2 && sf.wire == 1) msgSuid.hi = sf.uval;
                        }
                    } else if (mf.num == 2 && mf.wire == 2) {
                        PbReader er(mf.bytes, mf.blen);
                        PbReader::Field ef;
                        SscEvent ev{};
                        ev.suid = msgSuid;
                        while (er.next(&ef)) {
                            if (ef.num == 1 && (ef.wire == 5 || ef.wire == 0)) {
                                ev.msgId = static_cast<uint32_t>(ef.uval);
                            } else if (ef.num == 2 && (ef.wire == 1 || ef.wire == 0)) {
                                ev.timestampTicks = ef.uval;
                            } else if (ef.num == 3 && ef.wire == 2) {
                                ev.payload = ef.bytes;
                                ev.payloadLen = ef.blen;
                            }
                        }
                        if (cb) cb(ev);
                        dispatched++;
                    }
                }
            }
        }
        pos += tlvLen;
    }

    return dispatched;
}

bool SscTransport::querySuids(const SscEndpoint& ep, const std::string& dataType,
                              std::vector<Suid>* outSuids, int timeoutMs) {
    int sock = openQrtrSocket();
    if (sock < 0) return false;

    PbWriter req;
    req.putString(1, dataType);
    req.putBool(3, true);  // default_only = true

    if (!sendClientRequest(sock, ep, kSuidLookup, kMsgSuidReq, req.data(), req.size(), true)) {
        close(sock);
        return false;
    }

    bool done = false;
    std::vector<uint8_t> buf(65536);
    int64_t deadline = boottimeNs() + static_cast<int64_t>(timeoutMs) * 1000000LL;
    while (!done) {
        int64_t remMs = (deadline - boottimeNs()) / 1000000LL;
        if (remMs <= 0) break;
        struct pollfd pfd { .fd = sock, .events = POLLIN, .revents = 0 };
        if (poll(&pfd, 1, static_cast<int>(remMs)) <= 0) break;

        recvAndDispatch(sock, buf.data(), buf.size(), [&](const SscEvent& ev) {
            if (ev.msgId != kMsgSuidEvent || !ev.payload) return;
            PbReader r(ev.payload, ev.payloadLen);
            PbReader::Field f;
            while (r.next(&f)) {
                if (f.num == 2 && f.wire == 2) {
                    PbReader sr(f.bytes, f.blen);
                    PbReader::Field sf;
                    Suid s{};
                    while (sr.next(&sf)) {
                        if (sf.num == 1 && sf.wire == 1) s.lo = sf.uval;
                        else if (sf.num == 2 && sf.wire == 1) s.hi = sf.uval;
                    }
                    if (s.valid()) outSuids->push_back(s);
                }
            }
            done = true;
        });
    }

    close(sock);
    return done && !outSuids->empty();
}

bool SscTransport::queryAttributes(const SscEndpoint& ep, const Suid& suid, SscAttributes* outAttrs,
                                   int timeoutMs) {
    int sock = openQrtrSocket();
    if (sock < 0) return false;

    if (!sendClientRequest(sock, ep, suid, kMsgStdAttrReq, nullptr, 0, true)) {
        close(sock);
        return false;
    }

    bool done = false;
    std::vector<uint8_t> buf(65536);
    int64_t deadline = boottimeNs() + static_cast<int64_t>(timeoutMs) * 1000000LL;
    while (!done) {
        int64_t remMs = (deadline - boottimeNs()) / 1000000LL;
        if (remMs <= 0) break;
        struct pollfd pfd { .fd = sock, .events = POLLIN, .revents = 0 };
        if (poll(&pfd, 1, static_cast<int>(remMs)) <= 0) break;

        recvAndDispatch(sock, buf.data(), buf.size(), [&](const SscEvent& ev) {
            if (ev.msgId == kMsgStdAttrEvent && ev.payload) {
                parseAttrEvent(ev.payload, ev.payloadLen, outAttrs);
                done = true;
            }
        });
    }

    close(sock);
    return done;
}

}  // namespace openui::sensors
