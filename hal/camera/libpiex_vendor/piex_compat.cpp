/*
 * Copyright (C) 2026 OpenUI Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Legacy 2-argument ABI compatibility wrapper for AOSP libpiex on vendor.
 * Preserves the modern 3-argument symbol while exporting the pre-A14
 * GetPreviewImageData(StreamInterface*, PreviewImageData*) overload
 * required by com.qti.node.watermark.so.
 */

#include "src/piex.h"

namespace piex {

Error GetPreviewImageData(StreamInterface* data, PreviewImageData* preview_image_data) {
    return GetPreviewImageData(
        data, preview_image_data,
        static_cast<image_type_recognition::RawImageTypes*>(nullptr));
}

}  // namespace piex
