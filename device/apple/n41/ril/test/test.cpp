// The radio library against a made-up modem, on this computer.
#include "../ril.cpp"

#include <sys/socket.h>

#include <cassert>
#include <vector>

namespace {

Bytes le32(uint32_t v) { return {uint8_t(v), uint8_t(v >> 8), uint8_t(v >> 16), uint8_t(v >> 24)}; }

qmi::Tlvs answer(int service, int message, int tlv) {
    qmi::Tlvs t = {{0x02, {0, 0, 0, 0}}};
    if (service == 0 && message == 0x22) t[0x01] = {2, 7};
    if (service == 11 && message == 0x2f) {
        // indexes, one slot: present, then one USIM application that is ready, with a 2-byte AID
        t[0x10] = {0, 0, 0xff, 0xff, 0, 0, 0xff, 0xff, 1, 1, 0, 3, 10, 0, 1, 2, 7, 2, 0, 0, 0, 2, 0xa0, 0x87, 0, 3, 3, 10, 0, 3, 10};
    }
    if (service == 11 && message == 0x20) t[0x10] = {0x90, 0}, t[0x11] = {9, 0, 8, 0x79, 0x42, 0x50, 0x21, 0x43, 0x65, 0x87, 0x09};
    if (service == 3 && message == 0x24) t[0x01] = {1, 0, 1, 2, 1, 5}, t[0x12] = {0xd4, 0x02, 5, 0, 5, 'C', 'l', 'a', 'r', 'o'};
    if (service == 3 && message == 0x20 && tlv == 0x10) t[0x01] = {uint8_t(-83), 5};
    if (service == 1 && message == 0x20) t[0x01] = le32(0x01020304);
    if (service == 11 && message == 0x24) t[0x11] = {129, 0, 0x42, 0x6f, 2, 43, 0, 3, 0};  // three records of 43
    static int asked;
    if (service == 1 && message == 0x2d && ++asked < 3) return {{0x02, {1, 0, 15, 0}}};  // not connected yet
    if (service == 1 && message == 0x2d) {
        t[0x1e] = le32(0x0a010203), t[0x20] = le32(0x0a010201), t[0x21] = le32(0xfffffffc);
        t[0x15] = le32(0x08080808), t[0x16] = le32(0x08080404), t[0x29] = le32(1430);
    }
    return t;
}

void fake(int fd) {
    uint8_t in[4096];
    ssize_t n;
    while ((n = read(fd, in, sizeof in)) > 0) {
        const int service = in[4];
        const size_t ts = service ? 2 : 1;
        const int message = in[7 + ts] | in[8 + ts] << 8;
        const int tlv = n > ssize_t(11 + ts) ? in[11 + ts] : 0;  // the request's first
        Bytes body;
        for (const auto& t : answer(service, message, tlv)) {
            body.push_back(t.first);
            qmi::put16(body, t.second.size());
            body.insert(body.end(), t.second.begin(), t.second.end());
        }
        Bytes out = {1};
        qmi::put16(out, 5 + 1 + ts + 4 + body.size());
        out.insert(out.end(), {0x80, uint8_t(service), in[5], uint8_t(service ? 2 : 1), in[7]});
        if (service) out.push_back(0);
        qmi::put16(out, message);
        qmi::put16(out, body.size());
        out.insert(out.end(), body.begin(), body.end());
        write(fd, out.data(), out.size());
    }
}

std::vector<std::string> strings;
std::string last;
size_t last_size;
RIL_Errno last_error;
int request_now;

void complete(RIL_Token, RIL_Errno e, void* data, size_t size) {
    last_error = e, last_size = size, strings.clear(), last.clear();
    if (!data) return;
    auto s = [](const char* p) { return std::string(p ? p : ""); };
    if (request_now == RIL_REQUEST_GET_IMSI) last = static_cast<char*>(data);
    else if (request_now == RIL_REQUEST_OPERATOR || request_now == RIL_REQUEST_VOICE_REGISTRATION_STATE ||
             request_now == RIL_REQUEST_DATA_REGISTRATION_STATE) {
        for (size_t i = 0; i < size / sizeof(char*); i++) strings.push_back(s(static_cast<char**>(data)[i]));
    } else if (request_now == RIL_REQUEST_SETUP_DATA_CALL) {
        auto* r = static_cast<RIL_Data_Call_Response_v11*>(data);
        strings = {std::to_string(r->status), r->ifname, r->addresses, r->gateways, r->dnses, std::to_string(r->mtu)};
    } else if (request_now == RIL_REQUEST_GET_SIM_STATUS) {
        auto* c = static_cast<RIL_CardStatus_v6*>(data);
        strings = {std::to_string(c->card_state), std::to_string(c->num_applications), std::to_string(c->applications[0].app_type),
                   std::to_string(c->applications[0].app_state), c->applications[0].aid_ptr};
    } else if (request_now == RIL_REQUEST_SIM_IO) {
        last = static_cast<RIL_SIM_IO_Response*>(data)->simResponse;
    } else if (request_now == RIL_REQUEST_SIGNAL_STRENGTH) {
        last = std::to_string(static_cast<RIL_SignalStrength_v10*>(data)->GW_SignalStrength.signalStrength);
    }
}
void unsolicited(int, const void*, size_t) {}
const RIL_Env fake_env = {complete, unsolicited, nullptr, nullptr};

void ask(int request, void* data = nullptr, size_t size = 0) {
    request_now = request;
    on_request(request, data, size, nullptr);
}

}  // namespace

int main() {
    int fd[2];
    assert(!socketpair(AF_UNIX, SOCK_DGRAM, 0, fd));
    std::thread(fake, fd[1]).detach();
    env = &fake_env;
    modem.Attach(fd[0]);
    using V = std::vector<std::string>;

    ask(RIL_REQUEST_GET_SIM_STATUS);
    assert((strings == V{"1", "1", "2", "5", "A087"}));
    ask(RIL_REQUEST_GET_IMSI);
    assert(last == "724051234567890");
    char path[] = "3F007FFF";
    RIL_SIM_IO_v6 io = {0xc0, 0x6f42, path, 0, 0, 15, nullptr, nullptr, nullptr};
    ask(RIL_REQUEST_SIM_IO, &io, sizeof io);
    assert(last == "000000816F42040000000001020" "12B");
    ask(RIL_REQUEST_DATA_REGISTRATION_STATE);
    assert(strings.size() == 6 && strings[0] == "1" && strings[3] == "3" && strings[5] == "1");
    ask(RIL_REQUEST_VOICE_REGISTRATION_STATE);
    assert(strings.size() == 15);
    ask(RIL_REQUEST_OPERATOR);
    assert((strings == V{"Claro", "Claro", "72405"}));
    ask(RIL_REQUEST_SIGNAL_STRENGTH);
    assert(last == "15");
    char tech[] = "3", profile[] = "0", apn[] = "claro.com.br", who[] = "claro", auth[] = "3", proto[] = "IP";
    char* setup[] = {tech, profile, apn, who, who, auth, proto};
    ask(RIL_REQUEST_SETUP_DATA_CALL, setup, sizeof setup);
    assert((strings == V{"0", "wwan0", "10.1.2.3/30", "10.1.2.1", "8.8.8.8 8.8.4.4", "1430"}));
    ask(RIL_REQUEST_DATA_CALL_LIST);
    assert(last_size == sizeof(RIL_Data_Call_Response_v11));
    ask(RIL_REQUEST_DEACTIVATE_DATA_CALL);
    ask(RIL_REQUEST_DATA_CALL_LIST);
    assert(last_size == 0);
    ask(RIL_REQUEST_DIAL);
    assert(last_error == RIL_E_REQUEST_NOT_SUPPORTED);
    puts("RADIO TEST PASSED");
}
