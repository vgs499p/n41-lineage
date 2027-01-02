// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stdint.h>

#include <string>
#include <vector>

#include "image.h"

// One camera of the kernel's apple-h4isp driver
class Video {
  public:
    struct Mode {
        int width, height;
        double fps;
    };

    ~Video() { close(); }
    bool open(const std::string& path);
    void close();

    // 0 front, 1 back, or -1 if the driver does not say
    int orientation() const;
    std::vector<Mode> modes() const;

    // Both keep going if there is nothing to do
    bool start(const Mode& mode);
    void stop();

    // The newest frame that came after the last one, for up to `wait_ms`. It stays valid until
    // the next call. `time` is on CLOCK_MONOTONIC, in ns.
    bool next(int wait_ms, Frame* frame, int64_t* time);

    void control(uint32_t id, int value);

    static std::vector<std::string> find();

  private:
    static constexpr int kBuffers = 4;
    struct Buffer {
        void* data;
        size_t size;
    };
    bool give(int index);

    int fd_ = -1;
    bool on_ = false;
    Mode mode_ = {};
    int stride_ = 0;
    int held_ = -1;
    std::vector<Buffer> buffers_;
};
