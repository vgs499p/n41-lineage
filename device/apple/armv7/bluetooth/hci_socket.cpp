// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "bluetooth-armv7"

#include "hci_socket.h"

#include <errno.h>
#include <poll.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <time.h>
#include <unistd.h>

#include <log/log.h>

namespace {

// From Linux's net/bluetooth/{bluetooth,hci_sock}.h, which Android's headers leave out
constexpr int kProtoHci = 1;
constexpr uint16_t kChannelUser = 1;
struct sockaddr_hci {
    sa_family_t family;
    uint16_t dev;
    uint16_t channel;
};

// Android gives up on the HAL after 2.9 s
constexpr int kTries = 24;
constexpr useconds_t kPause = 100000;

// The BCM4334 sets reserved bits in the kind of advertisement (0x24 for 4). Linux's own stack
// masks them for this chip (HCI_QUIRK_FIXUP_LE_ADV_REPORT_EVT_TYPE), but does not see packets
// that go to a program.
void FixAdvertisingReport(uint8_t* p, size_t size) {
    constexpr uint8_t kLeMeta = 0x3e, kAdvertisingReport = 0x02, kKinds = 0x0f;
    if (size < 4 || p[0] != kLeMeta || p[2] != kAdvertisingReport) return;
    size_t at = 4;
    for (int left = p[3]; left > 0; left--) {
        // kind, address type, address (6), length, data, signal strength
        if (at + 9 > size || at + 9 + p[at + 8] + 1 > size) return;
        p[at] &= kKinds;
        at += 9 + p[at + 8] + 1;
    }
}

}  // namespace

int HciSocket::Open(OnPacket on_packet, std::function<void()> on_gone) {
    Close();
    int err = 0;
    for (int i = 0; i < kTries; i++) {
        if (i) usleep(kPause);
        fd_ = socket(AF_BLUETOOTH, SOCK_RAW | SOCK_CLOEXEC, kProtoHci);
        if (fd_ < 0) {
            err = errno;
            break;
        }
        sockaddr_hci addr = {AF_BLUETOOTH, 0, kChannelUser};
        if (!bind(fd_, reinterpret_cast<sockaddr*>(&addr), sizeof(addr))) {
            err = 0;
            break;
        }
        err = errno;
        close(fd_);
        fd_ = -1;
        // Not there yet, still loading its patch, or the last user is only just leaving
        if (err != ENODEV && err != EBUSY && err != EUSERS) break;
    }
    if (err) {
        ALOGE("hci0: %s", strerror(err));
        return -err;
    }
    // The kernel drops packets that do not fit
    const int room = 1 << 20;
    if (setsockopt(fd_, SOL_SOCKET, SO_RCVBUFFORCE, &room, sizeof(room))) {
        ALOGW("receive buffer: %s", strerror(errno));
    }
    stop_ = eventfd(0, EFD_CLOEXEC);
    if (stop_ < 0) {
        err = errno;
        Close();
        return -err;
    }
    on_packet_ = std::move(on_packet);
    on_gone_ = std::move(on_gone);
    reader_ = std::thread(&HciSocket::Read, this);
    return 0;
}

void HciSocket::Read() {
    // One read is one packet: its type, then the packet
    uint8_t buf[4096];
    for (;;) {
        pollfd fds[2] = {{fd_, POLLIN, 0}, {stop_, POLLIN, 0}};
        if (poll(fds, 2, -1) < 0 && errno != EINTR) break;
        if (fds[1].revents) return;
        if (!fds[0].revents) continue;
        ssize_t n = recv(fd_, buf, sizeof(buf), MSG_DONTWAIT);
        if (n < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (n <= 0) break;
        if (n < 2) continue;
        if (buf[0] == EVENT) FixAdvertisingReport(buf + 1, n - 1);
        on_packet_(buf[0], buf + 1, n - 1);
    }
    ALOGE("hci0 is gone: %s", strerror(errno));
    on_gone_();
}

bool HciSocket::Send(uint8_t type, const uint8_t* data, size_t size) {
    iovec parts[2] = {{&type, 1}, {const_cast<uint8_t*>(data), size}};
    ssize_t n = TEMP_FAILURE_RETRY(writev(fd_, parts, 2));
    if (n == static_cast<ssize_t>(size + 1)) return true;
    ALOGE("packet of type %d, %zu bytes, not sent: %s", type, size, strerror(errno));
    return false;
}

void HciSocket::Close() {
    if (reader_.joinable()) {
        const uint64_t one = 1;
        if (write(stop_, &one, sizeof(one)) < 0) ALOGE("stop: %s", strerror(errno));
        reader_.join();
    }
    if (stop_ >= 0) close(stop_);
    if (fd_ >= 0) close(fd_);
    stop_ = fd_ = -1;
}
