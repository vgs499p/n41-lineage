// QMI over a modem control device (cdc-wdm): one request at a time.
#pragma once
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace qmi {

enum Service : uint8_t { CTL = 0, WDS = 1, DMS = 2, NAS = 3, UIM = 11 };

using Bytes = std::vector<uint8_t>;
using Tlvs = std::map<uint8_t, Bytes>;

inline uint16_t u16(const Bytes& b, size_t at) { return at + 2 <= b.size() ? b[at] | b[at + 1] << 8 : 0; }
inline uint8_t u8(const Bytes& b, size_t at) { return at < b.size() ? b[at] : 0; }
inline void put16(Bytes& b, uint16_t v) { b.push_back(v & 0xff); b.push_back(v >> 8); }

struct Reply {
    bool ok = false;  // answered, with result success
    int error = -1;   // QMI error code, -1 if there was no answer
    Tlvs tlvs;
    Bytes at(uint8_t type) const { auto i = tlvs.find(type); return i == tlvs.end() ? Bytes() : i->second; }
};

class Device {
  public:
    // Takes the descriptor; forgets the clients of before.
    void Attach(int fd);
    void Close();
    bool IsOpen();
    Reply Ask(Service service, uint16_t message, const Tlvs& tlvs = {}, int timeout_ms = 5000);

  private:
    Reply Send(uint8_t service, uint8_t client, uint16_t message, const Tlvs& tlvs, int timeout_ms);
    std::mutex lock_;
    int fd_ = -1;
    uint16_t transaction_ = 0;
    std::map<uint8_t, uint8_t> clients_;
};

}  // namespace qmi
