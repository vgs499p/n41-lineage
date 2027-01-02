/*
 * Copyright 2026 the n41-lineage authors
 * SPDX-License-Identifier: Apache-2.0
 *
 * The only light Android drives: the screen's backlight, through
 * Linux's backlight class. Android sends the brightness as a grey, and black when the
 * screen goes off; the driver is then powered down, or the panel would keep glowing.
 */
#include <algorithm>
#include <string>
#include <vector>

#include <aidl/android/hardware/light/BnLights.h>
#include <android-base/file.h>
#include <dirent.h>

#include <memory>
#include <string>

#include <android-base/logging.h>
#include <android-base/parseint.h>
#include <android-base/strings.h>
#include <android/binder_manager.h>
#include <android/binder_process.h>

using aidl::android::hardware::light::BnLights;
using aidl::android::hardware::light::HwLight;
using aidl::android::hardware::light::HwLightState;
using aidl::android::hardware::light::LightType;

namespace {

constexpr char kLights[] = "/sys/class/backlight/";
constexpr int kBacklight = 0;

class Lights : public BnLights {
  public:
    ndk::ScopedAStatus setLightState(int32_t id, const HwLightState& state) override {
        if (id != kBacklight) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
        }
        const int c = state.color;
        const int grey = (77 * ((c >> 16) & 0xff) + 150 * ((c >> 8) & 0xff) + 29 * (c & 0xff)) >> 8;
        // Rounded up, so that the dimmest setting is not off
        const int value = (grey * max_ + 254) / 255;

        if (!write("brightness", value) || !write("bl_power", value ? 0 : 4)) {
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        }
        return ndk::ScopedAStatus::ok();
    }

    ndk::ScopedAStatus getLights(std::vector<HwLight>* lights) override {
        HwLight light;
        light.id = kBacklight;
        light.ordinal = 0;
        light.type = LightType::BACKLIGHT;
        lights->push_back(light);
        return ndk::ScopedAStatus::ok();
    }

    bool init() {
        // The one backlight there is, whatever its chip (ueventd.rc lets us write it)
        std::unique_ptr<DIR, decltype(&closedir)> all(opendir(kLights), closedir);
        while (const dirent* e = all ? readdir(all.get()) : nullptr) {
            if (e->d_name[0] != '.') dir_ = std::string(kLights) + e->d_name + "/";
        }
        std::string text;
        return !dir_.empty() && android::base::ReadFileToString(dir_ + "max_brightness", &text) &&
               android::base::ParseInt(android::base::Trim(text), &max_, 1);
    }

  private:
    bool write(const char* name, int value) {
        if (android::base::WriteStringToFile(std::to_string(value), dir_ + name)) return true;
        PLOG(ERROR) << "writing " << name;
        return false;
    }

    std::string dir_;
    int max_ = 0;
};

}  // namespace

int main() {
    ABinderProcess_setThreadPoolMaxThreadCount(0);
    auto lights = ndk::SharedRefBase::make<Lights>();
    CHECK(lights->init()) << "no backlight in " << kLights;

    const std::string instance = std::string(Lights::descriptor) + "/default";
    CHECK_EQ(AServiceManager_addService(lights->asBinder().get(), instance.c_str()), STATUS_OK);
    ABinderProcess_joinThreadPool();
    return 1;  // not reached
}
