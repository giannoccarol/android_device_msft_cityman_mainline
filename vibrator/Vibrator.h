/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <aidl/android/hardware/vibrator/BnVibrator.h>
#include <android-base/thread_annotations.h>
#include <android-base/unique_fd.h>

#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

class Vibrator : public BnVibrator {
  public:
    Vibrator();

    ndk::ScopedAStatus getCapabilities(int32_t* _aidl_return) override;
    ndk::ScopedAStatus off() override;
    ndk::ScopedAStatus on(int32_t timeoutMs,
                          const std::shared_ptr<IVibratorCallback>& callback) override;
    ndk::ScopedAStatus perform(Effect effect, EffectStrength strength,
                               const std::shared_ptr<IVibratorCallback>& callback,
                               int32_t* _aidl_return) override;
    ndk::ScopedAStatus getSupportedEffects(std::vector<Effect>* _aidl_return) override;
    ndk::ScopedAStatus setAmplitude(float amplitude) override;
    ndk::ScopedAStatus setExternalControl(bool enabled) override;
    ndk::ScopedAStatus getCompositionDelayMax(int32_t* _aidl_return) override;
    ndk::ScopedAStatus getCompositionSizeMax(int32_t* _aidl_return) override;
    ndk::ScopedAStatus getSupportedPrimitives(std::vector<CompositePrimitive>* _aidl_return) override;
    ndk::ScopedAStatus getPrimitiveDuration(CompositePrimitive primitive,
                                            int32_t* _aidl_return) override;
    ndk::ScopedAStatus compose(const std::vector<CompositeEffect>& composite,
                               const std::shared_ptr<IVibratorCallback>& callback) override;
    ndk::ScopedAStatus getSupportedAlwaysOnEffects(std::vector<Effect>* _aidl_return) override;
    ndk::ScopedAStatus alwaysOnEnable(int32_t id, Effect effect, EffectStrength strength) override;
    ndk::ScopedAStatus alwaysOnDisable(int32_t id) override;
    ndk::ScopedAStatus getResonantFrequency(float* _aidl_return) override;
    ndk::ScopedAStatus getQFactor(float* _aidl_return) override;
    ndk::ScopedAStatus getFrequencyResolution(float* _aidl_return) override;
    ndk::ScopedAStatus getFrequencyMinimum(float* _aidl_return) override;
    ndk::ScopedAStatus getBandwidthAmplitudeMap(std::vector<float>* _aidl_return) override;
    ndk::ScopedAStatus getPwlePrimitiveDurationMax(int32_t* _aidl_return) override;
    ndk::ScopedAStatus getPwleCompositionSizeMax(int32_t* _aidl_return) override;
    ndk::ScopedAStatus getSupportedBraking(std::vector<Braking>* _aidl_return) override;
    ndk::ScopedAStatus composePwle(const std::vector<PrimitivePwle>& composite,
                                   const std::shared_ptr<IVibratorCallback>& callback) override;

    /* One thing to do with the motor: start it, or change it while it turns */
    struct Step {
        int32_t atMs;
        uint16_t magnitude;
        int32_t driveMs; /* from the start of the drive, not from here */
        bool start;
    };

  private:
    using Clock = std::chrono::steady_clock;

    struct Vibration {
        std::vector<Step> steps;
        size_t next = 0;
        int32_t totalMs = 0;
        Clock::time_point start;
        std::shared_ptr<IVibratorCallback> callback;
        bool running = false;
    };

    bool openLocked() REQUIRES(mLock);
    bool stepLocked(const Step& step) REQUIRES(mLock);
    bool stopLocked() REQUIRES(mLock);
    void finishLocked() REQUIRES(mLock);
    static Step onStep(int32_t timeoutMs, float amplitude);
    ndk::ScopedAStatus startLocked(std::vector<Step> steps, int32_t totalMs,
                                   const std::shared_ptr<IVibratorCallback>& callback)
            REQUIRES(mLock);
    void loop();

    std::mutex mLock;
    std::condition_variable mChanged;
    ::android::base::unique_fd mFd GUARDED_BY(mLock);
    int16_t mEffectId GUARDED_BY(mLock) = -1;
    Vibration mVibration GUARDED_BY(mLock);
    std::vector<std::shared_ptr<IVibratorCallback>> mCompleted GUARDED_BY(mLock);
    int32_t mOnMs GUARDED_BY(mLock) = 0;
    float mAmplitude GUARDED_BY(mLock) = 1.0f;
    Clock::time_point mPulseEnd GUARDED_BY(mLock);
    std::thread mThread;
};

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
