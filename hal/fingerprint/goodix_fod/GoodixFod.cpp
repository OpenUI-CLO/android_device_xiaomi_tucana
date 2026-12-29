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

// Legacy fingerprint_device_t module for the Goodix optical sensor of tucana,
// opened by the AIDL HAL in ../Fingerprint.cpp. Implemented from source with
// our clean-room GoodixEngine (no libgf_hal.so dependency) and wired to the
// OpenUI AIDL Power HAL for touch-to-unlock CPU boost.

#define LOG_TAG "OpenUIGoodixFod"

#include <aidl/android/hardware/power/Boost.h>
#include <aidl/android/hardware/power/IPower.h>
#include <aidl/android/hardware/power/Mode.h>
#include <android/binder_manager.h>
#include <cutils/properties.h>
#include <dirent.h>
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

#include <atomic>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>

#include "GoodixEngine.h"

__attribute__((visibility("default"))) const char* TP_VENDOR_LIST[3] = {"fts", "fts_ts", "goodix_ts"};

namespace {

constexpr const char* kVendorProp = "persist.vendor.sys.fp.vendor";
constexpr const char* kInputDir = "/dev/input";
constexpr uint16_t kKeyFod = 0x152;
constexpr int32_t kExtCmdIllumination = 10;
constexpr int32_t kExtCmdSavedLayer = 11;
constexpr int kAcquiredIlluminationReady = FINGERPRINT_ACQUIRED_VENDOR_BASE + 20;
constexpr int kAcquiredSavedLayer = FINGERPRINT_ACQUIRED_VENDOR_BASE + 19;
constexpr int32_t kPerfBoostMs = 600;
constexpr int kErrNoTouchDevice = 1080;
constexpr int kErrThreadCreate = 1017;

struct State {
    std::unique_ptr<openui::goodix::GoodixEngine> engine;
    pthread_t touchThread{};
    bool touchThreadRunning = false;
    int stopFd = -1;
    std::mutex powerLock;
    std::shared_ptr<aidl::android::hardware::power::IPower> powerHal;
};

State g;

void setPowerBoost(bool enable) {
    using aidl::android::hardware::power::Boost;
    using aidl::android::hardware::power::IPower;
    using aidl::android::hardware::power::Mode;

    std::lock_guard<std::mutex> lock(g.powerLock);
    if (!g.powerHal) {
        const std::string instance = std::string(IPower::descriptor) + "/default";
        ndk::SpAIBinder binder(AServiceManager_checkService(instance.c_str()));
        if (!binder.get()) return;
        g.powerHal = IPower::fromBinder(binder);
    }
    if (!g.powerHal) return;
    // Mode::LAUNCH brings both silver (1.8 GHz) and gold (2.2 GHz) clusters to
    // max frequency so TrustZone gftuc matching and SystemUI keyguard exit run
    // at full speed; Boost::INTERACTION keeps silver responsive right after.
    auto status = g.powerHal->setMode(Mode::LAUNCH, enable);
    if (status.isOk() && enable) {
        status = g.powerHal->setBoost(Boost::INTERACTION, kPerfBoostMs);
    }
    if (!status.isOk()) {
        ALOGW("IPower boost(%d) failed: %s", enable, status.getDescription().c_str());
        g.powerHal.reset();
    }
}

bool isTouchPanel(const char* name) {
    for (const char* v : TP_VENDOR_LIST) {
        if (v && std::strcmp(name, v) == 0) return true;
    }
    return false;
}

int openTouchPanel() {
    DIR* dir = opendir(kInputDir);
    if (!dir) {
        ALOGE("opendir %s failed: %s", kInputDir, std::strerror(errno));
        return -1;
    }
    char path[256] = {};
    bool found = false;
    while (dirent* e = readdir(dir)) {
        if (std::strcmp(e->d_name, ".") == 0 || std::strcmp(e->d_name, "..") == 0) continue;
        std::snprintf(path, sizeof(path), "%s/%s", kInputDir, e->d_name);
        int fd = open(path, O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        char name[80] = {};
        const int n = ioctl(fd, EVIOCGNAME(sizeof(name) - 1), name);
        close(fd);
        if (n >= 1 && isTouchPanel(name)) {
            found = true;
            break;
        }
    }
    closedir(dir);
    if (!found) return -1;
    ALOGI("touch event path = %s", path);
    return open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
}

void* touchThreadMain(void*) {
    const int fd = openTouchPanel();
    if (fd < 0) {
        ALOGE("no touch panel input device (error %d)", kErrNoTouchDevice);
        return nullptr;
    }
    pollfd fds[2] = {{fd, POLLIN, 0}, {g.stopFd, POLLIN, 0}};
    for (;;) {
        if (poll(fds, 2, -1) < 0) {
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
        uint8_t state = static_cast<uint8_t>(param);
        if (state == 0) {
            g.engine->clearUiReady();
            return 0;
        }
        if (state == 3 || state == 4) state--;
        setPowerBoost(true);
        g.engine->setUiReady(static_cast<uint8_t>(state - 1));
        notifyAcquired(dev, kAcquiredIlluminationReady);
    } else if (c == kExtCmdSavedLayer) {
        notifyAcquired(dev, kAcquiredSavedLayer);
    }
    return 0;
}

int fpOpen(const hw_module_t* module, const char* /*id*/, hw_device_t** device) {
    if (!device) return -EINVAL;

    char vendor[PROPERTY_VALUE_MAX] = {};
    if (property_get(kVendorProp, vendor, "") > 0 && std::strcmp(vendor, "fpc_fod") == 0) {
        return -1;
    }

    auto* dev = static_cast<fingerprint_device_t*>(calloc(1, sizeof(fingerprint_device_t)));
    if (!dev) return -ENOMEM;

    dev->common.tag = HARDWARE_DEVICE_TAG;
    dev->common.version = FINGERPRINT_MODULE_API_VERSION_2_1;
    dev->common.module = const_cast<hw_module_t*>(module);
    dev->common.close = fpClose;
    dev->set_notify = fpSetNotify;
    dev->pre_enroll = fpPreEnroll;
    dev->enroll = fpEnroll;
    dev->post_enroll = fpPostEnroll;
    dev->get_authenticator_id = fpGetAuthenticatorId;
    dev->cancel = fpCancel;
    dev->enumerate = fpEnumerate;
    dev->remove = fpRemove;
    dev->set_active_group = fpSetActiveGroup;
    dev->authenticate = fpAuthenticate;
    dev->reserved[0] = reinterpret_cast<void*>(&fpExtCmd);

    if (g.engine) {
        stopTouchThread();
        g.engine->deinit();
        g.engine.reset();
    }

    g.engine = std::make_unique<openui::goodix::GoodixEngine>();
    g.engine->setBoostCallback([](bool enable) { setPowerBoost(enable); });
    if (g.engine->init() != 0) {
        ALOGE("GoodixEngine::init failed");
        g.engine.reset();
        free(dev);
        return -EINVAL;
    }

    *device = &dev->common;

    g.stopFd = eventfd(0, EFD_CLOEXEC);
    if (g.stopFd < 0 || pthread_create(&g.touchThread, nullptr, touchThreadMain, nullptr) != 0) {
        ALOGE("could not start touch thread");
        return kErrThreadCreate;
    }
    g.touchThreadRunning = true;
    ALOGI("opened (clean-room GoodixEngine, no libgf_hal)");
    return 0;
}

hw_module_methods_t kMethods = {
        .open = fpOpen,
};

}  // namespace

extern "C" __attribute__((visibility("default"))) fingerprint_module_t HAL_MODULE_INFO_SYM = {
        .common =
                {
                        .tag = HARDWARE_MODULE_TAG,
                        .module_api_version = FINGERPRINT_MODULE_API_VERSION_2_1,
                        .hal_api_version = HARDWARE_HAL_API_VERSION,
                        .id = FINGERPRINT_HARDWARE_MODULE_ID,
                        .name = "OpenUI Goodix FOD fingerprint module",
                        .author = "The OpenUI Project",
                        .methods = &kMethods,
                        .dso = nullptr,
                        .reserved = {},
                },
};
