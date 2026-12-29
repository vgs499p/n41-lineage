// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
//
// modem-n41 [--firmware DIR] [--check] [--off]
// Switches the modem on (kernel/patches/), sends it its programs and waits for it to run them.
#include <dirent.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <fstream>
#include <string>

#include "loader.h"

static const std::string kDriver = "/sys/bus/platform/devices/baseband/";
static const std::string kUsb = "/sys/bus/usb/devices/";
constexpr int kBooted = 0x9034;

static bool tell(const char* file, const char* value) {
    const int fd = open((kDriver + file).c_str(), O_WRONLY | O_CLOEXEC);
    const bool ok = fd >= 0 && write(fd, value, strlen(value)) > 0;
    if (!ok) printf("%s%s: %m\n", kDriver.c_str(), file);
    if (fd >= 0) close(fd);
    return ok;
}

// Whether the modem has power. HSIC does not show that it left, so it stays listed once switched off.
static bool powered() {
    std::ifstream f(kDriver + "state");
    std::string word;
    int on = 0;
    f >> word >> on;
    return on;
}

static int hex_of(const std::string& path) {
    std::ifstream f(path);
    int v = -1;
    f >> std::hex >> v;
    return f ? v : -1;
}

template <typename F>
static std::string find_in(const std::string& directory, F wanted) {
    std::string found;
    DIR* d = opendir(directory.c_str());
    if (!d) return found;
    while (dirent* e = readdir(d)) {
        if (wanted(std::string(e->d_name))) {
            found = e->d_name;
            break;
        }
    }
    closedir(d);
    return found;
}

static std::string usb_device(int product) {
    return find_in(kUsb, [&](const std::string& n) {
        return hex_of(kUsb + n + "/idVendor") == 0x05c6 && (hex_of(kUsb + n + "/idProduct") == product);
    });
}

static int open_port() {
    const std::string device = usb_device(0x9008);
    if (device.empty()) return -1;
    std::string tty;
    find_in(kUsb + device, [&](const std::string& n) {
        if (n.compare(0, device.size() + 1, device + ":")) return false;
        tty = find_in(kUsb + device + "/" + n, [](const std::string& t) { return !t.compare(0, 6, "ttyUSB"); });
        return !tty.empty();
    });
    if (tty.empty()) return -1;
    const int fd = open(("/dev/" + tty).c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK | O_CLOEXEC);
    termios t;
    if (fd < 0) return -1;
    if (tcgetattr(fd, &t)) {
        close(fd);
        return -1;
    }
    cfmakeraw(&t);
    t.c_cflag |= CLOCAL | CREAD;
    tcsetattr(fd, TCSANOW, &t);
    return fd;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IOLBF, 0);
    std::string directory = "/data/vendor/modem";
    bool check = false;
    for (int i = 1; i < argc; i++) {
        const std::string a = argv[i];
        if (a == "--firmware" && i + 1 < argc) directory = argv[++i];
        else if (a == "--check") check = true;
        else if (a == "--off") return !tell("modem_power", "0");
        else {
            fprintf(stderr, "usage: modem-n41 [--firmware DIR] [--check] [--off]\n");
            return 2;
        }
    }
    Firmware firmware;
    const std::string wrong = firmware.Load(directory);
    if (!wrong.empty()) {
        printf("%s\n", wrong.c_str());
        return 1;
    }
    if (check) {
        printf("the modem's files are complete and signed\n");
        return 0;
    }
    if (powered() && !usb_device(kBooted).empty()) {
        printf("the modem is running already\n");
        return 0;
    }
    if (!tell("modem_power", "1")) return 1;
    // Switched on before without a restart of Linux, the boot ROM is still listed from that time:
    // HSIC does not show that it left. A reset gives the new one its address.
    tell("reenumerate", "1");
    if (Loader(firmware, open_port, [] { tell("reenumerate", "1"); }).Run()) {
        for (int i = 0; i < 300; i++) {
            if (!usb_device(kBooted).empty()) {
                printf("the modem runs\n");
                return 0;
            }
            // apps waits for a sign from the host before it comes back (kernel/patches/)
            if (i % 100 == 10) tell("reenumerate", "1");
            usleep(100000);
        }
        printf("the modem has its programs but did not come back\n");
    }
    tell("modem_power", "0");
    return 1;
}
