/*
 * iceland icestall (default 0, a test word): a read-only sampler of what the threads of named processes are blocked on.
 * `sample` and `spindump` need root and the tablet has no sudo; this answers the same question from the kernel, into the log.
 *
 *   icestall=1               arms it
 *   icestall_proc=<name>     first process (default WindowServer); icestall_proc2=<name> a second one (default none)
 *   icestall_at=<s>          uptime of the first sample (default 120); icestall_at2=<s> a second window of the same size
 *   icestall_n=<n>           samples (default 4, at most 32), icestall_ms=<ms> between them (default 250, at least 20)
 *   icestall_thr=<n>         threads per process, at most 64 (default 48)
 *
 * For each thread of each named process one "icestall: K" row (kernel side: tid, name, scheduler state, block hint, priority,
 * QoS and timer-latency QoS, context switches, wait event, continuation, kernel lr, and for a thread blocked on a timer
 * the time to its deadline and the leeway) and one "icestall: U" row (user side: the trap it is in, pc, lr, sp, a frame-
 * pointer walk of at most 8 return addresses, the shared cache's slide so they can be named offline with ipsw/ws.py).
 * A thread in mach_msg also gets the receive port's type, queue depth and whether it is in a set.
 * Idle pthread workqueue threads (workq_kernreturn with no frame chain) are only counted.
 *
 * Read only: no thread is suspended or touched. Each thread's fields are copied under its scheduler lock taken with a
 * try-lock (a busy thread is counted, not waited for), interrupts off for that copy only; the user memory is read after
 * every lock is dropped, with vm_map_read_user, which may take a page fault but never changes the process. The task's lock
 * is a try-lock too. The sampler runs on a thread call, never on a thread of the process it looks at.
 *
 * The way is Pudding's (daisukiKaffuChino/UniXNU-pudding 6571dfc, scripts/pudding_stall_trace.c): try-lock snapshots of the
 * threads' scheduler state under interrupts-off, the frame-pointer walk through vm_map_read_user, the cache slide, the Mach
 * trap's port looked up in the process's IPC space. That file was written for iPadOS 17 and logs through its framebuffer;
 * only its OS-neutral parts are taken, rewritten for macOS 27.3's thread, timer and IPC structures, with a different output
 * (the kernel log), process selection (by name through proc_iterate, not by pid below 512), a timer deadline and leeway
 * field, QoS and sample scheduling that Pudding has not.
 *
 * Copyright (c) Pudding authors; licence BSD-2-Clause-Patent (SPDX-License-Identifier: BSD-2-Clause-Patent). The parts
 * adapted here keep that licence. Adaptation for iceland (SM8850) by the iceland port.
 */
#include <kern/task.h>
#include <kern/thread.h>
#include <kern/simple_lock.h>
#include <kern/clock.h>
#include <kern/thread_call.h>
#include <kern/misc_protos.h>
#include <kern/timer_call.h>
#include <kern/block_hint.h>
#include <machine/machine_routines.h>
#include <arm/thread.h>
#include <mach/mach_types.h>
#include <mach/thread_policy.h>
#include <vm/vm_map.h>
#include <vm/vm_map_xnu.h>
#include <ipc/ipc_space.h>
#include <ipc/ipc_port.h>
#include <pexpert/pexpert.h>
#include <os/atomic_private.h>
#include <string.h>

/* the BSD side, as osfmk/arm64/hakios_wsmt.c reaches it (this file is osfmk's: struct task, thread and ipc_port are
 * private to osfmk's translation units) */
struct proc;
typedef int (*st_proc_fn_t)(struct proc *, void *);
extern int proc_pid(struct proc *);
extern struct proc *proc_find(int);
extern int proc_rele(struct proc *);
extern task_t proc_task(struct proc *);
extern void proc_iterate(unsigned int flags, st_proc_fn_t callout, void *arg, st_proc_fn_t filterfn, void *filterarg);
extern void bsd_getthreadname(void *uth, char *buffer);
#define ST_PROC_ALLPROCLIST  (1U << 0)
#define ST_PROC_NOWAITTRANS  (1U << 2)
#define ST_PROC_RETURNED     0
#define ST_PROC_NULL         ((struct proc *)0)

#define ST_MAX_THREADS  64u
#define ST_MAX_FRAMES   8u
#define ST_MAX_PROCS    4u
#define ST_NAME_LEN     24u
#define ST_USER_ADDR(a) ((a) & 0x0000007fffffffffULL)

struct st_snap {
	uint32_t index;
	uint64_t tid;
	char     name[ST_NAME_LEN];
	uint32_t state;
	uint32_t hint;
	int32_t  base_pri, sched_pri;
	uint32_t qos, latency_qos;
	uint32_t cs;
	uint64_t wait_event;
	uint64_t continuation;
	uint64_t klr;
	bool     timer;         /* blocked with a timer armed */
	uint64_t t_deadline;    /* absolute time */
	uint64_t t_soft;
	bool     has_user;
	uint64_t pc, lr, fp, sp, trap, x[6];
};

static struct st_snap st_snaps[ST_MAX_THREADS];
static volatile uint32_t st_busy;
static thread_call_t st_call;
static uint32_t st_enabled, st_samples_left, st_total, st_gap_ms, st_thr_max, st_at2;
static void st_arm_at(uint32_t at_s);
static char st_name1[24], st_name2[24];

static const char *const st_hint_names[] = {
	"none", "kmutex", "port-recv", "pset-recv", "port-send", "send-transit", "semaphore", "krw-read", "krw-write", "krw-upgrade",
	"ulock", "pthread-mutex", "pthread-rw-read", "pthread-rw-write", "pthread-cv", "parked-wq", "workloop-sync", "on-process",
	"sleep-inheritor", "eventlink", "compressor", "parked-bound-wq", "page-busy", "pl-req", "pager-ready", "paging-activity",
	"mapping", "memory-blocked", "paging-in-progress", "pagein-throttle", "exclave-core", "exclave-kit", "vmentry-excl",
	"vmentry-shared", "vmentry-kunwire"
};

static const char *
st_trap_name(int64_t t)
{
	switch (t) {
	case -31: return "mach_msg";
	case -32: return "mach_msg_overwrite";
	case -47: return "mach_msg2";
	case -36: return "mach_wait_until";   /* (mach_wait_until_trap) */
	case 93: return "select";
	case 305: return "psynch_cvwait";
	case 301: return "psynch_mutexwait";
	case 334: return "semwait_signal";   /* nanosleep, usleep */
	case 368: return "workq_kernreturn";
	case 363: return "kevent";
	case 374: return "kevent_qos";
	case 375: return "kevent_id";
	case 321: return "sigsuspend";
	case 336: return "proc_info";
	case 4: return "write";
	case 3: return "read";
	case 5: return "open";
	case 54: return "ioctl";
	case 98: return "connect";
	default: return "";
	}
}

static inline bool
st_valid_user_addr(uint64_t addr)
{
	return addr >= 0x10000ULL && addr < 0x0000008000000000ULL;
}

/* -- which processes: proc_iterate, by name -- */
struct st_match {
	const char *name;
	int pids[ST_MAX_PROCS];
	uint32_t n;
};

static int
st_filter(struct proc *p, void *arg)
{
	struct st_match *m = arg;
	const char *nm = proc_best_name(p);

	return nm != NULL && m->name[0] != '\0' && strncmp(nm, m->name, 15) == 0;
}

static int
st_collect(struct proc *p, void *arg)
{
	struct st_match *m = arg;

	if (m->n < ST_MAX_PROCS) {
		m->pids[m->n++] = proc_pid(p);
	}
	return ST_PROC_RETURNED;
}

static void
st_sample_task(task_t task, int pid, const char *name, const char *tag)
{
	uint32_t count = 0, visited = 0, lock_busy = 0, total_threads;
	vm_map_t map;
	ipc_space_t space;
	uint32_t slide;
	thread_t thread = THREAD_NULL;
	uint64_t now = mach_absolute_time();

	if (!ml_get_interrupts_enabled()) {
		return;
	}
	if (!task_lock_try(task)) {
		printf("icestall: %s %s[%d] task lock busy\n", tag, name, pid);
		return;
	}
	map = task->map;
	if (map == VM_MAP_NULL) {
		task_unlock(task);
		return;
	}
	vm_map_reference(map);
	space = task->itk_space;
	if (space != NULL) {
		is_reference(space);
	}
	slide = task->task_shared_region_slide;
	total_threads = (uint32_t)task->thread_count;

	queue_iterate(&task->threads, thread, thread_t, task_threads) {
		struct st_snap *s;
		bool irq;
		struct arm_saved_state *ss;
		struct uthread *ut;

		if (visited >= st_thr_max) {
			break;
		}
		++visited;
		irq = ml_set_interrupts_enabled(false);
		if (!simple_lock_try(&thread->sched_lock, &thread_lck_grp)) {
			++lock_busy;
			ml_set_interrupts_enabled(irq);
			continue;
		}
		s = &st_snaps[count++];
		memset(s, 0, sizeof(*s));
		s->index = visited;
		s->tid = thread->thread_id;
		s->state = (uint32_t)thread->state;
		s->hint = (uint32_t)thread->block_hint;
		s->base_pri = thread->base_pri;
		s->sched_pri = thread->sched_pri;
		s->qos = thread->effective_policy.thep_qos;
		s->latency_qos = thread->effective_policy.thep_latency_qos;
		s->cs = thread->c_switch;
		s->wait_event = (uint64_t)thread->wait_event;
		s->continuation = thread->continuation ? (uint64_t)VM_KERNEL_UNSLIDE((vm_offset_t)thread->continuation) : 0ULL;
		if (thread->kernel_stack) {
			thread_kernel_state_t ks = thread_get_kernel_state(thread);
			if (ks != NULL && ks->machine.ss.lr) {
				s->klr = (uint64_t)VM_KERNEL_UNSLIDE(ks->machine.ss.lr);
			}
		}
		if ((thread->state & TH_WAIT) && thread->wait_timer != NULL && thread->wait_timer_active != 0) {
			s->timer = true;
			s->t_deadline = thread->wait_timer->tc_pqlink.deadline;
			s->t_soft = thread->wait_timer->tc_soft_deadline;
		}
		ss = find_user_regs(thread);
		if (ss != NULL && is_saved_state64(ss)) {
			s->has_user = true;
			s->pc = ST_USER_ADDR(get_saved_state_pc(ss));
			s->lr = ST_USER_ADDR(get_saved_state_lr(ss));
			s->fp = ST_USER_ADDR(get_saved_state_fp(ss));
			s->sp = get_saved_state_sp(ss);
			s->trap = (uint64_t)(int64_t)(int32_t)get_saved_state_reg(ss, 16);
			for (int i = 0; i < 6; i++) {
				s->x[i] = get_saved_state_reg(ss, i);
			}
		}
		simple_unlock(&thread->sched_lock);
		ml_set_interrupts_enabled(irq);
		/* the thread's name (bsd_getthreadname copies pth_name, 64 bytes at most); the uthread is alive while the task's lock
		 * is held: a thread leaves task->threads under that lock before its uthread is destroyed */
		ut = get_bsdthread_info(thread);
		if (ut != NULL) {
			char full[64];

			full[0] = '\0';
			bsd_getthreadname(ut, full);
			full[sizeof(full) - 1] = '\0';
			strlcpy(s->name, full, sizeof(s->name));
		}
	}
	task_unlock(task);

	printf("icestall: %s %s[%d] threads=%u snap=%u busy=%u slide=0x%x\n", tag, name, pid, total_threads, count, lock_busy, slide);

	uint32_t idle_wq = 0;
	for (uint32_t i = 0; i < count; ++i) {
		const struct st_snap *s = &st_snaps[i];
		uint64_t frames[ST_MAX_FRAMES];
		uint32_t nf = 0;
		uint64_t fp = s->fp;
		uint64_t tdl_us = 0, leeway_us = 0;
		char port[48];

		if (s->index > 1u && s->has_user && s->trap == 368ULL && s->fp == 0ULL) {
			++idle_wq;
			continue;
		}
		if (s->timer) {
			uint64_t ns;
			if (s->t_deadline > now) {
				absolutetime_to_nanoseconds(s->t_deadline - now, &ns);
				tdl_us = ns / 1000;
			}
			if (s->t_deadline > s->t_soft) {
				absolutetime_to_nanoseconds(s->t_deadline - s->t_soft, &ns);
				leeway_us = ns / 1000;
			}
		}
		/* the Mach receive port of a thread in mach_msg: its type, depth, set membership */
		port[0] = '\0';
		if (space != NULL && s->has_user && (s->state & TH_WAIT) &&
		    (s->trap == (uint64_t)-31LL || s->trap == (uint64_t)-32LL || s->trap == (uint64_t)-47LL)) {
			mach_port_name_t rn = (s->trap == (uint64_t)-47LL) ? (mach_port_name_t)(s->x[5] >> 32) : (mach_port_name_t)s->x[4];
			ipc_port_t p = IP_NULL;

			if (rn != MACH_PORT_NULL && ipc_port_translate_receive(space, rn, &p) == KERN_SUCCESS) {
				snprintf(port, sizeof(port), " rcv=%x(t%u q%u%s)", rn, (unsigned)ip_type(p),
				    (unsigned)p->ip_messages.imq_msgcount, ip_in_pset(p) ? " inset" : "");
				ip_mq_unlock(p);
			} else if (rn != MACH_PORT_NULL) {
				snprintf(port, sizeof(port), " rcv=%x(set/other)", rn);
			}
		}
		printf("icestall: K %s %s[%d] #%u tid=%llx '%s' st=%x h=%u(%s) pri=%d/%d qos=%u lq=%u cs=%u ev=%llx ct=%llx klr=%llx%s%s\n",
		    tag, name, pid, s->index, s->tid, s->name, s->state, s->hint,
		    s->hint < sizeof(st_hint_names) / sizeof(st_hint_names[0]) ? st_hint_names[s->hint] : "?",
		    s->base_pri, s->sched_pri, s->qos, s->latency_qos, s->cs, s->wait_event, s->continuation, s->klr, port,
		    "");
		if (s->timer) {
			printf("icestall: T %s %s[%d] #%u tid=%llx timer in %llu us (leeway %llu us)\n",
			    tag, name, pid, s->index, s->tid, tdl_us, leeway_us);
		}
		if (!s->has_user) {
			continue;
		}
		memset(frames, 0, sizeof(frames));
		for (; nf < ST_MAX_FRAMES && st_valid_user_addr(fp) && !(fp & 7ULL); ++nf) {
			uint64_t pair[2] = {0, 0};

			if (vm_map_read_user(map, fp, pair, sizeof(pair)) != KERN_SUCCESS) {
				break;
			}
			uint64_t next_fp = ST_USER_ADDR(pair[0]);
			uint64_t ret_pc = ST_USER_ADDR(pair[1]);
			if (ret_pc == 0) {
				break;
			}
			frames[nf] = ret_pc;
			if (next_fp <= fp || (next_fp - fp) >= 0x100000ULL) {
				++nf;
				break;
			}
			fp = next_fp;
		}
		printf("icestall: U %s %s[%d] #%u tid=%llx tr=%lld(%s) pc=%llx lr=%llx sp=%llx f=%llx,%llx,%llx,%llx,%llx,%llx,%llx,%llx\n",
		    tag, name, pid, s->index, s->tid, (long long)(int64_t)s->trap, st_trap_name((int64_t)s->trap),
		    s->pc, s->lr, s->sp, frames[0], frames[1], frames[2], frames[3], frames[4], frames[5], frames[6], frames[7]);
	}
	if (idle_wq > 0u) {
		printf("icestall: %s %s[%d] idle-workqueue threads=%u\n", tag, name, pid, idle_wq);
	}
	if (space != NULL) {
		is_release(space);
	}
	vm_map_deallocate(map);
}

static uint32_t
st_sample_name(const char *name, const char *tag)
{
	struct st_match m;
	uint32_t done = 0;

	if (name[0] == '\0') {
		return 0;
	}
	memset(&m, 0, sizeof(m));
	m.name = name;
	proc_iterate(ST_PROC_ALLPROCLIST | ST_PROC_NOWAITTRANS, st_collect, &m, st_filter, &m);
	if (m.n == 0) {
		printf("icestall: %s %s not found\n", tag, name);
		return 0;
	}
	for (uint32_t i = 0; i < m.n; i++) {
		struct proc *p = proc_find(m.pids[i]);
		task_t t;

		if (p == ST_PROC_NULL) {
			continue;
		}
		t = proc_task(p);
		if (t != TASK_NULL) {
			task_reference(t);
		}
		proc_rele(p);
		if (t != TASK_NULL) {
			st_sample_task(t, m.pids[i], name, tag);
			task_deallocate(t);
			++done;
		}
	}
	return done;
}

/*
 * icegap (osfmk/arm64/hakios_icegap.c): one sample of the named process's threads now, its rows tagged TAG ("G3": the rows read
 * "icestall: K G3 WindowServer[123] ..."). The same read-only sampler as the timed ones, on the caller's thread call thread
 * (never from interrupt context, and a thread call is not a thread of the sampled process). It does not need icestall=1. false:
 * a timed sample runs right now (st_busy guards the shared snapshot table), or the process was not found; nothing was sampled.
 */
bool icestall_sample_proc_now(const char *name, const char *tag);
bool
icestall_sample_proc_now(const char *name, const char *tag)
{
	uint32_t keep = st_thr_max, done;

	if (ml_at_interrupt_context() || os_atomic_xchg(&st_busy, 1u, acq_rel) != 0u) {
		return false;
	}
	if (keep == 0) {
		st_thr_max = 48;                /* icestall=0: the word's default */
	}
	done = st_sample_name(name, tag);
	st_thr_max = keep;
	os_atomic_store(&st_busy, 0u, release);
	return done != 0;
}

/* the next sample at this uptime (seconds; at once when it is already past) */
static void
st_arm_at(uint32_t at_s)
{
	uint64_t ns, d_ns = 1000000ULL, deadline;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	if ((uint64_t)at_s * NSEC_PER_SEC > ns + d_ns) {
		d_ns = (uint64_t)at_s * NSEC_PER_SEC - ns;
	}
	clock_interval_to_deadline((uint32_t)(d_ns / NSEC_PER_MSEC), NSEC_PER_MSEC, &deadline);
	(void)thread_call_enter_delayed(st_call, deadline);
}

static void
st_tick(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	uint32_t round;
	uint64_t ns;
	char tag[12];

	if (os_atomic_xchg(&st_busy, 1u, acq_rel) != 0u) {
		/* icegap's sample (icestall_sample_proc_now) holds the table: this round tries again shortly, the chain goes on */
		uint64_t retry;

		clock_interval_to_deadline(20, NSEC_PER_MSEC, &retry);
		(void)thread_call_enter_delayed(st_call, retry);
		return;
	}
	round = st_total - st_samples_left + 1;
	snprintf(tag, sizeof(tag), "S%u", round);
	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	printf("icestall: === sample %u of %u (uptime %llu ms) ===\n", round, st_total, (unsigned long long)(ns / 1000000ULL));
	(void)st_sample_name(st_name1, tag);
	(void)st_sample_name(st_name2, tag);
	os_atomic_store(&st_busy, 0u, release);
	if (--st_samples_left > 0) {
		uint64_t deadline;

		clock_interval_to_deadline(st_gap_ms, NSEC_PER_MSEC, &deadline);
		(void)thread_call_enter_delayed(st_call, deadline);
	} else if (st_at2 != 0) {
		/* the second window (icestall_at2): the same count and gap, from the uptime asked for */
		uint32_t at2 = st_at2;

		st_at2 = 0;
		st_samples_left = st_total;
		printf("icestall: window 1 done, window 2 at %u s\n", at2);
		st_arm_at(at2);
	} else {
		printf("icestall: done\n");
	}
}

__startup_func
static void
st_init(void)
{
	uint32_t at = 120, n = 4, ms = 250, thr = 48;

	PE_parse_boot_argn("icestall", &st_enabled, sizeof(st_enabled));
	if (st_enabled == 0) {
		return;
	}
	PE_parse_boot_argn("icestall_at", &at, sizeof(at));
	PE_parse_boot_argn("icestall_at2", &st_at2, sizeof(st_at2));
	PE_parse_boot_argn("icestall_n", &n, sizeof(n));
	PE_parse_boot_argn("icestall_ms", &ms, sizeof(ms));
	PE_parse_boot_argn("icestall_thr", &thr, sizeof(thr));
	if (!PE_parse_boot_arg_str("icestall_proc", st_name1, sizeof(st_name1))) {
		strlcpy(st_name1, "WindowServer", sizeof(st_name1));
	}
	if (!PE_parse_boot_arg_str("icestall_proc2", st_name2, sizeof(st_name2))) {
		st_name2[0] = '\0';
	}
	st_total = st_samples_left = (n < 1) ? 1 : (n > 32 ? 32 : n);
	st_gap_ms = ms < 20 ? 20 : ms;
	st_thr_max = thr < 1 ? 1 : (thr > ST_MAX_THREADS ? ST_MAX_THREADS : thr);
	st_call = thread_call_allocate(st_tick, NULL);
	if (st_call == NULL) {
		return;
	}
	st_arm_at(at);
	printf("icestall: armed: %s%s%s at %u s%s, %u samples every %u ms, up to %u threads each\n", st_name1,
	    st_name2[0] ? " and " : "", st_name2, at, st_at2 ? " and a second window" : "", st_total, st_gap_ms, st_thr_max);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, st_init);
