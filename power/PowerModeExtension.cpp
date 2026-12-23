/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

// Performance profiles of the power HAL. CitymanParts (Settings > Battery and a
// Quick Settings tile) stores the choice in persist.sys.cityman.power_profile; each
// profile is a hint of powerhint.json, held until the next choice.

#define LOG_TAG "powerhal-cityman"

#include <aidl/android/hardware/power/Mode.h>
#include <android-base/logging.h>
#include <android-base/properties.h>
#include <perfmgr/HintManager.h>

#include <chrono>
#include <mutex>
#include <string>
#include <thread>

namespace aidl {
namespace google {
namespace hardware {
namespace power {
namespace impl {
namespace pixel {

using ::aidl::android::hardware::power::Mode;
using ::android::perfmgr::HintManager;
using namespace std::chrono_literals;

namespace {

constexpr char kProfileProp[] = "persist.sys.cityman.power_profile";
constexpr int kBalanced = 1;
constexpr const char* kProfileHints[] = {
        "PROFILE_POWER_SAVE",
        "PROFILE_BALANCED",
        "PROFILE_PERFORMANCE",
};

void followProfile() {
    while (!HintManager::GetInstance()->IsRunning()) std::this_thread::sleep_for(100ms);

    ::android::base::CachedProperty property(kProfileProp);
    int active = -1;
    for (;;) {
        int profile = ::android::base::GetIntProperty(kProfileProp, kBalanced, 0,
                                                      static_cast<int>(std::size(kProfileHints)) - 1);
        if (profile != active) {
            // The new one first, so that no limit is lifted in between
            HintManager::GetInstance()->DoHint(kProfileHints[profile]);
            if (active >= 0) HintManager::GetInstance()->EndHint(kProfileHints[active]);
            active = profile;
            LOG(INFO) << "Performance profile: " << kProfileHints[profile];
        }
        property.WaitForChange();
    }
}

// The framework asks for the supported modes and sets a few of them at boot
void start() {
    static std::once_flag once;
    std::call_once(once, [] { std::thread(followProfile).detach(); });
}

}  // namespace

bool isDeviceSpecificModeSupported(Mode /*type*/, bool* /*_aidl_return*/) {
    start();
    return false;
}

bool setDeviceSpecificMode(Mode /*type*/, bool /*enabled*/) {
    start();
    return false;
}

}  // namespace pixel
}  // namespace impl
}  // namespace power
}  // namespace hardware
}  // namespace google
}  // namespace aidl
