/*
 * SPDX-License-Identifier: Apache-2.0
 */
#define LOG_TAG "gnss-qmi"

#include "Gnss.h"

#include <android-base/logging.h>
#include <utils/SystemClock.h>

#include <chrono>

namespace aidl::android::hardware::gnss {

using oneplus2::gnss::LocClient;
using ndk::ScopedAStatus;

ScopedAStatus GnssPsds::injectPsdsData(PsdsType psdsType, const std::vector<uint8_t>& data) {
    LOG(INFO) << "PSDS type " << int(psdsType) << ", " << data.size() << " bytes";
    if (psdsType != PsdsType::LONG_TERM || data.empty())
        return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    LocClient::get().injectPredictedOrbits(data);
    return ScopedAStatus::ok();
}

ScopedAStatus GnssPsds::setCallback(const std::shared_ptr<IGnssPsdsCallback>& callback) {
    std::lock_guard lk(mLock);
    mCallback = callback;
    return ScopedAStatus::ok();
}

void GnssPsds::requestDownload() {
    std::shared_ptr<IGnssPsdsCallback> cb;
    {
        std::lock_guard lk(mLock);
        cb = mCallback;
    }
    if (cb) cb->downloadRequestCb(PsdsType::LONG_TERM);
}

Gnss::Gnss()
    : mPsds(ndk::SharedRefBase::make<GnssPsds>()),
      mConfiguration(ndk::SharedRefBase::make<GnssConfiguration>()) {}

std::shared_ptr<IGnssCallback> Gnss::callback() {
    std::lock_guard lk(mLock);
    return mCallback;
}

ScopedAStatus Gnss::setCallback(const std::shared_ptr<IGnssCallback>& cb) {
    if (!cb) return ScopedAStatus::fromServiceSpecificError(IGnss::ERROR_INVALID_ARGUMENT);
    {
        std::lock_guard lk(mLock);
        mCallback = cb;
    }
    cb->gnssSetCapabilitiesCb(IGnssCallback::CAPABILITY_SCHEDULING |
                              IGnssCallback::CAPABILITY_ON_DEMAND_TIME);
    IGnssCallback::GnssSystemInfo info;
    info.yearOfHw = 2015;
    info.name = "Qualcomm MSM8994 GNSS (QMI LOC)";
    cb->gnssSetSystemInfoCb(info);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::start() {
    LOG(INFO) << "start";
    uint32_t interval;
    {
        std::lock_guard lk(mLock);
        mActive = true;
        interval = mIntervalMs;
    }
    LocClient::get().startSession(interval);
    if (auto cb = callback()) cb->gnssStatusCb(IGnssCallback::GnssStatusValue::SESSION_BEGIN);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::stop() {
    LOG(INFO) << "stop";
    {
        std::lock_guard lk(mLock);
        if (!mActive) return ScopedAStatus::ok();
        mActive = false;
    }
    LocClient::get().stopSession();
    if (auto cb = callback()) cb->gnssStatusCb(IGnssCallback::GnssStatusValue::SESSION_END);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::close() {
    stop();
    std::lock_guard lk(mLock);
    mCallback = nullptr;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::injectTime(int64_t timeMs, int64_t timeReferenceMs, int uncertaintyMs) {
    /* timeMs was valid at elapsedRealtime timeReferenceMs; carry it to now */
    int64_t now = timeMs + (::android::elapsedRealtime() - timeReferenceMs);
    LOG(INFO) << "injectTime " << now << " +-" << uncertaintyMs << " ms";
    LocClient::get().injectTime(uint64_t(now), uint32_t(uncertaintyMs > 0 ? uncertaintyMs : 1000));
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::injectLocation(const GnssLocation& location) {
    if (!(location.gnssLocationFlags & GnssLocation::HAS_LAT_LONG)) return ScopedAStatus::ok();
    LOG(INFO) << "injectLocation, accuracy " << location.horizontalAccuracyMeters;
    float acc = (location.gnssLocationFlags & GnssLocation::HAS_HORIZONTAL_ACCURACY)
                        ? float(location.horizontalAccuracyMeters)
                        : 1000.f;
    LocClient::get().injectPosition(location.latitudeDegrees, location.longitudeDegrees, acc,
                                    uint64_t(location.timestampMillis));
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::injectBestLocation(const GnssLocation& location) {
    return injectLocation(location);
}

ScopedAStatus Gnss::deleteAidingData(GnssAidingData flags) {
    LocClient::get().deleteAidingData(flags == GnssAidingData::ALL);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::setPositionMode(const PositionModeOptions& options) {
    LOG(INFO) << "setPositionMode interval " << options.minIntervalMs;
    bool restart;
    uint32_t interval = options.minIntervalMs > 0 ? options.minIntervalMs : 1000;
    {
        std::lock_guard lk(mLock);
        restart = mActive && interval != mIntervalMs;
        mIntervalMs = interval;
    }
    if (restart) LocClient::get().startSession(interval);
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::startSvStatus() {
    LOG(INFO) << "startSvStatus";
    std::lock_guard lk(mLock);
    mSvStatus = true;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::stopSvStatus() {
    LOG(INFO) << "stopSvStatus";
    std::lock_guard lk(mLock);
    mSvStatus = false;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::startNmea() {
    LOG(INFO) << "startNmea";
    std::lock_guard lk(mLock);
    mNmea = true;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::stopNmea() {
    LOG(INFO) << "stopNmea";
    std::lock_guard lk(mLock);
    mNmea = false;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionPsds(std::shared_ptr<IGnssPsds>* out) {
    *out = mPsds;
    return ScopedAStatus::ok();
}

ScopedAStatus Gnss::getExtensionGnssConfiguration(std::shared_ptr<IGnssConfiguration>* out) {
    *out = mConfiguration;
    return ScopedAStatus::ok();
}

#define NO_EXTENSION(name, type)                                \
    ScopedAStatus Gnss::name(std::shared_ptr<type>* out) {      \
        *out = nullptr;                                         \
        return ScopedAStatus::fromExceptionCode(EX_UNSUPPORTED_OPERATION); \
    }
NO_EXTENSION(getExtensionGnssPowerIndication, IGnssPowerIndication)
NO_EXTENSION(getExtensionGnssMeasurement, IGnssMeasurementInterface)
NO_EXTENSION(getExtensionGnssBatching, IGnssBatching)
NO_EXTENSION(getExtensionGnssGeofence, IGnssGeofence)
NO_EXTENSION(getExtensionGnssNavigationMessage, IGnssNavigationMessageInterface)
NO_EXTENSION(getExtensionAGnss, IAGnss)
NO_EXTENSION(getExtensionAGnssRil, IAGnssRil)
NO_EXTENSION(getExtensionGnssDebug, IGnssDebug)
NO_EXTENSION(getExtensionGnssVisibilityControl, visibility_control::IGnssVisibilityControl)
NO_EXTENSION(getExtensionGnssAntennaInfo, IGnssAntennaInfo)
NO_EXTENSION(getExtensionMeasurementCorrections,
             measurement_corrections::IMeasurementCorrectionsInterface)
NO_EXTENSION(getExtensionGnssAssistanceInterface, gnss_assistance::IGnssAssistanceInterface)

void Gnss::onFix(const oneplus2::gnss::Fix& fix) {
    auto cb = callback();
    {
        std::lock_guard lk(mLock);
        if (!mActive) return;
    }
    if (!cb) return;
    GnssLocation loc;
    loc.gnssLocationFlags = GnssLocation::HAS_LAT_LONG;
    loc.latitudeDegrees = fix.latitude;
    loc.longitudeDegrees = fix.longitude;
    if (fix.hasAltitude) {
        loc.gnssLocationFlags |= GnssLocation::HAS_ALTITUDE;
        loc.altitudeMeters = fix.altitude;
    }
    if (fix.hasSpeed) {
        loc.gnssLocationFlags |= GnssLocation::HAS_SPEED;
        loc.speedMetersPerSec = fix.speed;
    }
    if (fix.hasBearing) {
        loc.gnssLocationFlags |= GnssLocation::HAS_BEARING;
        loc.bearingDegrees = fix.bearing;
    }
    if (fix.hasHorizontalAccuracy) {
        loc.gnssLocationFlags |= GnssLocation::HAS_HORIZONTAL_ACCURACY;
        loc.horizontalAccuracyMeters = fix.horizontalAccuracy;
    }
    if (fix.hasVerticalAccuracy) {
        loc.gnssLocationFlags |= GnssLocation::HAS_VERTICAL_ACCURACY;
        loc.verticalAccuracyMeters = fix.verticalAccuracy;
    }
    if (fix.hasSpeedAccuracy) {
        loc.gnssLocationFlags |= GnssLocation::HAS_SPEED_ACCURACY;
        loc.speedAccuracyMetersPerSecond = fix.speedAccuracy;
    }
    if (fix.hasBearingAccuracy) {
        loc.gnssLocationFlags |= GnssLocation::HAS_BEARING_ACCURACY;
        loc.bearingAccuracyDegrees = fix.bearingAccuracy;
    }
    loc.timestampMillis = fix.utcMs ? fix.utcMs
                                    : std::chrono::duration_cast<std::chrono::milliseconds>(
                                              std::chrono::system_clock::now().time_since_epoch())
                                              .count();
    loc.elapsedRealtime.flags = ElapsedRealtime::HAS_TIMESTAMP_NS |
                                ElapsedRealtime::HAS_TIME_UNCERTAINTY_NS;
    loc.elapsedRealtime.timestampNs = ::android::elapsedRealtimeNano();
    loc.elapsedRealtime.timeUncertaintyNs = 1000000.0;
    cb->gnssLocationCb(loc);
}

/* The modem's engine tracks the L1/E1/B1/G1 band only */
static int64_t carrierFrequencyHz(GnssConstellationType c) {
    switch (c) {
        case GnssConstellationType::GPS:
        case GnssConstellationType::SBAS:
        case GnssConstellationType::QZSS:
        case GnssConstellationType::GALILEO:
            return 1575420000;
        case GnssConstellationType::GLONASS:
            return 1602000000;
        case GnssConstellationType::BEIDOU:
            return 1561098000;
        default:
            return 0;
    }
}

void Gnss::onSatellites(const std::vector<oneplus2::gnss::Satellite>& sats) {
    auto cb = callback();
    {
        std::lock_guard lk(mLock);
        if (!mActive || !mSvStatus) return;
    }
    if (!cb) return;
    std::vector<IGnssCallback::GnssSvInfo> list;
    for (const auto& s : sats) {
        IGnssCallback::GnssSvInfo sv;
        sv.svid = s.svid;
        sv.constellation = GnssConstellationType(s.constellation);
        sv.cN0Dbhz = s.cn0;
        sv.basebandCN0DbHz = s.cn0 > 0 ? s.cn0 : 0;
        sv.elevationDegrees = s.elevation;
        sv.azimuthDegrees = s.azimuth;
        sv.carrierFrequencyHz = carrierFrequencyHz(sv.constellation);
        sv.svFlag = sv.carrierFrequencyHz ? int(IGnssCallback::GnssSvFlags::HAS_CARRIER_FREQUENCY) : 0;
        if (s.hasEphemeris) sv.svFlag |= int(IGnssCallback::GnssSvFlags::HAS_EPHEMERIS_DATA);
        if (s.hasAlmanac) sv.svFlag |= int(IGnssCallback::GnssSvFlags::HAS_ALMANAC_DATA);
        if (s.usedInFix) sv.svFlag |= int(IGnssCallback::GnssSvFlags::USED_IN_FIX);
        list.push_back(sv);
    }
    cb->gnssSvStatusCb(list);
}

void Gnss::onNmea(const std::string& sentence) {
    auto cb = callback();
    {
        std::lock_guard lk(mLock);
        if (!mActive || !mNmea) return;
    }
    if (!cb) return;
    int64_t now = std::chrono::duration_cast<std::chrono::milliseconds>(
                          std::chrono::system_clock::now().time_since_epoch())
                          .count();
    std::string s = sentence;
    while (!s.empty() && (s.back() == '\n' || s.back() == '\r')) s.pop_back();
    cb->gnssNmeaCb(now, s);
}

void Gnss::onEngineState(bool on) {
    if (auto cb = callback())
        cb->gnssStatusCb(on ? IGnssCallback::GnssStatusValue::ENGINE_ON
                            : IGnssCallback::GnssStatusValue::ENGINE_OFF);
}

void Gnss::onTimeRequest() {
    if (auto cb = callback()) cb->gnssRequestTimeCb();
}

void Gnss::onPositionRequest() {
    if (auto cb = callback()) cb->gnssRequestLocationCb(false, false);
}

void Gnss::onPredictedOrbitsRequest() {
    mPsds->requestDownload();
}

}  // namespace aidl::android::hardware::gnss
