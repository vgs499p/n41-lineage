// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#include "loader.h"

#include <errno.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace {

// After sbl1; BBUEUR4UpdateSource::getItems
const char* const kOrder[] = {"rpm", "sbl2", "dsp2", "dsp3", "dsp1", "apps"};

constexpr uint32_t kSbl1Address = 0x2a000000;  // its header goes along
constexpr uint32_t kSbl1Id = 21;
constexpr uint32_t kSblMagic[] = {0x844bdcd1, 0x73d71034};
constexpr size_t kSblHeader = 80;

// DLOAD
constexpr uint8_t kAck = 0x02, kNak = 0x03, kGo = 0x05, kParameters = 0x07, kParametersAre = 0x08, kWrite = 0x0f;

// Sahara, then Apple's
constexpr uint32_t kHello = 1, kHelloAnswer = 2, kReadData = 3, kEndOfImage = 4, kDone = 5, kDoneAnswer = 6;
constexpr uint32_t kEraseQuery = 0xa0, kEraseAnswer = 0xa1, kTicketQuery = 0xa2, kTicketIs = 0xa3,
                   kAppleEnd = 0xa4, kHashQuery = 0xa5, kHashAnswer = 0xa6;
constexpr uint32_t kModeImage = 0, kModeMemoryDebug = 2, kModeApple = 0x100;
constexpr uint32_t kUseHsic = 0x4943;  // from version 3 on; without it the modem would talk on a serial port
constexpr size_t kLargestPacket = 16384;

int64_t now_ms() {
    timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

uint32_t le32(const uint8_t* p) { return p[0] | p[1] << 8 | p[2] << 16 | static_cast<uint32_t>(p[3]) << 24; }

void put_le32(Bytes* b, uint32_t v) {
    for (int i = 0; i < 4; i++) b->push_back(v >> 8 * i);
}
void put_be(Bytes* b, uint32_t v, int bytes) {
    for (int i = bytes; i--;) b->push_back(v >> 8 * i);
}

uint16_t crc16(const uint8_t* p, size_t n) {
    uint16_t crc = 0xffff;
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++) crc = crc & 1 ? crc >> 1 ^ 0x8408 : crc >> 1;
    }
    return ~crc;
}

bool read_file(const std::string& path, Bytes* out) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f) return false;
    const std::streamoff size = f.tellg();
    if (size <= 0 || size > (64 << 20)) return false;
    // In one piece: byte by byte, dsp2's 32 MB take over a minute on this phone
    out->resize(size);
    f.seekg(0);
    return static_cast<bool>(f.read(reinterpret_cast<char*>(out->data()), size));
}

}  // namespace

std::string Firmware::Load(const std::string& directory) {
    images.clear();
    ticket.clear();
    std::vector<std::string> names = {"sbl1"};
    names.insert(names.end(), std::begin(kOrder), std::end(kOrder));
    for (const auto& n : names) {
        if (!read_file(directory + "/" + n + ".mbn", &images[n])) return directory + "/" + n + ".mbn is missing";
    }
    if (!read_file(directory + "/bbticket.der", &ticket)) return directory + "/bbticket.der is missing";
    return Check();
}

std::string Firmware::Check() const {
    const auto it = images.find("sbl1");
    if (it == images.end()) return "no sbl1";
    const Bytes& d = it->second;
    if (d.size() < kSblHeader || le32(&d[0]) != kSblMagic[0] || le32(&d[4]) != kSblMagic[1] || le32(&d[8]) != kSbl1Id) {
        return "sbl1.mbn is not the first program of a modem like this";
    }
    if (le32(&d[24]) != kSbl1Address + kSblHeader) return "sbl1.mbn belongs to another modem";
    const uint64_t code = le32(&d[32]), signature = le32(&d[40]);
    if (kSblHeader + code + signature > d.size() || !signature) return "sbl1.mbn is cut short";
    const auto sig = d.begin() + kSblHeader + code;
    if (std::all_of(sig, sig + signature, [](uint8_t b) { return b == 0; })) {
        return "sbl1.mbn has no signature: it is Apple's download, not the copy signed for this phone";
    }
    for (const char* n : kOrder) {
        const auto i = images.find(n);
        if (i == images.end() || i->second.empty()) return std::string("no ") + n;
    }
    return ticket.empty() ? "no ticket" : "";
}

uint32_t Loader::Packet::Word(size_t i) const { return Has(i + 1) ? le32(&body[4 * i]) : 0; }

void Loader::Drop() {
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    in_.clear();
}

bool Loader::Open(int ms) {
    if (fd_ >= 0) return true;
    in_.clear();
    const int64_t end = now_ms() + ms;
    while ((fd_ = open_port_()) < 0) {
        if (now_ms() >= end) {
            printf("the modem is not on USB\n");
            return false;
        }
        usleep(20000);
    }
    return true;
}

// Reads what there is, at least one byte
Loader::Result Loader::Fill(int ms) {
    if (fd_ < 0) return Result::GONE;
    const int64_t end = now_ms() + ms;
    for (;;) {
        pollfd p = {fd_, POLLIN, 0};
        const int n = poll(&p, 1, static_cast<int>(std::max<int64_t>(0, end - now_ms())));
        if (n < 0 && errno == EINTR) continue;
        if (n < 0) return Result::GONE;
        if (!n) return Result::TIMEOUT;
        uint8_t b[4096];
        const ssize_t got = read(fd_, b, sizeof(b));
        if (got > 0) {
            in_.insert(in_.end(), b, b + got);
            return Result::OK;
        }
        if (got < 0 && (errno == EAGAIN || errno == EINTR) && !(p.revents & (POLLHUP | POLLERR | POLLNVAL))) continue;
        return Result::GONE;
    }
}

Loader::Result Loader::Take(uint8_t* to, size_t size, int ms) {
    const int64_t end = now_ms() + ms;
    while (in_.size() < size) {
        const Result r = Fill(static_cast<int>(std::max<int64_t>(0, end - now_ms())));
        if (r != Result::OK) return r;
    }
    memcpy(to, in_.data(), size);
    in_.erase(in_.begin(), in_.begin() + size);
    return Result::OK;
}

bool Loader::Write(const uint8_t* data, size_t size, int ms) {
    int64_t end = now_ms() + ms;
    while (size && fd_ >= 0) {
        const ssize_t n = write(fd_, data, std::min<size_t>(size, 65536));
        if (n > 0) {
            data += n;
            size -= n;
            end = now_ms() + ms;  // as long as it moves
            continue;
        }
        if (n < 0 && errno != EAGAIN && errno != EINTR) break;
        const int64_t left = end - now_ms();
        if (left <= 0) {
            errno = ETIMEDOUT;
            break;
        }
        pollfd p = {fd_, POLLOUT, 0};
        poll(&p, 1, static_cast<int>(left));
    }
    if (size) printf("writing to the modem: %s\n", strerror(errno));
    return !size;
}

// --- DLOAD: 0x7e, the payload and its checksum with 0x7d in front of either special byte, 0x7e

bool Loader::Frame(const Bytes& payload) {
    Bytes all = payload;
    const uint16_t crc = crc16(payload.data(), payload.size());
    all.push_back(crc);
    all.push_back(crc >> 8);
    Bytes out = {0x7e};
    for (uint8_t b : all) {
        if (b == 0x7d || b == 0x7e) {
            out.push_back(0x7d);
            b ^= 0x20;
        }
        out.push_back(b);
    }
    out.push_back(0x7e);
    return Write(out.data(), out.size(), time_.answer_ms * 5);
}

Loader::Result Loader::Unframe(Bytes* payload, int ms) {
    const int64_t end = now_ms() + ms;
    for (;;) {
        const auto flag = std::find(in_.begin(), in_.end(), 0x7e);
        if (flag == in_.end()) {
            const Result r = Fill(static_cast<int>(std::max<int64_t>(0, end - now_ms())));
            if (r != Result::OK) return r;
            continue;
        }
        payload->clear();
        for (auto i = in_.begin(); i != flag; ++i) {
            if (*i == 0x7d && i + 1 != flag) payload->push_back(*++i ^ 0x20);
            else payload->push_back(*i);
        }
        in_.erase(in_.begin(), flag + 1);
        if (payload->size() < 3) continue;  // between two frames
        const size_t n = payload->size() - 2;
        const uint16_t crc = crc16(payload->data(), n);
        if ((*payload)[n] != (crc & 0xff) || (*payload)[n + 1] != crc >> 8) continue;
        payload->resize(n);
        return Result::OK;
    }
}

Loader::Result Loader::Ask(const Bytes& request, uint8_t answer, Bytes* reply) {
    if (!Frame(request)) return Result::GONE;
    const Result r = Unframe(reply, time_.answer_ms * (request[0] == kParameters ? 1 : 5));
    if (r != Result::OK) return r;
    if ((*reply)[0] == answer) return Result::OK;
    printf("the boot ROM answered 0x%02x to 0x%02x", (*reply)[0], request[0]);
    if ((*reply)[0] == kNak && reply->size() >= 3) printf(", reason %d", (*reply)[1] << 8 | (*reply)[2]);
    printf("\n");
    return Result::FAILED;
}

Loader::Result Loader::Dload(const Bytes& sbl1) {
    Bytes reply;
    Result r = Result::TIMEOUT;
    if (Fill(300) == Result::OK && in_.size() >= 8 && le32(in_.data()) == kHello) {
        printf("the boot ROM starts with Sahara, not DLOAD: not the modem this was written for\n");
        return Result::FAILED;
    }
    for (int i = 0; i < 10 && r == Result::TIMEOUT; i++) {
        r = Ask({kParameters}, kParametersAre, &reply);
    }
    if (r != Result::OK) return r;
    if (reply.size() < 5) return Result::FAILED;
    const size_t most = reply[3] << 8 | reply[4];
    printf("boot ROM: protocol %d, %zu bytes at a time\n", reply[1], most);
    if (!most) return Result::FAILED;

    for (size_t at = 0; at < sbl1.size();) {
        const size_t n = std::min(most, sbl1.size() - at);
        Bytes b = {kWrite};
        put_be(&b, kSbl1Address + at, 4);
        put_be(&b, n, 2);
        b.insert(b.end(), sbl1.begin() + at, sbl1.begin() + at + n);
        r = Ask(b, kAck, &reply);
        if (r != Result::OK) {
            printf("sbl1 stopped at byte %zu of %zu\n", at, sbl1.size());
            // Not from the top: a second try could follow half a program
            return r == Result::GONE ? r : Result::FAILED;
        }
        at += n;
    }
    Bytes go = {kGo};
    put_be(&go, kSbl1Address, 4);
    r = Ask(go, kAck, &reply);
    // It may be gone before its answer
    if (r == Result::FAILED) return r;
    printf("sbl1 sent and started\n");
    return Result::OK;
}

// --- Sahara

bool Loader::Send(uint32_t command, const std::vector<uint32_t>& words, const Bytes& data) {
    Bytes b;
    put_le32(&b, command);
    put_le32(&b, 8 + 4 * words.size() + data.size());
    for (uint32_t w : words) put_le32(&b, w);
    b.insert(b.end(), data.begin(), data.end());
    return Write(b.data(), b.size(), 10000);
}

Loader::Result Loader::Receive(Packet* p, int ms) {
    uint8_t head[8];
    Result r = Take(head, sizeof(head), ms);
    if (r != Result::OK) return r;
    p->command = le32(head);
    const uint32_t size = le32(head + 4);
    if (size < sizeof(head) || size > kLargestPacket) {
        printf("not a packet: %08x %08x\n", p->command, size);
        return Result::FAILED;
    }
    p->body.resize(size - sizeof(head));
    return p->body.empty() ? Result::OK : Take(p->body.data(), p->body.size(), 5000);
}

// Waits for a session to start, over a restart of the modem if need be
Loader::Result Loader::Hello(uint32_t* mode) {
    Packet p;
    for (int i = 0; i < 8; i++) {
        if (!Open(time_.port_ms)) return Result::GONE;
        const Result r = Receive(&p, hello_ms_);
        if (r != Result::OK || p.command != kHello || !p.Has(4)) {
            if (r == Result::OK) printf("0x%x instead of a hello\n", p.command);
            if (r == Result::TIMEOUT) nudge_();
            Drop();
            continue;
        }
        // Version, lowest version, longest packet, mode; Apple's: flash maker, version, modem
        *mode = p.Word(3);
        sahara_ = p.Word(5);
        printf("hello: version %u, mode 0x%x, flash 0x%x, Apple's version %u, modem 0x%x\n", p.Word(0), *mode,
               p.Word(4), sahara_, p.Word(6));
        // Version and mode go back as they came. The first spare word is the board: 0 for the iPhone 5
        if (!Send(kHelloAnswer, {p.Word(0), p.Word(0), 0, *mode, 0, 0, 0, 0, 0, 0})) {
            Drop();
            continue;
        }
        return Result::OK;
    }
    printf("the modem does not start a session\n");
    return Result::TIMEOUT;
}

// Sends one program, to the end of the session
bool Loader::Image(const std::string& name) {
    const Bytes* d = &fw_.images.at(name);
    const int64_t start = now_ms();
    bool first = true;
    Packet p;
    while (Receive(&p, time_.data_ms) == Result::OK) {
        if (p.command == kReadData && p.Has(3)) {
            const uint32_t id = p.Word(0), at = p.Word(1), size = p.Word(2);
            if (first) printf("%s: the modem calls it %u\n", name.c_str(), id);
            first = false;
            if (at > d->size() || size > d->size() - at) {
                printf("%s: %u bytes at %u, but it has %zu\n", name.c_str(), size, at, d->size());
                return false;
            }
            if (!Write(d->data() + at, size, time_.data_ms)) return false;
        } else if (p.command == kEndOfImage && p.Has(2)) {
            if (p.Word(1)) {
                printf("%s: refused, status 0x%x\n", name.c_str(), p.Word(1));
                return false;
            }
            printf("%s: taken after %.1f s\n", name.c_str(), (now_ms() - start) / 1e3);
            return Finish();
        } else {
            printf("%s: unexpected packet 0x%x\n", name.c_str(), p.command);
            return false;
        }
    }
    printf("%s: the modem stopped asking\n", name.c_str());
    return false;
}

// A session of Apple's: may the settings go, the ticket, are these the right programs
bool Loader::Apple() {
    Packet p;
    while (Receive(&p, time_.data_ms) == Result::OK) {
        bool sent = true;
        if (p.command == kEraseQuery) {
            if (p.Word(0)) {
                printf("the modem is rebuilding its settings; this takes a while\n");
                hello_ms_ = time_.erase_ms;
            }
            // 0: keep the modem's settings. 1 would erase them, calibration included. Never send it.
            std::vector<uint32_t> answer = {0};
            if (sahara_ >= 3) answer.push_back(kUseHsic);
            sent = Send(kEraseAnswer, answer);
        } else if (p.command == kTicketQuery && p.Has(1)) {
            if (fw_.ticket.size() > p.Word(0)) {
                printf("the ticket has %zu bytes, the modem takes %u\n", fw_.ticket.size(), p.Word(0));
                return false;
            }
            sent = Send(kTicketIs, {}, fw_.ticket);
            printf("ticket sent\n");
        } else if (p.command == kHashQuery) {
            sent = Send(kHashAnswer, {1});
        } else if (p.command == kAppleEnd) {
            printf("ticket accepted\n");
            return Finish();
        } else {
            printf("unexpected packet 0x%x in Apple's session\n", p.command);
            return false;
        }
        if (!sent) return false;
    }
    printf("the modem broke off Apple's session; it may not accept the ticket\n");
    return false;
}

bool Loader::Finish() {
    Packet p;
    if (!Send(kDone, {})) return false;
    const Result r = Receive(&p, 10000);
    // The last program may start without an answer
    if (r == Result::GONE) {
        Drop();
        return true;
    }
    if (r == Result::OK && p.command == kDoneAnswer) return true;
    printf("no end of the session\n");
    return false;
}

bool Loader::Run() {
    hello_ms_ = time_.hello_ms;
    if (!Open(time_.port_ms)) return false;
    switch (Dload(fw_.images.at("sbl1"))) {
        case Result::OK: break;
        case Result::TIMEOUT: printf("the boot ROM does not answer\n"); return false;
        case Result::GONE: printf("the modem went away while it took sbl1\n"); return false;
        case Result::FAILED: return false;
    }
    std::vector<std::string> left(std::begin(kOrder), std::end(kOrder));
    for (int other = 0; !left.empty();) {
        uint32_t mode;
        if (Hello(&mode) != Result::OK) return false;
        if (mode == kModeApple) {
            if (++other > 4) {
                printf("the modem asks for the ticket over and over\n");
                return false;
            }
            if (!Apple()) return false;
        } else if (mode == kModeImage || mode == 1) {
            if (!Image(left.front())) return false;
            left.erase(left.begin());
        } else {
            printf(mode == kModeMemoryDebug ? "the modem crashed and offers its memory\n" : "unknown mode\n");
            return false;
        }
    }
    return true;
}
