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

#pragma once

#include <aidl/android/hardware/ir/BnConsumerIr.h>

#include <cstdint>
#include <mutex>
#include <vector>

namespace aidl::android::hardware::ir {

class ConsumerIr : public BnConsumerIr {
  public:
    ConsumerIr() = default;

    ::ndk::ScopedAStatus getCarrierFreqs(
            std::vector<ConsumerIrFreqRange>* _aidl_return) override;
    ::ndk::ScopedAStatus transmit(int32_t carrierFreqHz,
                                  const std::vector<int32_t>& pattern) override;

  private:
    bool sendChunk(int fd, int32_t carrierFreqHz, const int32_t* pattern,
                   size_t count, bool startsWithMark);

    std::mutex mLock;
};

}  // namespace aidl::android::hardware::ir
