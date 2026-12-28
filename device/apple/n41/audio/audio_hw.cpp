/*
 * Copyright 2026 the n41-lineage authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * Android's primary audio output on the iPhone 5's loudspeaker (ALSA card "iPhone5",
 * a CS35L19 behind Orchard's s5l-audio driver). Playback only.
 *
 * The one amplifier plays only the left half of the stereo frame, so both channels are
 * mixed and sent on both. Volume is Android's own, in software; the amplifier's gain is set
 * once. When there is no card, writes take as long as playing would: Android's mixer and
 * every app that waits for it depend on that.
 */
#define LOG_TAG "audio-n41"

#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <mutex>

#include <cutils/properties.h>
#include <hardware/audio.h>
#include <hardware/hardware.h>
#include <log/log.h>
#include <tinyalsa/asoundlib.h>

#ifndef CARD_NAME
#define CARD_NAME "iPhone5"
#endif

namespace {

constexpr unsigned kRate = 48000;
constexpr unsigned kPeriod = 960;  // 20 ms
constexpr unsigned kPeriods = 4;
constexpr size_t kFrameBytes = 2 * sizeof(int16_t);

// The gain control counts 0.5 dB steps and ends at 0 dB (204). The kernel has no speaker
// protection, so this starts 10 dB lower. Raise it with this property after listening.
constexpr char kGainProp[] = "persist.vendor.audio.speaker_gain";
constexpr int kGainDefault = 184;

struct Device;

struct Out {
    audio_stream_out stream;  // first: Android hands this pointer back
    Device* dev;
    mutable std::mutex lock;
    pcm* sound = nullptr;
    bool awake = false;
    bool complained = false;
    uint64_t written = 0;           // frames since the stream was opened
    uint64_t written_awake = 0;     // frames since the last standby
    int64_t silent_until = 0;       // without a card: when what was written ends
    int64_t retry_at = 0;           // without a card: when to look for it again
};

struct Device {
    audio_hw_device hw;  // first, as above
    std::mutex lock;
    Out* out = nullptr;
    bool mic_mute = false;
};

int64_t now_ns() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000000000LL + t.tv_nsec;
}

Out* out_of(const audio_stream* s) {
    return reinterpret_cast<Out*>(const_cast<audio_stream*>(s));
}
Out* out_of(const audio_stream_out* s) {
    return reinterpret_cast<Out*>(const_cast<audio_stream_out*>(s));
}
Device* dev_of(const audio_hw_device* d) {
    return reinterpret_cast<Device*>(const_cast<audio_hw_device*>(d));
}

// Finds the card by name, since its number depends on what else is plugged in, and sets
// the amplifier's gain.
int find_card() {
    for (unsigned card = 0; card < 8; card++) {
        mixer* m = mixer_open(card);
        if (!m) continue;
        bool ours = !strcmp(mixer_get_name(m), CARD_NAME);
        if (ours) {
            mixer_ctl* gain = mixer_get_ctl_by_name(m, "Speaker Volume");
            if (gain) {
                int want = property_get_int32(kGainProp, kGainDefault);
                want = std::clamp(want, 0, mixer_ctl_get_range_max(gain));
                if (mixer_ctl_set_value(gain, 0, want)) ALOGW("could not set the speaker gain");
            } else {
                ALOGW("no Speaker Volume control");
            }
        }
        mixer_close(m);
        if (ours) return card;
    }
    return -ENODEV;
}

// With the lock held
void open_sound(Out* out) {
    out->retry_at = now_ns() + 1000000000LL;
    int card = find_card();
    if (card < 0) {
        if (!out->complained) ALOGE("no sound card called %s", CARD_NAME);
        out->complained = true;
        return;
    }
    pcm_config config = {};
    config.channels = 2;
    config.rate = kRate;
    config.period_size = kPeriod;
    config.period_count = kPeriods;
    config.format = PCM_FORMAT_S16_LE;
    config.start_threshold = 2 * kPeriod;
    pcm* p = pcm_open(card, 0, PCM_OUT | PCM_MONOTONIC, &config);
    if (!pcm_is_ready(p)) {
        if (!out->complained) ALOGE("cannot play: %s", pcm_get_error(p));
        out->complained = true;
        pcm_close(p);
        return;
    }
    out->complained = false;
    out->sound = p;
}

// With the lock held
void close_sound(Out* out) {
    if (out->sound) pcm_close(out->sound);
    out->sound = nullptr;
}

uint32_t out_rate(const audio_stream*) { return kRate; }
int out_set_rate(audio_stream*, uint32_t rate) { return rate == kRate ? 0 : -ENOSYS; }
size_t out_buffer_size(const audio_stream*) { return kPeriod * kFrameBytes; }
audio_channel_mask_t out_channels(const audio_stream*) { return AUDIO_CHANNEL_OUT_STEREO; }
audio_format_t out_format(const audio_stream*) { return AUDIO_FORMAT_PCM_16_BIT; }
int out_set_format(audio_stream*, audio_format_t f) {
    return f == AUDIO_FORMAT_PCM_16_BIT ? 0 : -ENOSYS;
}
audio_devices_t out_device(const audio_stream*) { return AUDIO_DEVICE_OUT_SPEAKER; }
int out_set_device(audio_stream*, audio_devices_t) { return 0; }
// Routing: the speaker is the only place to go
int out_set_parameters(audio_stream*, const char*) { return 0; }
char* out_get_parameters(const audio_stream*, const char*) { return strdup(""); }
int out_effect(const audio_stream*, effect_handle_t) { return 0; }

int out_standby(audio_stream* s) {
    Out* out = out_of(s);
    std::lock_guard<std::mutex> guard(out->lock);
    close_sound(out);  // the kernel then powers the amplifier down
    out->awake = false;
    out->written_awake = 0;
    out->silent_until = 0;
    return 0;
}

int out_dump(const audio_stream* s, int fd) {
    Out* out = out_of(s);
    std::lock_guard<std::mutex> guard(out->lock);
    dprintf(fd, "  n41 speaker: %s, %llu frames written, %d Hz, %u x %u frames\n",
            !out->awake ? "standby" : out->sound ? "playing" : "no card",
            (unsigned long long)out->written, kRate, kPeriods, kPeriod);
    return 0;
}

uint32_t out_latency(const audio_stream_out*) { return kPeriods * kPeriod * 1000 / kRate; }
// Android mixes the volume itself
int out_set_volume(audio_stream_out*, float, float) { return -ENOSYS; }

ssize_t out_write(audio_stream_out* s, const void* buffer, size_t bytes) {
    Out* out = out_of(s);
    int64_t wait_until = 0;
    const size_t frames = bytes / kFrameBytes;
    {
        std::lock_guard<std::mutex> guard(out->lock);
        if (!out->sound && (!out->awake || now_ns() >= out->retry_at)) open_sound(out);
        out->awake = true;
        if (out->sound) {
            auto* in = static_cast<const int16_t*>(buffer);
            int16_t mono[2 * 256];
            for (size_t done = 0; done < frames;) {
                size_t n = std::min<size_t>(256, frames - done);
                for (size_t i = 0; i < n; i++) {
                    int mix = (in[2 * (done + i)] + in[2 * (done + i) + 1]) / 2;
                    mono[2 * i] = mono[2 * i + 1] = mix;
                }
                if (pcm_write(out->sound, mono, n * kFrameBytes)) {
                    ALOGE("write: %s", pcm_get_error(out->sound));
                    close_sound(out);
                    out->retry_at = now_ns() + 1000000000LL;
                    break;
                }
                done += n;
            }
        }
        if (!out->sound) {
            const int64_t now = now_ns();
            out->silent_until = std::max(out->silent_until, now) + frames * 1000000000LL / kRate;
            wait_until = out->silent_until - kPeriod * 1000000000LL / kRate;
        }
        out->written += frames;
        out->written_awake += frames;
    }
    for (int64_t left; wait_until && (left = wait_until - now_ns()) > 0;) usleep(left / 1000 + 1);
    return bytes;
}

int out_presentation_position(const audio_stream_out* s, uint64_t* frames, timespec* at) {
    Out* out = out_of(s);
    std::lock_guard<std::mutex> guard(out->lock);
    unsigned room;
    if (!out->sound || pcm_get_htimestamp(out->sound, &room, at)) return -ENODATA;
    const uint64_t queued = kPeriods * kPeriod - std::min(room, kPeriods * kPeriod);
    if (out->written < queued) return -ENODATA;
    *frames = out->written - queued;
    return 0;
}

int out_render_position(const audio_stream_out* s, uint32_t* frames) {
    Out* out = out_of(s);
    std::lock_guard<std::mutex> guard(out->lock);
    timespec at;
    unsigned room = kPeriods * kPeriod;
    if (out->sound && pcm_get_htimestamp(out->sound, &room, &at)) room = kPeriods * kPeriod;
    const uint64_t queued = kPeriods * kPeriod - std::min(room, kPeriods * kPeriod);
    *frames = out->written_awake > queued ? out->written_awake - queued : 0;
    return 0;
}

int out_next_write(const audio_stream_out*, int64_t*) { return -EINVAL; }

int open_output(audio_hw_device* d, audio_io_handle_t, audio_devices_t, audio_output_flags_t,
                audio_config* config, audio_stream_out** stream, const char*) {
    Device* dev = dev_of(d);
    *stream = nullptr;
    const bool fits = config->sample_rate == kRate &&
                      config->channel_mask == AUDIO_CHANNEL_OUT_STEREO &&
                      config->format == AUDIO_FORMAT_PCM_16_BIT;
    // On -EINVAL Android asks again with what it finds here
    config->sample_rate = kRate;
    config->channel_mask = AUDIO_CHANNEL_OUT_STEREO;
    config->format = AUDIO_FORMAT_PCM_16_BIT;
    if (!fits) return -EINVAL;

    std::lock_guard<std::mutex> guard(dev->lock);
    if (dev->out) return -EBUSY;
    Out* out = new Out();
    out->dev = dev;
    audio_stream& c = out->stream.common;
    c.get_sample_rate = out_rate;
    c.set_sample_rate = out_set_rate;
    c.get_buffer_size = out_buffer_size;
    c.get_channels = out_channels;
    c.get_format = out_format;
    c.set_format = out_set_format;
    c.standby = out_standby;
    c.dump = out_dump;
    c.get_device = out_device;
    c.set_device = out_set_device;
    c.set_parameters = out_set_parameters;
    c.get_parameters = out_get_parameters;
    c.add_audio_effect = out_effect;
    c.remove_audio_effect = out_effect;
    out->stream.get_latency = out_latency;
    out->stream.set_volume = out_set_volume;
    out->stream.write = out_write;
    out->stream.get_render_position = out_render_position;
    out->stream.get_next_write_timestamp = out_next_write;
    out->stream.get_presentation_position = out_presentation_position;
    dev->out = out;
    *stream = &out->stream;
    return 0;
}

void close_output(audio_hw_device* d, audio_stream_out* s) {
    Device* dev = dev_of(d);
    out_standby(&s->common);
    std::lock_guard<std::mutex> guard(dev->lock);
    dev->out = nullptr;
    delete out_of(s);
}

int dev_init_check(const audio_hw_device*) { return 0; }
int dev_set_voice_volume(audio_hw_device*, float) { return 0; }
int dev_set_mode(audio_hw_device*, audio_mode_t) { return 0; }
int dev_set_mic_mute(audio_hw_device* d, bool mute) {
    std::lock_guard<std::mutex> guard(dev_of(d)->lock);
    dev_of(d)->mic_mute = mute;
    return 0;
}
int dev_get_mic_mute(const audio_hw_device* d, bool* mute) {
    std::lock_guard<std::mutex> guard(dev_of(d)->lock);
    *mute = dev_of(d)->mic_mute;
    return 0;
}
int dev_set_parameters(audio_hw_device*, const char*) { return 0; }
char* dev_get_parameters(const audio_hw_device*, const char*) { return strdup(""); }
int dev_dump(const audio_hw_device*, int) { return 0; }

// The kernel has no microphone on this phone yet
size_t in_buffer_size(const audio_hw_device*, const audio_config*) { return 0; }
int open_input(audio_hw_device*, audio_io_handle_t, audio_devices_t, audio_config*,
               audio_stream_in** stream, audio_input_flags_t, const char*, audio_source_t) {
    *stream = nullptr;
    return -ENODEV;
}
void close_input(audio_hw_device*, audio_stream_in*) {}

int dev_close(hw_device_t* d) {
    delete reinterpret_cast<Device*>(d);
    return 0;
}

int module_open(const hw_module_t* module, const char* name, hw_device_t** device) {
    if (strcmp(name, AUDIO_HARDWARE_INTERFACE)) return -EINVAL;
    Device* dev = new Device();
    audio_hw_device& hw = dev->hw;
    hw.common.tag = HARDWARE_DEVICE_TAG;
    hw.common.version = AUDIO_DEVICE_API_VERSION_2_0;
    hw.common.module = const_cast<hw_module_t*>(module);
    hw.common.close = dev_close;
    hw.init_check = dev_init_check;
    hw.set_voice_volume = dev_set_voice_volume;
    hw.set_mode = dev_set_mode;
    hw.set_mic_mute = dev_set_mic_mute;
    hw.get_mic_mute = dev_get_mic_mute;
    hw.set_parameters = dev_set_parameters;
    hw.get_parameters = dev_get_parameters;
    hw.get_input_buffer_size = in_buffer_size;
    hw.open_output_stream = open_output;
    hw.close_output_stream = close_output;
    hw.open_input_stream = open_input;
    hw.close_input_stream = close_input;
    hw.dump = dev_dump;
    *device = &hw.common;
    return 0;
}

hw_module_methods_t methods = {.open = module_open};

}  // namespace

extern "C" __attribute__((visibility("default"))) audio_module HAL_MODULE_INFO_SYM = {
    .common = {
        .tag = HARDWARE_MODULE_TAG,
        .module_api_version = AUDIO_MODULE_API_VERSION_0_1,
        .hal_api_version = HARDWARE_HAL_API_VERSION,
        .id = AUDIO_HARDWARE_MODULE_ID,
        .name = "iPhone 5 loudspeaker",
        .author = "n41-lineage",
        .methods = &methods,
    },
};
