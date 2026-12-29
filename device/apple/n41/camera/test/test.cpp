// The camera HAL on the kernel's virtual cameras (vivid), which show colour bars. Buffers are
// plain memory here. Runs as /init.
#include <errno.h>
#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <hardware/camera3.h>
#include <jpeglib.h>
#include <system/graphics.h>

#include "../buffers.h"
#include "../image.h"
#include "../video.h"

extern "C" camera_module_t HMI;
static int bad;
#define CHECK(x) do { bool k = (x); printf("%s %s\n", k ? "ok  " : "FAIL", #x); bad += !k; } while (0)

static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

// --- buffers ---
struct Memory {
    native_handle_t handle = {};
    int w, h, stride;
    std::vector<uint8_t> data;
    bool locked = false;
    Memory(int w, int h, bool blob) : w(w), h(h), stride(blob ? w : (w + 63) & ~63) {
        data.assign(blob ? w : stride * h * 3 / 2, 0xaa);
    }
    int y(int px, int py) const { return data[py * stride + px]; }
    int c(int px, int py, int i) const { return data[stride * h + py / 2 * stride + (px & ~1) + i]; }
};
static Memory* memory(buffer_handle_t h) { return reinterpret_cast<Memory*>(const_cast<native_handle_t*>(h)); }
bool lock_picture(buffer_handle_t handle, int w, int h, Picture* out) {
    Memory* m = memory(handle);
    uint8_t* c = m->data.data() + m->stride * m->h;
    *out = {m->data.data(), c, c + 1, m->stride, m->stride, 2, w, h};
    m->locked = true;
    return true;
}
uint8_t* lock_blob(buffer_handle_t handle, size_t* size) {
    *size = memory(handle)->data.size();
    memory(handle)->locked = true;
    return memory(handle)->data.data();
}
void unlock_buffer(buffer_handle_t handle) { memory(handle)->locked = false; }

// --- what Android does with the answers ---
struct Android : camera3_callback_ops_t {
    std::mutex lock;
    std::condition_variable changed;
    int shutters = 0, results = 0, buffers = 0, failed_buffers = 0, errors = 0, disorder = 0;
    uint32_t next_result = 0;
    int64_t first = 0, last = 0;
    std::map<uint32_t, int64_t> times;
    int ae_state = -1;
} android_side;
static void on_notify(const camera3_callback_ops_t*, const camera3_notify_msg_t* m) {
    auto& a = android_side;
    std::lock_guard<std::mutex> held(a.lock);
    if (m->type == CAMERA3_MSG_SHUTTER) {
        const int64_t t = m->message.shutter.timestamp;
        a.shutters++;
        a.disorder += t <= a.last;
        if (!a.first) a.first = t;
        a.last = t;
        a.times[m->message.shutter.frame_number] = t;
    } else {
        a.errors++;
    }
}
static void on_result(const camera3_callback_ops_t*, const camera3_capture_result_t* r) {
    auto& a = android_side;
    std::lock_guard<std::mutex> held(a.lock);
    a.disorder += r->frame_number != a.next_result++;
    for (uint32_t i = 0; i < r->num_output_buffers; i++) {
        a.buffers++;
        a.failed_buffers += r->output_buffers[i].status != CAMERA3_BUFFER_STATUS_OK;
        a.disorder += memory(*r->output_buffers[i].buffer)->locked;
    }
    if (r->result) {
        a.results++;
        camera_metadata_ro_entry_t e;
        a.disorder += find_camera_metadata_ro_entry(r->result, ANDROID_SENSOR_TIMESTAMP, &e) || !a.times.count(r->frame_number) ||
                      e.data.i64[0] != a.times[r->frame_number] || r->partial_result != 1;
        if (!find_camera_metadata_ro_entry(r->result, ANDROID_CONTROL_AE_STATE, &e)) a.ae_state = e.data.u8[0];
    }
    a.changed.notify_all();
}
static bool wait_for(uint32_t count) {
    std::unique_lock<std::mutex> held(android_side.lock);
    return android_side.changed.wait_for(held, std::chrono::seconds(15), [&] { return android_side.next_result >= count; });
}

// --- pictures ---
struct Colour { int y, cb, cr; };
static bool near(const Colour& a, const Colour& b, int by) {
    return abs(a.y - b.y) <= by && abs(a.cb - b.cb) <= by && abs(a.cr - b.cr) <= by;
}
// The bars of one line at 70% of the height, below vivid's text, seen through `zoom`
template <typename F>
static int wrong_bars(const std::vector<Colour>& bars, int w, int h, double zoom, int by, F at) {
    int wrong = 0;
    for (int i = 0; i < 16; i++) {
        const double x = (i + 0.5) / 16, full = 0.5 + (x - 0.5) / zoom;
        const double bar = full * 8;
        if (fabs(bar - round(bar)) < 0.1) continue;  // on an edge
        const Colour got = at(static_cast<int>(x * w), h * 7 / 10), want = bars[static_cast<int>(bar)];
        if (!near(got, want, by) && !wrong++) {
            printf("     at %.2f: %d %d %d, not %d %d %d\n", x, got.y, got.cb, got.cr, want.y, want.cb, want.cr);
        }
    }
    return wrong;
}
static Colour of(const Memory& m, int x, int y) { return {m.y(x, y), m.c(x, y, 0), m.c(x, y, 1)}; }

struct Decoded {
    int w = 0, h = 0;
    std::vector<uint8_t> px, exif;
    Colour at(int x, int y) const { const uint8_t* p = &px[(y * w + x) * 3]; return {p[0], p[1], p[2]}; }
};
static Decoded decode(const uint8_t* p, size_t n) {
    Decoded d;
    jpeg_decompress_struct c;
    static jmp_buf back;
    jpeg_error_mgr err;
    c.err = jpeg_std_error(&err);
    err.error_exit = [](j_common_ptr i) { (*i->err->output_message)(i); longjmp(back, 1); };
    if (setjmp(back)) return Decoded();
    jpeg_create_decompress(&c);
    jpeg_mem_src(&c, p, n);
    jpeg_save_markers(&c, JPEG_APP0 + 1, 0xffff);
    jpeg_read_header(&c, TRUE);
    if (c.marker_list) d.exif.assign(c.marker_list->data, c.marker_list->data + c.marker_list->data_length);
    c.out_color_space = JCS_YCbCr;
    jpeg_start_decompress(&c);
    d.w = c.output_width;
    d.h = c.output_height;
    d.px.resize(d.w * d.h * 3);
    while (c.output_scanline < c.output_height) {
        JSAMPROW row = &d.px[c.output_scanline * d.w * 3];
        jpeg_read_scanlines(&c, &row, 1);
    }
    jpeg_finish_decompress(&c);
    jpeg_destroy_decompress(&c);
    return d;
}
// A TIFF directory's entries: number -> (type, count, value or place)
struct Entry { int type; uint32_t count, value; };
static uint32_t le(const uint8_t* p, int n) { uint32_t v = 0; while (n--) v = v << 8 | p[n]; return v; }
static std::map<int, Entry> directory(const std::vector<uint8_t>& t, uint32_t at, uint32_t* next) {
    std::map<int, Entry> out;
    if (at + 2 > t.size()) return out;
    int n = le(&t[at], 2), before = -1;
    if (at + 2 + n * 12 + 4 > t.size()) return out;
    for (int i = 0; i < n; i++) {
        const uint8_t* e = &t[at + 2 + i * 12];
        const int tag = le(e, 2);
        bad += tag <= before;  // has to be in order
        before = tag;
        out[tag] = {static_cast<int>(le(e + 2, 2)), le(e + 4, 4), le(e + 8, 4)};
    }
    *next = le(&t[at + 2 + n * 12], 4);
    return out;
}

// --- a camera session ---
struct Test {
    camera3_device_t* dev;
    uint32_t frame = 0;
    std::vector<std::unique_ptr<Memory>> pool;
    void Ask(const std::vector<camera3_stream_t*>& streams, const camera_metadata_t* settings, size_t blob = 0) {
        std::vector<camera3_stream_buffer_t> b;
        for (auto* s : streams) {
            const bool photo = s->format == HAL_PIXEL_FORMAT_BLOB;
            pool.push_back(std::make_unique<Memory>(photo ? blob : s->width, photo ? 1 : s->height, photo));
            auto* h = new buffer_handle_t(&pool.back()->handle);
            b.push_back({s, h, CAMERA3_BUFFER_STATUS_OK, -1, -1});
        }
        camera3_capture_request_t r = {};
        r.frame_number = frame++;
        r.settings = settings;
        r.num_output_buffers = b.size();
        r.output_buffers = b.data();
        if (dev->ops->process_capture_request(dev, &r)) { bad++; printf("FAIL request %u\n", frame - 1); }
    }
};

int main() {
    mount("dev", "/dev", "devtmpfs", 0, nullptr);
    mkdir("/sys", 0755);
    mount("sys", "/sys", "sysfs", 0, nullptr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("CAMERA TEST starts\n");

    Rect c = crop_for(1632, 1216, 1280, 720, 1, 0.5, 0.5);
    CHECK(c.x == 0 && c.w == 1632 && c.h == 918 && c.y == 148);
    c = crop_for(1632, 1216, 640, 480, 2, 1, 1);
    CHECK(c.x + c.w <= 1632 && c.y + c.h <= 1216 && c.h == 608 && c.w == 810);
    c = crop_for(1920, 1080, 640, 480, 1, 0.5, 0.5);  // the sides are cut off
    CHECK(c.x == 240 && c.w == 1440 && c.y == 0 && c.h == 1080);

    CHECK(HMI.init() == 0);
    CHECK(HMI.get_number_of_cameras() == 2);
    camera_info info[2];
    CHECK(HMI.get_camera_info(0, &info[0]) == 0 && HMI.get_camera_info(1, &info[1]) == 0);
    CHECK(info[0].facing == CAMERA_FACING_BACK && info[1].facing == CAMERA_FACING_FRONT);
    CHECK(info[0].conflicting_devices_length == 1 && !strcmp(info[0].conflicting_devices[0], "1") && !strcmp(info[1].conflicting_devices[0], "0"));
    CHECK(validate_camera_metadata_structure(info[0].static_camera_characteristics, nullptr) == 0);
    camera_metadata_ro_entry_t e;
    CHECK(!find_camera_metadata_ro_entry(info[0].static_camera_characteristics, ANDROID_SCALER_AVAILABLE_STREAM_CONFIGURATIONS, &e));
    CHECK(e.count % 4 == 0 && e.data.i32[1] == 1920 && e.data.i32[2] == 1080);

    // What the camera shows, read without the HAL
    std::vector<Colour> bars;
    {
        Video v;
        Frame f;
        int64_t t;
        CHECK(v.open(Video::find()[0]) && v.start({1280, 720, 30}) && v.next(3000, &f, &t));
        for (int i = 0; i < 8; i++) {
            const uint8_t* p = f.data + f.stride * (720 * 7 / 10) + (1280 * (2 * i + 1) / 16 & ~1) * 2;
            bars.push_back({p[0], p[1], p[3]});
            printf("     bar %d: %d %d %d\n", i, p[0], p[1], p[3]);
        }
        CHECK(!near(bars[0], bars[1], 20) && !near(bars[5], bars[6], 20));
    }

    hw_device_t *raw = nullptr, *other = nullptr;
    CHECK(HMI.common.methods->open(&HMI.common, "0", &raw) == 0);
    CHECK(HMI.common.methods->open(&HMI.common, "0", &other) == -EBUSY);
    CHECK(HMI.common.methods->open(&HMI.common, "1", &other) == -EUSERS);
    CHECK(HMI.common.methods->open(&HMI.common, "7", &other) == -EINVAL);
    Test t = {reinterpret_cast<camera3_device_t*>(raw)};
    auto* ops = t.dev->ops;
    android_side.notify = on_notify;
    android_side.process_capture_result = on_result;
    CHECK(ops->initialize(t.dev, &android_side) == 0);

    camera3_stream_t preview = {}, small = {}, photo = {}, odd = {};
    preview.width = 1280; preview.height = 720; preview.format = HAL_PIXEL_FORMAT_IMPLEMENTATION_DEFINED;
    small.width = 640; small.height = 480; small.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    photo.width = 1280; photo.height = 720; photo.format = HAL_PIXEL_FORMAT_BLOB;
    odd.width = 1000; odd.height = 700; odd.format = HAL_PIXEL_FORMAT_YCbCr_420_888;
    camera3_stream_t* list[] = {&preview, &small, &photo};
    camera3_stream_t* wrong[] = {&odd};
    camera3_stream_configuration_t config = {1, wrong, 0, nullptr};
    CHECK(ops->configure_streams(t.dev, &config) == -EINVAL);
    config = {3, list, 0, nullptr};
    CHECK(ops->configure_streams(t.dev, &config) == 0);
    CHECK(preview.max_buffers > 0 && (preview.usage & GRALLOC_USAGE_SW_WRITE_OFTEN));
    CHECK(ops->construct_default_request_settings(t.dev, CAMERA3_TEMPLATE_ZERO_SHUTTER_LAG) == nullptr);
    const camera_metadata_t* defaults = ops->construct_default_request_settings(t.dev, CAMERA3_TEMPLATE_PREVIEW);
    CHECK(defaults && validate_camera_metadata_structure(defaults, nullptr) == 0);

    // A preview: the settings come once, then none
    double start = now();
    for (int i = 0; i < 30; i++) t.Ask({&preview, &small}, i ? nullptr : defaults);
    CHECK(wait_for(30));
    printf("     30 previews in %.2f s\n", now() - start);
    CHECK(android_side.shutters == 30 && android_side.results == 30 && android_side.buffers == 60);
    CHECK(android_side.failed_buffers == 0 && android_side.errors == 0 && android_side.disorder == 0);
    CHECK(android_side.ae_state == ANDROID_CONTROL_AE_STATE_CONVERGED);
    CHECK(wrong_bars(bars, 1280, 720, 1, 2, [&](int x, int y) { return of(*t.pool[58], x, y); }) == 0);
    // The source is 4:3 as well (1600x1200), so this one shows all of it
    CHECK(wrong_bars(bars, 640, 480, 1, 3, [&](int x, int y) { return of(*t.pool[59], x, y); }) == 0);

    // Zoomed in twice, and a photo of that with everything in it
    camera_metadata_t* s = allocate_camera_metadata(80, 2000);
    append_camera_metadata(s, defaults);
    auto change = [&](uint32_t tag, const void* data, size_t n) {
        camera_metadata_entry_t old;
        if (!find_camera_metadata_entry(s, tag, &old)) delete_camera_metadata_entry(s, old.index);
        bad += add_camera_metadata_entry(s, tag, data, n) != 0;
    };
    const int32_t region[] = {480, 270, 960, 540}, turn = 90, thumb[] = {320, 180};
    const double place[] = {-23.55052, -46.633308, 760};
    const int64_t when = 1798459200;  // 2026-12-28 12:00:00 UTC
    change(ANDROID_SCALER_CROP_REGION, region, 4);
    change(ANDROID_JPEG_ORIENTATION, &turn, 1);
    change(ANDROID_JPEG_THUMBNAIL_SIZE, thumb, 2);
    change(ANDROID_JPEG_GPS_COORDINATES, place, 3);
    change(ANDROID_JPEG_GPS_TIMESTAMP, &when, 1);
    const size_t room = 700000;
    t.Ask({&preview, &photo}, s, room);
    CHECK(wait_for(31));
    CHECK(wrong_bars(bars, 1280, 720, 2, 2, [&](int x, int y) { return of(*t.pool[60], x, y); }) == 0);
    camera3_jpeg_blob_t end;
    const Memory& file = *t.pool[61];
    memcpy(&end, file.data.data() + room - sizeof(end), sizeof(end));
    printf("     photo of %u bytes\n", end.jpeg_size);
    CHECK(end.jpeg_blob_id == CAMERA3_JPEG_BLOB_ID && end.jpeg_size > 5000 && end.jpeg_size < room);
    Decoded d = decode(file.data.data(), end.jpeg_size);
    CHECK(d.w == 1280 && d.h == 720);
    if (d.w) CHECK(wrong_bars(bars, 1280, 720, 2, 5, [&](int x, int y) { return d.at(x, y); }) == 0);
    CHECK(d.exif.size() > 14 && !memcmp(d.exif.data(), "Exif\0\0II*\0", 10));
    if (d.exif.size() > 14) {
        std::vector<uint8_t> tiff(d.exif.begin() + 6, d.exif.end());
        uint32_t next = 0, none = 0;
        auto main = directory(tiff, 8, &next);
        CHECK(main[0x112].value == 6 && !strcmp((char*)&tiff[main[0x110].value], "iPhone 5"));
        auto detail = directory(tiff, main[0x8769].value, &none);
        CHECK(detail[0xa002].value == 1280 && detail[0xa003].value == 720);
        CHECK(le(&tiff[detail[0x829d].value], 4) == 2400 && le(&tiff[detail[0x829d].value + 4], 4) == 1000);
        auto gps = directory(tiff, main[0x8825].value, &none);
        const uint8_t* lat = &tiff[gps[2].value];
        const double deg = le(lat, 4) + le(lat + 8, 4) / 60.0 + le(lat + 16, 4) / 1e4 / 3600;
        CHECK((char)gps[1].value == 'S' && (char)gps[3].value == 'W' && fabs(deg - 23.55052) < 1e-6);
        CHECK(!strcmp((char*)&tiff[gps[29].value], "2026:12:28") && le(&tiff[gps[7].value], 4) == 12);
        auto little = directory(tiff, next, &none);
        CHECK(little[0x201].value + little[0x202].value == tiff.size());
        Decoded small_one = decode(&tiff[little[0x201].value], little[0x202].value);
        CHECK(small_one.w == 320 && small_one.h == 180);
        if (small_one.w) CHECK(wrong_bars(bars, 320, 180, 2, 6, [&](int x, int y) { return small_one.at(x, y); }) == 0);
    }

    // A photo that does not fit is reported, not written past the end
    t.Ask({&photo}, s, 3000);
    CHECK(wait_for(32));
    CHECK(android_side.failed_buffers == 1 && android_side.errors == 1);

    // flush: everything comes back, and it goes on afterwards
    for (int i = 0; i < 3; i++) t.Ask({&preview}, nullptr);
    CHECK(ops->flush(t.dev) == 0);
    CHECK(wait_for(35) && android_side.disorder == 0);
    t.Ask({&preview}, nullptr);
    CHECK(wait_for(36) && android_side.disorder == 0);

    // The largest size, then closing in the middle of work, then the other camera
    preview.width = photo.width = 1920; preview.height = photo.height = 1080;
    camera3_stream_t* large[] = {&preview, &photo};
    config = {2, large, 0, nullptr};
    CHECK(ops->configure_streams(t.dev, &config) == 0);
    {
        // The settings have to come anew after this
        buffer_handle_t h = nullptr;
        camera3_stream_buffer_t b = {&preview, &h, 0, -1, -1};
        camera3_capture_request_t r = {};
        r.num_output_buffers = 1;
        r.output_buffers = &b;
        CHECK(ops->process_capture_request(t.dev, &r) == -EINVAL);
    }
    start = now();
    t.Ask({&preview, &photo}, defaults, 3000000);
    CHECK(wait_for(37));
    printf("     1920x1080 preview and photo in %.2f s\n", now() - start);
    const Memory& big = *t.pool.back();
    memcpy(&end, big.data.data() + 3000000 - sizeof(end), sizeof(end));
    d = decode(big.data.data(), end.jpeg_size);
    CHECK(d.w == 1920 && d.h == 1080);
    if (d.w) CHECK(wrong_bars(bars, 1920, 1080, 1, 5, [&](int x, int y) { return d.at(x, y); }) == 0);
    for (int i = 0; i < 2; i++) t.Ask({&preview}, nullptr);
    CHECK(raw->close(raw) == 0);
    CHECK(android_side.next_result == 39 && android_side.disorder == 0);
    CHECK(HMI.common.methods->open(&HMI.common, "1", &other) == 0);
    if (other) CHECK(other->close(other) == 0);
    printf("CAMERA TEST %s\n", bad ? "FAILED" : "PASSED");
    if (getpid() == 1) reboot(RB_POWER_OFF);
    return bad;
}
