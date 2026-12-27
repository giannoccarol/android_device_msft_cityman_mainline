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
#include <cstring>
#include <initializer_list>
#include <iterator>
#include <span>
#include <string>
#include <utility>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

namespace {

constexpr char kInputName[] = "pmi8994_haptics";

/*
 * The motor is a weight that turns, with no frequency of its own: a short pulse
 * is stronger only because it is longer. Strengths are the peak acceleration in
 * g, up to the 1 g of the motor at its full speed, taken with the motion sensor
 * and the phone on a table.
 */
struct Point {
    float strength;
    float value;
};

/* How long the motor is driven for a pulse, in ms */
constexpr Point kPulseMs[] = {
        {0.00f, 0},  {0.06f, 12}, {0.09f, 16}, {0.14f, 20}, {0.21f, 23},
        {0.31f, 26}, {0.57f, 30}, {0.78f, 35}, {1.00f, 40},
};
/* The magnitude the driver wants for a steady vibration */
constexpr Point kMagnitude[] = {
        {0.13f, 0.0f}, {0.38f, 0.2f}, {0.62f, 0.4f}, {0.80f, 0.6f}, {0.92f, 0.8f}, {1.00f, 1.0f},
};

/* The least that can be felt */
constexpr float kMinStrength = 0.06f;
/* Weaker than this is silence */
constexpr float kNoStrength = 0.02f;
/* The driver brakes the motor for as long after each pulse */
constexpr int32_t kBrakeMs = 15;
/* Vibrations shorter than this never reach the speed they ask for: they are pulses */
constexpr int32_t kShortMs = 40;
/* What the motor needs before it is felt at all, added to the pulses asked by length */
constexpr int32_t kLeadMs = 8;
/* An amplitude that comes within this time from on() is that of the whole vibration */
constexpr int32_t kFirstAmplitudeMs = 5;
/* One vibration lasts at most 15 s, like in the stock kernel */
constexpr int32_t kMaxMs = 15000;
/* How often a strength that changes is brought up to date */
constexpr int32_t kRampStepMs = 12;

constexpr int32_t kCompositionDelayMaxMs = 10000;
constexpr int32_t kCompositionSizeMax = 256;

float interpolate(std::span<const Point> points, float at, float Point::*from, float Point::*to) {
    if (at <= points.front().*from) return points.front().*to;
    for (size_t i = 1; i < points.size(); i++) {
        const Point &a = points[i - 1], &b = points[i];
        if (at <= b.*from)
            return a.*to + (b.*to - a.*to) * (at - a.*from) / (b.*from - a.*from);
    }
    return points.back().*to;
}

int32_t pulseMs(float strength) {
    return std::lround(interpolate(kPulseMs, strength, &Point::strength, &Point::value));
}

float pulseStrength(int32_t ms) {
    return interpolate(kPulseMs, ms, &Point::value, &Point::strength);
}

uint16_t magnitude(float strength) {
    if (strength < kNoStrength) return 0;
    /* The slowest the motor can turn is more than nothing */
    float magnitude = interpolate(kMagnitude, strength, &Point::strength, &Point::value);
    return std::max(1L, std::lround(magnitude * UINT16_MAX));
}

using Steps = std::vector<Vibrator::Step>;

void addPulse(Steps* steps, int32_t atMs, float strength) {
    if (strength >= kNoStrength) steps->push_back({atMs, UINT16_MAX, pulseMs(strength), true});
}

/* A vibration that goes from a strength to another, and on to a third if there is one */
void addRamp(Steps* steps, int32_t atMs, int32_t ms, std::initializer_list<float> strengths) {
    const auto last = strengths.size() - 1;
    for (int32_t t = 0; t < ms; t += kRampStepMs) {
        const float at = float(t) * last / ms;
        const float from = strengths.begin()[size_t(at)], to = strengths.begin()[size_t(at) + 1];
        steps->push_back({atMs + t, magnitude(from + (to - from) * (at - size_t(at))), ms, t == 0});
    }
}

/* Strength at full scale, and the time from the start to the end of the brake */
struct Primitive {
    CompositePrimitive id;
    float strength;
    int32_t ms;
};

constexpr Primitive kPrimitives[] = {
        {CompositePrimitive::NOOP, 0.0f, 0},
        {CompositePrimitive::CLICK, 0.80f, 36 + kBrakeMs},
        {CompositePrimitive::THUD, 1.00f, 40 + kBrakeMs},
        {CompositePrimitive::SPIN, 0.80f, 150 + kBrakeMs},
        {CompositePrimitive::QUICK_RISE, 1.00f, 150 + kBrakeMs},
        {CompositePrimitive::SLOW_RISE, 1.00f, 500 + kBrakeMs},
        {CompositePrimitive::QUICK_FALL, 1.00f, 100 + kBrakeMs},
        {CompositePrimitive::LIGHT_TICK, 0.35f, 27 + kBrakeMs},
        {CompositePrimitive::LOW_TICK, 0.22f, 24 + kBrakeMs},
};

const Primitive* findPrimitive(CompositePrimitive id) {
    auto it = std::find_if(std::begin(kPrimitives), std::end(kPrimitives),
                           [id](const Primitive& p) { return p.id == id; });
    return it == std::end(kPrimitives) ? nullptr : it;
}

void addPrimitive(Steps* steps, int32_t atMs, const Primitive& primitive, float scale) {
    /* The scale starts from the least that can be felt */
    const float strength = kMinStrength + (primitive.strength - kMinStrength) * scale;
    const int32_t ms = primitive.ms - kBrakeMs;

    switch (primitive.id) {
        case CompositePrimitive::NOOP:
            break;
        case CompositePrimitive::SPIN:
            addRamp(steps, atMs, ms, {kMinStrength, strength, kMinStrength});
            break;
        case CompositePrimitive::QUICK_RISE:
        case CompositePrimitive::SLOW_RISE:
            addRamp(steps, atMs, ms, {kMinStrength, strength});
            break;
        case CompositePrimitive::QUICK_FALL:
            addRamp(steps, atMs, ms, {strength, kMinStrength});
            break;
        default:
            addPulse(steps, atMs, strength);
            break;
    }
}

struct Predefined {
    Effect id;
    float light;
    float medium;
    float strong;
    int32_t againMs; /* when a second pulse starts */
};

constexpr Predefined kEffects[] = {
        {Effect::CLICK, 0.28f, 0.45f, 0.75f, 0},
        {Effect::DOUBLE_CLICK, 0.28f, 0.45f, 0.75f, 110},
        {Effect::TICK, 0.14f, 0.21f, 0.35f, 0},
        {Effect::THUD, 0.55f, 0.80f, 1.00f, 0},
        {Effect::POP, 0.14f, 0.21f, 0.35f, 0},
        {Effect::HEAVY_CLICK, 0.40f, 0.65f, 0.95f, 0},
        {Effect::TEXTURE_TICK, 0.09f, 0.12f, 0.20f, 0},
};

ndk::ScopedAStatus unsupported() {
    return ndk::ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION);
}

}  // namespace

Vibrator::Vibrator() : mThread(&Vibrator::loop, this) {}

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

bool Vibrator::stepLocked(const Step& step) {
    ff_effect effect = {};
    effect.type = FF_RUMBLE;
    effect.id = mEffectId;
    effect.u.rumble.strong_magnitude = step.magnitude;
    effect.replay.length = step.driveMs;
    if (ioctl(mFd.get(), EVIOCSFF, &effect) < 0) return false;
    if (!step.start) return true;

    input_event ev = {};
    ev.type = EV_FF;
    ev.code = mEffectId;
    ev.value = 1;
    return write(mFd.get(), &ev, sizeof(ev)) == sizeof(ev);
}

bool Vibrator::stopLocked() {
    if (!mFd.ok()) return true;

    input_event ev = {};
    ev.type = EV_FF;
    ev.code = mEffectId;
    if (write(mFd.get(), &ev, sizeof(ev)) == sizeof(ev)) return true;

    PLOG(ERROR) << "Can't stop the motor";
    mFd.reset();
    return false;
}

/* The callback is told by the thread, whether the vibration came to its end or not */
void Vibrator::finishLocked() {
    if (!mVibration.running) return;
    mVibration.running = false;
    if (mVibration.callback) mCompleted.push_back(std::move(mVibration.callback));
    mChanged.notify_one();
}

ndk::ScopedAStatus Vibrator::startLocked(std::vector<Step> steps, int32_t totalMs,
                                         const std::shared_ptr<IVibratorCallback>& callback) {
    finishLocked();
    mOnMs = 0;

    size_t next = 0;
    if (!steps.empty() && steps[0].atMs == 0) {
        /* From here and not from the thread, so that a failure reaches the caller */
        for (int attempt = 0;; attempt++) {
            if (!openLocked()) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
            if (stepLocked(steps[0])) break;
            PLOG(ERROR) << "Can't vibrate";
            mFd.reset();
            if (attempt) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
        }
        next = 1;
    }
    mVibration = {std::move(steps), next, totalMs, Clock::now(), callback, true};
    mChanged.notify_one();
    return ndk::ScopedAStatus::ok();
}

void Vibrator::loop() {
    std::unique_lock<std::mutex> lock(mLock);
    ::android::base::ScopedLockAssertion assumeLocked(mLock);

    for (;;) {
        if (!mCompleted.empty()) {
            auto completed = std::exchange(mCompleted, {});
            lock.unlock();
            for (const auto& callback : completed)
                if (!callback->onComplete().isOk()) LOG(ERROR) << "onComplete failed";
            lock.lock();
            continue;
        }
        if (!mVibration.running) {
            mChanged.wait(lock);
            continue;
        }

        const bool last = mVibration.next == mVibration.steps.size();
        const auto when = mVibration.start +
                          std::chrono::milliseconds(last ? mVibration.totalMs
                                                         : mVibration.steps[mVibration.next].atMs);
        if (Clock::now() < when) {
            mChanged.wait_until(lock, when);
        } else if (last) {
            finishLocked();
        } else if (!openLocked() || !stepLocked(mVibration.steps[mVibration.next++])) {
            PLOG(ERROR) << "Can't go on with the vibration";
            mFd.reset();
            finishLocked();
        }
    }
}

ndk::ScopedAStatus Vibrator::getCapabilities(int32_t* _aidl_return) {
    *_aidl_return = IVibrator::CAP_ON_CALLBACK | IVibrator::CAP_PERFORM_CALLBACK |
                    IVibrator::CAP_AMPLITUDE_CONTROL | IVibrator::CAP_COMPOSE_EFFECTS;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::off() {
    std::lock_guard<std::mutex> lock(mLock);
    finishLocked();
    mOnMs = 0;
    mAmplitude = 1.0f;
    /* A pulse is longer than the time it was asked for: it ends by itself, in a moment */
    if (Clock::now() < mPulseEnd) return ndk::ScopedAStatus::ok();
    return stopLocked() ? ndk::ScopedAStatus::ok()
                        : ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
}

/* on() at an amplitude: a pulse of the right length, or the right magnitude for as long as asked */
Vibrator::Step Vibrator::onStep(int32_t timeoutMs, float amplitude) {
    if (timeoutMs >= kShortMs)
        return {0, magnitude(amplitude), std::min(timeoutMs, kMaxMs), true};
    const float strength = amplitude * pulseStrength(timeoutMs + kLeadMs);
    if (strength < kNoStrength) return {0, 0, timeoutMs, true};
    return {0, UINT16_MAX, pulseMs(strength), true};
}

ndk::ScopedAStatus Vibrator::on(int32_t timeoutMs,
                                const std::shared_ptr<IVibratorCallback>& callback) {
    if (timeoutMs <= 0) return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    const Step step = onStep(timeoutMs, mAmplitude);
    ndk::ScopedAStatus status = startLocked({step}, timeoutMs, callback);
    if (status.isOk()) {
        mOnMs = timeoutMs;
        mPulseEnd = timeoutMs < kShortMs
                            ? Clock::now() + std::chrono::milliseconds(step.driveMs)
                            : Clock::time_point();
    }
    return status;
}

ndk::ScopedAStatus Vibrator::setAmplitude(float amplitude) {
    if (!(amplitude > 0.0f && amplitude <= 1.0f))
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::lock_guard<std::mutex> lock(mLock);
    const float before = std::exchange(mAmplitude, amplitude);
    if (!mVibration.running || !mOnMs || !mFd.ok()) return ndk::ScopedAStatus::ok();

    Step step = onStep(mOnMs, amplitude);
    step.start = false;
    if (mOnMs < kShortMs) {
        /*
         * The framework says how strong right after on(): that is the pulse to
         * play. Later on, along a waveform, a stronger part is a pulse of its
         * own, and a weaker one leaves the pulse under way to its end.
         */
        const auto now = Clock::now();
        const int32_t elapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - mVibration.start)
                        .count();
        auto from = mVibration.start;
        if (elapsedMs >= kFirstAmplitudeMs) {
            if (amplitude <= before) return ndk::ScopedAStatus::ok();
            step = onStep(std::max(1, mOnMs - elapsedMs), amplitude);
            from = now;
        }
        mPulseEnd = from + std::chrono::milliseconds(step.driveMs);
    }
    if (!stepLocked(step)) {
        PLOG(ERROR) << "Can't change the strength";
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_STATE);
    }
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedEffects(std::vector<Effect>* _aidl_return) {
    _aidl_return->clear();
    for (const Predefined& effect : kEffects) _aidl_return->push_back(effect.id);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::perform(Effect id, EffectStrength strength,
                                     const std::shared_ptr<IVibratorCallback>& callback,
                                     int32_t* _aidl_return) {
    auto effect = std::find_if(std::begin(kEffects), std::end(kEffects),
                               [id](const Predefined& e) { return e.id == id; });
    if (effect == std::end(kEffects)) return unsupported();

    float level;
    switch (strength) {
        case EffectStrength::LIGHT:
            level = effect->light;
            break;
        case EffectStrength::MEDIUM:
            level = effect->medium;
            break;
        case EffectStrength::STRONG:
            level = effect->strong;
            break;
        default:
            return unsupported();
    }

    std::vector<Step> steps;
    addPulse(&steps, 0, level);
    if (effect->againMs) addPulse(&steps, effect->againMs, level);
    const int32_t totalMs = effect->againMs + pulseMs(level) + kBrakeMs;

    std::lock_guard<std::mutex> lock(mLock);
    ndk::ScopedAStatus status = startLocked(std::move(steps), totalMs, callback);
    if (status.isOk()) {
        mPulseEnd = Clock::now() + std::chrono::milliseconds(pulseMs(level));
        *_aidl_return = totalMs;
    }
    return status;
}

ndk::ScopedAStatus Vibrator::setExternalControl(bool) {
    return unsupported();
}

ndk::ScopedAStatus Vibrator::getCompositionDelayMax(int32_t* _aidl_return) {
    *_aidl_return = kCompositionDelayMaxMs;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getCompositionSizeMax(int32_t* _aidl_return) {
    *_aidl_return = kCompositionSizeMax;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getSupportedPrimitives(std::vector<CompositePrimitive>* _aidl_return) {
    _aidl_return->clear();
    for (const Primitive& primitive : kPrimitives) _aidl_return->push_back(primitive.id);
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::getPrimitiveDuration(CompositePrimitive id, int32_t* _aidl_return) {
    const Primitive* primitive = findPrimitive(id);
    if (!primitive) return unsupported();
    *_aidl_return = primitive->ms;
    return ndk::ScopedAStatus::ok();
}

ndk::ScopedAStatus Vibrator::compose(const std::vector<CompositeEffect>& composite,
                                     const std::shared_ptr<IVibratorCallback>& callback) {
    if (composite.empty() || composite.size() > kCompositionSizeMax)
        return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);

    std::vector<Step> steps;
    int32_t atMs = 0;
    for (const CompositeEffect& effect : composite) {
        if (effect.delayMs < 0 || effect.delayMs > kCompositionDelayMaxMs ||
            !(effect.scale >= 0.0f && effect.scale <= 1.0f))
            return ndk::ScopedAStatus::fromExceptionCode(EX_ILLEGAL_ARGUMENT);
        const Primitive* primitive = findPrimitive(effect.primitive);
        if (!primitive) return unsupported();

        atMs += effect.delayMs;
        addPrimitive(&steps, atMs, *primitive, effect.scale);
        atMs += primitive->ms;
    }

    std::lock_guard<std::mutex> lock(mLock);
    mPulseEnd = {};
    return startLocked(std::move(steps), atMs, callback);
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
