// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

using Bytes = std::vector<uint8_t>;

// Sends the iPhone 5's modem (MDM9615M, Apple's "Mav5") its programs. It keeps only its settings
// in a flash of its own, so this happens each time it is switched on:
//
//   1. The boot ROM takes sbl1 over Qualcomm's old download protocol (DLOAD): framed packets that
//      write to an address and jump there.
//   2. sbl1 and what follows ask for the other six over Sahara, one session each, always in the
//      same order. In sessions of its own mode, Apple's addition, the modem asks for the ticket
//      that allows these programs on this one phone.
//
// Order, sizes and answers are those of iOS 8.4.1 (libBBUpdaterDynamic, 12H321: BBUEURLoader,
// BBUEUR4Programmer, BBUEUR4UpdateSource). They differ from later modems' such as the SE's.
struct Firmware {
    std::map<std::string, Bytes> images;  // "sbl1", "rpm", ...
    Bytes ticket;                         // bbticket.der

    // Empty, or what is wrong with it
    std::string Load(const std::string& directory);
    std::string Check() const;
};

struct Timing {
    int port_ms = 15000;     // for the modem to be on USB, also between two programs
    int answer_ms = 1000;    // DLOAD
    int hello_ms = 10000;    // Sahara: for a session to start
    int data_ms = 60000;     // within a session; the modem checks what it got
    int erase_ms = 180000;   // if the modem is rebuilding its settings
};

class Loader {
  public:
    // open_port: a descriptor to the modem's port in raw mode, or -1 if it is not there now.
    // nudge: have the port looked at again; the link does not show that the modem restarted.
    Loader(const Firmware& firmware, std::function<int()> open_port, std::function<void()> nudge,
           Timing timing = {})
        : fw_(firmware), open_port_(std::move(open_port)), nudge_(std::move(nudge)), time_(timing) {}
    ~Loader() { Drop(); }
    Loader(const Loader&) = delete;
    Loader& operator=(const Loader&) = delete;

    bool Run();

  private:
    enum class Result { OK, TIMEOUT, GONE, FAILED };
    struct Packet {
        uint32_t command = 0;
        Bytes body;
        uint32_t Word(size_t i) const;
        bool Has(size_t words) const { return body.size() >= 4 * words; }
    };

    bool Open(int ms);
    void Drop();
    Result Fill(int ms);
    Result Take(uint8_t* to, size_t size, int ms);
    bool Write(const uint8_t* data, size_t size, int ms);

    bool Frame(const Bytes& payload);
    Result Unframe(Bytes* payload, int ms);
    Result Ask(const Bytes& request, uint8_t answer, Bytes* reply);
    Result Dload(const Bytes& sbl1);

    bool Send(uint32_t command, const std::vector<uint32_t>& words, const Bytes& data = {});
    Result Receive(Packet* p, int ms);
    Result Hello(uint32_t* mode);
    bool Image(const std::string& name);
    bool Apple();
    bool Finish();

    const Firmware& fw_;
    std::function<int()> open_port_;
    std::function<void()> nudge_;
    const Timing time_;
    int fd_ = -1;
    Bytes in_;                 // read, not used yet
    uint32_t sahara_ = 0;      // the modem's idea of the protocol's version
    int hello_ms_ = 0;
};
