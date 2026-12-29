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
#include <string>
#include <vector>

namespace openui::sensors {

class PbWriter {
  public:
    PbWriter() = default;

    void putVarint(uint64_t v) {
        do {
            uint8_t b = static_cast<uint8_t>(v & 0x7f);
            v >>= 7;
            if (v) b |= 0x80;
            buf_.push_back(b);
        } while (v);
    }

    void putTag(uint32_t field, uint32_t wire) {
        putVarint((static_cast<uint64_t>(field) << 3) | (wire & 7));
    }

    void putUint32(uint32_t field, uint32_t v) {
        putTag(field, 0);
        putVarint(v);
    }

    void putBool(uint32_t field, bool v) {
        putTag(field, 0);
        putVarint(v ? 1 : 0);
    }

    void putFixed32(uint32_t field, uint32_t v) {
        putTag(field, 5);
        for (int i = 0; i < 4; ++i) {
            buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xff));
        }
    }

    void putFloat(uint32_t field, float f) {
        uint32_t u = 0;
        std::memcpy(&u, &f, sizeof(u));
        putFixed32(field, u);
    }

    void putFixed64(uint32_t field, uint64_t v) {
        putTag(field, 1);
        for (int i = 0; i < 8; ++i) {
            buf_.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xff));
        }
    }

    void putBytes(uint32_t field, const void* data, size_t len) {
        putTag(field, 2);
        putVarint(len);
        const auto* p = static_cast<const uint8_t*>(data);
        buf_.insert(buf_.end(), p, p + len);
    }

    void putString(uint32_t field, const std::string& s) {
        putBytes(field, s.data(), s.size());
    }

    void putSubmsg(uint32_t field, const PbWriter& sub) {
        putBytes(field, sub.data(), sub.size());
    }

    const uint8_t* data() const { return buf_.data(); }
    size_t size() const { return buf_.size(); }

  private:
    std::vector<uint8_t> buf_;
};

class PbReader {
  public:
    PbReader(const uint8_t* data, size_t len) : data_(data), len_(len), pos_(0) {}

    struct Field {
        uint32_t num = 0;
        uint32_t wire = 0;
        uint64_t uval = 0;
        const uint8_t* bytes = nullptr;
        size_t blen = 0;

        float asFloat() const {
            float f = 0.0f;
            uint32_t u = static_cast<uint32_t>(uval);
            std::memcpy(&f, &u, sizeof(f));
            return f;
        }

        int64_t asSint64() const {
            int64_t s = 0;
            std::memcpy(&s, &uval, sizeof(s));
            return s;
        }

        std::string asString() const {
            if (!bytes || blen == 0) return {};
            return std::string(reinterpret_cast<const char*>(bytes), blen);
        }
    };

    bool next(Field* out) {
        if (pos_ >= len_) return false;
        uint64_t tag = 0;
        if (!readVarint(&tag)) return false;
        out->num = static_cast<uint32_t>(tag >> 3);
        out->wire = static_cast<uint32_t>(tag & 7);
        out->uval = 0;
        out->bytes = nullptr;
        out->blen = 0;

        switch (out->wire) {
            case 0:
                return readVarint(&out->uval);
            case 1:
                if (pos_ + 8 > len_) return false;
                std::memcpy(&out->uval, data_ + pos_, 8);
                pos_ += 8;
                return true;
            case 2: {
                uint64_t n = 0;
                if (!readVarint(&n) || n > len_ - pos_) return false;
                out->bytes = data_ + pos_;
                out->blen = static_cast<size_t>(n);
                pos_ += static_cast<size_t>(n);
                return true;
            }
            case 5: {
                if (pos_ + 4 > len_) return false;
                uint32_t v32 = 0;
                std::memcpy(&v32, data_ + pos_, 4);
                out->uval = v32;
                pos_ += 4;
                return true;
            }
            default:
                return false;
        }
    }

  private:
    bool readVarint(uint64_t* out) {
        uint64_t v = 0;
        int shift = 0;
        while (pos_ < len_ && shift < 64) {
            uint8_t b = data_[pos_++];
            v |= static_cast<uint64_t>(b & 0x7f) << shift;
            if ((b & 0x80) == 0) {
                *out = v;
                return true;
            }
            shift += 7;
        }
        return false;
    }

    const uint8_t* data_;
    size_t len_;
    size_t pos_;
};

}  // namespace openui::sensors
