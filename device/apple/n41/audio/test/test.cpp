// The speaker HAL against a real ALSA card: snd-aloop hands what is played on device 0 to
// a recording on device 1. Runs as /init in an emulator; see run.sh.
#include <fcntl.h>
#include <math.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <thread>
#include <vector>

#include <hardware/audio.h>
#include <tinyalsa/asoundlib.h>

extern "C" audio_module HMI;
static int bad;
#define CHECK(x) do { bool k = (x); printf("%s %s\n", k ? "ok  " : "FAIL", #x); bad += !k; } while (0)

static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

int main() {
    mount("dev", "/dev", "devtmpfs", 0, nullptr);
    mount("proc", "/proc", "proc", 0, nullptr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    const bool have_card = access("/dev/snd/pcmC0D1c", F_OK) == 0;
    printf("AUDIO TEST %s\n", have_card ? "with a card" : "without a card");

    hw_device_t* raw = nullptr;
    CHECK(HMI.common.methods->open(&HMI.common, AUDIO_HARDWARE_INTERFACE, &raw) == 0);
    auto* dev = reinterpret_cast<audio_hw_device*>(raw);
    audio_config cfg = AUDIO_CONFIG_INITIALIZER;
    cfg.sample_rate = 44100;
    cfg.channel_mask = AUDIO_CHANNEL_OUT_STEREO;
    cfg.format = AUDIO_FORMAT_PCM_16_BIT;
    audio_stream_out *out = nullptr, *second = nullptr;
    CHECK(dev->open_output_stream(dev, 1, AUDIO_DEVICE_OUT_SPEAKER, AUDIO_OUTPUT_FLAG_PRIMARY, &cfg, &out, "") == -EINVAL);
    CHECK(cfg.sample_rate == 48000);
    CHECK(dev->open_output_stream(dev, 1, AUDIO_DEVICE_OUT_SPEAKER, AUDIO_OUTPUT_FLAG_PRIMARY, &cfg, &out, "") == 0 && out);
    CHECK(dev->open_output_stream(dev, 2, AUDIO_DEVICE_OUT_SPEAKER, AUDIO_OUTPUT_FLAG_PRIMARY, &cfg, &second, "") == -EBUSY);

    const size_t bytes = out->common.get_buffer_size(&out->common), frames = bytes / 4;
    for (int round = 0; round < 2; round++) {
        std::vector<int16_t> heard;
        std::atomic<bool> stop{false}, ready{false};
        std::thread rec;
        if (have_card) {
            rec = std::thread([&] {
                pcm_config c = {};
                c.channels = 2; c.rate = 48000; c.period_size = 960; c.period_count = 4;
                c.format = PCM_FORMAT_S16_LE;
                pcm* p = pcm_open(0, 1, PCM_IN, &c);
                if (!pcm_is_ready(p)) printf("FAIL record: %s\n", pcm_get_error(p));
                int16_t b[960 * 2];
                ready = true;
                while (!stop && !pcm_read(p, b, sizeof(b))) heard.insert(heard.end(), b, b + 960 * 2);
                pcm_close(p);
            });
            while (!ready) usleep(1000);
        }
        // Left alone would be 1000, right alone 3000: the speaker must get 2000 on both
        std::vector<int16_t> data(frames * 2);
        for (size_t i = 0; i < frames; i++) { data[2 * i] = 1000; data[2 * i + 1] = 3000; }
        uint64_t last = 0, pos = 0;
        int positions = 0, backwards = 0;
        timespec at{};
        const double start = now();
        for (int i = 0; i < 100; i++) {  // 2 s
            if (out->write(out, data.data(), bytes) != (ssize_t)bytes) { bad++; printf("FAIL write\n"); break; }
            if (!out->get_presentation_position(out, &pos, &at)) {
                positions++;
                backwards += pos < last;
                last = pos;
                if (fabs(at.tv_sec + at.tv_nsec / 1e9 - now()) > 0.2) { bad++; printf("FAIL timestamp is off\n"); }
            }
        }
        const double took = now() - start;
        uint32_t rendered = 0;
        out->get_render_position(out, &rendered);
        printf("     2 s of sound took %.2f s, %d positions, last %llu, rendered %u\n", took, positions,
               (unsigned long long)last, rendered);
        CHECK(took > 1.85 && took < 2.3);
        CHECK(backwards == 0);
        if (have_card) {
            CHECK(positions > 90);
            CHECK(last > (round * 96000u) + 90000 && last <= (round + 1) * 96000u);
            CHECK(rendered > 90000 && rendered <= 96000);
        }
        CHECK(out->common.standby(&out->common) == 0);
        if (have_card) {
            stop = true;
            rec.join();
            size_t mixed = 0, other = 0;
            for (size_t i = 0; i + 1 < heard.size(); i += 2) {
                if (heard[i] == 2000 && heard[i + 1] == 2000) mixed++;
                else if (heard[i] || heard[i + 1]) other++;
            }
            printf("     recorded: %zu mixed frames, %zu wrong ones\n", mixed, other);
            CHECK(mixed > 86400);
            CHECK(other == 0);
        }
    }
    dev->close_output_stream(dev, out);
    out = nullptr;
    CHECK(dev->open_output_stream(dev, 3, AUDIO_DEVICE_OUT_SPEAKER, AUDIO_OUTPUT_FLAG_PRIMARY, &cfg, &out, "") == 0);
    dev->close_output_stream(dev, out);
    CHECK(dev->common.close(&dev->common) == 0);
    printf("AUDIO TEST %s\n", bad ? "FAILED" : "PASSED");
    if (getpid() == 1) reboot(RB_POWER_OFF);
    return bad;
}
