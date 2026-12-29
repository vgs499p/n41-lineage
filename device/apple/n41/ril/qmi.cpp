#include "qmi.h"

#include <poll.h>
#include <unistd.h>

#include <chrono>

namespace qmi {

void Device::Attach(int fd) {
    std::lock_guard<std::mutex> guard(lock_);
    fd_ = fd;
    clients_.clear();
    Send(CTL, 0, 0x0027, {}, 3000);  // sync: the modem releases every client
}

void Device::Close() {
    std::lock_guard<std::mutex> guard(lock_);
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    clients_.clear();
}

bool Device::IsOpen() {
    std::lock_guard<std::mutex> guard(lock_);
    return fd_ >= 0;
}

Reply Device::Ask(Service service, uint16_t message, const Tlvs& tlvs, int timeout_ms) {
    std::lock_guard<std::mutex> guard(lock_);
    if (service != CTL && !clients_.count(service)) {
        Reply r = Send(CTL, 0, 0x0022, {{0x01, {service}}}, 3000);
        if (!r.ok || r.at(0x01).size() < 2) return r.ok ? Reply() : r;
        clients_[service] = r.at(0x01)[1];
    }
    return Send(service, service == CTL ? 0 : clients_[service], message, tlvs, timeout_ms);
}

Reply Device::Send(uint8_t service, uint8_t client, uint16_t message, const Tlvs& tlvs, int timeout_ms) {
    Reply reply;
    if (fd_ < 0) return reply;
    Bytes body;
    for (const auto& t : tlvs) {
        body.push_back(t.first);
        put16(body, t.second.size());
        body.insert(body.end(), t.second.begin(), t.second.end());
    }
    // QMUX header, then the service's: CTL counts transactions in one byte, the others in two
    const size_t transaction_size = service == CTL ? 1 : 2;
    transaction_ = transaction_ % 255 + 1;
    Bytes out = {0x01};
    put16(out, 5 + 1 + transaction_size + 4 + body.size());
    out.insert(out.end(), {0x00, service, client, 0x00});
    out.push_back(transaction_);
    if (transaction_size == 2) out.push_back(0);
    put16(out, message);
    put16(out, body.size());
    out.insert(out.end(), body.begin(), body.end());
    if (write(fd_, out.data(), out.size()) != static_cast<ssize_t>(out.size())) return reply;

    const auto until = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeout_ms);
    const size_t header = 7 + transaction_size;
    while (true) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(until - std::chrono::steady_clock::now()).count();
        if (left <= 0) return reply;
        pollfd p = {fd_, POLLIN, 0};
        if (poll(&p, 1, left) != 1) return reply;
        Bytes in(4096);
        const ssize_t n = read(fd_, in.data(), in.size());
        if (n <= 0) return reply;
        in.resize(n);
        // Indications and answers to what was given up on are passed over
        if (in.size() < header + 4 || in[4] != service || in[7] != transaction_ || u16(in, header) != message) continue;
        if (service == CTL ? !(in[6] & 0x01) : !(in[6] & 0x02)) continue;
        const size_t end = std::min<size_t>(in.size(), header + 4 + u16(in, header + 2));
        for (size_t i = header + 4; i + 3 <= end;) {
            const size_t len = u16(in, i + 1);
            if (i + 3 + len > end) break;
            reply.tlvs[in[i]] = Bytes(in.begin() + i + 3, in.begin() + i + 3 + len);
            i += 3 + len;
        }
        const Bytes result = reply.at(0x02);
        reply.ok = result.size() >= 4 && u16(result, 0) == 0;
        if (result.size() >= 4) reply.error = u16(result, 2);
        return reply;
    }
}

}  // namespace qmi
