/*
 * Copyright (C) 2018 The Android Open Source Project
 * Copyright (C) 2026 The OpenUI Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

// Codec2 HIDL @1.2 IComponentStore/default for tucana, from frameworks/av/media/codec2/hal/services/vendor.cpp.
//
// Differences with that sample:
// - HIDL only. The framework of A16 (IsCodec2AidlHalSelected(), hal/common/HalSelection.cpp) takes the
//   HIDL Codec2 HAL unless media.c2.hal.selection is "aidl", which it may only be with the aidl_hal flag
//   or ro.vendor.api_level >= 202404; tucana is 28 (launched with P) and does not set it.
// - No minijail: the sample's seccomp policy is for its own store. The blob that h5a serves (QTI's
//   libqcodec2) makes ioctls on the video driver, ION and kgsl that such a policy would have to list
//   one by one; SELinux (mediacodec domain) is what limits this process.
// - The store comes from CreateVendorStore() (VendorStore.h), the seam for the open path.
// - IComponentStore/default is always registered. It is declared in the VINTF manifest, so the framework waits
//   for it without a time limit (libhidl getService retries forever on a declared instance, and Codec2Client
//   retries listComponents every 5 s): with no "default" every codec would block, the software ones too. When
//   the vendor store is switched off, cannot be created, or keeps crashing on start, an empty store is served
//   instead (EmptyStore.h) and the framework uses the software codecs of the media APEX.

#define LOG_TAG "openui-c2-service"

#include <unistd.h>

#include <csignal>
#include <string>

#include <android-base/file.h>
#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/properties.h>
#include <android-base/strings.h>
#include <binder/ProcessState.h>
#include <codec2/hidl/1.2/ComponentStore.h>
#include <hidl/HidlTransportSupport.h>

#include "EmptyStore.h"
#include "VendorComponentStore.h"
#include "VendorStore.h"

namespace {

// As in vendor.cpp: several threads, so a blocking call on one codec does not block the others, and
// room for stacked binder/hwbinder calls (b/35283480).
constexpr int kThreadCount = 8;

constexpr char kInstance[] = "default";

// Way back without flashing (adb root; adb shell setprop persist.vendor.openui.c2_off 1; adb reboot): the vendor
// store is not even loaded, so this also covers a crash or a hang inside it. Label: vendor_video_prop
// (sepolicy/vendor/property_contexts), which mediacodec may read.
constexpr char kOffProperty[] = "persist.vendor.openui.c2_off";

// Start guard: a crash inside the vendor store cannot be caught, and init would restart this service forever while
// the framework waits. kTriesFile counts the starts that have not reached registration in this boot (the .rc removes
// it on post-fs-data); from kMaxTries on, the empty store is served. Best effort: if the file cannot be read or
// written, the guard does nothing and the service goes on.
constexpr char kTriesFile[] = "/data/vendor/media/openui-c2-tries";
constexpr int kMaxTries = 3;

int ReadTries() {
    std::string s;
    int n = 0;
    if (!android::base::ReadFileToString(kTriesFile, &s) ||
        !android::base::ParseInt(android::base::Trim(s), &n, 0)) {
        return 0;
    }
    return n;
}

void WriteTries(int n) {
    if (!android::base::WriteStringToFile(std::to_string(n), kTriesFile)) {
        PLOG(WARNING) << "Cannot write " << kTriesFile;
    }
}

}  // namespace

int main(int /* argc */, char** /* argv */) {
    using namespace ::android;
    using ::android::hardware::media::c2::V1_2::utils::ComponentStore;

    LOG(INFO) << "vendor.openui.media.c2@1.2-service starting";
    signal(SIGPIPE, SIG_IGN);

    // vndbinder for vendor-to-vendor binder calls, as in vendor.cpp.
    ProcessState::initWithDriver("/dev/vndbinder");
    ProcessState::self()->startThreadPool();
    hardware::configureRpcThreadpool(kThreadCount, true /* callerWillJoin */);

    // Why the empty store is served; empty while the vendor store is in use.
    std::string empty;
    const int tries = ReadTries();
    if (base::GetBoolProperty(kOffProperty, false)) {
        empty = std::string(kOffProperty) + "=1";
    } else if (tries >= kMaxTries) {
        empty = std::to_string(tries) + " starts without registering in this boot";
    }

    sp<ComponentStore> store;
    size_t components = 0;
    const bool guarded = empty.empty();
    if (guarded) {
        WriteTries(tries + 1);
        std::shared_ptr<C2ComponentStore> impl = openui::c2::CreateVendorStore();
        if (impl == nullptr) {
            empty = "no vendor store";
        } else {
            // Also listed here, inside the guarded start, because the framework lists the components first.
            components = impl->listComponents().size();
            store = new openui::c2::VendorComponentStore(impl);
            c2_status_t status = store->status();
            if (status != C2_OK) {
                empty = "vendor store wrapper status " + std::to_string(status);
                store = nullptr;
            }
        }
    }
    if (store == nullptr) {
        store = new ComponentStore(openui::c2::CreateEmptyStore());
        components = 0;
        if (store->status() != C2_OK) {
            LOG(ERROR) << "Empty Codec2 store wrapper failed: status " << store->status();
            return 1;
        }
    }

    if (store->registerAsService(kInstance) != OK) {
        LOG(ERROR) << "Cannot register IComponentStore/" << kInstance;
        return 1;
    }
    if (guarded) {
        WriteTries(0);  // registered: this start does not count
    }
    if (empty.empty()) {
        LOG(INFO) << "IComponentStore/" << kInstance << " registered (Codec2 HIDL 1.2): vendor store, "
                  << components << " components";
    } else {
        LOG(WARNING) << "IComponentStore/" << kInstance << " registered (Codec2 HIDL 1.2): EMPTY store (" << empty
                     << "), video goes to the software codecs";
    }

    hardware::joinRpcThreadpool();
    return 1;  // joinRpcThreadpool() does not return
}
