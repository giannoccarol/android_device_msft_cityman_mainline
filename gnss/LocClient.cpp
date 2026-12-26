/*
 * SPDX-License-Identifier: Apache-2.0
 */
#define LOG_TAG "gnss-qmi"

#include "LocClient.h"

#include <android-base/logging.h>

#include <aidl/android/hardware/gnss/GnssConstellationType.h>

namespace msm8994::gnss {

using aidl::android::hardware::gnss::GnssConstellationType;

/* The predicted orbits (XTRA) file goes to the modem in parts of at most 1 KiB */
static constexpr uint32_t kOrbitPartSize = 1024;
/* Modem node on the QRTR bus */
static constexpr guint kModemNode = 0;

LocClient& LocClient::get() {
    static LocClient instance;
    return instance;
}

void LocClient::start(Listener* listener) {
    mListener = listener;
    mContext = g_main_context_new();
    mLoop = g_main_loop_new(mContext, FALSE);
    mThread = std::thread([this] { glibThread(); });
}

void LocClient::glibThread() {
    g_main_context_push_thread_default(mContext);
    post([this] { connect(); });
    GSource* src = g_timeout_source_new_seconds(10);
    g_source_set_callback(
            src, [](gpointer ud) -> gboolean {
                static_cast<LocClient*>(ud)->watchdog();
                return G_SOURCE_CONTINUE;
            },
            this, nullptr);
    g_source_attach(src, mContext);
    g_source_unref(src);
    g_main_loop_run(mLoop);
}

void LocClient::post(std::function<void()> fn) {
    auto* job = new std::function<void()>(std::move(fn));
    g_main_context_invoke_full(
            mContext, G_PRIORITY_DEFAULT,
            [](gpointer ud) -> gboolean {
                (*static_cast<std::function<void()>*>(ud))();
                return G_SOURCE_REMOVE;
            },
            job, [](gpointer ud) { delete static_cast<std::function<void()>*>(ud); });
}

void LocClient::reconnectLater() {
    g_clear_object(&mClient);
    if (mDevice) qmi_device_close_async(mDevice, 5, nullptr, nullptr, nullptr);
    g_clear_object(&mDevice);
    GSource* src = g_timeout_source_new_seconds(5);
    g_source_set_callback(
            src, [](gpointer ud) -> gboolean {
                static_cast<LocClient*>(ud)->connect();
                return G_SOURCE_REMOVE;
            },
            this, nullptr);
    g_source_attach(src, mContext);
    g_source_unref(src);
}

/*
 * A session started while the modem's engine is still coming up after boot
 * is accepted but never reports. Start it again when it stays silent.
 */
void LocClient::watchdog() {
    if (!mClient || !mWantSession) return;
    gint64 now = g_get_monotonic_time();
    gint64 last = std::max(mLastReport, mStartedAt);
    if (now - last > 20 * G_USEC_PER_SEC) {
        LOG(WARNING) << "no reports for " << (now - last) / G_USEC_PER_SEC << " s, restarting the session";
        mStartedAt = now;
        doStop([this] {
            if (mWantSession) doStart();
        });
    }
}

void LocClient::connect() {
    if (!mBus) {
        qrtr_bus_new(1000, nullptr,
                     [](GObject*, GAsyncResult* res, gpointer ud) {
                         auto* self = static_cast<LocClient*>(ud);
                         g_autoptr(GError) err = nullptr;
                         self->mBus = qrtr_bus_new_finish(res, &err);
                         if (!self->mBus) {
                             LOG(ERROR) << "QRTR bus: " << err->message;
                             self->reconnectLater();
                             return;
                         }
                         self->connect();
                     },
                     this);
        return;
    }
    qrtr_bus_wait_for_node(
            mBus, kModemNode, 30000, nullptr,
            [](GObject*, GAsyncResult* res, gpointer ud) {
                auto* self = static_cast<LocClient*>(ud);
                g_autoptr(GError) err = nullptr;
                g_autoptr(QrtrNode) node = qrtr_bus_wait_for_node_finish(self->mBus, res, &err);
                if (!node) {
                    LOG(WARNING) << "modem node: " << err->message;
                    self->reconnectLater();
                    return;
                }
                qmi_device_new_from_node(
                        node, nullptr,
                        [](GObject*, GAsyncResult* res, gpointer ud) {
                            auto* self = static_cast<LocClient*>(ud);
                            g_autoptr(GError) err = nullptr;
                            self->mDevice = qmi_device_new_from_node_finish(res, &err);
                            if (!self->mDevice) {
                                LOG(ERROR) << "QmiDevice: " << err->message;
                                self->reconnectLater();
                                return;
                            }
                            qmi_device_open(
                                    self->mDevice, QMI_DEVICE_OPEN_FLAGS_NONE, 15, nullptr,
                                    [](GObject*, GAsyncResult* res, gpointer ud) {
                                        auto* self = static_cast<LocClient*>(ud);
                                        g_autoptr(GError) err = nullptr;
                                        if (!qmi_device_open_finish(self->mDevice, res, &err)) {
                                            LOG(ERROR) << "open: " << err->message;
                                            self->reconnectLater();
                                            return;
                                        }
                                        qmi_device_allocate_client(
                                                self->mDevice, QMI_SERVICE_LOC, QMI_CID_NONE, 10,
                                                nullptr,
                                                [](GObject*, GAsyncResult* res, gpointer ud) {
                                                    auto* self = static_cast<LocClient*>(ud);
                                                    g_autoptr(GError) err = nullptr;
                                                    QmiClient* c = qmi_device_allocate_client_finish(
                                                            self->mDevice, res, &err);
                                                    if (!c) {
                                                        LOG(ERROR) << "LOC client: " << err->message;
                                                        self->reconnectLater();
                                                        return;
                                                    }
                                                    self->mClient = QMI_CLIENT_LOC(c);
                                                    self->connected();
                                                },
                                                self);
                                    },
                                    self);
                        },
                        self);
            },
            this);
}

void LocClient::connected() {
    LOG(INFO) << "LOC service connected";
    g_signal_connect(mClient, "position-report", G_CALLBACK(onPositionReport), this);
    g_signal_connect(mClient, "gnss-sv-info", G_CALLBACK(onSvInfo), this);
    g_signal_connect(mClient, "nmea", G_CALLBACK(onNmeaInd), this);
    g_signal_connect(mClient, "engine-state", G_CALLBACK(onEngineStateInd), this);
    g_signal_connect(mClient, "inject-time-request", G_CALLBACK(onTimeRequestInd), this);
    g_signal_connect(mClient, "inject-position-request", G_CALLBACK(onPositionRequestInd), this);
    g_signal_connect(mClient, "inject-predicted-orbits-request", G_CALLBACK(onOrbitsRequestInd),
                     this);
    g_signal_connect(mClient, "inject-predicted-orbits-data", G_CALLBACK(onOrbitPartInd), this);
    unlockEngine();
    registerEvents();
    if (mWantSession) doStart();
    if (!mOrbits.empty() && mOrbitNext == 0) sendOrbitPart();
}

/*
 * The GNSS HAL of the older kernel locks the engine when the location is
 * turned off, and the modem keeps the lock in its settings. While it is
 * there, it refuses the sessions and the predicted orbits.
 */
void LocClient::unlockEngine() {
    g_autoptr(QmiMessageLocSetEngineLockInput) in = qmi_message_loc_set_engine_lock_input_new();
    qmi_message_loc_set_engine_lock_input_set_lock_type(in, QMI_LOC_LOCK_TYPE_NONE, nullptr);
    qmi_client_loc_set_engine_lock(
            mClient, in, 10, nullptr,
            [](GObject* obj, GAsyncResult* res, gpointer) {
                g_autoptr(GError) err = nullptr;
                g_autoptr(QmiMessageLocSetEngineLockOutput) out =
                        qmi_client_loc_set_engine_lock_finish(QMI_CLIENT_LOC(obj), res, &err);
                if (!out || !qmi_message_loc_set_engine_lock_output_get_result(out, &err))
                    LOG(ERROR) << "unlock the engine: " << err->message;
            },
            this);
}

void LocClient::registerEvents() {
    g_autoptr(QmiMessageLocRegisterEventsInput) in = qmi_message_loc_register_events_input_new();
    qmi_message_loc_register_events_input_set_event_registration_mask(
            in,
            (QmiLocEventRegistrationFlag)(QMI_LOC_EVENT_REGISTRATION_FLAG_POSITION_REPORT |
                                          QMI_LOC_EVENT_REGISTRATION_FLAG_GNSS_SATELLITE_INFO |
                                          QMI_LOC_EVENT_REGISTRATION_FLAG_NMEA |
                                          QMI_LOC_EVENT_REGISTRATION_FLAG_ENGINE_STATE |
                                          QMI_LOC_EVENT_REGISTRATION_FLAG_INJECT_TIME_REQUEST |
                                          QMI_LOC_EVENT_REGISTRATION_FLAG_INJECT_POSITION_REQUEST |
                                          QMI_LOC_EVENT_REGISTRATION_FLAG_INJECT_PREDICTED_ORBITS_REQUEST),
            nullptr);
    qmi_client_loc_register_events(
            mClient, in, 10, nullptr,
            [](GObject* obj, GAsyncResult* res, gpointer) {
                g_autoptr(GError) err = nullptr;
                g_autoptr(QmiMessageLocRegisterEventsOutput) out =
                        qmi_client_loc_register_events_finish(QMI_CLIENT_LOC(obj), res, &err);
                if (!out || !qmi_message_loc_register_events_output_get_result(out, &err))
                    LOG(ERROR) << "register events: " << err->message;
            },
            this);
}

void LocClient::startSession(uint32_t intervalMs) {
    post([this, intervalMs] {
        mWantSession = true;
        mIntervalMs = intervalMs < 1000 ? 1000 : intervalMs;
        if (mClient) doStart();
    });
}

void LocClient::doStart() {
    mStartedAt = g_get_monotonic_time();
    g_autoptr(QmiMessageLocStartInput) in = qmi_message_loc_start_input_new();
    qmi_message_loc_start_input_set_session_id(in, 1, nullptr);
    qmi_message_loc_start_input_set_intermediate_report_state(
            in, QMI_LOC_INTERMEDIATE_REPORT_STATE_DISABLE, nullptr);
    qmi_message_loc_start_input_set_minimum_interval_between_position_reports(in, mIntervalMs,
                                                                              nullptr);
    qmi_message_loc_start_input_set_fix_recurrence_type(
            in, QMI_LOC_FIX_RECURRENCE_TYPE_REQUEST_PERIODIC_FIXES, nullptr);
    qmi_client_loc_start(
            mClient, in, 10, nullptr,
            [](GObject* obj, GAsyncResult* res, gpointer) {
                g_autoptr(GError) err = nullptr;
                g_autoptr(QmiMessageLocStartOutput) out =
                        qmi_client_loc_start_finish(QMI_CLIENT_LOC(obj), res, &err);
                if (!out || !qmi_message_loc_start_output_get_result(out, &err))
                    LOG(ERROR) << "start: " << err->message;
                else
                    LOG(INFO) << "session started";
            },
            this);
}

void LocClient::stopSession() {
    post([this] {
        mWantSession = false;
        if (mClient) doStop(nullptr);
    });
}

void LocClient::doStop(std::function<void()> then) {
    g_autoptr(QmiMessageLocStopInput) in = qmi_message_loc_stop_input_new();
    qmi_message_loc_stop_input_set_session_id(in, 1, nullptr);
    qmi_client_loc_stop(
            mClient, in, 10, nullptr,
            [](GObject* obj, GAsyncResult* res, gpointer ud) {
                auto* then = static_cast<std::function<void()>*>(ud);
                g_autoptr(GError) err = nullptr;
                g_autoptr(QmiMessageLocStopOutput) out =
                        qmi_client_loc_stop_finish(QMI_CLIENT_LOC(obj), res, &err);
                if (!out || !qmi_message_loc_stop_output_get_result(out, &err))
                    LOG(ERROR) << "stop: " << err->message;
                if (*then) (*then)();
                delete then;
            },
            new std::function<void()>(std::move(then)));
}

void LocClient::injectTime(uint64_t utcMs, uint32_t uncertaintyMs) {
    post([this, utcMs, uncertaintyMs] {
        if (!mClient) return;
        g_autoptr(QmiMessageLocInjectUtcTimeInput) in = qmi_message_loc_inject_utc_time_input_new();
        qmi_message_loc_inject_utc_time_input_set_utc_time(in, utcMs, nullptr);
        qmi_message_loc_inject_utc_time_input_set_time_uncertainty(in, uncertaintyMs, nullptr);
        qmi_client_loc_inject_utc_time(
                mClient, in, 10, nullptr,
                [](GObject* obj, GAsyncResult* res, gpointer) {
                    g_autoptr(GError) err = nullptr;
                    g_autoptr(QmiMessageLocInjectUtcTimeOutput) out =
                            qmi_client_loc_inject_utc_time_finish(QMI_CLIENT_LOC(obj), res, &err);
                    if (!out || !qmi_message_loc_inject_utc_time_output_get_result(out, &err))
                        LOG(WARNING) << "inject time: " << err->message;
                },
                this);
    });
}

void LocClient::injectPosition(double lat, double lon, float accuracyM, uint64_t utcMs) {
    post([this, lat, lon, accuracyM, utcMs] {
        if (!mClient) return;
        g_autoptr(QmiMessageLocInjectPositionInput) in = qmi_message_loc_inject_position_input_new();
        qmi_message_loc_inject_position_input_set_latitude(in, lat, nullptr);
        qmi_message_loc_inject_position_input_set_longitude(in, lon, nullptr);
        /* Android accuracy is the 68% radius */
        qmi_message_loc_inject_position_input_set_horizontal_uncertainty_circular(in, accuracyM,
                                                                                 nullptr);
        qmi_message_loc_inject_position_input_set_horizontal_confidence(in, 68, nullptr);
        if (utcMs) qmi_message_loc_inject_position_input_set_utc_timestamp(in, utcMs, nullptr);
        qmi_client_loc_inject_position(
                mClient, in, 10, nullptr,
                [](GObject* obj, GAsyncResult* res, gpointer) {
                    g_autoptr(GError) err = nullptr;
                    g_autoptr(QmiMessageLocInjectPositionOutput) out =
                            qmi_client_loc_inject_position_finish(QMI_CLIENT_LOC(obj), res, &err);
                    if (!out || !qmi_message_loc_inject_position_output_get_result(out, &err))
                        LOG(WARNING) << "inject position: " << err->message;
                },
                this);
    });
}

void LocClient::deleteAidingData(bool all) {
    if (!all) return;
    post([this] {
        if (!mClient) return;
        g_autoptr(QmiMessageLocDeleteAssistanceDataInput) in =
                qmi_message_loc_delete_assistance_data_input_new();
        qmi_message_loc_delete_assistance_data_input_set_delete_all(in, TRUE, nullptr);
        qmi_client_loc_delete_assistance_data(
                mClient, in, 10, nullptr,
                [](GObject* obj, GAsyncResult* res, gpointer) {
                    g_autoptr(GError) err = nullptr;
                    g_autoptr(QmiMessageLocDeleteAssistanceDataOutput) out =
                            qmi_client_loc_delete_assistance_data_finish(QMI_CLIENT_LOC(obj), res,
                                                                         &err);
                    if (!out ||
                        !qmi_message_loc_delete_assistance_data_output_get_result(out, &err))
                        LOG(WARNING) << "delete aiding data: " << err->message;
                },
                this);
    });
}

void LocClient::injectPredictedOrbits(std::vector<uint8_t> data) {
    post([this, data = std::move(data)]() mutable {
        if (data.empty()) return;
        mOrbits = std::move(data);
        mOrbitParts = (mOrbits.size() + kOrbitPartSize - 1) / kOrbitPartSize;
        mOrbitNext = 0;
        LOG(INFO) << "injecting " << mOrbits.size() << " bytes of XTRA in " << mOrbitParts
                  << " parts";
        if (mClient) sendOrbitPart();
    });
}

/* One part at a time: the next goes out on the indication for this one */
void LocClient::sendOrbitPart() {
    if (mOrbitNext >= mOrbitParts) return;
    size_t off = size_t(mOrbitNext) * kOrbitPartSize;
    size_t len = std::min<size_t>(kOrbitPartSize, mOrbits.size() - off);
    GArray* part = g_array_sized_new(FALSE, FALSE, 1, len);
    g_array_append_vals(part, mOrbits.data() + off, len);

    g_autoptr(QmiMessageLocInjectPredictedOrbitsDataInput) in =
            qmi_message_loc_inject_predicted_orbits_data_input_new();
    qmi_message_loc_inject_predicted_orbits_data_input_set_total_size(in, mOrbits.size(), nullptr);
    qmi_message_loc_inject_predicted_orbits_data_input_set_total_parts(in, mOrbitParts, nullptr);
    qmi_message_loc_inject_predicted_orbits_data_input_set_part_number(in, mOrbitNext + 1,
                                                                      nullptr);
    qmi_message_loc_inject_predicted_orbits_data_input_set_part_data(in, part, nullptr);
    qmi_message_loc_inject_predicted_orbits_data_input_set_format_type(
            in, QMI_LOC_PREDICTED_ORBITS_DATA_FORMAT_XTRA, nullptr);
    g_array_unref(part);
    qmi_client_loc_inject_predicted_orbits_data(
            mClient, in, 10, nullptr,
            [](GObject* obj, GAsyncResult* res, gpointer ud) {
                auto* self = static_cast<LocClient*>(ud);
                g_autoptr(GError) err = nullptr;
                g_autoptr(QmiMessageLocInjectPredictedOrbitsDataOutput) out =
                        qmi_client_loc_inject_predicted_orbits_data_finish(QMI_CLIENT_LOC(obj),
                                                                           res, &err);
                if (!out ||
                    !qmi_message_loc_inject_predicted_orbits_data_output_get_result(out, &err)) {
                    LOG(ERROR) << "XTRA part " << self->mOrbitNext + 1 << ": " << err->message;
                    self->orbitsFailed();
                }
            },
            this);
}

void LocClient::onOrbitPartInd(QmiClientLoc*, QmiIndicationLocInjectPredictedOrbitsDataOutput* out,
                               gpointer ud) {
    auto* self = static_cast<LocClient*>(ud);
    QmiLocIndicationStatus status = QMI_LOC_INDICATION_STATUS_GENERAL_FAILURE;
    qmi_indication_loc_inject_predicted_orbits_data_output_get_indication_status(out, &status,
                                                                                nullptr);
    if (self->mOrbits.empty()) return;
    if (status != QMI_LOC_INDICATION_STATUS_SUCCESS) {
        LOG(ERROR) << "XTRA part " << self->mOrbitNext + 1 << " refused: " << status;
        self->orbitsFailed();
        return;
    }
    if (++self->mOrbitNext >= self->mOrbitParts) {
        LOG(INFO) << "XTRA injected";
        self->mOrbitRetries = 0;
        self->mOrbits.clear();
        self->mOrbitParts = self->mOrbitNext = 0;
        return;
    }
    self->sendOrbitPart();
}

/*
 * The XTRA servers do not all serve the same file and the modem refuses
 * some of them; ask the framework for another download, which goes to the
 * next server.
 */
void LocClient::orbitsFailed() {
    mOrbits.clear();
    mOrbitParts = mOrbitNext = 0;
    if (++mOrbitRetries > 3) {
        mOrbitRetries = 0;
        return;
    }
    GSource* src = g_timeout_source_new_seconds(5);
    g_source_set_callback(
            src, [](gpointer ud) -> gboolean {
                static_cast<LocClient*>(ud)->mListener->onPredictedOrbitsRequest();
                return G_SOURCE_REMOVE;
            },
            this, nullptr);
    g_source_attach(src, mContext);
    g_source_unref(src);
}

static GnssConstellationType constellationOf(QmiLocSystem system) {
    switch (system) {
        case QMI_LOC_SYSTEM_GPS: return GnssConstellationType::GPS;
        case QMI_LOC_SYSTEM_GALILEO: return GnssConstellationType::GALILEO;
        case QMI_LOC_SYSTEM_SBAS: return GnssConstellationType::SBAS;
        case QMI_LOC_SYSTEM_COMPASS: return GnssConstellationType::BEIDOU;
        case QMI_LOC_SYSTEM_GLONASS: return GnssConstellationType::GLONASS;
        default: return GnssConstellationType::UNKNOWN;
    }
}

/*
 * QMI LOC satellite numbers (GPS 1-32, SBAS 33-64, GLONASS 65-96, QZSS
 * 193-197, BeiDou 201-237, Galileo 301-336) to Android's per-constellation
 * svid (SBAS PRN 120-158, GLONASS slot 1-24, BeiDou/Galileo PRN).
 */
static void mapSv(uint16_t qmiId, GnssConstellationType* c, int* svid) {
    if (qmiId >= 1 && qmiId <= 32) {
        *c = GnssConstellationType::GPS; *svid = qmiId;
    } else if (qmiId >= 33 && qmiId <= 64) {
        *c = GnssConstellationType::SBAS; *svid = qmiId + 87;
    } else if (qmiId >= 65 && qmiId <= 96) {
        *c = GnssConstellationType::GLONASS; *svid = qmiId - 64;
    } else if (qmiId >= 193 && qmiId <= 200) {
        *c = GnssConstellationType::QZSS; *svid = qmiId;
    } else if (qmiId >= 201 && qmiId <= 263) {
        *c = GnssConstellationType::BEIDOU; *svid = qmiId - 200;
    } else if (qmiId >= 301 && qmiId <= 336) {
        *c = GnssConstellationType::GALILEO; *svid = qmiId - 300;
    } else {
        *c = GnssConstellationType::UNKNOWN; *svid = qmiId;
    }
}

void LocClient::onSvInfo(QmiClientLoc*, QmiIndicationLocGnssSvInfoOutput* out, gpointer ud) {
    auto* self = static_cast<LocClient*>(ud);
    self->mLastReport = g_get_monotonic_time();
    GArray* list = nullptr;
    if (!qmi_indication_loc_gnss_sv_info_output_get_list(out, &list, nullptr) || !list) {
        self->mListener->onSatellites({});
        return;
    }
    std::vector<Satellite> sats;
    if (WOULD_LOG(VERBOSE)) {
        std::string d;
        for (guint i = 0; i < list->len; i++) {
            auto& e = g_array_index(list, QmiIndicationLocGnssSvInfoOutputListElement, i);
            d += " " + std::to_string(e.gnss_satellite_id) + "/" +
                 std::to_string(int(e.signal_to_noise_ratio_bhz)) + "/" +
                 std::to_string(int(e.satellite_status)) + "/" +
                 std::to_string(e.valid_information);
        }
        LOG(VERBOSE) << "sv info:" << d;
    }
    for (guint i = 0; i < list->len; i++) {
        auto& e = g_array_index(list, QmiIndicationLocGnssSvInfoOutputListElement, i);
        if (!(e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_GNSS_SATELLITE_ID))
            continue;
        Satellite s;
        GnssConstellationType c;
        mapSv(e.gnss_satellite_id, &c, &s.svid);
        if (e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_SYSTEM &&
            c != GnssConstellationType::QZSS && constellationOf(e.system) != GnssConstellationType::UNKNOWN)
            c = constellationOf(e.system);
        s.constellation = int(c);
        if (e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_SIGNAL_TO_NOISE_RATIO)
            s.cn0 = e.signal_to_noise_ratio_bhz;
        if (e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_ELEVATION)
            s.elevation = e.elevation_degrees;
        if (e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_AZIMUTH)
            s.azimuth = e.azimuth_degrees;
        if (e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_PROCESS_STATUS)
            s.tracking = e.satellite_status == QMI_LOC_SATELLITE_STATUS_TRACKING;
        if (e.valid_information & QMI_LOC_SATELLITE_VALID_INFORMATION_SATELLITE_INFO_MASK) {
            s.hasEphemeris = e.navigation_data == QMI_LOC_NAVIGATION_DATA_HAS_EPHEMERIS;
            s.hasAlmanac = e.navigation_data == QMI_LOC_NAVIGATION_DATA_HAS_ALMANAC;
        }
        for (uint16_t used : self->mUsedSvs)
            if (used == e.gnss_satellite_id) s.usedInFix = true;
        sats.push_back(s);
    }
    self->mListener->onSatellites(sats);
}

void LocClient::onPositionReport(QmiClientLoc*, QmiIndicationLocPositionReportOutput* out,
                                 gpointer ud) {
    auto* self = static_cast<LocClient*>(ud);
    self->mLastReport = g_get_monotonic_time();
    QmiLocSessionStatus status;
    if (!qmi_indication_loc_position_report_output_get_session_status(out, &status, nullptr))
        return;

    GArray* used = nullptr;
    self->mUsedSvs.clear();
    if (qmi_indication_loc_position_report_output_get_satellites_used(out, &used, nullptr) && used)
        for (guint i = 0; i < used->len; i++) self->mUsedSvs.push_back(g_array_index(used, guint16, i));

    if (status != QMI_LOC_SESSION_STATUS_SUCCESS) {
        LOG(VERBOSE) << "position report status " << status;
        return;
    }
    Fix fix;
    if (!qmi_indication_loc_position_report_output_get_latitude(out, &fix.latitude, nullptr) ||
        !qmi_indication_loc_position_report_output_get_longitude(out, &fix.longitude, nullptr))
        return;
    gfloat f;
    if (qmi_indication_loc_position_report_output_get_altitude_from_ellipsoid(out, &f, nullptr)) {
        fix.hasAltitude = true;
        fix.altitude = f;
    }
    if (qmi_indication_loc_position_report_output_get_horizontal_speed(out, &f, nullptr)) {
        fix.hasSpeed = true;
        fix.speed = f;
    }
    if (qmi_indication_loc_position_report_output_get_speed_uncertainty(out, &f, nullptr)) {
        fix.hasSpeedAccuracy = true;
        fix.speedAccuracy = f;
    }
    if (qmi_indication_loc_position_report_output_get_heading(out, &f, nullptr)) {
        fix.hasBearing = true;
        fix.bearing = f;
    }
    if (qmi_indication_loc_position_report_output_get_heading_uncertainty(out, &f, nullptr)) {
        fix.hasBearingAccuracy = true;
        fix.bearingAccuracy = f;
    }
    if (qmi_indication_loc_position_report_output_get_horizontal_uncertainty_circular(out, &f,
                                                                                      nullptr)) {
        fix.hasHorizontalAccuracy = true;
        fix.horizontalAccuracy = f;
    }
    if (qmi_indication_loc_position_report_output_get_vertical_uncertainty(out, &f, nullptr)) {
        fix.hasVerticalAccuracy = true;
        fix.verticalAccuracy = f;
    }
    guint64 utc;
    if (qmi_indication_loc_position_report_output_get_utc_timestamp(out, &utc, nullptr))
        fix.utcMs = int64_t(utc);
    self->mListener->onFix(fix);
}

void LocClient::onNmeaInd(QmiClientLoc*, QmiIndicationLocNmeaOutput* out, gpointer ud) {
    const gchar* s = nullptr;
    if (qmi_indication_loc_nmea_output_get_nmea_string(out, &s, nullptr) && s)
        static_cast<LocClient*>(ud)->mListener->onNmea(s);
}

void LocClient::onEngineStateInd(QmiClientLoc*, QmiIndicationLocEngineStateOutput* out,
                                 gpointer ud) {
    QmiLocEngineState state;
    if (qmi_indication_loc_engine_state_output_get_engine_state(out, &state, nullptr)) {
        LOG(INFO) << "engine " << (state == QMI_LOC_ENGINE_STATE_ON ? "on" : "off");
        static_cast<LocClient*>(ud)->mListener->onEngineState(state == QMI_LOC_ENGINE_STATE_ON);
    }
}

void LocClient::onTimeRequestInd(QmiClientLoc*, QmiIndicationLocInjectTimeRequestOutput*,
                                 gpointer ud) {
    LOG(INFO) << "modem requests time";
    static_cast<LocClient*>(ud)->mListener->onTimeRequest();
}

void LocClient::onPositionRequestInd(QmiClientLoc*, QmiIndicationLocInjectPositionRequestOutput*,
                                     gpointer ud) {
    static_cast<LocClient*>(ud)->mListener->onPositionRequest();
}

void LocClient::onOrbitsRequestInd(QmiClientLoc*,
                                   QmiIndicationLocInjectPredictedOrbitsRequestOutput*,
                                   gpointer ud) {
    static_cast<LocClient*>(ud)->mListener->onPredictedOrbitsRequest();
}

}  // namespace msm8994::gnss
