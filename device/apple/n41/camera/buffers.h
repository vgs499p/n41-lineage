// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cutils/native_handle.h>

#include "image.h"

// Android's graphics buffers, mapped to be written
bool lock_picture(buffer_handle_t handle, int width, int height, Picture* out);
// Android makes these smaller for smaller photos: `size` is set to what there is
uint8_t* lock_blob(buffer_handle_t handle, size_t* size);
void unlock_buffer(buffer_handle_t handle);
