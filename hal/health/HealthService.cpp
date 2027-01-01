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
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <android/binder_interface_utils.h>
#include <fcntl.h>
#include <health-impl/ChargerUtils.h>
#include <health-impl/Health.h>
#include <health/utils.h>
#include <unistd.h>

#include <atomic>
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
constexpr const char* kUsbRealTypePath = "/sys/class/power_supply/usb/real_type";
constexpr const char* kUsbPdActivePath = "/sys/class/power_supply/usb/pd_active";
constexpr const char* kUsbPdVoltageMaxPath = "/sys/class/power_supply/usb/pd_voltage_max";
constexpr const char* kUsbPdCurrentMaxPath = "/sys/class/power_supply/usb/pd_current_max";
constexpr const char* kCpChargingEnabledPath =
        "/sys/class/power_supply/bq2597x-standalone/charging_enabled";
constexpr const char* kChargingEnabledPath = "/sys/class/power_supply/battery/charging_enabled";
constexpr const char* kSlowlyChargingPath = "/sys/class/power_supply/battery/slowly_charging";
// The battery charges below this level whatever the policy is.
constexpr int32_t kMinHoldLevel = 10;
constexpr const char* kUfsHealthDir = "/sys/devices/platform/soc/1d84000.ufshc/health_descriptor/";
constexpr const char* kDiskStatPath = "/sys/block/sda/stat";
constexpr const char* kBatteryAuthenticPath = "/sys/class/power_supply/bms/authentic";
constexpr const char* kUnverifiedFullCurrentPath =
        "/sys/class/power_supply/battery/unverified_full_current";
constexpr const char* kUnverifiedFastChargeProp = "vendor.openui.battery.unverified_fast_charge";

bool readIntFile(const char* path, int32_t* out) {
    std::string raw;
    if (!android::base::ReadFileToString(path, &raw)) return false;
    return android::base::ParseInt(android::base::Trim(raw), out);
}

void writeFlag(const char* path, bool on) {
    if (!android::base::WriteStringToFile(on ? "1" : "0", path)) {
        PLOG(ERROR) << "Cannot write " << path;
    }
}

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
    TucanaHealth(std::string_view instance_name, std::unique_ptr<struct healthd_config>&& config,
                 bool charger_mode)
        : Health(instance_name, std::move(config)), charger_mode_(charger_mode) {}

    void OnHealthInfoChanged(const HealthInfo& info) override {
        if (!charger_mode_) publishUnverifiedFastCharge();
        Health::OnHealthInfoChanged(info);
    }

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
            *out = policy_.load();
        }
        return ScopedAStatus::ok();
    }

    // LONG_LIFE stops charging and leaves the phone running from the charger.
    ScopedAStatus setChargingPolicy(BatteryChargingPolicy policy) override {
        if (policy != BatteryChargingPolicy::DEFAULT &&
            policy != BatteryChargingPolicy::LONG_LIFE) {
            return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        }
        if (policy_.exchange(policy) != policy) {
            LOG(INFO) << "Charging policy: " << toString(policy);
        }
        return update();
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
        const bool powered =
                info->chargerAcOnline || info->chargerUsbOnline || info->chargerWirelessOnline;
        const bool hold = !charger_mode_ && policy_.load() == BatteryChargingPolicy::LONG_LIFE &&
                          info->batteryLevel >= kMinHoldLevel;
        if (!charger_mode_) applyHold(hold);
        info->chargingState = hold && powered ? BatteryChargingState::LONG_LIFE
                                              : BatteryChargingState::NORMAL;
        info->chargingPolicy = policy_.load();

        // Enrich max charging wattage for Qualcomm QC3/3.5, USB-PD, and BQ25970 PPS charge pump
        // (libhealthd does not recognize USB_HVDCP_3 / USB_HVDCP_3P5 power supply types).
        if (info->batteryStatus == BatteryStatus::CHARGING ||
            info->batteryStatus == BatteryStatus::FULL) {
            int32_t cpEnabled = 0;
            int32_t pdActive = 0;
            readIntFile(kCpChargingEnabledPath, &cpEnabled);
            readIntFile(kUsbPdActivePath, &pdActive);

            std::string realType;
            if (android::base::ReadFileToString(kUsbRealTypePath, &realType)) {
                realType = android::base::Trim(realType);
            }

            if (cpEnabled == 1 && pdActive == 2) {
                // Xiaomi / standard USB-PD PPS 2:1 charge pump active (25-30 W)
                info->chargerAcOnline = true;
                info->maxChargingVoltageMicrovolts = 10000000;
                info->maxChargingCurrentMicroamps = 3000000;
            } else if (cpEnabled == 1 || realType == "USB_HVDCP_3" ||
                       realType == "USB_HVDCP_3P5" || realType == "USB_HVDCP" ||
                       realType == "USB_PD") {
                // QC2/3 or fixed USB-PD fast charge (15-18 W)
                info->chargerAcOnline = true;
                info->maxChargingVoltageMicrovolts = 9000000;
                info->maxChargingCurrentMicroamps = 2000000;
                // The contract may be smaller, down to 5 V. PPS changes its values all the time,
                // so they do not tell the maximum.
                int32_t pdUv = 0;
                int32_t pdUa = 0;
                if (pdActive == 1 && readIntFile(kUsbPdVoltageMaxPath, &pdUv) &&
                    readIntFile(kUsbPdCurrentMaxPath, &pdUa) && pdUv > 0 && pdUa > 0) {
                    info->maxChargingVoltageMicrovolts = pdUv;
                    info->maxChargingCurrentMicroamps = pdUa;
                }
            }
        }
    }

  private:
    void applyHold(bool hold) {
        // "Slow charging" makes the charge pump of fast charging, which feeds the battery directly,
        // give way to the main charger. The kernel clears it when the charger is unplugged.
        int32_t slow = 0;
        if (readIntFile(kSlowlyChargingPath, &slow) && (slow != 0) != hold) {
            writeFlag(kSlowlyChargingPath, hold);
        }
        if (held_.exchange(hold) != hold) writeFlag(kChargingEnabledPath, !hold);
    }

    // Tells Settings whether the fast charging switch for unverified batteries applies. The kernel
    // gives no result until it has checked the battery, and a failed check is retried, so this may
    // go from true to false later. No result counts as false.
    void publishUnverifiedFastCharge() {
        int32_t authentic = 0;
        int32_t fullCurrent = 0;
        const char* value = readIntFile(kBatteryAuthenticPath, &authentic) && authentic == 0 &&
                                            readIntFile(kUnverifiedFullCurrentPath, &fullCurrent)
                                    ? "true"
                                    : "false";
        if (unverified_fast_charge_ == value) return;
        if (android::base::SetProperty(kUnverifiedFastChargeProp, value)) {
            unverified_fast_charge_ = value;
        }
    }

    const bool charger_mode_;
    std::atomic<BatteryChargingPolicy> policy_{BatteryChargingPolicy::DEFAULT};
    // A previous instance may have left it stopped: the first update always writes it.
    std::atomic<bool> held_{true};
    std::string unverified_fast_charge_;
};

}  // namespace

int main(int argc, char** argv) {
    waitForBatteryCapacity();

    const bool chargerMode = argc >= 2 && argv[1] == kChargerArg;
    auto config = std::make_unique<healthd_config>();
    ::android::hardware::health::InitHealthdConfig(config.get());
    auto binder =
            ndk::SharedRefBase::make<TucanaHealth>(kInstanceName, std::move(config), chargerMode);

    if (chargerMode) {
        return ChargerModeMain(binder, std::make_shared<ChargerCallback>(binder));
    }

    LOG(INFO) << "Starting OpenUI health HAL.";
    auto hal_health_loop = std::make_shared<HalHealthLoop>(binder, binder);
    return hal_health_loop->StartLoop();
}
