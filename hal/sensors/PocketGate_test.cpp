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

#include "PocketGate.h"

#include <gtest/gtest.h>

using ::openui::sensors::PocketGate;

TEST(PocketGate, LightMeansFarWithoutMeasuring) {
    PocketGate g;
    g.start(0);
    auto r = g.onLight(200);
    EXPECT_FALSE(r.measure);
    EXPECT_TRUE(r.report);
    EXPECT_FALSE(r.near);
    EXPECT_EQ(g.timeoutMs(0), -1);
    EXPECT_FALSE(g.onLight(300).report);
    EXPECT_FALSE(g.onMotion().measure);
    EXPECT_FALSE(g.onLight(25).measure);
}

TEST(PocketGate, ADarkRoomIsMeasuredOnceAndThenOnMotion) {
    PocketGate g;
    g.start(0);
    EXPECT_TRUE(g.onLight(0).measure);
    auto r = g.onMeasured(false, 100);
    EXPECT_TRUE(r.report);
    EXPECT_FALSE(r.near);
    EXPECT_EQ(g.timeoutMs(100), -1);
    EXPECT_FALSE(g.onLight(1).measure);
    EXPECT_TRUE(g.onMotion().measure);
    EXPECT_FALSE(g.onMeasured(false, 200).report);
}

TEST(PocketGate, APocketIsCheckedAgainAndLightEndsIt) {
    PocketGate g;
    g.start(0);
    g.onLight(100);
    EXPECT_TRUE(g.onLight(5).measure);
    auto r = g.onMeasured(true, 0);
    EXPECT_TRUE(r.report);
    EXPECT_TRUE(r.near);
    EXPECT_EQ(g.timeoutMs(0), 10000);
    EXPECT_FALSE(g.onTimer(9999).measure);
    EXPECT_TRUE(g.onTimer(10000).measure);
    EXPECT_FALSE(g.onMeasured(true, 10000).report);
    EXPECT_EQ(g.timeoutMs(10000), 20000);
    for (int i = 0; i < 5; ++i) g.onMeasured(true, 0);
    EXPECT_EQ(g.timeoutMs(0), 60000);
    r = g.onLight(50);
    EXPECT_TRUE(r.report);
    EXPECT_FALSE(r.near);
}

TEST(PocketGate, MeasuresIfTheLightSensorSaysNothing) {
    PocketGate g;
    g.start(1000);
    EXPECT_EQ(g.timeoutMs(1000), 400);
    EXPECT_TRUE(g.onTimer(1400).measure);
    EXPECT_TRUE(g.onMeasured(false, 1500).report);
}

TEST(PocketGate, AMeasurementThatEndsInTheLightIsIgnored) {
    PocketGate g;
    g.start(0);
    EXPECT_TRUE(g.onLight(0).measure);
    EXPECT_TRUE(g.onLight(100).report);
    EXPECT_FALSE(g.onMeasured(true, 50).report);
}
