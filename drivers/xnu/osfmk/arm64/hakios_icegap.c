/*
 * iceland icegap (default 0, a test word, NOT built in): a read-only census of every WindowServer frame gap while it is going on.
 *
 * The question: during a scripted window drag WindowServer (always on cpu6) shows about five swap-to-swap gaps of ~94 ms per drag
 * (iceft's "slow: vv"), yet it uses only ~2 ms of CPU across a gap: it is waiting, not working. This answers, from the kernel and
 * into the log, for each gap over the trigger: what ran on cpu6, what the interrupt side did to cpu6, what the scheduler held,
 * and where each WindowServer thread was blocked, taken WHILE the gap was still open.
 *
 *   icegap=1             arms it (code default 0; nothing is allocated, no thread call exists without it)
 *   icegap_from=<s>      uptime the watch starts (default 230);  icegap_to=<s> where it ends (default 420)
 *   icegap_ms=<ms>       a gap is census-worthy once the last WindowServer swap is this old (default 50, 10..250)
 *   icegap_n=<n>         gaps censused at most (default 8, 1..64)
 *   icegap_stall=<n>     WindowServer stack snapshots at most per boot (default 3, 0..16; 0: none)
 *
 * How: a thread call every 10 ms inside the window reads the time of WindowServer's last swap from iceft (iceft=1 is needed:
 * hakios_ft_last_swaps in hakios_frametime.c; without it nothing is ever opened). A gap is opened when that swap is older than
 * icegap_ms and the swap before it was less than 250 ms earlier (a running stream, not an idle spell). At the opening it takes
 * the first sample, the baseline of cpu6's counters, and (quota left) the stack snapshot: icestall's own sampler, exported as
 * icestall_sample_proc_now (rows "icestall: K|T|U G<n> WindowServer[pid] ..."). Every following tick, until the next swap arrives
 * (or 300 ms), it samples cpu6 (up to 16): the running thread (tid, task and thread name), whether the processor is idle, its
 * scheduler priority and thread state, how long it has run, cpu6's own run queue, the pset's run queue (and the clutch root's
 * and the realtime queue's thread counts), cpu6's next timer deadline, and whether this very thread call ran on cpu6 ("self=1":
 * the sample then shows the census, not a WindowServer-side thread). At the close it prints, prefixed "icegap:", one header (gap
 * number, start uptime, length, whether the swap ended it), the samples, one line with cpu6's per-cpu counter deltas (irq / ipi /
 * timer / undef / unaligned / vfp / data and instruction aborts) and "iceirq: census:" for the interrupt side (gic_v3_irq.c's
 * S16-K7 census, built in on: cpu6's timer / signal / stop / SPI / unhandled counts and, per attached line, the count on cpu6 and
 * on all cores, only lines that moved). The counters' deltas end at the last tick that still saw the gap open.
 *
 * Read only: no thread is suspended, nothing is written to a device or to any state of another subsystem; the scheduler and timer
 * fields are read without their locks (a torn read shows as an odd line, never as a fault: the thread and processor structures
 * stay mapped); the stack snapshot is icestall's, try-locks only. Nothing here runs from interrupt context, nothing blocks in
 * the tick (the one allocation, of 3 KB, is made at the first tick of the window). Log volume: at most icegap_n x ~22 lines, and
 * icegap_stall x one icestall pass. A boot without icegap=1 pays one parse of the word at startup and holds 6 words of __DATA.
 */
#include <kern/clock.h>
#include <kern/cpu_data.h>
#include <kern/cpu_number.h>
#include <kern/kalloc.h>
#include <kern/misc_protos.h>
#include <kern/processor.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <arm/cpu_data_internal.h>
#include <pexpert/pexpert.h>
#include <os/atomic_private.h>
#include <arm64/iceirq.h>
#include <string.h>

struct proc;
extern void *get_bsdtask_info(task_t);
extern void proc_name_kdp(struct proc *, char *, int);
extern void bsd_getthreadname(void *uth, char *buffer);
/* hakios_frametime.c (iceft=1): mach time of WindowServer's last swap and of the one before it; false: iceft off / none yet */
extern bool hakios_ft_last_swaps(uint64_t *last, uint64_t *prev);
/* hakios_iceland_stall.c: one icestall pass over the named process now, rows tagged TAG; false: busy or not found */
extern bool icestall_sample_proc_now(const char *name, const char *tag);
/* gic_v3_irq.c (S16-K7 census, iceirq_cpucount): the counters of CORE; false when the census is off */
extern bool iceirq_census_snap(struct iceirq_census *s, uint32_t core) __attribute__((weak_import));
extern void iceirq_census_say(const struct iceirq_census *a, const struct iceirq_census *b, uint32_t core, uint32_t gap)
__attribute__((weak_import));

#define IG_CPU          6u              /* the core WindowServer's frame work runs on ('w: cpu' of iceft) */
#define IG_SAMPLES      16u
#define IG_TICK_MS      10u
#define IG_MAX_MS       300u            /* a gap still open after this is closed as "no swap" */
#define IG_STREAM_US    250000ull       /* a swap more than this after the one before it starts an idle spell (iceft's FT_IDLE_US) */
#define IG_NONE         INT64_MIN

struct ig_sample {
	uint32_t at_us;                 /* since the last swap */
	uint32_t state;                 /* thread->state */
	uint64_t tid, on_us;            /* the running thread, how long it has run (processor->last_dispatch) */
	int64_t  tmr_us;                /* cpu6's next timer pop from now; IG_NONE: none armed */
	int32_t  rq, pset_rq, clutch, rt;
	int16_t  pri, bpri;
	uint8_t  pstate, idle, self, none;
	char     task[20], tname[20];
};

struct ig_cpustat {
	uint64_t irq, ipi, timer, undef, unal, vfp, dabt, iabt;
};

struct ig {
	struct ig_sample  s[IG_SAMPLES];
	struct iceirq_census ca, cb;
	struct ig_cpustat sa, sb;
	uint64_t open_v, seen_v;        /* the swap the open gap follows; the one whose gap was last closed */
	uint32_t ns, seq, stalls, b_us;
	uint8_t  open, cen_ok, stack;   /* stack: 0 none (quota or word), 1 taken, 2 busy / not found */
};

static struct ig *ig;
static thread_call_t ig_call;
static uint32_t ig_from, ig_to, ig_ms, ig_n, ig_stall, ig_done;

static uint64_t
ig_ns(uint64_t abs)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(abs, &ns);
	return ns;
}

static void
ig_rearm(void)
{
	uint64_t deadline;

	clock_interval_to_deadline(IG_TICK_MS, NSEC_PER_MSEC, &deadline);
	(void)thread_call_enter_delayed(ig_call, deadline);
}

static void
ig_stat(struct ig_cpustat *o)
{
	cpu_data_t *cd = cpu_datap((int)IG_CPU);

	memset(o, 0, sizeof(*o));
	if (cd == NULL) {
		return;
	}
	o->irq = cd->cpu_stat.irq_ex_cnt;
	o->ipi = cd->cpu_stat.ipi_cnt;
	o->timer = cd->cpu_stat.timer_cnt;
	o->undef = cd->cpu_stat.undef_ex_cnt;
	o->unal = cd->cpu_stat.unaligned_cnt;
	o->vfp = cd->cpu_stat.vfp_cnt;
	o->dabt = cd->cpu_stat.data_ex_cnt;
	o->iabt = cd->cpu_stat.instr_ex_cnt;
}

/* the latest counters seen while the gap was still open (the delta's end) */
static void
ig_snap_b(struct ig *g, uint64_t now)
{
	ig_stat(&g->sb);
	if (g->cen_ok && &iceirq_census_snap != NULL) {
		(void)iceirq_census_snap(&g->cb, IG_CPU);
	}
	g->b_us = (uint32_t)(ig_ns(now - g->open_v) / 1000);
}

/* one look at cpu6 (read only, no locks) */
static void
ig_sample(struct ig *g, uint64_t now)
{
	struct ig_sample *s;
	processor_t pr = cpu_to_processor((int)IG_CPU);
	cpu_data_t *cd = cpu_datap((int)IG_CPU);
	thread_t th;

	if (g->ns >= IG_SAMPLES) {
		return;
	}
	s = &g->s[g->ns++];
	memset(s, 0, sizeof(*s));
	s->at_us = (uint32_t)(ig_ns(now - g->open_v) / 1000);
	s->tmr_us = IG_NONE;
	if (pr == PROCESSOR_NULL) {
		s->none = 1;
		return;
	}
	th = pr->active_thread;
	s->pstate = (uint8_t)pr->state;
	s->idle = (th == pr->idle_thread);
	s->self = (th == current_thread());
	if (th != THREAD_NULL) {
		task_t tk = get_threadtask(th);
		struct uthread *ut = get_bsdthread_info(th);
		struct proc *p = tk != TASK_NULL ? get_bsdtask_info(tk) : NULL;

		s->tid = th->thread_id;
		s->state = (uint32_t)th->state;
		s->pri = (int16_t)th->sched_pri;
		s->bpri = (int16_t)th->base_pri;
		if (p != NULL) {
			proc_name_kdp(p, s->task, sizeof(s->task));
		}
		if (ut != NULL) {
			char full[64];

			full[0] = '\0';
			bsd_getthreadname(ut, full);
			full[sizeof(full) - 1] = '\0';
			strlcpy(s->tname, full, sizeof(s->tname));
		}
	}
	if (pr->last_dispatch != 0 && now > pr->last_dispatch) {
		s->on_us = ig_ns(now - pr->last_dispatch) / 1000;
	}
	s->rq = pr->runq.count;
	if (pr->processor_set != NULL) {
		processor_set_t ps = pr->processor_set;

		s->pset_rq = ps->pset_runq.count;
		s->rt = os_atomic_load(&ps->rt_runq.count, relaxed);
#if CONFIG_SCHED_CLUTCH
		s->clutch = ps->pset_clutch_root.scr_thr_count;
#else
		s->clutch = -1;
#endif
	}
	if (cd != NULL && cd->rtcPop != EndOfAllTime) {
		const uint64_t pop = cd->rtcPop;

		s->tmr_us = pop >= now ? (int64_t)(ig_ns(pop - now) / 1000) : -(int64_t)(ig_ns(now - pop) / 1000);
	}
}

/* NEXT_V: the swap that ended the gap (0: none came within IG_MAX_MS) */
static void
ig_close(struct ig *g, uint64_t now, uint64_t next_v)
{
	const uint64_t open_ns = ig_ns(g->open_v);
	const uint64_t len_ms = ig_ns((next_v != 0 ? next_v : now) - g->open_v) / 1000000ull;
	const struct ig_cpustat *a = &g->sa, *b = &g->sb;

	printf("icegap: #%u start %llu.%03llu s, gap %llu ms%s, %u samples (cpu%u), WindowServer stack %s\n", g->seq,
	    open_ns / NSEC_PER_SEC, (open_ns / NSEC_PER_MSEC) % 1000, len_ms, next_v != 0 ? "" : "+ (no swap within the cap)", g->ns,
	    IG_CPU, g->stack == 1 ? "taken (icestall rows tagged G<n>)" : g->stack == 2 ? "not taken (icestall busy or WindowServer not found)" :
	    "not asked (quota)");
	for (uint32_t i = 0; i < g->ns; i++) {
		const struct ig_sample *s = &g->s[i];
		char tmr[24];

		if (s->tmr_us == IG_NONE) {
			strlcpy(tmr, "none", sizeof(tmr));
		} else {
			snprintf(tmr, sizeof(tmr), "%s%lluus", s->tmr_us < 0 ? "-" : "+",
			    (unsigned long long)(s->tmr_us < 0 ? -s->tmr_us : s->tmr_us));
		}
		printf("icegap: #%u s%u +%ums cpu%u %s tid=%llx %s/'%s' pri=%d/%d st=%x on=%lluus ps=%u rq=%d pset=%d clutch=%d rt=%d tmr=%s%s\n",
		    g->seq, i + 1, s->at_us / 1000, IG_CPU, s->none ? "NOPROC" : s->idle ? "IDLE" : "run", s->tid, s->task, s->tname,
		    s->pri, s->bpri, s->state, s->on_us, s->pstate, s->rq, s->pset_rq, s->clutch, s->rt, tmr, s->self ? " self=1" : "");
	}
	printf("icegap: #%u cpu%u counters +0..+%ums: irq %llu ipi %llu timer %llu undef %llu unaligned %llu vfp %llu dabt %llu iabt %llu\n",
	    g->seq, IG_CPU, g->b_us / 1000, b->irq - a->irq, b->ipi - a->ipi, b->timer - a->timer, b->undef - a->undef,
	    b->unal - a->unal, b->vfp - a->vfp, b->dabt - a->dabt, b->iabt - a->iabt);
	if (g->cen_ok && &iceirq_census_say != NULL) {
		iceirq_census_say(&g->ca, &g->cb, IG_CPU, g->seq);
	} else {
		printf("iceirq: census: gap #%u: not available (iceirq_cpucount=0 or no GIC census)\n", g->seq);
	}
	g->seen_v = g->open_v;
	g->open = 0;
}

static void
ig_finish(struct ig *g, uint64_t up_ns)
{
	if (ig_done++ != 0) {
		return;
	}
	printf("icegap: done at %llu.%03llu s: window %u..%u s, %u gaps over %u ms censused (cap %u), %u WindowServer stack snapshots "
	    "(cap %u)\n", up_ns / NSEC_PER_SEC, (up_ns / NSEC_PER_MSEC) % 1000, ig_from, ig_to, g != NULL ? g->seq : 0, ig_ms, ig_n,
	    g != NULL ? g->stalls : 0, ig_stall);
}

static void
ig_tick(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	const uint64_t now = mach_absolute_time(), up = ig_ns(now);
	uint64_t last = 0, prev = 0;
	struct ig *g = ig;

	if (up >= (uint64_t)ig_to * NSEC_PER_SEC || (g != NULL && !g->open && g->seq >= ig_n)) {
		if (g != NULL && g->open) {
			ig_close(g, now, 0);
		}
		ig_finish(g, up);
		return;
	}
	if (g == NULL) {
		g = kalloc_data(sizeof(*g), Z_WAITOK | Z_ZERO);
		if (g == NULL) {
			printf("icegap: no memory: off\n");
			return;
		}
		ig = g;
	}
	if (!hakios_ft_last_swaps(&last, &prev)) {
		ig_rearm();             /* iceft is not up yet (or off): nothing to compare */
		return;
	}
	if (g->open) {
		if (last != g->open_v) {
			ig_close(g, now, last);
		} else if (ig_ns(now - g->open_v) > (uint64_t)IG_MAX_MS * NSEC_PER_MSEC) {
			ig_close(g, now, 0);
		} else {
			ig_sample(g, now);
			ig_snap_b(g, now);
		}
	}
	if (!g->open && last != 0 && prev != 0 && last > prev && last != g->seen_v && now > last &&
	    ig_ns(last - prev) / 1000 < IG_STREAM_US && ig_ns(now - last) > (uint64_t)ig_ms * NSEC_PER_MSEC) {
		g->open = 1;
		g->open_v = last;
		g->seq++;
		g->ns = 0;
		g->stack = 0;
		g->cen_ok = (&iceirq_census_snap != NULL) && iceirq_census_snap(&g->ca, IG_CPU);
		g->cb = g->ca;
		ig_stat(&g->sa);
		g->sb = g->sa;
		ig_sample(g, now);
		if (g->stalls < ig_stall) {
			char tag[12];

			snprintf(tag, sizeof(tag), "G%u", g->seq);
			if (icestall_sample_proc_now("WindowServer", tag)) {
				g->stalls++;
				g->stack = 1;
			} else {
				g->stack = 2;
			}
		}
		ig_snap_b(g, mach_absolute_time());
	}
	ig_rearm();
}

__startup_func
static void
ig_init(void)
{
	uint32_t on = 0;
	uint64_t deadline;

	PE_parse_boot_argn("icegap", &on, sizeof(on));
	if (on == 0) {
		return;
	}
	ig_from = 230;
	ig_to = 420;
	ig_ms = 50;
	ig_n = 8;
	ig_stall = 3;
	PE_parse_boot_argn("icegap_from", &ig_from, sizeof(ig_from));
	PE_parse_boot_argn("icegap_to", &ig_to, sizeof(ig_to));
	PE_parse_boot_argn("icegap_ms", &ig_ms, sizeof(ig_ms));
	PE_parse_boot_argn("icegap_n", &ig_n, sizeof(ig_n));
	PE_parse_boot_argn("icegap_stall", &ig_stall, sizeof(ig_stall));
	ig_ms = ig_ms < 10 ? 10 : (ig_ms > 250 ? 250 : ig_ms);
	ig_n = ig_n < 1 ? 1 : (ig_n > 64 ? 64 : ig_n);
	ig_stall = ig_stall > 16 ? 16 : ig_stall;
	if (ig_to <= ig_from) {
		ig_to = ig_from + 1;
	}
	ig_call = thread_call_allocate(ig_tick, NULL);
	if (ig_call == NULL) {
		return;
	}
	nanoseconds_to_absolutetime((uint64_t)ig_from * NSEC_PER_SEC, &deadline);
	(void)thread_call_enter_delayed(ig_call, deadline);
	printf("icegap: armed (icegap=1, read only): a census of every WindowServer swap gap over %u ms (needs iceft=1), from %u to %u s, "
	    "at most %u gaps and %u WindowServer stack snapshots, cpu%u sampled every %u ms\n", ig_ms, ig_from, ig_to, ig_n, ig_stall,
	    IG_CPU, IG_TICK_MS);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, ig_init);
