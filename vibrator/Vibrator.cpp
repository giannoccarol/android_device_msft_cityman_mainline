/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#include "Vibrator.h"

#include <android-base/logging.h>
#include <dirent.h>
#include <fcntl.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

namespace {

constexpr char kInputName[] = "pmi8994_haptics";

/*
 * Like the stock kernel: short pulses drive the motor 29 ms longer, and one
 * vibration lasts at most 15 s. Completion is still reported at the
 * requested time, and an off() inside a stretched pulse is left to the
 * pulse's own end, as the stock framework never sent one between steps.
 */
constexpr int32_t kShortPulseMs = 50;
constexpr int32_t kSpinUpMs = 29;
constexpr int32_t kMaxMs = 15000;

int32_t driveTimeMs(int32_t timeoutMs) {
    if (timeoutMs < kShortPulseMs) timeoutMs += kSpinUpMs;
    return std::min(timeoutMs, kMaxMs);
}

ndk::ScopedAStatus unsupported() {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace

bool Vibrator::openLocked() {
    if (mFd.ok()) return true;

    DIR* dir = opendir("/dev/input");
    if (!dir) {
        PLOG(ERROR) << "Can't open /dev/input";
        return false;
    }
    while (struct dirent* ent = readdir(dir)) {
        if (strncmp(ent->d_name, "event", 5)) continue;

        std::string path = std::string("/dev/input/") + ent->d_name;
        ::android::base::unique_fd fd(open(path.c_str(), O_RDWR | O_CLOEXEC));
        if (!fd.ok()) continue;

        char name[64] = {};
        if (ioctl(fd.get(), EVIOCGNAME(sizeof(name) - 1), name) < 0 || strcmp(name, kInputName))
            continue;

        ff_effect effect = {};
        effect.type = FF_RUMBLE;
        effect.id = -1;
        effect.u.rumble.strong_magnitude = UINT16_MAX;
        if (ioctl(fd.get(), EVIOCSFF, &effect) < 0) {
            PLOG(ERROR) << "Can't upload the effect to " << path;
            break;
        }
        mEffectId = effect.id;
        mFd = std::move(fd);
        LOG(INFO) << "Using " << path;
        break;
    }
    closedir(dir);

    if (!mFd.ok()) LOG(ERROR) << "No " << kInputName << " input device";
    return mFd.ok();
}

bool Vibrator::playLocked(bool play) {
    input_event ev = {};
    ev.type = EV_FF;
    ev.code = mEffectId;
    ev.value = play;
    if (write(mFd.get(), &ev, sizeof(ev)) != sizeof(ev)) {
        PLOG(ERROR) << "Can't " << (play ? "start" : "stop") << " the motor";
        return false;
    }
    return true;
}

bool Vibrator::uploadLocked(int32_t lengthMs) {
    ff_effect effect = {};
    effect.type = FF_RUMBLE;
    effect.id = mEffectId;
    effect.u.rumble.strong_magnitude =
            std::max<uint16_t>(1, std::lround(mAmplitude * UINT16_MAX));
    effect.replay.length = lengthMs;
    return ioctl(mFd.get(), EVIOCSFF, &effect) == 0;
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_AMPLITUDE_CONTROL;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    std::lock_guard<std::mutex> lock(mLock);
    if (std::chrono::steady_clock::now() < mStretchedUntil) return ndk::ScopedAStatus::ok();
    mDriveEnd = {};
    if (mFd.ok() && !playLocked(false)) {
        mFd.reset();
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    int32_t driveMs = driveTimeMs(timeoutMs);
    {
        std::lock_guard<std::mutex> lock(mLock);
        for (int attempt = 0;; attempt++) {
            if (!openLocked()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);

            if (uploadLocked(driveMs) && playLocked(true)) {
                auto now = std::chrono::steady_clock::now();
                mDriveEnd = now + std::chrono::milliseconds(driveMs);
                mStretchedUntil = driveMs > timeoutMs ? mDriveEnd
                                                      : std::chrono::steady_clock::time_point();
                break;
            }

            PLOG(ERROR) << "Can't vibrate";
            mFd.reset();
            if (attempt) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        }
    }

    if (callback) {
        std::thread([callback, timeoutMs] {
            std::this_thread::sleep_for(std::chrono::milliseconds(timeoutMs));
            if (!callback->onComplete().isOk()) LOG(ERROR) << "onComplete failed";
        }).detach();
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::perform(Effect, EffectStrength, const std::shared_ptr<IVibratorCallback>&,
                                     int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    _aidl_return->clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (!(amplitude > 0.0f && amplitude <= 1.0f))
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    mAmplitude = amplitude;

    /* While the motor runs, re-upload the rest of the drive at the new strength */
    auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            mDriveEnd - std::chrono::steady_clock::now());
    if (mFd.ok() && remaining.count() > 0 && !uploadLocked(remaining.count())) {
        PLOG(ERROR) << "Can't change the strength";
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(std::vector<CompositePrimitive>* _aidl_return) {
    _aidl_return->clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive, int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>&,
                                     const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedAlwaysOnEffects(std::vector<Effect>* _aidl_return) {
    _aidl_return->clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::alwaysOnEnable(int32_t, Effect, EffectStrength) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::alwaysOnDisable(int32_t) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getResonantFrequency(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getQFactor(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyResolution(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getFrequencyMinimum(float*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getBandwidthAmplitudeMap(std::vector<float>*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwlePrimitiveDurationMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getPwleCompositionSizeMax(int32_t*) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getSupportedBraking(std::vector<Braking>* _aidl_return) {
    _aidl_return->clear();
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::composePwle(const std::vector<PrimitivePwle>&,
                                         const std::shared_ptr<IVibratorCallback>&) {
    return unsupported();
}

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
