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

#pragma once

#include <cstdint>
#include <functional>
#include <thread>

namespace openui::goodix {

// Kernel driver interface for /dev/goodix_fp ioctls and netlink protocol 25 events.
class GoodixDevice {
  public:
    using NetlinkCallback = std::function<void(uint8_t msg)>;

    GoodixDevice() = default;
    ~GoodixDevice();

    GoodixDevice(const GoodixDevice&) = delete;
    GoodixDevice& operator=(const GoodixDevice&) = delete;

    int open();
    int enable(NetlinkCallback cb);
    void disable();
    void close();

    int reset();
    int enableIrq();
    int disableIrq();
    int enablePower();
    int disablePower();

  private:
    void netlinkLoop(uint8_t route, NetlinkCallback cb);

    int mFd = -1;
    int mNlFd = -1;
    int mStopFd = -1;
    std::thread mNlThread;
};

}  // namespace openui::goodix
