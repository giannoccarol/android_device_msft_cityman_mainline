/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 */

#pragma once

#include <cstdint>

namespace aidl {
namespace android {
namespace hardware {
namespace vibrator {

/*
 * The motor of the Lumia 950 XL, as its motion sensor feels it with the phone on a
 * table. Strengths go up to 1, the peak acceleration at full speed. The kernel has
 * the voltages and the times of the same motor in the device tree.
 */
struct Point {
    float strength;
    float value;
};

/*
 * How long the motor is driven for a pulse, in ms. A little less than the sensor asks
 * for each strength: a click that ends at once feels better than one a bit stronger.
 */
constexpr Point kPulseMs[] = {
        {0.00f, 0},  {0.06f, 12}, {0.09f, 16}, {0.14f, 20}, {0.21f, 23},
        {0.31f, 25}, {0.57f, 29}, {0.80f, 35}, {1.00f, 38},
};
/* The magnitude the driver wants for a steady vibration */
constexpr Point kMagnitude[] = {
        {0.13f, 0.0f}, {0.38f, 0.2f}, {0.62f, 0.4f}, {0.80f, 0.6f}, {0.92f, 0.8f}, {1.00f, 1.0f},
};

/* The driver brakes the motor for as long after each pulse */
constexpr int32_t kBrakeMs = 13;
/* Vibrations shorter than this never reach the speed they ask for: they are pulses */
constexpr int32_t kShortMs = 38;
/* What the motor needs before it is felt at all, added to the pulses asked by length */
constexpr int32_t kLeadMs = 7;

}  // namespace vibrator
}  // namespace hardware
}  // namespace android
}  // namespace aidl
