/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

/*
 * One build for every tucana: the name, the model number and the heap of ART are set at boot
 * from the region and the board version of the bootloader (ro.boot.hwc, ro.boot.hwversion) and
 * from the RAM.
 */

#define _REALLY_INCLUDE_SYS__SYSTEM_PROPERTIES_H_
#include <sys/_system_properties.h>
#include <sys/sysinfo.h>

#include <string>

#include <android-base/properties.h>

#include "vendor_init.h"
#include "variant.h"

using android::base::GetProperty;

namespace {

void Override(const std::string& name, const std::string& value) {
    auto* pi = const_cast<prop_info*>(__system_property_find(name.c_str()));
    if (pi != nullptr) {
        __system_property_update(pi, value.c_str(), value.size());
    } else {
        __system_property_add(name.c_str(), name.size(), value.c_str(), value.size());
    }
}

uint64_t RamBytes() {
    struct sysinfo info;
    return sysinfo(&info) == 0 ? static_cast<uint64_t>(info.totalram) * info.mem_unit : 0;
}

}  // namespace

void vendor_load_properties() {
    const auto variant = tucana::PickVariant(GetProperty("ro.boot.hwc", ""),
                                             GetProperty("ro.boot.hwversion", ""), RamBytes());

    for (const char* part : {"", "odm.", "product.", "system.", "system_ext.", "vendor."}) {
        Override(std::string("ro.product.") + part + "model", variant.model);
    }
    Override("ro.boot.hardware.sku", variant.number);

    if (variant.big_ram) {
        Override("dalvik.vm.heapstartsize", "24m");
        Override("dalvik.vm.heaptargetutilization", "0.46");
        Override("dalvik.vm.heapmaxfree", "48m");
    }
}
