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

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>

namespace openui::sensors {

constexpr float kProxNearLimitCm = 3.0f;
constexpr float kProxFarLimitCm = 4.0f;
constexpr float kProxNearValueCm = 0.0f;
constexpr float kProxFarValueCm = 5.0f;

// Distance in mm from one /dev/elliptic0 frame: tags at bytes 4-7, word counts at 8-11, then the
// slots as 32-bit words; tag 0x41 carries the distance as a float in word 2 of its slot.
inline bool decodeEllipticProximity(const uint8_t* buf, size_t n, float* outMm) {
    if (n < 12) return false;
    size_t wordOff = 0;
    for (int s = 0; s < 4; ++s) {
        uint8_t tag = buf[4 + s];
        uint8_t len = buf[8 + s];
        if (tag == 0 || len == 0) break;
        size_t byteOff = 12 + wordOff * 4;
        if (tag == 0x41 && len >= 3 && byteOff + 12 <= n) {
            float mm = 0.0f;
            std::memcpy(&mm, buf + byteOff + 8, sizeof(mm));
            if (std::isfinite(mm)) {
                *outMm = mm;
                return true;
            }
        }
        wordOff += len;
    }
    return false;
}

// Near below 3 cm, far above 4 cm; in between keep the last report. The first report splits at 3.5 cm.
inline float classifyProximity(float cm, bool hasReported, float lastDist) {
    if (cm < kProxNearLimitCm) return kProxNearValueCm;
    if (cm > kProxFarLimitCm) return kProxFarValueCm;
    if (!hasReported) return cm < 3.5f ? kProxNearValueCm : kProxFarValueCm;
    return lastDist;
}

}  // namespace openui::sensors
