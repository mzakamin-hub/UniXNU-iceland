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
 *   the board's CPU, cache and QMX zones: passive at 95 C (a backstop), the CPU and cache zones also 105 C, 112 C
 *     (cooling state 14) and 114 C (the lowest clock) -- what icecpu_trips=1 follows, under this kernel's own 90 C.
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
	say("mapped: 7 controllers, 55 sensors; read only, no register is written (icetsens=%u icecpu_trips=%u icegpu_thermal=%u "
	    "thermal-level=%u)\n", n, trips, gpu, level);
	if (n == 0) {
		return;                         /* (the other three only read the groups) */
	}
	for (uint32_t c = 0; c < TSENS_CONTROLLERS; c++) {
		tsens_show(c);
		tsens_thresholds(c);
	}
	every = n == 1 ? 10 : n < 2 ? 2 : n > 60 ? 60 : n;
	say("every %u s: the hottest sensor of each group (tenths of a degree C, \"-\" = no valid reading)\n", every);
	for (;;) {
		delay_for_interval(every * 1000, NSEC_PER_MSEC);
		tsens_zones();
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

static int32_t
shed_core_deci(uint32_t c)
{
	const uint32_t ctrl = c < 6 ? 1 : 3, first = c < 6 ? 2 * c : 2 * (c - 6);
	int32_t hottest = -1000;

	for (uint32_t i = 0; i < 2; i++) {
		const uint32_t v = tsens_rd(tsens_tm[ctrl] + TM_STATUS + 4 * (first + i));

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
	trips = hakios_iceland_thermal_arg("icecpu_trips", 1);
	gpu = hakios_iceland_thermal_arg("icegpu_thermal", 1);
	level = hakios_iceland_thermal_arg("thermal-level", 1);
	if (n == 0 && trips == 0 && gpu == 0 && level == 0 && shed == 0 &&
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
		const uint32_t v = tsens_rd(tm + TM_STATUS + 4 * (ice_group[group].first + i));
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
