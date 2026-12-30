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
#include "VendorComponentStore.h"

#include <C2Config.h>
#include <codec2/hidl/1.2/Component.h>
#include <codec2/hidl/1.2/ComponentInterface.h>

#include <utility>

namespace android::openui::c2 {

namespace {

using hardware::Return;
using hardware::Void;
using hardware::media::bufferpool::V2_0::IClientManager;
using hardware::media::c2::V1_0::Status;
using hardware::media::c2::V1_2::IComponentListener;
using hardware::media::c2::V1_2::utils::Component;
using hardware::media::c2::V1_2::utils::ComponentInterface;
using hardware::media::c2::V1_2::utils::ComponentStore;

constexpr uint32_t kVenusNv12 = 0x7fa30c04;   // linear, aligned for Venus
constexpr uint32_t kYcbcr420888 = 0x23;

class DecoderInterface : public C2ComponentInterface {
  public:
    explicit DecoderInterface(std::shared_ptr<C2ComponentInterface> intf) : mIntf(std::move(intf)) {}

    C2String getName() const override { return mIntf->getName(); }

    c2_node_id_t getId() const override { return mIntf->getId(); }

    c2_status_t query_vb(const std::vector<C2Param*>& stackParams,
                         const std::vector<C2Param::Index>& heapParamIndices, c2_blocking_t mayBlock,
                         std::vector<std::unique_ptr<C2Param>>* const heapParams) const override {
        return mIntf->query_vb(stackParams, heapParamIndices, mayBlock, heapParams);
    }

    c2_status_t config_vb(const std::vector<C2Param*>& params, c2_blocking_t mayBlock,
                          std::vector<std::unique_ptr<C2SettingResult>>* const failures) override {
        for (C2Param* param : params) {
            auto* format = C2StreamPixelFormatInfo::output::From(param);
            if (format != nullptr && format->value == kVenusNv12) {
                format->value = kYcbcr420888;
            }
        }
        return mIntf->config_vb(params, mayBlock, failures);
    }

    c2_status_t createTunnel_sm(c2_node_id_t target) override { return mIntf->createTunnel_sm(target); }

    c2_status_t releaseTunnel_sm(c2_node_id_t target) override { return mIntf->releaseTunnel_sm(target); }

    c2_status_t querySupportedParams_nb(
            std::vector<std::shared_ptr<C2ParamDescriptor>>* const params) const override {
        return mIntf->querySupportedParams_nb(params);
    }

    c2_status_t querySupportedValues_vb(std::vector<C2FieldSupportedValuesQuery>& fields,
                                        c2_blocking_t mayBlock) const override {
        return mIntf->querySupportedValues_vb(fields, mayBlock);
    }

  private:
    const std::shared_ptr<C2ComponentInterface> mIntf;
};

// Only the interface is wrapped. The C2Component has to stay the blob's own: it looks up its block pools with it.
struct VendorComponent : public Component {
    VendorComponent(const std::shared_ptr<C2Component>& component, const sp<IComponentListener>& listener,
                    const sp<ComponentStore>& store, const sp<IClientManager>& pool)
        : Component(component, listener, store, pool) {
        const std::shared_ptr<C2ComponentInterface> intf = component->intf();
        if (mInit == C2_OK && intf->getName().find(".decoder") != std::string::npos) {
            mInterface = new ComponentInterface(std::make_shared<DecoderInterface>(intf), mMultiAccessUnitIntf,
                                                store->getParameterCache());
            mInit = mInterface->status();
        }
    }

    void init() { initListener(this); }
};

}  // namespace

// As ComponentStore::createComponent_1_2(), with VendorComponent.
Return<void> VendorComponentStore::createComponent_1_2(const hardware::hidl_string& name,
                                                       const sp<IComponentListener>& listener,
                                                       const sp<IClientManager>& pool,
                                                       createComponent_1_2_cb _hidl_cb) {
    sp<VendorComponent> component;
    std::shared_ptr<C2Component> c2component;
    auto status = static_cast<Status>(mStore->createComponent(name, &c2component));

    if (status == Status::OK) {
        onInterfaceLoaded(c2component->intf());
        component = new VendorComponent(c2component, listener, this, pool);
        reportComponentBirth(component.get());
        if (component->status() == C2_OK) {
            component->init();
        }
        status = static_cast<Status>(component->status());
    }
    _hidl_cb(status, component);
    return Void();
}

}  // namespace android::openui::c2
