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

#include "BtNvm.h"

#include <gtest/gtest.h>

#include <cstdint>
#include <vector>

using ::openui::bluetooth::extractBtNvm;
using ::openui::bluetooth::patchBtNvm;

namespace {

struct Tag {
    uint16_t id;
    std::vector<uint8_t> val;
};

void put32(std::vector<uint8_t>* out, uint32_t v) {
    for (int i = 0; i < 4; ++i) out->push_back(static_cast<uint8_t>(v >> (8 * i)));
}

std::vector<uint8_t> nvm(const std::vector<Tag>& tags) {
    std::vector<uint8_t> body;
    for (const auto& t : tags) {
        uint8_t h[12] = {};
        h[0] = static_cast<uint8_t>(t.id & 0xff);
        h[1] = static_cast<uint8_t>(t.id >> 8);
        h[2] = static_cast<uint8_t>(t.val.size() & 0xff);
        h[3] = static_cast<uint8_t>((t.val.size() >> 8) & 0xff);
        body.insert(body.end(), h, h + 12);
        body.insert(body.end(), t.val.begin(), t.val.end());
    }
    std::vector<uint8_t> out;
    put32(&out, 2u | (static_cast<uint32_t>(body.size()) << 8));
    out.insert(out.end(), body.begin(), body.end());
    return out;
}

std::vector<uint8_t> tagValue(const std::vector<uint8_t>& n, uint16_t id) {
    size_t idx = 4;
    while (idx + 12 <= n.size()) {
        uint16_t tid = static_cast<uint16_t>(n[idx] | (n[idx + 1] << 8));
        size_t tlen = static_cast<size_t>(n[idx + 2] | (n[idx + 3] << 8));
        if (idx + 12 + tlen > n.size()) break;
        if (tid == id) return {n.begin() + idx + 12, n.begin() + idx + 12 + tlen};
        idx += 12 + tlen;
    }
    return {};
}

const uint8_t kBda[6] = {1, 2, 3, 4, 5, 6};

}  // namespace

TEST(BtNvm, ExtractReturnsATypeTwoFileAsIs) {
    auto raw = nvm({{2, {0, 0, 0, 0, 0, 0}}});
    std::vector<uint8_t> out;
    ASSERT_TRUE(extractBtNvm(raw, &out));
    EXPECT_EQ(out, raw);
}

TEST(BtNvm, ExtractFindsTheNvmInAContainer) {
    auto inner = nvm({{2, {1, 2, 3, 4, 5, 6}}});
    std::vector<uint8_t> other = {9, 9, 9};
    std::vector<uint8_t> raw;
    put32(&raw, 4u);
    put32(&raw, 1u | (static_cast<uint32_t>(other.size()) << 8));
    raw.insert(raw.end(), other.begin(), other.end());
    raw.insert(raw.end(), inner.begin(), inner.end());
    std::vector<uint8_t> out;
    ASSERT_TRUE(extractBtNvm(raw, &out));
    EXPECT_EQ(out, inner);
}

TEST(BtNvm, ExtractRejectsBadFiles) {
    std::vector<uint8_t> out;
    EXPECT_FALSE(extractBtNvm({2, 0}, &out));
    std::vector<uint8_t> unknown;
    put32(&unknown, 7u);
    EXPECT_FALSE(extractBtNvm(unknown, &out));
    std::vector<uint8_t> truncated;
    put32(&truncated, 4u);
    put32(&truncated, 2u | (100u << 8));
    truncated.insert(truncated.end(), {1, 2, 3});
    EXPECT_FALSE(extractBtNvm(truncated, &out));
}

TEST(BtNvm, PatchSetsAddressBaudAndSleep) {
    auto n = nvm({{2, std::vector<uint8_t>(6, 0)}, {17, {0x85, 0x11, 0x00}}, {27, {0x03}}, {5, {0xAA}}});
    patchBtNvm(&n, 0x0E, kBda);
    EXPECT_EQ(tagValue(n, 2), (std::vector<uint8_t>{1, 2, 3, 4, 5, 6}));
    EXPECT_EQ(tagValue(n, 17), (std::vector<uint8_t>{0x05, 0x11, 0x0E}));
    EXPECT_EQ(tagValue(n, 27), (std::vector<uint8_t>{0x02}));
    EXPECT_EQ(tagValue(n, 5), (std::vector<uint8_t>{0xAA}));
}

TEST(BtNvm, PatchStopsAtACorruptTagLength) {
    auto n = nvm({{2, std::vector<uint8_t>(6, 0)}});
    n[4 + 2] = 0xff;
    n[4 + 3] = 0xff;
    auto before = n;
    patchBtNvm(&n, 0x0E, kBda);
    EXPECT_EQ(n, before);
}

TEST(BtNvm, PatchIgnoresTinyFiles) {
    std::vector<uint8_t> tiny = {2, 0};
    patchBtNvm(&tiny, 0x0E, kBda);
    EXPECT_EQ(tiny, (std::vector<uint8_t>{2, 0}));
}
