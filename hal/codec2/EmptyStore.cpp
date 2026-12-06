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

// From the sample StoreImpl of frameworks/av/media/codec2/hal/services/vendor.cpp, without its ion-usage and
// dmabuf-usage parameters: with no components there is nothing for them to configure.

#include "EmptyStore.h"

#include <C2Config.h>
#include <util/C2InterfaceHelper.h>

namespace android::openui::c2 {

namespace {

class EmptyStore : public C2ComponentStore {
  public:
    EmptyStore() : mReflectorHelper(std::make_shared<C2ReflectorHelper>()), mInterface(mReflectorHelper) {}

    ~EmptyStore() override = default;

    C2String getName() const override { return "openui.empty"; }

    c2_status_t createComponent(C2String /* name */,
                                std::shared_ptr<C2Component>* const /* component */) override {
        return C2_NOT_FOUND;
    }

    c2_status_t createInterface(C2String /* name */,
                                std::shared_ptr<C2ComponentInterface>* const /* interface */) override {
        return C2_NOT_FOUND;
    }

    std::vector<std::shared_ptr<const C2Component::Traits>> listComponents() override { return {}; }

    c2_status_t copyBuffer(std::shared_ptr<C2GraphicBuffer> /* src */,
                           std::shared_ptr<C2GraphicBuffer> /* dst */) override {
        return C2_OMITTED;
    }

    c2_status_t query_sm(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override {
        return mInterface.query(stackParams, heapParamIndices, C2_MAY_BLOCK, heapParams);
    }

    c2_status_t config_sm(const std::vector<C2Param*>& params,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        return mInterface.config(params, C2_MAY_BLOCK, failures);
    }

    std::shared_ptr<C2ParamReflector> getParamReflector() const override { return mReflectorHelper; }

    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return mInterface.querySupportedParams(params);
    }

    c2_status_t querySupportedValues_sm(std::vector<C2FieldSupportedValuesQuery>& fields) const override {
        return mInterface.querySupportedValues(fields, C2_MAY_BLOCK);
    }

  private:
    // No parameters: queries of any index answer C2_BAD_INDEX, the list of supported parameters is empty.
    class Interface : public C2InterfaceHelper {
      public:
        explicit Interface(const std::shared_ptr<C2ReflectorHelper>& helper) : C2InterfaceHelper(helper) {
            setDerivedInstance(this);
        }
        ~Interface() override = default;
    };

    std::shared_ptr<C2ReflectorHelper> mReflectorHelper;
    Interface mInterface;
};

}  // namespace

std::shared_ptr<C2ComponentStore> CreateEmptyStore() {
    return std::make_shared<EmptyStore>();
}

}  // namespace android::openui::c2
