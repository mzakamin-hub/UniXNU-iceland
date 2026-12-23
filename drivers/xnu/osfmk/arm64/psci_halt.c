/*
 * Copyright (c) 2026 The iceland macOS port. All rights reserved.
 *
 * PSCI SYSTEM_RESET and SYSTEM_OFF for the platform expert's halt/restart path (q41, q41b), and the two ways an
 * unattended run ends in a reset instead of a hang (K2).
 *
 * IOPlatformExpert::haltRestart() calls PE_halt_restart, which nothing set, so a panic's "MACH Reboot" (and any
 * reboot(2)) fell through to the loader and the machine sat there. This registers a handler that asks the firmware,
 * the way the platform's own PSCI node says to: SYSTEM_RESET (0x84000009) for a restart, SYSTEM_OFF (0x84000008)
 * for a halt, over the conduit the device tree names in /psci's "method" property ("hvc" on QEMU's virt machine,
 * "smc" on the tablet).
 *
 * The loader's /chosen/psci-method wins when it is present: under Qualcomm's hypervisor the same calls are made
 * with HVC and the loader is the one that knows (osfmk/arm64/psci_smp.c trusts it for CPU_ON/CPU_OFF for the same
 * reason). Nothing here hardcodes a conduit, and the handler is only registered when the device tree has a PSCI
 * node or the loader named a conduit; with neither, PE_halt_restart stays NULL and the old fallback applies.
 *
 * K2 (chain plan 11.4, review F10). Both boot-args are off by default, and off nothing changes.
 *
 *   psci-panic-reset=<seconds>  (q41b's bool, now a time: =1 waits 1 s)
 *     A panic ends in a reset. Once the panic has printed (its text has gone to the console: the panel's vc-text
 *     screen, and the loader's ring that the host reads while the kernel runs), the panicking processor names the
 *     panic once more, keeps it on the screen for <seconds>, then calls PSCI SYSTEM_RESET. It acts at the end of the
 *     panic path, osfmk/kern/debug.c's kdp_machine_reboot_type() and panic_spin_forever(), before the panic would go
 *     back to the loader: with it set, a panic does not return to the loader (it did not get the tablet back: the
 *     loader's timed return never fires after a panic, and on DarwinBoot there is no loader).
 *
 *   reset-after=<seconds>
 *     A one-shot timer, armed here at early boot as loader_return_after's is (loader_return.c), that fires <seconds>
 *     later: the run's orderly end (the GPU, the Wi-Fi DSP and the audio DSP stopped, as loader_return_after's end
 *     does, less its data-volume save, which is a storage write), then PSCI SYSTEM_RESET from that thread.
 *     Precedence: loader_return_after=N (N > 0) with a loader listening (it patched the XNULDRST return slot,
 *     loader_stub_slot[1], start.s: the U-Boot/loader route) owns the end of the run, and reset-after is not
 *     armed. With no loader to return to (DarwinBoot/UniXNU: the slot stays 0 and loader_return() comes straight
 *     back), reset-after arms even when loader_return_after is in the line. psci-panic-reset has no such rule.
 *
 * Neither depends on the other processors. SYSTEM_RESET resets the whole system from whichever core calls it
 * (PSCI 1.1, 5.10); nothing here signals, waits for or hands over to another core. The panic path has already
 * stopped them (the panic's debugger entry), or they were never started; the timer runs on any core.
 *
 * Provenance: reset-after follows piano's k27 0056 (piano-reset-after=<s>; PIANO 613a209 and PIANO-E ea12db1,
 * patches/k27/0056-k27-piano-reset-after-s-PSCI-reset-after-N-seconds-Gunyah-wa.patch, the same blob) in
 * behaviour only. It is written fresh: piano's repository has no LICENSE (review F10a), and its Gunyah watchdog
 * arming and pets (0056) and PMIC SDAM restart reason (0057) are hardware writes this kernel does not make. UniXNU
 * (dff2765) has no kernel equivalent: its timed reset is a binary patch at kernel entry (scripts/patch-xnu-entry-probe.py).
 *
 * If the firmware returns, the caller's own fallback runs (halt_all_cpus() hands control back to the loader; a
 * panic goes on as it did before K2; reset-after lets the run go on).
 *
 * A3 (reenter_uboot.c, boot-arg reenter-uboot=): when U-Boot stashed itself before UniXNU and the kernel armed the
 * stash, both ends go back into U-Boot with no reset instead, so the log comes back with them. reset-after's timer
 * then ends in loader_return() (the other cores off, the drivers stopped) and the jump; a panic keeps
 * psci-panic-reset's hold and then goes on to loader_return() (osfmk/kern/debug.c), which ends in the jump. If the
 * jump cannot be made, reenter_uboot_now() asks for the PSCI reset itself (psci_halt_reset_quiet()).
 *
 * w0 (25 Nov, gains plan 0.3): icewdt=1, the Gunyah watchdog; see icewdt_init() below.
 */

#include <kern/startup.h>
#include <kern/misc_protos.h>
#include <kern/debug.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <machine/machine_routines.h>          /* CH2: ml_get_interrupts_enabled (icewdt_apple) */
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <IOKit/IOPlatformExpert.h>

#define PSCI_SYSTEM_OFF         0x84000008u
#define PSCI_SYSTEM_RESET       0x84000009u

/* q41b, K2: a panic resets only when asked, after this many seconds with the panic on screen (0: never) */
static TUNABLE(uint32_t, psci_panic_reset, "psci-panic-reset", 0);
/* K2: an orderly reset this many seconds after early boot (0: never) */
static TUNABLE(uint32_t, psci_reset_after, "reset-after", 0);
/* P123-109: a panic's text goes to the storage log before the wait (1, built in; 0: as before, the text stays in memory) */
static TUNABLE(uint32_t, psci_panic_flush, "psci-panic-flush", 1);

extern uint64_t loader_stub_slot[4];    /* start.s: [1] is the loader's return stub, 0 when no loader listens */
extern void redwood_adreno_stop(void);
void psci_panic_reset_wait(void);
extern const char *hakios_iceland_ufs_close_panic(const char *text);   /* bsd/dev/hakios_iceland_ufs.c (P123-109) */
#if defined(XNU_TARGET_OS_OSX)
extern void hakios_iceland_dpu_panic_show(void);        /* bsd/dev/hakios_iceland_dpu.c (dpu-direct=1) */
#endif
void psci_halt_reset_quiet(void);
/* reenter_uboot.c (A3) */
extern bool reenter_uboot_armed(void);
extern void reenter_uboot_reason(uint32_t reason);
extern void reenter_uboot_from_thread(uint32_t reason);
#define REENTER_UBOOT_REASON_RESET_AFTER 1u
#define REENTER_UBOOT_REASON_PANIC      2u

static int psci_halt_hvc;       /* 1 = HVC, 0 = SMC */

/*
 * kit2 g-hw (K8, sheng's BootResetCore.h way): the end's reason in the PMIC's SDAM reboot-reason cell, with icesdam=1
 * only (off by default; bsd/dev/hakios_iceland_buttons.c says what is written where). Returns at once otherwise.
 */
extern int hakios_iceland_sdam_reason(uint32_t reason, int from_panic);
#define ICESDAM_PANIC           0x61u
#define ICESDAM_WATCHDOG        0x62u
#define ICESDAM_RESTART         0x63u
#define ICESDAM_RESET_AFTER     0x64u
#define ICESDAM_OFF             0x65u

static int
psci_halt_call(uint32_t fn)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = 0;
	register uint64_t x2 __asm__("x2") = 0;
	register uint64_t x3 __asm__("x3") = 0;

	if (psci_halt_hvc) {
		__asm__ volatile ("hvc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) :
		    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
		    "cc", "memory");
	} else {
		__asm__ volatile ("smc #0" : "+r"(x0) : "r"(x1), "r"(x2), "r"(x3) :
		    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
		    "cc", "memory");
	}
	return (int)x0;
}

/*
 * w0: icewdt=1, the hypervisor's watchdog. A hang of this kernel (no heartbeat for 30 s) resets the tablet through
 * Gunyah, with nobody at the power key, and the boot chain then starts its default system.
 *
 * Sheng's way, in behaviour only (written fresh; the piano/sheng device repository has no LICENSE, review F10a):
 * research/refs/piano-macos-code002-2026-11-23 (e9ff4f0) package/BootResetCore.h:26-28 (the four calls, 30000 ms,
 * enable 3 / disable 2), BootReset.c:133-182 (status probe, set time, enable, a ping every 10 s, a deadline after which
 * the pings stop, a stop flag), BootLog.c:3035-3050 (armed at EARLY_BOOT; the deadline is the run's timed end + 30 s)
 * and BootLog.c:2951-2955 (a panic stops the pings). The older sheng-forks-2026-11-14 main (1108068) BootReset.c:104-137
 * is the same with 60 s. The SMCCC facts are also the owner's Linux's (linux a2e1ea44d3c3
 * drivers/watchdog/gunyah_wdt.c:14-22 vendor hypervisor fast calls 0x86000005 control, 6 status, 7 ping, 8 set time;
 * :31-32 control 3 on, 2 off; :34-38 0 ok, -1 not implemented; :117-121 status x2 = ms since the last ping; :189-194
 * at most 32 s).
 *
 * The calls go over this file's PSCI conduit: "smc" on the tablet, as sheng and Linux make them; "hvc" on QEMU's
 * virt machine, whose PSCI emulation answers every other function NOT_SUPPORTED, so there icewdt says so once and
 * does nothing. The pings ride on the kernel's 10 s heartbeat (loader_return.c hv_wdt_pet() -> icewdt_beat()), a
 * thread call: a kernel whose timers and thread calls no longer run is a hung kernel, and 30 s later it is reset.
 *
 *   off      no icewdt=1 on the line (not built in), no PSCI conduit, or a status other than 0.
 *   timed    with reset-after=<s> armed, the pings stop <s> + 30 s after boot (sheng: autoreset + 30): a run whose
 *            orderly end hung is reset 30 s later.
 *   test     icewdt_test=<s> (a test line only): the pings stop <s> s after boot, as if the kernel hung there; the
 *            hypervisor's reset 30 s later is the proof (the forced-hang run). It wins over reset-after's deadline.
 *   panic    the processor that panicked pings once more when the panic ends (psci_panic_reset_wait()) and never
 *            again: the panic stays readable for 30 s, then the hypervisor resets. psci-panic-reset=<s> (s < 30)
 *            still resets first, its own way. Sheng stops at the panic without that last ping (20 to 30 s).
 *   disarmed (control 2) right before our PSCI SYSTEM_RESET or SYSTEM_OFF, and before a loader or U-Boot takes the
 *            machine back (psci_panic_reset_wait() with A3, reset-after's A3 end, loader_return()): nothing pings there.
 */
#define ICEWDT_CONTROL          0x86000005u
#define ICEWDT_STATUS           0x86000006u
#define ICEWDT_PING             0x86000007u
#define ICEWDT_SET_TIME         0x86000008u
#define ICEWDT_ENABLE           3u
#define ICEWDT_DISABLE          2u
#define ICEWDT_TIMEOUT_MS       30000u          /* Gunyah takes at most 32000 */

/* the one writable word (8 B): 0 not armed or stopped, UINT64_MAX armed for good ("until 0 s"), else until this mach time */
static uint64_t icewdt_until;

void icewdt_beat(void);
bool icewdt_stop(bool disarm);
static int psci_halt_restart(unsigned int type);
static int psci_halt_call(uint32_t fn);
static int32_t icewdt_call(uint32_t fn, uint64_t a1, uint64_t a2, uint64_t *r2);

/*
 * kit2 g-hw: the BARK. Tablet run w0h2 (25 Nov, STATE 0z256): icewdt_test=600 stopped the pings, the VM went down ~26 s later
 * (the bite), but the screen stayed black and Fedora came back only after a press of the power key (PON KPDPWR_N +
 * HARD_RESET); every PSCI SYSTEM_RESET of ours (reset-after, psci-panic-reset) boots Fedora by itself. So on this device a
 * Gunyah bite stops our VM instead of resetting the SoC, and a hang must end in our own PSCI reset while we still can.
 *
 * Sheng arms the same Gunyah watchdog with equal times and no bark (UniXNU-sheng package/BootReset.c:133-191,
 * BootResetCore.h:26-28: SET_TIME 30000, 30000; BootWatchdogPolicy.c: no hardware watchdog policy beyond that), and so does
 * the owner's Linux (a2e1ea44d3c3 drivers/watchdog/gunyah_wdt.c:66-90 SET_TIME(timeout_ms, timeout_ms), no interrupt, no
 * device-tree node; :206-210 at most 32 s). The bark facts are Qualcomm's own device trees (uefi-sheng b303410c
 * Resources/DTBs, decompiled vendor DTBs; facts only): SM8550 qrd8550.dts:36283-36286 "qcom,gh-watchdog" interrupts
 * <GIC_SPI 0 IRQ_TYPE_EDGE_RISING> (the Gunyah watchdog's bark); SM8850 infiniti.dts:8153-8162 qcom,wdt@17600000 SPI 0 (bark),
 * qcom,bark-time 11000 ms, pet-time 9360 ms; the owner's kaanapali.dtsi:7415-7420 watchdog@17600000 SPI 0 too. The two
 * SET_TIME arguments are taken as (bark, bite), as Qualcomm's downstream gh_watchdog passes them (not in our sources: the
 * tablet proves it; with equal values, as Linux and sheng give them, the order does not matter).
 *
 *   icewdt_bark=<s>  (with icewdt=1; default 20, 0 = no bark: equal times as before) SET_TIME(bark <s> * 1000, bite 30000).
 *                    Once the GIC is up (the first heartbeat that finds it), SPI 0 (INTID 32, edge) is taken; its handler,
 *                    in interrupt context: the K8 reason 0x66 "bark" (icesdam=1 only, no lock), the watchdog disabled, PSCI
 *                    SYSTEM_RESET -- the path that brings Fedora back by itself. If SET_TIME refuses the pair, equal times
 *                    (no bark) and a line says so. Only a hang with interrupts off on the processor SPI 0 is routed to (the
 *                    one that took it) still ends in the bite, and then in the owner's power key.
 */
extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
#define ICEWDT_BARK_INTID       32u             /* GIC SPI 0 */
#define ICESDAM_BARK            0x66u
static uint32_t icewdt_bark_ms;                 /* 0: no bark armed */
static int icewdt_bark_state;                   /* 0 not taken yet, 1 SPI 0 ours, -1 refused */

static void
icewdt_bark(__unused void *context, __unused uint32_t intid)
{
	gic_v3_spi_mask(ICEWDT_BARK_INTID);
	__atomic_store_n(&icewdt_until, 0, __ATOMIC_RELAXED);
	(void)hakios_iceland_sdam_reason(ICESDAM_BARK, 1);      /* (no line, no lock: interrupt context) */
	(void)icewdt_call(ICEWDT_CONTROL, ICEWDT_DISABLE, 0, NULL);
	(void)psci_halt_call(PSCI_SYSTEM_RESET);
}

/* from the heartbeat (thread call): SPI 0 taken once the GIC driver is up; one line */
static void
icewdt_bark_take(void)
{
	kern_return_t kr;

	if (icewdt_bark_ms == 0 || icewdt_bark_state != 0) {
		return;
	}
	kr = gic_v3_spi_attach(ICEWDT_BARK_INTID, true, icewdt_bark, NULL);
	if (kr == KERN_INVALID_ARGUMENT) {
		return;                 /* the GIC is not up yet: the next heartbeat tries again */
	}
	icewdt_bark_state = kr == KERN_SUCCESS ? 1 : -1;
	printf("icewdt: bark at %u ms on SPI 0 (intid %u): %s (%d)\n", icewdt_bark_ms, ICEWDT_BARK_INTID,
	    kr == KERN_SUCCESS ? "taken: a bark is our PSCI SYSTEM_RESET" : "NOT taken: the bite stays", kr);
}

/* an SMCCC 1.1 call with two arguments over the PSCI conduit; x0 (an int) and x2 come back */
static int32_t
icewdt_call(uint32_t fn, uint64_t a1, uint64_t a2, uint64_t *r2)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = a1;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = 0;

	if (psci_halt_hvc) {
		__asm__ volatile ("hvc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
		    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
		    "cc", "memory");
	} else {
		__asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
		    "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17",
		    "cc", "memory");
	}
	if (r2 != NULL) {
		*r2 = x2;
	}
	return (int32_t)x0;
}

/* every heartbeat (loader_return.c hv_wdt_pet, 10 s): a ping while armed */
void
icewdt_beat(void)
{
	uint64_t until = __atomic_load_n(&icewdt_until, __ATOMIC_RELAXED);

	if (until == 0) {
		return;
	}
	icewdt_bark_take();     /* kit2 g-hw: SPI 0, once the GIC is up */
	if (until != UINT64_MAX && mach_absolute_time() >= until) {
		__atomic_store_n(&icewdt_until, 0, __ATOMIC_RELAXED);
		printf("icewdt: the pings end here (icewdt_test, or reset-after + 30 s): %s (icesdam %d)\n",
		    icewdt_bark_state == 1 ? "the bark (our PSCI reset) comes before the bite" : "the bite in 30 s",
		    hakios_iceland_sdam_reason(ICESDAM_WATCHDOG, 0));
		return;
	}
	(void)icewdt_call(ICEWDT_PING, 0, 0, NULL);
}

/*
 * kit1-sleep (boot-arg platform-sleep=1): the board's tick while the system sleeps, every 10 s on the boot processor with
 * interrupts masked and the others off, where no thread call runs -- sheng's ShengSleep.cpp tick() -> BootReset.c's
 * boot_reset_watchdog_ping (research/refs/unixnu-sheng-2026-11-23-tip package/ShengSleep.cpp:109-114). The same ping as
 * icewdt_beat(), with its deadline, but no line (nothing may print there). The loader's watchdog (hv_wdt_pet=1,
 * loader_return.c) takes the same call (0x86000007), so it is pinged too when only that one is armed. 1: pinged.
 */
int icewdt_sleep_tick(void);
int
icewdt_sleep_tick(void)
{
	uint64_t until = __atomic_load_n(&icewdt_until, __ATOMIC_RELAXED);
	uint32_t loader_wdt = 0;

	if (until != 0 && (until == UINT64_MAX || mach_absolute_time() < until)) {
		(void)icewdt_call(ICEWDT_PING, 0, 0, NULL);
		return 1;
	}
	if (until != 0) {
		__atomic_store_n(&icewdt_until, 0, __ATOMIC_RELAXED);  /* the deadline passed while asleep: the pings end */
		return 0;
	}
	if (PE_halt_restart == psci_halt_restart && PE_parse_boot_argn("hv_wdt_pet", &loader_wdt, sizeof(loader_wdt)) &&
	    loader_wdt != 0) {
		(void)icewdt_call(ICEWDT_PING, 0, 0, NULL);
		return 1;
	}
	return 0;
}

/* kit1-sleep: the PSCI conduit, for the board (IcelandSleep.cpp): 1 hvc (QEMU's virt), 0 smc (the tablet), -1 none */
int psci_halt_conduit(void);
int
psci_halt_conduit(void)
{
	return PE_halt_restart == psci_halt_restart ? psci_halt_hvc : -1;
}

/* the pings end: disarm (control 2) or one last ping. No line: any context (a panic, the cross-call of loader_return()). */
bool
icewdt_stop(bool disarm)
{
	if (__atomic_exchange_n(&icewdt_until, 0, __ATOMIC_RELAXED) == 0) {
		return false;
	}
	(void)icewdt_call(disarm ? ICEWDT_CONTROL : ICEWDT_PING, disarm ? ICEWDT_DISABLE : 0, 0, NULL);
	return true;
}

/*
 * CH2 item 2, icewdt_apple=1 (iokit/Native/IcelandWatchdog: the collection's IOWatchdog published with this watchdog behind
 * it): 0 disableWatchdog, 1 enableWatchdog, 2 extendWatchdog. 1 and 2 are a ping while armed (never past reset-after's
 * deadline or a panic: the heartbeat's own rule); 0 is counted only (the heartbeat keeps pinging: a hung kernel is still
 * reset). A line for each enable / disable and the 1st, 100th and 10000th extend, only with interrupts on. 1: armed.
 */
/* FINAL1: 1 while icewdt has the Gunyah watchdog armed (icewdt=1, or icewdt=2 with reset-after); IcelandWatchdog's gate */
int icewdt_armed(void);
int
icewdt_armed(void)
{
	return __atomic_load_n(&icewdt_until, __ATOMIC_RELAXED) != 0;
}

int icewdt_apple(int what);
int
icewdt_apple(int what)
{
	static uint32_t n[3];
	uint64_t until = __atomic_load_n(&icewdt_until, __ATOMIC_RELAXED);
	const bool armed = until != 0 && (until == UINT64_MAX || mach_absolute_time() < until);
	uint32_t k;

	if (what < 0 || what > 2) {
		return 0;
	}
	k = __atomic_add_fetch(&n[what], 1, __ATOMIC_RELAXED);
	if (what != 0 && armed) {
		(void)icewdt_call(ICEWDT_PING, 0, 0, NULL);
	}
	if ((what != 2 || k == 1 || k == 100 || k == 10000) && ml_get_interrupts_enabled()) {
		printf("icewdt: apple: %s %u: %s\n", what == 0 ? "disable" : what == 1 ? "enable" : "extend", k,
		    !armed ? "not armed" : what != 0 ? "pinged" : "kept armed");
	}
	return armed;
}

static void
icewdt_init(bool timed)
{
	uint32_t on = 0, test = 0, end = 0;
	uint64_t since = 0, until = UINT64_MAX;
	int32_t status, set = 0, enable = 0;

	if (!PE_parse_boot_argn("icewdt", &on, sizeof(on)) || (on != 1 && on != 2)) {
		return;
	}
	/*
	 * FINAL1 (30 Nov): icewdt=2, built in (pexpert/arm/pe_builtin_args.c), arms only an UNATTENDED run: one whose
	 * reset-after= is armed (timed). An install boot (no reset-after on its line) gets no watchdog, as before; icewdt=1 on
	 * a line still arms it on any boot, icewdt=0 turns it off.
	 */
	if (on == 2 && !timed) {
		printf("icewdt: icewdt=2: no reset-after armed: off\n");
		return;
	}
	if (PE_halt_restart != psci_halt_restart) {
		printf("icewdt: no PSCI conduit: off\n");
		return;
	}
	status = icewdt_call(ICEWDT_STATUS, 0, 0, &since);
	if (status != 0) {
		printf("icewdt: Gunyah watchdog status %d over %s: not supported, off\n", status, psci_halt_hvc ? "hvc" : "smc");
		return;
	}
	(void)icewdt_call(ICEWDT_CONTROL, ICEWDT_DISABLE, 0, NULL);
	{
		/* kit2 g-hw: the bark first (icewdt_bark=<s>, default 20; 0 = equal times as before); refused: equal times */
		uint32_t bark_s = 20;

		(void)PE_parse_boot_argn("icewdt_bark", &bark_s, sizeof(bark_s));
		if (bark_s != 0 && bark_s * 1000 < ICEWDT_TIMEOUT_MS) {
			set = icewdt_call(ICEWDT_SET_TIME, bark_s * 1000, ICEWDT_TIMEOUT_MS, NULL);
			if (set == 0) {
				icewdt_bark_ms = bark_s * 1000;
			} else {
				printf("icewdt: SET_TIME(bark %u, bite %u) refused (%d): no bark, equal times\n", bark_s * 1000,
				    ICEWDT_TIMEOUT_MS, set);
			}
		}
	}
	if (icewdt_bark_ms == 0) {
		set = icewdt_call(ICEWDT_SET_TIME, ICEWDT_TIMEOUT_MS, ICEWDT_TIMEOUT_MS, NULL);
	}
	if (set == 0) {
		enable = icewdt_call(ICEWDT_CONTROL, ICEWDT_ENABLE, 0, NULL);
	}
	if (set != 0 || enable != 0) {
		printf("icewdt: set time %d, enable %d: not armed\n", set, enable);
		return;
	}
	if (PE_parse_boot_argn("icewdt_test", &test, sizeof(test)) && test != 0) {
		end = test;                     /* the forced-hang test: the pings stop here */
	} else if (timed) {
		end = psci_reset_after + 30;
	}
	if (end != 0) {
		clock_interval_to_deadline(end, NSEC_PER_SEC, &until);
	}
	__atomic_store_n(&icewdt_until, until, __ATOMIC_RELAXED);
	printf("icewdt: Gunyah watchdog over %s (last ping %llu ms ago): armed %u ms (bark %u ms), a ping every 10 s (until %u s%s)\n",
	    psci_halt_hvc ? "hvc" : "smc", (unsigned long long)since, ICEWDT_TIMEOUT_MS, icewdt_bark_ms, end,
	    test != 0 ? ": icewdt_test" : "");
}

static int
psci_halt_restart(unsigned int type)
{
	uint32_t fn;

	switch (type) {
	case kPEPanicRestartCPU:
		if (psci_panic_reset == 0) {
			return -1;      /* the loader keeps the panic on screen; psci-panic-reset=<s> opts in */
		}
		fn = PSCI_SYSTEM_RESET;
		break;
	case kPERestartCPU:
		/* haltRestart() turns a panic's restart into this one on arm64; the panic state still tells them apart. */
		if (panic_active() && psci_panic_reset == 0) {
			return -1;
		}
		fn = PSCI_SYSTEM_RESET;
		break;
	case kPEHaltCPU:
		fn = PSCI_SYSTEM_OFF;
		break;
	default:
		return -1;
	}

	/* kit2 g-hw (K8): a panic's reason is already there (psci_panic_reset_wait); else restart / power off (first wins) */
	(void)hakios_iceland_sdam_reason(panic_active() ? ICESDAM_PANIC : fn == PSCI_SYSTEM_OFF ? ICESDAM_OFF : ICESDAM_RESTART,
	    panic_active());
	printf("psci: %s (0x%08x) over %s%s\n",
	    fn == PSCI_SYSTEM_RESET ? "SYSTEM_RESET" : "SYSTEM_OFF", fn, psci_halt_hvc ? "hvc" : "smc",
	    icewdt_stop(true) ? "; icewdt disarmed" : "");
	(void)psci_halt_call(fn);
	return -1;      /* only if the firmware refused; halt_all_cpus() falls back to the loader */
}

/* K2: the panic's own line ("panic(cpu N caller ...): ...") once more, last on the screen for the photo; the line, or NULL */
static char psci_panic_line[200];
static volatile uint32_t psci_panic_flushing;   /* P123-109-fix2 (CP-1): the log round of psci_panic_reset_wait is running */

static const char *
psci_panic_reset_reason(void)
{
	char *line = psci_panic_line;
	const char *p, *end;
	size_t n = 0;

	if (debug_buf_base == NULL || debug_buf_ptr <= debug_buf_base) {
		return NULL;
	}
	end = debug_buf_ptr - debug_buf_base > 64 * 1024 ? debug_buf_base + 64 * 1024 : debug_buf_ptr;
	for (p = debug_buf_base; p + 9 <= end && strncmp(p, "panic(cpu", 9) != 0; p++) {
		;
	}
	if (p + 9 > end) {
		return NULL;
	}
	while (p < end && *p != '\n' && n < sizeof(psci_panic_line) - 1) {
		line[n++] = (*p >= 32 && *p < 127) ? *p : '?';
		p++;
	}
	line[n] = '\0';
	printf("psci-panic-reset: %s\n", line);
	return line;
}

/*
 * K2: the last line ("... firing ...") is given this long to reach the console feed before the reset (the host and
 * QEMU's pollers read the ring and the message buffer a few times a second; piano's 0056 waits 200 ms).
 */
#define PSCI_LAST_LINE_MS       1000u

/* a busy wait on the timebase: a panicked processor, interrupts off, nothing to block on */
static void
psci_panic_reset_spin(uint64_t ms)
{
	uint64_t interval, deadline;

	nanoseconds_to_absolutetime(ms * NSEC_PER_MSEC, &interval);
	deadline = mach_absolute_time() + interval;
	while (mach_absolute_time() < deadline) {
		__asm__ volatile ("yield" ::: "memory");
	}
}

/*
 * K2: psci-panic-reset=<s>, from the end of the panic path (osfmk/kern/debug.c) on the processor that panicked,
 * interrupts off, before the panic would go back to the loader. Unset, or with no PSCI conduit, it returns at once
 * and the panic ends as before. It returns only if the firmware does not reset.
 */
/* the wait after the text is shown (and after the log round): the panic stays on the screen, then the reset */
static void
psci_panic_reset_tail(bool a3)
{
	printf("psci-panic-reset: the panic stays on the screen for %u s, then %s\n", psci_panic_reset,
	    a3 ? "reenter-uboot" : "PSCI SYSTEM_RESET");
	psci_panic_reset_spin((uint64_t)psci_panic_reset * 1000);
	if (a3) {
		/* A3: the caller (osfmk/kern/debug.c) goes on to loader_return(), which ends in reenter_uboot_now() */
		printf("psci-panic-reset: firing (reenter-uboot)\n");
		reenter_uboot_reason(REENTER_UBOOT_REASON_PANIC);
		psci_panic_reset_spin(PSCI_LAST_LINE_MS);
		return;
	}
	printf("psci-panic-reset: firing (PSCI SYSTEM_RESET)\n");
	psci_panic_reset_spin(PSCI_LAST_LINE_MS);
	PE_sync_panic_buffers();        /* the panic region written back first, as XNU's own panic restart does */
	(void)psci_halt_restart(kPEPanicRestartCPU);
	printf("psci-panic-reset: the firmware did not reset; the panic ends as before\n");
}

void
psci_panic_reset_wait(void)
{
	static uint32_t entered;
	bool a3 = reenter_uboot_armed();

#if defined(XNU_TARGET_OS_OSX)
	hakios_iceland_dpu_panic_show();        /* dpu-direct: the pipes back on the panel memory first, so the panic shows */
#endif
	(void)hakios_iceland_sdam_reason(ICESDAM_PANIC, 1);     /* kit2 g-hw (K8): icesdam=1 only; no lock, no line */
	/* w0 icewdt: U-Boot takes over (A3): disarmed; else one last ping, and the hypervisor resets 30 s from now */
	if (icewdt_stop(a3)) {
		printf("icewdt: %s\n", a3 ? "disarmed (U-Boot is next)" : "last ping: the hypervisor resets in 30 s");
	}

	if (psci_panic_reset == 0 || PE_halt_restart != psci_halt_restart) {
		if (a3) {
			reenter_uboot_reason(REENTER_UBOOT_REASON_PANIC);       /* loader_return() next: back into U-Boot */
		}
		return;
	}
	if (__atomic_fetch_add(&entered, 1, __ATOMIC_RELAXED) != 0) {
		if (psci_panic_flushing != 0) {
			/* P123-109-fix2 (CP-1): the panic came from inside the storage log round: no text saved, but the 20 s stay */
			psci_panic_flushing = 0;
			printf("psci-panic-reset: the storage log round panicked: the panic text is NOT saved\n");
			psci_panic_reset_tail(a3);
			return;
		}
		/* a panic during the wait, or a nested panic's bailout: no second wait */
		printf("psci-panic-reset: firing again (PSCI SYSTEM_RESET)\n");
		(void)psci_halt_call(PSCI_SYSTEM_RESET);
		return;
	}
	const char *reason = psci_panic_reset_reason();

	if (psci_panic_flush != 0) {
		/*
		 * P123-109: the panic text is printed after the panic began, which the kernel's message buffer (what the storage
		 * log copies) does not take any more; the storage log gets the line and its last round now, before the wait.
		 * Only that round, polled, only when the storage lock is free. Every command waits at most 1 s and the first
		 * that fails ends the round: a dead unit costs about 1.1 s, a slow one that still answers the sum of its
		 * commands (a round has a few). Nothing is saved while another processor holds the storage lock.
		 */
		const char *why;

		psci_panic_flushing = 1;        /* (a panic inside the round comes back here: see the nested entry above) */
		why = hakios_iceland_ufs_close_panic(reason);
		psci_panic_flushing = 0;
		printf("psci-panic-reset: the panic text is %s\n", why == NULL ? "saved to the storage log" : "NOT saved");
		if (why != NULL) {
			printf("psci-panic-reset: not saved: %s\n", why);
		}
	}
	psci_panic_reset_tail(a3);
}

/* A3: PSCI SYSTEM_RESET from a context that may not print (interrupts off); returns only if there is none */
void
psci_halt_reset_quiet(void)
{
	if (PE_halt_restart == psci_halt_restart) {
		(void)psci_halt_call(PSCI_SYSTEM_RESET);
	}
}

/* K2: reset-after=<s> */
static void
psci_reset_after_fire(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	bool a3 = reenter_uboot_armed();

	printf("reset-after: %u s reached: the run's end (GPU, Wi-Fi, audio DSP stopped), then %s (icesdam %d)\n",
	    psci_reset_after, a3 ? "reenter-uboot" : "PSCI SYSTEM_RESET", hakios_iceland_sdam_reason(ICESDAM_RESET_AFTER, 0));
	{
		extern void hakios_iceland_buttons_stop(void);  /* PMT1: bsd/dev/hakios_iceland_buttons.c (icebtn_irq=1) */
		extern void hakios_iceland_tsens_irq_stop(void); /* PMT1: bsd/dev/hakios_iceland_tsens.c (icetherm_irq=1) */

		hakios_iceland_buttons_stop();          /* the PON / gpio6 interrupt bytes as found (nothing without the word) */
		hakios_iceland_tsens_irq_stop();        /* the TSENS masks, thresholds, INT_EN as found, lines given back */
	}
	redwood_adreno_stop();          /* a GPU kept for the system is given back while there is a thread to wait in */
	{
		extern void hakios_iceland_adsp_stop(void);     /* bsd/dev/hakios_iceland_adsp.c (icedsp=) */

		hakios_iceland_adsp_stop();     /* the iceland one: its clients, GLINK, the DSP, then banks 8 / 7 */
	}
#if defined(XNU_TARGET_OS_OSX)
	{
		extern void hakios_iceland_pcie_stop(void);     /* bsd/dev/hakios_iceland_pcie.c (icepcie_lx=1) */
		extern void hakios_iceland_bt_stop(void);       /* bsd/dev/hakios_iceland_bt.c (icebt=N) */

		hakios_iceland_bt_stop();       /* the Bluetooth stage ended, uart18 and bt-enable put back as found */
		hakios_iceland_pcie_stop();     /* the ath12k driver stopped, PCIe0 and the WCN7860 put back as found */
	}
	{
		extern void hakios_iceland_dpu_stop(void);      /* bsd/dev/hakios_iceland_dpu.c (dpu-direct=1) */

		hakios_iceland_dpu_stop();      /* the pipes back on the panel memory, the display's SMMU bank as found */
	}
	{
		/*
		 * w3-power: with disp-sleep=1 the render server may have turned the display off (the backlight off, BACKLIGHT_ENABLE 0
		 * on both KTZ8869): the backlight goes back on at its kept level before the jump, so U-Boot and the next kit are
		 * seen. ENODEV (nothing written) unless icebl>=2 found the ICs.
		 */
		extern int hakios_iceland_backlight_power(int on);     /* bsd/dev/hakios_iceland_backlight.c */
		unsigned int dsleep = 0;

		if (PE_parse_boot_argn("disp-sleep", &dsleep, sizeof(dsleep)) && (dsleep == 1 || dsleep == 2)) {
			if (dsleep == 2) {   /* the panel too was put to sleep by DCS: sleep-out and display-on first (nothing if on) */
				extern int hakios_iceland_dsi_panel(int on);     /* bsd/dev/hakios_iceland_dsi.c (25hot1) */

				printf("reset-after: disp-sleep: the panel on (%d)\n", hakios_iceland_dsi_panel(1));
			}
			printf("reset-after: disp-sleep: the backlight on at its kept level (%d)\n", hakios_iceland_backlight_power(1));
		}
	}
	{
		extern int hakios_iceland_backlight_restore(void);    /* bsd/dev/hakios_iceland_backlight.c (icebl=2) */

		(void)hakios_iceland_backlight_restore();     /* w3-keys: the backlight's level and on/off as found */
	}
#endif
	if (a3) {
		if (icewdt_stop(true)) {
			printf("icewdt: disarmed (U-Boot is next)\n");
		}
		printf("reset-after: firing (reenter-uboot)\n");
		delay_for_interval(PSCI_LAST_LINE_MS, NSEC_PER_MSEC);
		/* the other cores off, the drivers stopped, the jump; if it cannot be made, the PSCI reset (quietly) */
		reenter_uboot_from_thread(REENTER_UBOOT_REASON_RESET_AFTER);
		for (;;) {
			__builtin_arm_wfi();    /* neither happened: interrupts may be off, so no line; stay out of the way */
		}
	}
	printf("reset-after: firing (PSCI SYSTEM_RESET)\n");
	delay_for_interval(PSCI_LAST_LINE_MS, NSEC_PER_MSEC);
	/*
	 * Interrupts stay on: the handler prints its own line, and console output with interrupts off outside a
	 * panic is itself a panic ("Console I/O from interrupt-disabled context", serial_console.c; K2 run timer60).
	 * Nothing has to be held off for the call: SYSTEM_RESET does not return when it works.
	 */
	(void)psci_halt_restart(kPERestartCPU);
	printf("reset-after: the firmware did not reset; the run goes on\n");
}

static bool
psci_reset_after_init(void)
{
	uint32_t lra = 0;
	uint64_t deadline;
	thread_call_t call;

	if (psci_reset_after == 0) {
		return false;
	}
	if (PE_halt_restart != psci_halt_restart) {
		printf("reset-after: not armed: no PSCI conduit\n");
		return false;
	}
	if (PE_parse_boot_argn("loader_return_after", &lra, sizeof(lra)) && lra != 0 && loader_stub_slot[1] != 0) {
		printf("reset-after: not armed: loader_return_after=%u and a loader to return to own the end of the run\n", lra);
		return false;
	}
	call = thread_call_allocate_with_options(psci_reset_after_fire, NULL, THREAD_CALL_PRIORITY_KERNEL_HIGH,
	    THREAD_CALL_OPTIONS_ONCE);
	clock_interval_to_deadline(psci_reset_after, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(call, deadline);
	if (reenter_uboot_armed()) {
		printf("reset-after: armed %u s (then reenter-uboot)\n", psci_reset_after);
		return true;
	}
	printf("reset-after: armed %u s (then PSCI SYSTEM_RESET over %s%s)\n", psci_reset_after,
	    psci_halt_hvc ? "hvc" : "smc", lra != 0 ? "; loader_return_after has no loader to return to" : "");
	return true;
}

/* true when node/name says HVC */
static bool
psci_halt_method(const char *node, const char *name)
{
	DTEntry entry;
	void const *prop;
	unsigned int size;

	if (SecureDTLookupEntry(NULL, node, &entry) != kSuccess ||
	    SecureDTGetProperty(entry, name, &prop, &size) != kSuccess ||
	    size < 3) {
		return false;
	}
	return strncmp((const char *)prop, "hvc", 3) == 0;
}

static void
psci_halt_init(void)
{
	DTEntry psci;
	DTEntry chosen;
	void const *prop;
	unsigned int size;
	bool have_psci = SecureDTLookupEntry(NULL, "/psci", &psci) == kSuccess;
	bool have_method = SecureDTLookupEntry(NULL, "/chosen", &chosen) == kSuccess &&
	    SecureDTGetProperty(chosen, "psci-method", &prop, &size) == kSuccess && size >= 3;

	if (!have_psci && !have_method) {
		printf("psci: no /psci node and no /chosen/psci-method; PE_halt_restart left NULL\n");
		if (psci_panic_reset != 0) {
			printf("psci-panic-reset: not armed: no PSCI conduit\n");
		}
		(void)psci_reset_after_init();
		icewdt_init(false);     /* says "no PSCI conduit" when asked for */
		return;
	}
	/* /psci is the binding's own answer; the loader's /chosen/psci-method overrides it when it is there. */
	if (have_psci) {
		psci_halt_hvc = psci_halt_method("/psci", "method");
	}
	if (have_method) {
		psci_halt_hvc = strncmp((const char *)prop, "hvc", 3) == 0;
	}
	PE_halt_restart = psci_halt_restart;
	printf("psci: reset and power off over %s (PE_halt_restart set; panic reset %s)\n",
	    psci_halt_hvc ? "hvc" : "smc", psci_panic_reset ? "on" : "off");
	if (psci_panic_reset != 0) {
		printf("psci-panic-reset: armed %u s (a panic stays on the screen that long, then PSCI SYSTEM_RESET)\n",
		    psci_panic_reset);
	}
	icewdt_init(psci_reset_after_init());
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, psci_halt_init);
