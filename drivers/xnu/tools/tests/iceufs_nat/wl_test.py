#!/usr/bin/env python3
"""The whitelist the native path relies on, tested on the host from the driver's OWN text.

The functions that judge a command (ufs_permitted and what it calls) and the ones that build the native path's commands
(win_cmd, make, nat_read16) are cut out of bsd/dev/hakios_iceland_ufs.c by name, unchanged, and compiled with a test
that compares ufs_permitted against an independent statement of the S8-5 rule over boundary and random cases, with the
descriptor dword 0 the native path writes (interrupt bit on and off, every task tag), and over the native path's write
plan (512 KB WRITE(10) FUA commands). Also checked in the text: every native command goes through nat_prepare, and
nat_prepare calls ufs_permitted before anything is rung.

  wl_test.py DRIVER.c NAT.h OUTDIR   (exit 0 = PASS)
"""
import re
import subprocess
import sys
from pathlib import Path

drv_path, nat_h, out = Path(sys.argv[1]), Path(sys.argv[2]), Path(sys.argv[3])
src = drv_path.read_text()
lines = src.split('\n')


def func(name):
    """The definition of `name`: its return-type line(s) to the closing brace at column 0."""
    for i, line in enumerate(lines):
        if re.match(r'^%s\(' % re.escape(name), line):
            start = i - 1
            while start > 0 and lines[start - 1].startswith('static'):
                start -= 1
            end = i
            while lines[end] != '}':
                end += 1
            return '\n'.join(lines[start:end + 1])
    sys.exit('wl_test: no function %s' % name)


def block(first, last):
    i = lines.index(first)
    j = i
    while lines[j] != last:
        j += 1
    return '\n'.join(lines[i:j + 1])


def define(name):
    for line in lines:
        if re.match(r'^#define\s+%s\s' % name, line):
            return line
    sys.exit('wl_test: no #define %s' % name)


def block_to(last):
    """The block that ends with the line `last`, from the nearest line before it that opens a block at column 0."""
    j = lines.index(last)
    i = j
    while not lines[i].endswith('{') or lines[i].startswith(('\t', ' ')):
        i -= 1
    return '\n'.join(lines[i:j + 1])


def decl(text):
    if text not in lines:
        sys.exit('wl_test: no line %r' % text)
    return text


# the text checks: the native path's only command-building / ringing paths
checks = []
prep = func('nat_prepare')
p_ok = re.search(r'\n\tif \(!ufs_permitted\(check, d\[0\]\)\) \{\n[\s\S]*?\n\t\treturn nat_refused;\n\t\}\n\treturn NULL;\n\}$',
                 prep)
checks.append(('nat_prepare judges the command with ufs_permitted: refused -> nat_refused, its only NULL after it',
               p_ok is not None and prep.count('return NULL;') == 1))
checks.append(('nat_prepare does not ring', 'REG_UTRLDBR' not in prep))
# Both queue widths go through nat_rw_core, including a possible retry with a bounce buffer.
fua = func('nat_rw_fua')
checks.append(('nat_rw_fua forwards FUA to nat_rw_core with and without queue accounting',
               'nat_rw_core(lba, blocks, p, write, cap, fua, NULL)' in fua and
               'nat_rw_core(lba, blocks, p, write, cap, fua, &st)' in fua and 'nat_ring_wait(' not in fua))
rw = func('nat_rw_core')
refused = rw.find('if (problem != NULL)')
checks.append(('nat_rw_core skips a refused tag before adding it to the doorbell mask',
               0 < rw.rfind('nat_prepare(') < refused < rw.find('continue;', refused) <
               rw.find('mask |= 1u << tags[i]') < rw.find('nat_ring_wait(')))
checks.append(('rst_nop returns on a refused tag 0 before ringing',
               re.search(r'if \(nat_prepare\(0, &c, buffer\) != NULL\) \{\s*return false;\s*\}\s*nat_ring_wait\(1u,',
                         func('rst_nop')) is not None))
checks.append(('nat_rw is only nat_rw_fua with FUA',
               re.fullmatch(r'[\s\S]*\{\n\treturn nat_rw_fua\(lba, blocks, p, write, cap, true\);\n\}', func('nat_rw')) is not None))
run0 = func('nat_run0')
checks.append(('nat_run0 rings only after nat_prepare said NULL',
               run0.find('nat_prepare(') > 0 and run0.find('nat_prepare(') < run0.find('nat_ring_wait(')))
rings = [m.start() for m in re.finditer(r'wr\(hc \+ REG_UTRLDBR', src)]
ring_funcs = []
for pos in rings:
    head = src.rfind('\n}\n', 0, pos)
    name = re.search(r'\n([a-z_0-9]+)\(', src[head:pos]).group(1)
    ring_funcs.append(name)
checks.append(('the doorbell is written only by run() (slot 0) and nat_ring_wait: %s' % ring_funcs,
               sorted(set(ring_funcs)) == ['nat_ring_wait', 'run']))
checks.append(('win_write checks win_armed and win_inside before the native path',
               re.search(r'if \(!win_armed \|\| in == NULL \|\| !win_inside\(lba, blocks\)\)[\s\S]*?if \(nat_on\)',
                         func('win_write_fua')) is not None))
# kit1: both public window writes are win_write_fua (FUA; the cached one without FUA unless data-fua=1)
checks.append(('hakios_iceland_ufs_win_write is win_write_fua with FUA',
               'return win_write_fua(lba, blocks, src, true);' in func('hakios_iceland_ufs_win_write')))
checks.append(('hakios_iceland_ufs_win_write_cached is win_write_fua, FUA only with data-fua',
               re.search(r'PE_parse_boot_argn\("data-fua"[\s\S]*return win_write_fua\(lba, blocks, src, fua != 0\);',
                         func('hakios_iceland_ufs_win_write_cached')) is not None))
# Allow local declarations and the optional ignored-mq diagnostic before the early return.
start = re.sub(r'/\*.*?\*/', '', func('nat_start'), flags=re.S)
checks.append(('nat_start returns without iceufs_native=1|2',
               'uint32_t want = 0,' in start and
               re.search(r'\n\{\s*(?:(?:uint32_t|uint64_t|bool|vm_offset_t|const char|char|struct nat) [^;(){}]+;\s*)+'
                         r'if \(!PE_parse_boot_argn\("iceufs_native", &want, sizeof\(want\)\) \|\| want == 0 \|\| want > 2\) '
                         r'\{\s*(?:if \(PE_parse_boot_argn\("iceufs_mq", &mq, sizeof\(mq\)\) && mq != 0\) '
                         r'\{\s*say\("[^"]*", mq\);\s*\}\s*)?return;\s*\}', start) is not None))

parts = [
    '#include <stdbool.h>', '#include <stdint.h>', '#include <stdio.h>', '#include <stdlib.h>', '#include <string.h>',
    '#define bzero(p, n) memset((p), 0, (n))',
    '#define __unused __attribute__((unused))',
    'typedef uintptr_t vm_offset_t;',
]
for d in ('BLOCK', 'BUF_SIZE', 'BUF_BLOCKS', 'W_DATA', 'W_LOG', 'W_END', 'WLUN_UFS_DEVICE', 'VAR_EXT_AT', 'VAR_MAX_EXT',
          'U_FIRST', 'W_TEST', 'TRIM_LIST', 'TRIM_MOST'):
    parts.append(define(d))
parts.append(block('struct cmd {', '};'))
parts.append(block('struct var_ext {', '} var;'))
parts.append(decl('static volatile bool win_armed;         /* iceufs_write=1 and every check passed: WRITE may pass, '
                  'inside one window */'))
parts.append('static volatile bool closing;')
parts.append('static bool waking;')
parts.append(decl('static bool wb_setting;                 /* kit2 g-hw: native-ufs-wb=1\'s SET FLAG is in the slot (dev_state) */'))
parts.append(decl('static volatile bool nat_on;'))
parts.append(decl('static vm_offset_t buffer;              /* BUF_SIZE of ours, one PRDT entry per page */'))
parts.append(block_to('} trim;'))
# Only the field read by the driver's rst_active() is needed on the host.
parts.append('static struct nat { volatile uint32_t rst_running; } *nat;')
for f in ('rst_active', 'put_be32', 'be32', 'be64', 'var_inside', 'var_write_permitted', 'win_inside', 'win_permitted', 'make',
          'query_permitted', 'unmap_permitted', 'trim_cmd', 'ufs_permitted', 'win_cmd', 'nat_read16'):
    parts.append(func(f))
parts.append('#include "%s"' % nat_h.resolve())
parts.append(r'''
static unsigned fails, checks;
#define CHECK(c, ...) do { checks++; if (!(c)) { fails++; if (fails < 20) { printf("FAIL: " __VA_ARGS__); printf("\n"); } } } while (0)
static uint64_t rng = 0x5eed154ULL;
static uint64_t rnd(void) { rng ^= rng << 13; rng ^= rng >> 7; rng ^= rng << 17; return rng; }

/* the S8-5 rule, said independently: a write may pass only armed, not closing, LUN 0, WRITE(10)/(16), 1..128 blocks,
 * wholly inside the data window or wholly inside the log window */
static bool
oracle_write(uint8_t op, uint8_t lun, uint64_t lba, uint32_t n)
{
	bool in = (lba >= W_DATA && lba + n <= W_LOG) || (lba >= W_LOG && lba + n <= W_END);
	return win_armed && !closing && lun == 0 && (op == 0x2a || op == 0x8a) && n >= 1 && n <= 128 && in;
}

/* the command as nat_prepare leaves it: task tag t, dword 0 with or without the interrupt bit */
static bool
judged(const struct cmd *c, uint32_t t, bool irq)
{
	uint8_t u[32];
	uint32_t dw0 = 1u << 28 | (c->read ? 2u << 25 : c->write ? 1u << 25 : 0) | (irq ? 1u << 24 : 0);

	memcpy(u, c->upiu, 32);
	u[3] = (uint8_t)t;
	return ufs_permitted(u, dw0);
}

/* S2 reset uses NOP OUT and READ/SET FLAG fDeviceInit. It must not enable unrelated writes. */
static void
reset_tests(void)
{
	struct nat host = { 0 };

	/* No queue, idle, resetting, back to idle. */
	win_armed = wb_setting = false;
	for (unsigned phase = 0; phase < 4; phase++) {
		struct cmd c = { 0 };
		bool active = phase == 2;

		nat = phase == 0 ? NULL : &host;
		host.rst_running = active;
		CHECK(judged(&c, 0, false) == active, "NOP OUT phase %u", phase);
		c.upiu[0] = 0x16;       /* QUERY REQUEST */
		c.upiu[5] = 0x01;
		c.upiu[12] = 0x05;      /* READ FLAG */
		c.upiu[13] = 0x01;      /* fDeviceInit */
		CHECK(judged(&c, 0, true) == active, "READ FLAG fDeviceInit phase %u", phase);
		c.upiu[5] = 0x81;
		c.upiu[12] = 0x06;      /* SET FLAG */
		CHECK(judged(&c, 0, false) == active, "SET FLAG fDeviceInit phase %u", phase);
		c.upiu[13] = 0x0e;      /* WriteBooster has its own gate */
		CHECK(!judged(&c, 0, false), "WriteBooster SET FLAG passed in phase %u", phase);
		win_cmd(&c, 0x2a, W_DATA, 1, 0);
		CHECK(!judged(&c, 1, true), "unarmed write passed in phase %u", phase);
	}
	nat = NULL;
}

/* stor-1: the UNMAP rule, said independently: only the driver's own command in tag 0 (now), armed, not closing, the native
 * list, 1..max blocks, wholly inside [lo, hi), and [lo, hi) inside the data window above its first two blocks */
static bool
oracle_unmap(uint32_t tag, uint64_t lba, uint64_t n)
{
	return trim.now && win_armed && !closing && nat_on && tag == 0 && trim.lo >= W_DATA + 2 && trim.hi <= W_LOG &&
	       trim.lo < trim.hi && n >= 1 && n <= trim.max && lba >= trim.lo && lba <= trim.hi && n <= trim.hi - lba &&
	       lba >= W_DATA + 2 && lba + n <= W_LOG;
}

static unsigned
unmap_tests(void)
{
	static uint8_t list[64];
	const uint64_t los[] = { W_DATA + 2, W_DATA + 490, W_LOG - 1, W_DATA + 1, W_DATA, 1, 0, W_LOG, U_FIRST };
	const uint64_t his[] = { W_LOG, W_LOG - 7, W_DATA + 491, W_LOG + 1, W_END, 0xffffffffffffffffULL };
	const uint32_t maxes[] = { 1, 8, TRIM_MOST };
	unsigned passed = 0;
	struct cmd c;

	buffer = (vm_offset_t)list;
	for (unsigned a = 0; a < sizeof(los) / sizeof(los[0]); a++) {
		for (unsigned b = 0; b < sizeof(his) / sizeof(his[0]); b++) {
			for (unsigned m = 0; m < 3; m++) {
				const uint64_t edges[] = { 0, 1, U_FIRST, W_DATA, W_DATA + 2, los[a], his[b], W_LOG, W_END, 0xffffffffULL,
					                   0x100000000ULL + W_DATA + 490, 0xffffffffffffffffULL };
				const uint32_t ns[] = { 0, 1, 2, 7, 8, 9, maxes[m] - 1, maxes[m], maxes[m] + 1, 0x7fffffffu, 0xffffffffu };

				trim.lo = los[a];
				trim.hi = his[b];
				trim.max = maxes[m];
				for (unsigned e = 0; e < sizeof(edges) / sizeof(edges[0]); e++) {
					for (int d = -9; d <= 9; d++) {
						uint64_t lba = edges[e] + (uint64_t)(int64_t)d;

						for (unsigned k = 0; k < sizeof(ns) / sizeof(ns[0]); k++) {
							for (unsigned f = 0; f < 32; f++) {
								uint32_t tag = (f & 16) ? 1 + (uint32_t)(lba % 31) : 0;
								bool want, got;

								trim.now = (f & 1) != 0;
								win_armed = (f & 2) != 0;
								closing = (f & 4) != 0;
								nat_on = (f & 8) != 0;
								trim_cmd(&c, list, lba, ns[k]);
								want = oracle_unmap(tag, lba, ns[k]);
								got = judged(&c, tag, (lba & 1) != 0);
								CHECK(got == want, "unmap lba %llu n %u lo %llu hi %llu max %u flags %#x: got %d want %d",
								    (unsigned long long)lba, ns[k], (unsigned long long)trim.lo, (unsigned long long)trim.hi,
								    trim.max, f, got, want);
								passed += got;
							}
						}
					}
				}
			}
		}
	}
	/* every other shape of the command is refused: one byte of the CDB or of the list changed, the UPIU's flags, LUN,
	 * length, the data direction */
	trim.lo = W_DATA + 490;
	trim.hi = W_LOG;
	trim.max = TRIM_MOST;
	trim.now = win_armed = nat_on = true;
	closing = false;
	trim_cmd(&c, list, trim.lo + 5, 100);
	CHECK(judged(&c, 0, true) && judged(&c, 0, false), "the plain unmap refused");
	for (unsigned i = 0; i < 32; i++) {
		for (unsigned v = 1; v < 256; v += (i == 3 ? 1 : 37)) {
			uint8_t keep = c.upiu[i];

			if (i == 3) {
				continue;       /* (the task tag is nat_prepare's: judged() sets it) */
			}
			c.upiu[i] ^= (uint8_t)v;
			/* bytes 4..11 of a COMMAND UPIU are not the whitelist's (as for WRITE): everything else must refuse */
			CHECK(!judged(&c, 0, true) || (i >= 4 && i <= 11), "unmap with UPIU byte %u ^ %#x passed", i, v);
			c.upiu[i] = keep;
		}
	}
	for (unsigned i = 0; i < TRIM_LIST; i++) {
		for (unsigned bit = 0; bit < 8; bit++) {
			uint8_t keep = list[i];
			uint64_t lba;
			uint32_t n;

			list[i] ^= (uint8_t)(1u << bit);
			lba = be64(list + 8);
			n = be32(list + 16);
			CHECK(judged(&c, 0, true) == (i >= 8 && i < 20 && oracle_unmap(0, lba, n)), "unmap with list byte %u bit %u", i, bit);
			list[i] = keep;
		}
	}
	{
		uint32_t dw0 = 1u << 28;
		uint8_t u[32];

		memcpy(u, c.upiu, 32);
		CHECK(ufs_permitted(u, dw0 | 1u << 25), "unmap, host to device, refused");
		CHECK(!ufs_permitted(u, dw0 | 2u << 25) && !ufs_permitted(u, dw0) && !ufs_permitted(u, dw0 | 3u << 25),
		    "unmap with another data direction passed");
		CHECK(!ufs_permitted(u, 1u << 25) && !ufs_permitted(u, 2u << 28 | 1u << 25), "unmap with another command type passed");
		buffer = 0;
		CHECK(!ufs_permitted(u, dw0 | 1u << 25), "unmap with no buffer passed");
		buffer = (vm_offset_t)list;
	}
	/* random runs inside the page area, cut as the driver cuts them */
	for (int k = 0; k < 200000; k++) {
		uint64_t n = 1 + rnd() % 400000, lba = trim.lo + rnd() % (trim.hi - trim.lo - n), left = n, at = lba;

		while (left > 0) {
			uint32_t b = left < trim.max ? (uint32_t)left : trim.max;

			trim_cmd(&c, list, at, b);
			CHECK(judged(&c, 0, true), "run %llu+%llu: a piece refused", (unsigned long long)lba, (unsigned long long)n);
			at += b;
			left -= b;
		}
		trim_cmd(&c, list, W_DATA + rnd() % (trim.lo - W_DATA), 1);
		CHECK(!judged(&c, 0, true), "unmap of the store's header or bitmap passed");
		trim_cmd(&c, list, rnd() % W_DATA, 1 + (uint32_t)(rnd() % TRIM_MOST));
		CHECK(!judged(&c, 0, true), "unmap below the data window passed");
		trim_cmd(&c, list, W_LOG + rnd() % (W_END - W_LOG), 1);
		CHECK(!judged(&c, 0, true), "unmap in the log window passed");
		trim_cmd(&c, list, trim.hi - 1 - rnd() % 64, 65);
		CHECK(!judged(&c, 0, true), "unmap across the data window's end passed");
	}
	/* left for the tests below: the page area open and a valid list in the buffer, the command in the slot not ours */
	trim.now = false;
	return passed;
}

int
main(void)
{
	static const uint8_t ops[] = { 0x2a, 0x8a, 0x42, 0x93, 0x04, 0x28, 0x88, 0x2e, 0x8e, 0x41 };
	static const uint32_t ns[] = { 0, 1, 2, 3, 127, 128, 129, 255, 256 };
	uint64_t edges[] = { 0, 1, U_FIRST, U_FIRST + 1, W_DATA, W_LOG, W_END, W_TEST, 0xffffffffULL };
	struct cmd c;
	unsigned passed_writes = 0, passed_unmaps;

	reset_tests();
	passed_unmaps = unmap_tests();
	for (int armed = 0; armed < 2; armed++) {
		for (int cl = 0; cl < 2; cl++) {
			win_armed = armed;
			closing = cl;
			nat_on = true;
			trim.now = armed;       /* (even with an UNMAP of ours "in the slot": win_cmd's 0x42 is not that command) */
			for (unsigned o = 0; o < sizeof(ops); o++) {
				for (unsigned e = 0; e < sizeof(edges) / sizeof(edges[0]); e++) {
					for (int64_t d = -260; d <= 260; d++) {
						uint64_t lba = edges[e] + (uint64_t)d;

						if ((int64_t)edges[e] + d < 0 || lba > 0xffffffffULL) {
							continue;
						}
						for (unsigned k = 0; k < sizeof(ns) / sizeof(ns[0]); k++) {
							for (uint8_t lun = 0; lun < 2; lun++) {
								bool want = oracle_write(ops[o], lun, lba, ns[k]), got;

								win_cmd(&c, ops[o], lba, ns[k], lun);
								got = judged(&c, (uint32_t)(lba % 32), (lba & 1) != 0);
								CHECK(got == want, "op %#x lun %u lba %llu n %u armed %d closing %d: got %d want %d",
								    ops[o], lun, (unsigned long long)lba, ns[k], armed, cl, got, want);
								passed_writes += got;
							}
						}
					}
				}
			}
		}
	}
	/* reads (READ(16) as nat_read16 builds them): always, any tag, any interrupt bit; never with the W flag */
	win_armed = false;
	closing = false;
	for (int k = 0; k < 200000; k++) {
		uint64_t lba = rnd() % 61853696ULL;
		uint32_t n = 1 + (uint32_t)(rnd() % 256);

		nat_read16(&c, lba, n);
		CHECK(judged(&c, (uint32_t)(k % 32), k & 1), "read %llu+%u refused", (unsigned long long)lba, n);
		c.upiu[1] |= 0x20;
		CHECK(!judged(&c, 1, false), "read with the W flag passed");
	}
	/* the native write plan: an in-window range in 128-block WRITE(10)s passes (armed), every chunk; a range across a
	 * window's edge is refused by the pre-check AND has a chunk the whitelist refuses */
	for (int k = 0; k < 20000; k++) {
		bool log = k & 1;
		uint64_t lo = log ? W_LOG : W_DATA, hi = log ? W_END : W_LOG;
		uint64_t n = 1 + rnd() % 20000, lba = lo + rnd() % (hi - lo - n), left = n, at = lba;
		bool all = true;

		win_armed = true;
		closing = false;
		CHECK(win_inside(lba, n), "range not inside");
		while (left > 0) {
			uint32_t b = nat_chunk(left, BUF_BLOCKS);

			win_cmd(&c, 0x2a, at, b, 0);
			all &= judged(&c, 1 + (uint32_t)(k % 31), true);
			at += b;
			left -= b;
		}
		CHECK(all, "in-window range %llu+%llu: a chunk refused", (unsigned long long)lba, (unsigned long long)n);
		/* the same range moved across an edge */
		{
			uint64_t edge = (k & 2) ? lo : hi, x = edge - 1 - rnd() % (n < 2 ? 1 : n - 1);
			bool refused_one = false;

			if (x + n <= edge) {
				x = edge - 1;
			}
			CHECK(!win_inside(x, n) || x + n <= edge || x >= edge, "crossing range inside?");
			left = n;
			at = x;
			while (left > 0) {
				uint32_t b = nat_chunk(left, BUF_BLOCKS);

				win_cmd(&c, 0x2a, at, b, 0);
				refused_one |= !judged(&c, 1, true);
				at += b;
				left -= b;
			}
			/* (across W_LOG, from the data window into the log window, each chunk may lie in one window: the
			 * pre-check win_inside refuses the range, as it does on U-Boot's slot) */
			if (!win_inside(x, n) && (x < W_DATA || x + n > W_END)) {
				CHECK(refused_one, "range %llu+%llu leaves the windows: no chunk refused", (unsigned long long)x,
				    (unsigned long long)n);
			}
		}
		/* unarmed or closing: every chunk refused */
		win_armed = false;
		win_cmd(&c, 0x2a, lba, nat_chunk(n, BUF_BLOCKS), 0);
		CHECK(!judged(&c, 1, false), "unarmed write passed");
		win_armed = true;
		closing = true;
		CHECK(!judged(&c, 1, false), "write while closing passed");
		closing = false;
	}
	/* SYNCHRONIZE CACHE(10): only armed, no data */
	{
		static const uint8_t sync10[10] = { 0x35 };

		make(&c, sync10, 10, 0);
		win_armed = false;
		CHECK(!judged(&c, 0, false), "sync unarmed passed");
		win_armed = true;
		CHECK(judged(&c, 0, false), "sync armed refused");
	}
	printf("wl_test: %u checks (%u permitted writes, %u permitted unmaps), %u failed: %s\n", checks, passed_writes,
	    passed_unmaps, fails, fails ? "FAIL" : "PASS");
	return fails != 0;
}
''')
out.mkdir(parents=True, exist_ok=True)
(out / 'wl_test_gen.c').write_text('\n'.join(parts) + '\n')
bad = [what for what, ok in checks if not ok]
for what, ok in checks:
    print('%s text: %s' % ('ok  ' if ok else 'FAIL', what))
r = subprocess.run(['cc', '-O1', '-Wall', '-Wno-unused-function', '-Werror', '-o', str(out / 'wl_test'),
                    str(out / 'wl_test_gen.c')], capture_output=True, text=True)
if r.returncode != 0:
    print(r.stdout + r.stderr)
    sys.exit('wl_test: compile failed')
r = subprocess.run([str(out / 'wl_test')], capture_output=True, text=True)
print(r.stdout, end='')
sys.exit(1 if bad or r.returncode != 0 else 0)
