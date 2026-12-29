// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#include "buffers.h"

#include <HandleImporter.h>
#include <android/hardware/graphics/mapper/4.0/IMapper.h>
#include <gralloctypes/Gralloc4.h>
#include <hardware/gralloc.h>

using ::android::hardware::camera::common::V1_0::helper::HandleImporter;
namespace mapper4 = ::android::hardware::graphics::mapper::V4_0;  // HandleImporter.h has the name IMapper
namespace gralloc4 = ::android::gralloc4;

// Android's camera service program already imported the buffers, in this same process
static HandleImporter& importer() {
    static HandleImporter* it = new HandleImporter();
    return *it;
}

bool lock_picture(buffer_handle_t handle, int width, int height, Picture* out) {
    auto l = importer().lockYCbCr(handle, GRALLOC_USAGE_SW_WRITE_OFTEN, {0, 0, width, height});
    if (!l.y || !l.cb || !l.cr) return false;
    *out = {static_cast<uint8_t*>(l.y), static_cast<uint8_t*>(l.cb), static_cast<uint8_t*>(l.cr),
            static_cast<int>(l.yStride), static_cast<int>(l.cStride), static_cast<int>(l.chromaStep),
            width, height};
    return true;
}

uint8_t* lock_blob(buffer_handle_t handle, size_t* size) {
    static const auto* mapper = new ::android::sp<mapper4::IMapper>(mapper4::IMapper::getService());
    uint64_t width = 0;
    if (*mapper == nullptr) return nullptr;
    (*mapper)->get(const_cast<native_handle_t*>(handle), gralloc4::MetadataType_Width,
                   [&](const auto& error, const auto& value) {
                       if (error != mapper4::Error::NONE || gralloc4::decodeWidth(value, &width)) width = 0;
                   });
    *size = width;
    return width ? static_cast<uint8_t*>(importer().lock(handle, GRALLOC_USAGE_SW_WRITE_OFTEN, width)) : nullptr;
}

void unlock_buffer(buffer_handle_t handle) {
    int fence = importer().unlock(handle);
    if (fence >= 0) importer().closeFence(fence);
}
