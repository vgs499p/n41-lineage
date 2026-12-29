// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#include "image.h"

#include <math.h>
#include <setjmp.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include <algorithm>

#include <jpeglib.h>

#ifdef __ARM_NEON
#include <arm_neon.h>
#endif

Rect crop_for(int width, int height, int out_w, int out_h, double zoom, double cx, double cy) {
    double w = width, h = height;
    if (static_cast<int64_t>(width) * out_h > static_cast<int64_t>(height) * out_w) {
        w = static_cast<double>(height) * out_w / out_h;
    } else {
        h = static_cast<double>(width) * out_h / out_w;
    }
    zoom = std::max(zoom, 1.0);
    Rect r;
    // Even: two pixels share their colour
    r.w = std::max(2, static_cast<int>(lround(w / zoom)) & ~1);
    r.h = std::max(2, static_cast<int>(lround(h / zoom)) & ~1);
    r.x = std::clamp(static_cast<int>(lround(cx * width - r.w / 2.0)), 0, width - r.w) & ~1;
    r.y = std::clamp(static_cast<int>(lround(cy * height - r.h / 2.0)), 0, height - r.h) & ~1;
    return r;
}

// The same size: only sort the bytes
static void copy_rows(const Frame& in, const Rect& crop, const Picture& out) {
    const bool pairs = out.c_step == 2 && (out.cr == out.cb + 1 || out.cb == out.cr + 1);
    const bool swapped = out.cb == out.cr + 1;
    for (int row = 0; row < out.height; row += 2) {
        const uint8_t* a = in.data + (crop.y + row) * in.stride + crop.x * 2;
        const uint8_t* b = a + in.stride;
        uint8_t* ya = out.y + row * out.y_stride;
        uint8_t* yb = ya + out.y_stride;
        uint8_t* cb = out.cb + row / 2 * out.c_stride;
        uint8_t* cr = out.cr + row / 2 * out.c_stride;
        int x = 0;
#ifdef __ARM_NEON
        if (pairs) {
            uint8_t* c = std::min(cb, cr);
            for (; x + 16 <= out.width; x += 16) {
                uint8x16x2_t p = vld2q_u8(a + x * 2), q = vld2q_u8(b + x * 2);
                vst1q_u8(ya + x, p.val[0]);
                vst1q_u8(yb + x, q.val[0]);
                uint8x16_t uv = vrhaddq_u8(p.val[1], q.val[1]);
                vst1q_u8(c + x, swapped ? vrev16q_u8(uv) : uv);
            }
        }
#endif
        for (; x < out.width; x += 2) {
            const uint8_t *p = a + x * 2, *q = b + x * 2;
            ya[x] = p[0];
            ya[x + 1] = p[2];
            yb[x] = q[0];
            yb[x + 1] = q[2];
            cb[x / 2 * out.c_step] = (p[1] + q[1] + 1) >> 1;
            cr[x / 2 * out.c_step] = (p[3] + q[3] + 1) >> 1;
        }
    }
    (void)pairs;
    (void)swapped;
}

void convert(const Frame& in, const Rect& crop, const Picture& out) {
    if (crop.w == out.width && crop.h == out.height) return copy_rows(in, crop, out);
    // Brightness from the four nearest pixels, colour from the nearest
    struct Step {
        uint16_t at;    // the pixel to the left, in the crop
        uint16_t next;  // the one to its right
        uint16_t part;  // how much of that one, of 256
    };
    std::vector<Step> xs(out.width);
    auto step = [](int i, int from, int to) {
        // Middle of pixel to middle of pixel
        int64_t p = ((2LL * i + 1) * from * 128) / to - 128;
        p = std::clamp<int64_t>(p, 0, (from - 1) * 256LL);
        int at = p >> 8;
        return Step{static_cast<uint16_t>(at), static_cast<uint16_t>(std::min(at + 1, from - 1)),
                    static_cast<uint16_t>(p & 255)};
    };
    for (int x = 0; x < out.width; x++) xs[x] = step(x, crop.w, out.width);
    for (int row = 0; row < out.height; row++) {
        const Step s = step(row, crop.h, out.height);
        const uint8_t* a = in.data + (crop.y + s.at) * in.stride + crop.x * 2;
        const uint8_t* b = in.data + (crop.y + s.next) * in.stride + crop.x * 2;
        uint8_t* y = out.y + row * out.y_stride;
        for (int x = 0; x < out.width; x++) {
            const Step& c = xs[x];
            const int top = a[c.at * 2] * (256 - c.part) + a[c.next * 2] * c.part;
            const int low = b[c.at * 2] * (256 - c.part) + b[c.next * 2] * c.part;
            y[x] = (top * (256 - s.part) + low * s.part + 32768) >> 16;
        }
        if (row & 1) continue;
        uint8_t* cb = out.cb + row / 2 * out.c_stride;
        uint8_t* cr = out.cr + row / 2 * out.c_stride;
        for (int x = 0; x < out.width; x += 2) {
            const uint8_t* p = a + (xs[x].at & ~1) * 2;
            cb[x / 2 * out.c_step] = p[1];
            cr[x / 2 * out.c_step] = p[3];
        }
    }
}

namespace {

struct Failure {
    jpeg_error_mgr base;
    jmp_buf back;
};

// A bare JPEG, 4:2:0, with `app1` as its EXIF block. 0 if it does not fit.
size_t jpeg_of(const Picture& p, int quality, const std::vector<uint8_t>& app1, uint8_t* out,
               size_t room) {
    jpeg_compress_struct c;
    Failure failure;
    c.err = jpeg_std_error(&failure.base);
    failure.base.error_exit = [](j_common_ptr i) {
        longjmp(reinterpret_cast<Failure*>(i->err)->back, 1);
    };
    jpeg_destination_mgr to;
    to.next_output_byte = out;
    to.free_in_buffer = room;
    to.init_destination = [](j_compress_ptr) {};
    to.empty_output_buffer = [](j_compress_ptr i) -> boolean {
        longjmp(reinterpret_cast<Failure*>(i->err)->back, 1);
        return FALSE;
    };
    to.term_destination = [](j_compress_ptr) {};
    if (setjmp(failure.back)) {
        jpeg_destroy_compress(&c);
        return 0;
    }
    jpeg_create_compress(&c);
    c.dest = &to;
    c.image_width = p.width;
    c.image_height = p.height;
    c.input_components = 3;
    c.in_color_space = JCS_YCbCr;
    jpeg_set_defaults(&c);
    jpeg_set_quality(&c, quality, TRUE);
    c.raw_data_in = TRUE;
    c.dct_method = JDCT_IFAST;
    if (!app1.empty()) c.write_JFIF_header = FALSE;
    jpeg_start_compress(&c, TRUE);
    if (!app1.empty()) jpeg_write_marker(&c, JPEG_APP0 + 1, app1.data(), app1.size());
    for (int row = 0; row < p.height; row += 16) {
        JSAMPROW y[16], cb[8], cr[8];
        JSAMPARRAY planes[3] = {y, cb, cr};
        for (int i = 0; i < 16; i++) y[i] = p.y + std::min(row + i, p.height - 1) * p.y_stride;
        for (int i = 0; i < 8; i++) {
            const int at = std::min(row / 2 + i, p.height / 2 - 1);
            cb[i] = p.cb + at * p.c_stride;
            cr[i] = p.cr + at * p.c_stride;
        }
        jpeg_write_raw_data(&c, planes, 16);
    }
    jpeg_finish_compress(&c);
    const size_t size = room - to.free_in_buffer;
    jpeg_destroy_compress(&c);
    return size;
}

// Planes of our own, wide enough for the JPEG library, which reads whole blocks of 16
struct Planes {
    std::vector<uint8_t> data;
    Picture picture;
    Planes(const Frame& in, const Rect& crop, int w, int h) {
        const int stride = (w + 15) & ~15, rows = (h + 1) & ~1;
        data.resize(stride * rows * 3 / 2);
        uint8_t* cb = data.data() + stride * rows;
        picture = {data.data(), cb, cb + stride / 2 * (rows / 2), stride, stride / 2, 1, w, h};
        convert(in, crop, picture);
        auto widen = [](uint8_t* p, int from, int to, int count) {
            for (int i = 0; i < count; i++, p += to) memset(p + from, p[from - 1], to - from);
        };
        widen(picture.y, w, stride, h);
        widen(picture.cb, w / 2, stride / 2, h / 2);
        widen(picture.cr, w / 2, stride / 2, h / 2);
    }
};

// TIFF, little-endian, as EXIF has it
class Directory {
  public:
    void ascii(uint16_t tag, const std::string& s) { add(tag, 2, s.size() + 1, s.c_str(), s.size() + 1); }
    void bytes(uint16_t tag, uint16_t type, const void* p, uint32_t n) { add(tag, type, n, p, n); }
    void u16(uint16_t tag, uint16_t v) { add(tag, 3, 1, &v, 2); }
    void u32(uint16_t tag, uint32_t v) { add(tag, 4, 1, &v, 4); }
    void ratio(uint16_t tag, const std::vector<uint32_t>& v) { add(tag, 5, v.size() / 2, v.data(), v.size() * 4); }
    size_t size() const {
        size_t n = 2 + entries_.size() * 12 + 4;
        for (auto& e : entries_) n += e.data.size() > 4 ? (e.data.size() + 1) & ~1 : 0;
        return n;
    }
    // Appends itself. The entries have to have been added in the order of their numbers.
    void write(std::vector<uint8_t>* out, uint32_t next) const {
        size_t extra = out->size() + 2 + entries_.size() * 12 + 4;
        std::vector<uint8_t> tail;
        put(out, entries_.size(), 2);
        for (auto& e : entries_) {
            put(out, e.tag, 2);
            put(out, e.type, 2);
            put(out, e.count, 4);
            if (e.data.size() > 4) {
                put(out, extra + tail.size(), 4);
                tail.insert(tail.end(), e.data.begin(), e.data.end());
                if (tail.size() & 1) tail.push_back(0);
            } else {
                std::vector<uint8_t> d = e.data;
                d.resize(4);
                out->insert(out->end(), d.begin(), d.end());
            }
        }
        put(out, next, 4);
        out->insert(out->end(), tail.begin(), tail.end());
    }
    static void put(std::vector<uint8_t>* out, uint32_t v, int n) {
        for (; n; n--, v >>= 8) out->push_back(v & 255);
    }

  private:
    struct Entry {
        uint16_t tag, type;
        uint32_t count;
        std::vector<uint8_t> data;
    };
    void add(uint16_t tag, uint16_t type, uint32_t count, const void* p, size_t n) {
        auto* b = static_cast<const uint8_t*>(p);
        entries_.push_back({tag, type, count, {b, b + n}});
    }
    std::vector<Entry> entries_;
};

std::vector<uint8_t> exif_block(const Exif& x, int width, int height, const std::vector<uint8_t>& thumb) {
    const uint16_t turn = x.orientation == 90 ? 6 : x.orientation == 180 ? 3 : x.orientation == 270 ? 8 : 1;
    auto milli = [](double v) { return std::vector<uint32_t>{static_cast<uint32_t>(lround(v * 1000)), 1000}; };
    Directory detail;
    detail.ratio(0x829d, milli(x.f_number));
    detail.bytes(0x9000, 7, "0220", 4);
    detail.ascii(0x9003, x.time);
    detail.ascii(0x9004, x.time);
    detail.bytes(0x9101, 7, "\1\2\3\0", 4);
    detail.ratio(0x920a, milli(x.focal_length));
    detail.bytes(0xa000, 7, "0100", 4);
    detail.u16(0xa001, 1);
    detail.u32(0xa002, width);
    detail.u32(0xa003, height);

    Directory gps;
    if (x.has_gps) {
        auto degrees = [](double v) {
            v = fabs(v);
            uint32_t d = v, m = (v - d) * 60;
            uint32_t s = lround(((v - d) * 60 - m) * 60 * 10000);
            return std::vector<uint32_t>{d, 1, m, 1, s, 10000};
        };
        time_t t = x.gps_time;
        tm utc = {};
        gmtime_r(&t, &utc);
        char day[32];
        strftime(day, sizeof(day), "%Y:%m:%d", &utc);
        gps.bytes(0, 1, "\2\2\0\0", 4);
        gps.ascii(1, x.latitude < 0 ? "S" : "N");
        gps.ratio(2, degrees(x.latitude));
        gps.ascii(3, x.longitude < 0 ? "W" : "E");
        gps.ratio(4, degrees(x.longitude));
        gps.bytes(5, 1, x.altitude < 0 ? "\1" : "\0", 1);
        gps.ratio(6, milli(fabs(x.altitude)));
        gps.ratio(7, {(uint32_t)utc.tm_hour, 1, (uint32_t)utc.tm_min, 1, (uint32_t)utc.tm_sec, 1});
        gps.ascii(29, day);
    }

    // Twice: the places of the later parts are known once the first one's size is
    uint32_t detail_at = 0, gps_at = 0, small_at = 0;
    Directory main;
    for (int pass = 0; pass < 2; pass++) {
        main = Directory();
        main.ascii(0x010f, "Apple");
        main.ascii(0x0110, x.model);
        main.u16(0x0112, turn);
        main.ratio(0x011a, {72, 1});
        main.ratio(0x011b, {72, 1});
        main.u16(0x0128, 2);
        main.ascii(0x0132, x.time);
        main.u16(0x0213, 1);
        main.u32(0x8769, detail_at);
        if (x.has_gps) main.u32(0x8825, gps_at);
        detail_at = 8 + main.size();
        gps_at = detail_at + detail.size();
        small_at = gps_at + (x.has_gps ? gps.size() : 0);
    }
    std::vector<uint8_t> tiff = {'I', 'I', 42, 0, 8, 0, 0, 0};
    main.write(&tiff, thumb.empty() ? 0 : small_at);
    detail.write(&tiff, 0);
    if (x.has_gps) gps.write(&tiff, 0);
    if (!thumb.empty()) {
        Directory small;
        small.u16(0x0103, 6);
        small.u16(0x0112, turn);
        small.ratio(0x011a, {72, 1});
        small.ratio(0x011b, {72, 1});
        small.u16(0x0128, 2);
        small.u32(0x0201, 0);
        small.u32(0x0202, thumb.size());
        const uint32_t at = small_at + small.size();
        small = Directory();
        small.u16(0x0103, 6);
        small.u16(0x0112, turn);
        small.ratio(0x011a, {72, 1});
        small.ratio(0x011b, {72, 1});
        small.u16(0x0128, 2);
        small.u32(0x0201, at);
        small.u32(0x0202, thumb.size());
        small.write(&tiff, 0);
        tiff.insert(tiff.end(), thumb.begin(), thumb.end());
    }
    std::vector<uint8_t> block = {'E', 'x', 'i', 'f', 0, 0};
    block.insert(block.end(), tiff.begin(), tiff.end());
    return block;
}

}  // namespace

size_t encode_jpeg(const Frame& in, const Rect& crop, int width, int height, int quality,
                   const Exif& exif, uint8_t* out, size_t room) {
    std::vector<uint8_t> thumb;
    if (exif.thumb_w > 0 && exif.thumb_h > 0) {
        // The small picture shows the middle of the large one if their shapes differ
        Rect part = crop_for(crop.w, crop.h, exif.thumb_w, exif.thumb_h, 1, 0.5, 0.5);
        part.x += crop.x;
        part.y += crop.y;
        Planes small(in, part, exif.thumb_w, exif.thumb_h);
        thumb.resize(60000);  // an EXIF block has 64 KB
        thumb.resize(jpeg_of(small.picture, exif.thumb_quality, {}, thumb.data(), thumb.size()));
    }
    Planes full(in, crop, width, height);
    return jpeg_of(full.picture, quality, exif_block(exif, width, height, thumb), out, room);
}
