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

// Wire protocol structures for the Goodix Delmar optical fingerprint TA (gftuc)
// over QSEECom modified commands.
#pragma once

#include <cstdint>

namespace openui::goodix {

// Target IDs inside GfCmdHeader::target.
constexpr uint32_t kTargetCore = 1000;
constexpr uint32_t kTargetAlgo = 1001;
constexpr uint32_t kTargetSensor = 1002;

// Core commands (target = 1000).
constexpr uint32_t kCmdSetActiveGroup = 0;
constexpr uint32_t kCmdAuthenticate = 1;
constexpr uint32_t kCmdPreEnroll = 2;
constexpr uint32_t kCmdEnroll = 3;
constexpr uint32_t kCmdPostEnroll = 4;
constexpr uint32_t kCmdGetAuthenticatorId = 5;
constexpr uint32_t kCmdRemove = 6;
constexpr uint32_t kCmdEnumerate = 7;
constexpr uint32_t kCmdCancel = 8;
constexpr uint32_t kCmdSaveTemplates = 9;
constexpr uint32_t kCmdSetHmacKey = 10;
constexpr uint32_t kCmdScreenState = 11;
constexpr uint32_t kCmdAfterAuthSuccess = 12;
constexpr uint32_t kCmdInitFinish = 13;

// Algo commands (target = 1001).
constexpr uint32_t kCmdAlgoInit = 0;
constexpr uint32_t kCmdAlgoEnrollImage = 1;
constexpr uint32_t kCmdAlgoAuthImage = 2;
constexpr uint32_t kCmdAlgoUpdateSensorIds = 15;
constexpr uint32_t kCmdAlgoAuthStop = 16;
constexpr uint32_t kCmdAlgoInitFakeParams = 20;
constexpr uint32_t kCmdAlgoEnrollProgressParam = 21;

// Sensor commands (target = 1002).
constexpr uint32_t kCmdSensorDetectInit = 0;
constexpr uint32_t kCmdSensorDetect = 1;
constexpr uint32_t kCmdSensorInit = 2;
constexpr uint32_t kCmdSensorCaptureImage = 3;
constexpr uint32_t kCmdSensorGetIrqType = 5;
constexpr uint32_t kCmdSensorSleep = 8;
constexpr uint32_t kCmdSensorWakeup = 9;
constexpr uint32_t kCmdSensorReadImage = 101;
constexpr uint32_t kCmdSensorLaterStageInit = 110;

// Operations passed to captureImage / readImage.
constexpr int32_t kOpEnroll = 1;
constexpr int32_t kOpAuthenticate = 2;

// Product / display panel IDs used by gftuc on tucana.
constexpr uint32_t kProductIdTucana = 2;
constexpr uint32_t kDisplayVendorSamsung = 6;   // panel_info contains "36"
constexpr uint32_t kDisplayVendorVisionox = 11; // default / other panels

// Persistent ION carveout workspace size expected by gftuc (2 MiB).
constexpr uint32_t kCarveoutSize = 0x200000;

// 64-byte QSEECom transport header placed in handle->ion_sbuffer.
struct __attribute__((packed)) GfQseeHeader {
    uint32_t cmd_buf_addr;   // 0x00: patched by QSEECom from ifd_data[0]
    uint32_t cmd_buf_len;    // 0x04
    uint32_t token;          // 0x08: monotonic request counter
    uint32_t pad0;           // 0x0c
    uint64_t time_ms;        // 0x10: local time of day in milliseconds
    uint32_t dump_level;     // 0x18: 0 (no TA log dump)
    int32_t status;          // 0x1c: TA transport status
    uint32_t carveout_addr;  // 0x20: patched by QSEECom from ifd_data[1]
    uint32_t carveout_len;   // 0x24: kCarveoutSize
    uint32_t reserved[6];    // 0x28..0x3f
};
static_assert(sizeof(GfQseeHeader) == 0x40, "GfQseeHeader must be 64 bytes");

// Common 28-byte header shared by every gftuc command payload.
struct __attribute__((packed)) GfCmdHeader {
    uint32_t version;      // 0x00
    uint32_t target;       // 0x04
    uint32_t cmd_id;       // 0x08
    int32_t result;        // 0x0c (0 = success)
    uint32_t reserved[3];  // 0x10..0x1b
};
static_assert(sizeof(GfCmdHeader) == 0x1c, "GfCmdHeader must be 28 bytes");

// --- Target 1000 (Core) ---

struct __attribute__((packed)) GfSetActiveGroupCmd {
    GfCmdHeader hdr;  // 0x00..0x1b
    uint32_t gid;     // 0x1c
    char path[256];   // 0x20..0x11f
};
static_assert(sizeof(GfSetActiveGroupCmd) == 0x120);

struct __attribute__((packed)) GfAuthenticateCmd {
    GfCmdHeader hdr;       // 0x00..0x1b
    uint32_t gid;          // 0x1c
    uint64_t operation_id; // 0x20
};
static_assert(sizeof(GfAuthenticateCmd) == 0x28);

struct __attribute__((packed)) GfPreEnrollCmd {
    GfCmdHeader hdr;    // 0x00..0x1b
    uint32_t pad;       // 0x1c
    uint64_t challenge; // 0x20 (out)
};
static_assert(sizeof(GfPreEnrollCmd) == 0x28);

struct __attribute__((packed)) GfEnrollCmd {
    GfCmdHeader hdr;         // 0x00..0x1b
    uint32_t gid;            // 0x1c
    uint8_t system_auth_flg; // 0x20 (0)
    uint8_t hat[69];         // 0x21..0x65 (hw_auth_token_t)
    uint8_t pad[6];          // 0x66..0x6b
};
static_assert(sizeof(GfEnrollCmd) == 0x6c);

struct __attribute__((packed)) GfGetAuthIdCmd {
    GfCmdHeader hdr;  // 0x00..0x1b
    uint32_t pad;     // 0x1c
    uint64_t auth_id; // 0x20 (out)
};
static_assert(sizeof(GfGetAuthIdCmd) == 0x28);

struct __attribute__((packed)) GfRemoveCmd {
    GfCmdHeader hdr;          // 0x00..0x1b
    uint32_t gid;             // 0x1c (in)
    uint32_t fid;             // 0x20 (in; 0 = all)
    uint32_t count;           // 0x24 (out)
    uint32_t removed_fid[20]; // 0x28..0x77 (out)
};
static_assert(sizeof(GfRemoveCmd) == 0x78);

struct __attribute__((packed)) GfEnumerateCmd {
    GfCmdHeader hdr;    // 0x00..0x1b
    uint32_t count;     // 0x1c (out)
    uint32_t gid[10];   // 0x20..0x47 (out)
    uint32_t fid[10];   // 0x48..0x6f (out)
};
static_assert(sizeof(GfEnumerateCmd) == 0x70);

struct __attribute__((packed)) GfSaveTemplatesCmd {
    GfCmdHeader hdr; // 0x00..0x1b
    uint32_t gid;    // 0x1c
    uint32_t fid;    // 0x20
};
static_assert(sizeof(GfSaveTemplatesCmd) == 0x24);

struct __attribute__((packed)) GfSetHmacKeyCmd {
    GfCmdHeader hdr;       // 0x00..0x1b
    uint8_t km_resp[256];  // 0x1c..0x11b (raw keymaster64 response)
};
static_assert(sizeof(GfSetHmacKeyCmd) == 0x11c);

struct __attribute__((packed)) GfScreenStateCmd {
    GfCmdHeader hdr;  // 0x00..0x1b
    uint32_t state;   // 0x1c
    uint32_t pad;     // 0x20
};
static_assert(sizeof(GfScreenStateCmd) == 0x24);

struct __attribute__((packed)) GfAfterAuthSuccessCmd {
    GfCmdHeader hdr;       // 0x00..0x1b
    uint32_t gid;          // 0x1c
    uint64_t operation_id; // 0x20
    uint32_t fid;          // 0x28
    uint8_t save_template; // 0x2c (out)
    uint8_t pad[3];        // 0x2d..0x2f
};
static_assert(sizeof(GfAfterAuthSuccessCmd) == 0x30);

// --- Target 1001 (Algo) ---

struct __attribute__((packed)) GfAlgoInitCmd {
    GfCmdHeader hdr;  // 0x00..0x1b
    uint32_t pad0;    // 0x1c
    uint32_t out_val; // 0x20
    uint32_t pad1;    // 0x24
};
static_assert(sizeof(GfAlgoInitCmd) == 0x28);

struct __attribute__((packed)) GfUpdateSensorIdsCmd {
    GfCmdHeader hdr;     // 0x00..0x1b
    uint32_t pad0;       // 0x1c
    uint64_t sensor_ids; // 0x20
};
static_assert(sizeof(GfUpdateSensorIdsCmd) == 0x28);

struct __attribute__((packed)) GfEnrollImageCmd {
    GfCmdHeader hdr;      // 0x00..0x1b
    uint32_t gid;         // 0x1c (out)
    uint32_t fid;         // 0x20 (out)
    uint32_t pad0;        // 0x24
    uint16_t remaining;   // 0x28 (out)
    uint8_t duplicate;    // 0x2a (out)
    uint8_t pad1;         // 0x2b
    int32_t temperature;  // 0x2c (in: millidegrees C from thermal_zone69)
    uint32_t reserved[2]; // 0x30..0x37
};
static_assert(sizeof(GfEnrollImageCmd) == 0x38);

struct __attribute__((packed)) GfAuthImageCmd {
    GfCmdHeader hdr;        // 0x00..0x1b
    uint32_t retry;         // 0x1c (in)
    uint32_t pad0;          // 0x20
    uint32_t auth_type;     // 0x24 (in: 0)
    uint32_t pad1;          // 0x28
    uint32_t gid;           // 0x2c (out)
    uint32_t fid;           // 0x30 (out)
    uint32_t pad2[2];       // 0x34..0x3b
    uint8_t hat[69];        // 0x3c..0x80 (out: hw_auth_token_t)
    uint8_t study_flag;     // 0x81 (out)
    uint16_t pad3;          // 0x82..0x83
    uint32_t pad4;          // 0x84
    uint64_t sensor_ids;    // 0x88 (in: 1ULL)
    uint8_t extra[0x20];    // 0x90..0xaf
};
static_assert(sizeof(GfAuthImageCmd) == 0xb0);

struct __attribute__((packed)) GfAuthStopCmd {
    GfCmdHeader hdr; // 0x00..0x1b
    uint32_t pad0;   // 0x1c
    uint32_t pad1;   // 0x20
    uint32_t fid;    // 0x24
};
static_assert(sizeof(GfAuthStopCmd) == 0x28);

// --- Target 1002 (Sensor) ---

struct __attribute__((packed)) GfSensorDetectCmd {
    GfCmdHeader hdr;   // 0x00..0x1b
    uint8_t info[16];  // 0x1c..0x2b (out)
};
static_assert(sizeof(GfSensorDetectCmd) == 0x2c);

struct __attribute__((packed)) GfSensorWakeupCmd {
    GfCmdHeader hdr; // 0x00..0x1b
    uint32_t flag;   // 0x1c
};
static_assert(sizeof(GfSensorWakeupCmd) == 0x20);

struct __attribute__((packed)) GfSensorIrqCmd {
    GfCmdHeader hdr;   // 0x00..0x1b
    uint32_t irq_type; // 0x1c (out)
};
static_assert(sizeof(GfSensorIrqCmd) == 0x20);

struct __attribute__((packed)) GfDelmarSensorInitCmd {
    GfCmdHeader hdr;     // 0x00..0x1b
    uint8_t data[0x104]; // 0x1c..0x11f
};
static_assert(sizeof(GfDelmarSensorInitCmd) == 0x120);

struct __attribute__((packed)) GfLaterStageInitCmd {
    GfCmdHeader hdr;       // 0x00..0x1b
    uint32_t product_id;   // 0x1c (in: kProductIdTucana)
    uint32_t display_type; // 0x20 (in: 6=Samsung, 11=Visionox)
    uint32_t pad;          // 0x24
    uint8_t hal_cfg[0xa8]; // 0x28..0xcf (out: 168-byte HAL config)
};
static_assert(sizeof(GfLaterStageInitCmd) == 0xd0);

struct __attribute__((packed)) GfCaptureImageCmd {
    GfCmdHeader hdr;     // 0x00..0x1b
    uint32_t retry;      // 0x1c
    int32_t op;          // 0x20 (1=enroll, 2=auth)
    uint32_t pad0;       // 0x24
    uint64_t sensor_ids; // 0x28 (1ULL)
    uint32_t pad1;       // 0x30
    uint32_t flag0;      // 0x34 (0)
    uint32_t flag1;      // 0x38 (0)
    uint32_t config4;    // 0x3c (0)
    uint8_t ui_state;    // 0x40 (0=normal HBM)
    uint8_t pad2[7];     // 0x41..0x47
};
static_assert(sizeof(GfCaptureImageCmd) == 0x48);

struct __attribute__((packed)) GfReadImageCmd {
    GfCmdHeader hdr;     // 0x00..0x1b
    uint32_t pad0;       // 0x1c
    uint64_t sensor_ids; // 0x20 (1ULL)
    uint8_t flags[4];    // 0x28..0x2b
    uint8_t extra[0x24]; // 0x2c..0x4f
};
static_assert(sizeof(GfReadImageCmd) == 0x50);

}  // namespace openui::goodix
