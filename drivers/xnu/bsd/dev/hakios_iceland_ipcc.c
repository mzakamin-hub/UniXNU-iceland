/*
 * The OnePlus Pad 4's (iceland, SM8850 "kaanapali") IPCC doorbells by interrupt: the audio DSP's thread (glink listen, the
 * sound service, the ADSP service) and the battery thread sleep on the IPCC's SPI instead of polling every 1-10 ms.
 * Boot-arg icedsp_irq=1, OFF by default (DSP1, 01 Dec 2026); without it nothing here is touched and both threads poll as
 * before.
 *
 * Why. Run nxacall (icecallout=3, runs/auto/results/nxacall/kmsg-all.txt [184.267]...): two kernel threads wake 820-870 times a
 * second on an idle screen with their own wait timeouts, and two more about 90: the DSP thread's 1 ms sound-service pass
 * (bsd/dev/hakios_iceland_adsp.c snd_service's sleep_ms(1)) and 2 ms GLINK pass (glink_listen, svc_life), and the battery
 * thread's 10 ms wait_pumping (bsd/dev/hakios_iceland_battery.c). Every message of either remote comes with an IPCC doorbell.
 *
 * The reference (sheng first): UniXNU-sheng main 9a69dc2 package/AdspProbe.cpp:57 (kSpiIpcc), :120-131 ipccIrq (RECV_ID read
 * until none, each one written to RECV_CLEAR, the thread's event bits set: LPASS SMP2P, LPASS GLINK_QMP, AOP GLINK_QMP),
 * :143-151 waitEvents (assert_wait_timeout, the bits read again before the block), :471-487 attachIrqs (the SPI attached
 * level, then RECV_ENABLE for those three ids), :639 the thread sleeping with nothing pending; elden (unixnu-elden 373d3ce
 * drivers/battery/EldenBattery24B156/pmic/AdspProbe24B156.cpp:151-163 and :576-594): the same. Both SPDX
 * BSD-2-Clause-Patent; ported here with attribution, the code our own. The guards follow piano (lenzhang/UniXNU-xiaomipad8pro
 * 5ba8df8 docs/power-irq.md 2.x, 7: SpiLine's storm guard -- more than 2000 entries in 100 ms disable the line and everyone
 * polls -- and MissGuard -- a timed-out wait while the latch shows work is a miss, three in a row and the client polls for
 * good).
 *
 * Kaanapali facts (linux a2e1ea44d3c3, GPL-2.0: facts only): kaanapali.dtsi:1838-1847 mailbox@1106000 "qcom,kaanapali-ipcc",
 * interrupts GIC_SPI 246 IRQ_TYPE_LEVEL_HIGH (INTID 278); drivers/mailbox/qcom-ipcc.c:18-30 SEND_ID 0x0c, RECV_ID 0x10,
 * RECV_SIGNAL_ENABLE 0x14, _DISABLE 0x18, _CLEAR 0x1c, an id = client << 16 | signal, all ones = none pending;
 * dt-bindings/mailbox/qcom-ipcc.h: LPASS 3, AOP 0, SOCCP 13 (kaanapali.dtsi's remoteproc_soccp glink-edge), signals GLINK_QMP 0,
 * SMP2P 2. (iokit/Native/IcelandSleep/IcelandSleep.cpp already uses the same line, polled, only while asleep.)
 *
 * What it does (icedsp_irq=1, from the DSP's thread, bound to the last CPU, before the DSP starts):
 *  - IPCC mapped; the four ids LPASS GLINK (3/0), LPASS SMP2P (3/2), AOP QMP (0/0), SOCCP GLINK (13/0) cleared, the SPI
 *    attached level-triggered (routed to CPU0 under IRQA I1; kit2-all) (osfmk/arm64/gic_v3_irq.c gic_v3_spi_attach, as the GPU's SPI 300 and the UFS's
 *    SPI 265), then the four ids enabled at the IPCC;
 *  - the handler (interrupt context, no lock, no print): RECV_ID read until none (32 at most), each id cleared, counted, and
 *    the DSP thread's event (LPASS, AOP) or the battery thread's (SOCCP) set and woken;
 *  - the DSP thread, when its loop has nothing time-critical (hakios_iceland_ipcc_dsp_wait's idle), sleeps on its event with
 *    a safety timeout (100 ms) instead of 1-2 ms; busy passes (a stream playing, a start-up
 *    step under way) poll exactly as before. The battery thread's 5 s waits sleep on its event (1 s safety timeout);
 *  - storm guard: more than 2000 entries within 100 ms mask the SPI, both threads poll again;
 *  - miss guard: a timed-out wait with data waiting in that remote's GLINK FIFO is a miss; 3 in a row (an interrupt in
 *    between resets the count) and both threads poll again ("FELL BACK");
 *  - a line every 10 s: the interrupts by id, each thread's wakes (interrupt, kick, timeout, busy / polled), misses, falls;
 *  - the run's end (hakios_iceland_adsp_stop / _quiesce): the four ids disabled and cleared at the IPCC, the SPI given back.
 * Not on QEMU (PSCI over hvc: there is no IPCC). __DATA: one pointer and one word; the state is from the heap.
 */
#include <kern/clock.h>
#include <kern/cpu_number.h>
#include <kern/kalloc.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>

extern uint32_t psci_smp_hvc;          /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_detach(uint32_t intid);

bool hakios_iceland_ipcc_start(void);
void hakios_iceland_ipcc_dsp_wait(uint32_t poll_ms, bool idle, bool (*pending)(void));
void hakios_iceland_ipcc_dsp_kick(void);
bool hakios_iceland_ipcc_batt_live(void);
void hakios_iceland_ipcc_batt_wait(uint32_t ms, bool (*pending)(void));
void hakios_iceland_ipcc_off(bool quiet);

#define I_PHYS          0x01106000UL
#define I_INTID         (32u + 246u)            /* GIC SPI 246, level high */
#define I_RECV_ID       0x10u
#define I_ENABLE        0x14u
#define I_DISABLE       0x18u
#define I_CLEAR         0x1cu
#define I_NONE          0xffffffffu
#define I_ID(c, s)      ((uint32_t)(c) << 16 | (uint32_t)(s))
#define SIG_GLINK       I_ID(3, 0)              /* LPASS GLINK_QMP */
#define SIG_SMP2P       I_ID(3, 2)              /* LPASS SMP2P */
#define SIG_AOP         I_ID(0, 0)              /* AOP GLINK_QMP */
#define SIG_SOCCP       I_ID(13, 0)             /* SOCCP GLINK_QMP */
#define EV_IRQ          1u
#define EV_KICK         2u
#define EV_OFF          4u
#define STORM_MOST      2000u
#define MISS_MOST       3u

struct ipcc_count {
	uint32_t entries, empty, glink, smp2p, aop, soccp, other;
	uint32_t d_irq, d_kick, d_timeout, d_busy, b_irq, b_timeout, b_busy, misses;
};

struct ipcc_st {
	vm_offset_t io;
	volatile uint32_t live;                 /* 1: the threads sleep on the line */
	volatile uint32_t off;                  /* the run's end has given it back */
	volatile uint32_t dsp_bits, batt_bits;  /* the threads' events (EV_*) */
	uint32_t idle_ms;
	const char *volatile why;               /* why it polls again */
	uint64_t win_abs, line_abs;             /* 100 ms, 10 s in absolute time */
	volatile uint64_t win_at, next_line;
	volatile uint32_t win_n;
	uint32_t d_miss_run, b_miss_run;
	uint64_t dsp_tid, batt_tid;
	volatile struct ipcc_count n;           /* since the start */
	struct ipcc_count last;                 /* at the last line */
	uint32_t lines;
};

static struct ipcc_st *volatile ist;
static volatile uint32_t ipcc_once;

static inline uint32_t
i_rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
i_wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
}

static inline void
i_settle(void)
{
	__asm__ volatile ("dsb sy" ::: "memory");
}

static const uint32_t i_ids[4] = { SIG_GLINK, SIG_SMP2P, SIG_AOP, SIG_SOCCP };

static void
i_wake(volatile uint32_t *bits, uint32_t ev)
{
	__atomic_fetch_or(bits, ev, __ATOMIC_RELEASE);
	thread_wakeup((event_t)bits);
}

/* back to polling, for good (a storm, three misses); interrupt or thread context */
static void
i_fall(struct ipcc_st *s, const char *why)
{
	if (!__sync_bool_compare_and_swap(&s->live, 1, 0)) {
		return;
	}
	s->why = why;
	gic_v3_spi_mask(I_INTID);
	i_wake(&s->dsp_bits, EV_OFF);
	i_wake(&s->batt_bits, EV_OFF);
}

/* SPI 246, interrupt context: O(1) but the 32 ids at most, no lock, no print */
static void
ipcc_irq(void *context, __unused uint32_t intid)
{
	struct ipcc_st *s = context;
	const uint64_t now = mach_absolute_time();
	uint32_t got = 0;
	bool dsp = false, batt = false;

	s->n.entries++;
	if (now - s->win_at > s->win_abs) {
		s->win_at = now;
		s->win_n = 0;
	}
	if (++s->win_n > STORM_MOST) {
		i_fall(s, "STORM: more than 2000 entries in 100 ms (SPI 246 masked)");
		return;
	}
	for (unsigned k = 0; k < 32; k++) {
		const uint32_t id = i_rd(s->io + I_RECV_ID);

		if (id == I_NONE) {
			break;
		}
		i_wr(s->io + I_CLEAR, id);
		got++;
		switch (id) {
		case SIG_GLINK:
			s->n.glink++;
			dsp = true;
			break;
		case SIG_SMP2P:
			s->n.smp2p++;
			dsp = true;
			break;
		case SIG_AOP:
			s->n.aop++;
			dsp = true;
			break;
		case SIG_SOCCP:
			s->n.soccp++;
			batt = true;
			break;
		default:
			s->n.other++;
			break;
		}
	}
	i_settle();                     /* the clears reach the IPCC before the GIC's end of interrupt */
	if (got == 0) {
		s->n.empty++;
	}
	if (dsp) {
		i_wake(&s->dsp_bits, EV_IRQ);
	}
	if (batt) {
		i_wake(&s->batt_bits, EV_IRQ);
	}
}

/* sheng AdspProbe.cpp:143-151 waitEvents: the bits, else a sleep of up to ms; returns the bits (0: the time ran out) */
static uint32_t
i_wait(volatile uint32_t *bits, uint32_t ms)
{
	uint32_t b = __atomic_exchange_n(bits, 0, __ATOMIC_ACQ_REL);

	if (b != 0) {
		return b;
	}
	assert_wait_timeout((event_t)bits, THREAD_UNINT, ms, NSEC_PER_MSEC);
	b = __atomic_exchange_n(bits, 0, __ATOMIC_ACQ_REL);
	if (b != 0) {
		clear_wait(current_thread(), THREAD_AWAKENED);
		return b;
	}
	(void)thread_block(THREAD_CONTINUE_NULL);
	return __atomic_exchange_n(bits, 0, __ATOMIC_ACQ_REL);
}

static uint32_t
i_us(uint64_t abs)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(abs, &ns);
	return ns / 1000 > UINT32_MAX ? UINT32_MAX : (uint32_t)(ns / 1000);
}

/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)
/* the 10 s line, said by whichever thread passes first (one per window) */
static void
i_line(struct ipcc_st *s)
{
	const uint64_t now = mach_absolute_time(), next = s->next_line;
	struct ipcc_count c, d;

	if (now < next || !__sync_bool_compare_and_swap(&s->next_line, next, now + s->line_abs)) {
		return;
	}
	c = *(const struct ipcc_count *)(uintptr_t)&s->n;
	d.entries = c.entries - s->last.entries;
	d.empty = c.empty - s->last.empty;
	d.glink = c.glink - s->last.glink;
	d.smp2p = c.smp2p - s->last.smp2p;
	d.aop = c.aop - s->last.aop;
	d.soccp = c.soccp - s->last.soccp;
	d.other = c.other - s->last.other;
	d.d_irq = c.d_irq - s->last.d_irq;
	d.d_kick = c.d_kick - s->last.d_kick;
	d.d_timeout = c.d_timeout - s->last.d_timeout;
	d.d_busy = c.d_busy - s->last.d_busy;
	d.b_irq = c.b_irq - s->last.b_irq;
	d.b_timeout = c.b_timeout - s->last.b_timeout;
	d.b_busy = c.b_busy - s->last.b_busy;
	d.misses = c.misses - s->last.misses;
	s->last = c;
	s->lines++;
	icequiet_stat(printf, "iceipcc: %u s: irq %u (lpass glink %u, smp2p %u, aop %u, soccp %u, other %u, empty %u); dsp wakes %u (irq %u, "
	    "kick %u, timeout %u, busy %u); batt wakes %u (irq %u, timeout %u, busy %u); misses %u; fallbacks %u; %s%s\n",
	    i_us(s->line_abs) / 1000000, d.entries, d.glink, d.smp2p, d.aop, d.soccp, d.other, d.empty,
	    d.d_irq + d.d_kick + d.d_timeout + d.d_busy, d.d_irq, d.d_kick, d.d_timeout, d.d_busy, d.b_irq + d.b_timeout + d.b_busy,
	    d.b_irq, d.b_timeout, d.b_busy, d.misses, s->live ? 0u : 1u, s->live ? "on the interrupt" : "FELL BACK to polling: ",
	    s->live ? "" : (s->why != NULL ? s->why : "?"));
}

bool
hakios_iceland_ipcc_start(void)
{
	const uint32_t ms = 100;
	uint32_t on = 0;
	struct ipcc_st *s;
	kern_return_t kr;

	if (!PE_parse_boot_argn("icedsp_irq", &on, sizeof(on)) || on == 0 || !__sync_bool_compare_and_swap(&ipcc_once, 0, 1)) {
		return false;
	}
	if (psci_smp_hvc) {
		printf("iceipcc: icedsp_irq=%u: PSCI is over hvc here: QEMU, not the Pad (no IPCC): polled as before\n", on);
		return false;
	}
	s = kalloc_data(sizeof(*s), Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		printf("iceipcc: icedsp_irq=%u: no memory: polled as before\n", on);
		return false;
	}
	s->io = ml_io_map(I_PHYS, 0x1000);
	if (s->io == 0) {
		printf("iceipcc: icedsp_irq=%u: the IPCC could not be mapped: polled as before\n", on);
		kfree_data(s, sizeof(*s));
		return false;
	}
	s->idle_ms = ms;
	nanoseconds_to_absolutetime(100ull * NSEC_PER_MSEC, &s->win_abs);
	nanoseconds_to_absolutetime(10ull * NSEC_PER_SEC, &s->line_abs);
	s->next_line = mach_absolute_time() + s->line_abs;
	s->dsp_tid = thread_tid(current_thread());
	for (unsigned i = 0; i < 4; i++) {
		i_wr(s->io + I_CLEAR, i_ids[i]);
	}
	i_settle();
	kr = gic_v3_spi_attach(I_INTID, false, ipcc_irq, s);
	if (kr != KERN_SUCCESS) {
		printf("iceipcc: icedsp_irq=%u: SPI 246 (INTID 278) not attached (%d): polled as before\n", on, kr);
		return false;           /* (the mapping and the block stay: a few bytes for the boot) */
	}
	s->live = 1;
	__atomic_store_n(&ist, s, __ATOMIC_RELEASE);
	for (unsigned i = 0; i < 4; i++) {
		i_wr(s->io + I_ENABLE, i_ids[i]);
	}
	i_settle();
	/*
	 * MERGE (kit2-all, 01 Dec): with IRQA I1 (gic_v3_irq.c gic_spi_take) the SPI is routed to the boot processor whichever
	 * core attaches it, so "on cpu N" names the processor it is routed to: 0, unless icegic_route=0 brings back the old rule
	 * (the attaching core, the DSP thread's). The DSP thread itself still runs where hakios_iceland_adsp.c binds it; its
	 * wakeups now cross from CPU0 (thread_wakeup). Exclusive attach kept (INTID 278 has no other attached client; IcelandSleep
	 * only polls it while asleep), the guards are iceirq's numbers (2000 in 100 ms, 3 misses), the word is <drv>_irq.
	 */
	{
		uint32_t route = 1;

		(void)PE_parse_boot_argn("icegic_route", &route, sizeof(route));
		printf("iceipcc: icedsp_irq=%u: IPCC 0x1106000, SPI 246 (INTID 278, level) attached on cpu %d; enabled LPASS GLINK (3/0), "
		    "LPASS SMP2P (3/2), AOP QMP (0/0), SOCCP GLINK (13/0); the DSP thread (tid %llu, cpu %d) and the battery thread sleep "
		    "on it, %u ms safety timeout; storm guard %u in 100 ms, miss guard %u in a row; a line every 10 s\n", on,
		    route != 0 ? 0 : cpu_number(), s->dsp_tid, cpu_number(), ms, STORM_MOST, MISS_MOST);
	}
	return true;
}

/*
 * The DSP thread's pass end: idle (nothing time-critical in its loop) and the line ours: its event or the safety timeout;
 * else the poll as before (exactly the caller's old sleep). pending: data waiting in the DSP's GLINK FIFO (the miss check).
 */
void
hakios_iceland_ipcc_dsp_wait(uint32_t poll_ms, bool idle, bool (*pending)(void))
{
	struct ipcc_st *s = __atomic_load_n(&ist, __ATOMIC_ACQUIRE);
	uint32_t b;

	if (s == NULL) {
		delay_for_interval(poll_ms, NSEC_PER_MSEC);
		return;
	}
	if (!s->live || !idle) {
		s->n.d_busy++;
		delay_for_interval(poll_ms, NSEC_PER_MSEC);
		i_line(s);
		return;
	}
	b = i_wait(&s->dsp_bits, s->idle_ms);
	if (b & EV_IRQ) {
		s->n.d_irq++;
		s->d_miss_run = 0;
	} else if (b != 0) {
		s->n.d_kick++;
	} else {
		s->n.d_timeout++;
		if (pending != NULL && pending()) {
			s->n.misses++;
			if (++s->d_miss_run >= MISS_MOST) {
				i_fall(s, "MISSED: 3 timed-out waits in a row with the DSP's GLINK data waiting (SPI 246 masked)");
			}
		}
	}
	i_line(s);
}

/* the DSP thread woken now (a sound written into the ring, the run's end); nothing without the line */
void
hakios_iceland_ipcc_dsp_kick(void)
{
	struct ipcc_st *s = __atomic_load_n(&ist, __ATOMIC_ACQUIRE);

	if (s != NULL && s->live) {
		i_wake(&s->dsp_bits, EV_KICK);
	}
}

bool
hakios_iceland_ipcc_batt_live(void)
{
	struct ipcc_st *s = __atomic_load_n(&ist, __ATOMIC_ACQUIRE);

	return s != NULL && s->live;
}

/* the battery thread: its event or ms (at most 1000); pending: data waiting in the SoCCP's GLINK FIFO */
void
hakios_iceland_ipcc_batt_wait(uint32_t ms, bool (*pending)(void))
{
	struct ipcc_st *s = __atomic_load_n(&ist, __ATOMIC_ACQUIRE);
	uint32_t b;

	if (s == NULL || !s->live) {
		if (s != NULL) {
			s->n.b_busy++;
		}
		delay_for_interval(ms < 10 ? ms : 10, NSEC_PER_MSEC);
		return;
	}
	if (s->batt_tid == 0) {
		s->batt_tid = thread_tid(current_thread());
		printf("iceipcc: the battery thread (tid %llu) sleeps on the SoCCP's doorbell\n", s->batt_tid);
	}
	b = i_wait(&s->batt_bits, ms > 1000 ? 1000 : ms == 0 ? 1 : ms);
	if (b & EV_IRQ) {
		s->n.b_irq++;
		s->b_miss_run = 0;
	} else if (b == 0) {
		s->n.b_timeout++;
		if (pending != NULL && pending()) {
			s->n.misses++;
			if (++s->b_miss_run >= MISS_MOST) {
				i_fall(s, "MISSED: 3 timed-out waits in a row with the SoCCP's GLINK data waiting (SPI 246 masked)");
			}
		}
	}
	i_line(s);
}

/* the run's end: the ids off and cleared at the IPCC, the SPI given back (quiet: a panic's rules, masked only, no line) */
void
hakios_iceland_ipcc_off(bool quiet)
{
	struct ipcc_st *s = __atomic_load_n(&ist, __ATOMIC_ACQUIRE);

	if (s == NULL || !__sync_bool_compare_and_swap(&s->off, 0, 1)) {
		return;
	}
	s->live = 0;
	if (s->why == NULL) {
		s->why = "the run's end";
	}
	for (unsigned i = 0; i < 4; i++) {
		i_wr(s->io + I_DISABLE, i_ids[i]);
		i_wr(s->io + I_CLEAR, i_ids[i]);
	}
	i_settle();
	if (quiet) {
		gic_v3_spi_mask(I_INTID);
		return;
	}
	gic_v3_spi_detach(I_INTID);
	i_wake(&s->dsp_bits, EV_OFF);
	i_wake(&s->batt_bits, EV_OFF);
	printf("iceipcc: off (the run's end): since the start irq %u (lpass glink %u, smp2p %u, aop %u, soccp %u, other %u, empty "
	    "%u); dsp wakes irq %u kick %u timeout %u busy %u; batt wakes irq %u timeout %u busy %u; misses %u; %u lines\n",
	    s->n.entries, s->n.glink, s->n.smp2p, s->n.aop, s->n.soccp, s->n.other, s->n.empty, s->n.d_irq, s->n.d_kick,
	    s->n.d_timeout, s->n.d_busy, s->n.b_irq, s->n.b_timeout, s->n.b_busy, s->n.misses, s->lines);
}
