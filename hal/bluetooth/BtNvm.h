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

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace openui::bluetooth {

// QCA NVM file: type 2 is the NVM itself; type 4 is a container whose type 2 segment is the NVM.
// Extract BT-only NVM sub-TLV (type 2) from either a multi-TLV container (type 4) or plain type 2.
inline bool extractBtNvm(const std::vector<uint8_t>& raw, std::vector<uint8_t>* out) {
    if (raw.size() < 4) return false;
    uint32_t tl = static_cast<uint32_t>(raw[0]) | (static_cast<uint32_t>(raw[1]) << 8) |
                  (static_cast<uint32_t>(raw[2]) << 16) | (static_cast<uint32_t>(raw[3]) << 24);
    uint8_t type = static_cast<uint8_t>(tl & 0xff);
    if (type == 2) {
        *out = raw;
        return true;
    }
    if (type == 4) {
        size_t off = 4;
        while (off + 4 <= raw.size()) {
            uint32_t stl = static_cast<uint32_t>(raw[off]) |
                           (static_cast<uint32_t>(raw[off + 1]) << 8) |
                           (static_cast<uint32_t>(raw[off + 2]) << 16) |
                           (static_cast<uint32_t>(raw[off + 3]) << 24);
            uint8_t st = static_cast<uint8_t>(stl & 0xff);
            size_t sl = (stl >> 8) & 0x00ffffff;
            if (off + 4 + sl > raw.size()) break;
            if (st == 2) {
                out->assign(raw.begin() + static_cast<ptrdiff_t>(off),
                            raw.begin() + static_cast<ptrdiff_t>(off + 4 + sl));
                return true;
            }
            off += 4 + sl;
        }
    }
    return false;
}

// Sets the BD address (tag 2), plain H4 at baudCode (tag 17) and no controller deep sleep (tag 27).
inline void patchBtNvm(std::vector<uint8_t>* nvm, uint8_t baudCode, const uint8_t bdaLsb[6]) {
    if (nvm->size() < 4) return;
    uint8_t* buf = nvm->data();
    uint32_t tl = static_cast<uint32_t>(buf[0]) | (static_cast<uint32_t>(buf[1]) << 8) |
                  (static_cast<uint32_t>(buf[2]) << 16) | (static_cast<uint32_t>(buf[3]) << 24);
    size_t bodyLen = (tl >> 8) & 0x00ffffff;
    size_t idx = 0;
    uint8_t* data = buf + 4;
    while (idx + 12 <= bodyLen && 4 + idx + 12 <= nvm->size()) {
        uint16_t tagId = static_cast<uint16_t>(data[idx]) |
                         (static_cast<uint16_t>(data[idx + 1]) << 8);
        uint16_t tagLen = static_cast<uint16_t>(data[idx + 2]) |
                          (static_cast<uint16_t>(data[idx + 3]) << 8);
        uint8_t* val = data + idx + 12;
        if (4 + idx + 12 + tagLen > nvm->size()) break;
        if (tagId == 2 && tagLen >= 6) {
            std::memcpy(val, bdaLsb, 6);
        } else if (tagId == 17 && tagLen >= 3) {
            val[0] &= ~0x80;  // Standard H4 without SIBS
            val[2] = baudCode;
        } else if (tagId == 27 && tagLen >= 1) {
            val[0] &= ~0x01;  // Disable controller deep sleep while H4 active
        }
        idx += 12 + tagLen;
    }
}

}  // namespace openui::bluetooth
