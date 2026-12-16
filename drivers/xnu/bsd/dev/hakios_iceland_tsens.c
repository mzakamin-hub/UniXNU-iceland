/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") temperature sensors, read only: seven TSENS controllers (TM blocks of
 * one 4 KB page each), 55 sensors, as the Pad's own device tree has them. Nothing here writes a register: every access is
 * a 32-bit read of a temperature, a threshold or a mask.
 *
 * Where the facts come from: the Pad's mainline device tree (kaanapali.dtsi tsens0-6 (reg[0] = the TM block,
 * #qcom,sensors) and its thermal-zones, which name every sensor's zone); the register layout is Linux's tsens-v2
 * (drivers/thermal/qcom/tsens-v2.c, tsens.c: TM = reg[0], the status of sensor n at TM + 0xa0 + 4n), facts only, written
 * here.
 *   tsens0 @ 0x0c229000, 5 sensors: cpullc-0-0/1 (cluster 0's cache), qmx-0-0..2
 *   tsens1 @ 0x0c22a000, 12: cpu-0-0-0 .. cpu-0-5-1 (cpu0-5, two sensors each)
 *   tsens2 @ 0x0c22b000, 7: cpullc-1-0/1, qmx-1-0..4
 *   tsens3 @ 0x0c22c000, 4: cpu-1-0-0 .. cpu-1-1-1 (cpu6-7, the prime pair)
 *   tsens4 @ 0x0c22d000, 8: nsphvx-0..3, nsphmx-0..3
 *   tsens5 @ 0x0c22e000, 12: gpuss-0..10, ddr
 *   tsens6 @ 0x0c22f000, 7: mdmss-0..3, camera-0/1, video
 * In a TM block: INT_EN at 0x04; UPPER_LOWER_INT_MASK at 0x10; CRITICAL_INT_MASK at 0x1c; sensor n's upper / lower
 * threshold at 0x20 + 4n (lower = bits 0-11, upper = bits 12-23, each a signed 12-bit count of tenths of a degree C);
 * sensor n's critical threshold at 0x60 + 4n (bits 0-11, signed tenths); sensor n's status at 0xa0 + 4n: bits 0-11 = the
 * last temperature (signed 12-bit tenths of a degree C), bit 21 = valid. A sensor without the valid bit has no reading and
 * is skipped.
 *
 * Linux's trips on this tablet, for reference (its device tree's thermal-zones; they are Linux's policy, not registers:
 * what the firmware itself left in the threshold registers is what icetsens=N's second line shows):
 *   every SoC zone: hot at 120 C, critical at 125 C (Linux powers the tablet off there);
 *   gpuss-0..10: passive at 105 C (hysteresis 5) with the GPU as cooling device -- what icegpu_thermal=1 follows;
 *   the board's CPU zones: passive at 105 C (hysteresis 5), 112 C (cooling state 14, hysteresis 4) and
 *     114 C (the lowest clock, hysteresis 6) -- what icecpu_trips=1 follows (the cache zones have the
 *     112/114 pair only, the QMX zones none). There is no 95 C CPU trip in the DT: 95000 mC occurs only
 *     in the PMIC zones (flat.dts:10022-10208). This kernel's own governor cap starts at 90 C, a policy
 *     margin under the DT's first passive trip, not a DT trip (CAPSTART_DECI, hakios_iceland_cpu.c).
 *
 * Boot-args, all off unless given (without any of them nothing is mapped and no register is read):
 *   icetsens=N  map the seven pages 2 s into the run and say what they hold: once, each controller's INT_EN and its two
 *               masks, every sensor's temperature (a line a controller) and the thresholds the firmware set (a second
 *               line a controller, lower/upper/critical in whole degrees C); then every N s one line with the hottest
 *               sensor of each group (N == 1 means 10 s; N > 1 is clamped to 2..60). The mappings stay for the run, so
 *               icecpu_trips / icegpu_thermal / thermal-level read them; N is the amount of talking, not the reading.
 *   icecpu_trips=1, icegpu_thermal=1, thermal-level=1  no lines of this file's own: only the mapping and the groups, for
 *               the CPU governor, the GPU's DCVS and the thermal level (each parses its own boot-arg; this file starts
 *               when any of the four is given).
 *   icethermal=1|2  the bundle (hakios_iceland_thermal_arg): 1 = icecpu_trips, icegpu_thermal, icegpu_caps,
 *               ice_floor_yield, thermal-level; 2 = those and the CPU governor's icecpu_tstat, icecpu_ceil and
 *               icecpu_gears. A consumer's own boot-arg still wins (name=0 turns it off); this file starts for the
 *               bundle as it does for any of the four.
 *   icetherm_irq=1  (PMT1, default 0) the up/low threshold interrupts behind the CPU governor's long rest: the one part
 *               of this file that writes registers (the "PMT1" block at the end says which, and how they go back). Without
 *               it, this file stays read only.
 * On QEMU (the firmware's PSCI over HVC, psci_smp_hvc) the Pad's addresses do not exist: nothing is mapped and nothing
 * is read, one line says so. Lines go to the kernel log, prefixed "icetsens:".
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>

#include "hakios_iceland_tsens.h"

#define say(...) printf("icetsens: " __VA_ARGS__)
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

extern uint32_t psci_smp_hvc;           /* osfmk/arm64/psci_smp.c: 1 = the firmware's PSCI is called over HVC (QEMU) */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

#define TSENS_CONTROLLERS       7u
#define TSENS_PAGE              0x1000u

#define TM_INT_EN               0x04u
#define TM_UPPER_LOWER_MASK     0x10u
#define TM_CRITICAL_MASK        0x1cu
#define TM_UPPER_LOWER          0x20u  /* sensor n's lower (bits 0-11) and upper (bits 12-23) threshold, tenths C */
#define TM_CRITICAL             0x60u  /* sensor n's critical threshold, bits 0-11, tenths C */
#define TM_STATUS               0xa0u  /* sensor n's last temperature, bits 0-11, bit 21 valid, tenths C */

/* the controllers, in the device tree's order; a group's tables below index this array */
static const struct {
	uint32_t tm;
	uint32_t count;
} ice_tsens[TSENS_CONTROLLERS] = {
	{ 0x0c229000u, 5 },             /* tsens0: cpullc-0-0/1, qmx-0-0..2 */
	{ 0x0c22a000u, 12 },            /* tsens1: cpu-0-0-0 .. cpu-0-5-1 */
	{ 0x0c22b000u, 7 },             /* tsens2: cpullc-1-0/1, qmx-1-0..4 */
	{ 0x0c22c000u, 4 },             /* tsens3: cpu-1-0-0 .. cpu-1-1-1 */
	{ 0x0c22d000u, 8 },             /* tsens4: nsphvx-0..3, nsphmx-0..3 */
	{ 0x0c22e000u, 12 },            /* tsens5: gpuss-0..10, ddr */
	{ 0x0c22f000u, 7 },             /* tsens6: mdmss-0..3, camera-0/1, video */
};

/*
 * The groups in hakios_iceland_tsens.h's enum order: the controller, the first sensor of the group in it and how many
 * sensors. (tsens0: 0,1 = cpullc-0-0/1, 2..4 = qmx-0-0..2; tsens1: 0..11 = cpu-0-0-0 .. cpu-0-5-1; tsens2: 0,1 =
 * cpullc-1-0/1, 2..6 = qmx-1-0..4; tsens3: 0..3 = cpu-1-0-0 .. cpu-1-1-1; tsens4: 0..3 = nsphvx-0..3, 4..7 =
 * nsphmx-0..3; tsens5: 0..10 = gpuss-0..10, 11 = ddr; tsens6: 0..3 = mdmss-0..3, 4,5 = camera-0/1, 6 = video.)
 */
static const struct {
	uint8_t ctrl, first, count;
} ice_group[ICETSENS_GROUPS] = {
	{ 1, 0, 12 },                   /* ICETSENS_CPU0 */
	{ 3, 0, 4 },                    /* ICETSENS_CPU1 */
	{ 0, 0, 2 },                    /* ICETSENS_LLC0 */
	{ 0, 2, 3 },                    /* ICETSENS_QMX0 */
	{ 2, 0, 2 },                    /* ICETSENS_LLC1 */
	{ 2, 2, 5 },                    /* ICETSENS_QMX1 */
	{ 4, 0, 8 },                    /* ICETSENS_NSP */
	{ 5, 0, 11 },                   /* ICETSENS_GPU */
	{ 5, 11, 1 },                   /* ICETSENS_DDR */
	{ 6, 0, 4 },                    /* ICETSENS_MODEM */
	{ 6, 4, 2 },                    /* ICETSENS_CAMERA */
	{ 6, 6, 1 },                    /* ICETSENS_VIDEO */
};

static vm_offset_t tsens_tm[TSENS_CONTROLLERS];
static volatile uint32_t tsens_ready;   /* set last, after every page is mapped: the readers below take it first */
static bool therm_wanted(void);         /* PMT1 (icetherm_irq=1): the block at the end of this file */
static void therm_start(void);

/* the groups' short names, as the thermal-zones' zones name them (tsens_zones' line and the governor's hot trace) */
static const char *tsens_names[ICETSENS_GROUPS] = {
	"cpu0", "cpu1", "llc0", "qmx0", "llc1", "qmx1", "nsp", "gpu", "ddr", "modem", "cam", "video",
};

static inline uint32_t
tsens_rd(vm_offset_t a)
{
	return *(volatile uint32_t *)a;
}

/* bits 0-11 of v as a signed 12-bit number (as bsd/dev/hakios_iceland_cpu.c's domain_temp does it) */
static inline int32_t
tsens_deci(uint32_t v)
{
	return (int32_t)((v & 0xfff) << 20) >> 20;
}

/*
 * K3 R10 (5 Dec), icetsens_rr=1 (built in; icetsens_rr=0 = one read, as before): a sensor's status word read without its
 * valid bit (bit 21, TM_STATUS above: our own layout) is read again, up to three reads in all; with no valid read, the
 * second read stands when its temperature field (bits 0-11) equals the first's, else the third when it equals the
 * second's; else the sample stays invalid (-1000 for the readers, as before). The order of the reads is Linux's
 * tsens_read_temp (drivers/thermal/qcom/tsens.c, MAX_READ_RETRY 3: a fact, re-implemented here); the idea came from
 * yzddmr6 0517baf (BSD-2-Clause-Patent; their PianoThermal on SM8750, a different sensor map: none of its values used).
 * Reads only, safe in any context (the interrupt path too): only counters, which tsens_thread prints.
 */
static uint32_t tsens_rr;               /* icetsens_rr, read once in hakios_iceland_tsens_init */
static uint32_t tsens_rr_first, tsens_rr_valid, tsens_rr_equal, tsens_rr_lost;

static uint32_t
tsens_status(vm_offset_t tm, uint32_t s)
{
	uint32_t r[3];

	r[0] = tsens_rd(tm + TM_STATUS + 4 * s);
	if ((r[0] & (1u << 21)) || tsens_rr == 0) {
		return r[0];
	}
	__atomic_add_fetch(&tsens_rr_first, 1, __ATOMIC_RELAXED);
	for (uint32_t i = 1; i < 3; i++) {
		r[i] = tsens_rd(tm + TM_STATUS + 4 * s);
		if (r[i] & (1u << 21)) {
			__atomic_add_fetch(&tsens_rr_valid, 1, __ATOMIC_RELAXED);
			return r[i];
		}
	}
	if ((r[0] & 0xfff) == (r[1] & 0xfff)) {
		__atomic_add_fetch(&tsens_rr_equal, 1, __ATOMIC_RELAXED);
		return r[1] | (1u << 21);
	}
	if ((r[1] & 0xfff) == (r[2] & 0xfff)) {
		__atomic_add_fetch(&tsens_rr_equal, 1, __ATOMIC_RELAXED);
		return r[2] | (1u << 21);
	}
	__atomic_add_fetch(&tsens_rr_lost, 1, __ATOMIC_RELAXED);
	return r[2];
}

/* a temperature in tenths of a degree C as "61.2" (the sign once, the fraction absolute); "-" when there is no reading */
static const char *
deci_str(char *buf, size_t size, int32_t deci)
{
	const int32_t a = deci < 0 ? -deci : deci;       /* the sign is printed once, the fraction is absolute */

	if (deci <= -1000) {
		return "-";
	}
	snprintf(buf, size, "%s%d.%d", deci < 0 ? "-" : "", a / 10, a % 10);
	return buf;
}

/*
 * The bundle boot-arg, icethermal=N (bundle 1 = the proven set, 2 = that and the CPU governor's tstat / ceil / gears):
 * name's own boot-arg wins if it is on the line (name=0 turns that one off), otherwise 1 when icethermal >= bundle, else 0.
 * Asked once by each consumer as it parses; nothing is cached, so a name=0 on the line needs no ordering.
 */
uint32_t
hakios_iceland_thermal_arg(const char *name, uint32_t bundle)
{
	uint32_t v = 0, level = 0;

	if (name != NULL && PE_parse_boot_argn(name, &v, sizeof(v))) {
		return v;
	}
	if (PE_parse_boot_argn("icethermal", &level, sizeof(level)) && level >= bundle) {
		return 1;
	}
	return 0;
}

/* icetsens=N, line a controller: the masks and every sensor's last temperature */
static void
tsens_show(unsigned c)
{
	char line[400], val[16];
	int at;

	at = snprintf(line, sizeof(line), "tsens%u: int_en %#x, upper/lower mask %#x, critical mask %#x; C:", c,
	    tsens_rd(tsens_tm[c] + TM_INT_EN), tsens_rd(tsens_tm[c] + TM_UPPER_LOWER_MASK),
	    tsens_rd(tsens_tm[c] + TM_CRITICAL_MASK));
	for (uint32_t i = 0; i < ice_tsens[c].count && at > 0 && (size_t)at < sizeof(line); i++) {
		const uint32_t v = tsens_rd(tsens_tm[c] + TM_STATUS + 4 * i);

		at += snprintf(line + at, sizeof(line) - (size_t)at, " %s",
		    (v & (1u << 21)) ? deci_str(val, sizeof(val), tsens_deci(v)) : "-");
	}
	say("%s\n", line);
}

/* icetsens=N, line a controller: the firmware's own thresholds in whole degrees C (tenths, divided by 10) */
static void
tsens_thresholds(unsigned c)
{
	char line[400];
	int at;

	at = snprintf(line, sizeof(line), "tsens%u: the firmware's thresholds, lower/upper/critical C:", c);
	for (uint32_t i = 0; i < ice_tsens[c].count && at > 0 && (size_t)at < sizeof(line); i++) {
		const uint32_t ul = tsens_rd(tsens_tm[c] + TM_UPPER_LOWER + 4 * i);
		const uint32_t cr = tsens_rd(tsens_tm[c] + TM_CRITICAL + 4 * i);
		const int32_t lower = tsens_deci(ul);
		const int32_t upper = (int32_t)(((ul >> 12) & 0xfff) << 20) >> 20;
		const int32_t critical = tsens_deci(cr);

		at += snprintf(line + at, sizeof(line) - (size_t)at, " %d/%d/%d", lower / 10, upper / 10, critical / 10);
	}
	say("%s\n", line);
}

/* icetsens=N, the periodic line: the hottest sensor of each group (its name, as the thermal-zones' zones name them) */
static void
tsens_zones(void)
{
	char line[400], val[16];
	int at;

	at = snprintf(line, sizeof(line), "zones:");
	for (unsigned g = 0; g < ICETSENS_GROUPS && at > 0 && (size_t)at < sizeof(line); g++) {
		at += snprintf(line + at, sizeof(line) - (size_t)at, " %s %s", tsens_names[g],
		    deci_str(val, sizeof(val), hakios_iceland_tsens_group_deci(g)));
	}
	say("%s C (the hottest sensor of each)\n", line);
}

/* K3 R10: one line when the invalid-first-read count moved since `last` (icetsens_rr=1 only); returns the count */
static uint32_t
tsens_rr_report(uint32_t last)
{
	const uint32_t first = __atomic_load_n(&tsens_rr_first, __ATOMIC_RELAXED);

	if (tsens_rr != 0 && first != last) {
		say("rr: %u invalid first reads: %u valid on a re-read, %u taken as two equal reads, %u still invalid\n", first,
		    __atomic_load_n(&tsens_rr_valid, __ATOMIC_RELAXED), __atomic_load_n(&tsens_rr_equal, __ATOMIC_RELAXED),
		    __atomic_load_n(&tsens_rr_lost, __ATOMIC_RELAXED));
	}
	return first;
}

/*
 * 2 s into the run: the Pad or not, the pages, then (icetsens=N only) the dump and the periodic line. The 2 s only keep
 * these lines out of the first seconds' log.
 */
static void
tsens_thread(void *arg, wait_result_t w __unused)
{
	const uint32_t n = (uint32_t)(uintptr_t)arg;
	uint32_t trips = 0, gpu = 0, level = 0, every;

	delay_for_interval(2000, NSEC_PER_MSEC);
	if (tsens_rr) {
		say("icetsens_rr=1: a sample without its valid bit is read again (up to 3 reads, then two equal reads)\n");
	}
	if (psci_smp_hvc) {
		say("PSCI is over hvc here: not the Pad, nothing mapped or read\n");
		return;
	}
	for (uint32_t c = 0; c < TSENS_CONTROLLERS; c++) {
		tsens_tm[c] = ml_io_map(ice_tsens[c].tm, TSENS_PAGE);
		if (tsens_tm[c] == 0) {
			say("tsens%u at %#x: ml_io_map gave nothing: no sensor is read\n", c, ice_tsens[c].tm);
			return;                 /* (tsens_ready stays 0: the readers keep their -1000) */
		}
	}
	/* (read here again: this file starts for any of the four, and the line says which one asked) */
	trips = hakios_iceland_thermal_arg("icecpu_trips", 1);
	gpu = hakios_iceland_thermal_arg("icegpu_thermal", 1);
	level = hakios_iceland_thermal_arg("thermal-level", 1);
	__atomic_store_n(&tsens_ready, 1, __ATOMIC_RELEASE);
	say("mapped: 7 controllers, 55 sensors; %s (icetsens=%u icecpu_trips=%u icegpu_thermal=%u thermal-level=%u)\n",
	    therm_wanted() ? "icetherm_irq=1: the up/low interrupt registers are written (the irq lines say which)" :
	    "read only, no register is written", n, trips, gpu, level);
	if (therm_wanted()) {
		therm_start();                  /* PMT1: the proof on each controller, then live (or off for the boot) */
	}
	if (n == 0) {
		/* (the other three only read the groups); K3 R10: the re-read counters, every 60 s while they move */
		for (uint32_t last = 0; tsens_rr != 0;) {
			delay_for_interval(60 * 1000, NSEC_PER_MSEC);
			last = tsens_rr_report(last);
		}
		return;
	}
	for (uint32_t c = 0; c < TSENS_CONTROLLERS; c++) {
		tsens_show(c);
		tsens_thresholds(c);
	}
	every = n == 1 ? 10 : n < 2 ? 2 : n > 60 ? 60 : n;
	say("every %u s: the hottest sensor of each group (tenths of a degree C, \"-\" = no valid reading)\n", every);
	for (uint32_t last = 0;;) {
		delay_for_interval(every * 1000, NSEC_PER_MSEC);
		tsens_zones();
		last = tsens_rr_report(last);
	}
}

/*
 * PUD-P1 (hakios-xnu-kernel-pudding 0f98f0b5 scmi_gov_thread, APSL-2.0: SCMI_T_EMERG 78.0 C / SCMI_T_EMERG_CLEAR 70.0 C,
 * the same SoC), boot-arg icecpu_shed=1 (default 0: nothing of this runs): thermal core shedding. Every 100 ms each core's
 * own two sensors (tsens1 2c, 2c+1 for cpu0-5; tsens3 2(c-6), 2(c-6)+1 for the prime pair cpu6-7, the Pad's
 * thermal-zones cpu-0-N-0/1 and cpu-1-N-0/1): a core at or above icecpu_shed_hot=D (tenths, default 780) is taken out
 * of the scheduler's recommended cores, and put back once below icecpu_shed_cool=D (default 700). cpu0 is never shed.
 * Sheng has nothing of the kind (UniXNU-sheng 993f6bd and its 55 refs: no recommended-core or offline policy; its
 * thermal answer is the pressure level, ours thermal-level=1). Our governor's clock caps (hakios_iceland_cpu.c: 90 C hot,
 * 110 C too hot) still act; this only parks the hottest cores earlier. Line "icetsens: shed: mask ..." at each change.
 * icecpu_shed=2 is QEMU's test of the path (no sensors there): cpu7 taken out 60 s into the run and put back 20 s later.
 */
extern void sched_perfcontrol_update_recommended_cores(uint32_t recommended_cores);
extern unsigned int ml_get_cpu_count(void);

volatile uint32_t hakios_shed_mask;     /* cores out of the recommended set (icecpu_shed), bit n = cpu n; 0 when nothing is shed */

static int32_t
shed_core_deci(uint32_t c)
{
	const uint32_t ctrl = c < 6 ? 1 : 3, first = c < 6 ? 2 * c : 2 * (c - 6);
	int32_t hottest = -1000;

	for (uint32_t i = 0; i < 2; i++) {
		const uint32_t v = tsens_status(tsens_tm[ctrl], first + i);

		if ((v & (1u << 21)) && tsens_deci(v) > hottest) {
			hottest = tsens_deci(v);
		}
	}
	return hottest;
}

static void
shed_thread(void *arg, wait_result_t w __unused)
{
	const uint32_t mode = (uint32_t)(uintptr_t)arg;
	uint32_t hot = 780, cool = 700, ncpus = ml_get_cpu_count(), shed = 0, all;
	uint64_t ticks = 0;

	(void)PE_parse_boot_argn("icecpu_shed_hot", &hot, sizeof(hot));
	(void)PE_parse_boot_argn("icecpu_shed_cool", &cool, sizeof(cool));
	if (hot < 500 || hot > 1200 || cool < 400 || cool >= hot) {
		say("shed: refused (icecpu_shed_cool %u < icecpu_shed_hot %u, 500..1200): 700/780\n", cool, hot);
		hot = 780;
		cool = 700;
	}
	ncpus = ncpus > 8 ? 8 : ncpus;
	all = (1u << ncpus) - 1;
	if (ncpus < 2) {
		say("shed: one processor: nothing to shed\n");
		return;
	}
	if (mode == 1) {
		/* the sensors: tsens_thread maps them (2 s in); not the Pad (QEMU) or no mapping: nothing to read */
		for (int i = 0; i < 100 && __atomic_load_n(&tsens_ready, __ATOMIC_ACQUIRE) == 0; i++) {
			delay_for_interval(100, NSEC_PER_MSEC);
		}
		if (__atomic_load_n(&tsens_ready, __ATOMIC_ACQUIRE) == 0 || ncpus != 8) {
			say("shed: icecpu_shed=1: %s: no core is shed\n", ncpus != 8 ? "not the Pad's eight cores" : "no sensors read");
			return;
		}
	}
	say("shed: icecpu_shed=%u: a core out of the recommended set at %u.%u C, back below %u.%u C (cpu0 never)%s\n", mode,
	    hot / 10, hot % 10, cool / 10, cool % 10, mode == 2 ? "; QEMU test: cpu7 out at 60 s, back at 80 s" : "");
	for (;;) {
		uint32_t next = shed;
		int32_t t[8];

		delay_for_interval(100, NSEC_PER_MSEC);
		ticks++;
		for (uint32_t c = 0; c < ncpus; c++) {
			t[c] = -1000;
		}
		if (mode == 2) {
			const uint64_t s = ticks / 10;

			next = s >= 60 && s < 80 ? (1u << (ncpus - 1)) : 0;
		} else {
			for (uint32_t c = 1; c < ncpus; c++) {
				t[c] = shed_core_deci(c);
				if (t[c] == -1000) {
					continue;
				}
				if (t[c] >= (int32_t)hot) {
					next |= 1u << c;
				} else if (t[c] < (int32_t)cool) {
					next &= ~(1u << c);
				}
			}
		}
		if (next != shed) {
			char temps[8 * 8 + 1];
			int at = 0;

			temps[0] = 0;
			for (uint32_t c = 0; c < ncpus && mode == 1; c++) {
				at += snprintf(temps + at, sizeof(temps) - (size_t)at, " %d", t[c] / 10);
			}
			shed = next;
			hakios_shed_mask = shed;        /* S10G-K1 HM-02: the IRQ spread (osfmk/arm64/gic_v3_irq.c) reads it */
			sched_perfcontrol_update_recommended_cores((all & ~shed) | 1u);
			say("shed: mask %#x, recommended %#x (cores' C:%s)\n", shed, (all & ~shed) | 1u, mode == 1 ? temps : " test");
		}
	}
}

void
hakios_iceland_tsens_init(void)
{
	static bool started;
	uint32_t n = 0, trips = 0, gpu = 0, level = 0, shed = 0;
	thread_t thread;

	if (started) {
		return;
	}
	(void)PE_parse_boot_argn("icetsens", &n, sizeof(n));
	(void)PE_parse_boot_argn("icecpu_shed", &shed, sizeof(shed));
	(void)PE_parse_boot_argn("icetsens_rr", &tsens_rr, sizeof(tsens_rr));   /* K3 R10 (default 0 here; built in =1) */
	trips = hakios_iceland_thermal_arg("icecpu_trips", 1);
	gpu = hakios_iceland_thermal_arg("icegpu_thermal", 1);
	level = hakios_iceland_thermal_arg("thermal-level", 1);
	if (n == 0 && trips == 0 && gpu == 0 && level == 0 && shed == 0 && !therm_wanted() &&
	    hakios_iceland_thermal_arg("icecpu_tstat", 2) == 0 && hakios_iceland_thermal_arg("icecpu_ceil", 2) == 0) {
		return;                         /* nothing asked: no thread, no mapping, no read */
	}
	started = true;
	if (kernel_thread_start(tsens_thread, (void *)(uintptr_t)n, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	if ((shed == 1 || shed == 2) && kernel_thread_start(shed_thread, (void *)(uintptr_t)shed, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);      /* PUD-P1 */
	}
}

/*
 * A group's hottest sensor with a valid reading, tenths of a degree C. Safe from any thread: the mappings are made once,
 * before tsens_ready, and the pages are never given back.
 */
int32_t
hakios_iceland_tsens_group_deci(unsigned group)
{
	int32_t hottest = -1000;

	if (__atomic_load_n(&tsens_ready, __ATOMIC_ACQUIRE) == 0 || group >= ICETSENS_GROUPS) {
		return -1000;
	}
	const vm_offset_t tm = tsens_tm[ice_group[group].ctrl];

	for (uint32_t i = 0; i < ice_group[group].count; i++) {
		const uint32_t v = tsens_status(tm, ice_group[group].first + i);
		const int32_t deci = tsens_deci(v);

		if ((v & (1u << 21)) && deci > hottest) {
			hottest = deci;
		}
	}
	return hottest;
}

/* the hottest of everything but the cores (the cache, QMX, NSP, GPU, DDR, modem, camera and video zones) */
int32_t
hakios_iceland_tsens_soc_deci(void)
{
	int32_t hottest = -1000;

	for (unsigned g = ICETSENS_LLC0; g < ICETSENS_GROUPS; g++) {
		const int32_t t = hakios_iceland_tsens_group_deci(g);

		if (t > hottest) {
			hottest = t;
		}
	}
	return hottest;
}

/* the hottest sensor of the whole SoC and the group it is in (the governor's 20 ms instrument, icecpu_tstat=1) */
int32_t
hakios_iceland_tsens_hottest(unsigned *group)
{
	int32_t hottest = -1000;
	unsigned which = 0;

	for (unsigned g = 0; g < ICETSENS_GROUPS; g++) {
		const int32_t t = hakios_iceland_tsens_group_deci(g);

		if (t > hottest) {
			hottest = t;
			which = g;
		}
	}
	if (group != NULL) {
		*group = which;
	}
	return hottest;
}

/* a group's short name, the one tsens_zones' line uses; "?" for anything else */
const char *
hakios_iceland_tsens_group_name(unsigned group)
{
	return group < ICETSENS_GROUPS ? tsens_names[group] : "?";
}

/*
 * ---- PMT1 (01 Dec): icetherm_irq=1, the up/low threshold interrupts behind the CPU governor's long rest -------------------
 * IRQ-PLAN P9 (build/survey/surv3-2026-12-01): the governor (bsd/dev/hakios_iceland_cpu.c) wakes every 20 ms, every 50 ms on
 * a static screen (icecpu_rest), and reads the temperatures on each tick (icecpu_trips) whatever they are. With
 * icetherm_irq=1 (default 0: nothing of this block runs and no register is written) the TSENS up/low interrupts watch the
 * temperatures while the system is quiet: the governor rests longer on a static screen (icetherm_irq_rest, 200 ms) while
 * nothing is near a threshold, and a threshold crossed ends its rest at once.
 *
 * Piano's way: lenzhang/UniXNU-xiaomipad8pro ("piano") 5ba8df86 package/PianoThermal/PianoThermalIrq.cpp:76-155 and
 * TsensIrq.h (the handler that masks what is up and pulses its clear; the proof on each controller before the path is relied
 * on; the fallback that puts every register back and polls as before). Copyright (c) 2026, Leo Zhang;
 * SPDX-License-Identifier: BSD-2-Clause-Patent (package/PianoThermal/LICENSE); ported with attribution, written here in this
 * file's C on iceirq (osfmk/arm64/iceirq.c, IRQA I7). Two changes for
 * this governor: (1) the window is around each sensor's own reading (lower = reading - W, upper = reading + W, never above
 * U), armed only while the governor rests and masked when it ticks (a busy SoC moves 20 C a second: the 20 ms tick is the
 * watch then, not a stream of interrupts); piano keeps fixed 70 / 85 C windows; (2) the rest is the governor's long tick,
 * not piano's 5 s base poll (ours also picks the clocks).
 *
 * Facts (the owner's mainline DT, aoss b8ff7111 kaanapali.dtsi:5122-5205, GPL: facts only): seven controllers; "uplow" =
 * tsens0-3 GIC SPI 771-774 (INTID 803-806), tsens4-6 SPI 543-545 (INTID 575-577), level high; "critical" (SPI 484-487, 461,
 * 462, 474) never attached, the critical thresholds and masks never written. The registers (tsens-v2 as piano's Tsens.h
 * :23-35, :81-95 states them): TM_INT_EN 0x04 ([2:0] the v2 enables, 7 as Linux writes), UPPER_LOWER_INT_STATUS 0x08, _CLEAR
 * 0x0c (1 then 0), _MASK 0x10 (sensor n's lower at bit n, upper at bit 16 + n; 1 = masked), sensor n's threshold word 0x20 +
 * 4n (lower [11:0], upper [23:12], signed tenths), its status 0xa0 + 4n ([17] lower violated, [18] upper violated, [21]
 * valid). As found on this tablet (runs/w4-perf-1-read 16 Nov, icetsens=5): INT_EN 0, every mask 0xffffffff, every
 * threshold -204.8 / 204.7 C.
 *
 * WRITES (a new hardware-write kind: logged, minimal, read back, undone): of a controller with a valid sensor only TM_INT_EN
 * (found | 7, only when not already; read back), the MASK bits of its own sensors (the others as found), UPPER_LOWER_INT_CLEAR
 * (its own bits, 1 then 0) and its sensors' threshold words (the bits above 23 as found; read back at the proof). All put back
 * as found, the lines given back, by the fallback and at the run's end (hakios_iceland_tsens_irq_stop, from reset-after).
 *
 * The start (this file's thread, 2 s in): per controller, its sensors masked and cleared, its line attached through iceirq
 * (level, CPU0), then piano's proof on its hottest sensor: the upper threshold 5 C under the reading must interrupt within
 * 250 ms, then the lower one 5 C above it. Any failure (a read-back, a refused line, a storm, no interrupt): OFF for the
 * boot. Then live, every interrupt masked until the governor rests. The governor's thread then calls
 * hakios_iceland_tsens_irq_step(quiet) after each tick (the handler's events taken; the windows armed around the readings
 * while quiet and far from U, masked otherwise) and hakios_iceland_tsens_irq_wait() as its rest (iceirq_wait on "icetherm", a
 * child of the first line that every line's handler kicks). Guards: iceirq's storm guard per line; the waiter's miss guard (a
 * rest ended by its timeout with an armed sensor 2 C past its window and its interrupt unmasked, 3 in a row); more than 40
 * threshold events in 10 s. Each: OFF for the boot, said once.
 * Words: icetherm_irq=1; icetherm_irq_up=D (tenths, 500..950, default 700: no upper threshold above it, and the long rest
 * only while every valid sensor is under U - W, and after that was not so, under U - W - 2 C); icetherm_irq_win=D (tenths,
 * 20..150, default 50); icetherm_irq_rest=ms (100..2000, default 200).
 * Lines "icetsens: irq: ..." (the start, each proof, live, the first 16 threshold events then every 100th, one a minute, OFF)
 * and iceirq's own (each attach, the minute lines of icetsens0..6 and icetherm).
 */
#include <kern/kalloc.h>

/* osfmk/arm64/iceirq.h (ICEIRQ_API_VERSION 1), declared here: the header is not exported to bsd/ */
typedef struct iceirq iceirq_t;
typedef bool (*iceirq_handler_t)(void *ctx);
#define ICEIRQ_LEVEL            0x01u
extern iceirq_t *iceirq_attach(const char *name, uint32_t intid, uint32_t flags, iceirq_handler_t handler, void *ctx);
extern void iceirq_detach(iceirq_t *irq);
extern bool iceirq_wait(iceirq_t *irq, uint32_t timeout_ms, uint32_t leeway_ms);
extern void iceirq_kick(iceirq_t *irq);
extern bool iceirq_polling(iceirq_t *irq);
extern void iceirq_note_pending(iceirq_t *irq, bool pending_at_timeout);
extern bool iceirq_wanted(const char *word);
extern iceirq_t *iceirq_child(iceirq_t *parent, const char *name, void (*mask)(void *ctx, bool masked), void *ctx);
extern boolean_t ml_set_interrupts_enabled(boolean_t enable);

#define TM_UPLOW_STATUS         0x08u
#define TM_UPLOW_CLEAR          0x0cu
#define ST_LOWER                (1u << 17)
#define ST_UPPER                (1u << 18)
#define ST_VALID                (1u << 21)
#define THERM_SENSORS           12u             /* the most of one controller (tsens1, tsens5) */
#define THERM_TRIP_MIN          (-400)          /* tsens-v2's trip range, tenths of a degree */
#define THERM_TRIP_MAX          1200
#define THERM_PROOF_MS          250u            /* piano kCheckMs */
#define THERM_PROOF_DECI        50              /* piano kCheckOffsetDeci */
#define THERM_MISS_DECI         20              /* piano missMarginDeci */
#define THERM_STORM_EVENTS      40u             /* piano stormLimit ... */
#define THERM_STORM_S           10u             /* ... in stormWindowMs */
#define THERM_HYST_DECI         20
#define THERM_LOGGED            16u             /* piano logEvents */

static const uint16_t therm_spi[TSENS_CONTROLLERS] = { 771, 772, 773, 774, 543, 544, 545 };     /* kaanapali.dtsi "uplow" */

struct therm_ctl {
	iceirq_t *line;
	volatile uint32_t events;               /* the bits the handler masked, taken by the governor's step */
	uint32_t found_mask, found_inten;
	uint32_t found_word[THERM_SENSORS];
	int16_t lo[THERM_SENSORS], hi[THERM_SENSORS];   /* the window armed now, tenths */
	uint16_t usable, armed, written;        /* valid at the start; unmasked now; threshold words written */
	bool used, attached, inten_set;
	char name[12];
};

/* everything but the four words below lives in the heap (allocated at the start, never freed): not __DATA */
static struct therm_state {
	struct therm_ctl ctl[TSENS_CONTROLLERS];
	int32_t up, win;
	uint32_t rest_ms, storm_n;
	bool near, armed_any;
	uint64_t events, uppers, lowers, arms, rests, kicked, rest_ns, logged, storm_at, minute_at;
	uint64_t m_events, m_rests, m_kicked, m_rest_ns, m_arms;        /* at the last minute line */
} *therm;
static volatile uint32_t therm_phase;   /* 0 off, 1 starting, 2 live, 3 off for the boot */
static uint32_t therm_lock;             /* the mask lock: the handler (CPU0, interrupts off) and the threads (interrupts off) */
static iceirq_t *therm_waiter;          /* the governor's rest ("icetherm"): every line's handler kicks it */

static bool
therm_wanted(void)
{
	return iceirq_wanted("icetherm_irq");
}

/* one plain 32-bit ldr / str each (Gunyah's no-syndrome rule, as iceirq_spmi.c) */
static inline uint32_t
therm_rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
therm_wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* a controller's own up/low bits (n sensors), and sensor s's two */
static inline uint32_t
therm_ours(uint32_t n)
{
	const uint32_t low = (1u << n) - 1;

	return low | low << 16;
}

static inline uint32_t
therm_sbits(uint32_t sensors)
{
	return sensors | sensors << 16;
}

static void
therm_spin(void)
{
	uint32_t expected = 0;

	while (!__atomic_compare_exchange_n(&therm_lock, &expected, 1u, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
		expected = 0;
	}
}

static void
therm_unspin(void)
{
	__atomic_store_n(&therm_lock, 0u, __ATOMIC_RELEASE);
}

static boolean_t
therm_take(void)
{
	const boolean_t was = ml_set_interrupts_enabled(FALSE);

	therm_spin();
	return was;
}

static void
therm_give(boolean_t was)
{
	therm_unspin();
	(void)ml_set_interrupts_enabled(was);
}

static void
therm_pulse(vm_offset_t tm, uint32_t bits)
{
	therm_wr(tm + TM_UPLOW_CLEAR, bits);
	therm_wr(tm + TM_UPLOW_CLEAR, 0);
}

static int32_t
therm_clamp(int32_t d)
{
	return d < THERM_TRIP_MIN ? THERM_TRIP_MIN : d > THERM_TRIP_MAX ? THERM_TRIP_MAX : d;
}

/* a threshold word with the window [lo, hi] (clamped), the bits above the two fields as found */
static uint32_t
therm_word(uint32_t found, int32_t lo, int32_t hi)
{
	return (found & ~0xffffffu) | ((uint32_t)therm_clamp(lo) & 0xfffu) | ((uint32_t)therm_clamp(hi) & 0xfffu) << 12;
}

/* sensor s of controller c in tenths of a degree; -1000 without its valid bit */
static int32_t
therm_deci(unsigned c, unsigned s)
{
	const uint32_t v = tsens_status(tsens_tm[c], s);       /* K3 R10: icetsens_rr's re-read */

	return (v & ST_VALID) ? tsens_deci(v) : -1000;
}

/*
 * A controller's uplow line (primary interrupt context, CPU0; TsensIrq.h service()): every interrupt of ours that is up and
 * unmasked (its threshold violated in the sensor's status, or latched) is masked and its clear pulsed, which drops the level
 * line; a latched status of an interrupt already masked is cleared too. Nothing of ours up: false (iceirq counts it empty).
 */
static bool
therm_isr(void *ctx)
{
	struct therm_ctl *k = ctx;
	const unsigned c = (unsigned)(k - therm->ctl);
	const vm_offset_t tm = tsens_tm[c];
	const uint32_t n = ice_tsens[c].count, ours = therm_ours(n);
	uint32_t mask, latched, violated, pending, clear;

	therm_spin();
	mask = therm_rd(tm + TM_UPPER_LOWER_MASK);
	latched = therm_rd(tm + TM_UPLOW_STATUS) & ours;
	violated = latched;
	for (uint32_t s = 0; s < n; s++) {
		const uint32_t st = therm_rd(tm + TM_STATUS + 4 * s);

		violated |= ((st & ST_LOWER) ? 1u << s : 0u) | ((st & ST_UPPER) ? 1u << (16 + s) : 0u);
	}
	pending = violated & ~mask & ours;
	clear = pending | (latched & mask);
	if (pending != 0) {
		therm_wr(tm + TM_UPPER_LOWER_MASK, mask | pending);
	}
	if (clear != 0) {
		therm_pulse(tm, clear);
	}
	therm_unspin();
	if (pending != 0) {
		__atomic_fetch_or(&k->events, pending, __ATOMIC_RELEASE);
		iceirq_kick(therm_waiter);      /* (NULL during the proofs: the line's own waiter is kicked by iceirq) */
	}
	return pending != 0;
}

/*
 * OFF for the boot (a refusal, a guard, the run's end): every up/low interrupt masked and cleared, the threshold words and
 * TM_INT_EN as found, the lines given back, then the masks as found. Thread context; the first caller does it, once.
 */
static void
therm_off(const char *why)
{
	struct therm_state *t = therm;
	uint32_t was_phase, lines = 0;
	boolean_t was;

	if (t == NULL) {
		return;
	}
	was_phase = __atomic_exchange_n(&therm_phase, 3u, __ATOMIC_ACQ_REL);
	if (was_phase == 0 || was_phase == 3) {
		__atomic_store_n(&therm_phase, was_phase, __ATOMIC_RELEASE);
		return;
	}
	was = therm_take();
	for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
		struct therm_ctl *k = &t->ctl[c];
		const vm_offset_t tm = tsens_tm[c];
		const uint32_t ours = therm_ours(ice_tsens[c].count);

		if (!k->used) {
			continue;
		}
		therm_wr(tm + TM_UPPER_LOWER_MASK, therm_rd(tm + TM_UPPER_LOWER_MASK) | ours);
		therm_pulse(tm, ours);
		for (uint32_t s = 0; s < ice_tsens[c].count; s++) {
			if (k->written & (1u << s)) {
				therm_wr(tm + TM_UPPER_LOWER + 4 * s, k->found_word[s]);
			}
		}
		if (k->inten_set) {
			therm_wr(tm + TM_INT_EN, k->found_inten);
		}
		k->armed = 0;
	}
	t->armed_any = false;
	therm_give(was);
	for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
		struct therm_ctl *k = &t->ctl[c];

		if (k->attached) {
			iceirq_detach(k->line);
			k->attached = false;
			lines++;
		}
		if (k->used) {
			const vm_offset_t tm = tsens_tm[c];
			const uint32_t ours = therm_ours(ice_tsens[c].count);

			was = therm_take();
			therm_wr(tm + TM_UPPER_LOWER_MASK, (therm_rd(tm + TM_UPPER_LOWER_MASK) & ~ours) | (k->found_mask & ours));
			therm_give(was);
		}
	}
	say("irq: OFF (%s)%s: %llu threshold events (%llu upper, %llu lower), %llu rests; every up/low interrupt masked, "
	    "thresholds, INT_EN and masks back as found, %u lines given back: the governor ticks as before\n", why,
	    was_phase == 1 ? " at the start" : "", t->events, t->uppers, t->lowers, t->rests, lines);
}

/* the proof on controller c's sensor s at d (TsensIrq.h start()): the upper threshold under the reading, then the lower one
 * above it; each must interrupt within 250 ms. false: why says it. */
static bool
therm_proof(unsigned c, unsigned s, int32_t d, uint32_t ms[2], char *why, size_t size)
{
	struct therm_ctl *k = &therm->ctl[c];
	const vm_offset_t tm = tsens_tm[c];
	char a[16], b[16];
	boolean_t was;

	for (unsigned step = 0; step < 2; step++) {
		const bool upper = step == 0;
		const int32_t thr = therm_clamp(upper ? d - THERM_PROOF_DECI : d + THERM_PROOF_DECI);
		const uint32_t word = therm_word(k->found_word[s], upper ? THERM_TRIP_MIN : thr, upper ? thr : THERM_TRIP_MAX);
		const uint32_t bit = upper ? 1u << (16 + s) : 1u << s;
		uint64_t t0, ns = 0;
		uint32_t rb;
		bool came = false;

		therm_wr(tm + TM_UPPER_LOWER + 4 * s, word);
		k->written |= (uint16_t)(1u << s);
		rb = therm_rd(tm + TM_UPPER_LOWER + 4 * s);
		if ((rb & 0xffffffu) != (word & 0xffffffu)) {
			snprintf(why, size, "tsens%u s%u: its threshold word reads %#x after %#x", c, s, rb, word);
			return false;
		}
		(void)__atomic_exchange_n(&k->events, 0u, __ATOMIC_ACQ_REL);
		t0 = mach_absolute_time();
		was = therm_take();
		therm_wr(tm + TM_UPPER_LOWER_MASK, therm_rd(tm + TM_UPPER_LOWER_MASK) & ~bit);
		therm_give(was);
		for (;;) {
			absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
			if ((__atomic_load_n(&k->events, __ATOMIC_ACQUIRE) & bit) != 0) {
				came = true;
				break;
			}
			if (ns >= THERM_PROOF_MS * NSEC_PER_MSEC || iceirq_polling(k->line)) {
				break;
			}
			(void)iceirq_wait(k->line, THERM_PROOF_MS - (uint32_t)(ns / NSEC_PER_MSEC), 0);
		}
		ms[step] = (uint32_t)(ns / NSEC_PER_MSEC);
		(void)__atomic_exchange_n(&k->events, 0u, __ATOMIC_ACQ_REL);
		if (!came) {
			snprintf(why, size, "proof: tsens%u s%u at %s C: the %s threshold %s C and no interrupt in %u ms (status %#x, int "
			    "status %#x, mask %#x%s)", c, s, deci_str(a, sizeof(a), d), upper ? "upper" : "lower",
			    deci_str(b, sizeof(b), thr), THERM_PROOF_MS, therm_rd(tm + TM_STATUS + 4 * s), therm_rd(tm + TM_UPLOW_STATUS),
			    therm_rd(tm + TM_UPPER_LOWER_MASK), iceirq_polling(k->line) ? "; the line stormed" : "");
			return false;
		}
	}
	return true;
}

/* tsens_thread, once the pages are mapped: the words, each controller's line and proof, then live (or OFF for the boot) */
static void
therm_start(void)
{
	struct therm_state *t;
	char a[16], b[16], c2[16], why[200];
	unsigned controllers = 0, sensors = 0;
	uint32_t v;

	t = kalloc_data(sizeof(*t), Z_WAITOK | Z_ZERO);
	if (t == NULL) {
		say("irq: icetherm_irq=1: no memory: off\n");
		return;
	}
	t->up = 700;
	t->win = 50;
	t->rest_ms = 200;
	if (PE_parse_boot_argn("icetherm_irq_up", &v, sizeof(v))) {
		t->up = v < 500 ? 500 : v > 950 ? 950 : (int32_t)v;
	}
	if (PE_parse_boot_argn("icetherm_irq_win", &v, sizeof(v))) {
		t->win = v < 20 ? 20 : v > 150 ? 150 : (int32_t)v;
	}
	if (PE_parse_boot_argn("icetherm_irq_rest", &v, sizeof(v))) {
		t->rest_ms = v < 100 ? 100 : v > 2000 ? 2000 : v;
	}
	therm = t;
	__atomic_store_n(&therm_phase, 1u, __ATOMIC_RELEASE);
	say("irq: icetherm_irq=1: the up/low threshold interrupts of tsens0-6 (SPI 771-774, 543-545 = INTID 803-806, 575-577, "
	    "level); windows of +-%s C around each reading, never above %s C; the governor rests %u ms on a quiet screen while "
	    "every sensor is under %s C; a proof on each controller first (piano PianoThermalIrq)\n",
	    deci_str(a, sizeof(a), t->win), deci_str(b, sizeof(b), t->up), t->rest_ms, deci_str(c2, sizeof(c2), t->up - t->win));
	for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
		struct therm_ctl *k = &t->ctl[c];
		const vm_offset_t tm = tsens_tm[c];
		const uint32_t n = ice_tsens[c].count, ours = therm_ours(n);
		int32_t d = -1000;
		unsigned s = 0;
		uint32_t ms[2] = { 0, 0 }, rb;
		boolean_t was;

		snprintf(k->name, sizeof(k->name), "icetsens%u", c);
		for (uint32_t i = 0; i < n; i++) {
			const int32_t r = therm_deci(c, i);

			if (r > -1000) {
				k->usable |= (uint16_t)(1u << i);
				if (r > d) {
					d = r;
					s = i;
				}
			}
		}
		if (k->usable == 0) {
			say("irq: tsens%u: no valid sensor: not armed (its sensors stay polled)\n", c);
			continue;
		}
		k->found_mask = therm_rd(tm + TM_UPPER_LOWER_MASK);
		k->found_inten = therm_rd(tm + TM_INT_EN);
		for (uint32_t i = 0; i < n; i++) {
			k->found_word[i] = therm_rd(tm + TM_UPPER_LOWER + 4 * i);
		}
		k->used = true;
		/* quiet first: its own interrupts masked and cleared before the line is taken */
		was = therm_take();
		therm_wr(tm + TM_UPPER_LOWER_MASK, k->found_mask | ours);
		therm_pulse(tm, ours);
		rb = therm_rd(tm + TM_UPPER_LOWER_MASK);
		therm_give(was);
		if ((rb & ours) != ours) {
			snprintf(why, sizeof(why), "tsens%u: its up/low mask reads %#x after %#x", c, rb, k->found_mask | ours);
			therm_off(why);
			return;
		}
		k->line = iceirq_attach(k->name, 32u + therm_spi[c], ICEIRQ_LEVEL, therm_isr, k);
		if (k->line == NULL) {
			snprintf(why, sizeof(why), "tsens%u: INTID %u (SPI %u) not attached", c, 32u + therm_spi[c], therm_spi[c]);
			therm_off(why);
			return;
		}
		k->attached = true;
		if (iceirq_polling(k->line)) {
			snprintf(why, sizeof(why), "tsens%u: INTID %u stormed at its attach with every interrupt masked", c,
			    32u + therm_spi[c]);
			therm_off(why);
			return;
		}
		if ((k->found_inten & 7u) != 7u) {
			therm_wr(tm + TM_INT_EN, k->found_inten | 7u);
			k->inten_set = true;
			rb = therm_rd(tm + TM_INT_EN);
			if ((rb & 7u) != 7u) {
				snprintf(why, sizeof(why), "tsens%u: TM_INT_EN reads %#x after %#x", c, rb, k->found_inten | 7u);
				therm_off(why);
				return;
			}
		}
		if (!therm_proof(c, s, d, ms, why, sizeof(why))) {
			therm_off(why);
			return;
		}
		/* back to quiet: masked, cleared, the proof sensor's word as found until the governor arms it */
		was = therm_take();
		therm_wr(tm + TM_UPPER_LOWER_MASK, therm_rd(tm + TM_UPPER_LOWER_MASK) | ours);
		therm_pulse(tm, ours);
		therm_wr(tm + TM_UPPER_LOWER + 4 * s, k->found_word[s]);
		therm_give(was);
		say("irq: tsens%u: proof on s%u at %s C: upper %s C -> interrupt in %u ms, lower %s C -> interrupt in %u ms (INTID %u; "
		    "found: mask %#x, int_en %#x%s)\n", c, s, deci_str(a, sizeof(a), d),
		    deci_str(b, sizeof(b), therm_clamp(d - THERM_PROOF_DECI)), ms[0],
		    deci_str(c2, sizeof(c2), therm_clamp(d + THERM_PROOF_DECI)), ms[1], 32u + therm_spi[c], k->found_mask,
		    k->found_inten, k->inten_set ? ", int_en set to 7" : "");
		controllers++;
		sensors += (unsigned)__builtin_popcount(k->usable);
	}
	for (unsigned c = 0; c < TSENS_CONTROLLERS && therm_waiter == NULL; c++) {
		if (t->ctl[c].attached) {
			therm_waiter = iceirq_child(t->ctl[c].line, "icetherm", NULL, NULL);
			if (therm_waiter == NULL) {
				break;
			}
		}
	}
	if (controllers == 0 || therm_waiter == NULL) {
		therm_off(controllers == 0 ? "no controller has a valid sensor" : "no waiter for the governor");
		return;
	}
	t->minute_at = mach_absolute_time();
	__atomic_store_n(&therm_phase, 2u, __ATOMIC_RELEASE);
	say("irq: live: %u sensors on %u controllers; every up/low interrupt masked until the governor rests (%u ms, ended by a "
	    "threshold crossed)\n", sensors, controllers, t->rest_ms);
}

/* the governor: whether icetherm_irq=1 is on the line (its quiet rule is then computed with or without icecpu_rest) */
bool
hakios_iceland_tsens_irq_wanted(void)
{
	return therm_wanted();
}

/* one threshold event (the governor's step): counted, said (the first 16, then every 100th) */
static void
therm_event(struct therm_ctl *k, unsigned c, unsigned s, bool upper, int32_t d)
{
	struct therm_state *t = therm;
	char a[16], b[16], c2[16];

	t->events++;
	if (upper) {
		t->uppers++;
	} else {
		t->lowers++;
	}
	if (t->logged < THERM_LOGGED || t->events % 100 == 0) {
		t->logged++;
		say("irq: event %llu: tsens%u s%u %s threshold crossed at %s C (window %s..%s C): the governor kicked\n", t->events, c,
		    s, upper ? "upper" : "lower", deci_str(a, sizeof(a), d), deci_str(b, sizeof(b), k->lo[s]),
		    deci_str(c2, sizeof(c2), k->hi[s]));
	}
}

/*
 * The governor's thread, after each tick: the guards, the handler's events, the readings, then the windows armed around the
 * readings while quiet and nothing is near U (masked otherwise). true: the next tick may be the long rest.
 */
bool
hakios_iceland_tsens_irq_step(bool quiet)
{
	struct therm_state *t = therm;
	char why[160], a[16];
	int32_t hottest = -1000;
	uint64_t now, ns;
	boolean_t was;
	bool want;

	if (__atomic_load_n(&therm_phase, __ATOMIC_ACQUIRE) != 2) {
		return false;
	}
	now = mach_absolute_time();
	for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
		if (t->ctl[c].attached && iceirq_polling(t->ctl[c].line)) {
			snprintf(why, sizeof(why), "storm on INTID %u (tsens%u): iceirq masked the line", 32u + therm_spi[c], c);
			therm_off(why);
			return false;
		}
	}
	if (iceirq_polling(therm_waiter)) {
		therm_off("missed: 3 rests in a row ended by their timeout with a sensor 2 C past its window, its interrupt unmasked");
		return false;
	}
	for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
		struct therm_ctl *k = &t->ctl[c];
		const uint32_t ev = __atomic_exchange_n(&k->events, 0u, __ATOMIC_ACQ_REL);

		if (ev == 0) {
			continue;
		}
		for (uint32_t s = 0; s < ice_tsens[c].count; s++) {
			if ((ev & therm_sbits(1u << s)) == 0) {
				continue;
			}
			k->armed &= (uint16_t)~(1u << s);       /* the handler masked it: re-armed around its new reading below */
			if (ev & (1u << (16 + s))) {
				therm_event(k, c, s, true, therm_deci(c, s));
			}
			if (ev & (1u << s)) {
				therm_event(k, c, s, false, therm_deci(c, s));
			}
		}
		absolutetime_to_nanoseconds(now - t->storm_at, &ns);
		if (t->storm_at == 0 || ns >= (uint64_t)THERM_STORM_S * NSEC_PER_SEC) {
			t->storm_at = now;
			t->storm_n = 0;
		}
		t->storm_n += (uint32_t)__builtin_popcount(ev);
		if (t->storm_n > THERM_STORM_EVENTS) {
			snprintf(why, sizeof(why), "stormy: more than %u threshold events in %u s", THERM_STORM_EVENTS, THERM_STORM_S);
			therm_off(why);
			return false;
		}
	}
	absolutetime_to_nanoseconds(now - t->minute_at, &ns);
	if (quiet || ns >= 60 * NSEC_PER_SEC) {
		/* (the 55 readings only when they decide something: a quiet tick, or the minute line) */
		for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
			for (uint32_t s = 0; s < ice_tsens[c].count; s++) {
				const int32_t d = t->ctl[c].used ? therm_deci(c, s) : -1000;

				hottest = d > hottest ? d : hottest;
			}
		}
	}
	if (quiet) {
		t->near = hottest > t->up - t->win - (t->near ? THERM_HYST_DECI : 0);
	}
	want = quiet && !t->near;
	uint32_t arms[TSENS_CONTROLLERS] = { 0 };
	if (want) {
		/* the windows from the readings first (reads only; this thread alone sets armed / lo / hi), the writes under the lock */
		for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
			struct therm_ctl *k = &t->ctl[c];

			for (uint32_t s = 0; k->attached && s < ice_tsens[c].count; s++) {
				const int32_t d = (k->usable & ~k->armed & (1u << s)) ? therm_deci(c, s) : -1000;
				int32_t hi;

				if (d <= -1000) {
					continue;
				}
				hi = d + t->win < t->up ? d + t->win : t->up;
				k->lo[s] = (int16_t)therm_clamp(d - t->win);
				k->hi[s] = (int16_t)therm_clamp(hi);
				arms[c] |= 1u << s;
			}
		}
	}
	was = therm_take();
	if (__atomic_load_n(&therm_phase, __ATOMIC_ACQUIRE) == 2) {
		if (want) {
			bool armed_now = false;

			for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
				struct therm_ctl *k = &t->ctl[c];
				const vm_offset_t tm = tsens_tm[c];
				const uint32_t arm = arms[c];
				uint32_t m;

				if (arm == 0) {
					continue;
				}
				/* both bits of each masked, its new window, stale statuses cleared, then both unmasked */
				m = therm_rd(tm + TM_UPPER_LOWER_MASK) | therm_sbits(arm);
				therm_wr(tm + TM_UPPER_LOWER_MASK, m);
				for (uint32_t s = 0; s < ice_tsens[c].count; s++) {
					if (arm & (1u << s)) {
						therm_wr(tm + TM_UPPER_LOWER + 4 * s, therm_word(k->found_word[s], k->lo[s], k->hi[s]));
					}
				}
				k->written |= (uint16_t)arm;
				therm_pulse(tm, therm_sbits(arm));
				therm_wr(tm + TM_UPPER_LOWER_MASK, m & ~therm_sbits(arm));
				k->armed |= (uint16_t)arm;
				armed_now = true;
			}
			if (armed_now && !t->armed_any) {
				t->arms++;
			}
			t->armed_any = t->armed_any || armed_now;
		} else if (t->armed_any) {
			for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
				struct therm_ctl *k = &t->ctl[c];
				const vm_offset_t tm = tsens_tm[c];
				const uint32_t ours = therm_ours(ice_tsens[c].count);

				if (!k->attached) {
					continue;
				}
				therm_wr(tm + TM_UPPER_LOWER_MASK, therm_rd(tm + TM_UPPER_LOWER_MASK) | ours);
				therm_pulse(tm, ours);
				k->armed = 0;
			}
			t->armed_any = false;
		}
	}
	therm_give(was);
	if (ns >= 60 * NSEC_PER_SEC) {
		const uint64_t rests = t->rests - t->m_rests;

		t->minute_at = now;
		icequiet_stat(say, "irq: 60 s: threshold events %llu (upper %llu, lower %llu in all), armed %llu times, rests %llu of %u ms (%llu ms "
		    "each), kicked %llu; now %s, hottest %s C\n", t->events - t->m_events, t->uppers, t->lowers, t->arms - t->m_arms,
		    rests, t->rest_ms, rests ? (t->rest_ns - t->m_rest_ns) / rests / NSEC_PER_MSEC : 0, t->kicked - t->m_kicked,
		    t->armed_any ? "armed" : t->near ? "masked (near a threshold)" : "masked (not quiet)",
		    deci_str(a, sizeof(a), hottest));
		t->m_events = t->events;
		t->m_arms = t->arms;
		t->m_rests = t->rests;
		t->m_rest_ns = t->rest_ns;
		t->m_kicked = t->kicked;
	}
	return want && t->armed_any;
}

/* an armed sensor 2 C past its window with its interrupt unmasked (read only): the miss guard's "pending" */
static bool
therm_past(void)
{
	struct therm_state *t = therm;

	for (unsigned c = 0; c < TSENS_CONTROLLERS; c++) {
		const struct therm_ctl *k = &t->ctl[c];
		uint32_t mask;

		if (!k->attached || k->armed == 0) {
			continue;
		}
		mask = therm_rd(tsens_tm[c] + TM_UPPER_LOWER_MASK);
		for (uint32_t s = 0; s < ice_tsens[c].count; s++) {
			const int32_t d = (k->armed & (1u << s)) ? therm_deci(c, s) : -1000;

			if (d <= -1000) {
				continue;
			}
			if ((d >= k->hi[s] + THERM_MISS_DECI && !(mask & (1u << (16 + s)))) ||
			    (d <= k->lo[s] - THERM_MISS_DECI && !(mask & (1u << s)))) {
				return true;
			}
		}
	}
	return false;
}

/* the governor's long rest: until a threshold is crossed (or a kick), at most icetherm_irq_rest ms. true: kicked */
bool
hakios_iceland_tsens_irq_wait(void)
{
	struct therm_state *t = therm;
	uint64_t t0, ns;
	bool kicked;

	if (__atomic_load_n(&therm_phase, __ATOMIC_ACQUIRE) != 2 || therm_waiter == NULL) {
		delay_for_interval(20, NSEC_PER_MSEC);
		return false;
	}
	t0 = mach_absolute_time();
	kicked = iceirq_wait(therm_waiter, t->rest_ms, t->rest_ms / 8);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	t->rests++;
	t->rest_ns += ns;
	t->kicked += kicked;
	if (!kicked) {
		iceirq_note_pending(therm_waiter, therm_past());
	}
	return kicked;
}

/* any thread: end the governor's long rest now (a key press: bsd/dev/hakios_iceland_buttons.c); nothing when not live */
void
hakios_iceland_tsens_irq_kick(void)
{
	if (__atomic_load_n(&therm_phase, __ATOMIC_ACQUIRE) == 2) {
		iceirq_kick(therm_waiter);
	}
}

/* the run's end (osfmk/arm64/psci_halt.c reset-after, thread context): every register back as found, the lines given back */
void
hakios_iceland_tsens_irq_stop(void)
{
	therm_off("the run's end");
}
