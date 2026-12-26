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

#define LOG_TAG "OpenUIGoodixDev"

#include "GoodixDevice.h"

#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <linux/netlink.h>
#include <log/log.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace openui::goodix {

namespace {

constexpr const char* kDevicePath = "/dev/goodix_fp";
constexpr uint8_t kDefaultNetlinkRoute = 25;

// Matches drivers/input/fingerprint/goodix_fod/gf_spi.h.
constexpr unsigned long kIocInit = _IOR('g', 0, uint8_t);
constexpr unsigned long kIocExit = _IO('g', 1);
constexpr unsigned long kIocReset = _IO('g', 2);
constexpr unsigned long kIocEnableIrq = _IO('g', 3);
constexpr unsigned long kIocDisableIrq = _IO('g', 4);
constexpr unsigned long kIocEnablePower = _IO('g', 7);
constexpr unsigned long kIocDisablePower = _IO('g', 8);

}  // namespace

GoodixDevice::~GoodixDevice() {
    close();
}

int GoodixDevice::open() {
    if (mFd >= 0) return 0;
    for (int attempt = 0; attempt < 5; ++attempt) {
        mFd = ::open(kDevicePath, O_RDWR | O_CLOEXEC);
        if (mFd >= 0) return 0;
        ALOGW("open(%s) failed (%s), retry %d", kDevicePath, std::strerror(errno), attempt);
        usleep(50000);
    }
    ALOGE("Failed to open %s: %s", kDevicePath, std::strerror(errno));
    return -errno;
}

int GoodixDevice::enable(NetlinkCallback cb) {
    if (mFd < 0) return -ENODEV;

    uint8_t route = kDefaultNetlinkRoute;
    if (ioctl(mFd, kIocInit, &route) != 0) {
        ALOGE("GF_IOC_INIT failed: %s", std::strerror(errno));
        return -errno;
    }
    if (route == 0) route = kDefaultNetlinkRoute;
    ALOGI("GF_IOC_INIT succeeded, netlink route=%u", route);

    mStopFd = eventfd(0, EFD_CLOEXEC);
    if (mStopFd < 0) return -errno;

    mNlFd = socket(AF_NETLINK, SOCK_RAW | SOCK_CLOEXEC, route);
    if (mNlFd < 0) {
        ALOGW("socket(AF_NETLINK, %u) failed: %s", route, std::strerror(errno));
    } else {
        sockaddr_nl src{};
        src.nl_family = AF_NETLINK;
        src.nl_pid = static_cast<uint32_t>(getpid());
        src.nl_groups = 0;
        if (bind(mNlFd, reinterpret_cast<sockaddr*>(&src), sizeof(src)) != 0) {
            ALOGW("netlink bind failed: %s", std::strerror(errno));
            ::close(mNlFd);
            mNlFd = -1;
        } else {
            // Register our PID with gf_spi's nl_data_ready().
            struct {
                nlmsghdr hdr;
                char payload[8];
            } reg{};
            reg.hdr.nlmsg_len = NLMSG_SPACE(sizeof(reg.payload));
            reg.hdr.nlmsg_pid = static_cast<uint32_t>(getpid());
            std::memcpy(reg.payload, "openui", 6);
            sockaddr_nl dst{};
            dst.nl_family = AF_NETLINK;
            (void)sendto(mNlFd, &reg, reg.hdr.nlmsg_len, 0,
                         reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
            mNlThread = std::thread(&GoodixDevice::netlinkLoop, this, route, std::move(cb));
        }
    }

    enableIrq();
    return 0;
}

void GoodixDevice::disable() {
    if (mNlThread.joinable()) {
        if (mStopFd >= 0) {
            const uint64_t one = 1;
            (void)write(mStopFd, &one, sizeof(one));
        }
        mNlThread.join();
    }
    if (mNlFd >= 0) {
        ::close(mNlFd);
        mNlFd = -1;
    }
    if (mStopFd >= 0) {
        ::close(mStopFd);
        mStopFd = -1;
    }
    if (mFd >= 0) {
        disableIrq();
        (void)ioctl(mFd, kIocExit);
    }
}

void GoodixDevice::close() {
    disable();
    if (mFd >= 0) {
        ::close(mFd);
        mFd = -1;
    }
}

int GoodixDevice::reset() {
    return (mFd >= 0) ? ioctl(mFd, kIocReset) : -ENODEV;
}

int GoodixDevice::enableIrq() {
    return (mFd >= 0) ? ioctl(mFd, kIocEnableIrq) : -ENODEV;
}

int GoodixDevice::disableIrq() {
    return (mFd >= 0) ? ioctl(mFd, kIocDisableIrq) : -ENODEV;
}

int GoodixDevice::enablePower() {
    return (mFd >= 0) ? ioctl(mFd, kIocEnablePower) : -ENODEV;
}

int GoodixDevice::disablePower() {
    return (mFd >= 0) ? ioctl(mFd, kIocDisablePower) : -ENODEV;
}

void GoodixDevice::netlinkLoop(uint8_t route, NetlinkCallback cb) {
    ALOGI("Netlink listener started (route=%u)", route);
    pollfd fds[2] = {
            {mNlFd, POLLIN, 0},
            {mStopFd, POLLIN, 0},
    };
    uint8_t buf[256];
    for (;;) {
        const int rc = poll(fds, 2, -1);
        if (rc < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (fds[1].revents) break;
        if (fds[0].revents & POLLIN) {
            const ssize_t n = recv(mNlFd, buf, sizeof(buf), 0);
            if (n >= static_cast<ssize_t>(sizeof(nlmsghdr) + 1)) {
                const auto* nlh = reinterpret_cast<const nlmsghdr*>(buf);
                const uint8_t msg = *static_cast<const uint8_t*>(NLMSG_DATA(nlh));
                if (cb) cb(msg);
            }
        }
    }
}

}  // namespace openui::goodix
