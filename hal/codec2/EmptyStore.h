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

// A C2ComponentStore with no components and no store parameters.
//
// service.cpp serves it as IComponentStore/default when the vendor store is switched off or cannot be
// created. The instance is declared in the VINTF manifest, so the framework (Codec2Client::CreateFromService,
// libhidl getService) waits for it without a time limit: not registering it would block every codec, the
// software ones of the media APEX included. Registered with no components, the framework lists none from it and
// uses the software codecs. It does not depend on the vendor store (fast or open path).
std::shared_ptr<C2ComponentStore> CreateEmptyStore();

}  // namespace android::openui::c2
