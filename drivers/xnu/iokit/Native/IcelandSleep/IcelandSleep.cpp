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
 * KERN-P2 item 6 (10 Dec): UFS sleep clock gating (platform-sleep-gate=1, default off, inside platform-sleep=1
 * only): in prepare(), with the link in auto-Hibern8, the 9 GCC UFS branch clocks, gcc_ufs_mem_phy_gdsc +
 * gcc_ufs_phy_gdsc and tcsr_ufs_clkref_en are saved, gated and collapsed; restore() powers the GDSCs back up and
 * writes every saved word. Kaanapali offsets from gcc-kaanapali.c / tcsrcc-kaanapali.c (owner's Linux tree);
 * method yzddmr6 bcd8c38 (BSD; SM8750 numbers not taken). USB30/PCIe0/GPU/display clocks are not gated here:
 * see the gateUfs comment and STATUS (no gadget/ath12k/DCVS sleep coordination in our stack to gate behind).
 *
 * S18 deeper sleep (boot-arg icesleep_deep, code default 1 since INST17R5B, =0 off; inside platform-sleep=1 only; one
 * master word -- the sub-words below only matter with it). What it adds to the s2idle above:
 *   the wait   osfmk/arm64/platform_sleep.c: the boot processor waits in PSCI CPU_SUSPEND at the SoC's system idle state
 *              0x0200c354 (cluster 0x01000054, core retention 0x4 as the fallbacks; kaanapali.dtsi domain-idle-states,
 *              owner's Linux a2e1ea44d3c3) in OS-initiated mode (icesleep_deep_osi=0: platform-coordinated), instead of a WFI
 *              that Gunyah only clock-gates; everything else (the others CPU_OFF, the GIC lines) is as before.
 *   the RTC    wake-after=<s> becomes a PMK8850 RTC alarm (raw counter + s) through the arbiter and PDC pin 1 -- the same
 *              line as the power key -- so the EL1 timer stays only as a backstop (icesleep_deep_backstop, 8 s): sheng has
 *              no RTC wake; the register forms are the owner's mainline Linux a2e1ea44d3c3 rtc-pm8xxx.c pmk8350_regs (RTC
 *              0x6100: counter read 0x48-0x4b; alarm 0x6200: data 0x40-0x43, control 0x46 bit 7, status clear 0x48 bit 0; its
 *              interrupt <SID 0, PPID 0x62, bit 1> rising edge, pmk8850.dtsi:83-90; facts only, GPL code not copied).
 *              Only the alarm peripheral and its interrupt registers are written; the RTC time and the offset (SDAM) never.
 *              icesleep_deep_rtc=0 leaves it out.
 *   the gates  with icesleep_deep=1 the defaults of platform-sleep-gate (UFS clocks and GDSCs) and icesleep_cx (BCM votes
 *              withdrawn across the sleep) are 1; both can still be set to 0 on the line.
 *   the log    "icesleep: deep: ..." lines: the depth the firmware accepted, the RPMh sleep counters (aosd / cxsd / ddr, the
 *              SRAM at 0x0c3f0000 + 0x48, read only; the proof that CX and DDR went down) before and after, and the wake.
 * Wake sources are the board's as above plus the RTC; USB plug is the SoCCP signal (charger) and the cover is the ADSP's hall.
 *
 * Test words, from w6-sleep (GenericARMPE.cpp sleepTestThread, 19c1eec6 / 1376c6e5 / acd7f21a), off by default:
 * sleep-test-after=<s> asks the root domain for sleep <s> s after the board starts (every 15 s, 8 tries);
 * sleep-test-direct=1 calls IOCPUSleepKernel() itself (the CPU path only, without the power manager: QEMU).
 * icesleep_deep_depth=<1..3> (default 3, the deepest state tried: 1 core retention, 2 cluster, 3 system: for a staged test).
 * icesleep_deep_cycles=<n> (with icesleep_deep=1 and sleep-test-after) repeats the sleep n times, 30 s awake between.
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
void hakios_iceland_slp0_system_wake(uint64_t asleep_ms);  /* bsd/dev/hakios_iceland_dpu.c (SLP0 #9 log-only diff) */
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
/* S18: platform_sleep.h's deeper-sleep block (same layout, same reason) */
struct platform_sleep_deep_stats {
	int32_t osi_set, osi_back;
	uint32_t calls, ok, denied, invalid, other, immediate;
	int32_t last_ret;
	uint32_t depth, sleeps;
	uint64_t suspend_ticks, wake_at_ticks;
};
static_assert(sizeof(platform_sleep_deep_stats) == 64, "platform_sleep_deep_stats differs from platform_sleep.h");
extern "C" volatile struct platform_sleep_deep_stats platform_sleep_deep_stats;
extern "C" void platform_sleep_deep_config(uint32_t on, uint32_t osi, uint32_t backstop_s, uint32_t max_depth);
extern "C" void platform_sleep_deep_timed_wake(uint32_t armed);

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
/* KERN-P2 item 6 (PERF rank 15 / SURV9#21): UFS sleep clock gating (platform-sleep-gate=1, default off; only ever
 * inside platform-sleep=1). Our UFS driver (bsd/dev/hakios_iceland_ufs.c) auto-hibernates the link after 10 ms
 * idle (AHIT, iceufs_ah8 built in) and wakes it on the next command (wake_if_asleep), so in s2idle the link is in
 * Hibern8 -- the state yzddmr6's NativeUfs gates in after its own Hibern8 (bcd8c38, BSD; offsets NOT theirs:
 * SM8750's; ours are kaanapali's from drivers/clk/qcom/gcc-kaanapali.c + tcsrcc-kaanapali.c in the owner's Linux
 * tree, the same source every driver here cites). Gate only when the link reads asleep (HCS DP+UCRDY, IS UHES
 * without UHXS -- wake_if_asleep's test), saving every word touched; restore writes the saved words back in
 * board restore(), before any driver thread runs again. USB30/PCIe0/GPU/display are NOT gated here (see STATUS:
 * no gadget/ath12k/DCVS coordination at s2idle in our stack). */
constexpr uint64_t kGccBase = 0x00100000, kTcsrBase = 0x01fc0000, kUfsHcBase = 0x01d84000;
constexpr uint32_t kUfsBranches[] = {0x7702c, 0x77030, 0x770d8, 0x7707c, 0x7706c, 0x77018, 0x770f0, 0x77028, 0x770bc};   /* tx/rx sym, ICE, UniPro, AXI, aggre AXI, AHB, phy aux */
constexpr uint32_t kUfsMemPhyGdscr = 0x9e000, kUfsPhyGdscr = 0x77004, kTcsrUfsClkref = 0x15054;
struct GateState {
	vm_offset_t gcc, tcsr, hc;
	uint32_t branchSaved[sizeof(kUfsBranches) / sizeof(kUfsBranches[0])], tcsrSaved;
	bool active;
	uint32_t gates, ungates, fails, skips;
};

/* S18 (icesleep_deep): the PMK8850 RTC, owner's Linux a2e1ea44d3c3 rtc-pm8xxx.c pmk8350_regs and pmk8850.dtsi:83-90 (facts only).
 * Counter peripheral PPID 0x061 (SID 0, 0x6100): control +0x46 bit 7 = enabled, raw seconds +0x48..0x4b little endian.
 * Alarm peripheral PPID 0x062 (0x6200): alarm seconds +0x40..0x43, control +0x46 bit 7 = enable, control2 +0x48 bit 0 =
 * status clear; its interrupt is bit 1 (rising edge). The RPMh sleep counters: qcom_stats.c rpmh_data: records of 32 bytes
 * (name, count, last entered, last exited, accumulated; 19.2 MHz ticks) from +0x48 of the SRAM at 0x0c3f0000: aosd, cxsd, ddr. */
constexpr uint16_t kRtcCntPpid = 0x061, kRtcAlmPpid = 0x062;
constexpr uint8_t kRtcCtrl = 0x46, kRtcRead = 0x48, kAlmRw = 0x40, kAlmCtrl = 0x46, kAlmCtrl2 = 0x48, kAlmBit = 0x02, kAlmEnable = 0x80;
constexpr uint64_t kRpmhStats = 0x0c3f0000;
constexpr uint32_t kStatsOff = 0x48, kStatsRec = 32, kStatsN = 3, kXoKhz = 19200;
constexpr uint32_t kNames[kStatsN] = {'a' | 'o' << 8 | 's' << 16 | (uint32_t)'d' << 24, 'c' | 'x' << 8 | 's' << 16 | (uint32_t)'d' << 24,
    'd' | 'd' << 8 | 'r' << 16};   /* "aosd", "cxsd", "ddr" (the fourth byte of the last is a space or 0: compared on three) */

enum {WakeNone, WakePower, WakeDsp, WakeSoccp, WakeRtc};

/* the deeper-sleep state, one heap block (the weak kernel's __DATA has little room: only gD is static) */
struct RpmhStat {uint32_t count; uint64_t accumulated;};
struct Deep {
	uint32_t cntApid, almApid;
	bool cntFound, almFound, rtcOk, armed, statsOk, osi;
	uint8_t type, high, low, en, ctrl, ctrl2, rw[4];
	uint32_t acc, raw0, target, rawWake, backstop, wantRtc, wantStats, cycles;
	uint32_t sleeps, cxSleeps, ddrSleeps, rtcWakes, rtcMissed, depthSleeps[4], maxDepth;
	vm_offset_t stats;
	RpmhStat before[kStatsN], after[kStatsN];
};

vm_offset_t gTlmm, gArbChnls, gArbObs, gBus0Intr, gPdc, gIpcc;
Deep *gD;
GateState *gGate;     /* KERN-P2 item 6: heap (not __DATA, beyond the pointer) */
uint32_t gBus0Apids, gPonApid, gPdcVer, gSee;
bool gKey, gTlmmPass, gDsp, gSoccp, gPonFound;
uint32_t *gSaved, *gAsleep;     /* kPins each, from the heap (not __DATA) */
struct {uint8_t type, high, low, en; uint32_t acc, pdcCfg, pdcBank; bool armed, pdcOn;} gKeySaved;
volatile int gSource, gSwallow, gCpusCompleted;
uint32_t gCx, gCxSleeps, gCxOut, gCxBack, gCxFail, gWakeBy[5], gWakeOther;   /* S15 Y4 (S18: [4] the RTC) */
uint64_t gCxAsleepMs, gCxWallMs, gCxSleepAt;
uint32_t gWakeFrames;
bool gTest;     /* sleep-test-after is set: an RTC alarm wake is a full wake */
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
bool pmicRead(uint32_t apid, uint8_t reg, uint8_t *v) {
	const vm_offset_t ch = gArbObs + 0x20u * apid;
	redwood_spmi_lock();
	wr(ch + 0x00, (1u << 27) | (uint32_t)reg << 4);
	const uint32_t s = arbWait(ch + 0x08);
	const uint32_t d = rd(ch + 0x18);
	redwood_spmi_unlock();
	*v = (uint8_t)d;
	return s == 1;
}
bool pmicWrite(uint32_t apid, uint8_t reg, uint8_t v) {
	const vm_offset_t ch = gArbChnls + 0x200u * apid;
	redwood_spmi_lock();
	wr(ch + 0x10, v);
	wr(ch + 0x00, (uint32_t)reg << 4);     /* EXT_WRITEL, one byte */
	const uint32_t s = arbWait(ch + 0x08);
	redwood_spmi_unlock();
	return s == 1;
}
bool ponRead(uint8_t reg, uint8_t *v) {return pmicRead(gPonApid, reg, v);}
bool ponWrite(uint8_t reg, uint8_t v) {return pmicWrite(gPonApid, reg, v);}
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

/* ---- UFS sleep gating (KERN-P2 item 6; the lock held is none: prepare/restore run on the boot processor with
 * interrupts masked, so the waits are spins on the counter, as arbWait above) ---- */
void spinUs(uint32_t us) {
	uint64_t limit, start = mach_absolute_time();
	nanoseconds_to_absolutetime(uint64_t(us) * NSEC_PER_USEC, &limit);
	while (mach_absolute_time() - start < limit) {}
}

bool gdscSet(vm_offset_t gdscr, bool collapse) {
	const uint32_t v = rd(gdscr);
	wr(gdscr, collapse ? (v | 1u | (1u << 11)) : (v & ~1u));   /* SW_COLLAPSE, RETAIN_FF as the toggle needs it */
	barrier();
	for (unsigned i = 0; i < 2000; i++) {
		if (rd(gdscr + 4) & (collapse ? (1u << 15) : (1u << 16))) return true;   /* POLL_CFG_GDSCR down/up complete */
		spinUs(1);
	}
	return false;
}

bool ufsAsleep() {
	const uint32_t hcs = rd(gGate->hc + 0x30), is = rd(gGate->hc + 0x20);
	return (hcs & 1u) && (hcs & (1u << 3)) && (is & (1u << 6)) && !(is & (1u << 5));   /* DP, UCRDY, UHES, no UHXS */
}

void ungateUfs() {
	if (!gGate || !gGate->active) return;
	bool ok = gdscSet(gGate->gcc + kUfsPhyGdscr, false);
	ok = gdscSet(gGate->gcc + kUfsMemPhyGdscr, false) && ok;
	wr(gGate->tcsr + kTcsrUfsClkref, gGate->tcsrSaved);
	for (unsigned i = sizeof(kUfsBranches) / sizeof(kUfsBranches[0]); i > 0; i--) {
		wr(gGate->gcc + kUfsBranches[i - 1], gGate->branchSaved[i - 1]);
	}
	barrier();
	gGate->active = false;
	gGate->ungates++;
	if (!ok) gGate->fails++;
}

void gateUfs() {
	if (!gGate || gGate->active) return;
	if (!ufsAsleep()) {   /* the link is up: gating its clocks under it would strand the root device */
		gGate->skips++;
		return;
	}
	for (unsigned i = 0; i < sizeof(kUfsBranches) / sizeof(kUfsBranches[0]); i++) {
		gGate->branchSaved[i] = rd(gGate->gcc + kUfsBranches[i]);
		wr(gGate->gcc + kUfsBranches[i], gGate->branchSaved[i] & ~1u);
	}
	barrier();
	spinUs(10);
	gGate->tcsrSaved = rd(gGate->tcsr + kTcsrUfsClkref);
	wr(gGate->tcsr + kTcsrUfsClkref, gGate->tcsrSaved & ~1u);
	gGate->active = true;   /* so a failure below rolls back through ungateUfs */
	if (!gdscSet(gGate->gcc + kUfsMemPhyGdscr, true) || !gdscSet(gGate->gcc + kUfsPhyGdscr, true)) {
		gGate->fails++;
		ungateUfs();
		return;
	}
	gGate->gates++;
}

/* PDC pin 1 (the arbiter's line, shared by the power key and the RTC alarm): as found saved, level high, enabled */
void armPdc() {
	if (gKeySaved.pdcOn) return;
	gKeySaved.pdcCfg = rd(gPdc + kPdcCfg + 4 * kPdcPin);
	gKeySaved.pdcBank = gPdcVer < 0x30200 ? rd(gPdc + kPdcBank + 4 * (kPdcPin / 32)) : 0;
	gKeySaved.pdcOn = true;
	if (gPdcVer >= 0x30200) {
		wr(gPdc + kPdcCfg + 4 * kPdcPin, kPdcEnable32 | kPdcLevelHigh);
	} else {
		wr(gPdc + kPdcCfg + 4 * kPdcPin, kPdcLevelHigh);
		wr(gPdc + kPdcBank + 4 * (kPdcPin / 32), gKeySaved.pdcBank | 1u << (kPdcPin % 32));
	}
	barrier();
}

void disarmPdc() {
	if (!gKeySaved.pdcOn) return;
	if (gPdcVer >= 0x30200) {
		wr(gPdc + kPdcCfg + 4 * kPdcPin, gKeySaved.pdcCfg);
	} else {
		wr(gPdc + kPdcBank + 4 * (kPdcPin / 32), gKeySaved.pdcBank);
		wr(gPdc + kPdcCfg + 4 * kPdcPin, gKeySaved.pdcCfg);
	}
	gKeySaved.pdcOn = false;
}

void armKey() {
	/* the PON bits as found (our boots: 0 0 0 0), then both edges of KPDPWR_N, latched state cleared, enabled
	 * (sheng ButtonProbe.cpp:74-90), the arbiter's accumulator for its APID, and PDC pin 1 level high, enabled */
	if (!ponRead(kSetType, &gKeySaved.type) || !ponRead(kPolHigh, &gKeySaved.high) || !ponRead(kPolLow, &gKeySaved.low) ||
	    !ponRead(kEnSet, &gKeySaved.en)) {
		return;
	}
	gKeySaved.armed = true;
	gKeySaved.acc = rd(apidReg(gPonApid, kAccEnable));
	(void)ponWrite(kSetType, gKeySaved.type | kPowerBit);
	(void)ponWrite(kPolHigh, gKeySaved.high | kPowerBit);
	(void)ponWrite(kPolLow, gKeySaved.low | kPowerBit);
	(void)ponWrite(kLatchedClr, kPowerBit);
	(void)ponWrite(kEnSet, kPowerBit);
	wr(apidReg(gPonApid, kIrqClear), 0xff);
	wr(apidReg(gPonApid, kAccEnable), 1);
	armPdc();
}

/* ---- S18: the PMK8850 RTC alarm as the timed wake (icesleep_deep) ---------------------------------------------------- */

/* the raw counter (seconds): four bytes, the low one read again for a carry (rtc-pm8xxx.c pm8xxx_rtc_read_raw) */
bool rtcRaw(uint32_t *secs) {
	uint8_t b[4], again;
	for (unsigned i = 0; i < 4; i++) if (!pmicRead(gD->cntApid, kRtcRead + i, &b[i])) return false;
	if (!pmicRead(gD->cntApid, kRtcRead, &again)) return false;
	if (again < b[0]) {
		for (unsigned i = 0; i < 4; i++) if (!pmicRead(gD->cntApid, kRtcRead + i, &b[i])) return false;
	}
	*secs = (uint32_t)b[0] | (uint32_t)b[1] << 8 | (uint32_t)b[2] << 16 | (uint32_t)b[3] << 24;
	return true;
}

/* wake-after seconds from now, once: the alarm peripheral's words saved, the alarm written and enabled (last), its interrupt
 * armed on bit 1 (rising edge) with the arbiter's accumulator and PDC pin 1. Nothing but the alarm peripheral is written. */
void armRtc() {
	Deep *d = gD;
	const uint32_t after = platform_sleep_wake_after();
	uint32_t raw = 0;
	d->armed = false;
	d->target = d->rawWake = d->raw0 = 0;
	if (!d->rtcOk || !d->wantRtc || after == 0) return;
	if (!rtcRaw(&raw)) return;
	if (!pmicRead(d->almApid, kSetType, &d->type) || !pmicRead(d->almApid, kPolHigh, &d->high) ||
	    !pmicRead(d->almApid, kPolLow, &d->low) || !pmicRead(d->almApid, kEnSet, &d->en) ||
	    !pmicRead(d->almApid, kAlmCtrl, &d->ctrl) || !pmicRead(d->almApid, kAlmCtrl2, &d->ctrl2)) {
		return;
	}
	for (unsigned i = 0; i < 4; i++) if (!pmicRead(d->almApid, kAlmRw + i, &d->rw[i])) return;
	d->acc = rd(apidReg(d->almApid, kAccEnable));
	d->raw0 = raw;
	d->target = raw + (after < 2 ? 2 : after);
	d->armed = true;
	(void)pmicWrite(d->almApid, kAlmCtrl, (uint8_t)(d->ctrl & ~kAlmEnable));              /* alarm off while it is written */
	for (unsigned i = 0; i < 4; i++) (void)pmicWrite(d->almApid, kAlmRw + i, (uint8_t)(d->target >> (8 * i)));
	if (d->ctrl2 & 1u) (void)pmicWrite(d->almApid, kAlmCtrl2, (uint8_t)(d->ctrl2 & ~1u));   /* status clear, as the Linux handler */
	(void)pmicWrite(d->almApid, kSetType, d->type | kAlmBit);
	(void)pmicWrite(d->almApid, kPolHigh, d->high | kAlmBit);
	(void)pmicWrite(d->almApid, kPolLow, (uint8_t)(d->low & ~kAlmBit));
	(void)pmicWrite(d->almApid, kLatchedClr, kAlmBit);
	(void)pmicWrite(d->almApid, kEnSet, kAlmBit);
	wr(apidReg(d->almApid, kIrqClear), 0xff);
	wr(apidReg(d->almApid, kAccEnable), 1);
	armPdc();
	(void)pmicWrite(d->almApid, kAlmCtrl, (uint8_t)(d->ctrl | kAlmEnable));   /* the alarm, last */
	platform_sleep_deep_timed_wake(1);
	barrier();
}

/* the alarm off, its words and interrupt as found; the counter once more for the log */
void disarmRtc() {
	Deep *d = gD;
	if (!d->armed) return;
	(void)rtcRaw(&d->rawWake);
	(void)pmicWrite(d->almApid, kAlmCtrl, (uint8_t)(d->ctrl & ~kAlmEnable));
	(void)pmicWrite(d->almApid, kAlmCtrl2, (uint8_t)(d->ctrl2 & ~1u));
	for (unsigned i = 0; i < 4; i++) (void)pmicWrite(d->almApid, kAlmRw + i, d->rw[i]);
	(void)pmicWrite(d->almApid, kAlmCtrl, d->ctrl);
	wr(apidReg(d->almApid, kAccEnable), d->acc);
	if (!(d->en & kAlmBit)) (void)pmicWrite(d->almApid, kEnClr, kAlmBit);
	(void)pmicWrite(d->almApid, kSetType, d->type);
	(void)pmicWrite(d->almApid, kPolHigh, d->high);
	(void)pmicWrite(d->almApid, kPolLow, d->low);
	(void)pmicWrite(d->almApid, kLatchedClr, kAlmBit);
	wr(apidReg(d->almApid, kIrqClear), 0xff);
	d->armed = false;
}

/* the RPMh sleep counters (aosd, cxsd, ddr), read only; one 32-bit load per word */
void statsRead(RpmhStat *out) {
	for (uint32_t i = 0; i < kStatsN; i++) {
		const vm_offset_t rec = gD->stats + kStatsOff + kStatsRec * i;
		out[i].count = rd(rec + 4);
		out[i].accumulated = (uint64_t)rd(rec + 24) | (uint64_t)rd(rec + 28) << 32;
	}
}

void prepare() {
	gSource = WakeNone;
	if (gD && gD->statsOk) statsRead(gD->before);
	gateUfs();   /* KERN-P2 item 6: UFS clocks/GDSCs off across s2idle (no-op without platform-sleep-gate=1) */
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
	if (gKey) armKey();
	if (gD) armRtc();
	barrier();
}

/* sheng_buttons_sleep_check (ButtonProbe.cpp:217-240): the power key's latched arbiter status or its real-time status;
 * every other APID that raised the line has its arbiter status cleared, ours that is not the press too */
int shouldWake(uint32_t intid) {
	int wake = 0, rtcWake = 0;
	const bool rtcArmed = gD && gD->armed;
	if (intid == kIpccIntid && gIpcc) return ipccWake();
	if (intid != kPowerIntid || (!gKeySaved.armed && !rtcArmed)) return 0;
	for (uint32_t word = 0; word * 32 < gBus0Apids; word++) {
		uint32_t pending = rd(gBus0Intr + 0x1000u * kEe + 4 * word);
		while (pending) {
			const uint32_t apid = word * 32 + (uint32_t)__builtin_ctz(pending);
			pending &= pending - 1;
			if (rtcArmed && apid == gD->almApid) {
				/* S18: the RTC alarm's latched arbiter status (bit 1); anything else of that peripheral is cleared */
				const uint32_t status = rd(apidReg(apid, kIrqStatus));
				if (status & kAlmBit) {
					rtcWake = 1;
					continue;
				}
				wr(apidReg(apid, kIrqClear), status);
				if (status) (void)pmicWrite(apid, kLatchedClr, (uint8_t)status);
				continue;
			}
			if (!gKeySaved.armed || apid != gPonApid) {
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
	else if (rtcWake) gSource = WakeRtc;
	return wake || rtcWake;
}

void restore() {
	if (gD && gD->statsOk) statsRead(gD->after);
	ungateUfs();   /* KERN-P2 item 6: clocks back before anything else runs */
	if (gIpcc) ipccArm(false);
	disarmPdc();
	if (gD) disarmRtc();
	if (gKeySaved.armed) {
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

extern "C" unsigned hakios_iceland_rpmh_cx_votes(bool out, unsigned *failed);   /* hakios_iceland_adsp.c, S15 Y4 */
/* S16 K2 C2-M06 (icewake_votelog, built in 1, 0 off; log only): the wake vote census, RPMh side (adsp.c) and GPU side (gpu.c) */
extern "C" void hakios_iceland_rpmh_votelog(const char *tag, uint64_t ms);
extern "C" void hakios_iceland_gpu_votelog(const char *tag, uint64_t ms);
static uint64_t gVoteAt;
static void voteCensus(const char *tag) {
	uint64_t ns = 0;
	if (gVoteAt) absolutetime_to_nanoseconds(mach_absolute_time() - gVoteAt, &ns);
	hakios_iceland_rpmh_votelog(tag, ns / NSEC_PER_MSEC);
	hakios_iceland_gpu_votelog(tag, ns / NSEC_PER_MSEC);
}

const char *sourceName() {
	return gSource == WakePower ? "the power key" : gSource == WakeDsp ? "the ADSP" : gSource == WakeSoccp ? "the SoCCP" :
	    gSource == WakeRtc ? "the RTC alarm" : nullptr;
}

/* S18: the deeper-sleep lines of one wake (after the has-powered-on notification: nothing prints while the CPUs are off) */
void deepWakeLog(const volatile struct platform_sleep_stats &st, uint64_t hz) {
	static const char *const kDepth[] = {"WFI only (no PSCI state stayed)", "core retention 0x4", "cluster 0x01000054", "system 0x0200c354"};
	static const char *const kStat[kStatsN] = {"aosd", "cxsd", "ddr"};
	const volatile struct platform_sleep_deep_stats &ds = platform_sleep_deep_stats;
	Deep *d = gD;
	const uint32_t depth = ds.depth > 3 ? 3 : ds.depth;
	const uint64_t asleepMs = hz ? st.asleep_ticks / (hz / 1000) : 0, inMs = hz ? ds.suspend_ticks / (hz / 1000) : 0;
	d->sleeps++;
	d->depthSleeps[depth]++;
	IOLog("icesleep: deep: sleep %u entered depth %s: CPU_SUSPEND %u calls, %u returned (%u at once), denied %u, invalid %u, other %u, "
	    "last %d; suspend mode set %d, back %d (%s); %llu ms inside CPU_SUSPEND of %llu ms asleep\n", d->sleeps, kDepth[depth],
	    ds.calls, ds.ok, ds.immediate, ds.denied, ds.invalid, ds.other, ds.last_ret, ds.osi_set, ds.osi_back,
	    ds.osi_set == 0 ? "OS-initiated" : ds.osi_set == INT32_MIN ? "platform-coordinated, not asked" : "OSI refused: platform-coordinated",
	    inMs, asleepMs);
	if (d->statsOk) {
		uint32_t dc[kStatsN];
		uint64_t dms[kStatsN];
		for (uint32_t i = 0; i < kStatsN; i++) {
			dc[i] = d->after[i].count - d->before[i].count;
			dms[i] = (d->after[i].accumulated - d->before[i].accumulated) / kXoKhz;
		}
		if (dc[1]) d->cxSleeps++;
		if (dc[2]) d->ddrSleeps++;
		IOLog("icesleep: deep: RPMh counters over this sleep (%s): %s +%u (%llu ms), %s +%u (%llu ms), %s +%u (%llu ms) -> %s; "
		    "of %u deep sleeps so far CX collapsed in %u, DDR low power in %u\n", "AOP's own, read only",
		    kStat[0], dc[0], dms[0], kStat[1], dc[1], dms[1], kStat[2], dc[2], dms[2],
		    dc[1] && dc[2] ? "CX collapse and DDR low power reached" : dc[1] ? "CX collapse, DDR stayed up" :
		    dc[2] ? "DDR low power, CX stayed up" : "neither CX nor DDR went down (a vote is held: see the icesleep: CX lines)",
		    d->sleeps, d->cxSleeps, d->ddrSleeps);
	}
	if (d->wantRtc && platform_sleep_wake_after()) {
		const bool rtcWoke = gSource == WakeRtc;
		const bool missed = !d->target ? false : (!rtcWoke && st.last_reason == 2);   /* the EL1 timer backstop fired first */
		if (rtcWoke) d->rtcWakes++;
		if (missed) d->rtcMissed++;
		IOLog("icesleep: deep: RTC alarm %s: armed for %u s (counter %u, alarm at %u), counter at the wake %u (%d s after arming); woke by %s%s; "
		    "RTC wakes so far %u, missed %u\n", d->target ? "armed" : "NOT armed (no counter / unreadable)", platform_sleep_wake_after(),
		    d->raw0, d->target, d->rawWake, (int32_t)(d->rawWake - d->raw0), sourceName() ? sourceName() : reasonName(st.last_reason),
		    missed ? " -- the RTC alarm did NOT fire, the timer backstop woke the system" : "", d->rtcWakes, d->rtcMissed);
	}
	IOLog("icesleep: deep: wake reason %s (intid %u), display back / Wi-Fi / SSH: see the lines after this one and the test list; "
	    "battery: icebatt 'the tablet takes' lines before and after (no gauge is read here)\n",
	    sourceName() ? sourceName() : reasonName(st.last_reason), st.last_intid);
}

IOReturn sleepWake(void *, void *, natural_t message, IOService *, void *, vm_size_t) {
	IOPMrootDomain *root = IOService::getPMRootDomain();
	switch (message) {
	case kIOMessageSystemWillSleep:
		IOLog("icesleep: sleeping; wakes by the power key %s, the timer %s (%u s), adsp %s, soccp %s; sleepstate 0 (%d)\n",
		    gKey ? "yes" : "NO", platform_sleep_wake_after() ? "yes" : "no", platform_sleep_wake_after(),
		    gDsp ? "yes" : "no", gSoccp ? "yes" : "no", gDsp ? hakios_iceland_adsp_sleepstate(0) : -1);
		(void)hakios_iceland_backlight_sleep(1);
		if (gD) IOLog("icesleep: deep: going down: the wait is PSCI CPU_SUSPEND system 0x0200c354 -> cluster 0x01000054 -> core 0x4 -> WFI "
		    "(%s); timed wake %s (EL1 timer backstop +%u s); UFS gating %s; CX votes withdrawn %s; RPMh counters %s\n",
		    gD->osi ? "OS-initiated mode" : "platform-coordinated mode", gD->rtcOk && gD->wantRtc && platform_sleep_wake_after() ?
		    "by the PMIC RTC alarm" : "by the EL1 timer only", gD->backstop, gGate ? "on" : "off", gCx ? "yes" : "no",
		    gD->statsOk ? "read" : "not read");
		gVoteAt = mach_absolute_time();
		voteCensus("pre-sleep");
		if (gCx) {
			unsigned bad = 0;
			const unsigned n = hakios_iceland_rpmh_cx_votes(true, &bad);
			gCxOut += n; gCxFail += bad; gCxSleepAt = mach_absolute_time();
			IOLog("icesleep: CX: %u BCM votes of ours withdrawn for the sleep (%u not done): the AOP sees no AP request while asleep\n", n, bad);
			voteCensus("withdrawn");
		}
		break;
	case kIOMessageSystemWillPowerOn:
		if (root && gSource == WakePower) root->claimSystemWakeEvent(root, 0x1 /* kIOPMWakeEventSource */, "iceland power key");
		if (root && gSource == WakeDsp) root->claimSystemWakeEvent(root, 0x1, "iceland adsp sleepstate_see");
		if (root && gSource == WakeSoccp) root->claimSystemWakeEvent(root, 0x1, "iceland soccp glink");
		if (root && gSource == WakeRtc) root->claimSystemWakeEvent(root, 0x1, "iceland pmic rtc alarm");
		break;
	case kIOMessageSystemHasPoweredOn: {
		const volatile struct platform_sleep_stats &st = platform_sleep_stats;
		uint64_t hz;
		__asm__ volatile("mrs %0, cntfrq_el0" : "=r"(hz));
		IOLog("icesleep: woke by %s (%s, intid %u) after %llu ms; sleeps %u, spurious %u, masked %u, ticks %u, unarmed %u, "
		    "cpu_off failures %u, phase %u\n", sourceName() ? sourceName() : reasonName(st.last_reason),
		    reasonName(st.last_reason), st.last_intid, hz ? st.asleep_ticks / (hz / 1000) : 0, st.entries, st.spurious,
		    st.masked, st.ticks, st.unarmed, st.cpu_off_failures, st.phase);
		if (gCx) {
			unsigned bad = 0;
			const unsigned n = hakios_iceland_rpmh_cx_votes(false, &bad);
			uint64_t wallNs = 0;
			absolutetime_to_nanoseconds(mach_absolute_time() - gCxSleepAt, &wallNs);
			const uint64_t asleep = hz ? st.asleep_ticks / (hz / 1000) : 0;
			gCxBack += n; gCxFail += bad; gCxSleeps++;
			gWakeBy[gSource >= 0 && gSource < 5 ? gSource : 0]++;
			gCxWallMs += wallNs / NSEC_PER_MSEC;
			gCxAsleepMs = asleep;   /* the platform's own total over all sleeps */
			IOLog("icesleep: CX: %u votes sent again (%u not done); sleep %u: wall %llu ms of this one, platform asleep %llu ms in all (%llu %% of the %llu ms "
			    "wall in sleeps; this is the platform's own residency, the CX rail's own counter is the AOP's and is not read); wake sources so far: "
			    "reason-none %u, power key %u, ADSP %u, SoCCP %u, RTC %u\n", n, bad, gCxSleeps, wallNs / NSEC_PER_MSEC, asleep,
			    gCxWallMs ? asleep * 100 / gCxWallMs : 0, gCxWallMs, gWakeBy[WakeNone], gWakeBy[WakePower], gWakeBy[WakeDsp], gWakeBy[WakeSoccp],
			    gWakeBy[WakeRtc]);
		}
		if (gD) deepWakeLog(st, hz);
		voteCensus("wake");     /* S16 K2 C2-M06: every vote listed before the sleep, listed again after the re-vote */
		hakios_iceland_slp0_system_wake(hz ? st.asleep_ticks / (hz / 1000) : 0);   /* SLP0: >=60 s asleep diffs the display snapshot (log only) */
		if (gGate) IOLog("icesleep: UFS gating: gates %u, ungates %u, skipped (link up) %u, fails %u\n",
		    gGate->gates, gGate->ungates, gGate->skips, gGate->fails);
		if (gDsp) (void)hakios_iceland_adsp_sleepstate(1);
		if (gSource == WakePower) {
			gSwallow = 1;
			if (root) root->requestUserActive(root, "iceland power key");
		}
		if (gSource == WakeRtc && gTest && root) root->requestUserActive(root, "iceland rtc alarm (sleep-test-after)");   /* S18: a test wake is a full wake: display, Wi-Fi, SSH are looked at */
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
	const unsigned cycles = gD && gD->cycles ? gD->cycles : 1;   /* icesleep_deep_cycles (S18) */
	for (unsigned cycle = 1; cycle <= cycles; cycle++) {
		const uint32_t before = platform_sleep_stats.entries;
		bool slept = false;
		for (unsigned tries = 1; tries <= 8 && !slept; tries++) {
			IOPMrootDomain *root = IOService::getPMRootDomain();
			if (!root) {IOLog("icesleep: test: no root domain\n"); return;}
			IOLog("icesleep: test: asking the root domain to sleep (try %u, cycle %u of %u)\n", tries, cycle, cycles);
			(void)root->sleepSystem();
			if (platform_sleep_stats.entries > before) {
				IOLog("icesleep: test: slept and woke (%u sleeps)\n", platform_sleep_stats.entries);
				slept = true;
			} else {
				IOSleep(15000);
			}
		}
		if (!slept) {
			IOLog("icesleep: test: never slept (the power manager kept refusing)\n");
			return;
		}
		if (cycle < cycles) IOSleep(30000);     /* awake between the sleeps: the log, the display, Wi-Fi and SSH are looked at */
	}
	if (cycles > 1) IOLog("icesleep: test: %u cycles done\n", cycles);
}

/* the Pad's hardware, mapped and checked once (only reads): 0 when the power key can wake the system */
const char *mapArbiter() {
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
	gPonFound = false;
	for (uint32_t apid = 0; apid < gBus0Apids; apid++) {
		const uint32_t m = rd(map + 4 * apid);
		const bool mine = (rd(owner + 4 * apid) & 7u) == kEe;
		/* the PON's APID whose interrupts this EE owns and writes (mainline's choice, sheng ButtonProbe.cpp:63-72) */
		if ((m & 0x1fff) == kPonPpid && (m & 0x80000000u) && mine) {
			gPonApid = apid;
			gPonFound = true;
		}
		/* S18: the RTC's counter peripheral (read) and its alarm peripheral (written, its interrupt owned by this EE) */
		if (gD && (m & 0x80000000u)) {
			if ((m & 0x1fff) == kRtcCntPpid) {gD->cntApid = apid; gD->cntFound = true;}
			if ((m & 0x1fff) == kRtcAlmPpid && mine) {gD->almApid = apid; gD->almFound = true;}
		}
	}
	gPdcVer = rd(gPdc + kPdcVersion);
	return nullptr;
}

const char *mapKey() {
	const char *problem = mapArbiter();
	if (problem) return problem;
	if (!gPonFound) return "no PON APID owned by ee 0";
	uint8_t type = 0, sub = 0;
	if (!ponRead(0x04, &type) || !ponRead(0x05, &sub) || type != 0x01 || sub != 0x09) return "the PON did not answer as PON";
	return nullptr;
}

/* S18: the RTC's counter must count (read twice 1.1 s apart, on the running system) before an alarm is trusted to wake */
void checkRtc() {
	Deep *d = gD;
	uint32_t a = 0, b = 0;
	uint8_t ctrl = 0, atype = 0, asub = 0, actrl = 0;
	if (!d->cntFound || !d->almFound) {
		IOLog("icesleep: deep: RTC: no APID (counter %s, alarm %s): the timed wake stays the EL1 timer\n", d->cntFound ? "found" : "NOT found",
		    d->almFound ? "found owned by ee 0" : "NOT found / not owned by ee 0");
		return;
	}
	const bool ok = pmicRead(d->cntApid, kRtcCtrl, &ctrl) && pmicRead(d->almApid, 0x04, &atype) && pmicRead(d->almApid, 0x05, &asub) &&
	    pmicRead(d->almApid, kAlmCtrl, &actrl) && rtcRaw(&a);
	IOSleep(1100);
	const bool ok2 = ok && rtcRaw(&b);
	d->rtcOk = ok2 && (ctrl & 0x80) && (uint32_t)(b - a) >= 1 && (uint32_t)(b - a) <= 2;
	IOLog("icesleep: deep: RTC: counter APID %u (control %#x), alarm APID %u (type %#x sub %#x, control %#x = alarm %s); counter %u -> %u in 1.1 s: %s\n",
	    d->cntApid, ctrl, d->almApid, atype, asub, actrl, (actrl & kAlmEnable) ? "enabled" : "off", a, b,
	    d->rtcOk ? "ticking, usable as the timed wake" : ok2 ? "NOT usable (stopped or disabled)" : "unreadable");
}

/* S18: the AOP's sleep counters: the three names must be there (aosd, cxsd, ddr) or nothing is read in a sleep */
void checkStats() {
	Deep *d = gD;
	d->stats = ml_io_map(kRpmhStats, 0x400);
	if (!d->stats) {IOLog("icesleep: deep: RPMh counters: no mapping: not read\n"); return;}
	bool names = true;
	for (uint32_t i = 0; i < kStatsN; i++) {
		const uint32_t n = rd(d->stats + kStatsOff + kStatsRec * i);
		if ((i < 2 ? n : n & 0xffffff) != kNames[i]) names = false;
		IOLog("icesleep: deep: RPMh record %u: name %c%c%c%c count %u\n", i, n & 0xff, (n >> 8) & 0xff, (n >> 16) & 0xff, (n >> 24) & 0xff,
		    rd(d->stats + kStatsOff + kStatsRec * i + 4));
	}
	d->statsOk = names;
	if (!names) IOLog("icesleep: deep: RPMh counters: the names are not aosd / cxsd / ddr: not read\n");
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
	/* S18: icesleep_deep=1, the master word of the deeper sleep (code default 0 until a RAM test has passed; the Pad only: the
	 * SMC conduit). Its sub-words, all read here and only with it: icesleep_deep_osi (1), icesleep_deep_rtc (1),
	 * icesleep_deep_stats (1), icesleep_deep_backstop (8 s), icesleep_deep_cycles (1). It also turns the defaults of
	 * icesleep_cx and platform-sleep-gate on (below). */
	{
		uint32_t deep = 0, osi = 1, rtc = 1, stats = 1, backstop = 8, cycles = 1, depth = 3;   /* INST17R5D: deep code default 0 again (csleep1: the power manager refused, never slept); icesleep_deep=1 on a line = on */
		PE_parse_boot_argn("icesleep_deep", &deep, sizeof(deep));
		if (deep && conduit != 0) {
			IOLog("icesleep: deep: icesleep_deep=1 needs the Pad's SMC conduit (%s): off\n", conduit > 0 ? "QEMU hvc" : "none");
		} else if (deep) {
			gD = static_cast<Deep *>(IOMallocZeroData(sizeof(Deep)));
			if (!gD) IOLog("icesleep: deep: no memory: off\n");
		}
		if (gD) {
			PE_parse_boot_argn("icesleep_deep_osi", &osi, sizeof(osi));
			PE_parse_boot_argn("icesleep_deep_rtc", &rtc, sizeof(rtc));
			PE_parse_boot_argn("icesleep_deep_stats", &stats, sizeof(stats));
			PE_parse_boot_argn("icesleep_deep_backstop", &backstop, sizeof(backstop));
			PE_parse_boot_argn("icesleep_deep_cycles", &cycles, sizeof(cycles));
			PE_parse_boot_argn("icesleep_deep_depth", &depth, sizeof(depth));
			gD->osi = osi != 0;
			gD->wantRtc = rtc != 0;
			gD->wantStats = stats != 0;
			gD->backstop = backstop < 2 ? 2 : backstop > 120 ? 120 : backstop;
			gD->cycles = cycles < 1 ? 1 : cycles > 20 ? 20 : cycles;
			gD->maxDepth = depth < 1 ? 1 : depth > 3 ? 3 : depth;
		}
	}
	/* S15 Y4: icesleep_cx=1: our BCM votes withdrawn across each sleep and sent again at the wake, rows per sleep (code default 0: QEMU has no sleep to
	 * prove it with; only with platform-sleep=1 on the Pad; icesleep_cx=0 or absent = the sleep path as before; S18: 1 with icesleep_deep=1) */
	gCx = gD ? 1 : 0;
	PE_parse_boot_argn("icesleep_cx", &gCx, sizeof(gCx));
	if (gCx && conduit != 0) gCx = 0;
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
	if (gD) {
		/* the RTC needs the arbiter mapped, also when the key is left out (platform-sleep-key=0) */
		if (!key) (void)mapArbiter();
		if (gD->wantRtc) {
			if (gArbObs && gArbChnls && gBus0Intr && gPdc && gBus0Apids) checkRtc();
			else IOLog("icesleep: deep: the PMIC arbiter is not mapped: no RTC alarm, the EL1 timer is the timed wake\n");
		}
		if (gD->wantStats) checkStats();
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
		/* KERN-P2 item 6: UFS sleep gating, platform-sleep-gate=1 (default off; only with platform-sleep=1, which
		 * is this file's whole reason to run). Maps read once here; the words are saved per sleep in prepare. */
		uint32_t gate = gD ? 1 : 0;     /* S18: 1 with icesleep_deep=1 */
		PE_parse_boot_argn("platform-sleep-gate", &gate, sizeof(gate));
		if (conduit == 0 && gate != 0) {
			gGate = static_cast<GateState *>(IOMallocZeroData(sizeof(GateState)));
			if (gGate) {
				gGate->gcc = ml_io_map(kGccBase, 0x1f5000);
				gGate->tcsr = ml_io_map(kTcsrBase, 0x30000);
				gGate->hc = ml_io_map(kUfsHcBase, 0x1000);
				if (!gGate->gcc || !gGate->tcsr || !gGate->hc) {
					IOLog("icesleep: UFS sleep gating: no mapping (gcc %p tcsr %p hc %p): off\n",
					    (void *)gGate->gcc, (void *)gGate->tcsr, (void *)gGate->hc);
					IOFree(gGate, sizeof(GateState));
					gGate = nullptr;
				} else {
					IOLog("icesleep: UFS sleep gating on (platform-sleep-gate=1): %u branches + 2 GDSCs + tcsr clkref, saved/restored across s2idle\n",
					    (unsigned)(sizeof(kUfsBranches) / sizeof(kUfsBranches[0])));
				}
			}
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
	if (gD) {
		platform_sleep_deep_config(1, gD->osi, gD->backstop, gD->maxDepth);
		IOLog("icesleep: deep: ON (icesleep_deep=1): PSCI CPU_SUSPEND wait up to depth %u (1 core, 2 cluster, 3 system) (%s), RTC alarm %s, RPMh counters %s, UFS gating %s, CX votes %s; "
		    "wake sources: power key %s, RTC alarm, ADSP %s, SoCCP/USB-C plug %s; backstop %u s; %u cycle(s) in a sleep-test-after test\n",
		    gD->maxDepth, gD->osi ? "OS-initiated" : "platform-coordinated", gD->rtcOk && gD->wantRtc ? "usable" : "NOT used", gD->statsOk ? "read" : "NOT read",
		    gGate ? "on" : "off", gCx ? "withdrawn" : "kept", gKey ? "yes" : "NO", gDsp ? "yes" : "no", gSoccp ? "yes" : "no",
		    gD->backstop, gD->cycles);
	}
	IONotifier *notifier = nullptr;
	for (unsigned tries = 0; tries <= 240 && !notifier; tries++) {
		if (IOService::getPMRootDomain()) notifier = registerSleepWakeInterest(sleepWake, nullptr, nullptr);
		if (!notifier) IOSleep(250);
	}
	IOLog("icesleep: board: power key %s (SPI %u, intid %u; PON APID %u, PDC %#x)%s%s; timer %u s; TLMM pass %s; watchdog tick "
	    "10 s; adsp %s, soccp %s (IPCC intid %u); %s\n", gKey ? "armed at sleep" : "NO", kPowerIntid - 32, kPowerIntid, gPonApid,
	    gPdcVer, gKey ? "" : ": ", gKey ? "" : keyProblem, platform_sleep_wake_after(), gTlmmPass ? "on" : "off",
	    gDsp ? "yes" : "no", gSoccp ? "yes" : "no", kIpccIntid, notifier ? "sleep/wake interest registered" : "NO sleep/wake interest");
	if (PE_parse_boot_argn("sleep-test-after", &test, sizeof(test)) && test != 0) {gTest = true; sleepTest(test);}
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
