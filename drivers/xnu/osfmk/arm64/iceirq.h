/*
 * iceirq.h -- IRQA I7 (01 Dec 2026): one helper for every driver that turns a polling loop into an interrupt-driven wait,
 * on this kernel's own GIC driver (osfmk/arm64/gic_v3_irq.c: I1 routes every line to CPU0, I2 shares level lines).
 *
 * A port of piano's PianoIrq.h (UniXNU-piano 5ba8df86 package/common/PianoIrq.h: StormGuard :143-162, MissGuard :164-177,
 * the Waiter :278-305, SpiLine :307-352, tlmm::Pin :497-530; docs/power-irq.md; SPDX-License-Identifier:
 * BSD-2-Clause-Patent, Copyright the UniXNU-piano authors; ported with attribution, written in this kernel's C terms), with
 * the line sharing of UniXNU ArmCpu (ArmCpu.cpp:1329-1353, BSD-2-Clause-Patent).
 *
 * THIS IS A STABLE API: the conversion lanes (Wi-Fi, USB, Bluetooth, touch, PMIC / buttons, thermal, GPU, video, and DSP1's
 * IPCC demux) code against it. Add to it; do not change what is here. ICEIRQ_API_VERSION counts additions.
 *
 * ---- The model
 * A driver thread that polled `for (;;) { work(); IOSleep(n); }` becomes
 *
 *     static iceirq_t *irq;                                  // NULL: no interrupt (word off, refused, not attached)
 *     static bool primary(void *ctx) {                       // interrupt context, interrupts off, before the EOI
 *         if (!my_device_pending(ctx)) return false;         //   not ours: nothing touched (counted "empty")
 *         my_device_mask_or_ack(ctx);                        //   quiet the source (prefer the device's own mask)
 *         return true;                                       //   ours: the waiter is kicked by iceirq
 *     }
 *     if (iceirq_wanted("icefoo_irq")) irq = iceirq_attach("icefoo", 165, ICEIRQ_LEVEL, primary, sc);
 *     for (;;) {
 *         work();                                            // drain, then unmask the device source
 *         if (iceirq_polling(irq)) { IOSleep(n); continue; } // the old loop, exactly (word off, storm, dead)
 *         if (!iceirq_wait(irq, 100, 12))                    // a backstop timeout while the interrupt is live
 *             iceirq_note_pending(irq, my_device_pending(sc));   // feeds the miss guard
 *     }
 *
 * ---- Rules
 * - Thread context for attach, detach, child, wait, note_pending and the TLMM / SPMI attaches. kick, mask, unmask and polling
 *   may be called from any context, the primary interrupt handler included.
 * - The handler runs in primary interrupt context on CPU0 (I1), with interrupts off, BEFORE the GIC end of interrupt
 *   (gic_v3_irq.c gic_irq_handler). It must quiet a level source (device-side mask or acknowledge) or return false having
 *   touched nothing. It may run before iceirq_attach returns. It must not block, allocate, print or take a lock that thread
 *   code holds with interrupts on (redwood_spmi_lock is a spin lock: no SPMI transaction in a handler).
 * - Returning true counts an interrupt ("irq"), resets the miss guard and kicks the client's waiter. false counts "empty".
 * - Prefer the device's own mask to iceirq_mask on a GIC line: every GICD access traps to Gunyah (gic_v3_irq.c:136-143).
 * - Acknowledge in this order: clear the device status, then re-check the source, then unmask (a source that re-asserted
 *   between the read and the clear is otherwise lost; every latch here holds an edge that came while masked).
 * - One waiter thread per iceirq_t. A kick that came since the last wait returned makes the next wait return true at once
 *   (no lost wakeup between "nothing to do" and the wait).
 * - Every iceirq_* call accepts NULL: wait(NULL) sleeps the timeout, polling(NULL) is true, the others do nothing. A driver
 *   whose word is off, or whose attach was refused, runs the same code with irq == NULL.
 *
 * ---- Guards (piano's numbers)
 * - Storm guard, per GIC line: more than 2000 entries that no client claimed within 100 ms mask the line at the GIC for good
 *   (gic_v3_spi_mask), every client on it is kicked and from then on iceirq_polling() is true: the drivers fall back to
 *   polling. Said once: "iceirq: <name>: STORM: ...".
 * - Miss guard, per client: iceirq_note_pending(irq, true) after a wait that timed out with the line unmasked while the
 *   source was pending is a miss; 3 in a row (a delivered interrupt, or a timeout with the source not pending, ends the run)
 *   mark the client dead: its share of the line is masked, iceirq_polling() is true for good, said once.
 *
 * ---- Words and lines
 * - Per driver: <drv>_irq=1 turns its interrupt on, default 0 (iceirq_wanted("<drv>_irq")). The infrastructure itself is
 *   inert until a driver attaches: no mapping, no register access, no thread call.
 * - iceirq_log=<s> (default 60, 0 none): one line per client per period, the counts of that period:
 *       iceirq: <name>: irq N, kicks N, empty N, timeouts N, mode irq|poll
 *   (irq: interrupts delivered to it; kicks: wakes, thread-side ones included; empty: entries of its line nobody claimed;
 *   timeouts: waits that ended by their timeout.)
 *
 * ---- Dispatchers (one GIC line, many sources)
 * A dispatcher attaches the line and gives each source a child (iceirq_child): a child has its own waiter, miss guard and
 * stats line, follows its parent's storm state, and is masked / unmasked through the callback its dispatcher gives. The
 * parent's handler kicks the children whose source it found (iceirq_kick from interrupt context counts as their interrupt).
 * Built here: I3 the TLMM summary (INTID 240) and I5 the SPMI arbiter bus 0 (INTID 778). DSP1's IPCC demux (INTID 278) fits
 * the same shape: iceirq_attach("ipcc", 278, ICEIRQ_LEVEL, drain_recv_id, ...) and one child per (client, signal).
 *
 * Not on other boards: without GENERIC_GIC_V3_IRQ every attach returns NULL (and the TLMM / SPMI attaches refuse anywhere but
 * the Pad: QEMU's virt has neither).
 */
#ifndef _ARM64_ICEIRQ_H_
#define _ARM64_ICEIRQ_H_

#include <stdint.h>
#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ICEIRQ_API_VERSION      1

/* iceirq_attach flags */
#define ICEIRQ_LEVEL            0x01u   /* level-high at the GIC (the default when neither is given) */
#define ICEIRQ_EDGE             0x02u   /* rising edge at the GIC (a PDC edge arrives as one); never with ICEIRQ_SHARED */
#define ICEIRQ_SHARED           0x04u   /* the line may carry other clients (level only; each is called, I2) */
#define ICEIRQ_MASKED           0x08u   /* this client starts masked (sheng VideoProbe.cpp:652-656: unmasked at power-on) */

/* iceirq_tlmm_attach triggers (TLMM INTR_CFG detection and polarity; the summary line itself is level-high) */
#define ICEIRQ_EDGE_RISING      0x10u
#define ICEIRQ_EDGE_FALLING     0x20u
#define ICEIRQ_EDGE_BOTH        0x30u
#define ICEIRQ_LEVEL_HIGH       0x40u
#define ICEIRQ_LEVEL_LOW        0x50u

typedef struct iceirq iceirq_t;
typedef bool (*iceirq_handler_t)(void *ctx);   /* primary interrupt context; true: it was ours */

/*
 * Take GIC INTID `intid` (32..1019; SPI n is INTID n + 32) for `handler(ctx)`. NAME (up to 23 characters) names the
 * client in its lines. An exclusive line has one client; ICEIRQ_SHARED clients of one level line are all called. Returns
 * NULL when refused (said once by printf: taken, edge with shared, beyond the distributor, not a GIC board).
 */
iceirq_t *iceirq_attach(const char *name, uint32_t intid, uint32_t flags, iceirq_handler_t handler, void *ctx);
/* Give it back: the handler is not called any more when this returns; the GIC line goes with its last client. */
void iceirq_detach(iceirq_t *irq);

/* This client's share of the line masked / unmasked: the GIC line is masked while every client on it asks masked, or the
 * storm guard tripped. On a child: the dispatcher's own (device-side) mask. unmask does nothing once the client is dead. */
void iceirq_mask(iceirq_t *irq);
void iceirq_unmask(iceirq_t *irq);

/* Thread side: sleep until kicked or timeout_ms (0: no timeout), with leeway_ms of timer coalescing (0: none; piano's
 * rule is 1/8 from 20 ms up). true = kicked (also by a kick before the call, since the last return), false = timeout. */
bool iceirq_wait(iceirq_t *irq, uint32_t timeout_ms, uint32_t leeway_ms);
/* Wake the waiter. Any context; from interrupt context it counts as an interrupt delivered to this client. */
void iceirq_kick(iceirq_t *irq);
/* true once the storm or the miss guard has fallen back to polling (for good), and for NULL. */
bool iceirq_polling(iceirq_t *irq);
/* After a wait that timed out: was the source pending? Three times true in a row: the client is dead (polls for good). */
void iceirq_note_pending(iceirq_t *irq, bool pending_at_timeout);
/* The per-driver boot word, <drv>_irq=1 by convention: its value != 0 (absent: false). */
bool iceirq_wanted(const char *word);

/* ---- for dispatchers (I3, I5, DSP1's IPCC demux) */
/* A source of PARENT's line: no GIC line of its own; MASK(ctx, masked) is its device-side mask (NULL: none). */
iceirq_t *iceirq_child(iceirq_t *parent, const char *name, void (*mask)(void *ctx, bool masked), void *ctx);
/* The ctx given to iceirq_child (for the dispatcher's own calls on a child). */
void *iceirq_child_ctx(iceirq_t *child);

/* ---- I3: TLMM pins on the summary line, INTID 240 (SPI 208), owned by one dispatcher ("icetlmm"; iceirq_tlmm.c)
 * PIN 0..217, not a reserved one (<36 8> <74 1> <119 2> <144 4>). Its INTR_CFG is set to TRIGGER, raw status on, target 3
 * (the application processor: bits 10:8, the kaanapali layout -- not SM8550's 7:5), wakeup enable (bit 7, the PDC route) off,
 * enable off: the returned child is MASKED; iceirq_unmask arms it (enable on). When the pin fires, the dispatcher masks it
 * (enable off: device-side), calls HANDLER(ctx) if not NULL (interrupt context) and kicks the child. The driver then
 * iceirq_tlmm_ack()s, re-checks its device and unmasks. The first attach reads every usable pin's INTR_CFG and refuses for
 * the whole boot when a pin it does not own is enabled to the application processor (it would hold the line up). Each
 * pin's write is read back; a mismatch puts the pin back as found and refuses. No detach: iceirq_mask leaves the pin latched
 * and not enabled (the polled state). Not on QEMU. */
iceirq_t *iceirq_tlmm_attach(const char *name, uint32_t pin, uint32_t trigger, iceirq_handler_t handler, void *ctx);
bool iceirq_tlmm_latched(iceirq_t *pin);       /* INTR_STATUS bit 0 */
void iceirq_tlmm_ack(iceirq_t *pin);           /* INTR_STATUS <- 0 */

/* ---- I5: PMIC peripherals on the SPMI arbiter's bus 0 summary, INTID 778 (PDC pin 1, SPI 746), one dispatcher ("icespmi0";
 * iceirq_spmi.c). BUS 0 only (bus 1 is PDC 3, INTID 780: refused for now). SID / PERIPH name the peripheral (PPID = SID << 8 |
 * PERIPH); its APID must be owned by EE 0. The child is MASKED (the APID's arbiter ACC_ENABLE 0); iceirq_unmask sets
 * ACC_ENABLE 1 and, the first time, enables PDC pin 1 (level high; read back, refused and put back otherwise). The handler,
 * in interrupt context, reads the APID's arbiter IRQ_STATUS, clears it (IRQ_CLEAR: arbiter MMIO only), keeps the bits for
 * iceirq_spmi_status, calls HANDLER(ctx) if not NULL and kicks the child; an APID nobody attached has its arbiter status
 * cleared only (never read). NO PMIC (SPMI) transaction happens in interrupt context: the PMIC's own LATCHED_CLR / EN_SET /
 * SET_TYPE / POLARITY are the driver's, in thread context, under redwood_spmi_lock (a spin lock; hakios_iceland_buttons.c's
 * forms). Nothing here enables a PMIC interrupt. After a platform sleep re-read the PMIC's latched status (the sleep path
 * may have cleared the arbiter's). Not on QEMU. */
iceirq_t *iceirq_spmi_attach(const char *name, uint32_t bus, uint32_t sid, uint32_t periph, iceirq_handler_t handler, void *ctx);
uint32_t iceirq_spmi_status(iceirq_t *periph);  /* the arbiter status bits gathered since the last call (taken) */
uint32_t iceirq_spmi_apid(iceirq_t *periph);    /* its APID (0xffffffff: none) */

/* ---- icegap (hakios_icegap.c, test word icegap=1): a read-only look at gic_v3_irq.c's S16-K7 census counters (iceirq_cpucount, on
 * by default: the cell per (attached line, core) and per core the timer / signal / stop / SPI / unhandled counts). No counter is
 * added: the interrupt path is unchanged. SNAP copies CORE's counts and every line's count on CORE and on all cores (false: the
 * census is off); SAY prints "iceirq: census: gap #N ..." with the deltas B - A, only the lines that moved. */
#define ICEIRQ_CENSUS_LINES     48      /* = gic_v3_irq.c GIC_SPI_MOST */
#define ICEIRQ_CENSUS_KINDS     5       /* timer, signal, stop, spi, unhandled */
struct iceirq_census {
	uint64_t kind[ICEIRQ_CENSUS_KINDS];
	uint64_t line_core[ICEIRQ_CENSUS_LINES];
	uint64_t line_all[ICEIRQ_CENSUS_LINES];
	uint32_t intid[ICEIRQ_CENSUS_LINES];
};
bool iceirq_census_snap(struct iceirq_census *s, uint32_t core);
void iceirq_census_say(const struct iceirq_census *a, const struct iceirq_census *b, uint32_t core, uint32_t gap);

#ifdef __cplusplus
}
#endif

#endif /* _ARM64_ICEIRQ_H_ */
