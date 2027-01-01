// SPDX-License-Identifier: Apache-2.0

#include <aidl/android/hardware/vibrator/BnVibrator.h>
#include <android-base/logging.h>
#include <android-base/unique_fd.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using namespace aidl::android::hardware::vibrator;
using android::base::unique_fd;
using ndk::ScopedAStatus;

namespace {

constexpr char kInputDir[] = "/dev/input";
constexpr char kInputName[] = "pwm-vibrator";
// Use half duty during bring-up. The n41 kernel also caps the hardware duty.
constexpr uint16_t kRumbleMagnitude = 0x8000;

unique_fd openMotor() {
    std::unique_ptr<DIR, decltype(&closedir)> dir(opendir(kInputDir), closedir);
    if (!dir) return {};

    while (const dirent* entry = readdir(dir.get())) {
        if (strncmp(entry->d_name, "event", 5) != 0) continue;
        std::string path = std::string(kInputDir) + "/" + entry->d_name;
        unique_fd fd(TEMP_FAILURE_RETRY(open(path.c_str(), O_RDWR | O_CLOEXEC)));
        if (!fd.ok()) continue;
        char name[64] = {};
        if (ioctl(fd.get(), EVIOCGNAME(sizeof(name) - 1), name) >= 0 &&
            strcmp(name, kInputName) == 0) {
            return fd;
        }
    }
    return {};
}

ScopedAStatus unsupported() {
    return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

class Vibrator final : public BnVibrator {
  public:
    ScopedAStatus getCapabilities(int32_t* caps) override {
        *caps = 0;
        return ScopedAStatus::ok();
    }

    ScopedAStatus on(int32_t timeoutMs, const std::shared_ptr<IVibratorCallback>& callback) override {
        if (callback) return unsupported();
        if (timeoutMs <= 0 || timeoutMs > std::numeric_limits<uint16_t>::max()) {
            return ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        }

        std::lock_guard<std::mutex> lock(lock_);
        if (!fd_.ok()) fd_ = openMotor();
        if (!fd_.ok()) return ScopedAStatus::fromServiceSpecificError(ENODEV);

        if (const int error = stopLocked(); error != 0) {
            return ScopedAStatus::fromServiceSpecificError(error);
        }

        ff_effect effect = {};
        effect.type = FF_RUMBLE;
        effect.id = -1;
        effect.replay.length = static_cast<uint16_t>(timeoutMs);
        effect.u.rumble.strong_magnitude = kRumbleMagnitude;
        if (TEMP_FAILURE_RETRY(ioctl(fd_.get(), EVIOCSFF, &effect)) < 0) {
            return ScopedAStatus::fromServiceSpecificError(errno);
        }
        effectId_ = effect.id;

        input_event event = {};
        event.type = EV_FF;
        event.code = effect.id;
        event.value = 1;
        ssize_t count = TEMP_FAILURE_RETRY(write(fd_.get(), &event, sizeof(event)));
        if (count != static_cast<ssize_t>(sizeof(event))) {
            const int error = count < 0 ? errno : EIO;
            stopLocked();
            return ScopedAStatus::fromServiceSpecificError(error);
        }
        // The kernel owns the timeout and stops the motor if this process exits.
        return ScopedAStatus::ok();
    }

    ScopedAStatus off() override {
        std::lock_guard<std::mutex> lock(lock_);
        const int error = stopLocked();
        return error ? ScopedAStatus::fromServiceSpecificError(error) : ScopedAStatus::ok();
    }

    ScopedAStatus perform(Effect, EffectStrength, const std::shared_ptr<IVibratorCallback>&,
                          int32_t*) override {
        return unsupported();
    }
    ScopedAStatus getSupportedEffects(std::vector<Effect>* effects) override {
        effects->clear();
        return ScopedAStatus::ok();
    }
    ScopedAStatus setAmplitude(float) override { return unsupported(); }
    ScopedAStatus setExternalControl(bool) override { return unsupported(); }
    ScopedAStatus getCompositionDelayMax(int32_t*) override { return unsupported(); }
    ScopedAStatus getCompositionSizeMax(int32_t*) override { return unsupported(); }
    ScopedAStatus getSupportedPrimitives(std::vector<CompositePrimitive>* primitives) override {
        primitives->clear();
        return ScopedAStatus::ok();
    }
    ScopedAStatus getPrimitiveDuration(CompositePrimitive, int32_t*) override {
        return unsupported();
    }
    ScopedAStatus compose(const std::vector<CompositeEffect>&,
                          const std::shared_ptr<IVibratorCallback>&) override {
        return unsupported();
    }
    ScopedAStatus getSupportedAlwaysOnEffects(std::vector<Effect>* effects) override {
        effects->clear();
        return ScopedAStatus::ok();
    }
    ScopedAStatus alwaysOnEnable(int32_t, Effect, EffectStrength) override { return unsupported(); }
    ScopedAStatus alwaysOnDisable(int32_t) override { return unsupported(); }

  private:
    int stopLocked() {
        if (effectId_ < 0) return 0;
        const int id = effectId_;
        effectId_ = -1;
        if (TEMP_FAILURE_RETRY(ioctl(fd_.get(), EVIOCRMFF, id)) == 0) return 0;
        const int error = errno;
        fd_.reset();
        return error;
    }

    std::mutex lock_;
    unique_fd fd_;
    int effectId_ = -1;
};

}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto vibrator = ndk::SharedRefBase::make<Vibrator>();
    const std::string instance = std::string(Vibrator::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(vibrator->asBinder().get(), instance.c_str()), STATUS_OK);
    ABinderProcess_joinThreadPool();
    return 1;
}
