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

#define LOG_TAG "openui-c2-service"

#include <csignal>

#include <android-base/logging.h>
#include <binder/ProcessState.h>
#include <codec2/hidl/1.2/ComponentStore.h>
#include <hidl/HidlTransportSupport.h>

#include "VendorStore.h"

namespace {

// As in vendor.cpp: several threads, so a blocking call on one codec does not block the others, and
// room for stacked binder/hwbinder calls (b/35283480).
constexpr int kThreadCount = 8;

constexpr char kInstance[] = "default";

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

    std::shared_ptr<C2ComponentStore> impl = openui::c2::CreateVendorStore();
    if (impl == nullptr) {
        // Exit: init restarts the service and, if it keeps failing, the log says why. Nothing is
        // registered, so the framework goes on with the software codecs of the media APEX.
        LOG(ERROR) << "No Codec2 store to serve";
        return 1;
    }

    sp<ComponentStore> store = new ComponentStore(impl);
    c2_status_t status = store->status();
    if (status != C2_OK) {
        LOG(ERROR) << "Codec2 store wrapper failed: status " << status;
        return 1;
    }
    if (store->registerAsService(kInstance) != OK) {
        LOG(ERROR) << "Cannot register IComponentStore/" << kInstance;
        return 1;
    }
    LOG(INFO) << "IComponentStore/" << kInstance << " registered (Codec2 HIDL 1.2)";

    hardware::joinRpcThreadpool();
    return 1;  // joinRpcThreadpool() does not return
}
