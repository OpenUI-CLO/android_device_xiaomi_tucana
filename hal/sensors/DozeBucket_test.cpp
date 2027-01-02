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

#include "DozeBucket.h"

#include <gtest/gtest.h>

using openui::sensors::dozeBucket;

TEST(DozeBucket, FirstReading) {
    EXPECT_EQ(dozeBucket(0, -1), 1);
    EXPECT_EQ(dozeBucket(3, -1), 2);
    EXPECT_EQ(dozeBucket(100, -1), 3);
    EXPECT_EQ(dozeBucket(5000, -1), 4);
}

TEST(DozeBucket, NoiseDoesNotChangeIt) {
    EXPECT_EQ(dozeBucket(4, 1), 1);
    EXPECT_EQ(dozeBucket(4, 2), 2);
    EXPECT_EQ(dozeBucket(45, 2), 2);
    EXPECT_EQ(dozeBucket(45, 3), 3);
    EXPECT_EQ(dozeBucket(450, 3), 3);
    EXPECT_EQ(dozeBucket(450, 4), 4);
}

TEST(DozeBucket, FollowsTheLight) {
    EXPECT_EQ(dozeBucket(6, 1), 2);
    EXPECT_EQ(dozeBucket(100, 1), 3);
    EXPECT_EQ(dozeBucket(5000, 1), 4);
    EXPECT_EQ(dozeBucket(2.9f, 2), 1);
    EXPECT_EQ(dozeBucket(39, 4), 2);
    EXPECT_EQ(dozeBucket(0, 4), 1);
}
