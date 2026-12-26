/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "OpenUIFpcTa"

#include "FpctucTa.h"
#include "FpctucProtocol.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <ion/ion.h>
#include <linux/dma-buf.h>
#include <log/log.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <vector>

// Minimal QSEEComAPI declarations matching libQSEEComAPI.so.
struct QSEECom_handle {
    unsigned char* ion_sbuffer;
};

struct QSEECom_ion_fd_info {
    int32_t fd;
    uint32_t cmd_buf_offset;
};

struct QSEECom_ion_fd_data {
    struct QSEECom_ion_fd_info data[4];
};

extern "C" {
int QSEECom_start_app(struct QSEECom_handle** clnt_handle, const char* path,
                      const char* fname, uint32_t sb_size);
int QSEECom_shutdown_app(struct QSEECom_handle** handle);
int QSEECom_send_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                     void* rcv_buf, uint32_t rbuf_len);
int QSEECom_send_modified_cmd(struct QSEECom_handle* handle, void* send_buf, uint32_t sbuf_len,
                              void* resp_buf, uint32_t rbuf_len,
                              struct QSEECom_ion_fd_data* ifd_data);
}

namespace openui::fpc {

namespace {

constexpr const char* kPlatformDevicesDir = "/sys/bus/platform/devices";
constexpr const char* kModaliasNeedle = "fingerprint_fpc";
constexpr uint32_t kPageSize = 4096;

uint32_t pageAlign(uint32_t n) {
    return (n + kPageSize - 1u) & ~(kPageSize - 1u);
}

void syncDmaBuf(int dmabufFd, uint64_t flags) {
    dma_buf_sync sync{};
    sync.flags = flags;
    (void)ioctl(dmabufFd, DMA_BUF_IOCTL_SYNC, &sync);
}

bool writeSysfsString(int fd, const char* s) {
    if (fd < 0) return false;
    const size_t len = std::strlen(s);
    return write(fd, s, len) == static_cast<ssize_t>(len);
}

}  // namespace

FpctucTa::~FpctucTa() {
    stop();
}

bool FpctucTa::findSysfsPath(std::string* outPath) {
    DIR* dir = opendir(kPlatformDevicesDir);
    if (!dir) return false;

    bool found = false;
    while (dirent* ent = readdir(dir)) {
        if (ent->d_name[0] == '.') continue;
        std::string devDir = std::string(kPlatformDevicesDir) + "/" + ent->d_name;
        std::ifstream modalias(devDir + "/modalias");
        std::string line;
        if (modalias && std::getline(modalias, line) &&
            line.find(kModaliasNeedle) != std::string::npos) {
            if (outPath) *outPath = devDir;
            found = true;
            break;
        }
    }
    closedir(dir);
    return found;
}

int FpctucTa::enableHwResources() {
    if (mHwEnabled) return 0;
    if (mSysfsPath.empty() && !findSysfsPath(&mSysfsPath)) {
        return -ENODEV;
    }

    const std::string vregPath = mSysfsPath + "/request_vreg";
    const std::string prepPath = mSysfsPath + "/device_prepare";
    mVregFd = open(vregPath.c_str(), O_WRONLY | O_CLOEXEC);
    if (mVregFd < 0) {
        ALOGE("open(%s) failed: %s", vregPath.c_str(), strerror(errno));
        return -errno;
    }
    mPrepareFd = open(prepPath.c_str(), O_WRONLY | O_CLOEXEC);
    if (mPrepareFd < 0) {
        ALOGE("open(%s) failed: %s", prepPath.c_str(), strerror(errno));
        close(mVregFd);
        mVregFd = -1;
        return -errno;
    }

    if (!writeSysfsString(mVregFd, "enable") || !writeSysfsString(mPrepareFd, "enable")) {
        ALOGE("failed to enable FPC HW resources: %s", strerror(errno));
        disableHwResources();
        return -EIO;
    }

    mHwEnabled = true;
    ALOGI("Enabled FPC HW resources at %s", mSysfsPath.c_str());
    return 0;
}

void FpctucTa::disableHwResources() {
    if (mHwEnabled) {
        (void)writeSysfsString(mPrepareFd, "disable");
        (void)writeSysfsString(mVregFd, "disable");
        mHwEnabled = false;
    }
    if (mPrepareFd >= 0) {
        close(mPrepareFd);
        mPrepareFd = -1;
    }
    if (mVregFd >= 0) {
        close(mVregFd);
        mVregFd = -1;
    }
}

bool FpctucTa::allocShared(uint32_t minSize, SharedBuf* out) {
    if (!out || minSize == 0) return false;
    const uint32_t aligned = pageAlign(minSize);
    const int ionFd = ion_open();
    if (ionFd < 0) {
        ALOGE("ion_open failed: %s", strerror(errno));
        return false;
    }

    int dmabufFd = -1;
    const int rc = ion_alloc_fd(ionFd, aligned, kPageSize, kIonQseecomHeapMask, 0, &dmabufFd);
    if (rc != 0 || dmabufFd < 0) {
        ALOGE("ion_alloc_fd(size=%u) failed: rc=%d errno=%d", aligned, rc, errno);
        ion_close(ionFd);
        return false;
    }

    void* addr = mmap(nullptr, aligned, PROT_READ | PROT_WRITE, MAP_SHARED, dmabufFd, 0);
    if (addr == MAP_FAILED) {
        ALOGE("mmap(size=%u) failed: %s", aligned, strerror(errno));
        close(dmabufFd);
        ion_close(ionFd);
        return false;
    }

    out->ionFd = ionFd;
    out->dmabufFd = dmabufFd;
    out->vaddr = addr;
    out->alignedSize = aligned;
    return true;
}

void FpctucTa::freeShared(SharedBuf* buf) {
    if (!buf) return;
    if (buf->vaddr && buf->vaddr != MAP_FAILED) {
        munmap(buf->vaddr, buf->alignedSize);
    }
    if (buf->dmabufFd >= 0) close(buf->dmabufFd);
    if (buf->ionFd >= 0) ion_close(buf->ionFd);
    *buf = SharedBuf{};
}

int FpctucTa::start() {
    std::lock_guard<std::mutex> lock(mLock);
    if (mHandle) return 0;

    if (!findSysfsPath(&mSysfsPath)) {
        ALOGD("FPC platform device not present");
        return -ENODEV;
    }

    int rc = QSEECom_start_app(&mHandle, kTaDir, kTaName, kQseeSbLen);
    if (rc != 0 || !mHandle) {
        ALOGE("QSEECom_start_app(%s) failed: %d", kTaName, rc);
        mHandle = nullptr;
        return -EIO;
    }

    if (!allocShared(kDefaultSharedSize, &mDefaultBuf)) {
        QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
        return -ENOMEM;
    }

    rc = enableHwResources();
    if (rc != 0) {
        freeShared(&mDefaultBuf);
        QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
        return rc;
    }

    // Stock HAL waits for regulator & sensor power rails to settle.
    usleep(100000);

    rc = provisionKeymasterHmac();
    if (rc != 0) {
        ALOGE("provisionKeymasterHmac failed: %d", rc);
        disableHwResources();
        freeShared(&mDefaultBuf);
        QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
        return rc;
    }

    ALOGI("Started TA %s from %s", kTaName, kTaDir);
    return 0;
}

void FpctucTa::stop() {
    std::lock_guard<std::mutex> lock(mLock);
    disableHwResources();
    freeShared(&mDefaultBuf);
    if (mHandle) {
        (void)QSEECom_shutdown_app(&mHandle);
        mHandle = nullptr;
    }
}

int FpctucTa::transferLocked(SharedBuf* buf) {
    if (!mHandle || !mHandle->ion_sbuffer || !buf || !buf->vaddr) {
        return -ENODEV;
    }

    syncDmaBuf(buf->dmabufFd, DMA_BUF_SYNC_END | DMA_BUF_SYNC_WRITE);

    auto* req = reinterpret_cast<FpcQseeReq*>(mHandle->ion_sbuffer);
    auto* resp = reinterpret_cast<FpcQseeResp*>(mHandle->ion_sbuffer + kQseeCmdBufLen);
    std::memset(req, 0, sizeof(*req));
    std::memset(resp, 0, sizeof(*resp));
    req->shared_len = buf->alignedSize;

    QSEECom_ion_fd_data ifd{};
    ifd.data[0].fd = buf->dmabufFd;
    ifd.data[0].cmd_buf_offset = offsetof(FpcQseeReq, shared_paddr);
    ifd.data[1].fd = -1;
    ifd.data[2].fd = -1;
    ifd.data[3].fd = -1;

    const int rc = QSEECom_send_modified_cmd(mHandle, req, kQseeCmdBufLen,
                                             resp, kQseeRespBufLen, &ifd);

    syncDmaBuf(buf->dmabufFd, DMA_BUF_SYNC_START | DMA_BUF_SYNC_READ);

    if (rc != 0) {
        ALOGE("QSEECom_send_modified_cmd failed: %d", rc);
        return -EIO;
    }
    if (resp->status < 0) {
        ALOGW("fpctuc TA returned status=0x%08x (err=%d)",
              static_cast<uint32_t>(resp->status), decodeFpcError(resp->status));
    }
    return resp->status;
}

int FpctucTa::sendCommandLocked(void* cmd, size_t len) {
    if (!cmd || len == 0 || len > mDefaultBuf.alignedSize) {
        return -EINVAL;
    }
    std::memset(mDefaultBuf.vaddr, 0, mDefaultBuf.alignedSize);
    std::memcpy(mDefaultBuf.vaddr, cmd, len);

    const int rc = transferLocked(&mDefaultBuf);
    std::memcpy(cmd, mDefaultBuf.vaddr, len);
    return rc;
}

int FpctucTa::sendCommand(void* cmd, size_t len) {
    std::lock_guard<std::mutex> lock(mLock);
    return sendCommandLocked(cmd, len);
}

int FpctucTa::sendSensorCommand(void* cmd, size_t len) {
    std::lock_guard<std::mutex> lock(mLock);
    int rc = sendCommandLocked(cmd, len);
    if (rc < 0 && isRetryableSensorError(rc)) {
        usleep(10000);
        rc = sendCommandLocked(cmd, len);
        if (rc < 0 && isRetryableSensorError(rc)) {
            usleep(20000);
            return -13;
        }
    }
    return rc;
}

int FpctucTa::sendBlobCommand(uint32_t target, uint32_t cmdId,
                              const void* inData, uint32_t inLen,
                              void* outData, uint32_t outLen) {
    std::lock_guard<std::mutex> lock(mLock);
    const uint32_t payloadLen = std::max(inLen, outLen);
    const uint32_t totalLen = sizeof(FpcBlobCmdHeader) + payloadLen;

    SharedBuf buf;
    if (!allocShared(totalLen, &buf)) {
        return -ENOMEM;
    }

    std::memset(buf.vaddr, 0, buf.alignedSize);
    auto* hdr = reinterpret_cast<FpcBlobCmdHeader*>(buf.vaddr);
    hdr->hdr.target = target;
    hdr->hdr.cmd_id = cmdId;
    hdr->data_len = payloadLen;
    if (inData && inLen > 0) {
        std::memcpy(static_cast<uint8_t*>(buf.vaddr) + sizeof(FpcBlobCmdHeader), inData, inLen);
    }

    const int rc = transferLocked(&buf);
    if (rc >= 0 && outData && outLen > 0) {
        std::memcpy(outData, static_cast<const uint8_t*>(buf.vaddr) + sizeof(FpcBlobCmdHeader),
                    outLen);
    }

    // Zero out potentially sensitive buffers (e.g. HAT or HMAC key) before release.
    std::memset(buf.vaddr, 0, buf.alignedSize);
    freeShared(&buf);
    return rc;
}

int FpctucTa::provisionKeymasterHmac() {
    QSEECom_handle* kmHandle = nullptr;
    constexpr uint32_t kKmSbLen = 0x400;
    constexpr uint32_t kKmReqLen = 0x40;
    constexpr uint32_t kKmRespLen = 0x3c0;

    int rc = QSEECom_start_app(&kmHandle, kTaDir, kKeymasterName, kKmSbLen);
    if (rc != 0 || !kmHandle) {
        ALOGE("QSEECom_start_app(%s) failed: %d", kKeymasterName, rc);
        return -EIO;
    }

    auto* req = kmHandle->ion_sbuffer;
    auto* resp = kmHandle->ion_sbuffer + kKmReqLen;
    std::memset(req, 0, kKmSbLen);

    const uint32_t kmReq[2] = {kKmCmdGetAuthTokenKey, kKmCmdVersion};
    std::memcpy(req, kmReq, sizeof(kmReq));

    rc = QSEECom_send_cmd(kmHandle, req, kKmReqLen, resp, kKmRespLen);
    std::vector<uint8_t> keyBlob;
    if (rc == 0) {
        int32_t status = 0;
        uint32_t keyOff = 0;
        uint32_t keyLen = 0;
        std::memcpy(&status, resp + 0, sizeof(status));
        std::memcpy(&keyOff, resp + 4, sizeof(keyOff));
        std::memcpy(&keyLen, resp + 8, sizeof(keyLen));
        if (status != 0 || keyLen == 0 || keyOff + keyLen > kKmRespLen) {
            ALOGE("KEYMASTER_GET_AUTH_TOKEN_KEY failed: status=%d len=%u", status, keyLen);
            rc = -EIO;
        } else {
            keyBlob.assign(resp + keyOff, resp + keyOff + keyLen);
        }
    } else {
        ALOGE("QSEECom_send_cmd(%s) failed: %d", kKeymasterName, rc);
        rc = -EIO;
    }

    std::memset(kmHandle->ion_sbuffer, 0, kKmSbLen);
    (void)QSEECom_shutdown_app(&kmHandle);
    if (rc != 0) return rc;

    SharedBuf buf;
    if (!allocShared(sizeof(FpcBlobCmdHeader) + keyBlob.size(), &buf)) {
        std::memset(keyBlob.data(), 0, keyBlob.size());
        return -ENOMEM;
    }

    std::memset(buf.vaddr, 0, buf.alignedSize);
    auto* hdr = reinterpret_cast<FpcBlobCmdHeader*>(buf.vaddr);
    hdr->hdr.target = kTargetHwAuth;
    hdr->hdr.cmd_id = kCmdInitHwAuth;
    hdr->data_len = static_cast<uint32_t>(keyBlob.size());
    std::memcpy(static_cast<uint8_t*>(buf.vaddr) + sizeof(FpcBlobCmdHeader),
                keyBlob.data(), keyBlob.size());

    rc = transferLocked(&buf);

    std::memset(buf.vaddr, 0, buf.alignedSize);
    std::memset(keyBlob.data(), 0, keyBlob.size());
    freeShared(&buf);

    if (rc < 0) {
        ALOGE("fpctuc init_hw_auth failed: %d", rc);
        return -EIO;
    }
    ALOGI("Provisioned Keymaster HMAC key into %s", kTaName);
    return 0;
}

int FpctucTa::loadTemplateDb(const std::string& dbPath) {
    std::lock_guard<std::mutex> lock(mLock);

    struct stat st{};
    if (stat(dbPath.c_str(), &st) != 0 || st.st_size <= 0) {
        FpcCmdHeader empty{};
        empty.target = kTargetBio;
        empty.cmd_id = kCmdLoadEmptyDb;
        return sendCommandLocked(&empty, sizeof(empty));
    }

    const uint32_t totalSize = static_cast<uint32_t>(st.st_size);
    std::vector<uint8_t> data(totalSize);
    std::ifstream in(dbPath, std::ios::binary);
    if (!in.read(reinterpret_cast<char*>(data.data()), totalSize)) {
        ALOGW("Failed reading %s; loading empty DB", dbPath.c_str());
        FpcCmdHeader empty{};
        empty.target = kTargetBio;
        empty.cmd_id = kCmdLoadEmptyDb;
        return sendCommandLocked(&empty, sizeof(empty));
    }

    FpcDbIoBeginCmd begin{};
    begin.hdr.target = kTargetDb;
    begin.hdr.cmd_id = kCmdDbIoBegin;
    begin.direction = kDbDirLoad;
    begin.total_size = totalSize;
    int rc = sendCommandLocked(&begin, sizeof(begin));
    if (rc < 0) return rc;

    SharedBuf chunkBuf;
    const uint32_t maxChunk = std::min(totalSize, kDbChunkSize);
    if (!allocShared(sizeof(FpcBlobCmdHeader) + maxChunk, &chunkBuf)) {
        rc = -ENOMEM;
    } else {
        uint32_t offset = 0;
        while (offset < totalSize) {
            const uint32_t chunk = std::min(totalSize - offset, maxChunk);
            std::memset(chunkBuf.vaddr, 0, chunkBuf.alignedSize);
            auto* hdr = reinterpret_cast<FpcBlobCmdHeader*>(chunkBuf.vaddr);
            hdr->hdr.target = kTargetDb;
            hdr->hdr.cmd_id = kCmdDbWriteChunk;
            hdr->data_len = chunk;
            std::memcpy(static_cast<uint8_t*>(chunkBuf.vaddr) + sizeof(FpcBlobCmdHeader),
                        data.data() + offset, chunk);
            rc = transferLocked(&chunkBuf);
            if (rc < 0) break;
            offset += chunk;
        }
        freeShared(&chunkBuf);
    }

    FpcCmdHeader end{};
    end.target = kTargetDb;
    end.cmd_id = kCmdDbIoEnd;
    (void)sendCommandLocked(&end, sizeof(end));

    if (rc < 0) {
        ALOGW("DB load failed (%d); falling back to empty DB", rc);
        FpcCmdHeader empty{};
        empty.target = kTargetBio;
        empty.cmd_id = kCmdLoadEmptyDb;
        return sendCommandLocked(&empty, sizeof(empty));
    }
    return 0;
}

int FpctucTa::storeTemplateDb(const std::string& dbPath) {
    std::lock_guard<std::mutex> lock(mLock);

    FpcDbSizeCmd sz{};
    sz.hdr.target = kTargetDb;
    sz.hdr.cmd_id = kCmdDbGetSize;
    int rc = sendCommandLocked(&sz, sizeof(sz));
    if (rc < 0 || sz.size == 0) {
        ALOGE("getDbSize failed: rc=%d size=%u", rc, sz.size);
        return rc < 0 ? rc : -EIO;
    }

    const uint32_t totalSize = sz.size;
    FpcDbIoBeginCmd begin{};
    begin.hdr.target = kTargetDb;
    begin.hdr.cmd_id = kCmdDbIoBegin;
    begin.direction = kDbDirStore;
    begin.total_size = totalSize;
    rc = sendCommandLocked(&begin, sizeof(begin));
    if (rc < 0) return rc;

    std::vector<uint8_t> data(totalSize);
    SharedBuf chunkBuf;
    const uint32_t maxChunk = std::min(totalSize, kDbChunkSize);
    if (!allocShared(sizeof(FpcBlobCmdHeader) + maxChunk, &chunkBuf)) {
        rc = -ENOMEM;
    } else {
        uint32_t offset = 0;
        while (offset < totalSize) {
            const uint32_t chunk = std::min(totalSize - offset, maxChunk);
            std::memset(chunkBuf.vaddr, 0, chunkBuf.alignedSize);
            auto* hdr = reinterpret_cast<FpcBlobCmdHeader*>(chunkBuf.vaddr);
            hdr->hdr.target = kTargetDb;
            hdr->hdr.cmd_id = kCmdDbReadChunk;
            hdr->data_len = chunk;
            rc = transferLocked(&chunkBuf);
            if (rc < 0) break;
            std::memcpy(data.data() + offset,
                        static_cast<const uint8_t*>(chunkBuf.vaddr) + sizeof(FpcBlobCmdHeader),
                        chunk);
            offset += chunk;
        }
        freeShared(&chunkBuf);
    }

    FpcCmdHeader end{};
    end.target = kTargetDb;
    end.cmd_id = kCmdDbIoEnd;
    (void)sendCommandLocked(&end, sizeof(end));

    if (rc < 0) return rc;

    const std::string tmpPath = dbPath + ".tmp";
    {
        std::ofstream out(tmpPath, std::ios::binary | std::ios::trunc);
        if (!out.write(reinterpret_cast<const char*>(data.data()), totalSize)) {
            ALOGE("Failed writing %s", tmpPath.c_str());
            unlink(tmpPath.c_str());
            return -EIO;
        }
    }
    if (rename(tmpPath.c_str(), dbPath.c_str()) != 0) {
        ALOGE("rename(%s -> %s) failed: %s", tmpPath.c_str(), dbPath.c_str(), strerror(errno));
        unlink(tmpPath.c_str());
        return -errno;
    }
    return 0;
}

}  // namespace openui::fpc
