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

// h5a, fast path: the store is QTI's, in the MIUI R blob libqcodec2.so (vendor/xiaomi/tucana).

#define LOG_TAG "openui-c2-qc2"

#include "VendorStore.h"

#include <android-base/logging.h>

namespace qc2 {

// The only symbol of libqcodec2 that this service uses: _ZN3qc217QC2ComponentStore3GetEv,
// "qc2::QC2ComponentStore::Get()". Checked on the arm64 code of the blob: a static member function
// (it does not read x0) that returns a std::shared_ptr<C2ComponentStore> through x8, the C2ComponentStore
// subobject at offset 0 of the object. Declaring the class here without its body is enough to call it;
// QTI's header is not needed.
class QC2ComponentStore {
  public:
    static std::shared_ptr<C2ComponentStore> Get();
};

}  // namespace qc2

namespace android::openui::c2 {

std::shared_ptr<C2ComponentStore> CreateVendorStore() {
    std::shared_ptr<C2ComponentStore> store = qc2::QC2ComponentStore::Get();
    if (store == nullptr) {
        LOG(ERROR) << "qc2::QC2ComponentStore::Get() returned no store";
        return nullptr;
    }
    LOG(INFO) << "QTI Codec2 store: " << store->getName();
    return store;
}

}  // namespace android::openui::c2
