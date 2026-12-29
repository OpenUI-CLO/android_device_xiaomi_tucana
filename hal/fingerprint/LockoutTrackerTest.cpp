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

#include "LockoutTracker.h"

#include <gtest/gtest.h>
#include <stdlib.h>
#include <unistd.h>

#include <fstream>
#include <memory>
#include <string>

namespace openui::fingerprint {

using Mode = LockoutTracker::Mode;

class LockoutTrackerTest : public ::testing::Test {
  protected:
    void SetUp() override {
        char dir[] = "/tmp/lockoutXXXXXX";
        ASSERT_NE(mkdtemp(dir), nullptr);
        mDir = dir;
        restart();
    }

    void TearDown() override {
        for (const char* name : {"/0", "/10", "/0.tmp"}) unlink((mDir + name).c_str());
        rmdir(mDir.c_str());
    }

    // A new HAL process, or a reboot when the clock goes back too.
    void restart() {
        mTracker = std::make_unique<LockoutTracker>([this] { return mNow; });
        mTracker->load(0, mDir + "/0");
        mTracker->load(10, mDir + "/10");
    }

    Mode fail(int times, int32_t user = 0) {
        Mode m = mTracker->getMode(user);
        for (int i = 0; i < times; ++i) m = mTracker->addFailure(user);
        return m;
    }

    void waitTimed() {
        mNow += LockoutTracker::kTimedMs;
        ASSERT_TRUE(mTracker->takeExpired(0));
    }

    std::string mDir;
    int64_t mNow = 1000;
    std::unique_ptr<LockoutTracker> mTracker;
};

TEST_F(LockoutTrackerTest, FiveFailuresLockForThirtySeconds) {
    EXPECT_EQ(fail(4), Mode::None);
    EXPECT_FALSE(mTracker->takeExpired(0));
    EXPECT_EQ(fail(1), Mode::Timed);

    int64_t left = 0;
    mNow += 10000;
    EXPECT_EQ(mTracker->getMode(0, &left), Mode::Timed);
    EXPECT_EQ(left, 20000);
    EXPECT_FALSE(mTracker->takeExpired(0));

    mNow += 19999;
    EXPECT_FALSE(mTracker->takeExpired(0));
    mNow += 1;
    EXPECT_TRUE(mTracker->takeExpired(0));
    EXPECT_FALSE(mTracker->takeExpired(0));
    EXPECT_EQ(mTracker->getMode(0), Mode::None);
}

TEST_F(LockoutTrackerTest, TwentyFailuresLockUntilTheCredential) {
    for (int round = 0; round < 3; ++round) {
        EXPECT_EQ(fail(5), Mode::Timed);
        waitTimed();
    }
    EXPECT_EQ(fail(4), Mode::None);
    EXPECT_EQ(fail(1), Mode::Permanent);

    mNow += 1000 * LockoutTracker::kTimedMs;
    EXPECT_FALSE(mTracker->takeExpired(0));
    restart();
    EXPECT_EQ(mTracker->getMode(0), Mode::Permanent);

    mTracker->reset(0);
    EXPECT_EQ(mTracker->getMode(0), Mode::None);
    restart();
    EXPECT_EQ(mTracker->getMode(0), Mode::None);
    EXPECT_EQ(fail(4), Mode::None);
}

TEST_F(LockoutTrackerTest, MatchClearsBothCounters) {
    fail(5);
    waitTimed();
    fail(4);
    mTracker->reset(0);
    for (int round = 0; round < 3; ++round) {
        EXPECT_EQ(fail(5), Mode::Timed);
        waitTimed();
    }
    EXPECT_EQ(fail(4), Mode::None);
}

TEST_F(LockoutTrackerTest, CountersSurviveRestart) {
    fail(4);
    restart();
    EXPECT_EQ(fail(1), Mode::Timed);
}

TEST_F(LockoutTrackerTest, TimedLockoutStartsAgainAfterReboot) {
    mNow = 5000000;
    fail(5);
    mNow = 100;
    restart();
    int64_t left = 0;
    EXPECT_EQ(mTracker->getMode(0, &left), Mode::Timed);
    EXPECT_EQ(left, LockoutTracker::kTimedMs);
    waitTimed();
    EXPECT_EQ(mTracker->getMode(0), Mode::None);
}

TEST_F(LockoutTrackerTest, UsersAreIndependent) {
    fail(20);
    EXPECT_EQ(mTracker->getMode(10), Mode::None);
    EXPECT_EQ(fail(5, 10), Mode::Timed);
    mTracker->reset(10);
    EXPECT_EQ(mTracker->getMode(0), Mode::Permanent);
}

TEST_F(LockoutTrackerTest, DamagedStateAsksForTheCredential) {
    for (const char* content : {"", "x", "3", "-1 0", "3 -2"}) {
        std::ofstream(mDir + "/0") << content;
        restart();
        EXPECT_EQ(mTracker->getMode(0), Mode::Permanent) << content;
        mTracker->reset(0);
        restart();
        EXPECT_EQ(mTracker->getMode(0), Mode::None) << content;
    }
}

TEST_F(LockoutTrackerTest, WorksWithoutStorage) {
    LockoutTracker tracker([this] { return mNow; });
    tracker.load(0, mDir + "/missing/0");
    for (int i = 0; i < 19; ++i) tracker.addFailure(0);
    EXPECT_EQ(tracker.addFailure(0), Mode::Permanent);
    tracker.reset(0);
    EXPECT_EQ(tracker.getMode(0), Mode::None);
}

}  // namespace openui::fingerprint
