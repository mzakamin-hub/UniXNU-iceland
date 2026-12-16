/*
 * Platform sleep (suspend to idle): boot-arg platform-sleep=1, off by default. See platform_sleep.h for the sheng / ArmCpu
 * references; this is ArmCpu #7's sleepBootWait (research/refs/armcpu-2026-11-17 ArmCpu.cpp:1039-1204, the decisions of
 * ArmCpuSleep.h:46-122) for this kernel's own CPU driver, GenericARMCPU.
 *
 * Without the word nothing here runs: platform_sleep_install() returns at its first test, the hook stays NULL, and
 * ml_arm_sleep, the SIGPdisabled wait and the root domain keep their w0 paths.
 *
 * The three blocks of our sleep (GAINS-PLAN 3.1), each resolved the sheng way:
 *  1. gSleepDisabledFlag (IOPMrootDomain.cpp, 1 here since redwood): lifted by platform-sleep=1 with the hook installed
 *     (sheng-platform-sleep.patch, IOPMrootDomain hunk).
 *  2. the boot core's quiesce (GenericARMCPU::quiesceCPU returned: "zombie processor"): with the system quiescing it calls
 *     ml_arm_sleep (ArmCpu::quiesceCPU, ArmCpu.cpp:1212-1220); haltCPU only records the state (ArmCpu.cpp:1229-1233).
 *  3. the non-Apple arm64_prepare_for_sleep (a wfi loop with no way back): ml_arm_sleep calls arm64_platform_sleep_hook
 *     instead (sheng-platform-sleep.patch, cpu.c hunk), i.e. platform_sleep_hook() below.
 *
 * Every GIC register access here is one ldr/str with the address in a register and no writeback: Gunyah emulates the GIC
 * and cannot decode a post-indexed access (no syndrome), it injects a synchronous external abort instead (ArmCpu a2c5dd3,
 * zus12873: ESR 0x96000010 at GICD_ISENABLER1, the very save loop below). This file maps the distributor and the
 * redistributors itself (the device tree's /arm-io/gic, as gic_v3_irq.c does) so that gic_v3_irq.c is not changed.
 *
 * Nothing prints while the other processors are off: a stopped one could hold a lock printf wants. The board logs the
 * stats after the wake (iokit/Native/IcelandSleep/IcelandSleep.cpp, from the has-powered-on notification).
 */
#include <mach/mach_types.h>
#include <kern/debug.h>
#include <kern/misc_protos.h>
#include <os/atomic_private.h>
#include <arm/cpu_data_internal.h>
#include <arm/machine_routines.h>
#include <arm64/proc_reg.h>
#include <arm64/psci_smp.h>
#include <pexpert/pexpert.h>
#include <pexpert/device_tree.h>
#include <pexpert/arm64/board_config.h>

#include <arm64/platform_sleep.h>

volatile struct platform_sleep_stats platform_sleep_stats;
volatile struct platform_sleep_deep_stats platform_sleep_deep_stats;

#if defined(GENERIC_GIC_V3_IRQ) && defined(GENERIC_PSCI_SMP)

extern void (*arm64_platform_sleep_hook)(boolean_t boot_cpu);   /* osfmk/arm64/cpu.c */
extern vm_offset_t pe_arm_get_soc_base_phys(void);

#define PS_WORDS_MAX            32u             /* GICD_ISENABLER words: word 0 (SGIs, PPIs) is banked and left alone */
#define PS_NEVER                UINT64_MAX
#define PS_SPURIOUS             1023u
#define PS_STORM_LIMIT          1000u           /* ArmCpuSleep.h ARMCPU_SLEEP_STORM_LIMIT */
#define PS_VTIMER_PPI           27u

#define GICD_CTLR               0x0000
#define GICD_CTLR_RWP           (1u << 31)
#define GICD_TYPER              0x0004
#define GICD_IGROUPR(n)         (0x0080 + 4 * (n))
#define GICD_ISENABLER(n)       (0x0100 + 4 * (n))
#define GICD_ICENABLER(n)       (0x0180 + 4 * (n))
#define GICD_ISPENDR(n)         (0x0200 + 4 * (n))
#define GICD_ICPENDR(n)         (0x0280 + 4 * (n))
#define GICD_IPRIORITYR(n)      (0x0400 + (n))
#define GICD_ICFGR(n)           (0x0c00 + 4 * (n))
#define GICD_IGRPMODR(n)        (0x0d00 + 4 * (n))
#define GICD_IROUTER(n)         (0x6000 + 8 * (n))
#define GICR_FRAME_SIZE         0x20000
#define GICR_TYPER              0x0008
#define GICR_TYPER_LAST         (1u << 4)
#define GICR_TYPER_VLPIS        (1u << 1)
#define GICR_WAKER              0x0014
#define GICR_WAKER_PROCSLEEP    (1u << 1)
#define GICR_WAKER_CHILDASLEEP  (1u << 2)
#define GICR_SGI_BASE           0x10000
#define GICR_IGROUPR0           (GICR_SGI_BASE + 0x0080)
#define GICR_ISENABLER0         (GICR_SGI_BASE + 0x0100)
#define GICR_IPRIORITYR(n)      (GICR_SGI_BASE + 0x0400 + (n))
#define GICR_IGRPMODR0          (GICR_SGI_BASE + 0x0d00)
#define PS_SGI_SIGNAL           0               /* gic_v3_irq.c GIC_SGI_SIGNAL */
#define PS_SGI_STOP             1               /* gic_v3_irq.c GIC_SGI_STOP */
#define PS_PRIORITY             0xa0            /* gic_v3_irq.c GIC_PRIORITY_DEFAULT */

static const struct platform_sleep_board *volatile ps_board;
static vm_offset_t ps_gicd, ps_gicr;
static uint32_t ps_gicr_size, ps_gicr_stride, ps_wake_after_s;
static boolean_t ps_installed;
/* icesleep_deep (platform_sleep_deep_config): the CPU_SUSPEND wait; 0 = every line below this one is not reached */
static boolean_t ps_deep, ps_deep_osi, ps_deep_timed;
static uint32_t ps_deep_backstop_s, ps_deep_max = PLATFORM_SLEEP_DEPTH_SYSTEM;

#define PS_PSCI_CPU_SUSPEND     0xc4000001ull   /* PSCI 1.1, 64-bit */
#define PS_PSCI_SET_SUSPEND_MODE 0x8400000full
#define PS_PSCI_DENIED          (-3)
#define PS_PSCI_INVALID         (-2)
#define PS_DEEP_IMMEDIATE_US    20u             /* a CPU_SUSPEND that returns sooner than this with nothing pending... */
#define PS_DEEP_IMMEDIATE_LIMIT 64u             /* ...64 times in a row ends the deeper states for this sleep (piano 0061's guard) */

/* ArmCpu.cpp:167-201's accessors: one instruction each, the address in a register, no writeback */
static inline uint32_t
ps_rd32(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r"(v) : "r"(a) : "memory");
	return v;
}

static inline void
ps_wr32(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r"(v), "r"(a) : "memory");
}

static inline uint64_t
ps_rd64(vm_offset_t a)
{
	uint64_t v;

	__asm__ volatile ("ldr %0, [%1]" : "=r"(v) : "r"(a) : "memory");
	return v;
}

static inline void
ps_wr64(vm_offset_t a, uint64_t v)
{
	__asm__ volatile ("str %0, [%1]" : : "r"(v), "r"(a) : "memory");
}

static inline void
ps_wr8(vm_offset_t a, uint8_t v)
{
	__asm__ volatile ("strb %w0, [%1]" : : "r"((uint32_t)v), "r"(a) : "memory");
}

static void
ps_rwp(void)
{
	while (ps_rd32(ps_gicd + GICD_CTLR) & GICD_CTLR_RWP) {
	}
}

static uint64_t
ps_counter(void)
{
	return __builtin_arm_rsr64("CNTVCT_EL0");
}

static uint64_t
ps_hz(void)
{
	uint64_t hz = __builtin_arm_rsr64("CNTFRQ_EL0");

	return hz ? hz : 19200000;
}

/* ArmCpu.cpp:1074-1082 sleepArmTimer: an absolute CNTV_CVAL, or off */
static void
ps_timer(uint64_t at)
{
	uint64_t ctl = 2;               /* masked, off */

	if (at != PS_NEVER) {
		__builtin_arm_wsr64("CNTV_CVAL_EL0", at);
		ctl = 1;                /* on, not masked */
	}
	__builtin_arm_wsr64("CNTV_CTL_EL0", ctl);
	__builtin_arm_isb(ISB_SY);
}

/* ArmCpu.cpp:1086-1092 sleepAcknowledge (EOImode 0: the EOI also deactivates) */
static void
ps_ack(void)
{
	uint64_t iar = __builtin_arm_rsr64("ICC_IAR1_EL1") & 0xffffff;

	if (iar < 1020) {
		__builtin_arm_wsr64("ICC_EOIR1_EL1", iar);
		__builtin_arm_isb(ISB_SY);
	}
}

static void
ps_grp1(uint64_t on)
{
	__builtin_arm_wsr64("ICC_IGRPEN1_EL1", on);
	__builtin_arm_dsb(DSB_SY);
	__builtin_arm_isb(ISB_SY);
}

static boolean_t
ps_armed(const uint32_t *keep, unsigned words)
{
	for (unsigned w = 1; w < words; w++) {
		if (keep[w] != 0) {
			return TRUE;
		}
	}
	return FALSE;
}

static boolean_t
ps_is_source(const struct platform_sleep_board *board, uint32_t intid)
{
	for (uint32_t i = 0; board != NULL && i < board->wake_spi_count; i++) {
		if (board->wake_spis[i] == intid) {
			return TRUE;
		}
	}
	return FALSE;
}

/* A board wake line for the wait: level, Group 1 (non-secure), the default priority, routed to the boot processor, nothing
 * pending from before. Its enable is the wait's to set and to clear. */
static void
ps_spi_config(uint32_t intid)
{
	const uint32_t w = intid / 32, bit = 1u << (intid % 32);
	const uint64_t mpidr = __builtin_arm_rsr64("MPIDR_EL1");

	ps_wr32(ps_gicd + GICD_IGROUPR(w), ps_rd32(ps_gicd + GICD_IGROUPR(w)) | bit);
	ps_wr32(ps_gicd + GICD_IGRPMODR(w), ps_rd32(ps_gicd + GICD_IGRPMODR(w)) & ~bit);
	ps_wr8(ps_gicd + GICD_IPRIORITYR(intid), PS_PRIORITY);
	ps_wr32(ps_gicd + GICD_ICFGR(intid / 16), ps_rd32(ps_gicd + GICD_ICFGR(intid / 16)) & ~(3u << (intid % 16 * 2)));
	ps_wr64(ps_gicd + GICD_IROUTER(intid), (mpidr & 0xff00000000ull) | (mpidr & 0xffffff));
	ps_wr32(ps_gicd + GICD_ICPENDR(w), bit);
}

static int32_t
ps_psci(uint64_t fn, uint64_t a1, uint64_t a2, uint64_t a3)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = a1;
	register uint64_t x2 __asm__("x2") = a2;
	register uint64_t x3 __asm__("x3") = a3;

	__asm__ volatile ("smc #0" : "+r"(x0), "+r"(x1), "+r"(x2), "+r"(x3) : :
            "x4", "x5", "x6", "x7", "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "cc", "memory");
	return (int32_t)x0;
}

boolean_t
platform_sleep_installed(void)
{
	return ps_installed;
}

uint32_t
platform_sleep_wake_after(void)
{
	return ps_wake_after_s;
}

/* IcelandSleep.cpp, icesleep_deep=1 on the tablet (the SMC conduit; never on QEMU) */
void
platform_sleep_deep_config(uint32_t on, uint32_t osi, uint32_t backstop_s, uint32_t max_depth)
{
	if (!ps_installed || on == 0) {
		return;
	}
	ps_deep_max = max_depth < PLATFORM_SLEEP_DEPTH_CORE ? PLATFORM_SLEEP_DEPTH_CORE :
	    max_depth > PLATFORM_SLEEP_DEPTH_SYSTEM ? PLATFORM_SLEEP_DEPTH_SYSTEM : max_depth;
	ps_deep_osi = osi != 0;
	ps_deep_backstop_s = backstop_s;
	ps_deep = TRUE;
}

void
platform_sleep_deep_timed_wake(uint32_t armed)
{
	ps_deep_timed = armed != 0;
}

/*
 * One wait step of a deep sleep, interrupts masked, the other processors off. *level is the deepest state still to try
 * (it only goes down within one sleep): system -> cluster -> core retention -> a bare WFI. A request the firmware turns
 * down (DENIED, INVALID_PARAMETERS, NOT_SUPPORTED) takes one step down; SUCCESS returns at once with the context kept
 * (all three states are retention-type: bit 30 of the extended format is clear), and the caller looks at the interrupt
 * controller as after a WFI. A call that comes back in under 20 us with nothing to show, 64 times in a row, ends the deeper
 * states for this sleep (piano 0061's guard against a pending wake the firmware keeps handing back).
 */
static void
ps_deep_idle(uint32_t *level, uint32_t *immediate, uint64_t hz)
{
	volatile struct platform_sleep_deep_stats *ds = &platform_sleep_deep_stats;
	uint32_t param;
	uint64_t t0, t1;
	int32_t ret;

	if (*level == PLATFORM_SLEEP_DEPTH_WFI) {
		__asm__ volatile ("dsb sy\n\twfi\n\tisb" ::: "memory");
		return;
	}
	param = *level == PLATFORM_SLEEP_DEPTH_SYSTEM ? PLATFORM_SLEEP_STATE_SYSTEM :
	    *level == PLATFORM_SLEEP_DEPTH_CLUSTER ? PLATFORM_SLEEP_STATE_CLUSTER : PLATFORM_SLEEP_STATE_CORE;
	__asm__ volatile ("dsb sy" ::: "memory");
	t0 = ps_counter();
	ret = ps_psci(PS_PSCI_CPU_SUSPEND, param, 0, 0);
	t1 = ps_counter();
	__asm__ volatile ("isb" ::: "memory");
	ds->calls = ds->calls + 1;
	ds->last_ret = ret;
	if (ret == 0) {
		ds->ok = ds->ok + 1;
		ds->suspend_ticks = ds->suspend_ticks + (t1 - t0);
		if (t1 - t0 < hz / 1000000u * PS_DEEP_IMMEDIATE_US + 1) {
			ds->immediate = ds->immediate + 1;
			if (++*immediate >= PS_DEEP_IMMEDIATE_LIMIT) {
				*level = PLATFORM_SLEEP_DEPTH_WFI;
			}
		} else {
			*immediate = 0;
			if (*level > ds->depth) {
				ds->depth = *level;
			}
		}
		return;
	}
	if (ret == PS_PSCI_DENIED) {
		ds->denied = ds->denied + 1;
	} else if (ret == PS_PSCI_INVALID) {
		ds->invalid = ds->invalid + 1;
	} else {
		ds->other = ds->other + 1;
	}
	*level = *level - 1;
}

/*
 * ArmCpu::start's boot-core part (ArmCpu.cpp:593-603): the hook goes in only with platform-sleep=1 and the GIC mapped;
 * otherwise ml_arm_sleep keeps its own path and the system keeps sleep disabled.
 */
boolean_t
platform_sleep_install(void)
{
	uint32_t on = 0;
	DTEntry entry;
	void const *prop;
	unsigned int size;

	if (ps_installed) {
		return TRUE;
	}
	if (!PE_parse_boot_argn("platform-sleep", &on, sizeof(on)) || on != 1) {
		uint32_t deep = 0;

		if (PE_parse_boot_argn("icesleep_deep", &deep, sizeof(deep)) && deep != 0) {
			printf("platform sleep: icesleep_deep needs platform-sleep=1: off\n");
		}
		return FALSE;
	}
	PE_parse_boot_argn("platform-sleep-wake-after", &ps_wake_after_s, sizeof(ps_wake_after_s));
	if (SecureDTLookupEntry(NULL, "/arm-io/gic", &entry) != kSuccess ||
	    SecureDTGetProperty(entry, "reg", &prop, &size) != kSuccess || size < 4 * sizeof(uint64_t)) {
		printf("platform sleep: no /arm-io/gic: off\n");
		return FALSE;
	}
	{
		uint64_t const *reg = prop;
		vm_offset_t soc = pe_arm_get_soc_base_phys();

		ps_gicd = ml_io_map(soc + reg[0], reg[1]);
		ps_gicr = ml_io_map(soc + reg[2], reg[3]);
		ps_gicr_size = (uint32_t)reg[3];
	}
	if (SecureDTGetProperty(entry, "redistributor-stride", &prop, &size) == kSuccess && size >= sizeof(uint64_t)) {
		ps_gicr_stride = (uint32_t)*(uint64_t const *)prop;
	}
	if (ps_gicd == 0 || ps_gicr == 0) {
		printf("platform sleep: the GIC is not mapped: off\n");
		return FALSE;
	}
	ps_installed = TRUE;
	arm64_platform_sleep_hook = platform_sleep_hook;
	printf("platform sleep: installed (platform-sleep=1): the boot processor waits for the board's wake lines, the others "
	    "go off (PSCI CPU_OFF); wake-after %u s; distributor %u lines\n", ps_wake_after_s,
	    ((ps_rd32(ps_gicd + GICD_TYPER) & 31) + 1) * 32);
	return TRUE;
}

/* armcpu_sleep_register (ArmCpu.cpp:1044-1049) */
int
platform_sleep_register(const struct platform_sleep_board *board)
{
	if (!ps_installed) {
		return 1;
	}
	__atomic_store_n(&ps_board, board, __ATOMIC_RELEASE);
	return 0;
}

/* gic_v3_irq.c's gic_find_redistributor, with this file's mapping: the frame of the calling processor, 0 if none */
static vm_offset_t
ps_redistributor(void)
{
	uint64_t mpidr = __builtin_arm_rsr64("MPIDR_EL1");
	uint32_t affinity = (uint32_t)(((mpidr >> 32) & 0xff) << 24 | (mpidr & 0xffffff));

	for (vm_offset_t frame = ps_gicr; frame + GICR_FRAME_SIZE <= ps_gicr + ps_gicr_size;) {
		uint64_t typer = ps_rd64(frame + GICR_TYPER);

		if ((uint32_t)(typer >> 32) == affinity) {
			return frame;
		}
		if (typer & GICR_TYPER_LAST) {
			break;
		}
		frame += ps_gicr_stride ? ps_gicr_stride : (typer & GICR_TYPER_VLPIS) ? 2 * GICR_FRAME_SIZE : GICR_FRAME_SIZE;
	}
	return 0;
}

/*
 * ArmCpu::initCPU(!boot) (ArmCpu.cpp:743-783): a processor back from platform sleep. gic_v3_irq_cpu_init() (PE_init_cpu)
 * returns at once for a processor it has set up before, so its CPU interface is put back here as that function first set
 * it: the boot processor's Group 1 (the wait turned it off), and for one that was off (CPU_OFF, then CPU_ON) the whole
 * interface, its redistributor awake, and its SGIs / timer PPI as Group 1 at the default priority, enabled.
 */
void
platform_sleep_cpu_resume(boolean_t boot_cpu)
{
	vm_offset_t gicr;
	uint32_t mine = (1u << PS_VTIMER_PPI) | (1u << PS_SGI_SIGNAL) | (1u << PS_SGI_STOP);

	if (!ps_installed) {
		return;
	}
	__builtin_arm_wsr64("ICC_SRE_EL1", __builtin_arm_rsr64("ICC_SRE_EL1") | 1);
	__builtin_arm_isb(ISB_SY);
	if (!boot_cpu && (gicr = ps_redistributor()) != 0) {
		uint32_t waker = ps_rd32(gicr + GICR_WAKER);

		if (waker & (GICR_WAKER_PROCSLEEP | GICR_WAKER_CHILDASLEEP)) {
			ps_wr32(gicr + GICR_WAKER, waker & ~GICR_WAKER_PROCSLEEP);
			while (ps_rd32(gicr + GICR_WAKER) & GICR_WAKER_CHILDASLEEP) {
			}
		}
		ps_wr32(gicr + GICR_IGROUPR0, ps_rd32(gicr + GICR_IGROUPR0) | mine);
		ps_wr32(gicr + GICR_IGRPMODR0, ps_rd32(gicr + GICR_IGRPMODR0) & ~mine);
		ps_wr8(gicr + GICR_IPRIORITYR(PS_VTIMER_PPI), PS_PRIORITY);
		ps_wr8(gicr + GICR_IPRIORITYR(PS_SGI_SIGNAL), PS_PRIORITY);
		ps_wr8(gicr + GICR_IPRIORITYR(PS_SGI_STOP), PS_PRIORITY);
		ps_wr32(gicr + GICR_ISENABLER0, mine);
	}
	__builtin_arm_wsr64("ICC_CTLR_EL1", __builtin_arm_rsr64("ICC_CTLR_EL1") & ~2ull);  /* EOImode 0 */
	__builtin_arm_wsr64("ICC_AP1R0_EL1", 0);
	__builtin_arm_wsr64("ICC_PMR_EL1", 0xff);
	__builtin_arm_wsr64("ICC_BPR1_EL1", 0);
	__builtin_arm_wsr64("ICC_IGRPEN1_EL1", 1);
	__builtin_arm_isb(ISB_SY);
}

/*
 * ArmCpu.cpp:1100-1197 sleepBootWait, on the boot processor with interrupts masked and the others off. The board's wake
 * lines are configured and enabled for the wait (see platform_sleep.h); every other line is off at the distributor until
 * the enables found are put back. A pending wake line is the board's to judge; the virtual timer carries the wake-after
 * deadline and the board's tick; anything else is acknowledged, and a line the board keeps turning down (1000 times in a
 * row, each within a millisecond) is masked for the rest of the sleep. Nothing armed and no deadline: back at once.
 */
static void
ps_boot_wait(void)
{
	volatile struct platform_sleep_stats *st = &platform_sleep_stats;
	const struct platform_sleep_board *board;
	uint32_t saved[PS_WORDS_MAX] = { 0 }, keep[PS_WORDS_MAX] = { 0 }, pending[PS_WORDS_MAX];
	uint32_t intid = PS_SPURIOUS, reason = PLATFORM_SLEEP_WAKE_NONE, storm_intid = PS_SPURIOUS, storm_count = 0;
	uint64_t start, wake_at, tick_at, tick_ticks, storm_last = 0, hz;
	uint32_t level = ps_deep_max, immediate = 0;
	unsigned words;

	__builtin_arm_wsr("DAIFSet", DAIFSC_ALL);
	if (ps_deep) {
		volatile struct platform_sleep_deep_stats *ds = &platform_sleep_deep_stats;

		ds->osi_set = ds->osi_back = INT32_MIN;
		ds->calls = ds->ok = ds->denied = ds->invalid = ds->other = ds->immediate = 0;
		ds->last_ret = 0;
		ds->depth = PLATFORM_SLEEP_DEPTH_WFI;
		ds->suspend_ticks = ds->wake_at_ticks = 0;
		ps_deep_timed = FALSE;
	}
	board = __atomic_load_n(&ps_board, __ATOMIC_ACQUIRE);
	st->phase = 2;
	words = ((ps_rd32(ps_gicd + GICD_TYPER) & 31) + 1);
	if (words > PS_WORDS_MAX) {
		words = PS_WORDS_MAX;
	}
	for (unsigned w = 1; w < words; w++) {
		saved[w] = ps_rd32(ps_gicd + GICD_ISENABLER(w));
	}
	for (uint32_t i = 0; board != NULL && i < board->wake_spi_count; i++) {
		const uint32_t id = board->wake_spis[i];

		if (id >= 32 && id < 1020 && id / 32 < words) {
			keep[id / 32] |= 1u << (id % 32);
		}
	}
	hz = ps_hz();
	start = ps_counter();
	wake_at = ps_wake_after_s ? start + (uint64_t)ps_wake_after_s * hz : PS_NEVER;
	if (!ps_armed(keep, words) && wake_at == PS_NEVER) {
		st->unarmed = st->unarmed + 1;
		st->last_reason = PLATFORM_SLEEP_WAKE_NONE;
		st->phase = 5;
		return;
	}
	tick_ticks = board != NULL && board->tick != NULL && board->tick_s != 0 ? (uint64_t)board->tick_s * hz : 0;
	tick_at = tick_ticks ? start + tick_ticks : PS_NEVER;

	for (unsigned w = 1; w < words; w++) {
		ps_wr32(ps_gicd + GICD_ICENABLER(w), 0xffffffffu);
	}
	ps_rwp();
	for (uint32_t i = 0; board != NULL && i < board->wake_spi_count; i++) {
		const uint32_t id = board->wake_spis[i];

		if (id >= 32 && id < 1020 && id / 32 < words) {
			ps_spi_config(id);
		}
	}
	if (board != NULL && board->prepare != NULL) {
		board->prepare();
	}
	if (ps_deep) {
		volatile struct platform_sleep_deep_stats *ds = &platform_sleep_deep_stats;

		/* the board's own timed wake (the PMIC RTC alarm) carries wake-after; the EL1 timer is then only its backstop */
		if (ps_deep_timed && ps_wake_after_s != 0) {
			wake_at = start + ((uint64_t)ps_wake_after_s + ps_deep_backstop_s) * hz;
			ds->wake_at_ticks = wake_at;
		}
		/* OS-initiated mode needs every other processor off, as they are here; refused: platform-coordinated mode stays */
		ds->osi_set = ps_deep_osi ? ps_psci(PS_PSCI_SET_SUSPEND_MODE, 1, 0, 0) : INT32_MIN;
	}
	for (unsigned w = 1; w < words; w++) {
		if (keep[w] != 0) {
			ps_wr32(ps_gicd + GICD_ISENABLER(w), keep[w]);
		}
	}
	ps_rwp();
	ps_timer(wake_at < tick_at ? wake_at : tick_at);
	ps_grp1(1);
	st->phase = 3;

	for (;;) {
		if (ps_deep) {
			ps_deep_idle(&level, &immediate, hz);
		} else {
			__asm__ volatile ("dsb sy\n\twfi\n\tisb" ::: "memory");
		}
		intid = (uint32_t)(__builtin_arm_rsr64("ICC_HPPIR1_EL1") & 0xffffff);
		if (intid >= 1020) {
			continue;
		}
		if (intid == PS_VTIMER_PPI) {
			uint32_t source = PS_SPURIOUS;
			uint64_t now;

			/* a wake line pending behind the timer (its PPI outranks the SPIs) is asked about first (ArmCpuSleep.h:97-107) */
			for (unsigned w = 1; w < words && source == PS_SPURIOUS; w++) {
				pending[w] = ps_rd32(ps_gicd + GICD_ISPENDR(w)) & keep[w];
				if (pending[w] != 0) {
					source = w * 32 + (uint32_t)__builtin_ctz(pending[w]);
				}
			}
			if (source != PS_SPURIOUS && board != NULL && board->should_wake != NULL && board->should_wake(source)) {
				intid = source;
				reason = PLATFORM_SLEEP_WAKE_SOURCE;
				break;
			}
			now = ps_counter();
			if (now >= wake_at) {
				ps_timer(PS_NEVER);
				ps_ack();
				reason = PLATFORM_SLEEP_WAKE_TIMER;
				break;
			}
			if (tick_at != PS_NEVER && now >= tick_at) {
				tick_at = now + tick_ticks;
				board->tick();
				st->ticks = st->ticks + 1;
			}
			ps_timer(wake_at < tick_at ? wake_at : tick_at);      /* the line drops */
			ps_ack();
			continue;
		}
		if (board != NULL && board->should_wake != NULL && ps_is_source(board, intid) && board->should_wake(intid)) {
			reason = PLATFORM_SLEEP_WAKE_SOURCE;
			break;
		}
		ps_ack();
		st->spurious = st->spurious + 1;
		{
			const uint64_t now = ps_counter();

			if (storm_count == 0 || intid != storm_intid || now - storm_last > hz / 1000) {
				storm_intid = intid;
				storm_count = 0;
			}
			storm_last = now;
			if (++storm_count < PS_STORM_LIMIT) {
				continue;
			}
			storm_count = 0;
		}
		if (intid >= 32 && intid / 32 < words && (keep[intid / 32] & (1u << (intid % 32)))) {
			keep[intid / 32] &= ~(1u << (intid % 32));
			ps_wr32(ps_gicd + GICD_ICENABLER(intid / 32), 1u << (intid % 32));
			ps_rwp();
			st->masked = st->masked + 1;
			if (ps_armed(keep, words) || wake_at != PS_NEVER) {
				continue;
			}
		}
		reason = PLATFORM_SLEEP_WAKE_STORM;     /* nothing left to wake the system, or a line this wait cannot turn off */
		break;
	}

	st->phase = 4;
	ps_grp1(0);
	ps_timer(PS_NEVER);
	if (ps_deep) {
		volatile struct platform_sleep_deep_stats *ds = &platform_sleep_deep_stats;

		/* back to the mode the running system uses, while the others are still off */
		if (ds->osi_set == 0) {
			ds->osi_back = ps_psci(PS_PSCI_SET_SUSPEND_MODE, 0, 0, 0);
		}
		ds->sleeps = ds->sleeps + 1;
	}
	if (board != NULL && board->restore != NULL) {
		board->restore();
	}
	for (unsigned w = 1; w < words; w++) {
		ps_wr32(ps_gicd + GICD_ICENABLER(w), 0xffffffffu);
	}
	ps_rwp();
	/* a wake line the running system does not use: nothing left pending behind a disabled line */
	for (uint32_t i = 0; board != NULL && i < board->wake_spi_count; i++) {
		const uint32_t id = board->wake_spis[i];

		if (id >= 32 && id < 1020 && id / 32 < words && !(saved[id / 32] & (1u << (id % 32)))) {
			ps_wr32(ps_gicd + GICD_ICPENDR(id / 32), 1u << (id % 32));
		}
	}
	for (unsigned w = 1; w < words; w++) {
		if (saved[w] != 0) {
			ps_wr32(ps_gicd + GICD_ISENABLER(w), saved[w]);
		}
	}
	ps_rwp();
	st->last_intid = intid;
	st->last_reason = reason;
	st->asleep_ticks = ps_counter() - start;
	st->entries = st->entries + 1;
	st->phase = 5;
}

/*
 * arm64_platform_sleep_hook (ArmCpu.cpp:1199-1204 armcpuPlatformSleep): a processor other than the boot one goes off and
 * does not return; the boot processor waits and returns, and ml_arm_sleep resumes it through arm_init_cpu.
 */
void
platform_sleep_hook(boolean_t boot_cpu)
{
	if (!boot_cpu) {
		psci_smp_cpu_off_sleep();
	}
	platform_sleep_stats.phase = 1;
	ps_boot_wait();
}

#else /* !(GENERIC_GIC_V3_IRQ && GENERIC_PSCI_SMP) */

boolean_t
platform_sleep_install(void)
{
	return FALSE;
}

boolean_t
platform_sleep_installed(void)
{
	return FALSE;
}

uint32_t
platform_sleep_wake_after(void)
{
	return 0;
}

int
platform_sleep_register(__unused const struct platform_sleep_board *board)
{
	return 1;
}

void
platform_sleep_deep_config(__unused uint32_t on, __unused uint32_t osi, __unused uint32_t backstop_s, __unused uint32_t max_depth)
{
}

void
platform_sleep_deep_timed_wake(__unused uint32_t armed)
{
}

void
platform_sleep_cpu_resume(__unused boolean_t boot_cpu)
{
}

void
platform_sleep_hook(__unused boolean_t boot_cpu)
{
}

#endif /* GENERIC_GIC_V3_IRQ && GENERIC_PSCI_SMP */
