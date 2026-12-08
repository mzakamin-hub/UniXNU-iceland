/*
 * iceland macOS port, FPAC (06 Dec 2026): icetouchlat, the touch-to-display latency counter.
 *
 * Built in: on without a word. icetouchlat=0 on the line turns it off (every hook then returns at its first test).
 * Silent: nothing is printed. The numbers are read by name only: `sysctl -n kern.icetouchlat`
 * (bsd/dev/hakios_iceland_touch.c). Our hardware's paths only; read side only (no register, no clock, no vote).
 *
 * Method: yzddmr6/onepluspad-2pro-macos c10c805b + a942b19c ("touchlat", BSD-2-Clause-Patent): the time from the first
 * MOVING touch frame of a touch to the first frame latched after it. The method only, as the PSV survey reads it
 * (build/runs/psv/REPORT.txt #2); written for our paths, no line of theirs is here:
 *   iceland_hid_touch()               IcelandHidProbe.cpp, the one entry of the touch controller's frames
 *                                     (bsd/dev/hakios_iceland_touch.c) and of the gesture player's. A touch = the frames
 *                                     from a finger set after none to the next empty set. Its first frame only notes the
 *                                     lowest finger's place; the first later frame whose place differs is the first
 *                                     moving one, and its mach time is the stamp (one stamp a touch).
 *   NativeLegacyDisplay validateSwap  the first swap WindowServer submits after the stamp is remembered
 *   NativeLegacyDisplay latchTick     a latch after the stamp ends the measurement
 * Two numbers a touch, because the first latch after a stamp may show a frame that was already on its way:
 *   first   stamp -> the first latch after it (yzddmr6's number)
 *   swap    stamp -> the latch of the first swap submitted after it (the first frame that can hold the touch's effect)
 * The latch's time is the vblank interrupt's where NativeLegacyDisplay has it (iceft=1 with icedpu_vblirq=2), else the
 * time latchTick runs (the interrupt's work or the 0.5 ms poll: up to that much later).
 *
 * kern.icetouchlat, one line, times in microseconds:
 *   on=1 n=<first count> last= min= max= sum= b=<8 counts> sn=<swap count> slast= ssum= sb=<8 counts> lost=<n>
 * b / sb: counts under 8333, 16667, 25000, 33333, 50000, 66667, 100000 us and above. lost: a stamp that a newer touch
 * replaced before any latch, or a latch more than 1 s after its stamp (not counted in n / sn).
 *
 * Cost: a touch frame: a few loads and stores; a swap and a latch: one load each while no stamp waits. No lock: the
 * stamps are atomic words, the sums are written at the latch only (one thread), the reader takes them as they are.
 * __DATA: the block below (bss).
 */
#include <kern/clock.h>
#include <kern/misc_protos.h>
#include <mach/mach_types.h>
#include <machine/machine_routines.h>
#include <pexpert/pexpert.h>
#include <os/atomic_private.h>

void hakios_tl_touch(uint32_t mask, uint32_t x, uint32_t y);
void hakios_tl_swap(const void *request);
void hakios_tl_latch(const void *request, uint64_t at, bool latched);
int hakios_tl_text(char *buf, int size);

#define TL_NB           8
#define TL_MAX_US       1000000u

static const uint32_t tl_edge[TL_NB - 1] = { 8333, 16667, 25000, 33333, 50000, 66667, 100000 };

struct tl_sum {
	uint32_t n, last, min, max;
	uint64_t sum;
	uint32_t b[TL_NB];
};

static struct {
	_Atomic uint64_t first;         /* the stamp while it waits for any latch (0: none) */
	_Atomic uint64_t swap;          /* the stamp while it waits for its own swap's latch (0: none) */
	_Atomic uintptr_t req;          /* that swap: the first one submitted after the stamp (0: not yet) */
	_Atomic uint32_t looked;
	uint32_t off;                   /* icetouchlat=0 */
	uint32_t down, moved, x0, y0;   /* the touch in hand (the caller of hakios_tl_touch only) */
	uint32_t lost;
	struct tl_sum s[2];             /* [0] first, [1] swap */
} tl;

static bool
tl_on(void)
{
	if (__improbable(os_atomic_load(&tl.looked, relaxed) == 0)) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icetouchlat", &v, sizeof(v));
		tl.off = v == 0;
		os_atomic_store(&tl.looked, 1u, release);
	}
	return tl.off == 0;
}

static void
tl_note(struct tl_sum *s, uint64_t stamp, uint64_t at)
{
	uint64_t ns = 0;
	unsigned i = 0;

	absolutetime_to_nanoseconds(at - stamp, &ns);
	if (ns / 1000 > TL_MAX_US) {
		tl.lost++;
		return;
	}
	const uint32_t us = (uint32_t)(ns / 1000);

	while (i < TL_NB - 1 && us >= tl_edge[i]) {
		i++;
	}
	s->b[i]++;
	s->last = us;
	s->sum += us;
	if (s->n == 0 || us < s->min) {
		s->min = us;
	}
	if (us > s->max) {
		s->max = us;
	}
	s->n++;
}

/* a touch frame: the finger set (0: none) and the lowest finger's place */
void
hakios_tl_touch(uint32_t mask, uint32_t x, uint32_t y)
{
	if (!tl_on()) {
		return;
	}
	if (mask == 0) {
		tl.down = 0;
		return;
	}
	if (!tl.down) {
		tl.down = 1;
		tl.moved = 0;
		tl.x0 = x;
		tl.y0 = y;
		return;
	}
	if (tl.moved || (x == tl.x0 && y == tl.y0)) {
		return;
	}
	tl.moved = 1;
	const uint64_t now = mach_absolute_time();

	if (os_atomic_load(&tl.first, relaxed) != 0) {
		tl.lost++;              /* the touch before never saw a latch */
	}
	os_atomic_store(&tl.req, (uintptr_t)0, relaxed);
	os_atomic_store(&tl.swap, now, relaxed);
	os_atomic_store(&tl.first, now, release);
}

/* a swap submitted (WindowServer's thread) */
void
hakios_tl_swap(const void *request)
{
	if (os_atomic_load(&tl.swap, relaxed) != 0 && os_atomic_load(&tl.req, relaxed) == 0) {
		(void)os_atomic_cmpxchg(&tl.req, (uintptr_t)0, (uintptr_t)request, relaxed);
	}
}

/* a swap's latch handled (the display's work loop); at: the vblank interrupt's mach time, 0 when not known */
void
hakios_tl_latch(const void *request, uint64_t at, bool latched)
{
	uint64_t s = os_atomic_load(&tl.first, acquire);
	const uint64_t t = os_atomic_load(&tl.swap, relaxed);

	if (s == 0 && t == 0) {
		return;
	}
	if (at == 0) {
		at = mach_absolute_time();
	}
	if (s != 0 && latched && at > s && os_atomic_cmpxchg(&tl.first, s, (uint64_t)0, relaxed)) {
		tl_note(&tl.s[0], s, at);
	}
	if (t != 0 && request != NULL && os_atomic_load(&tl.req, relaxed) == (uintptr_t)request) {
		if (os_atomic_cmpxchg(&tl.swap, t, (uint64_t)0, relaxed)) {
			os_atomic_store(&tl.req, (uintptr_t)0, relaxed);
			if (latched && at > t) {
				tl_note(&tl.s[1], t, at);
			} else {
				tl.lost++;
			}
		}
	}
}

/* kern.icetouchlat's line; returns its length */
int
hakios_tl_text(char *buf, int size)
{
	const struct tl_sum *a = &tl.s[0], *b = &tl.s[1];

	return scnprintf(buf, (size_t)size,
	           "on=%u n=%u last=%u min=%u max=%u sum=%llu b=%u,%u,%u,%u,%u,%u,%u,%u"
	           " sn=%u slast=%u ssum=%llu sb=%u,%u,%u,%u,%u,%u,%u,%u lost=%u",
	           tl_on() ? 1 : 0, a->n, a->last, a->min, a->max, a->sum,
	           a->b[0], a->b[1], a->b[2], a->b[3], a->b[4], a->b[5], a->b[6], a->b[7],
	           b->n, b->last, b->sum,
	           b->b[0], b->b[1], b->b[2], b->b[3], b->b[4], b->b[5], b->b[6], b->b[7], tl.lost);
}
