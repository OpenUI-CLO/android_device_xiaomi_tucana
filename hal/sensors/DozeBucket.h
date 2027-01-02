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

namespace openui::sensors {

// Brightness level of the always-on display, from 1 (a dark room) to 4. Going up needs more light
// than staying there: near a limit the noise of the sensor would change it again and again.
inline int dozeBucket(float lux, int last) {
    constexpr struct {
        float stay, rise;
    } kLimits[] = {{3.0f, 6.0f}, {40.0f, 55.0f}, {400.0f, 520.0f}};
    int bucket = 1;
    for (const auto& limit : kLimits) {
        // The first time there is nothing to stay in.
        const bool stays = last < 0 || last > bucket;
        if (lux < (stays ? limit.stay : limit.rise)) break;
        bucket++;
    }
    return bucket;
}

}  // namespace openui::sensors
