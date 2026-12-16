// SPDX-License-Identifier: BSD-2-Clause-Patent
/*
 * HM-17 touch-noise isolation, at the NT36536 finger-report level (our driver never reads the raw
 * capacitance matrix ShengNovatekTouch works on): method of ShengNovatekTouch c5987b8 (lmj),
 * Apache-2.0, re-written for the NT36536 event report; no code copied. A burst of many simultaneous
 * new contacts out of nowhere is noise (charger / common-mode), not fingers: a widespread frame
 * twice in a row isolates, held fingers get one clean lift, and every frame is then dropped until
 * 4 consecutive non-widespread frames (a widespread frame resets the count); the 4th clean frame
 * is processed normally. Thresholds are provisional (7+ fingers out of <= 3 the frame before), to
 * be tuned later from the idle-noise read in the kit case; no boot word for the thresholds.
 * Zero-initialize the struct (a static does). The caller clears `changed` after acting on it.
 * `dropped` counts every frame not passed, the lift frame included.
 */
#ifndef _HAKIOS_ICELAND_TOUCH_NOISE_H_
#define _HAKIOS_ICELAND_TOUCH_NOISE_H_

#include <stdint.h>
#include <stdbool.h>

enum {
	TNOISE_PASS = 0,	/* process the frame normally */
	TNOISE_DROP = 1,	/* ignore it: no post, no touch_frame */
	TNOISE_LIFT = 2		/* isolation just started and held: release_all(), frame dropped */
};

struct tnoise {
	unsigned prev_n, wide_run, clean_run;
	bool isolated, changed;
	unsigned frames_fing;	/* frames with n >= 1 */
	unsigned hist[5];	/* n = 1, 2, 3-4, 5-6, 7+ */
	unsigned wide, dropped, isolations, lifts;
};

/*
 * One raw report, n valid fingers (the caller's decode-loop validity test) and `held` (any finger
 * already posted): TNOISE_PASS, TNOISE_DROP or TNOISE_LIFT; statistics are updated either way.
 * Widespread: n >= 7 and (a run is being counted or we are isolated, or the previous raw frame had
 * n <= 3) -- ten fingers arriving over several frames never trip it. n == 0 while not isolated
 * just passes, with prev_n = 0.
 */
static inline int
tnoise_frame(struct tnoise *s, unsigned n, bool held)
{
	bool wide = n >= 7u && (s->isolated || s->wide_run != 0 || s->prev_n <= 3u);
	int r;

	if (n >= 1) {
		s->frames_fing++;
		if (n == 1) {
			s->hist[0]++;
		} else if (n == 2) {
			s->hist[1]++;
		} else if (n <= 4) {
			s->hist[2]++;
		} else if (n <= 6) {
			s->hist[3]++;
		} else {
			s->hist[4]++;
		}
	}
	if (wide) {
		s->wide++;
	}
	if (s->isolated) {
		if (wide) {
			s->clean_run = 0;
			r = TNOISE_DROP;
		} else if (++s->clean_run < 4) {
			r = TNOISE_DROP;
		} else {
			s->isolated = false;
			s->changed = true;
			s->clean_run = 0;
			s->wide_run = 0;
			r = TNOISE_PASS;
		}
	} else if (wide) {
		if (++s->wide_run < 2) {
			r = TNOISE_DROP;
		} else {
			s->isolated = true;
			s->changed = true;
			s->wide_run = 0;
			s->clean_run = 0;
			s->isolations++;
			if (held) {
				s->lifts++;
				r = TNOISE_LIFT;
			} else {
				r = TNOISE_DROP;
			}
		}
	} else {
		s->wide_run = 0;
		r = TNOISE_PASS;
	}
	if (r != TNOISE_PASS) {
		s->dropped++;
	}
	s->prev_n = n;
	return r;
}

/* true at a power-of-two or multiple-of-64 finger frame, or when the isolation state just changed */
static inline bool
tnoise_print_due(const struct tnoise *s)
{
	unsigned f = s->frames_fing;

	return s->changed || (f != 0 && ((f & (f - 1)) == 0 || f % 64u == 0));
}

#endif /* _HAKIOS_ICELAND_TOUCH_NOISE_H_ */
