/*
 * Copyright (C) 2026 The OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "FpctucProtocol.h"

#include <gtest/gtest.h>

namespace openui::fpc {

TEST(FpcProtocolTest, WireStructLayouts) {
    EXPECT_EQ(sizeof(FpcQseeReq), 0x40u);
    EXPECT_EQ(offsetof(FpcQseeReq, shared_len), 0x00u);
    EXPECT_EQ(offsetof(FpcQseeReq, shared_paddr), 0x04u);
    EXPECT_EQ(sizeof(FpcQseeResp), 0x40u);

    EXPECT_EQ(sizeof(FpcCmdHeader), 0x08u);
    EXPECT_EQ(sizeof(FpcChallengeCmd), 0x10u);
    EXPECT_EQ(offsetof(FpcChallengeCmd, challenge), 0x08u);

    EXPECT_EQ(sizeof(FpcBlobCmdHeader), 0x0cu);
    EXPECT_EQ(offsetof(FpcBlobCmdHeader, data_len), 0x08u);

    EXPECT_EQ(sizeof(FpcDbSizeCmd), 0x0cu);
    EXPECT_EQ(sizeof(FpcDbIoBeginCmd), 0x14u);
    EXPECT_EQ(offsetof(FpcDbIoBeginCmd, direction), 0x0cu);
    EXPECT_EQ(offsetof(FpcDbIoBeginCmd, total_size), 0x10u);

    EXPECT_EQ(sizeof(FpcSensorCaptureCmd), 0x18u);
    EXPECT_EQ(offsetof(FpcSensorCaptureCmd, capture_status), 0x10u);
    EXPECT_EQ(offsetof(FpcSensorCaptureCmd, capture_type), 0x14u);

    EXPECT_EQ(sizeof(FpcBioU32Cmd), 0x0cu);
    EXPECT_EQ(sizeof(FpcIdentifyCmd), 0x14u);
    EXPECT_EQ(sizeof(FpcGetFingerIdsCmd), 0x20u);
    EXPECT_EQ(offsetof(FpcGetFingerIdsCmd, fids), 0x0cu);

    EXPECT_EQ(sizeof(FpcGetDbIdCmd), 0x18u);
    EXPECT_EQ(offsetof(FpcGetDbIdCmd, db_id), 0x10u);
}

TEST(FpcProtocolTest, ErrorDecodingAndRetryableDetection) {
    EXPECT_EQ(decodeFpcError(0), 0);
    EXPECT_EQ(decodeFpcError(-13), -13);
    EXPECT_EQ(decodeFpcError(-14), -14);
    EXPECT_EQ(decodeFpcError(-17), -17);

    // Packed negative FPC error: sign bit 31 = 1, tag bits [30:26] = 1, code bits [25:20] = 13.
    const int32_t packed13 = static_cast<int32_t>(0x80000000u | (1u << 26) | (13u << 20));
    EXPECT_EQ(decodeFpcError(packed13), -13);
    EXPECT_TRUE(isRetryableSensorError(packed13));

    const int32_t packed14 = static_cast<int32_t>(0x80000000u | (2u << 26) | (14u << 20));
    EXPECT_TRUE(isRetryableSensorError(packed14));

    const int32_t packed17 = static_cast<int32_t>(0x80000000u | (3u << 26) | (17u << 20));
    EXPECT_TRUE(isRetryableSensorError(packed17));

    const int32_t packedOther = static_cast<int32_t>(0x80000000u | (1u << 26) | (5u << 20));
    EXPECT_EQ(decodeFpcError(packedOther), -5);
    EXPECT_FALSE(isRetryableSensorError(packedOther));
}

}  // namespace openui::fpc
