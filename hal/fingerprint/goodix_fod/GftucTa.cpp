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

#define LOG_TAG "OpenUIGoodixTa"

#include "GftucTa.h"

#include <cerrno>
#include <cstring>
#include <ctime>
#include <ion/ion.h>
#include <linux/dma-buf.h>
#include <log/log.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/time.h>
#include <unistd.h>

#include "GftucProtocol.h"

// Minimal QSEEComAPI declarations matching vendor libQSEEComAPI.so ABI.
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};

struct QSEECom_ion_fd_data {
    int32_t fd;
    uint32_t cmd_buf_offset;
};

struct QSEECom_ion_fd_info {
    struct QSEECom_ion_fd_data data[4];
};

extern "C" {
int QSEECom_start_app(struct QSEECom_handle** handle, const char* path, const char* fname,
                      uint32_t sb_size);
int QSEECom_shutdown_app(struct QSEECom_handle** handle);
int QSEECom_send_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                     void* resp_buf, uint32_t rbuf_len);
int QSEECom_send_modified_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                              void* resp_buf, uint32_t rbuf_len,
                              struct QSEECom_ion_fd_info* ifd_data);
}

namespace openui::goodix {

namespace {

constexpr const char* kFirmwareDirs[] = {
        "/vendor/firmware_mnt/image",
        "/vendor/firmware",
};
constexpr const char* kGoodixTaName = "gftuc";
constexpr const char* kKeymasterTaName = "keymaster64";
constexpr uint32_t kSbSize = 4096;
constexpr uint32_t kIonQseecomHeapMask = 1U << 27;
constexpr uint32_t kPageSize = 4096;

uint32_t pageAlign(uint32_t n) {
    return (n + kPageSize - 1) & ~(kPageSize - 1);
}

uint64_t localTimeOfDayMs() {
    timeval tv{};
    gettimeofday(&tv, nullptr);
    tm local{};
    localtime_r(&tv.tv_sec, &local);
    const uint64_t secs = static_cast<uint64_t>(local.tm_hour) * 3600ULL +
                          static_cast<uint64_t>(local.tm_min) * 60ULL +
                          static_cast<uint64_t>(local.tm_sec);
    return secs * 1000ULL + static_cast<uint64_t>(tv.tv_usec / 1000);
}

}  // namespace

GftucTa::~GftucTa() {
    stop();
}

bool GftucTa::allocIon(uint32_t size, IonBuf* out) {
    const uint32_t aligned = pageAlign(size);
    int fd = -1;
    const int ret = ion_alloc_fd(mIonFd, aligned, kPageSize, kIonQseecomHeapMask, 0, &fd);
    if (ret != 0 || fd < 0) {
        ALOGE("ion_alloc_fd(%u) failed: ret=%d errno=%d", aligned, ret, errno);
        return false;
    }
    void* addr = mmap(nullptr, aligned, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (addr == MAP_FAILED) {
        ALOGE("mmap ION(%u) failed: %s", aligned, std::strerror(errno));
        close(fd);
        return false;
    }
    dma_buf_sync sync{};
    sync.flags = DMA_BUF_SYNC_RW;
    (void)ioctl(fd, DMA_BUF_IOCTL_SYNC, &sync);
    out->fd = fd;
    out->addr = addr;
    out->size = aligned;
    return true;
}

void GftucTa::freeIon(IonBuf* buf) {
    if (buf->addr && buf->addr != MAP_FAILED) {
        munmap(buf->addr, buf->size);
    }
    if (buf->fd >= 0) {
        close(buf->fd);
    }
    *buf = {};
}

int GftucTa::start() {
    std::lock_guard<std::mutex> lock(mLock);
    if (mHandle) return 0;

    int rc = -1;
    for (const char* dir : kFirmwareDirs) {
        rc = QSEECom_start_app(&mHandle, dir, kGoodixTaName, kSbSize);
        if (rc == 0 && mHandle) {
            ALOGI("Started TA %s from %s", kGoodixTaName, dir);
            break;
        }
    }
    if (rc != 0 || !mHandle) {
        ALOGE("QSEECom_start_app(%s) failed: %d (errno=%d)", kGoodixTaName, rc, errno);
        mHandle = nullptr;
        return -EIO;
    }

    mIonFd = ion_open();
    if (mIonFd < 0) {
        ALOGE("ion_open failed: %s", std::strerror(errno));
        QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
        return -EIO;
    }

    if (!allocIon(kCarveoutSize, &mCarveout) || !allocIon(kPageSize, &mCmdBuf)) {
        freeIon(&mCmdBuf);
        freeIon(&mCarveout);
        ion_close(mIonFd);
        mIonFd = -1;
        QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
        return -ENOMEM;
    }

    mToken = 0;
    const int kmRc = provisionHmacKey();
    if (kmRc != 0) {
        ALOGW("Keymaster HMAC key provisioning returned %d (continuing)", kmRc);
    }
    return 0;
}

void GftucTa::stop() {
    std::lock_guard<std::mutex> lock(mLock);
    freeIon(&mCmdBuf);
    freeIon(&mCarveout);
    if (mIonFd >= 0) {
        ion_close(mIonFd);
        mIonFd = -1;
    }
    if (mHandle) {
        QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
    }
}

int GftucTa::provisionHmacKey() {
    // Request the shared auth-token HMAC key from keymaster64 (cmd 0x205, ver 2)
    // and forward the 256-byte response to gftuc via (target=1000, cmd=10).
    QSEECom_handle* km = nullptr;
    int rc = -1;
    for (const char* dir : kFirmwareDirs) {
        rc = QSEECom_start_app(&km, dir, kKeymasterTaName, kSbSize);
        if (rc == 0 && km) break;
    }
    if (rc != 0 || !km) {
        ALOGE("QSEECom_start_app(%s) failed: %d", kKeymasterTaName, rc);
        return -EIO;
    }

    uint32_t kmReq[2] = {0x205, 0x2};
    GfSetHmacKeyCmd cmd{};
    cmd.hdr.target = kTargetCore;
    cmd.hdr.cmd_id = kCmdSetHmacKey;

    rc = QSEECom_send_cmd(km, kmReq, sizeof(kmReq), cmd.km_resp, sizeof(cmd.km_resp));
    QSEECom_shutdown_app(&km);

    uint32_t kmStatus = 0;
    std::memcpy(&kmStatus, cmd.km_resp, sizeof(kmStatus));
    if (rc != 0 || kmStatus != 0) {
        ALOGE("keymaster64 HMAC fetch failed: rc=%d status=0x%x", rc, kmStatus);
        return -EIO;
    }

    // Unlock temporarily? No: sendCommand acquires mLock, so call internal path.
    // Inline the transport call under mLock.
    if (sizeof(cmd) > mCmdBuf.size) return -EINVAL;
    std::memcpy(mCmdBuf.addr, &cmd, sizeof(cmd));

    auto* hdr = reinterpret_cast<GfQseeHeader*>(mHandle->ion_sbuffer);
    std::memset(hdr, 0, sizeof(*hdr));
    hdr->cmd_buf_len = sizeof(cmd);
    hdr->token = ++mToken;
    hdr->time_ms = localTimeOfDayMs();
    hdr->dump_level = 0;
    hdr->carveout_len = mCarveout.size;

    QSEECom_ion_fd_info ifd{};
    ifd.data[0].fd = mCmdBuf.fd;
    ifd.data[0].cmd_buf_offset = 0;
    ifd.data[1].fd = mCarveout.fd;
    ifd.data[1].cmd_buf_offset = 0x20;
    ifd.data[2].fd = -1;
    ifd.data[3].fd = -1;

    rc = QSEECom_send_modified_cmd(mHandle, hdr, sizeof(*hdr), hdr, sizeof(*hdr), &ifd);
    if (rc != 0 || hdr->status != 0) {
        ALOGE("gftuc setHmacKey failed: rc=%d qsee_status=%d", rc, hdr->status);
        return -EIO;
    }
    std::memcpy(&cmd, mCmdBuf.addr, sizeof(cmd));
    std::memset(mCmdBuf.addr, 0, sizeof(cmd));
    if (cmd.hdr.result != 0) {
        ALOGE("gftuc setHmacKey TA result=%d", cmd.hdr.result);
        return cmd.hdr.result;
    }
    ALOGI("Provisioned Keymaster HMAC key into gftuc");
    return 0;
}

int GftucTa::sendCommand(void* buf, uint32_t len) {
    std::lock_guard<std::mutex> lock(mLock);
    if (!mHandle || !buf || len < sizeof(GfCmdHeader)) return -EINVAL;

    if (len > mCmdBuf.size) {
        IonBuf grown{};
        if (!allocIon(len, &grown)) return -ENOMEM;
        freeIon(&mCmdBuf);
        mCmdBuf = grown;
    }

    std::memcpy(mCmdBuf.addr, buf, len);

    auto* hdr = reinterpret_cast<GfQseeHeader*>(mHandle->ion_sbuffer);
    std::memset(hdr, 0, sizeof(*hdr));
    hdr->cmd_buf_len = len;
    hdr->token = ++mToken;
    hdr->time_ms = localTimeOfDayMs();
    hdr->dump_level = 0;
    hdr->carveout_len = mCarveout.size;

    QSEECom_ion_fd_info ifd{};
    ifd.data[0].fd = mCmdBuf.fd;
    ifd.data[0].cmd_buf_offset = 0;
    ifd.data[1].fd = mCarveout.fd;
    ifd.data[1].cmd_buf_offset = 0x20;
    ifd.data[2].fd = -1;
    ifd.data[3].fd = -1;

    const int rc = QSEECom_send_modified_cmd(mHandle, hdr, sizeof(*hdr), hdr, sizeof(*hdr), &ifd);
    if (rc != 0) {
        ALOGE("QSEECom_send_modified_cmd failed: %d (len=%u)", rc, len);
        return -EIO;
    }
    std::memcpy(buf, mCmdBuf.addr, len);
    if (hdr->status != 0) {
        ALOGW("gftuc qsee status=%d (len=%u)", hdr->status, len);
        return hdr->status;
    }
    const auto* ch = reinterpret_cast<const GfCmdHeader*>(buf);
    return ch->result;
}

}  // namespace openui::goodix
