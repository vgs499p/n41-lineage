// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <stddef.h>
#include <stdint.h>

#include <functional>
#include <thread>

// Bluetooth packets to and from the chip, through Linux's hci0. The kernel's hci_bcm driver
// looks after the chip itself: power, serial port, Broadcom's patch, address and sleep.
class HciSocket {
  public:
    enum Type : uint8_t { COMMAND = 1, ACL = 2, SCO = 3, EVENT = 4, ISO = 5 };
    using OnPacket = std::function<void(uint8_t type, uint8_t* data, size_t size)>;

    ~HciSocket() { Close(); }
    // Takes hci0 away from the kernel's own Bluetooth stack. 0 or -errno, after 2.4 s at most.
    // Both functions are called on a thread of this class: on_gone if the chip disappears.
    int Open(OnPacket on_packet, std::function<void()> on_gone);
    bool Send(uint8_t type, const uint8_t* data, size_t size);
    void Close();

  private:
    void Read();

    int fd_ = -1;
    int stop_ = -1;
    std::thread reader_;
    OnPacket on_packet_;
    std::function<void()> on_gone_;
};
