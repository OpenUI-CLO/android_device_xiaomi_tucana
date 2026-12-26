/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstddef>
#include <cstdint>

namespace openui::fpc {

// QSEECom app & ION parameters for the signed fpctuc TrustZone TA.
constexpr const char* kTaDir = "/vendor/firmware_mnt/image";
constexpr const char* kTaName = "fpctuc";
constexpr const char* kKeymasterName = "keymaster64";
constexpr uint32_t kQseeSbLen = 0x80;        // 64B request + 64B response
constexpr uint32_t kQseeCmdBufLen = 0x40;
constexpr uint32_t kQseeRespBufLen = 0x40;
constexpr uint32_t kDefaultSharedSize = 0x70;
constexpr uint32_t kDbChunkSize = 32 * 1024;
constexpr uint32_t kIonQseecomHeapMask = 1u << 27;
constexpr uint32_t kMaxTemplates = 5;

// Keymaster64 command to retrieve the encapsulated HMAC auth token key.
constexpr uint32_t kKmCmdGetAuthTokenKey = 0x205;
constexpr uint32_t kKmCmdVersion = 0x2;

// fpctuc command target groups.
constexpr uint32_t kTargetHwAuth = 3;
constexpr uint32_t kTargetDb = 4;
constexpr uint32_t kTargetSensor = 10;
constexpr uint32_t kTargetBio = 11;

// Target 3 (HW Auth) command IDs.
constexpr uint32_t kCmdSetAuthChallenge = 1;
constexpr uint32_t kCmdGetEnrolChallenge = 2;
constexpr uint32_t kCmdAuthorizeEnrol = 3;
constexpr uint32_t kCmdGetAuthResult = 4;
constexpr uint32_t kCmdInitHwAuth = 5;

// Target 4 (Host-stored encrypted template DB) command IDs.
constexpr uint32_t kCmdDbGetSize = 6;
constexpr uint32_t kCmdDbIoBegin = 14;
constexpr uint32_t kCmdDbIoEnd = 15;
constexpr uint32_t kCmdDbReadChunk = 16;   // TA -> host (store)
constexpr uint32_t kCmdDbWriteChunk = 17;  // host -> TA (load)

constexpr uint32_t kDbDirStore = 0;
constexpr uint32_t kDbDirLoad = 1;

// Target 10 (Optical sensor) command IDs.
constexpr uint32_t kCmdSensorInit = 0;
constexpr uint32_t kCmdSensorCaptureImage = 4;
constexpr uint32_t kCmdSensorPostInit = 5;
constexpr uint32_t kCmdSensorGetOtpInfo = 6;
constexpr uint32_t kCmdSensorCapturePowerOn = 11;

// Target 11 (Biometrics) command IDs.
constexpr uint32_t kCmdBioInit = 0;
constexpr uint32_t kCmdBeginEnrol = 1;
constexpr uint32_t kCmdEnrol = 2;
constexpr uint32_t kCmdEndEnrol = 3;
constexpr uint32_t kCmdIdentify = 4;
constexpr uint32_t kCmdUpdateTemplate = 5;
constexpr uint32_t kCmdLoadEmptyDb = 7;
constexpr uint32_t kCmdGetFingerIds = 8;
constexpr uint32_t kCmdDeleteTemplate = 9;
constexpr uint32_t kCmdSetGid = 10;
constexpr uint32_t kCmdGetTemplateDbId = 11;
constexpr uint32_t kCmdLoadInstanceData = 19;

// Capture status codes returned in FpcSensorCaptureCmd::status.
constexpr uint32_t kCaptureStatusOk = 0;
constexpr uint32_t kCaptureStatusBadQuality = 1;
constexpr uint32_t kCaptureStatusFingerLost = 2;
constexpr uint32_t kCaptureStatusWaitTime = 3;
constexpr uint32_t kCaptureStatusLowCoverage = 4;

// Extract FPC base error code from a packed TA return value.
inline int32_t decodeFpcError(int32_t raw) {
    const uint32_t u = static_cast<uint32_t>(raw);
    const uint32_t tag = (u >> 26) & 0x1fu;
    if (tag == 0 || tag == 0x1fu) {
        return raw;
    }
    const int32_t code = static_cast<int32_t>((u >> 20) & 0x3fu);
    return raw <= 0 ? -code : code;
}

// FPC sensor SPI/bus retryable error codes (-17, -14, -13).
inline bool isRetryableSensorError(int32_t raw) {
    const int32_t err = decodeFpcError(raw);
    return err == -17 || err == -14 || err == -13;
}

// QSEECom 64-byte request header in handle->ion_sbuffer[0..63].
// ifd_data[0] patches the physical address of the shared ION buffer at offset 4.
struct __attribute__((packed)) FpcQseeReq {
    uint32_t shared_len;      // 0x00: page-aligned shared ION buffer length
    uint32_t shared_paddr;    // 0x04: patched by QSEECom_send_modified_cmd
    uint8_t reserved[56];     // 0x08..0x3f
};
static_assert(sizeof(FpcQseeReq) == 0x40);
static_assert(offsetof(FpcQseeReq, shared_paddr) == 0x04);

// QSEECom 64-byte response header in handle->ion_sbuffer[64..127].
struct __attribute__((packed)) FpcQseeResp {
    int32_t status;           // 0x00: >= 0 success, < 0 TA error
    uint8_t reserved[60];     // 0x04..0x3f
};
static_assert(sizeof(FpcQseeResp) == 0x40);

// Common 8-byte header at the start of every fpctuc shared-buffer payload.
struct __attribute__((packed)) FpcCmdHeader {
    uint32_t target;          // 0x00
    uint32_t cmd_id;          // 0x04
};
static_assert(sizeof(FpcCmdHeader) == 0x08);

// --- Target 3 (HW Auth) ---

struct __attribute__((packed)) FpcChallengeCmd {
    FpcCmdHeader hdr;         // 0x00..0x07
    uint64_t challenge;       // 0x08..0x0f (in for 3/1, out for 3/2)
};
static_assert(sizeof(FpcChallengeCmd) == 0x10);

struct __attribute__((packed)) FpcBlobCmdHeader {
    FpcCmdHeader hdr;         // 0x00..0x07
    uint32_t data_len;        // 0x08..0x0b
    // Followed immediately by data[data_len] at offset 0x0c.
};
static_assert(sizeof(FpcBlobCmdHeader) == 0x0c);

// --- Target 4 (Template DB host I/O) ---

struct __attribute__((packed)) FpcDbSizeCmd {
    FpcCmdHeader hdr;         // 0x00..0x07
    uint32_t size;            // 0x08..0x0b (in: 0, out: serialized DB size)
};
static_assert(sizeof(FpcDbSizeCmd) == 0x0c);

struct __attribute__((packed)) FpcDbIoBeginCmd {
    FpcCmdHeader hdr;         // 0x00..0x07
    uint32_t reserved;        // 0x08..0x0b
    uint32_t direction;       // 0x0c..0x0f (0=store, 1=load)
    uint32_t total_size;      // 0x10..0x13
};
static_assert(sizeof(FpcDbIoBeginCmd) == 0x14);

// --- Target 10 (Optical sensor) ---

struct __attribute__((packed)) FpcSensorCaptureCmd {
    FpcCmdHeader hdr;         // 0x00..0x07 (10, 4)
    uint32_t reserved0;       // 0x08..0x0b
    uint32_t flags;           // 0x0c..0x0f (0)
    uint32_t capture_status;  // 0x10..0x13 (out)
    uint32_t capture_type;    // 0x14..0x17 (in)
};
static_assert(sizeof(FpcSensorCaptureCmd) == 0x18);

// --- Target 11 (Biometrics) ---

struct __attribute__((packed)) FpcBioU32Cmd {
    FpcCmdHeader hdr;         // 0x00..0x07
    uint32_t value;           // 0x08..0x0b (gid / fid / remaining / updated)
};
static_assert(sizeof(FpcBioU32Cmd) == 0x0c);

struct __attribute__((packed)) FpcIdentifyCmd {
    FpcCmdHeader hdr;         // 0x00..0x07 (11, 4)
    uint32_t fid;             // 0x08..0x0b (out: 0 if no match)
    uint32_t coverage;        // 0x0c..0x0f (out)
    uint32_t quality;         // 0x10..0x13 (out)
};
static_assert(sizeof(FpcIdentifyCmd) == 0x14);

struct __attribute__((packed)) FpcGetFingerIdsCmd {
    FpcCmdHeader hdr;                  // 0x00..0x07 (11, 8)
    uint32_t count;                    // 0x08..0x0b (in: max_count, out: actual count)
    uint32_t fids[kMaxTemplates];      // 0x0c..0x1f (out)
};
static_assert(sizeof(FpcGetFingerIdsCmd) == 0x20);

struct __attribute__((packed)) FpcGetDbIdCmd {
    FpcCmdHeader hdr;         // 0x00..0x07 (11, 11)
    uint64_t reserved;        // 0x08..0x0f
    uint64_t db_id;           // 0x10..0x17 (out: authenticator_id)
};
static_assert(sizeof(FpcGetDbIdCmd) == 0x18);

}  // namespace openui::fpc
