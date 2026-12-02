/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") temperature sensors as a shared platform layer: seven TSENS
 * controllers, 55 sensors, read only. For the CPU governor (bsd/dev/hakios_iceland_cpu.c, boot-arg icecpu_trips=1), the
 * GPU's DCVS (bsd/dev/hakios_iceland_gpu.c, icegpu_thermal=1) and macOS's thermal pressure level
 * (iokit/Kernel/HakiosIcelandThermalLevel.cpp, thermal-level=1). The register layout that is read, the boot-args that
 * start the layer and why nothing in it writes a register are in bsd/dev/hakios_iceland_tsens.c (PMT1: except, with
 * icetherm_irq=1, the up/low interrupt registers, put back as found).
 */
#ifndef _HAKIOS_ICELAND_TSENS_H_
#define _HAKIOS_ICELAND_TSENS_H_

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The groups: a controller of the seven and the sensors of it that belong to the group. CPU0 / CPU1 are the cores
 * themselves (tsens1 / tsens3, the governor's own); every other group is the rest of the SoC, whose zones the CPU side and
 * the GPU still share thermals with.
 */
enum {
	ICETSENS_CPU0 = 0,      /* tsens1 0-11: cpu-0-0-0 .. cpu-0-5-1 (cpu0-5, two sensors each) */
	ICETSENS_CPU1,          /* tsens3 0-3: cpu-1-0-0 .. cpu-1-1-1 (cpu6-7) */
	ICETSENS_LLC0,          /* tsens0 0-1: cpullc-0-0/1, cluster 0's cache */
	ICETSENS_QMX0,          /* tsens0 2-4: qmx-0-0..2 */
	ICETSENS_LLC1,          /* tsens2 0-1: cpullc-1-0/1 */
	ICETSENS_QMX1,          /* tsens2 2-6: qmx-1-0..4 */
	ICETSENS_NSP,           /* tsens4 0-7: nsphvx-0..3, nsphmx-0..3 */
	ICETSENS_GPU,           /* tsens5 0-10: gpuss-0..10 */
	ICETSENS_DDR,           /* tsens5 11: ddr */
	ICETSENS_MODEM,         /* tsens6 0-3: mdmss-0..3 */
	ICETSENS_CAMERA,        /* tsens6 4-5: camera-0/1 */
	ICETSENS_VIDEO,         /* tsens6 6: video */
	ICETSENS_GROUPS
};

/* once, from hakios_iceland_cpu_init: a thread that maps the pages 2 s later (nothing at all without a boot-arg) */
void hakios_iceland_tsens_init(void);

/* the hottest sensor of the group with a valid reading, in tenths of a degree C; -1000: none, not ready, not mapped */
int32_t hakios_iceland_tsens_group_deci(unsigned group);

/* the hottest sensor of everything but the cores (ICETSENS_LLC0 on), tenths of a degree C; -1000: none */
int32_t hakios_iceland_tsens_soc_deci(void);

/*
 * w5-thermal, boot-arg icethermal=N (1 = the proven set, 2 = that and the CPU governor's icecpu_tstat / icecpu_ceil /
 * icecpu_gears): name's own boot-arg if it is on the line (name=0 turns it off), else 1 when icethermal >= bundle, else 0.
 */
uint32_t hakios_iceland_thermal_arg(const char *name, uint32_t bundle);

/* the hottest valid sensor of all the groups, tenths of a degree C, and (through group) its group index; -1000 and 0: none */
int32_t hakios_iceland_tsens_hottest(unsigned *group);

/* a group's short name, the one tsens_zones' line uses: "cpu0" .. "video"; "?" out of range */
const char *hakios_iceland_tsens_group_name(unsigned group);

/*
 * PMT1, icetherm_irq=1 (bsd/dev/hakios_iceland_tsens.c, the "PMT1" block): the up/low threshold interrupts behind the CPU
 * governor's long rest. _wanted: the word is on the line. _step(quiet), from the governor's thread after each tick: true when
 * the next tick may be the long rest (live, the windows armed, nothing near the top). _wait: that rest (true: ended by a
 * threshold crossed or a kick). _kick: end it now (any thread). _stop: the run's end, every register back as found.
 */
bool hakios_iceland_tsens_irq_wanted(void);
bool hakios_iceland_tsens_irq_step(bool quiet);
bool hakios_iceland_tsens_irq_wait(void);
void hakios_iceland_tsens_irq_kick(void);
void hakios_iceland_tsens_irq_stop(void);

#ifdef __cplusplus
}
#endif

#endif /* _HAKIOS_ICELAND_TSENS_H_ */
