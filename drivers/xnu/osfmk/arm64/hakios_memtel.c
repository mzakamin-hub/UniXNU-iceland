/*
 * iceland macOS port, gains1 (21 Nov): the memory telemetry for the login-burst spike (STATE 0z132: wired 1.2 GB ->
 * 6.0 GB for about a minute after the login, the compressor left holding 1.7 GB, kernel_task 4.26 GB -- the owner of
 * the wired pages unknown, kernel side).
 *
 *   icemem=<s>      every s seconds (built in as icemem=5 for the gains kit; icemem=0 on a line turns it off), from
 *                   redwood_input_init until icemem_for seconds after boot
 *   icemem_for=<s>  how long, in seconds since boot (default 900: the whole of a kit's 840-s window, the login and
 *                   the autofix restart's double session start included)
 *
 * Each round prints three lines, prefixed "icemem:":
 *   t=<s> pages: wired, free, active, inactive, speculative (MB); the compressor (MB resident, MB of data, pages in);
 *         zones (wired MB, allocated MB); kalloc large (MB); IOKit (IOMalloc incl. aligned + contiguous MB, pageable
 *         MB, containers MB, OSObject MB: Apple's IOALLOCDEBUG counters, iokit/Kernel/IOKitDebug.cpp); the GPU driver
 *         (spaces, page-table KB, mapped MB = the valid 4 KB entries of every client's window; the icegpu device's
 *         kernel KB / wired-import KB: bsd/dev/hakios_iceland_gpu.c hakios_iceland_gpu_mem_row)
 *   t=<s> zones: the five largest zones by wired MB
 *   t=<s> wired by: the five largest wired allocation sites (a VM tag, a kext's bundle id, a named site or a kernel
 *         site), MB -- the line that names the spike's owner
 * and at the end one line with the peak wired and when it was seen.
 *
 * No state outside the thread: the record is on its stack (osfmk/arm64/hakios_memtel.h; filled by vm_resident.c's
 * iceland_memsnap_take), so __DATA does not grow by a byte. Reads only; the GPU row holds the GPU's submit lock for
 * the length of its table walk (the valid-entry count of the windows in use).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <kern/misc_protos.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <arm64/hakios_memtel.h>

/* iokit/Kernel/IOKitDebug.cpp (IOALLOCDEBUG=1 in every iokit build: iokit/conf/Makefile.template) */
extern size_t debug_malloc_size, debug_iomalloc_size, debug_container_malloc_size;
extern vm_size_t debug_iomallocpageable_size;
/* bsd/dev/hakios_iceland_gpu.c */
extern void hakios_iceland_gpu_mem_row(uint32_t *spaces_used, uint64_t *table_bytes, uint64_t *mapped_pages,
    uint64_t *dev_kernel, uint64_t *dev_wired);
/* iokit/Kernel/AGXAccelerator.cpp (gains1 P6): one line of the GPU clients' buffers by process */
extern void agx_mem_row(uint64_t t);

void hakios_memtel_init(void);

#define MB(bytes)       ((unsigned)((bytes) >> 20))
#define PMB(pages)      ((unsigned)(((uint64_t)(pages) * PAGE_SIZE) >> 20))

static uint64_t
memtel_uptime_s(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_SEC;
}

static void
memtel_thread(void *arg, wait_result_t wr __unused)
{
	const uint32_t every = (uint32_t)(uintptr_t)arg;
	uint32_t until = 900;
	uint64_t peak = 0, peak_at = 0, rounds = 0;
	struct iceland_memsnap m;

	(void)PE_parse_boot_argn("icemem_for", &until, sizeof(until));
	printf("icemem: every %u s until %u s after boot: pages, compressor, zones, kalloc large, IOKit, the GPU; the five "
	    "largest zones and wired sites\n", every, until);
	for (;;) {
		const uint64_t t = memtel_uptime_s();
		uint32_t spaces = 0;
		uint64_t tables = 0, mapped = 0, dev_kernel = 0, dev_wired = 0;

		if (t > until) {
			break;
		}
		iceland_memsnap_take(&m);
		hakios_iceland_gpu_mem_row(&spaces, &tables, &mapped, &dev_kernel, &dev_wired);
		rounds++;
		if (m.wired > peak) {
			peak = m.wired;
			peak_at = t;
		}
		printf("icemem: t=%llu pages MB: wired %u free %u active %u inactive %u spec %u; compressor %u MB for %u MB "
		    "(%llu pages in); zones %u MB wired %u alloc; kalloc.large %u; iokit malloc %u pageable %u containers %u "
		    "osobject %u; gpu %u spaces, tables %u KB, mapped %u MB, dev %u KB + wired %u KB\n", t, PMB(m.wired),
		    PMB(m.free), PMB(m.active), PMB(m.inactive), PMB(m.speculative), PMB(m.cmp_resident), MB(m.cmp_bytes),
		    m.cmp_pages_in, MB(m.zones_wired), MB(m.zones_alloc), MB(m.kalloc_large), MB(debug_iomalloc_size),
		    MB(debug_iomallocpageable_size), MB(debug_container_malloc_size), MB(debug_malloc_size), spaces,
		    (unsigned)(tables >> 10), MB(mapped * 4096), (unsigned)(dev_kernel >> 10), (unsigned)(dev_wired >> 10));
		printf("icemem: t=%llu zones MB: %s %u, %s %u, %s %u, %s %u, %s %u\n", t, m.zone_name[0], MB(m.zone_bytes[0]),
		    m.zone_name[1], MB(m.zone_bytes[1]), m.zone_name[2], MB(m.zone_bytes[2]), m.zone_name[3],
		    MB(m.zone_bytes[3]), m.zone_name[4], MB(m.zone_bytes[4]));
		printf("icemem: t=%llu wired by MB: %s %u, %s %u, %s %u, %s %u, %s %u\n", t, m.tag_name[0], MB(m.tag_bytes[0]),
		    m.tag_name[1], MB(m.tag_bytes[1]), m.tag_name[2], MB(m.tag_bytes[2]), m.tag_name[3], MB(m.tag_bytes[3]),
		    m.tag_name[4], MB(m.tag_bytes[4]));
		agx_mem_row(t);         /* gains1 P6: the GPU clients by process (silent without a client) */
		delay_for_interval(every * 1000, NSEC_PER_MSEC);
	}
	printf("icemem: done after %llu rounds: the peak wired %u MB at t=%llu s\n", rounds, PMB(peak), peak_at);
	thread_terminate_self();
}

/*
 * render1 (21 Nov), icerender=<s> (default off; from icerender_from=<s> after boot, default 300; thread rows only for a
 * process with >= 5 % of a CPU): every s seconds, where the CPU and the GPU clients' kernel time go,
 * for the owner's "any movement is glitchy" and the RAM/CPU utilisation question (runs/render1/REPORT.md):
 *   icerender: t=<s> cpu busy %: each CPU's busy share (cpu0-5 = SCMI domain 0, cpu6-7 = domain 1, the 4.6 GHz pair),
 *              the last SwapEnd and the last finger down (ms ago), the GPU interrupts and fence waits (woken / polled)
 *   icerender: t=<s> top: the six processes with the most CPU over the window (share of one CPU, user/system)
 *   icerender: t=<s> <name>[pid] threads over <ms>: the top three processes' four busiest threads each, measured over
 *              a 1-s sub-window right after the window: name or tid, user/system ms, the CPU it last ran on, priority
 *   icerender: agx ...: AGXAccelerator.cpp agx_render_rows (submissions, the page-attribute walk, fence waits, buffers)
 * Reads only; the tasks list lock is held for one pass over the tasks (no thread walk under it), each of the top three
 * tasks is referenced, then walked under its own lock. Every byte of state is the thread's heap block: __DATA does not
 * grow. Its own cost is printed in the cpu line ("self").
 */
#include <kern/kalloc.h>
#include <machine/machine_routines.h>
#include <kern/processor.h>
#include <kern/task.h>
#include <kern/recount.h>

extern void agx_render_rows(void);
extern void hakios_iceland_gpu_waitstat(uint32_t *irqs, uint32_t *masked, uint32_t *woken, uint32_t *polled);
extern uint64_t hakios_cpu_idle_mach(int cpu);
extern volatile uint64_t hakios_ui_swap_at, hakios_ui_touch_at;
struct proc;
extern void *get_bsdtask_info(task_t);
extern int proc_pid(struct proc *);
extern void proc_name_kdp(struct proc *, char *, int);

#define RENDER_PROCS    1024u
#define RENDER_THREADS  512u
#define RENDER_TOP      6
#define RENDER_DEEP     3
struct render_proc {
	task_t task;                    /* valid only while tasks_threads_lock is held (the pass), or referenced (deep) */
	int pid;
	uint64_t total, user, sys, delta, dsys;
	char name[20];                  /* proc_name_kdp's copy, taken in the pass */
};
struct render_thr {
	uint64_t tid, user, sys;
};
struct render_state {
	struct render_proc prev[RENDER_PROCS], now[RENDER_PROCS];
	uint32_t prev_n, now_n;
	struct render_thr tprev[RENDER_THREADS];      /* the sub-window's first look */
	uint32_t tprev_n;
	uint64_t idle_last[8];
	uint32_t gpu_last[4];
	char line[400];
};

static uint64_t
render_ms(uint64_t abs)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(abs, &ns);
	return ns / NSEC_PER_MSEC;
}

/* append to s->line at AT (snprintf's would-be length clamped to the line, so a full line stays full and terminated) */
static size_t
render_clamp(const struct render_state *s, size_t at, int n)
{
	if (n < 0) {
		return at;
	}
	at += (size_t)n;
	return at < sizeof(s->line) ? at : sizeof(s->line);
}
#define render_add(s, at, ...) render_clamp((s), (at), snprintf((s)->line + (at), sizeof((s)->line) - (at), __VA_ARGS__))

/*
 * The four busiest threads of one referenced task over a 1-s sub-window (its lock held for each walk): SNAP takes the
 * first look (each thread's totals into s->tprev), the second call (SNAP false, SPAN the sub-window) compares and prints.
 */
static void
render_threads(struct render_state *s, task_t task, int pid, const char *pname, bool snap, uint64_t span, uint64_t t)
{
	struct {
		uint64_t tid, d, du, ds, ev;
		int cpu, pri;
		char name[20];
	} best[4];
	thread_t th;
	uint32_t n = 0;
	size_t at;

	bzero(best, sizeof(best));
	task_lock(task);
	queue_iterate(&task->threads, th, thread_t, task_threads) {
		const struct recount_times_mach tm = recount_thread_times(th);
		const uint64_t tid = thread_tid(th);
		uint64_t pu = 0, ps = 0;
		bool seen = false;

		if (th->state & TH_IDLE) {
			continue;               /* a core's idle thread (kernel_task's rows in r1 were all "idle #n") */
		}
		n++;
		if (snap) {
			/* the first look of the 1-s sub-window: each thread's totals now */
			if (s->tprev_n < RENDER_THREADS) {
				s->tprev[s->tprev_n].tid = tid;
				s->tprev[s->tprev_n].user = tm.rtm_user;
				s->tprev[s->tprev_n].sys = tm.rtm_system;
				s->tprev_n++;
			}
			continue;
		}
		for (uint32_t i = 0; i < s->tprev_n; i++) {
			if (s->tprev[i].tid == tid) {
				pu = s->tprev[i].user;
				ps = s->tprev[i].sys;
				seen = true;
				break;
			}
		}
		if (!seen || tm.rtm_user < pu || tm.rtm_system < ps) {
			continue;               /* born inside the sub-window: not counted */
		}
		const uint64_t du = tm.rtm_user - pu, ds = tm.rtm_system - ps, d = du + ds;
		for (int k = 0; k < 4; k++) {
			if (d > best[k].d) {
				memmove(&best[k + 1], &best[k], (size_t)(3 - k) * sizeof(best[0]));
				best[k].tid = tid;
				best[k].d = d;
				best[k].du = du;
				best[k].ds = ds;
				best[k].cpu = th->last_processor != PROCESSOR_NULL ? th->last_processor->cpu_id : -1;
				best[k].pri = th->sched_pri;
				/*
				 * r4: what an unnamed thread waits on (kernel_task's tid 261/266 in r2/r3): the wait event, unslid when it is
				 * a kernel image address (a driver's static: llvm-nm the unstripped kernel), 0 when heap or not waiting
				 */
				best[k].ev = (uint64_t)VM_KERNEL_UNSLIDE((vm_offset_t)th->wait_event);
				{
					char full[64];  /* MAXTHREADNAMESIZE: bsd_getthreadname copies that much */

					thread_get_thread_name(th, full);
					full[sizeof(full) - 1] = 0;
					strlcpy(best[k].name, full, sizeof(best[k].name));
				}
				break;
			}
		}
	}
	task_unlock(task);
	if (snap) {
		return;
	}
	at = render_add(s, 0, "icerender: t=%llu %s[%d] %u threads over %llu ms:", t, pname, pid, n, render_ms(span));
	for (int k = 0; k < 4 && best[k].d != 0; k++) {
		const uint64_t share = span ? best[k].d * 1000 / span : 0;

		if (best[k].name[0] != 0) {
			at = render_add(s, at, " %s", best[k].name);
		} else if (best[k].ev != 0) {
			at = render_add(s, at, " tid %llu ev %#llx", best[k].tid, best[k].ev);
		} else {
			at = render_add(s, at, " tid %llu", best[k].tid);
		}
		at = render_add(s, at, " %llu.%llu%% (%llu/%llu ms) cpu%d pri %d;", share / 10, share % 10,
		    render_ms(best[k].du), render_ms(best[k].ds), best[k].cpu, best[k].pri);
	}
	printf("%s\n", s->line);
}

static void
render_thread(void *arg, wait_result_t wr __unused)
{
	const uint32_t every = (uint32_t)(uintptr_t)arg;
	struct render_state *s = kalloc_data(sizeof(*s), Z_WAITOK | Z_ZERO);
	const int cpus = (int)ml_get_cpu_count() < 8 ? (int)ml_get_cpu_count() : 8;
	uint64_t at_abs, self_abs = 0;

	uint32_t from = 300;

	if (s == NULL) {
		printf("icerender: no memory: off\n");
		thread_terminate_self();
	}
	/*
	 * From icerender_from seconds after boot (default 300: after the login burst and on the tablet just before the
	 * autofix restart; earlier from the line). The 1-MB message buffer is what the QEMU bar reads from one snapshot: the
	 * rows from boot on pushed its 149-s loginwindow line out of it (render1 bar of 435c461, 21 Nov).
	 */
	(void)PE_parse_boot_argn("icerender_from", &from, sizeof(from));
	printf("icerender: every %u s from %u s after boot: CPU busy per core, the top processes and their busiest threads, "
	    "the GPU clients' submissions, page walks, fence waits and buffers (render1)\n", every, from);
	while (memtel_uptime_s() < from) {
		delay_for_interval(1000, NSEC_PER_MSEC);
	}
	for (int c = 0; c < cpus; c++) {
		s->idle_last[c] = hakios_cpu_idle_mach(c);
	}
	hakios_iceland_gpu_waitstat(&s->gpu_last[0], &s->gpu_last[1], &s->gpu_last[2], &s->gpu_last[3]);
	at_abs = mach_absolute_time();
	for (;;) {
		struct render_proc deep[RENDER_DEEP];
		int top[RENDER_TOP];
		uint32_t g[4];
		size_t at;
		task_t task;

		delay_for_interval(every * 1000, NSEC_PER_MSEC);
		const uint64_t began = mach_absolute_time(), span = began - at_abs, t = memtel_uptime_s();
		at_abs = began;

		/* 1. each CPU's busy share, the UI's last swap / touch, the GPU's interrupts and waits */
		at = render_add(s, 0, "icerender: t=%llu cpu busy %%:", t);
		for (int c = 0; c < cpus; c++) {
			const uint64_t idle = hakios_cpu_idle_mach(c), di = idle - s->idle_last[c];

			s->idle_last[c] = idle;
			at = render_add(s, at, " %llu", span > di ? (span - di) * 100 / span : 0);
		}
		hakios_iceland_gpu_waitstat(&g[0], &g[1], &g[2], &g[3]);
		at = render_add(s, at, "; swap %llu ms ago, touch %llu ms ago; gpu irqs %u%s, waits woken %u polled %u; self %llu ms",
		    began > hakios_ui_swap_at ? render_ms(began - hakios_ui_swap_at) : 0, began > hakios_ui_touch_at ?
		    render_ms(began - hakios_ui_touch_at) : 0, g[0] - s->gpu_last[0], g[1] ? " (masked)" : "", g[2] - s->gpu_last[2],
		    g[3] - s->gpu_last[3], render_ms(self_abs));
		memcpy(s->gpu_last, g, sizeof(g));
		printf("%s\n", s->line);

		/* 2. one pass over the tasks: each one's CPU time against the last window's */
		s->now_n = 0;
		for (int k = 0; k < RENDER_TOP; k++) {
			top[k] = -1;
		}
		bzero(deep, sizeof(deep));
		lck_mtx_lock(&tasks_threads_lock);
		queue_iterate(&tasks, task, task_t, tasks) {
			struct proc *p = get_bsdtask_info(task);
			struct render_proc *r;

			if (s->now_n >= RENDER_PROCS) {
				break;
			}
			const struct recount_times_mach tm = recount_task_times(task);
			r = &s->now[s->now_n];
			r->task = task;
			r->pid = p != NULL ? proc_pid(p) : -1;
			strlcpy(r->name, "?", sizeof(r->name));
			if (p != NULL) {
				proc_name_kdp(p, r->name, sizeof(r->name));
			}
			r->user = tm.rtm_user;
			r->sys = tm.rtm_system;
			r->total = tm.rtm_user + tm.rtm_system;
			r->delta = r->dsys = 0;
			for (uint32_t i = 0; i < s->prev_n; i++) {
				if (s->prev[i].pid == r->pid && s->prev[i].total <= r->total) {
					r->delta = r->total - s->prev[i].total;
					r->dsys = r->sys >= s->prev[i].sys ? r->sys - s->prev[i].sys : 0;
					break;
				}
			}
			for (int k = 0; k < RENDER_TOP; k++) {
				if (top[k] < 0 || r->delta > s->now[top[k]].delta) {
					memmove(&top[k + 1], &top[k], (size_t)(RENDER_TOP - 1 - k) * sizeof(top[0]));
					top[k] = (int)s->now_n;
					break;
				}
			}
			s->now_n++;
		}
		for (int k = 0; k < RENDER_DEEP; k++) {
			/* thread rows only for a process with 5 % of a CPU or more over the window */
			if (top[k] >= 0 && s->now[top[k]].delta != 0 && s->now[top[k]].delta * 20 >= span) {
				deep[k] = s->now[top[k]];
				task_reference(deep[k].task);
			}
		}
		lck_mtx_unlock(&tasks_threads_lock);
		at = render_add(s, 0, "icerender: t=%llu top over %llu ms (share of one CPU, of it system):", t, render_ms(span));
		for (int k = 0; k < RENDER_TOP && top[k] >= 0 && s->now[top[k]].delta != 0; k++) {
			const struct render_proc *r = &s->now[top[k]];
			const uint64_t share = span ? r->delta * 1000 / span : 0, sys = span ? r->dsys * 1000 / span : 0;

			at = render_add(s, at, " %s[%d] %llu.%llu%% (%llu.%llu);", r->name, r->pid, share / 10, share % 10, sys / 10,
			    sys % 10);
		}
		printf("%s\n", s->line);
		memcpy(s->prev, s->now, sizeof(s->now[0]) * s->now_n);
		s->prev_n = s->now_n;

		/* 3. the busiest threads of the top three over a 1-s sub-window (each task referenced: it may end meanwhile) */
		s->tprev_n = 0;
		for (int k = 0; k < RENDER_DEEP; k++) {
			if (deep[k].task != TASK_NULL) {
				render_threads(s, deep[k].task, deep[k].pid, deep[k].name, true, 0, t);
			}
		}
		uint64_t sub = 0;
		{
			const uint64_t sub0 = mach_absolute_time();

			delay_for_interval(1000, NSEC_PER_MSEC);
			sub = mach_absolute_time() - sub0;

			for (int k = 0; k < RENDER_DEEP; k++) {
				if (deep[k].task == TASK_NULL) {
					continue;
				}
				render_threads(s, deep[k].task, deep[k].pid, deep[k].name, false, sub, t);
				task_deallocate(deep[k].task);
			}
		}

		/* 4. the GPU clients (AGXAccelerator.cpp) */
		agx_render_rows();
		self_abs = mach_absolute_time() - began - sub;  /* (the 1-s sub-window's sleep is not its cost) */
	}
}

static void
render_start(void)
{
	uint32_t every = 0;
	thread_t th;

	if (!PE_parse_boot_argn("icerender", &every, sizeof(every)) || every == 0) {
		return;
	}
	if (every < 2) {
		every = 2;
	}
	if (kernel_thread_start(render_thread, (void *)(uintptr_t)every, &th) != KERN_SUCCESS) {
		printf("icerender: no thread: off\n");
		return;
	}
	thread_deallocate(th);
}

/*
 * render1 (21 Nov), icesched=1|2 (default off): which idle core a woken thread gets. The 8 cores are one processor set
 * with no performance controller (GenericARMPE: "8 cores, 1 cluster, 1 processor set", Clutch), so
 * perfcontrol_cpu_preferred_bitmask stays 0 (processor.c pset_init) and choose_processor() falls back to
 * lsb_first(idle_map) (sched_prim.c, "Fall back to any remaining idle cores"): the LOWEST-numbered idle core. cpu6-7 --
 * SCMI domain 1, 768-4608 MHz, the fast pair -- get work only once cpu0-5 are all busy: the gains2 consoles' d1 at
 * 768 MHz and 0 % while d0's busiest core is at 100 %.
 * The r1 tablet run (render1 efaf0a7, 21 Nov) showed that "preferred" alone does nothing: a woken thread whose last core
 * is idle gets that core back (choose_processor's hint path, sched_prim.c "Hint is for an idle processor") before the
 * preferred map is ever read, so the load stayed on cpu0-3 (t=904: 30 35 30 28 7 4 0 0). So now:
 *   icesched=1  cpu6-7 preferred AND cpu0-5 "to be avoided" (perfcontrol_cpu_migration_bitmask): a thread waking on an
 *               idle cpu0-5 is moved to an idle cpu6-7 (the hint path's migration test), new placements take cpu6-7
 *               first, and the realtime chooser reads both masks too (sched_rt.c)
 *   icesched=2  preferred only (the efaf0a7 behaviour, for an A/B)
 * The masks are written straight into the processor set under its lock (sched_masks below). r1, r2 and the 7ead31a /
 * 9ceeaba bars went through the perfcontrol hook sched_perfcontrol_edge_cpu_rotation_bitmasks_set, which on this
 * kernel (no CONFIG_SCHED_EDGE) is the empty stub of thread_group.c's #else branch (`ret` in thread_group.o): nothing
 * was ever set, hence 9ceeaba's test B with cpu6/7 idle at every sleep and 0 rounds on them. Only with exactly 8
 * cores in one set; nothing stored.
 * icesched_test=1 (QEMU proof, any icesched): right here, synchronously before launchd, two kernel threads run 150
 * rounds of 1 ms busy + 4 ms asleep with the masks cleared, then with icesched=1's, twice (A, B, A2, B2); the cores each
 * round ran on, how often cpu6/7 were idle when a worker went to sleep, and the set's cpu / recommended / idle maps
 * are printed ("icesched: test ..."); then the configured masks are put back. Heap only.
 */
/* the two masks choose_processor / the realtime chooser read, written under the set's lock (the hook is a stub here) */
static void
sched_masks(processor_set_t ps, uint64_t preferred, uint64_t avoided)
{
	spl_t s = splsched();

	pset_lock(ps);
	ps->perfcontrol_cpu_preferred_bitmask = preferred;
	ps->perfcontrol_cpu_migration_bitmask = avoided;
	pset_unlock(ps);
	splx(s);
}

struct sched_test {
	volatile uint32_t hist[8];
	volatile uint32_t done;
	volatile uint32_t fast_idle;    /* rounds where cpu6 or cpu7 was idle and recommended as the worker went to sleep */
};

static void
sched_test_worker(void *arg, wait_result_t wr __unused)
{
	struct sched_test *st = arg;

	for (int i = 0; i < 150; i++) {
		uint64_t until = 0;

		clock_interval_to_deadline(1, NSEC_PER_MSEC, &until);
		while (mach_absolute_time() < until) {
			;                               /* 1 ms busy */
		}
		disable_preemption();
		const int c = cpu_number();
		enable_preemption();
		if (c >= 0 && c < 8) {
			OSIncrementAtomic((volatile SInt32 *)&st->hist[c]);
		}
		{
			const processor_set_t ps = processor_array[0]->processor_set;

			if ((ps->cpu_state_map[PROCESSOR_IDLE] & ps->recommended_bitmask & 0xc0) != 0) {
				OSIncrementAtomic((volatile SInt32 *)&st->fast_idle);
			}
		}
		assert_wait_timeout((event_t)st, THREAD_UNINT, 4, NSEC_PER_MSEC);
		(void)thread_block(THREAD_CONTINUE_NULL);
	}
	OSIncrementAtomic((volatile SInt32 *)&st->done);
	thread_terminate_self();
}

static void
sched_test_phase(processor_set_t pset, uint64_t preferred, uint64_t avoided, const char *what)
{
	struct sched_test *st = kalloc_data(sizeof(*st), Z_WAITOK | Z_ZERO);
	thread_t th;
	int started = 0;

	if (st == NULL) {
		return;
	}
	sched_masks(pset, preferred, avoided);
	for (int k = 0; k < 2; k++) {
		if (kernel_thread_start(sched_test_worker, st, &th) == KERN_SUCCESS) {
			thread_deallocate(th);
			started++;
		}
	}
	for (int ms = 0; ms < 10000 && (int)st->done < started; ms += 50) {
		delay_for_interval(50, NSEC_PER_MSEC);
	}
	{
		const processor_set_t ps = processor_array[0]->processor_set;

		printf("icesched: test %s (preferred %#llx avoided %#llx, read back %#llx %#llx): rounds by core cpu0..7: %u %u %u "
		    "%u %u %u %u %u (%u of %d threads done); cpu6/7 idle at %u sleeps; set cpus %#llx recommended %#llx\n", what,
		    preferred, avoided, (unsigned long long)ps->perfcontrol_cpu_preferred_bitmask,
		    (unsigned long long)ps->perfcontrol_cpu_migration_bitmask, st->hist[0], st->hist[1], st->hist[2], st->hist[3],
		    st->hist[4], st->hist[5], st->hist[6], st->hist[7], st->done, started, st->fast_idle,
		    (unsigned long long)ps->cpu_bitmask, (unsigned long long)ps->recommended_bitmask);
	}
	if ((int)st->done == started) {
		kfree_data(st, sizeof(*st));    /* (a worker still running keeps its block: never freed under it) */
	}
}

extern uint32_t iceland_gpu_pin;                /* GAIN8 item 3: osfmk/kern/sched_prim.c */
extern uint64_t iceland_gpu_lease_abs;
/* S10G-K1 HM-03 (osfmk/kern/sched_prim.c) */
extern uint32_t iceland_ws_rt;
extern uint64_t iceland_ws_window_abs;
extern void iceland_ws_report(void);
extern void hakios_vm_pressure_report(void);       /* S13-014: osfmk/vm/vm_pageout.c */
extern void hakios_abi_report(void);               /* S15 Y2: bsd/kern/subr_xxx.c */
extern uint32_t iceland_wsm_on, iceland_wsm_bind_on;    /* S13-001 */

static void
iceland_ws_thread(__unused void *arg, __unused wait_result_t w)
{
	for (;;) {
		delay_for_interval(10 * 1000, NSEC_PER_MSEC);
		iceland_ws_report();
		hakios_vm_pressure_report();
		hakios_abi_report();
	}
}

/* the configured masks (icesched=0|1|2), said */
/*
 * icesched=3 (R2, render1): the QoS table in choose_processor (osfmk/kern/sched_prim.c iceland_qos_masks): bit 63 of
 * the migration mask turns it on, the preferred mask names the fast cores. FIXPRI / FG / IN prefer cpu6-7, UT / BG
 * prefer cpu0-5, DF as stock.
 */
static void
sched_apply(processor_set_t pset, uint32_t mode)
{
	const uint64_t avoided = mode == 1 ? 0x3f : mode == 3 ? (1ULL << 63) : 0, preferred = mode != 0 ? 0xc0 : 0;

	sched_masks(pset, preferred, avoided);
	if (mode == 3) {
		printf("icesched=3: by QoS: FIXPRI/FG/IN prefer idle cpu6-7 (cpu0-5 avoided while one is idle), UT/BG prefer "
		    "idle cpu0-5 (cpu6-7 avoided while one of them is idle), DF as stock\n");
	} else if (mode != 0) {
		printf("icesched=%u: idle cpu6-7 (domain 1) preferred%s\n", mode, mode == 1 ? ", cpu0-5 avoided while cpu6-7 are idle" :
		    " (only: the hint path keeps a woken thread on its idle last core)");
	}
}

static void
render_sched(void)
{
	uint32_t mode = 0, test = 0;
	processor_t p0 = processor_array[0];

	(void)PE_parse_boot_argn("icesched", &mode, sizeof(mode));
	(void)PE_parse_boot_argn("icesched_test", &test, sizeof(test));
	if (mode == 0 && test == 0) {
		return;
	}
	if (ml_get_cpu_count() != 8 || p0 == PROCESSOR_NULL || p0->processor_set == PROCESSOR_SET_NULL) {
		printf("icesched=%u: not 8 cores in one set: left alone\n", mode);
		return;
	}
	if (test) {
		/*
		 * Here, synchronously (~2 s of the boot, test word only): the 7ead31a bar ran it on a thread of its own and
		 * phase B overlapped launchd's start, when no core is idle and no placement policy applies.
		 */
		processor_set_t ps = p0->processor_set;

		sched_test_phase(ps, 0, 0, "A, as stock");
		sched_test_phase(ps, 0xc0, 0x3f, "B, icesched=1");
		sched_test_phase(ps, 0, 0, "A2, as stock");
		sched_test_phase(ps, 0xc0, 0x3f, "B2, icesched=1");
		sched_test_phase(ps, 0xc0, 1ULL << 63, "C, icesched=3 (kernel threads: FIXPRI)");
	}
	sched_apply(p0->processor_set, mode);
	{
		/*
		 * GAIN8 item 3 (8 Dec), icesched_gpu (built in 1; 0 = as before): the GPU render thread keeps cpu7 while its
		 * lease is live (osfmk/kern/sched_prim.c iceland_gpu_masks: sheng #177 BSD-2-Clause-Patent + Adreno740 1b48524
		 * MIT, re-implemented). Needs icesched's fast mask: only with icesched=1|2|3.
		 */
		uint32_t gpu = 0;

		(void)PE_parse_boot_argn("icesched_gpu", &gpu, sizeof(gpu));
		if (gpu == 1 && mode != 0) {
			nanoseconds_to_absolutetime(100 * NSEC_PER_MSEC, &iceland_gpu_lease_abs);
			iceland_gpu_pin = 1;
			printf("icesched_gpu=1: the GPU render thread (the last non-WindowServer submitter) prefers cpu7 for 100 ms "
			    "after each submission; other threads avoid cpu7 meanwhile\n");
		}
	}
	{
		/*
		 * S10G-K1 HM-03 (14 Dec 2026), icesched_ws (built in 1; 0 = as before): the window server's real-time wakes try an idle
		 * prime core first (osfmk/kern/sched_prim.c iceland_ws_rt_pick) and hold the prime domain's ui floor; a line of where they
		 * went every 10 s. Needs icesched's fast mask: only with icesched=1|2|3.
		 */
		uint32_t ws = 1;

		(void)PE_parse_boot_argn("icesched_ws", &ws, sizeof(ws));
		if (ws == 1 && mode != 0) {
			thread_t th;

			nanoseconds_to_absolutetime(100 * NSEC_PER_MSEC, &iceland_ws_window_abs);
			iceland_ws_rt = 1;
			printf("icesched_ws=1: the window server's real-time threads wake an idle prime core first and hold the prime ui floor 100 ms "
			    "(icesched_ws=0 off)\n");
			if (kernel_thread_start(iceland_ws_thread, NULL, &th) == KERN_SUCCESS) {
				thread_deallocate(th);
			}
		}
	}
	{
		/*
		 * S13-001 steps 1-2 (S13 lane, 14 Dec 2026), icesched_wsm (built in 1; 0 = as before) and icesched_wsbind (built in 1; 0 =
		 * counted only): where the window server's main thread is sent to run, counted at every wake and said every 10 s by the
		 * reporter above; bound to the lowest fast core when 25 % or more of a window's wakes went elsewhere (osfmk/kern/sched_prim.c
		 * iceland_wsm_*). Needs icesched's fast mask: only with icesched=1|2|3. The reporter thread is shared with icesched_ws.
		 */
		uint32_t wsm = 1, wsb = 1;

		(void)PE_parse_boot_argn("icesched_wsm", &wsm, sizeof(wsm));
		(void)PE_parse_boot_argn("icesched_wsbind", &wsb, sizeof(wsb));
		if (wsm == 1 && mode != 0) {
			thread_t th;

			iceland_wsm_on = 1;
			iceland_wsm_bind_on = wsb == 1;
			printf("icesched_wsm=1: the window server's main thread's placement is counted%s (icesched_wsm=0 off)\n",
			    wsb == 1 ? " and it is bound to cpu6 when a window's wakes land 25% or more off the fast cores (icesched_wsbind=0 counts only)" : "");
			if (iceland_ws_rt != 1 && kernel_thread_start(iceland_ws_thread, NULL, &th) == KERN_SUCCESS) {
				thread_deallocate(th);
			}
		}
	}
}

/* CHX (P2): what icesched_2pl= made of the topology (osfmk/arm64/machine_routines.c ml_parse_cpu_topology); a line only with the word */
extern uint32_t ml_twopl_state;

static void
twopl_say(void)
{
	const ml_topology_info_t *t = ml_get_topology_info();

	if (ml_twopl_state == 0 || t == NULL) {
		return;
	}
	printf("icesched_2pl=%u: %s; %u cpus in %u clusters, cluster types %#x, perf levels %u (cpu0 and cpu%u in pset %u, %u): "
	    "cluster 0 type %u cpus %#llx, cluster 1 type %u cpus %#llx (types 1 E, 2 P)\n", ml_twopl_state & 0x7f,
	    (ml_twopl_state & 0x80) ? "LEFT SMP (=1: one MPIDR Aff2 group; =2: not 8 CPUs; other values: no such mode)" :
	    ml_twopl_state == 1 ? "split by MPIDR Aff2" : "split by position (cpu6-7 P: the QEMU test)", t->num_cpus, t->num_clusters,
	    t->cluster_types, (unsigned)__builtin_popcount(ml_get_cpu_types()), t->num_cpus - 1, (unsigned)t->cpus[0].cpu_pset_id,
	    (unsigned)t->cpus[t->num_cpus - 1].cpu_pset_id, (unsigned)t->clusters[0].cluster_type,
	    (unsigned long long)t->clusters[0].cpu_mask,
	    t->num_clusters > 1 ? (unsigned)t->clusters[1].cluster_type : 0u,
	    (unsigned long long)(t->num_clusters > 1 ? t->clusters[1].cpu_mask : 0));
}

/* from redwood_input_init (bsd/dev/redwood_input.c), as the other iceland drivers start */
void
hakios_memtel_init(void)
{
	uint32_t every = 0;
	thread_t th;

	twopl_say();            /* CHX (P2): icesched_2pl= */
	render_sched();         /* render1: icesched= */
	render_start();         /* render1: icerender= (its own word, with or without icemem) */
	if (!PE_parse_boot_argn("icemem", &every, sizeof(every)) || every == 0) {
		return;
	}
	if (kernel_thread_start(memtel_thread, (void *)(uintptr_t)every, &th) != KERN_SUCCESS) {
		printf("icemem: no thread: no telemetry\n");
		return;
	}
	thread_deallocate(th);
}
