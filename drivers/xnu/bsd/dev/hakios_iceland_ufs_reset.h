/*
 * SPDX-License-Identifier: BSD-2-Clause-Patent
 * Origin: yzddmr6 94a0e4a5 drivers/soc/ufs/UfsReset.h, itself a rewrite of
 * lenzhang db63836a package/NativeUfs/RootRecover.h (hostRecoverSnapshot,
 * hostRecoverReset). C port of UfsReset.h's sequence over a callback port
 * (templates become static functions); the caller supplies MMIO, UIC,
 * queue start, NOP OUT, query and SCSI on tag 0. Vendor offsets verified
 * against the owner's Linux ufs-qcom.h (facts only). No PHY programming:
 * the QMP PHY keeps the boot firmware's setup, as in yz.
 */
#ifndef HAKIOS_ICELAND_UFS_RESET_H
#define HAKIOS_ICELAND_UFS_RESET_H

#include <stdbool.h>
#include <stdint.h>

#define UFS_RST_VENDORS   9u
#define UFS_RST_LOCALS    25u
#define UFS_RST_PEERS     2u
#define UFS_RST_TRIES     3u     /* rings of one taken-back command in all */
#define UFS_RST_ATTEMPTS  5u     /* host resets per recovery (yz/Linux) */

/* SYS1CLK_1US, TX_SYMBOL_CLK_NS_US, PARAM0, CFG0, CFG1, CFG2, UNIPRO_CFG,
 * AH8_CFG, DEBUG_SPARE_CFG (owner ufs-qcom.h REG_UFS_* offsets, facts). */
static const uint16_t ufsrst_vendor[UFS_RST_VENDORS] = {
	0xc0, 0xc4, 0xd0, 0xd8, 0xdc, 0xe0, 0xf8, 0xfc, 0x284c
};

/* Local UniPro attributes by phase: 0 pre-link-startup, 1 tuning, 2 power. */
struct ufsrst_attr { uint16_t id; uint8_t phase; };
static const struct ufsrst_attr ufsrst_local[UFS_RST_LOCALS] = {
	{ 0xd002, 0 }, { 0x9007, 0 }, { 0x155e, 0 }, { 0xa00b, 0 }, { 0x9004, 0 },
	{ 0x15a8, 1 }, { 0x15a7, 1 },
	{ 0x1568, 2 }, { 0x1583, 2 }, { 0x1560, 2 }, { 0x1580, 2 }, { 0x1569, 2 },
	{ 0x1584, 2 }, { 0x156a, 2 }, { 0x15b0, 2 }, { 0x15b1, 2 }, { 0x15b2, 2 },
	{ 0x15b3, 2 }, { 0x15b4, 2 }, { 0x15b5, 2 }, { 0xd041, 2 }, { 0xd042, 2 },
	{ 0xd043, 2 }, { 0x15d4, 2 }, { 0x1571, 2 }
};
#define UFS_RST_TXGEAR_AT 7u
#define UFS_RST_RXGEAR_AT 8u
#define UFS_RST_PWRMODE_AT (UFS_RST_LOCALS - 1u)
static const uint16_t ufsrst_peer[UFS_RST_PEERS] = { 0x15a8, 0x15a7 };
#define UFS_RST_ATTR_TXGEAR 0x1568u
#define UFS_RST_ATTR_RXGEAR 0x1583u
#define UFS_RST_ATTR_ADAPT  0x15d4u
#define UFS_RST_ATTR_PWR    0x1571u

#define UFS_RST_IS_UE    (1u << 2)
#define UFS_RST_IS_UPMS  (1u << 4)
#define UFS_RST_IS_UHXS  (1u << 5)
#define UFS_RST_IS_UHES  (1u << 6)
#define UFS_RST_IS_ULSS  (1u << 8)
#define UFS_RST_IS_UCCS  (1u << 10)

struct ufsrst_snap {
	bool taken;
	uint32_t vendor[UFS_RST_VENDORS];
	uint32_t local[UFS_RST_LOCALS];
	uint32_t peer[UFS_RST_PEERS];
	uint32_t local_ok, peer_ok;	/* bitmask of attrs read at take() */
};

/* The port: every hardware touch of the sequence, supplied by ufs.c. */
struct ufsrst_port {
	void *ctx;
	uint32_t (*read32)(void *ctx, uint32_t off);
	void (*write32)(void *ctx, uint32_t off, uint32_t v);
	void (*delay_us)(void *ctx, uint32_t us);
	void (*sleep_ms)(void *ctx, uint32_t ms);
	bool (*wait_reg)(void *ctx, uint32_t off, uint32_t mask, uint32_t val, uint32_t ms);
	bool (*uic)(void *ctx, uint32_t cmd, uint32_t arg1, uint32_t arg3, uint32_t *val,
	    uint32_t follow, const char **why);
	bool (*start_queue)(void *ctx, const char **why);	/* request list again */
	bool (*nop)(void *ctx, uint32_t timeout_us);	/* NOP OUT answered */
	bool (*query)(void *ctx, uint8_t op, uint8_t idn, uint32_t *val);
	int (*scsi)(void *ctx, uint8_t lun, const uint8_t *cdb, uint32_t len, uint32_t *status);
	void (*failed)(void *ctx, uint32_t attempt, const char *step, const char *why);
};

static __attribute__((noinline)) bool
ufsrst_dme_get(const struct ufsrst_port *p, uint16_t attr, uint32_t *val, const char **why,
    bool peer)
{
	return p->uic(p->ctx, peer ? 0x03 : 0x01, (uint32_t)attr << 16, 0, val, 0, why);
}

static __attribute__((noinline)) bool
ufsrst_dme_set(const struct ufsrst_port *p, uint16_t attr, uint32_t val, const char **why,
    bool peer, uint32_t follow)
{
	return p->uic(p->ctx, peer ? 0x04 : 0x02, (uint32_t)attr << 16, val, NULL, follow, why);
}

/* Link active as the boot firmware left it: snapshot vendor + UniPro. */
static void
ufsrst_take(const struct ufsrst_port *p, struct ufsrst_snap *s)
{
	const char *why = "";
	uint32_t i;

#pragma clang loop unroll(disable)
	for (i = 0; i < UFS_RST_VENDORS; i++) {
		s->vendor[i] = p->read32(p->ctx, ufsrst_vendor[i]);
	}
#pragma clang loop unroll(disable)
	for (i = 0; i < UFS_RST_LOCALS; i++) {
		if (ufsrst_dme_get(p, ufsrst_local[i].id, &s->local[i], &why, false)) {
			s->local_ok |= 1u << i;
		}
	}
#pragma clang loop unroll(disable)
	for (i = 0; i < UFS_RST_PEERS; i++) {
		if (ufsrst_dme_get(p, ufsrst_peer[i], &s->peer[i], &why, true)) {
			s->peer_ok |= 1u << i;
		}
	}
	s->taken = true;
}

/* one phase of the snapshot's local attributes (phase 2 skips ADAPT/PA_PWRMODE, set after) */
static __attribute__((noinline)) bool
ufsrst_set_phase(const struct ufsrst_port *p, const struct ufsrst_snap *s, uint8_t phase, bool skip,
    const char **why)
{
	uint32_t i;

#pragma clang loop unroll(disable)
	for (i = 0; i < UFS_RST_LOCALS; i++) {
		if (ufsrst_local[i].phase != phase || !(s->local_ok >> i & 1)) {
			continue;
		}
		if (skip && (ufsrst_local[i].id == UFS_RST_ATTR_PWR || ufsrst_local[i].id == UFS_RST_ATTR_ADAPT)) {
			continue;
		}
		if (!ufsrst_dme_set(p, ufsrst_local[i].id, s->local[i], why, false, 0)) {
			return false;
		}
	}
	return true;
}

/* One host reset and restore (Linux ufshcd_reset_and_restore's order; no device-power step here). */
static bool
ufsrst_host_reset(const struct ufsrst_port *p, const struct ufsrst_snap *s, const char **step,
    const char **why)
{
	uint32_t i, flag = 0, status = 0;
	bool up = false, nop = false;
	int tur = -1;
	unsigned attempt;

	*step = "snapshot";
	if (!s->taken) {
		*why = "no snapshot";
		return false;
	}
	*step = "stop";
	p->write32(p->ctx, 0x24, 0);	/* IE: mask the IRQ */
	p->write32(p->ctx, 0x18, 0);	/* AHIT */
	p->write32(p->ctx, 0x60, 0);	/* UTRLRSR */
	p->write32(p->ctx, 0x34, 0);	/* HCE 0 */
	if (!p->wait_reg(p->ctx, 0x34, 1, 0, 10)) {
		*why = "HCE not 0";
		return false;
	}
	*step = "enable";
	p->write32(p->ctx, 0x34, 1);	/* HCE 1 */
	p->delay_us(p->ctx, 100);
	if (!p->wait_reg(p->ctx, 0x34, 1, 1, 1000) || !p->wait_reg(p->ctx, 0x30, 8, 8, 1000)) {
		*why = "HCE/UCRDY not up";
		return false;
	}
	*step = "vendor";
#pragma clang loop unroll(disable)
	for (i = 0; i < UFS_RST_VENDORS; i++) {
		if (p->read32(p->ctx, ufsrst_vendor[i]) != s->vendor[i]) {
			p->write32(p->ctx, ufsrst_vendor[i], s->vendor[i]);
		}
	}
	*step = "pre-link";
	if (!ufsrst_set_phase(p, s, 0, false, why)) {
		return false;
	}
	*step = "linkup";
	for (attempt = 0; attempt < 3 && !up; attempt++) {
		p->write32(p->ctx, 0x20, p->read32(p->ctx, 0x20));	/* clear IS */
		up = p->uic(p->ctx, 0x16, 0, 0, NULL, 0, why);	/* LINKSTARTUP */
	}
	if (!up) {
		return false;
	}
	if (!(p->read32(p->ctx, 0x30) & 1)) {
		*why = "no device";
		return false;
	}
	p->write32(p->ctx, 0x20, UFS_RST_IS_ULSS | UFS_RST_IS_UE | UFS_RST_IS_UHXS | UFS_RST_IS_UHES);
	*step = "tuning";
	if (!ufsrst_set_phase(p, s, 1, false, why)) {
		return false;
	}
#pragma clang loop unroll(disable)
	for (i = 0; i < UFS_RST_PEERS; i++) {
		if ((s->peer_ok >> i & 1) && !ufsrst_dme_set(p, ufsrst_peer[i], s->peer[i], why, true, 0)) {
			return false;
		}
	}
	*step = "powermode";
	if (!ufsrst_set_phase(p, s, 2, true, why)) {
		return false;
	}
	if (s->local_ok >> UFS_RST_PWRMODE_AT & 1) {
		uint32_t gear = s->local[UFS_RST_TXGEAR_AT];

		/* Linux ufshcd_dme_configure_adapt: INITIAL_ADAPT from HS-G4. */
		if (!ufsrst_dme_set(p, UFS_RST_ATTR_ADAPT, gear >= 4 ? 1 : 3, why, false, 0)) {
			return false;
		}
		if (!ufsrst_dme_set(p, UFS_RST_ATTR_PWR, s->local[UFS_RST_PWRMODE_AT], why, false,
		    UFS_RST_IS_UPMS)) {
			return false;
		}
	}
	*step = "queue";
	if (!p->start_queue(p->ctx, why)) {
		return false;
	}
	*step = "nop";
	for (attempt = 0; attempt < 10 && !nop; attempt++) {
		nop = p->nop(p->ctx, 50000);
	}
	if (!nop) {
		*why = "no NOP IN";
		return false;
	}
	*step = "devinit";
	if (!p->query(p->ctx, 0x06, 0x01, &flag)) {	/* SET FLAG fDeviceInit */
		*why = "SET fDeviceInit";
		return false;
	}
	for (attempt = 0;; attempt++) {
		if (!p->query(p->ctx, 0x05, 0x01, &flag)) {	/* READ FLAG */
			*why = "READ fDeviceInit";
			return false;
		}
		if (!flag) {
			break;
		}
		if (attempt >= 1500) {
			*why = "devinit timeout";
			return false;
		}
		p->sleep_ms(p->ctx, 1);
	}
	*step = "ua";
	for (attempt = 0; attempt < 3 && tur; attempt++) {
		static const uint8_t tur0[6] = { 0 };

		tur = p->scsi(p->ctx, 0, tur0, 6, &status);	/* TEST UNIT READY */
		if (tur < 0) {
			break;
		}
	}
	if (tur) {
		*why = "LUN0 not ready";
		return false;
	}
	return true;
}

/* Linux reset_and_restore attempts; last step and why stay in the two out parameters. */
static bool
ufsrst_restore(const struct ufsrst_port *p, const struct ufsrst_snap *s, const char **step,
    const char **why, uint32_t *attempts)
{
	for (*attempts = 1;; (*attempts)++) {
		*step = "";
		*why = "";
		if (ufsrst_host_reset(p, s, step, why)) {
			return true;
		}
		if (p->failed) {
			p->failed(p->ctx, *attempts, *step, *why);
		}
		if (*attempts == UFS_RST_ATTEMPTS) {
			return false;
		}
	}
}

#endif /* HAKIOS_ICELAND_UFS_RESET_H */
