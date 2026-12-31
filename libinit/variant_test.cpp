/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "variant.h"

#include <gtest/gtest.h>

namespace tucana {
namespace {

/* As a real phone reports them. */
constexpr uint64_t kRam6 = 5700000ULL * 1024;
constexpr uint64_t kRam8 = 7741104ULL * 1024;

void Expect(const Variant& v, const char* model, const char* number, bool big_ram) {
    EXPECT_STREQ(v.model, model);
    EXPECT_STREQ(v.number, number);
    EXPECT_EQ(v.big_ram, big_ram);
}

TEST(Variant, Global) {
    Expect(PickVariant("GLOBAL", "6.9.9", kRam6), "Mi Note 10", "M1910F4G", false);
    Expect(PickVariant("GLOBAL", "6.12.9", kRam8), "Mi Note 10 Pro", "M1910F4S", true);
    Expect(PickVariant("GLOBAL", "6.19.9", kRam8), "Mi Note 10 Pro", "M1910F4S", true);
}

TEST(Variant, China) {
    Expect(PickVariant("CN", "6.1.9", kRam6), "Mi CC9 Pro", "M1910F4E", false);
    Expect(PickVariant("CN", "6.1.9", kRam8), "Mi CC9 Pro", "M1910F4E", true);
    Expect(PickVariant("CN", "6.2.9", kRam8), "Mi CC9 Pro Premium Edition", "M1910F4E", true);
    Expect(PickVariant("CN", "6.9.9", kRam8), "Mi CC9 Pro Premium Edition", "M1910F4E", true);
}

TEST(Variant, India) {
    Expect(PickVariant("INDIA", "6.9.9", kRam6), "Mi Note 10", "M1910F4I", false);
}

TEST(Variant, NothingKnown) {
    Expect(PickVariant("", "", 0), "Mi Note 10", "M1910F4G", false);
}

}  // namespace
}  // namespace tucana
