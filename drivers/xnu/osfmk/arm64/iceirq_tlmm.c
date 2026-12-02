/*
 * iceirq_tlmm.c -- IRQA I3 (01 Dec 2026): TLMM GPIO interrupts on the summary line, INTID 240 (GIC SPI 208), one
 * dispatcher ("icetlmm") with a child per pin. API and rules: iceirq.h (iceirq_tlmm_attach / _latched / _ack).
 *
 * The shape is piano's tlmm::Pin and its summary handler (UniXNU-piano 5ba8df86 package/common/PianoIrq.h :369-563, the
 * INTR_CFG word :83-112; docs/power-irq.md §2.3; SPDX-License-Identifier: BSD-2-Clause-Patent, Copyright the UniXNU-piano
 * authors; ported with attribution), on our iceirq (I7) and I2's shared line instead of piano's OSData table. Sheng's
 * TouchProbe.cpp:712-736 shares the same line but with the SM8550's target bits 7:5: NOT this SoC's.
 *
 * The kaanapali facts (the owner's mainline Linux a2e1ea44 / aoss b8ff7111, GPL, facts only, nothing copied):
 *   TLMM 0x0f100000 (kaanapali.dtsi tlmm reg), 218 GPIOs (pinctrl-kaanapali.c:1762 ngpios), 0x1000 per GPIO (REG_SIZE :12):
 *   CTL +0, IO +4, INTR_CFG +8, INTR_STATUS +0xc (:33-36). INTR_CFG: enable bit 0, polarity 1, detection 3:2 (width 2:
 *   0 level, 1 rising, 2 falling, 3 both; polarity 1 for every edge mode and level-high), raw status 4 (latch while not
 *   enabled), wakeup present 6 (read only), wakeup enable 7 (the PDC route), target 10:8 with 3 = the application
 *   processor (kpss) (:45-54: intr_target_bit 8, intr_target_kpss_val 3; pinctrl-msm.c:1100-1120 the 3-bit mask).
 *   INTR_STATUS bit 0, cleared by writing 0 (intr_ack_high unset). The summary is kaanapali.dtsi :5276 (SPI 208, level).
 *   gpio-reserved-ranges <36 8>, <74 1>, <119 2>, <144 4> (kaanapali-oneplus-iceland.dts:2268): never touched, not even read.
 *   The same layout IcelandSleep.cpp:113-116 uses (its read pass :509-519 is the model of the scan below).
 *
 * Our pins today: gpio158 (touch) is latched by hakios_iceland_touch.c with enable off; its target reads 7, not 3
 * (INTR_CFG 0x742 as found, 0x756 after the touch driver's write: runs/final1 kmsg, IRQ-PLAN P8). That pin is the touch
 * driver's: the scan below counts it (target 7: not enabled to us) and says its word, and this file never writes it unless
 * a driver attaches gpio158 here (TOUCH-IRQ). No other pin is written.
 *
 * Hardware writes (new kind, owner rule: logged, minimal, read back): only the INTR_CFG and INTR_STATUS of a pin a driver
 * attached; refused, and the pin put back as found, when the write does not read back. The 240 line is attached only after
 * the scan found no pin enabled to the application processor that is not ours. On QEMU (PSCI over hvc): refused.
 */
#include <mach/mach_types.h>
#include <kern/kalloc.h>
#include <kern/clock.h>
#include <kern/misc_protos.h>
#include <machine/machine_routines.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/board_config.h>
#include <string.h>
#include <arm64/iceirq.h>

#if defined(GENERIC_GIC_V3_IRQ)

extern int psci_halt_conduit(void);             /* osfmk/arm64/psci_halt.c: 0 smc (the Pad), 1 hvc (QEMU), -1 none */

#define TLMM_BASE               0x0f100000ull
#define TLMM_PINS               218u
#define TLMM_STRIDE             0x1000u
#define TLMM_INTR_CFG           0x8u
#define TLMM_INTR_STATUS        0xcu
#define TLMM_INTID              (32u + 208u)    /* the summary, SPI 208 */
#define CFG_ENABLE              (1u << 0)
#define CFG_POLARITY            (1u << 1)
#define CFG_DETECT_SHIFT        2
#define CFG_DETECT_MASK         (3u << 2)
#define CFG_RAW_STATUS          (1u << 4)
#define CFG_WAKEUP_ENABLE       (1u << 7)
#define CFG_TARGET_SHIFT        8
#define CFG_TARGET_MASK         (7u << 8)
#define CFG_TARGET_AP           3u
#define CFG_OWNED               (CFG_ENABLE | CFG_POLARITY | CFG_DETECT_MASK | CFG_RAW_STATUS | CFG_WAKEUP_ENABLE | CFG_TARGET_MASK)

struct tlmm_pin {
	struct tlmm_pin *next;
	iceirq_t        *child;
	iceirq_handler_t handler;
	void            *ctx;
	vm_offset_t      page;                  /* the pin's 4 KiB */
	uint32_t         pin, trigger;
	uint32_t         found, masked, armed;  /* INTR_CFG as found, and the two words this file writes */
	uint32_t         lock;
};

struct tlmm {
	vm_offset_t      va;                    /* the whole block (218 pages) */
	iceirq_t        *line;
	struct tlmm_pin *pins;
	uint32_t         state;                 /* 0 not started, 1 up, 2 refused for this boot */
	uint32_t         foreign;               /* the first pin enabled to the AP that is not ours, + 1 */
};

static struct tlmm *icetlmm;
static uint32_t icetlmm_start_lock;

static inline uint32_t
tl_rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
tl_wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
	__asm__ volatile ("dsb sy" ::: "memory");
}

static bool
tlmm_usable(uint32_t pin)
{
	static const uint16_t reserved[][2] = {{36, 8}, {74, 1}, {119, 2}, {144, 4}};

	if (pin >= TLMM_PINS) {
		return false;
	}
	for (unsigned i = 0; i < sizeof(reserved) / sizeof(reserved[0]); i++) {
		if (pin >= reserved[i][0] && pin < (uint32_t)reserved[i][0] + reserved[i][1]) {
			return false;
		}
	}
	return true;
}

/* the INTR_CFG word for TRIGGER from the word found (piano's tlmm::intrCfg :101-106): raw status, target 3, bit 7 off */
static uint32_t
tlmm_word(uint32_t found, uint32_t trigger, bool enable)
{
	uint32_t detect = trigger == ICEIRQ_EDGE_RISING ? 1u : trigger == ICEIRQ_EDGE_FALLING ? 2u : trigger == ICEIRQ_EDGE_BOTH ? 3u : 0u;
	bool polarity = trigger != ICEIRQ_LEVEL_LOW;

	return (found & ~CFG_OWNED) | (enable ? CFG_ENABLE : 0) | (polarity ? CFG_POLARITY : 0) | detect << CFG_DETECT_SHIFT |
	       CFG_RAW_STATUS | CFG_TARGET_AP << CFG_TARGET_SHIFT;
}

/* the child's device-side mask: the enable bit (any context; the pin's own spin lock, interrupts off) */
static void
tlmm_mask(void *ctx, bool masked)
{
	struct tlmm_pin *p = ctx;
	boolean_t was = ml_set_interrupts_enabled(FALSE);

	while (!os_atomic_cmpxchg(&p->lock, 0u, 1u, acquire)) {
	}
	tl_wr(p->page + TLMM_INTR_CFG, masked ? p->masked : p->armed);
	os_atomic_store(&p->lock, 0u, release);
	(void)ml_set_interrupts_enabled(was);
}

/* the summary's handler (PianoIrq.h summaryHandler :403-425): each attached pin enabled and latched is masked, its handler
 * called, its child kicked */
static bool
tlmm_summary(void *ctx)
{
	struct tlmm *s = ctx;
	bool ours = false;

	for (struct tlmm_pin *p = os_atomic_load(&s->pins, acquire); p != NULL; p = os_atomic_load(&p->next, acquire)) {
		if (!(tl_rd(p->page + TLMM_INTR_CFG) & CFG_ENABLE) || !(tl_rd(p->page + TLMM_INTR_STATUS) & 1u)) {
			continue;
		}
		iceirq_mask(p->child);          /* enable off: the pin stops holding the summary; the latch stays */
		if (p->handler != NULL) {
			(void)p->handler(p->ctx);
		}
		iceirq_kick(p->child);          /* (interrupt context: counted as its interrupt) */
		ours = true;
	}
	return ours;
}

/* the dispatcher, once: the block mapped, every usable pin's INTR_CFG read, the line attached if no foreign pin is enabled */
static struct tlmm *
tlmm_start(void)
{
	struct tlmm *s = os_atomic_load(&icetlmm, acquire);
	uint32_t ap = 0, apOn = 0, other = 0, otherOn = 0;

	if (s != NULL) {
		return s;
	}
	while (!os_atomic_cmpxchg(&icetlmm_start_lock, 0u, 1u, acquire)) {
		delay(100);             /* another attach is starting the dispatcher */
	}
	s = os_atomic_load(&icetlmm, acquire);
	if (s != NULL) {
		os_atomic_store(&icetlmm_start_lock, 0u, release);
		return s;
	}
	s = kalloc_data(sizeof(*s), Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		os_atomic_store(&icetlmm_start_lock, 0u, release);
		return NULL;
	}
	s->va = ml_io_map(TLMM_BASE, (vm_size_t)TLMM_PINS * TLMM_STRIDE);
	if (s->va == 0) {
		s->state = 2;
		printf("iceirq: tlmm: the TLMM block (%#llx) does not map: no pin interrupts this boot\n", TLMM_BASE);
	} else {
		/* the read pass (IcelandSleep.cpp:509-519's): a pin enabled to the application processor that is not ours would hold
		 * the summary up (piano power-irq.md §2.3, §7) */
		for (uint32_t i = 0; i < TLMM_PINS; i++) {
			if (!tlmm_usable(i)) {
				continue;
			}
			const uint32_t cfg = tl_rd(s->va + i * TLMM_STRIDE + TLMM_INTR_CFG);
			const uint32_t target = (cfg & CFG_TARGET_MASK) >> CFG_TARGET_SHIFT;

			if (target == CFG_TARGET_AP) {
				ap++;
				if (cfg & CFG_ENABLE) {
					apOn++;
					if (s->foreign == 0) {
						s->foreign = i + 1;
					}
				}
			} else {
				other++;
				otherOn += (cfg & CFG_ENABLE) != 0;
			}
			if (i == 158) {
				printf("iceirq: tlmm: gpio158 (touch) INTR_CFG %#x: target %u%s, enable %u (the touch driver's pin; not "
				    "written here)\n", cfg, target, target == CFG_TARGET_AP ? " (AP)" : " (not the AP's 3)", cfg & CFG_ENABLE);
			}
		}
		printf("iceirq: tlmm: scan: %u pins (reserved 36-43, 74, 119-120, 144-147 left out): %u target the AP (%u enabled), "
		    "%u another target (%u enabled)\n", TLMM_PINS - 15, ap, apOn, other, otherOn);
		if (s->foreign != 0) {
			s->state = 2;
			printf("iceirq: tlmm: gpio%u is enabled to the AP by someone else (INTR_CFG %#x): the summary line (INTID %u) "
			    "is NOT taken this boot; pin interrupts refused, their drivers poll\n", s->foreign - 1,
			    tl_rd(s->va + (s->foreign - 1) * TLMM_STRIDE + TLMM_INTR_CFG), TLMM_INTID);
		} else {
			s->line = iceirq_attach("icetlmm", TLMM_INTID, ICEIRQ_LEVEL | ICEIRQ_SHARED, tlmm_summary, s);
			s->state = s->line != NULL ? 1 : 2;
		}
	}
	os_atomic_store(&icetlmm, s, release);
	os_atomic_store(&icetlmm_start_lock, 0u, release);
	return s;
}

iceirq_t *
iceirq_tlmm_attach(const char *name, uint32_t pin, uint32_t trigger, iceirq_handler_t handler, void *ctx)
{
	struct tlmm *s;
	struct tlmm_pin *p;
	uint32_t rb;

	if (name == NULL) {
		name = "?";
	}
	if (ml_at_interrupt_context()) {
		return NULL;
	}
	if (!tlmm_usable(pin) || (trigger != ICEIRQ_EDGE_RISING && trigger != ICEIRQ_EDGE_FALLING && trigger != ICEIRQ_EDGE_BOTH &&
	    trigger != ICEIRQ_LEVEL_HIGH && trigger != ICEIRQ_LEVEL_LOW)) {
		printf("iceirq: tlmm: %s: gpio%u trigger %#x: refused (%s)\n", name, pin, trigger,
		    tlmm_usable(pin) ? "not a trigger" : "not a usable pin (reserved or past 217)");
		return NULL;
	}
	if (psci_halt_conduit() != 0) {
		printf("iceirq: tlmm: %s: gpio%u: refused (not the Pad: no TLMM)\n", name, pin);
		return NULL;
	}
	s = tlmm_start();
	if (s == NULL || s->state != 1) {
		printf("iceirq: tlmm: %s: gpio%u: refused (the summary line is not ours this boot%s)\n", name, pin,
		    s != NULL && s->foreign ? ": a foreign pin is enabled to the AP" : "");
		return NULL;
	}
	p = kalloc_data(sizeof(*p), Z_WAITOK | Z_ZERO);
	if (p == NULL) {
		return NULL;
	}
	/* the rest under the dispatcher's lock: one pin set up at a time (a second attach of the same pin is refused) */
	while (!os_atomic_cmpxchg(&icetlmm_start_lock, 0u, 1u, acquire)) {
		delay(100);
	}
	for (struct tlmm_pin *q = os_atomic_load(&s->pins, acquire); q != NULL; q = q->next) {
		if (q->pin == pin) {
			os_atomic_store(&icetlmm_start_lock, 0u, release);
			printf("iceirq: tlmm: %s: gpio%u: refused (already attached)\n", name, pin);
			return NULL;
		}
	}
	p->pin = pin;
	p->trigger = trigger;
	p->handler = handler;
	p->ctx = ctx;
	p->page = s->va + pin * TLMM_STRIDE;
	p->found = tl_rd(p->page + TLMM_INTR_CFG);
	p->masked = tlmm_word(p->found, trigger, false);
	p->armed = p->masked | CFG_ENABLE;
	tl_wr(p->page + TLMM_INTR_CFG, p->masked);
	rb = tl_rd(p->page + TLMM_INTR_CFG);
	if ((rb & CFG_OWNED) != (p->masked & CFG_OWNED)) {
		tl_wr(p->page + TLMM_INTR_CFG, p->found);
		os_atomic_store(&icetlmm_start_lock, 0u, release);
		printf("iceirq: tlmm: %s: gpio%u: INTR_CFG %#x -> %#x read back %#x: refused, put back (%#x)\n", name, pin, p->found,
		    p->masked, rb, tl_rd(p->page + TLMM_INTR_CFG));
		return NULL;
	}
	tl_wr(p->page + TLMM_INTR_STATUS, 0);
	p->child = iceirq_child(s->line, name, tlmm_mask, p);
	if (p->child == NULL) {
		tl_wr(p->page + TLMM_INTR_CFG, p->found);
		os_atomic_store(&icetlmm_start_lock, 0u, release);
		return NULL;
	}
	iceirq_mask(p->child);
	{
		/* appended with one release store: the summary handler walks the list unlocked */
		struct tlmm_pin **at = &s->pins;

		while (*at != NULL) {
			at = &(*at)->next;
		}
		os_atomic_store(at, p, release);
	}
	os_atomic_store(&icetlmm_start_lock, 0u, release);
	printf("iceirq: tlmm: %s: gpio%u: INTR_CFG %#x -> %#x (read back %#x): %s, raw status, target 3 (AP), PDC route off, "
	    "masked; on the summary INTID %u\n", name, pin, p->found, p->masked, rb,
	    trigger == ICEIRQ_EDGE_RISING ? "rising edge" : trigger == ICEIRQ_EDGE_FALLING ? "falling edge" :
	    trigger == ICEIRQ_EDGE_BOTH ? "both edges" : trigger == ICEIRQ_LEVEL_HIGH ? "level high" : "level low", TLMM_INTID);
	return p->child;
}

bool
iceirq_tlmm_latched(iceirq_t *t)
{
	struct tlmm_pin *p = iceirq_child_ctx(t);

	return p != NULL && (tl_rd(p->page + TLMM_INTR_STATUS) & 1u) != 0;
}

void
iceirq_tlmm_ack(iceirq_t *t)
{
	struct tlmm_pin *p = iceirq_child_ctx(t);

	if (p != NULL) {
		tl_wr(p->page + TLMM_INTR_STATUS, 0);
	}
}

#else /* !GENERIC_GIC_V3_IRQ */

iceirq_t *
iceirq_tlmm_attach(__unused const char *name, __unused uint32_t pin, __unused uint32_t trigger, __unused iceirq_handler_t handler,
    __unused void *ctx)
{
	return NULL;
}
bool iceirq_tlmm_latched(__unused iceirq_t *t) { return false; }
void iceirq_tlmm_ack(__unused iceirq_t *t) {}

#endif /* GENERIC_GIC_V3_IRQ */
