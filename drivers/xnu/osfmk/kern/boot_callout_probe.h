/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/*
 * NXA gain 3 (30 Nov 2026): the callout / timer CPU probe, boot-arg icecallout=<bits> (default 0: nothing is counted and
 * nothing is allocated; each hook costs one load and a branch). Included once, by osfmk/kern/thread_call.c.
 *
 * After CrossDarwin/UniXNU_macOS test_27 (4a67177) profiles/os/macos-27.3-26C5035r/patches/xnu-12377/
 * macos-callout-probe.patch, Copyright (c) 2026, UniXNU contributors, BSD-2-Clause-Patent: boot_callout_begin / _end around
 * thread_call_invoke's call and IOTimerEventSource::invokeAction's action, the 64 in-flight slots (a callout still running
 * after 100 ms is shown with its owner and thread), the totals per function (calls, CPU time of the calling thread, the
 * longest wall time) and their rows. What is ours:
 *   - the word: icecallout=<bits> in place of their boot-callout-trace=1 (which is NOT read):
 *       0x1  their probe: kind 0 = a thread call (thread_call_invoke), kind 1 = an IOKit timer action (IOTimerEventSource);
 *       0x2  the timer pops themselves (timer_call.c, timer_queue_expire_with_options, interrupt context: calls and the
 *            longest wall time only, no CPU time): kind 2 by function, kind 3 = a thread's own wait timeout
 *            (thread_timer_expire): a kernel_task thread by its id (its name, else its root-most frames "at A B C"),
 *            any other by its process (pid and name), so a thread that sleeps on a deadline and wakes is named;
 *   - memory: one kalloc_data block (~15 KB) when the iceidle thread starts (osfmk/arm64/hakios_cpu_idle.c, 20 s after its
 *     init); __DATA holds one pointer. Their static arrays (7.7 KB) do not fit the collection's __DATA (the cputop way);
 *   - 256 keys in place of 128 (kind 3 adds thread ids), each with its count at the last dump, so the rows give calls per
 *     second over the window: "the 50-62 wakeups per second on an idle screen", named;
 *   - the rows go out with the iceidle census every 30 s (hakios_iceland_idle_log; on QEMU, where PSCI is over hvc and no
 *     census runs, the iceidle thread says them alone), each line starting "icecallout: ".
 * The observers never wait, lock or allocate (atomics only; kind 2 / 3 run with interrupts masked). The dump takes
 * tasks_threads_lock (a mutex, from the iceidle thread) only to name the kind-3 thread ids it shows.
 */
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>
#include <kern/misc_protos.h>
#include <kern/processor.h>
#include <kern/recount.h>
#include <kern/timer_call.h>
#include <ptrauth.h>

#define BC_ACTIVE       64
#define BC_TOTALS       256
#define BC_RATE_ROWS    8
#define BC_CPU_ROWS     4

struct boot_callout_active {
	uint64_t epoch, function, owner, tid, wall, cpu;
	unsigned kind;
};
struct boot_callout_total {
	uint64_t key, count, cpu, wall_max, shown;
};
struct boot_callout_state {
	struct boot_callout_active active[BC_ACTIVE];
	struct boot_callout_total totals[BC_TOTALS];
	uint64_t serial, dropped, last_abs, tte;
	uint32_t mode;
};
static struct boot_callout_state *boot_callout;        /* NULL = off */

uint64_t boot_callout_begin(uint64_t function, uint64_t owner, unsigned kind);
void boot_callout_end(uint64_t token);
uint64_t boot_callout_pop_begin(uint64_t function, void *param0, uint64_t *key);
void boot_callout_pop_end(uint64_t t0, uint64_t key);
int boot_callout_setup(void);
void boot_callout_say(void);

#define BC_LOAD(value) __atomic_load_n(&(value), __ATOMIC_ACQUIRE)
#define BC_STORE(value, data) __atomic_store_n(&(value), (data), __ATOMIC_RELEASE)

/* the key's slot: open addressing from a multiplicative hash (function addresses are 4-byte aligned: bits 0-1 = kind) */
static void
boot_callout_add(struct boot_callout_state *s, uint64_t key, uint64_t cpu, uint64_t wall)
{
	const unsigned h = (unsigned)(((key >> 2) * 0x9E3779B97F4A7C15ull) >> 56);

	for (unsigned i = 0; i < BC_TOTALS; ++i) {
		struct boot_callout_total *t = &s->totals[(h + i) % BC_TOTALS];
		uint64_t free = 0;

		if (BC_LOAD(t->key) != key &&
		    !__atomic_compare_exchange_n(&t->key, &free, key, false, __ATOMIC_ACQ_REL, __ATOMIC_RELAXED) && free != key) {
			continue;
		}
		__atomic_fetch_add(&t->count, 1, __ATOMIC_RELAXED);
		if (cpu != 0) {
			__atomic_fetch_add(&t->cpu, cpu, __ATOMIC_RELAXED);
		}
		uint64_t old = BC_LOAD(t->wall_max);
		for (unsigned retry = 0; retry < 4 && wall > old; ++retry) {
			if (__atomic_compare_exchange_n(&t->wall_max, &old, wall, false, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) {
				break;
			}
		}
		return;
	}
	__atomic_fetch_add(&s->dropped, 1, __ATOMIC_RELAXED);
}

/* their begin: a free in-flight slot, the start's wall time and the thread's CPU time (thread context only) */
uint64_t
boot_callout_begin(uint64_t function, uint64_t owner, unsigned kind)
{
	struct boot_callout_state *s = BC_LOAD(boot_callout);

	if (s == NULL || (s->mode & 1) == 0 || !ml_get_interrupts_enabled()) {
		return 0;
	}
	for (unsigned i = 0; i < BC_ACTIVE; ++i) {
		struct boot_callout_active *a = &s->active[i];
		uint64_t free = 0;

		if (!__atomic_compare_exchange_n(&a->epoch, &free, 1, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
			continue;
		}
		uint64_t token = (__atomic_add_fetch(&s->serial, 1, __ATOMIC_RELAXED) << 8) | (i + 1);
		BC_STORE(a->function, function); BC_STORE(a->owner, owner); BC_STORE(a->kind, kind);
		BC_STORE(a->tid, current_thread()->thread_id);
		BC_STORE(a->wall, mach_absolute_time());
		BC_STORE(a->cpu, recount_thread_time_mach(current_thread()));
		BC_STORE(a->epoch, token);
		return token;
	}
	__atomic_fetch_add(&s->dropped, 1, __ATOMIC_RELAXED);
	return 0;
}

/* their end: CPU and wall time into the function's totals, the slot freed */
void
boot_callout_end(uint64_t token)
{
	struct boot_callout_state *s = BC_LOAD(boot_callout);
	const unsigned index = (unsigned)(token & 255);

	if (s == NULL || token == 0 || index == 0 || index > BC_ACTIVE) {
		return;
	}
	struct boot_callout_active *a = &s->active[index - 1];
	if (BC_LOAD(a->epoch) != token) {
		return;
	}
	uint64_t cpu = 0, wall = 0;
	absolutetime_to_nanoseconds(recount_thread_time_mach(current_thread()) - BC_LOAD(a->cpu), &cpu);
	absolutetime_to_nanoseconds(mach_absolute_time() - BC_LOAD(a->wall), &wall);
	const uint64_t key = (BC_LOAD(a->function) & ~3ull) | (BC_LOAD(a->kind) & 1);
	BC_STORE(a->epoch, 0);
	boot_callout_add(s, key, cpu, wall);
}

/*
 * ours (0x2): a timer pop, interrupts masked. A wait timeout is keyed before the call (the woken thread may run and end):
 * a kernel_task thread by its id (tid << 2 | 3), any other by its task (the task's address | 3: top bits set, never a
 * shifted id), so a process's many threads share one key and the 256 keys last a run.
 */
#define BC_TASK_KEY(key)        (((key) >> 60) == 0xf)
uint64_t
boot_callout_pop_begin(uint64_t function, void *param0, uint64_t *key)
{
	struct boot_callout_state *s = BC_LOAD(boot_callout);

	if (s == NULL || (s->mode & 2) == 0) {
		return 0;
	}
	if (function == s->tte && param0 != NULL) {
		const thread_t th = (thread_t)param0;
		const task_t task = get_threadtask(th);

		*key = task == kernel_task || task == TASK_NULL ? (th->thread_id << 2) | 3 : ((uint64_t)(uintptr_t)task & ~3ull) | 3;
	} else {
		*key = (function & ~3ull) | 2;
	}
	return mach_absolute_time();
}

void
boot_callout_pop_end(uint64_t t0, uint64_t key)
{
	struct boot_callout_state *s = BC_LOAD(boot_callout);
	uint64_t wall = 0;

	if (s == NULL || t0 == 0 || key == 0) {
		return;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &wall);
	boot_callout_add(s, key, 0, wall);
}

/* from the iceidle thread, once (thread context, may block): the word, the block */
int
boot_callout_setup(void)
{
	struct boot_callout_state *s;
	uint32_t mode = 0;

	if (!PE_parse_boot_argn("icecallout", &mode, sizeof(mode)) || (mode & 3) == 0 || BC_LOAD(boot_callout) != NULL) {
		return BC_LOAD(boot_callout) != NULL;
	}
	s = kalloc_data(sizeof(*s), Z_WAITOK | Z_ZERO);
	if (s == NULL) {
		printf("icecallout: icecallout=%u: no memory for %u B: off\n", mode, (unsigned)sizeof(*s));
		return 0;
	}
	s->mode = mode & 3;
	timer_call_func_t tte = thread_timer_expire;    /* the wait timer's function (sched_prim.c), as timer_call.c sees it */
	s->tte = (uint64_t)VM_KERNEL_UNSLIDE(tte);
	s->last_abs = mach_absolute_time();
	BC_STORE(boot_callout, s);
	printf("icecallout: icecallout=%u: %s%s; %u B (%u in-flight slots, %u keys); kinds 0 thread call, 1 IOKit timer action, "
	    "2 timer pop, 3 a thread's wait timeout; rows every 30 s with the iceidle census (CrossDarwin test_27 probe)\n", mode,
	    (mode & 1) ? "thread calls + IOKit timer actions (CPU, wall)" : "", (mode & 2) ? (mode & 1 ? " + timer pops" : "timer pops") : "",
	    (unsigned)sizeof(*s), BC_ACTIVE, BC_TOTALS);
	return 1;
}

/* a top-N insert by value (N small): ix[] / v[] sorted down */
static void
boot_callout_top(unsigned *ix, uint64_t *v, unsigned n, unsigned i, uint64_t value)
{
	for (unsigned k = 0; k < n; ++k) {
		if (value > v[k]) {
			for (unsigned j = n - 1; j > k; --j) {
				ix[j] = ix[j - 1]; v[j] = v[j - 1];
			}
			ix[k] = i; v[k] = value;
			return;
		}
	}
}

/*
 * Ours: what a kind-3 thread is when it has no name (most of kernel_task's): a blocked thread's continuation, else the three
 * root-most return addresses of its saved frame chain (its own entry function and the two below it), unslid -- the frame
 * records are read only inside the thread's own kernel stack (under tasks_threads_lock it stays on the list, so its stack
 * is not freed), and only while it is not running; a chain that moves under us just ends early.
 */
static void
boot_callout_frames(thread_t th, uint64_t at[3])
{
	at[0] = at[1] = at[2] = 0;
	if (th == current_thread() || (th->state & TH_RUN) != 0) {
		return;
	}
	if (th->continuation != NULL) {
		thread_continue_t c = th->continuation;

		at[0] = (uint64_t)VM_KERNEL_UNSLIDE(c);
		return;
	}
	const vm_offset_t lo = th->kernel_stack, hi = lo + kernel_stack_size;

	if (lo == 0) {
		return;
	}
	const vm_offset_t ss = (vm_offset_t)th->machine.kstackptr;

	if (ss < lo || ss + sizeof(arm_kernel_saved_state_t) > hi) {
		return;
	}
	uint64_t fp = ((const arm_kernel_saved_state_t *)ss)->fp, ring[3] = { 0 };
	unsigned n = 0;

	for (unsigned k = 0; k < 48 && fp >= lo && fp + 16 <= hi && (fp & 7) == 0; ++k) {
		const uint64_t *f = (const uint64_t *)fp;
		const uint64_t next = f[0];
		const uint64_t ret = (uint64_t)ptrauth_strip((void *)f[1], ptrauth_key_return_address);

		if (ret == 0) {
			break;
		}
		ring[n % 3] = ret;
		n++;
		if (next <= fp) {
			break;
		}
		fp = next;
	}
	for (unsigned j = 0; j < 3 && j < n; ++j) {
		const vm_offset_t r = (vm_offset_t)ring[(n - 1 - j) % 3];

		at[j] = (uint64_t)VM_KERNEL_UNSLIDE(r);
	}
}

/* the rows (iceidle thread): the window's sums, the most frequent keys with their rate, their CPU rows, the long ones */
void
boot_callout_say(void)
{
	struct boot_callout_state *s = BC_LOAD(boot_callout);
	unsigned rix[BC_RATE_ROWS], cix[BC_CPU_ROWS], used = 0;
	uint64_t rv[BC_RATE_ROWS] = { 0 }, cv[BC_CPU_ROWS] = { 0 }, sum[4] = { 0 }, ns = 0;
	uint64_t tid[BC_RATE_ROWS] = { 0 };
	char tname[BC_RATE_ROWS][64], pname[BC_RATE_ROWS][32];        /* 64 = bsd's MAXTHREADNAMESIZE (its bcopy length) */
	uint64_t at[BC_RATE_ROWS][3] = { { 0 } };                      /* kind 3: root-most frames (boot_callout_frames) */

	if (s == NULL) {
		return;
	}
	const uint64_t now = mach_absolute_time();
	absolutetime_to_nanoseconds(now - s->last_abs, &ns);
	s->last_abs = now;
	const uint64_t ms = ns / NSEC_PER_MSEC != 0 ? ns / NSEC_PER_MSEC : 1;

	for (unsigned k = 0; k < BC_RATE_ROWS; ++k) {
		rix[k] = BC_TOTALS; tname[k][0] = 0; pname[k][0] = 0;
	}
	for (unsigned k = 0; k < BC_CPU_ROWS; ++k) {
		cix[k] = BC_TOTALS;
	}
	for (unsigned i = 0; i < BC_TOTALS; ++i) {
		struct boot_callout_total *t = &s->totals[i];
		const uint64_t key = BC_LOAD(t->key);

		if (key == 0) {
			continue;
		}
		used++;
		const uint64_t c = BC_LOAD(t->count), d = c - t->shown;
		t->shown = c;
		sum[key & 3] += d;
		boot_callout_top(rix, rv, BC_RATE_ROWS, i, d);
		if ((key & 2) == 0) {
			boot_callout_top(cix, cv, BC_CPU_ROWS, i, BC_LOAD(t->cpu));
		}
	}
	printf("icecallout: %llu ms: thread calls +%llu, IOKit timer actions +%llu, timer pops +%llu, thread wait timeouts +%llu; "
	    "keys %u/%u, dropped %llu; CPU totals include nested timer actions\n", ms, sum[0], sum[1], sum[2], sum[3], used,
	    BC_TOTALS, BC_LOAD(s->dropped));

	/* kind 3: the rows' kernel thread ids and tasks, named in one walk of each list (a task key is only compared) */
	unsigned want = 0;
	int pid[BC_RATE_ROWS];
	for (unsigned k = 0; k < BC_RATE_ROWS && rix[k] != BC_TOTALS; ++k) {
		const uint64_t key = BC_LOAD(s->totals[rix[k]].key);
		pid[k] = -1;
		if ((key & 3) == 3) {
			tid[k] = BC_TASK_KEY(key) ? 0 : key >> 2;
			want++;
		}
	}
	if (want != 0) {
		thread_t th;
		task_t tk;

		lck_mtx_lock(&tasks_threads_lock);
		queue_iterate(&tasks, tk, task_t, tasks) {
			for (unsigned k = 0; k < BC_RATE_ROWS && rix[k] != BC_TOTALS; ++k) {
				const uint64_t key = BC_LOAD(s->totals[rix[k]].key);

				if ((key & 3) == 3 && BC_TASK_KEY(key) && (key & ~3ull) == ((uint64_t)(uintptr_t)tk & ~3ull)) {
					pid[k] = task_pid(tk);
					strlcpy(pname[k], get_bsdtask_info(tk) != NULL ? task_best_name(tk) : "?", sizeof(pname[k]));
				}
			}
		}
		queue_iterate(&threads, th, thread_t, threads) {
			for (unsigned k = 0; k < BC_RATE_ROWS; ++k) {
				if (tid[k] == 0 || tid[k] != th->thread_id) {
					continue;
				}
				task_t task = get_threadtask(th);
				if (get_bsdthread_info(th) != NULL) {
					thread_get_thread_name(th, tname[k]);
				}
				strlcpy(pname[k], task != TASK_NULL && get_bsdtask_info(task) != NULL ? task_best_name(task) : "?",
				    sizeof(pname[k]));
				boot_callout_frames(th, at[k]);
			}
		}
		lck_mtx_unlock(&tasks_threads_lock);
	}
	for (unsigned k = 0; k < BC_RATE_ROWS && rix[k] != BC_TOTALS && rv[k] != 0; ++k) {
		struct boot_callout_total *t = &s->totals[rix[k]];
		const uint64_t key = BC_LOAD(t->key), per10 = rv[k] * 10000 / ms;

		if ((key & 3) == 3 && BC_TASK_KEY(key)) {
			printf("icecallout: RATE kind=3 pid=%d %s +%llu = %llu.%llu/s calls=%llu max-wall=%lluus\n", pid[k],
			    pname[k][0] ? pname[k] : "(gone)", rv[k], per10 / 10, per10 % 10, BC_LOAD(t->count),
			    BC_LOAD(t->wall_max) / 1000);
		} else if ((key & 3) == 3) {
			printf("icecallout: RATE kind=3 tid=%llu %s%s%s +%llu = %llu.%llu/s calls=%llu max-wall=%lluus at %llx %llx %llx\n",
			    key >> 2, pname[k][0] ? pname[k] : "(gone)", tname[k][0] ? "/" : "", tname[k], rv[k], per10 / 10, per10 % 10,
			    BC_LOAD(t->count), BC_LOAD(t->wall_max) / 1000, at[k][0], at[k][1], at[k][2]);
		} else {
			printf("icecallout: RATE kind=%u fn=%llx +%llu = %llu.%llu/s calls=%llu max-wall=%lluus\n", (unsigned)(key & 3),
			    key & ~3ull, rv[k], per10 / 10, per10 % 10, BC_LOAD(t->count), BC_LOAD(t->wall_max) / 1000);
		}
	}
	/* their rows: the most CPU (thread calls and IOKit timer actions) since the start, and callouts running >= 100 ms */
	for (unsigned k = 0; k < BC_CPU_ROWS && cix[k] != BC_TOTALS; ++k) {
		struct boot_callout_total *t = &s->totals[cix[k]];
		const uint64_t key = BC_LOAD(t->key);

		printf("icecallout: CALL kind=%u fn=%llx calls=%llu cpu=%llums max-wall=%llums\n", (unsigned)(key & 1), key & ~3ull,
		    BC_LOAD(t->count), cv[k] / 1000000, BC_LOAD(t->wall_max) / 1000000);
	}
	for (unsigned i = 0; i < BC_ACTIVE; ++i) {
		struct boot_callout_active *a = &s->active[i];
		const uint64_t epoch = BC_LOAD(a->epoch);

		if (epoch <= 1) {
			continue;
		}
		const uint64_t began = BC_LOAD(a->wall), function = BC_LOAD(a->function), owner = BC_LOAD(a->owner);
		const uint64_t th = BC_LOAD(a->tid);
		const unsigned kind = BC_LOAD(a->kind);
		uint64_t age = 0;

		if (BC_LOAD(a->epoch) != epoch || now < began) {
			continue;
		}
		absolutetime_to_nanoseconds(now - began, &age);
		if (age < 100000000) {
			continue;
		}
		printf("icecallout: CALL ACTIVE kind=%u fn=%llx owner=%llx tid=%llx wall=%llums\n", kind, function, owner, th,
		    age / 1000000);
	}
}
#undef BC_LOAD
#undef BC_STORE
