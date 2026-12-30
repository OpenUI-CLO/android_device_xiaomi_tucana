/*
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
#pragma once

#include <codec2/hidl/1.2/ComponentStore.h>

namespace android::openui::c2 {

// The HIDL wrapper of the vendor store, with a fix for its decoders.
//
// Since A12 the framework asks for the format that the store lists as flexible YUV when an app wants its frames in
// buffers. QTI's R blob lists VENUS NV12 and its decoders take it, but they still output UBWC, which no plane layout
// describes: MediaCodec.getOutputImage() fails on every frame. Asked for YCBCR_420_888 they do convert to linear, so
// that is what they get here. The encoders need VENUS NV12, so the list itself cannot change.
struct VendorComponentStore : public hardware::media::c2::V1_2::utils::ComponentStore {
    using ComponentStore::ComponentStore;

    hardware::Return<void> createComponent_1_2(
            const hardware::hidl_string& name,
            const sp<hardware::media::c2::V1_2::IComponentListener>& listener,
            const sp<hardware::media::bufferpool::V2_0::IClientManager>& pool,
            createComponent_1_2_cb _hidl_cb) override;
};

}  // namespace android::openui::c2
