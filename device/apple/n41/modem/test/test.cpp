// The modem's loader against a made-up modem on a pseudo terminal. It knows the protocol from
// Apple's side, keeps its own copy of the programs and is strict. Runs on any Unix. With a folder
// of real .mbn files as argument, it takes those.
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

#include <atomic>
#include <mutex>
#include <thread>

#include "../loader.h"

static std::atomic<int> bad;
#define CHECK(x) do { bool k = (x); printf("%s %s\n", k ? "ok  " : "FAIL", #x); bad += !k; } while (0)
#define SURE(x) do { if (!(x)) { if (why.empty()) why = #x; return false; } } while (0)

static uint32_t word(const Bytes& b, size_t i) {
    uint32_t v = 0;
    if (b.size() >= 4 * i + 4) memcpy(&v, &b[4 * i], 4);
    return v;
}
static Bytes words(std::initializer_list<uint32_t> l) {
    Bytes b(l.size() * 4);
    memcpy(b.data(), l.begin(), b.size());
    return b;
}

struct Modem {
    // What goes on this time
    int nak_at = -1;            // write number
    int refuse = -1;            // program number
    bool restart = true;        // is another USB device after sbl1
    bool silent_restart = false;  // ... which nobody notices without a nudge
    bool deaf = false;
    bool crash = false;
    bool rebuilding = false;
    uint32_t version = 3;
    uint32_t ticket_room = 8192;

    Firmware expect;
    std::string why;            // the first thing the loader did wrong
    std::vector<std::string> took;
    std::atomic<int> nudges{0};
    bool complete = false;

    int fd = -1;
    std::mutex lock;
    std::string path;           // empty: not on USB
    std::atomic<bool> stop{false};
    std::thread thread;

    void Plug() {
        const int f = posix_openpt(O_RDWR | O_NOCTTY);
        grantpt(f);
        unlockpt(f);
        std::lock_guard<std::mutex> g(lock);
        path = ptsname(f);
        const int slave = open(path.c_str(), O_RDWR | O_NOCTTY);
        termios t;
        tcgetattr(slave, &t);
        cfmakeraw(&t);
        tcsetattr(slave, TCSANOW, &t);
        keep = slave;
        fd = f;
    }
    int keep = -1;
    void Unplug() {
        std::lock_guard<std::mutex> g(lock);
        path.clear();
        if (keep >= 0) close(keep);
        if (fd >= 0) close(fd);
        keep = fd = -1;
    }
    int OpenPort() {
        std::lock_guard<std::mutex> g(lock);
        return path.empty() ? -1 : open(path.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    }

    bool Get(uint8_t* to, size_t n) {
        while (n) {
            pollfd p = {fd, POLLIN, 0};
            if (stop) return false;
            if (poll(&p, 1, 50) <= 0) continue;
            const ssize_t r = read(fd, to, n);
            if (r <= 0) {
                usleep(1000);
                continue;
            }
            to += r;
            n -= r;
        }
        return true;
    }
    bool Put(const Bytes& b) {
        for (size_t at = 0; at < b.size();) {
            const ssize_t r = write(fd, &b[at], b.size() - at);
            if (r > 0) at += r;
            else if (stop) return false;
        }
        return true;
    }
    static uint16_t Crc(const Bytes& b) {  // the table-free form from RFC 1662's polynomial
        uint32_t c = 0xffff;
        for (uint8_t x : b) {
            uint8_t t = x ^ (c & 0xff);
            t ^= t << 4;
            c = (c >> 8) ^ (t << 8) ^ (t << 3) ^ (t >> 4);
            c &= 0xffff;
        }
        return c ^ 0xffff;
    }
    bool GetFrame(Bytes* out) {
        for (;;) {
            Bytes b;
            uint8_t c;
            while (true) {
                if (!Get(&c, 1)) return false;
                if (c == 0x7e) break;
                if (c == 0x7d) {
                    if (!Get(&c, 1)) return false;
                    c ^= 0x20;
                }
                b.push_back(c);
            }
            if (b.empty()) continue;
            SURE(b.size() >= 3);
            const uint16_t crc = b[b.size() - 2] | b[b.size() - 1] << 8;
            b.resize(b.size() - 2);
            SURE(crc == Crc(b));
            *out = b;
            return true;
        }
    }
    bool PutFrame(Bytes b) {
        const uint16_t crc = Crc(b);
        b.push_back(crc);
        b.push_back(crc >> 8);
        Bytes f = {0x7e};
        for (uint8_t c : b) {
            if (c == 0x7e || c == 0x7d) { f.push_back(0x7d); c ^= 0x20; }
            f.push_back(c);
        }
        f.push_back(0x7e);
        return Put(f);
    }
    bool BootRom() {
        Bytes b, memory;
        for (int writes = 0;; ) {
            if (!GetFrame(&b)) return false;
            if (deaf) continue;
            if (b == Bytes{7}) {
                PutFrame({8, 7, 2, 0x04, 0x00, 0, 0, 0});  // 1024 bytes at a time
            } else if (b[0] == 0x0f) {
                SURE(b.size() > 7);
                const uint32_t at = b[1] << 24 | b[2] << 16 | b[3] << 8 | b[4], n = b[5] << 8 | b[6];
                SURE(at == 0x2a000000 + memory.size());
                SURE(n == b.size() - 7 && n <= 1024);
                if (writes++ == nak_at) return PutFrame({3, 0, 7}) && false;
                memory.insert(memory.end(), b.begin() + 7, b.end());
                PutFrame({2});
            } else if (b[0] == 5) {
                SURE((b == Bytes{5, 0x2a, 0, 0, 0}));
                SURE(memory == expect.images.at("sbl1"));
                took.push_back("sbl1");
                return PutFrame({2});
            } else {
                SURE(!"known command");
            }
        }
    }
    bool PutPacket(uint32_t command, const Bytes& body) {
        Bytes b = words({command, static_cast<uint32_t>(8 + body.size())});
        b.insert(b.end(), body.begin(), body.end());
        return Put(b);
    }
    bool GetPacket(uint32_t command, Bytes* body) {
        uint8_t h[8];
        if (!Get(h, 8)) return false;
        uint32_t c, n;
        memcpy(&c, h, 4);
        memcpy(&n, h + 4, 4);
        SURE(c == command);
        SURE(n >= 8 && n < 20000);
        body->resize(n - 8);
        return Get(body->data(), body->size());
    }
    bool Session(uint32_t mode) {
        Bytes b;
        PutPacket(1, words({2, 1, 0x400, mode, 0x20, version, 0x9034, 0, 0, 0}));
        if (!GetPacket(2, &b)) return false;
        SURE(b.size() == 40 && word(b, 0) == 2 && word(b, 2) == 0 && word(b, 3) == mode);
        for (int i = 4; i < 10; i++) SURE(word(b, i) == 0);
        return true;
    }
    bool End() {
        Bytes b;
        if (!GetPacket(5, &b)) return false;
        SURE(b.empty());
        return PutPacket(6, words({took.size() == 7}));
    }
    bool Program(const char* name, int number) {
        const Bytes& d = expect.images.at(name);
        if (!Session(0)) return false;
        // The header first, then the parts in no order, as for an ELF file
        std::vector<std::pair<size_t, size_t>> parts = {{0, 52}};
        for (size_t at = 52, step = 4096; at < d.size(); at += step, step = 100000) {
            parts.insert(parts.begin() + 1, {at, std::min(step, d.size() - at)});
        }
        for (const auto& p : parts) {
            PutPacket(3, words({77, static_cast<uint32_t>(p.first), static_cast<uint32_t>(p.second)}));
            Bytes got(p.second);
            if (!Get(got.data(), got.size())) return false;
            SURE(!memcmp(got.data(), &d[p.first], p.second));
        }
        took.push_back(name);
        PutPacket(4, words({77, number == refuse ? 0x18u : 0}));
        return number != refuse && End();
    }
    bool Ticket() {
        Bytes b;
        if (!Session(0x100)) return false;
        PutPacket(0xa0, words({rebuilding, 0, 0}));
        if (!GetPacket(0xa1, &b)) return false;
        SURE(word(b, 0) == 0);  // or the modem's settings are gone
        SURE(version >= 3 ? b.size() == 8 && word(b, 1) == 0x4943 : b.size() == 4);
        Bytes ask = words({ticket_room});
        ask.resize(64, 0x55);
        PutPacket(0xa2, ask);
        if (!GetPacket(0xa3, &b)) return false;
        SURE(b == expect.ticket);
        PutPacket(0xa5, Bytes(320, 0x11));
        if (!GetPacket(0xa6, &b)) return false;
        SURE(b == words({1}));
        PutPacket(0xa4, {});
        return End();
    }
    void Life() {
        if (!BootRom()) return;
        if (restart) {
            Unplug();
            usleep(30000);
            if (silent_restart) while (!nudges && !stop) usleep(1000);
            Plug();
        }
        if (crash) {
            Session(2);
            return;
        }
        if (!Ticket()) return;
        if (rebuilding) usleep(700000);  // longer than a hello may usually take
        int i = 0;
        for (const char* n : {"rpm", "sbl2", "dsp2", "dsp3", "dsp1", "apps"}) {
            if (!Program(n, i++)) return;
        }
        complete = true;
    }
    bool Try(const Firmware& firmware) {
        Plug();
        thread = std::thread(&Modem::Life, this);
        Timing t;
        t.port_ms = 1500; t.answer_ms = 100; t.hello_ms = 400; t.data_ms = 3000; t.erase_ms = 5000;
        const bool ok = Loader(firmware, [this] { return OpenPort(); }, [this] { nudges++; }, t).Run();
        for (int i = 0; ok && i < 100 && !complete; i++) usleep(1000);
        stop = true;
        thread.join();
        Unplug();
        if (!why.empty()) printf("     the modem objects: %s\n", why.c_str());
        return ok;
    }
};

static Bytes noise(size_t n, unsigned seed) {
    Bytes b(n);
    for (auto& x : b) x = (seed = seed * 1103515245 + 12345) >> 16;
    return b;
}

int main(int argc, char** argv) {
    setvbuf(stdout, nullptr, _IONBF, 0);
    printf("MODEM TEST starts\n");
    CHECK(Modem::Crc({'1', '2', '3', '4', '5', '6', '7', '8', '9'}) == 0x906e);  // CRC-16/X-25's check value

    Firmware fw;
    unsigned seed = 1;
    for (const char* n : {"rpm", "sbl2", "dsp2", "dsp3", "dsp1", "apps"}) {
        fw.images[n] = noise(100001 * seed, seed);
        seed++;
    }
    Bytes& sbl1 = fw.images["sbl1"];
    sbl1 = words({0x844bdcd1, 0x73d71034, 21, ~0u, ~0u, 80, 0x2a000050, 20256, 20000, 0x2a004e70, 256});
    sbl1.resize(80, 0xff);
    const Bytes code = noise(20256, 99);
    sbl1.insert(sbl1.end(), code.begin(), code.end());
    fw.ticket = noise(2900, 7);

    const char* directory = argc > 1 ? argv[1] : nullptr;
    if (directory) {  // real ones, signed or not
        Firmware real;
        printf("     %s\n", real.Load(directory).c_str());
        for (auto& i : real.images) if (!i.second.empty()) fw.images[i.first] = i.second;
    }
    CHECK(directory || fw.Check().empty());
    {
        Firmware f = fw;
        const size_t end = 80 + word(f.images["sbl1"], 8);
        memset(&f.images["sbl1"][end], 0, word(f.images["sbl1"], 10));
        CHECK(f.Check().find("no signature") != std::string::npos);
        f = fw;
        f.images["sbl1"].resize(end);
        CHECK(f.Check() == "sbl1.mbn is cut short");
        f = fw;
        f.images["sbl1"][24] ^= 1;
        CHECK(f.Check() == "sbl1.mbn belongs to another modem");
        f = fw;
        f.images["sbl1"] = f.images["rpm"];
        CHECK(!f.Check().empty());
        f = fw;
        f.ticket.clear();
        CHECK(directory || f.Check() == "no ticket");  // without a signature it does not get that far
        CHECK(f.Load("/nowhere") == "/nowhere/sbl1.mbn is missing");
    }

    const std::vector<std::string> all = {"sbl1", "rpm", "sbl2", "dsp2", "dsp3", "dsp1", "apps"};
#define MODEM(name) printf("--- %s\n", #name); Modem name; name.expect = fw
    { MODEM(usual); CHECK(usual.Try(fw) && usual.complete && usual.why.empty() && usual.took == all); }
    if (directory) goto end;
    { MODEM(same_device); same_device.restart = false; CHECK(same_device.Try(fw) && same_device.complete && same_device.why.empty()); }
    { MODEM(old_version); old_version.version = 2; CHECK(old_version.Try(fw) && old_version.complete && old_version.why.empty()); }
    { MODEM(rebuilding); rebuilding.rebuilding = true; CHECK(rebuilding.Try(fw) && rebuilding.complete && rebuilding.why.empty()); }
    { MODEM(deaf); deaf.deaf = true; CHECK(!deaf.Try(fw) && deaf.took.empty() && deaf.why.empty()); }
    { MODEM(nak); nak.nak_at = 3; CHECK(!nak.Try(fw) && nak.took.empty() && nak.why.empty()); }
    { MODEM(refuses); refuses.refuse = 2; CHECK(!refuses.Try(fw) && refuses.took.size() == 4 && refuses.why.empty()); }
    { MODEM(small_ticket); small_ticket.ticket_room = 2000; CHECK(!small_ticket.Try(fw) && small_ticket.took.size() == 1 && small_ticket.why.empty()); }
    { MODEM(crashed); crashed.crash = true; CHECK(!crashed.Try(fw) && crashed.why.empty()); }
    { MODEM(gone); CHECK(!Loader(fw, [] { return -1; }, [] {}, {200, 100, 100, 100, 100}).Run()); }
    {   // The link does not show the restart: the old port stays, but says nothing
        MODEM(unnoticed);
        std::atomic<int> nudged{0};
        unnoticed.restart = false;
        unnoticed.Plug();
        std::thread life([&] {
            if (!unnoticed.BootRom()) return;
            while (!nudged && !unnoticed.stop) usleep(1000);
            unnoticed.Unplug();
            unnoticed.Plug();
            if (!unnoticed.Ticket()) return;
            for (const char* n : {"rpm", "sbl2", "dsp2", "dsp3", "dsp1", "apps"}) if (!unnoticed.Program(n, 0)) return;
            unnoticed.complete = true;
        });
        const bool ok = Loader(fw, [&] { return unnoticed.OpenPort(); }, [&] { nudged++; }, {1500, 100, 400, 3000, 5000}).Run();
        for (int i = 0; ok && i < 100 && !unnoticed.complete; i++) usleep(1000);
        unnoticed.stop = true;
        life.join();
        unnoticed.Unplug();
        CHECK(ok && nudged == 1 && unnoticed.complete && unnoticed.why.empty());
    }
end:
    printf("MODEM TEST %s\n", bad ? "FAILED" : "PASSED");
    return bad != 0;
}
