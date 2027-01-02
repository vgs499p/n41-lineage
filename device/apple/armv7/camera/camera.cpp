// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
//
// The cameras through the kernel's apple-h4isp driver. Exposure, white balance
// and noise are the work of Apple's firmware in the camera chip; this turns its frames into
// what Android asked for: other sizes, 4:2:0 and JPEG. One size is captured at a time, and
// every stream of a request is made from the same frame.
#define LOG_TAG "camera-armv7"

#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <cutils/properties.h>
#include <hardware/camera3.h>
#include <hardware/hardware.h>
#include <log/log.h>
#include <system/camera_metadata.h>
#include <system/graphics.h>

#include "buffers.h"
#include "image.h"
#include "video.h"

#ifndef V4L2_CID_EXPOSURE_AUTO_PRIORITY
#error "no camera controls in videodev2.h"
#endif

namespace {

constexpr int kFormats[] = {HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED, HAL_PIXEL_FORMAT_YCbCr_420_888,
                            HAL_PIXEL_FORMAT_BLOB};
constexpr int kMaxZoom = 4;
constexpr int kDepth = 4;            // requests in the pipeline
constexpr int kSettleFrames = 12;    // until the firmware's exposure has found its level
constexpr int kFrameWaitMs = 3000;   // the first one takes long: the camera chip starts up
constexpr int32_t kEvSteps = 6;      // -2 to +2 EV in thirds
constexpr int kThumbs[][2] = {{0, 0}, {160, 120}, {320, 240}, {320, 180}};

// Metadata that grows as it needs to
class Metadata {
  public:
    explicit Metadata(const camera_metadata_t* from = nullptr) {
        size_t entries = 40, bytes = 512;
        if (from) {
            entries += get_camera_metadata_entry_count(from);
            bytes += get_camera_metadata_data_count(from);
        }
        m_ = allocate_camera_metadata(entries, bytes);
        if (from) append_camera_metadata(m_, from);
    }
    ~Metadata() { free_camera_metadata(m_); }
    Metadata(const Metadata&) = delete;
    Metadata& operator=(const Metadata&) = delete;

    template <typename T>
    void set(uint32_t tag, const T* data, size_t count) {
        camera_metadata_entry_t e;
        if (!find_camera_metadata_entry(m_, tag, &e)) delete_camera_metadata_entry(m_, e.index);
        const size_t bytes = calculate_camera_metadata_entry_data_size(get_camera_metadata_tag_type(tag), count);
        const size_t entries = get_camera_metadata_entry_count(m_), used = get_camera_metadata_data_count(m_);
        if (entries + 1 > get_camera_metadata_entry_capacity(m_) ||
            used + bytes > get_camera_metadata_data_capacity(m_)) {
            camera_metadata_t* larger = allocate_camera_metadata(entries * 2 + 8, (used + bytes) * 2);
            append_camera_metadata(larger, m_);
            free_camera_metadata(m_);
            m_ = larger;
        }
        if (add_camera_metadata_entry(m_, tag, data, count)) ALOGE("metadata %x not set", tag);
    }
    template <typename T>
    void set(uint32_t tag, const std::vector<T>& v) { set(tag, v.data(), v.size()); }
    void u8(uint32_t tag, uint8_t v) { set(tag, &v, 1); }
    void i32(uint32_t tag, int32_t v) { set(tag, &v, 1); }
    void i64(uint32_t tag, int64_t v) { set(tag, &v, 1); }
    void f(uint32_t tag, float v) { set(tag, &v, 1); }
    camera_metadata_t* get() const { return m_; }

    camera_metadata_ro_entry_t find(uint32_t tag) const {
        camera_metadata_ro_entry_t e = {};
        if (find_camera_metadata_ro_entry(m_, tag, &e)) e.count = 0;
        return e;
    }
    int number(uint32_t tag, int otherwise) const {
        auto e = find(tag);
        if (!e.count) return otherwise;
        return e.type == TYPE_BYTE ? e.data.u8[0] : e.data.i32[0];
    }

  private:
    camera_metadata_t* m_;
};

struct Size {
    int w, h;
    bool operator==(const Size& o) const { return w == o.w && h == o.h; }
};

// The mode to capture in so that no stream has to be enlarged
const Video::Mode* mode_for(const std::vector<Video::Mode>& modes, int w, int h) {
    const Video::Mode* best = nullptr;
    auto rank = [](const Video::Mode& m) {
        // Small modes show only part of the view, and 60 frames a second are twice the work
        int r = m.width >= 640 && m.height >= 480 ? 0 : 4;
        return r + (m.fps < 24 ? 2 : m.fps > 31 ? 1 : 0);
    };
    for (auto& m : modes) {
        if (m.width < w || m.height < h) continue;
        if (!best || rank(m) < rank(*best) ||
            (rank(m) == rank(*best) && m.width * m.height < best->width * best->height)) {
            best = &m;
        }
    }
    return best;
}

struct Camera {
    std::string path;
    bool front = false;
    int angle = 0;
    std::vector<Video::Mode> modes;
    std::vector<Size> sizes;
    Size active = {};
    int32_t jpeg_room = 0;
    std::unique_ptr<Metadata> about;
    std::unique_ptr<Metadata> templates[CAMERA3_TEMPLATE_COUNT];
    camera_info info = {};
    bool in_use = false;
};
std::vector<std::unique_ptr<Camera>> g_cameras;
std::mutex g_lock;
char g_other[2][2] = {"1", "0"};
char* g_conflicts[2] = {g_other[0], g_other[1]};

// The LED beside the rear lens, which the camera driver offers (the device's init script lets us write it)
constexpr char kTorch[] = "/sys/class/leds/h4isp:white:torch/brightness";
int g_torch = -1;  // the camera the LED belongs to, if the kernel has it
const camera_module_callbacks_t* g_callbacks = nullptr;

// Apple's published figures, in micrometres and hundredths; the device's makefile may name its own
float focal_length(bool front) {
    return front ? property_get_int32("ro.vendor.camera.front_focal", 2180) / 1000.0f
                 : property_get_int32("ro.vendor.camera.rear_focal", 4100) / 1000.0f;
}
float aperture() { return property_get_int32("ro.vendor.camera.aperture", 240) / 100.0f; }

// Writing says nothing about failure, so the state is read back
bool write_torch(bool on) {
    const int fd = open(kTorch, O_RDWR | O_CLOEXEC);
    if (fd < 0) return false;
    char now = 0;
    const bool ok = write(fd, on ? "1" : "0", 1) == 1 && pread(fd, &now, 1, 0) == 1 && now == (on ? '1' : '0');
    close(fd);
    return ok;
}

void torch_status(int status) {
    if (g_torch < 0 || !g_callbacks) return;
    g_callbacks->torch_mode_status_change(g_callbacks, std::to_string(g_torch).c_str(), status);
}

void describe(Camera* c) {
    c->about = std::make_unique<Metadata>();
    Metadata& m = *c->about;
    m.u8(ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL, ANDROID_INFO_SUPPORTED_HARDWARE_LEVEL_LIMITED);
    m.u8(ANDROID_REQUEST_AVAILABLE_CAPABILITIES, ANDROID_REQUEST_AVAILABLE_CAPABILITIES_BACKWARD_COMPATIBLE);
    m.u8(ANDROID_LENS_FACING, c->front ? ANDROID_LENS_FACING_FRONT : ANDROID_LENS_FACING_BACK);
    m.i32(ANDROID_SENSOR_ORIENTATION, c->angle);

    m.u8(ANDROID_COLOR_CORRECTION_AVAILABLE_ABERRATION_MODES, ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
    m.set<uint8_t>(ANDROID_CONTROL_AE_AVAILABLE_ANTIBANDING_MODES,
                   {ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO, ANDROID_CONTROL_AE_ANTIBANDING_MODE_50HZ,
                    ANDROID_CONTROL_AE_ANTIBANDING_MODE_60HZ});
    m.u8(ANDROID_CONTROL_AE_AVAILABLE_MODES, ANDROID_CONTROL_AE_MODE_ON);
    m.set<int32_t>(ANDROID_CONTROL_AE_COMPENSATION_RANGE, {-kEvSteps, kEvSteps});
    const camera_metadata_rational_t third = {1, 3};
    m.set(ANDROID_CONTROL_AE_COMPENSATION_STEP, &third, 1);
    m.u8(ANDROID_CONTROL_AE_LOCK_AVAILABLE, ANDROID_CONTROL_AE_LOCK_AVAILABLE_FALSE);
    m.u8(ANDROID_CONTROL_AWB_LOCK_AVAILABLE, ANDROID_CONTROL_AWB_LOCK_AVAILABLE_FALSE);
    m.set<int32_t>(ANDROID_CONTROL_AE_AVAILABLE_TARGET_FPS_RANGES, {15, 30, 30, 30});
    // The rear lens has a motor, but the driver does not move it yet
    m.u8(ANDROID_CONTROL_AF_AVAILABLE_MODES, ANDROID_CONTROL_AF_MODE_OFF);
    m.u8(ANDROID_CONTROL_AWB_AVAILABLE_MODES, ANDROID_CONTROL_AWB_MODE_AUTO);
    m.u8(ANDROID_CONTROL_AVAILABLE_EFFECTS, ANDROID_CONTROL_EFFECT_MODE_OFF);
    m.u8(ANDROID_CONTROL_AVAILABLE_SCENE_MODES, ANDROID_CONTROL_SCENE_MODE_DISABLED);
    m.u8(ANDROID_CONTROL_AVAILABLE_MODES, ANDROID_CONTROL_MODE_AUTO);
    m.u8(ANDROID_CONTROL_AVAILABLE_VIDEO_STABILIZATION_MODES, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
    m.set<int32_t>(ANDROID_CONTROL_MAX_REGIONS, {0, 0, 0});
    m.u8(ANDROID_EDGE_AVAILABLE_EDGE_MODES, ANDROID_EDGE_MODE_FAST);
    m.u8(ANDROID_NOISE_REDUCTION_AVAILABLE_NOISE_REDUCTION_MODES, ANDROID_NOISE_REDUCTION_MODE_FAST);
    // For the flashlight only: a running camera cannot light the LED yet
    m.u8(ANDROID_FLASH_INFO_AVAILABLE, !c->front && !access(kTorch, W_OK) ? ANDROID_FLASH_INFO_AVAILABLE_TRUE
                                                                          : ANDROID_FLASH_INFO_AVAILABLE_FALSE);
    m.u8(ANDROID_HOT_PIXEL_AVAILABLE_HOT_PIXEL_MODES, ANDROID_HOT_PIXEL_MODE_FAST);
    m.u8(ANDROID_SHADING_AVAILABLE_MODES, ANDROID_SHADING_MODE_FAST);

    std::vector<int32_t> thumbs;
    for (auto& t : kThumbs) thumbs.insert(thumbs.end(), {t[0], t[1]});
    m.set(ANDROID_JPEG_AVAILABLE_THUMBNAIL_SIZES, thumbs);
    m.i32(ANDROID_JPEG_MAX_SIZE, c->jpeg_room);

    m.f(ANDROID_LENS_INFO_AVAILABLE_APERTURES, aperture());
    m.f(ANDROID_LENS_INFO_AVAILABLE_FILTER_DENSITIES, 0.0f);
    m.f(ANDROID_LENS_INFO_AVAILABLE_FOCAL_LENGTHS, focal_length(c->front));
    m.f(ANDROID_LENS_INFO_MINIMUM_FOCUS_DISTANCE, 0.0f);
    m.f(ANDROID_LENS_INFO_HYPERFOCAL_DISTANCE, 0.0f);
    m.u8(ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION, ANDROID_LENS_INFO_FOCUS_DISTANCE_CALIBRATION_UNCALIBRATED);
    m.u8(ANDROID_LENS_INFO_AVAILABLE_OPTICAL_STABILIZATION, ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
    m.set<float>(ANDROID_SENSOR_INFO_PHYSICAL_SIZE, c->front ? std::vector<float>{2.24f, 1.68f} : std::vector<float>{4.57f, 3.43f});

    m.i32(ANDROID_REQUEST_PARTIAL_RESULT_COUNT, 1);
    m.u8(ANDROID_REQUEST_PIPELINE_MAX_DEPTH, kDepth);
    m.set<int32_t>(ANDROID_REQUEST_MAX_NUM_OUTPUT_STREAMS, {0, 3, 1});
    m.i32(ANDROID_REQUEST_MAX_NUM_INPUT_STREAMS, 0);
    m.f(ANDROID_SCALER_AVAILABLE_MAX_DIGITAL_ZOOM, kMaxZoom);
    m.u8(ANDROID_SCALER_CROPPING_TYPE, ANDROID_SCALER_CROPPING_TYPE_CENTER_ONLY);

    m.set<int32_t>(ANDROID_SENSOR_INFO_ACTIVE_ARRAY_SIZE, {0, 0, c->active.w, c->active.h});
    m.set<int32_t>(ANDROID_SENSOR_INFO_PRE_CORRECTION_ACTIVE_ARRAY_SIZE, {0, 0, c->active.w, c->active.h});
    m.set<int32_t>(ANDROID_SENSOR_INFO_PIXEL_ARRAY_SIZE, {c->active.w, c->active.h});
    m.i64(ANDROID_SENSOR_INFO_MAX_FRAME_DURATION, 200000000);
    m.u8(ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE, ANDROID_SENSOR_INFO_TIMESTAMP_SOURCE_UNKNOWN);
    m.i32(ANDROID_SENSOR_AVAILABLE_TEST_PATTERN_MODES, ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);
    m.u8(ANDROID_STATISTICS_INFO_AVAILABLE_FACE_DETECT_MODES, ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
    m.i32(ANDROID_STATISTICS_INFO_MAX_FACE_COUNT, 0);
    m.u8(ANDROID_STATISTICS_INFO_AVAILABLE_HOT_PIXEL_MAP_MODES, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
    m.u8(ANDROID_STATISTICS_INFO_AVAILABLE_LENS_SHADING_MAP_MODES, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);
    m.i32(ANDROID_SYNC_MAX_LATENCY, ANDROID_SYNC_MAX_LATENCY_UNKNOWN);

    std::vector<int32_t> streams;
    std::vector<int64_t> shortest, stalls;
    for (int format : kFormats) {
        for (auto& s : c->sizes) {
            // The sensors run a shade under 29.97. Android drops every preview size whose frames
            // take longer than 1/29.97 s, so say 30 for those.
            const double real = mode_for(c->modes, s.w, s.h)->fps;
            const double fps = real > 29.5 ? 30.0 : real;
            streams.insert(streams.end(), {format, s.w, s.h, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS_OUTPUT});
            shortest.insert(shortest.end(), {format, s.w, s.h, static_cast<int64_t>(1e9 / fps)});
            // About a tenth of a second for each million pixels
            stalls.insert(stalls.end(), {format, s.w, s.h, format == HAL_PIXEL_FORMAT_BLOB ? 50000000LL + 100LL * s.w * s.h : 0});
        }
    }
    m.set(ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, streams);
    m.set(ANDROID_SCALER_AVAILABLE_MIN_FRAME_DURATIONS, shortest);
    m.set(ANDROID_SCALER_AVAILABLE_STALL_DURATIONS, stalls);

    std::vector<int32_t> requests = {
            ANDROID_COLOR_CORRECTION_ABERRATION_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE,
            ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_MODE,
            ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_TARGET_FPS_RANGE,
            ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AWB_LOCK,
            ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_CAPTURE_INTENT, ANDROID_CONTROL_EFFECT_MODE,
            ANDROID_CONTROL_MODE, ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE,
            ANDROID_EDGE_MODE, ANDROID_FLASH_MODE, ANDROID_HOT_PIXEL_MODE,
            ANDROID_JPEG_GPS_COORDINATES, ANDROID_JPEG_GPS_PROCESSING_METHOD, ANDROID_JPEG_GPS_TIMESTAMP,
            ANDROID_JPEG_ORIENTATION, ANDROID_JPEG_QUALITY, ANDROID_JPEG_THUMBNAIL_QUALITY,
            ANDROID_JPEG_THUMBNAIL_SIZE, ANDROID_LENS_APERTURE, ANDROID_LENS_FILTER_DENSITY,
            ANDROID_LENS_FOCAL_LENGTH, ANDROID_LENS_OPTICAL_STABILIZATION_MODE,
            ANDROID_NOISE_REDUCTION_MODE, ANDROID_SCALER_CROP_REGION, ANDROID_SENSOR_TEST_PATTERN_MODE,
            ANDROID_SHADING_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE,
            ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE};
    std::vector<int32_t> results = requests;
    results.insert(results.end(), {ANDROID_CONTROL_AE_STATE, ANDROID_CONTROL_AF_STATE, ANDROID_CONTROL_AWB_STATE,
                                   ANDROID_FLASH_STATE, ANDROID_LENS_STATE, ANDROID_REQUEST_PIPELINE_DEPTH,
                                   ANDROID_SENSOR_TIMESTAMP, ANDROID_STATISTICS_SCENE_FLICKER});
    m.set(ANDROID_REQUEST_AVAILABLE_REQUEST_KEYS, requests);
    m.set(ANDROID_REQUEST_AVAILABLE_RESULT_KEYS, results);
    std::vector<int32_t> keys = {ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS};
    for (size_t i = 0; i < get_camera_metadata_entry_count(m.get()); i++) {
        camera_metadata_ro_entry_t e;
        if (!get_camera_metadata_ro_entry(m.get(), i, &e)) keys.push_back(e.tag);
    }
    m.set(ANDROID_REQUEST_AVAILABLE_CHARACTERISTICS_KEYS, keys);
    sort_camera_metadata(m.get());

    for (int t = CAMERA3_TEMPLATE_PREVIEW; t <= CAMERA3_TEMPLATE_VIDEO_SNAPSHOT; t++) {
        const bool video = t == CAMERA3_TEMPLATE_VIDEO_RECORD || t == CAMERA3_TEMPLATE_VIDEO_SNAPSHOT;
        c->templates[t] = std::make_unique<Metadata>();
        Metadata& r = *c->templates[t];
        r.u8(ANDROID_COLOR_CORRECTION_ABERRATION_MODE, ANDROID_COLOR_CORRECTION_ABERRATION_MODE_OFF);
        r.u8(ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
        r.i32(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, 0);
        r.u8(ANDROID_CONTROL_AE_LOCK, ANDROID_CONTROL_AE_LOCK_OFF);
        r.u8(ANDROID_CONTROL_AE_MODE, ANDROID_CONTROL_AE_MODE_ON);
        r.u8(ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER, ANDROID_CONTROL_AE_PRECAPTURE_TRIGGER_IDLE);
        r.set<int32_t>(ANDROID_CONTROL_AE_TARGET_FPS_RANGE, {video ? 30 : 15, 30});
        r.u8(ANDROID_CONTROL_AF_MODE, ANDROID_CONTROL_AF_MODE_OFF);
        r.u8(ANDROID_CONTROL_AF_TRIGGER, ANDROID_CONTROL_AF_TRIGGER_IDLE);
        r.u8(ANDROID_CONTROL_AWB_LOCK, ANDROID_CONTROL_AWB_LOCK_OFF);
        r.u8(ANDROID_CONTROL_AWB_MODE, ANDROID_CONTROL_AWB_MODE_AUTO);
        r.u8(ANDROID_CONTROL_CAPTURE_INTENT, t);  // the numbers are the same
        r.u8(ANDROID_CONTROL_EFFECT_MODE, ANDROID_CONTROL_EFFECT_MODE_OFF);
        r.u8(ANDROID_CONTROL_MODE, ANDROID_CONTROL_MODE_AUTO);
        r.u8(ANDROID_CONTROL_SCENE_MODE, ANDROID_CONTROL_SCENE_MODE_DISABLED);
        r.u8(ANDROID_CONTROL_VIDEO_STABILIZATION_MODE, ANDROID_CONTROL_VIDEO_STABILIZATION_MODE_OFF);
        r.u8(ANDROID_EDGE_MODE, ANDROID_EDGE_MODE_FAST);
        r.u8(ANDROID_FLASH_MODE, ANDROID_FLASH_MODE_OFF);
        r.u8(ANDROID_HOT_PIXEL_MODE, ANDROID_HOT_PIXEL_MODE_FAST);
        r.i32(ANDROID_JPEG_ORIENTATION, 0);
        r.u8(ANDROID_JPEG_QUALITY, 92);
        r.u8(ANDROID_JPEG_THUMBNAIL_QUALITY, 85);
        r.set<int32_t>(ANDROID_JPEG_THUMBNAIL_SIZE, {kThumbs[2][0], kThumbs[2][1]});
        r.f(ANDROID_LENS_APERTURE, 2.4f);
        r.f(ANDROID_LENS_FILTER_DENSITY, 0.0f);
        r.f(ANDROID_LENS_FOCAL_LENGTH, focal_length(c->front));
        r.u8(ANDROID_LENS_OPTICAL_STABILIZATION_MODE, ANDROID_LENS_OPTICAL_STABILIZATION_MODE_OFF);
        r.u8(ANDROID_NOISE_REDUCTION_MODE, ANDROID_NOISE_REDUCTION_MODE_FAST);
        r.set<int32_t>(ANDROID_SCALER_CROP_REGION, {0, 0, c->active.w, c->active.h});
        r.i32(ANDROID_SENSOR_TEST_PATTERN_MODE, ANDROID_SENSOR_TEST_PATTERN_MODE_OFF);
        r.u8(ANDROID_SHADING_MODE, ANDROID_SHADING_MODE_FAST);
        r.u8(ANDROID_STATISTICS_FACE_DETECT_MODE, ANDROID_STATISTICS_FACE_DETECT_MODE_OFF);
        r.u8(ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE, ANDROID_STATISTICS_HOT_PIXEL_MAP_MODE_OFF);
        r.u8(ANDROID_STATISTICS_LENS_SHADING_MAP_MODE, ANDROID_STATISTICS_LENS_SHADING_MAP_MODE_OFF);
    }
}

// Reads what the cameras can do. The driver starts the camera chip once for this.
void discover() {
    for (auto& path : Video::find()) {
        if (g_cameras.size() == 2) break;
        Video video;
        if (!video.open(path)) continue;
        auto c = std::make_unique<Camera>();
        c->path = path;
        const int side = video.orientation();
        c->front = side < 0 ? !g_cameras.empty() : side == 0;
        // Bounds what a phone with 1 GB is asked for: 4 frames of 8 million pixels are 64 MB
        const int most = property_get_int32("persist.vendor.camera.max_pixels", 8000000);
        for (auto& m : video.modes()) {
            if (m.width * m.height <= most) c->modes.push_back(m);
        }
        if (c->modes.empty()) {
            ALOGE("%s: no sizes (is the camera firmware in /vendor/firmware/apple?)", path.c_str());
            continue;
        }
        // How far the picture is turned against the upright device. Both sensors sit the same way on
        // the iPhone 5, unlike most phones' front cameras.
        c->angle = property_get_int32(c->front ? "persist.vendor.camera.front_angle" : "persist.vendor.camera.rear_angle", 90);
        for (auto& m : c->modes) {
            c->sizes.push_back({m.width, m.height});
            if (m.width * m.height > c->active.w * c->active.h) c->active = {m.width, m.height};
        }
        for (Size s : {Size{1920, 1080}, {1280, 960}, {1280, 720}, {640, 480}, {352, 288}, {320, 240}, {176, 144}}) {
            if (mode_for(c->modes, s.w, s.h) && std::find(c->sizes.begin(), c->sizes.end(), s) == c->sizes.end()) {
                c->sizes.push_back(s);
            }
        }
        std::sort(c->sizes.begin(), c->sizes.end(), [](const Size& a, const Size& b) { return a.w * a.h > b.w * b.h; });
        c->jpeg_room = c->active.w * c->active.h + 65536 + sizeof(camera3_jpeg_blob_t);
        describe(c.get());
        const int i = g_cameras.size();
        c->info.facing = c->front ? CAMERA_FACING_FRONT : CAMERA_FACING_BACK;
        c->info.orientation = c->angle;
        c->info.device_version = CAMERA_DEVICE_API_VERSION_3_3;
        c->info.static_camera_characteristics = c->about->get();
        c->info.resource_cost = 100;
        c->info.conflicting_devices = &g_conflicts[i];
        if (!c->front && !access(kTorch, W_OK)) g_torch = i;
        g_cameras.push_back(std::move(c));
    }
    for (auto& c : g_cameras) c->info.conflicting_devices_length = g_cameras.size() == 2;
    ALOGI("%zu cameras", g_cameras.size());
}

struct Session {
    camera3_device_t hw;  // first: Android hands this pointer back
    Camera* camera;
    const camera3_callback_ops_t* android = nullptr;
    Video video;
    Video::Mode mode = {};

    struct Request {
        uint32_t frame;
        std::shared_ptr<Metadata> settings;
        std::vector<camera3_stream_buffer_t> buffers;
        std::vector<buffer_handle_t> handles;
    };
    std::shared_ptr<Metadata> settings;  // the last ones Android sent
    std::mutex lock;
    std::condition_variable changed;
    std::deque<Request> queue;
    bool busy = false, quit = false, flushing = false;
    std::thread thread;

    // The thread's own
    int frames = 0;
    int64_t last_time = 0;
    int ev = 0, hz = -1, slow = -1;

    void Run();
    void Handle(Request& r);
    void Fail(Request& r);
    void Apply(const Metadata& s);
    bool Fill(const camera3_stream_buffer_t& b, buffer_handle_t handle, const Frame& frame, const Metadata& s);
    void Idle() {
        std::unique_lock<std::mutex> held(lock);
        changed.wait(held, [&] { return queue.empty() && !busy; });
    }
};
Session* session(const camera3_device_t* d) { return reinterpret_cast<Session*>(const_cast<camera3_device_t*>(d)); }

void Session::Run() {
    std::unique_lock<std::mutex> held(lock);
    for (;;) {
        changed.wait(held, [&] { return quit || !queue.empty(); });
        if (queue.empty()) return;
        Request r = std::move(queue.front());
        queue.pop_front();
        busy = true;
        const bool drop = flushing;
        held.unlock();
        changed.notify_all();  // there is room for the next one
        if (drop) {
            Fail(r);
        } else {
            Handle(r);
        }
        held.lock();
        busy = false;
        changed.notify_all();
    }
}

void Session::Fail(Request& r) {
    camera3_notify_msg_t msg = {};
    msg.type = CAMERA3_MSG_ERROR;
    msg.message.error = {r.frame, nullptr, CAMERA3_MSG_ERROR_REQUEST};
    android->notify(android, &msg);
    for (auto& b : r.buffers) {
        b.status = CAMERA3_BUFFER_STATUS_ERROR;
        b.release_fence = b.acquire_fence;  // not waited for
        b.acquire_fence = -1;
    }
    camera3_capture_result_t result = {};
    result.frame_number = r.frame;
    result.num_output_buffers = r.buffers.size();
    result.output_buffers = r.buffers.data();
    android->process_capture_result(android, &result);
}

void Session::Apply(const Metadata& s) {
    const int want_ev = std::clamp(s.number(ANDROID_CONTROL_AE_EXPOSURE_COMPENSATION, 0), -kEvSteps, kEvSteps);
    if (want_ev != ev) video.control(V4L2_CID_AUTO_EXPOSURE_BIAS, (ev = want_ev) + kEvSteps);
    const int mode = s.number(ANDROID_CONTROL_AE_ANTIBANDING_MODE, ANDROID_CONTROL_AE_ANTIBANDING_MODE_AUTO);
    const int want_hz = mode == ANDROID_CONTROL_AE_ANTIBANDING_MODE_50HZ   ? V4L2_CID_POWER_LINE_FREQUENCY_50HZ
                        : mode == ANDROID_CONTROL_AE_ANTIBANDING_MODE_60HZ ? V4L2_CID_POWER_LINE_FREQUENCY_60HZ
                                                                           : V4L2_CID_POWER_LINE_FREQUENCY_AUTO;
    if (want_hz != hz) video.control(V4L2_CID_POWER_LINE_FREQUENCY, hz = want_hz);
    // May it take fewer frames to get more light?
    auto range = s.find(ANDROID_CONTROL_AE_TARGET_FPS_RANGE);
    const int want_slow = range.count < 2 || range.data.i32[0] < range.data.i32[1];
    if (want_slow != slow) video.control(V4L2_CID_EXPOSURE_AUTO_PRIORITY, slow = want_slow);
}

bool Session::Fill(const camera3_stream_buffer_t& b, buffer_handle_t handle, const Frame& frame, const Metadata& s) {
    const int w = b.stream->width, h = b.stream->height;
    double zoom = 1, cx = 0.5, cy = 0.5;
    auto region = s.find(ANDROID_SCALER_CROP_REGION);
    if (region.count == 4 && region.data.i32[2] > 0 && region.data.i32[3] > 0) {
        const int32_t* r = region.data.i32;
        const double all_w = camera->active.w, all_h = camera->active.h;
        zoom = std::clamp(std::min(all_w / r[2], all_h / r[3]), 1.0, static_cast<double>(kMaxZoom));
        cx = (r[0] + r[2] / 2.0) / all_w;
        cy = (r[1] + r[3] / 2.0) / all_h;
    }
    const Rect crop = crop_for(frame.width, frame.height, w, h, zoom, cx, cy);
    if (b.stream->format != HAL_PIXEL_FORMAT_BLOB) {
        Picture p;
        if (!lock_picture(handle, w, h, &p)) return false;
        convert(frame, crop, p);
        unlock_buffer(handle);
        return true;
    }
    Exif exif;
    char model[PROPERTY_VALUE_MAX] = "";
    property_get("ro.product.model", model, "iPhone 5");
    exif.model = model;
    exif.focal_length = focal_length(camera->front);
    exif.f_number = aperture();
    exif.orientation = s.number(ANDROID_JPEG_ORIENTATION, 0);
    time_t now = time(nullptr);
    tm local = {};
    char text[32];
    localtime_r(&now, &local);
    strftime(text, sizeof(text), "%Y:%m:%d %H:%M:%S", &local);
    exif.time = text;
    auto gps = s.find(ANDROID_JPEG_GPS_COORDINATES);
    if (gps.count == 3) {
        exif.has_gps = true;
        exif.latitude = gps.data.d[0];
        exif.longitude = gps.data.d[1];
        exif.altitude = gps.data.d[2];
        auto at = s.find(ANDROID_JPEG_GPS_TIMESTAMP);
        exif.gps_time = at.count ? at.data.i64[0] : now;
    }
    auto thumb = s.find(ANDROID_JPEG_THUMBNAIL_SIZE);
    if (thumb.count == 2) {
        // Only the sizes offered: they are even, and fit
        for (auto& t : kThumbs) {
            if (t[0] == thumb.data.i32[0] && t[1] == thumb.data.i32[1]) exif.thumb_w = t[0], exif.thumb_h = t[1];
        }
    }
    exif.thumb_quality = std::clamp(s.number(ANDROID_JPEG_THUMBNAIL_QUALITY, 85), 1, 100);
    camera3_jpeg_blob_t end = {CAMERA3_JPEG_BLOB_ID, 0};
    size_t room = 0;
    uint8_t* out = lock_blob(handle, &room);
    if (!out) return false;
    if (room <= sizeof(end)) {
        unlock_buffer(handle);
        return false;
    }
    room -= sizeof(end);
    // Graphics memory is slow to write a byte at a time
    std::vector<uint8_t> file(room);
    end.jpeg_size = encode_jpeg(frame, crop, w, h, std::clamp(s.number(ANDROID_JPEG_QUALITY, 92), 1, 100), exif,
                                file.data(), room);
    memcpy(out, file.data(), end.jpeg_size);
    memcpy(out + room, &end, sizeof(end));
    unlock_buffer(handle);
    if (!end.jpeg_size) ALOGE("the photo does not fit its buffer");
    return end.jpeg_size > 0;
}

void Session::Handle(Request& r) {
    const Metadata& s = *r.settings;
    Frame frame;
    int64_t time = 0;
    Apply(s);
    if (!video.start(mode) || !video.next(kFrameWaitMs, &frame, &time)) {
        ALOGE("no frame for request %u", r.frame);
        video.stop();  // the next request starts it again
        frames = 0;
        return Fail(r);
    }
    time = std::max(time, last_time + 1);
    last_time = time;
    frames++;

    camera3_notify_msg_t msg = {};
    msg.type = CAMERA3_MSG_SHUTTER;
    msg.message.shutter = {r.frame, static_cast<uint64_t>(time)};
    android->notify(android, &msg);

    for (size_t i = 0; i < r.buffers.size(); i++) {
        auto& b = r.buffers[i];
        bool ready = true;
        if (b.acquire_fence >= 0) {
            pollfd p = {b.acquire_fence, POLLIN, 0};
            int n;
            do {
                n = poll(&p, 1, 1000);
            } while (n < 0 && errno == EINTR);
            ready = n == 1;
        }
        const bool ok = ready && Fill(b, r.handles[i], frame, s);
        b.status = ok ? CAMERA3_BUFFER_STATUS_OK : CAMERA3_BUFFER_STATUS_ERROR;
        b.release_fence = -1;
        if (b.acquire_fence >= 0) {
            if (ready) {
                close(b.acquire_fence);
            } else {
                b.release_fence = b.acquire_fence;
            }
            b.acquire_fence = -1;
        }
        if (!ok) {
            ALOGE("request %u: buffer %zu not filled", r.frame, i);
            camera3_notify_msg_t lost = {};
            lost.type = CAMERA3_MSG_ERROR;
            lost.message.error = {r.frame, b.stream, CAMERA3_MSG_ERROR_BUFFER};
            android->notify(android, &lost);
        }
    }

    Metadata m(s.get());
    const bool settled = frames > kSettleFrames;
    m.u8(ANDROID_CONTROL_AE_STATE, settled ? ANDROID_CONTROL_AE_STATE_CONVERGED : ANDROID_CONTROL_AE_STATE_SEARCHING);
    m.u8(ANDROID_CONTROL_AWB_STATE, settled ? ANDROID_CONTROL_AWB_STATE_CONVERGED : ANDROID_CONTROL_AWB_STATE_SEARCHING);
    m.u8(ANDROID_CONTROL_AF_STATE, ANDROID_CONTROL_AF_STATE_INACTIVE);
    m.u8(ANDROID_FLASH_STATE, ANDROID_FLASH_STATE_UNAVAILABLE);
    m.u8(ANDROID_LENS_STATE, ANDROID_LENS_STATE_STATIONARY);
    m.u8(ANDROID_REQUEST_PIPELINE_DEPTH, kDepth);
    m.i64(ANDROID_SENSOR_TIMESTAMP, time);
    m.u8(ANDROID_STATISTICS_SCENE_FLICKER, ANDROID_STATISTICS_SCENE_FLICKER_NONE);
    camera3_capture_result_t result = {};
    result.frame_number = r.frame;
    result.result = m.get();
    result.partial_result = 1;
    result.num_output_buffers = r.buffers.size();
    result.output_buffers = r.buffers.data();
    android->process_capture_result(android, &result);
}

int initialize(const camera3_device_t* d, const camera3_callback_ops_t* ops) {
    session(d)->android = ops;
    return 0;
}

int configure_streams(const camera3_device_t* d, camera3_stream_configuration_t* list) {
    Session* s = session(d);
    if (!list || !list->num_streams || !list->streams) return -EINVAL;
    if (list->operation_mode != CAMERA3_STREAM_CONFIGURATION_NORMAL_MODE) return -EINVAL;
    s->Idle();
    int w = 0, h = 0, photos = 0;
    for (uint32_t i = 0; i < list->num_streams; i++) {
        camera3_stream_t* st = list->streams[i];
        if (!st || st->stream_type != CAMERA3_STREAM_OUTPUT || st->rotation != CAMERA3_STREAM_ROTATION_0) return -EINVAL;
        const Size size = {static_cast<int>(st->width), static_cast<int>(st->height)};
        const auto& sizes = s->camera->sizes;
        if (std::find(std::begin(kFormats), std::end(kFormats), st->format) == std::end(kFormats) ||
            std::find(sizes.begin(), sizes.end(), size) == sizes.end()) {
            ALOGE("no stream of %dx%d in format %#x", size.w, size.h, st->format);
            return -EINVAL;
        }
        photos += st->format == HAL_PIXEL_FORMAT_BLOB;
        w = std::max(w, size.w);
        h = std::max(h, size.h);
    }
    if (photos > 1 || list->num_streams - photos > 3) return -EINVAL;
    const Video::Mode* mode = mode_for(s->camera->modes, w, h);
    if (!mode) {
        ALOGE("no mode for %dx%d", w, h);
        return -EINVAL;
    }
    for (uint32_t i = 0; i < list->num_streams; i++) {
        camera3_stream_t* st = list->streams[i];
        st->usage |= GRALLOC_USAGE_HW_CAMERA_WRITE | GRALLOC_USAGE_SW_WRITE_OFTEN;
        st->max_buffers = kDepth;
        if (st->format == HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED) st->data_space = HAL_DATASPACE_V0_JFIF;
    }
    if (mode->width != s->mode.width || mode->height != s->mode.height) {
        s->video.stop();
        s->frames = 0;
    }
    s->mode = *mode;
    s->settings = nullptr;  // Android has to send them again
    ALOGI("%u streams from %dx%d at %.1f frames a second", list->num_streams, mode->width, mode->height, mode->fps);
    return 0;
}

const camera_metadata_t* default_settings(const camera3_device_t* d, int type) {
    if (type < 0 || type >= CAMERA3_TEMPLATE_COUNT) return nullptr;
    auto& t = session(d)->camera->templates[type];
    return t ? t->get() : nullptr;
}

int process_capture_request(const camera3_device_t* d, camera3_capture_request_t* r) {
    Session* s = session(d);
    if (!r || r->input_buffer || !r->num_output_buffers || !r->output_buffers || !s->mode.width) return -EINVAL;
    if (r->settings) s->settings = std::make_shared<Metadata>(r->settings);
    if (!s->settings) return -EINVAL;
    Session::Request job = {r->frame_number, s->settings, {}, {}};
    for (uint32_t i = 0; i < r->num_output_buffers; i++) {
        job.buffers.push_back(r->output_buffers[i]);
        job.handles.push_back(*r->output_buffers[i].buffer);
    }
    std::unique_lock<std::mutex> held(s->lock);
    s->changed.wait(held, [&] { return s->queue.size() < kDepth - 1 || s->flushing; });
    s->queue.push_back(std::move(job));
    held.unlock();
    s->changed.notify_all();
    return 0;
}

void dump(const camera3_device_t* d, int fd) {
    const Session* s = session(d);
    dprintf(fd, "%s: %dx%d\n", s->camera->path.c_str(), s->mode.width, s->mode.height);
}

int flush(const camera3_device_t* d) {
    Session* s = session(d);
    std::unique_lock<std::mutex> held(s->lock);
    s->flushing = true;
    s->changed.notify_all();
    s->changed.wait(held, [&] { return s->queue.empty() && !s->busy; });
    s->flushing = false;
    return 0;
}

int close_device(hw_device_t* d) {
    Session* s = reinterpret_cast<Session*>(d);
    flush(&s->hw);
    {
        std::lock_guard<std::mutex> held(s->lock);
        s->quit = true;
    }
    s->changed.notify_all();
    s->thread.join();
    s->video.close();
    {
        std::lock_guard<std::mutex> held(g_lock);
        s->camera->in_use = false;
    }
    delete s;
    torch_status(TORCH_MODE_STATUS_AVAILABLE_OFF);
    return 0;
}

camera3_device_ops_t device_ops = {
    .initialize = initialize,
    .configure_streams = configure_streams,
    .register_stream_buffers = nullptr,
    .construct_default_request_settings = default_settings,
    .process_capture_request = process_capture_request,
    .get_metadata_vendor_tag_ops = nullptr,
    .dump = dump,
    .flush = flush,
    .signal_stream_flush = nullptr,
    .is_reconfiguration_required = nullptr,
    .reserved = {},
};

int open_device(const hw_module_t* module, const char* name, hw_device_t** device) {
    char* end;
    const unsigned long i = name ? strtoul(name, &end, 10) : 0;
    if (!name || end == name || *end || i >= g_cameras.size()) return -EINVAL;
    std::unique_lock<std::mutex> held(g_lock);
    for (auto& c : g_cameras) {
        // The chip runs one camera at a time
        if (c->in_use) return c == g_cameras[i] ? -EBUSY : -EUSERS;
    }
    auto* s = new Session();
    s->camera = g_cameras[i].get();
    // The chip does not stream while the LED is on
    if (g_torch >= 0) write_torch(false);
    if (!s->video.open(s->camera->path)) {
        delete s;
        return -ENODEV;
    }
    // The driver keeps the last program's settings
    s->video.control(V4L2_CID_AUTO_EXPOSURE_BIAS, kEvSteps);
    s->hw.common.tag = HARDWARE_DEVICE_TAG;
    s->hw.common.version = CAMERA_DEVICE_API_VERSION_3_3;
    s->hw.common.module = const_cast<hw_module_t*>(module);
    s->hw.common.close = close_device;
    s->hw.ops = &device_ops;
    s->camera->in_use = true;
    s->thread = std::thread(&Session::Run, s);
    *device = &s->hw.common;
    held.unlock();
    torch_status(TORCH_MODE_STATUS_NOT_AVAILABLE);
    return 0;
}

int init() {
    std::lock_guard<std::mutex> held(g_lock);
    if (g_cameras.empty()) discover();
    return 0;
}

int get_number() { return g_cameras.size(); }

int get_info(int i, camera_info* info) {
    if (i < 0 || i >= get_number()) return -EINVAL;
    *info = g_cameras[i]->info;
    return 0;
}

int set_callbacks(const camera_module_callbacks_t* callbacks) {
    g_callbacks = callbacks;
    return 0;
}

int set_torch(const char* name, bool on) {
    char* end;
    const unsigned long i = name ? strtoul(name, &end, 10) : 0;
    if (!name || end == name || *end || i >= g_cameras.size()) return -EINVAL;
    if (static_cast<int>(i) != g_torch) return -ENOSYS;
    {
        std::lock_guard<std::mutex> held(g_lock);
        for (auto& c : g_cameras) {
            if (c->in_use) return -EBUSY;
        }
        if (!write_torch(on)) return -EIO;
    }
    torch_status(on ? TORCH_MODE_STATUS_AVAILABLE_ON : TORCH_MODE_STATUS_AVAILABLE_OFF);
    return 0;
}

hw_module_methods_t methods = {.open = open_device};

}  // namespace

extern "C" __attribute__((visibility("default"))) camera_module_t HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = CAMERA_MODULE_API_VERSION_2_4,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = CAMERA_HARDWARE_MODULE_ID,
        .name = "Apple H4 ISP cameras",
        .author = "n41-lineage",
        .methods = &methods,
        .dso = nullptr,
        .reserved = {},
    },
    .get_number_of_cameras = get_number,
    .get_camera_info = get_info,
    .set_callbacks = set_callbacks,
    .get_vendor_tag_ops = nullptr,
    .open_legacy = nullptr,
    .set_torch_mode = set_torch,
    .init = init,
    .get_physical_camera_info = nullptr,
    .is_stream_combination_supported = nullptr,
    .notify_device_state_change = nullptr,
    .reserved = {},
};
