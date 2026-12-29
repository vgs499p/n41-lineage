// The Bluetooth HAL's socket on the kernel's own Bluetooth stack. A made-up chip sits behind
// /dev/vhci: a thread of this program answers its commands. Runs as /init.
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/reboot.h>
#include <time.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "../hci_socket.h"

using Bytes = std::vector<uint8_t>;
static std::atomic<int> bad;
#define CHECK(x) do { bool k = (x); printf("%s %s\n", k ? "ok  " : "FAIL", #x); bad += !k; } while (0)

static double now() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec + t.tv_nsec / 1e9;
}

struct Chip {
    int fd = -1;
    std::atomic<int> commands{0};
    std::atomic<bool> unplug{false};
    std::thread thread;

    void Put(const Bytes& p) {
        if (write(fd, p.data(), p.size()) != (ssize_t)p.size()) { bad++; printf("FAIL vhci: %m\n"); }
    }
    void Run() {
        uint8_t b[4096];
        while (!unplug) {
            pollfd p = {fd, POLLIN, 0};
            if (poll(&p, 1, 20) <= 0) continue;
            ssize_t n = read(fd, b, sizeof(b));
            if (n <= 0) break;
            if (b[0] == HciSocket::ACL) Put(Bytes(b, b + n));  // send it back
            if (b[0] != HciSocket::COMMAND) continue;
            commands++;
            const int op = b[1] | b[2] << 8;
            // The kernel refuses answers that are too short; the longest is the name's
            const uint8_t size = op == 0x0c14 ? 248 : 64;
            Bytes answer(7 + size);
            const uint8_t head[] = {4, 0x0e, static_cast<uint8_t>(4 + size), 1, b[1], b[2], 0};
            memcpy(answer.data(), head, sizeof(head));
            uint8_t* v = &answer[7];
            if (op == 0x1001) { v[0] = 6; v[3] = 6; v[4] = 15; }                      // Bluetooth 4.0, Broadcom
            if (op == 0x1005) { v[0] = 0xfd; v[1] = 3; v[2] = 64; v[3] = 8; v[5] = 1; }  // buffers
            if (op == 0x1009) memcpy(v, "\x01\x02\x03\x04\x05\x06", 6);               // address
            Put(answer);
        }
        close(fd);
    }
    void Start() {
        fd = open("/dev/vhci", O_RDWR);
        CHECK(fd >= 0);
        Put({0xff, 0});
        thread = std::thread(&Chip::Run, this);
    }
};

static std::mutex lock;
static std::vector<Bytes> got;
static std::atomic<int> gone;
static void packet(uint8_t type, uint8_t* data, size_t size) {
    std::lock_guard<std::mutex> guard(lock);
    got.emplace_back(1, type);
    got.back().insert(got.back().end(), data, data + size);
}
static std::vector<Bytes> wait_for(size_t count) {
    for (double end = now() + 3; now() < end; usleep(2000)) {
        std::lock_guard<std::mutex> guard(lock);
        if (got.size() >= count) break;
    }
    std::lock_guard<std::mutex> guard(lock);
    return std::move(got);
}

int main() {
    mount("dev", "/dev", "devtmpfs", 0, nullptr);
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("BLUETOOTH TEST starts\n");
    HciSocket hal;
    auto on_gone = [] { gone++; };

    double t = now();
    CHECK(hal.Open(packet, on_gone) == -ENODEV);
    printf("     without a chip it gave up after %.2f s\n", now() - t);
    CHECK(now() - t < 2.8);

    // Turned on while the kernel is still starting the chip
    Chip chip;
    chip.Start();
    t = now();
    CHECK(hal.Open(packet, on_gone) == 0);
    printf("     open took %.2f s, the kernel had sent %d commands\n", now() - t, chip.commands.load());
    usleep(200000);
    wait_for(0);

    const int before = chip.commands;
    const uint8_t reset[] = {0x03, 0x0c, 0};
    CHECK(hal.Send(HciSocket::COMMAND, reset, sizeof(reset)));
    auto p = wait_for(1);
    CHECK(p.size() == 1 && p[0].size() == 71 && !memcmp(p[0].data(), "\x04\x0e\x44\x01\x03\x0c\x00", 7));
    CHECK(chip.commands == before + 1);

    Bytes acl(4 + 1021);
    acl[0] = 0x0b; acl[1] = 0x20; acl[2] = 0xfd; acl[3] = 3;
    for (int i = 0; i < 1021; i++) acl[4 + i] = i * 7;
    CHECK(hal.Send(HciSocket::ACL, acl.data(), acl.size()));
    p = wait_for(1);
    CHECK(p.size() == 1 && p[0][0] == HciSocket::ACL && Bytes(p[0].begin() + 1, p[0].end()) == acl);

    // Two devices in one report, both with this chip's extra bits, then one cut short
    Bytes report = {4, 0x3e, 25, 2, 2, 0x24, 1, 1, 2, 3, 4, 5, 6, 3, 0x24, 0x24, 0x24, 0xc0,
                    0x13, 0, 6, 5, 4, 3, 2, 1, 0, 0xb0};
    report[2] = report.size() - 3;
    Bytes fixed = report;
    fixed[5] = 4;
    fixed[18] = 3;
    Bytes cut = {4, 0x3e, 6, 2, 9, 0x24, 1, 1, 2};
    chip.Put(report);
    chip.Put(cut);
    p = wait_for(2);
    CHECK(p.size() == 2 && p[0] == fixed && p[1] == cut);

    // More than Android takes in at once: nothing lost, nothing out of order
    for (int i = 0; i < 500; i++) {
        acl[4] = i;
        acl[5] = i >> 8;
        Bytes q(1, HciSocket::ACL);
        q.insert(q.end(), acl.begin(), acl.end());
        chip.Put(q);
    }
    p = wait_for(500);
    int wrong = 0;
    for (size_t i = 0; i < p.size(); i++) wrong += p[i][5] != (i & 0xff) || p[i][6] != (i >> 8);
    CHECK(p.size() == 500 && wrong == 0);

    int failed = 0;
    for (int i = 0; i < 50; i++) {
        hal.Close();
        failed += hal.Open(packet, on_gone) != 0 || !hal.Send(HciSocket::COMMAND, reset, sizeof(reset)) ||
                  wait_for(1).size() != 1;
    }
    CHECK(failed == 0);
    hal.Close();
    hal.Close();
    CHECK(gone == 0);

    // The chip disappears while in use
    CHECK(hal.Open(packet, on_gone) == 0);
    chip.unplug = true;
    chip.thread.join();
    for (int i = 0; i < 300 && !gone; i++) usleep(10000);
    CHECK(gone == 1);
    hal.Close();
    printf("BLUETOOTH TEST %s\n", bad ? "FAILED" : "PASSED");
    if (getpid() == 1) reboot(RB_POWER_OFF);
    return bad;
}
