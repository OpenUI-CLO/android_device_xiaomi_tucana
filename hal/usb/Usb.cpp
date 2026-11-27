/*
 * Copyright (C) 2021 The Android Open Source Project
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

// Based on hardware/interfaces/usb/aidl/default/Usb.cpp. Changes for tucana:
// - Ports, roles and mode come from /sys/class/dual_role_usb/<port>/{mode,power_role,data_role},
//   which accept and print the strings of class-dual-role.c: mode ufp/dfp/none, power_role
//   source/sink/none and data_role host/device/none.
// - A role switch is a write to that node. The PD policy engine does the swap (or, for mode, the
//   forced CC reconnection) inside the write and returns its error: EAGAIN if PD is not in a ready
//   state, ETIMEDOUT if the swap or the reconnection does not finish. Any error is reported as
//   Status::ERROR. There is no type-c partner directory, so the wait for "-partner" is gone.
// - The uevent thread reacts to SUBSYSTEM=dual_role_usb (dual_role_instance_changed) instead of
//   DEVTYPE=typec_*.

#define LOG_TAG "android.hardware.usb-service.tucana"

#include "Usb.h"

#include <aidl/android/hardware/usb/ContaminantDetectionStatus.h>
#include <aidl/android/hardware/usb/ContaminantProtectionMode.h>
#include <aidl/android/hardware/usb/ContaminantProtectionStatus.h>
#include <aidl/android/hardware/usb/PortDataRole.h>
#include <aidl/android/hardware/usb/PortMode.h>
#include <aidl/android/hardware/usb/PortPowerRole.h>
#include <aidl/android/hardware/usb/PortRole.h>
#include <aidl/android/hardware/usb/PortStatus.h>
#include <aidl/android/hardware/usb/Status.h>
#include <aidl/android/hardware/usb/UsbDataStatus.h>
#include <android-base/file.h>
#include <android-base/strings.h>
#include <android-base/unique_fd.h>
#include <cutils/uevent.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <log/log.h>
#include <signal.h>
#include <string.h>
#include <sys/epoll.h>
#include <unistd.h>

#include <vector>

using ::android::base::ReadFileToString;
using ::android::base::Trim;
using ::android::base::unique_fd;

namespace aidl {
namespace android {
namespace hardware {
namespace usb {

constexpr char kDualRolePath[] = "/sys/class/dual_role_usb/";
constexpr char kModeNode[] = "/mode";
constexpr char kPowerRoleNode[] = "/power_role";
constexpr char kDataRoleNode[] = "/data_role";

constexpr int kUeventMsgLen = 2048;
constexpr int kUeventMaxEvents = 64;

// Set by the signal handler to stop the uevent thread
static volatile bool destroyThread;

static string readNode(const string& portName, const char* node) {
    string path = kDualRolePath + portName + node;
    string value;

    if (!ReadFileToString(path, &value)) {
        ALOGE("Cannot read %s: %s", path.c_str(), strerror(errno));
        return "";
    }
    return Trim(value);
}

static bool writeNode(const string& portName, const char* node, const string& value) {
    string path = kDualRolePath + portName + node;

    unique_fd fd(TEMP_FAILURE_RETRY(open(path.c_str(), O_WRONLY | O_CLOEXEC)));
    if (fd < 0) {
        ALOGE("Cannot open %s: %s", path.c_str(), strerror(errno));
        return false;
    }
    ssize_t written = TEMP_FAILURE_RETRY(write(fd.get(), value.c_str(), value.size()));
    if (written != static_cast<ssize_t>(value.size())) {
        ALOGE("Writing %s to %s failed: %s", value.c_str(), path.c_str(), strerror(errno));
        return false;
    }
    return true;
}

static bool getPortNames(std::vector<string>* names) {
    DIR* dp = opendir(kDualRolePath);
    if (dp == nullptr) {
        ALOGE("Cannot open %s: %s", kDualRolePath, strerror(errno));
        return false;
    }

    struct dirent* ep;
    while ((ep = readdir(dp)) != nullptr) {
        if (ep->d_name[0] == '.') continue;
        names->push_back(ep->d_name);
    }
    closedir(dp);
    return true;
}

static PortStatus getPortStatus(const string& portName) {
    PortStatus status;
    string mode = readNode(portName, kModeNode);
    string powerRole = readNode(portName, kPowerRoleNode);
    string dataRole = readNode(portName, kDataRoleNode);

    status.portName = portName;

    if (mode == "ufp")
        status.currentMode = PortMode::UFP;
    else if (mode == "dfp")
        status.currentMode = PortMode::DFP;
    else
        status.currentMode = PortMode::NONE;

    if (powerRole == "source")
        status.currentPowerRole = PortPowerRole::SOURCE;
    else if (powerRole == "sink")
        status.currentPowerRole = PortPowerRole::SINK;
    else
        status.currentPowerRole = PortPowerRole::NONE;

    if (dataRole == "host")
        status.currentDataRole = PortDataRole::HOST;
    else if (dataRole == "device")
        status.currentDataRole = PortDataRole::DEVICE;
    else
        status.currentDataRole = PortDataRole::NONE;

    // The mode (a forced CC reconnection) can always be written. PR and DR swaps need a PD
    // partner in a ready state; the kernel answers EAGAIN otherwise, which is reported as ERROR.
    bool connected = status.currentPowerRole != PortPowerRole::NONE;
    status.canChangeMode = true;
    status.canChangeDataRole = connected;
    status.canChangePowerRole = connected;
    status.supportedModes.push_back(PortMode::DRP);

    status.supportedContaminantProtectionModes.push_back(ContaminantProtectionMode::NONE);
    status.contaminantProtectionStatus = ContaminantProtectionStatus::NONE;
    status.contaminantDetectionStatus = ContaminantDetectionStatus::NOT_SUPPORTED;
    status.supportsEnableContaminantPresenceDetection = false;
    status.supportsEnableContaminantPresenceProtection = false;
    status.usbDataStatus.push_back(UsbDataStatus::ENABLED);
    status.supportsComplianceWarnings = false;

    ALOGI("%s: mode %s, power_role %s, data_role %s", portName.c_str(), mode.c_str(),
          powerRole.c_str(), dataRole.c_str());
    return status;
}

Usb::Usb() : mLock(PTHREAD_MUTEX_INITIALIZER), mRoleSwitchLock(PTHREAD_MUTEX_INITIALIZER) {}

void Usb::reportPortStatus() {
    std::vector<string> names;
    std::vector<PortStatus> ports;
    Status status = getPortNames(&names) ? Status::SUCCESS : Status::ERROR;

    for (const string& name : names) ports.push_back(getPortStatus(name));

    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret = mCallback->notifyPortStatusChange(ports, status);
        if (!ret.isOk()) ALOGE("notifyPortStatusChange error %s", ret.getDescription().c_str());
    } else {
        ALOGI("Notifying userspace skipped. Callback is NULL");
    }
    pthread_mutex_unlock(&mLock);
}

ScopedAStatus Usb::enableUsbData(const string& in_portName, bool in_enable,
                                 int64_t in_transactionId) {
    // USB data cannot be turned off on this port.
    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret = mCallback->notifyEnableUsbDataStatus(
                in_portName, true, in_enable ? Status::SUCCESS : Status::ERROR, in_transactionId);
        if (!ret.isOk())
            ALOGE("notifyEnableUsbDataStatus error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);
    reportPortStatus();

    return ScopedAStatus::ok();
}

ScopedAStatus Usb::enableUsbDataWhileDocked(const string& in_portName, int64_t in_transactionId) {
    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret = mCallback->notifyEnableUsbDataWhileDockedStatus(
                in_portName, Status::NOT_SUPPORTED, in_transactionId);
        if (!ret.isOk())
            ALOGE("notifyEnableUsbDataWhileDockedStatus error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);

    return ScopedAStatus::ok();
}

ScopedAStatus Usb::resetUsbPort(const string& in_portName, int64_t in_transactionId) {
    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret = mCallback->notifyResetUsbPortStatus(in_portName, Status::NOT_SUPPORTED,
                                                                in_transactionId);
        if (!ret.isOk()) ALOGE("notifyResetUsbPortStatus error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);

    return ScopedAStatus::ok();
}

ScopedAStatus Usb::switchRole(const string& in_portName, const PortRole& in_role,
                              int64_t in_transactionId) {
    const char* node = nullptr;
    string value;
    bool roleSwitch = false;

    switch (in_role.getTag()) {
        case PortRole::powerRole:
            node = kPowerRoleNode;
            if (in_role.get<PortRole::powerRole>() == PortPowerRole::SOURCE)
                value = "source";
            else if (in_role.get<PortRole::powerRole>() == PortPowerRole::SINK)
                value = "sink";
            break;
        case PortRole::dataRole:
            node = kDataRoleNode;
            if (in_role.get<PortRole::dataRole>() == PortDataRole::HOST)
                value = "host";
            else if (in_role.get<PortRole::dataRole>() == PortDataRole::DEVICE)
                value = "device";
            break;
        case PortRole::mode:
            node = kModeNode;
            if (in_role.get<PortRole::mode>() == PortMode::UFP)
                value = "ufp";
            else if (in_role.get<PortRole::mode>() == PortMode::DFP)
                value = "dfp";
            break;
    }

    pthread_mutex_lock(&mRoleSwitchLock);

    if (node == nullptr || value.empty() || in_portName.empty() ||
        in_portName.find('/') != string::npos) {
        ALOGE("Unsupported role switch on port '%s'", in_portName.c_str());
    } else {
        ALOGI("%s%s%s: %s", kDualRolePath, in_portName.c_str(), node, value.c_str());
        if (writeNode(in_portName, node, value)) {
            string current = readNode(in_portName, node);
            roleSwitch = current == value;
            if (!roleSwitch) ALOGE("Role switch failed: %s reads %s", node, current.c_str());
        }
    }

    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret = mCallback->notifyRoleSwitchStatus(
                in_portName, in_role, roleSwitch ? Status::SUCCESS : Status::ERROR,
                in_transactionId);
        if (!ret.isOk()) ALOGE("RoleSwitchStatus error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);
    pthread_mutex_unlock(&mRoleSwitchLock);

    return ScopedAStatus::ok();
}

ScopedAStatus Usb::limitPowerTransfer(const string& in_portName, bool /*in_limit*/,
                                      int64_t in_transactionId) {
    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr && in_transactionId >= 0) {
        ScopedAStatus ret = mCallback->notifyLimitPowerTransferStatus(
                in_portName, false, Status::NOT_SUPPORTED, in_transactionId);
        if (!ret.isOk()) ALOGE("limitPowerTransfer error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);

    return ScopedAStatus::ok();
}

ScopedAStatus Usb::queryPortStatus(int64_t in_transactionId) {
    reportPortStatus();

    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret =
                mCallback->notifyQueryPortStatus("all", Status::SUCCESS, in_transactionId);
        if (!ret.isOk()) ALOGE("notifyQueryPortStatus error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);

    return ScopedAStatus::ok();
}

ScopedAStatus Usb::enableContaminantPresenceDetection(const string& in_portName,
                                                      bool /*in_enable*/,
                                                      int64_t in_transactionId) {
    pthread_mutex_lock(&mLock);
    if (mCallback != nullptr) {
        ScopedAStatus ret = mCallback->notifyContaminantEnabledStatus(in_portName, false,
                                                                      Status::ERROR,
                                                                      in_transactionId);
        if (!ret.isOk())
            ALOGE("enableContaminantPresenceDetection error %s", ret.getDescription().c_str());
    } else {
        ALOGE("Not notifying the userspace. Callback is not set");
    }
    pthread_mutex_unlock(&mLock);

    reportPortStatus();
    return ScopedAStatus::ok();
}

static void ueventEvent(int ueventFd, Usb* usb) {
    char msg[kUeventMsgLen + 2];
    char* cp;
    int n;

    n = uevent_kernel_multicast_recv(ueventFd, msg, kUeventMsgLen);
    if (n <= 0) return;
    if (n >= kUeventMsgLen) /* overflow -- discard */
        return;

    msg[n] = '\0';
    msg[n + 1] = '\0';
    cp = msg;

    while (*cp) {
        if (!strcmp(cp, "SUBSYSTEM=dual_role_usb")) {
            usb->reportPortStatus();
            break;
        }
        /* advance to after the next \0 */
        while (*cp++) {
        }
    }
}

static void* work(void* param) {
    Usb* usb = static_cast<Usb*>(param);
    struct epoll_event ev = {};
    int epollFd = -1;

    int ueventFd = uevent_open_socket(kUeventMaxEvents * kUeventMsgLen, true);
    if (ueventFd < 0) {
        ALOGE("uevent_open_socket failed");
        return nullptr;
    }
    fcntl(ueventFd, F_SETFL, O_NONBLOCK);

    epollFd = epoll_create1(EPOLL_CLOEXEC);
    if (epollFd == -1) {
        ALOGE("epoll_create1 failed; errno=%d", errno);
        goto error;
    }

    ev.events = EPOLLIN;
    if (epoll_ctl(epollFd, EPOLL_CTL_ADD, ueventFd, &ev) == -1) {
        ALOGE("epoll_ctl failed; errno=%d", errno);
        goto error;
    }

    while (!destroyThread) {
        struct epoll_event events[kUeventMaxEvents];
        int nevents = epoll_wait(epollFd, events, kUeventMaxEvents, -1);
        if (nevents == -1) {
            if (errno == EINTR) continue;
            ALOGE("usb epoll_wait failed; errno=%d", errno);
            break;
        }
        for (int i = 0; i < nevents; ++i) ueventEvent(ueventFd, usb);
    }

    ALOGI("exiting worker thread");
error:
    close(ueventFd);
    if (epollFd >= 0) close(epollFd);

    return nullptr;
}

static void sighandler(int sig) {
    if (sig == SIGUSR1) {
        destroyThread = true;
        ALOGI("destroy set");
        return;
    }
    signal(SIGUSR1, sighandler);
}

ScopedAStatus Usb::setCallback(const shared_ptr<IUsbCallback>& in_callback) {
    pthread_mutex_lock(&mLock);
    if ((mCallback == nullptr && in_callback == nullptr) ||
        (mCallback != nullptr && in_callback != nullptr)) {
        mCallback = in_callback;
        pthread_mutex_unlock(&mLock);
        return ScopedAStatus::ok();
    }

    mCallback = in_callback;
    ALOGI("registering callback");

    if (mCallback == nullptr) {
        if (!pthread_kill(mPoll, SIGUSR1)) {
            pthread_join(mPoll, nullptr);
            ALOGI("pthread destroyed");
        }
        pthread_mutex_unlock(&mLock);
        return ScopedAStatus::ok();
    }

    destroyThread = false;
    signal(SIGUSR1, sighandler);

    // Create the uevent thread when the callback goes from NULL to a value.
    if (pthread_create(&mPoll, nullptr, work, this)) {
        ALOGE("pthread creation failed %d", errno);
        mCallback = nullptr;
    }

    pthread_mutex_unlock(&mLock);
    return ScopedAStatus::ok();
}

}  // namespace usb
}  // namespace hardware
}  // namespace android
}  // namespace aidl
