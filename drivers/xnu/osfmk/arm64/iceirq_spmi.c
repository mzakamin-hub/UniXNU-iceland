/*
 * iceirq_spmi.c -- IRQA I5 (01 Dec 2026): PMIC peripheral interrupts through the SPMI arbiter's bus 0 summary, INTID 778
 * (PDC pin 1 -> GIC SPI 746), one dispatcher ("icespmi0") with a child per APID. API and rules: iceirq.h
 * (iceirq_spmi_attach / _status / _apid).
 *
 * The handler is sheng's ButtonProbe arbiter walk (UniXNU-sheng ButtonProbe.cpp:95-112, BSD-2-Clause-Patent; ported with
 * attribution) as our IcelandSleep.cpp shouldWake already does it at sleep (:265-294): the owner's accumulated status words,
 * each set bit an APID; ours: its arbiter IRQ_STATUS read, then IRQ_CLEAR; anybody else's: IRQ_CLEAR 0xff only, never a read
 * of its registers (a foreign ACC_ENABLE read aborted on int-227). No SPMI transaction here (redwood_spmi_lock is a spin
 * lock the thread side holds with interrupts on): the PMIC's LATCHED_CLR, EN_SET, SET_TYPE and POLARITY writes are the
 * driver's, in thread context.
 *
 * The register facts are IcelandSleep.cpp:16-20 and :117-128 (the owner's mainline Linux a2e1ea44 spmi-pmic-arb.c v8 /
 * qcom-pdc.c, GPL, facts only): the arbiter core 0x0c400000 (+0 version, 0x8xxxxxxx for v8; +4 bus 0's APID count in 12:0),
 * the channel map 0x0c403000 (4 per APID: PPID in 12:0, bit 31 valid), bus 0's channel owner 0x0c42a000 (4 per APID: EE in
 * 2:0), the per-APID channels 0x0c900000 + 0x200 * APID (+0x100 ACC_ENABLE, +0x104 IRQ_STATUS, +0x108 IRQ_CLEAR), bus 0's
 * accumulated status 0x0c8c0000 + 0x1000 * EE + 4 * word; the PDC 0x0b220000 (+0x1000 version; IRQ_i_CFG 0x110 + 4 * pin:
 * type 2:0, level high 4, from version 3.2 the enable bit 3; before, the enable bank 0x10 + 4 * (pin / 32)). kaanapali.dtsi
 * :5226-5262 (spmi_bus0 periph_irq = <&pdc 1 IRQ_TYPE_LEVEL_HIGH>; qcom,ee = <0>), pdc-ranges <0 745 38> (:5093). Bus 1 is
 * PDC 3 -> SPI 748 = INTID 780 (its intr 0x0c8d0000, owner 0x0c43b000): refused here for now.
 *
 * Hardware writes (new kinds at run time; IcelandSleep makes the same at sleep only), each logged and read back where it can
 * be: an attached APID's ACC_ENABLE (0 at attach if found 1, then by mask / unmask), its IRQ_CLEAR; IRQ_CLEAR of a foreign
 * APID that raised the line; PDC pin 1's IRQ_CFG (or its bank bit) at the first unmask, refused and put back when it does not
 * read back. Nothing here enables a PMIC interrupt: that is the driver's EN_SET. platform-sleep's prepare / restore save and
 * put back PDC pin 1 and the PON's ACC_ENABLE as they find them (ours then). After a platform sleep the sleep path may have
 * cleared an APID's arbiter status (IcelandSleep.cpp:276-288): a driver re-reads its PMIC latched status after a wake.
 * On QEMU (PSCI over hvc): refused.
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

extern int psci_halt_conduit(void);

#define ARB_CORE                0x0c400000ull
#define ARB_CHNLS               0x0c900000ull
#define ARB_MAP                 0x0c403000ull
#define BUS0_INTR               0x0c8c0000ull
#define BUS0_OWNER              0x0c42a000ull
#define ARB_EE                  0u
#define ARB_MAX_APIDS           8192u
#define ACC_ENABLE              0x100u
#define IRQ_STATUS              0x104u
#define IRQ_CLEAR               0x108u
#define PDC_BASE                0x0b220000ull
#define PDC_PIN                 1u
#define PDC_VERSION             0x1000u
#define PDC_CFG                 0x110u
#define PDC_BANK                0x10u
#define PDC_LEVEL_HIGH          4u
#define PDC_ENABLE32            (1u << 3)
#define SPMI0_INTID             (32u + 745u + PDC_PIN)  /* 778 */

struct spmi_periph {
	struct spmi_periph *next;
	iceirq_t           *child;
	iceirq_handler_t    handler;
	void               *ctx;
	uint32_t            apid, ppid;
	uint32_t            status;             /* arbiter status bits gathered by the handler (iceirq_spmi_status takes them) */
};

struct spmi {
	vm_offset_t         chnls, intr, pdc;
	uint32_t            apids, pdc_version;
	uint32_t            state;              /* 1 up, 2 refused for this boot */
	uint32_t            pdc_on;             /* pin 1 enabled by us */
	uint32_t            pdc_found, bank_found;
	iceirq_t           *line;
	struct spmi_periph *periphs;
	uint64_t            foreign;            /* foreign APIDs cleared */
};

static struct spmi *icespmi;
static uint32_t icespmi_lock;

static inline uint32_t
sp_rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
sp_wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
spmi_take(void)
{
	while (!os_atomic_cmpxchg(&icespmi_lock, 0u, 1u, acquire)) {
		delay(100);
	}
}

static void
spmi_give(void)
{
	os_atomic_store(&icespmi_lock, 0u, release);
}

/* the arbiter summary's handler: each pending APID of the owner's words (IcelandSleep.cpp shouldWake's walk) */
static bool
spmi_summary(void *ctx)
{
	struct spmi *s = ctx;
	bool ours = false;

	for (uint32_t word = 0; word * 32 < s->apids; word++) {
		uint32_t pending = sp_rd(s->intr + 0x1000u * ARB_EE + 4 * word);

		while (pending != 0) {
			const uint32_t apid = word * 32 + (uint32_t)__builtin_ctz(pending);
			struct spmi_periph *p;

			pending &= pending - 1;
			for (p = os_atomic_load(&s->periphs, acquire); p != NULL && p->apid != apid; p = os_atomic_load(&p->next, acquire)) {
			}
			if (p == NULL) {
				sp_wr(s->chnls + 0x200u * apid + IRQ_CLEAR, 0xffu);   /* not ours: its arbiter status only */
				s->foreign++;
				continue;
			}
			const uint32_t status = sp_rd(s->chnls + 0x200u * apid + IRQ_STATUS);

			sp_wr(s->chnls + 0x200u * apid + IRQ_CLEAR, status);
			os_atomic_or(&p->status, status, relaxed);
			if (p->handler != NULL) {
				(void)p->handler(p->ctx);
			}
			iceirq_kick(p->child);
			ours = true;
		}
	}
	return ours;
}

/* PDC pin 1, level high and enabled (IcelandSleep.cpp prepare :256-261's write), read back; thread context, the lock held */
static bool
spmi_pdc_on(struct spmi *s)
{
	const vm_offset_t cfg = s->pdc + PDC_CFG + 4 * PDC_PIN, bank = s->pdc + PDC_BANK + 4 * (PDC_PIN / 32);
	uint32_t rb, rbank = 0;
	bool ok;

	if (s->pdc_on) {
		return true;
	}
	s->pdc_found = sp_rd(cfg);
	if (s->pdc_version >= 0x30200) {
		sp_wr(cfg, PDC_ENABLE32 | PDC_LEVEL_HIGH);
		rb = sp_rd(cfg);
		ok = (rb & 0xfu) == (PDC_ENABLE32 | PDC_LEVEL_HIGH);
		if (!ok) {
			sp_wr(cfg, s->pdc_found);
		}
	} else {
		s->bank_found = sp_rd(bank);
		sp_wr(cfg, PDC_LEVEL_HIGH);
		sp_wr(bank, s->bank_found | 1u << (PDC_PIN % 32));
		rb = sp_rd(cfg);
		rbank = sp_rd(bank);
		ok = (rb & 7u) == PDC_LEVEL_HIGH && (rbank & 1u << (PDC_PIN % 32));
		if (!ok) {
			sp_wr(bank, s->bank_found);
			sp_wr(cfg, s->pdc_found);
		}
	}
	printf("iceirq: spmi: PDC pin %u (version %#x): IRQ_CFG %#x -> %#x read back %#x%s: %s\n", PDC_PIN, s->pdc_version,
	    s->pdc_found, s->pdc_version >= 0x30200 ? PDC_ENABLE32 | PDC_LEVEL_HIGH : PDC_LEVEL_HIGH, rb,
	    s->pdc_version >= 0x30200 ? "" : " (+ the enable bank)", ok ? "on (level high, enabled)" : "REFUSED, put back");
	s->pdc_on = ok;
	return ok;
}

/* the child's mask: the APID's arbiter accumulator (any context); the first unmask in thread context turns PDC pin 1 on */
static void
spmi_mask(void *ctx, bool masked)
{
	struct spmi_periph *p = ctx;
	struct spmi *s = icespmi;

	if (s == NULL) {
		return;
	}
	if (!masked && !s->pdc_on) {
		if (ml_at_interrupt_context()) {
			return;                         /* (never the first unmask: drivers unmask from their thread) */
		}
		spmi_take();
		const bool ok = spmi_pdc_on(s);

		spmi_give();
		if (!ok) {
			return;                         /* no route to the GIC: the APID stays off, the driver's waits time out */
		}
	}
	sp_wr(s->chnls + 0x200u * p->apid + ACC_ENABLE, masked ? 0u : 1u);
}

static struct spmi *
spmi_start(void)
{
	struct spmi *s = os_atomic_load(&icespmi, acquire);
	vm_offset_t core;
	uint32_t version;
	const char *why = NULL;

	if (s != NULL) {
		return s;
	}
	s = kalloc_data(sizeof(*s), Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		return NULL;
	}
	/* IcelandSleep.cpp mapKey's reads (:435-461) */
	core = ml_io_map(ARB_CORE, 0x3000);
	version = core ? sp_rd(core) : 0;
	s->apids = core ? sp_rd(core + 4) & 0x1fffu : 0;
	if (core == 0) {
		why = "no arbiter core mapping";
	} else if (version < 0x80000000u || version >= 0x90000000u) {
		why = "not a version 8 arbiter";
	} else if (s->apids == 0 || s->apids > ARB_MAX_APIDS || s->apids * 4 > 0x8000) {
		why = "bus 0's APID count out of range";
	} else {
		s->chnls = ml_io_map(ARB_CHNLS, (vm_size_t)s->apids * 0x200);
		s->intr = ml_io_map(BUS0_INTR, 0x10000);
		s->pdc = ml_io_map(PDC_BASE, 0x2000);
		if (s->chnls == 0 || s->intr == 0 || s->pdc == 0) {
			why = "no mapping for the arbiter or the PDC";
		} else {
			s->pdc_version = sp_rd(s->pdc + PDC_VERSION);
		}
	}
	if (why == NULL) {
		s->line = iceirq_attach("icespmi0", SPMI0_INTID, ICEIRQ_LEVEL, spmi_summary, s);
		if (s->line == NULL) {
			why = "INTID 778 not attached";
		}
	}
	s->state = why == NULL ? 1 : 2;
	printf("iceirq: spmi: bus 0: arbiter version %#x, %u APIDs, PDC version %#x: %s%s\n", version, s->apids, s->pdc_version,
	    why == NULL ? "dispatcher on INTID 778 (PDC pin 1 off until a driver unmasks)" : "REFUSED: ", why == NULL ? "" : why);
	os_atomic_store(&icespmi, s, release);
	return s;
}

iceirq_t *
iceirq_spmi_attach(const char *name, uint32_t bus, uint32_t sid, uint32_t periph, iceirq_handler_t handler, void *ctx)
{
	struct spmi *s;
	struct spmi_periph *p;
	vm_offset_t map, owner;
	uint32_t ppid = (sid & 0xfu) << 8 | (periph & 0xffu), apid = 0xffffffffu, acc;

	if (name == NULL) {
		name = "?";
	}
	if (ml_at_interrupt_context()) {
		return NULL;
	}
	if (bus != 0 || sid > 0xf || periph > 0xff) {
		printf("iceirq: spmi: %s: bus %u sid %u periph %#x: refused (%s)\n", name, bus, sid, periph,
		    bus != 0 ? "bus 1 (PDC 3, INTID 780) is not supported yet" : "not a PPID");
		return NULL;
	}
	if (psci_halt_conduit() != 0) {
		printf("iceirq: spmi: %s: refused (not the Pad: no SPMI arbiter)\n", name);
		return NULL;
	}
	p = kalloc_data(sizeof(*p), Z_WAITOK | Z_ZERO);
	if (p == NULL) {
		return NULL;
	}
	spmi_take();
	s = spmi_start();
	if (s == NULL || s->state != 1) {
		spmi_give();
		printf("iceirq: spmi: %s: PPID %#x: refused (the bus 0 dispatcher is not up this boot)\n", name, ppid);
		return NULL;
	}
	/* the APID: the channel map's entry of this PPID whose interrupts EE 0 owns (IcelandSleep.cpp:449-456, the last one) */
	map = ml_io_map(ARB_MAP, 0x8000);
	owner = ml_io_map(BUS0_OWNER, 0x8000);
	for (uint32_t a = 0; map != 0 && owner != 0 && a < s->apids; a++) {
		const uint32_t m = sp_rd(map + 4 * a);

		if ((m & 0x1fffu) == ppid && (m & 0x80000000u) && (sp_rd(owner + 4 * a) & 7u) == ARB_EE) {
			apid = a;
		}
	}
	for (struct spmi_periph *q = os_atomic_load(&s->periphs, acquire); q != NULL; q = q->next) {
		if (q->apid == apid) {
			apid = 0xfffffffeu;
		}
	}
	if (apid >= 0xfffffffeu) {
		spmi_give();
		printf("iceirq: spmi: %s: PPID %#x: refused (%s)\n", name, ppid, apid == 0xfffffffeu ? "already attached" :
		    "no APID of it owned by EE 0");
		return NULL;
	}
	p->apid = apid;
	p->ppid = ppid;
	p->handler = handler;
	p->ctx = ctx;
	acc = sp_rd(s->chnls + 0x200u * apid + ACC_ENABLE);
	if (acc & 1u) {
		sp_wr(s->chnls + 0x200u * apid + ACC_ENABLE, 0);        /* ours now: masked until the driver unmasks */
	}
	p->child = iceirq_child(s->line, name, spmi_mask, p);
	if (p->child == NULL) {
		if (acc & 1u) {
			sp_wr(s->chnls + 0x200u * apid + ACC_ENABLE, acc);
		}
		spmi_give();
		return NULL;
	}
	{
		struct spmi_periph **at = &s->periphs;

		while (*at != NULL) {
			at = &(*at)->next;
		}
		os_atomic_store(at, p, release);
	}
	spmi_give();
	printf("iceirq: spmi: %s: PPID %#x (SID %u periph %#x) = APID %u on bus 0: ACC_ENABLE %#x as found%s; masked\n", name,
	    ppid, sid, periph, apid, acc, (acc & 1u) ? " (set to 0)" : "");
	return p->child;
}

uint32_t
iceirq_spmi_status(iceirq_t *t)
{
	struct spmi_periph *p = iceirq_child_ctx(t);

	return p != NULL ? os_atomic_xchg(&p->status, 0u, relaxed) : 0;
}

uint32_t
iceirq_spmi_apid(iceirq_t *t)
{
	struct spmi_periph *p = iceirq_child_ctx(t);

	return p != NULL ? p->apid : 0xffffffffu;
}

#else /* !GENERIC_GIC_V3_IRQ */

iceirq_t *
iceirq_spmi_attach(__unused const char *name, __unused uint32_t bus, __unused uint32_t sid, __unused uint32_t periph,
    __unused iceirq_handler_t handler, __unused void *ctx)
{
	return NULL;
}
uint32_t iceirq_spmi_status(__unused iceirq_t *t) { return 0; }
uint32_t iceirq_spmi_apid(__unused iceirq_t *t) { return 0xffffffffu; }

#endif /* GENERIC_GIC_V3_IRQ */
