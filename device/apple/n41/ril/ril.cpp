// The radio library rild loads: mobile data over the iPhone 5's modem, by QMI. No calls, no SMS.
#define RIL_SHLIB  // the header then has the callbacks a loaded library is given
#include <telephony/ril.h>

#include <dirent.h>
#include <fcntl.h>
#include <limits.h>
#include <unistd.h>

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#ifdef __linux__
#include <arpa/inet.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#endif

#include "qmi.h"

using qmi::Bytes;
using qmi::Reply;
using qmi::u8;

namespace {

const RIL_Env* env;
qmi::Device modem;
std::string interface = "wwan0";
std::mutex state_lock;
RIL_RadioState radio = RADIO_STATE_UNAVAILABLE;
std::recursive_mutex data_lock;  // for the data connection: requests and watch() both change it
uint32_t session;                // 0 when there is none
int preferred_network = 0;

void unsol(int code, const void* data = nullptr, size_t size = 0) { env->OnUnsolicitedResponse(code, data, size); }

void set_radio(RIL_RadioState s) {
    {
        std::lock_guard<std::mutex> guard(state_lock);
        if (radio == s) return;
        radio = s;
    }
    unsol(RIL_UNSOL_RESPONSE_RADIO_STATE_CHANGED);
}

std::string hex(const Bytes& b) {
    static const char* digits = "0123456789ABCDEF";
    std::string s;
    for (uint8_t c : b) s += digits[c >> 4], s += digits[c & 15];
    return s;
}

std::string text(const Bytes& b) { return std::string(b.begin(), b.end()); }
Bytes bytes(const std::string& s) { return Bytes(s.begin(), s.end()); }

// --- The card ---

struct Card {
    bool present = false;
    int app_type = 0, app_state = 0;  // as QMI numbers them
    Bytes aid;
};

Card card() {
    Card c;
    const Bytes s = modem.Ask(qmi::UIM, 0x002f).at(0x10);
    if (s.size() < 15 || s[9] != 1) return c;
    c.present = true;
    size_t at = 15;
    for (int i = 0; i < s[14] && at + 7 <= s.size(); i++) {
        const size_t aid = s[at + 6];
        const int type = s[at];
        if (type == 1 || type == 2) {  // SIM, USIM
            c.app_type = type;
            c.app_state = s[at + 1];
            if (at + 7 + aid <= s.size()) c.aid.assign(s.begin() + at + 7, s.begin() + at + 7 + aid);
            break;
        }
        at += 7 + aid + 7;
    }
    return c;
}

// A file of the card: its DF path as Android writes it ("3F007FFF") and its number.
qmi::Tlvs file_request(const std::string& path, int file) {
    const bool app = path.size() >= 8;
    Bytes where;
    qmi::put16(where, file);
    where.push_back(path.size() / 2);
    for (size_t i = 0; i + 4 <= path.size(); i += 4) qmi::put16(where, std::stoul(path.substr(i, 4), nullptr, 16));
    return {{0x01, {static_cast<uint8_t>(app ? 0 : 6), 0}}, {0x02, where}};
}

Bytes read_binary(const std::string& path, int file, int offset, int length, bool* ok) {
    qmi::Tlvs q = file_request(path, file);
    Bytes range;
    qmi::put16(range, offset);
    qmi::put16(range, length);
    q[0x03] = range;
    const Reply r = modem.Ask(qmi::UIM, 0x0020, q);
    const Bytes content = r.at(0x11);
    *ok = r.ok && content.size() >= 2;
    return *ok ? Bytes(content.begin() + 2, content.end()) : Bytes();
}

std::string imsi() {
    bool ok;
    const Bytes b = read_binary("3F007FFF", 0x6f07, 0, 9, &ok);
    if (!ok || b.size() < 2) return "";
    std::string s(1, '0' + (b[1] >> 4));
    for (size_t i = 2; i < b.size() && i <= b[0]; i++) {
        if ((b[i] & 15) <= 9) s += '0' + (b[i] & 15);
        if ((b[i] >> 4) <= 9) s += '0' + (b[i] >> 4);
    }
    return s;
}

void sim_io(const RIL_SIM_IO_v6* io, RIL_Token t) {
    const std::string path = io->path ? io->path : "";
    bool ok = false;
    Bytes data;
    if (io->command == 0xc0) {  // get response: the file's description
        const Reply r = modem.Ask(qmi::UIM, 0x0024, file_request(path, io->fileid));
        const Bytes a = r.at(0x11);
        if (r.ok && a.size() >= 9) {
            // Android wants it as 2G cards say it (3GPP 51.011, 9.2.1): sizes big-endian, an EF is 4
            const int size = qmi::u16(a, 0), id = qmi::u16(a, 2), type = u8(a, 4), record = qmi::u16(a, 5);
            const int structure = type == 2 ? 1 : type == 1 ? 3 : 0;  // linear, cyclic, transparent
            for (int v : {0, 0, size >> 8, size, id >> 8, id, type > 2 ? 2 : 4, 0, 0, 0, 0, 1, 2, structure, record})
                data.push_back(v & 0xff);
            ok = true;
        }
    } else if (io->command == 0xb0) {  // read binary
        data = read_binary(path, io->fileid, io->p1 << 8 | io->p2, io->p3, &ok);
    } else if (io->command == 0xb2) {  // read record
        qmi::Tlvs q = file_request(path, io->fileid);
        Bytes range;
        qmi::put16(range, io->p1);
        qmi::put16(range, io->p3);
        q[0x03] = range;
        const Reply r = modem.Ask(qmi::UIM, 0x0021, q);
        const Bytes content = r.at(0x11);
        if (r.ok && content.size() >= 2) data.assign(content.begin() + 2, content.end()), ok = true;
    } else {
        env->OnRequestComplete(t, RIL_E_REQUEST_NOT_SUPPORTED, nullptr, 0);
        return;
    }
    std::string answer = hex(data);
    RIL_SIM_IO_Response out = {ok ? 0x90 : 0x6a, ok ? 0x00 : 0x82, &answer[0]};
    env->OnRequestComplete(t, RIL_E_SUCCESS, &out, sizeof out);
}

void sim_status(RIL_Token t) {
    const Card c = card();
    static std::string aid;
    static char label[] = "";
    aid = hex(c.aid);
    RIL_CardStatus_v6 s = {};
    s.card_state = c.present ? RIL_CARDSTATE_PRESENT : RIL_CARDSTATE_ABSENT;
    s.universal_pin_state = RIL_PINSTATE_UNKNOWN;
    s.gsm_umts_subscription_app_index = s.cdma_subscription_app_index = s.ims_subscription_app_index = -1;
    if (c.present && c.app_type) {
        s.gsm_umts_subscription_app_index = 0;
        s.num_applications = 1;
        RIL_AppStatus& a = s.applications[0];
        a.app_type = static_cast<RIL_AppType>(c.app_type);
        a.app_state = c.app_state == 7 ? RIL_APPSTATE_READY
                      : c.app_state == 2 ? RIL_APPSTATE_PIN
                      : c.app_state == 3 ? RIL_APPSTATE_PUK
                                         : RIL_APPSTATE_DETECTED;
        a.perso_substate = c.app_state == 7 ? RIL_PERSOSUBSTATE_READY : RIL_PERSOSUBSTATE_UNKNOWN;
        a.aid_ptr = &aid[0];
        a.app_label_ptr = label;
        a.pin1 = c.app_state == 2 ? RIL_PINSTATE_ENABLED_NOT_VERIFIED : RIL_PINSTATE_DISABLED;
    }
    env->OnRequestComplete(t, RIL_E_SUCCESS, &s, sizeof s);
}

void enter_pin(const char* pin, RIL_Token t) {
    Bytes info = {1, static_cast<uint8_t>(strlen(pin))};
    info.insert(info.end(), pin, pin + strlen(pin));
    const Reply r = modem.Ask(qmi::UIM, 0x0026, {{0x01, {0, 0}}, {0x02, info}});
    int left = -1;
    env->OnRequestComplete(t, r.ok ? RIL_E_SUCCESS : RIL_E_PASSWORD_INCORRECT, &left, sizeof left);
    unsol(RIL_UNSOL_RESPONSE_SIM_STATUS_CHANGED);
}

// --- The network ---

struct Serving {
    bool known = false;
    int registration = 0;  // as 3GPP 27.007: 0 no, 1 home, 2 searching, 3 denied, 4 unknown, 5 roaming
    bool data = false;
    int tech = 0;          // RIL_RadioTechnology
    std::string name, numeric;
};

Serving serving() {
    Serving s;
    const Reply r = modem.Ask(qmi::NAS, 0x0024);
    const Bytes v = r.at(0x01);
    if (!r.ok || v.size() < 5) return s;
    s.known = true;
    const bool roaming = r.at(0x10) == Bytes{0};  // the indicator's 0 means roaming is on
    s.registration = v[0] == 1 ? (roaming ? 5 : 1) : v[0] <= 4 ? v[0] : 4;
    s.data = v[2] == 1;
    for (size_t i = 0; i < v[4] && 5 + i < v.size(); i++) {
        const int t = v[5 + i] == 8 ? RADIO_TECH_LTE : v[5 + i] == 5 ? RADIO_TECH_UMTS : v[5 + i] == 4 ? RADIO_TECH_EDGE : 0;
        if (t) s.tech = t;
    }
    const Bytes plmn = r.at(0x12);
    if (plmn.size() >= 5) {
        char numeric[8];
        snprintf(numeric, sizeof numeric, "%03u%02u", qmi::u16(plmn, 0) % 1000, qmi::u16(plmn, 2) % 100);
        s.numeric = numeric;
        s.name.assign(plmn.begin() + 5, plmn.begin() + std::min<size_t>(plmn.size(), 5 + plmn[4]));
    }
    return s;
}

// In ASU, 0 to 31; 99 is unknown.
int signal_asu() {
    // Without a mask of what to report (0x10) this modem says only "success"
    const Bytes v = modem.Ask(qmi::NAS, 0x0020, {{0x10, {0xff, 0}}}).at(0x01);
    if (v.size() < 2) return 99;
    const int dbm = static_cast<int8_t>(v[0]);
    return dbm >= 0 || dbm <= -125 ? 99 : std::max(0, std::min(31, (dbm + 113) / 2));
}

RIL_SignalStrength_v10 signal_strength(int asu) {
    RIL_SignalStrength_v10 s;
    memset(&s, 0, sizeof s);
    s.GW_SignalStrength = {asu, 99};
    s.CDMA_SignalStrength = {-1, -1};
    s.EVDO_SignalStrength = {-1, -1, -1};
    s.LTE_SignalStrength = {99, INT_MAX, INT_MAX, INT_MAX, INT_MAX, INT_MAX};
    s.TD_SCDMA_SignalStrength.rscp = INT_MAX;
    return s;
}

void registration(bool data, RIL_Token t) {
    const Serving s = serving();
    std::string strings[15];
    strings[0] = std::to_string(data && !s.data && (s.registration == 1 || s.registration == 5) ? 2 : s.registration);
    strings[3] = std::to_string(s.tech);
    if (data) strings[5] = "1";  // one data connection
    char* out[15];
    const int n = data ? 6 : 15;
    for (int i = 0; i < n; i++) out[i] = strings[i].empty() ? nullptr : &strings[i][0];
    env->OnRequestComplete(t, RIL_E_SUCCESS, out, n * sizeof(char*));
}

void operator_name(RIL_Token t) {
    Serving s = serving();
    char* out[3] = {};
    if (!s.name.empty()) out[0] = out[1] = &s.name[0];
    if (!s.numeric.empty()) out[2] = &s.numeric[0];
    env->OnRequestComplete(t, RIL_E_SUCCESS, out, sizeof out);
}

// --- Data ---

std::string dotted(uint32_t v) {
    char s[16];
    snprintf(s, sizeof s, "%u.%u.%u.%u", v >> 24, v >> 16 & 255, v >> 8 & 255, v & 255);
    return s;
}

uint32_t address(const Bytes& b) { return b.size() == 4 ? static_cast<uint32_t>(qmi::u16(b, 2)) << 16 | qmi::u16(b, 0) : 0; }

// Android takes addresses and DNS from the answer, but the radio library sets the interface up.
bool configure(uint32_t ip, uint32_t mask, int mtu, bool up) {
#ifdef __linux__
    const int s = socket(AF_INET, SOCK_DGRAM | SOCK_CLOEXEC, 0);
    if (s < 0) return false;
    ifreq r = {};
    strncpy(r.ifr_name, interface.c_str(), IFNAMSIZ - 1);
    auto set = [&](unsigned long what, uint32_t v) {
        sockaddr_in a = {};
        a.sin_family = AF_INET;
        a.sin_addr.s_addr = htonl(v);
        memcpy(&r.ifr_addr, &a, sizeof a);
        return !ioctl(s, what, &r);
    };
    bool ok = true;
    if (up) {
        if (mtu > 0) r.ifr_mtu = mtu, ioctl(s, SIOCSIFMTU, &r);
        ok = set(SIOCSIFADDR, ip) && set(SIOCSIFNETMASK, mask);
    } else {
        set(SIOCSIFADDR, 0);
    }
    ok = !ioctl(s, SIOCGIFFLAGS, &r) && ok;
    r.ifr_flags = up ? r.ifr_flags | IFF_UP : r.ifr_flags & ~IFF_UP;
    ok = !ioctl(s, SIOCSIFFLAGS, &r) && ok;
    close(s);
    return ok;
#else
    (void)ip, (void)mask, (void)mtu, (void)up;
    return true;
#endif
}

struct Call {
    std::string addresses, dnses, gateways;
    int mtu = 0;
} call;

RIL_Data_Call_Response_v11 describe(int status) {
    static char type[] = "IP", empty[] = "";
    RIL_Data_Call_Response_v11 r = {};
    r.status = status;
    r.suggestedRetryTime = -1;
    r.cid = 1;
    r.active = status ? 0 : 2;
    r.type = type;
    r.ifname = &interface[0];
    r.addresses = &call.addresses[0];
    r.dnses = &call.dnses[0];
    r.gateways = &call.gateways[0];
    r.pcscf = empty;
    r.mtu = call.mtu;
    return r;
}

void stop_data() {
    std::lock_guard<std::recursive_mutex> guard(data_lock);
    if (!session) return;
    Bytes handle;
    qmi::put16(handle, session & 0xffff);
    qmi::put16(handle, session >> 16);
    modem.Ask(qmi::WDS, 0x0021, {{0x01, handle}}, 30000);
    configure(0, 0, 0, false);
    session = 0;
    call = Call();
}

// strings: technology, profile, APN, user, password, authentication, protocol
void setup_data(char** strings, int count, RIL_Token t) {
    std::lock_guard<std::recursive_mutex> guard(data_lock);
    auto at = [&](int i) { return std::string(i < count && strings[i] ? strings[i] : ""); };
    stop_data();
    modem.Ask(qmi::WDS, 0x004d, {{0x01, {4}}});  // IPv4 for this client
    qmi::Tlvs q = {{0x14, bytes(at(2))}, {0x19, {4}}};
    if (!at(3).empty()) {
        const int auth = at(5).empty() ? 3 : std::stoi(at(5));
        q[0x16] = {static_cast<uint8_t>(auth)};
        q[0x17] = bytes(at(3));
        q[0x18] = bytes(at(4));
    }
    const Reply r = modem.Ask(qmi::WDS, 0x0020, q, 60000);
    const Bytes handle = r.at(0x01);
    bool up = false;
    if (r.ok && handle.size() == 4) {
        session = address(handle);
        // The modem answers at once and connects after: until then it knows no call (error 15)
        Reply s;
        for (int i = 0; i < 100; i++) {
            s = modem.Ask(qmi::WDS, 0x002d, {{0x10, {0xff, 0xff, 0, 0}}});
            if (s.ok || s.error != 15) break;
            std::this_thread::sleep_for(std::chrono::milliseconds(300));
        }
        const uint32_t ip = address(s.at(0x1e)), mask = address(s.at(0x21)), gateway = address(s.at(0x20));
        const Bytes mtu = s.at(0x29);
        call.mtu = mtu.size() == 4 ? address(mtu) : 0;
        if (ip && configure(ip, mask ? mask : 0xffffffff, call.mtu, true)) {
            int bits = 0;
            for (uint32_t m = mask ? mask : 0xffffffff; m & 0x80000000; m <<= 1) bits++;
            call.addresses = dotted(ip) + "/" + std::to_string(bits);
            call.gateways = gateway ? dotted(gateway) : "";
            for (uint8_t type : {0x15, 0x16}) {
                if (const uint32_t dns = address(s.at(type))) call.dnses += (call.dnses.empty() ? "" : " ") + dotted(dns);
            }
            up = true;
        } else {
            fprintf(stderr, "n41-ril: no address for the session (QMI %d)\n", s.error);
            stop_data();
        }
    }
    RIL_Data_Call_Response_v11 out = describe(up ? 0 : PDP_FAIL_ERROR_UNSPECIFIED);
    env->OnRequestComplete(t, RIL_E_SUCCESS, &out, sizeof out);
}

// The network can end the connection too.
void check_data() {
    {
        std::unique_lock<std::recursive_mutex> guard(data_lock, std::try_to_lock);
        if (!guard || !session || modem.Ask(qmi::WDS, 0x002d).error != 15) return;
        fprintf(stderr, "n41-ril: the data session ended\n");
        stop_data();
    }
    unsol(RIL_UNSOL_DATA_CALL_LIST_CHANGED);
}

// --- Requests ---

void done(RIL_Token t, void* data = nullptr, size_t size = 0) { env->OnRequestComplete(t, RIL_E_SUCCESS, data, size); }
void fail(RIL_Token t, RIL_Errno e) { env->OnRequestComplete(t, e, nullptr, 0); }
void number(RIL_Token t, int v) { done(t, &v, sizeof v); }
void string(RIL_Token t, std::string s) { done(t, &s[0], sizeof(char*)); }

std::string imei() { return text(modem.Ask(qmi::DMS, 0x0025).at(0x11)); }

void on_request(int request, void* data, size_t size, RIL_Token t) {
    if (!modem.IsOpen()) return fail(t, RIL_E_RADIO_NOT_AVAILABLE);
    switch (request) {
        case RIL_REQUEST_RADIO_POWER: {
            const bool on = size >= sizeof(int) && *static_cast<int*>(data);
            if (!on) stop_data();
            const Reply r = modem.Ask(qmi::DMS, 0x002e, {{0x01, {static_cast<uint8_t>(on ? 0 : 1)}}});
            if (!r.ok) return fail(t, RIL_E_GENERIC_FAILURE);
            done(t);
            set_radio(on ? RADIO_STATE_ON : RADIO_STATE_OFF);
            return;
        }
        case RIL_REQUEST_GET_SIM_STATUS: return sim_status(t);
        case RIL_REQUEST_ENTER_SIM_PIN: return enter_pin(static_cast<char**>(data)[0], t);
        case RIL_REQUEST_SIM_IO: return sim_io(static_cast<RIL_SIM_IO_v6*>(data), t);
        case RIL_REQUEST_GET_IMSI: return string(t, imsi());
        case RIL_REQUEST_GET_IMEI: return string(t, imei());
        case RIL_REQUEST_GET_IMEISV: return string(t, "00");
        case RIL_REQUEST_DEVICE_IDENTITY: {
            std::string id = imei(), sv = "00";
            char* out[4] = {&id[0], &sv[0], nullptr, nullptr};
            return done(t, out, sizeof out);
        }
        case RIL_REQUEST_BASEBAND_VERSION: return string(t, text(modem.Ask(qmi::DMS, 0x0023).at(0x01)));
        case RIL_REQUEST_VOICE_REGISTRATION_STATE: return registration(false, t);
        case RIL_REQUEST_DATA_REGISTRATION_STATE: return registration(true, t);
        case RIL_REQUEST_OPERATOR: return operator_name(t);
        case RIL_REQUEST_SIGNAL_STRENGTH: {
            RIL_SignalStrength_v10 s = signal_strength(signal_asu());
            return done(t, &s, sizeof s);
        }
        case RIL_REQUEST_SETUP_DATA_CALL: return setup_data(static_cast<char**>(data), size / sizeof(char*), t);
        case RIL_REQUEST_DEACTIVATE_DATA_CALL: stop_data(); return done(t);
        case RIL_REQUEST_DATA_CALL_LIST: {
            std::lock_guard<std::recursive_mutex> guard(data_lock);
            RIL_Data_Call_Response_v11 out = describe(0);
            return done(t, &out, session ? sizeof out : 0);
        }
        case RIL_REQUEST_GET_CURRENT_CALLS: return done(t);  // none, ever
        case RIL_REQUEST_QUERY_FACILITY_LOCK: return number(t, 0);
        case RIL_REQUEST_QUERY_NETWORK_SELECTION_MODE: return number(t, 0);  // automatic
        case RIL_REQUEST_VOICE_RADIO_TECH: return number(t, RADIO_TECH_UMTS);
        case RIL_REQUEST_GET_PREFERRED_NETWORK_TYPE: return number(t, preferred_network);
        case RIL_REQUEST_SET_PREFERRED_NETWORK_TYPE: preferred_network = *static_cast<int*>(data); return done(t);
        case RIL_REQUEST_SET_NETWORK_SELECTION_AUTOMATIC:
        case RIL_REQUEST_SCREEN_STATE:
        case RIL_REQUEST_ALLOW_DATA:
        case RIL_REQUEST_SEND_DEVICE_STATE:
        case RIL_REQUEST_SET_UNSOLICITED_RESPONSE_FILTER:
        case RIL_REQUEST_REPORT_STK_SERVICE_IS_RUNNING:
        case RIL_REQUEST_SET_INITIAL_ATTACH_APN:
        case RIL_REQUEST_SET_DATA_PROFILE: return done(t);
        default: return fail(t, RIL_E_REQUEST_NOT_SUPPORTED);
    }
}

// --- The modem comes and goes ---

// The first control device, and the network interface that shares its USB interface.
int open_modem() {
    const int fd = open("/dev/cdc-wdm0", O_RDWR | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) return -1;
    if (DIR* d = opendir("/sys/class/usbmisc/cdc-wdm0/device/net")) {
        while (dirent* e = readdir(d))
            if (e->d_name[0] != '.') interface = e->d_name;
        closedir(d);
    }
    return fd;
}

// What Android is not asked about it has to be told: looks every few seconds.
void watch() {
    std::string before;
    while (true) {
        if (!modem.IsOpen()) {
            const int fd = open_modem();
            if (fd >= 0) modem.Attach(fd), set_radio(RADIO_STATE_OFF);
        } else if (!modem.Ask(qmi::DMS, 0x002d).ok && access("/dev/cdc-wdm0", F_OK)) {
            modem.Close();
            {
                std::lock_guard<std::recursive_mutex> guard(data_lock);
                session = 0;
                call = Call();
            }
            set_radio(RADIO_STATE_UNAVAILABLE);
        } else {
            const Card c = card();
            const Serving s = serving();
            const int asu = signal_asu();
            const std::string now = std::to_string(c.present) + std::to_string(c.app_state) + '/' +
                                    std::to_string(s.registration) + std::to_string(s.data) + std::to_string(s.tech) + s.numeric;
            if (now != before) {
                before = now;
                unsol(RIL_UNSOL_RESPONSE_SIM_STATUS_CHANGED);
                unsol(RIL_UNSOL_RESPONSE_VOICE_NETWORK_STATE_CHANGED);
            }
            check_data();
            RIL_SignalStrength_v10 v = signal_strength(asu);
            unsol(RIL_UNSOL_SIGNAL_STRENGTH, &v, sizeof v);
        }
        std::this_thread::sleep_for(std::chrono::seconds(5));
    }
}

RIL_RadioState on_state_request() {
    std::lock_guard<std::mutex> guard(state_lock);
    return radio;
}
int supports(int) { return 1; }
void on_cancel(RIL_Token) {}
const char* version() { return "n41-qmi 1.0"; }

const RIL_RadioFunctions functions = {RIL_VERSION, on_request, on_state_request, supports, on_cancel, version};

}  // namespace

extern "C" const RIL_RadioFunctions* RIL_Init(const struct RIL_Env* e, int, char**) {
    env = e;
    std::thread(watch).detach();
    return &functions;
}
