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

// Legacy fingerprint_device_t module for the Goodix optical sensor of tucana, opened by the AIDL
// HAL in ../Fingerprint.cpp. It forwards the HAL calls to the prebuilt libgf_hal, which talks to
// the gftuc TA, and does three things of its own:
// - watches the touch panel for the FOD key and posts finger down/up events to libgf_hal;
// - passes the sensor position (or the press position) to libgf_hal before a capture;
// - handles the Xiaomi extension command in reserved[0] that reports the FOD illumination.
// Written from the observed behaviour of the module shipped with MIUI 13.

#define LOG_TAG "OpenUIGoodixFod"

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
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
#include <mutex>
#include <new>

#include <cutils/properties.h>
#include <hardware/fingerprint.h>
#include <hardware/hardware.h>
#include <log/log.h>

#include "goodix_hal_abi.h"

// Names of the touch panel input devices that report the FOD key. Exported like in the prebuilt.
__attribute__((visibility("default"))) const char* TP_VENDOR_LIST[3] = {"fts", "fts_ts", "goodix_ts"};

namespace {

using goodix::CustomizedFingerprintCore;
using goodix::DelmarSensor;
using goodix::EventCenter;

constexpr const char* kVendorProp = "persist.vendor.sys.fp.vendor";
constexpr const char* kInputDir = "/dev/input";
constexpr uint16_t kKeyFod = 0x152;  // reported by the touch driver while a finger is on the sensor
constexpr int kModeIdle = 0;
constexpr int kModeEnroll = 1;
constexpr int kModeAuthenticate = 2;
constexpr int32_t kExtCmdIllumination = 10;
constexpr int32_t kExtCmdSavedLayer = 11;
constexpr int kAcquiredIlluminationReady = FINGERPRINT_ACQUIRED_VENDOR_BASE + 20;
constexpr int kAcquiredSavedLayer = FINGERPRINT_ACQUIRED_VENDOR_BASE + 19;
constexpr int kPerfLockMs = 600;
constexpr int kMaxSensors = 4;
constexpr int kConfigWords = 5;
constexpr int kErrNoTouchDevice = 1080;
constexpr int kErrThreadCreate = 1017;

template <typename T>
T field(const void* base, size_t off) {
    T v;
    std::memcpy(&v, static_cast<const uint8_t*>(base) + off, sizeof(v));
    return v;
}

void setByte(void* base, size_t off, uint8_t v) {
    static_cast<uint8_t*>(base)[off] = v;
}

struct State {
    goodix::HalContextExt* ctx = nullptr;
    std::atomic<fingerprint_notify_t> notify{nullptr};
    std::mutex configLock;
    int32_t config[kMaxSensors * kConfigWords] = {};
    std::atomic<int> mode{kModeIdle};
    std::atomic<int32_t> touchX{0};
    std::atomic<int32_t> touchY{0};
    pthread_t touchThread{};
    bool touchThreadRunning = false;
    int stopFd = -1;
};

State g;

CustomizedFingerprintCore* core() {
    return field<CustomizedFingerprintCore*>(g.ctx, goodix::kContextCore);
}
DelmarSensor* sensor() {
    return field<DelmarSensor*>(g.ctx, goodix::kContextSensor);
}
EventCenter* events() {
    return field<EventCenter*>(g.ctx, goodix::kContextEvents);
}
int32_t sensorCount() {
    return field<int32_t>(sensor(), goodix::kSensorCount);
}

bool ready(const char* what) {
    if (g.ctx) return true;
    ALOGE("%s: no device", what);
    return false;
}

template <typename F>
auto withClientCancel(F f) {
    CustomizedFingerprintCore* c = core();
    c->setClientCancel(true);
    auto r = f(c);
    c->setClientCancel(false);
    return r;
}

// Reads the sensor position from libgf_hal (getSensorLocations in the prebuilt module).
void refreshSensorConfig() {
    DelmarSensor* s = sensor();
    int32_t n = sensorCount();
    if (n < 0) n = 0;
    if (n > kMaxSensors) {
        ALOGW("%d sensors, reading only %d", n, kMaxSensors);
        n = kMaxSensors;
    }
    auto* provider = field<goodix::SensorConfigProvider*>(s, goodix::kSensorConfigProvider);
    std::lock_guard<std::mutex> lock(g.configLock);
    provider->getConfig(reinterpret_cast<goodix::GoodixSensorConfig*>(g.config), n);
    ALOGD("sensor center=(%d,%d) radius=%d", g.config[0], g.config[1], g.config[2]);
}

// Passes the press position, or the sensor center, to libgf_hal (calculateSensorInfo). Only the
// single-sensor layout is reproduced; tucana has one sensor.
void sendCoordinates() {
    gf_delmar_coordinate_info_t info{};
    {
        std::lock_guard<std::mutex> lock(g.configLock);
        info.center_x = g.config[0];
        info.center_y = g.config[1];
        info.config4 = g.config[4];
        info.radius = g.config[2];
    }
    const int32_t x = g.touchX.load();
    const int32_t y = g.touchY.load();
    if (x >= 1 && y > 0) {
        info.touch_x = x;
        info.touch_y = y;
    } else {
        ALOGD("no press position, sending the sensor center");
        info.touch_x = info.center_x;
        info.touch_y = info.center_y;
    }
    sensor()->setCoordinateInfo(&info);
}

void onFingerDown() {
    const int mode = g.mode.load();
    if (mode != kModeEnroll && mode != kModeAuthenticate) return;
    xiaomi_perf_lock_acquire(kPerfLockMs);
    sendCoordinates();
    sensor()->updateSensorPriority();
    events()->postEvent(GF_EVENT_FINGER_DOWN);
}

void onFingerUp() {
    g.touchX = 0;
    g.touchY = 0;
    events()->postEvent(GF_EVENT_FINGER_UP);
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
        if (fd < 0) {
            ALOGW("open %s failed: %s", path, std::strerror(errno));
            continue;
        }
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
    int fd = open(path, O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) ALOGE("open %s failed: %s", path, std::strerror(errno));
    return fd;
}

void handleEvent(const input_event& ev, int32_t count) {
    if (ev.type == EV_KEY && ev.code == kKeyFod) {
        if (ev.value == 1) {
            ALOGD("finger down");
            if (count == 1) onFingerDown();
        } else if (ev.value == 0) {
            ALOGD("finger up");
            onFingerUp();
        }
    } else if (ev.type == EV_ABS && ev.value != 0) {
        if (ev.code == ABS_MT_POSITION_X) {
            g.touchX = ev.value;
        } else if (ev.code == ABS_MT_POSITION_Y) {
            g.touchY = ev.value;
        }
    }
    // With four sensors the prebuilt starts a capture once the press position is known; with one,
    // on the FOD key. With any other count it never starts one from here.
    if (count == 4 && g.touchX.load() >= 1 && g.touchY.load() > 0) onFingerDown();
}

void* touchThreadMain(void*) {
    const int32_t count = sensorCount();
    refreshSensorConfig();
    const int fd = openTouchPanel();
    if (fd < 0) {
        ALOGE("no touch panel input device (error %d)", kErrNoTouchDevice);
        return nullptr;
    }
    pollfd fds[2] = {{fd, POLLIN, 0}, {g.stopFd, POLLIN, 0}};
    for (;;) {
        if (poll(fds, 2, -1) < 0) {
            if (errno == EINTR) continue;
            ALOGE("poll failed: %s", std::strerror(errno));
            break;
        }
        if (fds[1].revents) break;
        if (fds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
            ALOGE("touch device closed");
            break;
        }
        input_event ev;
        while (read(fd, &ev, sizeof(ev)) == static_cast<ssize_t>(sizeof(ev))) handleEvent(ev, count);
    }
    close(fd);
    return nullptr;
}

void stopTouchThread() {
    if (g.touchThreadRunning) {
        const uint64_t one = 1;
        if (write(g.stopFd, &one, sizeof(one)) != static_cast<ssize_t>(sizeof(one))) {
            ALOGW("could not signal the touch thread: %s", std::strerror(errno));
        }
        pthread_join(g.touchThread, nullptr);
        g.touchThreadRunning = false;
    }
    if (g.stopFd >= 0) {
        close(g.stopFd);
        g.stopFd = -1;
    }
}

void notifyTrampoline(const gf_fingerprint_msg* msg) {
    fingerprint_notify_t n = g.notify.load();
    if (n) n(reinterpret_cast<const fingerprint_msg_t*>(msg));
}

void notifyAcquired(fingerprint_device_t* dev, int info) {
    fingerprint_msg_t msg{};
    msg.type = FINGERPRINT_ACQUIRED;
    msg.data.acquired.acquired_info = static_cast<fingerprint_acquired_info_t>(info);
    if (dev->notify) dev->notify(&msg);
}

int fpClose(hw_device_t* dev) {
    if (!dev || !g.ctx) {
        ALOGE("close: no device");
        return -1;
    }
    stopTouchThread();
    g.ctx->deinit();
    free(dev);
    delete g.ctx;
    g.ctx = nullptr;
    return 0;
}

int fpSetNotify(fingerprint_device* dev, fingerprint_notify_t notify) {
    dev->notify = notify;
    g.notify = notify;
    if (!ready("set_notify")) return -ENODEV;
    core()->setNotify(&notifyTrampoline);
    return 0;
}

uint64_t fpPreEnroll(fingerprint_device*) {
    if (!ready("pre_enroll")) return 0;
    refreshSensorConfig();
    return core()->preEnroll();
}

int fpEnroll(fingerprint_device*, const hw_auth_token_t* hat, uint32_t gid, uint32_t timeoutSec) {
    if (!ready("enroll")) return -ENODEV;
    g.mode = kModeEnroll;
    return core()->enroll(hat, gid, timeoutSec);
}

int fpPostEnroll(fingerprint_device*) {
    if (!ready("post_enroll")) return -ENODEV;
    return core()->postEnroll();
}

uint64_t fpGetAuthenticatorId(fingerprint_device*) {
    if (!ready("get_authenticator_id")) return 0;
    return withClientCancel([](CustomizedFingerprintCore* c) { return c->getAuthenticatorId(); });
}

int fpCancel(fingerprint_device*) {
    if (!ready("cancel")) return -ENODEV;
    g.mode = kModeIdle;
    setByte(sensor(), goodix::kSensorCancelByte, 0);
    const int r = withClientCancel([](CustomizedFingerprintCore* c) { return c->cancel(true); });
    xiaomi_perf_lock_release();
    return r;
}

int fpEnumerate(fingerprint_device*) {
    if (!ready("enumerate")) return -ENODEV;
    return withClientCancel([](CustomizedFingerprintCore* c) { return c->enumerate(); });
}

int fpRemove(fingerprint_device*, uint32_t gid, uint32_t fid) {
    if (!ready("remove")) return -ENODEV;
    return withClientCancel([gid, fid](CustomizedFingerprintCore* c) { return c->remove(gid, fid); });
}

int fpSetActiveGroup(fingerprint_device*, uint32_t gid, const char* path) {
    if (!ready("set_active_group")) return -ENODEV;
    return withClientCancel(
            [gid, path](CustomizedFingerprintCore* c) { return c->setActiveGroup(gid, path); });
}

int fpAuthenticate(fingerprint_device*, uint64_t operationId, uint32_t gid) {
    if (!ready("authenticate")) return -ENODEV;
    refreshSensorConfig();
    g.mode = kModeAuthenticate;
    return core()->authenticate(static_cast<unsigned long>(operationId), gid);
}

// Xiaomi extension in reserved[0]; the AIDL HAL sends command 10 with 1 or 0.
int fpExtCmd(fingerprint_device* dev, int32_t cmd, int32_t param) {
    ALOGD("extCmd cmd=%d param=%d", cmd, param);
    if (!ready("extCmd")) return -ENODEV;
    const uint8_t c = static_cast<uint8_t>(cmd);
    if (c == kExtCmdIllumination) {
        ALOGD("illumination %d, press at (%d,%d)", param, g.touchX.load(), g.touchY.load());
        uint8_t state = static_cast<uint8_t>(param);
        DelmarSensor* s = sensor();
        if (state == 0) {
            s->clearSensorUIReady();
            return 0;
        }
        if (state == 3 || state == 4) state--;  // the prebuilt maps 3 and 4 to 2 and 3 first
        setByte(s, goodix::kSensorUiState, static_cast<uint8_t>(state - 1));
        sendCoordinates();
        s->setSensorUIReady();
        notifyAcquired(dev, kAcquiredIlluminationReady);
    } else if (c == kExtCmdSavedLayer) {
        ALOGD("saved layer before lock");
        notifyAcquired(dev, kAcquiredSavedLayer);
    }
    return 0;
}

goodix::HalContextExt* newContext() {
    return new (::operator new(goodix::kHalContextExtSize)) goodix::HalContextExt();
}

int fpOpen(const hw_module_t* module, const char* /*id*/, hw_device_t** device) {
    if (!device) {
        ALOGE("NULL device on open");
        return -EINVAL;
    }
    char vendor[PROPERTY_VALUE_MAX] = {};
    if (property_get(kVendorProp, vendor, "") <= 0) {
        ALOGW("open: %s is not set yet", kVendorProp);
    } else if (std::strcmp(vendor, "fpc_fod") == 0) {
        // FPC sensor: like the prebuilt, register the Goodix daemon service that the VINTF
        // manifest declares, without initialising the context, and refuse to open.
        goodix::registerService(newContext());
        return -1;
    }

    auto* dev = static_cast<fingerprint_device_t*>(calloc(1, sizeof(fingerprint_device_t)));
    if (!dev) {
        ALOGE("out of memory");
        return -EINVAL;
    }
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

    if (g.ctx) {
        stopTouchThread();
        delete g.ctx;
        g.ctx = nullptr;
    }
    g.ctx = newContext();
    if (g.ctx->init() != 0) {
        ALOGE("HalContextExt::init failed");
        free(dev);
        delete g.ctx;
        g.ctx = nullptr;
        return -EINVAL;
    }
    goodix::registerService(g.ctx);
    *device = &dev->common;

    xiaomi_perf_lock_init();
    g.stopFd = eventfd(0, EFD_CLOEXEC);
    if (g.stopFd < 0 || pthread_create(&g.touchThread, nullptr, touchThreadMain, nullptr) != 0) {
        ALOGE("could not start the touch thread");
        return kErrThreadCreate;
    }
    g.touchThreadRunning = true;
    ALOGI("opened");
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
