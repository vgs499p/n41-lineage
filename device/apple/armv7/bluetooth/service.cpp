// Copyright 2026 the n41-lineage authors
// SPDX-License-Identifier: Apache-2.0
#define LOG_TAG "bluetooth-armv7"

#include <unistd.h>

#include <mutex>

#include <android/hardware/bluetooth/1.1/IBluetoothHci.h>
#include <hidl/HidlTransportSupport.h>
#include <log/log.h>

#include "hci_socket.h"

using ::android::sp;
using ::android::wp;
using ::android::hardware::hidl_death_recipient;
using ::android::hardware::hidl_vec;
using ::android::hardware::Return;
using ::android::hardware::Void;
using ::android::hardware::bluetooth::V1_0::Status;
using ::android::hardware::bluetooth::V1_1::IBluetoothHci;
using Callbacks10 = ::android::hardware::bluetooth::V1_0::IBluetoothHciCallbacks;
using Callbacks11 = ::android::hardware::bluetooth::V1_1::IBluetoothHciCallbacks;

namespace {

class BluetoothHci : public IBluetoothHci {
  public:
    BluetoothHci() : recipient_(new Recipient(this)) {}

    Return<void> initialize(const sp<Callbacks10>& cb) override { return Start(cb, nullptr); }
    Return<void> initialize_1_1(const sp<Callbacks11>& cb) override { return Start(cb, cb); }
    Return<void> sendHciCommand(const hidl_vec<uint8_t>& p) override { return Send(HciSocket::COMMAND, p); }
    Return<void> sendAclData(const hidl_vec<uint8_t>& p) override { return Send(HciSocket::ACL, p); }
    Return<void> sendScoData(const hidl_vec<uint8_t>& p) override { return Send(HciSocket::SCO, p); }
    Return<void> sendIsoData(const hidl_vec<uint8_t>& p) override { return Send(HciSocket::ISO, p); }
    Return<void> close() override {
        std::lock_guard<std::mutex> guard(lock_);
        Stop();
        return Void();
    }

  private:
    struct Recipient : hidl_death_recipient {
        explicit Recipient(BluetoothHci* hal) : hal(hal) {}
        void serviceDied(uint64_t user, const wp<::android::hidl::base::V1_0::IBase>&) override {
            std::lock_guard<std::mutex> guard(hal->lock_);
            // A new Bluetooth process may have started before word of the old one's end came
            if (user != hal->user_) return;
            ALOGE("the Bluetooth process died");
            hal->Stop();
        }
        BluetoothHci* hal;  // lives as long as this program
    };

    Return<void> Start(const sp<Callbacks10>& cb, const sp<Callbacks11>& cb11) {
        if (cb == nullptr) return Void();
        std::lock_guard<std::mutex> guard(lock_);
        Stop();
        int err = hci_.Open(
                [cb, cb11](uint8_t type, uint8_t* data, size_t size) {
                    hidl_vec<uint8_t> packet;
                    packet.setToExternal(data, size);
                    bool ok = true;
                    switch (type) {
                        case HciSocket::EVENT: ok = cb->hciEventReceived(packet).isOk(); break;
                        case HciSocket::ACL: ok = cb->aclDataReceived(packet).isOk(); break;
                        case HciSocket::SCO: ok = cb->scoDataReceived(packet).isOk(); break;
                        case HciSocket::ISO:
                            if (cb11 != nullptr) ok = cb11->isoDataReceived(packet).isOk();
                            break;
                    }
                    if (!ok) ALOGE("packet of type %d not delivered", type);
                },
                // init starts this program again, and Android then restarts Bluetooth
                [] { _exit(1); });
        if (!err) {
            user_++;
            cb_ = cb;
            if (!cb->linkToDeath(recipient_, user_).isOk()) ALOGE("linkToDeath failed");
        }
        auto told = cb->initializationComplete(err ? Status::INITIALIZATION_ERROR : Status::SUCCESS);
        if (!told.isOk()) ALOGE("initializationComplete: %s", told.description().c_str());
        return Void();
    }

    void Stop() {
        if (cb_ != nullptr && !cb_->unlinkToDeath(recipient_).isOk()) ALOGW("unlinkToDeath failed");
        cb_ = nullptr;
        hci_.Close();
    }

    Return<void> Send(uint8_t type, const hidl_vec<uint8_t>& packet) {
        std::lock_guard<std::mutex> guard(lock_);
        if (cb_ != nullptr) hci_.Send(type, packet.data(), packet.size());
        return Void();
    }

    std::mutex lock_;
    HciSocket hci_;
    sp<Callbacks10> cb_;
    uint64_t user_ = 0;
    sp<Recipient> recipient_;
};

}  // namespace

int main() {
    ::android::hardware::configureRpcThreadpool(1, true);
    sp<IBluetoothHci> hal = new BluetoothHci();
    if (hal->registerAsService() != ::android::OK) {
        ALOGE("could not register");
        return 1;
    }
    ::android::hardware::joinRpcThreadpool();
    return 1;
}
