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

// Entry points of the prebuilt libgf_hal.so used by the Goodix FOD module. Non-virtual calls
// resolve by symbol, so only names and argument types matter. Virtual calls go through the
// vtables of libgf_hal: the declaration order of the virtual methods must match them, so do not
// reorder or insert virtual methods. Return types of methods whose result is ignored are a guess.
#pragma once

#include <cstddef>
#include <cstdint>

// Same layout as fingerprint_msg_t: libgf_hal passes these to the notify callback unchanged.
struct gf_fingerprint_msg;

// Sensor position passed to DelmarSensor::setCoordinateInfo().
struct gf_delmar_coordinate_info_t {
    int32_t touch_x;   // press position, or the sensor center when there is none
    int32_t touch_y;
    int32_t center_x;  // config word 0
    int32_t center_y;  // config word 1
    int32_t config4;   // config word 4
    int32_t radius;    // config word 2
};
static_assert(sizeof(gf_delmar_coordinate_info_t) == 24, "layout used by libgf_hal");

enum gf_event_type_t {
    GF_EVENT_FINGER_DOWN = 2,
    GF_EVENT_FINGER_UP = 4,
};

void xiaomi_perf_lock_init();
void xiaomi_perf_lock_acquire(int duration_ms);
void xiaomi_perf_lock_release();

namespace goodix {

struct GoodixSensorConfig;

class MsgBus {
  public:
    struct Message;
};

class HalContext {
  public:
    virtual ~HalContext();     // slots 0x00 and 0x08
    virtual int32_t init();    // 0x10
    virtual int32_t deinit();  // 0x18
    virtual int32_t reInit();  // 0x20
};

class HalContextExt : public HalContext {
  public:
    HalContextExt();
    ~HalContextExt() override;
    int32_t init() override;
    int32_t deinit() override;
};

// Allocation size of HalContextExt used by the prebuilt module.
constexpr size_t kHalContextExtSize = 304;

void registerService(HalContext* context);

class FingerprintCore {
  public:
    FingerprintCore() = delete;
    uint64_t preEnroll();
    int32_t enroll(const void* hat, uint32_t gid, uint32_t timeoutSec);
    int32_t postEnroll();
    uint64_t getAuthenticatorId();
    int32_t cancel(bool arg);
    int32_t enumerate();
    int32_t remove(uint32_t gid, uint32_t fid);
    int32_t setActiveGroup(uint32_t gid, const char* path);
    int32_t authenticate(unsigned long operationId, uint32_t gid);
    int32_t setNotify(void (*notify)(const gf_fingerprint_msg* msg));
};

class CustomizedFingerprintCore : public FingerprintCore {
  public:
    void setClientCancel(bool cancel);
};

class EventCenter {
  public:
    EventCenter() = delete;
    int32_t postEvent(gf_event_type_t type);
};

class Sensor {
  public:
    virtual ~Sensor();                                         // 0x00, 0x08
    virtual int32_t onMessage(const MsgBus::Message& msg);     // 0x10
    virtual int32_t init();                                    // 0x18
    virtual int32_t captureImage(int32_t op, uint32_t retry);  // 0x20
    virtual int32_t getIrqEventType();                         // 0x28
    virtual int32_t sleepSensor();                             // 0x30
    virtual int32_t wakeupSensor();                            // 0x38
    virtual int32_t setSensorUIReady();                        // 0x40
    virtual int32_t clearSensorUIReady();                      // 0x48
};

class DelmarSensor : public Sensor {
  public:
    int32_t updateSensorPriority();
    int32_t setCoordinateInfo(gf_delmar_coordinate_info_t* info);
};

class SensorConfigProvider {
  public:
    virtual ~SensorConfigProvider();                                       // 0x00, 0x08
    virtual int32_t getConfig(GoodixSensorConfig* config, int32_t count);  // 0x10
};

// Field offsets inside libgf_hal objects, read the same way as the prebuilt module does.
constexpr size_t kContextCore = 0x08;            // CustomizedFingerprintCore*
constexpr size_t kContextSensor = 0x10;          // DelmarSensor*
constexpr size_t kContextEvents = 0x28;          // EventCenter*
constexpr size_t kSensorCancelByte = 0x38;       // byte cleared by cancel(); meaning unknown
constexpr size_t kSensorCount = 0x64;            // int32_t number of sensors
constexpr size_t kSensorConfigProvider = 0x90;   // SensorConfigProvider*
constexpr size_t kSensorUiState = 0x98;          // byte set from the FOD illumination command

}  // namespace goodix
