/*
 * iceirq.c -- IRQA I7 (01 Dec 2026): the interrupt helper every polling-loop conversion uses. The API, its rules and the
 * guards are described in iceirq.h (a stable API).
 *
 * A port of piano's PianoIrq.h (UniXNU-piano 5ba8df86 package/common/PianoIrq.h, SPDX-License-Identifier:
 * BSD-2-Clause-Patent, Copyright the UniXNU-piano authors; ported with attribution): StormGuard (:143-162) per GIC line,
 * MissGuard (:164-177) per client, the Waiter's generation word (:278-305: kick from any context, the wait with
 * assert_wait_timeout_with_leeway), SpiLine's storm masking (:307-352), and the per-minute line of docs/power-irq.md §5.
 * Rewritten for this kernel: the lines come from osfmk/arm64/gic_v3_irq.c (I1: routed to CPU0; I2: gic_v3_spi_share for
 * shared level lines, UniXNU ArmCpu.cpp:1329-1353, BSD-2-Clause-Patent), not from ArmCpu's armcpu_spi_attach.
 *
 * Layout. Every client (iceirq_t) of a GIC line sits on that line's list (struct iceirq_line), which holds one gic_v3 slot
 * (exclusive, or shared for ICEIRQ_SHARED); the slot's handler (iceirq_gic) calls each client's handler and counts the
 * entries nobody claimed for the storm guard. Children (iceirq_child) have no line: their dispatcher kicks them. Nothing is
 * ever freed (a detached client is marked gone and skipped), so the interrupt path and the minute line read the lists
 * without a lock; changes to the lists and to a line's mask state are made under small spin locks with interrupts off.
 *
 * Inert until a driver attaches: before the first iceirq_attach / iceirq_child nothing is allocated, mapped or armed.
 * __DATA: the list heads, one lock word, the thread call pointer and the period (about 40 bytes).
 */
#include <mach/mach_types.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <kern/sched_prim.h>
#include <kern/clock.h>
#include <kern/misc_protos.h>
#include <machine/machine_routines.h>
#include <os/atomic_private.h>
#include <pexpert/pexpert.h>
#include <pexpert/arm64/board_config.h>
#include <string.h>
#include <arm64/iceirq.h>

bool
iceirq_wanted(const char *word)
{
	uint32_t value = 0;

	return word != NULL && PE_parse_boot_argn(word, &value, sizeof(value)) && value != 0;
}

#if defined(GENERIC_GIC_V3_IRQ)

extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern kern_return_t gic_v3_spi_share(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_detach(uint32_t intid);
extern void gic_v3_spi_detach_handler(uint32_t intid, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_unmask(uint32_t intid);

#define ICEIRQ_NAME             24
#define ICEIRQ_STORM_LIMIT      2000u   /* PianoIrq.h SpiLine::attach: more than 2000 strays ... */
#define ICEIRQ_STORM_MS         100u    /* ... in 100 ms */
#define ICEIRQ_MISS_LIMIT       3u      /* power-irq.md §4: three missed interrupts in a row */

struct iceirq_line {
	struct iceirq_line *next;               /* every line (iceirq_lines) */
	struct iceirq      *clients;            /* its clients, in attach order (appended only) */
	uint32_t intid, flags;
	uint32_t busy;                          /* handler walks running now */
	uint32_t lock;                          /* the mask state's spin lock */
	uint32_t maskers;                       /* clients asking it masked */
	bool     tripped;                       /* the storm guard masked it for good */
	bool     storm_said;
	bool     gic_masked;                    /* what this file last wrote to the GIC */
	bool     detached;                      /* given back to the GIC (a new attach makes a new line) */
	uint64_t window;                        /* ICEIRQ_STORM_MS in mach time */
	uint64_t storm_start;
	uint32_t storm_count;
	uint64_t entries, empty, empty_said;
};

struct iceirq {
	struct iceirq      *next;               /* on its line */
	struct iceirq      *all;                /* every client (iceirq_all), for the minute line */
	struct iceirq_line *line;               /* a GIC client's line, NULL for a child */
	struct iceirq      *parent;             /* a child's dispatcher */
	iceirq_handler_t    handler;
	void               *ctx;
	void              (*maskfn)(void *ctx, bool masked);
	void               *maskctx;
	char                name[ICEIRQ_NAME];
	uint32_t            gen, seen;          /* the waiter (PianoIrq.h :278-305) */
	uint32_t            masked;
	uint32_t            miss_run;
	bool                dead, gone;
	uint64_t            irqs, kicks, timeouts;
	uint64_t            s_irqs, s_kicks, s_timeouts;    /* at the last minute line */
};

static struct iceirq_line *iceirq_lines;
static struct iceirq      *iceirq_all;
static uint32_t            iceirq_glock;
static thread_call_t       iceirq_call;
static uint32_t            iceirq_log_s;    /* iceirq_log=<s>, read at the first attach (0 before: not read yet) */

/* ---- small spin locks, taken with interrupts off (the handler side runs with them off anyway) */
static boolean_t
iceirq_spin(uint32_t *word)
{
	boolean_t was = ml_set_interrupts_enabled(FALSE);

	while (!os_atomic_cmpxchg(word, 0u, 1u, acquire)) {
		while (os_atomic_load(word, relaxed) != 0) {
			/* the holder is a few stores from letting go */
		}
	}
	return was;
}

static void
iceirq_unspin(uint32_t *word, boolean_t was)
{
	os_atomic_store(word, 0u, release);
	(void)ml_set_interrupts_enabled(was);
}

/* one allocation site for everything here (never freed): kalloc's data heap, zeroed */
static void *
iceirq_alloc(vm_size_t size)
{
	return kalloc_data(size, Z_WAITOK | Z_ZERO);
}

static void iceirq_minute(thread_call_param_t p0, thread_call_param_t p1);

/* the first attach / child: the period word and the minute line's thread call (thread context) */
static void
iceirq_start(void)
{
	if (os_atomic_load(&iceirq_call, acquire) != NULL) {
		return;
	}
	thread_call_t call = thread_call_allocate_with_options(iceirq_minute, NULL, THREAD_CALL_PRIORITY_KERNEL,
	    THREAD_CALL_OPTIONS_ONCE);
	uint32_t period = 60;

	(void)PE_parse_boot_argn("iceirq_log", &period, sizeof(period));
	if (call == NULL) {
		return;
	}
	if (!os_atomic_cmpxchg(&iceirq_call, (thread_call_t)NULL, call, acq_rel)) {
		(void)thread_call_free(call);
		return;
	}
	iceirq_log_s = period ? period : 0xffffffffu;
	if (period != 0) {
		uint64_t deadline;

		clock_interval_to_deadline(period, NSEC_PER_SEC, &deadline);
		(void)thread_call_enter_delayed(call, deadline);
	}
}

static void
iceirq_register(struct iceirq *t)
{
	boolean_t was = iceirq_spin(&iceirq_glock);

	t->all = iceirq_all;
	os_atomic_store(&iceirq_all, t, release);
	iceirq_unspin(&iceirq_glock, was);
}

static unsigned
iceirq_line_clients(struct iceirq_line *line)
{
	unsigned n = 0;

	for (struct iceirq *c = os_atomic_load(&line->clients, acquire); c != NULL; c = os_atomic_load(&c->next, acquire)) {
		n += !os_atomic_load(&c->gone, relaxed);
	}
	return n;
}

/* the GIC line masked while the storm guard has tripped or every client on it asks masked (the line's lock held) */
static void
iceirq_line_apply(struct iceirq_line *line)
{
	const unsigned n = iceirq_line_clients(line);
	const bool want = line->tripped || line->detached || (n != 0 && line->maskers >= n);

	if (want != line->gic_masked && !line->detached) {
		if (want) {
			gic_v3_spi_mask(line->intid);
		} else {
			gic_v3_spi_unmask(line->intid);
		}
	}
	line->gic_masked = want;
}

static void
iceirq_wake(struct iceirq *t)
{
	os_atomic_inc(&t->kicks, relaxed);
	os_atomic_inc(&t->gen, release);
	thread_wakeup_prim((event_t)&t->gen, FALSE, THREAD_AWAKENED);
}

void
iceirq_kick(iceirq_t *t)
{
	if (t == NULL) {
		return;
	}
	if (ml_at_interrupt_context()) {
		t->irqs++;              /* (interrupt context: CPU0 only, I1) */
		t->miss_run = 0;
	}
	iceirq_wake(t);
}

/*
 * The GIC slot's handler: every live client's handler; the entries nobody claimed feed the storm guard (PianoIrq.h StormGuard
 * :151-160: the window restarts when the first stray of a window is older than 100 ms; more than 2000 in it trip).
 */
static void
iceirq_gic(void *context, __unused uint32_t intid)
{
	struct iceirq_line *line = context;
	bool claimed = false;

	os_atomic_inc(&line->busy, seq_cst);
	line->entries++;
	for (struct iceirq *c = os_atomic_load(&line->clients, acquire); c != NULL; c = os_atomic_load(&c->next, acquire)) {
		if (os_atomic_load(&c->gone, seq_cst)) {
			continue;
		}
		if (c->handler(c->ctx)) {
			claimed = true;
			iceirq_kick(c);
		}
	}
	if (!claimed) {
		const uint64_t now = mach_absolute_time();

		line->empty++;
		if (!line->tripped) {
			if (line->storm_count == 0 || now - line->storm_start > line->window) {
				line->storm_start = now;
				line->storm_count = 0;
			}
			if (++line->storm_count > ICEIRQ_STORM_LIMIT) {
				boolean_t was = iceirq_spin(&line->lock);

				line->tripped = true;
				iceirq_line_apply(line);
				iceirq_unspin(&line->lock, was);
				for (struct iceirq *c = os_atomic_load(&line->clients, acquire); c != NULL;
				    c = os_atomic_load(&c->next, acquire)) {
					iceirq_wake(c);         /* (thread-side kicks: they now see iceirq_polling) */
				}
				if (iceirq_call != NULL) {
					(void)thread_call_enter(iceirq_call);   /* said from thread context */
				}
			}
		}
	}
	os_atomic_dec(&line->busy, release);
}

iceirq_t *
iceirq_attach(const char *name, uint32_t intid, uint32_t flags, iceirq_handler_t handler, void *ctx)
{
	const bool edge = (flags & ICEIRQ_EDGE) != 0, shared = (flags & ICEIRQ_SHARED) != 0;
	const char *refused = NULL;
	struct iceirq *t;
	struct iceirq_line *fresh, *line;
	boolean_t was;
	kern_return_t kr = KERN_SUCCESS;

	if (name == NULL) {
		name = "?";
	}
	if (ml_at_interrupt_context()) {
		return NULL;
	}
	if (handler == NULL || (edge && (flags & ICEIRQ_LEVEL)) || (edge && shared) || intid < 32 || intid > 1019) {
		printf("iceirq: %s: INTID %u flags %#x: refused (%s)\n", name, intid, flags, handler == NULL ? "no handler" :
		    (edge && shared) ? "an edge line cannot be shared" : (edge && (flags & ICEIRQ_LEVEL)) ? "edge and level" :
		    "not an SPI");
		return NULL;
	}
	iceirq_start();
	t = iceirq_alloc(sizeof(*t));
	fresh = iceirq_alloc(sizeof(*fresh));
	if (t == NULL || fresh == NULL) {
		printf("iceirq: %s: INTID %u: no memory\n", name, intid);
		return NULL;            /* (the two allocations, if any, are dropped: tens of bytes once) */
	}
	strlcpy(t->name, name, sizeof(t->name));
	t->handler = handler;
	t->ctx = ctx;
	t->masked = (flags & ICEIRQ_MASKED) ? 1 : 0;

	was = iceirq_spin(&iceirq_glock);
	for (line = iceirq_lines; line != NULL; line = line->next) {
		if (line->intid == intid && !line->detached) {
			break;
		}
	}
	if (line != NULL) {
		/* a line iceirq has: another client only on a shared level line, and only a shared one */
		if (!(line->flags & ICEIRQ_SHARED) || !shared) {
			refused = (line->flags & ICEIRQ_SHARED) ? "the line is shared: attach with ICEIRQ_SHARED" :
			    "the line is taken (exclusive)";
		} else {
			struct iceirq **at = &line->clients;
			boolean_t lw;

			t->line = line;
			while (*at != NULL) {
				at = &(*at)->next;
			}
			lw = iceirq_spin(&line->lock);
			line->maskers += t->masked;
			os_atomic_store(at, t, release);
			iceirq_line_apply(line);
			iceirq_unspin(&line->lock, lw);
		}
	} else {
		line = fresh;
		fresh = NULL;
		line->intid = intid;
		line->flags = flags & (ICEIRQ_EDGE | ICEIRQ_SHARED);
		line->clients = t;
		line->maskers = t->masked;
		nanoseconds_to_absolutetime((uint64_t)ICEIRQ_STORM_MS * NSEC_PER_MSEC, &line->window);
		t->line = line;
		/* the GIC slot (gic_v3_irq.c takes its own lock; nothing here sleeps): routed to CPU0, enabled */
		kr = shared ? gic_v3_spi_share(intid, false, iceirq_gic, line) : gic_v3_spi_attach(intid, edge, iceirq_gic, line);
		if (kr == KERN_SUCCESS) {
			line->next = iceirq_lines;
			os_atomic_store(&iceirq_lines, line, release);
			if (t->masked) {
				boolean_t lw = iceirq_spin(&line->lock);

				iceirq_line_apply(line);
				iceirq_unspin(&line->lock, lw);
			}
		} else {
			refused = kr == KERN_NAME_EXISTS ? "another driver has the line" : kr == KERN_RESOURCE_SHORTAGE ?
			    "no free GIC slot" : "the GIC refused it (beyond the distributor's lines?)";
		}
	}
	iceirq_unspin(&iceirq_glock, was);
	if (refused != NULL) {
		printf("iceirq: %s: INTID %u (SPI %u) %s: refused: %s (%d)\n", name, intid, intid - 32, edge ? "edge" : "level",
		    refused, kr);
		return NULL;            /* (t and the line are dropped) */
	}
	iceirq_register(t);
	printf("iceirq: %s: INTID %u (SPI %u) %s%s attached, routed to CPU0%s; storm guard %u in %u ms, miss guard %u\n",
	    t->name, intid, intid - 32, edge ? "edge" : "level", shared ? " shared" : "", t->masked ? ", masked" : "",
	    ICEIRQ_STORM_LIMIT, ICEIRQ_STORM_MS, ICEIRQ_MISS_LIMIT);
	return t;
}

void
iceirq_detach(iceirq_t *t)
{
	struct iceirq_line *line;
	boolean_t was;
	bool last = false;

	if (t == NULL || ml_at_interrupt_context() || os_atomic_load(&t->gone, relaxed)) {
		return;
	}
	line = t->line;
	if (line == NULL) {
		if (t->maskfn != NULL) {
			t->maskfn(t->maskctx, true);    /* a child: its source off at its dispatcher */
		}
		os_atomic_store(&t->gone, true, seq_cst);
		return;
	}
	was = iceirq_spin(&iceirq_glock);
	{
		boolean_t lw = iceirq_spin(&line->lock);

		line->maskers -= t->masked;
		os_atomic_store(&t->gone, true, seq_cst);
		last = iceirq_line_clients(line) == 0;
		if (last) {
			line->detached = true;
		} else {
			iceirq_line_apply(line);
		}
		iceirq_unspin(&line->lock, lw);
	}
	if (last) {
		if (line->flags & ICEIRQ_SHARED) {
			gic_v3_spi_detach_handler(line->intid, iceirq_gic, line);
		} else {
			gic_v3_spi_detach(line->intid);
		}
	}
	iceirq_unspin(&iceirq_glock, was);
	while (os_atomic_load(&line->busy, seq_cst) != 0) {
		/* a walk that saw it live is finishing on CPU0 */
	}
	printf("iceirq: %s: INTID %u detached%s\n", t->name, line->intid, last ? " (the line given back)" : "");
}

void
iceirq_mask(iceirq_t *t)
{
	if (t == NULL) {
		return;
	}
	if (t->line == NULL) {
		t->masked = 1;
		if (t->maskfn != NULL) {
			t->maskfn(t->maskctx, true);
		}
		return;
	}
	boolean_t was = iceirq_spin(&t->line->lock);

	if (!t->masked) {
		t->masked = 1;
		t->line->maskers++;
		iceirq_line_apply(t->line);
	}
	iceirq_unspin(&t->line->lock, was);
}

void
iceirq_unmask(iceirq_t *t)
{
	if (t == NULL || t->dead) {
		return;
	}
	if (t->line == NULL) {
		t->masked = 0;
		if (t->maskfn != NULL) {
			t->maskfn(t->maskctx, false);
		}
		return;
	}
	boolean_t was = iceirq_spin(&t->line->lock);

	if (t->masked) {
		t->masked = 0;
		t->line->maskers--;
		iceirq_line_apply(t->line);
	}
	iceirq_unspin(&t->line->lock, was);
}

bool
iceirq_polling(iceirq_t *t)
{
	for (; t != NULL; t = t->parent) {
		if (t->dead || (t->line != NULL && t->line->tripped)) {
			return true;
		}
		if (t->parent == NULL) {
			return false;
		}
	}
	return true;
}

static int iceirq_nap;          /* the event of a wait without a client (nobody wakes it) */

bool
iceirq_wait(iceirq_t *t, uint32_t timeout_ms, uint32_t leeway_ms)
{
	const wait_timeout_urgency_t urgency = leeway_ms ? TIMEOUT_URGENCY_SYS_NORMAL | TIMEOUT_URGENCY_LEEWAY :
	    TIMEOUT_URGENCY_SYS_NORMAL;
	uint32_t seen, g;

	if (t == NULL) {
		if (timeout_ms != 0) {
			assert_wait_timeout_with_leeway((event_t)&iceirq_nap, THREAD_UNINT, urgency, timeout_ms, leeway_ms, NSEC_PER_MSEC);
			(void)thread_block(THREAD_CONTINUE_NULL);
		}
		return false;
	}
	seen = t->seen;
	g = os_atomic_load(&t->gen, acquire);
	if (g == seen) {
		if (timeout_ms != 0) {
			assert_wait_timeout_with_leeway((event_t)&t->gen, THREAD_UNINT, urgency, timeout_ms, leeway_ms, NSEC_PER_MSEC);
		} else {
			assert_wait((event_t)&t->gen, THREAD_UNINT);
		}
		g = os_atomic_load(&t->gen, acquire);
		if (g != seen) {
			clear_wait(current_thread(), THREAD_AWAKENED);
		} else {
			(void)thread_block(THREAD_CONTINUE_NULL);
			g = os_atomic_load(&t->gen, acquire);
		}
	}
	t->seen = g;
	if (g != seen) {
		return true;
	}
	os_atomic_inc(&t->timeouts, relaxed);
	return false;
}

/* MissGuard (PianoIrq.h :164-177), with the run also ended by a timeout whose source was not pending */
void
iceirq_note_pending(iceirq_t *t, bool pending_at_timeout)
{
	if (t == NULL) {
		return;
	}
	if (!pending_at_timeout) {
		t->miss_run = 0;
		return;
	}
	if (t->dead || t->masked || iceirq_polling(t)) {
		return;
	}
	if (++t->miss_run < ICEIRQ_MISS_LIMIT) {
		return;
	}
	t->dead = true;
	iceirq_mask(t);
	printf("iceirq: %s: no interrupt in %u timed-out waits in a row with the source pending: dead, polling for good\n",
	    t->name, ICEIRQ_MISS_LIMIT);
}

iceirq_t *
iceirq_child(iceirq_t *parent, const char *name, void (*mask)(void *ctx, bool masked), void *ctx)
{
	struct iceirq *t;

	if (parent == NULL || ml_at_interrupt_context()) {
		return NULL;
	}
	iceirq_start();
	t = iceirq_alloc(sizeof(*t));
	if (t == NULL) {
		return NULL;
	}
	strlcpy(t->name, name != NULL ? name : "?", sizeof(t->name));
	t->parent = parent;
	t->maskfn = mask;
	t->maskctx = ctx;
	iceirq_register(t);
	return t;
}

void *
iceirq_child_ctx(iceirq_t *t)
{
	return t != NULL ? t->maskctx : NULL;
}

/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)
/* the minute line (thread call): one line per live client, the counts since the last one; and a storm said once */
static void
iceirq_minute(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	for (struct iceirq_line *line = os_atomic_load(&iceirq_lines, acquire); line != NULL; line = line->next) {
		if (line->tripped && !line->storm_said) {
			struct iceirq *c = os_atomic_load(&line->clients, acquire);

			line->storm_said = true;
			printf("iceirq: %s: STORM: more than %u entries nobody claimed within %u ms on INTID %u: the line is masked "
			    "for good, its clients poll (%llu entries, %llu empty)\n", c != NULL ? c->name : "?", ICEIRQ_STORM_LIMIT,
			    ICEIRQ_STORM_MS, line->intid, line->entries, line->empty);
		}
	}
	if (iceirq_log_s != 0xffffffffu && iceirq_log_s != 0) {
		/* (QUIET8: no client lines; the storm line above and the timer stay) */
		for (struct iceirq *t = hakios_icequiet(ICEQUIET_STATS) ? NULL : os_atomic_load(&iceirq_all, acquire); t != NULL; t = t->all) {
			const uint64_t irqs = t->irqs, kicks = os_atomic_load(&t->kicks, relaxed), tos = os_atomic_load(&t->timeouts, relaxed);
			uint64_t empty = 0;

			if (os_atomic_load(&t->gone, relaxed)) {
				continue;
			}
			if (t->line != NULL && t->line->clients == t) {
				empty = t->line->empty - t->line->empty_said;   /* (said with the line's first client) */
				t->line->empty_said = t->line->empty;
			}
			printf("iceirq: %s: irq %llu, kicks %llu, empty %llu, timeouts %llu, mode %s\n", t->name, irqs - t->s_irqs,
			    kicks - t->s_kicks, empty, tos - t->s_timeouts, iceirq_polling(t) ? "poll" : "irq");
			t->s_irqs = irqs;
			t->s_kicks = kicks;
			t->s_timeouts = tos;
		}
		uint64_t deadline;

		clock_interval_to_deadline(iceirq_log_s, NSEC_PER_SEC, &deadline);
		(void)thread_call_enter_delayed(iceirq_call, deadline);
	}
}

#else /* !GENERIC_GIC_V3_IRQ: no GIC driver of ours; every attach refused, the rest does nothing (wait sleeps) */

iceirq_t *
iceirq_attach(__unused const char *name, __unused uint32_t intid, __unused uint32_t flags, __unused iceirq_handler_t handler,
    __unused void *ctx)
{
	return NULL;
}
void iceirq_detach(__unused iceirq_t *t) {}
void iceirq_mask(__unused iceirq_t *t) {}
void iceirq_unmask(__unused iceirq_t *t) {}
void iceirq_kick(__unused iceirq_t *t) {}
bool iceirq_polling(__unused iceirq_t *t) { return true; }
void iceirq_note_pending(__unused iceirq_t *t, __unused bool pending) {}
iceirq_t *iceirq_child(__unused iceirq_t *p, __unused const char *n, __unused void (*m)(void *, bool), __unused void *c) { return NULL; }
void *iceirq_child_ctx(__unused iceirq_t *t) { return NULL; }
static int iceirq_nap;
bool
iceirq_wait(__unused iceirq_t *t, uint32_t timeout_ms, __unused uint32_t leeway_ms)
{
	if (timeout_ms != 0) {
		assert_wait_timeout((event_t)&iceirq_nap, THREAD_UNINT, timeout_ms, NSEC_PER_MSEC);
		(void)thread_block(THREAD_CONTINUE_NULL);
	}
	return false;
}

#endif /* GENERIC_GIC_V3_IRQ */
