/* SPDX-License-Identifier: BSD-2-Clause-Patent
 *
 * lane E (24 Nov 2026): the UCSI connector state machine of UniXNU/QcomDwc3 QcomUcsi.h (Copyright (c) 2026, UniXNU
 * contributors, BSD-2-Clause-Patent; read at d4e96f3 / 45f5ed4, research/refs/qcomdwc3-2026-11-16b), re-written in C for
 * xnu's bsd/dev (no C++ enum bases), with two changes: a read answer is handed in as its first bytes plus its length
 * (bsd/dev/hakios_iceland_battery.c keeps only those), and the SET_UOR data-host request is left out (PD charger
 * authentication is sheng's, not ours). "UCSI over Qualcomm PMIC GLINK, one connector: what the port manager says is on
 * the other end of the cable. The order of commands and the message layout follow Linux drivers/usb/typec/ucsi/ucsi.c
 * and ucsi_glink.c. No I/O and no waits: the owner hands in each message and tick, and sends what comes back in out."
 * Linux facts (GPL-2.0, facts only; linux a2e1ea44d3c3 drivers/usb/typec/ucsi/ucsi.h:51-60, 113-158, 345-375): CCI
 * connector [7:1], length [15:8], not supported 25, reset complete 27, busy 28, ack complete 29, error 30, command
 * complete 31; connector status: power operation mode [18:16], connected 19, power direction 20 (1 = we source), partner
 * flags [28:21] (USB 21, alt mode 22), partner type [31:29] (1 DFP, 2 UFP, 3 powered cable, 4 cable + UFP, 5 debug,
 * 6 audio); the RDO [63:32]; orientation bit 86 (UCSI 2.0).
 * Pure: compiled by the kernel and by the host test runs/laneE/tests/t-ucsi.c alike.
 */
#ifndef HAKIOS_ICELAND_UCSI_H
#define HAKIOS_ICELAND_UCSI_H

#define UCSI_OWNER              32779u
#define UCSI_V1_BUFFER          48u
#define UCSI_V2_BUFFER          528u
#define UCSI_MAX_MESSAGE        (12u + UCSI_V2_BUFFER + 4u)
#define UCSI_KEEP               64u     /* the bytes of a read answer the machine looks at: header 12 + 48 */
#define UCSI_OP_READ            0x11u
#define UCSI_OP_WRITE           0x12u
#define UCSI_OP_NOTIFY          0x13u
#define UCSI_OFF_VERSION        0u
#define UCSI_OFF_CCI            4u
#define UCSI_OFF_CONTROL        8u
#define UCSI_OFF_MESSAGE_IN     16u
#define UCSI_CCI_RESET          (1u << 27)
#define UCSI_CCI_BUSY           (1u << 28)
#define UCSI_CCI_ACK            (1u << 29)
#define UCSI_CCI_ERROR          (1u << 30)
#define UCSI_CCI_DONE           (1u << 31)
#define UCSI_CMD_RESET          0x01ull
#define UCSI_CMD_CLEAR_RESET    0x05ull                         /* SET_NOTIFICATION_ENABLE, nothing enabled */
#define UCSI_CMD_ENABLE_ALL     (0x05ull | 0xdbe70000ull)
#define UCSI_CMD_STATUS         (0x12ull | 1ull << 16)          /* GET_CONNECTOR_STATUS, connector 1 */
#define UCSI_CMD_ACK_COMMAND    (0x04ull | 1ull << 17)
#define UCSI_CMD_ACK_CHANGE     (0x04ull | 1ull << 16)
#define UCSI_PARTNER_DFP        1
#define UCSI_PARTNER_UFP        2
#define UCSI_PARTNER_CABLE      3
#define UCSI_PARTNER_CABLE_UFP  4
#define UCSI_POLLS              250     /* polls of 20 ms for one command: 5 s, as QcomDwc3 */

enum {
	UCSI_IDLE, UCSI_FIRST_READ, UCSI_CLEARING, UCSI_RESETTING, UCSI_ENABLING, UCSI_ACK_ENABLE, UCSI_ASK_STATUS,
	UCSI_ACK_STATUS, UCSI_ACK_CHANGE_SENT, UCSI_READY, UCSI_FAILED
};

struct iceland_ucsi {
	int state;
	uint32_t buffer_bytes, version, cci, status, rdo, polls, polling, changes, errors, generation;
	int change_pending, change_read;
	int connected, partner, usb, source, opmode, status_valid;
	int connect_change_latched;
};

static inline void
ucsi_put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static inline uint32_t
ucsi_get32(const uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static inline uint32_t
ucsi_read_request(uint8_t *out)
{
	ucsi_put32(out, UCSI_OWNER); ucsi_put32(out + 4, 1); ucsi_put32(out + 8, UCSI_OP_READ);
	return 12;
}

/* out must hold UCSI_MAX_MESSAGE bytes */
static inline uint32_t
ucsi_write_request(const struct iceland_ucsi *u, uint8_t *out, uint64_t control)
{
	uint32_t n = 12 + u->buffer_bytes + 4;

	for (uint32_t i = 0; i < n; i++) {
		out[i] = 0;
	}
	ucsi_put32(out, UCSI_OWNER); ucsi_put32(out + 4, 1); ucsi_put32(out + 8, UCSI_OP_WRITE);
	ucsi_put32(out + 12 + UCSI_OFF_CONTROL, (uint32_t)control);
	ucsi_put32(out + 12 + UCSI_OFF_CONTROL + 4, (uint32_t)(control >> 32));
	return n;
}

/* the channel came up: ask for the buffer */
static inline uint32_t
ucsi_start(struct iceland_ucsi *u, uint8_t *out)
{
	uint8_t *z = (uint8_t *)u;

	for (uint32_t i = 0; i < sizeof(*u); i++) {
		z[i] = 0;
	}
	u->state = UCSI_FIRST_READ;
	u->buffer_bytes = UCSI_V1_BUFFER;
	return ucsi_read_request(out);
}

static inline uint32_t
ucsi_command(struct iceland_ucsi *u, int state, uint8_t *out, uint64_t control)
{
	u->state = state;
	u->polls = 0;
	u->polling = 0;
	return ucsi_write_request(u, out, control);
}

/* a complete read answer's UCSI buffer (version, CCI, control, message in: its first 48 bytes) */
static inline uint32_t
ucsi_advance(struct iceland_ucsi *u, uint8_t *out, const uint8_t *buffer)
{
	const uint32_t cci = ucsi_get32(buffer + UCSI_OFF_CCI);

	u->cci = cci;
	if (!u->version) {
		u->version = ucsi_get32(buffer + UCSI_OFF_VERSION) & 0xffffu;
	}
	/* ucsi_notify_common: busy makes the rest of the CCI bogus; a connector number reports a change */
	if (cci & UCSI_CCI_BUSY) {
		u->polling = u->state != UCSI_READY;
		return 0;
	}
	if (((cci >> 1) & 0x7fu) && !u->change_read && u->state >= UCSI_ASK_STATUS) {
		u->change_pending = 1;
	}
	switch (u->state) {
	case UCSI_FIRST_READ:
		/* ucsi_reset_ppm: a latched reset completion is cleared first */
		if (cci & UCSI_CCI_RESET) {
			return ucsi_command(u, UCSI_CLEARING, out, UCSI_CMD_CLEAR_RESET);
		}
		return ucsi_command(u, UCSI_RESETTING, out, UCSI_CMD_RESET);
	case UCSI_CLEARING:
		if (cci & UCSI_CCI_DONE) {
			return ucsi_command(u, UCSI_RESETTING, out, UCSI_CMD_RESET);
		}
		break;
	case UCSI_RESETTING:
		if (cci & UCSI_CCI_RESET) {
			return ucsi_command(u, UCSI_ENABLING, out, UCSI_CMD_ENABLE_ALL);
		}
		break;
	case UCSI_ENABLING:
		if (cci & (UCSI_CCI_DONE | UCSI_CCI_ERROR)) {
			return ucsi_command(u, UCSI_ACK_ENABLE, out, UCSI_CMD_ACK_COMMAND);
		}
		break;
	case UCSI_ACK_ENABLE:
		if (cci & UCSI_CCI_ACK) {
			return ucsi_command(u, UCSI_ASK_STATUS, out, UCSI_CMD_STATUS);
		}
		break;
	case UCSI_ASK_STATUS:
		if (cci & UCSI_CCI_ERROR) {
			u->errors++;
			return ucsi_command(u, UCSI_ACK_STATUS, out, UCSI_CMD_ACK_COMMAND);
		}
		if (cci & UCSI_CCI_DONE) {
			const uint32_t status = ucsi_get32(buffer + UCSI_OFF_MESSAGE_IN);
			const int connected = (status >> 19) & 1;
			const int connect_change = (status >> 14) & 1;

			if (!u->status_valid || connected != u->connected || (connect_change && !u->connect_change_latched)) {
				u->generation++;
			}
			if (connect_change) {
				u->connect_change_latched = 1;
			}
			u->status = status;
			u->rdo = ucsi_get32(buffer + UCSI_OFF_MESSAGE_IN + 4);
			u->connected = connected;
			u->usb = (status >> 21) & 1;
			u->source = (status >> 20) & 1;
			u->opmode = (status >> 16) & 7;
			u->partner = (int)(status >> 29);
			u->status_valid = 1;
			return ucsi_command(u, UCSI_ACK_STATUS, out, UCSI_CMD_ACK_COMMAND);
		}
		break;
	case UCSI_ACK_STATUS:
		if (cci & UCSI_CCI_ACK) {
			/* ucsi_handle_connector_change: the status first, then the acknowledge of the change */
			if (u->change_read) {
				u->change_read = 0;
				u->changes++;
				return ucsi_command(u, UCSI_ACK_CHANGE_SENT, out, UCSI_CMD_ACK_CHANGE);
			}
			if (u->change_pending) {
				u->change_pending = 0;
				u->change_read = 1;
				return ucsi_command(u, UCSI_ASK_STATUS, out, UCSI_CMD_STATUS);
			}
			u->state = UCSI_READY;
			u->polling = 0;
			return 0;
		}
		break;
	case UCSI_ACK_CHANGE_SENT:
		if (cci & UCSI_CCI_ACK) {
			u->connect_change_latched = 0;
			if (u->change_pending) {
				u->change_pending = 0;
				u->change_read = 1;
				return ucsi_command(u, UCSI_ASK_STATUS, out, UCSI_CMD_STATUS);
			}
			u->state = UCSI_READY;
			u->polling = 0;
			return 0;
		}
		break;
	case UCSI_READY:
		if (u->change_pending) {
			u->change_pending = 0;
			u->change_read = 1;
			return ucsi_command(u, UCSI_ASK_STATUS, out, UCSI_CMD_STATUS);
		}
		return 0;
	default:
		return 0;
	}
	u->polling = 1;         /* the state did not move: the tick reads again */
	return 0;
}

/*
 * A message of the USB-C owner: `data` holds its first `kept` bytes (at least the header, at most UCSI_KEEP), `length`
 * is its whole length. Returns the bytes to send (in out).
 */
static inline uint32_t
ucsi_receive(struct iceland_ucsi *u, const uint8_t *data, uint32_t kept, uint32_t length, uint8_t *out)
{
	uint32_t opcode, bytes;

	if (kept < 12 || ucsi_get32(data) != UCSI_OWNER || u->state == UCSI_IDLE || u->state == UCSI_FAILED) {
		return 0;
	}
	opcode = ucsi_get32(data + 8);
	if (opcode == UCSI_OP_NOTIFY || opcode == UCSI_OP_WRITE) {
		return ucsi_read_request(out);  /* the indication says only to read the CCI; a write: read how it went */
	}
	if (opcode != UCSI_OP_READ || length < 16 + UCSI_V1_BUFFER || kept < 12 + 28) {
		return 0;
	}
	bytes = length - 16;
	if (bytes != UCSI_V1_BUFFER && bytes != UCSI_V2_BUFFER) {
		return 0;
	}
	u->buffer_bytes = bytes;
	return ucsi_advance(u, out, data + 12);
}

/* every 20 ms while polling is set */
static inline uint32_t
ucsi_tick(struct iceland_ucsi *u, uint8_t *out)
{
	if (!u->polling) {
		return 0;
	}
	if (++u->polls > UCSI_POLLS) {
		u->state = UCSI_FAILED;
		u->polling = 0;
		return 0;
	}
	u->polling = 0;
	return ucsi_read_request(out);
}

/* the role the cable asks of us: 1 host (a peripheral), 0 device (a computer, or nothing), -1 not known yet */
static inline int
ucsi_wants_host(const struct iceland_ucsi *u)
{
	if (!u->status_valid || u->state == UCSI_FAILED) {
		return -1;
	}
	if (!u->connected) {
		return 0;
	}
	return u->partner == UCSI_PARTNER_UFP || u->partner == UCSI_PARTNER_CABLE_UFP;
}

#endif /* HAKIOS_ICELAND_UCSI_H */
