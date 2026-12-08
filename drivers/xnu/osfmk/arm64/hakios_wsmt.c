/*
 * iceland macOS port, FPAC (06 Dec 2026): icewsmt=1, a sampler of the render server's main thread. A PROBE for RAM boots:
 * default 0 (nothing is allocated, every hook returns at its first test), never in a built-in set, nothing printed.
 *
 * Why it is in the kernel: the question is xifan-xifan/UniXNU-xiaomipad8pro's (docs/results-2026-12-03-*): which call
 * holds WindowServer's main thread once a frame. They answered it with `sample WindowServer`; on our installs `sample`
 * and `spindump` refuse a _windowserver process without root (runs/auto/results/wsnm3, wsnm4: ws-sample.txt) and the
 * test pulls have no root. Their METHOD is ported, not their code (none was read for this file): where is the thread
 * when it is not running, how often, for how long, and which IOConnect method is it in.
 *
 * Use (named sysctls only, bsd/dev/hakios_iceland_touch.c):
 *   sysctl kern.icewsmt_go=<1..10>   one run of that many seconds; the call returns when the run is over
 *   sysctl -n kern.icewsmt           the last run's text
 * A run: the next swap WindowServer submits (NativeLegacyDisplay validateSwap, its own thread) names the task; slot 0 is
 * the task's first thread (the main thread), slot 1 the swapping thread when it is another one. Then once a millisecond,
 * from the sysctl caller's thread, for each slot:
 *   - running or runnable (TH_RUN): counted, no stack (its user registers are not saved anywhere)
 *   - waiting (TH_WAIT): the user registers as saved at its kernel entry: x16 (the trap or system call number), pc, lr,
 *     and the frame-pointer chain's return addresses read from the task's map (osfmk/arm64/loader_return.c's way for
 *     the crash lines). Equal stacks are counted together: samples, episodes (runs of consecutive samples) and the
 *     longest episode in samples, i.e. how long one wait lasts.
 * and at every IOConnect method call of the task while the run lasts (IOUserClient.cpp is_io_connect_method): the user
 * client's class, the selector, the count, the summed and the longest time in the kernel, by slot (2: any other thread).
 *
 * The text (addresses without the pointer signature; build/runs/fpac/scripts/ws-stacks.py reads it):
 *   wsmt 1 pid <pid> ms <run length> samples <n> swaps <swaps during the run>
 *   T <slot> tid <id> run <n> blk <n> oth <n>
 *   S <slot> <samples> <episodes> <longest> <x16> <pc> <lr> <return address>...
 *   I <slot> <class> <selector> <calls> <sum us> <max us>
 *   M <load address> <path>            the task's images outside the shared cache (dyld's all_image_infos)
 *   E <stacks not kept> <methods not kept>
 *
 * icewsmt=2 is 1 plus a self-test for the QEMU bar (ws_self below).
 *
 * Reads only: no thread is stopped, no state is changed; a thread that moves while its chain is read gives one odd
 * stack. Cost while no run is on: one load per swap and two per IOConnect call (a NULL test without the word; the
 * first IOConnect call reads the word).
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/misc_protos.h>
#include <kern/queue.h>
#include <kern/task.h>
#include <kern/thread.h>
#include <arm/thread.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <os/atomic_private.h>
#include <vm/vm_map_xnu.h>
#include <stdarg.h>
#include <string.h>

struct proc;
extern int vscnprintf(char *, size_t, const char *, va_list) __printflike(3, 0);
extern void *get_bsdtask_info(task_t);
extern int proc_pid(struct proc *);
extern struct proc *proc_find(int);
extern task_t proc_task(struct proc *);
extern int proc_rele(struct proc *);

void hakios_wsmt_swap(void);
int hakios_wsmt_go(int seconds);
int hakios_wsmt_text(const char **text);
uint64_t hakios_wsmt_ioc0(void);
void hakios_wsmt_ioc1(uint64_t t0, const char *cls, uint32_t selector);

#define WS_ADDR(a)      ((a) & 0x0000007fffffffffULL)   /* without the pointer's signature */
#define WS_NST          96
#define WS_NFR          18
#define WS_NIOC         32
#define WS_TEXT         32768
enum { WS_IDLE = 0, WS_WANT = 1, WS_TAKING = 2, WS_ON = 3, WS_BUSY = 4 };

struct ws_st {
	uint32_t n, ep, maxrun;
	int32_t trap;
	uint8_t slot, nf;
	uint64_t a[WS_NFR];
};

struct ws_ioc {
	char cls[28];
	uint32_t sel, slot, n;
	uint64_t sum, max;
};

struct ws {
	_Atomic uint32_t state;
	_Atomic uint32_t lock;          /* the method table's */
	task_t task;
	thread_t th[2];
	uint32_t swaps, samples;
	uint32_t run[2], blk[2], oth[2], prev[2], runlen[2];
	uint32_t nst, nioc, st_over, ioc_over;
	_Atomic uint32_t len;
	struct ws_st st[WS_NST];
	struct ws_ioc ioc[WS_NIOC];
	char text[WS_TEXT];
};

static struct ws *_Atomic ws;
static _Atomic uint32_t ws_looked, ws_tested;
static uint32_t ws_mode;

static void ws_take(struct ws *w, task_t task, thread_t self);

/* a swap submitted, in WindowServer's own thread: a waiting run takes the task and its threads; a run that is on counts */
void
hakios_wsmt_swap(void)
{
	struct ws *w = os_atomic_load(&ws, acquire);

	if (__probable(w == NULL)) {
		return;
	}
	const uint32_t st = os_atomic_load(&w->state, relaxed);

	if (st == WS_ON) {
		w->swaps++;
		return;
	}
	if (st != WS_WANT || !os_atomic_cmpxchg(&w->state, (uint32_t)WS_WANT, (uint32_t)WS_TAKING, acquire)) {
		return;
	}
	ws_take(w, current_task(), current_thread());
}

/* the task (a reference is taken), its first thread and, when it is another one, the thread given; the run is on then */
static void
ws_take(struct ws *w, task_t task, thread_t self)
{
	thread_t first = THREAD_NULL, th;

	task_reference(task);
	task_lock(task);
	queue_iterate(&task->threads, th, thread_t, task_threads) {
		first = th;
		break;
	}
	if (first != THREAD_NULL) {
		thread_reference(first);
	}
	task_unlock(task);
	w->task = task;
	w->th[0] = first;
	w->th[1] = THREAD_NULL;
	if (self != THREAD_NULL && self != first) {
		thread_reference(self);
		w->th[1] = self;
	}
	os_atomic_store(&w->state, (uint32_t)WS_ON, release);
}

static void
ws_sample(struct ws *w, vm_map_t map, unsigned slot)
{
	thread_t th = w->th[slot];
	struct ws_st k;

	if (th == THREAD_NULL) {
		return;
	}
	const int st = th->state;                       /* one word, read without the thread's lock */

	if ((st & (TH_WAIT | TH_RUN)) != TH_WAIT) {
		w->run[slot]++;
		w->prev[slot] = 0;
		return;
	}
	struct arm_saved_state *ss = find_user_regs(th);

	if (ss == NULL || !is_saved_state64(ss)) {
		w->oth[slot]++;
		w->prev[slot] = 0;
		return;
	}
	uint64_t fp = (uint64_t)get_saved_state_fp(ss), frame[2];

	bzero(&k, sizeof(k));
	k.slot = (uint8_t)slot;
	k.trap = (int32_t)saved_state64(ss)->x[16];
	k.a[0] = WS_ADDR((uint64_t)get_saved_state_pc(ss));
	k.a[1] = WS_ADDR((uint64_t)get_saved_state_lr(ss));
	k.nf = 2;
	while (k.nf < WS_NFR && fp != 0 && (fp & 7) == 0) {
		if (vm_map_read_user(map, (vm_map_address_t)fp, frame, sizeof(frame)) != KERN_SUCCESS) {
			break;
		}
		k.a[k.nf++] = WS_ADDR(frame[1]);
		if (frame[0] <= fp) {
			break;
		}
		fp = frame[0];
	}
	w->blk[slot]++;
	unsigned i;

	for (i = 0; i < w->nst; i++) {
		const struct ws_st *e = &w->st[i];

		if (e->slot == k.slot && e->trap == k.trap && e->nf == k.nf && memcmp(e->a, k.a, sizeof(k.a[0]) * k.nf) == 0) {
			break;
		}
	}
	if (i == w->nst) {
		if (w->nst == WS_NST) {
			w->st_over++;
			w->prev[slot] = 0;
			return;
		}
		w->st[w->nst++] = k;
	}
	struct ws_st *e = &w->st[i];

	e->n++;
	if (w->prev[slot] == i + 1) {
		w->runlen[slot]++;
	} else {
		e->ep++;
		w->runlen[slot] = 1;
	}
	if (w->runlen[slot] > e->maxrun) {
		e->maxrun = w->runlen[slot];
	}
	w->prev[slot] = i + 1;
}

static int
ws_put(struct ws *w, int n, const char *fmt, ...) __printflike(3, 4);

static int
ws_put(struct ws *w, int n, const char *fmt, ...)
{
	va_list ap;

	if (n >= WS_TEXT - 1) {
		return n;
	}
	va_start(ap, fmt);
	n += vscnprintf(w->text + n, (size_t)(WS_TEXT - n), fmt, ap);
	va_end(ap);
	return n;
}

static int
ws_write(struct ws *w, vm_map_t map, uint32_t ms)
{
	struct proc *p = get_bsdtask_info(w->task);
	int n = 0;

	n = ws_put(w, n, "wsmt 1 pid %d ms %u samples %u swaps %u\n", p != NULL ? proc_pid(p) : -1, ms, w->samples, w->swaps);
	for (unsigned s = 0; s < 2; s++) {
		if (w->th[s] != THREAD_NULL) {
			n = ws_put(w, n, "T %u tid %llu run %u blk %u oth %u\n", s, thread_tid(w->th[s]), w->run[s], w->blk[s],
			    w->oth[s]);
		}
	}
	for (unsigned i = 0; i < w->nst; i++) {
		const struct ws_st *e = &w->st[i];

		n = ws_put(w, n, "S %u %u %u %u %d", e->slot, e->n, e->ep, e->maxrun, e->trap);
		for (unsigned f = 0; f < e->nf; f++) {
			n = ws_put(w, n, " %llx", e->a[f]);
		}
		n = ws_put(w, n, "\n");
	}
	for (unsigned i = 0; i < w->nioc; i++) {
		const struct ws_ioc *e = &w->ioc[i];
		uint64_t sum = 0, max = 0;

		absolutetime_to_nanoseconds(e->sum, &sum);
		absolutetime_to_nanoseconds(e->max, &max);
		n = ws_put(w, n, "I %u %s %u %u %llu %llu\n", e->slot, e->cls, e->sel, e->n, sum / 1000, max / 1000);
	}
	/* the images outside the shared cache: dyld's all_image_infos (version, count, the array of { address, path, date }) */
	if (w->task->all_image_info_addr != 0) {
		uint32_t head[2];
		uint64_t array = 0;

		if (vm_map_read_user(map, w->task->all_image_info_addr, head, sizeof(head)) == KERN_SUCCESS &&
		    vm_map_read_user(map, w->task->all_image_info_addr + 8, &array, sizeof(array)) == KERN_SUCCESS) {
			for (uint32_t i = 0; i < head[1] && i < 2048; i++) {
				uint64_t info[3];
				char path[96] = "";

				if (vm_map_read_user(map, array + 24 * i, info, sizeof(info)) != KERN_SUCCESS) {
					break;
				}
				if (info[0] >= 0x180000000ull && info[0] < 0x300000000ull) {
					continue;       /* in the shared cache */
				}
				(void)vm_map_read_user(map, info[1], path, sizeof(path) - 1);
				path[sizeof(path) - 1] = '\0';
				n = ws_put(w, n, "M %llx %s\n", info[0], path);
			}
		}
	}
	n = ws_put(w, n, "E %u %u\n", w->st_over, w->ioc_over);
	return n;
}

/* the word, once: 1 the probe, 2 the probe and its self-test (ws_self) */
static struct ws *
ws_look(void)
{
	if (os_atomic_xchg(&ws_looked, 1u, relaxed) == 0) {
		uint32_t on = 0;

		if (PE_parse_boot_argn("icewsmt", &on, sizeof(on)) && (on == 1 || on == 2)) {
			ws_mode = on;
			os_atomic_store(&ws, kalloc_data(sizeof(struct ws), Z_WAITOK | Z_ZERO), release);
		}
	}
	return os_atomic_load(&ws, acquire);
}

static void
ws_reset(struct ws *w)
{
	os_atomic_store(&w->len, 0u, relaxed);
	w->swaps = w->samples = w->nst = w->nioc = w->st_over = w->ioc_over = 0;
	for (unsigned s = 0; s < 2; s++) {
		w->run[s] = w->blk[s] = w->oth[s] = w->prev[s] = w->runlen[s] = 0;
	}
}

/* the run that is on (WS_ON): sample for that long, write the text, let the task and the threads go, WS_IDLE */
static void
ws_run(struct ws *w, int seconds)
{
	vm_map_t map = get_task_map_reference(w->task);
	uint64_t span = 0, ns = 0;
	const uint64_t t0 = mach_absolute_time();

	nanoseconds_to_absolutetime((uint64_t)seconds * NSEC_PER_SEC, &span);
	while (map != VM_MAP_NULL && mach_absolute_time() - t0 < span) {
		ws_sample(w, map, 0);
		ws_sample(w, map, 1);
		w->samples++;
		delay_for_interval(1, NSEC_PER_MSEC);
	}
	os_atomic_store(&w->state, (uint32_t)WS_BUSY, release);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	const int n = map != VM_MAP_NULL ? ws_write(w, map, (uint32_t)(ns / NSEC_PER_MSEC)) : 0;

	if (map != VM_MAP_NULL) {
		vm_map_deallocate(map);
	}
	for (unsigned s = 0; s < 2; s++) {
		if (w->th[s] != THREAD_NULL) {
			thread_deallocate(w->th[s]);
			w->th[s] = THREAD_NULL;
		}
	}
	task_deallocate(w->task);
	w->task = TASK_NULL;
	os_atomic_store(&w->len, (uint32_t)n, release);
	os_atomic_store(&w->state, (uint32_t)WS_IDLE, release);
}

/* kern.icewsmt_go: 0 done, 1 no icewsmt=1, 2 a bad length, 3 a run is on */
int
hakios_wsmt_go(int seconds)
{
	struct ws *w = ws_look();

	if (w == NULL) {
		return 1;
	}
	if (seconds < 1 || seconds > 10) {
		return 2;
	}
	if (!os_atomic_cmpxchg(&w->state, (uint32_t)WS_IDLE, (uint32_t)WS_BUSY, acquire)) {
		return 3;
	}
	ws_reset(w);
	os_atomic_store(&w->state, (uint32_t)WS_WANT, release);
	for (unsigned i = 0; i < 3000 && os_atomic_load(&w->state, acquire) != WS_ON; i++) {
		delay_for_interval(1, NSEC_PER_MSEC);
	}
	if (os_atomic_cmpxchg(&w->state, (uint32_t)WS_WANT, (uint32_t)WS_BUSY, acquire)) {
		const int n = scnprintf(w->text, WS_TEXT, "wsmt 1 no swap in 3 s\n");

		os_atomic_store(&w->len, (uint32_t)n, release);
		os_atomic_store(&w->state, (uint32_t)WS_IDLE, release);
		return 0;
	}
	while (os_atomic_load(&w->state, acquire) != WS_ON) {
		delay_for_interval(1, NSEC_PER_MSEC);   /* the swap's thread is between its two stores */
	}
	ws_run(w, seconds);
	return 0;
}

/*
 * icewsmt=2, the self-test (the QEMU bar has no swap and nobody to write kern.icewsmt_go): the first IOConnect method
 * call of any process but launchd after 90 s of uptime runs, in that caller's thread (a user thread, as the sysctl's
 * is), the sampler for one second on launchd (pid 1, a main thread that waits) and prints the text's first lines to the
 * kernel log, so that the taking, the sampling, the chain walk, the image list and the text have run once before a tablet.
 */
static void
ws_self(struct ws *w)
{
	struct proc *p;

	if (!os_atomic_cmpxchg(&w->state, (uint32_t)WS_IDLE, (uint32_t)WS_BUSY, acquire)) {
		return;
	}
	ws_reset(w);
	p = proc_find(1);
	if (p == NULL || proc_task(p) == TASK_NULL) {
		if (p != NULL) {
			proc_rele(p);
		}
		os_atomic_store(&w->state, (uint32_t)WS_IDLE, release);
		printf("wsmt selftest: no pid 1\n");
		return;
	}
	ws_take(w, proc_task(p), THREAD_NULL);
	proc_rele(p);
	ws_run(w, 1);
	const int len = (int)os_atomic_load(&w->len, acquire);
	int rows = 0;

	for (int at = 0; at < len && rows < 16; rows++) {
		int end = at;

		while (end < len && w->text[end] != '\n') {
			end++;
		}
		printf("wsmt selftest: %.*s\n", end - at > 200 ? 200 : end - at, w->text + at);
		at = end + 1;
	}
	printf("wsmt selftest: done len %d stacks %u blk %u run %u\n", len, w->nst, w->blk[0], w->run[0]);
}

/* kern.icewsmt: the last run's text and its length (0: none) */
int
hakios_wsmt_text(const char **text)
{
	struct ws *w = ws_look();

	if (w == NULL) {
		return 0;
	}
	*text = w->text;
	return (int)os_atomic_load(&w->len, acquire);
}

/* before an IOConnect method call: the mach time when the caller's task is the one a run watches, else 0 */
uint64_t
hakios_wsmt_ioc0(void)
{
	struct ws *w = os_atomic_load(&ws, relaxed);

	if (__probable(w == NULL)) {
		if (__probable(os_atomic_load(&ws_looked, relaxed) != 0) || (w = ws_look()) == NULL) {
			return 0;
		}
	}
	if (__improbable(ws_mode == 2) && os_atomic_load(&ws_tested, relaxed) == 0) {
		uint64_t up = 0;
		struct proc *p = get_bsdtask_info(current_task());

		absolutetime_to_nanoseconds(mach_absolute_time(), &up);
		if (up > 90 * NSEC_PER_SEC && p != NULL && proc_pid(p) > 1 && os_atomic_xchg(&ws_tested, 1u, relaxed) == 0) {
			ws_self(w);
		}
	}
	if (os_atomic_load(&w->state, relaxed) != WS_ON || current_task() != w->task) {
		return 0;
	}
	return mach_absolute_time();
}

/* after it */
void
hakios_wsmt_ioc1(uint64_t t0, const char *cls, uint32_t selector)
{
	struct ws *w = os_atomic_load(&ws, relaxed);
	const uint64_t took = mach_absolute_time() - t0;
	const thread_t self = current_thread();

	if (w == NULL || cls == NULL) {
		return;
	}
	const uint32_t slot = self == w->th[0] ? 0 : self == w->th[1] ? 1 : 2;
	unsigned i;

	disable_preemption();
	while (!os_atomic_cmpxchg(&w->lock, 0u, 1u, acquire)) {
		while (os_atomic_load(&w->lock, relaxed) != 0) {
		}
	}
	if (os_atomic_load(&w->state, relaxed) == WS_ON) {
		for (i = 0; i < w->nioc; i++) {
			const struct ws_ioc *e = &w->ioc[i];

			if (e->sel == selector && e->slot == slot && strncmp(e->cls, cls, sizeof(e->cls) - 1) == 0) {
				break;
			}
		}
		if (i == w->nioc && w->nioc < WS_NIOC) {
			struct ws_ioc *e = &w->ioc[w->nioc++];

			bzero(e, sizeof(*e));
			strlcpy(e->cls, cls, sizeof(e->cls));
			e->sel = selector;
			e->slot = slot;
		}
		if (i < w->nioc) {
			struct ws_ioc *e = &w->ioc[i];

			e->n++;
			e->sum += took;
			if (took > e->max) {
				e->max = took;
			}
		} else {
			w->ioc_over++;
		}
	}
	os_atomic_store(&w->lock, 0u, release);
	enable_preemption();
}
