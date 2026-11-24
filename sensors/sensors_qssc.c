/*
 * SPDX-FileCopyrightText: The LineageOS Project
 * SPDX-License-Identifier: Apache-2.0
 *
 * Sensors HAL for Qualcomm Snapdragon Sensor Core v1 (MSM8994 ADSP).
 *
 * Like the stock HAL, the sensors run on the ADSP: the physical sensors
 * through the Sensor Manager (SMGR) buffering service, which samples and
 * batches on the DSP, and the step counter/detector and significant motion
 * through the SAM algorithm services. The registry the DSP configures itself
 * from is served by sns-reg. Message layouts come from sns_qmi.h, generated
 * from the QMI IDL tables of the stock libsensor1.
 */
#define LOG_TAG "sensors.qssc"

#include <errno.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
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
#define PROX_NEAR_RAW	400

/* Android sensor handles */
enum {
	H_ACCEL = 1,
	H_GYRO,
	H_MAG,
	H_LIGHT,
	H_PROX,
	H_STEP_DETECTOR,
	H_STEP_COUNTER,
	H_SMD,
	H_COUNT,
};

/* SMGR sensor ids / data types (from the DSP's all-sensor-info) */
struct smgr_map {
	uint8_t id, dt;
	int max_hz;
	bool sae;		/* x/y/z in the sensor core's SAE frame */
	float scale;
};

static const struct smgr_map smap[H_COUNT] = {
	[H_ACCEL] = { 0x00, 0, 200, true, 1.0f },
	[H_GYRO]  = { 0x0a, 0, 200, true, 1.0f },
	[H_MAG]   = { 0x14, 0, 50, true, GAUSS_TO_UT },
	[H_LIGHT] = { 0x28, 1, 10, false, 1.0f },
	[H_PROX]  = { 0x28, 0, 10, false, 1.0f },
};

static struct sensor_t sensor_list[] = {
	{ .name = "LSM330 Accelerometer", .vendor = "STMicroelectronics", .version = 1, .handle = H_ACCEL,
	  .type = SENSOR_TYPE_ACCELEROMETER, .maxRange = 39.2266f, .resolution = 0.0012f, .power = 0.28f,
	  .minDelay = 5000, .fifoMaxEventCount = 100, .maxDelay = 1000000, .flags = SENSOR_FLAG_CONTINUOUS_MODE },
	{ .name = "LSM330 Gyroscope", .vendor = "STMicroelectronics", .version = 1, .handle = H_GYRO,
	  .type = SENSOR_TYPE_GYROSCOPE, .maxRange = 34.906f, .resolution = 0.0012f, .power = 6.1f,
	  .minDelay = 5000, .fifoMaxEventCount = 100, .maxDelay = 1000000, .flags = SENSOR_FLAG_CONTINUOUS_MODE },
	{ .name = "MMC3416xPJ Magnetometer", .vendor = "MEMSIC", .version = 1, .handle = H_MAG,
	  .type = SENSOR_TYPE_MAGNETIC_FIELD, .maxRange = 1600.0f, .resolution = 0.05f, .power = 0.7f,
	  .minDelay = 20000, .fifoMaxEventCount = 100, .maxDelay = 1000000, .flags = SENSOR_FLAG_CONTINUOUS_MODE },
	{ .name = "TMD2772 Light", .vendor = "ams", .version = 1, .handle = H_LIGHT,
	  .type = SENSOR_TYPE_LIGHT, .maxRange = 65535.0f, .resolution = 0.01f, .power = 0.11f,
	  .minDelay = 0, .maxDelay = 1000000, .flags = SENSOR_FLAG_ON_CHANGE_MODE },
	{ .name = "TMD2772 Proximity", .vendor = "ams", .version = 1, .handle = H_PROX,
	  .type = SENSOR_TYPE_PROXIMITY, .maxRange = 5.0f, .resolution = 5.0f, .power = 12.7f,
	  .minDelay = 0, .maxDelay = 1000000, .flags = SENSOR_FLAG_ON_CHANGE_MODE | SENSOR_FLAG_WAKE_UP },
	{ .name = "Step Detector", .vendor = "Qualcomm", .version = 1, .handle = H_STEP_DETECTOR,
	  .type = SENSOR_TYPE_STEP_DETECTOR, .maxRange = 1.0f, .resolution = 1.0f, .power = 0.3f,
	  .minDelay = 0, .flags = SENSOR_FLAG_SPECIAL_REPORTING_MODE },
	{ .name = "Step Counter", .vendor = "Qualcomm", .version = 1, .handle = H_STEP_COUNTER,
	  .type = SENSOR_TYPE_STEP_COUNTER, .maxRange = 4294967295.0f, .resolution = 1.0f, .power = 0.3f,
	  .minDelay = 0, .flags = SENSOR_FLAG_ON_CHANGE_MODE },
	{ .name = "Significant Motion Detector", .vendor = "Qualcomm", .version = 1, .handle = H_SMD,
	  .type = SENSOR_TYPE_SIGNIFICANT_MOTION, .maxRange = 1.0f, .resolution = 1.0f, .power = 0.3f,
	  .minDelay = -1, .flags = SENSOR_FLAG_ONE_SHOT_MODE | SENSOR_FLAG_WAKE_UP },
};

/* ---------------------------------------------------------------- QMI client */

struct qclient {
	const char *name;
	uint32_t svc, vers, inst;
	int sock;
	uint32_t node, port;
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
};

static int qc_open(struct qclient *c)
{
	char buf[256];
	struct sockaddr_qrtr sq;
	socklen_t sl;
	struct qrtr_packet pkt;

	c->sock = qrtr_open(0);
	if (c->sock < 0)
		return -errno;
	if (qrtr_new_lookup(c->sock, c->svc, c->vers, c->inst) < 0)
		return -errno;
	for (int tries = 0; tries < 100; tries++) {	/* up to ~10 s for the DSP */
		if (qrtr_poll(c->sock, 100) <= 0)
			continue;
		sl = sizeof(sq);
		int n = recvfrom(c->sock, buf, sizeof(buf), 0, (void *)&sq, &sl);
		if (n <= 0 || qrtr_decode(&pkt, buf, n, &sq) < 0)
			continue;
		if (pkt.type == QRTR_TYPE_NEW_SERVER && pkt.service == c->svc && pkt.node) {
			c->node = pkt.node;
			c->port = pkt.port;
			qrtr_remove_lookup(c->sock, c->svc, c->vers, c->inst);
			ALOGI("%s: service %#x at %u:%u", c->name, c->svc, c->node, c->port);
			return 0;
		}
	}
	ALOGE("%s: service %#x not found", c->name, c->svc);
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
		struct pollfd pfd = { .fd = c->sock, .events = POLLIN };
		if (poll(&pfd, 1, -1) < 0)
			continue;
		sl = sizeof(sq);
		int n = recvfrom(c->sock, buf, sizeof(buf), 0, (void *)&sq, &sl);
		if (n < 0) {
			if (errno == EINTR || errno == EAGAIN)
				continue;
			ALOGE("%s: recv: %s", c->name, strerror(errno));
			usleep(100000);
			continue;
		}
		if (qrtr_decode(&pkt, buf, n, &sq) < 0)
			continue;
		if (pkt.type == QRTR_TYPE_DEL_SERVER && pkt.node == c->node && pkt.port == c->port) {
			ALOGE("%s: service went away", c->name);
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

/* Send a request and wait for its response (common result checked by caller). */
static int qc_request(struct qclient *c, unsigned msgid, const void *req, struct qmi_elem_info *req_ei,
		      void *resp, struct qmi_elem_info *resp_ei)
{
	static struct qmi_elem_info empty_ei[] = { { QMI_EOTI } };
	char buf[2048];
	struct qrtr_packet pkt = { .data = buf, .data_len = sizeof(buf) };
	struct timespec ts;
	int ret;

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

static int qc_start(struct qclient *c)
{
	pthread_mutex_init(&c->lock, NULL);
	pthread_mutex_init(&c->req_lock, NULL);
	pthread_cond_init(&c->cond, NULL);
	int ret = qc_open(c);
	if (ret)
		return ret;
	return pthread_create(&c->thread, NULL, qc_reader, c);
}

static struct qclient smgr = { .name = "smgr", .svc = SMGR_SVC_ID, .vers = 1, .inst = 50 };
static struct qclient ped = { .name = "ped", .svc = PED_SVC_ID, .vers = 1, .inst = 50 };
static struct qclient smd = { .name = "smd", .svc = SMD_SVC_ID, .vers = 1, .inst = 50 };
static struct qclient tsvc = { .name = "time2", .svc = TIME2_SVC_ID, .vers = 2, .inst = 10 };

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

static void time_sync(void)
{
	static struct time2_req_02 rq;
	static struct time2_resp_02 rs;
	int64_t a = boottime_ns();
	if (qc_request(&tsvc, 2, &rq, time2_req_02_ei, &rs, time2_resp_02_ei) || !rs.tlv10_valid)
		return;
	int64_t b = boottime_ns();
	pthread_mutex_lock(&tlock);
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
		time_sync();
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

/* ---------------------------------------------------------------- SMGR sensors */

struct sstate {
	bool enabled;
	int64_t period_ns, latency_ns;
	float last[3];		/* on-change dedup */
	bool have_last;
};
static struct sstate st[H_COUNT];
static pthread_mutex_t slock = PTHREAD_MUTEX_INITIALIZER;

static int smgr_apply(int h)
{
	static struct smgr_req_21 rq;
	static struct smgr_resp_21 rs;
	const struct smgr_map *m = &smap[h];

	memset(&rq, 0, sizeof(rq));
	memset(&rs, 0, sizeof(rs));
	rq.tlv01 = h;		/* report id = handle */
	if (!st[h].enabled) {
		rq.tlv02 = 2;	/* delete */
		return qc_request(&smgr, 0x21, &rq, smgr_req_21_ei, &rs, smgr_resp_21_ei);
	}

	int hz = st[h].period_ns > 0 ? (int)(1000000000LL / st[h].period_ns) : m->max_hz;
	if (hz < 1)
		hz = 1;
	if (hz > m->max_hz)
		hz = m->max_hz;
	/* report every sample, or batch up to the requested latency (DSP holds 100 samples) */
	double report_hz = hz;
	if (st[h].latency_ns > 0) {
		report_hz = 1e9 / st[h].latency_ns;
		if (report_hz * 100 < hz)
			report_hz = hz / 100.0;
		if (report_hz > hz)
			report_hz = hz;
	}
	rq.tlv02 = 1;		/* add/replace */
	rq.tlv03 = (uint32_t)(report_hz * Q16);
	rq.tlv04_len = 1;
	rq.tlv04[0].f0 = m->id;
	rq.tlv04[0].f1 = m->dt;
	rq.tlv04[0].f2 = 3;	/* decimation */
	rq.tlv04[0].f3 = 0;	/* full calibration */
	rq.tlv04[0].f4 = hz;
	rq.tlv04[0].f5 = 0xf;
	/* wake-up sensors keep reporting while the AP sleeps, the others wait for it */
	rq.tlv10_valid = 1;
	rq.tlv10.f0 = 0;	/* apps processor */
	rq.tlv10.f1 = !!(sensor_list[h - 1].flags & SENSOR_FLAG_WAKE_UP);
	int ret = qc_request(&smgr, 0x21, &rq, smgr_req_21_ei, &rs, smgr_resp_21_ei);
	if (!ret && rs.tlv02.f0)
		ALOGE("smgr buffering for %d: result %u err %u", h, rs.tlv02.f0, rs.tlv02.f1);
	ALOGI("handle %d: %d Hz, report %.3f Hz -> %d", h, hz, report_hz, ret);
	return ret;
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
	if (h <= 0 || h > H_PROX || !st[h].enabled)
		return;
	const struct smgr_map *m = &smap[h];
	unsigned si = 0;
	for (unsigned mi = 0; mi < ind.tlv02_len; mi++) {
		uint32_t ticks = ind.tlv02[mi].f4;
		for (unsigned k = 0; k < ind.tlv02[mi].f3 && si < ind.tlv03_len; k++, si++) {
			struct smgr_t13 *s = &ind.tlv03[si];
			ticks += s->f1;
			float v[3];
			for (int i = 0; i < 3; i++)
				v[i] = (int32_t)s->f0[i] / Q16 * m->scale;
			sensors_event_t ev = {
				.version = sizeof(sensors_event_t),
				.sensor = h,
				.type = sensor_list[h - 1].type,
				.timestamp = dsp_to_boottime(ticks),
			};
			if (m->sae) {
				/* SAE (x fwd, y right, z down) -> Android, as the stock HAL does */
				ev.data[0] = v[1];
				ev.data[1] = v[0];
				ev.data[2] = -v[2];
				ev.acceleration.status = SENSOR_STATUS_ACCURACY_HIGH;
			} else if (h == H_LIGHT) {
				ev.light = v[0];
			} else {
				/*
				 * data[0] is the raw TMD2772 reading (not Q16), reported when it crosses the
				 * near/far thresholds of the DSP driver: ~120-150 open, 750-1023 covered.
				 */
				ev.distance = (int32_t)s->f0[0] >= PROX_NEAR_RAW ? 0.0f : sensor_list[h - 1].maxRange;
				v[0] = ev.distance;
			}
			if (sensor_list[h - 1].flags & SENSOR_FLAG_ON_CHANGE_MODE) {
				if (st[h].have_last && st[h].last[0] == ev.data[0])
					continue;
				st[h].last[0] = ev.data[0];
				st[h].have_last = true;
			}
			push(&ev);
		}
	}
}

/* ---------------------------------------------------------------- pedometer */

static int ped_inst = -1;
static uint64_t step_base;	/* steps from earlier pedometer sessions */
static uint32_t step_session;	/* steps in the current session */

static int ped_apply(void)
{
	bool want = st[H_STEP_DETECTOR].enabled || st[H_STEP_COUNTER].enabled;

	if (want && ped_inst < 0) {
		static struct ped_req_02 rq;
		static struct ped_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv01 = 0;		/* report on each step */
		rq.tlv13_valid = 1;
		rq.tlv13.f0 = 0;	/* apps processor */
		rq.tlv13.f1 = 0;	/* hold reports while it sleeps */
		int ret = qc_request(&ped, 2, &rq, ped_req_02_ei, &rs, ped_resp_02_ei);
		if (ret || rs.tlv02.f0 || !rs.tlv10_valid) {
			ALOGE("pedometer enable failed: %d %u", ret, rs.tlv02.f0);
			return ret ? ret : -EIO;
		}
		ped_inst = rs.tlv10;
		step_session = 0;
		if (st[H_STEP_COUNTER].enabled) {
			sensors_event_t ev = { .version = sizeof(ev), .sensor = H_STEP_COUNTER,
					       .type = SENSOR_TYPE_STEP_COUNTER, .timestamp = boottime_ns() };
			ev.u64.step_counter = step_base;
			push(&ev);
		}
	} else if (!want && ped_inst >= 0) {
		static struct ped_req_03 rq;
		static struct ped_resp_03 rs;
		rq.tlv01 = ped_inst;
		qc_request(&ped, 3, &rq, ped_req_03_ei, &rs, ped_resp_03_ei);
		step_base += step_session;
		step_session = 0;
		ped_inst = -1;
	}
	return 0;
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
	if (ind.tlv03.f0 && st[H_STEP_DETECTOR].enabled) {
		unsigned n = count > step_session ? count - step_session : 1;
		for (unsigned i = 0; i < n && i < 32; i++) {
			sensors_event_t ev = { .version = sizeof(ev), .sensor = H_STEP_DETECTOR,
					       .type = SENSOR_TYPE_STEP_DETECTOR, .timestamp = ts };
			ev.data[0] = 1.0f;
			push(&ev);
		}
	}
	if (count != step_session) {
		step_session = count;
		if (st[H_STEP_COUNTER].enabled) {
			sensors_event_t ev = { .version = sizeof(ev), .sensor = H_STEP_COUNTER,
					       .type = SENSOR_TYPE_STEP_COUNTER, .timestamp = ts };
			ev.u64.step_counter = step_base + step_session;
			push(&ev);
		}
	}
}

/* ---------------------------------------------------------------- significant motion */

static int smd_inst = -1;

static int smd_apply(void)
{
	if (st[H_SMD].enabled && smd_inst < 0) {
		static struct smd_req_02 rq;
		static struct smd_resp_02 rs;
		memset(&rq, 0, sizeof(rq));
		memset(&rs, 0, sizeof(rs));
		rq.tlv10_valid = 1;
		rq.tlv10.f0 = 0;	/* apps processor */
		rq.tlv10.f1 = 1;	/* wake it up */
		int ret = qc_request(&smd, 2, &rq, smd_req_02_ei, &rs, smd_resp_02_ei);
		if (ret || rs.tlv02.f0 || !rs.tlv10_valid)
			return ret ? ret : -EIO;
		smd_inst = rs.tlv10;
	} else if (!st[H_SMD].enabled && smd_inst >= 0) {
		static struct smd_req_03 rq;
		static struct smd_resp_03 rs;
		rq.tlv01 = smd_inst;
		qc_request(&smd, 3, &rq, smd_req_03_ei, &rs, smd_resp_03_ei);
		smd_inst = -1;
	}
	return 0;
}

static void *smd_disable_thread(void *arg)
{
	(void)arg;
	pthread_mutex_lock(&slock);
	st[H_SMD].enabled = false;
	smd_apply();
	pthread_mutex_unlock(&slock);
	return NULL;
}

static void smd_ind(struct qclient *c, unsigned msgid, struct qrtr_packet *pkt)
{
	static struct smd_ind_05 ind;
	unsigned t;
	pthread_t thr;

	(void)c;
	if (msgid != 5)
		return;
	memset(&ind, 0, sizeof(ind));
	if (qmi_decode_message(&ind, &t, pkt, QMI_INDICATION, 5, smd_ind_05_ei) < 0 || ind.tlv01 != smd_inst)
		return;
	if (ind.tlv03.f0 != 2)	/* 2 = motion; the first report states "no motion" */
		return;
	sensors_event_t ev = { .version = sizeof(ev), .sensor = H_SMD, .type = SENSOR_TYPE_SIGNIFICANT_MOTION,
			       .timestamp = ind.tlv02 ? dsp_to_boottime(ind.tlv02) : boottime_ns() };
	ev.data[0] = 1.0f;
	push(&ev);
	/* one-shot: disarm (not from the reader thread, which delivers the response) */
	if (!pthread_create(&thr, NULL, smd_disable_thread, NULL))
		pthread_detach(thr);
}

/* ---------------------------------------------------------------- HAL entry points */

static int apply(int h)
{
	if (h >= H_ACCEL && h <= H_PROX)
		return smgr_apply(h);
	if (h == H_STEP_DETECTOR || h == H_STEP_COUNTER)
		return ped_apply();
	if (h == H_SMD)
		return smd_apply();
	return -EINVAL;
}

static int dev_activate(struct sensors_poll_device_t *dev, int h, int en)
{
	(void)dev;
	if (h <= 0 || h >= H_COUNT)
		return -EINVAL;
	pthread_mutex_lock(&slock);
	if (st[h].enabled != !!en) {
		st[h].enabled = !!en;
		st[h].have_last = false;
		int ret = apply(h);
		if (ret && en)
			st[h].enabled = false;
		pthread_mutex_unlock(&slock);
		return ret;
	}
	pthread_mutex_unlock(&slock);
	return 0;
}

static int dev_batch(struct sensors_poll_device_1 *dev, int h, int flags, int64_t period, int64_t latency)
{
	(void)dev; (void)flags;
	if (h <= 0 || h >= H_COUNT)
		return -EINVAL;
	pthread_mutex_lock(&slock);
	st[h].period_ns = period;
	st[h].latency_ns = latency;
	int ret = 0;
	if (st[h].enabled && h <= H_PROX)
		ret = smgr_apply(h);
	pthread_mutex_unlock(&slock);
	return ret;
}

static int dev_set_delay(struct sensors_poll_device_t *dev, int h, int64_t ns)
{
	return dev_batch((struct sensors_poll_device_1 *)dev, h, 0, ns, 0);
}

static int dev_flush(struct sensors_poll_device_1 *dev, int h)
{
	(void)dev;
	if (h <= 0 || h >= H_COUNT || (sensor_list[h - 1].flags & SENSOR_FLAG_ONE_SHOT_MODE))
		return -EINVAL;
	pthread_mutex_lock(&slock);
	bool batched = st[h].enabled && st[h].latency_ns > 0 && h <= H_PROX;
	if (batched) {
		/* re-arm without latency: the DSP sends what it holds, then batch again */
		int64_t lat = st[h].latency_ns;
		st[h].latency_ns = 0;
		smgr_apply(h);
		st[h].latency_ns = lat;
		smgr_apply(h);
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

static int sensors_count;

static int init_dsp(void)
{
	smgr.ind = smgr_ind;
	ped.ind = ped_ind;
	smd.ind = smd_ind;
	pthread_t thr;
	int ret = qc_start(&tsvc);
	if (!ret) {
		time_sync();
		if (!pthread_create(&thr, NULL, time_thread, NULL))
			pthread_detach(thr);
	}
	if (ret || qc_start(&smgr)) {
		ALOGE("sensor core not available");
		return -ENODEV;
	}
	sensors_count = H_SMD - 1;	/* physical sensors */
	if (!qc_start(&ped))
		sensors_count = H_STEP_COUNTER;
	if (sensors_count == H_STEP_COUNTER && !qc_start(&smd))
		sensors_count = H_SMD;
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
	return sensors_count;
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
