/*
 * Host unit test for bsd/dev/hakios_iceland_charger_plan.h: every icechg_plan() case and the helpers.
 * It runs on the PC, with no kernel and no hardware, and prints one line per check.
 * Build and run from drivers/xnu
 * cc -std=c11 -Wall -Wextra -Werror -pedantic -I bsd/dev \
 *    -o /tmp/w4-battery-plan-test tools/tests/hakios_iceland/charger_plan_test.c \
 *    && /tmp/w4-battery-plan-test
 */

#include <stdio.h>
#include <string.h>

#include "hakios_iceland_charger_plan.h"

struct plan_case {
	const char *name;
	struct icechg_state in;
	bool ask_9v;
	uint32_t icl_ma;
	const char *why;	/* a substring of plan.why; NULL: not checked */
};

/* Inputs start with have, adapter, VBUS, source and input limit. Name the remaining fields
 * so each case opts in to the relevant flags and leaves the others clear. */
static const struct plan_case cases[] = {
	{ "stage A: computer USB-A port, adapter 9, lowest VBUS",
	  { true, 9, 4536, 2000, 2000, .batt_mv = 3800 }, false, 0, "BrickID" },
	{ "stage A, highest VBUS",
	  { true, 9, 4683, 2000, 2000, .batt_mv = 3800 }, false, 0, "BrickID" },
	{ "stage A, the passed run 053910: 4735 mV, battery 3850 mV",
	  { true, 9, 4735, 2000, 2000, .batt_mv = 3850 }, false, 0, "BrickID" },
	{ "adapter 9 with a low firmware limit: still no write",
	  { true, 9, 4900, 2000, 500, .batt_mv = 3800 }, false, 0, "BrickID" },
	{ "SDP at 500 mA, source max 900",
	  { true, 1, 4900, 900, 500, .batt_mv = 3800 }, false, 0, "computer" },
	{ "SDP at 500 mA with the 900 mA step enabled",
	  { true, 1, 4900, 900, 500, .batt_mv = 3800, .sdp900 = true }, false, 900, "SDP port" },
	{ "SDP below 900 mA source capability",
	  { true, 1, 4900, 899, 500, .batt_mv = 3800, .sdp900 = true }, false, 0, "computer" },
	{ "SDP guard blocks the 900 mA step",
	  { true, 1, 4900, 900, 500, .batt_mv = 3800, .hold = true, .sdp900 = true }, false, 0, "computer" },
	{ "SDP with a PD contract takes the PD path before the 900 mA step",
	  { true, 1, 5000, 3000, 500, .batt_mv = 3800, .pd_contract = true, .sdp900 = true }, true, 0, "9 V asked" },
	{ "BrickID with a PD contract at 9 V",
	  { true, 9, 9000, 3000, 2000, .batt_mv = 3800, .pd_contract = true, .pd27w = true }, false, 3000, "raised" },
	{ "CDP",
	  { true, 3, 4900, 1500, 500, .batt_mv = 3800 }, false, 0, "computer" },
	{ "PD host (17)",
	  { true, 17, 5000, 3000, 500, .batt_mv = 3800 }, false, 0, "computer" },
	{ "unknown (0) at 100 mA",
	  { true, 0, 5000, 2000, 100, .batt_mv = 3800 }, false, 0, "not a Type-C or PD" },
	{ "DCP (2)",
	  { true, 2, 5000, 2000, 500, .batt_mv = 3800 }, false, 0, "not a Type-C or PD" },
	{ "SVOOC (13)",
	  { true, 13, 5000, 3000, 500, .batt_mv = 3800 }, false, 0, "not a Type-C or PD" },
	{ "HVDCP (0x80)",
	  { true, 0x80, 5000, 3000, 500, .batt_mv = 3800 }, false, 0, "not a Type-C or PD" },
	{ "PD 9 V / 2 A source, at 5 V, firmware at 2000 mA",
	  { true, 6, 5000, 2000, 2000, .batt_mv = 3800 }, true, 0, "9 V asked" },
	{ "PD source, after 9 V holds: nothing more",
	  { true, 6, 9000, 2000, 2000, .batt_mv = 3800, .tried_9v = true }, false, 0, "already" },
	{ "PD at 9 V, firmware took 1500 of 2000 mA: raise",
	  { true, 6, 8900, 2000, 1500, .batt_mv = 3800, .tried_9v = true }, false, 2000, "raised" },
	{ "PD at 9 V with 27 W disabled stops at 2 A",
	  { true, 6, 9000, 3000, 1500, .batt_mv = 3800, .tried_9v = true }, false, 2000, "raised" },
	{ "PD at 9 V with 27 W enabled stops at 3 A",
	  { true, 6, 9000, 3500, 2000, .batt_mv = 3800, .pd27w = true }, false, 3000, "raised" },
	{ "PD already at 3 A leaves the input limit alone",
	  { true, 6, 9000, 3000, 3000, .batt_mv = 3800, .pd27w = true }, false, 0, "already" },
	{ "PD DRP rounds down to the last step within the source limit",
	  { true, 7, 9000, 2749, 2000, .batt_mv = 3800, .pd27w = true }, false, 2500, "raised" },
	{ "PD PPS at the high VBUS threshold still stops at 2 A",
	  { true, 8, 7000, 3000, 1500, .batt_mv = 3800, .tried_9v = true, .pd27w = true }, false, 2000, "raised" },
	{ "PD PPS at 9 V with the guard set",
	  { true, 8, 9000, 3000, 2000, .batt_mv = 3800, .hold = true, .pd27w = true }, false, 0, "guard" },
	{ "27 W enabled at high VBUS without PD",
	  { true, 5, 9000, 3000, 1500, .batt_mv = 3800, .pd27w = true }, false, 2000, "raised" },
	{ "PD at 5 V, battery at 4500 mV: no 9 V",
	  { true, 6, 5000, 2000, 2000, .batt_mv = 4500 }, false, 0, "4500 mV or more" },
	{ "PD at 5 V, firmware at 3000 mA: no 9 V (would lower)",
	  { true, 6, 5000, 3000, 3000, .batt_mv = 3800 }, false, 0, "above 2000 mA" },
	{ "PD at 5 V, 9 V was tried and failed, firmware 2000",
	  { true, 6, 5000, 2000, 2000, .batt_mv = 3800, .tried_9v = true }, false, 0, "already" },
	{ "PD at 5 V, 9 V failed, firmware 500 of 3000: raise 5 V",
	  { true, 6, 5000, 3000, 500, .batt_mv = 3800, .tried_9v = true }, false, 2000, "raised" },
	{ "PD DRP (7) at 5 V",
	  { true, 7, 5000, 3000, 1500, .batt_mv = 3800 }, true, 0, "9 V asked" },
	{ "PD PPS (8) at 5 V",
	  { true, 8, 5000, 3000, 2000, .batt_mv = 3800 }, true, 0, "9 V asked" },
	{ "PD, gauge not read (battery 0 mV): no 9 V",
	  { true, 6, 5000, 2000, 2000, .batt_mv = 0 }, false, 0, "5 V stays" },
	{ "Type-C 5 V / 3 A source, firmware at 2000 mA",
	  { true, 5, 5000, 3000, 2000, .batt_mv = 3800 }, false, 0, "already" },
	{ "Type-C 5 V / 3 A source, firmware at 500 mA: raise",
	  { true, 5, 5000, 3000, 500, .batt_mv = 3800 }, false, 2000, "raised" },
	{ "Type-C 5 V / 1.5 A source, firmware at 500 mA",
	  { true, 5, 5000, 1500, 500, .batt_mv = 3800 }, false, 1500, "raised" },
	{ "Type-C 1.6 A source: the step below it",
	  { true, 5, 5000, 1600, 500, .batt_mv = 3800 }, false, 1500, "raised" },
	{ "Type-C, firmware at 3000 mA: never lowered",
	  { true, 5, 5000, 3000, 3000, .batt_mv = 3800 }, false, 0, "already" },
	{ "Type-C, source 900, firmware 900",
	  { true, 5, 5000, 900, 900, .batt_mv = 3800 }, false, 0, "already" },
	{ "Type-C, source 500, firmware 900 (firmware above): no",
	  { true, 5, 5000, 500, 900, .batt_mv = 3800 }, false, 0, "already" },
	{ "Type-C never gets 9 V",
	  { true, 5, 5000, 3000, 2000, .batt_mv = 3800 }, false, 0, NULL },
	{ "PD, the guard holds",
	  { true, 6, 5000, 3000, 500, .batt_mv = 3800, .hold = true }, false, 0, "guard" },
	{ "PD, a value not answered",
	  { false, 6, 5000, 3000, 500, .batt_mv = 3800 }, false, 0, "not answered" },
	{ "PD, input suspended by the firmware (0)",
	  { true, 6, 5000, 3000, 0, .batt_mv = 3800 }, false, 0, "suspended" },
	{ "PD, no source maximum named",
	  { true, 6, 5000, 0, 500, .batt_mv = 3800 }, false, 0, "no source maximum" },
	{ "PD, input limit reads 0xffffffff uA (4294967 mA)",
	  { true, 6, 5000, 3000, 4294967, .batt_mv = 3800 }, false, 0, "above 2000 mA" },
};

static const struct {
	uint32_t adapter;
	enum icechg_kind want;
} kind_cases[] = {
	{ 5, ICECHG_TYPE_C },
	{ 6, ICECHG_PD },
	{ 7, ICECHG_PD },
	{ 8, ICECHG_PD },
	{ 0, ICECHG_NONE },
	{ 1, ICECHG_NONE },
	{ 2, ICECHG_NONE },
	{ 3, ICECHG_NONE },
	{ 4, ICECHG_NONE },
	{ 9, ICECHG_NONE },
	{ 10, ICECHG_NONE },
	{ 13, ICECHG_NONE },
	{ 17, ICECHG_NONE },
	{ 0x80, ICECHG_NONE },
};

static const struct {
	uint32_t from, cap, want;
} step_cases[] = {
	{ 0, 2000, 500 },
	{ 500, 2000, 900 },
	{ 900, 2000, 1200 },
	{ 1200, 2000, 1350 },
	{ 1350, 2000, 1500 },
	{ 1500, 2000, 1750 },
	{ 1750, 2000, 2000 },
	{ 2000, 2000, 0 },
	{ 2000, 2249, 0 },
	{ 2000, 3000, 2250 },
	{ 2250, 3000, 2500 },
	{ 2500, 3000, 2750 },
	{ 2750, 3000, 3000 },
	{ 3000, 3500, 0 },
	{ 500, 800, 0 },
	{ 1499, 1500, 1500 },
	{ 100, 400, 0 },
};

static const struct {
	uint32_t vbus, batt, want;
} hold_cases[] = {
	{ 5000, 3800, 4500 },
	{ 5000, 4100, 4500 },
	{ 5000, 4101, 4550 },
	{ 9000, 3800, 7500 },
	{ 7001, 4200, 7500 },
	{ 7000, 3800, 4500 },
};

static const struct {
	uint32_t vbus, source, icl;
	bool collapse;
	enum icechg_9v want;
} outcome_cases[] = {
	{ 9000, 2000, 2000, false, ICECHG_9V_HELD },
	{ 8900, 3000, 2000, false, ICECHG_9V_HELD },
	{ 5000, 2000, 2000, false, ICECHG_9V_STAYED_5V },
	{ 7000, 2000, 2000, false, ICECHG_9V_STAYED_5V },
	{ 7400, 2000, 2000, false, ICECHG_9V_TAKE_BACK },
	{ 9000, 2000, 2000, true, ICECHG_9V_TAKE_BACK },
	{ 9000, 1500, 2000, false, ICECHG_9V_TAKE_BACK },
	{ 9000, 0, 2000, false, ICECHG_9V_TAKE_BACK },
};

static const struct {
	uint32_t batt, vbus;
	bool want;
} over_cases[] = {
	{ 4508, 5000, false },
	{ 4509, 5000, true },
	{ 3850, 11000, false },
	{ 3850, 11001, true },
	{ 3850, 9000, false },
};

static const struct {
	bool stopped;
	int32_t t;
	uint32_t batt, vbus, over;
	bool want;
} stop_cases[] = {
	{ false, 260, 3850, 5000, 0, false },	/* normal: stage A */
	{ false, 529, 3850, 5000, 0, false },
	{ false, 530, 3850, 5000, 0, true },	/* 53.0 C stops */
	{ false, -100, 3850, 5000, 0, false },
	{ false, -101, 3850, 5000, 0, true },	/* below -10 C stops */
	{ false, 260, 4520, 5000, 1, false },	/* one over reading does not stop */
	{ false, 260, 4520, 5000, 2, true },	/* two in a row stop */
	{ true, 520, 3850, 5000, 0, true },	/* still 52 C: stays off */
	{ true, 510, 3850, 5000, 0, true },
	{ true, 509, 3850, 5000, 0, false },	/* back inside: on again */
	{ true, -81, 3850, 5000, 0, true },
	{ true, -80, 3850, 5000, 0, false },	/* back inside from the cold: on again */
	{ true, 260, 4400, 5000, 0, true },	/* battery not yet under 4400 mV */
	{ true, 260, 4399, 5000, 0, false },	/* battery under 4400 mV: on again */
	{ true, 260, 3850, 11001, 0, true },
	{ true, 260, 3850, 11000, 0, false },
};

static const struct {
	bool low;
	int32_t t;
	bool want;
} low_cases[] = {
	{ false, 260, false },
	{ false, 119, true },
	{ false, 120, false },
	{ false, 449, false },
	{ false, 450, true },
	{ true, 139, true },
	{ true, 140, false },
	{ true, 429, false },
	{ true, 430, true },
};

static unsigned total;
static unsigned failed;

static void
verdict(const char *name, bool pass, const char *detail)
{
	total++;
	if (pass) {
		printf("ok   %s\n", name);
		return;
	}
	failed++;
	printf("FAIL %s: %s\n", name, detail);
}

/* the invariant every plan must keep: no write, or a raise that stays under three ceilings */
static void
check_invariant(const struct plan_case *c, const struct icechg_plan *p)
{
	char name[192];
	char detail[160];
	const char *which = "";
	bool pass = true;
	uint32_t adapter = c->in.adapter;
	bool pd = (adapter >= 6 && adapter <= 8) || (c->in.pd_contract && (adapter == 1 || adapter == 9));
	uint32_t ceiling = pd && c->in.pd27w && c->in.vbus_mv > 7000 ? 3000 : 2000;

	if (adapter == 1 && !pd)
		ceiling = 900;
	if (p->icl_ma > ceiling) {
		pass = false;
		which = "above the input current ceiling";
	} else if (p->icl_ma > c->in.source_ma) {
		pass = false;
		which = "above the source maximum";
	} else if (p->icl_ma != 0 && p->icl_ma <= c->in.icl_ma) {
		pass = false;
		which = "not above the limit already in force";
	}
	snprintf(name, sizeof(name), "never lower: %s", c->name);
	snprintf(detail, sizeof(detail), "icl_ma=%u, in.icl_ma=%u, in.source_ma=%u: %s",
		 p->icl_ma, c->in.icl_ma, c->in.source_ma, which);
	verdict(name, pass, detail);
}

static void
check_case(const struct plan_case *c)
{
	struct icechg_plan p;
	char detail[224];
	bool pass;

	icechg_plan(&c->in, &p);
	pass = p.ask_9v == c->ask_9v && p.icl_ma == c->icl_ma &&
	    (c->why == NULL || (p.why != NULL && strstr(p.why, c->why) != NULL));
	snprintf(detail, sizeof(detail), "got ask_9v=%s icl_ma=%u why=%s",
		 p.ask_9v ? "true" : "false", p.icl_ma, p.why != NULL ? p.why : "(null)");
	verdict(c->name, pass, detail);
	check_invariant(c, &p);
}

static void
check_kinds(void)
{
	unsigned i;

	for (i = 0; i < sizeof(kind_cases) / sizeof(kind_cases[0]); i++) {
		enum icechg_kind got = icechg_kind_of(kind_cases[i].adapter);
		char name[64], detail[64];

		snprintf(name, sizeof(name), "icechg_kind_of(%u)", kind_cases[i].adapter);
		snprintf(detail, sizeof(detail), "got %d, want %d", (int)got, (int)kind_cases[i].want);
		verdict(name, got == kind_cases[i].want, detail);
	}
}

static void
check_steps(void)
{
	unsigned i;

	for (i = 0; i < sizeof(step_cases) / sizeof(step_cases[0]); i++) {
		uint32_t got = icechg_next_step(step_cases[i].from, step_cases[i].cap);
		char name[64], detail[64];

		snprintf(name, sizeof(name), "icechg_next_step(%u, %u)",
			 step_cases[i].from, step_cases[i].cap);
		snprintf(detail, sizeof(detail), "got %u, want %u", got, step_cases[i].want);
		verdict(name, got == step_cases[i].want, detail);
	}
}

static void
check_holds(void)
{
	unsigned i;

	for (i = 0; i < sizeof(hold_cases) / sizeof(hold_cases[0]); i++) {
		uint32_t got = icechg_hold_mv(hold_cases[i].vbus, hold_cases[i].batt);
		char name[64], detail[64];

		snprintf(name, sizeof(name), "icechg_hold_mv(%u, %u)",
			 hold_cases[i].vbus, hold_cases[i].batt);
		snprintf(detail, sizeof(detail), "got %u, want %u", got, hold_cases[i].want);
		verdict(name, got == hold_cases[i].want, detail);
	}
}

static const char *
outcome_name(enum icechg_9v v)
{
	switch (v) {
	case ICECHG_9V_HELD:
		return "HELD";
	case ICECHG_9V_STAYED_5V:
		return "STAYED_5V";
	case ICECHG_9V_TAKE_BACK:
		return "TAKE_BACK";
	}
	return "?";
}

static void
check_outcomes(void)
{
	unsigned i;

	for (i = 0; i < sizeof(outcome_cases) / sizeof(outcome_cases[0]); i++) {
		enum icechg_9v got = icechg_9v_outcome(outcome_cases[i].vbus, outcome_cases[i].collapse,
						       outcome_cases[i].source, outcome_cases[i].icl);
		char name[80], detail[80];

		snprintf(name, sizeof(name), "icechg_9v_outcome(%u, %s, %u, %u)",
			 outcome_cases[i].vbus, outcome_cases[i].collapse ? "true" : "false",
			 outcome_cases[i].source, outcome_cases[i].icl);
		snprintf(detail, sizeof(detail), "got %s, want %s", outcome_name(got),
			 outcome_name(outcome_cases[i].want));
		verdict(name, got == outcome_cases[i].want, detail);
	}
}

static void
check_name(const char *what, uint32_t adapter, const char *want)
{
	const char *got = icechg_adapter_name(adapter);
	char detail[128];

	snprintf(detail, sizeof(detail), "got \"%s\", want \"%s\"", got, want);
	verdict(what, strcmp(got, want) == 0, detail);
}

static void
check_walk(void)
{
	static const uint32_t want[] = { 900, 1200, 1350, 1500, 1750, 2000 };
	const unsigned nwant = sizeof(want) / sizeof(want[0]);
	uint32_t cur = 500, step;
	char seen[96];
	size_t off = 0;
	unsigned n = 0;
	bool pass = true;

	seen[0] = '\0';
	while ((step = icechg_next_step(cur, ICECHG_TOP_MA)) != 0) {
		if (n >= nwant || step != want[n])
			pass = false;
		if (off < sizeof(seen))
			off += (size_t)snprintf(seen + off, sizeof(seen) - off, "%s%u",
						n != 0 ? " " : "", step);
		n++;
		cur = step;
		if (n > 16)
			break;	/* a header that never reaches 0 must not spin this */
	}
	if (n != nwant)
		pass = false;
	verdict("walk from 500 mA visits 900 1200 1350 1500 1750 2000", pass, seen);
}

static void
check_guard_walk(void)
{
	static const int32_t temps[] = { 520, 530, 520, 509, 520 };
	static const bool want[] = { false, true, true, false, false };
	bool stopped = false, pass = true;
	char seen[96];
	size_t off = 0;
	unsigned i;

	seen[0] = '\0';
	for (i = 0; i < sizeof(temps) / sizeof(temps[0]); i++) {
		stopped = icechg_guard_stop(stopped, temps[i], 3850, 5000, 0);
		if (stopped != want[i])
			pass = false;
		if (off < sizeof(seen))
			off += (size_t)snprintf(seen + off, sizeof(seen) - off, "%s%s",
						i != 0 ? " " : "", stopped ? "stopped" : "running");
	}
	verdict("guard walk: 52 C on, 53 C off, 52 C still off, 50.9 C on again, 52 C stays on",
		pass, seen);
}

static void
check_guard(void)
{
	unsigned i;

	for (i = 0; i < sizeof(over_cases) / sizeof(over_cases[0]); i++) {
		bool got = icechg_guard_over(over_cases[i].batt, over_cases[i].vbus);
		char name[80], detail[80];

		snprintf(name, sizeof(name), "icechg_guard_over(%u, %u)",
			 over_cases[i].batt, over_cases[i].vbus);
		snprintf(detail, sizeof(detail), "got %s, want %s", got ? "true" : "false",
			 over_cases[i].want ? "true" : "false");
		verdict(name, got == over_cases[i].want, detail);
	}

	for (i = 0; i < sizeof(stop_cases) / sizeof(stop_cases[0]); i++) {
		bool got = icechg_guard_stop(stop_cases[i].stopped, stop_cases[i].t,
					     stop_cases[i].batt, stop_cases[i].vbus,
					     stop_cases[i].over);
		char name[96], detail[80];

		snprintf(name, sizeof(name), "icechg_guard_stop(%s, %d, %u, %u, %u)",
			 stop_cases[i].stopped ? "true" : "false", (int)stop_cases[i].t,
			 stop_cases[i].batt, stop_cases[i].vbus, stop_cases[i].over);
		snprintf(detail, sizeof(detail), "got %s, want %s", got ? "true" : "false",
			 stop_cases[i].want ? "true" : "false");
		verdict(name, got == stop_cases[i].want, detail);
	}

	for (i = 0; i < sizeof(low_cases) / sizeof(low_cases[0]); i++) {
		bool got = icechg_guard_low(low_cases[i].low, low_cases[i].t);
		char name[64], detail[64];

		snprintf(name, sizeof(name), "icechg_guard_low(%s, %d)",
			 low_cases[i].low ? "true" : "false", (int)low_cases[i].t);
		snprintf(detail, sizeof(detail), "got %s, want %s", got ? "true" : "false",
			 low_cases[i].want ? "true" : "false");
		verdict(name, got == low_cases[i].want, detail);
	}

	check_guard_walk();
}

/* icebatt=6: the owner's stage B guard for the charge enable, and the charge current rows */
static const struct {
	bool stopped, by_mv, fresh;
	int32_t t;
	uint32_t batt, vbus;
	bool want;
} enable_cases[] = {
	/* stage A's own readings: on */
	{ false, false, true, 230, 3854, 4605, true },
	{ false, false, true, 270, 3848, 4683, true },
	/* the bounds as the owner gave them: 12 and 45 C inside, 4508 mV and 11 V inside */
	{ false, false, true, 120, 3850, 5000, true },
	{ false, false, true, 450, 3850, 5000, true },
	{ false, false, true, 119, 3850, 5000, false },
	{ false, false, true, 451, 3850, 5000, false },
	{ false, false, true, 250, 4508, 5000, true },
	{ false, false, true, 250, 4509, 5000, false },
	{ false, false, true, 250, 3850, 11000, true },
	{ false, false, true, 250, 3850, 11001, false },
	/* a value not answered, or a zero battery voltage: off */
	{ false, false, false, 250, 3850, 5000, false },
	{ false, false, true, 250, 0, 5000, false },
	{ true, false, false, 250, 3850, 5000, false },
	/* far out of range */
	{ false, false, true, -150, 3850, 5000, false },
	{ false, false, true, 600, 3850, 5000, false },
	{ false, false, true, 250, 3850, 20000, false },
	/* on again only inside 14 .. 43 C */
	{ true, false, true, 130, 3850, 5000, false },
	{ true, false, true, 140, 3850, 5000, true },
	{ true, false, true, 440, 3850, 5000, false },
	{ true, false, true, 430, 3850, 5000, true },
	/* stopped for the voltage: on again only under 4400 mV; stopped for something else: the voltage band is 4508 */
	{ true, true, true, 250, 4450, 5000, false },
	{ true, true, true, 250, 4399, 5000, true },
	{ true, false, true, 250, 4450, 5000, true },
	/* stopped, still out of range */
	{ true, false, true, 250, 4509, 5000, false },
	{ true, false, true, 250, 3850, 11001, false },
};

static const struct {
	uint32_t adapter, fw, want;
} fcc_cases[] = {
	{ 9, 2500, 2200 },      /* stage A: BrickID, the firmware at 2500 mA */
	{ 9, 2200, 0 },
	{ 9, 1000, 0 },         /* never raised */
	{ 9, 0, 0 },            /* not answered: no write */
	{ 1, 2500, 600 },       /* SDP */
	{ 3, 2500, 1600 },      /* CDP */
	{ 2, 2500, 2200 },      /* DCP */
	{ 6, 2500, 0 },         /* PD: row 3300, the firmware's 2500 stands */
	{ 6, 5000, 3300 },      /* battery FCC stays capped independently of the 27 W input ladder */
	{ 7, 4000, 3300 },
	{ 8, 3301, 3300 },
	{ 8, 3300, 0 },
	{ 17, 3000, 2200 },     /* a PD host */
	{ 0x80, 3000, 2200 },   /* HVDCP */
	{ 13, 3300, 2200 },     /* SVOOC: charged as DCP */
	{ 0, 2500, 2200 },      /* unknown */
};

static void
check_enable(void)
{
	char name[160], detail[64];
	unsigned i;

	for (i = 0; i < sizeof(enable_cases) / sizeof(enable_cases[0]); i++) {
		bool got = icechg_enable_want(enable_cases[i].stopped, enable_cases[i].by_mv, enable_cases[i].fresh,
					      enable_cases[i].t, enable_cases[i].batt, enable_cases[i].vbus);

		snprintf(name, sizeof(name), "icechg_enable_want(stopped %d, by_mv %d, fresh %d, %d, %u, %u)",
			 enable_cases[i].stopped, enable_cases[i].by_mv, enable_cases[i].fresh, (int)enable_cases[i].t,
			 enable_cases[i].batt, enable_cases[i].vbus);
		snprintf(detail, sizeof(detail), "got %d, want %d", got, enable_cases[i].want);
		verdict(name, got == enable_cases[i].want, detail);
	}
	for (i = 0; i < sizeof(fcc_cases) / sizeof(fcc_cases[0]); i++) {
		uint32_t got = icechg_fcc_lower_ma(fcc_cases[i].adapter, fcc_cases[i].fw);

		snprintf(name, sizeof(name), "icechg_fcc_lower_ma(%u, %u)", fcc_cases[i].adapter, fcc_cases[i].fw);
		snprintf(detail, sizeof(detail), "got %u, want %u", got, fcc_cases[i].want);
		verdict(name, got == fcc_cases[i].want, detail);
		/* never above the firmware's value */
		snprintf(name, sizeof(name), "icechg_fcc_lower_ma(%u, %u) never raises", fcc_cases[i].adapter, fcc_cases[i].fw);
		verdict(name, got == 0 || got < fcc_cases[i].fw, detail);
	}
	/* a walk: a battery warming through 45 C and cooling back, stopping once and coming back once */
	{
		static const int32_t temps[] = { 300, 440, 450, 455, 449, 435, 431, 430, 420 };
		static const bool want[] = { true, true, true, false, false, false, false, true, true };
		bool stopped = false, pass = true;
		char seen[64] = "";

		for (i = 0; i < sizeof(temps) / sizeof(temps[0]); i++) {
			bool on = icechg_enable_want(stopped, false, true, temps[i], 3900, 5000);

			stopped = !on;
			pass = pass && on == want[i];
			strncat(seen, on ? "1" : "0", sizeof(seen) - strlen(seen) - 1);
		}
		verdict("enable walk 30 44 45 45.5 44.9 43.5 43.1 43 42 C: 111000011", pass, seen);
	}
}

int
main(void)
{
	unsigned i;

	for (i = 0; i < sizeof(cases) / sizeof(cases[0]); i++)
		check_case(&cases[i]);

	check_kinds();
	check_steps();
	check_holds();
	check_outcomes();
	check_name("icechg_adapter_name(9) is BrickID", 9, "BrickID");
	check_name("icechg_adapter_name(6) is PD", 6, "PD");
	check_name("icechg_adapter_name(1) is SDP", 1, "SDP");
	check_walk();
	check_guard();
	check_enable();

	printf("%u cases, %u failed\n", total, failed);
	return failed != 0 ? 1 : 0;
}
