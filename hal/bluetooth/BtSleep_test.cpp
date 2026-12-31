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

#include "BtSleep.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

using ::openui::bluetooth::InBandSleep;
using Bytes = std::vector<uint8_t>;

namespace {

struct FakeLink : InBandSleep::Link {
    Bytes out;
    bool clock = true;
    int writesWithoutClock = 0;
    bool write(const uint8_t* data, size_t len) override {
        if (!clock) writesWithoutClock++;
        out.insert(out.end(), data, data + len);
        return true;
    }
    void setClock(bool on) override { clock = on; }
    Bytes take() {
        Bytes b;
        b.swap(out);
        return b;
    }
};

struct BtSleep : ::testing::Test {
    FakeLink link;
    InBandSleep ibs{&link};
    void SetUp() override { ibs.reset(); }
    void TearDown() override { EXPECT_EQ(link.writesWithoutClock, 0); }
    void wake(int64_t now) {
        ASSERT_TRUE(ibs.send({1}, now));
        ASSERT_TRUE(ibs.onSleepByte(0xFC, now));
        link.take();
    }
};

}  // namespace

TEST_F(BtSleep, WakesTheControllerBeforeItSends) {
    EXPECT_TRUE(ibs.send({1, 2}, 0));
    EXPECT_TRUE(ibs.waking());
    EXPECT_EQ(link.take(), Bytes{0xFD});
    EXPECT_TRUE(ibs.send({3}, 5));
    EXPECT_TRUE(link.take().empty());
    EXPECT_TRUE(ibs.onSleepByte(0xFC, 10));
    EXPECT_EQ(link.take(), (Bytes{1, 2, 3}));
    EXPECT_TRUE(ibs.send({4}, 11));
    EXPECT_EQ(link.take(), Bytes{4});
}

TEST_F(BtSleep, SleepsWhenIdleAndTheClockGoesOff) {
    wake(0);
    EXPECT_TRUE(ibs.send({4}, 300));
    link.take();
    EXPECT_TRUE(ibs.onTimer(500));
    EXPECT_TRUE(link.take().empty());
    EXPECT_EQ(ibs.timeoutMs(500), 300);
    EXPECT_TRUE(ibs.onTimer(800));
    EXPECT_EQ(link.take(), Bytes{0xFE});
    EXPECT_FALSE(link.clock);
    EXPECT_EQ(ibs.timeoutMs(900), -1);
    EXPECT_TRUE(ibs.send({5}, 1000));
    EXPECT_TRUE(link.clock);
}

TEST_F(BtSleep, TheClockStaysOnWhileTheControllerIsAwake) {
    wake(0);
    EXPECT_TRUE(ibs.onSleepByte(0xFD, 10));
    EXPECT_EQ(link.take(), Bytes{0xFC});
    EXPECT_TRUE(ibs.onTimer(500));
    EXPECT_TRUE(link.clock);
    EXPECT_TRUE(ibs.onSleepByte(0xFE, 600));
    EXPECT_FALSE(link.clock);
}

TEST_F(BtSleep, TheControllerWakesTheHost) {
    wake(0);
    EXPECT_TRUE(ibs.onTimer(500));
    link.take();
    EXPECT_FALSE(link.clock);
    EXPECT_TRUE(ibs.onSleepByte(0xFD, 900));
    EXPECT_TRUE(link.clock);
    EXPECT_TRUE(ibs.onSleepByte(0xFD, 901));
    EXPECT_EQ(link.take(), (Bytes{0xFC, 0xFC}));
    EXPECT_FALSE(ibs.waking());
}

TEST_F(BtSleep, RepeatsTheWakeUpAndThenGivesUp) {
    EXPECT_TRUE(ibs.send({1}, 0));
    int64_t now = 0;
    for (int i = 0; i < InBandSleep::kWakeRetries; ++i) {
        now += InBandSleep::kWakeRetryMs;
        EXPECT_TRUE(ibs.onTimer(now));
    }
    EXPECT_EQ(link.take(), Bytes(1 + InBandSleep::kWakeRetries, 0xFD));
    EXPECT_FALSE(ibs.onTimer(now + InBandSleep::kWakeRetryMs));
}

TEST_F(BtSleep, IgnoresAnAckNobodyWaitsFor) {
    wake(0);
    EXPECT_TRUE(ibs.onSleepByte(0xFC, 100));
    EXPECT_TRUE(link.take().empty());
    EXPECT_EQ(ibs.timeoutMs(100), 400);
}
