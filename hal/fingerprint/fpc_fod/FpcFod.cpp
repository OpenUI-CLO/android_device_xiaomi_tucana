/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#define LOG_TAG "OpenUIFpcFod"

#include "FpcEngine.h"

#include <aidl/android/hardware/power/Boost.h>
#include <aidl/android/hardware/power/IPower.h>
#include <aidl/android/hardware/power/Mode.h>
#include <android/binder_manager.h>
#include <cutils/properties.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <hardware/fingerprint.h>
#include <hardware/hardware.h>
#include <linux/input.h>
#include <log/log.h>
#include <poll.h>
#include <pthread.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>

namespace {

using ::aidl::android::hardware::power::Boost;
using ::aidl::android::hardware::power::IPower;
using ::aidl::android::hardware::power::Mode;

constexpr const char* kVendorProp = "persist.vendor.sys.fp.vendor";
constexpr const char* kPowerServiceName = "android.hardware.power.IPower/default";

constexpr uint8_t kExtCmdIllumination = 0xa;
constexpr int kAcquiredIlluminationReady = FINGERPRINT_ACQUIRED_VENDOR_BASE + 20;
constexpr int kKeyFod = 0x152;  // BTN_INFO
constexpr int32_t kPerfBoostMs = 600;

struct ModuleState {
    std::unique_ptr<openui::fpc::FpcEngine> engine;
    int stopFd = -1;
    pthread_t touchThread{};
    bool touchThreadRunning = false;

    std::mutex powerLock;
    std::shared_ptr<IPower> powerHal;
};

ModuleState g;

void setPowerBoost(bool enable) {
    std::lock_guard<std::mutex> lock(g.powerLock);
    if (!g.powerHal) {
        ndk::SpAIBinder binder(AServiceManager_checkService(kPowerServiceName));
        if (binder.get() != nullptr) {
            g.powerHal = IPower::fromBinder(binder);
        }
    }
    if (!g.powerHal) return;
    auto status = g.powerHal->setMode(Mode::LAUNCH, enable);
    if (status.isOk() && enable) {
        status = g.powerHal->setBoost(Boost::INTERACTION, kPerfBoostMs);
    }
    if (!status.isOk()) {
        g.powerHal.reset();
    }
}

bool hasKeyBit(const unsigned long* bits, int bit) {
    constexpr int kBitsPerLong = sizeof(unsigned long) * 8;
    return (bits[bit / kBitsPerLong] & (1UL << (bit % kBitsPerLong))) != 0;
}

int openTouchEventFd() {
    DIR* dir = opendir("/dev/input");
    if (!dir) return -1;

    int found = -1;
    while (dirent* ent = readdir(dir)) {
        if (std::strncmp(ent->d_name, "event", 5) != 0) continue;
        char path[64];
        std::snprintf(path, sizeof(path), "/dev/input/%s", ent->d_name);
        int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) continue;

        unsigned long keyBits[(KEY_MAX + sizeof(unsigned long) * 8) / (sizeof(unsigned long) * 8)] = {};
        if (ioctl(fd, EVIOCGBIT(EV_KEY, sizeof(keyBits)), keyBits) >= 0 &&
            hasKeyBit(keyBits, kKeyFod)) {
            ALOGI("touch event path = %s", path);
            found = fd;
            break;
        }
        close(fd);
    }
    closedir(dir);
    return found;
}

void* touchThreadMain(void*) {
    int fd = openTouchEventFd();
    if (fd < 0) {
        ALOGW("no input device reports key 0x%x; relying on overlay UI ready", kKeyFod);
        return nullptr;
    }

    pollfd fds[2]{};
    fds[0].fd = fd;
    fds[0].events = POLLIN;
    fds[1].fd = g.stopFd;
    fds[1].events = POLLIN;

    while (true) {
        int rc = poll(fds, 2, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[1].revents) break;
        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) break;
        input_event ev;
        while (read(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) {
            if (ev.type == EV_KEY && ev.code == kKeyFod) {
                if (ev.value == 1) {
                    ALOGD("finger down");
                    setPowerBoost(true);
                    if (g.engine) g.engine->onFingerDown();
                } else if (ev.value == 0) {
                    ALOGD("finger up");
                    if (g.engine) g.engine->onFingerUp();
                }
            }
        }
    }
    close(fd);
    return nullptr;
}

void stopTouchThread() {
    if (g.touchThreadRunning) {
        const uint64_t one = 1;
        (void)write(g.stopFd, &one, sizeof(one));
        pthread_join(g.touchThread, nullptr);
        g.touchThreadRunning = false;
    }
    if (g.stopFd >= 0) {
        close(g.stopFd);
        g.stopFd = -1;
    }
}

void notifyAcquired(fingerprint_device_t* dev, int info) {
    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_ACQUIRED;
    msg.data.acquired.acquired_info = static_cast<fingerprint_acquired_info_t>(info);
    if (dev->notify) dev->notify(&msg);
}

int fpClose(hw_device_t* dev) {
    if (!dev || !g.engine) return -1;
    stopTouchThread();
    setPowerBoost(false);
    g.engine->deinit();
    g.engine.reset();
    free(dev);
    return 0;
}

int fpSetNotify(fingerprint_device* dev, fingerprint_notify_t notify) {
    dev->notify = notify;
    if (!g.engine) return -ENODEV;
    g.engine->setNotify(notify);
    return 0;
}

uint64_t fpPreEnroll(fingerprint_device*) {
    return g.engine ? g.engine->preEnroll() : 0;
}

int fpEnroll(fingerprint_device*, const hw_auth_token_t* hat, uint32_t gid, uint32_t timeoutSec) {
    return g.engine ? g.engine->enroll(hat, gid, timeoutSec) : -ENODEV;
}

int fpPostEnroll(fingerprint_device*) {
    return g.engine ? g.engine->postEnroll() : -ENODEV;
}

uint64_t fpGetAuthenticatorId(fingerprint_device*) {
    return g.engine ? g.engine->getAuthenticatorId() : 0;
}

int fpCancel(fingerprint_device*) {
    setPowerBoost(false);
    return g.engine ? g.engine->cancel() : -ENODEV;
}

int fpEnumerate(fingerprint_device*) {
    return g.engine ? g.engine->enumerate() : -ENODEV;
}

int fpRemove(fingerprint_device*, uint32_t gid, uint32_t fid) {
    return g.engine ? g.engine->remove(gid, fid) : -ENODEV;
}

int fpSetActiveGroup(fingerprint_device*, uint32_t gid, const char* path) {
    return g.engine ? g.engine->setActiveGroup(gid, path) : -ENODEV;
}

int fpAuthenticate(fingerprint_device*, uint64_t operationId, uint32_t gid) {
    return g.engine ? g.engine->authenticate(operationId, gid) : -ENODEV;
}

int fpExtCmd(fingerprint_device* dev, int32_t cmd, int32_t param) {
    if (!g.engine) return -ENODEV;
    const uint8_t c = static_cast<uint8_t>(cmd);
    if (c == kExtCmdIllumination) {
        int32_t state = param;
        if (state == 0) {
            g.engine->clearUiReady();
            return 0;
        }
        if (state == 3 || state == 4) state--;
        setPowerBoost(true);
        g.engine->setUiReady(static_cast<uint8_t>(state - 1));
        notifyAcquired(dev, kAcquiredIlluminationReady);
    }
    return 0;
}

int fpOpen(const hw_module_t* module, const char* /*id*/, hw_device_t** device) {
    if (!device) return -EINVAL;

    char vendor[PROPERTY_VALUE_MAX] = {};
    if (property_get(kVendorProp, vendor, "") > 0 && std::strcmp(vendor, "goodix_fod") == 0) {
        return -1;
    }

    if (!openui::fpc::FpctucTa::findSysfsPath(nullptr)) {
        return -ENODEV;
    }

    auto* dev = static_cast<fingerprint_device_t*>(calloc(1, sizeof(fingerprint_device_t)));
    if (!dev) return -ENOMEM;

    dev->common.tag = HARDWARE_DEVICE_TAG;
    dev->common.version = FINGERPRINT_MODULE_API_VERSION_2_1;
    dev->common.module = const_cast<hw_module_t*>(module);
    dev->common.close = fpClose;

    dev->pre_enroll = fpPreEnroll;
    dev->enroll = fpEnroll;
    dev->post_enroll = fpPostEnroll;
    dev->get_authenticator_id = fpGetAuthenticatorId;
    dev->cancel = fpCancel;
    dev->enumerate = fpEnumerate;
    dev->remove = fpRemove;
    dev->set_active_group = fpSetActiveGroup;
    dev->authenticate = fpAuthenticate;
    dev->set_notify = fpSetNotify;
    dev->notify = nullptr;
    dev->reserved[0] = reinterpret_cast<void*>(fpExtCmd);

    g.engine = std::make_unique<openui::fpc::FpcEngine>();
    g.engine->setBoostCallback([](bool enable) { setPowerBoost(enable); });
    if (g.engine->init() != 0) {
        ALOGE("FpcEngine::init failed");
        g.engine.reset();
        free(dev);
        return -1;
    }

    g.stopFd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (g.stopFd >= 0 && pthread_create(&g.touchThread, nullptr, touchThreadMain, nullptr) == 0) {
        g.touchThreadRunning = true;
    } else if (g.stopFd >= 0) {
        close(g.stopFd);
        g.stopFd = -1;
    }

    (void)property_set(kVendorProp, "fpc_fod");
    *device = &dev->common;
    ALOGI("opened (clean-room FpcEngine)");
    return 0;
}

hw_module_methods_t kModuleMethods = {
    .open = fpOpen,
};

}  // namespace

extern "C" fingerprint_module_t HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = FINGERPRINT_MODULE_API_VERSION_2_1,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = FINGERPRINT_HARDWARE_MODULE_ID,
        .name = "OpenUI FPC FOD Fingerprint HAL",
        .author = "The OpenUI Project",
        .methods = &kModuleMethods,
        .dso = nullptr,
        .reserved = {0},
    },
};
