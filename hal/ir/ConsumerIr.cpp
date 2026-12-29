/*
 * Copyright (C) 2026 OpenUI Project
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

#define LOG_TAG "android.hardware.ir-service.tucana"

#include "ConsumerIr.h"

#include <android-base/unique_fd.h>
#include <fcntl.h>
#include <linux/lirc.h>
#include <log/log.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>

namespace aidl::android::hardware::ir {

namespace {

constexpr const char* kIrSpiDevice = "/dev/ir_spi";
constexpr int32_t kMinCarrierHz = 30000;
constexpr int32_t kMaxCarrierHz = 56000;
// Fixed clock of ir-spi-xiaomi (1.92 MHz, 32-bit words, MSB-first).
constexpr uint64_t kSpiClockHz = 1920000;
// Android ConsumerIrManager caps patterns at 2 s.
constexpr uint64_t kMaxTotalUs = 2000000;
// spi-geni-qcom uses a 1500 ms transfer timeout; split longer frames safely.
constexpr uint64_t kMaxChunkUs = 1200000;
// Driver IR_SPI_MAX_LENGTH is 480 KiB (491520 bytes).
constexpr size_t kMaxTransferBytes = 480 * 1024;

inline uint64_t usToBits(uint64_t us) {
    return (us * kSpiClockHz + 500000ULL) / 1000000ULL;
}

}  // namespace

::ndk::ScopedAStatus ConsumerIr::getCarrierFreqs(
        std::vector<ConsumerIrFreqRange>* _aidl_return) {
    _aidl_return->clear();
    _aidl_return->push_back({.minHz = kMinCarrierHz, .maxHz = kMaxCarrierHz});
    return ::ndk::ScopedAStatus::ok();
}

bool ConsumerIr::sendChunk(int fd, int32_t carrierFreqHz, const int32_t* pattern,
                           size_t count, bool startsWithMark) {
    uint64_t chunkUs = 0;
    for (size_t i = 0; i < count; ++i) {
        chunkUs += static_cast<uint64_t>(pattern[i]);
    }
    if (chunkUs == 0) {
        return true;
    }

    const uint64_t totalBits = usToBits(chunkUs);
    // Reserve at least one trailing 0 bit so MOSI finishes LOW (LED off).
    const size_t wordCount = static_cast<size_t>((totalBits + 32ULL) / 32ULL);
    const size_t byteLen = wordCount * sizeof(uint32_t);
    if (byteLen == 0 || byteLen > kMaxTransferBytes) {
        ALOGE("Encoded SPI transfer size %zu out of range", byteLen);
        return false;
    }

    std::vector<uint32_t> words(wordCount, 0);
    const uint64_t freq = static_cast<uint64_t>(carrierFreqHz);
    const uint64_t dutyLimit = kSpiClockHz / 3ULL;  // 33.3% duty cycle

    uint64_t cumUs = 0;
    uint64_t curBit = 0;
    for (size_t i = 0; i < count; ++i) {
        cumUs += static_cast<uint64_t>(pattern[i]);
        const uint64_t nextBit = usToBits(cumUs);
        const bool isMark = startsWithMark ? ((i & 1U) == 0) : ((i & 1U) != 0);

        if (isMark && nextBit > curBit) {
            uint64_t phase = 0;
            for (uint64_t b = curBit; b < nextBit; ++b) {
                if (phase < dutyLimit) {
                    words[b >> 5] |= (1U << (31U - (b & 31U)));
                }
                phase += freq;
                if (phase >= kSpiClockHz) {
                    phase -= kSpiClockHz;
                }
            }
        }
        curBit = nextBit;
    }

    uint32_t lenArg = static_cast<uint32_t>(byteLen);
    if (ioctl(fd, LIRC_SET_SEND_MODE, &lenArg) < 0) {
        ALOGE("LIRC_SET_SEND_MODE(%u) failed: %s", lenArg, strerror(errno));
        return false;
    }

    const ssize_t written = write(fd, words.data(), byteLen);
    if (written < 0 || static_cast<size_t>(written) != byteLen) {
        ALOGE("write(%zu) to %s failed (ret=%zd): %s", byteLen, kIrSpiDevice,
              written, strerror(errno));
        return false;
    }
    return true;
}

::ndk::ScopedAStatus ConsumerIr::transmit(int32_t carrierFreqHz,
                                          const std::vector<int32_t>& pattern) {
    if (carrierFreqHz < kMinCarrierHz || carrierFreqHz > kMaxCarrierHz) {
        ALOGE("Unsupported carrier frequency: %d Hz", carrierFreqHz);
        return ::ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
    }

    if (pattern.empty()) {
        ALOGE("Empty IR pattern");
        return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
    }

    uint64_t totalUs = 0;
    for (int32_t dur : pattern) {
        if (dur <= 0) {
            ALOGE("Non-positive IR pulse duration: %d", dur);
            return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
        totalUs += static_cast<uint64_t>(dur);
        if (totalUs > kMaxTotalUs) {
            ALOGE("IR pattern exceeds %llu us limit",
                  static_cast<unsigned long long>(kMaxTotalUs));
            return ::ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }
    }

    std::lock_guard<std::mutex> lock(mLock);

    ::android::base::unique_fd fd(open(kIrSpiDevice, O_WRONLY | O_CLOEXEC));
    if (!fd.ok()) {
        ALOGE("Failed to open %s: %s", kIrSpiDevice, strerror(errno));
        return ::ndk::ScopedAStatus::fromServiceSpecificError(errno);
    }

    size_t idx = 0;
    while (idx < pattern.size()) {
        size_t end = idx;
        uint64_t chunkUs = 0;
        size_t lastSpaceEnd = 0;
        while (end < pattern.size()) {
            const uint64_t nextUs = chunkUs + static_cast<uint64_t>(pattern[end]);
            if (nextUs > kMaxChunkUs && end > idx) {
                break;
            }
            chunkUs = nextUs;
            ++end;
            if ((end & 1U) == 0) {
                lastSpaceEnd = end;
            }
        }
        // Prefer splitting after a SPACE when multiple chunks are needed.
        if (end < pattern.size() && lastSpaceEnd > idx) {
            end = lastSpaceEnd;
        }
        if (!sendChunk(fd.get(), carrierFreqHz, pattern.data() + idx,
                       end - idx, (idx & 1U) == 0)) {
            return ::ndk::ScopedAStatus::fromServiceSpecificError(EIO);
        }
        idx = end;
    }

    return ::ndk::ScopedAStatus::ok();
}

}  // namespace aidl::android::hardware::ir
