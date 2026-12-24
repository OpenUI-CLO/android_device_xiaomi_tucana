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

#define LOG_TAG "OpenUIBluetooth"

#include "BluetoothHci.h"

#include <aidl/android/hardware/bluetooth/Status.h>
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/random.h>
#include <sys/uio.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

#include <cstdio>
#include <cstring>
#include <string>

namespace aidl::android::hardware::bluetooth {

using ::ndk::ScopedAStatus;

namespace {

constexpr const char* kBtPowerDev = "/dev/btpower";
constexpr const char* kBtUartDev = "/dev/ttyHS0";
constexpr const char* kBtFwDir = "/vendor/bt_firmware/image";
constexpr const char* kPersistBdAddrPath = "/mnt/vendor/persist/bluetooth/bdaddr";
constexpr const char* kPersistBtDir = "/mnt/vendor/persist/bluetooth";

constexpr unsigned long kBtCmdPwrCtrl = 0xbfad;
constexpr unsigned long kBtCmdChipsetVers = 0xbfae;
constexpr unsigned long kTiocPmGet = 0x544D;
constexpr unsigned long kTiocPmPut = 0x544E;

constexpr uint8_t kH4Cmd = 0x01;
constexpr uint8_t kH4Acl = 0x02;
constexpr uint8_t kH4Sco = 0x03;
constexpr uint8_t kH4Evt = 0x04;
constexpr uint8_t kH4Iso = 0x05;

constexpr uint8_t kQcaBaud3M = 0x0E;
constexpr size_t kMaxTlvSeg = 243;

bool setUartConfig(int fd, speed_t baud, bool hwFlow) {
    struct termios t{};
    if (tcgetattr(fd, &t) < 0) return false;
    cfmakeraw(&t);
    t.c_cflag |= (CLOCAL | CREAD);
    t.c_cflag &= ~CSTOPB;
    if (hwFlow) {
        t.c_cflag |= CRTSCTS;
    } else {
        t.c_cflag &= ~CRTSCTS;
    }
    cfsetispeed(&t, baud);
    cfsetospeed(&t, baud);
    t.c_cc[VMIN] = 1;
    t.c_cc[VTIME] = 0;
    return tcsetattr(fd, TCSANOW, &t) == 0;
}

bool writeAll(int fd, const uint8_t* data, size_t len) {
    size_t off = 0;
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0) {
            if (errno == EINTR) continue;
            if (errno == EAGAIN) {
                struct pollfd pfd{.fd = fd, .events = POLLOUT};
                if (poll(&pfd, 1, 1000) <= 0) return false;
                continue;
            }
            return false;
        }
        off += static_cast<size_t>(n);
    }
    return true;
}

ssize_t readHciEventSync(int fd, uint8_t* out, size_t maxLen, int timeoutMs) {
    size_t got = 0;
    size_t need = 3;
    while (got < need) {
        struct pollfd pfd{.fd = fd, .events = POLLIN};
        int rc = poll(&pfd, 1, timeoutMs);
        if (rc <= 0) return -ETIMEDOUT;
        // One byte at a time until the event starts, so a stray byte drops only itself.
        const size_t want = got == 0 ? 1 : need - got;
        ssize_t n = read(fd, out + got, want);
        if (n < 0) {
            if (errno == EINTR || errno == EAGAIN) continue;
            return -errno;
        }
        if (n == 0) return -EIO;
        if (got == 0 && out[0] != kH4Evt) {
            // Skip stray sync/reset bytes during boot bringup.
            continue;
        }
        got += static_cast<size_t>(n);
        if (got == 3) {
            need = 3 + static_cast<size_t>(out[2]);
            if (need > maxLen) return -EMSGSIZE;
        }
    }
    return static_cast<ssize_t>(got);
}

bool loadFileBytes(const std::string& path, std::vector<uint8_t>* out) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) {
        ALOGE("Failed to open %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    if (std::fseek(f, 0, SEEK_END) != 0) {
        std::fclose(f);
        return false;
    }
    long sz = std::ftell(f);
    if (sz <= 0 || sz > 1024 * 1024) {
        std::fclose(f);
        return false;
    }
    std::fseek(f, 0, SEEK_SET);
    out->resize(static_cast<size_t>(sz));
    size_t nr = std::fread(out->data(), 1, out->size(), f);
    std::fclose(f);
    return nr == out->size();
}

// Extract BT-only NVM sub-TLV (type 2) from either a multi-TLV container (type 4) or plain type 2.
bool extractBtNvm(const std::vector<uint8_t>& raw, std::vector<uint8_t>* out) {
    if (raw.size() < 4) return false;
    uint32_t tl = static_cast<uint32_t>(raw[0]) | (static_cast<uint32_t>(raw[1]) << 8) |
                  (static_cast<uint32_t>(raw[2]) << 16) | (static_cast<uint32_t>(raw[3]) << 24);
    uint8_t type = static_cast<uint8_t>(tl & 0xff);
    if (type == 2) {
        *out = raw;
        return true;
    }
    if (type == 4) {
        size_t off = 4;
        while (off + 4 <= raw.size()) {
            uint32_t stl = static_cast<uint32_t>(raw[off]) |
                           (static_cast<uint32_t>(raw[off + 1]) << 8) |
                           (static_cast<uint32_t>(raw[off + 2]) << 16) |
                           (static_cast<uint32_t>(raw[off + 3]) << 24);
            uint8_t st = static_cast<uint8_t>(stl & 0xff);
            size_t sl = (stl >> 8) & 0x00ffffff;
            if (off + 4 + sl > raw.size()) break;
            if (st == 2) {
                out->assign(raw.begin() + static_cast<ptrdiff_t>(off),
                            raw.begin() + static_cast<ptrdiff_t>(off + 4 + sl));
                return true;
            }
            off += 4 + sl;
        }
    }
    return false;
}

// A usable stored address: not all zeros, not all ones, unicast. b[5] is the most significant byte.
bool usableBdAddr(const unsigned int b[6]) {
    bool zeros = true;
    bool ones = true;
    for (int i = 0; i < 6; ++i) {
        zeros = zeros && b[i] == 0;
        ones = ones && b[i] == 0xff;
    }
    return !zeros && !ones && (b[5] & 0x01) == 0;
}

// Write a temporary file and rename it over kPersistBdAddrPath, so that a power cut leaves the old
// file or the new one, never an empty one.
bool storeBdAddr(const uint8_t bdaLsb[6]) {
    const std::string tmp = std::string(kPersistBdAddrPath) + ".tmp";
    int fd = open(tmp.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) {
        ALOGE("Failed to create %s: %s", tmp.c_str(), strerror(errno));
        return false;
    }
    char line[24];
    int len = std::snprintf(line, sizeof(line), "%02x:%02x:%02x:%02x:%02x:%02x\n", bdaLsb[5],
                            bdaLsb[4], bdaLsb[3], bdaLsb[2], bdaLsb[1], bdaLsb[0]);
    bool ok = write(fd, line, len) == len && fsync(fd) == 0;
    ok = close(fd) == 0 && ok;
    if (!ok || rename(tmp.c_str(), kPersistBdAddrPath) != 0) {
        ALOGE("Failed to store %s: %s", kPersistBdAddrPath, strerror(errno));
        unlink(tmp.c_str());
        return false;
    }
    int dfd = open(kPersistBtDir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dfd >= 0) {
        (void)fsync(dfd);
        close(dfd);
    }
    return true;
}

// Load or generate a persistent locally-administered BD_ADDR (stored in LSB-first HCI order).
void loadOrCreateBdAddr(uint8_t bdaLsb[6]) {
    FILE* f = std::fopen(kPersistBdAddrPath, "r");
    if (f) {
        unsigned int b[6] = {};
        int n = std::fscanf(f, "%02x:%02x:%02x:%02x:%02x:%02x", &b[5], &b[4], &b[3], &b[2], &b[1],
                            &b[0]);
        std::fclose(f);
        if (n == 6 && usableBdAddr(b)) {
            for (int i = 0; i < 6; ++i) bdaLsb[i] = static_cast<uint8_t>(b[i]);
            return;
        }
        ALOGW("%s holds no usable address; provisioning a new one", kPersistBdAddrPath);
    } else if (errno != ENOENT) {
        ALOGW("Failed to open %s: %s", kPersistBdAddrPath, strerror(errno));
    }

    uint8_t rnd[4] = {};
    const bool haveRandom = getrandom(rnd, sizeof(rnd), 0) == static_cast<ssize_t>(sizeof(rnd));
    if (!haveRandom) {
        // Never store a predictable address: use one for this session only.
        ALOGE("getrandom failed: %s; the BD_ADDR is for this session only", strerror(errno));
        struct timespec ts {};
        clock_gettime(CLOCK_BOOTTIME, &ts);
        uint32_t v = static_cast<uint32_t>(ts.tv_nsec) ^ static_cast<uint32_t>(getpid());
        std::memcpy(rnd, &v, sizeof(rnd));
    }
    // Locally administered unicast address: 02:50:xx:xx:xx:xx (MSB -> LSB).
    bdaLsb[5] = 0x02;
    bdaLsb[4] = 0x50;
    bdaLsb[3] = rnd[0];
    bdaLsb[2] = rnd[1];
    bdaLsb[1] = rnd[2];
    bdaLsb[0] = rnd[3];

    if (haveRandom && storeBdAddr(bdaLsb)) {
        ALOGI("Provisioned persistent BD_ADDR %02x:%02x:%02x:%02x:%02x:%02x", bdaLsb[5], bdaLsb[4],
              bdaLsb[3], bdaLsb[2], bdaLsb[1], bdaLsb[0]);
    } else if (haveRandom) {
        ALOGE("BD_ADDR not stored; it is random for this session");
    }
}

void patchBtNvm(std::vector<uint8_t>* nvm, uint8_t baudCode, const uint8_t bdaLsb[6]) {
    if (nvm->size() < 4) return;
    uint8_t* buf = nvm->data();
    uint32_t tl = static_cast<uint32_t>(buf[0]) | (static_cast<uint32_t>(buf[1]) << 8) |
                  (static_cast<uint32_t>(buf[2]) << 16) | (static_cast<uint32_t>(buf[3]) << 24);
    size_t bodyLen = (tl >> 8) & 0x00ffffff;
    size_t idx = 0;
    uint8_t* data = buf + 4;
    while (idx + 12 <= bodyLen && 4 + idx + 12 <= nvm->size()) {
        uint16_t tagId = static_cast<uint16_t>(data[idx]) |
                         (static_cast<uint16_t>(data[idx + 1]) << 8);
        uint16_t tagLen = static_cast<uint16_t>(data[idx + 2]) |
                          (static_cast<uint16_t>(data[idx + 3]) << 8);
        uint8_t* val = data + idx + 12;
        if (4 + idx + 12 + tagLen > nvm->size()) break;
        if (tagId == 2 && tagLen >= 6) {
            std::memcpy(val, bdaLsb, 6);
        } else if (tagId == 17 && tagLen >= 3) {
            val[0] &= ~0x80;  // Standard H4 without SIBS
            val[2] = baudCode;
        } else if (tagId == 27 && tagLen >= 1) {
            val[0] &= ~0x01;  // Disable controller deep sleep while H4 active
        }
        idx += 12 + tagLen;
    }
}

bool downloadTlv(int ufd, const std::vector<uint8_t>& data, const char* label, bool ackEach) {
    size_t off = 0;
    uint8_t cmd[6 + kMaxTlvSeg];
    uint8_t rsp[260];
    int seg = 0;

    while (off < data.size()) {
        size_t chunk = (data.size() - off > kMaxTlvSeg) ? kMaxTlvSeg : (data.size() - off);
        bool isLast = (off + chunk >= data.size());

        cmd[0] = kH4Cmd;
        cmd[1] = 0x00;
        cmd[2] = 0xFC;
        cmd[3] = static_cast<uint8_t>(chunk + 2);
        cmd[4] = 0x1E;
        cmd[5] = static_cast<uint8_t>(chunk);
        std::memcpy(cmd + 6, data.data() + off, chunk);

        if (!writeAll(ufd, cmd, 6 + chunk)) {
            ALOGE("%s: write failed at seg %d", label, seg);
            return false;
        }

        if (ackEach || isLast) {
            if (isLast) tcdrain(ufd);
            ssize_t n = readHciEventSync(ufd, rsp, sizeof(rsp), 2000);
            if (n < 5) {
                ALOGE("%s: ack failed at seg %d (rc=%zd)", label, seg, n);
                return false;
            }
            if (rsp[1] == 0xFF) {
                if (rsp[3] != 0x00 || (n >= 6 && rsp[5] != 0x00)) {
                    ALOGE("%s: VSE error at seg %d (status=0x%02x)", label, seg, rsp[5]);
                    return false;
                }
                if (ackEach) {
                    (void)readHciEventSync(ufd, rsp, sizeof(rsp), 500);
                }
            } else if (rsp[1] == 0x0E && n >= 7 && rsp[6] != 0x00) {
                ALOGE("%s: CC error at seg %d (status=0x%02x)", label, seg, rsp[6]);
                return false;
            }
        }
        off += chunk;
        seg++;
    }
    ALOGI("%s: downloaded %zu bytes in %d segments", label, data.size(), seg);
    return true;
}

}  // namespace

TucanaBluetoothHci::TucanaBluetoothHci()
    : mDeathRecipient(AIBinder_DeathRecipient_new(&TucanaBluetoothHci::onClientDied)) {
    mWakeFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
}

TucanaBluetoothHci::~TucanaBluetoothHci() {
    close();
    if (mWakeFd >= 0) {
        ::close(mWakeFd);
        mWakeFd = -1;
    }
}

void TucanaBluetoothHci::onClientDied(void* cookie) {
    auto* self = static_cast<TucanaBluetoothHci*>(cookie);
    if (self) self->handleClientDied();
}

void TucanaBluetoothHci::handleClientDied() {
    ALOGW("Bluetooth client died; powering down WCN3980");
    close();
}

void TucanaBluetoothHci::signalRxStop() {
    mStopRx.store(true);
    if (mWakeFd >= 0) {
        uint64_t one = 1;
        ssize_t r = write(mWakeFd, &one, sizeof(one));
        (void)r;
    }
}

bool TucanaBluetoothHci::powerUpAndDownloadLocked() {
    mPowerFd = open(kBtPowerDev, O_RDWR | O_CLOEXEC);
    if (mPowerFd < 0) {
        ALOGE("open(%s) failed: %s", kBtPowerDev, strerror(errno));
        return false;
    }
    (void)ioctl(mPowerFd, kBtCmdPwrCtrl, 0);
    usleep(30000);
    if (ioctl(mPowerFd, kBtCmdPwrCtrl, 1) < 0) {
        ALOGE("BT_CMD_PWR_CTRL(1) failed: %s", strerror(errno));
        return false;
    }
    usleep(80000);

    mUartFd = open(kBtUartDev, O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    if (mUartFd < 0) {
        ALOGE("open(%s) failed: %s", kBtUartDev, strerror(errno));
        return false;
    }
    if (ioctl(mUartFd, kTiocPmGet, 0) < 0) {
        ALOGW("TIOCPMGET failed: %s", strerror(errno));
    }
    if (!setUartConfig(mUartFd, B115200, false)) {
        ALOGE("setUartConfig(115200) failed: %s", strerror(errno));
        return false;
    }
    tcflush(mUartFd, TCIOFLUSH);

    // Send WCN3980/WCN3990 wake pulse 0x00 with HW flow control disabled.
    const uint8_t pulse = 0x00;
    if (!writeAll(mUartFd, &pulse, 1)) return false;
    tcdrain(mUartFd);
    usleep(50000);
    tcflush(mUartFd, TCIOFLUSH);
    if (!setUartConfig(mUartFd, B115200, true)) return false;
    usleep(20000);

    // Query EDL patch version (Cherokee ROM version & SoC ID).
    const uint8_t verCmd[] = {kH4Cmd, 0x00, 0xFC, 0x01, 0x19};
    uint8_t rsp[260];
    if (!writeAll(mUartFd, verCmd, sizeof(verCmd))) return false;
    ssize_t n = readHciEventSync(mUartFd, rsp, sizeof(rsp), 1500);
    if (n < 17 || rsp[1] != 0xFF) {
        ALOGE("EDL_PATCH_VER_REQ failed (n=%zd)", n);
        return false;
    }
    uint16_t romVer = static_cast<uint16_t>(rsp[11]) | (static_cast<uint16_t>(rsp[12]) << 8);
    uint32_t socId = static_cast<uint32_t>(rsp[13]) | (static_cast<uint32_t>(rsp[14]) << 8) |
                     (static_cast<uint32_t>(rsp[15]) << 16) | (static_cast<uint32_t>(rsp[16]) << 24);
    (void)readHciEventSync(mUartFd, rsp, sizeof(rsp), 200);
    ALOGI("WCN3980 Cherokee detected: rom=0x%04x soc_id=0x%08x", romVer, socId);
    (void)ioctl(mPowerFd, kBtCmdChipsetVers, static_cast<unsigned long>(socId));

    // Switch UART to 3,000,000 bps.
    if (!setUartConfig(mUartFd, B115200, false)) return false;
    const uint8_t baudCmd[] = {kH4Cmd, 0x48, 0xFC, 0x01, kQcaBaud3M};
    if (!writeAll(mUartFd, baudCmd, sizeof(baudCmd))) return false;
    tcdrain(mUartFd);
    usleep(20000);
    if (!setUartConfig(mUartFd, B3000000, true)) return false;
    usleep(20000);
    tcflush(mUartFd, TCIFLUSH);

    // Verify 3 Mbps link before firmware transfer.
    if (!writeAll(mUartFd, verCmd, sizeof(verCmd))) return false;
    n = readHciEventSync(mUartFd, rsp, sizeof(rsp), 1000);
    if (n < 17 || rsp[1] != 0xFF) {
        ALOGE("EDL_PATCH_VER_REQ @ 3Mbps failed (n=%zd)", n);
        return false;
    }
    (void)readHciEventSync(mUartFd, rsp, sizeof(rsp), 200);

    const char* fwFile = (romVer == 0x0200) ? "crbtfw20.tlv" : "crbtfw21.tlv";
    const char* nvmFile = (romVer == 0x0200) ? "crnv20.bin" : "crnv21.bin";

    std::vector<uint8_t> fwData, rawNvm, btNvm;
    if (!loadFileBytes(std::string(kBtFwDir) + "/" + fwFile, &fwData)) return false;
    if (!loadFileBytes(std::string(kBtFwDir) + "/" + nvmFile, &rawNvm)) return false;
    if (!extractBtNvm(rawNvm, &btNvm)) {
        ALOGE("Failed to extract BT NVM sub-TLV from %s", nvmFile);
        return false;
    }

    bool patchSkipEvt = (fwData.size() >= 16 && fwData[14] == 0x03);
    if (!downloadTlv(mUartFd, fwData, fwFile, !patchSkipEvt)) return false;

    uint8_t bdaLsb[6] = {};
    loadOrCreateBdAddr(bdaLsb);
    patchBtNvm(&btNvm, kQcaBaud3M, bdaLsb);
    if (!downloadTlv(mUartFd, btNvm, nvmFile, true)) return false;

    usleep(30000);
    tcflush(mUartFd, TCIFLUSH);

    // Issue HCI_Reset to verify controller firmware is running.
    const uint8_t hciReset[] = {kH4Cmd, 0x03, 0x0C, 0x00};
    if (!writeAll(mUartFd, hciReset, sizeof(hciReset))) return false;
    n = readHciEventSync(mUartFd, rsp, sizeof(rsp), 2000);
    if (n < 7 || rsp[1] != 0x0E || rsp[4] != 0x03 || rsp[5] != 0x0C || rsp[6] != 0x00) {
        ALOGE("HCI_Reset failed after firmware download (n=%zd)", n);
        return false;
    }
    ALOGI("WCN3980 Cherokee initialized cleanly at 3 Mbps (%02x:%02x:%02x:%02x:%02x:%02x)",
          bdaLsb[5], bdaLsb[4], bdaLsb[3], bdaLsb[2], bdaLsb[1], bdaLsb[0]);
    return true;
}

void TucanaBluetoothHci::teardownLocked() {
    signalRxStop();
    if (mRxThread.joinable()) {
        // Release lock? rxLoop does not acquire mStateLock while running, so join is safe.
        mRxThread.join();
    }
    if (mWakeFd >= 0) {
        uint64_t val = 0;
        while (read(mWakeFd, &val, sizeof(val)) > 0) {
        }
    }
    if (mUartFd >= 0) {
        (void)ioctl(mUartFd, kTiocPmPut, 0);
        ::close(mUartFd);
        mUartFd = -1;
    }
    if (mPowerFd >= 0) {
        (void)ioctl(mPowerFd, kBtCmdPwrCtrl, 0);
        ::close(mPowerFd);
        mPowerFd = -1;
    }
    if (mCallback) {
        AIBinder_unlinkToDeath(mCallback->asBinder().get(), mDeathRecipient.get(), this);
        mCallback.reset();
    }
    mInitialized = false;
    mStopRx.store(false);
}

void TucanaBluetoothHci::rxLoop() {
    auto readExact = [this](uint8_t* dst, size_t len) -> bool {
        size_t got = 0;
        while (got < len && !mStopRx.load()) {
            struct pollfd pfds[2] = {
                    {.fd = mWakeFd, .events = POLLIN},
                    {.fd = mUartFd, .events = POLLIN},
            };
            int rc = poll(pfds, 2, -1);
            if (rc < 0) {
                if (errno == EINTR) continue;
                return false;
            }
            if (pfds[0].revents & POLLIN) return false;
            if (pfds[1].revents & (POLLERR | POLLHUP | POLLNVAL)) return false;
            if (pfds[1].revents & POLLIN) {
                ssize_t n = read(mUartFd, dst + got, len - got);
                if (n < 0) {
                    if (errno == EINTR || errno == EAGAIN) continue;
                    return false;
                }
                if (n == 0) return false;
                got += static_cast<size_t>(n);
            }
        }
        return got == len;
    };

    std::vector<uint8_t> pkt;
    pkt.reserve(1056);
    constexpr size_t kH4JunkLimit = 64;
    size_t junk = 0;
    uint8_t firstJunk = 0;

    while (!mStopRx.load()) {
        uint8_t type = 0;
        if (!readExact(&type, 1)) break;

        size_t hdrLen = 0;
        if (type == kH4Evt) {
            hdrLen = 2;
        } else if (type == kH4Acl || type == kH4Iso) {
            hdrLen = 4;
        } else if (type == kH4Sco) {
            hdrLen = 3;
        } else {
            if (junk++ == 0) firstJunk = type;
            if (junk >= kH4JunkLimit) {
                ALOGE("Lost H4 sync: %zu stray bytes (first 0x%02x)", junk, firstJunk);
                break;
            }
            continue;
        }
        if (junk > 0) {
            ALOGW("Skipped %zu stray byte(s) before an H4 packet (first 0x%02x)", junk, firstJunk);
            junk = 0;
        }

        uint8_t hdr[4] = {};
        if (!readExact(hdr, hdrLen)) break;

        size_t payloadLen = 0;
        if (type == kH4Evt) {
            payloadLen = hdr[1];
        } else if (type == kH4Acl) {
            payloadLen = static_cast<size_t>(hdr[2]) | (static_cast<size_t>(hdr[3]) << 8);
        } else if (type == kH4Sco) {
            payloadLen = hdr[2];
        } else if (type == kH4Iso) {
            payloadLen = (static_cast<size_t>(hdr[2]) | (static_cast<size_t>(hdr[3]) << 8)) & 0x3FFF;
        }

        pkt.resize(hdrLen + payloadLen);
        std::memcpy(pkt.data(), hdr, hdrLen);
        if (payloadLen > 0 && !readExact(pkt.data() + hdrLen, payloadLen)) break;

        auto cb = mCallback;
        if (!cb) break;
        if (type == kH4Evt) {
            (void)cb->hciEventReceived(pkt);
        } else if (type == kH4Acl) {
            (void)cb->aclDataReceived(pkt);
        } else if (type == kH4Sco) {
            (void)cb->scoDataReceived(pkt);
        } else if (type == kH4Iso) {
            (void)cb->isoDataReceived(pkt);
        }
    }
    if (!mStopRx.load() && mCallback) {
        // Not asked to stop: the UART or the controller failed under the stack. Die so that init
        // restarts the HAL and the Bluetooth stack sees the binder death, instead of a silent hang.
        LOG_ALWAYS_FATAL("Bluetooth H4 RX loop stopped on its own; restarting the HAL");
    }
    ALOGI("Bluetooth H4 RX loop exited");
}

bool TucanaBluetoothHci::sendH4Packet(uint8_t pktType, const std::vector<uint8_t>& payload) {
    std::lock_guard<std::mutex> txLock(mTxLock);
    int fd = mUartFd;
    if (fd < 0 || !mInitialized) return false;

    std::vector<uint8_t> frame;
    frame.reserve(1 + payload.size());
    frame.push_back(pktType);
    frame.insert(frame.end(), payload.begin(), payload.end());
    return writeAll(fd, frame.data(), frame.size());
}

ScopedAStatus TucanaBluetoothHci::initialize(
        const std::shared_ptr<IBluetoothHciCallbacks>& in_callback) {
    if (!in_callback) {
        return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }

    std::lock_guard<std::mutex> lock(mStateLock);
    if (mInitialized) {
        ALOGW("initialize() called while already initialized");
        (void)in_callback->initializationComplete(Status::ALREADY_INITIALIZED);
        return ScopedAStatus::ok();
    }

    mCallback = in_callback;
    AIBinder_linkToDeath(mCallback->asBinder().get(), mDeathRecipient.get(), this);

    if (!powerUpAndDownloadLocked()) {
        ALOGE("WCN3980 initialization failed");
        auto cb = mCallback;
        teardownLocked();
        if (cb) (void)cb->initializationComplete(Status::HARDWARE_INITIALIZATION_ERROR);
        return ScopedAStatus::ok();
    }

    mStopRx.store(false);
    mInitialized = true;
    mRxThread = std::thread(&TucanaBluetoothHci::rxLoop, this);
    (void)mCallback->initializationComplete(Status::SUCCESS);
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaBluetoothHci::sendHciCommand(const std::vector<uint8_t>& in_command) {
    if (!sendH4Packet(kH4Cmd, in_command)) {
        ALOGE("sendHciCommand failed (len=%zu)", in_command.size());
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaBluetoothHci::sendAclData(const std::vector<uint8_t>& in_data) {
    if (!sendH4Packet(kH4Acl, in_data)) {
        ALOGE("sendAclData failed (len=%zu)", in_data.size());
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaBluetoothHci::sendScoData(const std::vector<uint8_t>& in_data) {
    if (!sendH4Packet(kH4Sco, in_data)) {
        ALOGE("sendScoData failed (len=%zu)", in_data.size());
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaBluetoothHci::sendIsoData(const std::vector<uint8_t>& in_data) {
    if (!sendH4Packet(kH4Iso, in_data)) {
        ALOGE("sendIsoData failed (len=%zu)", in_data.size());
    }
    return ScopedAStatus::ok();
}

ScopedAStatus TucanaBluetoothHci::close() {
    std::lock_guard<std::mutex> lock(mStateLock);
    if (!mInitialized && mUartFd < 0 && mPowerFd < 0) {
        return ScopedAStatus::ok();
    }
    ALOGI("Closing Bluetooth HCI and powering down WCN3980");
    teardownLocked();
    return ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::bluetooth
