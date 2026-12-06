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

#include <memory>

#include <C2Component.h>

namespace android::openui::c2 {

// The C2ComponentStore that service.cpp serves as IComponentStore/default.
//
// This is the only seam between the service and the codec implementation. h5a links it to QTI's
// libqcodec2 (VendorStoreQc2.cpp, the fast path). A store of our own on external/v4l2_codec2 (the
// open path) only has to provide another definition of this function in another source file and be
// picked in Android.bp: service.cpp, the .rc, the VINTF fragment, the sepolicy and the media XML
// names stay as they are, as long as the component names listed in media_codecs_c2.xml are kept or
// the XML is changed with them.
//
// Returns nullptr if the store cannot be created; service.cpp then serves the empty store (EmptyStore.h).
std::shared_ptr<C2ComponentStore> CreateVendorStore();

}  // namespace android::openui::c2
