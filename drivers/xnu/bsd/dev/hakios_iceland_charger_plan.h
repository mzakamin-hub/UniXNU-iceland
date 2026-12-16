/*
 * What icebatt=5 and 6 may ask of the Pad 4's charger firmware: the decision alone, with no kernel in it, so that
 * tools/tests/hakios_iceland/charger_plan_test.c runs it on the host. hakios_iceland_battery.c reads the values
 * and makes the writes.
 *
 * The rule (16 Nov, after stage A on the tablet): the firmware's own limits stand. Nothing it has set is ever
 * lowered: not the input current, not the charge current, not the voltage. A limit is raised only for a source
 * whose capability the firmware itself names (Type-C current or a PD contract), only up to that, and only where the
 * firmware's value is below it. Everything else is "no write", with the reason in one line.
 * The only writes that lower anything take back this driver's OWN raise, to the value the firmware had.
 *
 * Why: stage A (icebatt=4, a computer's USB-A port, runs/w4-battery-A-login-1): the firmware alone had the input at
 * 2000 mA of a source maximum of 2000 mA, the charge limit at 2500 mA, VBUS at 4536 .. 4683 mV; adapter type 9. The
 * first icebatt=5 took 9 for "unknown" and would have stepped the input DOWN to 500 mA.
 *
 * The adapter type (USB property 7), as the owner's Linux driver reads this firmware (qcom_battmgr.c
 * qcom_battmgr_oplus_usb_type(), a2e1ea44) and as stock groups it (build/wf/charging/REPORT.md):
 *   0 unknown   1 SDP (a computer's port)   2 DCP   3 CDP   4 ACA   5 Type-C current   6 PD   7 PD DRP   8 PD PPS
 *   9 OPLUS's Apple-brick id (NOT Linux's number: there BrickID is 11 and 9 is PD SPR AVS)
 *   10 .. 13 VOOC .. SVOOC (Linux: charged as DCP)   17 a PD source that is also a USB host   0x80 .. 0x82 HVDCP
 * Only 5 and 6 .. 8 name a capability this driver trusts. USB property 6 ("type"; 1 in stage A) is read by nobody
 * (Linux serves its usb_type from property 7): logged, never decided on.
 *
 * The numbers are stock's and the owner's Linux driver's for this tablet:
 *   the input current goes up in the steps 500 900 1200 1350 1500 1750 2000 mA and no further: 2000 mA is the top
 *   for PD at 5 V and for every plain charger (the pump charging above it is not driven here);
 *   PD: 9 V only, never 12 V (stock has no 12 V for this tablet; its VBUS limit is 11 V), only with the battery
 *   under 4500 mV; 9 V counts as held at 7500 mV or more; at 5 V a step holds at 4500 mV (4550 mV with the battery
 *   above 4100 mV).
 * Stock and Linux LOWER the input before the 9 V request (500 mA; the lower of the two currents); that is not done
 * here. So 9 V is asked only with the firmware's input at 2000 mA or less (18 W at 9 V, under Linux's 20 W), and if
 * the source then names less current than the limit in force, or VBUS sags, the request is taken back (5 V).
 */
#ifndef HAKIOS_ICELAND_CHARGER_PLAN_H
#define HAKIOS_ICELAND_CHARGER_PLAN_H

#include <stdbool.h>
#include <stdint.h>

#define ICECHG_TOP_MA           2000u   /* the ladder's top; PD at 5 V and 9 V */
#define ICECHG_9V_MV            9000u
#define ICECHG_5V_MV            5000u
#define ICECHG_HIGH_MV          7000u   /* VBUS above this: a 9 V contract */
#define ICECHG_9V_HOLD_MV       7500u
#define ICECHG_9V_BATT_MV       4500u   /* 9 V only under this */

enum icechg_kind { ICECHG_NONE, ICECHG_TYPE_C, ICECHG_PD };

/* what the firmware has in force now, every value read from it */
struct icechg_state {
	bool have;              /* each of the reads below was answered */
	uint32_t adapter;       /* USB property 7 */
	uint32_t vbus_mv;       /* USB property 1 */
	uint32_t source_ma;     /* USB property 4: the firmware's own word on the source's maximum */
	uint32_t icl_ma;        /* USB property 5: the input current limit */
	uint32_t batt_mv;       /* the gauge */
	bool hold;              /* this driver's guard holds (temperature, or charging stopped): no raise */
	bool tried_9v;          /* 9 V is in force by this driver, or was asked in this attach and did not hold */
	bool pd_contract;       /* S16 K6 DK-04: UCSI says a PD contract and we sink (icebatt_pd9any); false = the plan as before */
	bool sdp900;            /* S17 icebatt_sdp900 (code default 1; =0 the plan as before): an SDP port may be raised to 900 mA */
};

struct icechg_plan {
	bool ask_9v;            /* OPLUS set 71 = 9000; the plan is made again once its outcome is read */
	uint32_t icl_ma;        /* 0: no write; else the input limit goes up, step by step, to at most this */
	const char *why;        /* one line: why this, or why nothing */
};

enum icechg_9v { ICECHG_9V_HELD, ICECHG_9V_STAYED_5V, ICECHG_9V_TAKE_BACK };

static inline enum icechg_kind
icechg_kind_of(uint32_t adapter)
{
	return adapter == 5 ? ICECHG_TYPE_C : adapter >= 6 && adapter <= 8 ? ICECHG_PD : ICECHG_NONE;
}

static inline const char *
icechg_adapter_name(uint32_t adapter)
{
	static const char *const names[] = { "unknown", "SDP", "DCP", "CDP", "ACA", "Type-C", "PD", "PD DRP", "PD PPS",
		                             "BrickID", "VOOC class", "VOOC class", "VOOC class", "SVOOC" };

	return adapter < sizeof(names) / sizeof(names[0]) ? names[adapter] : adapter == 17 ? "PD host" : "not known here";
}

/* the next step of stock's ladder above `from_ma` and not above `cap_ma`; 0: none */
static inline uint32_t
icechg_next_step(uint32_t from_ma, uint32_t cap_ma)
{
	static const uint32_t steps[] = { 500, 900, 1200, 1350, 1500, 1750, ICECHG_TOP_MA };

	for (unsigned i = 0; i < sizeof(steps) / sizeof(steps[0]); i++) {
		if (steps[i] > from_ma) {
			return steps[i] <= cap_ma ? steps[i] : 0;
		}
	}
	return 0;
}

/* VBUS at or above this after a step: the step holds */
static inline uint32_t
icechg_hold_mv(uint32_t vbus_mv, uint32_t batt_mv)
{
	return vbus_mv > ICECHG_HIGH_MV ? ICECHG_9V_HOLD_MV : batt_mv > 4100 ? 4550 : 4500;
}

static inline void
icechg_plan(const struct icechg_state *s, struct icechg_plan *p)
{
	enum icechg_kind kind = icechg_kind_of(s->adapter);
	uint32_t cap, step, top = 0;
	bool high = s->vbus_mv > ICECHG_HIGH_MV;

	/*
	 * S16 K6 DK-04 (icebatt_pd9any): through a dock the firmware's own adapter word is SDP (1) or BrickID (9) while UCSI reports a PD
	 * contract (dock1 13 Dec: "9 V not asked" before and after). A PD contract IS a capability the firmware itself names, through its
	 * port manager, so such a source is planned as PD: the same 9 V ask (fixed 9 V, never a PPS request, never above 9 V) and the same
	 * take-back. Only adapter 1 and 9; every other kind is as before. Method: yzddmr6 PR #2 / 631852a (BSD-2-Clause-Patent).
	 */
	if (kind == ICECHG_NONE && s->pd_contract && (s->adapter == 1 || s->adapter == 9)) {
		kind = ICECHG_PD;
	}
	p->ask_9v = false;
	p->icl_ma = 0;
	if (!s->have) {
		p->why = "a value of the firmware's was not answered";
		return;
	}
	/*
	 * S17 icebatt_sdp900 (code default 1; =0 off): a computer's port (adapter 1, SDP, and NOT a PD contract: that case was made PD above)
	 * whose source maximum the firmware itself names as 900 mA or more may have its input limit raised from the firmware's 500 mA to
	 * min(source maximum, 900) = 900 mA, one stock step (500 -> 900). Raise only (icl below 900 and not suspended), the guard still holds,
	 * no 9 V, no charge-limit change. 900 mA is the USB 3.x unit load (USB 2.0 SDP: 500 mA); the source maximum is the firmware's own word.
	 */
	if (kind == ICECHG_NONE && s->adapter == 1 && s->sdp900 && !s->hold && s->icl_ma != 0 && s->icl_ma < 900 && s->source_ma >= 900) {
		p->icl_ma = 900;
		p->why = "SDP port, the source maximum is 900 mA or more and the input limit is below 900 mA: raised one step to 900 mA";
		return;
	}
	if (kind == ICECHG_NONE) {
		p->why = s->adapter == 1 || s->adapter == 3 || s->adapter == 17 ? "a computer's port: the firmware's limits stand" :
		    s->adapter == 9 ? "BrickID (the firmware's word for this port or brick) names no capability: the firmware's limits stand" :
		    "not a Type-C or PD source: the firmware's limits stand";
		return;
	}
	if (s->hold) {
		p->why = "the guard holds (temperature, or charging stopped): no raise";
		return;
	}
	if (s->icl_ma == 0) {
		p->why = "the firmware has the input suspended (limit 0): left alone";
		return;
	}
	if (s->source_ma == 0) {
		p->why = "the firmware names no source maximum";
		return;
	}
	if (kind == ICECHG_PD && !high && !s->tried_9v && s->batt_mv != 0 && s->batt_mv < ICECHG_9V_BATT_MV &&
	    s->icl_ma <= ICECHG_TOP_MA) {
		p->ask_9v = true;
		p->why = "PD at 5 V, the battery under 4500 mV: 9 V asked, the input limit as the firmware has it";
		return;
	}
	/* the input current: up to what the source gives, at most the ladder's top, in the ladder's steps */
	cap = s->source_ma < ICECHG_TOP_MA ? s->source_ma : ICECHG_TOP_MA;
	for (step = icechg_next_step(s->icl_ma, cap); step != 0; step = icechg_next_step(step, cap)) {
		top = step;
	}
	if (top != 0) {
		p->icl_ma = top;
		p->why = "the input limit is below what the source gives: raised in stock's steps";
		return;
	}
	p->why = kind == ICECHG_PD && !high && !s->tried_9v ?
	    (s->icl_ma > ICECHG_TOP_MA ? "PD at 5 V with the input above 2000 mA: 9 V would need it lowered, so 5 V stays" :
	    "PD at 5 V with the battery at 4500 mV or more (or not read): 5 V stays") :
	    "the input limit is already at the source's maximum or the ladder's top";
}

/* 2 s after a 9 V request: what came of it */
static inline enum icechg_9v
icechg_9v_outcome(uint32_t vbus_mv, bool collapse, uint32_t source_ma, uint32_t icl_ma)
{
	if (vbus_mv <= ICECHG_HIGH_MV) {
		return ICECHG_9V_STAYED_5V;
	}
	if (vbus_mv < ICECHG_9V_HOLD_MV || collapse || source_ma < icl_ma) {
		return ICECHG_9V_TAKE_BACK;
	}
	return ICECHG_9V_HELD;
}

/*
 * This driver's own guard (battery safety; it outranks the rule above). `t` is the battery's temperature in 0.1 C.
 * A reading counts as "over" with the battery above 4508 mV or VBUS above 11 V; two in a row stop charging.
 * Charging off: below -10 C, from 53 C, or two "over" readings in a row. On again only inside -8 .. 51 C with the
 * battery under 4400 mV and VBUS at 11 V or less: each bound has its gap, so the guard does not flap.
 * No raise ("low"): outside 12 .. 45 C; raising again only inside 14 .. 43 C.
 */
static inline bool
icechg_guard_over(uint32_t batt_mv, uint32_t vbus_mv)
{
	return batt_mv > 4508 || vbus_mv > 11000;
}

static inline bool
icechg_guard_stop(bool stopped, int32_t t, uint32_t batt_mv, uint32_t vbus_mv, uint32_t over)
{
	return stopped ? !(t >= -80 && t < 510 && batt_mv < 4400 && vbus_mv <= 11000) : (t < -100 || t >= 530 || over >= 2);
}

static inline bool
icechg_guard_low(bool low, int32_t t)
{
	return low ? !(t >= 140 && t < 430) : (t < 120 || t >= 450);
}

/*
 * icebatt=6 (w6-charge, 17 Nov): the charge enable (OPLUS set 70) and the charge current by type, under the owner's
 * stage B yes of 16 Nov ("charge enable, limits by type, PD 9 V max, guard 12-45 C / 4508 mV / 11 V").
 *
 * Why: under macOS nobody turned charging on. Stock's hardware init sets 70 = 1 at every boot
 * (oplus_chg_8350_hardware_init(), build/wf/chgsafe/REPORT.md) and the owner's Linux sets it at every attach
 * (qcom_battmgr.c a2e1ea44 qcom_battmgr_iceland_setup_charger()). Every icebatt=4 run on the tablet showed the input
 * following the load with the battery flat at -3 .. -8 mA and charge type 1 (none), with headroom left at the port.
 *
 * The guard is stricter than the firmware's own temperature regions. Charging is allowed only inside 12 .. 45 C,
 * with the battery at 4508 mV or less and VBUS at 11 V or less, and only on a gauge reading of this poll (a value
 * not answered counts as out of range). One reading out of range turns charging off. It goes on again only inside
 * 14 .. 43 C and, when the battery's voltage was the reason, under 4400 mV.
 */
#define ICECHG_EN_T_LOW         120     /* 0.1 C */
#define ICECHG_EN_T_HIGH        450
#define ICECHG_EN_T_LOW_AGAIN   140
#define ICECHG_EN_T_HIGH_AGAIN  430
#define ICECHG_EN_BATT_MV       4508u
#define ICECHG_EN_BATT_AGAIN_MV 4400u
#define ICECHG_EN_VBUS_MV       11000u

static inline bool
icechg_enable_want(bool stopped, bool by_mv, bool fresh, int32_t t, uint32_t batt_mv, uint32_t vbus_mv)
{
	if (!fresh || batt_mv == 0 || batt_mv > ICECHG_EN_BATT_MV || vbus_mv > ICECHG_EN_VBUS_MV ||
	    t < ICECHG_EN_T_LOW || t > ICECHG_EN_T_HIGH) {
		return false;
	}
	if (!stopped) {
		return true;
	}
	return t >= ICECHG_EN_T_LOW_AGAIN && t <= ICECHG_EN_T_HIGH_AGAIN && (!by_mv || batt_mv < ICECHG_EN_BATT_AGAIN_MV);
}

/*
 * The charge current by type uses stock's fccmax-ma rows for this tablet (build/wf/charging/REPORT.md section 2; the
 * owner's Linux qcom_battmgr_iceland_type_limits()): SDP 600, CDP 1600, PD 3300, and 2200 mA for everything else
 * (unknown, DCP, ACA, Type-C current, BrickID, the VOOC class, a PD host, HVDCP). The firmware's value is only ever
 * LOWERED to the row; 0 means no write.
 */
static inline uint32_t
icechg_fcc_row_ma(uint32_t adapter)
{
	return adapter == 1 ? 600u : adapter == 3 ? 1600u : adapter >= 6 && adapter <= 8 ? 3300u : 2200u;
}

static inline uint32_t
icechg_fcc_lower_ma(uint32_t adapter, uint32_t fw_fcc_ma)
{
	uint32_t row = icechg_fcc_row_ma(adapter);

	return fw_fcc_ma != 0 && fw_fcc_ma > row ? row : 0;
}

#endif /* HAKIOS_ICELAND_CHARGER_PLAN_H */
