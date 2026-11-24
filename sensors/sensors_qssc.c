/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sensors HAL for Qualcomm Snapdragon Sensor Core v1 (MSM8994 ADSP).
 *
 * Like the stock HAL, the sensors run on the ADSP:
 *  - the physical sensors (and their uncalibrated variants) through the
 *    Sensor Manager (SMGR) buffering service, which samples, calibrates and
 *    batches on the DSP;
 *  - rotation vectors, orientation, gravity, linear acceleration, steps,
 *    significant motion and tilt through the SAM algorithm services.
 * Every sensor except the one-shot/wake-only ones is also offered as a
 * wake-up variant: its reports are sent while the AP sleeps (and wake it),
 * where the non-wake-up variant's are held by the DSP until it is awake.
 * The registry the DSP configures itself from is served by sns-reg. Message
 * layouts come from sns_qmi.h, generated from the QMI IDL tables of the
 * stock libsensor1.
 */
#define LOG_TAG "sensors.qssc"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#include <hardware/hardware.h>
#include <hardware/sensors.h>
#include <linux/qrtr.h>
#include <log/log.h>

#include "sns_qmi.h"

#define Q16		65536.0f
#define DSP_HZ		32768
#define GAUSS_TO_UT	100.0f
#define SMGR_FIFO	100	/* samples per SMGR buffering indication */
#define PROX_NEAR_RAW	400	/* raw TMD2772 count: ~120-150 open, 750-1023 covered */

/* ---------------------------------------------------------------- QMI client */

enum svc { S_SMGR, S_TIME, S_PED, S_SMD, S_RV, S_GRV, S_ORI, S_GRAV, S_TILT, S_COUNT };

struct qclient {
	const char *name;
	uint32_t svc, vers, inst;
	int sock;
	uint32_t node, port;
	bool up;
	pthread_t thread;
	pthread_mutex_t lock;
	pthread_mutex_t req_lock;	/* one outstanding request per client */
	pthread_cond_t cond;
	unsigned txn;
	/* outstanding request */
	unsigned want_txn, want_msg;
	void *resp;
	struct qmi_elem_info *resp_ei;
	int resp_ret;
	bool resp_done;
	void (*ind)(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt);
	/* SAM attributes (0x24) */
	uint32_t min_report_q16, max_report_q16, max_batch, power_q16;
};

static struct qclient qc[S_COUNT] = {
	[S_SMGR] = { .name = "smgr", .svc = SMGR_SVC_ID, .vers = 1, .inst = 50 },
	[S_TIME] = { .name = "time2", .svc = TIME2_SVC_ID, .vers = 2, .inst = 10 },
	[S_PED]  = { .name = "ped", .svc = PED_SVC_ID, .vers = 1, .inst = 50 },
	[S_SMD]  = { .name = "smd", .svc = SMD_SVC_ID, .vers = 1, .inst = 50 },
	[S_RV]   = { .name = "rv", .svc = RV_SVC_ID, .vers = 1, .inst = 50 },
	[S_GRV]  = { .name = "grv", .svc = GRV_SVC_ID, .vers = 1, .inst = 50 },
	[S_ORI]  = { .name = "orientation", .svc = ORI_SVC_ID, .vers = 1, .inst = 50 },
	[S_GRAV] = { .name = "gravity", .svc = GRAV_SVC_ID, .vers = 1, .inst = 50 },
	[S_TILT] = { .name = "tilt", .svc = TILT_SVC_ID, .vers = 1, .inst = 50 },
};

static void service_reset(int s);

static int qc_find(struct qclient *c, int tries)
{
	char buf[256];
	struct sockaddr_qrtr sq;
	socklen_t sl;
	struct qrtr_packet pkt;

	if (qrtr_new_lookup(c->sock, c->svc, c->vers, c->inst) < 0)
		return -errno;
	for (int i = 0; i < tries; i++) {
		if (qrtr_poll(c->sock, 100) <= 0)
			continue;
		sl = sizeof(sq);
		int n = recvfrom(c->sock, buf, sizeof(buf), 0, (void *)&sq, &sl);
		if (n <= 0 || qrtr_decode(&pkt, buf, n, &sq) < 0)
			continue;
		if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == c->svc && pkt.node) {
			/* keep the lookup: it also tells when the service goes away and comes back */
			c->node = pkt.node;
			c->port = pkt.port;
			c->up = true;
			ALOGI("%s: service %#x at %u:%u", c->name, c->svc, c->node, c->port);
			return 0;
		}
	}
	qrtr_remove_lookup(c->sock, c->svc, c->vers, c->inst);
	return -ENOENT;
}

static void *qc_reader(void *arg)
{
	struct qclient *c = arg;
	static __thread char buf[8192];
	struct sockaddr_qrtr sq;
	socklen_t sl;
	struct qrtr_packet pkt;
	unsigned id, txn;

	for (;;) {
		/* the socket is non-blocking */
		struct pollfd pfd = { .fd = c->sock, .events = POLLIN };
		if (poll(&pfd, 1, -1) < 0)
			continue;
		sl = sizeof(sq);
		int n = recvfrom(c->sock, buf, sizeof(buf), 0, (void *)&sq, &sl);
		if (n < 0) {
			if (errno != EINTR && errno != EAGAIN) {
				ALOGE("%s: recv: %s", c->name, strerror(errno));
				usleep(100000);
			}
			continue;
		}
		if (qrtr_decode(&pkt, buf, n, &sq) < 0)
			continue;
		if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.service == c->svc && pkt.node == c->node &&
		    pkt.port == c->port) {
			/* the ADSP restarted: wait for the service to come back */
			ALOGE("%s: service went away", c->name);
			c->up = false;
			continue;
		}
		if (pkt.type == QRTR_TYPE_NEW_SERVER && !c->up && pkt.service == c->svc && pkt.node) {
			c->node = pkt.node;
			c->port = pkt.port;
			c->up = true;
			ALOGI("%s: service back at %u:%u", c->name, c->node, c->port);
			service_reset(c - qc);
			continue;
		}
		if (pkt.type != QRTR_TYPE_DATA || qmi_decode_header(&pkt, &id) < 0)
			continue;
		uint8_t type = ((uint8_t *)pkt.data)[0];
		if (type == QMI_INDICATION) {
			if (c->ind)
				c->ind(c, id, &pkt);
			continue;
		}
		if (type != QMI_RESPONSE)
			continue;
		pthread_mutex_lock(&c->lock);
		if (c->resp && id == c->want_msg) {
			int r = qmi_decode_message(c->resp, &txn, &pkt, QMI_RESPONSE, id, c->resp_ei);
			if (r < 0 || txn == c->want_txn) {
				c->resp_ret = r < 0 ? r : 0;
				c->resp_done = true;
				pthread_cond_broadcast(&c->cond);
			}
		}
		pthread_mutex_unlock(&c->lock);
	}
	return NULL;
}

/* Send a request and wait for its response (the common result is checked by the caller). */
static int qc_request(struct qclient *c, unsigned msgid, const void *req, struct qmi_elem_info *req_ei,
		      void *resp, struct qmi_elem_info *resp_ei)
{
	static struct qmi_elem_info empty_ei[] = { { QMI_EOTI } };
	char buf[2048];
	struct qrtr_packet pkt = { .data = buf, .data_len = sizeof(buf) };
	struct timespec ts;
	int ret;

	if (!c->up)
		return -ENOTCONN;
	pthread_mutex_lock(&c->req_lock);
	pthread_mutex_lock(&c->lock);
	unsigned t = ++c->txn & 0xffff;
	if (!t)
		t = ++c->txn & 0xffff;
	c->want_txn = t;
	c->want_msg = msgid;
	c->resp = resp;
	c->resp_ei = resp_ei;
	c->resp_done = false;
	pthread_mutex_unlock(&c->lock);

	ssize_t len = qmi_encode_message(&pkt, QMI_REQUEST, msgid, t, req, req_ei ? req_ei : empty_ei);
	if (len < 0) {
		ret = len;
		goto out;
	}
	if (qrtr_sendto(c->sock, c->node, c->port, pkt.data, len) < 0) {
		ret = -errno;
		goto out;
	}
	clock_gettime(CLOCK_REALTIME, &ts);
	ts.tv_sec += 3;
	pthread_mutex_lock(&c->lock);
	while (!c->resp_done) {
		if (pthread_cond_timedwait(&c->cond, &c->lock, &ts) == ETIMEDOUT)
			break;
	}
	ret = c->resp_done ? c->resp_ret : -ETIMEDOUT;
	c->resp = NULL;
	pthread_mutex_unlock(&c->lock);
out:
	pthread_mutex_unlock(&c->req_lock);
	if (ret)
		ALOGE("%s: request %#x failed: %d", c->name, msgid, ret);
	return ret;
}

static int qc_start(struct qclient *c, int tries)
{
	pthread_mutex_init(&c->lock, NULL);
	pthread_mutex_init(&c->req_lock, NULL);
	pthread_cond_init(&c->cond, NULL);
	c->sock = qrtr_open(0);
	if (c->sock < 0)
		return -errno;
	int ret = qc_find(c, tries);
	if (ret) {
		ALOGE("%s: service %#x not found", c->name, c->svc);
		close(c->sock);
		c->sock = -1;
		return ret;
	}
	return pthread_create(&c->thread, NULL, qc_reader, c);
}

/* ---------------------------------------------------------------- event queue */

#define QLEN 4096
static sensors_event_t queue[QLEN];
static unsigned qhead, qtail;
static pthread_mutex_t qlock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t qcond = PTHREAD_COND_INITIALIZER;

static void push(const sensors_event_t *ev)
{
	pthread_mutex_lock(&qlock);
	if (((qtail + 1) % QLEN) == qhead) {
		qhead = (qhead + 1) % QLEN;	/* drop the oldest */
		ALOGW("event queue overflow");
	}
	queue[qtail] = *ev;
	qtail = (qtail + 1) % QLEN;
	pthread_cond_signal(&qcond);
	pthread_mutex_unlock(&qlock);
}

static void push_meta(int handle)
{
	sensors_event_t ev = {
		.version = META_DATA_VERSION,
		.type = SENSOR_TYPE_META_DATA,
		.meta_data = { .what = META_DATA_FLUSH_COMPLETE, .sensor = handle },
	};
	push(&ev);
}

/* ---------------------------------------------------------------- time */

static pthread_mutex_t tlock = PTHREAD_MUTEX_INITIALIZER;
static int64_t t_offset_ns;	/* boottime_ns - ticks_ns, for ticks unwrapped below */
static uint64_t t_last_ticks;	/* last unwrapped tick count seen */

static int64_t boottime_ns(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_BOOTTIME, &ts);
	return ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

/* Unwrap a 32-bit DSP tick value close to the last one seen. */
static uint64_t unwrap(uint32_t t)
{
	uint64_t base = t_last_ticks & ~0xffffffffULL;
	uint64_t v = base | t;
	if (v + 0x80000000ULL < t_last_ticks)
		v += 0x100000000ULL;
	else if (v > t_last_ticks + 0x80000000ULL && v >= 0x100000000ULL)
		v -= 0x100000000ULL;
	return v;
}

static int64_t ticks_ns(uint64_t t)
{
	return (int64_t)(t * 1000000000ULL / DSP_HZ);
}

static void time_sync(bool restart)
{
	static struct time2_req_02 rq;
	static struct time2_resp_02 rs;
	int64_t a = boottime_ns();
	if (qc_request(&qc[S_TIME], 2, &rq, time2_req_02_ei, &rs, time2_resp_02_ei) || !rs.tlv10_valid)
		return;
	int64_t b = boottime_ns();
	pthread_mutex_lock(&tlock);
	if (restart)
		t_last_ticks = 0;	/* the DSP clock started again from zero */
	uint64_t t = unwrap(rs.tlv10);
	t_last_ticks = t;
	t_offset_ns = (a + b) / 2 - ticks_ns(t);
	pthread_mutex_unlock(&tlock);
}

/* Re-sync every 30 s; the DSP clock and the AP clock drift slowly apart. */
static void *time_thread(void *arg)
{
	(void)arg;
	for (;;) {
		sleep(30);
		time_sync(false);
	}
	return NULL;
}

static int64_t dsp_to_boottime(uint32_t ticks)
{
	pthread_mutex_lock(&tlock);
	uint64_t t = unwrap(ticks);
	if (t > t_last_ticks)
		t_last_ticks = t;
	int64_t ns = ticks_ns(t) + t_offset_ns;
	pthread_mutex_unlock(&tlock);
	return ns;
}

static float f32(uint32_t v)
{
	float f;
	memcpy(&f, &v, sizeof(f));
	return f;
}

/* ---------------------------------------------------------------- sensor table */

enum kind {
	K_ACCEL, K_GYRO, K_MAG, K_LIGHT, K_PROX, K_GYRO_UNCAL, K_MAG_UNCAL,
	K_RV, K_GRV, K_GMRV, K_ORIENT, K_GRAVITY, K_LINACC,
	K_STEP_DET, K_STEP_CNT, K_SMD, K_TILT, K_COUNT,
};

struct kdesc {
	const char *name, *vendor;
	int type;
	float range, res, power;
	int32_t min_delay, max_delay;	/* us */
	uint32_t mode;			/* SENSOR_FLAG_*_MODE */
	int svc;
	/* SMGR */
	uint8_t sid, dt;
	int max_hz;
	float scale;
	bool uncal;
	/* variants: 0 non-wake + wake, 1 wake only */
	bool wake_only;
};

static const struct kdesc kd[K_COUNT] = {
	[K_ACCEL] = { "LSM330 Accelerometer", "STMicroelectronics", SENSOR_TYPE_ACCELEROMETER, 39.2266f, 0.0012f, 0.28f,
		      5000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_SMGR, 0x00, 0, 200, 1.0f },
	[K_GYRO] = { "LSM330 Gyroscope", "STMicroelectronics", SENSOR_TYPE_GYROSCOPE, 34.906f, 0.0012f, 6.1f,
		     5000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_SMGR, 0x0a, 0, 200, 1.0f },
	[K_MAG] = { "MMC3416xPJ Magnetometer", "MEMSIC", SENSOR_TYPE_MAGNETIC_FIELD, 1600.0f, 0.05f, 0.7f,
		    20000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_SMGR, 0x14, 0, 50, GAUSS_TO_UT },
	[K_LIGHT] = { "TMD2772 Light", "ams", SENSOR_TYPE_LIGHT, 65535.0f, 0.01f, 0.11f,
		      0, 1000000, SENSOR_FLAG_ON_CHANGE_MODE, S_SMGR, 0x28, 1, 10, 1.0f },
	[K_PROX] = { "TMD2772 Proximity", "ams", SENSOR_TYPE_PROXIMITY, 5.0f, 5.0f, 12.7f,
		     0, 1000000, SENSOR_FLAG_ON_CHANGE_MODE, S_SMGR, 0x28, 0, 10, 1.0f },
	[K_GYRO_UNCAL] = { "LSM330 Gyroscope Uncalibrated", "STMicroelectronics", SENSOR_TYPE_GYROSCOPE_UNCALIBRATED,
			   34.906f, 0.0012f, 6.1f, 5000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_SMGR, 0x0a, 0, 200,
			   1.0f, true },
	[K_MAG_UNCAL] = { "MMC3416xPJ Magnetometer Uncalibrated", "MEMSIC", SENSOR_TYPE_MAGNETIC_FIELD_UNCALIBRATED,
			  1600.0f, 0.05f, 0.7f, 20000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_SMGR, 0x14, 0, 50,
			  GAUSS_TO_UT, true },
	[K_RV] = { "Rotation Vector", "Qualcomm", SENSOR_TYPE_ROTATION_VECTOR, 1.0f, 1.0f / 65536, 6.98f,
		   10000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_RV },
	[K_GRV] = { "Game Rotation Vector", "Qualcomm", SENSOR_TYPE_GAME_ROTATION_VECTOR, 1.0f, 1.0f / 65536, 6.38f,
		    10000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_GRV },
	[K_GMRV] = { "Geomagnetic Rotation Vector", "Qualcomm", SENSOR_TYPE_GEOMAGNETIC_ROTATION_VECTOR, 1.0f,
		     1.0f / 65536, 0.98f, 20000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_ORI },
	[K_ORIENT] = { "Orientation", "Qualcomm", SENSOR_TYPE_ORIENTATION, 360.0f, 0.1f, 0.98f,
		       20000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_ORI },
	[K_GRAVITY] = { "Gravity", "Qualcomm", SENSOR_TYPE_GRAVITY, 19.6133f, 0.0012f, 6.38f,
			10000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_GRAV },
	[K_LINACC] = { "Linear Acceleration", "Qualcomm", SENSOR_TYPE_LINEAR_ACCELERATION, 39.2266f, 0.0012f, 6.38f,
		       10000, 1000000, SENSOR_FLAG_CONTINUOUS_MODE, S_GRAV },
	[K_STEP_DET] = { "Step Detector", "Qualcomm", SENSOR_TYPE_STEP_DETECTOR, 1.0f, 1.0f, 0.3f,
			 0, 0, SENSOR_FLAG_SPECIAL_REPORTING_MODE, S_PED },
	[K_STEP_CNT] = { "Step Counter", "Qualcomm", SENSOR_TYPE_STEP_COUNTER, 4294967295.0f, 1.0f, 0.3f,
			 0, 0, SENSOR_FLAG_ON_CHANGE_MODE, S_PED },
	[K_SMD] = { "Significant Motion Detector", "Qualcomm", SENSOR_TYPE_SIGNIFICANT_MOTION, 1.0f, 1.0f, 0.3f,
		    -1, 0, SENSOR_FLAG_ONE_SHOT_MODE, S_SMD, .wake_only = true },
	[K_TILT] = { "Tilt Detector", "Qualcomm", SENSOR_TYPE_TILT_DETECTOR, 1.0f, 1.0f, 0.3f,
		     0, 0, SENSOR_FLAG_SPECIAL_REPORTING_MODE, S_TILT, .wake_only = true },
};

#define MAX_HANDLES	64

struct hstate {
	const struct kdesc *k;
	enum kind kind;
	bool wake;
	bool enabled;
	int64_t period_ns, latency_ns;
	int inst;		/* SAM instance, -1 if none */
	bool batching;		/* SAM batch request in force */
	float last;		/* on-change dedup */
	bool have_last;
	bool skip_first;	/* drop the first sample after the sensor powers up */
};

static struct sensor_t sensor_list[MAX_HANDLES];
static struct hstate hs[MAX_HANDLES + 1];	/* by handle */
static int nsensors;
static pthread_mutex_t slock = PTHREAD_MUTEX_INITIALIZER;

static bool sensor_wake(int h)
{
	return hs[h].wake;
}

static bool valid_handle(int h)
{
	return h > 0 && h <= nsensors;
}

/* ---------------------------------------------------------------- SMGR sensors */

static int smgr_apply(int h)
{
	static struct smgr_req_21 rq;
	static struct smgr_resp_21 rs;
	struct hstate *s = &hs[h];
	const struct kdesc *k = s->k;

	memset(&rq, 0, sizeof(rq));
	memset(&rs, 0, sizeof(rs));
	rq.tlv01 = h;		/* report id = handle */
	if (!s->enabled) {
		rq.tlv02 = 2;	/* delete */
		return qc_request(&qc[S_SMGR], 0x21, &rq, smgr_req_21_ei, &rs, smgr_resp_21_ei);
	}

	int hz = s->period_ns > 0 ? (int)(1000000000LL / s->period_ns) : k->max_hz;
	if (hz < 1)
		hz = 1;
	if (hz > k->max_hz)
		hz = k->max_hz;
	/* report every sample, or batch up to the requested latency */
	double report_hz = hz;
	if (s->latency_ns > 0) {
		report_hz = 1e9 / s->latency_ns;
		if (report_hz * SMGR_FIFO < hz)
			report_hz = (double)hz / SMGR_FIFO;
		if (report_hz > hz)
			report_hz = hz;
	}
	rq.tlv02 = 1;		/* add/replace */
	rq.tlv03 = (uint32_t)(report_hz * Q16);
	/* uncalibrated: factory calibration (item 0) and full calibration (item 1), as stock */
	rq.tlv04_len = k->uncal ? 2 : 1;
	for (unsigned i = 0; i < rq.tlv04_len; i++) {
		rq.tlv04[i].f0 = k->sid;
		rq.tlv04[i].f1 = k->dt;
		rq.tlv04[i].f2 = 3;			/* decimation: filter */
		rq.tlv04[i].f3 = k->uncal && !i ? 1 : 0;	/* calibration: factory / full */
		rq.tlv04[i].f4 = hz;
		rq.tlv04[i].f5 = 0xf;
	}
	/* wake-up sensors keep reporting while the AP sleeps, the others wait for it */
	rq.tlv10_valid = 1;
	rq.tlv10.f0 = 0;	/* apps processor */
	rq.tlv10.f1 = sensor_wake(h);
	int ret = qc_request(&qc[S_SMGR], 0x21, &rq, smgr_req_21_ei, &rs, smgr_resp_21_ei);
	if (!ret && rs.tlv02.f0) {
		ALOGE("smgr buffering for %d: result %u err %u", h, rs.tlv02.f0, rs.tlv02.f1);
		ret = -EIO;
	}
	ALOGI("handle %d: %d Hz, report %.3f Hz -> %d", h, hz, report_hz, ret);
	return ret;
}

/* SAE (x forward, y right, z down) -> Android, as the stock HAL does */
static void sae_to_android(const float v[3], float out[3])
{
	out[0] = v[1];
	out[1] = v[0];
	out[2] = -v[2];
}

static void smgr_sample(int h, const struct smgr_t13 *x, const struct smgr_t13 *cal, int64_t ts)
{
	struct hstate *s = &hs[h];
	const struct kdesc *k = s->k;
	sensors_event_t ev = {
		.version = sizeof(sensors_event_t),
		.sensor = h,
		.type = k->type,
		.timestamp = ts,
	};
	float v[3];

	if (s->skip_first) {
		/* the MMC3416xPJ's first conversion after power-up is not valid */
		s->skip_first = false;
		return;
	}
	for (int i = 0; i < 3; i++)
		v[i] = (int32_t)x->f0[i] / Q16 * k->scale;
	switch (s->kind) {
	case K_LIGHT:
		ev.light = v[0];
		break;
	case K_PROX:
		/*
		 * data[0] is the raw TMD2772 reading (not Q16), reported when it crosses the
		 * near/far thresholds of the DSP driver.
		 */
		ev.distance = (int32_t)x->f0[0] >= PROX_NEAR_RAW ? 0.0f : k->range;
		break;
	case K_GYRO_UNCAL:
	case K_MAG_UNCAL: {
		float c[3], u[3], b[3];
		for (int i = 0; i < 3; i++)
			c[i] = (int32_t)cal->f0[i] / Q16 * k->scale;
		sae_to_android(v, u);
		sae_to_android(c, b);
		for (int i = 0; i < 3; i++) {
			ev.uncalibrated_gyro.uncalib[i] = u[i];
			ev.uncalibrated_gyro.bias[i] = u[i] - b[i];
		}
		break;
	}
	default:
		sae_to_android(v, ev.data);
		/* calibrated gyro/mag: accuracy from the calibration state, as stock */
		ev.acceleration.status = s->kind == K_ACCEL ? SENSOR_STATUS_ACCURACY_HIGH : (x->f2 >> 1) & 3;
		break;
	}
	if (k->mode == SENSOR_FLAG_ON_CHANGE_MODE) {
		if (s->have_last && s->last == ev.data[0])
			return;
		s->last = ev.data[0];
		s->have_last = true;
	}
	push(&ev);
}

static void smgr_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	static struct smgr_ind_22 ind;
	unsigned t;

	(void)c;
	if (msgid != 0x22)
		return;
	memset(&ind, 0, sizeof(ind));
	if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 0x22, smgr_ind_22_ei) < 0) {
		ALOGE("bad smgr indication");
		return;
	}
	int h = ind.tlv01;
	if (!valid_handle(h) || hs[h].k->svc != S_SMGR || !hs[h].enabled || !ind.tlv02_len)
		return;
	if (hs[h].k->uncal) {
		/* item 0 factory calibrated, item 1 fully calibrated, sample for sample */
		if (ind.tlv02_len < 2)
			return;
		struct smgr_t12 *u = &ind.tlv02[0], *f = &ind.tlv02[1];
		uint32_t ticks = u->f4;
		for (unsigned i = 0; i < u->f3 && i < f->f3; i++) {
			if (u->f2 + i >= ind.tlv03_len || f->f2 + i >= ind.tlv03_len)
				break;
			ticks += ind.tlv03[u->f2 + i].f1;
			smgr_sample(h, &ind.tlv03[u->f2 + i], &ind.tlv03[f->f2 + i], dsp_to_boottime(ticks));
		}
		return;
	}
	for (unsigned mi = 0; mi < ind.tlv02_len; mi++) {
		struct smgr_t12 *m = &ind.tlv02[mi];
		uint32_t ticks = m->f4;
		for (unsigned i = 0; i < m->f3 && m->f2 + i < ind.tlv03_len; i++) {
			ticks += ind.tlv03[m->f2 + i].f1;
			smgr_sample(h, &ind.tlv03[m->f2 + i], NULL, dsp_to_boottime(ticks));
		}
	}
}

/* ---------------------------------------------------------------- SAM algorithms */

/* SAM report/sample periods are Q16 seconds / Q16 Hz */
static uint32_t sam_period_q16(int h)
{
	struct hstate *s = &hs[h];
	int64_t p = s->period_ns > 0 ? s->period_ns : (int64_t)s->k->min_delay * 1000;
	if (p < (int64_t)s->k->min_delay * 1000)
		p = (int64_t)s->k->min_delay * 1000;
	return (uint32_t)(p * 65536 / 1000000000LL);
}

static int sam_enable(int h)
{
	struct hstate *s = &hs[h];
	struct qclient *c = &qc[s->k->svc];
	uint32_t period = sam_period_q16(h);
	uint32_t rate = period ? (uint32_t)(65536.0 * 65536.0 / period) : 0;
	int ret;

	switch (s->k->svc) {
	case S_RV:
	case S_GRV:
	case S_ORI: {
		/* rv, grv and orientation share the enable layout */
		static struct rv_req_02 rq;
		static struct rv_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv01 = period;
		rq.tlv10_valid = 1;
		rq.tlv10 = rate;
		rq.tlv11_valid = 1;
		rq.tlv11 = 0;	/* Android coordinate frame */
		rq.tlv12_valid = 1;
		rq.tlv12.f0 = 0;	/* apps processor */
		rq.tlv12.f1 = sensor_wake(h);
		ret = qc_request(c, 2, &rq, rv_req_02_ei, &rs, rv_resp_02_ei);
		if (!ret && (rs.tlv02.f0 || !rs.tlv10_valid))
			ret = -EIO;
		if (!ret)
			s->inst = rs.tlv10;
		break;
	}
	case S_GRAV: {
		static struct grav_req_02 rq;
		static struct grav_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv01 = period;
		rq.tlv10_valid = 1;
		rq.tlv10 = rate;
		rq.tlv11_valid = 1;
		rq.tlv11.f0 = 0;	/* apps processor */
		rq.tlv11.f1 = sensor_wake(h);
		ret = qc_request(c, 2, &rq, grav_req_02_ei, &rs, grav_resp_02_ei);
		if (!ret && (rs.tlv02.f0 || !rs.tlv10_valid))
			ret = -EIO;
		if (!ret)
			s->inst = rs.tlv10;
		break;
	}
	case S_TILT: {
		static struct tilt_req_02 rq;
		static struct tilt_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv01 = 0;	/* report on each tilt */
		rq.tlv10_valid = 1;
		rq.tlv10.f0 = 0;	/* apps processor */
		rq.tlv10.f1 = sensor_wake(h);
		ret = qc_request(c, 2, &rq, tilt_req_02_ei, &rs, tilt_resp_02_ei);
		if (!ret && (rs.tlv02.f0 || !rs.tlv10_valid))
			ret = -EIO;
		if (!ret)
			s->inst = rs.tlv10;
		break;
	}
	case S_SMD: {
		static struct smd_req_02 rq;
		static struct smd_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv10_valid = 1;
		rq.tlv10.f0 = 0;	/* apps processor */
		rq.tlv10.f1 = sensor_wake(h);
		ret = qc_request(c, 2, &rq, smd_req_02_ei, &rs, smd_resp_02_ei);
		if (!ret && (rs.tlv02.f0 || !rs.tlv10_valid))
			ret = -EIO;
		if (!ret)
			s->inst = rs.tlv10;
		break;
	}
	default:
		return -EINVAL;
	}
	ALOGI("handle %d (%s): instance %d, period %.3f s -> %d", h, c->name, s->inst, period / Q16, ret);
	return ret;
}

static void sam_disable_inst(int svc, int inst)
{
	static struct ped_req_03 rq;	/* the disable layout is common to all SAM services */
	static struct ped_resp_03 rs;
	memset(&rq, 0, sizeof(rq));
	rq.tlv01 = inst;
	qc_request(&qc[svc], 3, &rq, ped_req_03_ei, &rs, ped_resp_03_ei);
}

/*
 * While an algorithm batches, the sensor core also batches its inputs: its
 * reports reach the AP up to ~3 s after the batch period they belong to, on
 * top of that period. Batch for the requested latency minus that, and not at
 * all when the latency is too short for it (streaming is always allowed).
 */
#define SAM_BATCH_DELAY_NS	3000000000LL
#define SAM_BATCH_MIN_NS	1000000000LL

static int64_t sam_batch_period(int64_t latency_ns)
{
	if (latency_ns < SAM_BATCH_DELAY_NS + SAM_BATCH_MIN_NS)
		return 0;
	return latency_ns - SAM_BATCH_DELAY_NS;
}

/* batch period 0 stops batching */
static int sam_batch(int h, int64_t latency_ns)
{
	static struct rv_req_21 rq;	/* the batch layout is common to all SAM services */
	static struct rv_resp_21 rs;
	struct hstate *s = &hs[h];
	memset(&rq, 0, sizeof(rq));
	memset(&rs, 0, sizeof(rs));
	rq.tlv01 = s->inst;
	rq.tlv02 = (uint32_t)(latency_ns * 65536 / 1000000000LL);
	int ret = qc_request(&qc[s->k->svc], 0x21, &rq, rv_req_21_ei, &rs, rv_resp_21_ei);
	if (!ret && rs.tlv02.f0)
		ret = -EIO;
	s->batching = !ret && latency_ns > 0;
	ALOGI("handle %d: batch %.3f s -> %d", h, latency_ns / 1e9, ret);
	return ret;
}

static int sam_apply(int h)
{
	struct hstate *s = &hs[h];

	if (s->inst >= 0) {
		sam_disable_inst(s->k->svc, s->inst);
		s->inst = -1;
		s->batching = false;
	}
	if (!s->enabled)
		return 0;
	int ret = sam_enable(h);
	int64_t batch = sam_batch_period(s->latency_ns);
	if (!ret && batch > 0 && s->k->mode == SENSOR_FLAG_CONTINUOUS_MODE)
		sam_batch(h, batch);
	return ret;
}

static int sam_handle(int svc, int inst)
{
	for (int h = 1; h <= nsensors; h++)
		if (hs[h].k->svc == svc && hs[h].inst == inst && hs[h].enabled)
			return h;
	return 0;
}

static const float heading_acc[4] = { (float)M_PI, (float)M_PI / 4, (float)M_PI / 8, (float)M_PI / 32 };

/* quaternion (x, y, z, w; Android frame) -> legacy orientation in degrees */
static void quat_to_orientation(const float q[4], float o[3])
{
	float x = q[0], y = q[1], z = q[2], w = q[3];
	float r00 = 1 - 2 * (y * y + z * z), r10 = 2 * (x * y + z * w);
	float r20 = 2 * (x * z - y * w), r21 = 2 * (y * z + x * w), r22 = 1 - 2 * (x * x + y * y);

	o[0] = atan2f(-r10, r00) * 180.0f / (float)M_PI;
	if (o[0] < 0)
		o[0] += 360.0f;
	o[1] = atan2f(-r21, r22) * 180.0f / (float)M_PI;
	o[2] = asinf(fmaxf(-1.0f, fminf(1.0f, r20))) * 180.0f / (float)M_PI;
}

static void sam_event(int h, int64_t ts, const uint32_t *q4, const uint32_t *g3, const uint32_t *la3, int acc)
{
	struct hstate *s = &hs[h];
	sensors_event_t ev = {
		.version = sizeof(sensors_event_t),
		.sensor = h,
		.type = s->k->type,
		.timestamp = ts,
	};
	float v[3];

	switch (s->kind) {
	case K_RV:
	case K_GMRV:
	case K_GRV:
		for (int i = 0; i < 4; i++)
			ev.data[i] = f32(q4[i]);
		ev.data[4] = s->kind == K_GRV ? -1.0f : heading_acc[acc & 3];
		break;
	case K_ORIENT: {
		float q[4];
		for (int i = 0; i < 4; i++)
			q[i] = f32(q4[i]);
		quat_to_orientation(q, ev.data);
		ev.orientation.status = acc & 3;
		break;
	}
	case K_GRAVITY:
	case K_LINACC: {
		const uint32_t *src = s->kind == K_GRAVITY ? g3 : la3;
		for (int i = 0; i < 3; i++)
			v[i] = f32(src[i]);
		sae_to_android(v, ev.data);
		ev.acceleration.status = acc & 3;
		break;
	}
	case K_TILT:
		ev.data[0] = 1.0f;
		break;
	default:
		return;
	}
	push(&ev);
}

static void rv_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	unsigned t;
	int svc = c - qc;

	if (msgid == 5) {
		static struct rv_ind_05 ind;	/* rv and grv share the report layout */
		memset(&ind, 0, sizeof(ind));
		if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, rv_ind_05_ei) < 0)
			return;
		int h = sam_handle(svc, ind.tlv01);
		if (h)
			sam_event(h, dsp_to_boottime(ind.tlv02), ind.tlv03.f0, NULL, NULL, ind.tlv03.f1);
	} else if (msgid == 0x22) {
		static struct rv_ind_22 ind;
		memset(&ind, 0, sizeof(ind));
		if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 0x22, rv_ind_22_ei) < 0)
			return;
		int h = sam_handle(svc, ind.tlv01);
		uint32_t ticks = ind.tlv02;
		for (unsigned i = 0; h && i < ind.tlv04_len; i++) {
			if (i < ind.tlv03_len)
				ticks += ind.tlv03[i];
			sam_event(h, dsp_to_boottime(ticks), ind.tlv04[i].f0, NULL, NULL, ind.tlv04[i].f1);
		}
	}
}

/* orientation: geomagnetic rotation vector and the legacy orientation sensor */
static void ori_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	unsigned t;
	int svc = c - qc;

	if (msgid == 5) {
		static struct ori_ind_05 ind;
		memset(&ind, 0, sizeof(ind));
		if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, ori_ind_05_ei) < 0)
			return;
		int h = sam_handle(svc, ind.tlv01);
		if (h)
			sam_event(h, dsp_to_boottime(ind.tlv02), ind.tlv03.f0, ind.tlv03.f1, ind.tlv03.f2, ind.tlv03.f3);
	} else if (msgid == 0x22) {
		static struct ori_ind_22 ind;
		memset(&ind, 0, sizeof(ind));
		if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 0x22, ori_ind_22_ei) < 0)
			return;
		int h = sam_handle(svc, ind.tlv01);
		uint32_t ticks = ind.tlv02;
		for (unsigned i = 0; h && i < ind.tlv04_len; i++) {
			if (i < ind.tlv03_len)
				ticks += ind.tlv03[i];
			struct ori_t2 *r = &ind.tlv04[i];
			sam_event(h, dsp_to_boottime(ticks), r->f0, r->f1, r->f2, r->f3);
		}
	}
}

static void grav_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	unsigned t;
	int svc = c - qc;

	if (msgid == 5) {
		static struct grav_ind_05 ind;
		memset(&ind, 0, sizeof(ind));
		if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, grav_ind_05_ei) < 0)
			return;
		int h = sam_handle(svc, ind.tlv01);
		if (h)
			sam_event(h, dsp_to_boottime(ind.tlv02), NULL, ind.tlv03.f0, ind.tlv03.f1, ind.tlv03.f2);
	} else if (msgid == 0x22) {
		static struct grav_ind_22 ind;
		memset(&ind, 0, sizeof(ind));
		if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 0x22, grav_ind_22_ei) < 0)
			return;
		int h = sam_handle(svc, ind.tlv01);
		uint32_t ticks = ind.tlv02;
		for (unsigned i = 0; h && i < ind.tlv04_len; i++) {
			if (i < ind.tlv03_len)
				ticks += ind.tlv03[i];
			struct grav_t2 *r = &ind.tlv04[i].f0;
			sam_event(h, dsp_to_boottime(ticks), NULL, r->f0, r->f1, r->f2);
		}
	}
}

static void tilt_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	unsigned t;
	int svc = c - qc;

	if (msgid != 5)
		return;
	static struct tilt_ind_05 ind;
	memset(&ind, 0, sizeof(ind));
	if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, tilt_ind_05_ei) < 0)
		return;
	int h = sam_handle(svc, ind.tlv01);
	if (h)
		sam_event(h, dsp_to_boottime(ind.tlv02), NULL, NULL, NULL, 0);
}

/* ---------------------------------------------------------------- pedometer */

/*
 * One pedometer instance serves the step detectors and counters, wake-up or
 * not; it sends its reports while the AP sleeps when any wake-up one is on.
 */
static int ped_inst = -1;
static bool ped_wake;
static uint64_t step_base;	/* steps from earlier pedometer sessions */
static uint32_t step_session;	/* steps in the current session */

static int ped_apply(void)
{
	bool want = false, wake = false;
	for (int h = 1; h <= nsensors; h++) {
		if (hs[h].k->svc == S_PED && hs[h].enabled) {
			want = true;
			wake |= hs[h].wake;
		}
	}

	if (ped_inst >= 0 && (!want || wake != ped_wake)) {
		sam_disable_inst(S_PED, ped_inst);
		step_base += step_session;
		step_session = 0;
		ped_inst = -1;
	}
	if (want && ped_inst < 0) {
		static struct ped_req_02 rq;
		static struct ped_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv01 = 0;		/* report on each step */
		rq.tlv13_valid = 1;
		rq.tlv13.f0 = 0;	/* apps processor */
		rq.tlv13.f1 = wake;
		int ret = qc_request(&qc[S_PED], 2, &rq, ped_req_02_ei, &rs, ped_resp_02_ei);
		if (ret || rs.tlv02.f0 || !rs.tlv10_valid) {
			ALOGE("pedometer enable failed: %d %u", ret, rs.tlv02.f0);
			return ret ? ret : -EIO;
		}
		ped_inst = rs.tlv10;
		ped_wake = wake;
		step_session = 0;
	}
	return 0;
}

static void push_steps(int64_t ts)
{
	for (int h = 1; h <= nsensors; h++) {
		if (hs[h].kind != K_STEP_CNT || !hs[h].enabled)
			continue;
		sensors_event_t ev = { .version = sizeof(ev), .sensor = h, .type = SENSOR_TYPE_STEP_COUNTER,
				       .timestamp = ts };
		ev.u64.step_counter = step_base + step_session;
		push(&ev);
	}
}

static void ped_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	static struct ped_ind_05 ind;
	unsigned t;

	(void)c;
	if (msgid != 5)
		return;
	memset(&ind, 0, sizeof(ind));
	if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, ped_ind_05_ei) < 0 || ind.tlv01 != ped_inst)
		return;
	int64_t ts = ind.tlv02 ? dsp_to_boottime(ind.tlv02) : boottime_ns();
	uint32_t count = ind.tlv03.f2;
	if (ind.tlv03.f0 && count > step_session) {
		unsigned n = count - step_session;
		for (int h = 1; h <= nsensors; h++) {
			if (hs[h].kind != K_STEP_DET || !hs[h].enabled)
				continue;
			for (unsigned i = 0; i < n && i < 32; i++) {
				sensors_event_t ev = { .version = sizeof(ev), .sensor = h,
						       .type = SENSOR_TYPE_STEP_DETECTOR, .timestamp = ts };
				ev.data[0] = 1.0f;
				push(&ev);
			}
		}
	}
	if (count != step_session) {
		step_session = count;
		push_steps(ts);
	}
}

/* ---------------------------------------------------------------- significant motion */

static void *smd_disable_thread(void *arg)
{
	int h = (int)(intptr_t)arg;
	pthread_mutex_lock(&slock);
	hs[h].enabled = false;
	sam_apply(h);
	pthread_mutex_unlock(&slock);
	return NULL;
}

static void smd_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	static struct smd_ind_05 ind;
	unsigned t;
	pthread_t thr;

	if (msgid != 5)
		return;
	memset(&ind, 0, sizeof(ind));
	if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, smd_ind_05_ei) < 0)
		return;
	int h = sam_handle(c - qc, ind.tlv01);
	if (!h || ind.tlv03.f0 != 2)	/* 2 = motion; the first report states "no motion" */
		return;
	sensors_event_t ev = { .version = sizeof(ev), .sensor = h, .type = SENSOR_TYPE_SIGNIFICANT_MOTION,
			       .timestamp = ind.tlv02 ? dsp_to_boottime(ind.tlv02) : boottime_ns() };
	ev.data[0] = 1.0f;
	push(&ev);
	/* one-shot: disarm (not from the reader thread, which delivers the response) */
	if (!pthread_create(&thr, NULL, smd_disable_thread, (void *)(intptr_t)h))
		pthread_detach(thr);
}

/* ---------------------------------------------------------------- ADSP restart */

static void *reset_thread(void *arg)
{
	int svc = (int)(intptr_t)arg;

	if (svc == S_TIME) {
		time_sync(true);
		return NULL;
	}
	pthread_mutex_lock(&slock);
	if (svc == S_PED) {
		ped_inst = -1;
		step_base += step_session;
		step_session = 0;
		ped_apply();
	}
	for (int h = 1; h <= nsensors; h++) {
		if (hs[h].k->svc != svc || svc == S_PED)
			continue;
		hs[h].inst = -1;
		hs[h].batching = false;
		hs[h].have_last = false;
		if (!hs[h].enabled)
			continue;
		if (svc == S_SMGR)
			smgr_apply(h);
		else
			sam_apply(h);
	}
	pthread_mutex_unlock(&slock);
	return NULL;
}

/* A service came back after an ADSP restart: set up again what was running on it. */
static void service_reset(int svc)
{
	pthread_t thr;
	if (!pthread_create(&thr, NULL, reset_thread, (void *)(intptr_t)svc))
		pthread_detach(thr);
}

/* ---------------------------------------------------------------- HAL entry points */

static int apply(int h)
{
	switch (hs[h].k->svc) {
	case S_SMGR:
		return smgr_apply(h);
	case S_PED:
		return ped_apply();
	default:
		return sam_apply(h);
	}
}

static int dev_activate(struct sensors_poll_device_t *dev, int h, int en)
{
	(void)dev;
	if (!valid_handle(h))
		return -EINVAL;
	pthread_mutex_lock(&slock);
	int ret = 0;
	if (hs[h].enabled != !!en) {
		hs[h].enabled = !!en;
		hs[h].have_last = false;
		hs[h].skip_first = en && (hs[h].kind == K_MAG || hs[h].kind == K_MAG_UNCAL);
		ret = apply(h);
		if (ret && en)
			hs[h].enabled = false;
		else if (en && hs[h].kind == K_STEP_CNT)
			push_steps(boottime_ns());	/* report the count on activation */
	}
	pthread_mutex_unlock(&slock);
	return ret;
}

static int dev_batch(struct sensors_poll_device_1 *dev, int h, int flags, int64_t period, int64_t latency)
{
	(void)dev; (void)flags;
	if (!valid_handle(h))
		return -EINVAL;
	pthread_mutex_lock(&slock);
	struct hstate *s = &hs[h];
	bool changed = s->period_ns != period || s->latency_ns != latency;
	s->period_ns = period;
	s->latency_ns = latency;
	int ret = 0;
	if (s->enabled && changed && s->k->svc != S_PED && s->k->mode != SENSOR_FLAG_ONE_SHOT_MODE)
		ret = apply(h);
	pthread_mutex_unlock(&slock);
	return ret;
}

static int dev_set_delay(struct sensors_poll_device_t *dev, int h, int64_t ns)
{
	return dev_batch((struct sensors_poll_device_1 *)dev, h, 0, ns, 0);
}

/*
 * Flush: when the DSP holds batched data for the sensor, request the report
 * again; the DSP sends what it holds before it answers, so the data reaches
 * the queue before the flush-complete event.
 */
static int dev_flush(struct sensors_poll_device_1 *dev, int h)
{
	(void)dev;
	if (!valid_handle(h) || sensor_list[h - 1].flags & SENSOR_FLAG_ONE_SHOT_MODE)
		return -EINVAL;
	pthread_mutex_lock(&slock);
	struct hstate *s = &hs[h];
	if (s->enabled && s->latency_ns > 0) {
		if (s->k->svc == S_SMGR)
			smgr_apply(h);
		else if (s->batching)
			sam_batch(h, sam_batch_period(s->latency_ns));
	}
	pthread_mutex_unlock(&slock);
	push_meta(h);
	return 0;
}

static int dev_poll(struct sensors_poll_device_t *dev, sensors_event_t *data, int count)
{
	(void)dev;
	int n = 0;
	pthread_mutex_lock(&qlock);
	while (qhead == qtail)
		pthread_cond_wait(&qcond, &qlock);
	while (qhead != qtail && n < count) {
		data[n++] = queue[qhead];
		qhead = (qhead + 1) % QLEN;
	}
	pthread_mutex_unlock(&qlock);
	return n;
}

static int dev_close(struct hw_device_t *dev)
{
	free(dev);
	return 0;
}

/* SAM algorithm attributes: max report rate, batch size and power */
static void sam_attributes(struct qclient *c)
{
	static struct rv_resp_24 rs;	/* common layout */
	memset(&rs, 0, sizeof(rs));
	if (qc_request(c, 0x24, NULL, NULL, &rs, rv_resp_24_ei) || rs.tlv02.f0)
		return;
	c->min_report_q16 = rs.tlv06;
	c->max_report_q16 = rs.tlv07;
	c->max_batch = rs.tlv0a;
	c->power_q16 = rs.tlv0b;
	ALOGI("%s: revision %u, report rate %.2f-%.2f Hz, sample rate %.2f-%.2f Hz, batch %u, power %.3f mA",
	      c->name, rs.tlv03, rs.tlv06 / Q16, rs.tlv07 / Q16, rs.tlv08 / Q16, rs.tlv09 / Q16, rs.tlv0a,
	      rs.tlv0b / Q16);
}

static void add_sensor(enum kind k, bool wake)
{
	static char names[MAX_HANDLES][64];
	const struct kdesc *d = &kd[k];
	struct qclient *c = &qc[d->svc];
	int h = nsensors + 1;
	struct sensor_t *s = &sensor_list[nsensors];

	if (h > MAX_HANDLES)
		return;
	snprintf(names[nsensors], sizeof(names[0]), "%s%s", d->name, wake && !d->wake_only ? " Wakeup" : "");
	*s = (struct sensor_t){
		.name = names[nsensors], .vendor = d->vendor, .version = 1, .handle = h, .type = d->type,
		.maxRange = d->range, .resolution = d->res, .power = d->power,
		.minDelay = d->min_delay, .maxDelay = d->max_delay,
		.flags = d->mode | (wake ? SENSOR_FLAG_WAKE_UP : 0),
	};
	if (d->svc == S_SMGR && d->mode == SENSOR_FLAG_CONTINUOUS_MODE)
		s->fifoMaxEventCount = SMGR_FIFO;
	if (d->svc != S_SMGR && d->mode == SENSOR_FLAG_CONTINUOUS_MODE) {
		s->fifoMaxEventCount = c->max_batch;
		if (c->max_report_q16 && c->max_report_q16 / Q16 <= 1000.0f)
			s->minDelay = (int32_t)(1e6f / (c->max_report_q16 / Q16));
		if (c->min_report_q16 && c->min_report_q16 / Q16 >= 1.0f)
			s->maxDelay = (int32_t)(1e6f / (c->min_report_q16 / Q16));
	}
	if (d->svc != S_SMGR && c->power_q16)
		s->power = c->power_q16 / Q16;
	hs[h] = (struct hstate){ .k = d, .kind = k, .wake = wake, .inst = -1 };
	nsensors++;
}

static int init_dsp(void)
{
	static void (*const inds[S_COUNT])(struct qclient *, unsigned, struct qrtr_packet *) = {
		[S_SMGR] = smgr_ind, [S_PED] = ped_ind, [S_SMD] = smd_ind, [S_RV] = rv_ind, [S_GRV] = rv_ind,
		[S_ORI] = ori_ind, [S_GRAV] = grav_ind, [S_TILT] = tilt_ind,
	};
	bool have[S_COUNT] = { false };
	pthread_t thr;

	/* the sensor core takes a while after the ADSP boots; wait up to ~10 s for SMGR */
	for (int s = 0; s < S_COUNT; s++) {
		qc[s].ind = inds[s];
		have[s] = !qc_start(&qc[s], s == S_SMGR ? 100 : 20);
		if (have[s] && s >= S_PED)
			sam_attributes(&qc[s]);
	}
	if (!have[S_SMGR] || !have[S_TIME]) {
		ALOGE("sensor core not available");
		return -ENODEV;
	}
	time_sync(false);
	if (!pthread_create(&thr, NULL, time_thread, NULL))
		pthread_detach(thr);

	for (int k = 0; k < K_COUNT; k++) {
		if (!have[kd[k].svc])
			continue;
		if (!kd[k].wake_only)
			add_sensor(k, false);
		add_sensor(k, true);
	}
	/* proximity is a wake-up sensor by default: list the wake-up one first */
	for (int i = 0; i + 1 < nsensors; i++) {
		if (hs[i + 1].kind == K_PROX && !hs[i + 1].wake && hs[i + 2].kind == K_PROX) {
			struct sensor_t ts = sensor_list[i];
			sensor_list[i] = sensor_list[i + 1];
			sensor_list[i + 1] = ts;
			sensor_list[i].handle = i + 1;
			sensor_list[i + 1].handle = i + 2;
			struct hstate th = hs[i + 1];
			hs[i + 1] = hs[i + 2];
			hs[i + 2] = th;
			break;
		}
	}
	ALOGI("%d sensors", nsensors);
	return 0;
}

static int open_sensors(const struct hw_module_t *module, const char *id, struct hw_device_t **device)
{
	(void)id;
	sensors_poll_device_1_t *dev = calloc(1, sizeof(*dev));
	if (!dev)
		return -ENOMEM;
	dev->common.tag = HARDWARE_DEVICE_TAG;
	dev->common.version = SENSORS_DEVICE_API_VERSION_1_3;
	dev->common.module = (struct hw_module_t *)module;
	dev->common.close = dev_close;
	dev->activate = dev_activate;
	dev->setDelay = dev_set_delay;
	dev->poll = dev_poll;
	dev->batch = dev_batch;
	dev->flush = dev_flush;
	*device = &dev->common;
	return 0;
}

static int get_sensors_list(struct sensors_module_t *module, struct sensor_t const **list)
{
	(void)module;
	static pthread_once_t once = PTHREAD_ONCE_INIT;
	pthread_once(&once, (void (*)(void))init_dsp);
	*list = sensor_list;
	return nsensors;
}

static struct hw_module_methods_t methods = { .open = open_sensors };

struct sensors_module_t HAL_MODULE_INFO_SYM = {
	.common = {
		.tag = HARDWARE_MODULE_TAG,
		.version_major = 1,
		.version_minor = 0,
		.id = SENSORS_HARDWARE_MODULE_ID,
		.name = "Qualcomm Sensor Core (SSC v1) HAL",
		.author = "The LineageOS Project",
		.methods = &methods,
	},
	.get_sensors_list = get_sensors_list,
};
