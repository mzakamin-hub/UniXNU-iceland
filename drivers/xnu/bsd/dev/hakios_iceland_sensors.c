/*
 * The OnePlus Pad 4's (iceland) sensors for macOS: a client of the ADSP service (hakios_iceland_adsp.h, iceadsp=1).
 *
 * Every sensor of the Pad sits behind the audio DSP's sensor hub (accelerometer + gyroscope BMI3x0, light + proximity
 * STK36C01, magnetometer AK09919, the cover's hall sensor BU52053NVX); none is on a bus the application processor
 * owns. The hub speaks the "SNS client" QMI service 400 over QRTR, and its sensors PD reads its registry and configs
 * over FastRPC from the delivery's pack (sensors.tar; iceadsp_frpc_serve). The messages are protobuf; the interface
 * facts (field numbers, message numbers) are those of hakios_iceland_adsp.c's level 11, which read them from libssc's
 * .proto files (no libssc code, it is GPL-3.0).
 *
 *   icesns=1        (with iceadsp=1) the accelerometer, streaming at icesns_rate Hz (default 5), and the light sensor,
 *                   reporting on change; gyro, proximity, hall and mag are looked up only (found or not)
 *   icesns=2        also for information: proximity and hall enabled on change, gyro and mag streamed for
 *                   icesns_info s (default 6), their first samples in the log
 *   icesns_at=S     the client starts S s after this init (default 15)
 *   icesns_secs=S   the client stops its sensors and releases the DSP after S s of running (default 0: never; the
 *                   run's end stops them through the service)
 *   icesns_fake_orient=N   nobody holds the Pad: icesns_fake_at s after the start (default 150) made-up accelerometer
 *                   samples step the orientation through the edges 0, 1, 2, 3, 0, N s each, through the same path
 *                   as the hub's (the sysctls, the HID reports); the real samples are left out meanwhile. No DSP
 *                   is needed for it.
 *   icesns_test=1   without any DSP (QEMU): made-up indications through the receive path and the orientation rule;
 *                   one PASS / FAIL line. Nothing is sent, no register is touched.
 * Results:
 *   kern.iceaccel_x/_y/_z/_seq (mm/s2) and kern.icelux/_acc/_seq (milli-lux): hakios_iceland_adsp.c's sysctls
 *   kern.iceorient      which edge of the Pad is up: -1 not known yet, 0 the sensor's +X (the stand's landscape, the
 *                       panel's native picture upright), 1 its +Y, 2 its -X (upside down), 3 its -Y; lying flat or
 *                       on a diagonal keeps the last answer. kern.iceorient_seq counts the changes.
 * This file writes no register: its only effects are QMI messages to the hub (lookups, enable, disable).
 * Lines go to the kernel log, prefixed "icesns:".
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>
#include <sys/sysctl.h>
#include "hakios_iceland_adsp.h"

void hakios_iceland_sensors_init(void);
#if defined(XNU_TARGET_OS_OSX)
/*
 * macOS: each accelerometer sample as the HID motion sensor's report (iokit/Native/IcelandHid/IcelandHidProbe.cpp;
 * returns at once without icehid_sns=1): mm/s2 on the three axes, and the edge that is up (kern.iceorient).
 */
extern void iceland_hid_sensor(int ax_mm, int ay_mm, int az_mm, int orient);
#endif

#define SNS_QMI_SERVICE         400
#define QMI_REQUEST             0
#define QMI_RESPONSE            2
#define QMI_INDICATION          4
#define SNS_MSG_CONTROL         0x20
#define SNS_IND_SMALL           0x21
#define SNS_IND_LARGE           0x22
#define SNS_SUID_UID            0xababababababababull
#define SNS_REQ_SUID            512
#define SNS_REQ_STREAM          513             /* enable, continuous: {1 float sample_rate} */
#define SNS_REQ_ON_CHANGE       514             /* enable, reports on change: no body */
#define SNS_REQ_DISABLE         10
#define SNS_EVENT_CONFIG        768             /* (also the SUID sensor's answer) */
#define SNS_MEASUREMENT         1025

enum { S_ACCEL, S_LIGHT, S_GYRO, S_PROX, S_HALL, S_MAG, S_COUNT };
static const struct {
	const char *type;
	uint8_t stream;         /* 1: SNS_REQ_STREAM, 0: SNS_REQ_ON_CHANGE */
	uint8_t level;          /* enabled from this icesns= on */
} sns_kind[S_COUNT] = {
	{ "accel", 1, 1 }, { "ambient_light", 0, 1 }, { "gyro", 1, 2 }, { "proximity", 0, 2 }, { "hall", 0, 2 }, { "mag", 1, 2 },
};

struct sns_one {
	uint64_t low, high;
	uint32_t samples, others;
	bool answered, found, on, acked;
};

struct sns_state {
	struct iceadsp_client client;
	struct sns_one s[S_COUNT];
	uint64_t at, ready_at, run_at, status_at;
	uint32_t port, node, sport, txn, level, rate, info_s, hold;
	uint32_t responses, bad_results, indications, unknown;
	unsigned step, idx, tries;
	int cand, cand_n;
	bool server, info_off, want_stop, stopped;
	volatile bool fake_active;     /* icesns_fake_orient: the made-up samples own the orientation */
};
static struct sns_state *sns;           /* (from kalloc: the kernel's __DATA is at its limit) */

static int ice_orient = -1, ice_orient_seq;
SYSCTL_INT(_kern, OID_AUTO, iceorient, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_orient, 0, "iceland: the edge that is up");
SYSCTL_INT(_kern, OID_AUTO, iceorient_seq, CTLFLAG_RD | CTLFLAG_LOCKED, &ice_orient_seq, 0, "iceland: its changes");

static void say(const char *fmt, ...) __printflike(1, 2);

static void
say(const char *fmt, ...)
{
	char line[320];
	va_list ap;

	va_start(ap, fmt);
	(void)vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	printf("icesns: %s", line);
}

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

static inline uint32_t
le16(const uint8_t *p)
{
	return (uint32_t)p[0] | ((uint32_t)p[1] << 8);
}

static inline uint32_t
le32(const uint8_t *p)
{
	return le16(p) | (le16(p + 2) << 16);
}

static uint8_t *
pb_varint(uint8_t *o, uint64_t v)
{
	do {
		*o++ = (uint8_t)((v & 0x7f) | (v > 0x7f ? 0x80 : 0));
		v >>= 7;
	} while (v != 0);
	return o;
}

static uint8_t *
pb_fixed(uint8_t *o, uint64_t v, unsigned bytes)
{
	for (unsigned i = 0; i < bytes; i++) {
		*o++ = (uint8_t)(v >> (8 * i));
	}
	return o;
}

/* one protobuf field: *field, *wire, the value (varint / fixed) or the bytes; NULL at the end or on an error */
static const uint8_t *
pb_next(const uint8_t *p, const uint8_t *end, uint32_t *field, uint32_t *wire, uint64_t *v, const uint8_t **b,
    uint32_t *blen)
{
	uint64_t key = 0, x = 0;
	unsigned s = 0;

	if (p >= end) {
		return NULL;
	}
	while (p < end && s < 64) {
		key |= (uint64_t)(*p & 0x7f) << s;
		s += 7;
		if (!(*p++ & 0x80)) {
			break;
		}
	}
	*field = (uint32_t)(key >> 3);
	*wire = (uint32_t)(key & 7);
	*v = 0;
	*b = NULL;
	*blen = 0;
	if (*wire == 0 || *wire == 2) {
		for (s = 0; p < end && s < 64;) {
			x |= (uint64_t)(*p & 0x7f) << s;
			s += 7;
			if (!(*p++ & 0x80)) {
				break;
			}
		}
		if (*wire == 0) {
			*v = x;
			return p;
		}
		if (x > (uint64_t)(end - p)) {
			return NULL;
		}
		*b = p;
		*blen = (uint32_t)x;
		return p + x;
	}
	if (*wire == 1 || *wire == 5) {
		unsigned n = *wire == 1 ? 8 : 4;

		if ((uint64_t)(end - p) < n) {
			return NULL;
		}
		for (unsigned i = 0; i < n; i++) {
			x |= (uint64_t)p[i] << (8 * i);
		}
		*v = x;
		return p + n;
	}
	return NULL;
}

/* a float's bits as milli-units (the kernel's printf has no %f) */
static int32_t
milli(uint32_t bits)
{
	int exp = (int)((bits >> 23) & 0xff) - 127, sign = (bits >> 31) ? -1 : 1;
	uint64_t m = ((uint64_t)(bits & 0x7fffff) | 0x800000) * 1000;

	if (((bits >> 23) & 0xff) == 0 || exp < -20) {
		return 0;
	}
	if (exp > 20) {
		return sign * 2000000000;
	}
	m = exp >= 23 ? m << (exp - 23) : m >> (23 - exp);
	return sign * (int32_t)m;
}

/* a small whole number as a float's bits */
static uint32_t
float_bits(uint32_t n)
{
	int top = 31;

	if (n == 0) {
		return 0;
	}
	while (!(n & (1u << top))) {
		top--;
	}
	n = top > 23 ? n >> (top - 23) : n << (23 - top);
	return ((uint32_t)(top + 127) << 23) | (n & 0x7fffff);
}

/* one SscClientRequest in a QMI control request (report type large); only from the service's callbacks */
static bool
sns_request(uint64_t low, uint64_t high, uint32_t msg_id, const uint8_t *msg, uint32_t msg_len, const char *what)
{
	uint8_t pb[120], qmi[160], *o = pb, *q = qmi;
	uint32_t pb_len;

	if (msg_len > 60) {
		return false;
	}
	*o++ = 0x0a; *o++ = 18;                                         /* 1 uid */
	*o++ = 0x09; o = pb_fixed(o, low, 8);
	*o++ = 0x11; o = pb_fixed(o, high, 8);
	*o++ = 0x15; o = pb_fixed(o, msg_id, 4);                        /* 2 msg_id */
	*o++ = 0x1a; *o++ = 4; *o++ = 0x08; *o++ = 1; *o++ = 0x10; *o++ = 0;   /* 3 config: APPS, wakeup */
	*o++ = 0x22;                                                    /* 4 request */
	if (msg_len != 0) {
		o = pb_varint(o, 2 + msg_len);
		*o++ = 0x12;
		o = pb_varint(o, msg_len);
		memcpy(o, msg, msg_len);
		o += msg_len;
	} else {
		*o++ = 0;
	}
	pb_len = (uint32_t)(o - pb);
	*q++ = QMI_REQUEST;
	q = pb_fixed(q, sns->txn, 2);
	q = pb_fixed(q, SNS_MSG_CONTROL, 2);
	q = pb_fixed(q, 3 + 2 + pb_len + 3 + 1, 2);
	*q++ = 0x01; q = pb_fixed(q, 2 + pb_len, 2); q = pb_fixed(q, pb_len, 2);
	memcpy(q, pb, pb_len);
	q += pb_len;
	*q++ = 0x10; q = pb_fixed(q, 1, 2); *q++ = 1;                   /* report type large */
	if (!iceadsp_qrtr_send(sns->port, sns->node, sns->sport, qmi, (uint32_t)(q - qmi))) {
		say("> %s NOT SENT\n", what);
		return false;
	}
	say("> %s (txn %u, msg %u)\n", what, sns->txn, msg_id);
	sns->txn = (sns->txn + 1) & 0xffff;
	return true;
}

static bool
sns_suid(unsigned i)
{
	uint8_t m[40], *o = m;
	uint32_t n = (uint32_t)strlen(sns_kind[i].type);

	*o++ = 0x0a; *o++ = (uint8_t)n;
	memcpy(o, sns_kind[i].type, n);
	o += n;
	*o++ = 0x10; *o++ = 0;                  /* enable_updates false */
	*o++ = 0x18; *o++ = 1;                  /* only_default_values true */
	sns->s[i].answered = false;
	return sns_request(SNS_SUID_UID, SNS_SUID_UID, SNS_REQ_SUID, m, (uint32_t)(o - m), sns_kind[i].type);
}

static void
sns_enable(unsigned i, bool on)
{
	struct sns_one *s = &sns->s[i];
	char what[48];
	uint8_t m[8], *o = m;

	snprintf(what, sizeof(what), "%s %s", sns_kind[i].type, on ? (sns_kind[i].stream ? "stream" : "on change") : "off");
	if (on && sns_kind[i].stream) {
		*o++ = 0x0d;
		o = pb_fixed(o, float_bits(sns->rate), 4);
	}
	if (sns_request(s->low, s->high, !on ? SNS_REQ_DISABLE : sns_kind[i].stream ? SNS_REQ_STREAM : SNS_REQ_ON_CHANGE, m,
	    (uint32_t)(o - m), what)) {
		s->on = on;
	}
}

/*
 * Which edge is up, from one sample (mm/s2; the accelerometer reads +g on the axis that points up). An edge counts
 * when its axis holds more than twice the other in-plane axis and the Pad is not near flat; it becomes the answer
 * after sns->hold samples in a row. Flat and diagonal samples change nothing.
 */
static void
sns_orient(int x, int y, int z)
{
	int ax = x < 0 ? -x : x, ay = y < 0 ? -y : y, az = z < 0 ? -z : z, cand = -1;

	if (az < 8500 && (ax > 4000 || ay > 4000)) {
		if (ax >= 2 * ay) {
			cand = x > 0 ? 0 : 2;
		} else if (ay >= 2 * ax) {
			cand = y > 0 ? 1 : 3;
		}
	}
	if (cand < 0) {
		sns->cand_n = 0;
		return;
	}
	sns->cand_n = cand == sns->cand ? sns->cand_n + 1 : 1;
	sns->cand = cand;
	if (cand != ice_orient && sns->cand_n >= (int)sns->hold) {
		static const char *const edge[4] = { "+X (the stand's landscape)", "+Y", "-X (upside down)", "-Y" };

		ice_orient = cand;
		ice_orient_seq++;
		say("ORIENT %d: the sensor's %s edge is up (x %d y %d z %d mm/s2), change %d\n", cand, edge[cand], x, y, z,
		    ice_orient_seq);
	}
}

/* one accelerometer sample to everything that reads it: the sysctls, the orientation, the HID motion sensor */
static void
sns_feed_accel(int x, int y, int z)
{
	iceadsp_sns_accel(x, y, z);
	sns_orient(x, y, z);
#if defined(XNU_TARGET_OS_OSX)
	iceland_hid_sensor(x, y, z, ice_orient);
#endif
}

/* up to three floats of a measurement's field 1 (plain or packed), its accuracy (field 2) */
static unsigned
sns_floats(const uint8_t *m, uint32_t len, uint32_t out[3], uint32_t *accuracy)
{
	const uint8_t *p = m, *end = m + len, *b;
	uint32_t f, w, bl;
	uint64_t v;
	unsigned n = 0;

	while ((p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL) {
		if (f == 1 && w == 5 && n < 3) {
			out[n++] = (uint32_t)v;
		} else if (f == 1 && w == 2) {
			for (uint32_t i = 0; i + 4 <= bl && n < 3; i += 4) {
				out[n++] = le32(b + i);
			}
		} else if (f == 2 && w == 0) {
			*accuracy = (uint32_t)v;
		}
	}
	return n;
}

/* a message nobody decodes here: its number and first fields, a few times per sensor */
static void
sns_other(const char *type, struct sns_one *s, uint32_t msg_id, const uint8_t *m, uint32_t len)
{
	const uint8_t *p = m, *end = m + len, *b;
	char text[120];
	uint32_t f, w, bl;
	uint64_t v;
	int t = 0;

	if (s != NULL && s->others++ >= 8) {
		return;
	}
	if (s == NULL && sns->unknown++ >= 12) {
		return;
	}
	text[0] = 0;
	for (int k = 0; k < 4 && t < (int)sizeof(text) - 40 && (p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL; k++) {
		if (w == 2) {
			t += snprintf(text + t, sizeof(text) - (size_t)t, " f%u=[%u B]", f, bl);
		} else {
			t += snprintf(text + t, sizeof(text) - (size_t)t, " f%u=%#llx", f, v);
		}
	}
	say("< %s: msg %u, %u bytes:%s\n", type, msg_id, len, text);
}

/* one SscClientResponse body */
static void
sns_body(uint64_t low, uint64_t high, uint32_t msg_id, const uint8_t *m, uint32_t len)
{
	const uint8_t *p = m, *end = m + len, *b;
	uint32_t f, w, bl, val[3] = { 0, 0, 0 }, accuracy = 0;
	uint64_t v;
	unsigned i, n;

	if (low == SNS_SUID_UID && high == SNS_SUID_UID && msg_id == SNS_EVENT_CONFIG) {
		char type[24] = { 0 };
		uint64_t ul = 0, uh = 0;
		unsigned uids = 0;

		while ((p = pb_next(p, end, &f, &w, &v, &b, &bl)) != NULL) {
			if (f == 1 && w == 2) {
				memcpy(type, b, bl < sizeof(type) - 1 ? bl : sizeof(type) - 1);
			} else if (f == 2 && w == 2) {
				const uint8_t *r = b, *re = b + bl, *bb;
				uint32_t ff, ww, bbl;
				uint64_t vv;

				while ((r = pb_next(r, re, &ff, &ww, &vv, &bb, &bbl)) != NULL) {
					if (ff == 1 && uids == 0) {
						ul = vv;
					} else if (ff == 2 && uids == 0) {
						uh = vv;
					}
				}
				uids++;
			}
		}
		say("< SUID \"%s\": %u sensor(s)%s\n", type, uids, uids ? "" : " -- NONE");
		for (i = 0; i < S_COUNT; i++) {
			if (strcmp(type, sns_kind[i].type) == 0) {
				sns->s[i].answered = true;
				sns->s[i].found = uids != 0;
				sns->s[i].low = ul;
				sns->s[i].high = uh;
			}
		}
		return;
	}
	for (i = 0; i < S_COUNT; i++) {
		if (sns->s[i].found && sns->s[i].low == low && sns->s[i].high == high) {
			break;
		}
	}
	if (i == S_COUNT) {
		sns_other("an unknown sensor", NULL, msg_id, m, len);
		return;
	}
	if (msg_id == SNS_EVENT_CONFIG) {
		if (!sns->s[i].acked) {
			say("< %s: its configuration came (%u bytes): enabled\n", sns_kind[i].type, len);
		}
		sns->s[i].acked = true;
		return;
	}
	if (msg_id != SNS_MEASUREMENT || (i != S_ACCEL && i != S_LIGHT && i != S_GYRO && i != S_MAG)) {
		sns->s[i].samples += msg_id > SNS_EVENT_CONFIG;
		sns_other(sns_kind[i].type, &sns->s[i], msg_id, m, len);
		return;
	}
	n = sns_floats(m, len, val, &accuracy);
	if (n == 0) {
		sns_other(sns_kind[i].type, &sns->s[i], msg_id, m, len);
		return;
	}
	sns->s[i].samples++;
	if (i == S_LIGHT) {
		int mlux = milli(val[0]);

		mlux = mlux < 0 ? 0 : mlux;
		iceadsp_sns_lux(mlux, (int)accuracy);
		if (sns->s[i].samples <= 10 || sns->s[i].samples % 250 == 0) {
			say("< LIGHT %u: %d.%03d lux (accuracy %u)\n", sns->s[i].samples, mlux / 1000, mlux % 1000, accuracy);
		}
		return;
	}
	{
		int x = milli(val[0]), y = milli(val[1]), z = milli(val[2]);

		if (i == S_ACCEL && !sns->fake_active) {
			sns_feed_accel(x, y, z);
		}
		if (sns->s[i].samples <= (i == S_ACCEL ? 10u : 5u) || (i == S_ACCEL && sns->s[i].samples % 1500 == 0)) {
			say("< %s %u: x %d y %d z %d (milli-units, accuracy %u)\n", i == S_ACCEL ? "ACCEL" : sns_kind[i].type,
			    sns->s[i].samples, x, y, z, accuracy);
		}
	}
}

/* a QMI packet from the service: the control response, or an indication with an SscClientResponse */
static void
sns_qmi(const uint8_t *p, uint32_t len)
{
	uint32_t type, msg, mlen, at, data_len = 0, result = ~0u, error = ~0u;
	const uint8_t *data = NULL;

	if (len < 7) {
		return;
	}
	type = p[0];
	msg = le16(p + 3);
	mlen = le16(p + 5);
	if (mlen > len - 7) {
		return;
	}
	for (at = 7; at + 3 <= 7 + mlen;) {
		uint32_t t = p[at], l = le16(p + at + 1);

		if (at + 3 + l > 7 + mlen) {
			break;
		}
		if (t == 0x02 && type == QMI_RESPONSE && l >= 4) {
			result = le16(p + at + 3);
			error = le16(p + at + 5);
		} else if (t == 0x02 && type == QMI_INDICATION && l >= 2) {
			data_len = le16(p + at + 3) < l - 2 ? le16(p + at + 3) : l - 2;
			data = p + at + 5;
		}
		at += 3 + l;
	}
	if (type == QMI_RESPONSE) {
		sns->responses++;
		if (result != 0) {
			sns->bad_results++;
			say("< response txn %u: result %u error %u\n", le16(p + 1), result, error);
		}
		return;
	}
	if (type != QMI_INDICATION || (msg != SNS_IND_SMALL && msg != SNS_IND_LARGE) || data == NULL) {
		return;
	}
	sns->indications++;
	{
		const uint8_t *q = data, *end = data + data_len, *b;
		uint32_t f, w, bl;
		uint64_t v, low = 0, high = 0;

		while ((q = pb_next(q, end, &f, &w, &v, &b, &bl)) != NULL) {
			const uint8_t *r = b, *re = b + bl, *bb, *m = NULL;
			uint32_t ff, ww, bbl, ml = 0, mid = 0;
			uint64_t vv;

			if (w != 2) {
				continue;
			}
			while ((r = pb_next(r, re, &ff, &ww, &vv, &bb, &bbl)) != NULL) {
				if (f == 1 && ff == 1) {
					low = vv;
				} else if (f == 1 && ff == 2) {
					high = vv;
				} else if (f == 2 && ff == 1) {
					mid = (uint32_t)vv;
				} else if (f == 2 && ff == 3 && ww == 2) {
					m = bb;
					ml = bbl;
				}
			}
			if (f == 2) {
				sns_body(low, high, mid, m != NULL ? m : b, ml);
			}
		}
	}
}

static void
sns_status(const char *why)
{
	say("%s: accel %u samples, light %u, gyro %u, proximity %u, hall %u, mag %u; orient %d (%d changes); %u indications, "
	    "%u responses (%u refused)\n", why, sns->s[S_ACCEL].samples, sns->s[S_LIGHT].samples, sns->s[S_GYRO].samples,
	    sns->s[S_PROX].samples, sns->s[S_HALL].samples, sns->s[S_MAG].samples, ice_orient, ice_orient_seq,
	    sns->indications, sns->responses, sns->bad_results);
}

/* ---- the service's callbacks (its pump thread) ---- */
static void
sns_ready(__unused struct iceadsp_client *c)
{
	for (unsigned i = 0; i < S_COUNT; i++) {
		sns->s[i].answered = sns->s[i].found = sns->s[i].on = sns->s[i].acked = false;
	}
	sns->step = 0;
	sns->idx = sns->tries = 0;
	sns->info_off = sns->stopped = false;
	sns->ready_at = now_us();
	say("the DSP is ready; the hub's service %s\n", sns->server ? "is known" : "is not announced yet");
}

static void
sns_server(__unused struct iceadsp_client *c, __unused uint32_t service, uint32_t instance, uint32_t node, uint32_t port,
    bool gone)
{
	say("the hub's service 400 (instance %#x) at %u:%u %s\n", instance, node, port, gone ? "is GONE" : "is there");
	sns->server = !gone;
	if (!gone) {
		sns->node = node;
		sns->sport = port;
	}
}

static void
sns_packet(__unused struct iceadsp_client *c, __unused uint32_t node, __unused uint32_t port, const uint8_t *data,
    uint32_t len)
{
	sns_qmi(data, len);
}

static void
sns_all_off(void)
{
	for (unsigned i = 0; i < S_COUNT; i++) {
		if (sns->s[i].on) {
			sns_enable(i, false);
		}
	}
}

static void
sns_tick(__unused struct iceadsp_client *c)
{
	uint64_t now = now_us();
	struct sns_one *s;

	switch (sns->step) {
	case 0:         /* the service known, and 2 s for the hub after the file server's turn */
		if (sns->server && now - sns->ready_at > 2000000ull) {
			sns->step = 1;
			sns->idx = sns->tries = 0;
			(void)sns_suid(0);
			sns->at = now;
		}
		break;
	case 1:         /* the lookups, one at a time; the accelerometer's again while the hub still lists none */
		s = &sns->s[sns->idx];
		if (now - sns->at < (s->answered && (s->found || sns->idx != S_ACCEL) ? 100000ull : 2000000ull)) {
			break;
		}
		if (sns->idx == S_ACCEL && !s->found && sns->tries < 15) {
			sns->tries++;
		} else if (++sns->idx == S_COUNT) {
			sns->step = 2;
			break;
		}
		(void)sns_suid(sns->idx);
		sns->at = now;
		break;
	case 2:
		for (unsigned i = 0; i < S_COUNT; i++) {
			if (sns->s[i].found && sns->level >= sns_kind[i].level) {
				sns_enable(i, true);
			}
		}
		say("lookups done: accel %s, light %s, gyro %s, proximity %s, hall %s, mag %s%s\n", sns->s[S_ACCEL].found ?
		    "found" : "NOT FOUND", sns->s[S_LIGHT].found ? "found" : "NOT FOUND", sns->s[S_GYRO].found ? "found" : "none",
		    sns->s[S_PROX].found ? "found" : "none", sns->s[S_HALL].found ? "found" : "none", sns->s[S_MAG].found ?
		    "found" : "none", sns->s[S_ACCEL].found || sns->s[S_LIGHT].found ? "" : " -- NOTHING TO READ");
		sns->run_at = sns->status_at = now;
		sns->step = 3;
		break;
	case 3:
		if (!sns->info_off && now - sns->run_at > (uint64_t)sns->info_s * 1000000ull) {
			sns->info_off = true;   /* the two streams that are only information end here */
			if (sns->s[S_GYRO].on) {
				sns_enable(S_GYRO, false);
			}
			if (sns->s[S_MAG].on) {
				sns_enable(S_MAG, false);
			}
			sns_status("first look");
		}
		if (now - sns->status_at > 60000000ull) {
			sns->status_at = now;
			sns_status("status");
		}
		if (sns->want_stop) {
			sns_all_off();
			sns_status("stopped (icesns_secs)");
			sns->step = 4;
			sns->at = now;
		}
		break;
	case 4:         /* 300 ms for the answers, then the thread releases */
		if (now - sns->at > 300000ull) {
			sns->stopped = true;
		}
		break;
	}
}

static void
sns_stop(__unused struct iceadsp_client *c)
{
	sns_all_off();
	sns_status("the run ends");
	sns->stopped = true;
}

static void
sns_crashed(__unused struct iceadsp_client *c)
{
	say("the DSP went down: the sensors are looked up again when it is back\n");
	sns->server = false;
	sns->step = 0;
}

/* ---- icesns_test=1: the receive path and the orientation rule on made-up indications (no DSP) ---- */
static void
sns_test_ind(uint64_t low, uint64_t high, uint32_t msg_id, const uint8_t *msg, uint32_t msg_len)
{
	uint8_t body[80], pb[120], qmi[160], *o = body, *q = qmi;
	uint32_t body_len, pb_len;

	*o++ = 0x0d; o = pb_fixed(o, msg_id, 4);
	*o++ = 0x11; o = pb_fixed(o, 19200000, 8);
	*o++ = 0x1a; *o++ = (uint8_t)msg_len;
	memcpy(o, msg, msg_len);
	body_len = (uint32_t)(o - body) + msg_len;
	o = pb;
	*o++ = 0x0a; *o++ = 18;
	*o++ = 0x09; o = pb_fixed(o, low, 8);
	*o++ = 0x11; o = pb_fixed(o, high, 8);
	*o++ = 0x12; *o++ = (uint8_t)body_len;
	memcpy(o, body, body_len);
	pb_len = (uint32_t)(o - pb) + body_len;
	*q++ = QMI_INDICATION;
	q = pb_fixed(q, 0, 2);
	q = pb_fixed(q, SNS_IND_LARGE, 2);
	q = pb_fixed(q, 3 + 8 + 3 + 2 + pb_len, 2);
	*q++ = 0x01; q = pb_fixed(q, 8, 2); q = pb_fixed(q, 1, 8);
	*q++ = 0x02; q = pb_fixed(q, 2 + pb_len, 2); q = pb_fixed(q, pb_len, 2);
	memcpy(q, pb, pb_len);
	sns_qmi(qmi, (uint32_t)(q - qmi) + pb_len);
}

static void
sns_test_suid(const char *type, uint64_t low, uint64_t high)
{
	uint8_t m[60], *o = m;
	uint32_t n = (uint32_t)strlen(type);

	*o++ = 0x0a; *o++ = (uint8_t)n;
	memcpy(o, type, n);
	o += n;
	*o++ = 0x12; *o++ = 18;
	*o++ = 0x09; o = pb_fixed(o, low, 8);
	*o++ = 0x11; o = pb_fixed(o, high, 8);
	sns_test_ind(SNS_SUID_UID, SNS_SUID_UID, SNS_EVENT_CONFIG, m, (uint32_t)(o - m));
}

static void
sns_test_xyz(uint64_t low, uint32_t x, uint32_t y, uint32_t z, bool packed)
{
	uint8_t m[24], *o = m;

	if (packed) {
		*o++ = 0x0a; *o++ = 12; o = pb_fixed(o, x, 4); o = pb_fixed(o, y, 4); o = pb_fixed(o, z, 4);
	} else {
		*o++ = 0x0d; o = pb_fixed(o, x, 4); *o++ = 0x0d; o = pb_fixed(o, y, 4); *o++ = 0x0d; o = pb_fixed(o, z, 4);
	}
	*o++ = 0x10; *o++ = 3;
	sns_test_ind(low, 0x5555666677778888ull, SNS_MEASUREMENT, m, (uint32_t)(o - m));
}

static void
sns_selftest(void)
{
	static const uint8_t lux[] = { 0x0d, 0x00, 0x00, 0xd0, 0x40, 0x0d, 0x00, 0x00, 0xc8, 0x42, 0x10, 0x03 };  /* 6.5 */
	int o1, o2, o3, z, mlux;
	bool ok;

	sns->hold = 3;
	sns_test_suid("accel", 0x1111, 0x5555666677778888ull);
	sns_test_suid("ambient_light", 0x2222, 0x5555666677778888ull);
	for (int i = 0; i < 4; i++) {
		sns_test_xyz(0x1111, 0x41028f5c, 0x3ca3d70a, 0x40beb852, false);       /* 8.16 0.02 5.96: the stand */
	}
	o1 = ice_orient;
	for (int i = 0; i < 4; i++) {
		sns_test_xyz(0x1111, 0x3dcccccd, 0xc1100000, 0x40000000, true);        /* 0.1 -9.0 2.0: the -Y edge up */
	}
	o2 = ice_orient;
	for (int i = 0; i < 4; i++) {
		sns_test_xyz(0x1111, 0, 0, 0x411ccccd, false);                         /* 0 0 9.8: flat */
	}
	o3 = ice_orient;
	sns_test_ind(0x2222, 0x5555666677778888ull, SNS_MEASUREMENT, lux, sizeof(lux));
	z = iceadsp_sns_test_read(0);
	mlux = iceadsp_sns_test_read(1);
	ok = o1 == 0 && o2 == 3 && o3 == 3 && ice_orient_seq == 2 && z >= 9799 && z <= 9801 && mlux == 6500 &&
	    sns->s[S_ACCEL].samples == 12 && sns->s[S_LIGHT].samples == 1 && sns->s[S_ACCEL].found && sns->s[S_LIGHT].found;
	say("selftest %s: orient %d, %d, %d (wanted 0, 3, 3), %d changes (2), accel z %d mm/s2 (9800), light %d milli-lux "
	    "(6500), %u + %u samples (12 + 1); the values stay in the sysctls\n", ok ? "PASS" : "FAIL", o1, o2, o3,
	    ice_orient_seq, z, mlux, sns->s[S_ACCEL].samples, sns->s[S_LIGHT].samples);
}

static void
sns_main(void *parameter, __unused wait_result_t result)
{
	uint32_t at_s = (uint32_t)(uintptr_t)parameter, secs = 0;
	int r;

	PE_parse_boot_argn("icesns_secs", &secs, sizeof(secs));
	delay_for_interval(at_s * 1000, NSEC_PER_MSEC);
	sns->client.name = "icesns";
	sns->client.ready = sns_ready;
	sns->client.tick = sns_tick;
	sns->client.stop = sns_stop;
	sns->client.crashed = sns_crashed;
	r = iceadsp_acquire(&sns->client);
	if (r != 0) {
		say("REFUSED: the ADSP service did not take us (%d; iceadsp=1 is needed): nothing sent\n", r);
		return;
	}
	if (iceadsp_qrtr_register(&sns->client, SNS_QMI_SERVICE, sns_server, sns_packet, &sns->port) != 0) {
		iceadsp_release(&sns->client);
		return;
	}
	(void)iceadsp_frpc_serve(&sns->client, NULL);
	say("level %u: accel at %u Hz + light on change%s; waiting for the DSP\n", sns->level, sns->rate, sns->level >= 2 ?
	    "; gyro, proximity, hall and mag for information" : "");
	if (secs == 0) {
		return;         /* (the run's end stops the sensors through the service) */
	}
	for (uint32_t s = 0; s < secs + 120 && sns->step < 3 && !sns->stopped; s++) {
		delay_for_interval(1000, NSEC_PER_MSEC);
	}
	for (uint32_t s = 0; s < secs && !sns->stopped; s++) {
		delay_for_interval(1000, NSEC_PER_MSEC);
	}
	if (!sns->stopped) {
		sns->want_stop = true;
		for (int i = 0; i < 300 && !sns->stopped; i++) {
			delay_for_interval(10, NSEC_PER_MSEC);
		}
		iceadsp_release(&sns->client);
	}
}

/*
 * icesns_fake_orient=N: the four edges in turn, with nobody holding the Pad (the rotation's unattended tests). 9 m/s2
 * on the edge's axis and 3.9 on z, as on a stand; 5 Hz, so an edge is taken after a second (sns->hold).
 */
static void
sns_fake_main(void *parameter, __unused wait_result_t result)
{
	static const int8_t ex[5] = { 1, 0, -1, 0, 1 }, ey[5] = { 0, 1, 0, -1, 0 };
	uint32_t secs = (uint32_t)(uintptr_t)parameter, at_s = 150;

	PE_parse_boot_argn("icesns_fake_at", &at_s, sizeof(at_s));
	delay_for_interval((at_s > 3600 ? 3600 : at_s) * 1000, NSEC_PER_MSEC);
	sns->fake_active = true;
	for (unsigned k = 0; k < 5; k++) {
		say("FAKE orient step %u of 5: edge %u for %u s (made-up samples; the real accelerometer is left out)\n", k + 1,
		    k & 3, secs);
		for (uint32_t i = 0; i < secs * 5; i++) {
			sns_feed_accel(ex[k] * 9000, ey[k] * 9000, 3900);
			delay_for_interval(200, NSEC_PER_MSEC);
		}
	}
	sns->fake_active = false;
	say("FAKE orient over: orient %d, %d changes in all; the real accelerometer counts again\n", ice_orient,
	    ice_orient_seq);
}

void
hakios_iceland_sensors_init(void)
{
	uint32_t level = 0, test = 0, at_s = 15, svc = 0, fake = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("icesns", &level, sizeof(level)) && iceadsp_share_on()) {
		level = 1;                      /* laneD: the share brings the client (accel + light) with it */
	}
	PE_parse_boot_argn("icesns_test", &test, sizeof(test));
	PE_parse_boot_argn("icesns_fake_orient", &fake, sizeof(fake));
	if (level == 0 && test == 0 && fake == 0) {
		return;
	}
	sns = kalloc_data(sizeof(*sns), Z_WAITOK | Z_ZERO);
	if (sns == NULL) {
		return;
	}
	sns->level = level;
	sns->rate = 5;
	sns->info_s = 6;
	sns->txn = 1;
	sns->cand = -1;
	PE_parse_boot_argn("icesns_rate", &sns->rate, sizeof(sns->rate));
	PE_parse_boot_argn("icesns_info", &sns->info_s, sizeof(sns->info_s));
	sns->rate = sns->rate < 1 ? 1 : sns->rate > 50 ? 50 : sns->rate;
	sns->hold = sns->rate;          /* an edge must hold for about a second */
	if (test != 0) {
		sns_selftest();
		sns->hold = sns->rate;
	}
	if (fake != 0) {
		fake = fake > 600 ? 600 : fake;
		if (kernel_thread_start(sns_fake_main, (void *)(uintptr_t)fake, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
	if (level == 0) {
		return;
	}
	if ((!PE_parse_boot_argn("iceadsp", &svc, sizeof(svc)) || svc == 0) && !iceadsp_share_on()) {
		say("REFUSED: icesns=%u needs iceadsp=1 or iceadsp_share=1 (the ADSP service): nothing started\n", level);
		return;
	}
	PE_parse_boot_argn("icesns_at", &at_s, sizeof(at_s));
	at_s = at_s > 600 ? 600 : at_s;
	if (kernel_thread_start(sns_main, (void *)(uintptr_t)at_s, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
