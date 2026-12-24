/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") CPU clocks, over SCMI (Arm's System Control and Management
 * Interface, performance protocol 0x13), as Linux sets them on this tablet (scmi cpufreq). Every value is the Pad's own,
 * from its mainline device tree (kaanapali.dtsi):
 *   scmi { mboxes = <&pdp0_mbox 0>, <&pdp0_mbox 1>; shmem = <&pdp_tx>, <&pdp_rx>; scmi_perf: protocol@13 }
 *   pdp0_mbox: mailbox@17610000 (qcom,kaanapali-cpucp-mbox), reg = <0x17610000 0x8000>, <0x19980000 0x8000>: Linux's
 *     qcom-cpucp-mbox.c maps reg[0] as rx_base and reg[1] as tx_base, so the TX registers are at 0x19980000 and channel
 *     0's doorbell is tx + 0x100 + 0x4 (APSS_CPUCP_TX_MBOX_CMD(0) + APSS_CPUCP_MBOX_CMD_OFF, one 32-bit write) - the
 *     register the songyuan port (SM8850) rings too. The RX block (0x17610000) is never touched here.
 *   pdp_tx: sram@81f08000 + 0x100, 0x80 bytes (arm,scmi-shmem): the request area of the "tx" channel
 *   cpu0-5 = power domain <&scmi_perf 0>, cpu6-7 (the prime pair, MPIDR 0x10000/0x10100) = <&scmi_perf 1>
 * The method (polled shared-memory transport, a kernel thread, measuring the clock with a chain of dependent adds)
 * follows the HakiOS dada port's hakios_dada_cpu.c; none of its addresses or tables are used.
 *
 *   icecpu=1  a look: the protocol, its domains, their levels and limits, the level now, and each running CPU's clock
 *   icecpu=2  ... and every domain set to its sustained level (the highest that is not a boost level), measured again
 *   icecpu=3  ... and the prime domain stepped through levels 4, 9, 14, 20, 26 (LEVEL_GET and the clock after each)
 *   icecpu=4  ... (after icecpu=2's SCMI sets) cluster 0 to level 20 and the prime pair to 26 through the LEVEL_SET fast
 *             channels the firmware describes (pdp0 / pdp1 TX channel 3 + doorbell), used only if they are the known ones
 *   icecpu=5  the governor: each domain follows its busiest CPU through the fast channels, capped at the sustained
 *             level and by the CPU temperatures (tsens1 0-11 = cpu0-5, tsens3 0-3 = cpu6-7: the Pad's thermal zones)
 *   icecpuload=1  (test) 5 s of spinning on the first prime CPU, then 5 s on cpu0, so the governor's log shows it
 *   icecpu_trips=1  (with the governor) the default 100 ms check unchanged, and four 20 ms checks between each one: one
 *             more level down while the temperature is still rising above 90 C, two levels from 105 C, the cap at most 14
 *             levels under the sustained level from 112 C, the lowest level from 114 C; on the cores and on the cluster's
 *             cache and QMX sensors (bsd/dev/hakios_iceland_tsens.c reads them)
 *   icecpu_rise=N  (with the governor; default 2, 0 = off, at most 8) above 80 C a domain goes up at most N levels a
 *             20 ms tick, whatever the load, the ui floor or icecpu_boost asked for: it only ever lowers a vote
 *   ice_shutdown=1  (with the governor) power off (PSCI SYSTEM_OFF) at 120 C die on five ticks in a row (100 ms) or at
 *             70 C battery on two readings in a row; ice_shutdown_test=D (tenths, 400..1200) moves the die trip down
 *   icethermal=N  (1 or 2) the bundle: 1 = icecpu_trips, icegpu_thermal, icegpu_caps, ice_floor_yield, thermal-level;
 *             2 = those and icecpu_tstat, icecpu_ceil, icecpu_gears. A boot-arg of its own still wins (name=0: off)
 *   icecpu_tstat=1  (icethermal=2) the die's 20 ms peaks: every 2 s the window's peak and the ms at or above 90 / 95 C,
 *             the run's peak and totals, and a line per tick at or above 90 C with the four ticks before it (at most 300)
 *   icecpu_ceil=1  (icethermal=2) a ceiling between 75.0 C and 90 C, on the temperature
 *             100 ms ahead (the rise of the last 5 ticks): down at once, up one level every 100 ms, never under 1996.8 MHz;
 *             icecpu_ceil=2 looks 50 ms ahead (P123-55: calmer, the ceiling's other limits are the same)
 *   icecpu_gears=1  (icethermal=2) stock's 20 shell gears (27-63 C) from the battery + 2.0 C;
 *             caps from gear 3; icecpu_shell_test=D (tenths, 200..700) stands for the shell reading in a test, never in place of a
 *             hotter one; icecpu_gearoff=N (0..4, 0 = off) the caps come N gears later (P123-51: 4 = the maker's high-performance mode)
 *   icecpu_shell=1  (with icecpu_gears; not in the bundle; needs iceskin=2) the gears' shell from stock's front model on
 *             the PMIC thermistors (0.38 skin - 0.08 wlan + 0.72 board - 1.4 C), the battery fallback without them
 *   icecpu_bootcap=S  (not in the bundle) until S s of uptime a domain at or above 88.0 C
 *             loses a level of its own ceiling every 20 ms tick, down to 1996.8 MHz, and it never comes back before S
 *   icecpu_startcap=AABB  (0 = off) while icecpu_boost runs, domain 0 at most at level AA and domain 1 at most at level BB
 *   icecpu_fixtest=1  (test only) kern.icecpu_floor1 and the other kern.icecpu_* values can be written while the system runs
 * Without the boot-arg the governor (5) runs on the Pad (the loader's device tree says /arm-io device_type "iceland");
 * icecpu=0 switches it off.
 */
#include <kern/clock.h>
#include <kern/processor.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <IOKit/IOPlatformExpert.h>   /* w4-perf: ice_shutdown=1's PE_halt_restart(kPEHaltCPU) */
#include <sys/systm.h>
#include <sys/sysctl.h>               /* S17 E16-03: hw.iceland.tsens_* */
#include <sys/proc.h>
#include <sys/proc_internal.h>
#include <sys/proc_private.h>
#include <kern/recount.h>
#include <kern/policy_internal.h>     /* 26ap1: proc_set_task_ruse_cpu */
#include "hakios_iceland_tsens.h"     /* w4-perf: icecpu_trips=1's cache / QMX sensors, the thermal level's SoC groups */

#define say(...) printf("icecpu: " __VA_ARGS__)
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

/*
 * 20r, boot-arg icecpu_top=N (seconds, 2..60): every N s the six processes that used the most CPU time in that span
 * (recount_task_times: user + system of every thread, the kernel_task included), with their share of one CPU and the
 * domains' levels then -- 20q: cluster 0 at its thermal cap (3.2-3.4 GHz, 86-94 C) and 40-99% busy even between frames,
 * the GPU 0-2% busy: what keeps the CPUs busy. Lines "icecpu: top ...".
 */
#define TOP_MAX 640u
static struct top_seen {
	int pid;
	uint64_t total;
	uint8_t over;                   /* 26ap1: windows in a row above tame_pct */
	uint8_t held;                   /* 26ap1: held to tame_hold % */
} top_prev[TOP_MAX] __attribute__((section("__BOOTDATA,__icekeep"))), top_now[TOP_MAX] __attribute__((section("__BOOTDATA,__icekeep")));   /* SIZE1 R6 */

/*
 * 26ap1, boot-arg icecpu_tame=1 (needs icecpu_top=N): a process above 35 % of one CPU for
 * 4 top windows in a row (~20 s with icecpu_top=5) is held to 10 %
 * of one CPU per second for the rest of the run: proc_set_task_ruse_cpu(THROTTLE), the kernel's own CPU-limit
 * ledger, as a launchd job's CPU monitor. Never: the exempt names below (the window server, SpringBoard and its icon /
 * poster helpers, launchd and the daemons the system cannot wait on). Lines
 * "icecpu: tame: ...". After aTechGeekDev/ios-apollo c0b4400 xnu/patches/0160-apollo-cpu-budget-touch-boost.patch
 * (sweet_cpu_tame: 35 % x 4 windows -> 10 %, their exempt list; MIT; written here).
 */
static uint32_t tame_on, tame_pct = 35, tame_windows = 4, tame_hold = 10, tame_held;
static uint64_t top_span_abs;
static const char *const tame_exempt[] = {
	"kernel_task", "launchd", "launchd.ios", "backboardd", "SpringBoard", "SBRendererService", "iconservicesagent",
	"PosterBoard", "mediaserverd", "audiomxd", "bluetoothd", "BlueTool", "wifid", "configd", "logd", "watchdogd",
	"runningboardd", "UserEventAgent", "securityd", "keybagd", "init",
};

static bool
tame_is_exempt(const char *name)
{
	for (size_t i = 0; i < sizeof(tame_exempt) / sizeof(tame_exempt[0]); i++) {
		if (strcmp(name, tame_exempt[i]) == 0) {
			return true;
		}
	}
	return false;
}
static uint32_t top_prev_n, top_now_n;
static struct top_best {
	int pid;
	uint64_t delta;
	char name[20];
} top_best[6];

static int
top_visit(proc_t p, __unused void *arg)
{
	task_t task = proc_task(p);
	struct recount_times_mach t;
	uint64_t total, before = 0;
	int pid = proc_pid(p);

	if (task == TASK_NULL || top_now_n >= TOP_MAX) {
		return PROC_RETURNED;
	}
	t = recount_task_times(task);
	total = t.rtm_user + t.rtm_system;
	top_now[top_now_n].pid = pid;
	top_now[top_now_n].total = total;
	top_now[top_now_n].over = 0;
	top_now[top_now_n].held = 0;
	top_now_n++;
	for (uint32_t i = 0; i < top_prev_n; i++) {
		if (top_prev[i].pid == pid) {
			before = top_prev[i].total;
			break;
		}
	}
	if (before == 0 || total < before) {
		return PROC_RETURNED;           /* (new since the last look: counted from the next one) */
	}
	uint64_t d = total - before;
	if (tame_on && top_span_abs != 0) {     /* 26ap1 */
		struct top_seen *now = &top_now[top_now_n - 1];
		uint8_t over = 0, held = 0;

		for (uint32_t i = 0; i < top_prev_n; i++) {
			if (top_prev[i].pid == pid) {
				over = top_prev[i].over;
				held = top_prev[i].held;
				break;
			}
		}
		over = d * 100 > top_span_abs * tame_pct ? (uint8_t)(over < 250 ? over + 1 : 250) : 0;
		if (!held && over >= tame_windows) {
			const char *name = proc_best_name(p);

			if (tame_is_exempt(name)) {
				if (over == tame_windows) {
					say("tame: %s[%d] above %u %% for %u windows: exempt, not held\n", name, pid, tame_pct, over);
				}
			} else {
				int error = proc_set_task_ruse_cpu(task, TASK_POLICY_RESOURCE_ATTRIBUTE_THROTTLE, (uint8_t)tame_hold,
				    NSEC_PER_SEC, 0, 1);

				held = 1;
				tame_held++;
				say("tame: %s[%d] above %u %% of a CPU for %u windows (last %llu %%): held to %u %%: %s (error %d), "
				    "%u held so far\n", name, pid, tame_pct, over, d * 100 / top_span_abs, tame_hold,
				    error == 0 ? "done" : "REFUSED", error, tame_held);
			}
		}
		now->over = over;
		now->held = held;
	}
	for (int k = 0; k < 6; k++) {
		if (d > top_best[k].delta) {
			for (int j = 5; j > k; j--) {
				top_best[j] = top_best[j - 1];
			}
			top_best[k].pid = pid;
			top_best[k].delta = d;
			strlcpy(top_best[k].name, proc_best_name(p), sizeof(top_best[k].name));
			break;
		}
	}
	return PROC_RETURNED;
}

static void
top_report(uint64_t span_abs)
{
	uint64_t span_ns = 0;
	char line[400];
	size_t at = 0;

	bzero(top_best, sizeof(top_best));
	top_now_n = 0;
	top_span_abs = span_abs;        /* 26ap1: the window's length for top_visit's shares */
	proc_iterate(PROC_ALLPROCLIST, top_visit, NULL, NULL, NULL);
	absolutetime_to_nanoseconds(span_abs, &span_ns);
	for (int k = 0; k < 6 && top_best[k].delta != 0 && span_ns != 0; k++) {
		uint64_t ns = 0;

		absolutetime_to_nanoseconds(top_best[k].delta, &ns);
		at += (size_t)snprintf(line + at, sizeof(line) - at, " %s[%d] %llu.%llu%%;", top_best[k].name, top_best[k].pid,
		    ns * 100 / span_ns, (ns * 1000 / span_ns) % 10);
		if (at >= sizeof(line)) {
			break;
		}
	}
	if (top_prev_n != 0) {
		say("top over %llu ms (share of one CPU):%s\n", span_ns / 1000000, at ? line : " none");
	}
	memcpy(top_prev, top_now, sizeof(top_now[0]) * top_now_n);
	top_prev_n = top_now_n;
}

/*
 * w3-power, with icecpu_top=N: what the process list above cannot see. A process that starts and ends inside one window
 * (a launchd job that fails and is started again, xpcproxy for every start) is in neither snapshot, so its CPU time
 * shows only as busy cores. bsd/kern/kern_exec.c counts every image activation here and bsd/kern/kern_exit.c every exit
 * with the CPU time (user + system, its whole life) of the task that ends; the line "top: cpus busy" gives both per
 * window beside each CPU's busy share. Without icecpu_top nothing is counted.
 */
extern uint64_t hakios_cpu_idle_mach(int cpu);  /* osfmk/arm64/hakios_cpu_idle.c (also declared below, for the governor) */
extern unsigned int ml_get_cpu_count(void);
static uint32_t top_on;
static uint32_t top_execs, top_exits, top_execs_seen, top_exits_seen;
static uint64_t top_exit_abs, top_exit_abs_seen;

void hakios_iceland_top_exec(void);
void
hakios_iceland_top_exec(void)
{
	if (top_on) {
		__atomic_fetch_add(&top_execs, 1, __ATOMIC_RELAXED);
	}
}

void hakios_iceland_top_exit(task_t task);
void
hakios_iceland_top_exit(task_t task)
{
	if (top_on && task != TASK_NULL) {
		const struct recount_times_mach t = recount_task_times(task);

		__atomic_fetch_add(&top_exits, 1, __ATOMIC_RELAXED);
		__atomic_fetch_add(&top_exit_abs, t.rtm_user + t.rtm_system, __ATOMIC_RELAXED);
	}
}

/* each CPU's busy share over WIN (IDLE[c] = its idle time in WIN, zeroed here), their sum, and the execs and exits */
static void
top_cpus(uint64_t win, uint64_t idle[8], int cpus, const char *levels)
{
	char cl[160];
	size_t ca = 0;
	uint64_t all = 0, win_ns = 0, exit_ns = 0;
	const uint32_t execs = __atomic_load_n(&top_execs, __ATOMIC_RELAXED), exits = __atomic_load_n(&top_exits, __ATOMIC_RELAXED);
	const uint64_t exit_abs = __atomic_load_n(&top_exit_abs, __ATOMIC_RELAXED);

	cl[0] = 0;
	for (int c = 0; c < cpus && c < 8; c++) {
		const uint64_t b = win > idle[c] ? (win - idle[c]) * 1000 / win : 0;

		all += b;
		if (ca < sizeof(cl)) {
			ca += (size_t)snprintf(cl + ca, sizeof(cl) - ca, " %llu.%llu", b / 10, b % 10);
		}
	}
	for (int c = 0; c < 8; c++) {
		idle[c] = 0;
	}
	absolutetime_to_nanoseconds(win, &win_ns);
	absolutetime_to_nanoseconds(exit_abs - top_exit_abs_seen, &exit_ns);
	const uint64_t exit_pm = win_ns ? exit_ns * 1000 / win_ns : 0;      /* per mille of one CPU */

	say("top: cpus busy %% over the window:%s; sum %llu.%02llu CPUs; %u execs, %u exits (their lifetime CPU %llu.%llu %% of "
	    "one CPU over the window)%s\n", cl, all / 1000, all % 1000 / 10, execs - top_execs_seen, exits - top_exits_seen,
	    exit_pm / 10, exit_pm % 10, levels);
	top_execs_seen = execs;
	top_exits_seen = exits;
	top_exit_abs_seen = exit_abs;
}

/* w4-perf: the levels the governor is at and whether it runs, for the top line, which is a thread of its own now */
#define DOMAINS_MAX             2u              /* scmi_perf 0 (cpu0-5), 1 (cpu6-7) */
static volatile uint32_t gov_level[DOMAINS_MAX];
static volatile bool gov_running;

/*
 * w3-power: icecpu_top=N: the same two lines every N s from a thread of their own, so the idle desktop's load can be read
 * where the governor does not run (icecpu=0, or no SCMI: QEMU). w4-perf: this thread is where they are made with the
 * governor too (icecpu=5), not in the governor's 20 ms loop any more: top_report's proc_iterate() took about 240 ms
 * (median of 109 reports in runs/merge6-login-1/20261116-000916, up to 3.2 s under load) and the governor's loop -- the
 * temperature check included -- stood still for that long: the largest gap between two 2 s governor lines there is
 * 279.391 -> 284.460 s, and the line after it is the run's 101.1 C.
 */
static void
top_thread(void *arg, wait_result_t w __unused)
{
	const uint32_t every = (uint32_t)(uintptr_t)arg;
	const int cpus = (int)ml_get_cpu_count();
	uint64_t last[8] = { 0 }, idle[8] = { 0 }, at;

	for (int c = 0; c < cpus && c < 8; c++) {
		last[c] = hakios_cpu_idle_mach(c);
	}
	at = mach_absolute_time();
	say("top: every %u s %s: the busiest processes, each CPU's busy share, execs and exits\n", every,
	    gov_running ? "with the governor, in a thread of its own" : "without the governor");
	for (;;) {
		char lv[48];

		delay_for_interval(every * 1000, NSEC_PER_MSEC);
		const uint64_t now = mach_absolute_time();

		for (int c = 0; c < cpus && c < 8; c++) {
			const uint64_t i = hakios_cpu_idle_mach(c);

			idle[c] = i - last[c];
			last[c] = i;
		}
		top_report(now - at);
		lv[0] = 0;
		if (gov_running) {
			snprintf(lv, sizeof(lv), "; d0 level %u d1 level %u", gov_level[0], gov_level[1]);
		}
		top_cpus(now - at, idle, cpus, lv);
		at = now;
	}
}
extern volatile uint64_t hakios_ui_swap_at;    /* 20q: the last SwapEnd (iokit/Kernel/MiniIOMobileFramebuffer.cpp) */
extern volatile uint64_t hakios_ui_touch_at;   /* 20u: a finger last down (bsd/dev/hakios_iceland_touch.c) */
/* S16 K4 PT-01 (icecpu_boostend): the time of the first frame the direct-scanout route showed (NativeLegacyDisplay.cpp zchDirectFlip), 0 = none yet */
volatile uint64_t hakios_iceland_first_direct_at;
/* S16 K4 PT-03 (icethermal_iopm): the state the governor publishes to IOPM (iokit/Kernel/HakiosIcelandThermalLevel.cpp reads both) */
volatile uint32_t hakios_iceland_iopm_warn, hakios_iceland_iopm_pct = 100;
extern void hakios_iceland_iopm_kick(void);
/*
 * K2 E-9 (wave 1129b), boot-arg icecpu_keyboost=1 (default 0; =N > 1: the window in ms, at most 5000; 1 = 1000 ms):
 * UniXNU-sheng 09c206be's cpufreq-hid-boost (CpuFreqProbe.cpp: button and keyboard / pointer HID reports raise the CPU
 * governor as touch reports do, for its 1000 ms boost; BSD-2-Clause-Patent; ours written for this governor). Here the
 * HID front's key and pointer reports (iokit/Native/IcelandHid/NativeIcelandHid.cpp native_iceland_hid_send: the side
 * keys and the USB console's keyboard lines; not touch, not the sensors) stamp hakios_ui_hid_at, and while one came in
 * the window the ui floor holds (as a SwapEnd or, with icecpu_touch=1, a finger does). Reports that macOS's own HID
 * drivers take (a USB-host or Bluetooth keyboard) do not pass here. Line "icecpu: keyboost:" at the start, then the
 * floor line counts "by keys alone".
 */
volatile uint64_t hakios_ui_hid_at;
/* ELD1: a finger-down frame handed to macOS, the gesture player's too (IcelandHidProbe.cpp iceland_hid_touch) */
volatile uint64_t hakios_ui_htouch_at;

/*
 * WS1 (01 Dec), boot-arg iceramp=1 (default 0: nothing changes; the governor sleeps its 20 ms with delay_for_interval as
 * before): a faster ramp at the start of each animation. fps1a (runs/ws1/REPORT.md): every late frame was WindowServer's
 * (category a), frames spanning 2+ refreshes when the swap came after the deadline; the governors act on a tick (CPU 20 ms,
 * GPU DCVS 16 ms) and their "drawing" floors follow a SwapEnd / a finger / a key only at the next tick, after an idle spell
 * in which both sat at their lowest levels (d0 787 / d1 768 MHz, the GPU at 160 MHz on a 2.1 GB/s bus vote). With the word,
 * the first SwapEnd (NativeLegacyDisplay validateSwap), finger-down frame (IcelandHidProbe iceland_hid_touch: the
 * digitizer's and the player's) or key report (NativeIcelandHid native_iceland_hid_send) after 50 ms without one wakes both
 * ticks at once (thread_wakeup; the CPU governor then waits on an event with its 20 ms timeout instead of
 * delay_for_interval; the GPU's persistent thread already waits on persist_event), and the GPU's ui floor
 * (icegpu_uifloor) also holds for a played finger (hakios_ui_htouch_at) and a key report (hakios_ui_hid_at), as the CPU's
 * touch / keyboost floors do (bsd/dev/hakios_iceland_gpu.c dcvs_tick). No new hardware write: the same SCMI level sets and
 * HFI votes, only sooner. hakios_ui_ramp: bit 0 the word, the rest twice the kicks (one word of __DATA).
 *
 * KERNPERF #6 (12 Dec, refadd rank 6; method after fuxi CpuFreqProbe.cpp's governorThread wake wait, BSD-2-Clause-Patent
 * per file, re-derived for this governor -- SM8550 EPSS levels and its 40 ms idlePoll are not used): the CPU tick's own
 * wait is now a wake-sequence wait by default, not WS1's opt-in alone. Bit 1 (the touchwake enable below) arms the CPU
 * half without the GPU/TSENS half: iceramp=1 still sets bit 0 (both halves, as WS1), iceramp=0 turns both off, and with
 * no iceramp anywhere the governor sets bit 2 at its parse: a finger/key/SwapEnd kick then ends the 20 ms (rest: 50 ms)
 * wait at once instead of being seen at the next tick -- up to rest_ms of gesture-start latency gone on lines with no
 * iceset=2. The kick delivery is want-gated like fuxi's: hakios_ui_kick bumps the sequence (bits >= 3, +4 a delivered
 * wake) and wakes the event only if the governor has armed bit 2 for this wait (fetch_and takes it), so a kick while the
 * governor is in its tick body leaves no wake debt, and a kick racing the governor's assert_wait is caught by the
 * sequence/stamp re-check there (clear_wait, no sleep). The 50 ms same-source throttle above stays, so a burst still
 * coalesces to one early tick; the tick body, flooridle (FI_IDLE_PERMILLE 10) and framecap are untouched, only the
 * span of a woken tick can be shorter (as iceramp already allows). hakios_ui_ramp: bit 0 iceramp (legacy: GPU + TSENS
 * kicks and the GPU ramp floors), bit 1 the CPU touchwake default, bit 2 want-input-wake (the governor arms it per
 * wait), bits >= 3 the delivered-wake sequence (one word of __DATA, no new storage).
 */
volatile uint32_t hakios_ui_ramp;
extern void hakios_iceland_gpu_kick(void);      /* bsd/dev/hakios_iceland_gpu.c: the DCVS tick at once (DCVS on only) */
extern wait_result_t assert_wait_timeout(event_t event, wait_interrupt_t interruptible, uint32_t interval, uint32_t scale_factor);
/* S16 K4 CL-09 (S11-116): the static screen's long tick may be coalesced with other timers (osfmk/kern/sched_prim.h) */
extern wait_result_t assert_wait_timeout_with_leeway(event_t event, wait_interrupt_t interruptible, wait_timeout_urgency_t urgency,
    uint32_t interval, uint32_t leeway, uint32_t scale_factor);
extern kern_return_t thread_wakeup_prim(event_t event, boolean_t one_thread, wait_result_t result);

/*
 * P123-108 (22 Dec 2026), boot-arg icesw_run=1 (built in, pexpert/arm/pe_builtin_args.c; icesw_run=0 on a line = as before): one
 * small moving picture must not keep the graphics chip fast and the cores out of their deep rest. Every SwapEnd opens the ui
 * windows for 200 ms, so an animation of a few pictures a second (an animated page, a blinking caret) never lets them close.
 * Measured here on 22 Dec: kc1, 93 pictures and 56 ms of graphics work in 10 s: the GPU at 1000 / 1200 MHz for 95 % of the time,
 * cpu0 in retention for 3 %; kc3, a still picture: 160 MHz for 100 %, 95 % in retention; medians 6.07 W against 4.36 W.
 * The rule is not "fast only after some pictures": a drag, Mission Control or a window of a program can start without anything the
 * kernel sees as input, and their first pictures must stay as they are. So every picture is treated as before until a slow
 * animation is proven: SLOW_PICTURES pictures in a row, each more than 50 ms (six refreshes of our 120 Hz panel, the limit
 * icewi_run has) and at most 1.5 s after the one before, and no finger, pen or key for 1 s. From there on a picture is what it is,
 * the first one after a still screen, and gets what that one always got; only what followed it, 200 ms of waiting for a next
 * picture, is left out: the GPU's clock goes down when the picture's work is back (bsd/dev/hakios_iceland_gpu.c dcvs_tick), and a
 * SwapEnd opens no window without core retention (the governor below). A finger, pen or key, 1.5 s without a picture, or a picture at
 * most 50 ms after the one before end it, and that picture runs both ticks at once: it is the second of a run. Or two slow animations
 * that know nothing of each other have met, which a page and a blinking caret do all the time. So that picture only sets a mark
 * (SLOW_NEAR) and the row goes on with the next slow one, the screen is slow again at once; a second near one in a row is a run, and
 * the count begins anew. The CPU floors stay as they are: icecpu_flooridle lets go of them already when a domain has nothing to do.
 * Method: Mrioosts/UniXNU-fuxi 0688f13a62 and yzddmr6/onepluspad-2pro-macos 44818cddc2 / f49481a21c (BSD-2-Clause-Patent; idle and
 * background work earns no interactive floor), zhangxucheng018/UniXNU-iceland 8206748d36 package/adreno840/IcelandGpuPower.cpp
 * (BSD-2-Clause-Patent; a single picture does not raise the clock as a run does); written here, the numbers are our panel's.
 */
#define SLOW_PICTURES   4u
#define SLOW_NEAR       0x100u                  /* in slow_wide: the last picture came at most 50 ms after the one before, the first to do so */
static uint32_t slow_on;                        /* icesw_run, set by the governor once the times below are */
static uint32_t slow_wide;                      /* pictures that came 50 ms to 1.5 s after the one before, in a row (at most SLOW_PICTURES) */
static uint64_t slow_seen;                      /* the last SwapEnd counted */
static uint64_t slow_gap_abs, slow_still_abs, slow_input_abs;
volatile uint32_t hakios_ui_slow_stat[3];       /* such pictures, slow animations found, and how often a near picture ended one */

/* does the screen show a slow animation and nothing else? (DCVS and the governor ask at every tick; never without the word) */
bool hakios_ui_slow(uint64_t now);
bool
hakios_ui_slow(uint64_t now)
{
	const uint64_t seen = __atomic_load_n(&slow_seen, __ATOMIC_ACQUIRE);
	uint64_t input = hakios_ui_touch_at > hakios_ui_htouch_at ? hakios_ui_touch_at : hakios_ui_htouch_at;

	if (__atomic_load_n(&slow_wide, __ATOMIC_ACQUIRE) != SLOW_PICTURES || (now > seen && now - seen > slow_still_abs)) {
		return false;
	}
	input = hakios_ui_hid_at > input ? hakios_ui_hid_at : input;
	return input == 0 || (now > input && now - input >= slow_input_abs);
}

/* hakios_ui_kick, for a SwapEnd, a finger or a key: only a newer SwapEnd counts, and once; true: a near picture ends a slow animation */
static bool
slow_note(void)
{
	const uint64_t at = hakios_ui_swap_at;
	uint64_t last = __atomic_load_n(&slow_seen, __ATOMIC_RELAXED);

	if (__atomic_load_n(&slow_on, __ATOMIC_ACQUIRE) == 0 || at <= last ||
	    !__atomic_compare_exchange_n(&slow_seen, &last, at, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED)) {
		return false;
	}
	const uint32_t was = __atomic_load_n(&slow_wide, __ATOMIC_RELAXED);
	const bool near = at - last <= slow_gap_abs, ends = near && was == SLOW_PICTURES;
	uint32_t wide = was & ~SLOW_NEAR;

	if (!near && at - last <= slow_still_abs) {
		hakios_ui_slow_stat[0]++;
		if (wide < SLOW_PICTURES && ++wide == SLOW_PICTURES) {
			hakios_ui_slow_stat[1]++;
		}
	} else {
		wide = near && wide == was ? wide | SLOW_NEAR : 0;      /* the first near one: the mark; the second, or a still screen: anew */
	}
	__atomic_store_n(&slow_wide, wide, __ATOMIC_RELEASE);
	hakios_ui_slow_stat[2] += ends;
	return ends;
}

void hakios_ui_kick(uint64_t before);
void
hakios_ui_kick(uint64_t before)
{
	const bool run = slow_note();                 /* P123-108: both ticks at once, though the last picture is no 50 ms old */
	const uint32_t ramp = __atomic_load_n(&hakios_ui_ramp, __ATOMIC_ACQUIRE);
	const bool legacy = (ramp & 1u) != 0;         /* WS1 iceramp=1: the GPU / TSENS kicks below */
	const bool cpuwake = (ramp & 2u) != 0;        /* KERNPERF #6: the CPU governor's touchwake default */

	if (!legacy && !cpuwake) {
		return;
	}
	const uint64_t now = mach_absolute_time();
	uint64_t ns = 0;

	if (before != 0 && now > before && !run) {
		absolutetime_to_nanoseconds(now - before, &ns);
		if (ns < 50 * NSEC_PER_MSEC) {
			return;                         /* still the same animation / gesture: the floors already hold */
		}
	}
	/* the governor is waiting on this event only while it has armed bit 2 (the tick and fpoll waits below): take
	 * the arm, bump the sequence (bits >= 3) and wake it once; with no arm armed there is no waiter to wake and
	 * the next wait snapshots the sequence afresh, so nothing is owed. */
	if ((legacy || cpuwake) && (__atomic_fetch_and(&hakios_ui_ramp, ~4u, __ATOMIC_ACQ_REL) & 4u) != 0) {
		__atomic_fetch_add(&hakios_ui_ramp, 4u, __ATOMIC_RELEASE);
		(void)thread_wakeup_prim((event_t)&hakios_ui_ramp, FALSE, THREAD_AWAKENED);
	}
	if (!legacy) {
		return;                             /* the touchwake default wakes this governor only */
	}
	hakios_iceland_tsens_irq_kick();        /* MERGE (kit2-all): PMT1's long rest ends too (icetherm_irq=1 live; else nothing) */
	hakios_iceland_gpu_kick();
}
/* WS1: the governor's level of domain D in MHz now (0: no governor, QEMU), for the frame-time probe's "f:" line */
uint32_t hakios_iceland_gov_mhz(uint32_t d);

/*
 * 20y, boot-arg icecpu_ddr=1|2: the processors' own vote for DDR (BCM MC0) and the LLCC (SH0). Nothing in this kernel
 * votes for the CPUs' path to memory (Linux: chm_apps through interconnect, and CPUCP's memlat behind the ddr devfreq
 * "remote"); only the GPU's GMU votes, by its level (5.3 GB/s at 282-382 MHz), and the boot chain's APPS vote for the
 * display. So DDR may sit near its floor (547 MHz of 5333) while the CPUs stall on memory: busy, slow, GPU idle -- 20q.
 * The vote is BCM_TCS_CMD (commit, valid, AB = IB) in the BCM's units, computed as the GPU's bus table does from
 * cmd-db's data for SH0 / MC0 (unit 5300000, width 64 / 16, logged by icegpu "bus:"): kB/s x width / 4 x 1000 / unit,
 * the same value for both (as the GPU table has it). Sent from the APPS RSC (hakios_iceland_rpmh_bcm_cmd, which
 * replaces this DRV's earlier MC0 / SH0 vote, the boot chain's included): nothing before the first SwapEnd, then high
 * while the screen is drawn or touched (a SwapEnd / touch in the last 200 ms), low otherwise, never released; the low
 * level stays above Linux's idle CPU peak (chm_apps 4512000 kB/s) and the panel's own read (3392x2400x4 at 120 Hz =
 * 3.9 GB/s). Mode 1: 16500000 / 8171875 kB/s (the GPU's 1000 MHz / 646 MHz entries); mode 2: 20832031 / 8171875.
 * Lines "icecpu: ddr: ..." for every change (up to 200).
 * PERF1 (8 Dec): OPT-IN ONLY, off by default (not built in, in no word set) -- the one CPU-side path that votes SH0 (the
 * LLCC's BCM); the default CPU-driven DDR vote is iceddr_cpu below, MC0 only. With icecpu_ddr on a line it wins as before.
 */
extern int hakios_iceland_rpmh_bcm_cmd(const char *name, uint32_t cmd);
/* PERF1 item 7 (icecpu_bootddr, the governor's block): the boot's DDR vote replaced the boot chain's, so the paths below no
 * longer wait for the first SwapEnd once it ends (the boot chain's vote is gone) */
static bool ddr_boot_replaced;
static const struct {
	uint32_t hi_kbps, lo_kbps;
} ddr_steps[3] = { { 0, 0 }, { 16500000, 8171875 }, { 20832031, 8171875 } };
static int ddr_state = -1;                      /* -1 nothing sent, 0 low, 1 high */
static uint32_t ddr_changes, ddr_failed;

static uint32_t
ddr_cmd(uint32_t kbps)
{
	/* MC0: width 16 / bus width 4, SH0: 64 / 16 -- the same factor, the same value (as the GPU's table) */
	uint64_t v = (uint64_t)kbps * 16 / 4 * 1000 / 5300000;
	uint32_t vote = (uint32_t)(v < 1 ? 1 : v > 0x3fff ? 0x3fff : v);

	return 1u << 30 | 1u << 29 | vote << 14 | vote;
}

static void
ddr_tick(bool ui, uint32_t mode)
{
	int want = ui ? 1 : 0;
	uint32_t m = mode > 2 ? 2 : mode, kbps, cmd;
	int r0, r1;

	if (ddr_state == -1 && hakios_ui_swap_at == 0 && !ddr_boot_replaced) {
		return;                         /* not before the first SwapEnd: the boot chain's vote stands until then */
	}
	if (want == ddr_state) {
		return;
	}
	kbps = want ? ddr_steps[m].hi_kbps : ddr_steps[m].lo_kbps;
	cmd = ddr_cmd(kbps);
	r0 = hakios_iceland_rpmh_bcm_cmd("SH0", cmd);
	r1 = hakios_iceland_rpmh_bcm_cmd("MC0", cmd);
	ddr_changes++;
	ddr_failed += r0 != 0 || r1 != 0;
	if (ddr_changes <= 200) {
		say("ddr: %s: SH0 / MC0 %#x (%u kB/s): %d / %d (%u changes)\n", want ? "drawing: high" : "idle: low", cmd, kbps,
		    r0, r1, ddr_changes);
	}
	ddr_state = want;                       /* (a failure is not retried every 20 ms: the line says it failed) */
}

/*
 * kit2 APP2 #11, boot-arg iceddr_disp=1 (built in; 0 on a line = off): a DDR floor while a display is lit. Facts:
 * jstockdale/ubuntu-oneplus-pad-4 e60f57e (Linux on this tablet, kernel patch 0124; BSD-3-Clause repo, a Linux patch:
 * facts only) raised kaanapali's dpu_perf_cfg min_dram_ib from 800000 to 2500000 kB/s - DDR held at >= 1353 MHz while a
 * display is on - and a corrupted frame caused by DDR frequency switches was gone (proven on their device). Our tablet
 * Linux a2e1ea44d3c3 drivers/gpu/drm/msm/disp/dpu1/catalog/dpu_13_0_kaanapali.h:432 still has 800000. Sheng's way first:
 * UniXNU-sheng votes memory bandwidth from the kernel on RPMh BCMs over the APPS RSC (6b3365a "vote memory bandwidth",
 * 43cd7a8 ACV BCM voting, 0c5b4d8 completion); it has no display-tied floor. Ours: the same path as icecpu_ddr above
 * (hakios_iceland_rpmh_bcm_cmd, this APPS DRV's vote replaced in place), MC0 (DDR) only: IB = the floor in MC0's units
 * (ddr_cmd's factor), AB 0; SH0 (the LLCC's BCM) and ACV are not touched, no LLCC register, nothing of PD / charging.
 * Lit = the panel is not dark (native_legacy_display_dark: disp-sleep=1's state) or an external display is fed
 * (hakios_iceland_dp_lit). Not before the first SwapEnd (the boot chain's display vote stands until then); when every
 * display is dark the vote is released (commit, not valid: no APPS vote on MC0 until one is lit again). Only while
 * icecpu_ddr is 0 (its own MC0 vote is higher). Lines "icecpu: ddr: display ..." (the first 64).
 */
extern bool native_legacy_display_dark(void);   /* iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp */
extern bool hakios_iceland_dp_lit(void);        /* bsd/dev/hakios_iceland_dp.c */
#define DDR_DISP_FLOOR_KBPS     2500000u
volatile uint32_t hakios_iceland_panel_ddr_kbps;        /* P123-65 (hakios_iceland_dpu.c): this instead, while the panel runs at 144 Hz (0: not) */

static uint32_t
ddr_disp_floor(void)
{
	const uint32_t panel = hakios_iceland_panel_ddr_kbps;

	return panel != 0 ? panel : DDR_DISP_FLOOR_KBPS;
}

/*
 * DPX item 4 (8 Dec), iceusbh_ddr=1 (built in; =0 on a line: no USB vote, as before), set by hakios_iceland_usbcon.c for the
 * whole host role: the USB controller's DDR vote, Linux's dwc3-qcom (GPL, facts only, 673a9c28): usb-ddr avg / peak
 * USB_MEMORY_AVG_SS_BW 1000 MBps / USB_MEMORY_PEAK_SS_BW 2500 MBps (our DT's dwc3 has no maximum-speed, so Linux votes the
 * SuperSpeed pair always), kept across runtime suspend on kaanapali (af09c5e2; 2c804d6f's smaller idle vote is opt-in, its
 * default the full vote). Folded into MC0's one APPS vote here (each sender replaces the last): IB = the highest of the
 * CPUs' / the display's / USB's, AB = USB's. MC0 (DDR) ONLY: no SH0, no ACV, nothing of the LLCC. Sheng has no USB DDR vote
 * (its 6b3365a votes by CPU load); elden / piano none either.
 */
extern volatile uint32_t hakios_iceland_usb_ddr_ib_kbps, hakios_iceland_usb_ddr_ab_kbps;

/*
 * GAIN8 item 7 (8 Dec), icegpu_slumber=<DDR MHz> (read in bsd/dev/hakios_iceland_gpu.c slumber_arm; code default 0, not
 * built in): the GPU's idle slumber (no GPU bus vote in DCVS's idle state) asks the CPU governor for a host DDR floor
 * first (yzddmr6 eb1b431, BSD-2-Clause-Patent: their idle mode 2 with a host DDR floor; the level is measured on OUR
 * panel by the GAIN8 measurement step). Kept apart here (ddr_gpu_floor / ddr_gpu_floor_ack): the floor is folded into
 * MC0's one APPS vote (the CPUs' / the display's / USB's, above and below) while a display is lit, and the ack tells the
 * GPU side the vote sent carries it (or that no display is lit: no scanout to keep fed). MC0 (DDR) ONLY: no SH0, no ACV,
 * no LLCC. Nothing asked (0) = the vote exactly as before.
 */
volatile uint32_t hakios_iceland_gpu_ddr_floor_kbps;    /* asked by the GPU (0: none) */
volatile uint32_t hakios_iceland_gpu_ddr_floor_ack;     /* the floor the last MC0 vote carried (0: none) */

/*
 * G3 (surv10 rank 3, 12 Dec), icepm_lpm=1 (built in): macOS Low Power Mode. The PM setting controller in
 * iokit/Kernel/HakiosIcelandThermalLevel.cpp (Sheng PR #183 ShengPowerPolicy method, BSD-2-Clause-Patent, written
 * here) stores powerd's LowPowerMode setting here: 1 in Low Power Mode, 0 otherwise. Both governors ceiling only
 * while it is 1 (this file's lim chain and bsd/dev/hakios_iceland_gpu.c's DCVS); 0 is exactly as before.
 */
volatile uint32_t hakios_pm_lpm;    /* macOS Low Power Mode on/off (HakiosIcelandThermalLevel.cpp) */

/*
 * S13 NB-UF1 (S13 lane, 14 Dec 2026; owner YES for an A830Dcvs-style floor on underrun), iceuf (built in 1; 0 = off, the vote exactly
 * as before): MC0 (DDR) ONLY. A GPU DDR bandwidth floor raised only when the display reports an underrun, dropped after a quiet
 * spell; nothing is held in between. Method: yzddmr6/onepluspad-2pro-macos 5c7882b4 drivers/soc/gpu/Sm8750Gpu/adreno830/
 * A830Dcvs.cpp:801 (A830Dcvs::periodic, BSD-2-Clause-Patent): the underrun total is compared with the one last seen once per
 * period; growth raises the host DDR floor to a table level (their level 6) when that is higher than the standing floor and
 * stamps the time, a period without growth for the hold time drops it again, and two growing periods in a row also take the GPU
 * bus to its top level. Adapted: the count is ours (hakios_iceland_dpu.c vb.under: the underrun bits INTF_1 / INTF_2 latch next to
 * a vsync edge, read at every vsync interrupt of icedpu_vblirq=1|2, so it needs no icedtr), the period is this governor's 20 ms
 * tick, the floor is ONE level of OUR A840 bus table, 16500000 kB/s = DDR 4224 MHz x 3906.25 kB/s (the GPU's 1000 / 1050 MHz entries,
 * kaanapali-oneplus-iceland.dts gpu_opp_table, the same level ddr_steps[1] and icecpu_bootddr use), not their table's level 6, and
 * the hold is 2 s (ours: 25 x the 80 ms DCVS idle window; there is no value of theirs in this tree to take). It rides the path every
 * MC0 vote already takes (ddr_gpu_floor: folded in by ddr_cpu_tick / ddr_disp_tick, only while a display is lit, the CPUs' own and
 * USB's vote kept when higher); no new write kind, no SH0 / LLCC / ACV, nothing for icecpu_ddr. Their second step (the GPU bus
 * to its top level on a second growing period) is NOT taken: that is a GPU power vote and the owner asked for the host DDR floor
 * alone. The steady floors (S11-036 and kin) stay stop-listed; this one exists only after an underrun. Lines "icecpu: ddr: uf:"
 * (the first 32 raises and drops) and a 10 s count when anything happened.
 */
extern uint32_t hakios_iceland_dpu_underruns(void);     /* bsd/dev/hakios_iceland_dpu.c: underruns seen at the vsync edges */
#define UF_FLOOR_KBPS   16500000u
static uint32_t uf_on, uf_seen, uf_events, uf_raises, uf_drops, uf_lines, uf_w_events, uf_w_raises;
static volatile uint32_t uf_up;                 /* 1 while the floor is raised (read by ddr_gpu_floor on the governor's own thread) */
static bool uf_init;
static uint64_t uf_hold_abs, uf_until, uf_up_since, uf_up_abs, uf_w_at, uf_w_up_abs;

static uint32_t
ddr_gpu_floor(uint32_t kbps, bool lit)
{
	const uint32_t f = __atomic_load_n(&hakios_iceland_gpu_ddr_floor_kbps, __ATOMIC_ACQUIRE);
	uint32_t want = lit && f > kbps ? f : kbps;

	if (lit && __atomic_load_n(&uf_up, __ATOMIC_RELAXED) != 0 && want < UF_FLOOR_KBPS) {
		want = UF_FLOOR_KBPS;           /* S13 NB-UF1 */
	}
	return want;
}

/* each governor tick (20 ms), before the DDR paths vote */
static void
uf_tick(uint64_t now)
{
	if (uf_on != 1) {
		return;
	}
	const uint32_t u = hakios_iceland_dpu_underruns();

	if (!uf_init) {
		uf_init = true;
		uf_seen = u;                    /* the boot's own count is not an event */
		uf_w_at = now;
		return;
	}
	if (u != uf_seen) {
		const uint32_t grew = u - uf_seen;

		uf_seen = u;
		uf_events += grew;
		uf_w_events += grew;
		uf_until = now + uf_hold_abs;
		if (uf_up == 0) {
			__atomic_store_n(&uf_up, 1, __ATOMIC_RELAXED);
			uf_up_since = now;
			uf_raises++;
			uf_w_raises++;
			if (uf_lines++ < 32) {
				say("ddr: uf: display underrun(s) seen (%u now, %u in all): MC0 floor raised to %u kB/s while a display is lit, held 2 s after the last\n",
				    grew, uf_events, UF_FLOOR_KBPS);
			}
		}
	} else if (uf_up != 0 && now >= uf_until) {
		__atomic_store_n(&uf_up, 0, __ATOMIC_RELAXED);
		uf_up_abs += now - uf_up_since;
		uf_drops++;
		if (uf_lines++ < 32) {
			say("ddr: uf: quiet for 2 s: the underrun floor is dropped (%u raises so far)\n", uf_raises);
		}
	}
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(now - uf_w_at, &ns);
	if (ns >= 10 * NSEC_PER_SEC) {
		if (uf_w_events != 0 || uf_w_raises != 0 || uf_up != 0) {
			uint64_t up_ns = 0;

			absolutetime_to_nanoseconds(uf_up_abs - uf_w_up_abs + (uf_up != 0 ? now - uf_up_since : 0), &up_ns);
			say("ddr: uf: 10 s: underruns %u, floor raised %u time(s), up %llu ms (total %u raises, %u drops)\n", uf_w_events, uf_w_raises,
			    (unsigned long long)(up_ns / NSEC_PER_MSEC), uf_raises, uf_drops);
		}
		uf_w_events = uf_w_raises = 0;
		uf_w_up_abs = uf_up_abs + (uf_up != 0 ? now - uf_up_since : 0);
		uf_w_at = now;
	}
}

static void
ddr_gpu_floor_ack(bool lit, uint32_t sent_kbps)
{
	const uint32_t f = __atomic_load_n(&hakios_iceland_gpu_ddr_floor_kbps, __ATOMIC_ACQUIRE);

	__atomic_store_n(&hakios_iceland_gpu_ddr_floor_ack, f != 0 && (!lit || sent_kbps >= f) ? f : 0, __ATOMIC_RELEASE);
}

static uint32_t ddr_disp_kbps;                  /* GAIN8 item 7: MC0's IB last sent well (ddr_disp_tick / ddr_cpu_tick), kB/s */

/* USB's AB in MC0's command (bits 27:14), 0 without a USB vote */
static uint32_t
ddr_usb_ab(void)
{
	const uint32_t ab = hakios_iceland_usb_ddr_ab_kbps;

	return ab != 0 && hakios_iceland_usb_ddr_ib_kbps != 0 ? (ddr_cmd(ab) & 0x3fffu) << 14 : 0;
}

/* SENT: the last MC0 command (0: none yet); DISP: iceddr_disp's floor wanted (DPX item 4: USB's vote taken too) */
static void
ddr_disp_tick(bool disp, uint32_t *sent, uint32_t *lines)
{
	const int lit = disp && (!native_legacy_display_dark() || hakios_iceland_dp_lit()) ? 1 : 0;
	const uint32_t usb = hakios_iceland_usb_ddr_ib_kbps, floor = ddr_disp_floor();
	const uint32_t kbps = ddr_gpu_floor(lit && floor > usb ? floor : usb, lit);     /* GAIN8 item 7 */
	uint32_t cmd;
	int r;

	cmd = kbps != 0 ? (1u << 30 | 1u << 29 | ddr_usb_ab() | (ddr_cmd(kbps) & 0x3fffu)) : 1u << 30;
	if ((hakios_ui_swap_at == 0 && !ddr_boot_replaced) || cmd == *sent) {
		return;
	}
	r = hakios_iceland_rpmh_bcm_cmd("MC0", cmd);
	ddr_disp_kbps = r == 0 ? kbps : 0;      /* GAIN8 item 7 (ddr_gpu_floor_ack) */
	if ((*lines)++ < 64) {
		say("ddr: display %s%s: MC0 %#x (%s %u kB/s): %d\n", lit ? "lit" : "dark", usb ? ", USB host (iceusbh_ddr)" : "", cmd,
		    kbps ? "floor" : "released", kbps ? kbps : floor, r);
	}
	*sent = cmd;                            /* (a failure is not retried every 20 ms: the line says it failed) */
}

/*
 * PERF1 item 2 (8 Dec), boot-arg iceddr_cpu=1 (built in =1, pexpert/arm/pe_builtin_args.c; iceddr_cpu=0 on a line = as
 * before: iceddr_disp's floor alone): DDR follows the CPUs, MC0 (DDR) ONLY. The owner: leave the LLCC alone -- no SH0 (the
 * LLCC clock's BCM), no LLCC register, nothing of the LLCC here. icecpu_ddr above stays what it was: opt-in, off by default
 * (not built in, in no word set, on no line), and the only CPU-side path that votes SH0.
 * Sheng's way first: UniXNU-sheng 6b3365a (package/CpuFreqProbe.cpp governorThread + applyMemBcmTier, BSD-2-Clause-Patent):
 * the CPU governor itself votes memory bandwidth on BCMs from the APPS RSC every tick, up at once, down only after a run of
 * ticks that want less (60 there); sheng votes MC0 and SH0 with its SM8550 tiers by busy share. Ours keeps that shape on our
 * own APPS-RSC path (hakios_iceland_rpmh_bcm_cmd, as iceddr_disp) with MC0 only, and takes the level the way Linux does on
 * this SoC (GPL, facts / method only, nothing copied): the CPUCP memlat governor (e2c225d9 scmi-qcom-memlat-devfreq.c,
 * enabled for kaanapali by 75c3f0d2) maps each monitor's busiest CPU's clock to a DDR level -- kaanapali's "ddr" monitors
 * mon_0 (cpu 0-5 = our domain 0) and mon_1 (cpu 6-7 = our domain 1) below, the higher of the two wins (mon_2 / mon_3 never
 * ask more than mon_1 at the same clock); bwmon steps a vote down only after 3 windows (5a2ad33e zone1_thres_count 3:
 * here 3 governor ticks, 60 ms); our 20 ms tick stands in for CPUCP's sample (cb2f462a: the kernel only reads that back).
 * memlat's IPM / stall gate (PMU counters) is not taken: we vote by clock alone. Values: kaanapali's (our SoC's) DDR levels,
 * 547 .. 5333 MHz as our board exposes them, in kB/s as our GPU table has them (MHz x 3906.25: 547 -> 2136718, 1353 ->
 * 5285156, 2092 -> 8171875, 3187 -> 12449218, 5333 -> 20832031), sent as IB in MC0's units (ddr_cmd's factor), AB 0, as
 * iceddr_disp does. The first row (547 MHz, DDR's floor) is no vote of the CPUs; with iceddr_disp=1 a lit display's 2.5 GB/s
 * floor stays the least the vote carries; nothing wanted and no display lit = released (commit, not valid). Not before the
 * first SwapEnd (the boot chain's vote stands until then). No new write kind: the BCM command iceddr_disp already sends.
 * Lines "icecpu: ddr: cpu: ..." (the start, the first 64 changes, then every 10 s the share of time at each DDR level).
 */
struct ddr_row {
	uint16_t cpu_mhz, ddr_mhz;
};
static const struct ddr_row ddr_map0[] ={ { 787, 547 }, { 960, 1353 }, { 1200, 1555 }, { 1536, 2092 }, { 2534, 3187 }, { 3552, 3686 } },
    ddr_map1[] = { { 614, 547 }, { 864, 1353 }, { 1382, 2092 }, { 2131, 3187 }, { 2726, 3686 }, { 3513, 4224 }, { 3916, 4780 },
    { 4185, 5333 } };
static const uint16_t ddr_levels[11] = { 547, 1353, 1555, 1708, 2092, 2736, 3187, 3686, 4224, 4780, 5333 };
static uint32_t ddr_cpu_kbps = UINT32_MAX, ddr_cpu_down, ddr_cpu_changes, ddr_cpu_failed, ddr_cpu_ticks;
static uint32_t ddr_cpu_ab;                     /* DPX item 4: the AB field last sent (USB's) */
static uint32_t ddr_cpu_at[12];                 /* ticks at each DDR level wanted by the CPUs ([0]: none) */

static uint32_t
ddr_cpu_map(const struct ddr_row *m, unsigned n, uint32_t mhz)
{
	uint32_t ddr = 0;

	for (unsigned i = 0; i < n; i++) {
		if (mhz >= m[i].cpu_mhz) {
			ddr = m[i].ddr_mhz;
		}
	}
	return ddr;
}

static void
ddr_cpu_tick(uint32_t mhz0, uint32_t mhz1, bool disp, uint32_t *lines)
{
	const uint32_t a = ddr_cpu_map(ddr_map0, sizeof(ddr_map0) / sizeof(ddr_map0[0]), mhz0);
	const uint32_t b = ddr_cpu_map(ddr_map1, sizeof(ddr_map1) / sizeof(ddr_map1[0]), mhz1);
	uint32_t ddr = a > b ? a : b, kbps, cmd, slot = 0;
	const uint32_t floor = ddr_disp_floor();
	const bool lit = disp && (!native_legacy_display_dark() || hakios_iceland_dp_lit());
	int r;

	if (hakios_ui_swap_at == 0 && !ddr_boot_replaced) {
		return;                         /* the boot chain's vote stands until the first SwapEnd */
	}
	if (ddr <= ddr_levels[0]) {
		ddr = 0;                        /* DDR's floor: no vote of the CPUs */
	}
	for (unsigned i = 1; ddr != 0 && i < 11; i++) {
		if (ddr_levels[i] == ddr) {
			slot = i + 1;
		}
	}
	ddr_cpu_at[slot]++;
	kbps = (uint32_t)((uint64_t)ddr * 15625 / 4);   /* MHz x 3906.25 kB/s, as our GPU table */
	if (lit && kbps < floor) {
		kbps = floor;
	}
	const uint32_t usb = hakios_iceland_usb_ddr_ib_kbps, ab = ddr_usb_ab();
	if (kbps < usb) {
		kbps = usb;                     /* DPX item 4: the USB host role's peak (iceusbh_ddr) */
	}
	kbps = ddr_gpu_floor(kbps, lit);        /* GAIN8 item 7: the GPU's slumber floor (icegpu_slumber), while lit */
	if (++ddr_cpu_ticks % 500 == 0) {               /* every 10 s at the 20 ms tick */
		char s[160];
		size_t u = 0;

		for (unsigned i = 0; i < 12; i++) {
			if (ddr_cpu_at[i] != 0 && u < sizeof(s)) {
				u += (size_t)snprintf(s + u, sizeof(s) - u, " %u:%u%%", i == 0 ? 0u : (uint32_t)ddr_levels[i - 1],
				    ddr_cpu_at[i] * 100 / 500);
			}
		}
		icequiet_stat(say, "ddr: cpu: 10 s (DDR MHz wanted by the CPUs: share; 0 = none):%s; %u changes, %u failed\n", s,
		    ddr_cpu_changes, ddr_cpu_failed);
		bzero(ddr_cpu_at, sizeof(ddr_cpu_at));
	}
	if (kbps == ddr_cpu_kbps && ab == ddr_cpu_ab) {
		ddr_cpu_down = 0;
		return;
	}
	if (ddr_cpu_kbps != UINT32_MAX && kbps < ddr_cpu_kbps && ab == ddr_cpu_ab && ++ddr_cpu_down < 3) {
		return;                         /* down only after 3 ticks that want less (bwmon 5a2ad33e) */
	}
	ddr_cpu_down = 0;
	cmd = kbps != 0 ? (1u << 30 | 1u << 29 | ab | (ddr_cmd(kbps) & 0x3fffu)) : 1u << 30;
	r = hakios_iceland_rpmh_bcm_cmd("MC0", cmd);
	ddr_cpu_changes++;
	ddr_cpu_failed += r != 0;
	if ((*lines)++ < 64) {
		say("ddr: cpu: d0 %u MHz d1 %u MHz -> DDR %u MHz%s: MC0 %#x (%u kB/s%s%s): %d\n", mhz0, mhz1, ddr,
		    ddr == 0 ? " (none)" : "", cmd, kbps, lit && kbps == floor ? ", the display floor" :
		    kbps == 0 ? ", released" : "", ab ? ", USB host AB (iceusbh_ddr)" : "", r);
	}
	ddr_cpu_kbps = kbps;                    /* (a failure is not retried every tick: the line says it failed) */
	ddr_cpu_ab = ab;
	ddr_disp_kbps = r == 0 ? kbps : 0;      /* GAIN8 item 7: MC0's IB last sent (ddr_gpu_floor_ack) */
}
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern boolean_t pmap_valid_page(ppnum_t pn);
extern processor_t thread_bind(processor_t processor);
extern processor_t cpu_to_processor(int cpu);
extern unsigned int ml_get_cpu_count(void);
extern wait_result_t thread_block(thread_continue_t continuation);

#define PDP0_MBOX_TX_PHYS       0x19980000UL    /* pdp0_mbox reg[1] = tx_base (Linux: rx_base is reg[0], 0x17610000) */
#define PDP0_DOORBELL_CH0       (0x100 + 0x4)   /* APSS_CPUCP_TX_MBOX_CMD(0) + APSS_CPUCP_MBOX_CMD_OFF */
#define PDP_SRAM_PHYS           0x81f08000UL    /* sram@81f08000 (0x200 bytes) */
#define PDP_TX_OFF              0x100u          /* pdp_tx: scp-sram-section@100, 0x80 bytes */
#define PDP_TX_SIZE             0x80u
#define SCMI_PERF               0x13u
#define LEVELS_MAX              40u

static vm_offset_t mbox, sram, shmem;
static uint32_t token;

static inline uint32_t
rd(vm_offset_t a)
{
	return *(volatile uint32_t *)a;
}

static inline void
wr(vm_offset_t a, uint32_t v)
{
	*(volatile uint32_t *)a = v;
}

/*
 * One SCMI command, polled. Shared memory (arm,scmi-shmem): channel status +4 (bit 0 free, bit 1 error), flags +0x10,
 * length +0x14, message header +0x18, payload +0x1c. Only icecpu's thread ever calls this: commands never overlap.
 * Returns 0, -1 (the channel never came free), -2 (no answer), -3 (channel error).
 */
static int
scmi(uint32_t proto, uint32_t msg, const uint32_t *in, uint32_t nin, uint32_t *out, uint32_t maxout, uint32_t *nout)
{
	uint64_t deadline;
	uint32_t t, len, words;

	*nout = 0;
	if (4 + nin * 4 > PDP_TX_SIZE - 0x18) {
		return -3;
	}
	clock_interval_to_deadline(30, NSEC_PER_MSEC, &deadline);
	while (!(rd(shmem + 4) & 1)) {
		if (mach_absolute_time() > deadline) {
			return -1;
		}
	}
	t = (++token) & 0x3ff;
	wr(shmem + 4, 0);
	wr(shmem + 0x10, 0);
	wr(shmem + 0x14, 4 + nin * 4);
	wr(shmem + 0x18, (msg & 0xff) | (proto & 0xff) << 10 | t << 18);
	for (uint32_t i = 0; i < nin; i++) {
		wr(shmem + 0x1c + i * 4, in[i]);
	}
	__builtin_arm_dsb(0xf);
	/* the doorbell: Linux writes the register's upper word (+4); the dada port's transport for the same mailbox type
	 * wrote both words, upper first. Both here. */
	wr(mbox + PDP0_DOORBELL_CH0, t | 1);
	clock_interval_to_deadline(50, NSEC_PER_MSEC, &deadline);
	for (;;) {
		uint32_t st = rd(shmem + 4);

		if ((st & 3) && ((rd(shmem + 0x18) >> 18) & 0x3ff) == t) {
			if (st & 2) {
				return -3;
			}
			break;
		}
		if (mach_absolute_time() > deadline) {
			return -2;
		}
	}
	len = rd(shmem + 0x14);
	words = len >= 4 ? (len - 4) / 4 : 0;
	words = MIN(words, (PDP_TX_SIZE - 0x1c) / 4);
	for (uint32_t i = 0; i < words && i < maxout; i++) {
		out[i] = rd(shmem + 0x1c + i * 4);
	}
	*nout = MIN(words, maxout);
	return 0;
}

static uint32_t
clock_here_mhz(void)
{
	uint64_t span, start, now, x = 1, rounds = 0, ns;

	nanoseconds_to_absolutetime(10 * NSEC_PER_MSEC, &span);
	start = mach_absolute_time();
	do {
		for (int i = 0; i < 1000; i++) {
			__asm__ volatile ("add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
                                          "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
                                          "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n"
                                          "add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n add %0, %0, #1\n" : "+r"(x));
		}
		rounds += 1000;
		now = mach_absolute_time();
	} while (now - start < span);
	absolutetime_to_nanoseconds(now - start, &ns);
	return ns ? (uint32_t)(rounds * 16 * 1000 / ns) : 0;
}

/* the clock of every running CPU (only those: a bind to a CPU that is not running would wait for ever) */
static void
clocks(const char *when)
{
	char line[200];
	int at = 0;

	for (unsigned c = 0; c < (unsigned)ml_get_cpu_count() && c < 8; c++) {
		processor_t p = cpu_to_processor((int)c);
		uint32_t mhz = 0;

		if (p != PROCESSOR_NULL) {
			thread_bind(p);
			thread_block(THREAD_CONTINUE_NULL);
			mhz = clock_here_mhz();
			thread_bind(PROCESSOR_NULL);
			thread_block(THREAD_CONTINUE_NULL);
		}
		at += snprintf(line + at, sizeof(line) - (size_t)at, " cpu%u %u", c, mhz);
	}
	line[at] = 0;
	say("%s: MHz (dependent adds, about the clock):%s\n", when, line);
}

/* the LEVEL_SET fast channels the firmware describes (icecpu=4 uses them only when they are the known ones) */
static uint32_t fc_chan[DOMAINS_MAX], fc_db[DOMAINS_MAX], fc_db_set[DOMAINS_MAX];
static const uint32_t fc_known_chan[DOMAINS_MAX] = { 0x19980118, 0x1a980118 };  /* pdp0 / pdp1 TX, channel 3 cmd word */
static const uint32_t fc_known_db[DOMAINS_MAX] = { 0x1998011c, 0x1a98011c };    /* ... its doorbell (+4), 32-bit */

static struct {
	uint32_t levels, sustained_khz, top_sustained;
	uint32_t level[LEVELS_MAX];     /* what LEVEL_SET / LEVEL_GET use: the level index in level indexing mode */
	uint32_t khz[LEVELS_MAX];       /* its indicative frequency (protocol >= 4), else the level value itself */
} dom[DOMAINS_MAX];

/* WS1 (01 Dec): the level the governor last set for domain D, in MHz (0 while it does not run); read only, any context */
uint32_t
hakios_iceland_gov_mhz(uint32_t d)
{
	if (!gov_running || d >= DOMAINS_MAX) {
		return 0;
	}
	const uint32_t l = gov_level[d];

	return l < LEVELS_MAX ? dom[d].khz[l] / 1000 : 0;
}

/* ---- the governor (icecpu=5) ---------------------------------------------------------------------------------- */

extern uint64_t hakios_cpu_idle_mach(int cpu);  /* osfmk/arm64/hakios_cpu_idle.c: the scheduler's idle time of a CPU */
extern uint32_t hakios_pelt_on;                 /* KIT3 G4 (osfmk/arm64/hakios_cpu_idle.c, icecpu_pelt=1) */
extern uint64_t hakios_pelt_switches;
extern uint32_t hakios_pelt_sample(unsigned cpu, uint64_t now);
extern bool hakios_pelt_start(void);
extern int hakios_cpu_cluster(int cpu);         /* ... its MPIDR Aff2: 0 = cpu0-5 (domain 0), 1 = the prime pair (1) */

/* The CPU temperature sensors, from the Pad's DT (thermal zones cpu-0-N-0/1 on tsens1, cpu-1-N-0/1 on tsens3; reg[0] =
 * TM per Linux's tsens.c): sensor n's last reading at TM + 0xa0 + 4n, bits 0-11 signed tenths of a degree, bit 21 valid. */
static const struct {
	uint32_t tm, first, count, domain;
} ice_tsens[] = {
	{ 0x0c22a000u, 0, 12, 0 },              /* tsens1: cpu-0-0-0 .. cpu-0-5-1 */
	{ 0x0c22c000u, 0, 4, 1 },               /* tsens3: cpu-1-0-0 .. cpu-1-1-1 */
};
/*
 * G3: the thermal ceiling, after lenzhang's PianoThermal (package/PianoThermal/{Cluster.h,Governor.h,PianoThermal.cpp},
 * github.com/lenzhang/UniXNU-xiaomipad8pro, 4185c0f): 90 C to limit, releasing under 85 C, and the climb back one
 * level a second (theirs: riseMs 1000), not one a 100 ms check. CPUSCALE2 W4: CAPSTART (90 C, was HOT_DECI)
 * is not a trip of this board's DT and must not be read as one. Every CPU thermal zone in the flat DT has
 * exactly the same trips -- passive 105000 mC (alert0, hysteresis 5000), 112000 (alert1, 4000), 114000
 * (alert2, 6000), hot 120000, critical 125000 (e.g. cpu-0-0-0 :8199-8229, cpu-1-0-0 :9096-9127; verified
 * for all 16 cpu zones) -- and no 90 C or 95 C CPU trip exists anywhere (95000 mC occurs only in the PMIC
 * pmh0101/pmih0108 zones, :10022-10208). The 90 C start is kept for its code role, as a stated policy
 * margin 15 C under the DT's first passive trip (alert0 105 C), not mapped onto that premise: it is
 * where the base cap starts down two levels a check, where trips' rising-burst step starts, the top of
 * icecpu_ceil's predictive band, and mTPL's moderate trip. The in-tree burst evidence (the w5-thermal
 * block below: ~20 C/s rises at top levels, 99.6 C peaks under 400 ms that 2 s lines never showed) is
 * why braking starts before alert0 -- at 20 C/s a 100 ms check is 2 C of overshoot, and a cap that only
 * started at 105 C would meet the DT's first stage still at the top after a fast burst. Raising the
 * start toward 105 C is a sustained-load A/B on the tablet (cpuscale REPORT R10; lenzhang's 95 C on
 * SM8750 against the same 105 C stock passive), owed there, not a DT constant to code here. CPUSCALE2
 * R2/W3: TOO_HOT is now the board
 * DT's own last passive CPU trip, alert2 at 114000 mC (kaanapali-oneplus-iceland.flat.dts cpu-0-0-0-alert2
 * :8225-8229 and cpu-1-0-0-alert2 :9122-9127, hysteresis 6000), whose cooling state is the maximum state
 * (0x1b on d0, :8246-8247; 0x1c on d1, :9143-9144) -- i.e. the lowest SCMI level. It was 110 C (the lenzhang
 * shape this block cites), a cliff 2 C before the DT's 112 C state-14 stage and 4 C before its lowest
 * stage, so between 110 and 114 C we ran at the lowest level while the DT (and our own trips code below,
 * which stages 112 -> state 14, 114 -> lowest) is still staged. The DT's hot trip stays 120 C
 * (:8199-8203) and critical 125 C (:8205-8209), both above this; ice_shutdown's 120 C is untouched.
 * Boot-arg, as the rest of this file's: icecpu_toohot=D in tenths of a degree (default 1140); refused unless
 * above the hot limit and at most 2000.
 */
#define CAPSTART_DECI   900                     /* above: the cap goes down 2 levels a check (W4: policy margin, not a DT trip) */
#define TOO_HOT_DECI    1140                    /* above: straight to the lowest level (DT alert2, CPUSCALE2 R2) */
#define COOL_DECI       850                     /* below: the cap comes back 1 level a second */

static vm_offset_t tsens_tm[2], fc_page[DOMAINS_MAX];

/*
 * w3-power, for iokit/Kernel/HakiosIcelandThermalLevel.cpp (thermal-level=1): each domain's hottest CPU sensor at the governor's
 * last 100 ms check, in tenths of a degree; -1000 before the first check, for a domain without a reading, and without the governor.
 */
static volatile int32_t temp_now_deci[DOMAINS_MAX] = { -1000, -1000 };

int32_t hakios_iceland_cpu_temp_deci(unsigned domain);
int32_t
hakios_iceland_cpu_temp_deci(unsigned domain)
{
	return domain < DOMAINS_MAX ? temp_now_deci[domain] : -1000;
}
/* CHK TH1 (HakiosIcelandThermalLevel.cpp, icetherm_stale=1): how many readings the governor has stored (fresh or not) */
static volatile uint32_t temp_checks;
uint32_t hakios_iceland_cpu_temp_checks(void);
uint32_t
hakios_iceland_cpu_temp_checks(void)
{
	return temp_checks;
}
extern int hakios_iceland_thermal_level_publish(void);

/*
 * S17 E16-03 (icetsens_sysctl, code default 1; =0 the values answer ENOENT): the temperatures the governor already reads, as
 * read-only sysctls (never written, no register read here): hw.iceland.tsens_d0_deci / tsens_d1_deci (each CPU domain's hottest
 * core sensor), tsens_soc_deci (the rest of the SoC: the cache and QMX groups), tsens_hottest_deci (the hottest of the three,
 * the die level the pressure step uses), battery_deci (the gauge, read every 5 s). Tenths of a degree C; -1000 = no reading yet.
 * Method: ios-hyper thermal.c hw.thermal.hottest (no licence on those files: method only, nothing copied).
 */
static volatile int32_t tsens_hot_pub = -1000, tsens_soc_pub = -1000, tsens_batt_pub = -1000;
static volatile bool tsens_sysctl_on;

SYSCTL_NODE(_hw, OID_AUTO, iceland, CTLFLAG_RD | CTLFLAG_LOCKED, 0,"iceland platform values");

static int
sysctl_ice_tsens SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1)
	int32_t v;

	if (!tsens_sysctl_on) {
		return ENOENT;
	}
	switch (arg2) {
	case 0:
		v = tsens_hot_pub;
		break;
	case 1:
		v = temp_now_deci[0];
		break;
	case 2:
		v = temp_now_deci[1];
		break;
	case 3:
		v = tsens_soc_pub;
		break;
	default:
		v = tsens_batt_pub;
		break;
	}
	return SYSCTL_OUT(req, &v, sizeof(v));
}
SYSCTL_PROC(_hw_iceland, OID_AUTO, tsens_hottest_deci, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_ice_tsens, "I",
    "hottest die sensor, tenths of a degree C, -1000 none");
SYSCTL_PROC(_hw_iceland, OID_AUTO, tsens_d0_deci, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 1, sysctl_ice_tsens, "I",
    "CPU domain 0 hottest core sensor, tenths of a degree C");
SYSCTL_PROC(_hw_iceland, OID_AUTO, tsens_d1_deci, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 2, sysctl_ice_tsens, "I",
    "CPU domain 1 hottest core sensor, tenths of a degree C");
SYSCTL_PROC(_hw_iceland, OID_AUTO, tsens_soc_deci, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 3, sysctl_ice_tsens, "I",
    "rest of the SoC (cache and QMX groups) hottest sensor, tenths of a degree C");
SYSCTL_PROC(_hw_iceland, OID_AUTO, battery_deci, CTLTYPE_INT | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 4, sysctl_ice_tsens, "I",
    "battery gauge temperature, tenths of a degree C, -1000 none");

/*
 * w4-perf: the pressure level, on the target's trip table (scratchpad TARGET.md): moderate at 90 C die (released under
 * 85) or 41 C shell (39), heavy at 105 C (100) or 45 C (43), trapping at 112 C or 51 C (49). A level is left only when
 * the reading is under its falling threshold, as iokit/Kernel/HakiosIcelandThermalLevel.cpp's crossed / hysteresis loop
 * does. The die input is the hottest of the two CPU domains' last readings and the rest of the SoC's sensors
 * (hakios_iceland_tsens_soc_deci), tenths of a degree C, -1000 none; the shell input is the battery gauge's temperature
 * for now (whole degrees C, -273 when there is no reading, and only while the battery driver runs: icebatt=4 or more),
 * not the skin thermistor. Always computed, cheap, and nothing acts on it by itself: ice_floor_yield=1 does.
 */
extern int redwood_battery_temperature(void);    /* bsd/dev/redwood_battery.c: the battery's temperature in C, -273: none */
extern int32_t hakios_iceland_skin_deci(unsigned which); /* bsd/dev/hakios_iceland_buttons.c: 0 skin, 1 board, 3 wlan; -1000 */
static volatile uint32_t ice_die_level, ice_shell_level;
static bool die_rise_armed;             /* INST17R6 F-071: the die's first read at level 1's trip, waiting for the second */
static uint32_t die_spikes;
static const int32_t ice_die_trip[3] = { 900, 1050, 1120 }, ice_die_hyst[3] = { 50, 50, 40 };
static const int32_t ice_shell_trip[3] = { 410, 450, 510 }, ice_shell_hyst[3] = { 20, 20, 20 };

/* the level a reading is at, given the level before it: a trip already crossed is left under its falling threshold */
static uint32_t
pressure_step(int32_t deci, uint32_t level, const int32_t *trip, const int32_t *hyst)
{
	uint32_t crossed = 0;

	if (deci > -1000) {
		for (uint32_t t = 0; t < 3; t++) {
			const int32_t at = level > t ? trip[t] - hyst[t] : trip[t];

			if (deci < at) {
				break;
			}
			crossed = t + 1;
		}
	}
	return crossed;
}

uint32_t hakios_iceland_pressure(void);
uint32_t
hakios_iceland_pressure(void)
{
	return ice_die_level > ice_shell_level ? ice_die_level : ice_shell_level;
}

uint32_t hakios_iceland_shell_level(void);
uint32_t
hakios_iceland_shell_level(void)
{
	return ice_shell_level;
}

static int32_t
domain_temp(uint32_t d)
{
	int32_t hottest = -1000;

	for (uint32_t t = 0; t < 2; t++) {
		if (ice_tsens[t].domain != d || !tsens_tm[t]) {
			continue;
		}
		for (uint32_t i = 0; i < ice_tsens[t].count; i++) {
			uint32_t v = rd(tsens_tm[t] + 0xa0 + 4 * (ice_tsens[t].first + i));
			int32_t deci = (int32_t)((v & 0xfff) << 20) >> 20;

			if ((v & (1u << 21)) && deci > hottest) {
				hottest = deci;
			}
		}
	}
	return hottest;
}

/*
 * w4-perf, boot-arg icecpu_trips=1: a domain's temperature with the CPU sub-system's other zones, the cluster's cache and
 * its QMX (the Pad's thermal-zones: cpullc-0-0/1 and qmx-0-0..2 on tsens0 for cpu0-5, cpullc-1-0/1 and qmx-1-0..4 on
 * tsens2 for the prime pair). The governor used to look at the cores alone, so the cache ran hot unseen; -1000 (no
 * mapping, no valid reading) loses the maximum by itself. bsd/dev/hakios_iceland_tsens.c reads them.
 */
static int32_t
domain_temp_max(uint32_t d)
{
	int32_t hottest = domain_temp(d);
	uint32_t groups[2];

	if (d == 0) {
		groups[0] = ICETSENS_LLC0;
		groups[1] = ICETSENS_QMX0;
	} else if (d == 1) {
		groups[0] = ICETSENS_LLC1;
		groups[1] = ICETSENS_QMX1;
	} else {
		return hottest;                 /* (the Pad has two domains; nothing else has a cache or QMX of its own) */
	}
	for (uint32_t i = 0; i < 2; i++) {
		const int32_t t = hakios_iceland_tsens_group_deci(groups[i]);

		if (t > hottest) {
			hottest = t;
		}
	}
	return hottest;
}

static void
fc_set(uint32_t d, uint32_t l)
{
	wr(fc_page[d] + (fc_chan[d] & 0xfff), dom[d].level[l]);
	__builtin_arm_dsb(0xf);
	wr(fc_page[d] + (fc_db[d] & 0xfff), fc_db_set[d]);
}

/*
 * w4-perf, boot-arg ice_shutdown=1 (default off, with the governor): Linux powers the tablet off at its critical trips
 * (125 C die, 70 C skin); this kernel had no such trip. 120 C is Linux's hot trip, taken as ours; five ticks in a row
 * (100 ms) because single-tick spikes are real on this die (runs/w4-perf-2b-trips-yield/20261116-093226: the 99.6 C
 * spike lasted under 170 ms). It adds a limit and removes none. Without the governor (no SCMI answer) there is no trip.
 *
 * The way off is the kernel's own: PE_halt_restart(kPEHaltCPU), as iokit/Kernel/IOPlatformExpert.cpp's halt path calls
 * it -- osfmk/arm64/psci_halt.c registered psci_halt_restart, which sends PSCI SYSTEM_OFF (0x84000008) over the conduit
 * the device tree names ("smc" on the tablet). It does not return; when no handler is set the levels stay at the lowest
 * and the caller keeps both caps at 0 for the rest of the run.
 */
static void
shutdown_off(uint32_t domains, bool battery, int32_t deci, int battery_c)
{
	for (uint32_t d = 0; d < domains; d++) {
		fc_set(d, 0);                           /* the lowest level first: the caps are moot below it */
		gov_level[d] = 0;
	}
	if (battery) {
		say("shutdown: battery %d C on two readings in a row: powering off\n", battery_c);
	} else {
		const int32_t a = deci < 0 ? -deci : deci;

		say("shutdown: die %d.%d C on 5 ticks in a row: powering off\n", deci / 10, a % 10);
	}
	say("shutdown: levels set to the lowest; PSCI power off in 300 ms\n");
	delay_for_interval(300, NSEC_PER_MSEC);
	if (PE_halt_restart == NULL) {
		say("shutdown: no power-off hook: levels stay at the lowest\n");
		return;
	}
	(void)(*PE_halt_restart)(kPEHaltCPU);
}                                               /* (SYSTEM_OFF: only a refusal comes back) */

static volatile int load_cpu = -1;              /* icecpuload: the CPU the test load spins on, -1 none */

static void
load_thread(void *arg __unused, wait_result_t w __unused)
{
	int cpus = (int)ml_get_cpu_count(), prime = -1;

	for (int c = 0; c < cpus; c++) {
		if (hakios_cpu_cluster(c) == 1 && prime < 0) {
			prime = c;
		}
	}
	delay_for_interval(5000, NSEC_PER_MSEC);
	for (int phase = 0; phase < 2; phase++) {
		int c = phase == 0 ? prime : 0;
		uint64_t end;

		if (c < 0) {
			continue;
		}
		thread_bind(cpu_to_processor(c));
		thread_block(THREAD_CONTINUE_NULL);
		load_cpu = c;
		say("test load: spinning on cpu%d for 5 s\n", c);
		clock_interval_to_deadline(5000, NSEC_PER_MSEC, &end);
		while (mach_absolute_time() < end) {
			__asm__ volatile ("" ::: "memory");
		}
		load_cpu = -1;
		thread_bind(PROCESSOR_NULL);
		thread_block(THREAD_CONTINUE_NULL);
		say("test load: cpu%d idle again\n", c);
		delay_for_interval(3000, NSEC_PER_MSEC);
	}
}

/*
 * w3-power: the default headroom, 167 % (was 125). The target clock is khz x busy x head / 100 of the busiest core's 20 ms
 * window, so a domain settles where busy = 100 / head: 80 % with 125, 60 % with 167. At level 0 (384 MHz) the step up came
 * only above 80 % busy, so the idle desktop's work (50-65 % of a core at 384 MHz in w2-teardown-3 and w2-stack-2, already at
 * 39-58 s before the desktop) ran stretched about 9x at the lowest clock; with 167 it steps up above 60 %. The thermal caps,
 * the four-window rule for going down and icecpu_head=P (100..400) are unchanged.
 *
 * merge6: back to 125 for now. 167 was never measured on the tablet, and icecpu_floor0=20 (built in on macOS,
 * pexpert/arm/pe_builtin_args.c) already lifts domain 0 while the window server draws. icecpu_head=167 asks for it.
 */
#define HEAD_DEFAULT    125

/*
 * w5-thermal, boot-arg icecpu_gears=1 (and icethermal=2): stock OxygenOS's 20 shell-temperature gears (horae
 * thermal_status_model + Battery.apk's globalPolicy), entered at 27 C and left 2 C lower, with a cap a cluster from gear 3.
 * Until the Pad's skin thermistors are read the shell input is stock's own fallback: the battery's temperature + 2.0 C
 * (stock's bat_bias). kHz / 100 in a plain static uint16_t table (0 = no cap for the gear),
 * the thresholds in plain statics too: __TEXT has little room and these are data.
 */
#define GEARS           20
static uint8_t gear_enter[GEARS] = { 27, 29, 31, 33, 35, 37, 39, 40, 41, 43, 45, 47, 49, 51, 53, 55, 57, 59, 61, 63 };
static uint8_t gear_leave[GEARS] = { 25, 27, 29, 31, 33, 35, 37, 39, 40, 41, 43, 45, 47, 49, 51, 53, 55, 57, 59, 61 };
static uint16_t gear_khz[DOMAINS_MAX][GEARS] = {
	/* cluster 0: 2361.6, 2361.6, 2227.2, 1996.8, 1996.8, 1785.6, 1555.2, 1324.8, 1324.8, 1113.6, then 998.4 MHz */
	{ 0, 0, 0, 23616, 23616, 22272, 19968, 19968, 17856, 15552, 13248, 13248, 11136, 9984, 9984, 9984, 9984, 9984,
	    9984, 9984 },
	/* the prime pair: 1862.4, then 1632.0, 1497.6, 1267.2, 1382.4, 1017.6, then 883.2 MHz */
	{ 0, 0, 0, 18624, 16320, 16320, 16320, 16320, 14976, 12672, 13824, 10176, 10176, 8832, 8832, 8832, 8832, 8832,
	    8832, 8832 },
};

/* the gear a shell reading (tenths of a degree C) puts the tablet in: up at enter[gear + 1], down under leave[gear] */
static int
gears_step(int gear, int32_t shell_deci)
{
	while (gear < (int)GEARS - 1 && shell_deci >= (int32_t)gear_enter[gear + 1] * 10) {
		gear++;
	}
	while (gear >= 0 && shell_deci < (int32_t)gear_leave[gear] * 10) {
		gear--;
	}
	return gear;
}

/*
 * P123-51 (23 Dec 2026), boot-arg icecpu_gearoff=N (0..4; built in 0 = off): the gear whose caps apply is N lower than the shell's. The table
 * above is the maker's for an ordinary program in his normal mode, and it starts early: from a battery of 31 C the prime pair may run at
 * 1862 of 4396 MHz, from 33 C at 1632, and macOS is told a critical heat level (10). 11 of our 108 stored test starts with a gear line
 * came that far, each under a long hardware video load, 5 to 9 minutes after the start. The maker's own
 * high-performance mode takes 4 off the gear (racing_mode_item -4 beside normal_mode_item 0), which moves the caps up by 6 to 8 C: the first
 * comes at 40 C shell, a battery of 38 C, not 31. So 4 is the most this word takes; nothing here goes past his table.
 * What stays as it is: from his safety gear on (high_temp_safety_level_item 15, 55 C) no offset counts, as in his software; in macOS's Low
 * Power Mode none either; the pressure levels for macOS and the graphics chip's limits follow the shell's true gear; the chip's own trips
 * at 90, 105, 112 and 114 C and the power-off know nothing of gears.
 * The numbers: this tablet's own sys_thermal_control_config.xml, as our Linux has them (iceland-thermal, GPL: the maker's numbers only).
 */
#define GEAR_SAFETY     15
static int
gears_eff(int gear, uint32_t off)
{
	return gear >= GEAR_SAFETY ? gear : gear - (int)off;
}

/* the highest level of d at or under the gear's cap (level 0 when even that is over it); top when the gear has no cap */
static uint32_t
gears_level(uint32_t d, int gear, uint32_t top)
{
	uint32_t level = 0;

	if (gear < 3 || d >= DOMAINS_MAX || gear_khz[d][gear] == 0) {
		return top;
	}
	for (uint32_t l = 0; l <= top && l < LEVELS_MAX; l++) {
		if (dom[d].khz[l] <= (uint32_t)gear_khz[d][gear] * 100u) {
			level = l;
		}
	}
	return level;
}

/* a temperature in tenths of a degree C as "99.6" (the sign once, the fraction absolute, as the rest of the file does it) */
static const char *
deci_str(char *buf, size_t size, int32_t deci)
{
	const int32_t a = deci < 0 ? -deci : deci;

	if (deci <= -1000) {
		return "-";                     /* no reading */
	}
	snprintf(buf, size, "%s%d.%d", deci < 0 ? "-" : "", a / 10, a % 10);
	return buf;
}

/*
 * P123-53 (23 Dec 2026), for tests: what the clocks did, and the rules that may change while the system runs, so that one start can
 * compare them (A B B A) instead of one start for each value.
 *   kern.icecpu_stat (read only, always): since the governor's start; the order of its figures is at the sysctl below. Two reads around
 *             a piece of work give the mean clock of each domain and which limit held it how long. No log line is needed for it.
 *   kern.icecpu_floor1 and its neighbours: the value in force. icecpu_fixtest=1 on a test's line lets any user write them (as
 *             icegpu_fixtest=1 does for kern.icegpu_fixmhz), the governor takes them at its next tick; without the word every write is
 *             refused, on an install they can only be read. Every value stays inside what the word of the same name accepts.
 */
enum { KN_FLOOR1, KN_STARTCAP, KN_CEIL, KN_GEAROFF, KN_SHELL, KNOBS };
static const char *const knob_name[KNOBS] = { "floor1", "startcap", "ceil", "gearoff", "shell_test" };
static volatile uint32_t knob[KNOBS];
static uint32_t fixtest;                        /* icecpu_fixtest */

/* the lowest limit: the thermal cap, the look-ahead ceiling, the maker's gear, the start cap */
enum { BY_NONE, BY_CAP, BY_CEIL, BY_GEAR, BY_START, BY_OTHER, BY_COUNT };
static struct clk_stat {
	uint64_t since;                 /* when the level was set, 0 while it is being changed (the reader takes another look) */
	uint64_t mhz_abs;               /* the clock's integral up to then, MHz x mach time */
	uint64_t lim_abs[BY_COUNT];     /* time at a limit under the top level, by the limit */
	uint32_t moves, cuts;           /* level changes; those down because a limit fell below the level */
} clk[DOMAINS_MAX];
static uint64_t clk_start;

/* every level the governor sets while it runs */
static void
gov_set(uint32_t d, uint32_t l)
{
	const uint64_t now = mach_absolute_time(), since = clk[d].since;

	fc_set(d, l);
	__atomic_store_n(&clk[d].since, 0, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);
	clk[d].mhz_abs += (now - since) * (dom[d].khz[gov_level[d]] / 1000);
	clk[d].moves++;
	gov_level[d] = l;
	__atomic_store_n(&clk[d].since, now, __ATOMIC_RELEASE);
}

/* domain d's clock integral up to NOW, MHz x mach time; 0: no such domain, or never a steady look (thread context: it may sleep) */
static uint64_t
clk_integral(uint32_t d, uint64_t now)
{
	for (uint32_t looks = 1; dom[d].levels != 0 && looks <= 20000; looks++) {
		const uint64_t since = __atomic_load_n(&clk[d].since, __ATOMIC_ACQUIRE), sum = clk[d].mhz_abs;
		const uint32_t l = gov_level[d];

		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		if (since != 0 && since == __atomic_load_n(&clk[d].since, __ATOMIC_RELAXED)) {
			return sum + (now > since ? (now - since) * (dom[d].khz[l] / 1000) : 0);
		}
		if (looks % 1000 == 0) {
			delay_for_interval(1, NSEC_PER_MSEC);   /* the governor was interrupted in the middle of a change */
		}
	}
	return 0;
}

/* mach time in ms (by a division alone: a clock's integral is a few thousand times larger than a time) */
static uint64_t
abs_ms(uint64_t t)
{
	uint64_t ms = 0;

	nanoseconds_to_absolutetime(NSEC_PER_MSEC, &ms);
	return ms != 0 ? t / ms : 0;
}

static int
sysctl_icecpu_stat SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const uint64_t now = mach_absolute_time();
	char line[320];
	size_t at;

	if (clk_start == 0) {
		return ENOENT;                          /* no governor here (icecpu=0, no SCMI answer) */
	}
	at = (size_t)snprintf(line, sizeof(line), "ms %llu", abs_ms(now - clk_start));
	for (uint32_t d = 0; d < DOMAINS_MAX && at < sizeof(line); d++) {
		const struct clk_stat *c = &clk[d];

		at += (size_t)snprintf(line + at, sizeof(line) - at, " d%u %llu %llu %llu %llu %llu %llu %u %u %u", d,
		    abs_ms(clk_integral(d, now)), abs_ms(c->lim_abs[BY_CAP]), abs_ms(c->lim_abs[BY_CEIL]), abs_ms(c->lim_abs[BY_GEAR]),
		    abs_ms(c->lim_abs[BY_START]), abs_ms(c->lim_abs[BY_OTHER]), c->moves, c->cuts, gov_level[d]);
	}
	return SYSCTL_OUT(req, line, strlen(line) + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, icecpu_stat, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_icecpu_stat, "A",
    "ms; per domain: MHz x ms, ms at the cap, ceiling, gear, start cap, other limit; changes, cuts, level");

/*
 * P123-55 (23 Dec 2026): the start, second by second, kept without a log line: kern.icecpu_start (read only, always). First the uptime at
 * which the governor began and the first picture came (0: none yet), then icecpu_startcap and icecpu_ceil as the start had them; then a
 * row for each of the first 48 s (the boost ends at 45): second, the two domains' mean MHz, the hottest core in tenths of a degree C,
 * and how often a limit took the level down in each domain.
 */
#define START_ROWS      48u
static struct start_row {
	uint16_t mhz[DOMAINS_MAX];
	int16_t peak;
	uint8_t cuts[DOMAINS_MAX];
} start_rows[START_ROWS];
static uint64_t start_pic;
static uint32_t start_words[2];

/* at the end of each tick until false: the last row is written and the first picture has come */
static bool
start_note(uint64_t now, int32_t hottest)
{
	static uint64_t at, sum[DOMAINS_MAX];
	static uint32_t sec, cuts[DOMAINS_MAX];
	static int32_t peak = -1000;
	const uint32_t s = (uint32_t)(abs_ms(now) / 1000);

	if (start_pic == 0) {
		start_pic = hakios_ui_swap_at;
	}
	peak = hottest > peak ? hottest : peak;
	if (at != 0 && s == sec) {
		return true;
	}
	for (uint32_t d = 0; d < DOMAINS_MAX; d++) {
		const uint64_t all = clk_integral(d, now);
		const uint32_t n = clk[d].cuts - cuts[d];

		if (at != 0 && sec < START_ROWS) {
			start_rows[sec].mhz[d] = (uint16_t)((all - sum[d]) / (now - at));
			start_rows[sec].cuts[d] = (uint8_t)MIN(n, 255u);
			start_rows[sec].peak = (int16_t)peak;
		}
		sum[d] = all;
		cuts[d] += n;
	}
	at = now;
	sec = s;
	peak = -1000;
	return s < START_ROWS || start_pic == 0;
}

static int
sysctl_icecpu_start SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char line[80];
	int error;

	if (clk_start == 0) {
		return ENOENT;
	}
	snprintf(line, sizeof(line), "gov_ms %llu pic_ms %llu cap %u ceil %u", abs_ms(clk_start), abs_ms(start_pic), start_words[0], start_words[1]);
	error = SYSCTL_OUT(req, line, strlen(line));
	for (uint32_t s = 0; s < START_ROWS && error == 0; s++) {
		const struct start_row *r = &start_rows[s];

		if (r->mhz[0] != 0) {
			snprintf(line, sizeof(line), "; %u %u %u %d %u %u", s, r->mhz[0], r->mhz[1], r->peak, r->cuts[0], r->cuts[1]);
			error = SYSCTL_OUT(req, line, strlen(line));
		}
	}
	return error != 0 ? error : SYSCTL_OUT(req, "", 1);
}
SYSCTL_PROC(_kern, OID_AUTO, icecpu_start, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_icecpu_start, "A",
    "the first 48 s; rows: s, MHz d0, d1, hottest 0.1 C, cuts d0, d1");

static bool
knob_ok(int k, int v)
{
	switch (k) {
	case KN_FLOOR1:
		return v >= 0 && v <= (int)dom[1].top_sustained;        /* a level of the prime pair, 0: no floor */
	case KN_STARTCAP:                       /* AABB, neither under level 12 (1785 / 2227 MHz); 0: none */
		return v == 0 || (v / 100 >= 12 && v / 100 <= (int)dom[0].top_sustained && v % 100 >= 12 && v % 100 <= (int)dom[1].top_sustained);
	case KN_CEIL:                           /* 1 or 2, never off, and only where it is on */
		return knob[KN_CEIL] != 0 && (v == 1 || v == 2);
	case KN_GEAROFF:
		return v >= 0 && v <= 4;
	case KN_SHELL:                          /* tenths of a degree C, 0: the real reading */
		return v == 0 || (v >= 200 && v <= 700);
	default:
		return false;
	}
}

static int
sysctl_icecpu_knob SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1)
	static uint32_t lines;
	int value = (int)knob[arg2], changed = 0;
	const int error = sysctl_io_number(req, value, sizeof(value), &value, &changed);

	if (error || !changed) {
		return error;
	}
	if (fixtest != 1) {
		return EPERM;
	}
	if (!knob_ok(arg2, value)) {
		return EINVAL;
	}
	knob[arg2] = (uint32_t)value;
	if (lines++ < 200) {
		say("fixtest: %s=%d\n", knob_name[arg2], value);
	}
	return 0;
}
SYSCTL_PROC(_kern, OID_AUTO, icecpu_floor1, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, KN_FLOOR1,
    sysctl_icecpu_knob, "I", "the prime pair's level while drawing (writes: icecpu_fixtest=1)");
SYSCTL_PROC(_kern, OID_AUTO, icecpu_startcap, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, KN_STARTCAP,
    sysctl_icecpu_knob, "I", "the start cap in force, AABB, 0 none");
SYSCTL_PROC(_kern, OID_AUTO, icecpu_ceil, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, KN_CEIL,
    sysctl_icecpu_knob, "I", "the ceiling looks 100 (1) or 50 ms (2) ahead");
SYSCTL_PROC(_kern, OID_AUTO, icecpu_gearoff, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, KN_GEAROFF,
    sysctl_icecpu_knob, "I", "the shell gears' caps come this many gears later");
SYSCTL_PROC(_kern, OID_AUTO, icecpu_shell_test, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, KN_SHELL,
    sysctl_icecpu_knob, "I", "a test's shell temperature, 0.1 C, 0 the real one");

/* w5-thermal, icecpu_tstat=1: the four ticks kept before a hot one (the "pre:" lines), and this tick's own figures */
#define TRACE_PRE       4
#define CEIL_TICKS      5               /* icecpu_ceil=1's look-ahead: the temperature 5 ticks (100 ms) ago */

/*
 * w5-thermal, icecpu_tstat=1: one line of the hot trace ("hot", or "pre" for the ticks before the episode): the die's
 * hottest sensor and its group, the domains' temperatures, their levels after the tick, the effective ceilings (B4) and
 * the busiest cores of each cluster in percent.
 */
static void
tstat_hot_line(const char *tag, int32_t hot, unsigned group, const int32_t *t, const uint32_t *lv, const uint32_t *lim,
    const uint64_t *busy, uint32_t domains)
{
	char a[16], b[16], line[200];
	int at;

	at = snprintf(line, sizeof(line), "%s: %s %s", tag, deci_str(a, sizeof(a), hot), hakios_iceland_tsens_group_name(group));
	for (uint32_t d = 0; d < domains && at > 0 && (size_t)at < sizeof(line); d++) {
		at += snprintf(line + at, sizeof(line) - (size_t)at, " d%u %s", d, deci_str(b, sizeof(b), t[d]));
	}
	if (at > 0 && (size_t)at < sizeof(line)) {
		snprintf(line + at, sizeof(line) - (size_t)at, " lv %u/%u lim %u/%u busy %llu/%llu", lv[0],
		    domains > 1 ? lv[1] : 0, lim[0], domains > 1 ? lim[1] : 0, busy[0] / 10, busy[1] / 10);
	}
	say("%s\n", line);
}

/*
 * ELD1 (30 Nov, BRIEF-eld1: "follow the elden route"): the CPU / GPU speed and idle words after Thxsry/unixnu-elden e46c7d4
 * (SM8750 Oryon, Gunyah; xnu-patches/elden-24b156-cpugov*.patch, -r26-, -r31-, -r38c-, -v32-; BSD-2-Clause-Patent; ideas,
 * written here for this governor and this SoC's tables). Every word is off by default. Each has its own name, and
 * iceeld=<bits> on a line turns on the ones that are not on it (a name on the line wins, name=0 turns one off), at the
 * value given: 0x1 icecpu_wi=1, 0x2 icecpu_touch=1500, 0x4 icecpu_floor=768, 0x8 icecpu_fling=1500, 0x10 iceidle_ui=1,
 * 0x20 icecpu_rest=50, 0x40 icecpu_wait=2000, 0x80 icecpu_storm=1, 0x100 icecpu_lmh=1, 0x200 icecpu_turbo=1; GPU
 * (bsd/dev/hakios_iceland_gpu.c): 0x400 icegpu_dcvs8=1, 0x800 icegpu_touch=1050, 0x1000 icegpu_wake=1, 0x2000
 * icegpu_ifpc=3. OFF (absent from the line and the set) is the value OFF passes.
 */
uint32_t hakios_eld_word(const char *name, uint32_t bit, uint32_t on, uint32_t off);
uint32_t
hakios_eld_word(const char *name, uint32_t bit, uint32_t on, uint32_t off)
{
	uint32_t v = 0, mask = 0;

	if (PE_parse_boot_argn(name, &v, sizeof(v))) {
		return v;
	}
	return PE_parse_boot_argn("iceeld", &mask, sizeof(mask)) && (mask & bit) != 0 ? on : off;
}
extern void hakios_wi_run_report(void);              /* S13-042: osfmk/arm64/hakios_cpu_idle.c */
extern void hakios_eld_wi_start(void);                  /* osfmk/arm64/hakios_cpu_idle.c: the work-interval callout */
extern void hakios_qexp_start(uint32_t min_ms);         /* PEER1 2.1: the QUANTUM_EXPIRY stamp callout (same file) */
extern volatile uint64_t hakios_qexp_at;                /* its last kept stamp; hakios_qexp_seen[kept, limited] */
extern volatile uint32_t hakios_qexp_seen[2];
extern uint32_t hakios_qexp_on;
extern volatile uint64_t hakios_wi_ui_until, hakios_wi_ovr_until, hakios_idle_ui_until;
/* S12-009 icegovflip (built in 1; icegovflip=0 off): the governor's level changes per domain in the last 5 s (see the line "govflip:") */
static uint32_t gf_on;
static uint32_t gf_n[4][4];             /* up, down, reversals within 1 s, downs by a ceiling */
static int gf_dir[4];
static uint64_t gf_at_last[4], gf_line_at;
extern volatile uint32_t hakios_wi_seen[3];
extern volatile uint32_t hakios_wi_diag[6];             /* bsd/kern/sys_work_interval.c: the syscall's own counts */
extern uint32_t hakios_iceidle_ui_on;
extern uint32_t hakios_iceland_backlight_level(void);   /* bsd/dev/hakios_iceland_backlight.c: 0 = the panel dark */

/*
 * ELD1: the counts line (every 10 s with the governor, every 30 s without it): UI work-interval notifies / UI intervals /
 * overruns, rest ticks, LMh looks below our vote / looks for d0 and d1, d1's granted MHz, turbo (0 untried, 1 kept, -1 off);
 * then the work_interval_ctl syscall's counts (sys_work_interval.c): creates ok / failed, notifies ok / failed, joins ok,
 * other operations -- "wi 0" with "wic ... 0/0 ..." means nobody notified, with notifies failed that they were refused
 */
#define ELD_LINE        "eld: wi %u/%u/%u rest %u lmh %u/%u %u/%u %u turbo %d wic %u/%u %u/%u %u %u ops %u/%u/%u qexp %u/%u\n"
#define ELD_WIC         hakios_wi_diag[0], hakios_wi_diag[1], hakios_wi_diag[2], hakios_wi_diag[3], hakios_wi_diag[4], \
	                hakios_wi_diag[5], hakios_wi_ops[0], hakios_wi_ops[1], hakios_wi_ops[2]
extern volatile uint32_t hakios_wi_ops[3];              /* step 2 (icewi_ops): private operations 6 / 7 / 8 answered */

/* ELD1: the lowest level of d at or above khz (the top when none is), the highest at or under khz (0 when none is) */
static uint32_t
eld_at_least(uint32_t d, uint32_t khz)
{
	uint32_t l = 0;

	while (l + 1 < dom[d].levels && dom[d].khz[l] < khz) {
		l++;
	}
	return l;
}

static uint32_t
eld_at_most(uint32_t d, uint32_t khz)
{
	uint32_t l = 0;

	for (uint32_t k = 0; k < dom[d].levels; k++) {
		if (dom[d].khz[k] <= khz) {
			l = k;
		}
	}
	return l;
}

/* G3 icepm_lpm: domain d's Low Power Mode ceiling in MHz (the icecpu_storm levels: highest at or under 2227.2 / 2246.4 MHz); 0 before the levels are described */
uint32_t
hakios_iceland_lpm_cpu_mhz(uint32_t d)
{
	return d < DOMAINS_MAX && dom[d].levels != 0 ? dom[d].khz[eld_at_most(d, d == 0 ? 2227200 : 2246400)] / 1000 : 0;
}

/* ELD1, icecpu_wi=1 without the governor (no SCMI: QEMU): the callout registered all the same and its counts every 30 s */
static void
eld_alone(void)
{
	if (hakios_eld_word("icecpu_wi", 0x1, 1, 0) == 0) {
		return;
	}
	hakios_eld_wi_start();
	for (;;) {
		delay_for_interval(30000, NSEC_PER_MSEC);
		icequiet_stat(say, ELD_LINE, hakios_wi_seen[0], hakios_wi_seen[1], hakios_wi_seen[2], 0u, 0u, 0u, 0u, 0u, 0u, 0, ELD_WIC,
		    hakios_qexp_seen[0], hakios_qexp_seen[1]);
		hakios_wi_run_report();
	}
}

/* CPUSCALE2 R1: flooridle idle = busiest core under 1% busy in the window (see the word's parse for why
 * not == 0: this thread's own ~113 us a tick is ~5-6 permille counted in the busy it snapshots). */
#define FI_IDLE_PERMILLE        10

static void
governor(uint32_t domains)
{
	int cpus = (int)ml_get_cpu_count();
	uint64_t last_idle[8] = { 0 }, last_t, window;
	uint32_t cur[DOMAINS_MAX], cap[DOMAINS_MAX], quiet[DOMAINS_MAX] = { 0 }, tick = 0;
	uint32_t load = 0, head = HEAD_DEFAULT, uifloor[DOMAINS_MAX] = { 0 }, ui_floors = 0, touch_floor = 0, touch_floors = 0;
	uint32_t ddr_mode = 0;
	uint32_t ddr_disp = 0, ddr_disp_lines = 0;      /* APP2 #11: iceddr_disp (ddr_disp_tick) */
	uint32_t ddr_cpu = 0, ddr_cpu_lines = 0;        /* PERF1 item 2: iceddr_cpu (ddr_cpu_tick) */
	uint32_t bootddr = 0;                           /* PERF1 item 7: icecpu_bootddr */
	bool bootddr_on = false;
	uint32_t ddr_disp_sent = 0;                     /* (DPX item 4: the last MC0 command, 0 none) */
	uint64_t ui_window = 0;
	uint32_t keyboost_ms = 0, key_floors = 0;       /* K2 E-9: icecpu_keyboost (hakios_ui_hid_at) */
	uint64_t key_window = 0;
	uint32_t flooridle = 1, fi_released = 0;        /* GAIN9 item 7: icecpu_flooridle (default ON since EN11A; =0 off, line word only, not built in) */
	uint64_t fi_wm[DOMAINS_MAX] = { 0 };             /* per-domain burst-history watermark (this thread's stack) */
	bool fi_held[DOMAINS_MAX] = { false, false };    /* per-domain: the ui/key floor raised next on the last tick */
	uint32_t top_every = 0;
	uint32_t capstart_deci = CAPSTART_DECI, cool_deci = COOL_DECI, too_hot_deci = TOO_HOT_DECI;
	uint32_t trips = 0;
	uint32_t yield = 0, yield_floor[DOMAINS_MAX] = { 0 }, pressure_seen = 0, pressure_lines = 0;
	uint32_t rise = 2, rise_limited = 0;
	uint32_t framecap = 1, framecap_steps = 0;   /* KERN-P2 item 2: icecpu_framecap (default ON since EN11A; =0 off) */
	uint32_t shutdown = 0, shutdown_test = 0, shutdown_deci = 1200, die_hot_ticks = 0, battery_hot = 0, shutdown_why = 0;
	bool shutdown_done = false, shutdown_latched = false;
	int battery_c = -273;
	int32_t trip_prev[DOMAINS_MAX] = { -1000, -1000 };      /* w4-perf: each domain's last 20 ms reading (icecpu_trips) */
	uint64_t last_rise[DOMAINS_MAX] = { 0 }, rise_interval = 0;
	uint64_t own_ticks = 0, own_windows = 0;
	uint64_t boost_until = 0;
	uint32_t boost_s = 0;
	/* S16 K4 PT-01: icecpu_boostend (INST17: code default 0 (owner gate); =1 turns the K4 boost end on; =0 the boost as before): steps and end of the boot boost on temperature */
	uint32_t boostend = 0, boost_down[DOMAINS_MAX] = { 0 }, boost_steps = 0;
	uint32_t rest_leeway = 1;       /* S16 K4 CL-09: icecpu_leeway (code default 1; =0 off): the static screen's tick with leeway */
	uint32_t iopm_on = 1, iopm_warn_last = 0, iopm_pct_last = 100;  /* S16 K4 PT-03: icethermal_iopm (code default 1; =0 off) */
	uint32_t iopmhot = 1;           /* INST17R6 F-066: icethermal_iopmhot (code default 1; =0 off): the IOPM warning 5 and the speed limit only in the 85 C and up stage */
	uint32_t two_read = 1;          /* INST17R6 F-071: icethermal_2read (code default 1; =0 off): pressure level 1 needs two consecutive reads */
	uint32_t heatonly = 1;          /* S17 E16-02: icethermal_heatonly (code default 1; =0 the old rule): the IOPM warning from heat only */
	uint32_t tsens_sysctl = 1;      /* S17 E16-03: icetsens_sysctl (code default 1; =0 the hw.iceland.tsens_* values answer ENOENT) */
	/* w5-thermal: icecpu_tstat=1 (B1), icecpu_ceil=1 (B2) and icecpu_gears=1 (B3), icethermal=2's three */
	uint32_t tstat = 0, ceil_on = 0, soft_deci = 750, gears = 0, shell_bias = 20, shell_test = 0;
	uint32_t shell_front = 0, shell_lines = 0;      /* w5-shell: icecpu_shell=1, stock's front model on the thermistors */
	bool shell_front_live = false;
	/* w5-thermal: icecpu_bootcap=S, the sticky boot ceiling (piano's boot-boost back-off) */
	uint32_t bootcap_s = 0, bootcap_deci = 880, sticky[DOMAINS_MAX] = { 0 }, sticky_floor[DOMAINS_MAX] = { 0 };
	uint32_t sticky_steps = 0;
	uint64_t bootcap_until = 0;
	uint32_t ceil_floor[DOMAINS_MAX] = { 0 }, pceil[DOMAINS_MAX] = { 0 }, limits[DOMAINS_MAX] = { 0 };
	int32_t ceil_hist[DOMAINS_MAX][CEIL_TICKS], ceil_hist_n = 0;
	uint32_t ceil_hist_at = 0;
	uint64_t ceil_interval = 0, ceil_up[DOMAINS_MAX] = { 0 };
	int gear = -1, gear_eff = -1;                   /* the shell's gear; the one whose caps apply (P123-51 icecpu_gearoff) */
	uint32_t gearoff = 0;
	int32_t gear_shell_deci = -1000;
	uint32_t gear_level[DOMAINS_MAX] = { 0 }, gear_lines = 0;
	int32_t tstat_peak = -1000, tstat_run_peak = -1000;
	unsigned tstat_peak_group = 0, tstat_run_peak_group = 0;
	uint32_t tstat_win90 = 0, tstat_win95 = 0, tstat_run90 = 0, tstat_run95 = 0, tstat_lines = 0;
	uint64_t tstat_run_peak_ms = 0;
	bool tstat_was_hot = false;
	uint32_t tstat_ring_at = TRACE_PRE, tstat_ring_n = 0;
	struct {
		int32_t hot, t[DOMAINS_MAX];
		uint32_t group, lv[DOMAINS_MAX], lim[DOMAINS_MAX];
		uint64_t busy[DOMAINS_MAX];
	} tstat_ring[TRACE_PRE + 1];
	/* ELD1 (the block above hakios_eld_word): the elden-route words, all 0 = off */
	uint32_t wi_on, fling_ms, floor_mhz, idle_ui, rest_ms, storm, lmh, turbo, rests = 0, ready1 = 0;
	uint32_t floor_lv[DOMAINS_MAX] = { 0 }, storm_lv[DOMAINS_MAX] = { 0 }, lmh_n[DOMAINS_MAX] = { 0 };
	uint32_t lmh_low[DOMAINS_MAX] = { 0 }, lmh_khz = 0;
	int turbo_ok = 0;                               /* 0 not tried yet, 1 the firmware granted it, -1 it did not */
	uint64_t touch_win = 0, fling_win = 0, sec_abs = 0, storm_until = 0, storm_t0 = 0, lmh_at = 0, eld_at = 0;
	bool rest_now = false;
	/* PMT1 icetherm_irq=1 (the block at icecpu_rest's parse): the long rest on the TSENS threshold interrupts */
	bool therm_irq = false, therm_rest = false;
	uint32_t therm_rests = 0, therm_kicks = 0;
	uint64_t therm_at = 0;
	/* APP3 R6 icecpu_fpoll (the block at its parse): the poll between the ticks while drawing; raises only */
	uint32_t fpoll_ms = 0, fpoll_polls = 0, fpoll_raises = 0, fpoll_lines = 0;
	/* PEER1 2.1 (the block at icecpu_fpoll's parse): the QUANTUM_EXPIRY stamp's bit and its 40 ms hot window */
	uint32_t qexp_on = 0;
	uint64_t qexp_hot_abs = 0;
	uint32_t lim_by[DOMAINS_MAX] = { 0 };           /* P123-53: which limit made limits[] (BY_...), for kern.icecpu_stat */
	uint32_t startcap = 0;                          /* P123-55: icecpu_startcap */
	bool start_over = false, start_open = true;

	for (uint32_t d = 0; d < domains; d++) {
		if (fc_chan[d] != fc_known_chan[d] || fc_db[d] != fc_known_db[d] || fc_db_set[d] != 0xf || !dom[d].levels) {
			say("governor: domain %u has no known fast channel: no governor\n", d);
			return;
		}
		fc_page[d] = ml_io_map(fc_chan[d] & ~0xfffu, 0x1000);
		cap[d] = dom[d].top_sustained;
		pceil[d] = dom[d].top_sustained;        /* w5-thermal: icecpu_ceil=1's ceiling starts at the top */
		cur[d] = 0;
		gov_level[d] = 0;               /* w4-perf: for the top line */
		fc_set(d, 0);                   /* start at the bottom: the governor raises what is needed */
		clk[d].since = mach_absolute_time();
	}
	clk_start = mach_absolute_time();
	for (uint32_t t = 0; t < 2; t++) {
		tsens_tm[t] = ml_io_map(ice_tsens[t].tm, 0x1000);
	}
	/*
	 * 20q (the owner's stutter video: ~20-25 frames a second, the GPU 8% busy at its lowest clock): the target
	 * khz x busy x 1.25 settles where a domain is ~80% busy, so a frame's CPU work (CoreAnimation's commit and render
	 * in backboardd, SpringBoard's layout) ran at 384-1440 MHz and took most of the 20 ms window: the frame rate the
	 * clock allows, not the display's. Boot-args: icecpu_head=P (the target's headroom in percent, default 125) and,
	 * while the screen is being drawn (a SwapEnd in the last 200 ms, MiniIOMobileFramebuffer.cpp), floors
	 * icecpu_floor0=L / icecpu_floor1=L (levels of domain 0 / 1; the thermal caps still win). Line "icecpu: ui floor".
	 */
	(void)PE_parse_boot_argn("icecpu_top", &top_every, sizeof(top_every));
	if (top_every != 0 && (top_every < 2 || top_every > 60)) {
		top_every = 5;
	}
	top_on = top_every != 0;                        /* w3-power: execs and exits counted from here */
	(void)PE_parse_boot_argn("icecpu_tame", &tame_on, sizeof(tame_on));      /* 26ap1 */
	if (tame_on) {
		if (top_every == 0) {
			say("tame: refused (needs icecpu_top=N)\n");
			tame_on = 0;
		} else {
			say("tame: on: above %u %% of a CPU for %u windows of %u s -> held to %u %%\n",
			    tame_pct, tame_windows, top_every, tame_hold);
		}
	}
	/*
	 * w4-perf: the top lines from a thread of their own (top_thread), not in the loop below, where the 20 ms window
	 * and its temperature check stood still for the 240 ms top_report's proc_iterate() takes. Started here, after the
	 * tame boot-arg is parsed: top_report -> top_visit reads tame_on, set by now.
	 */
	gov_running = true;
	if (top_every != 0) {
		thread_t th;

		if (kernel_thread_start(top_thread, (void *)(uintptr_t)top_every, &th) == KERN_SUCCESS) {
			thread_deallocate(th);
		}
	}
	(void)PE_parse_boot_argn("icecpu_toohot", &too_hot_deci, sizeof(too_hot_deci));
	if (too_hot_deci > 2000 || capstart_deci >= too_hot_deci) {
		say("thermal: refused (icecpu_toohot %u: above %u, at most 2000): default %u\n", too_hot_deci, capstart_deci,
		    TOO_HOT_DECI);
		too_hot_deci = TOO_HOT_DECI;
	}
	nanoseconds_to_absolutetime(1 * NSEC_PER_SEC, &rise_interval);
	/*
	 * w4-perf, boot-arg icecpu_trips=1 (any non-zero value): the default's 100 ms check stays exactly as it is (every
	 * fifth tick, the same three thresholds, two levels a check); this adds to it and takes nothing away, so it is never
	 * weaker than the default. Added: (1) the temperature is the hottest of the cores AND the cluster's cache and QMX
	 * sensors (domain_temp_max; the default sees the cores alone); (2) the four 20 ms ticks between two default checks
	 * look too: above the hot limit and still rising since the last tick, one more level down at once; from 105 C (the first
	 * passive trip of the board's CPU zones in Linux's device tree, where Linux polls every 10 ms) two levels down every
	 * tick, rising or not; above icecpu_toohot the lowest level; (3) on every tick the board's two upper CPU trips: from
	 * 112 C the cap is at most the DT's cooling state 14 (CPUSCALE2 W14 below), from 114 C the lowest level (its last
	 * state; with CPUSCALE2 R2 icecpu_toohot defaults to that same 114 C, so the base rule and this staging agree).
	 * Why: runs/merge6-login-1/20261116-000916 kernel-log.txt:2865 has d0 at 101.1 C and
	 * d1 at 100.0 C at 284.5 s with the caps still at 21 and 17: a burst rose past 90 C faster than a 100 ms check with
	 * two levels a check could follow. Linux's own hot (120 C) and critical (125 C, where Linux powers the tablet off)
	 * trips are above all of this; this driver sets or changes no hardware or firmware threshold.
	 */
	trips = hakios_iceland_thermal_arg("icecpu_trips", 1);
	(void)PE_parse_boot_argn("icecpu_head", &head, sizeof(head));
	(void)PE_parse_boot_argn("icecpu_floor0", &uifloor[0], sizeof(uifloor[0]));
	/*
	 * render1 r6g: with icesched=1|3 domain 1's ui floor is held 500 ms after the last SwapEnd / finger (domain 0 keeps 200):
	 * r5g's symbolised movement spindump had domain 1 at only 2.3-2.5 GHz on average with dips to 768 MHz in the gesture
	 * pauses, and frames needing 13-14 ms of critical path. icecpu_hold1=<ms> (50..2000) sets it.
	 */
	uint32_t sched_mode1 = 0, hold1_ms = 200;
	uint64_t ui_window1 = 0;
	const bool ui_sched = PE_parse_boot_argn("icesched", &sched_mode1, sizeof(sched_mode1)) && (sched_mode1 == 1 || sched_mode1 == 3);

	if (ui_sched) {
		hold1_ms = 500;
	}
	(void)PE_parse_boot_argn("icecpu_hold1", &hold1_ms, sizeof(hold1_ms));
	if (hold1_ms < 50 || hold1_ms > 2000) {
		hold1_ms = 200;
	}
	nanoseconds_to_absolutetime((uint64_t)hold1_ms * NSEC_PER_MSEC, &ui_window1);
	if (!PE_parse_boot_argn("icecpu_floor1", &uifloor[1], sizeof(uifloor[1]))) {
		/*
		 * render1 r4: with icesched=1 or =3 (osfmk/arm64/hakios_memtel.c) the UI threads run on cpu6-7, domain 1, and
		 * the r3 tablet run showed domain 1 drop from 4396 MHz to 768 MHz in one step while 55-77 % busy during the
		 * owner's window movement (987-998 s: 768 / 1017 / 883 MHz; WindowServer 90.6 % of a CPU there): the target
		 * (clock x busy x 1.25) asks for less than the clock it has below 80 % busy, and only domain 0 had a ui floor.
		 * So with icesched on, domain 1 gets a ui floor too: level 14 (2668 MHz on the Pad 4's table; the d0 floor is
		 * 2745 MHz), the same rules (the thermal caps and ice_floor_yield still win). icecpu_floor1=L on a line sets
		 * it (icecpu_floor1=0: none).
		 * r6g: level 26 (4396.8 MHz, domain 1's sustained level and its cap): r4/r5g still had 13-14 ms frame critical
		 * paths at 2.4-3.4 GHz (frames on 2-3 refreshes); the thermal caps and the trips (90 C) still lower it.
		 */
		if (ui_sched) {
			uifloor[1] = 26;
		}
	}
	knob[KN_FLOOR1] = uifloor[1];                   /* P123-53 */
	(void)PE_parse_boot_argn("icecpu_fixtest", &fixtest, sizeof(fixtest));
	if (fixtest == 1) {
		say("fixtest: icecpu_fixtest=1 (TEST ONLY): kern.icecpu_* can be written, the governor follows\n");
	}
	/*
	 * ELD1, EL-C1 (elden r38c: touch_until 1500 ms; r31: flip 200 ms, Prime pre-warmed to 2842 MHz before unpark, 768 MHz
	 * screen-on NCC0 floor): icecpu_touch=1 is the 20u rule as before (the ui floor while a finger was down in the last
	 * 200 / hold1 ms); icecpu_touch=N > 1 holds it N ms (at most 5000) after the last finger-down frame -- the touch boost,
	 * and with it the fling: the finger's last frame is the lift. The flip boost is the SwapEnd ui floor this file already
	 * has (200 ms, icecpu_floor0=20 built in; domain 1 500 ms with icesched=1). icecpu_fling=N: domain 1 not under its
	 * "ready" level (the lowest at or above 2841.6 MHz, elden's pre-warm) from a finger-down until N ms after the lift --
	 * our prime pair is never parked, so "before unpark" is this floor arriving with the first touch frame.
	 * icecpu_floor=MHz: while the panel is lit (hakios_iceland_backlight_level() != 0) no domain under its lowest level at
	 * or above MHz (elden's 768 MHz static floor against "384 MHz thread_lock spikes"; domain 1's lowest level is 768
	 * already). iceidle_ui=1: no core retention while any of these windows (or a UI work interval's) is open
	 * (osfmk/arm64/hakios_cpu_idle.c). Every floor stays under the tick's ceiling (lim).
	 */
	touch_floor = hakios_eld_word("icecpu_touch", 0x2, 1500, 0);
	touch_floor = touch_floor > 5000 ? 5000 : touch_floor;
	nanoseconds_to_absolutetime((uint64_t)touch_floor * NSEC_PER_MSEC, &touch_win);
	fling_ms = hakios_eld_word("icecpu_fling", 0x8, 1500, 0);
	fling_ms = fling_ms > 5000 ? 5000 : fling_ms;
	nanoseconds_to_absolutetime((uint64_t)fling_ms * NSEC_PER_MSEC, &fling_win);
	floor_mhz = hakios_eld_word("icecpu_floor", 0x4, 768, 0);
	idle_ui = hakios_eld_word("iceidle_ui", 0x10, 1, 0);
	/*
	 * ELD1, D-6 (elden r26 / r31): icecpu_wi=1 registers the work-interval callout (hakios_cpu_idle.c eld_wi_notify):
	 * a UI interval's window holds the ui floor as a SwapEnd does; an overrun puts both domains at their ceiling 32 ms.
	 * D-1 (elden r31: 50 ms static tick): icecpu_rest=N (20..200 ms): the loop sleeps N ms instead of 20 while the screen
	 * is static -- no SwapEnd, touch, key or UI interval in the last second and every domain's busiest core under 10 %.
	 * The 100 ms check and the 2 s line then come every 5 / 100 ticks of N ms. Boot cap (elden v32: 2227 / 2246 MHz until
	 * the first touch or +75 s): icecpu_storm=1 caps domain 0 at the highest level at or under 2227.2 MHz and domain 1 at
	 * or under 2246.4 MHz until the first finger-down frame (real or played) after the governor's start, or 75 s after
	 * that start (elden: start_ms + 75 s). Touch rules read that frame stamp too (hakios_ui_htouch_at). (The name: icecpu_bootcap
	 * is w5-thermal's sticky 88 C ceiling, a different rule.)
	 * D-12 (sheng package/CpuFreqProbe.cpp:33-40, :287-301, BSD-2-Clause-Patent): icecpu_lmh=1 asks LEVEL_GET of both
	 * domains every 2 s over pdp_tx (this thread is the only SCMI user: no overlap with scmi()'s other calls) and counts
	 * the looks where the firmware runs a domain below our vote. Read only; off by default all the same -- the message
	 * channel was never used at run time beside the fast channels, and the first run says whether it may default on.
	 * D-9 (elden: 4090 / 4320 MHz below 68 C): icecpu_turbo=1 (needs icecpu_lmh, turned on with it) lets domain 1 above its
	 * sustained level (4512 / 4608 MHz) while its busiest core is over 90 % and its cores are under 70.0 C and no other
	 * ceiling is lower; the first LEVEL_GET at a boost level decides: granted -> kept, not granted -> never again this run.
	 * 70 C: 5 C under icecpu_ceil's 75 C start (icethermal=2), ours peaked at 83-87 C in every gesture run and Linux saw
	 * 105 C in ~4 s at 4.4 GHz, so the boost only rides a cool burst.
	 */
	wi_on = hakios_eld_word("icecpu_wi", 0x1, 1, 0);
	gf_on = 1;
	(void)PE_parse_boot_argn("icegovflip", &gf_on, sizeof(gf_on));
	if (gf_on != 0) {
		say("icegovflip=1: the governor's level changes, reversals and ceiling drops per domain, a line every 5 s when a level moved (icegovflip=0 off)\n");
	}
	rest_ms = hakios_eld_word("icecpu_rest", 0x20, 50, 0);
	rest_ms = rest_ms != 0 && rest_ms < 20 ? 20 : rest_ms > 200 ? 200 : rest_ms;
	/*
	 * PMT1 (01 Dec), icetherm_irq=1 (default 0: the ticks as before; bsd/dev/hakios_iceland_tsens.c, the "PMT1" block, after
	 * piano's PianoThermalIrq.cpp, BSD-2-Clause-Patent): IRQ-PLAN P9. The quiet rule of icecpu_rest below (no SwapEnd, touch,
	 * key or UI interval for a second, every domain's busiest core under 10 %, no boot cap / storm / boost) is computed with or
	 * without icecpu_rest; while it holds and the TSENS windows are armed with nothing near the top (_step), the tick is the
	 * long rest (_wait, icetherm_irq_rest = 200 ms) that a threshold crossed or a key ends at once; every such tick reads the
	 * temperatures (the 100 ms check's rule on each one), so the thermal level, the LMh looks (every 2 s by time) and the
	 * caps still see them. Any guard of the tsens side (a storm, a miss): its OFF line, and the ticks as before.
	 */
	therm_irq = hakios_iceland_tsens_irq_wanted();
	storm = hakios_eld_word("icecpu_storm", 0x80, 1, 0);
	/*
	 * PERF1 item 5 (8 Dec, PORTQ O1): the boot BOOST instead of the boot CAP. icecpu_boost=45 is built in
	 * (pexpert/arm/pe_builtin_args.c; the hw1 block below: every domain at its thermal cap until 45 s of uptime), and while
	 * it is on, iceeld's bit 0x80 (the installed line's iceeld=511) no longer turns icecpu_storm on: only icecpu_storm=1
	 * named on the line does. icecpu_boost=0 on a line = the boot as before (no boost, storm from iceeld as before).
	 * Sheng's way first: UniXNU-sheng has no boot boost (its governor boosts on input only: 6b3365a CpuFreqProbe.cpp
	 * governorThread "if (boost) want = nonTurboMax", the HID boost) -- sheng has none. Methods: lenzhang 085c4b4
	 * piano-cpufreq-boost=S (BSD-2-Clause-Patent at that commit, the hw1 word's own source) and iceland018 4b85b1e ("keep full
	 * 45s boot boost", SM8850, facts only: its 45 s). Values ours: our SCMI levels, each domain's thermal cap. The guards
	 * stay: the boost sets a domain to its limit (thermal cap, icecpu_ceil, gears, bootcap), icecpu_rise still limits
	 * steps above 80 C, the 100 ms TSENS checks and ice_shutdown are untouched (perf 2c reached 99.6 C at 35 s: the caps,
	 * not the boost, decide the level then). No new write kind: the same SCMI level sets.
	 */
	{
		uint32_t b = 0, sv = 0;

		if (storm != 0 && PE_parse_boot_argn("icecpu_boost", &b, sizeof(b)) && b != 0 &&
		    !PE_parse_boot_argn("icecpu_storm", &sv, sizeof(sv))) {
			storm = 0;
			say("eld: storm: off under the boot boost (icecpu_boost=%u; iceeld's 0x80 not taken, icecpu_storm=1 on a line "
			    "brings it back)\n", b);
		}
	}
	turbo = hakios_eld_word("icecpu_turbo", 0x200, 1, 0);
	lmh = turbo != 0 ? 1 : hakios_eld_word("icecpu_lmh", 0x100, 1, 0);
	nanoseconds_to_absolutetime(NSEC_PER_SEC, &sec_abs);
	for (uint32_t d = 0; d < domains; d++) {
		floor_lv[d] = floor_mhz != 0 ? eld_at_least(d, floor_mhz * 1000) : 0;
		storm_lv[d] = eld_at_most(d, d == 0 ? 2227200 : 2246400);
	}
	ready1 = domains > 1 ? eld_at_least(1, 2841600) : 0;
	if (storm != 0) {
		storm_t0 = mach_absolute_time();
		nanoseconds_to_absolutetime(75 * NSEC_PER_SEC, &storm_until);
		storm_until += storm_t0;                /* (elden: the governor's start + 75 s) */
	}
	if (wi_on != 0) {
		hakios_eld_wi_start();
	}
	hakios_iceidle_ui_on = idle_ui != 0;
	if (wi_on | touch_floor | fling_ms | floor_mhz | idle_ui | rest_ms | storm | lmh) {
		say("eld: wi %u touch %u fling %u/%u floor %u/%u/%u idle %u rest %u storm %u/%u/%u lmh %u turbo %u\n", wi_on, touch_floor,
		    fling_ms, dom[1].khz[ready1] / 1000, floor_mhz, floor_lv[0], floor_lv[1], idle_ui, rest_ms, storm, storm_lv[0],
		    storm_lv[1], lmh, turbo);
	}
	if (therm_irq) {
		say("governor: icetherm_irq=1: on a quiet screen the tick rests on the TSENS threshold interrupts (\"icetsens: irq:\"), "
		    "a threshold crossed or a key ends the rest; each such tick reads the temperatures\n");
	}
	if (PE_parse_boot_argn("icecpu_keyboost", &keyboost_ms, sizeof(keyboost_ms)) && keyboost_ms != 0) {
		keyboost_ms = keyboost_ms == 1 ? 1000 : keyboost_ms > 5000 ? 5000 : keyboost_ms;      /* K2 E-9 */
		nanoseconds_to_absolutetime((uint64_t)keyboost_ms * NSEC_PER_MSEC, &key_window);
		say("keyboost: a key or pointer report holds the ui floor levels %u / %u for %u ms (icecpu_keyboost)\n",
		    uifloor[0], uifloor[1], keyboost_ms);
	}
	/*
	 * GAIN9 item 7 (9 Dec), boot-arg icecpu_flooridle (default ON since EN11A; =0 off; NOT built in -- no built-in bytes, the
	 * word is parsed here on this thread's stack): yzddmr6/onepluspad-2pro-macos 44818cdd (BSD-2-Clause-Patent;
	 * method re-implemented for this domain governor, no code copied). Their per-core rule, in our terms:
	 * an idle core never requests the interactive floor (coreInteractiveFloorKhz gated on the core's running
	 * bit); entering idle releases the domain floor at once instead of fading it over a 16 ms half-life; and a
	 * wake after >= 2 ms idle clears the burstSlot history so periodic background timers on sibling cores cannot
	 * accumulate into a permanent floor. Ours has no per-core burst slot: the "history" is the SwapEnd / finger /
	 * key stamps the ui/key floors below read, and the tick window is 20 ms, so a domain no core of which was
	 * busy in the window (fi_busy[d] snapshotted before pelt can raise busiest[]; idle = busiest core under
	 * FI_IDLE_PERMILLE, below) has been idle > 2 ms by construction. CPUSCALE2 R1: the idle test was
	 * fi_busy[d]==0 exactly, but this thread's own work lands in the window it snapshots -- own_ticks at the
	 * tick's end (below) measured 113 us over 500 windows on device (i76r0, ~5-6 permille of a 20 ms window
	 * on whichever core ran it; the busiest-core recount at the tick's start includes it, unsubtracted), so
	 * the governor's own domain could essentially never read 0 and its watermark never advanced there.
	 * Subtracting the own work instead would need the core it ran on last tick: own_ticks is a total, the
	 * thread migrates, and the work counted at one tick's end is what the next window sees. So the test is
	 * now fi_busy[d] < FI_IDLE_PERMILLE (<1%: <200 us in 20 ms -- over our own ~113 us, still nowhere near
	 * busy, and far stricter in spirit than yz's 2 ms per-core wake rule applied per domain). On such a
	 * tick the per-domain watermark fi_wm[d] advances to now: stamps at or before it
	 * stop counting for this domain's ui/key floors (wi_ui, the lit-panel floor and the fling ready level are
	 * not burst history and are untouched), a floor held last tick is released without the four-window quiet[]
	 * wait, and only a stamp newer than the watermark holds a floor again. The second cited commit, 5e4d9e2
	 * (GPU hotspots sharing the thermal envelope), has no counterpart here -- our GPU votes through its own DCVS,
	 * not this governor -- so it is not ported. EN11A flips it default-on (g9c PASS evidence); the idle-W
	 * measurement is still owed to the device A/B lane (flooridle release lines below are its proof).
	 */
	(void)PE_parse_boot_argn("icecpu_flooridle", &flooridle, sizeof(flooridle));
	if (flooridle != 0) {
		flooridle = 1;
		say("flooridle: icecpu_flooridle=1: an idle domain gets no ui/key floor, its burst history is cleared, and a held floor releases at once\n");
	}
	{
		uint32_t ramp = 0;       /* WS1 iceramp=1 (the block at hakios_ui_kick); KERNPERF #6: the CPU half defaults on */

		if (PE_parse_boot_argn("iceramp", &ramp, sizeof(ramp))) {
			if (ramp != 0) {
				__atomic_fetch_or(&hakios_ui_ramp, 3u, __ATOMIC_RELEASE);   /* bit 0 legacy + bit 1 touchwake */
				say("ramp: iceramp=1: the first SwapEnd, finger or key after 50 ms without one runs this tick and the GPU's "
				    "DCVS tick at once (ui floors %u / %u; the GPU's ui floor holds for keys and played fingers too)\n",
				    uifloor[0], uifloor[1]);
			}
		} else {
			/* no iceramp anywhere (no line word, no iceset=2): the CPU governor's wait is the wake-sequence wait
			 * by default (bit 1); the GPU / TSENS kicks and the GPU ramp floors stay WS1's, behind iceramp=1. */
			__atomic_fetch_or(&hakios_ui_ramp, 2u, __ATOMIC_RELEASE);
			say("touchwake: no iceramp word: a finger, key or SwapEnd after 50 ms without one runs this tick at once "
			    "(the GPU DCVS tick and its ramp floors stay behind iceramp=1; iceramp=0 on a line turns this off too)\n");
		}
	}
	{
		uint32_t run = 0;        /* P123-108 icesw_run (the block at hakios_ui_slow; built in =1) */

		(void)PE_parse_boot_argn("icesw_run", &run, sizeof(run));
		nanoseconds_to_absolutetime(50 * NSEC_PER_MSEC, &slow_gap_abs);
		nanoseconds_to_absolutetime(1500 * NSEC_PER_MSEC, &slow_still_abs);
		nanoseconds_to_absolutetime(NSEC_PER_SEC, &slow_input_abs);
		__atomic_store_n(&slow_on, run == 1, __ATOMIC_RELEASE);
		say("icesw_run=%u: %s\n", run == 1, run == 1 ? "after 4 pictures in a row 50 ms to 1.5 s apart and no finger, pen or key for 1 s the GPU "
		    "clock and the deep core rest come back when a picture's work is done" : "every picture holds the GPU's ui floor and the cores out "
		    "of their deep rest for 200 ms, as before");
	}
	/*
	 * APP3 R6 (5 Dec), boot-arg icecpu_fpoll=1 (built in =1, pexpert/arm/pe_builtin_args.c; icecpu_fpoll=0 = off: the 20 ms
	 * tick exactly as before). The method is UniXNU-sheng's governor (43cd7a8 CpuFreqProbe.cpp governorThread: a faster poll
	 * while framing). Ours keeps every rule of this governor on its own 20 ms tick (the 100 ms thermal checks, the four-window
	 * step down, the 2 s lines, icecpu_rise, the caps) and adds only this: while drawing (a SwapEnd in the last ui_window,
	 * 200 ms, the 20q rule above) the 20 ms wait is cut into polls of fpoll_ms; each poll measures each domain's busiest CPU
	 * over that poll (its own idle snapshot, so the tick's window is untouched) and may RAISE a domain to the level the
	 * tick's own rule (khz x busy x head, twice the clock above 90 %) would ask, under the ceiling the last tick computed
	 * (limits[]: thermal cap, ceil, gears, bootcap, storm) and icecpu_rise above 80 C. A poll never lowers a level. The ui
	 * floors and everything else stay the tick's. Value: 8 ms = one refresh of our 120 Hz panel (8.33 ms; vsync=120 built
	 * in), so a frame's ramp starts within the frame instead of up to 20 ms later. Sheng's 8 ms / 64 ms step-down / 1.5x /
	 * 192 ms are SM8550's and theirs: not used (our step-down stays 4 x 20 ms, our headroom icecpu_head). TO BE MEASURED ON
	 * OUR TABLET (PLAN §1b row 6): our SCMI fast-channel cost and the frame trace on vs off; icecpu_fpoll=<ms> (4..19) on a
	 * line sets another poll. Lines "icecpu: fpoll: ..." (the start, the first 32 raises, a count every 10 s with raises).
	 *
	 * PEER1 item 2.1 (8 Dec), bit 256 of the same word (built in =257; method yzddmr6 PR #146, BSD-2-Clause-Patent,
	 * written fresh here): decode first -- qexp_on = (v & 256), interval = v & 255 through the rules above, so
	 * =257 is 8 ms + stamps, =260..275 is 4..19 ms + stamps, =1..19 is exactly APP3 R6 above (no stamps: the
	 * escape), =256 alone masks to 0 = off entirely, =0 off. With stamps (hakios_cpu_idle.c qexp_notify,
	 * osfmk/kern/priority.c:258 QUANTUM_EXPIRY, atomics only, rate-limited to the poll interval): a stamp kept
	 * within the last 40 ms also enters the poll subdivision below (not only drawing); the tick's own demand
	 * accounting already covers its window, so this only shortens a
	 * hog's ramp to the next poll/tick boundary and keeps subdivision alive while its quanta keep expiring. It
	 * never votes a clock itself: every raise is the poll body's (limits[], icecpu_rise), and with no governor
	 * (QEMU) nothing is registered. The gain here is bounded by our already-fast 20 ms tick (theirs polled at
	 * >=100 ms); measure a single spinning thread's ramp 0->top on vs off. Lines: the start below, the fpoll 10 s
	 * counts (stamps kept/limited, cumulative), the eld line's qexp pair.
	 */
	(void)PE_parse_boot_argn("icecpu_fpoll", &fpoll_ms, sizeof(fpoll_ms));
	qexp_on = (fpoll_ms & 256) != 0;
	fpoll_ms &= 255;
	if (fpoll_ms != 0) {
		fpoll_ms = fpoll_ms == 1 ? 8 : fpoll_ms < 4 ? 4 : fpoll_ms > 19 ? 19 : fpoll_ms;
		/*
		 * S16 K4 PT-09 (PT-06's fallback), icecpu_tick5 (code default 1; =0 off): the raise-only poll of icecpu_fpoll=1 / 257 is
		 * 5 ms, not 8, so a burst ramps inside one 8.33 ms frame of our 120 Hz panel (lenzhang PR #18 fe168c62: its governor
		 * tick 20 -> 5 ms, GPL, method only; ours leaves the 20 ms tick, its four-window drop rule and every ceiling as they
		 * are, and only the rise-only polls between ticks come sooner, only while drawing). A fpoll of 2..19 on a line is kept.
		 */
		{
			uint32_t tick5 = 1;

			(void)PE_parse_boot_argn("icecpu_tick5", &tick5, sizeof(tick5));
			if (tick5 != 0 && fpoll_ms == 8) {
				fpoll_ms = 5;
				say("fpoll: icecpu_tick5=1: the rise-only poll is 5 ms (inside one 8.33 ms frame)\n");
			}
		}
		say("fpoll: icecpu_fpoll=%s: while drawing (a SwapEnd in the last 200 ms) a %u ms poll between the 20 ms ticks may "
		    "raise a domain (never lowers one)%s\n", qexp_on ? "257 (PEER1 2.1: + QUANTUM_EXPIRY stamps)" : "1", fpoll_ms,
		    qexp_on ? "; a fresh quantum stamp enters the subdivision too" : "");
		if (qexp_on) {
			hakios_qexp_start(fpoll_ms);        /* (after hakios_eld_wi_start above: its register resets defaults) */
			nanoseconds_to_absolutetime(40 * NSEC_PER_MSEC, &qexp_hot_abs);
			say("qexp: QUANTUM_EXPIRY stamps at most one per %u ms (icecpu_fpoll bit 256): a hogging thread's quanta "
			    "keep the polls coming between ticks (rise-only, tick ceilings rule)\n", fpoll_ms);
		}
	}
	(void)PE_parse_boot_argn("icecpu_ddr", &ddr_mode, sizeof(ddr_mode));
	(void)PE_parse_boot_argn("iceddr_disp", &ddr_disp, sizeof(ddr_disp));  /* APP2 #11 (built in =1) */
	uf_on = 1;                                      /* S13 NB-UF1: built in =1; iceuf=0 off */
	(void)PE_parse_boot_argn("iceuf", &uf_on, sizeof(uf_on));
	nanoseconds_to_absolutetime(2000 * NSEC_PER_MSEC, &uf_hold_abs);
	if (uf_on == 1) {
		say("iceuf=1: after a display underrun MC0 (DDR) is held at %u kB/s while a display is lit, dropped after 2 s without one (iceuf=0 off)\n",
		    UF_FLOOR_KBPS);
	}
	(void)PE_parse_boot_argn("iceddr_cpu", &ddr_cpu, sizeof(ddr_cpu));     /* PERF1 item 2 (built in =1) */
	if (ddr_mode == 0 && ddr_cpu == 1) {
		say("ddr: cpu: iceddr_cpu=1: MC0 (DDR) only follows the CPUs' clocks (kaanapali memlat map, down after 60 ms)%s; "
		    "no SH0 / LLCC vote; nothing before the first SwapEnd\n", ddr_disp == 1 ? ", at least the 2.5 GB/s display floor while lit" :
		    "");
	}
	yield = hakios_iceland_thermal_arg("ice_floor_yield", 1);
	/*
	 * w4-perf, boot-arg icecpu_rise=N (default 2, 0 = off, at most 8): above 80.0 C a domain goes up at most N levels a
	 * 20 ms tick, whatever asked for it (the load, the ui floor, icecpu_boost). Runs/w4-perf-2b-trips-yield/
	 * 20261116-093226 kernel-log.txt:3360: "icecpu: pressure: level 1 (die 99.6 C ...)" at 351.775 s and back at level 0
	 * with the die at 71.8 C 170 ms later; eight such spikes in that run, each 40-390 ms, none visible in the 2 s
	 * governor lines (their maximum is 86.9 C). A cap that reacts above 90 C cannot stop a rise of 20 C that takes under
	 * 100 ms. Default on: it only lowers a vote. The rule is in the per-domain loop below.
	 */
	(void)PE_parse_boot_argn("icecpu_rise", &rise, sizeof(rise));
	if (rise > 8) {
		rise = 8;
	}
	say("rise: icecpu_rise=%u: above 80.0 C a domain goes up at most %u levels a 20 ms tick (0 = off)\n", rise, rise);
	/*
	 * KERN-P2 item 2 / PERF rank 23 remainder (10 Dec), boot-arg icecpu_framecap (default ON since EN11A; =0 off): while framing
	 * (drawing, or a finger down in its window) a load-driven step down goes at most 2 levels a tick instead of
	 * plunging to the wanted level when the four quiet windows expire -- the tb710fu CPU rule (facts only, no
	 * licence; their thresholds are SM8650's). A ceiling that fell below the level (cur > lim: thermal caps, ceil,
	 * gears, bootcap, storm, turbo, ice_shutdown's 0) is still obeyed at once, and icecpu_flooridle's idle release
	 * is untouched. The GPU side already steps one level a dwell (hakios_iceland_gpu.c). Off = exactly as before.
	 */
	(void)PE_parse_boot_argn("icecpu_framecap", &framecap, sizeof(framecap));
	if (framecap != 0) {
		say("framecap: icecpu_framecap=1: while framing a step down is at most 2 levels a tick (ceilings still obeyed at once)\n");
	}
	/*
	 * w5-thermal, boot-args icecpu_tstat=1, icecpu_ceil=1 and icecpu_gears=1 (icecpu_shell_test=D), all three also
	 * from icethermal=2. Runs/w4-perf-2b-trips-yield/20261116-093226: 99.6 C peaks
	 * of under 400 ms that the 2 s governor lines (86.9 C at most) never showed, and a die rising about 20 C a second
	 * once every core was at its top level -- which icecpu_rise could not stop: the domains had reached the top at
	 * 36-70 C, so there was nothing left to hold back. Hence the instrument (tstat), a ceiling that looks 100 ms ahead
	 * (ceil) and stock OxygenOS's shell-temperature gears (gears). Each adds a limit and removes none.
	 */
	tstat = hakios_iceland_thermal_arg("icecpu_tstat", 2);
	ceil_on = hakios_iceland_thermal_arg("icecpu_ceil", 2);
	gears = hakios_iceland_thermal_arg("icecpu_gears", 2);
	/*
	 * w5-thermal, boot-arg icecpu_bootcap=S (1..600 s of uptime; absent = off; not in icethermal=2):
	 * until S s of uptime, every 20 ms tick a domain at or above 88.0 C
	 * lowers a ceiling of its own by one level, and that ceiling never comes back up before S. After piano's sticky boot-boost
	 * back-off (lenzhang/UniXNU piano b5e877b, package/PianoThermal/Governor.h:292-319: 88 C, a level per 10 ms, never
	 * raised that boot), whose note says a limit that releases "let the peaks re-climb": the boot's burst (perf 2c: 99.6 C
	 * at 35 s) is one long load, and every release under it was followed by a new peak.
	 */
	(void)PE_parse_boot_argn("icecpu_bootcap", &bootcap_s, sizeof(bootcap_s));
	if (bootcap_s != 0) {
		bootcap_s = bootcap_s > 600 ? 600 : bootcap_s;
		nanoseconds_to_absolutetime((uint64_t)bootcap_s * NSEC_PER_SEC, &bootcap_until);
		for (uint32_t d = 0; d < domains; d++) {
			sticky[d] = dom[d].top_sustained;
			/* never under the lowest level at or above 1996.8 MHz (as icecpu_ceil's floor): the 90 C rule goes lower */
			sticky_floor[d] = sticky[d];
			for (uint32_t l = 0; l < dom[d].levels && l < sticky[d]; l++) {
				if (dom[d].khz[l] >= 1996800) {
					sticky_floor[d] = l;
					break;
				}
			}
		}
		say("bootcap: until %u s, at %u.%u C a level down a tick, never up\n", bootcap_s, bootcap_deci / 10,
		    bootcap_deci % 10);
	}
	if (tstat != 0) {
		say("tstat: icecpu_tstat=%u: the die every 20 ms, every 2 s its peak and the ms at or above 90 / 95 C, a line per tick "
		    "at or above 90 C (at most 300)\n", tstat);
	}
	if (ceil_on != 0) {
		nanoseconds_to_absolutetime(100 * NSEC_PER_MSEC, &ceil_interval);
		/* the floor: the lowest level at or above 1996.8 MHz, as yield_floor above (computed whether or not that is on) */
		for (uint32_t d = 0; d < domains; d++) {
			uint32_t f = dom[d].levels ? dom[d].levels - 1 : 0;

			for (uint32_t l = 0; l < dom[d].levels; l++) {
				if (dom[d].khz[l] >= 1996800) {
					f = l;
					break;
				}
			}
			ceil_floor[d] = f;
		}
		say("ceil: from %u.%u C, look-ahead %u ms, level %u/%u at %u.%u C, up 1 level/100 ms\n", soft_deci / 10,
		    soft_deci % 10, ceil_on == 2 ? 50 : 100, ceil_floor[0], dom[0].top_sustained, capstart_deci / 10, capstart_deci % 10);
	}
	knob[KN_CEIL] = ceil_on;                        /* P123-55 */
	start_words[1] = ceil_on;
	if (gears != 0) {
		(void)PE_parse_boot_argn("icecpu_shell_test", &shell_test, sizeof(shell_test));
		if (shell_test != 0 && (shell_test < 200 || shell_test > 700)) {
			shell_test = 0;
		}
		/* w5-shell, boot-arg icecpu_shell=1 (not in the bundle; needs iceskin=2): the shell from the thermistors */
		(void)PE_parse_boot_argn("icecpu_shell", &shell_front, sizeof(shell_front));
		(void)PE_parse_boot_argn("icecpu_gearoff", &gearoff, sizeof(gearoff));          /* P123-51: the block at gears_eff */
		gearoff = gearoff > 4 ? 4 : gearoff;
		say("gears: icecpu_gears=1: stock's 20 gears, 27-63 C shell = the battery + %u.%u C%s; caps from gear %u%s\n",
		    shell_bias / 10, shell_bias % 10, shell_test != 0 ? " (icecpu_shell_test replaces the shell)" : "", 3 + gearoff,
		    gearoff != 0 ? " (icecpu_gearoff)" : "");
	}
	knob[KN_GEAROFF] = gearoff;
	knob[KN_SHELL] = shell_test;
	/*
	 * w4-perf, boot-arg ice_shutdown=1 (default off; see shutdown_off above for what and why) and ice_shutdown_test=D
	 * (tenths of a degree C, only with ice_shutdown=1, 400..1200): the proof run's lower die trip.
	 */
	(void)PE_parse_boot_argn("ice_shutdown", &shutdown, sizeof(shutdown));
	(void)PE_parse_boot_argn("ice_shutdown_test", &shutdown_test, sizeof(shutdown_test));
	if (shutdown != 0 && shutdown_test >= 400 && shutdown_test <= 1200) {
		shutdown_deci = shutdown_test;
		say("shutdown: TEST threshold %u.%u C (ice_shutdown_test): this run powers the tablet off there\n",
		    shutdown_deci / 10, shutdown_deci % 10);
	}
	if (shutdown != 0) {
		say("shutdown: ice_shutdown=1: power off at %u.%u C die on 5 ticks in a row (100 ms) or at 70 C battery on two "
		    "readings in a row\n", shutdown_deci / 10, shutdown_deci % 10);
	}
	/*
	 * hw1: icecpu_boost=S (1..600; absent = off): until S s of uptime every domain runs at its thermal cap, whatever
	 * the load says. A boot is single threads that move between the cores: each core is then about half busy in a
	 * window, the target (clock x busy x 1.25) asks for less than the clock it has, and domain 0 stayed at 384 MHz
	 * while 50-60% busy (runs/gpufix-1/20261114-231349, 73-107 s). The cap stays the 100 ms temperature check's (hot:
	 * two levels down; too hot: the lowest level), so the boost never runs above it. mach_absolute_time is the
	 * uptime here (it starts at 0 on macOS). After lenzhang's PianoThermal piano-cpufreq-boost=S
	 * (github.com/lenzhang/UniXNU-xiaomipad8pro 085c4b4, BSD-2-Clause-Patent), written here. Lines "icecpu: boost".
	 */
	(void)PE_parse_boot_argn("icecpu_leeway", &rest_leeway, sizeof(rest_leeway));        /* S16 K4 CL-09 */
	(void)PE_parse_boot_argn("icethermal_iopm", &iopm_on, sizeof(iopm_on));              /* S16 K4 PT-03 */
	(void)PE_parse_boot_argn("icethermal_heatonly", &heatonly, sizeof(heatonly));        /* S17 E16-02 */
	(void)PE_parse_boot_argn("icethermal_iopmhot", &iopmhot, sizeof(iopmhot));           /* INST17R6 F-066 */
	(void)PE_parse_boot_argn("icethermal_2read", &two_read, sizeof(two_read));           /* INST17R6 F-071 */
	say("heat: icethermal_iopmhot=%u: the IOPM warning 5 and the speed limit %s; icethermal_2read=%u: pressure level 1 %s\n", iopmhot,
	    iopmhot != 0 ? "only while the hottest die reading is at or over the cap's release temperature" : "from the cap alone, as before",
	    two_read, two_read != 0 ? "needs two consecutive reads at its trip" : "on one read, as before");
	(void)PE_parse_boot_argn("icetsens_sysctl", &tsens_sysctl, sizeof(tsens_sysctl));    /* S17 E16-03 */
	tsens_sysctl_on = tsens_sysctl != 0;
	say("heat: icethermal_heatonly=%u: the IOPM warning comes from %s; icetsens_sysctl=%u: hw.iceland.tsens_* %s\n", heatonly,
	    heatonly != 0 ? "the thermal cap, the gear and the die temperature only (not the efficiency ceiling): 100 % while nothing is capped" :
	    "any ceiling (the old rule)", tsens_sysctl, tsens_sysctl != 0 ? "read only, from the governor's own readings" : "off");
	(void)PE_parse_boot_argn("icecpu_boost", &boost_s, sizeof(boost_s));
	if (boost_s != 0) {
		boost_s = boost_s > 600 ? 600 : boost_s;
		nanoseconds_to_absolutetime((uint64_t)boost_s * NSEC_PER_SEC, &boost_until);
		say("boost: every domain at its thermal cap until %u s of uptime\n", boost_s);
		/*
		 * S16 K4 PT-01 (15 Dec 2026, the owner approved changing the boost), boot-arg icecpu_boostend (code default 1; =0 = the
		 * boost exactly as before): the 80-86 C boot peak (uptime 40-50 s, SURV14 PT) is this boost on top of the launchd storm,
		 * so the boost now (1) runs at the firmware's sustained level (top_sustained, read from OUR SCMI domain attributes; never
		 * above the tick's thermal limit), (2) steps one level down on each temperature reading at or above soft_deci (75.0 C,
		 * our own icecpu_ceil start), (3) ends for good at 80.0 C (our own icecpu_rise line) or at the first frame the direct
		 * scanout route showed (the desktop lit), and (4) keeps the 45 s bound. A lower vote only; it never raises anything.
		 * Sheng's way first: UniXNU-sheng CpuFreqProbe.cpp latches its boost off when hot (BSD-2-Clause-Patent; its 95 / 90 C
		 * are its own); method also lenzhang PianoThermal BoostBackoff and KMUIPRO IcelandCpuFreqProbe (steps, an end, never up
		 * again; their degrees and levels are not taken). Lines "icecpu: boost: ...".
		 */
		(void)PE_parse_boot_argn("icecpu_boostend", &boostend, sizeof(boostend));		say("boost: icecpu_boostend=%u: %s\n", boostend, boostend != 0 ?
		    "the sustained level, a step down a reading from 75.0 C, over at 80.0 C or at the first desktop frame" :
		    "every domain at its thermal cap until the bound, as before");
	}
	/*
	 * P123-55 (23 Dec 2026), boot-arg icecpu_startcap=AABB (built in 0 = off): while the boost runs, domain 0 at most at level AA and domain 1
	 * at most at level BB, one more limit beside the others; it ends with the boost. 2219 is the other port's start (3033 / 3763 MHz):
	 * zhangxucheng018/UniXNU-iceland ed9dc17c91 package/power/IcelandCpuFreqProbe.cpp:374 (BSD-2-Clause-Patent; the two numbers, no code).
	 * Why it is off: our four newest starts reach the first picture after 16.2 to 20.4 s at 3362 / 3412 MHz on average, so the cap would
	 * take a tenth from the six cores while the chip is still cool; afterwards (2720 / 2898 MHz at 80 C) it is above what the heat allows.
	 */
	if (boost_s != 0 && PE_parse_boot_argn("icecpu_startcap", &startcap, sizeof(startcap)) && startcap != 0) {
		if (knob_ok(KN_STARTCAP, (int)startcap)) {
			say("boost: icecpu_startcap=%u: at most %u / %u MHz while it runs\n", startcap, dom[0].khz[startcap / 100] / 1000,
			    dom[1].khz[startcap % 100] / 1000);
		} else {
			say("boost: icecpu_startcap=%u refused: AABB, each 12 to %u / %u\n", startcap, dom[0].top_sustained, dom[1].top_sustained);
			startcap = 0;
		}
	}
	knob[KN_STARTCAP] = startcap;
	start_words[0] = startcap;
	/*
	 * PERF1 item 7 (8 Dec, PORTQ O3), boot-arg icecpu_bootddr=1 (built in =1, pexpert/arm/pe_builtin_args.c; icecpu_bootddr=0
	 * on a line = as before): while the boot boost (icecpu_boost, item 5) runs, MC0 (DDR) ONLY is voted at our 16500000 kB/s
	 * step (icecpu_ddr's mode-1 high step = the GPU table's 1000 MHz entry), IB in MC0's units, AB 0, from the APPS RSC
	 * (hakios_iceland_rpmh_bcm_cmd, the BCM command iceddr_disp already sends). NO SH0, no ACV, nothing of the LLCC. When the
	 * boost ends the DDR paths take over at once (iceddr_cpu / iceddr_disp / icecpu_ddr, no longer waiting for the first
	 * SwapEnd: this vote replaced the boot chain's); with none of them on, a lit display keeps iceddr_disp's 2.5 GB/s floor,
	 * a dark one is released. Sheng's way first: UniXNU-sheng 6b3365a (CpuFreqProbe.cpp applyMemBcmTier, BSD-2-Clause-Patent):
	 * the CPU governor votes memory bandwidth on BCMs from the APPS RSC (MC0 + SH0 there; MC0 only here). Methods: iceland018
	 * 4b85b1e (bus level 11 for the first 45 s of boot, SM8850, facts only) and piano's boot-time notes (lenzhang, boot tasks
	 * 1.2-2.4x faster with DDR held, per the PORTQ survey). No new write kind. Lines "icecpu: ddr: boot: ...".
	 */
	(void)PE_parse_boot_argn("icecpu_bootddr", &bootddr, sizeof(bootddr));
	if (bootddr == 1 && boost_s != 0 && ddr_mode == 0) {
		const uint32_t cmd = 1u << 30 | 1u << 29 | (ddr_cmd(16500000) & 0x3fffu);
		const int r = hakios_iceland_rpmh_bcm_cmd("MC0", cmd);

		bootddr_on = r == 0;
		ddr_boot_replaced = bootddr_on;
		say("ddr: boot: icecpu_bootddr=1: MC0 %#x (16500000 kB/s) until the boot boost ends (%u s): %d%s\n", cmd, boost_s, r,
		    r == 0 ? "" : " (not sent: the boot chain's vote stands)");
	}
	if (ddr_mode != 0) {
		say("ddr: the processors' MC0 / SH0 vote: %u kB/s while drawing or touched, %u kB/s otherwise (icecpu_ddr=%u); "
		    "nothing sent before the first SwapEnd\n", ddr_steps[ddr_mode > 2 ? 2 : ddr_mode].hi_kbps,
		    ddr_steps[ddr_mode > 2 ? 2 : ddr_mode].lo_kbps, ddr_mode);
	}
	if (head < 100 || head > 400) {
		head = HEAD_DEFAULT;
	}
	nanoseconds_to_absolutetime(200 * NSEC_PER_MSEC, &ui_window);
	say("governor: headroom %u%%, ui floor levels %u / %u (while a SwapEnd came in the last 200 / %u ms%s)\n", head, uifloor[0],
	    uifloor[1], hold1_ms, touch_floor ? " or a finger was down: icecpu_touch=1" : "");
	/*
	 * w4-perf, boot-arg ice_floor_yield=1 (default off): the ui floors yield to the pressure level. The floors are
	 * 2745 MHz on domain 0 and 726 MHz on the GPU, built in on macOS; the target lowers the CPU floor to 1996.8 MHz at
	 * moderate, removes it at heavy, and removes the GPU floor at trapping (hakios_iceland_gpu.c). yield_floor[d] is
	 * the lowest level of d whose clock is at or above 1996.8 MHz, computed here once, after the level tables exist:
	 * at pressure level 1 a floor is at most that level, from level 2 it is not applied at all. Yielding only ever
	 * lowers a vote, never raises one: the thermal cap still wins, and a floor already below 1996.8 MHz stays as it is.
	 */
	if (yield != 0) {
		for (uint32_t d = 0; d < domains; d++) {
			uint32_t f = dom[d].levels ? dom[d].levels - 1 : 0;

			for (uint32_t l = 0; l < dom[d].levels; l++) {
				if (dom[d].khz[l] >= 1996800) {
					f = l;
					break;
				}
			}
			yield_floor[d] = f;
		}
		say("ui floor yields: ice_floor_yield=1: at pressure level 1 the ui floor is at most level %u (domain 0, %u MHz) / "
		    "level %u (domain 1, %u MHz); from level 2 no ui floor\n", yield_floor[0], dom[0].khz[yield_floor[0]] / 1000,
		    yield_floor[1], dom[1].khz[yield_floor[1]] / 1000);
	}
	(void)PE_parse_boot_argn("icecpuload", &load, sizeof(load));
	if (load) {
		thread_t th;

		if (kernel_thread_start(load_thread, NULL, &th) == KERN_SUCCESS) {
			thread_deallocate(th);
		}
	}
	nanoseconds_to_absolutetime(20 * NSEC_PER_MSEC, &window);
	for (int c = 0; c < cpus && c < 8; c++) {
		last_idle[c] = hakios_cpu_idle_mach(c);
	}
	last_t = mach_absolute_time();
	say("governor: started (domains at level 0, caps %u/%u, every 20 ms; thermal %u/%u/%u tenths C, one level up a second)\n",
	    cap[0], domains > 1 ? cap[1] : 0, cool_deci, capstart_deci, too_hot_deci);
	if (hakios_pelt_start()) {      /* KIT3 G4 */
		say("icecpu_pelt=1: per-thread utilisation (32 ms half-life) from the context-switch callout; each cluster's demand is "
		    "the larger of its busiest core's window and its threads' utilisation\n");
	}
	if (trips != 0) {
		say("trips: icecpu_trips=1: the 100 ms check as always, and every 20 ms: one more level down while rising above %u.%u C, "
		    "two from 105 C, at most DT state 14 from 112 C, the lowest from 114 C or above %u.%u C; with the clusters' cache "
		    "and QMX sensors (tsens0 / tsens2)\n", capstart_deci / 10, capstart_deci % 10, too_hot_deci / 10, too_hot_deci % 10);
	}
	for (;;) {
		uint64_t now, span, busiest[DOMAINS_MAX] = { 0 }, fi_busy[DOMAINS_MAX] = { 0 };
		const bool long_tick = therm_rest;      /* PMT1: this tick is the long rest */

		/*
		 * MERGE (kit2-all): PMT1's long rest first (taken only on a quiet screen), else WS1's ramp wait, else the old
		 * delay. With both words on, hakios_ui_kick also ends the long rest (hakios_iceland_tsens_irq_kick), so an
		 * animation's first SwapEnd / finger / key wakes the governor at once from either wait.
		 */
		if (long_tick) {
			therm_kicks += hakios_iceland_tsens_irq_wait();         /* PMT1 icetherm_irq: a threshold crossed ends it */
			therm_rests++;
		} else if (fpoll_ms != 0 && !rest_now &&
		    ((hakios_ui_swap_at != 0 && mach_absolute_time() - hakios_ui_swap_at < ui_window) ||
		    /* PEER1 2.1 (the block at icecpu_fpoll's parse): a QUANTUM_EXPIRY stamp kept within the last
		     * 40 ms also subdivides this wait (a hog's quanta keep refreshing it; age, not consumption,
		     * gates entry -- the tick below already accounted its window) */
		    (qexp_on != 0 && __atomic_load_n(&hakios_qexp_at, __ATOMIC_ACQUIRE) != 0 &&
		    mach_absolute_time() - __atomic_load_n(&hakios_qexp_at, __ATOMIC_ACQUIRE) < qexp_hot_abs))) {
			/*
			 * APP3 R6 icecpu_fpoll (the block at its parse): this tick's 20 ms in polls of fpoll_ms, each one may raise a
			 * domain; WS1's ramp wakeup (iceramp=1) still ends the wait and runs the tick at once.
			 */
			uint64_t fp_idle[8] = { 0 }, fp_t = mach_absolute_time();

			for (int c = 0; c < cpus && c < 8; c++) {
				fp_idle[c] = hakios_cpu_idle_mach(c);
			}
			for (;;) {
				uint64_t gone = 0, fp_busy[DOMAINS_MAX] = { 0 };
				uint32_t wait_ms;

				absolutetime_to_nanoseconds(mach_absolute_time() - last_t, &gone);
				if (gone >= 20 * NSEC_PER_MSEC) {
					break;
				}
				wait_ms = (uint32_t)((20 * NSEC_PER_MSEC - gone + NSEC_PER_MSEC - 1) / NSEC_PER_MSEC);
				const bool last_poll = wait_ms <= fpoll_ms;

				wait_ms = last_poll ? wait_ms : fpoll_ms;
				if (hakios_ui_ramp & 3u) {
					/* KERNPERF #6: arm the want bit so hakios_ui_kick delivers (and bumps the sequence); a kick
					 * racing this assert is caught at the next poll boundary at worst (wait_ms away), never a
					 * lost tick -- the tick body's own stamps (swap/touch/hid) still apply its floors then. */
					__atomic_fetch_or(&hakios_ui_ramp, 4u, __ATOMIC_SEQ_CST);
					(void)assert_wait_timeout((event_t)&hakios_ui_ramp, THREAD_UNINT, wait_ms, NSEC_PER_MSEC);
					const wait_result_t wr = thread_block(THREAD_CONTINUE_NULL);

					__atomic_fetch_and(&hakios_ui_ramp, ~4u, __ATOMIC_RELEASE);
					if (wr == THREAD_AWAKENED) {
						break;                  /* WS1: a kick: the tick now */
					}
				} else {
					delay_for_interval(wait_ms, NSEC_PER_MSEC);
				}
				if (last_poll || shutdown_latched) {
					break;                          /* the tick itself measures this last stretch */
				}
				const uint64_t fn = mach_absolute_time(), fs = fn - fp_t;

				fp_t = fn;
				fpoll_polls++;
				if (fs == 0) {
					continue;
				}
				for (int c = 0; c < cpus && c < 8; c++) {
					const uint64_t idle = hakios_cpu_idle_mach(c), di = idle - fp_idle[c];
					const int cl = hakios_cpu_cluster(c);
					const uint64_t busy = fs > di ? (fs - di) * 1000 / fs : 0;

					fp_idle[c] = idle;
					if (cl >= 0 && (uint32_t)cl < domains && busy > fp_busy[cl]) {
						fp_busy[cl] = busy;
					}
				}
				for (uint32_t d = 0; d < domains; d++) {
					const uint64_t khz = dom[d].khz[cur[d]];
					uint64_t want = khz * fp_busy[d] * head / 100000;
					uint32_t next = cur[d];

					if (fp_busy[d] > 900 && want < 2 * khz) {
						want = 2 * khz;         /* the tick's own rule */
					}
					while (next < limits[d] && dom[d].khz[next] < want) {
						next++;
					}
					if (rise != 0 && temp_now_deci[d] > 800 && next > cur[d] + rise) {
						next = cur[d] + rise;   /* icecpu_rise, as on the tick */
					}
					if (next > cur[d]) {
						if (fpoll_lines++ < 32) {
							uint64_t fs_ns = 0;

							absolutetime_to_nanoseconds(fs, &fs_ns);
							icequiet_stat(say, "fpoll: domain %u level %u -> %u (%u MHz), busy %llu.%llu%% over %llu us\n", d, cur[d], next,
							    (uint32_t)(dom[d].khz[next] / 1000), fp_busy[d] / 10, fp_busy[d] % 10, fs_ns / 1000);
						}
						gov_set(d, next);
						cur[d] = next;
						quiet[d] = 0;
						fpoll_raises++;
					}
				}
			}
		} else if (hakios_ui_ramp & 3u) {
			/* WS1 iceramp=1, and KERNPERF #6 by default (bit 1): the tick's wait is a wake-sequence wait on
			 * hakios_ui_ramp (fuxi governorThread's shape, re-derived): snapshot the delivered-wake sequence
			 * (bits >= 3) and the HID stamps, arm the want bit, re-check both (a kick that landed between the
			 * snapshot and the arm ends the wait before it starts), else assert_wait with the tick's own
			 * timeout (rest_ms on a rest tick, else 20 ms) and clear_wait when the sequence or a stamp moved
			 * under the wait -- the tick body below then reads the fresh stamps itself. Neither moved: the
			 * timeout fired and thread_block returns it. Spurious wakeups cost one early tick at most (the
			 * stamps gate every floor), bounded by the kick's 50 ms same-source throttle. */
			const uint32_t seen_seq = __atomic_load_n(&hakios_ui_ramp, __ATOMIC_ACQUIRE) >> 3;
			const uint64_t seen_touch = hakios_ui_touch_at > hakios_ui_htouch_at ? hakios_ui_touch_at : hakios_ui_htouch_at;
			const uint64_t seen_hid = hakios_ui_hid_at;

			__atomic_fetch_or(&hakios_ui_ramp, 4u, __ATOMIC_SEQ_CST);
			if ((__atomic_load_n(&hakios_ui_ramp, __ATOMIC_ACQUIRE) >> 3) != seen_seq ||
			    (hakios_ui_touch_at > hakios_ui_htouch_at ? hakios_ui_touch_at : hakios_ui_htouch_at) != seen_touch ||
			    hakios_ui_hid_at != seen_hid) {
				__atomic_fetch_and(&hakios_ui_ramp, ~4u, __ATOMIC_RELEASE);
			} else {
				if (rest_now && rest_leeway != 0 && rest_ms >= 8) {
					/* S16 K4 CL-09 (S11-116) icecpu_leeway (code default 1; =0 off): the static screen's tick, a quarter of it of leeway;
					 * a touch / key / swap kick still ends the wait at once (hakios_ui_ramp), the 20 ms tick of a lit, moving screen has none */
					(void)assert_wait_timeout_with_leeway((event_t)&hakios_ui_ramp, THREAD_UNINT, TIMEOUT_URGENCY_SYS_NORMAL |
					    TIMEOUT_URGENCY_LEEWAY, rest_ms, rest_ms / 4, NSEC_PER_MSEC);
				} else {
					(void)assert_wait_timeout((event_t)&hakios_ui_ramp, THREAD_UNINT, rest_now ? rest_ms : 20, NSEC_PER_MSEC);
				}
				if ((__atomic_load_n(&hakios_ui_ramp, __ATOMIC_ACQUIRE) >> 3) != seen_seq ||
				    (hakios_ui_touch_at > hakios_ui_htouch_at ? hakios_ui_touch_at : hakios_ui_htouch_at) != seen_touch ||
				    hakios_ui_hid_at != seen_hid) {
					clear_wait(current_thread(), THREAD_AWAKENED);
				} else {
					(void)thread_block(THREAD_CONTINUE_NULL);
				}
				__atomic_fetch_and(&hakios_ui_ramp, ~4u, __ATOMIC_RELEASE);
			}
		} else {
			delay_for_interval(rest_now ? rest_ms : 20, NSEC_PER_MSEC);      /* ELD1 icecpu_rest: the static screen's tick */
		}
		rests += rest_now;
		now = mach_absolute_time();
		span = now - last_t;
		last_t = now;
		const uint64_t work_at = now;
		if (fixtest == 1) {
			uifloor[1] = knob[KN_FLOOR1];           /* P123-53: what a test wrote since the last tick */
			startcap = knob[KN_STARTCAP];
			ceil_on = knob[KN_CEIL];
			gearoff = knob[KN_GEAROFF];
			shell_test = knob[KN_SHELL];
		}
		for (int c = 0; c < cpus && c < 8; c++) {
			uint64_t idle = hakios_cpu_idle_mach(c), di = idle - last_idle[c];
			int cl = hakios_cpu_cluster(c);
			uint64_t busy;

			last_idle[c] = idle;
			busy = span > di ? (span - di) * 1000 / span : 0;   /* per mille */
			if (cl >= 0 && (uint32_t)cl < domains && busy > busiest[cl]) {
				busiest[cl] = busy;
			}
		}
		if (flooridle != 0) {
			for (uint32_t d = 0; d < domains; d++) {
				fi_busy[d] = busiest[d];    /* GAIN9 item 7: the raw window busy, before pelt raises it */
			}
		}
		if (__atomic_load_n(&hakios_pelt_on, __ATOMIC_ACQUIRE)) {
			/* KIT3 G4, icecpu_pelt=1 (hakios_iceland_amp.c): a cluster's demand is also its threads' utilisation */
			static uint32_t pelt_raised[DOMAINS_MAX], pelt_ticks, pelt_top[DOMAINS_MAX], pelt_lines;
			static uint64_t pelt_said;

			for (int c = 0; c < cpus && c < 8; c++) {
				const int cl = hakios_cpu_cluster(c);
				const uint32_t u = hakios_pelt_sample((unsigned)c, now);

				if (cl >= 0 && (uint32_t)cl < domains) {
					pelt_top[cl] = u > pelt_top[cl] ? u : pelt_top[cl];
					if (u > busiest[cl]) {
						busiest[cl] = u;
						pelt_raised[cl]++;
					}
				}
			}
			uint64_t pelt_ns = 0;

			pelt_ticks++;
			if (pelt_said != 0) {
				absolutetime_to_nanoseconds(now - pelt_said, &pelt_ns);
			}
			if (pelt_said == 0) {
				pelt_said = now;
			} else if (pelt_ns >= (pelt_lines < 3 ? 10ull : 60ull) * NSEC_PER_SEC) {
				icequiet_stat(say, "pelt: %u ticks, %llu switches; raised d0 %u d1 %u; top util d0 %u.%u%% d1 %u.%u%%\n", pelt_ticks,
				    (unsigned long long)__atomic_load_n(&hakios_pelt_switches, __ATOMIC_RELAXED), pelt_raised[0],
				    domains > 1 ? pelt_raised[1] : 0, pelt_top[0] / 10, pelt_top[0] % 10, domains > 1 ? pelt_top[1] / 10 : 0,
				    domains > 1 ? pelt_top[1] % 10 : 0);
				pelt_lines++;
				pelt_said = now;
				pelt_ticks = 0;
				bzero(pelt_raised, sizeof(pelt_raised));
				bzero(pelt_top, sizeof(pelt_top));
			}
		}
		tick++;
		if (bootddr_on && (boost_until == 0 || now >= boost_until)) {
			bootddr_on = false;             /* PERF1 item 7: the boot boost is over, the DDR paths below from this tick */
			if (ddr_mode == 0 && ddr_cpu != 1 && ddr_disp != 1) {
				const bool lit = !native_legacy_display_dark() || hakios_iceland_dp_lit();
				const uint32_t cmd = lit ? (1u << 30 | 1u << 29 | (ddr_cmd(ddr_disp_floor()) & 0x3fffu)) : 1u << 30;
				const int r = hakios_iceland_rpmh_bcm_cmd("MC0", cmd);

				say("ddr: boot: over: MC0 %#x (%s): %d\n", cmd, lit ? "the display floor" : "released", r);
			} else {
				say("ddr: boot: over: the DDR paths vote from here (iceddr_cpu %u, iceddr_disp %u, icecpu_ddr %u)\n", ddr_cpu,
				    ddr_disp, ddr_mode);
			}
		}
		uf_tick(now);                           /* S13 NB-UF1: the underrun floor's state, before the DDR paths vote */
		if (bootddr_on) {
			/* PERF1 item 7: the boot's MC0 vote holds; nothing else votes DDR from here until the boost ends */
		} else if (ddr_mode != 0) {                    /* 20y: the processors' own DDR / LLCC vote */
			bool ui = (hakios_ui_swap_at != 0 && now - hakios_ui_swap_at < ui_window) ||
			    (hakios_ui_touch_at != 0 && now - hakios_ui_touch_at < ui_window);

			ddr_tick(ui, ddr_mode);
		} else if (ddr_cpu == 1) {              /* PERF1 item 2: MC0 follows the CPUs (the display floor folded in) */
			ddr_cpu_tick((uint32_t)(dom[0].khz[cur[0]] / 1000), domains > 1 ? (uint32_t)(dom[1].khz[cur[1]] / 1000) : 0,
			    ddr_disp == 1, &ddr_cpu_lines);
		} else if (ddr_disp == 1 || hakios_iceland_usb_ddr_ib_kbps != 0 || ddr_disp_sent != 0) {
			/* APP2 #11: the display's DDR floor (icecpu_ddr's own vote wins); DPX item 4: USB's vote too */
			ddr_disp_tick(ddr_disp == 1, &ddr_disp_sent, &ddr_disp_lines);
		}
		if (hakios_iceland_gpu_ddr_floor_kbps != 0 || hakios_iceland_gpu_ddr_floor_ack != 0) {
			/* GAIN8 item 7: only the MC0 paths above that fold the floor in may say it is carried */
			const bool folds = !bootddr_on && ddr_mode == 0 && (ddr_cpu == 1 || ddr_disp == 1 ||
			    hakios_iceland_usb_ddr_ib_kbps != 0 || ddr_disp_sent != 0);
			/* "dark" (no floor needed) only where the paths above know it: iceddr_disp on and no display lit */
			const bool dark = folds && ddr_disp == 1 && native_legacy_display_dark() && !hakios_iceland_dp_lit();

			ddr_gpu_floor_ack(!dark, folds ? ddr_disp_kbps : 0);
		}
		const bool base = tick % 5 == 0 || long_tick;   /* the default's 100 ms check (PMT1: every long rest's tick too) */
		const bool booting = bootcap_until != 0 && now < bootcap_until;        /* w5-thermal: icecpu_bootcap=S */
		if (trips != 0 || ceil_on != 0 || booting || base) {  /* temperatures: every 100 ms (trips / ceil / bootcap: every 20 ms) */
			for (uint32_t d = 0; d < domains; d++) {
				int32_t t = (trips != 0 || ceil_on != 0 || booting) ? domain_temp_max(d) : domain_temp(d);

				temp_now_deci[d] = t;           /* w3-power: for the thermal level (thermal-level=1) */
				temp_checks++;                  /* CHK TH1: the readings are fresh */
				if (boostend != 0 && boost_until != 0 && now < boost_until && t >= (int32_t)soft_deci &&
				    boost_down[d] < dom[d].top_sustained) {
					boost_down[d]++;                /* S16 PT-01: one level down per reading from 75.0 C, never up again */
					if (boost_steps++ < 40) {
						say("boost: step: d%u at %d.%d C: level %u of the sustained %u\n", d, t / 10, t % 10,
						    dom[d].top_sustained - boost_down[d], dom[d].top_sustained);
					}
				}
				if (booting && t >= (int32_t)bootcap_deci && sticky[d] > sticky_floor[d]) {
					sticky[d]--;                    /* icecpu_bootcap: down a level, and it stays down */
					if (sticky_steps++ < 40) {
						say("bootcap: d%u at %d.%d C: level %u\n", d, t / 10, t % 10, sticky[d]);
					}
				}
				if (base) {
					/* the default's rule, unchanged, on every fifth tick -- with icecpu_trips too */
					if (t > (int32_t)too_hot_deci) {
						cap[d] = 0;
					} else if (t > (int32_t)capstart_deci) {
						cap[d] = cap[d] > 2 ? cap[d] - 2 : 0;
					} else if (t < (int32_t)cool_deci && cap[d] < dom[d].top_sustained &&
					    now - last_rise[d] >= rise_interval) {
						cap[d]++;               /* one level a second, not one a 100 ms check (G3) */
						last_rise[d] = now;
					}
				} else if (trips != 0) {
					/* icecpu_trips only: the four checks between two of the default's */
					if (t > (int32_t)too_hot_deci) {
						cap[d] = 0;
					} else if (t >= 1050) {
						cap[d] = cap[d] > 2 ? cap[d] - 2 : 0;   /* Linux's alert0: two levels, rising or not */
					} else if (t > (int32_t)capstart_deci && t > trip_prev[d]) {
						/*
						 * still rising: one more level now, and one more for every 2 C it rose in these 20 ms, at most
						 * four. perf1 (runs/w4-perf-1-read/20261116-062457, without icecpu_trips or icecpu_top) had the
						 * prime pair at 101.5 C in the governor's second report, in the boot's first burst at the top
						 * level: the faster it rises, the more it takes.
						 */
						const uint32_t step = 1 + MIN((uint32_t)(t - trip_prev[d]) / 20, 3u);

						cap[d] = cap[d] > step ? cap[d] - step : 0;
					}
				}
				if (trips != 0) {
					if (t >= 1140) {
						cap[d] = 0;                             /* the board's lowest-clock trip */
					} else if (t >= 1120 && dom[d].levels > 14) {
						/*
						 * CPUSCALE2 W14: DT cooling state 14 at alert1 (112 C; flat.dts
						 * :8240-8243 d0, :9137-9140 d1, cooling-device state 0x0e).
						 * Linux cooling states count down from the top level:
						 * state = (levels - 1) - SCMI index, so state 14 is SCMI
						 * index (levels - 1) - 14 -- 13 on d0 (28 levels), 14 on d1
						 * (29 levels). The old top_sustained - 14 gave 13 on d0 only
						 * by accident (its sustained level is its top, 27) and 12 on
						 * d1 (sustained 26, two levels deeper than the DT at 112 C
						 * on the prime domain).
						 */
						const uint32_t at14 = dom[d].levels - 1 - 14;

						if (cap[d] > at14) {
							cap[d] = at14;
						}
					}
					trip_prev[d] = t;
				}
			}
			if (ceil_on != 0) {
				/*
				 * w5-thermal, icecpu_ceil=1: a proportional ceiling between 75.0 C and the 90 C hot limit on the
				 * temperature 100 ms ahead -- pred = t + (t - t100), the rise of the last 5 ticks continued -- so a
				 * climb that would cross 90 C is answered while it is still 80-89 C. Runs/w4-perf-2b-trips-yield: the
				 * rise limit never engaged (the domains reached their top at 36-70 C, then the die rose ~20 C a s).
				 * Down at once, up one level every 100 ms, never under ceil_floor (1996.8 MHz) and never over top.
				 *
				 * P123-55 (23 Dec 2026), icecpu_ceil=2 (off): half of that rise, 50 ms ahead. A core that begins to work heats its
				 * sensor along a curve that flattens within a tenth of a second; the straight line through the last 100 ms ends far
				 * above it, so every such step takes the prime pair down by levels it needs a second to climb back. In our four newest
				 * starts that turned the clocks round up to 54 times in 5 s and held the prime pair at 2898 MHz on average, where its
				 * 78 C alone allow level 23, 4185 MHz. The 90 C rule, the trips at 105, 112 and 114 C and the power-off do not look
				 * ahead: unchanged.
				 */
				for (uint32_t d = 0; d < domains; d++) {
					const int32_t t = temp_now_deci[d];
					const int32_t t100 = ceil_hist_n >= CEIL_TICKS ? ceil_hist[d][ceil_hist_at] : t;
					const int32_t rise = t > t100 ? t - t100 : 0;   /* (no reading, -1000: no rise) */
					const int32_t pred = t + (ceil_on == 2 ? rise / 2 : rise);      /* P123-55: the block above */
					const uint32_t top = dom[d].top_sustained;
					const uint32_t low = ceil_floor[d] > top ? top : ceil_floor[d];
					uint32_t want;

					ceil_hist[d][ceil_hist_at] = t;
					if (pred <= (int32_t)soft_deci) {
						want = top;
					} else if (pred >= (int32_t)capstart_deci) {
						want = low;
					} else {
						const uint32_t span = capstart_deci - soft_deci;

						want = top - ((uint32_t)(pred - (int32_t)soft_deci) * (top - low) + span - 1) / span;
					}
					if (want < low) {
						want = low;
					} else if (want > top) {
						want = top;
					}
					if (want < pceil[d]) {
						pceil[d] = want;        /* a lower ceiling at once: the vote below obeys it this tick */
					} else if (want > pceil[d] && now - ceil_up[d] >= ceil_interval) {
						pceil[d]++;             /* one level up every 100 ms */
						ceil_up[d] = now;
					}
				}
				ceil_hist_at = (ceil_hist_at + 1) % CEIL_TICKS;
				if (ceil_hist_n < CEIL_TICKS) {
					ceil_hist_n++;
				}
			}
			if (base) {
				/* w4-perf: the pressure level (its trips: see its block above), after the caps, on the 100 ms check */
				int32_t hottest = temp_now_deci[0];
				const int32_t soc = hakios_iceland_tsens_soc_deci();

				if (temp_now_deci[1] > hottest) {
					hottest = temp_now_deci[1];
				}
				if (soc > hottest) {
					hottest = soc;
				}
				{
					uint32_t nl = pressure_step(hottest, ice_die_level, ice_die_trip, ice_die_hyst);

					/*
					 * INST17R6 F-071, icethermal_2read (code default 1; =0 off): the first rise from level 0 needs two consecutive
					 * 100 ms reads at the trip (cinst17r2 kmsg 277.3 s and 300.58 s: 74.5 -> 92.6 -> 74.5 C inside 100 ms, each
					 * spike put d0's ui floor at pressure level 1). Higher levels and every fall are immediate. Method: ios-hyper
					 * thermal.c's silent-sensor rule (the owner's survey; own observation, no code taken).
					 */
					if (two_read != 0 && ice_die_level == 0 && nl >= 1) {
						if (!die_rise_armed) {
							die_rise_armed = true;
							die_spikes++;
							if (die_spikes <= 8) {
								say("pressure: a single read of %d.%d C is not level 1 yet (icethermal_2read=1, %u so far)\n",
								    hottest / 10, hottest < 0 ? -hottest % 10 : hottest % 10, die_spikes);
							}
							nl = 0;
						} else {
							die_rise_armed = false;
						}
					} else {
						die_rise_armed = false;
					}
					ice_die_level = nl;
				}
				tsens_hot_pub = hottest;                /* S17 E16-03: what the governor just read, for hw.iceland.* */
				tsens_soc_pub = soc;
				if (tick % 250 == 0) {          /* every 50th 100 ms check: 5 s, the battery's temperature changes slowly */
					const int t = redwood_battery_temperature();

					battery_c = t;
					tsens_batt_pub = t <= -273 ? -1000 : t * 10;    /* S17 E16-03 */
					/*
					 * w5-thermal, icecpu_gears=1: with stock's gears the shell level comes from the gear (below), not
					 * from the battery's own 41 / 45 / 51 C trips.
					 */
					if (gears == 0) {
						ice_shell_level = t <= -273 ? 0 :
						    pressure_step(t * 10, ice_shell_level, ice_shell_trip, ice_shell_hyst);
					}
					/* w4-perf: ice_shutdown=1: 70 C battery (Linux's skin critical trip) on two readings in a row */
					if (shutdown != 0 && !shutdown_done) {
						battery_hot = t >= 70 ? battery_hot + 1 : 0;
						if (battery_hot >= 2) {
							shutdown_why = 2;       /* acted on by the per-tick check below */
						}
					}
				}
				if (gears != 0) {
					/*
					 * w5-thermal, icecpu_gears=1: the shell is stock's own fallback, the battery + 2.0 C (bat_bias),
					 * or the lab switch icecpu_shell_test=D. Read on every 100 ms check
					 * from the last battery reading (the gauge itself is read every 5 s above), so the test value acts
					 * from the first check. No reading and no test: no gear change (the gear stays).
					 */
					int32_t front = -1000;

					if (shell_front != 0) {
						/*
						 * w5-shell, icecpu_shell=1: stock's "front" shell model (horae, build/wf/thermal/REPORT.md
						 * section 1c, the steady-state row): 0.38 skin - 0.08 wlan + 0.70 board + 0.02 chg_cp - 1.4 C,
						 * from the PMIC ADC's thermistors (iceskin=2 arms them; hakios_iceland_buttons.c converts with
						 * Linux's adcmap7_100k). chg_cp is not armed: its 0.02 goes to board, its nearest neighbour.
						 * Any of the three missing: the battery fallback below, as before.
						 */
						const int32_t skin = hakios_iceland_skin_deci(0), board = hakios_iceland_skin_deci(1);
						const int32_t wlan = hakios_iceland_skin_deci(3);

						if (skin > -1000 && board > -1000 && wlan > -1000) {
							front = (380 * skin - 80 * wlan + 720 * board) / 1000 - 14;
						}
						if ((front > -1000) != shell_front_live || tick % 1500 == 0) {
							char a[16], b[16], c[16], s[16];

							shell_front_live = front > -1000;
							if (shell_lines++ < 60) {
								say("shell: %s %s C (skin %s, board %s, wlan %s; battery %d C)\n",
								    shell_front_live ? "front model" : "no thermistors: battery +",
								    deci_str(s, sizeof(s), shell_front_live ? front : (int32_t)shell_bias),
								    deci_str(a, sizeof(a), skin), deci_str(b, sizeof(b), board),
								    deci_str(c, sizeof(c), wlan), battery_c);
							}
						}
					}
					if (front > -1000) {
						gear_shell_deci = front;
					} else {
						gear_shell_deci = battery_c <= -273 ? -1000 : battery_c * 10 + (int32_t)shell_bias;
					}
					if (shell_test != 0 && (int32_t)shell_test > gear_shell_deci) {
						gear_shell_deci = (int32_t)shell_test;
					}
					if (gear_shell_deci > -1000) {
						const int g = gears_step(gear, gear_shell_deci);
						const int e = gears_eff(g, __atomic_load_n(&hakios_pm_lpm, __ATOMIC_RELAXED) != 0 ? 0 : gearoff);

						if (g != gear || e != gear_eff) {
							char s[16];

							gear = g;
							gear_eff = e;
							for (uint32_t d = 0; d < domains; d++) {
								gear_level[d] = gears_level(d, gear_eff, dom[d].top_sustained);
							}
							if (gear_lines++ < 100) {
								say("gear %d (shell %s C): d0 <= %u MHz, d1 <= %u MHz\n", gear,
								    deci_str(s, sizeof(s), gear_shell_deci), dom[0].khz[gear_level[0]] / 1000,
								    dom[1].khz[gear_level[1]] / 1000);
							}
						}
					}
					/* Android's MODERATE 8 / SEVERE 10 / CRITICAL 13 on the gear, as the shell level */
					ice_shell_level = gear >= 13 ? 3 : gear >= 10 ? 2 : gear >= 8 ? 1 : 0;
				}
				if (yield != 0) {               /* ice_floor_yield=1: every change of the level, up to 100 lines */
					const uint32_t p = hakios_iceland_pressure();

					if (p != pressure_seen && pressure_lines++ < 100) {
						say("pressure: level %u (die %d.%d C, battery %d C): ui floor d0 %s\n", p, hottest / 10,
						    hottest < 0 ? -hottest % 10 : hottest % 10, battery_c,
						    p >= 2 ? "off" : p == 1 ? "at most 1996 MHz" : "as set");
					}
					pressure_seen = p;
				}
			}
#if defined(XNU_TARGET_OS_OSX)
			if (tick == 5) {
				(void)hakios_iceland_thermal_level_publish();   /* w3-power: once, with the first temperatures */
			}
#endif
		}
		/*
		 * w4-perf, ice_shutdown=1 (see shutdown_off above): on every 20 ms tick the hottest die sensor -- the two CPU
		 * domains' cores and the rest of the SoC (hakios_iceland_tsens_soc_deci) -- at or above the threshold five
		 * ticks in a row (100 ms), or the battery's 70 C on two of the 5 s readings above (shutdown_why = 2).
		 */
		if (shutdown != 0 && !shutdown_done) {
			int32_t hottest = domain_temp(0);
			const int32_t soc = hakios_iceland_tsens_soc_deci();

			if (domains > 1) {
				const int32_t t = domain_temp(1);

				if (t > hottest) {
					hottest = t;
				}
			}
			if (soc > hottest) {
				hottest = soc;
			}
			die_hot_ticks = hottest >= (int32_t)shutdown_deci ? die_hot_ticks + 1 : 0;
			if (die_hot_ticks >= 5 && shutdown_why == 0) {
				shutdown_why = 1;
			}
			if (shutdown_why != 0) {
				shutdown_done = true;
				shutdown_latched = true;        /* no hook, or the call came back: the caps stay at 0 */
				shutdown_off(domains, shutdown_why == 2, hottest, battery_c);
				for (uint32_t k = 0; k < domains; k++) {
					cur[k] = 0;             /* the levels the vote below follows from here */
					cap[k] = 0;
					quiet[k] = 0;
				}
			}
		}
		if (iopm_on != 0 && (tick % 5 == 0)) {
			/*
			 * S16 K4 PT-03 (icethermal_iopm, code default 1; =0 off): the thermal state to IOPM every 100 ms at most: Thermal_Level_Warning
			 * 5 while our own ceiling or thermal cap holds a domain under its sustained level, 10 from gear 3 or 90.0 C (never
			 * 100 / 110: those make powerd create .thermalpressure and ThermalTrap sleep the system); CPU_Speed_Limit = the
			 * lowest domain's ceiling level over its top level, in percent (method: yzddmr6 4f8f9904 ThermalEnvelope.h
			 * iopmThermalWarningLevel / cpuSpeedLimitPercent, BSD-2-Clause-Patent; the stages are ours). A change kicks a
			 * thread call (HakiosIcelandThermalLevel.cpp): nothing here blocks.
			 */
			uint32_t pct = 100, warn = 0;
			int32_t hotnow = -1000;

			for (uint32_t d = 0; d < domains; d++) {
				uint32_t cl = cap[d];

				/*
				 * E16-02 (icethermal_heatonly, code default 1; =0 the old rule): the efficiency ceiling pceil is not heat (on
				 * a cold tablet it held a domain under its sustained level and published 5 / 48 % at 10.8 s), so only the
				 * thermal cap and the gear (both from the die and shell temperatures) count. The reference of the percentage
				 * is then the level the cap starts at (top_sustained): at it nothing is limited, 100 (opp ThermalEnvelope.h:244
				 * cpuSpeedLimitPercent: a ceiling at or over the maximum reads 100). Method only: yzddmr6, BSD-2-Clause-Patent.
				 */
				if (heatonly == 0 && ceil_on != 0 && pceil[d] < cl) {
					cl = pceil[d];
				}
				if (gears != 0 && gear_eff >= 3 && gear_level[d] < cl) {
					cl = gear_level[d];
				}
				if (cl > dom[d].levels - 1) {
					cl = dom[d].levels - 1;
				}
				const uint32_t ref = heatonly != 0 ? dom[d].top_sustained : dom[d].levels - 1;
				const uint64_t top = dom[d].khz[ref];
				const uint32_t p = (top != 0 && cl < ref) ? (uint32_t)((dom[d].khz[cl] * 100 + top / 2) / top) : 100;

				pct = p < pct ? (p != 0 ? p : 1) : pct;
				warn = cl < dom[d].top_sustained && warn < 5 ? 5 : warn;
				hotnow = temp_now_deci[d] > hotnow ? temp_now_deci[d] : hotnow;
			}
			/*
			 * INST17R6 F-066, icethermal_iopmhot (code default 1; =0 off): the warning 5 and the speed limit follow the heat, not
			 * the cap alone. The cap stays down until the die is under cool_deci (85.0 C) and then comes back a level a second; that
			 * recovery is not a thermal state for powerd, dasd or Spotlight to react to (they read 5 as heat). So under cool_deci
			 * the cap's share is 0 / 100 %; at and over it 5 as before, and 10 from capstart_deci (90.0 C) or gear 3 unchanged.
			 * Method: yzddmr6/onepluspad-2pro-macos ThermalEnvelope.h:244-264 (BSD-2-Clause-Patent): the level is the thermal
			 * stage's, temperature only; the 85.0 C edge is OUR cap's release (COOL_DECI), nothing of theirs.
			 */
			if (iopmhot != 0 && hotnow < (int32_t)cool_deci) {
				warn = 0;
				pct = 100;
			}
			if (hotnow >= 900 || (gears != 0 && gear_eff >= 3)) {
				warn = 10;
			}
			if (warn != iopm_warn_last || pct != iopm_pct_last) {
				iopm_warn_last = warn;
				iopm_pct_last = pct;
				__atomic_store_n(&hakios_iceland_iopm_warn, warn, __ATOMIC_RELEASE);
				__atomic_store_n(&hakios_iceland_iopm_pct, pct, __ATOMIC_RELEASE);
				hakios_iceland_iopm_kick();
			}
		}
		const uint32_t pressure = yield != 0 ? hakios_iceland_pressure() : 0;   /* w4-perf: ice_floor_yield=1 */
		/* ELD1 (the block at its words' parse): this tick's UI windows, the lit panel, the boot cap */
		const uint64_t touch_at = hakios_ui_touch_at > hakios_ui_htouch_at ? hakios_ui_touch_at : hakios_ui_htouch_at;
		extern volatile uint64_t hakios_ui_rt_until;    /* S10G-K1 HM-03 (osfmk/kern/sched_prim.c icesched_ws): a window-server real-time wake in the last 100 ms */
		const bool wi_ui = (wi_on != 0 && now < hakios_wi_ui_until) || now < hakios_ui_rt_until;
		const bool wi_ovr = wi_on != 0 && now < hakios_wi_ovr_until;
		const bool lit = floor_mhz != 0 && hakios_iceland_backlight_level() != 0;
		const bool fling = fling_ms != 0 && touch_at != 0 && now - touch_at < fling_win;
		if (storm_until != 0 && (now >= storm_until || touch_at > storm_t0)) {
			storm_until = 0;
			say("eld: storm over %u\n", touch_at > storm_t0);      /* (1: a touch, 0: the 75 s) */
		}
		if (idle_ui != 0) {
			/* P123-108: a slow animation's picture opens no window, not even a short one: a core looks at the window only when it goes
			 * idle, so one that does so inside it would stay in WFI until its next interrupt, long after the end */
			uint64_t end = hakios_ui_swap_at != 0 && !hakios_ui_slow(now) ? hakios_ui_swap_at + ui_window : 0;

			if (touch_at != 0 && touch_at + (touch_floor > 1 ? touch_win : ui_window) > end) {
				end = touch_at + (touch_floor > 1 ? touch_win : ui_window);
			}
			if (fling && touch_at + fling_win > end) {
				end = touch_at + fling_win;
			}
			if (end > hakios_idle_ui_until) {
				hakios_idle_ui_until = end;     /* (the callout raises it too; a lost race costs one tick's window) */
			}
		}
		for (uint32_t d = 0; d < domains; d++) {
			uint64_t khz = dom[d].khz[cur[d]], want = khz * busiest[d] * head / 100000;
			uint32_t next = 0, lim, by;

			if (lim_by[d] != BY_NONE && cur[d] >= limits[d]) {
				clk[d].lim_abs[lim_by[d]] += span;      /* P123-53: this tick's time went by at the last tick's limit */
			}
			if (shutdown_latched) {
				cap[d] = 0;                     /* ice_shutdown: no hook, or it returned: the caps stay at 0 */
			}
			/*
			 * w5-thermal (B4): this tick's ceiling is the thermal cap and, with icecpu_ceil=1 / icecpu_gears=1, the
			 * lower of the predictive ceiling and the gear's cap. Only the vote below follows lim; cap[d] and its
			 * rules above are untouched.
			 */
			lim = cap[d];
			by = lim < dom[d].top_sustained ? BY_CAP : BY_NONE;
			if (ceil_on != 0 && pceil[d] < lim) {
				lim = pceil[d];
				by = BY_CEIL;
			}
			if (gears != 0 && gear_eff >= 3 && gear_level[d] < lim) {
				lim = gear_level[d];
				by = BY_GEAR;
			}
			if (booting && sticky[d] < lim) {
				lim = sticky[d];                /* icecpu_bootcap: the sticky boot ceiling */
				by = BY_OTHER;
			}
			if (storm_until != 0 && storm_lv[d] < lim) {
				lim = storm_lv[d];              /* ELD1 icecpu_storm: the boot cap until the first touch */
				by = BY_OTHER;
			}
			if (__atomic_load_n(&hakios_pm_lpm, __ATOMIC_RELAXED) != 0 && storm_lv[d] < lim) {
				lim = storm_lv[d];              /* G3 icepm_lpm: macOS Low Power Mode ceiling (the storm levels) */
				by = BY_OTHER;
			}
			if (startcap != 0 && (d == 0 ? startcap / 100 : startcap % 100) < lim) {
				lim = d == 0 ? startcap / 100 : startcap % 100;
				by = BY_START;                  /* P123-55 icecpu_startcap */
			}
			lim_by[d] = by;
			/* ELD1 icecpu_turbo: the boost levels, only from the sustained ceiling, cool, loaded, never refused before */
			if (turbo != 0 && turbo_ok >= 0 && d == 1 && lim == dom[d].top_sustained && dom[d].levels > lim + 1 &&
			    !shutdown_latched && busiest[d] > 900 && temp_now_deci[d] > -1000 && temp_now_deci[d] < 700) {
				lim = dom[d].levels - 1;
			}
			limits[d] = lim;                        /* w5-thermal: icecpu_tstat=1's line shows it */
			if (busiest[d] > 900 && want < 2 * khz) {
				want = 2 * khz;                 /* nearly always busy: at least twice the clock at once */
			}
			while (next < lim && dom[d].khz[next] < want) {
				next++;
			}
			/* 20q: the screen is being drawn: not below the ui floor (under the thermal cap); 20u (icecpu_touch=1): also
			 * while a finger is down or was in the last 200 ms -- before the first frame of a gesture is swapped */
			const uint64_t win = d == 1 ? ui_window1 : ui_window;  /* r6g: domain 1 held longer (icecpu_hold1) */
			/* ELD1: a UI work interval's window counts as drawing; icecpu_touch=N > 1 holds the touch N ms */
			bool drawing = (hakios_ui_swap_at != 0 && now - hakios_ui_swap_at < win) || wi_ui;
			bool touching = touch_floor && touch_at != 0 && now - touch_at < (touch_floor > 1 ? touch_win : win);
			/* K2 E-9, icecpu_keyboost: a key / pointer report in the last keyboost_ms */
			bool keying = key_window != 0 && hakios_ui_hid_at != 0 && now - hakios_ui_hid_at < key_window;

			/* GAIN9 item 7 (icecpu_flooridle): an idle domain requests no ui/key floor this tick, and its
			 * burst history ends at the watermark (see the word's parse). fi_busy under FI_IDLE_PERMILLE
			 * over a 20 ms window is > 2 ms idle on every core of the domain, yzddmr6 44818cdd's wake
			 * condition (CPUSCALE2 R1: <1%, not ==0, for this thread's own work -- see the parse). */
			if (flooridle != 0) {
				if (fi_busy[d] < FI_IDLE_PERMILLE) {
					fi_wm[d] = now;
					if (fi_held[d]) {
						fi_held[d] = false;
						if (fi_released++ < 4) {
							say("flooridle: domain %u idle: ui/key floor released, burst history cleared (%u times)\n", d, fi_released);
						}
					}
				}
				if (fi_wm[d] != 0) {
					drawing = (hakios_ui_swap_at > fi_wm[d] && now - hakios_ui_swap_at < win) || wi_ui;
					touching = touch_floor && touch_at > fi_wm[d] && now - touch_at < (touch_floor > 1 ? touch_win : win);
					keying = key_window != 0 && hakios_ui_hid_at > fi_wm[d] && now - hakios_ui_hid_at < key_window;
				}
			}

			if (keying && !drawing && !touching && uifloor[d] != 0 && next < (uifloor[d] < lim ? uifloor[d] : lim)) {
				if (key_floors++ % 100 == 0) {
					say("keyboost: domain %u: the ui floor asked for by keys alone (%u times; the pressure yield still applies)\n",
					    d, key_floors);
				}
			}
			if (uifloor[d] != 0 && (drawing || touching || keying)) {
				uint32_t f = uifloor[d] < lim ? uifloor[d] : lim;

				/* w4-perf, ice_floor_yield=1: at pressure level 1 a floor is at most 1996.8 MHz, from level 2 there is none */
				if (yield != 0) {
					if (pressure >= 2) {
						f = 0;
					} else if (pressure == 1 && f > yield_floor[d]) {
						f = yield_floor[d];
					}
				}
				if (f != 0 && next < f) {
					next = f;
					fi_held[d] = true;      /* GAIN9 item 7: so an idle tick can release (and say so) */
					touch_floors += touching && !drawing;
					if (ui_floors++ % 500 == 0) {
						icequiet_stat(say, "ui floor: domain %u held at level %u (%u MHz) while drawing (%u times, %u of them by touch alone)\n", d, f,
						    (uint32_t)(dom[d].khz[f] / 1000), ui_floors, touch_floors);
					}
				}
			}
			/* ELD1: the lit-panel floor (icecpu_floor) and the prime pair's ready level through a touch + fling */
			if (lit && next < floor_lv[d]) {
				next = floor_lv[d] < lim ? floor_lv[d] : lim;
			}
			if (fling && d == 1 && next < ready1) {
				next = ready1 < lim ? ready1 : lim;
			}
			if (wi_ovr) {
				next = lim;                     /* ELD1 an overrun: the ceiling sets the level */
			} else if (boost_until != 0 && now < boost_until) {
				/* icecpu_boost: the ceiling sets the level; S16 PT-01 icecpu_boostend: the sustained level, a step lower per hot reading */
				uint32_t bl = lim;

				if (boostend != 0) {
					bl = dom[d].top_sustained < lim ? dom[d].top_sustained : lim;
					bl = bl > boost_down[d] ? bl - boost_down[d] : 0;
				}
				next = bl;
			}
			if (next > lim) {
				next = lim;
			}
			/* w4-perf, icecpu_rise=N (the block of its boot-arg, above): above 80.0 C a domain goes up at most N levels
			 * a tick, whichever way asked (the load, the ui floor, icecpu_boost). It only lowers a vote. */
			if (rise != 0 && temp_now_deci[d] > 800 && next > cur[d] + rise) {
				const uint32_t was = next;

				next = cur[d] + rise;
				rise_limited++;
				if (rise_limited == 1) {
					say("rise: domain %u at %d.%d C: up %u levels a tick at most above 80 C (icecpu_rise=%u), level %u -> "
					    "%u instead of %u\n", d, temp_now_deci[d] / 10, temp_now_deci[d] % 10, rise, rise, cur[d], next, was);
				} else if (rise_limited % 2000 == 0) {
					say("rise: %u steps limited so far\n", rise_limited);
				}
			}
			if (next < cur[d] && ((cur[d] > lim && (ceil_on != 0 || gears != 0 || booting || storm_until != 0 || turbo != 0)) ||
			    (flooridle != 0 && fi_busy[d] < FI_IDLE_PERMILLE))) {	/* GAIN9 item 7: release a held floor on the idle tick, no quiet[] wait */
				quiet[d] = 0;                   /* w5-thermal: a ceiling that fell below the level now is obeyed at once */
			} else if (next < cur[d] && ++quiet[d] < 4) {
				next = cur[d];                  /* down only when four windows in a row want less */
			} else if (next >= cur[d]) {
				quiet[d] = 0;
			}
			/* KERN-P2 item 2 (icecpu_framecap): while framing, at most 2 levels down a tick; ceilings (cur > lim)
			 * and the flooridle idle release (fi_busy < FI_IDLE_PERMILLE) keep their at-once paths above. quiet[] re-arms in
			 * the fc_set block below, so a long descent is 2 levels per four quiet windows. */
			if (framecap != 0 && (drawing || touching) && next + 2 < cur[d] && cur[d] <= lim &&
			    !(flooridle != 0 && fi_busy[d] < FI_IDLE_PERMILLE)) {
				next = cur[d] - 2;
				if (framecap_steps++ == 0) {
					say("framecap: domain %u: first gradual step down while framing (2 levels a tick)\n", d);
				}
			}
			if (next != cur[d]) {
				if (gf_on != 0 && d < 4) {
					/* S12-009 icegovflip: a level change; a change against the last one's direction within 1 s is a reversal (a flap) */
					const int dir = next > cur[d] ? 1 : -1;

					gf_n[d][dir > 0 ? 0 : 1]++;
					if (cur[d] > limits[d]) {
						gf_n[d][3]++;           /* down by a thermal ceiling */
					}
					if (gf_dir[d] == -dir && now - gf_at_last[d] < sec_abs) {
						gf_n[d][2]++;
					}
					gf_dir[d] = dir;
					gf_at_last[d] = now;
				}
				clk[d].cuts += cur[d] > lim;    /* P123-53: down because a limit fell below the level */
				gov_set(d, next);
				cur[d] = next;
				quiet[d] = 0;
			}
		}
		if (tstat != 0) {
			/*
			 * w5-thermal, icecpu_tstat=1: the die's peaks at the 20 ms resolution the 2 s governor lines cannot show
			 * (runs/w4-perf-2b-trips-yield: 99.6 C for under 400 ms, the 2 s lines at most 86.9 C). The window's peak
			 * and the milliseconds at or above 90.0 / 95.0 C, and the run's; every tick at or above 90.0 C is a line,
			 * with the four ticks before it on the episode's first one.
			 */
			uint64_t ns = 0;
			unsigned group = 0;
			const int32_t hottest = hakios_iceland_tsens_hottest(&group);
			const bool hot = hottest >= 900;

			absolutetime_to_nanoseconds(span, &ns);
			const uint32_t ms = (uint32_t)(ns / NSEC_PER_MSEC);

			tstat_ring_at = (tstat_ring_at + 1) % (TRACE_PRE + 1);
			tstat_ring[tstat_ring_at].hot = hottest;
			tstat_ring[tstat_ring_at].group = group;
			for (uint32_t d = 0; d < domains; d++) {
				tstat_ring[tstat_ring_at].t[d] = temp_now_deci[d];
				tstat_ring[tstat_ring_at].lv[d] = cur[d];
				tstat_ring[tstat_ring_at].lim[d] = limits[d];
				tstat_ring[tstat_ring_at].busy[d] = busiest[d];
			}
			if (tstat_ring_n < TRACE_PRE + 1) {
				tstat_ring_n++;
			}
			if (hottest > tstat_peak) {
				tstat_peak = hottest;
				tstat_peak_group = group;
			}
			if (hottest > tstat_run_peak) {
				tstat_run_peak = hottest;
				tstat_run_peak_group = group;
				uint64_t up = 0;

				absolutetime_to_nanoseconds(now, &up);  /* uptime: mach time starts at 0 on macOS */
				tstat_run_peak_ms = up / NSEC_PER_MSEC;
			}
			if (hot) {
				tstat_win90 += ms;
				tstat_run90 += ms;
			}
			if (hottest >= 950) {
				tstat_win95 += ms;
				tstat_run95 += ms;
			}
			if (hot && tstat_lines < 300) {
				if (!tstat_was_hot) {
					/* the episode's first hot tick: the four before it, oldest first (they show the rise) */
					for (uint32_t k = tstat_ring_n - 1; k >= 1; k--) {
						const uint32_t i = (tstat_ring_at + (TRACE_PRE + 1) - k) % (TRACE_PRE + 1);

						tstat_hot_line("pre", tstat_ring[i].hot, tstat_ring[i].group, tstat_ring[i].t,
						    tstat_ring[i].lv, tstat_ring[i].lim, tstat_ring[i].busy, domains);
					}
				}
				tstat_hot_line("hot", hottest, group, tstat_ring[tstat_ring_at].t, tstat_ring[tstat_ring_at].lv,
				    tstat_ring[tstat_ring_at].lim, tstat_ring[tstat_ring_at].busy, domains);
				if (++tstat_lines == 300) {
					say("hot: 300 lines: the hot trace stops here (the 2 s lines go on)\n");
				}
			}
			tstat_was_hot = hot;
		}
		if (bootcap_until != 0 && now >= bootcap_until) {
			bootcap_until = 0;
			say("bootcap: over at %u s (d0 %u, d1 %u, %u steps): by the other limits from here\n", bootcap_s, sticky[0],
			    sticky[1], sticky_steps);
		}
		if (boostend != 0 && boost_until != 0 && now < boost_until) {
			/* S16 PT-01: the end on temperature (80.0 C, our icecpu_rise line) or at the first desktop frame (direct scanout) */
			int32_t hot = temp_now_deci[0];

			if (domains > 1 && temp_now_deci[1] > hot) {
				hot = temp_now_deci[1];
			}
			if (hot >= 800 || hakios_iceland_first_direct_at != 0) {
				boost_until = 0;
				say("boost: over at %s (d0 level %u, cap %u, hottest %d.%d C, %u steps); by load from here\n",
				    hot >= 800 ? "80.0 C" : "the first desktop frame", cur[0], cap[0], hot / 10, hot < 0 ? -hot % 10 : hot % 10,
				    boost_steps);
			}
		}
		if (boost_until != 0 && now >= boost_until) {
			boost_until = 0;
			say("boost: over at %u s (d0 level %u, cap %u); by load from here\n", boost_s, cur[0], cap[0]);
		}
		if (!start_over && boost_until == 0) {
			start_over = true;              /* P123-55: the start cap ends with the boost (a test may write it again) */
			startcap = 0;
			knob[KN_STARTCAP] = 0;
		}
		if (start_open) {
			start_open = start_note(now, temp_now_deci[1] > temp_now_deci[0] ? temp_now_deci[1] : temp_now_deci[0]);
		}
		/*
		 * ELD1 icecpu_lmh: every 2 s LEVEL_GET (msg 8) of each domain over pdp_tx; a level under the one this governor set
		 * is a window the firmware (LMh / its limits) granted less. icecpu_turbo's first look at a boost level decides it.
		 */
		if (lmh != 0 && now - lmh_at >= 2 * sec_abs) {
			lmh_at = now;
			for (uint32_t d = 0; d < domains; d++) {
				uint32_t in1 = d, o[4], no = 0, got = ~0u;

				if (scmi(SCMI_PERF, 8, &in1, 1, o, 4, &no) == 0 && no > 1 && o[0] == 0) {
					for (uint32_t l = 0; l < dom[d].levels; l++) {
						got = dom[d].level[l] == o[1] ? l : got;
					}
				}
				if (got == ~0u) {
					continue;               /* (no answer or an unknown level: not counted) */
				}
				lmh_n[d]++;
				lmh_low[d] += got < cur[d];
				if (d == 1) {
					lmh_khz = dom[1].khz[got];
					if (turbo != 0 && turbo_ok == 0 && cur[1] > dom[1].top_sustained) {
						turbo_ok = got >= cur[1] ? 1 : -1;
						say("eld: turbo %u/%u %d\n", got, cur[1], turbo_ok);     /* granted / asked, 1 kept, -1 off */
					}
				}
			}
		}
		if (gf_on != 0 && now - gf_line_at >= 5 * sec_abs) {
			/* S12-009 icegovflip: every 5 s, only when a level moved: ups, downs, reversals within 1 s, downs by a ceiling, per domain */
			if (gf_line_at != 0) {
				for (uint32_t d = 0; d < domains && d < 4; d++) {
					if (gf_n[d][0] | gf_n[d][1]) {
						icequiet_stat(say, "govflip: domain %u 5 s: up %u down %u reversals %u (down by a thermal ceiling %u), level %u\n", d,
						    gf_n[d][0], gf_n[d][1], gf_n[d][2], gf_n[d][3], cur[d]);
					}
				}
			}
			memset(gf_n, 0, sizeof(gf_n));
			gf_line_at = now;
		}
		if ((wi_on | lmh | rest_ms | storm) && now - eld_at >= 10 * sec_abs) {
			eld_at = now;
			icequiet_stat(say, ELD_LINE, hakios_wi_seen[0], hakios_wi_seen[1], hakios_wi_seen[2], rests, lmh_low[0], lmh_n[0], lmh_low[1],
			    lmh_n[1], lmh_khz / 1000, turbo_ok, ELD_WIC, hakios_qexp_seen[0], hakios_qexp_seen[1]);
			hakios_wi_run_report();
		}
		/* ELD1 icecpu_rest: the next tick is a rest tick on a static screen (see the block at its words' parse) */
		if (rest_ms != 0 || therm_irq) {
			const uint64_t ui_last = hakios_ui_swap_at > touch_at ? hakios_ui_swap_at : touch_at;
			const bool quiet = !booting && storm_until == 0 && (boost_until == 0 || now >= boost_until) && !wi_ui &&
			    now - ui_last >= sec_abs && now - hakios_ui_hid_at >= sec_abs && busiest[0] < 100 &&
			    (domains < 2 || busiest[1] < 100);

			rest_now = rest_ms != 0 && quiet;
			/* PMT1 icetherm_irq=1: the long rest while quiet and the TSENS windows are armed, nothing near the top */
			therm_rest = therm_irq && hakios_iceland_tsens_irq_step(quiet);
		}
		if (therm_irq && now - therm_at >= 10 * sec_abs) {
			const int32_t t0 = temp_now_deci[0], t1 = domains > 1 ? temp_now_deci[1] : -1000;
			char a[16], b[16];

			therm_at = now;
			icequiet_stat(say, "governor: therm: 10 s: %u long rests, %u ended by a threshold or a key; now %s; d0 %s C d1 %s C\n",
			    therm_rests, therm_kicks, therm_rest ? "resting" : "ticking", deci_str(a, sizeof(a), t0),
			    deci_str(b, sizeof(b), t1));
			therm_rests = therm_kicks = 0;
		}
		own_ticks += mach_absolute_time() - work_at;     /* this thread's own work in the window */
		own_windows++;
		if (own_windows == 500) {               /* once, after 10 s */
			uint64_t own_ns = 0;

			absolutetime_to_nanoseconds(own_ticks, &own_ns);
			/* It is part of whichever CPU's non-idle time: the per-CPU idle counters do not account per thread, and
			 * binding this thread to a CPU to subtract it would change what is measured. Said, so the figure is known.
			 * CPUSCALE2 R1: flooridle's <10-permille idle test (not ==0) is what accommodates exactly this. */
			/* (w3-power: in hundredths, by integers: the kernel's printf has no %f and printed "f %") */
			const uint64_t own_c = own_ns * 10000 / (own_windows * 20 * 1000000ull);

			say("governor: this thread costs %llu us over %llu windows (%llu.%02llu %% of one CPU, included in busy; not subtracted)\n",
			    own_ns / 1000 / own_windows, own_windows, own_c / 100, own_c % 100);
		}
		if (fpoll_ms != 0 && tick % 500 == 0 && fpoll_raises != 0) {    /* APP3 R6: every 10 s that had a raise */
			icequiet_stat(say, "fpoll: 10 s: %u polls, %u raises; d0 level %u d1 level %u; qexp stamps kept/limited %u/%u (cumulative)\n",
			    fpoll_polls, fpoll_raises, cur[0], domains > 1 ? cur[1] : 0, hakios_qexp_seen[0], hakios_qexp_seen[1]);
			fpoll_polls = fpoll_raises = 0;
		}
		if (tick % 100 == 0 && !hakios_icequiet(0x100u)) {      /* every 2 s; S12-014: icequiet family 0x100 leaves it out */
			icequiet_stat(say, "governor: d0 level %u (%u MHz, busy %llu.%llu%%, %d.%d C, cap %u)  d1 level %u (%u MHz, busy %llu.%llu%%, %d.%d C, cap %u)%s\n",
			    cur[0], dom[0].khz[cur[0]] / 1000, busiest[0] / 10, busiest[0] % 10, domain_temp(0) / 10, domain_temp(0) % 10 < 0 ? -domain_temp(0) % 10 : domain_temp(0) % 10, cap[0],
			    cur[1], dom[1].khz[cur[1]] / 1000, busiest[1] / 10, busiest[1] % 10, domain_temp(1) / 10, domain_temp(1) % 10 < 0 ? -domain_temp(1) % 10 : domain_temp(1) % 10, cap[1],
			    load_cpu >= 0 ? " [test load]" : "");
			if (tstat != 0) {
				char a[16], b[16];

				say("tstat: 2s peak %s %s >=90 %u >=95 %u ms; lim %u/%u gear %d; run peak %s %s at %llu.%llu s >=90 %u >=95 %u ms\n",
				    deci_str(a, sizeof(a), tstat_peak), hakios_iceland_tsens_group_name(tstat_peak_group),
				    tstat_win90, tstat_win95, limits[0], domains > 1 ? limits[1] : 0, gear,
				    deci_str(b, sizeof(b), tstat_run_peak), hakios_iceland_tsens_group_name(tstat_run_peak_group),
				    tstat_run_peak_ms / 1000, (tstat_run_peak_ms % 1000) / 100, tstat_run90, tstat_run95);
				tstat_peak = -1000;             /* the next window */
				tstat_peak_group = 0;
				tstat_win90 = tstat_win95 = 0;
			}
		}
	}
}

static void
icecpu_thread(void *arg, wait_result_t w __unused)
{
	uint32_t stage = (uint32_t)(uintptr_t)arg, out[32], n = 0, in[2], version, domains;
	int r;

	/*
	 * ELD1, D-2 (elden / piano start their governors with the boot): icecpu_wait=<ms> (default 15000, the wait it always
	 * had; iceeld bit 0x40: 2000; at most 60000) before the first SCMI look. The boot ran ~14 s at the loader's ~1.9 GHz
	 * on every core before the governor's first vote (runs chgaf / cam3t: kernel line ~99.3 s, governor 106.7-114 s).
	 */
	const uint32_t wait = hakios_eld_word("icecpu_wait", 0x40, 2000, 15000);

	if (wait != 0) {
		delay_for_interval(wait > 60000 ? 60000 : wait, NSEC_PER_MSEC);
	}
	mbox = ml_io_map(PDP0_MBOX_TX_PHYS, 0x1000);
	/* as Linux's mailbox startup: the channels' receive side enabled (0 = tx completion, 1 = rx); clear old status */
	/*
	 * (2026-10-30: the first runs had reg[0]/reg[1] swapped. icecpu1b rang 0x17610104, a register of the RX block:
	 * no answer. icecpu1c also did a 64-bit read-modify-write at 0x19980000 + 0x4c00 - inside the TX block - and wrote
	 * 0x17610100 (RX): Qualcomm crash-dump mode (USB 05c6:900e). Now: one write to the TX doorbell, nothing else.)
	 */
	clocks("as the boot left them");
	/*
	 * The PDP SRAM is the SoC's, never a page the kernel manages. On QEMU's A3 route (DarwinBoot's window 0x53804000
	 * + 3 GiB) 0x81f08000 is RAM the VM hands out: the mapping would stay on it (pmap_assert_free when it is recycled,
	 * as icebatt's SMEM did) and scmi() below would write its request into somebody's page.
	 */
	if (pmap_valid_page((ppnum_t)atop_64(PDP_SRAM_PHYS))) {
		say("%#lx is kernel RAM here: no SCMI, governor OFF\n", PDP_SRAM_PHYS);
		eld_alone();                    /* ELD1: icecpu_wi's callout even here (QEMU), its counts every 30 s */
		return;
	}
	sram = ml_io_map(PDP_SRAM_PHYS, 0x1000);
	shmem = sram + PDP_TX_OFF;
	r = scmi(SCMI_PERF, 0, NULL, 0, out, 32, &n);
	if (r || n < 2 || out[0] != 0) {
		say("SCMI performance protocol: no answer (%d, %u words, status %d; channel %#x)\n", r, n,
		    n ? (int)out[0] : 0, rd(shmem + 4));
		say("shmem after: hdr %#x len %#x flags %#x\n", rd(shmem + 0x18), rd(shmem + 0x14), rd(shmem + 0x10));
		/*
		 * G3: with no SCMI answer there is nothing this driver can set. The fast channels are learned through SCMI
		 * (DESCRIBE_FASTCHANNEL), so without an answer there is no level table and no channel address that is not a
		 * guess, and the other CPU control (CPU_SUSPEND / the idle driver) is not a thermal limit. The firmware's own
		 * thermal trips are what protects the SoC then; say so, loudly, instead of running as if a ceiling were set.
		 */
		say("governor: OFF: no SCMI answer, so no clock ceiling from this driver; the firmware's own thermal trips apply\n");
		eld_alone();
		return;
	}
	version = out[1];
	r = scmi(SCMI_PERF, 1, NULL, 0, out, 32, &n);
	domains = (!r && n >= 2 && out[0] == 0) ? MIN(out[1] & 0xffff, DOMAINS_MAX) : 0;
	say("SCMI performance protocol %#x: %u domains (Pad 4 DT: 0 = cpu0-5, 1 = cpu6-7)\n", version, domains);
	for (uint32_t d = 0; d < domains; d++) {
		uint32_t index = 0, entry = (version >> 16) >= 4 ? 5 : 3, now, sustained_level = ~0u, indexing = 0;
		char name[17] = { 0 };

		in[0] = d;
		r = scmi(SCMI_PERF, 3, in, 1, out, 32, &n);
		if (!r && n >= 9 && out[0] == 0) {
			memcpy(name, &out[5], 16);
		}

		dom[d].sustained_khz = (!r && n > 3) ? out[3] : 0;
		/* v4 DOMAIN_ATTRIBUTES: bit 25 = level indexing mode (LEVEL_SET / LEVEL_GET take level indices); word 4 =
		 * the sustained performance level (an index then). The Pad's PDP0 says 0xea000000: indexing on. */
		indexing = (!r && n > 1 && (version >> 16) >= 4) ? (out[1] >> 25) & 1 : 0;
		sustained_level = (!r && n > 4) ? out[4] : ~0u;
		for (int guard = 0; guard < (int)LEVELS_MAX && index < LEVELS_MAX; guard++) {     /* (PDP0 returns one level a reply) */
			in[0] = d;
			in[1] = index;
			r = scmi(SCMI_PERF, 4, in, 2, out, 32, &n);
			if (r || n < 2 || out[0] != 0) {
				break;
			}
			uint32_t got = out[1] & 0xfff, left = out[1] >> 16;


			for (uint32_t i = 0; i < got && 2 + (i + 1) * entry <= n && index + i < LEVELS_MAX; i++) {
				const uint32_t *e = &out[2 + i * entry];

				dom[d].level[index + i] = entry == 5 && indexing ? e[4] : e[0];
				dom[d].khz[index + i] = entry == 5 ? e[3] : e[0];
			}
			index += got;
			if (!left || !got) {
				break;
			}
		}
		dom[d].levels = MIN(index, LEVELS_MAX);
		dom[d].top_sustained = 0;
		for (uint32_t l = 0; l < dom[d].levels; l++) {
			if (indexing ? dom[d].level[l] == sustained_level :
			    (dom[d].khz[l] <= dom[d].sustained_khz || dom[d].sustained_khz == 0)) {
				dom[d].top_sustained = l;
			}
		}
		in[0] = d;
		r = scmi(SCMI_PERF, 8, in, 1, out, 32, &n);
		now = (!r && n > 1 && out[0] == 0) ? out[1] : ~0u;
		uint32_t now_khz = 0;

		for (uint32_t l = 0; l < dom[d].levels; l++) {
			if (dom[d].level[l] == now) {
				now_khz = dom[d].khz[l];
			}
		}
		say("domain %u '%s': %u levels (%s), %u .. %u kHz, sustained %u kHz = level %u, now level %d = %u kHz\n", d,
		    name, dom[d].levels, indexing ? "indexed" : "by value", dom[d].khz[0],
		    dom[d].levels ? dom[d].khz[dom[d].levels - 1] : 0, dom[d].sustained_khz, dom[d].level[dom[d].top_sustained],
		    (int)now, now_khz);
	}
	/*
	 * The fast channels the firmware offers (DESCRIBE_FASTCHANNEL, msg 0xb: domain, message id) for LEVEL_SET (7) and
	 * LEVEL_GET (8) - Linux on the tablet gets them for 7 and 8 (only 5/6, the limits, fail: dmesg "Failed to get FC
	 * for protocol 13 [MSG_ID:6/5]") and sets levels through them. A query only: nothing is written to a channel here.
	 * Answer: status, attributes, rate limit, chan addr low/high, chan size, doorbell addr low/high, set mask low/high,
	 * preserve mask low/high.
	 */
	for (uint32_t d = 0; d < domains; d++) {
		for (uint32_t m = 7; m <= 8; m++) {
			char line[160];
			int at = 0;

			in[0] = d;
			in[1] = m;
			r = scmi(SCMI_PERF, 0xb, in, 2, out, 32, &n);
			if (!r && m == 7 && n >= 9 && out[0] == 0 && out[4] == 0 && out[7] == 0 && out[5] >= 4) {
				fc_chan[d] = out[3];
				fc_db[d] = (out[1] & 1) ? out[6] : 0;
				fc_db_set[d] = out[8];
			}
			for (uint32_t i = 0; i < n && i < 12; i++) {
				at += snprintf(line + at, sizeof(line) - (size_t)at, " %08x", out[i]);
			}
			line[at] = 0;
			say("domain %u fast channel for msg %u: %d, %u words:%s\n", d, m, r, n, line);
		}
	}
	if (stage < 2) {
		return;
	}
	if (stage == 5) {
		governor(domains);              /* (does not return while it runs) */
		return;
	}
	for (uint32_t d = 0; d < domains; d++) {
		if (!dom[d].levels) {
			continue;
		}
		in[0] = d;
		r = scmi(SCMI_PERF, 6, in, 1, out, 32, &n);    /* PERFORMANCE_LIMITS_GET: max, min */
		say("domain %u limits: %d, status %d, max %u min %u\n", d, r, n ? (int)out[0] : 0, n > 1 ? out[1] : 0,
		    n > 2 ? out[2] : 0);
		in[0] = d;
		in[1] = dom[d].level[dom[d].top_sustained];
		r = scmi(SCMI_PERF, 7, in, 2, out, 32, &n);
		say("domain %u: LEVEL_SET %u (%u kHz): %d, status %d\n", d, in[1], dom[d].khz[dom[d].top_sustained], r,
		    n ? (int)out[0] : 0);
	}
	delay_for_interval(100, NSEC_PER_MSEC);
	clocks("at the sustained levels, 100 ms");
	for (uint32_t d = 0; d < domains; d++) {
		in[0] = d;
		r = scmi(SCMI_PERF, 8, in, 1, out, 32, &n);    /* LEVEL_GET */
		say("domain %u: LEVEL_GET after the set: %d, status %d, level %d\n", d, r, n ? (int)out[0] : 0,
		    n > 1 ? (int)out[1] : -1);
	}
	delay_for_interval(1000, NSEC_PER_MSEC);
	clocks("at the sustained levels, 1 s");
	if (stage == 4) {
		/*
		 * icecpu=4: levels through the fast channels, as Linux sets them: the level (index) into the channel, then the
		 * set mask into the doorbell. Checked with SCMI LEVEL_GET over pdp_tx (the FC read registers are in the
		 * mailbox's RX block, which is not touched) and the clock gauge.
		 */
		static const uint32_t want[DOMAINS_MAX] = { 20, 26 };  /* cluster 0: 20 (2880 MHz, a change from 27); prime: 26 */
		for (uint32_t d = 0; d < domains; d++) {
			uint32_t level, got;
			vm_offset_t page;

			if (fc_chan[d] != fc_known_chan[d] || fc_db[d] != fc_known_db[d] || fc_db_set[d] != 0xf ||
			    want[d] >= dom[d].levels) {
				say("domain %u: fast channel %#x / doorbell %#x / set %#x not the known one: skipped\n", d, fc_chan[d],
				    fc_db[d], fc_db_set[d]);
				continue;
			}
			level = dom[d].level[want[d]];
			page = ml_io_map(fc_chan[d] & ~0xfffu, 0x1000);
			wr(page + (fc_chan[d] & 0xfff), level);
			__builtin_arm_dsb(0xf);
			wr(page + (fc_db[d] & 0xfff), fc_db_set[d]);
			delay_for_interval(50, NSEC_PER_MSEC);
			in[0] = d;
			got = (!scmi(SCMI_PERF, 8, in, 1, out, 32, &n) && n > 1 && out[0] == 0) ? out[1] : ~0u;
			say("domain %u: fast channel level %u (%u kHz) -> LEVEL_GET %d\n", d, level, dom[d].khz[want[d]], (int)got);
		}
		clocks("after the fast-channel sets");
		return;
	}
	if (stage < 3 || domains < 2) {
		return;
	}
	/* icecpu=3: does the prime domain (1) follow a plain LEVEL_SET at all, and up to which level? */
	static const uint32_t sweep[] = { 4, 9, 14, 20, 26 };
	for (uint32_t i = 0; i < sizeof(sweep) / sizeof(sweep[0]); i++) {
		uint32_t l = sweep[i], got;

		if (l >= dom[1].levels) {
			continue;
		}
		in[0] = 1;
		in[1] = dom[1].level[l];
		r = scmi(SCMI_PERF, 7, in, 2, out, 32, &n);
		int st = n ? (int)out[0] : 0;
		delay_for_interval(50, NSEC_PER_MSEC);
		in[0] = 1;
		got = (!scmi(SCMI_PERF, 8, in, 1, out, 32, &n) && n > 1 && out[0] == 0) ? out[1] : ~0u;
		say("prime sweep: LEVEL_SET %u (%u kHz): %d status %d -> LEVEL_GET %d\n", dom[1].level[l], dom[1].khz[l], r, st,
		    (int)got);
		clocks("prime sweep");
	}
}

void hakios_iceland_cpu_init(void);
void hakios_iceland_svooc_start(void);          /* bsd/dev/hakios_iceland_svooc.c */
void ice_idlewfe_start(void);                   /* osfmk/arm64/cpu.c */

void
hakios_iceland_cpu_init(void)
{
	static bool started;
	uint32_t stage = 0;
	thread_t thread;

	/*
	 * from GenericARMPE::start (called before the root is mounted; since P123-90, iceufs_startwait=0, the thread's first
	 * governor / DDR votes come after the root) and from redwood_input_init: once
	 */
	/*
	 * w4-perf: before anything here, the sensors the trips and the thermal level read (bsd/dev/hakios_iceland_tsens.c).
	 * It starts nothing without icetsens / icecpu_trips / icegpu_thermal / thermal-level, and its thread waits 2 s, so
	 * the governor's own tables are read first either way.
	 */
	hakios_iceland_tsens_init();
	{
		extern void gic_v3_spread_start(void);

		gic_v3_spread_start();  /* S10G-K1 HM-02: iceirq_spread (built in =1), once */
	}
	ice_idlewfe_start();            /* S12-021: the idle timer WFE's counters (iceidlewfe=0 off; once) */
	hakios_iceland_svooc_start();   /* S12 IC-02: read-only SC8547D telemetry (icesvooc=0 off; once) */
	if (started) {
		return;
	}
	if (!PE_parse_boot_argn("icecpu", &stage, sizeof(stage))) {
		DTEntry entry;
		void const *type = NULL;
		unsigned int size = 0;

		/* the Pad's default: the governor (the loader names the board in /arm-io device_type) */
		if (SecureDTLookupEntry(NULL, "/arm-io", &entry) == kSuccess &&
		    SecureDTGetProperty(entry, "device_type", &type, &size) == kSuccess && size >= 8 &&
		    strncmp((const char *)type, "iceland", 8) == 0) {
			stage = 5;
		}
	}
	if (stage == 0) {
		uint32_t every = 0;

		/* w3-power: icecpu_top=N without the governor (QEMU, icecpu=0): the top lines from a thread of their own */
		if (PE_parse_boot_argn("icecpu_top", &every, sizeof(every)) && every != 0) {
			every = every < 2 || every > 60 ? 5 : every;
			top_on = 1;
			started = true;
			if (kernel_thread_start(top_thread, (void *)(uintptr_t)every, &thread) == KERN_SUCCESS) {
				thread_deallocate(thread);
			}
		}
		return;
	}
	started = true;
	if (kernel_thread_start(icecpu_thread, (void *)(uintptr_t)stage, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
