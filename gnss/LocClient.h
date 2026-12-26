/*
 * QMI LOC client: the GNSS engine in the MSM8994 modem, over QRTR.
 *
 * One GLib thread owns the QRTR bus, the QmiDevice and the LOC client.
 * Public methods post work to it and return; results arrive through
 * the Listener on that thread.
 *
 * SPDX-License-Identifier: Apache-2.0
 */
#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <libqmi-glib.h>
#include <libqrtr-glib.h>

namespace msm8994::gnss {

struct Fix {
    double latitude = 0, longitude = 0;
    bool hasAltitude = false;
    double altitude = 0;
    bool hasSpeed = false;
    float speed = 0;
    bool hasBearing = false;
    float bearing = 0;
    bool hasHorizontalAccuracy = false;
    float horizontalAccuracy = 0;
    bool hasVerticalAccuracy = false;
    float verticalAccuracy = 0;
    bool hasSpeedAccuracy = false;
    float speedAccuracy = 0;
    bool hasBearingAccuracy = false;
    float bearingAccuracy = 0;
    int64_t utcMs = 0;
};

struct Satellite {
    int constellation = 0; /* GnssConstellationType */
    int svid = 0;
    float cn0 = 0;
    float elevation = 0, azimuth = 0;
    bool tracking = false;
    bool hasEphemeris = false, hasAlmanac = false;
    bool usedInFix = false;
};

class LocClient {
  public:
    struct Listener {
        virtual ~Listener() = default;
        virtual void onFix(const Fix& fix) = 0;
        virtual void onSatellites(const std::vector<Satellite>& sats) = 0;
        virtual void onNmea(const std::string& sentence) = 0;
        virtual void onEngineState(bool on) = 0;
        virtual void onTimeRequest() = 0;
        virtual void onPositionRequest() = 0;
        virtual void onPredictedOrbitsRequest() = 0;
    };

    static LocClient& get();
    void start(Listener* listener);

    void startSession(uint32_t intervalMs);
    void stopSession();
    void injectTime(uint64_t utcMs, uint32_t uncertaintyMs);
    void injectPosition(double lat, double lon, float accuracyM, uint64_t utcMs);
    void deleteAidingData(bool all);
    void injectPredictedOrbits(std::vector<uint8_t> data);

  private:
    LocClient() = default;
    void glibThread();
    void post(std::function<void()> fn);
    void connect();
    void connected();
    void reconnectLater();
    void unlockEngine();
    void registerEvents();
    void doStart();
    void sendOrbitPart();
    void watchdog();
    void doStop(std::function<void()> then);
    void orbitsFailed();

    static void onPositionReport(QmiClientLoc*, QmiIndicationLocPositionReportOutput*, gpointer);
    static void onSvInfo(QmiClientLoc*, QmiIndicationLocGnssSvInfoOutput*, gpointer);
    static void onNmeaInd(QmiClientLoc*, QmiIndicationLocNmeaOutput*, gpointer);
    static void onEngineStateInd(QmiClientLoc*, QmiIndicationLocEngineStateOutput*, gpointer);
    static void onTimeRequestInd(QmiClientLoc*, QmiIndicationLocInjectTimeRequestOutput*, gpointer);
    static void onPositionRequestInd(QmiClientLoc*, QmiIndicationLocInjectPositionRequestOutput*, gpointer);
    static void onOrbitsRequestInd(QmiClientLoc*, QmiIndicationLocInjectPredictedOrbitsRequestOutput*, gpointer);
    static void onOrbitPartInd(QmiClientLoc*, QmiIndicationLocInjectPredictedOrbitsDataOutput*, gpointer);

    Listener* mListener = nullptr;
    GMainContext* mContext = nullptr;
    GMainLoop* mLoop = nullptr;
    std::thread mThread;
    QrtrBus* mBus = nullptr;
    QmiDevice* mDevice = nullptr;
    QmiClientLoc* mClient = nullptr;

    /* GLib thread only */
    bool mWantSession = false;
    uint32_t mIntervalMs = 1000;
    std::vector<uint16_t> mUsedSvs;
    gint64 mLastReport = 0;  /* monotonic us of the last sv/position report */
    gint64 mStartedAt = 0;
    std::vector<uint8_t> mOrbits;
    uint32_t mOrbitPartSize = 1024;
    uint32_t mOrbitParts = 0;
    uint32_t mOrbitNext = 0;
    int mOrbitRetries = 0;
};

}  // namespace msm8994::gnss
