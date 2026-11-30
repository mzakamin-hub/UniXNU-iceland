/*
 * kit1-sleep: the OnePlus Pad 4's (iceland, SM8850 "kaanapali") half of platform sleep, boot-arg platform-sleep=1, off by
 * default. Sheng's ShengSleep.cpp / ShengSleep.h (UniXNU-sheng #127, 2061710 / 927a458; read at
 * research/refs/unixnu-sheng-2026-11-23-tip package/ShengSleep.cpp:1-195, ShengSleep.h:1-90, BSD-2-Clause-Patent; written
 * here in this port's terms) with our hardware's values, given to osfmk/arm64/platform_sleep.c (ArmCpu #7's sleepBootWait
 * for GenericARMCPU), which calls them on the boot processor with interrupts masked while the others are off.
 *
 * Wake sources. Sheng: the lid (TLMM GPIO 171 on the TLMM summary SPI 208) and the power key. Ours: the power key only --
 * our cover's hall sensor is the ADSP sensor hub's (kaanapali-oneplus-iceland.dts:603-604), not an AP interrupt -- plus
 * the wake-after timer (platform-sleep-wake-after=<s>, sheng's word) for tests.
 *
 * The power key, sheng's way (ButtonProbe.cpp:4-10, 74-91, 217-240): PMK8850 PON "hlos" (SPMI SID 0, peripheral 0x13),
 * KPDPWR_N = interrupt bit 7, both edges (pmk8850.dtsi:29-40); the arbiter gathers it into spmi_bus0's "periph_irq", PDC
 * pin 1, which the PDC passes on as GIC SPI 745 + 1 = 746, INTID 778 (kaanapali.dtsi:5242-5255 and qcom,pdc-ranges
 * <0 745 38> at :5093). Register forms from the owner's mainline Linux a2e1ea44d3c3 (facts only, GPL code not copied):
 * spmi-pmic-arb.c v8 (glymur) per APID in "chnls" 0xc900000 + 0x200 * apid: +0x00 CMD, +0x08 STATUS, +0x10 WDATA0,
 * +0x100 ACC_ENABLE, +0x104 IRQ_STATUS, +0x108 IRQ_CLEAR (:1594-1625, 1694-1767); the owner's accumulated status words at
 * bus 0's "intr" 0xc8c0000 + 0x1000 * ee + 4 * word (v7 form, :1662-1665, ver_ops :1898-1914); in the peripheral 0x10
 * RT_STS, 0x11 SET_TYPE, 0x12 POLARITY_HIGH, 0x13 POLARITY_LOW, 0x14 LATCHED_CLR, 0x15 EN_SET, 0x16 EN_CLR (:656-663).
 * qcom-pdc.c: version at 0x1000; IRQ_i_CFG 0x110 + 4 * pin, type [2:0] (level high 4), v3.2+ enable bit 3, older the
 * enable bank at 0x10 (:36-47, 146-178, 359, 683-699). Unlike sheng, whose buttons are interrupt driven all the time, our
 * buttons are polled (hakios_iceland_buttons.c, PON interrupts read 0 0 0 0 at our boots: w2-login-2 15 Nov), so the
 * power key's interrupt is armed for the sleep only -- in prepare(), with the PON bits, the arbiter's enable and the PDC
 * pin saved first -- and put back exactly in restore(). These PMIC writes (5 interrupt registers of PON, nothing else)
 * are made only while the system sleeps with platform-sleep=1; platform-sleep-key=0 leaves them out (timer only).
 *
 * INTR_CFG, sheng's way (ShengSleep.cpp:72-86, 100-107; ShengSleep.h:37-51): every usable TLMM pin's INTR_CFG is saved,
 * the enable is turned off on every pin whose interrupt goes to the application processor, and all are written back at
 * the wake; latched statuses stay for their drivers. Our values (linux a2e1ea44d3c3): TLMM 0x0f100000, 218 pins, stride
 * 0x1000, INTR_CFG +0x8, enable bit 0, target bits 10:8 with 3 = the application processor (pinctrl-kaanapali.c:12-54,
 * 1762 -- NOT sheng's SM8550 bits 7:5); gpio-reserved-ranges <36 8>, <74 1>, <119 2>, <144 4> never touched
 * (kaanapali-oneplus-iceland.dts:2268). We keep no pin enabled (no lid). platform-sleep-tlmm=0 leaves the pass out.
 *
 * The watchdog: every 10 s while asleep, as sheng's tick (ShengSleep.cpp:109-115), the Gunyah watchdog ping (w0 icewdt=1,
 * osfmk/arm64/psci_halt.c icewdt_sleep_tick). The backlight (sheng AppleARMBacklight.cpp:72-80, 243-301, LidClamshell.h:38-55):
 * dark from the will-sleep notification; after the wake it comes back after two new frames shown (native_legacy_swapstat
 * copies + flips + latches), at most 1500 ms, or 600 ms when the display has shown nothing (no count), checked every 20 ms
 * (bsd/dev/hakios_iceland_backlight.c hakios_iceland_backlight_sleep). A power-key wake is claimed and asks for user
 * activity (a full wake, not a dark one), and the press that woke the system is not reported (ShengSleep.h:71-78,
 * hakios_iceland_buttons.c).
 *
 * On QEMU's virt (the PSCI conduit is hvc) nothing of the Pad's hardware is mapped: the timer, the tick and the
 * notifications only. Lines "icesleep: ...".
 *
 * kit2 g-hw (D6): two more wake sources, through the IPCC (linux a2e1ea44d3c3 kaanapali.dtsi:1838-1847 mailbox@1106000,
 * GIC SPI 246 level high = INTID 278; drivers/mailbox/qcom-ipcc.c:18-30 RECV_ID 0x10 (client << 16 | signal, ~0 = none),
 * RECV_SIGNAL_ENABLE 0x14, _DISABLE 0x18, _CLEAR 0x1c; dt-bindings qcom-ipcc.h / kaanapali-ipcc.h: LPASS 3, SOCCP 13,
 * signals GLINK_QMP 0, SMP2P 2). Facts from Reixo0/nx809j-mainline c590d1da 0321/0322 (GPL, written fresh); sheng has no
 * ADSP or SoCCP wake (its sources: the lid pin and the power key), so no sheng reference.
 *   the ADSP  (platform-sleep-dsp=0 leaves it out) the sleep-state handshake: bit 0 of our SMP2P "sleepstate" entry cleared
 *             at will-sleep and set at has-powered-on (bsd/dev/hakios_iceland_adsp.c), and the ADSP's SMP2P signal a wake
 *             when its "sleepstate_see" entry changed (the owner's DTS: both edges); the system then stays up 200 ms (a
 *             CPU assertion) for what the DSP held back.
 *   the SoCCP (platform-sleep-soccp=0 leaves it out) its GLINK signal wakes the system (0322: "wakeup-source" on its GLINK
 *             edge: a charger plugged in is seen at once), also with the 200 ms hold.
 * Both signals are enabled at the IPCC only while asleep (cleared first; disabled and cleared at the wake): nothing in
 * this kernel takes the IPCC's interrupt otherwise. Not on QEMU (no IPCC).
 *
 * Test words, from w6-sleep (GenericARMPE.cpp sleepTestThread, 19c1eec6 / 1376c6e5 / acd7f21a), off by default:
 * sleep-test-after=<s> asks the root domain for sleep <s> s after the board starts (every 15 s, 8 tries);
 * sleep-test-direct=1 calls IOCPUSleepKernel() itself (the CPU path only, without the power manager: QEMU).
 */
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOMessage.h>
#include <IOKit/pwr_mgt/RootDomain.h>
#include <kern/clock.h>
#include <mach/mach_time.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>

extern "C" {
void IcelandSleepStart(void);
int hakios_iceland_sleep_swallow(int pressed);
int platform_sleep_register(const struct platform_sleep_board *board);
uint32_t platform_sleep_wake_after(void);
int icewdt_sleep_tick(void);                    /* osfmk/arm64/psci_halt.c */
int psci_halt_conduit(void);                    /* (1 hvc, 0 smc, -1 none) */
int hakios_iceland_backlight_sleep(int dark);   /* bsd/dev/hakios_iceland_backlight.c */
void redwood_spmi_lock(void);                   /* bsd/dev/redwood_buttons.c (a spin lock) */
void redwood_spmi_unlock(void);
vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
int hakios_iceland_adsp_sleepstate(int awake);  /* bsd/dev/hakios_iceland_adsp.c (kit2 g-hw D6) */
uint32_t hakios_iceland_adsp_see(void);
extern unsigned int processor_avail_count;      /* osfmk/kern/processor.c */
extern volatile uint32_t native_legacy_swapstat[16];  /* NativeLegacyDisplay.cpp: [0] swaps, [7] copies, [9] flips, [10] latches */
}
void IOCPUSleepKernel(void);                    /* iokit/Kernel/IOCPU.cpp (C++ linkage) */

/* osfmk/arm64/platform_sleep.h's layout, declared here (the board does not build against osfmk's private headers; sheng's
 * ShengSleep.cpp:27-44 does the same against ArmCpuSleep.h) */
struct platform_sleep_board {
	void (*prepare)(void);
	int (*should_wake)(uint32_t intid);
	void (*restore)(void);
	const uint32_t *wake_spis;
	uint32_t wake_spi_count;
	void (*tick)(void);
	uint32_t tick_s;
};
struct platform_sleep_stats {
	uint32_t phase, entries, spurious, last_intid, last_reason, cpu_off_failures;
	uint64_t asleep_ticks;
	uint32_t masked, ticks, unarmed;
};
static_assert(sizeof(platform_sleep_board) == 56, "platform_sleep_board differs from platform_sleep.h");
static_assert(sizeof(platform_sleep_stats) == 48, "platform_sleep_stats differs from platform_sleep.h");
extern "C" volatile struct platform_sleep_stats platform_sleep_stats;

namespace {
/* TLMM (pinctrl-kaanapali.c, kaanapali-oneplus-iceland.dts) */
constexpr uint64_t kTlmm = 0x0f100000;
constexpr uint32_t kPins = 218, kStride = 0x1000, kIntrCfg = 0x8, kIntrEnable = 1u, kTargetShift = 8, kTargetAp = 3;
constexpr uint32_t kReserved[][2] = {{36, 8}, {74, 1}, {119, 2}, {144, 4}};
/* the PMIC arbiter v8 and bus 0 (kaanapali.dtsi:5226-5255) */
constexpr uint64_t kArbCore = 0x0c400000, kArbChnls = 0x0c900000, kArbObs = 0x0c4c0000, kArbMap = 0x0c403000;
constexpr uint64_t kBus0Intr = 0x0c8c0000, kBus0Owner = 0x0c42a000;
constexpr uint32_t kEe = 0, kMaxApids = 8192;
constexpr uint32_t kAccEnable = 0x100, kIrqStatus = 0x104, kIrqClear = 0x108;
constexpr uint8_t kRtSts = 0x10, kSetType = 0x11, kPolHigh = 0x12, kPolLow = 0x13, kLatchedClr = 0x14, kEnSet = 0x15, kEnClr = 0x16;
constexpr uint16_t kPonPpid = 0x013;
constexpr uint8_t kPowerBit = 0x80;
/* the PDC (qcom-pdc.c; kaanapali.dtsi:5088-5100) */
constexpr uint64_t kPdc = 0x0b220000;
constexpr uint32_t kPdcPin = 1, kPdcVersion = 0x1000, kPdcCfg = 0x110, kPdcBank = 0x10, kPdcLevelHigh = 4, kPdcEnable32 = 1u << 3;
constexpr uint32_t kPowerIntid = 32 + 745 + kPdcPin;    /* INTID 778 */
/* kit2 g-hw (D6): the IPCC (kaanapali.dtsi:1838-1847, qcom-ipcc.c:18-30) */
constexpr uint64_t kIpcc = 0x01106000;
constexpr uint32_t kIpccIntid = 32 + 246, kRecvId = 0x10, kRecvEnable = 0x14, kRecvDisable = 0x18, kRecvClear = 0x1c;
constexpr uint32_t kDspSignal = 3u << 16 | 2u, kSoccpSignal = 13u << 16 | 0u;  /* LPASS SMP2P, SOCCP GLINK_QMP */

enum {WakeNone, WakePower, WakeDsp, WakeSoccp};

vm_offset_t gTlmm, gArbChnls, gArbObs, gBus0Intr, gPdc, gIpcc;
uint32_t gBus0Apids, gPonApid, gPdcVer, gSee;
bool gKey, gTlmmPass, gDsp, gSoccp;
uint32_t *gSaved, *gAsleep;     /* kPins each, from the heap (not __DATA) */
struct {uint8_t type, high, low, en; uint32_t acc, pdcCfg, pdcBank; bool armed;} gKeySaved;
volatile int gSource, gSwallow, gCpusCompleted;
uint32_t gWakeFrames;
uint64_t gWakeAt;
thread_call_t gBacklightCall, gHoldCall;
IOPMDriverAssertionID gHold;
const uint32_t kWakeSpis[] = {kPowerIntid, kIpccIntid};

inline uint32_t rd(vm_offset_t a) {uint32_t v; __asm__ volatile("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory"); return v;}
inline void wr(vm_offset_t a, uint32_t v) {__asm__ volatile("str %w0, [%1]" : : "r"(v), "r"(a) : "memory");}
inline void barrier() {__asm__ volatile("dsb sy" ::: "memory");}

bool pinUsable(uint32_t pin) {
	if (pin >= kPins) return false;
	for (const auto &r : kReserved) if (pin >= r[0] && pin < r[0] + r[1]) return false;
	return true;
}

/* one SPMI command, polled for at most 1 ms (PMIC_ARB_TIMEOUT_US): 1 done, else the status */
uint32_t arbWait(vm_offset_t status) {
	uint64_t limit, start = mach_absolute_time();
	uint32_t s;
	nanoseconds_to_absolutetime(1000 * NSEC_PER_USEC, &limit);
	do {s = rd(status);} while (!(s & 1) && mach_absolute_time() - start < limit);
	return s;
}
/* PON registers: read through ee 0's observer channel, written through its write channel (hakios_iceland_buttons.c's and
 * hakios_iceland_camera.c's forms); the buttons' lock, which no processor can hold here while the system sleeps */
bool ponRead(uint8_t reg, uint8_t *v) {
	const vm_offset_t ch = gArbObs + 0x20u * gPonApid;
	redwood_spmi_lock();
	wr(ch + 0x00, (1u << 27) | (uint32_t)reg << 4);
	const uint32_t s = arbWait(ch + 0x08);
	const uint32_t d = rd(ch + 0x18);
	redwood_spmi_unlock();
	*v = (uint8_t)d;
	return s == 1;
}
bool ponWrite(uint8_t reg, uint8_t v) {
	const vm_offset_t ch = gArbChnls + 0x200u * gPonApid;
	redwood_spmi_lock();
	wr(ch + 0x10, v);
	wr(ch + 0x00, (uint32_t)reg << 4);     /* EXT_WRITEL, one byte */
	const uint32_t s = arbWait(ch + 0x08);
	redwood_spmi_unlock();
	return s == 1;
}
vm_offset_t apidReg(uint32_t apid, uint32_t off) {return gArbChnls + 0x200u * apid + off;}

/* ---- the board (on the boot processor, interrupts masked, the others off) ----------------------------------------- */

/* kit2 g-hw (D6): the two IPCC signals on while asleep (old ones cleared first), off and cleared at the wake */
void ipccArm(bool on) {
	const uint32_t sig[2] = {gDsp ? kDspSignal : 0, gSoccp ? kSoccpSignal : 0};
	for (uint32_t s : sig) {
		if (!s) continue;
		if (on) {wr(gIpcc + kRecvClear, s); wr(gIpcc + kRecvEnable, s);}
		else {wr(gIpcc + kRecvDisable, s); wr(gIpcc + kRecvClear, s);}
	}
	barrier();
}

/* every pending signal read and cleared; a wake: the SoCCP's GLINK, or the ADSP's SMP2P with "sleepstate_see" changed */
int ipccWake() {
	int wake = 0;
	for (unsigned n = 0; n < 32; n++) {
		const uint32_t id = rd(gIpcc + kRecvId);
		if (id == ~0u) break;
		wr(gIpcc + kRecvClear, id);
		if (id == kDspSignal && gDsp) {
			const uint32_t see = hakios_iceland_adsp_see();
			if (see != ~0u && ((see ^ gSee) & 1)) {wake = 1; gSource = WakeDsp;}
			gSee = see;
		} else if (id == kSoccpSignal && gSoccp) {
			wake = 1;
			if (gSource != WakeDsp) gSource = WakeSoccp;
		}
	}
	barrier();
	return wake;
}

void prepare() {
	gSource = WakeNone;
	if (gIpcc) {
		gSee = hakios_iceland_adsp_see();
		ipccArm(true);
	}
	if (gTlmmPass) {
		for (uint32_t i = 0; i < kPins; i++) {
			if (!pinUsable(i)) continue;
			gSaved[i] = rd(gTlmm + i * kStride + kIntrCfg);
			gAsleep[i] = ((gSaved[i] >> kTargetShift) & 7u) == kTargetAp ? gSaved[i] & ~kIntrEnable : gSaved[i];
			if (gAsleep[i] != gSaved[i]) wr(gTlmm + i * kStride + kIntrCfg, gAsleep[i]);
		}
		barrier();
	}
	gKeySaved.armed = false;
	if (!gKey) return;
	/* the PON bits as found (our boots: 0 0 0 0), then both edges of KPDPWR_N, latched state cleared, enabled
	 * (sheng ButtonProbe.cpp:74-90), the arbiter's accumulator for its APID, and PDC pin 1 level high, enabled */
	if (!ponRead(kSetType, &gKeySaved.type) || !ponRead(kPolHigh, &gKeySaved.high) || !ponRead(kPolLow, &gKeySaved.low) ||
	    !ponRead(kEnSet, &gKeySaved.en)) {
		return;
	}
	gKeySaved.armed = true;
	gKeySaved.acc = rd(apidReg(gPonApid, kAccEnable));
	gKeySaved.pdcCfg = rd(gPdc + kPdcCfg + 4 * kPdcPin);
	gKeySaved.pdcBank = gPdcVer < 0x30200 ? rd(gPdc + kPdcBank + 4 * (kPdcPin / 32)) : 0;
	(void)ponWrite(kSetType, gKeySaved.type | kPowerBit);
	(void)ponWrite(kPolHigh, gKeySaved.high | kPowerBit);
	(void)ponWrite(kPolLow, gKeySaved.low | kPowerBit);
	(void)ponWrite(kLatchedClr, kPowerBit);
	(void)ponWrite(kEnSet, kPowerBit);
	wr(apidReg(gPonApid, kIrqClear), 0xff);
	wr(apidReg(gPonApid, kAccEnable), 1);
	if (gPdcVer >= 0x30200) {
		wr(gPdc + kPdcCfg + 4 * kPdcPin, kPdcEnable32 | kPdcLevelHigh);
	} else {
		wr(gPdc + kPdcCfg + 4 * kPdcPin, kPdcLevelHigh);
		wr(gPdc + kPdcBank + 4 * (kPdcPin / 32), gKeySaved.pdcBank | 1u << (kPdcPin % 32));
	}
	barrier();
}

/* sheng_buttons_sleep_check (ButtonProbe.cpp:217-240): the power key's latched arbiter status or its real-time status;
 * every other APID that raised the line has its arbiter status cleared, ours that is not the press too */
int shouldWake(uint32_t intid) {
	int wake = 0;
	if (intid == kIpccIntid && gIpcc) return ipccWake();
	if (intid != kPowerIntid || !gKeySaved.armed) return 0;
	for (uint32_t word = 0; word * 32 < gBus0Apids; word++) {
		uint32_t pending = rd(gBus0Intr + 0x1000u * kEe + 4 * word);
		while (pending) {
			const uint32_t apid = word * 32 + (uint32_t)__builtin_ctz(pending);
			pending &= pending - 1;
			if (apid != gPonApid) {
				wr(apidReg(apid, kIrqClear), 0xff);     /* not ours: the arbiter's status only (ButtonProbe.cpp:95-107) */
				continue;
			}
			const uint32_t status = rd(apidReg(apid, kIrqStatus));
			uint8_t rt = 0;
			(void)ponRead(kRtSts, &rt);
			if (((status | rt) & kPowerBit) != 0) {
				wake = 1;
				continue;
			}
			wr(apidReg(apid, kIrqClear), status);
			if (status) (void)ponWrite(kLatchedClr, (uint8_t)status);
		}
	}
	barrier();
	if (wake) gSource = WakePower;
	return wake;
}

void restore() {
	if (gIpcc) ipccArm(false);
	if (gKeySaved.armed) {
		if (gPdcVer >= 0x30200) {
			wr(gPdc + kPdcCfg + 4 * kPdcPin, gKeySaved.pdcCfg);
		} else {
			wr(gPdc + kPdcBank + 4 * (kPdcPin / 32), gKeySaved.pdcBank);
			wr(gPdc + kPdcCfg + 4 * kPdcPin, gKeySaved.pdcCfg);
		}
		wr(apidReg(gPonApid, kAccEnable), gKeySaved.acc);
		if (!(gKeySaved.en & kPowerBit)) (void)ponWrite(kEnClr, kPowerBit);
		(void)ponWrite(kSetType, gKeySaved.type);
		(void)ponWrite(kPolHigh, gKeySaved.high);
		(void)ponWrite(kPolLow, gKeySaved.low);
		(void)ponWrite(kLatchedClr, kPowerBit);
		wr(apidReg(gPonApid, kIrqClear), 0xff);
		gKeySaved.armed = false;
	}
	if (gTlmmPass) {
		for (uint32_t i = 0; i < kPins; i++) {
			if (pinUsable(i) && gAsleep[i] != gSaved[i]) wr(gTlmm + i * kStride + kIntrCfg, gSaved[i]);
		}
	}
	barrier();
}

void tick() {(void)icewdt_sleep_tick();}

platform_sleep_board gBoard = {prepare, shouldWake, restore, kWakeSpis, 1, tick, 10};

/* ---- after the wake: the backlight (sheng AppleARMBacklight.cpp wakeFired, LidClamshell.h lid_backlight_wake_ready) - */

uint32_t shownFrames() {return native_legacy_swapstat[7] + native_legacy_swapstat[9] + native_legacy_swapstat[10];}

void backlightCheck(thread_call_param_t, thread_call_param_t) {
	const bool counted = native_legacy_swapstat[0] != 0;   /* the display has shown frames at all */
	const uint32_t frames = shownFrames() - gWakeFrames;
	uint64_t ns = 0;
	absolutetime_to_nanoseconds(mach_absolute_time() - gWakeAt, &ns);
	const uint64_t ms = ns / NSEC_PER_MSEC;
	const bool ready = counted ? (frames >= 2 || ms >= 1500) : ms >= 600;
	if (!ready) {
		uint64_t deadline;
		clock_interval_to_deadline(20, NSEC_PER_MSEC, &deadline);
		thread_call_enter_delayed(gBacklightCall, deadline);
		return;
	}
	const int error = hakios_iceland_backlight_sleep(0);
	IOLog("icesleep: backlight back %llu ms after the wake, %u new frames%s (%d)\n", ms, frames,
	    counted ? "" : " (the display has shown nothing: 600 ms)", error);
}

const char *reasonName(uint32_t r) {
	return r == 1 ? "a wake source" : r == 2 ? "the timer" : r == 3 ? "a storm" : "nothing";
}

/* kit2 g-hw (D6): the 200 ms the system stays up after an ADSP / SoCCP wake (nx809j 0321 SLEEPSTATE_WAKE_MS) */
void holdEnd(thread_call_param_t, thread_call_param_t) {
	IOPMrootDomain *root = IOService::getPMRootDomain();
	if (root && gHold) root->releasePMAssertion(gHold);
	gHold = 0;
}

IOReturn sleepWake(void *, void *, natural_t message, IOService *, void *, vm_size_t) {
	IOPMrootDomain *root = IOService::getPMRootDomain();
	switch (message) {
	case kIOMessageSystemWillSleep:
		IOLog("icesleep: sleeping; wakes by the power key %s, the timer %s (%u s), adsp %s, soccp %s; sleepstate 0 (%d)\n",
		    gKey ? "yes" : "NO", platform_sleep_wake_after() ? "yes" : "no", platform_sleep_wake_after(),
		    gDsp ? "yes" : "no", gSoccp ? "yes" : "no", gDsp ? hakios_iceland_adsp_sleepstate(0) : -1);
		(void)hakios_iceland_backlight_sleep(1);
		break;
	case kIOMessageSystemWillPowerOn:
		if (root && gSource == WakePower) root->claimSystemWakeEvent(root, 0x1 /* kIOPMWakeEventSource */, "iceland power key");
		if (root && gSource == WakeDsp) root->claimSystemWakeEvent(root, 0x1, "iceland adsp sleepstate_see");
		if (root && gSource == WakeSoccp) root->claimSystemWakeEvent(root, 0x1, "iceland soccp glink");
		break;
	case kIOMessageSystemHasPoweredOn: {
		const volatile struct platform_sleep_stats &st = platform_sleep_stats;
		uint64_t hz;
		__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
		IOLog("icesleep: woke by %s (%s, intid %u) after %llu ms; sleeps %u, spurious %u, masked %u, ticks %u, unarmed %u, "
		    "cpu_off failures %u, phase %u\n", gSource == WakePower ? "the power key" : gSource == WakeDsp ? "the ADSP" :
		    gSource == WakeSoccp ? "the SoCCP" : reasonName(st.last_reason),
		    reasonName(st.last_reason), st.last_intid, hz ? st.asleep_ticks / (hz / 1000) : 0, st.entries, st.spurious,
		    st.masked, st.ticks, st.unarmed, st.cpu_off_failures, st.phase);
		if (gDsp) (void)hakios_iceland_adsp_sleepstate(1);
		if (gSource == WakePower) {
			gSwallow = 1;
			if (root) root->requestUserActive(root, "iceland power key");
		}
		if ((gSource == WakeDsp || gSource == WakeSoccp) && root && gHoldCall && !gHold) {
			gHold = root->createPMAssertion(kIOPMDriverAssertionCPUBit, kIOPMDriverAssertionLevelOn, root,
			    "icesleep: 200 ms for the DSP / SoCCP");
			uint64_t deadline;
			clock_interval_to_deadline(200, NSEC_PER_MSEC, &deadline);
			thread_call_enter_delayed(gHoldCall, deadline);
		}
		gWakeFrames = shownFrames();
		gWakeAt = mach_absolute_time();
		if (gBacklightCall) thread_call_enter(gBacklightCall);
		else (void)hakios_iceland_backlight_sleep(0);
		break;
	}
	default:
		break;
	}
	return kIOReturnSuccess;
}

/* boot-arg sleep-test-after=<s> (w6-sleep's sleepTestThread, test only) */
void sleepTest(uint32_t seconds) {
	uint32_t direct = 0;
	IOSleep(seconds * 1000);
	if (PE_parse_boot_argn("sleep-test-direct", &direct, sizeof(direct)) && direct == 1) {
		if (!gCpusCompleted) {IOLog("icesleep: test: the scheduler was not told that every core runs: no direct quiesce\n"); return;}
		IOLog("icesleep: test: quiescing the CPUs directly (no power manager)\n");
		IOCPUSleepKernel();
		const volatile struct platform_sleep_stats &st = platform_sleep_stats;
		IOLog("icesleep: test: back from the direct quiesce: %s (intid %u), sleeps %u, ticks %u, unarmed %u, cpu_off "
		    "failures %u, phase %u\n", reasonName(st.last_reason), st.last_intid, st.entries, st.ticks, st.unarmed,
		    st.cpu_off_failures, st.phase);
		return;
	}
	for (unsigned tries = 1; tries <= 8; tries++) {
		IOPMrootDomain *root = IOService::getPMRootDomain();
		if (!root) {IOLog("icesleep: test: no root domain\n"); return;}
		IOLog("icesleep: test: asking the root domain to sleep (try %u)\n", tries);
		(void)root->sleepSystem();
		if (platform_sleep_stats.entries != 0) {
			IOLog("icesleep: test: slept and woke (%u sleeps)\n", platform_sleep_stats.entries);
			return;
		}
		IOSleep(15000);
	}
	IOLog("icesleep: test: never slept (the power manager kept refusing)\n");
}

/* the Pad's hardware, mapped and checked once (only reads): 0 when the power key can wake the system */
const char *mapKey() {
	const vm_offset_t core = ml_io_map(kArbCore, 0x3000);
	if (!core) return "no arbiter core mapping";
	const uint32_t version = rd(core + 0x000);
	gBus0Apids = rd(core + 0x004) & 0x1fff;
	if (version < 0x80000000u || version >= 0x90000000u) return "not a version 8 arbiter";
	if (gBus0Apids == 0 || gBus0Apids > kMaxApids || gBus0Apids * 4 > 0x8000) return "bus 0's APID count out of range";
	const vm_offset_t map = ml_io_map(kArbMap, 0x8000), owner = ml_io_map(kBus0Owner, 0x8000);
	gArbObs = ml_io_map(kArbObs + 0x40000ull * kEe, 0x40000);
	gArbChnls = ml_io_map(kArbChnls, (vm_size_t)gBus0Apids * 0x200);
	gBus0Intr = ml_io_map(kBus0Intr, 0x10000);
	gPdc = ml_io_map(kPdc, 0x2000);
	if (!map || !owner || !gArbObs || !gArbChnls || !gBus0Intr || !gPdc) return "no mapping for the arbiter or the PDC";
	bool found = false;
	for (uint32_t apid = 0; apid < gBus0Apids; apid++) {
		const uint32_t m = rd(map + 4 * apid);
		/* the PON's APID whose interrupts this EE owns and writes (mainline's choice, sheng ButtonProbe.cpp:63-72) */
		if ((m & 0x1fff) == kPonPpid && (m & 0x80000000u) && (rd(owner + 4 * apid) & 7u) == kEe) {
			gPonApid = apid;
			found = true;
		}
	}
	if (!found) return "no PON APID owned by ee 0";
	uint8_t type = 0, sub = 0;
	if (!ponRead(0x04, &type) || !ponRead(0x05, &sub) || type != 0x01 || sub != 0x09) return "the PON did not answer as PON";
	gPdcVer = rd(gPdc + kPdcVersion);
	return nullptr;
}

/*
 * Sheng's ArmCpu tells the scheduler once every core is running (ArmCpu.cpp:52-54, 721-729: ml_cpu_init_completed, with
 * armcpu-edge=1, which sheng's macOS builds in: BootWatchdogPolicy.c). GenericARMPE never did, and without it
 * IOCPUSleepKernel's first step panics: "Attempting to sleep before all CPUS are registered" (sched_prim.c:8188,
 * sched_override_available_cores_for_sleep; QEMU smoke3, 25 Nov). Here only with platform-sleep=1, from this thread, once
 * every core the kernel knows is running (the slower ones start 28 s in): up to 5 min. gCpusCompleted 1: told.
 */
void cpusCompleted() {
	for (unsigned tries = 0; tries < 600; tries++) {
		if (processor_avail_count == ml_get_cpu_count()) {
			ml_cpu_init_completed();
			gCpusCompleted = 1;
			IOLog("icesleep: %u of %u cores running: the scheduler told (ml_cpu_init_completed, as ArmCpu)\n",
			    processor_avail_count, ml_get_cpu_count());
			return;
		}
		IOSleep(500);
	}
	IOLog("icesleep: only %u of %u cores running after 5 min: the scheduler NOT told; a system sleep would panic in "
	    "IOCPUSleepKernel\n", processor_avail_count, ml_get_cpu_count());
}

void startThread(void *, wait_result_t) {
	uint32_t key = 1, tlmm = 1, test = 0;
	const char *keyProblem = nullptr;
	const int conduit = psci_halt_conduit();
	thread_set_thread_name(current_thread(), "icesleep");
	cpusCompleted();
	PE_parse_boot_argn("platform-sleep-key", &key, sizeof(key));
	PE_parse_boot_argn("platform-sleep-tlmm", &tlmm, sizeof(tlmm));
	if (conduit != 0) {
		keyProblem = conduit > 0 ? "QEMU (hvc): no Pad hardware" : "no PSCI conduit";
		key = tlmm = 0;
	}
	if (key) {
		keyProblem = mapKey();
		gKey = keyProblem == nullptr;
	} else if (!keyProblem) {
		keyProblem = "platform-sleep-key=0";
	}
	if (tlmm) {
		uint32_t ap = 0, apOn = 0;
		gTlmm = ml_io_map(kTlmm, (vm_size_t)kPins * kStride);
		gSaved = static_cast<uint32_t *>(IOMallocZeroData(kPins * sizeof(uint32_t)));
		gAsleep = static_cast<uint32_t *>(IOMallocZeroData(kPins * sizeof(uint32_t)));
		if (gTlmm && gSaved && gAsleep) {
			/* one read pass now, with the system running, so that an unreadable pin shows here and not inside a sleep */
			for (uint32_t i = 0; i < kPins; i++) {
				if (!pinUsable(i)) continue;
				const uint32_t cfg = rd(gTlmm + i * kStride + kIntrCfg);
				gSaved[i] = gAsleep[i] = cfg;
				if (((cfg >> kTargetShift) & 7u) == kTargetAp) {ap++; if (cfg & kIntrEnable) apOn++;}
			}
			gTlmmPass = true;
			IOLog("icesleep: TLMM: %u pins (reserved 36-43, 74, 119-120, 144-147 left out), %u route to the AP, %u of them "
			    "enabled now: their enables off while asleep\n", kPins, ap, apOn);
		}
	}
	{
		/* kit2 g-hw (D6): the ADSP and SoCCP wake sources on the Pad, unless platform-sleep-dsp=0 / platform-sleep-soccp=0 */
		uint32_t dsp = 1, soccp = 1;
		PE_parse_boot_argn("platform-sleep-dsp", &dsp, sizeof(dsp));
		PE_parse_boot_argn("platform-sleep-soccp", &soccp, sizeof(soccp));
		if (conduit == 0 && (dsp || soccp)) gIpcc = ml_io_map(kIpcc, 0x1000);
		gDsp = gIpcc && dsp;
		gSoccp = gIpcc && soccp;
		gBoard.wake_spi_count = gIpcc ? 2 : 1;
		gHoldCall = thread_call_allocate(holdEnd, nullptr);
	}
	const int rc = platform_sleep_register(&gBoard);
	if (rc != 0) {IOLog("icesleep: platform sleep refused the board (%d)\n", rc); return;}
	IONotifier *notifier = nullptr;
	for (unsigned tries = 0; tries <= 240 && !notifier; tries++) {
		if (IOService::getPMRootDomain()) notifier = registerSleepWakeInterest(sleepWake, nullptr, nullptr);
		if (!notifier) IOSleep(250);
	}
	IOLog("icesleep: board: power key %s (SPI %u, intid %u; PON APID %u, PDC %#x)%s%s; timer %u s; TLMM pass %s; watchdog tick "
	    "10 s; adsp %s, soccp %s (IPCC intid %u); %s\n", gKey ? "armed at sleep" : "NO", kPowerIntid - 32, kPowerIntid, gPonApid,
	    gPdcVer, gKey ? "" : ": ", gKey ? "" : keyProblem, platform_sleep_wake_after(), gTlmmPass ? "on" : "off",
	    gDsp ? "yes" : "no", gSoccp ? "yes" : "no", kIpccIntid, notifier ? "sleep/wake interest registered" : "NO sleep/wake interest");
	if (PE_parse_boot_argn("sleep-test-after", &test, sizeof(test)) && test != 0) sleepTest(test);
}
}  // namespace

/* From GenericARMCPUsRegistered once platform sleep is installed (platform-sleep=1). */
extern "C" void
IcelandSleepStart(void)
{
	thread_t thread = THREAD_NULL;
	gBacklightCall = thread_call_allocate(backlightCheck, nullptr);
	if (kernel_thread_start(startThread, nullptr, &thread) == KERN_SUCCESS) thread_deallocate(thread);
}

/* hakios_iceland_buttons.c, for each settled look at the power key: 1 = drop it. After a power-key wake the press that woke
 * the system and its release are not reported; the first look at a released key ends that (ShengSleep.h:71-78). */
extern "C" int
hakios_iceland_sleep_swallow(int pressed)
{
	if (!gSwallow) return 0;
	if (!pressed) gSwallow = 0;
	return 1;
}
