/*
 * Copyright 2026 the n41-lineage authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The iPhone 5's accelerometer (LIS3DSH) and gyroscope (AP3GDL) through Linux's IIO.
 *
 * Reading a value from sysfs makes the driver power the chip up and down each time, for
 * every axis. So this uses IIO buffers instead, filled at the asked rate by a timer:
 * init.n41.rc makes one hrtimer trigger per sensor, named as in kChips.
 */
#define LOG_TAG "sensors-n41"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <deque>
#include <mutex>
#include <string>

#include <hardware/hardware.h>
#include <hardware/sensors.h>
#include <log/log.h>

#ifndef IIO_DIR
#define IIO_DIR "/sys/bus/iio/devices"
#define DEV_DIR "/dev"
#endif

namespace {

constexpr int kMaxHz = 100;

struct Chip {
    const char* trigger;
    const char* channel;  // also how the chip is found
    float range;          // at least this much, m/s^2 or rad/s
    int8_t axes[3];       // the chip's axes on Android's: x right, y up, z out of the screen
};

// From "orientation" in Apple's device tree. The gyroscope's is used as it is: diag(-1, 1, -1).
// The accelerometer's is diag(1, 1, -1), but iOS reports gravity where Android reports what
// holds the phone up, the opposite sign.
constexpr Chip kChips[] = {
    {"n41-accel", "in_accel", 39.0f, {-1, -1, 1}},
    {"n41-gyro", "in_anglvel", 17.4f, {-1, 1, -1}},
};
constexpr int kCount = 2;

const sensor_t kSensors[kCount] = {
    {
        .name = "LIS3DSH accelerometer", .vendor = "STMicroelectronics", .version = 1,
        .handle = 0, .type = SENSOR_TYPE_ACCELEROMETER,
        .maxRange = 39.2f, .resolution = 0.0012f, .power = 0.25f,
        .minDelay = 1000000 / kMaxHz, .fifoReservedEventCount = 0, .fifoMaxEventCount = 0,
        .stringType = SENSOR_STRING_TYPE_ACCELEROMETER, .requiredPermission = "",
        .maxDelay = 1000000, .flags = SENSOR_FLAG_CONTINUOUS_MODE, .reserved = {},
    },
    {
        .name = "AP3GDL gyroscope", .vendor = "STMicroelectronics", .version = 1,
        .handle = 1, .type = SENSOR_TYPE_GYROSCOPE,
        .maxRange = 34.9f, .resolution = 0.0013f, .power = 6.0f,
        .minDelay = 1000000 / kMaxHz, .fifoReservedEventCount = 0, .fifoMaxEventCount = 0,
        .stringType = SENSOR_STRING_TYPE_GYROSCOPE, .requiredPermission = "",
        .maxDelay = 1000000, .flags = SENSOR_FLAG_CONTINUOUS_MODE, .reserved = {},
    },
};

// What the kernel puts in the buffer: three 16-bit axes, then the time on an 8-byte boundary
struct Record {
    int16_t axis[3];
    int16_t pad;
    int64_t time;
};
static_assert(sizeof(Record) == 16, "IIO record");

std::string get(const std::string& path) {
    char buf[256];
    int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return "";
    ssize_t n = read(fd, buf, sizeof(buf));
    close(fd);
    while (n > 0 && (buf[n - 1] == '\n' || buf[n - 1] == ' ')) n--;
    return n > 0 ? std::string(buf, n) : "";
}

bool put(const std::string& path, const std::string& value) {
    int fd = open(path.c_str(), O_WRONLY | O_CLOEXEC);
    bool ok = fd >= 0 && write(fd, value.data(), value.size()) == (ssize_t)value.size();
    if (!ok) ALOGE("%s <- %s: %s", path.c_str(), value.c_str(), strerror(errno));
    if (fd >= 0) close(fd);
    return ok;
}

// The first value in a list like "0.1 0.2 0.4" that is at least `least`, or else the last
std::string at_least(const std::string& list, double least) {
    std::string pick;
    for (size_t at = 0; at < list.size();) {
        size_t end = std::min(list.find(' ', at), list.size());
        if (end > at) {
            pick = list.substr(at, end - at);
            if (atof(pick.c_str()) >= least) break;
        }
        at = end + 1;
    }
    return pick;
}

// "iio:device*" or "trigger*" for which `test` holds, or ""
template <typename F>
std::string find(const char* prefix, F test) {
    std::string found;
    DIR* dir = opendir(IIO_DIR);
    if (!dir) return found;
    while (dirent* e = readdir(dir)) {
        if (strncmp(e->d_name, prefix, strlen(prefix))) continue;
        if (test(std::string(IIO_DIR "/") + e->d_name)) {
            found = e->d_name;
            break;
        }
    }
    closedir(dir);
    return found;
}

struct Sensor {
    std::string dir;
    int fd = -1;
    float scale = 0;
    int hz = 15;
    bool on = false;
};

struct Device {
    sensors_poll_device_1 hw;  // first: Android hands this pointer back
    std::mutex lock;
    Sensor sensor[kCount];
    std::deque<sensors_event_t> flushed;
    int wake = -1;
};

Device* dev_of(sensors_poll_device_1* d) { return reinterpret_cast<Device*>(d); }

// Finds the chip and sets what stays the same. False if it is not there.
bool set_up(int i, Sensor* s) {
    const Chip& chip = kChips[i];
    const std::string channel = chip.channel;
    if (s->fd >= 0) return true;
    std::string name = find("iio:device", [&](const std::string& d) {
        return !access((d + "/" + channel + "_x_raw").c_str(), F_OK);
    });
    if (name.empty()) {
        ALOGE("no %s", kSensors[i].name);
        return false;
    }
    s->dir = std::string(IIO_DIR "/") + name;
    const std::string scan = s->dir + "/scan_elements/";
    for (const char* axis : {"_x", "_y", "_z"}) {
        std::string type = get(scan + channel + axis + "_type");
        if (type != "le:s16/16>>0") {
            ALOGE("%s: unexpected format %s", kSensors[i].name, type.c_str());
            return false;
        }
    }
    // A buffer left on by a service that died would refuse the changes below
    put(s->dir + "/buffer/enable", "0");
    // The scales are listed per step of the 16-bit value. Setting one axis sets all of them.
    std::string scale = at_least(get(s->dir + "/" + channel + "_scale_available"), chip.range / 32768);
    if (!scale.empty()) put(s->dir + "/" + channel + "_x_scale", scale);
    s->scale = atof(get(s->dir + "/" + channel + "_x_scale").c_str());
    if (!(s->scale > 0)) {
        ALOGE("%s: no scale", kSensors[i].name);
        return false;
    }
    bool ok = put(s->dir + "/current_timestamp_clock", "boottime");  // Android's own clock
    for (const char* axis : {"_x_en", "_y_en", "_z_en"}) ok &= put(scan + channel + axis, "1");
    ok &= put(scan + "in_timestamp_en", "1");
    if (!ok) return false;
    s->fd = open((std::string(DEV_DIR "/") + name).c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (s->fd < 0) ALOGE("%s: %s", name.c_str(), strerror(errno));
    return s->fd >= 0;
}

bool stop(Sensor* s) {
    bool ok = put(s->dir + "/buffer/enable", "0");
    Record old[16];
    while (read(s->fd, old, sizeof(old)) > 0) {
    }
    return ok;
}

bool start(int i, Sensor* s) {
    std::string trigger = find("trigger", [&](const std::string& d) {
        return get(d + "/name") == kChips[i].trigger;
    });
    if (trigger.empty()) {
        ALOGE("no trigger %s", kChips[i].trigger);
        return false;
    }
    // The chip measures at least as often as it is read
    std::string rate = at_least(get(s->dir + "/sampling_frequency_available"), s->hz);
    if (!rate.empty()) put(s->dir + "/sampling_frequency", rate);
    return put(std::string(IIO_DIR "/") + trigger + "/sampling_frequency", std::to_string(s->hz)) &&
           put(s->dir + "/trigger/current_trigger", kChips[i].trigger) &&
           put(s->dir + "/buffer/enable", "1");
}

int activate(sensors_poll_device_t* d, int handle, int enabled) {
    auto* dev = reinterpret_cast<Device*>(d);
    if (handle < 0 || handle >= kCount) return -EINVAL;
    std::lock_guard<std::mutex> guard(dev->lock);
    Sensor* s = &dev->sensor[handle];
    if (s->on == !!enabled) return 0;
    if (!enabled) {
        s->on = false;
        return stop(s) ? 0 : -EIO;
    }
    if (!set_up(handle, s) || !start(handle, s)) return -EIO;
    s->on = true;
    const uint64_t one = 1;
    if (write(dev->wake, &one, sizeof(one)) < 0) ALOGE("wake: %s", strerror(errno));
    return 0;
}

int batch(sensors_poll_device_1* d, int handle, int, int64_t period_ns, int64_t) {
    Device* dev = dev_of(d);
    if (handle < 0 || handle >= kCount || period_ns < 0) return -EINVAL;
    const int hz = period_ns ? std::clamp<int64_t>((1000000000LL + period_ns - 1) / period_ns, 1, kMaxHz) : kMaxHz;
    std::lock_guard<std::mutex> guard(dev->lock);
    Sensor* s = &dev->sensor[handle];
    if (s->hz == hz) return 0;
    s->hz = hz;
    if (!s->on) return 0;
    stop(s);
    s->on = start(handle, s);
    return s->on ? 0 : -EIO;
}

int flush(sensors_poll_device_1* d, int handle) {
    Device* dev = dev_of(d);
    if (handle < 0 || handle >= kCount) return -EINVAL;
    std::lock_guard<std::mutex> guard(dev->lock);
    if (!dev->sensor[handle].on) return -EINVAL;
    sensors_event_t e = {};
    e.version = META_DATA_VERSION;
    e.type = SENSOR_TYPE_META_DATA;
    e.meta_data.what = META_DATA_FLUSH_COMPLETE;
    e.meta_data.sensor = handle;
    dev->flushed.push_back(e);
    const uint64_t one = 1;
    if (write(dev->wake, &one, sizeof(one)) < 0) ALOGE("wake: %s", strerror(errno));
    return 0;
}

// Waits until there is at least one event
int poll_events(sensors_poll_device_t* d, sensors_event_t* out, int max) {
    auto* dev = reinterpret_cast<Device*>(d);
    if (max < 1) return -EINVAL;
    for (;;) {
        pollfd fds[1 + kCount] = {{dev->wake, POLLIN, 0}};
        {
            std::lock_guard<std::mutex> guard(dev->lock);
            for (int i = 0; i < kCount; i++) {
                const Sensor& s = dev->sensor[i];
                fds[1 + i] = {s.on ? s.fd : -1, POLLIN, 0};
            }
        }
        if (poll(fds, 1 + kCount, -1) < 0) {
            if (errno == EINTR) continue;
            return -errno;
        }
        int n = 0;
        std::lock_guard<std::mutex> guard(dev->lock);
        uint64_t count;
        if (fds[0].revents && read(dev->wake, &count, sizeof(count)) < 0) ALOGE("wake: %s", strerror(errno));
        for (int i = 0; i < kCount && n < max; i++) {
            Sensor& s = dev->sensor[i];
            if (!s.on || !fds[1 + i].revents) continue;
            Record r[16];
            ssize_t got = read(s.fd, r, sizeof(Record) * std::min(16, max - n));
            if (got < 0 && errno != EAGAIN && errno != EINTR) {
                ALOGE("%s: %s", kSensors[i].name, strerror(errno));
                s.on = false;  // or this would spin
            }
            for (int k = 0; k < got / (ssize_t)sizeof(Record); k++) {
                sensors_event_t& e = out[n++];
                memset(&e, 0, sizeof(e));
                e.version = sizeof(e);
                e.sensor = i;
                e.type = kSensors[i].type;
                e.timestamp = r[k].time;
                for (int a = 0; a < 3; a++) e.data[a] = r[k].axis[a] * s.scale * kChips[i].axes[a];
                e.acceleration.status = SENSOR_STATUS_ACCURACY_MEDIUM;
            }
        }
        // After the data: what was measured before the flush comes first
        while (n < max && !dev->flushed.empty()) {
            out[n++] = dev->flushed.front();
            dev->flushed.pop_front();
        }
        if (!dev->flushed.empty()) {
            const uint64_t one = 1;
            if (write(dev->wake, &one, sizeof(one)) < 0) ALOGE("wake: %s", strerror(errno));
        }
        if (n) return n;
    }
}

int close_device(hw_device_t* d) {
    auto* dev = reinterpret_cast<Device*>(d);
    for (Sensor& s : dev->sensor) {
        if (s.on) stop(&s);
        if (s.fd >= 0) close(s.fd);
    }
    close(dev->wake);
    delete dev;
    return 0;
}

int open_device(const hw_module_t* module, const char* name, hw_device_t** device) {
    if (strcmp(name, SENSORS_HARDWARE_POLL)) return -EINVAL;
    auto* dev = new Device();
    dev->wake = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (dev->wake < 0) {
        int err = -errno;
        delete dev;
        return err;
    }
    dev->hw.common.tag = HARDWARE_DEVICE_TAG;
    dev->hw.common.version = SENSORS_DEVICE_API_VERSION_1_3;
    dev->hw.common.module = const_cast<hw_module_t*>(module);
    dev->hw.common.close = close_device;
    dev->hw.activate = activate;
    dev->hw.batch = batch;
    dev->hw.flush = flush;
    dev->hw.poll = poll_events;
    *device = &dev->hw.common;
    return 0;
}

int get_list(sensors_module_t*, sensor_t const** list) {
    *list = kSensors;
    return kCount;
}

hw_module_methods_t methods = {.open = open_device};

}  // namespace

extern "C" __attribute__((visibility("default"))) sensors_module_t HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .version_major = 1,
        .version_minor = 0,
        .id = SENSORS_HARDWARE_MODULE_ID,
        .name = "iPhone 5 motion sensors",
        .author = "n41-lineage",
        .methods = &methods,
    },
    .get_sensors_list = get_list,
    .set_operation_mode = nullptr,
};
