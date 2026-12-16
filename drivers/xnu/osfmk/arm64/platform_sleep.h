/*
 * Platform sleep (suspend to idle) for boards without Apple's sleep hardware: boot-arg platform-sleep=1, off by default.
 *
 * Sheng's way, ported: UniXNU-sheng #127 (merged 2061710, feature commit 927a458) patches/xnu-12377/sheng-platform-sleep.patch
 * (the hook in ml_arm_sleep, the bounded resume-signal wait, the sleep-disabled lift) and UniXNU ArmCpu #7 (4b81740, plus the
 * GIC single-access fix a2c5dd3) ArmCpuSleep.h / ArmCpu.cpp sleepBootWait, read at research/refs/armcpu-2026-11-17 (73c2360)
 * ArmCpuSleep.h:1-124 and ArmCpu.cpp:1039-1233 (BSD-2-Clause-Patent; written here in this port's terms). The CPU driver
 * here is GenericARMCPU (iokit/Kernel/GenericARMPE.cpp), not ArmCpu, so this file is ArmCpu's sleep half for it.
 *
 * The boot processor waits with interrupts masked while the other processors are off (PSCI CPU_OFF); only the board's wake
 * lines are enabled at the distributor; a pending one is a wake when the board says so (should_wake), and the wake-after
 * timer (platform-sleep-wake-after=<s>) and the board's tick (the watchdog) share the EL1 virtual timer as an absolute
 * CNTV_CVAL. The boot processor then resumes through arm_init_cpu, the others come back through CPU_ON.
 */
#ifndef _ARM64_PLATFORM_SLEEP_H_
#define _ARM64_PLATFORM_SLEEP_H_

#include <stdint.h>
#include <mach/boolean.h>
#include <sys/cdefs.h>

__BEGIN_DECLS

/*
 * ArmCpuSleep.h's armcpu_sleep_board, the same layout (56 bytes). One difference: the board's wake lines need not be
 * enabled while the system runs (our power key is polled then, hakios_iceland_buttons.c), so the wait configures and
 * enables them itself (level, Group 1, routed to the boot processor) and puts the distributor back as it found it;
 * ArmCpu keeps only those of them that were already enabled (armcpu_sleep_keep).
 */
struct platform_sleep_board {
	void            (*prepare)(void);
	int             (*should_wake)(uint32_t intid);
	void            (*restore)(void);
	const uint32_t  *wake_spis;
	uint32_t        wake_spi_count;
	void            (*tick)(void);
	uint32_t        tick_s;
};

/* ArmCpuSleep.h's armcpu_sleep_stats (48 bytes); phase 1 in the hook, 2 the others off, 3 waiting, 4 woken, 5 restored */
struct platform_sleep_stats {
	uint32_t phase, entries, spurious, last_intid, last_reason, cpu_off_failures;
	uint64_t asleep_ticks;
	uint32_t masked, ticks, unarmed;
};

/* ArmCpuSleep.h armcpu_wake_reason */
#define PLATFORM_SLEEP_WAKE_NONE        0u
#define PLATFORM_SLEEP_WAKE_SOURCE      1u
#define PLATFORM_SLEEP_WAKE_TIMER       2u
#define PLATFORM_SLEEP_WAKE_STORM       3u

extern volatile struct platform_sleep_stats platform_sleep_stats;

/*
 * Deeper sleep (boot-arg icesleep_deep=1, off by default; needs platform-sleep=1; IcelandSleep.cpp turns it on after the
 * board registers). The boot processor, with the others off, waits in PSCI CPU_SUSPEND at the SoC's system idle state
 * instead of a bare WFI (Gunyah only reaches the firmware through a vCPU's own CPU_SUSPEND), so the firmware may collapse the
 * CPU subsystem and let the RPMh take CX and DDR down. States: kaanapali.dtsi (owner's Linux a2e1ea44d3c3, facts only)
 * domain-sleep-0 0x0200c354 (system), cluster-sleep-0 0x01000054, cpu-sleep-0 0x00000004 (retention). Method: UniXNU piano
 * 0061/0062 and ArmCpu psci idle (APSL-2.0 / BSD-2-Clause-Patent; written here, values ours).
 */
#define PLATFORM_SLEEP_STATE_SYSTEM     0x0200c354u
#define PLATFORM_SLEEP_STATE_CLUSTER    0x01000054u
#define PLATFORM_SLEEP_STATE_CORE       0x00000004u
/* deepest state the boot processor's CPU_SUSPEND was accepted for during one sleep */
#define PLATFORM_SLEEP_DEPTH_WFI        0u
#define PLATFORM_SLEEP_DEPTH_CORE       1u
#define PLATFORM_SLEEP_DEPTH_CLUSTER    2u
#define PLATFORM_SLEEP_DEPTH_SYSTEM     3u

struct platform_sleep_deep_stats {
	int32_t         osi_set, osi_back;      /* PSCI SET_SUSPEND_MODE(1) before / (0) after the wait; INT32_MIN: not tried */
	uint32_t        calls, ok, denied, invalid, other, immediate;   /* CPU_SUSPEND calls and what they returned (this sleep) */
	int32_t         last_ret;
	uint32_t        depth, sleeps;          /* PLATFORM_SLEEP_DEPTH_*, deepest accepted this sleep; deep sleeps so far */
	uint64_t        suspend_ticks;          /* counter ticks spent inside CPU_SUSPEND (this sleep) */
	uint64_t        wake_at_ticks;          /* the timer backstop's absolute deadline for this sleep, 0 none */
};
extern volatile struct platform_sleep_deep_stats platform_sleep_deep_stats;

/* the board, after platform_sleep_register(): on = 1 turns the CPU_SUSPEND wait on (SMC conduit only); osi = 0 keeps the
 * firmware's platform-coordinated mode; max_depth: the deepest PLATFORM_SLEEP_DEPTH_* tried (1..3), for a staged test; backstop_s: seconds after wake-after at which the timer wakes the system when the
 * board's own timed wake (the PMIC RTC alarm) did not */
void            platform_sleep_deep_config(uint32_t on, uint32_t osi, uint32_t backstop_s, uint32_t max_depth);
/* the board's prepare(): 1 when its own timed wake is armed for wake-after, so the EL1 timer is only the backstop */
void            platform_sleep_deep_timed_wake(uint32_t armed);

/* GenericARMCPUsRegistered (the CPU count settled, the PSCI conduit read): installs the hook with platform-sleep=1. */
boolean_t       platform_sleep_install(void);
boolean_t       platform_sleep_installed(void);
uint32_t        platform_sleep_wake_after(void);
/* The board's wake sources (0: taken; 1: platform sleep is off), as armcpu_sleep_register. */
int             platform_sleep_register(const struct platform_sleep_board *board);
/* GenericARMCPU::initCPU(false), on the processor itself: its GIC CPU interface (and redistributor) back after a sleep. */
void            platform_sleep_cpu_resume(boolean_t boot_cpu);
/* osfmk/arm64/cpu.c's arm64_platform_sleep_hook while installed */
void            platform_sleep_hook(boolean_t boot_cpu);

__END_DECLS

#endif /* _ARM64_PLATFORM_SLEEP_H_ */
