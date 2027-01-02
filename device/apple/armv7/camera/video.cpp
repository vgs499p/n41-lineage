// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "camera-armv7"

#include "video.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>

#include <log/log.h>

#ifndef CAMERA_DRIVER
#define CAMERA_DRIVER "apple-h4isp"
#endif
// Newer than Android 12L's kernel headers, which may or may not have it
#ifndef V4L2_CID_CAMERA_ORIENTATION
#define V4L2_CID_CAMERA_ORIENTATION (V4L2_CID_CAMERA_CLASS_BASE + 34)
#endif

static int request(int fd, unsigned long what, void* arg) {
    int r;
    do {
        r = ioctl(fd, what, arg);
    } while (r < 0 && errno == EINTR);
    return r;
}

std::vector<std::string> Video::find() {
    std::vector<std::string> found;
    for (int i = 0; i < 16; i++) {
        const std::string path = "/dev/video" + std::to_string(i);
        int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
        if (fd < 0) continue;
        v4l2_capability cap = {};
        if (!request(fd, VIDIOC_QUERYCAP, &cap) && !strcmp(reinterpret_cast<char*>(cap.driver), CAMERA_DRIVER) &&
            (cap.device_caps & V4L2_CAP_VIDEO_CAPTURE)) {
            found.push_back(path);
        }
        ::close(fd);
    }
    return found;
}

bool Video::open(const std::string& path) {
    close();
    fd_ = ::open(path.c_str(), O_RDWR | O_CLOEXEC);
    if (fd_ < 0) ALOGE("%s: %s", path.c_str(), strerror(errno));
    return fd_ >= 0;
}

void Video::close() {
    stop();
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

int Video::orientation() const {
    v4l2_control c = {V4L2_CID_CAMERA_ORIENTATION, 0};
    return request(fd_, VIDIOC_G_CTRL, &c) ? -1 : c.value;
}

std::vector<Video::Mode> Video::modes() const {
    std::vector<Mode> out;
    v4l2_frmsizeenum size = {};
    size.pixel_format = V4L2_PIX_FMT_YUYV;
    for (; !request(fd_, VIDIOC_ENUM_FRAMESIZES, &size); size.index++) {
        if (size.type != V4L2_FRMSIZE_TYPE_DISCRETE) break;
        const int w = size.discrete.width, h = size.discrete.height;
        bool known = false;  // the driver uses the first of two modes of one size
        for (auto& m : out) known |= m.width == w && m.height == h;
        if (known) continue;
        v4l2_frmivalenum rate = {};
        rate.pixel_format = V4L2_PIX_FMT_YUYV;
        rate.width = w;
        rate.height = h;
        double fps = 0;
        for (; !request(fd_, VIDIOC_ENUM_FRAMEINTERVALS, &rate); rate.index++) {
            if (rate.type != V4L2_FRMIVAL_TYPE_DISCRETE || !rate.discrete.numerator) break;
            fps = std::max(fps, static_cast<double>(rate.discrete.denominator) / rate.discrete.numerator);
        }
        if (fps > 0) out.push_back({w, h, fps});
    }
    return out;
}

bool Video::give(int index) {
    v4l2_buffer b = {};
    b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    b.memory = V4L2_MEMORY_MMAP;
    b.index = index;
    return !request(fd_, VIDIOC_QBUF, &b);
}

bool Video::start(const Mode& mode) {
    if (on_ && mode.width == mode_.width && mode.height == mode_.height) return true;
    stop();
    v4l2_format f = {};
    f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    f.fmt.pix.width = mode.width;
    f.fmt.pix.height = mode.height;
    f.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
    f.fmt.pix.field = V4L2_FIELD_NONE;
    v4l2_requestbuffers r = {};
    r.count = kBuffers;
    r.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    r.memory = V4L2_MEMORY_MMAP;
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    bool ok = !request(fd_, VIDIOC_S_FMT, &f) && (int)f.fmt.pix.width == mode.width &&
              (int)f.fmt.pix.height == mode.height && f.fmt.pix.pixelformat == V4L2_PIX_FMT_YUYV &&
              !request(fd_, VIDIOC_REQBUFS, &r) && r.count >= 2;
    for (unsigned i = 0; ok && i < r.count; i++) {
        v4l2_buffer b = {};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        b.index = i;
        ok = !request(fd_, VIDIOC_QUERYBUF, &b);
        if (!ok) break;
        void* p = mmap(nullptr, b.length, PROT_READ, MAP_SHARED, fd_, b.m.offset);
        ok = p != MAP_FAILED;
        if (ok) buffers_.push_back({p, b.length});
        ok = ok && give(i);
    }
    ok = ok && !request(fd_, VIDIOC_STREAMON, &type);
    if (!ok) {
        ALOGE("%dx%d does not start: %s", mode.width, mode.height, strerror(errno));
        on_ = true;  // so that stop() cleans up
        stop();
        return false;
    }
    on_ = true;
    mode_ = mode;
    stride_ = f.fmt.pix.bytesperline;
    return true;
}

void Video::stop() {
    if (!on_) return;
    int type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request(fd_, VIDIOC_STREAMOFF, &type);
    for (auto& b : buffers_) munmap(b.data, b.size);
    buffers_.clear();
    v4l2_requestbuffers r = {};
    r.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    r.memory = V4L2_MEMORY_MMAP;
    request(fd_, VIDIOC_REQBUFS, &r);
    on_ = false;
    held_ = -1;
}

bool Video::next(int wait_ms, Frame* frame, int64_t* time) {
    if (!on_) return false;
    if (held_ >= 0 && !give(held_)) ALOGE("buffer %d: %s", held_, strerror(errno));
    held_ = -1;
    for (;;) {
        // Once one is there, only look whether a newer one is too
        pollfd p = {fd_, POLLIN, 0};
        int n = poll(&p, 1, held_ < 0 ? wait_ms : 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        v4l2_buffer b = {};
        b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        b.memory = V4L2_MEMORY_MMAP;
        if (request(fd_, VIDIOC_DQBUF, &b)) {
            ALOGE("frame: %s", strerror(errno));
            break;
        }
        if (b.flags & V4L2_BUF_FLAG_ERROR) {
            give(b.index);
            continue;
        }
        if (held_ >= 0) give(held_);
        held_ = b.index;
        *frame = {static_cast<uint8_t*>(buffers_[held_].data), stride_, mode_.width, mode_.height};
        *time = b.timestamp.tv_sec * 1000000000LL + b.timestamp.tv_usec * 1000LL;
    }
    return held_ >= 0;
}

void Video::control(uint32_t id, int value) {
    v4l2_control c = {id, value};
    if (request(fd_, VIDIOC_S_CTRL, &c)) ALOGE("control %x = %d: %s", id, value, strerror(errno));
}
