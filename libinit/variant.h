/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>
#include <string>

namespace tucana {

struct Variant {
    const char* model;
    const char* number;
    bool big_ram;
};

/*
 * The board versions are the ones the init of the stock ROM checks: every other one is the base
 * model. 6 GB models report about 5.5 GiB of RAM and 8 GB ones 7.4.
 */
inline Variant PickVariant(const std::string& hwc, const std::string& hwversion, uint64_t ram) {
    const bool big_ram = ram > (13ULL << 29);

    if (hwc == "CN") {
        const bool premium = hwversion == "6.2.9" || hwversion == "6.9.9";
        return {premium ? "Mi CC9 Pro Premium Edition" : "Mi CC9 Pro", "M1910F4E", big_ram};
    }
    if (hwc == "INDIA") return {"Mi Note 10", "M1910F4I", big_ram};
    if (hwversion == "6.12.9" || hwversion == "6.19.9") {
        return {"Mi Note 10 Pro", "M1910F4S", big_ram};
    }
    return {"Mi Note 10", "M1910F4G", big_ram};
}

}  // namespace tucana
