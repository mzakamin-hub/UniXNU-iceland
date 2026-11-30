/*
 * Host test of the native UFS path's pure logic (bsd/dev/hakios_iceland_ufs_nat.h): tag allocation, range cutting, the
 * PRDT builder and the recovery state machine, plus a fault-injection run of the per-command loop the driver's nat_rw
 * makes. Build and run: tools/tests/iceufs_nat/run.sh (cc -O1 -Wall -Werror). Exit 0 = PASS.
 */
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../../../bsd/dev/hakios_iceland_ufs_nat.h"

static unsigned fails, checks;
#define CHECK(c) do { checks++; if (!(c)) { fails++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)

static uint64_t rng = 0x9e3779b97f4a7c15ULL;
static uint64_t
rnd(void)
{
	rng ^= rng << 13;
	rng ^= rng >> 7;
	rng ^= rng << 17;
	return rng;
}

static void
test_allowed(void)
{
	CHECK(nat_allowed(0) == 0);
	CHECK(nat_allowed(1) == 0x2);
	CHECK(nat_allowed(8) == 0x1fe);
	CHECK(nat_allowed(30) == 0x7ffffffe);
	CHECK(nat_allowed(31) == 0xfffffffe);
	CHECK(nat_allowed(32) == 0xfffffffe);
	for (uint32_t qd = 0; qd <= 40; qd++) {
		CHECK((nat_allowed(qd) & 1) == 0);     /* tag 0 is never the queue's */
	}
}

static void
test_take(void)
{
	uint32_t busy = 0, tags[NAT_SLOTS], n;

	n = nat_take(&busy, 8, 3, tags);
	CHECK(n == 3 && tags[0] == 1 && tags[1] == 2 && tags[2] == 3 && busy == 0xe);
	n = nat_take(&busy, 8, 100, tags);
	CHECK(n == 5 && tags[0] == 4 && tags[4] == 8 && busy == 0x1fe);
	CHECK(nat_take(&busy, 8, 1, tags) == 0);        /* full: the caller sleeps */
	nat_give(&busy, 1u << 5);
	n = nat_take(&busy, 8, 4, tags);
	CHECK(n == 1 && tags[0] == 5);
	busy = 1;                                       /* tag 0 busy (run()'s): no effect on the queue */
	n = nat_take(&busy, 31, 31, tags);
	CHECK(n == 31 && tags[0] == 1 && tags[30] == 31 && busy == 0xffffffff);
	busy = 0;
	CHECK(nat_take(&busy, 4, 0, tags) == 0 && busy == 0);
	/* a narrower depth (the bench's QD1) takes only tag 1 */
	busy = 0;
	CHECK(nat_take(&busy, 1, 8, tags) == 1 && tags[0] == 1);
	CHECK(nat_take(&busy, 1, 8, tags) == 0);

	/* random take / give by many "threads": no tag is ever held twice, never 0, never above qd */
	for (uint32_t qd = 1; qd <= 31; qd++) {
		uint32_t held[64] = { 0 }, owner_mask = 0;

		busy = 0;
		for (int step = 0; step < 20000; step++) {
			uint32_t who = (uint32_t)(rnd() % 64);

			if (held[who] == 0) {
				uint32_t want = 1 + (uint32_t)(rnd() % 8), m = 0;

				n = nat_take(&busy, qd, want, tags);
				for (uint32_t i = 0; i < n; i++) {
					CHECK(tags[i] >= 1 && tags[i] <= qd);
					CHECK(!(owner_mask & (1u << tags[i])));
					m |= 1u << tags[i];
				}
				CHECK(n <= want);
				held[who] = m;
				owner_mask |= m;
			} else {
				nat_give(&busy, held[who]);
				owner_mask &= ~held[who];
				held[who] = 0;
			}
			CHECK(busy == owner_mask);
		}
	}
}

static void
test_chunks(void)
{
	for (int k = 0; k < 20000; k++) {
		uint64_t blocks = 1 + rnd() % 40000, left = blocks, sum = 0, cmds = 0;
		uint32_t cap = (k & 1) ? 256 : 128;

		while (left > 0) {
			uint32_t c = nat_chunk(left, cap);

			CHECK(c >= 1 && c <= cap);
			sum += c;
			left -= c;
			cmds++;
		}
		CHECK(sum == blocks);
		CHECK(cmds == nat_chunks(blocks, cap));
	}
	CHECK(nat_chunks(0, 256) == 0 && nat_chunks(256, 256) == 1 && nat_chunks(257, 256) == 2 && nat_chunks(5, 0) == 0);
}

/* a buffer of `len` bytes from page `pages[i]` (16 KB pages) laid into a PRDT; the entries must cover it exactly */
static bool
prdt_of(const uint64_t *pages, uint32_t len, uint32_t *table, uint32_t *n)
{
	*n = 0;
	for (uint32_t off = 0; off < len;) {
		uint32_t chunk = 16384 - (off & 16383);

		if (chunk > len - off) {
			chunk = len - off;
		}
		if (!nat_prdt_add(table, n, pages[off / 16384] + (off & 16383), chunk)) {
			return false;
		}
		off += chunk;
	}
	return true;
}

static void
test_prdt(void)
{
	uint32_t table[4 * NAT_PRDT_MOST], n;
	uint64_t pages[256];

	/* 1 MB, contiguous: four 256 KB entries */
	for (int i = 0; i < 64; i++) {
		pages[i] = 0x880000000ULL + (uint64_t)i * 16384;
	}
	CHECK(prdt_of(pages, 1 << 20, table, &n) && n == 4);
	for (uint32_t e = 0; e < n; e++) {
		CHECK(table[4 * e + 3] + 1 == NAT_SEG && table[4 * e + 2] == 0);
		CHECK(((uint64_t)table[4 * e + 1] << 32 | table[4 * e]) == 0x880000000ULL + (uint64_t)e * NAT_SEG);
	}
	/* 1 MB, every page apart: 64 entries of 16 KB */
	for (int i = 0; i < 64; i++) {
		pages[i] = 0x100000000ULL + (uint64_t)i * 3 * 16384;
	}
	CHECK(prdt_of(pages, 1 << 20, table, &n) && n == 64);
	/* the byte counts add up for random layouts, and no entry passes 256 KB */
	for (int k = 0; k < 5000; k++) {
		uint32_t len = (uint32_t)(1 + rnd() % 256) * 4096, total = 0;
		uint64_t at = 0x40000000ULL;

		for (int i = 0; i < 64; i++) {
			at += (rnd() % 3 == 0) ? 16384 * (1 + rnd() % 4) : 16384;
			pages[i] = at;
		}
		if (prdt_of(pages, len, table, &n)) {
			for (uint32_t e = 0; e < n; e++) {
				CHECK(table[4 * e + 3] + 1 <= NAT_SEG);
				total += table[4 * e + 3] + 1;
			}
			CHECK(total == len);
		}
	}
	/* 129 pieces: refused (the caller falls back or fails; never a 129th entry) */
	n = 0;
	for (uint32_t i = 0; i < NAT_PRDT_MOST; i++) {
		CHECK(nat_prdt_add(table, &n, 0x10000000ULL + (uint64_t)i * 0x10000, 4096));
	}
	CHECK(!nat_prdt_add(table, &n, 0x90000000ULL, 4096) && n == NAT_PRDT_MOST);
	/* a page without a physical address: refused */
	n = 0;
	CHECK(!nat_prdt_add(table, &n, 0, 4096) && n == 0);
}

static void
test_judge(void)
{
	/* done and clean */
	CHECK(nat_judge(true, false, 0, 0, 0, 0, false, 1) == NAT_OK);
	CHECK(nat_judge(true, false, 0, 0, 0, 0, true, 1) == NAT_OK);
	/* stuck: never cleared */
	CHECK(nat_judge(false, false, 0, 0, 0, 0, false, 1) == NAT_DEAD);
	CHECK(nat_judge(false, false, 0, 0, 0, 0, true, 3) == NAT_DEAD);
	/* a cleared timeout: a read again (twice), a write never */
	CHECK(nat_judge(false, true, 0, 0, 0, 0, false, 1) == NAT_RETRY);
	CHECK(nat_judge(false, true, 0, 0, 0, 0, false, 2) == NAT_RETRY);
	CHECK(nat_judge(false, true, 0, 0, 0, 0, false, 3) == NAT_FAIL);
	CHECK(nat_judge(false, true, 0, 0, 0, 0, true, 1) == NAT_FAIL);
	/* the controller's error (OCS) */
	CHECK(nat_judge(true, false, 0x7, 0, 0, 0, false, 1) == NAT_RETRY);
	CHECK(nat_judge(true, false, 0x7, 0, 0, 0, true, 1) == NAT_FAIL);
	/* CHECK CONDITION: transient keys only */
	for (uint8_t key = 0; key < 16; key++) {
		bool t = key == 2 || key == 3 || key == 4 || key == 6 || key == 0xb;

		CHECK(nat_judge(true, false, 0, 0, 0x02, key, false, 1) == (t ? NAT_RETRY : NAT_FAIL));
		CHECK(nat_judge(true, false, 0, 0, 0x02, (uint8_t)(0xf0 | key), false, 1) == (t ? NAT_RETRY : NAT_FAIL));
		CHECK(nat_judge(true, false, 0, 0, 0x02, key, true, 1) == NAT_FAIL);
	}
	/* one block past the end: ILLEGAL REQUEST (5) is final (155ub bench_s7 a) */
	CHECK(nat_judge(true, false, 0, 0, 0x02, 0x5, false, 1) == NAT_FAIL);
	/* a response code other than success counts as the device's error */
	CHECK(nat_judge(true, false, 0, 1, 0, 0x6, false, 1) == NAT_RETRY);
	CHECK(nat_judge(true, false, 0, 1, 0, 0x0, false, 1) == NAT_FAIL);
}

/*
 * The per-command loop of nat_rw with a fake controller: each ring of a command ends done-clean, done-with-error (a
 * random sense key or OCS), timed-out-and-cleared or stuck, at random. Checked: a read is rung at most NAT_TRIES times,
 * a write once; a stuck command stops the run (dead) and keeps its tag; success only when every command ended OK.
 */
static void
test_loop(void)
{
	unsigned runs_ok = 0, runs_dead = 0, runs_fail = 0;

	for (int r = 0; r < 20000; r++) {
		bool write = (r & 1) != 0, dead = false;
		uint32_t n = 1 + (uint32_t)(rnd() % 8), tries[8] = { 0 }, pending = (1u << n) - 1, kept = 0;
		int error = 0;

		while (pending != 0 && error == 0) {
			for (uint32_t i = 0; i < n; i++) {
				uint64_t f = rnd() % 100;
				bool done = true, cleared = false;
				uint8_t ocs = 0, status = 0, key = 0;
				enum nat_end end;

				if (!(pending & (1u << i))) {
					continue;
				}
				tries[i]++;
				if (f < 4) {
					done = false;
					cleared = f != 0;               /* 1 in 100 stuck, 3 in 100 cleared */
				} else if (f < 8) {
					ocs = 0x7;
				} else if (f < 14) {
					status = 0x02;
					key = (uint8_t)(rnd() % 16);
				}
				end = nat_judge(done, cleared, ocs, 0, status, key, write, tries[i]);
				CHECK(tries[i] <= (write ? 1u : NAT_TRIES));
				if (end == NAT_DEAD) {
					dead = true;
					kept |= 1u << i;
					pending &= ~(1u << i);
					error = 1;
				} else if (end == NAT_OK) {
					pending &= ~(1u << i);
				} else if (end == NAT_FAIL) {
					pending &= ~(1u << i);
					error = 1;
				}
			}
		}
		CHECK(error != 0 || pending == 0);
		CHECK(!dead || kept != 0);
		runs_ok += error == 0;
		runs_dead += dead;
		runs_fail += error != 0 && !dead;
	}
	printf("loop: 20000 runs: %u ok, %u failed, %u stuck\n", runs_ok, runs_fail, runs_dead);
	CHECK(runs_ok > 0 && runs_fail > 0 && runs_dead > 0);
}

int
main(void)
{
	test_allowed();
	test_take();
	test_chunks();
	test_prdt();
	test_judge();
	test_loop();
	printf("nat_test: %u checks, %u failed: %s\n", checks, fails, fails ? "FAIL" : "PASS");
	return fails != 0;
}
