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

#include "EllipticProximity.h"

#include <gtest/gtest.h>

#include <cstring>
#include <initializer_list>
#include <limits>
#include <utility>
#include <vector>

using namespace openui::sensors;

namespace {

std::vector<uint8_t> frame(std::initializer_list<std::pair<uint8_t, uint8_t>> slots, size_t words) {
    std::vector<uint8_t> f(12 + words * 4, 0);
    size_t i = 0;
    for (const auto& s : slots) {
        f[4 + i] = s.first;
        f[8 + i] = s.second;
        ++i;
    }
    return f;
}

void putMm(std::vector<uint8_t>* f, size_t wordOff, float mm) {
    std::memcpy(f->data() + 12 + wordOff * 4 + 8, &mm, sizeof(mm));
}

}  // namespace

TEST(EllipticProximity, RejectsShortFrames) {
    std::vector<uint8_t> f(11, 0);
    float mm = 0;
    EXPECT_FALSE(decodeEllipticProximity(f.data(), f.size(), &mm));
}

TEST(EllipticProximity, ReadsTheFirstSlot) {
    auto f = frame({{0x41, 3}}, 3);
    putMm(&f, 0, 42.5f);
    float mm = 0;
    ASSERT_TRUE(decodeEllipticProximity(f.data(), f.size(), &mm));
    EXPECT_FLOAT_EQ(mm, 42.5f);
}

TEST(EllipticProximity, SkipsOtherSlots) {
    auto f = frame({{0x10, 2}, {0x41, 3}}, 5);
    putMm(&f, 2, 17.0f);
    float mm = 0;
    ASSERT_TRUE(decodeEllipticProximity(f.data(), f.size(), &mm));
    EXPECT_FLOAT_EQ(mm, 17.0f);
}

TEST(EllipticProximity, RejectsBadSlots) {
    float mm = 0;
    auto shortLen = frame({{0x41, 2}}, 3);
    EXPECT_FALSE(decodeEllipticProximity(shortLen.data(), shortLen.size(), &mm));
    auto truncated = frame({{0x41, 3}}, 2);
    EXPECT_FALSE(decodeEllipticProximity(truncated.data(), truncated.size(), &mm));
    auto nan = frame({{0x41, 3}}, 3);
    putMm(&nan, 0, std::numeric_limits<float>::quiet_NaN());
    EXPECT_FALSE(decodeEllipticProximity(nan.data(), nan.size(), &mm));
    auto inf = frame({{0x41, 3}}, 3);
    putMm(&inf, 0, std::numeric_limits<float>::infinity());
    EXPECT_FALSE(decodeEllipticProximity(inf.data(), inf.size(), &mm));
    auto emptyFirst = frame({{0, 3}, {0x41, 3}}, 6);
    putMm(&emptyFirst, 0, 10.0f);
    putMm(&emptyFirst, 3, 10.0f);
    EXPECT_FALSE(decodeEllipticProximity(emptyFirst.data(), emptyFirst.size(), &mm));
}

TEST(ProximityHysteresis, NearAndFarLimits) {
    EXPECT_EQ(classifyProximity(2.0f, true, kProxFarValueCm), kProxNearValueCm);
    EXPECT_EQ(classifyProximity(5.0f, true, kProxNearValueCm), kProxFarValueCm);
}

TEST(ProximityHysteresis, KeepsTheLastReportInBetween) {
    EXPECT_EQ(classifyProximity(3.5f, true, kProxNearValueCm), kProxNearValueCm);
    EXPECT_EQ(classifyProximity(3.5f, true, kProxFarValueCm), kProxFarValueCm);
    EXPECT_EQ(classifyProximity(4.0f, true, kProxNearValueCm), kProxNearValueCm);
    EXPECT_EQ(classifyProximity(3.0f, true, kProxFarValueCm), kProxFarValueCm);
}

TEST(ProximityHysteresis, FirstReportSplitsAt3_5) {
    EXPECT_EQ(classifyProximity(3.0f, false, kProxFarValueCm), kProxNearValueCm);
    EXPECT_EQ(classifyProximity(3.4f, false, kProxFarValueCm), kProxNearValueCm);
    EXPECT_EQ(classifyProximity(3.5f, false, kProxNearValueCm), kProxFarValueCm);
    EXPECT_EQ(classifyProximity(3.6f, false, kProxNearValueCm), kProxFarValueCm);
}
