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

#define LOG_TAG "android.hardware.health-service.tucana"

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android/binder_interface_utils.h>
#include <fcntl.h>
#include <health-impl/ChargerUtils.h>
#include <health-impl/Health.h>
#include <health/utils.h>
#include <unistd.h>

#include <climits>
#include <cstdio>
#include <string>
#include <string_view>
#include <vector>

namespace {

using ::aidl::android::hardware::health::BatteryChargingPolicy;
using ::aidl::android::hardware::health::BatteryChargingState;
using ::aidl::android::hardware::health::BatteryStatus;
using ::aidl::android::hardware::health::DiskStats;
using ::aidl::android::hardware::health::HalHealthLoop;
using ::aidl::android::hardware::health::Health;
using ::aidl::android::hardware::health::HealthInfo;
using ::aidl::android::hardware::health::StorageInfo;
using ::aidl::android::hardware::health::charger::ChargerCallback;
using ::aidl::android::hardware::health::charger::ChargerModeMain;
using ::ndk::ScopedAStatus;

constexpr const char* kInstanceName = "default";
constexpr std::string_view kChargerArg{"--charger"};
constexpr const char* kBatteryCapacityPath = "/sys/class/power_supply/battery/capacity";
constexpr const char* kUfsHealthDir = "/sys/devices/platform/soc/1d84000.ufshc/health_descriptor/";
constexpr const char* kDiskStatPath = "/sys/block/sda/stat";

int32_t negateMicroamps(int32_t ua) {
    if (ua == INT32_MIN) return INT32_MAX;
    return -ua;
}

// Wait briefly for the Qualcomm QG fuel gauge to expose a readable battery/capacity node.
void waitForBatteryCapacity() {
    constexpr int kMaxRetries = 75;  // 7.5 s
    for (int i = 0; i < kMaxRetries; ++i) {
        int fd = open(kBatteryCapacityPath, O_RDONLY | O_CLOEXEC);
        if (fd >= 0) {
            char buf[8];
            ssize_t n = read(fd, buf, sizeof(buf));
            close(fd);
            if (n > 0) {
                if (i > 0) {
                    LOG(INFO) << "battery/capacity ready after " << i << " retries";
                }
                return;
            }
        }
        usleep(100000);
    }
    LOG(WARNING) << "Timed out waiting for " << kBatteryCapacityPath;
}

bool readHexByte(const std::string& path, int32_t* out) {
    std::string raw;
    if (!android::base::ReadFileToString(path, &raw)) return false;
    raw = android::base::Trim(raw);
    uint32_t val = 0;
    if (!android::base::ParseUint(raw, &val)) return false;
    *out = static_cast<int32_t>(val);
    return true;
}

class TucanaHealth : public Health {
  public:
    TucanaHealth(std::string_view instance_name, std::unique_ptr<struct healthd_config>&& config)
        : Health(instance_name, std::move(config)) {}

    ScopedAStatus getCurrentNowMicroamps(int32_t* out) override {
        ScopedAStatus st = Health::getCurrentNowMicroamps(out);
        if (st.isOk() && out != nullptr) {
            // Qualcomm pm6150_charger/qg reports negative current while charging;
            // Android IHealth specifies positive = charging, negative = discharging.
            *out = negateMicroamps(*out);
        }
        return st;
    }

    ScopedAStatus getCurrentAverageMicroamps(int32_t* out) override {
        ScopedAStatus st = Health::getCurrentAverageMicroamps(out);
        if (st.isOk() && out != nullptr) {
            *out = negateMicroamps(*out);
        }
        return st;
    }

    ScopedAStatus getChargingPolicy(BatteryChargingPolicy* out) override {
        if (out != nullptr) {
            *out = BatteryChargingPolicy::DEFAULT;
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus getStorageInfo(std::vector<StorageInfo>* out) override {
        out->clear();
        StorageInfo info{};
        bool okEol = readHexByte(std::string(kUfsHealthDir) + "eol_info", &info.eol);
        bool okA = readHexByte(std::string(kUfsHealthDir) + "life_time_estimation_a",
                               &info.lifetimeA);
        bool okB = readHexByte(std::string(kUfsHealthDir) + "life_time_estimation_b",
                               &info.lifetimeB);
        if (okEol || okA || okB) {
            info.version = "ufs";
            out->push_back(std::move(info));
        }
        return ScopedAStatus::ok();
    }

    ScopedAStatus getDiskStats(std::vector<DiskStats>* out) override {
        out->clear();
        std::string raw;
        if (!android::base::ReadFileToString(kDiskStatPath, &raw)) {
            return ScopedAStatus::ok();
        }
        DiskStats stats{};
        unsigned long long reads = 0, readMerges = 0, readSectors = 0, readTicks = 0;
        unsigned long long writes = 0, writeMerges = 0, writeSectors = 0, writeTicks = 0;
        unsigned long long ioInFlight = 0, ioTicks = 0, ioInQueue = 0;
        if (std::sscanf(raw.c_str(), "%llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu",
                        &reads, &readMerges, &readSectors, &readTicks, &writes, &writeMerges,
                        &writeSectors, &writeTicks, &ioInFlight, &ioTicks, &ioInQueue) == 11) {
            stats.reads = static_cast<int64_t>(reads);
            stats.readMerges = static_cast<int64_t>(readMerges);
            stats.readSectors = static_cast<int64_t>(readSectors);
            stats.readTicks = static_cast<int64_t>(readTicks);
            stats.writes = static_cast<int64_t>(writes);
            stats.writeMerges = static_cast<int64_t>(writeMerges);
            stats.writeSectors = static_cast<int64_t>(writeSectors);
            stats.writeTicks = static_cast<int64_t>(writeTicks);
            stats.ioInFlight = static_cast<int64_t>(ioInFlight);
            stats.ioTicks = static_cast<int64_t>(ioTicks);
            stats.ioInQueue = static_cast<int64_t>(ioInQueue);
            out->push_back(std::move(stats));
        }
        return ScopedAStatus::ok();
    }

  protected:
    void UpdateHealthInfo(HealthInfo* info) override {
        if (info == nullptr) return;
        info->batteryCurrentMicroamps = negateMicroamps(info->batteryCurrentMicroamps);
        if (info->batteryCurrentAverageMicroamps != 0) {
            info->batteryCurrentAverageMicroamps =
                    negateMicroamps(info->batteryCurrentAverageMicroamps);
        }
        info->chargingState = BatteryChargingState::NORMAL;
        info->chargingPolicy = BatteryChargingPolicy::DEFAULT;
    }
};

}  // namespace

int main(int argc, char** argv) {
    waitForBatteryCapacity();

    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder = ndk::SharedRefBase::make<TucanaHealth>(kInstanceName, std::move(config));

    if (argc >= 2 && argv[1] == kChargerArg) {
        return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));
    }

    LOG(INFO) << "Starting OpenUI health HAL.";
    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
