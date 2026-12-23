/*
 * iceland macOS port, FT1 (01 Dec): the frame-time probe, boot-arg iceft=1 (default 0: nothing is allocated, no thread is
 * started and every hook returns at its first test).
 *
 * The question: the panel refreshes at 120 Hz, but the gesture test shows ~28 fps (final1: 28.3 / 28.8). Per frame, where
 * does the time go: (a) WindowServer / Core Animation's own work before it submits the swap, (b) the GPU, from the
 * submission of the frame's work to its completion, (c) the display path: the swap taken up, the GPU fence waited for,
 * the flip, the latch, the retirement, copies instead of a direct scan-out? And how far apart are the frames on the
 * panel, and when one is late, which of (a), (b), (c) made it late?
 *
 * The hooks (each one line in its file; all of them run only once hakios_ft_start found the word):
 *   NativeLegacyDisplay.cpp start()         hakios_ft_start: the state block (one heap block) and the report thread
 *   NativeLegacyDisplay.cpp validateSwap     event 1 V: the swap accepted, in WindowServer's own thread (its swap_submit
 *                                            under the family's gate): the task's CPU time (recount, every thread of it)
 *                                            and the calling thread's are read here
 *   NativeLegacyDisplay.cpp kickOnce         event 2 K: the direct path takes the swap up (the first time only); the GPU's
 *                                            last submitted fence is the one the display will wait for (gpuWrote's own
 *                                            target), and whether it was already done
 *                                            event 6: the swap took the copy path instead; event 7: a blank frame
 *   NativeLegacyDisplay.cpp kickOnce         event 3 FL: the four pipes flipped to the swap's surface
 *   NativeLegacyDisplay.cpp latchTick        event 4 L: the flip latched (with icedpu_vblirq=2 at the vblank interrupt)
 *   NativeLegacyDisplay.cpp retireSwap       event 5 R: the swap handed back to the family (WindowServer's swap done)
 *   hakios_iceland_gpu.c gt_account          the GPU interrupt's accounting of each fence: its submission, when the GPU
 *                                            could start it (the one before it finished), and when the interrupt saw it
 *   IcelandHidProbe.cpp gesture player       hakios_ft_input: what the player does now (key chord, 1-, 2-, 3-finger drag,
 *                                            nothing), so frames are counted per kind of input
 *
 * Per frame (direct scan-out: V K FL L R known), in microseconds:
 *   a: vv     swap to swap (WindowServer's own frame interval; gaps over 250 ms start an "idle start" instead)
 *      wscpu  WindowServer's CPU time between its last swap and this one (all its threads: compositing, encoding, the
 *             Metal-to-Vulkan lowering, everything)
 *      thcpu  the swapping thread's CPU time between its last swap and this one
 *      rv     the previous swap's retirement to this swap (a swap sent before the previous one retired counts "ahead")
 *      in     the player's last input to the next swap (the first one after it)
 *   b: (the frame's own fence: the last one submitted when the swap came; Core Animation sends the swap after its command
 *      buffer, so this is the frame's work or later work of another client)
 *      glat   the frame's GPU fence: submission to completion (as the interrupt saw it)
 *      gexec  the GPU's busy time for every fence since the previous frame's (each from its start: its submission or the
 *             end of the one before it, whichever is later)
 *      gv     the fence's completion after the swap (> 0: the display had to wait for the GPU; done before: "gpu first")
 *      sv     the fence's submission to the swap
 *   c: kq     the swap to the display taking it up (waiting behind the frame before it: one flip in flight at a time)
 *      kf     taken up to flipped (the GPU fence waited for, the slot mapped)
 *      fl     flipped to latched (the next vblank; the latch seen at the interrupt or the 0.5 ms poll)
 *      lr     latched to retired
 *      vl     the swap to the latch: submission to the panel
 *      cpy    a copied frame's swap to its retirement
 * Gaps between frames in refreshes (1, 2, 3, 4-7, 8-30, idle): latch to latch, and swap to swap. A latch 2..30 refreshes
 * after the one before is LATE: one or more refreshes showed the old frame again. With D = the previous latch + one
 * refresh - 0.5 ms (the last moment a flip could still make the next vblank):
 *   c-latch  the flip was written before D and still latched later (the display path)
 *   a        the swap itself came after D (WindowServer)
 *   b        the swap came in time, the GPU finished after D (the GPU)
 *   c-fence  swap and the frame's own fence in time, but the fence the display waits for (the last one submitted when it
 *            took the swap up: work sent after the swap) came back after D (the display path's wait target)
 *   c-flip   swap and GPU in time, the flip written after D anyway (the display path: the kick, the fence poll)
 * ("fence after": frames whose take-up fence was not the swap's own, i.e. the display also waited for later work.)
 * (A late frame is not always a missed one: WindowServer may simply have had nothing new to draw for a refresh. The
 * analysis script reads the gaps with the input kinds beside them.)
 *
 * Every 10 s (the report thread), lines "iceft: #<n> t=<uptime s> <tag>: ..." (tags sum, gaps, a, b, c, in; only "sum"
 * when the window had no frame). A histogram is "n/sum/max:b0,...,b9" in us, b over the limits 250 500 1000 2000 4000
 * 8333 16667 33333 66667 (b9: above). Analysis: build/runs/ft1/scripts/ft-table.py.
 *
 * Cost: a few loads and stores per event under a lock word of the block (no lck_grp, so __DATA grows by the two words
 * below only); the task's CPU time is recount's per-topology lifetime sum (no walk of its threads); no line per frame.
 *
 * FPS1 (01 Dec): piano's per-swap anchors (lenzhang/UniXNU-xiaomipad8pro docs/drivers/m120-throughput.md and presented-time.md,
 * BSD; facts only, no code), where this kernel reaches them; hakios_ft_mark from NativeLegacyDisplay, still nothing without
 * iceft=1 (NativeLegacyDisplay asks hakios_ft_on first). Two more lines every 10 s, after "c:":
 *   "p:" counts: the family's request words (IOMobileGraphicsFamily 26C5035r, the kernel request: +0x478 the layer mask,
 *        +0x47c the mask piano names the fence-ready mask and our validator reads as the disabled mask, +0x48c the drop
 *        reasons) at validation (before the family's finalize), at take-up and right before the flip: "ready" = +0x47c bit 0
 *        set, out of how many; layers == 1 and drops & ~8 at take-up; the panel's frame counter (INTF FRAME_COUNT +0x0ac of
 *        the interface whose counter moves, hakios_iceland_dpu_refresh: vsync-lock's probe) from right before the flip to its
 *        latch: 0 / 1 / 2 / 3 / 4+ frames (1 = latched at the next refresh; piano's frame info wants exactly 1), or not read;
 *        latches handled at the vblank interrupt's work (icedpu_vblirq=2) or by the poll; and icefps_pipe's outcome at each
 *        latch that found the next swap queued behind it (NativeLegacyDisplay pipeAdmit): flipped ahead, or why not
 *   "d:" histograms (us): se  SwapEnd (validateSwap, WindowServer's swap_submit) to the swap's retirement (what WindowServer waits)
 *                         fw  the GPU fence wait: its first poll to the fence seen back (only swaps that waited)
 *                         fo  the fence seen back after the GPU's own retirement of it (gt_account's interrupt time): poll lag
 *                         ph  the flip's place in the refresh: time since that refresh began, right before the flip
 *                         fi  the flip to the vblank interrupt that latched it (the CTL flush's acceptance, interrupt-timed)
 *                         il  that interrupt to the latch handled (the work loop's wake)
 *
 * WS1 (01 Dec): fps1a's "a" frames (every late one) left open where WindowServer's swapping thread ran and at what clocks
 * (its ps pull came back empty). At each swap (validateSwap, that thread) the CPU it runs on, the governor's d0 / d1 level
 * in MHz (bsd/dev/hakios_iceland_cpu.c hakios_iceland_gov_mhz) and the clock GPU DCVS last voted (hakios_iceland_gpu.c
 * hakios_iceland_gpu_cur_mhz); at its retirement, a drawing frame (a latch gap of 0..30 refreshes) is counted by each, and
 * as late when its gap was 2+. Two more lines every 10 s, after "d:":
 *   "w:" the frames by CPU 0..7 and the late ones; by the GPU's clock (<= 222 / <= 726 / <= 1050 / >= 1100 MHz: the bus
 *        votes 2.1 / up to 8.2 / up to 16.5 / 20.8 GB/s) and the late ones
 *   "f:" the same by d0's and d1's clock (< 1500 / < 2500 / < 3500 / >= 3500 MHz; 0 without the governor: the first)
 * Three reads at the swap, in the heap block; nothing without iceft=1.
 */
#include <kern/clock.h>
#include <kern/cpu_data.h>
#include <kern/cpu_number.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <kern/kalloc.h>
#include <kern/misc_protos.h>
#include <kern/recount.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <os/atomic_private.h>

struct proc;
extern void *get_bsdtask_info(task_t);
extern int proc_pid(struct proc *);
extern void proc_name_kdp(struct proc *, char *, int);
extern uint32_t hakios_iceland_gpu_agx_last(void);
extern uint32_t hakios_iceland_gpu_agx_retired(void);
extern void hakios_iceland_gpu_waitstat(uint32_t *irqs, uint32_t *masked, uint32_t *woken, uint32_t *polled);
/* NativeLegacyDisplay.cpp (vsync-lock=1): [5] the panel's measured refresh period in ps (0: not measured) */
extern volatile uint64_t native_legacy_lock[12] __attribute__((weak_import));
/* FPS1: bsd/dev/hakios_iceland_dpu.c (read only): the frame counter that moves and where the refresh stands; false off */
extern bool hakios_iceland_dpu_refresh(uint32_t *frame, uint64_t *since_ns, uint32_t *since_q16) __attribute__((weak_import));
/* WS1: bsd/dev/hakios_iceland_cpu.c (the governor's level of a domain in MHz, 0 without it) and hakios_iceland_gpu.c (the
 * clock DCVS last voted, 0 without DCVS); read only */
extern uint32_t hakios_iceland_gov_mhz(uint32_t d);
extern uint32_t hakios_iceland_gpu_cur_mhz(void);

void hakios_ft_start(void);
void hakios_ft_disp(unsigned event, const void *request, unsigned arg);
void hakios_ft_gpu(uint32_t fence, uint64_t sub, uint64_t start, uint64_t end);
void hakios_ft_input(unsigned kind);
bool hakios_ft_on(void);
void hakios_ft_mark(unsigned what, const void *request, uint64_t a, uint64_t b);

/* FPS1: hakios_ft_mark's WHAT (NativeLegacyDisplay.cpp) */
enum {
	FM_VMASK = 1,           /* validateSwap: a = layers | ready << 32, b = drops */
	FM_KMASK = 2,           /* the first take-up: the same words */
	FM_PREFLIP = 3,         /* right before the flip is written: the same words (the frame counter is read here) */
	FM_FENCE = 4,           /* the GPU fence seen back: a = the target fence, b = the first poll's mach time (0: no wait) */
	FM_LATCH = 5,           /* before event 4: a = the vblank interrupt's mach time (0: none), b = 1 at the interrupt's work */
	FM_PIPE = 6,            /* icefps_pipe at a latch with a swap queued behind: a = the outcome (FP_*) */
	FM_PIPEON = 7,          /* once, from start: a = icefps_pipe */
	FM_WATCH = 8,           /* icefps_pipe: the queued swap's fence was seen back while the one before waited for its latch */
	FM_TICK = 9,            /* S10G-K1 stut: a vsync notification went to the clients: a = the refresh start it reports (0: none), b = the vblank interrupt's mach time (0: none) */
};
#define FP_N            8       /* pipe outcomes: 1 flipped ahead, 2 not validated / queue, 3 layers / drops, 4 not ready, 5 fence,
	                         * 6 path (copy, scaled, half, stride), 7 no slot */

#define FT_FLIGHT       8               /* swaps tracked from V to R (the family's validated[] holds 8) */
#define FT_GRING        128             /* GPU fences remembered (by fence % FT_GRING) */
#define FT_NB           10
#define FT_IDLE_US      250000u         /* a gap longer than this starts an idle spell, not a frame interval */
#define FT_KINDS        5               /* input: none, key chord, 1-, 2-, 3-finger drag */
#define FT_CPUS         8               /* WS1: cpu0-5 (domain 0), cpu6-7 (domain 1) */
#define FT_FB           4               /* WS1: MHz buckets (ft_cbucket / ft_gbucket) */

enum { H_VV, H_WSCPU, H_THCPU, H_RV, H_IN, H_GLAT, H_GEXEC, H_GV, H_SV, H_KQ, H_KF, H_FL, H_LR, H_VL, H_CPY,
       H_SE, H_FW, H_FO, H_PH, H_FI, H_IL, H_TS, H_TL, H_TI, H_N };
static const char *const ft_hname[H_N] = {
	"vv", "wscpu", "thcpu", "rv", "in", "glat", "gexec", "gv", "sv", "kq", "kf", "fl", "lr", "vl", "cpy",
	"se", "fw", "fo", "ph", "fi", "il", "ts", "tl", "ti"
};
static const uint32_t ft_edge[FT_NB - 1] = { 250, 500, 1000, 2000, 4000, 8333, 16667, 33333, 66667 };
static const char *const ft_kname[FT_KINDS] = { "none", "key", "drag1", "drag2", "drag3" };

struct ft_hist {
	uint32_t n, max;
	uint64_t sum;
	uint32_t b[FT_NB];
};

struct ft_frame {
	uint64_t req, v, k, fl, l;
	uint32_t fv, fence, done_at_k;          /* the last fence submitted at the swap (the frame's own work) and at take-up */
	uint8_t used, copy, blank, latched;
	/* FPS1: the fence the display saw back (its target, when, the first poll), the frame counter before the flip and at the
	 * latch, the vblank interrupt that latched it */
	uint64_t fobs, fwait0, irq_at;
	uint32_t ftarget, fc0, fc1;
	uint8_t fc0_ok, fc1_ok, kmask, ahead;   /* ahead: icefps_pipe flipped it at the latch before it (its fence back before) */
	/* WS1: at the swap (validateSwap, WindowServer's swapping thread): its CPU, the governor's d0 / d1 MHz, the GPU's DCVS MHz */
	uint8_t cpu;
	uint16_t d0, d1, gmhz;
};

struct ft_gslot {
	uint32_t fence;
	uint32_t pad;
	uint64_t sub, start, end;
};

/* what one report says: reset at each report */
struct ft_stats {
	uint32_t frames, direct, copy, blank, idle_starts, gpu_waited, gpu_unknown, ahead, gpu_first, fence_after;
	uint32_t late[5];                       /* a, b, c-latch, c-flip, c-fence */
	uint32_t lost;                          /* refreshes that showed an old frame again, summed over the late frames */
	uint32_t ticks, tps[5];                 /* S10G-K1 stut ("t:"): vsync notifications sent; ticks between two swap arrivals 1/2/3/4-7/8+ (the idle spell's first swap not counted) */
	uint32_t ll[6], vr[6];                  /* gaps in refreshes: latch to latch, swap to swap */
	uint64_t wscpu_us;
	uint64_t kind_us[FT_KINDS];
	uint32_t kind_frames[FT_KINDS], marks[FT_KINDS];
	/* FPS1 ("p:"): +0x47c bit 0 set / looked at, at validation, take-up, flip; layers == 1 and drops at take-up; the frame
	 * counter from flip to latch 0 / 1 / 2 / 3 / 4+ and not read; latches at the interrupt / by the poll; pipe outcomes */
	uint32_t rdy[3][2], lay1, drops, fcd[5], fc_none, lirq, lpoll, pipe[FP_N], watch;
	struct ft_hist h[H_N];
	/* S16-K1 LF-04 / C2-M01 ("slow:"): this window's slowest swap-to-swap gap (vv) and slowest validate-to-latch frame, stamped with their
	 * mach time, the swapping CPU, WindowServer's CPU since the swap before, the vsync notifications since then, and the frame's
	 * validate-to-take-up (kq), take-up-to-flip (kf) and flip-to-latch (fl) in us */
	uint64_t slow_vv, slow_vv_at, slow_vl, slow_vl_at;
	uint32_t slow_vv_cpu, slow_vv_wscpu, slow_vv_ticks, slow_vl_kq, slow_vl_kf, slow_vl_fl, slow_vl_cpu;
	/* WS1 ("w:" and "f:"): the drawing frames (a latch gap of 0..30 refreshes) by the CPU WindowServer swapped from, by the
	 * governor's d0 / d1 MHz and the GPU's DCVS MHz at the swap (FT_FB buckets each), and the late ones among them */
	uint32_t wcpu[FT_CPUS][2], wd0[FT_FB][2], wd1[FT_FB][2], wg[FT_FB][2];
};

struct ft {
	uint32_t lock;
	uint32_t seq;
	uint64_t t0;
	struct ft_stats s;
	struct ft_frame f[FT_FLIGHT];
	uint64_t last_v, last_r, last_l, last_cpu, last_th, last_tid;
	uint64_t prev_v;                        /* icegap: the swap before last_v (0: none / a new process) */
	uint64_t last_tick;                     /* S10G-K1 stut: when the last vsync notification went (mach time), and how many since the last swap arrival */
	uint32_t ticks_since;
	uint32_t last_fence;
	int last_pid;
	uint64_t in_at;
	uint32_t in_kind, in_pending, ever_marked;
	uint32_t pipe_on;                       /* FPS1: icefps_pipe, as NativeLegacyDisplay read it */
	uint64_t gbusy, gjobs;                  /* the interrupt's adds (mach time, fences), atomics */
	struct ft_gslot g[FT_GRING];
	char name[20], line[640];
	struct ft_stats snap;                   /* the report thread's copy */
};

/* the only __DATA of this file: the block (published once) and "looked at the word" */
static struct ft *ft;
static uint32_t ft_looked;
static uint32_t ft_win_s;               /* S16-K1 C2-M01: iceft_win=N (test word, seconds 2..60; 0 = the default 10) is the report window (zero: no __DATA init) */

static uint64_t
ft_us(uint64_t abs)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(abs, &ns);
	return ns / 1000;
}

static void
ft_lock(struct ft *t)
{
	disable_preemption();
	while (!os_atomic_cmpxchg(&t->lock, 0u, 1u, acquire)) {
		while (os_atomic_load(&t->lock, relaxed) != 0) {
		}
	}
}

static void
ft_unlock(struct ft *t)
{
	os_atomic_store(&t->lock, 0u, release);
	enable_preemption();
}

static void
ft_add(struct ft_stats *s, unsigned which, uint64_t us)
{
	struct ft_hist *h = &s->h[which];
	unsigned b = 0;

	while (b < FT_NB - 1 && us >= ft_edge[b]) {
		b++;
	}
	h->b[b]++;
	h->n++;
	h->sum += us;
	if (us > h->max) {
		h->max = us > 0xffffffffull ? 0xffffffffu : (uint32_t)us;
	}
}

/* refreshes -> 1, 2, 3, 4-7, 8-30 (index 0..4); 0 (two in one refresh) counts with 1 */
static unsigned
ft_rbucket(uint64_t k)
{
	return k <= 1 ? 0 : k == 2 ? 1 : k == 3 ? 2 : k <= 7 ? 3 : 4;
}

/* WS1: a CPU clock's bucket: under 1500, 2500, 3500 MHz, or above (no governor: 0 MHz, the first) */
static unsigned
ft_cbucket(uint32_t mhz)
{
	return mhz < 1500 ? 0 : mhz < 2500 ? 1 : mhz < 3500 ? 2 : 3;
}

/* WS1: a GPU clock's bucket by its bus vote: up to 222 MHz (2.1 GB/s), 726 (5.3-8.2 GB/s), 1050 (12.4-16.5), 1100+ (20.8) */
static unsigned
ft_gbucket(uint32_t mhz)
{
	return mhz <= 222 ? 0 : mhz <= 726 ? 1 : mhz <= 1050 ? 2 : 3;
}

/* the panel's refresh period in us (vsync-lock=1's measured one, else 120 Hz) */
static uint64_t
ft_period_us(void)
{
	uint64_t ps = &native_legacy_lock != NULL ? native_legacy_lock[5] : 0;

	return ps >= 2000000000ull && ps <= 40000000000ull ? ps / 1000000ull : 8333;
}

static struct ft_frame *
ft_frame_of(struct ft *t, uint64_t req)
{
	for (unsigned i = 0; i < FT_FLIGHT; i++) {
		if (t->f[i].used && t->f[i].req == req) {
			return &t->f[i];
		}
	}
	return NULL;
}

static bool
ft_gget(struct ft *t, uint32_t fence, uint64_t *sub, uint64_t *start, uint64_t *end)
{
	struct ft_gslot *g = &t->g[fence % FT_GRING];

	if (fence == 0 || os_atomic_load(&g->fence, acquire) != fence) {
		return false;
	}
	*sub = g->sub;
	*start = g->start;
	*end = g->end;
	os_atomic_thread_fence(acquire);
	return os_atomic_load(&g->fence, relaxed) == fence;
}

/* with the lock held: a frame retired, its numbers into the report */
static void
ft_finish(struct ft *t, struct ft_frame *f, uint64_t now)
{
	struct ft_stats *s = &t->s;
	const uint64_t p = ft_period_us();

	s->frames++;
	if (f->blank) {
		s->blank++;
		return;
	}
	ft_add(s, H_SE, now > f->v ? ft_us(now - f->v) : 0);   /* FPS1: SwapEnd to the retirement */
	if (f->copy || !f->fl || !f->l) {
		s->copy++;
		ft_add(s, H_CPY, ft_us(now - f->v));
		return;
	}
	s->direct++;
	s->kind_frames[t->in_kind < FT_KINDS ? t->in_kind : 0]++;
	uint64_t k = 0;
	const bool gap = t->last_l != 0 && f->l > t->last_l && ft_us(f->l - t->last_l) < FT_IDLE_US;
	if (gap) {
		k = (ft_us(f->l - t->last_l) + p / 2) / p;
		s->ll[ft_rbucket(k)]++;
	} else {
		s->ll[5]++;
	}
	if (gap && k <= 30) {
		/* WS1: a drawing frame, late when its latch came 2+ refreshes after the one before */
		const uint32_t late = k >= 2;

		s->wcpu[f->cpu < FT_CPUS ? f->cpu : FT_CPUS - 1][0]++;
		s->wcpu[f->cpu < FT_CPUS ? f->cpu : FT_CPUS - 1][1] += late;
		s->wd0[ft_cbucket(f->d0)][0]++;
		s->wd0[ft_cbucket(f->d0)][1] += late;
		s->wd1[ft_cbucket(f->d1)][0]++;
		s->wd1[ft_cbucket(f->d1)][1] += late;
		s->wg[ft_gbucket(f->gmhz)][0]++;
		s->wg[ft_gbucket(f->gmhz)][1] += late;
	}
	if (f->k) {
		ft_add(s, H_KQ, ft_us(f->k - f->v));
		ft_add(s, H_KF, f->fl > f->k ? ft_us(f->fl - f->k) : 0);
	}
	ft_add(s, H_FL, f->l > f->fl ? ft_us(f->l - f->fl) : 0);
	ft_add(s, H_LR, now > f->l ? ft_us(now - f->l) : 0);
	ft_add(s, H_VL, f->l > f->v ? ft_us(f->l - f->v) : 0);
	if (f->l > f->v && ft_us(f->l - f->v) > s->slow_vl) {   /* S16-K1 LF-04: the window's slowest validate-to-latch frame */
		s->slow_vl = ft_us(f->l - f->v);
		s->slow_vl_at = f->l;
		s->slow_vl_cpu = f->cpu;
		s->slow_vl_kq = f->k > f->v ? (uint32_t)ft_us(f->k - f->v) : 0;
		s->slow_vl_kf = f->k && f->fl > f->k ? (uint32_t)ft_us(f->fl - f->k) : 0;
		s->slow_vl_fl = f->l > f->fl ? (uint32_t)ft_us(f->l - f->fl) : 0;
	}
	/* (b) from the frame's own fence: the last one submitted when WindowServer sent the swap */
	uint64_t gsub = 0, gstart = 0, gend = 0, ksub = 0, kstart = 0, kend = 0;
	const bool gk = ft_gget(t, f->fv, &gsub, &gstart, &gend);
	if (gk) {
		ft_add(s, H_GLAT, gend > gsub ? ft_us(gend - gsub) : 0);
		if (gend > f->v) {
			ft_add(s, H_GV, ft_us(gend - f->v));
		} else {
			s->gpu_first++;
		}
		if (f->v > gsub) {
			ft_add(s, H_SV, ft_us(f->v - gsub));
		}
		/* the GPU's busy time since the previous frame's fence (at most 64 fences back) */
		if (t->last_fence != 0 && (int32_t)(f->fv - t->last_fence) > 0 && f->fv - t->last_fence <= 64) {
			uint64_t busy = 0, a, b, c;

			for (uint32_t x = t->last_fence + 1; x != f->fv + 1; x++) {
				if (ft_gget(t, x, &a, &b, &c) && c > b) {
					busy += c - b;
				}
			}
			ft_add(s, H_GEXEC, ft_us(busy));
		}
	} else if (f->fv != 0) {
		s->gpu_unknown++;
	}
	/* the fence the display waits for is the last one submitted when it took the swap up (gpuWrote's target); FPS1: the one
	 * gpuWrote reported waiting for when it did (the same fence without icefps_pipe, the swap's own one with it) */
	const uint32_t wt = f->ftarget != 0 ? f->ftarget : f->fence;
	const bool kk = wt != 0 && wt != f->fv && ft_gget(t, wt, &ksub, &kstart, &kend);
	if (wt != 0 && wt != f->fv) {
		s->fence_after++;               /* work submitted after the swap was waited for too */
	}
	if (f->fence != 0 && f->done_at_k != 0 && (int32_t)(f->done_at_k - f->fence) < 0) {
		s->gpu_waited++;                /* the fence was not back when the display took the swap up */
	}
	/* FPS1: the fence wait and its lag behind the GPU, the frame counter from flip to latch, the vblank interrupt */
	if (f->fobs != 0 && f->fwait0 != 0 && f->fobs > f->fwait0) {
		ft_add(s, H_FW, ft_us(f->fobs - f->fwait0));
	}
	if (f->fobs != 0 && f->ftarget != 0 && !f->ahead) {
		uint64_t xs = 0, xb = 0, xe = 0;

		if (ft_gget(t, f->ftarget, &xs, &xb, &xe) && xe != 0) {
			ft_add(s, H_FO, f->fobs > xe ? ft_us(f->fobs - xe) : 0);
		}
	}
	if (f->fc0_ok && f->fc1_ok) {
		const uint32_t d = f->fc1 - f->fc0;

		s->fcd[d >= 4 ? 4 : d]++;
	} else {
		s->fc_none++;
	}
	if (f->irq_at != 0 && f->irq_at >= f->fl) {
		ft_add(s, H_FI, ft_us(f->irq_at - f->fl));
		if (f->l >= f->irq_at) {
			ft_add(s, H_IL, ft_us(f->l - f->irq_at));
		}
	}
	if (gap && k >= 2 && k <= 30) {
		uint64_t dl = 0;

		nanoseconds_to_absolutetime(p * 1000 > 500000 ? p * 1000 - 500000 : p * 1000, &dl);
		dl += t->last_l;
		s->lost += (uint32_t)(k - 1);
		if (f->fl < dl) {
			s->late[2]++;           /* c-latch */
		} else if (f->v >= dl) {
			s->late[0]++;           /* a */
		} else if (gk && gend >= dl) {
			s->late[1]++;           /* b */
		} else if (kk && kend >= dl) {
			s->late[4]++;           /* c-fence: the frame's own work was done, the display waited for later work */
		} else {
			s->late[3]++;           /* c-flip */
		}
	}
	t->last_l = f->l;
	if (f->fv != 0) {
		t->last_fence = f->fv;
	}
}

static void
ft_hist_str(char *out, size_t size, const char *name, const struct ft_hist *h)
{
	snprintf(out, size, " %s %u/%llu/%u:%u,%u,%u,%u,%u,%u,%u,%u,%u,%u", name, h->n, h->sum, h->max, h->b[0], h->b[1],
	    h->b[2], h->b[3], h->b[4], h->b[5], h->b[6], h->b[7], h->b[8], h->b[9]);
}

static void
ft_line_hists(struct ft *t, const char *head, unsigned from, unsigned to)
{
	size_t at = strlcpy(t->line, head, sizeof(t->line));

	for (unsigned i = from; i < to && at < sizeof(t->line); i++) {
		ft_hist_str(t->line + at, sizeof(t->line) - at, ft_hname[i], &t->snap.h[i]);
		at += strlen(t->line + at);
	}
	printf("%s\n", t->line);
}

static void
ft_report(void *arg __unused, wait_result_t wr __unused)
{
	struct ft *t = ft;

	printf("iceft: frame-time probe ON (iceft=1): a report every 10 s, \"iceft: #<n> t=<s> <tag>:\" lines (sum, gaps, a, b, c, in); "
	    "histograms n/sum/max:b0..b9 in us over 250 500 1000 2000 4000 8333 16667 33333 66667\n");
	for (;;) {
		assert_wait_timeout((event_t)&t->seq, THREAD_UNINT, ft_win_s ? ft_win_s * 1000 : 10000, NSEC_PER_MSEC);
		(void)thread_block(THREAD_CONTINUE_NULL);

		const uint64_t now = mach_absolute_time();
		uint64_t up = 0, win;
		char head[64];

		ft_lock(t);
		t->s.kind_us[t->in_kind < FT_KINDS ? t->in_kind : 0] += ft_us(now - t->in_at);
		t->in_at = now;
		t->snap = t->s;
		bzero(&t->s, sizeof(t->s));
		win = ft_us(now - t->t0) / 1000;
		const uint64_t w0 = t->t0;      /* S16-K1: the window's start, for the slow frames' offsets */
		t->t0 = now;
		const uint32_t n = ++t->seq;
		const int pid = t->last_pid;
		const uint32_t marked = t->ever_marked;
		ft_unlock(t);
		const uint64_t gbusy = os_atomic_xchg(&t->gbusy, 0ull, relaxed);
		const uint64_t gjobs = os_atomic_xchg(&t->gjobs, 0ull, relaxed);
		uint32_t irqs = 0, masked = 0, woken = 0, polled = 0;
		hakios_iceland_gpu_waitstat(&irqs, &masked, &woken, &polled);
		absolutetime_to_nanoseconds(now, &up);
		const struct ft_stats *s = &t->snap;
		snprintf(head, sizeof(head), "iceft: #%u t=%llu.%03llu", n, up / NSEC_PER_SEC, (up / NSEC_PER_MSEC) % 1000);

		printf("%s sum: %llu ms, frames %u (direct %u copy %u blank %u), idle starts %u; refresh %llu us; late %u (a %u b %u "
		    "c-latch %u c-flip %u c-fence %u), refreshes lost %u; gpu waited %u unknown %u; ws %s[%d] cpu %llu ms; gpu busy %llu "
		    "ms, %llu fences, irq %u%s\n", head, win, s->frames, s->direct, s->copy, s->blank, s->idle_starts, ft_period_us(),
		    s->late[0] + s->late[1] + s->late[2] + s->late[3] + s->late[4], s->late[0], s->late[1], s->late[2], s->late[3],
		    s->late[4], s->lost, s->gpu_waited, s->gpu_unknown, t->name, pid, s->wscpu_us / 1000, ft_us(gbusy) / 1000, gjobs,
		    irqs, masked ? " MASKED (GPU times late)" : "");
		if (s->frames == 0) {
			continue;
		}
		printf("%s gaps: latch 1/2/3/4-7/8-30/idle %u %u %u %u %u %u; swap %u %u %u %u %u %u; ahead %u, gpu first %u, fence "
		    "after %u\n", head, s->ll[0], s->ll[1], s->ll[2], s->ll[3], s->ll[4], s->ll[5], s->vr[0], s->vr[1], s->vr[2], s->vr[3],
		    s->vr[4], s->vr[5], s->ahead, s->gpu_first, s->fence_after);
		if (s->slow_vv != 0 || s->slow_vl != 0) {
			/* S16-K1 LF-04 / C2-M01: the window's slowest frames, with their offset from the window's start (the same offset every window
			 * = a cadence of ours; moving with iceft_win = the probe or the collector) and what ran: CPU, WindowServer CPU since the
			 * swap before, vsync notifications since then; for the frame: validate-to-take-up / take-up-to-flip / flip-to-latch */
			uint64_t vv_up = 0, vl_up = 0;
			absolutetime_to_nanoseconds(s->slow_vv_at, &vv_up);
			absolutetime_to_nanoseconds(s->slow_vl_at, &vl_up);
			printf("%s slow: vv %llu us at +%llu ms (t=%llu.%03llu, cpu %u, ws cpu %u us, ticks %u); validate-to-latch %llu us at +%llu ms "
			    "(t=%llu.%03llu, cpu %u: kq %u kf %u fl %u us); window %llu ms\n", head, s->slow_vv,
			    ft_us(s->slow_vv_at > w0 ? s->slow_vv_at - w0 : 0) / 1000, vv_up / NSEC_PER_SEC, (vv_up / NSEC_PER_MSEC) % 1000,
			    s->slow_vv_cpu, s->slow_vv_wscpu, s->slow_vv_ticks, s->slow_vl,
			    ft_us(s->slow_vl_at > w0 ? s->slow_vl_at - w0 : 0) / 1000, vl_up / NSEC_PER_SEC, (vl_up / NSEC_PER_MSEC) % 1000,
			    s->slow_vl_cpu, s->slow_vl_kq, s->slow_vl_kf, s->slow_vl_fl, win);
		}
		char h2[80];
		snprintf(h2, sizeof(h2), "%s a:", head);
		ft_line_hists(t, h2, H_VV, H_GLAT);
		snprintf(h2, sizeof(h2), "%s b:", head);
		ft_line_hists(t, h2, H_GLAT, H_KQ);
		snprintf(h2, sizeof(h2), "%s c:", head);
		ft_line_hists(t, h2, H_KQ, H_SE);
		/* FPS1: piano's anchors and the pipe */
		const uint32_t queued = s->pipe[1] + s->pipe[2] + s->pipe[3] + s->pipe[4] + s->pipe[5] + s->pipe[6] + s->pipe[7];
		printf("%s p: ready validate %u/%u take-up %u/%u flip %u/%u; layers1 %u drops %u; frames flip-latch 0/1/2/3/4+ %u %u %u %u %u "
		    "unread %u; latch irq %u poll %u; pipe %s: queued %u: ahead %u, unvalidated %u, layers %u, not ready %u, fence %u, "
		    "path %u, slot %u; fence back early %u\n", head, s->rdy[0][0], s->rdy[0][1], s->rdy[1][0], s->rdy[1][1], s->rdy[2][0],
		    s->rdy[2][1], s->lay1, s->drops, s->fcd[0], s->fcd[1], s->fcd[2], s->fcd[3], s->fcd[4], s->fc_none, s->lirq, s->lpoll,
		    t->pipe_on ? "on" : "off", queued, s->pipe[1], s->pipe[2], s->pipe[3], s->pipe[4], s->pipe[5], s->pipe[6], s->pipe[7],
		    s->watch);
		snprintf(h2, sizeof(h2), "%s d:", head);
		ft_line_hists(t, h2, H_SE, H_TS);
		snprintf(h2, sizeof(h2), "%s t: ticks %u; per swap 1/2/3/4-7/8+ %u %u %u %u %u;", head, s->ticks, s->tps[0], s->tps[1], s->tps[2],
		    s->tps[3], s->tps[4]);
		ft_line_hists(t, h2, H_TS, H_N);
		/* WS1: the drawing frames (and the late ones) by WindowServer's CPU at the swap and the clocks then */
		printf("%s w: cpu %u,%u,%u,%u,%u,%u,%u,%u late %u,%u,%u,%u,%u,%u,%u,%u; gpu MHz <=222/<=726/<=1050/>=1100 %u,%u,%u,%u "
		    "late %u,%u,%u,%u\n", head, s->wcpu[0][0], s->wcpu[1][0], s->wcpu[2][0], s->wcpu[3][0], s->wcpu[4][0],
		    s->wcpu[5][0], s->wcpu[6][0], s->wcpu[7][0], s->wcpu[0][1], s->wcpu[1][1], s->wcpu[2][1], s->wcpu[3][1],
		    s->wcpu[4][1], s->wcpu[5][1], s->wcpu[6][1], s->wcpu[7][1], s->wg[0][0], s->wg[1][0], s->wg[2][0], s->wg[3][0],
		    s->wg[0][1], s->wg[1][1], s->wg[2][1], s->wg[3][1]);
		printf("%s f: d0 MHz <1500/<2500/<3500/>=3500 %u,%u,%u,%u late %u,%u,%u,%u; d1 %u,%u,%u,%u late %u,%u,%u,%u\n", head,
		    s->wd0[0][0], s->wd0[1][0], s->wd0[2][0], s->wd0[3][0], s->wd0[0][1], s->wd0[1][1], s->wd0[2][1], s->wd0[3][1],
		    s->wd1[0][0], s->wd1[1][0], s->wd1[2][0], s->wd1[3][0], s->wd1[0][1], s->wd1[1][1], s->wd1[2][1], s->wd1[3][1]);
		if (marked) {
			printf("%s in: %s %llu/%u %s %llu/%u %s %llu/%u %s %llu/%u %s %llu/%u (ms/frames); marks %u %u %u %u\n", head,
			    ft_kname[0], s->kind_us[0] / 1000, s->kind_frames[0], ft_kname[1], s->kind_us[1] / 1000, s->kind_frames[1],
			    ft_kname[2], s->kind_us[2] / 1000, s->kind_frames[2], ft_kname[3], s->kind_us[3] / 1000, s->kind_frames[3],
			    ft_kname[4], s->kind_us[4] / 1000, s->kind_frames[4], s->marks[1], s->marks[2], s->marks[3], s->marks[4]);
		}
	}
}

/* NativeLegacyDisplay::start (thread context): the word, the block and the report thread, once */
void
hakios_ft_start(void)
{
	uint32_t on = 0;
	thread_t th;

	if (os_atomic_xchg(&ft_looked, 1u, relaxed) != 0) {
		return;
	}
	if (!PE_parse_boot_argn("iceft", &on, sizeof(on)) || on == 0) {
		return;
	}
	uint32_t win = 0;
	if (PE_parse_boot_argn("iceft_win", &win, sizeof(win)) && win >= 2 && win <= 60) {
		ft_win_s = win;         /* S16-K1 C2-M01 (test): the 10-s stall test moves the window; the display's own 10-s lines stay at 10 s */
	}
	struct ft *t = kalloc_data(sizeof(*t), Z_WAITOK | Z_ZERO);
	if (t == NULL) {
		printf("iceft: no memory: off\n");
		return;
	}
	t->t0 = t->in_at = mach_absolute_time();
	t->last_pid = -1;
	strlcpy(t->name, "?", sizeof(t->name));
	os_atomic_store(&ft, t, release);
	if (kernel_thread_start(ft_report, NULL, &th) != KERN_SUCCESS) {
		printf("iceft: no report thread: the counters run, nothing is said\n");
		return;
	}
	thread_deallocate(th);
}

/* NativeLegacyDisplay's events (the family's gate / work loop, thread context) */
void
hakios_ft_disp(unsigned event, const void *request, unsigned arg)
{
	struct ft *t = os_atomic_load(&ft, acquire);

	if (t == NULL || request == NULL) {
		return;
	}
	const uint64_t now = mach_absolute_time(), req = (uint64_t)(uintptr_t)request;
	struct ft_frame *f;

	if (event == 1) {
		task_t task = current_task();
		thread_t self = current_thread();
		const struct recount_times_mach tm = recount_task_times(task);
		const uint64_t cpu = tm.rtm_user + tm.rtm_system, thc = recount_thread_time_mach(self), tid = thread_tid(self);
		struct proc *p = get_bsdtask_info(task);
		const int pid = p != NULL ? proc_pid(p) : -1;
		const uint32_t fv = hakios_iceland_gpu_agx_last();
		/* WS1: where and how fast the swapping thread ran, and the GPU's clock, at the swap (reads only) */
		const uint32_t wcpu = (uint32_t)cpu_number(), wd0 = hakios_iceland_gov_mhz(0), wd1 = hakios_iceland_gov_mhz(1);
		const uint32_t wg = hakios_iceland_gpu_cur_mhz();
		bool fresh = false;

		ft_lock(t);
		struct ft_stats *s = &t->s;
		if (pid != t->last_pid) {
			fresh = true;
			t->last_pid = pid;
			t->last_v = t->last_r = 0;
			t->prev_v = 0;
		}
		const bool near = t->last_v != 0 && ft_us(now - t->last_v) < FT_IDLE_US;
		if (t->last_tick != 0 && now >= t->last_tick) {
			ft_add(s, H_TS, ft_us(now - t->last_tick));      /* stut: the last vsync notification to this swap */
		}
		if (near) {
			const uint64_t vv = ft_us(now - t->last_v), per = ft_period_us();

			ft_add(s, H_VV, vv);
			if (vv > s->slow_vv) {  /* S16-K1 LF-04: the window's slowest gap, with what was going on */
				s->slow_vv = vv;
				s->slow_vv_at = now;
				s->slow_vv_cpu = wcpu;
				s->slow_vv_wscpu = cpu >= t->last_cpu ? (uint32_t)ft_us(cpu - t->last_cpu) : 0;
				s->slow_vv_ticks = t->ticks_since;
			}
			s->tps[t->ticks_since <= 1 ? 0 : t->ticks_since == 2 ? 1 : t->ticks_since == 3 ? 2 : t->ticks_since <= 7 ? 3 : 4]++;
			s->vr[ft_rbucket((vv + per / 2) / per)]++;
			if (cpu >= t->last_cpu) {
				ft_add(s, H_WSCPU, ft_us(cpu - t->last_cpu));
				s->wscpu_us += ft_us(cpu - t->last_cpu);
			}
			if (tid == t->last_tid && thc >= t->last_th) {
				ft_add(s, H_THCPU, ft_us(thc - t->last_th));
			}
		} else {
			s->idle_starts++;
			s->vr[5]++;
		}
		if (near && t->last_v > t->last_r) {
			s->ahead++;             /* the swap before this one has not retired yet */
		} else if (near && t->last_r != 0 && now >= t->last_r) {
			ft_add(s, H_RV, ft_us(now - t->last_r));
		}
		if (t->in_pending) {
			ft_add(s, H_IN, ft_us(now - t->in_at));
			t->in_pending = 0;
		}
		f = ft_frame_of(t, req);
		if (f == NULL) {
			unsigned pick = 0;

			for (unsigned i = 0; i < FT_FLIGHT; i++) {
				if (!t->f[i].used) {
					pick = i;
					break;
				}
				if (t->f[i].v < t->f[pick].v) {
					pick = i;       /* all in use: the oldest (a swap the family cancelled) goes */
				}
			}
			f = &t->f[pick];
		}
		bzero(f, sizeof(*f));
		f->used = 1;
		f->req = req;
		f->v = now;
		f->fv = fv;
		f->cpu = (uint8_t)(wcpu < 255 ? wcpu : 255);
		f->d0 = (uint16_t)(wd0 < 0xffff ? wd0 : 0xffff);
		f->d1 = (uint16_t)(wd1 < 0xffff ? wd1 : 0xffff);
		f->gmhz = (uint16_t)(wg < 0xffff ? wg : 0xffff);
		t->prev_v = t->last_v;
		t->last_v = now;
		t->ticks_since = 0;
		t->last_cpu = cpu;
		t->last_th = thc;
		t->last_tid = tid;
		ft_unlock(t);
		if (fresh && p != NULL) {
			char name[20] = "?";

			proc_name_kdp(p, name, sizeof(name));
			ft_lock(t);
			strlcpy(t->name, name, sizeof(t->name));
			ft_unlock(t);
			printf("iceft: swaps from %s[%d]: its CPU time read at each swap\n", name, pid);
		}
		return;
	}
	const uint32_t last = event == 2 ? hakios_iceland_gpu_agx_last() : 0;
	const uint32_t done = event == 2 ? hakios_iceland_gpu_agx_retired() : 0;

	ft_lock(t);
	f = ft_frame_of(t, req);
	if (f != NULL) {
		switch (event) {
		case 2:
			if (f->k == 0) {
				f->k = now;
				f->fence = last;
				f->done_at_k = done;
			}
			break;
		case 3:
			f->fl = now;
			break;
		case 4:
			f->l = now;
			f->latched = arg != 0;
			break;
		case 5:
			ft_finish(t, f, now);
			f->used = 0;
			t->last_r = now;
			break;
		case 6:
			f->copy = 1;
			break;
		case 7:
			f->blank = 1;
			break;
		default:
			break;
		}
	}
	ft_unlock(t);
}

/* hakios_iceland_gpu.c gt_account: the interrupt (gt_lock held, interrupts off) saw FENCE done at END */
void
hakios_ft_gpu(uint32_t fence, uint64_t sub, uint64_t start, uint64_t end)
{
	struct ft *t = os_atomic_load(&ft, acquire);

	if (t == NULL) {
		return;
	}
	struct ft_gslot *g = &t->g[fence % FT_GRING];

	os_atomic_store(&g->fence, 0u, relaxed);
	os_atomic_thread_fence(release);
	g->sub = sub;
	g->start = start;
	g->end = end;
	os_atomic_store(&g->fence, fence, release);
	if (end > start) {
		os_atomic_add(&t->gbusy, end - start, relaxed);
	}
	os_atomic_inc(&t->gjobs, relaxed);
}

/* the gesture player (IcelandHidProbe.cpp): 0 nothing, 1 a key chord, 2..4 a drag of 1..3 fingers */
void
hakios_ft_input(unsigned kind)
{
	struct ft *t = os_atomic_load(&ft, acquire);

	if (t == NULL) {
		return;
	}
	const uint64_t now = mach_absolute_time();

	kind = kind < FT_KINDS ? kind : 0;
	ft_lock(t);
	t->s.kind_us[t->in_kind < FT_KINDS ? t->in_kind : 0] += ft_us(now - t->in_at);
	t->in_kind = kind;
	t->in_at = now;
	if (kind != 0) {
		t->in_pending = 1;
		t->s.marks[kind]++;
		t->ever_marked = 1;
	}
	ft_unlock(t);
}

/* icegap (hakios_icegap.c, read only): the mach time of WindowServer's last swap (validateSwap) and of the one before it; false while
 * iceft=1 has not made the block or no swap came yet. Two loads of each, retried when a swap came in between. */
bool
hakios_ft_last_swaps(uint64_t *last, uint64_t *prev)
{
	struct ft *t = os_atomic_load(&ft, acquire);
	uint64_t a = 0, b = 0, c = 0;

	if (t == NULL) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		a = os_atomic_load(&t->last_v, relaxed);
		b = os_atomic_load(&t->prev_v, relaxed);
		c = os_atomic_load(&t->last_v, relaxed);
		if (a == c) {
			break;
		}
	}
	*last = c;
	*prev = a == c ? b : 0;
	return c != 0;
}

/* FPS1: true once iceft=1 made the block (NativeLegacyDisplay asks before it reads anything for hakios_ft_mark) */
bool
hakios_ft_on(void)
{
	return os_atomic_load(&ft, acquire) != NULL;
}

/* FPS1: the panel's frame counter and the time since the current refresh began (us; UINT64_MAX not known); false: no counter
 * (vsync-lock's probe found none, or QEMU). Two 32-bit device reads, outside the block's lock. */
static bool
ft_frame_now(uint32_t *frame, uint64_t *since_us)
{
	uint64_t ns = UINT64_MAX;
	uint32_t q16 = ~0u;

	*since_us = UINT64_MAX;
	if (&hakios_iceland_dpu_refresh == NULL || !hakios_iceland_dpu_refresh(frame, &ns, &q16)) {
		return false;
	}
	if (ns != UINT64_MAX) {
		*since_us = ns / 1000;
	} else if (q16 != ~0u) {
		*since_us = ((uint64_t)q16 * ft_period_us()) >> 16;
	}
	return true;
}

/* FPS1: NativeLegacyDisplay's anchors (FM_*: see the enum above); the family's gate / work loop, thread context */
void
hakios_ft_mark(unsigned what, const void *request, uint64_t a, uint64_t b)
{
	struct ft *t = os_atomic_load(&ft, acquire);

	if (t == NULL) {
		return;
	}
	const uint64_t now = mach_absolute_time();
	uint32_t frame = 0;
	uint64_t since = UINT64_MAX;
	const bool fc = (what == FM_PREFLIP || what == FM_LATCH) && ft_frame_now(&frame, &since);
	const uint32_t ready = (uint32_t)(a >> 32) & 1, lay1 = (uint32_t)a == 1, drops = (b & ~8ull) != 0;
	struct ft_frame *f;

	ft_lock(t);
	struct ft_stats *s = &t->s;
	f = request != NULL ? ft_frame_of(t, (uint64_t)(uintptr_t)request) : NULL;
	switch (what) {
	case FM_VMASK:
		s->rdy[0][0] += ready;
		s->rdy[0][1]++;
		break;
	case FM_KMASK:
		if (f != NULL && !f->kmask) {
			f->kmask = 1;
			s->rdy[1][0] += ready;
			s->rdy[1][1]++;
			s->lay1 += lay1;
			s->drops += drops;
		}
		break;
	case FM_PREFLIP:
		s->rdy[2][0] += ready;
		s->rdy[2][1]++;
		if (f != NULL) {
			f->fc0 = frame;
			f->fc0_ok = fc;
		}
		if (fc && since != UINT64_MAX) {
			ft_add(s, H_PH, since);
		}
		break;
	case FM_FENCE:
		if (f != NULL && f->fobs == 0) {
			f->fobs = now;
			f->ftarget = (uint32_t)a;
			f->ahead = b == UINT64_MAX;
			f->fwait0 = f->ahead ? 0 : b;
		}
		break;
	case FM_LATCH:
		if (f != NULL) {
			f->fc1 = frame;
			f->fc1_ok = fc;
			f->irq_at = a;
		}
		if (b) {
			s->lirq++;
		} else {
			s->lpoll++;
		}
		break;
	case FM_TICK:
		t->last_tick = now;
		t->ticks_since++;
		s->ticks++;
		if (a != 0 && now >= a) {
			ft_add(s, H_TL, ft_us(now - a));        /* the refresh start the notification reports, to its sending */
		}
		if (b != 0 && now >= b) {
			ft_add(s, H_TI, ft_us(now - b));        /* the vblank interrupt to the notification */
		}
		break;
	case FM_PIPE:
		s->pipe[a < FP_N ? a : 0]++;
		break;
	case FM_PIPEON:
		t->pipe_on = (uint32_t)a;
		break;
	case FM_WATCH:
		s->watch++;
		break;
	default:
		break;
	}
	ft_unlock(t);
}
