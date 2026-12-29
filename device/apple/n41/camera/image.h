// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <string>
#include <vector>

struct Rect {
    int x, y, w, h;
};

// What the camera gives: YUYV, full range BT.601, as JPEG and Android's YUV_420_888 have it
struct Frame {
    const uint8_t* data;
    int stride, width, height;
};

// 4:2:0, planar or interleaved
struct Picture {
    uint8_t *y, *cb, *cr;
    int y_stride, c_stride, c_step;
    int width, height;
};

// The largest part of `width` x `height` with the shape of `out_w` x `out_h`, made smaller by
// `zoom` (1 is all of it) around (cx, cy), which are 0 to 1
Rect crop_for(int width, int height, int out_w, int out_h, double zoom, double cx, double cy);

// Part of a frame, scaled to fill the picture
void convert(const Frame& in, const Rect& crop, const Picture& out);

struct Exif {
    std::string model, time;  // time is "2026:12:28 12:00:00"
    int orientation = 0;      // degrees clockwise
    float focal_length = 0, f_number = 0;
    bool has_gps = false;
    double latitude = 0, longitude = 0, altitude = 0;
    int64_t gps_time = 0;
    int thumb_w = 0, thumb_h = 0, thumb_quality = 85;
};

// Part of a frame as a JPEG file. Its size, or 0 if it does not fit.
size_t encode_jpeg(const Frame& in, const Rect& crop, int width, int height, int quality,
                   const Exif& exif, uint8_t* out, size_t room);
