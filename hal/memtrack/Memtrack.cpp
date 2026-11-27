/*
 * Copyright (C) 2013 The Android Open Source Project
 * Copyright (C) 2020 The Android Open Source Project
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

// The AIDL example of hardware/interfaces/memtrack/aidl/default with the kgsl logic of
// hardware/qcom/display/libmemtrack/kgsl.c (LA.UM), both Apache-2.0:
// - GL: gpumem_mapped as SMAPS_ACCOUNTED and gpumem_unmapped as SMAPS_UNACCOUNTED;
// - GRAPHICS: imported_mem as SMAPS_UNACCOUNTED (the accounted record is 0);
// - all records PRIVATE | NONSECURE, read from /sys/class/kgsl/kgsl/proc/<pid>/.
// A pid that has never opened kgsl has no directory: that is not an error, and the answer is an
// empty list, as for the other types.

#include "Memtrack.h"

#include <android-base/file.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>

#include <string>

namespace aidl {
namespace android {
namespace hardware {
namespace memtrack {

static bool readKgslProcNode(int pid, const char* node, int64_t* size) {
    std::string path = "/sys/class/kgsl/kgsl/proc/" + std::to_string(pid) + "/" + node;
    std::string value;
    uint64_t parsed;

    if (!::android::base::ReadFileToString(path, &value, true)) return false;
    if (!::android::base::ParseUint(::android::base::Trim(value), &parsed)) return false;
    *size = static_cast<int64_t>(parsed);
    return true;
}

ndk::ScopedAStatus Memtrack::getMemory(int pid, MemtrackType type,
                                       std::vector<MemtrackRecord>* _aidl_return) {
    if (pid < 0) {
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_ILLEGAL_ARGUMENT));
    }
    if (type != MemtrackType::OTHER && type != MemtrackType::GL && type != MemtrackType::GRAPHICS &&
        type != MemtrackType::MULTIMEDIA && type != MemtrackType::CAMERA) {
        return ndk::ScopedAStatus(AStatus_fromExceptionCode(EX_UNSUPPORTED_OPERATION));
    }
    _aidl_return->clear();

    // Each FLAG_ is its own anonymous enum in the NDK header: OR them as int32_t (C++20 deprecates
    // bitwise operations between different enumeration types).
    constexpr int32_t kPrivateNonsecure = static_cast<int32_t>(MemtrackRecord::FLAG_PRIVATE) |
                                          static_cast<int32_t>(MemtrackRecord::FLAG_NONSECURE);
    constexpr int32_t kAccounted =
            static_cast<int32_t>(MemtrackRecord::FLAG_SMAPS_ACCOUNTED) | kPrivateNonsecure;
    constexpr int32_t kUnaccounted =
            static_cast<int32_t>(MemtrackRecord::FLAG_SMAPS_UNACCOUNTED) | kPrivateNonsecure;
    int64_t accounted = 0;
    int64_t unaccounted = 0;

    if (type == MemtrackType::GL) {
        if (!readKgslProcNode(pid, "gpumem_mapped", &accounted) ||
            !readKgslProcNode(pid, "gpumem_unmapped", &unaccounted)) {
            return ndk::ScopedAStatus::ok();
        }
    } else if (type == MemtrackType::GRAPHICS) {
        if (!readKgslProcNode(pid, "imported_mem", &unaccounted)) {
            return ndk::ScopedAStatus::ok();
        }
    } else {
        return ndk::ScopedAStatus::ok();
    }

    MemtrackRecord record;
    record.flags = kAccounted;
    record.sizeInBytes = accounted;
    _aidl_return->push_back(record);
    record.flags = kUnaccounted;
    record.sizeInBytes = unaccounted;
    _aidl_return->push_back(record);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Memtrack::getGpuDeviceInfo(std::vector<DeviceInfo>* _aidl_return) {
    _aidl_return->clear();
    DeviceInfo dev_info = {.id = 0, .name = "kgsl-3d0"};
    _aidl_return->emplace_back(dev_info);
    return ndk::ScopedAStatus::ok();
}

}  // namespace memtrack
}  // namespace hardware
}  // namespace android
}  // namespace aidl
