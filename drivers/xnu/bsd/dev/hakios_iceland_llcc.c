/*
 * The OnePlus Pad 4's (iceland, SM8850 "kaanapali") LLCC slice ISLAND1 (SCID 12), the audio DSP's island cache, programmed
 * before the DSP starts. Boot-arg icellcc_island=N, OFF by default (DSP1, 01 Dec 2026); without it nothing here is touched.
 *
 * Why. Tablet run final1 (runs/auto/results/final1/console.txt [1284.668]; the same line in dp4c, dp5, nxacall, nxb1a, nxb2,
 * gpu4tex ...): about 200 ms after the timed sound's GRAPH_STOP / GRAPH_CLOSE the DSP went fatal (SMP2P slave-kernel 0x107)
 * and its last words (SMEM item 423) were "systemcache.c:1040:F03BCA9C: Island SCID 12 is not configured". With its graph
 * stopped the DSP goes into island mode, which needs LLCC slice 12. Nobody programs the LLCC under macOS: XNU has no LLCC
 * driver, and Linux's llcc-qcom programs every slice of its table at probe.
 *
 * DSP2 (01 Dec 2026), after tablet run dsp1a (runs/auto/results/dsp1a/kmsg-all.txt [101.851]): the broadcast-OR view and
 * HW_INFO read fine (hw-info 0x06030000 = v6.3; ISLAND1's ATTR0..3 all 0 = not configured on any bank), but the first load
 * from the broadcast-AND view (0x34c41300) took a synchronous external abort under Gunyah, so DSP1 refused with nothing
 * written. DSP1 read the views in one sequence that gave up after the first abort and filled the rest with all ones, so that
 * run's "TRP_STATUS 0xffffffff (ACTIVE)" and "banks 15" (0xffffffff >> 28) were that filler, not readings. DSP2 therefore:
 *   - writes through the broadcast-OR view only, as Linux does (it never writes or verifies through the AND view);
 *   - verifies each bank through the bank's own view (llcc0..3), and checks that the four banks add up to the OR view;
 *   - probes the AND view once a boot, uses it as one more check if it answers, and goes on without it if it aborts;
 *   - keeps every access a single guarded load / store: an abort marks only that view, the other views are still read.
 *
 * The model: piano (lenzhang/UniXNU-xiaomipad8pro 5ba8df8, SM8750 macOS; package/PianoA830/board/PianoLlccIsland.h,
 * PianoLlccAudit.h, PianoA830.cpp:1095-1105 piano_a830_llcc_island4_run, docs/drivers/gpu.md "The LLCC island", docs/power.md
 * 3.6; SPDX BSD-2-Clause-Patent, ported here with attribution, the code our own): ISLAND1 must hold the reserved ways
 * 0x7fffffff and no bonus ways (Ubuntu on SM8750: 16 of 16 CX-off suspends reset with the ways as bonus ways, 6 of 6
 * resumed with them reserved). Piano's later island4 path (PianoLlccAudit.h kIsland3Accesses) reads and writes through the
 * OR view alone: HW_INFO, COMMON_STATUS0 (4 banks), TRP_STATUS (not active), ATTR0..3, the four stores, the OR view read
 * back; it no longer uses the AND view. Its ALLOC3 bit-12 clear is a shared word (32 slices' bits): not done here.
 * Sheng (UniXNU-sheng main 9a69dc2, every fetched blob of its 55 branches): no LLCC code. Elden (unixnu-elden 373d3ce
 * drivers/adreno830/platform/sm8750/Sm8750Llcc.c): the GPU's slices 9 and 11 only, not 12.
 *
 * Kaanapali facts (linux a2e1ea44d3c3, GPL-2.0: facts only, nothing copied):
 *   kaanapali.dtsi:7976-7991  system-cache-controller@31800000, "qcom,kaanapali-llcc": llcc0..3 0x31800000, 0x32800000,
 *                             0x31c00000, 0x32c00000; broadcast (OR) 0x34800000; broadcast AND 0x34c00000; 0x200000 each
 *   llcc-qcom.c:4552-4570     llcc_v6_reg_offset: COMMON_HW_INFO 0x64000, COMMON_STATUS0 0x6400c, TRP_ATTR0..3_CFG 0x41000,
 *                             0x41008, 0x41010, 0x41014 (+ 64 * slice: :56-59); the shared per-slice bit words 0x42000..0x42088
 *   llcc-qcom.c:52, 22-25     TRP_STATUSn 4 + n * 0x1000, the same on v6: bit 0 ACTIVATE (the slice is active), bit 1
 *                             DEACTIVATE, bit 4 ACT_COMPLETE; llcc_update_act_ctrl (:5051-5102) polls bit 0 / 1 on the OR view
 *                             and ACT_COMPLETE on the AND view if there is one, else on the OR view (:5083)
 *   llcc-qcom.c:5714-5744     the bank count: COMMON_STATUS0 [31:28] of llcc0 (kaanapali_cfg :4590-4596 gives none); one
 *                             regmap per bank from the DT's llcc<i>_base
 *   llcc-qcom.c:5757, 77      COMMON_HW_INFO read on the OR view; the v6 layout from 0x06000000
 *   llcc-qcom.c:5765-5774     the AND view is optional (NULL when the DT has none)
 *   llcc-qcom.c:5372-5419     the v6 slice: ATTR0 reserved ways, ATTR1 bonus ways, ATTR2 cache mode | probe target ways
 *                             (bit 4) | fixed size (bit 8) | priority [14:12], ATTR3 max_cap KiB * 1024 / banks / 64; four
 *                             stores through the OR view (:5405-5417) and no read-back
 *   llcc-qcom.c:884-891       kaanapali ISLAND1: slice 12, max_cap 7936, priority 7, fixed size, bonus_ways 0x7fffffff
 *                             with no reserved ways (the pair piano found resets SM8750), mru_uncap_en, vict_prio
 * So: OR view ATTR0..3 0x34841300 / 08 / 10 / 14, HW_INFO 0x34864000, TRP_STATUS 12 0x3480c004; bank n's ATTR0 at
 * llcc<n> + 0x41300 (0x31841300, 0x32841300, 0x31c41300, 0x32c41300); COMMON_STATUS0 0x3186400c; the AND view's ATTR0
 * 0x34c41300. ATTR2 wanted 0x7100 (fixed size, priority 7), ATTR3 7936 KiB over the banks in 64-byte lines (4: 31744).
 *
 * The words:
 *   icellcc_island=1  piano's pair, ATTR0 0x7fffffff (reserved), ATTR1 0 (no bonus ways): written through the OR view and
 *                     verified on every bank through its own view (DSP2's safe path)
 *   icellcc_island=2  linux a2e1ea44's pair instead (ATTR0 0, ATTR1 0x7fffffff, bonus ways only), the same path
 *   icellcc_island=3  read only: every view read once and logged, nothing written
 *   icellcc_island=4  piano's pair, piano's island4 check: written and verified through the OR view alone (the bank views
 *                     are not read; COMMON_STATUS0 for the bank count, the DT's 4 if it does not answer): for when the
 *                     bank views abort. A read of the OR view is the OR of the banks, so this proves ATTR1 0 on every
 *                     bank but ATTR0 only on some.
 * Refused with nothing written: the OR view aborts or reads all ones, hw-info is not 6.x, slice 12 is active on a bank,
 * (=1 / =2) COMMON_STATUS0 or a bank's view aborts, the bank count is not 1..4 (the DT's four), a bank reads all ones, the
 * banks disagree, or they do not add up to the OR view. Only slice 12's own four words are written (ATTR2 / ATTR3 only
 * where they read 0); the shared words are read and logged, never written. Each store is logged before it is made, so an
 * SError or a reset is attributable from the console; a read-back that does not match puts back what was found. Every
 * access is one 32-bit ldr / str under ml_memory_probe's guard (osfmk/arm64/machine_routines.c). Not on QEMU (PSCI over
 * hvc). Lines "icellcc: ...". hakios_iceland_llcc_island_look() reads the words again (read only) for the DSP's teardown.
 */
#include <kern/clock.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/systm.h>

extern uint32_t psci_smp_hvc;          /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern bool ml_memory_probe_read32(vm_offset_t va, uint32_t *value);
extern bool ml_memory_probe_write32(vm_offset_t va, uint32_t value);

void hakios_iceland_llcc_island(const char *when);
void hakios_iceland_llcc_island_look(const char *when);

#define L_OR            0x34800000UL            /* broadcast: a write reaches every bank, a read is their OR */
#define L_AND           0x34c00000UL            /* broadcast AND: aborts under Gunyah (dsp1a) */
#define L_B0            0x31800000UL            /* llcc0..3, the DT's order */
#define L_B1            0x32800000UL
#define L_B2            0x31c00000UL
#define L_B3            0x32c00000UL
#define L_NBANK         4u
#define L_SCID          12u
#define L_ATTR0         (0x41000u + 64u * L_SCID)       /* 0x41300: reserved ways */
#define L_ATTR1         (L_ATTR0 + 0x08u)               /* 0x41308: bonus ways */
#define L_ATTR2         (L_ATTR0 + 0x10u)               /* 0x41310 */
#define L_ATTR3         (L_ATTR0 + 0x14u)               /* 0x41314 */
#define L_SHARED        0x42000u                        /* the per-slice bit words, 32 slices each (read only here) */
#define L_HW_INFO       0x64000u
#define L_STATUS0       0x6400cu
#define L_TRP_STATUS    (L_SCID * 0x1000u + 4u)         /* 0xc004 */
#define L_TRP_ACTIVE    (1u << 0)
#define L_TRP_DEACT     (1u << 1)
#define L_TRP_DONE      (1u << 4)
#define L_WAYS          0x7fffffffu
#define L_ATTR2_WANT    (1u << 8 | 7u << 12)            /* fixed size, priority 7; cache mode and probe target ways 0 */
#define L_MAX_KIB       7936u

static const uint32_t l_attr_off[4] = { L_ATTR0, L_ATTR1, L_ATTR2, L_ATTR3 };

/* the 4 KiB windows, each mapped on first use and kept for the boot */
enum { W_OR_ATTR, W_OR_SHARED, W_OR_HW, W_OR_TRP, W_AND_ATTR, W_CH0, W_B0, W_COUNT = W_B0 + L_NBANK };
static const uint64_t l_page[W_COUNT] = {
	L_OR + 0x41000u, L_OR + L_SHARED, L_OR + L_HW_INFO, L_OR + (L_TRP_STATUS & ~0xfffu), L_AND + 0x41000u,
	L_B0 + (L_STATUS0 & ~0xfffu), L_B0 + 0x41000u, L_B1 + 0x41000u, L_B2 + 0x41000u, L_B3 + 0x41000u,
};
static const uint64_t l_bank[L_NBANK] = { L_B0, L_B1, L_B2, L_B3 };

/* the shared per-slice bit words (llcc-qcom.c:4559-4569), slice 12's bit is bit 12 of each: logged, never written */
static const struct {
	uint16_t off;
	const char *name;
} l_shared[] = {
	{ 0x00, "DIS_CAP_ALLOC" }, { 0x08, "STALE" }, { 0x10, "STALE_CAP" }, { 0x18, "MRU0" }, { 0x20, "MRU1" },
	{ 0x28, "ALLOC0" }, { 0x30, "ALLOC1" }, { 0x38, "ALLOC2" }, { 0x40, "ALLOC3" }, { 0x80, "WRS" }, { 0x88, "WRS_CACHEABLE" },
};
#define L_NSHARED       (sizeof(l_shared) / sizeof(l_shared[0]))

/*
 * ml_io_map returns the register's address inside a 16 KiB page, which ml_io_unmap (kmem_free) would not take back as it
 * is, so a window stays mapped once made (at most 10 pages of kernel VA). Only the DSP's threads use them.
 */
static vm_offset_t l_va[W_COUNT];

/* the AND view, probed once a boot: 0 not yet, 1 answers, 2 aborts (or no mapping) */
static uint32_t l_and_state;
/* how many bank views answered at the programming (the teardown's look reads them only then; 0: none / not read) */
static uint32_t l_banks_ok;

struct l_win {
	uint64_t bad[W_COUNT];          /* the first access of the window that aborted (0: none) */
	bool nomap[W_COUNT];
	bool wr_aborted;
	uint64_t wr_bad;
};

static const char *
l_why(const struct l_win *w, unsigned win)
{
	return w->nomap[win] ? "could not be mapped" : "a synchronous abort";
}

/* one register of window `win` at offset `off` of its block; false (and all ones) when it aborts; an aborted window is
 * not read again in this pass */
static bool
l_rd(struct l_win *w, unsigned win, uint32_t off, uint32_t *v)
{
	*v = 0xffffffffu;
	if (w->bad[win] != 0) {
		return false;
	}
	if (l_va[win] == 0) {
		l_va[win] = ml_io_map((vm_offset_t)l_page[win], 0x1000);
	}
	if (l_va[win] == 0) {
		w->nomap[win] = true;
		w->bad[win] = l_page[win] + (off & 0xfffu);
		return false;
	}
	if (!ml_memory_probe_read32(l_va[win] + (off & 0xfffu), v)) {
		w->bad[win] = l_page[win] + (off & 0xfffu);
		*v = 0xffffffffu;
		return false;
	}
	return true;
}

/* one store through the broadcast-OR view (ATTR page), logged before it is made */
static bool
l_wr(struct l_win *w, uint32_t off, uint32_t value, uint32_t was)
{
	if (l_va[W_OR_ATTR] == 0) {
		return false;
	}
	printf("icellcc:   write %#llx = %#x (broadcast OR: every bank; was %#x)\n", (unsigned long long)(L_OR + off), value, was);
	if (!ml_memory_probe_write32(l_va[W_OR_ATTR] + (off & 0xfffu), value)) {
		if (!w->wr_aborted) {
			w->wr_bad = L_OR + off;
		}
		w->wr_aborted = true;
		return false;
	}
	return true;
}

struct l_or {
	uint32_t hw, attr[4], trp;
};

/* the OR view: ATTR0..3 and TRP_STATUS 12 (and hw-info with `hw`); false when any aborts */
static bool
l_read_or(struct l_win *w, struct l_or *r, bool hw)
{
	bool ok = true;

	if (hw) {               /* (without: r->hw is left as it is) */
		ok = l_rd(w, W_OR_HW, L_HW_INFO, &r->hw);
	}
	for (unsigned k = 0; k < 4; k++) {
		ok = l_rd(w, W_OR_ATTR, l_attr_off[k], &r->attr[k]) && ok;
	}
	ok = l_rd(w, W_OR_TRP, L_TRP_STATUS, &r->trp) && ok;
	return ok;
}

/* bank n's ATTR0..3 through its own view; false when any aborts */
static bool
l_read_bank(struct l_win *w, unsigned n, uint32_t attr[4], unsigned words)
{
	bool ok = true;

	for (unsigned k = 0; k < words; k++) {
		ok = l_rd(w, W_B0 + n, l_attr_off[k], &attr[k]) && ok;
	}
	return ok;
}

static void
l_say_or(const char *what, const struct l_or *r)
{
	printf("icellcc: ISLAND1 (SCID 12) %s, OR view: hw-info %#x (v%u.%u), ATTR0 %#x ATTR1 %#x ATTR2 %#x ATTR3 %#x (0x34841300..14); "
	    "TRP_STATUS 12 %#x (0x3480c004: active %u, deactivated %u, act-complete %u)\n", what, r->hw, r->hw >> 24,
	    (r->hw >> 16) & 0xff, r->attr[0], r->attr[1], r->attr[2], r->attr[3], r->trp, r->trp & L_TRP_ACTIVE ? 1 : 0,
	    r->trp & L_TRP_DEACT ? 1 : 0, r->trp & L_TRP_DONE ? 1 : 0);
}

static void
l_say_bank(const char *what, unsigned n, const uint32_t a[4])
{
	printf("icellcc: ISLAND1 (SCID 12) %s, bank %u (llcc%u %#llx): ATTR0 %#x ATTR1 %#x ATTR2 %#x ATTR3 %#x\n", what, n, n,
	    (unsigned long long)(l_bank[n] + L_ATTR0), a[0], a[1], a[2], a[3]);
}

static uint32_t
l_mode(void)
{
	uint32_t mode = 0;

	if (!PE_parse_boot_argn("icellcc_island", &mode, sizeof(mode)) || mode > 4) {
		return 0;
	}
	return mode;
}

/* the AND view once a boot (never written): its ATTR0 / ATTR1, or the abort dsp1a saw */
static void
l_probe_and(struct l_win *w, uint32_t *and0, uint32_t *and1, bool banked)
{
	*and0 = *and1 = 0xffffffffu;
	if (l_and_state != 0) {
		return;
	}
	if (l_rd(w, W_AND_ATTR, L_ATTR0, and0) && l_rd(w, W_AND_ATTR, L_ATTR1, and1)) {
		l_and_state = 1;
		printf("icellcc: AND view answers: ATTR0 %#x ATTR1 %#x (0x34c41300 / 08): used as one more check\n", *and0, *and1);
	} else {
		l_and_state = 2;
		printf("icellcc: AND view: %s at %#llx (not given to this VM, as in dsp1a): not used, not read again; %s\n",
		    l_why(w, W_AND_ATTR), (unsigned long long)w->bad[W_AND_ATTR], banked ? "every bank is read through its own view "
		    "instead" : "the OR view alone (icellcc_island=4)");
	}
}

/* the shared words, read only: what the boot chain left in slice 12's bit of each */
static void
l_say_shared(struct l_win *w)
{
	uint32_t v[L_NSHARED], mask = 0;

	for (unsigned i = 0; i < L_NSHARED; i++) {
		if (!l_rd(w, W_OR_SHARED, L_SHARED + l_shared[i].off, &v[i])) {
			printf("icellcc: the shared words (0x34842000..88, read only): %s at %#llx: not read (nothing depends on them)\n",
			    l_why(w, W_OR_SHARED), (unsigned long long)w->bad[W_OR_SHARED]);
			return;
		}
		if (v[i] & (1u << L_SCID)) {
			mask |= 1u << i;
		}
	}
	printf("icellcc: the shared words, OR view, read only (never written): %s %#x %s %#x %s %#x %s %#x %s %#x %s %#x %s %#x %s %#x "
	    "%s %#x %s %#x %s %#x; slice 12's bit (bit 12) set in mask %#x of that list\n", l_shared[0].name, v[0], l_shared[1].name,
	    v[1], l_shared[2].name, v[2], l_shared[3].name, v[3], l_shared[4].name, v[4], l_shared[5].name, v[5], l_shared[6].name,
	    v[6], l_shared[7].name, v[7], l_shared[8].name, v[8], l_shared[9].name, v[9], l_shared[10].name, v[10], mask);
}

/* the DSP's thread, before the DSP starts (bsd/dev/hakios_iceland_adsp.c): once per boot */
void
hakios_iceland_llcc_island(const char *when)
{
	static volatile uint32_t once;
	const uint32_t mode = l_mode();
	const bool banked = mode != 4;          /* =4: the OR view alone (piano's island4) */
	uint32_t want[4], before_b[L_NBANK][4], after_b[L_NBANK][4], status0 = 0xffffffffu, banks = 0, and0, and1, writes = 0;
	uint32_t bad_v = 0, bad_want = 0;
	struct l_or before, after;
	struct l_win w;
	bool attr2, attr3, done = false;
	const char *bad = NULL;
	uint64_t bad_pa = 0;
	char where[48];

	if (mode == 0 || !__sync_bool_compare_and_swap(&once, 0, 1)) {
		return;
	}
	if (psci_smp_hvc) {
		printf("icellcc: icellcc_island=%u: PSCI is over hvc here: QEMU, not the Pad: nothing touched\n", mode);
		return;
	}
	bzero(&w, sizeof(w));
	bzero(before_b, sizeof(before_b));
	bzero(after_b, sizeof(after_b));
	want[0] = mode == 2 ? 0 : L_WAYS;
	want[1] = mode == 2 ? L_WAYS : 0;
	printf("icellcc: icellcc_island=%u (%s): ISLAND1 (SCID 12) %s; wanted %s\n", mode, when, mode == 3 ? "read only" :
	    banked ? "programmed if it is not already, written through the broadcast-OR view, verified on every bank through its "
	    "own view" : "programmed if it is not already, written and verified through the broadcast-OR view alone (piano's "
	    "island4)", mode == 3 ? "nothing" : mode == 2 ? "ATTR0 0, ATTR1 0x7fffffff (bonus ways only): linux a2e1ea44's "
	    "kaanapali_data" : "ATTR0 0x7fffffff (reserved ways), ATTR1 0 (no bonus ways): piano's");
	printf("icellcc: reading: OR view 0x34864000 (hw-info), 0x34841300..14 (ATTR0..3), 0x3480c004 (TRP_STATUS 12), 0x34842000..88 "
	    "(shared words); llcc0 0x3186400c (COMMON_STATUS0)%s; AND view 0x34c41300 / 08 (probed once)\n", banked ?
	    "; banks' ATTR0..3 at 0x31841300 0x32841300 0x31c41300 0x32c41300" : "");

	/* 1. the OR view: it must answer, as v6 */
	if (!l_read_or(&w, &before, true)) {
		l_say_or("as found", &before);
		bad_pa = w.bad[W_OR_HW] ? w.bad[W_OR_HW] : w.bad[W_OR_ATTR] ? w.bad[W_OR_ATTR] : w.bad[W_OR_TRP];
		printf("icellcc: icellcc_island=%u: REFUSED: the OR view does not answer (%s at %#llx): nothing written\n", mode,
		    w.nomap[W_OR_HW] || w.nomap[W_OR_ATTR] || w.nomap[W_OR_TRP] ? "could not be mapped" : "a synchronous abort",
		    (unsigned long long)bad_pa);
		return;
	}
	l_say_or("as found", &before);
	if (before.hw == 0xffffffffu || (before.attr[0] == 0xffffffffu && before.attr[1] == 0xffffffffu)) {
		bad = "the OR view reads all ones (not given to this VM)";
	} else if ((before.hw >> 24) != 6) {
		bad = "the LLCC is not v6 (hw-info's major version)";
	} else if (before.trp == 0xffffffffu) {
		bad = "TRP_STATUS 12 reads all ones (its state is unknown)";
	}
	if (bad != NULL) {
		printf("icellcc: icellcc_island=%u: REFUSED: %s: nothing written\n", mode, bad);
		return;
	}

	/* 2. the bank count, and each bank through its own view */
	if (!l_rd(&w, W_CH0, L_STATUS0, &status0)) {
		if (banked) {
			printf("icellcc: icellcc_island=%u: REFUSED: COMMON_STATUS0 (llcc0 0x3186400c) does not answer (%s): the bank views "
			    "are not ours (icellcc_island=4 uses the OR view alone): nothing written\n", mode, l_why(&w, W_CH0));
			return;
		}
		banks = L_NBANK;
		printf("icellcc: COMMON_STATUS0 (llcc0 0x3186400c): %s: the DT's %u banks taken (piano's island4 count)\n",
		    l_why(&w, W_CH0), banks);
	} else {
		banks = status0 >> 28;
		printf("icellcc: COMMON_STATUS0 (llcc0 0x3186400c) %#x: %u banks (the DT lists %u)\n", status0, banks, L_NBANK);
		if (banks == 0 || banks > L_NBANK) {
			printf("icellcc: icellcc_island=%u: REFUSED: COMMON_STATUS0 gives %u banks, the DT has %u bank views: nothing "
			    "written\n", mode, banks, L_NBANK);
			return;
		}
	}
	if (banked) {
		uint32_t orv[4] = { 0, 0, 0, 0 };

		for (unsigned n = 0; n < banks; n++) {
			if (!l_read_bank(&w, n, before_b[n], 4)) {
				l_say_bank("as found", n, before_b[n]);
				printf("icellcc: icellcc_island=%u: REFUSED: bank %u's view does not answer (%s at %#llx; icellcc_island=4 "
				    "uses the OR view alone): nothing written\n", mode, n, l_why(&w, W_B0 + n),
				    (unsigned long long)w.bad[W_B0 + n]);
				return;
			}
			l_say_bank("as found", n, before_b[n]);
			for (unsigned k = 0; k < 4; k++) {
				orv[k] |= before_b[n][k];
				if (bad == NULL && before_b[n][k] != before_b[0][k]) {
					bad = "the banks disagree";
				}
			}
			if (before_b[n][0] == 0xffffffffu && before_b[n][1] == 0xffffffffu) {
				bad = "a bank reads all ones (not given to this VM)";
			}
		}
		for (unsigned k = 0; k < 4; k++) {
			if (bad == NULL && orv[k] != before.attr[k]) {
				bad = "the banks do not add up to the OR view";
			}
		}
	}
	l_probe_and(&w, &and0, &and1, banked);
	l_say_shared(&w);
	if (bad != NULL) {
		printf("icellcc: icellcc_island=%u: REFUSED: %s: nothing written\n", mode, bad);
		return;
	}
	if (mode == 3) {
		printf("icellcc: icellcc_island=3: read only: ISLAND1 %s on %u banks%s\n", before.attr[0] == L_WAYS &&
		    before.attr[1] == 0 ? "reserved (piano's state)" : before.attr[0] == 0 && before.attr[1] == L_WAYS ?
		    "bonus ways only (linux a2e1ea44's state)" : before.attr[0] == 0 && before.attr[1] == 0 ? "NOT CONFIGURED" :
		    "configured otherwise", banks, l_and_state == 1 ? "; the AND view answers" : "; the AND view aborts");
		l_banks_ok = banks;
		return;
	}
	l_banks_ok = banked ? banks : 0;

	/* 3. nothing to do, or not ours to change */
	attr2 = before.attr[2] == 0;            /* (the OR view: 0 on every bank) */
	attr3 = before.attr[3] == 0;
	want[2] = attr2 ? L_ATTR2_WANT : before.attr[2];
	want[3] = attr3 ? (uint32_t)(((uint64_t)L_MAX_KIB * 1024 / banks) >> 6) : before.attr[3];
	if (before.attr[0] == want[0] && before.attr[1] == want[1] && !attr2 && !attr3) {
		bool every = true;

		for (unsigned n = 0; banked && n < banks; n++) {
			every = every && before_b[n][0] == want[0] && before_b[n][1] == want[1];
		}
		if (every) {
			printf("icellcc: icellcc_island=%u: already as wanted %s: nothing written\n", mode, banked ? "on every bank" :
			    "through the OR view");
			return;
		}
	}
	if (before.trp & L_TRP_ACTIVE) {
		printf("icellcc: icellcc_island=%u: REFUSED: slice 12 is active on a bank (TRP_STATUS %#x; its user has it): nothing "
		    "written\n", mode, before.trp);
		return;
	}

	/* 4. slice 12's own four words through the OR view: ATTR0, ATTR1, then ATTR2 / ATTR3 where they read 0 (llcc-qcom's order) */
	for (unsigned k = 0; k < 4 && !w.wr_aborted; k++) {
		if ((k == 2 && !attr2) || (k == 3 && !attr3)) {
			continue;
		}
		if (l_wr(&w, l_attr_off[k], want[k], before.attr[k])) {
			writes++;
		}
	}
	if (w.wr_aborted) {
		printf("icellcc: icellcc_island=%u: A WRITE ABORTED at %#llx after %u writes: putting those back\n", mode,
		    (unsigned long long)w.wr_bad, writes);
		bad = "a store";
		bad_pa = w.wr_bad;
	}

	/* 5. verified: the OR view, every bank through its own view, the AND view if it answers */
	after = before;
	if (bad == NULL && !l_read_or(&w, &after, false)) {
		bad = "the OR view's read-back";
		bad_pa = w.bad[W_OR_ATTR] ? w.bad[W_OR_ATTR] : w.bad[W_OR_TRP];
	}
	for (unsigned k = 0; bad == NULL && k < 4; k++) {
		if (after.attr[k] != want[k]) {
			bad = "the OR view";
			bad_pa = L_OR + l_attr_off[k];
			bad_v = after.attr[k];
			bad_want = want[k];
		}
	}
	for (unsigned n = 0; banked && bad == NULL && n < banks; n++) {
		if (!l_read_bank(&w, n, after_b[n], 4)) {
			bad = "a bank's read-back";
			bad_pa = w.bad[W_B0 + n];
			break;
		}
		for (unsigned k = 0; bad == NULL && k < 4; k++) {
			if (after_b[n][k] != want[k]) {
				bad = "a bank";
				bad_pa = l_bank[n] + l_attr_off[k];
				bad_v = after_b[n][k];
				bad_want = want[k];
			}
		}
	}
	if (bad == NULL && l_and_state == 1) {
		if (!l_rd(&w, W_AND_ATTR, L_ATTR0, &and0) || !l_rd(&w, W_AND_ATTR, L_ATTR1, &and1) || and0 != want[0] ||
		    and1 != want[1]) {
			bad = "the AND view";
			bad_pa = L_AND + (and0 != want[0] ? L_ATTR0 : L_ATTR1);
			bad_v = and0 != want[0] ? and0 : and1;
			bad_want = and0 != want[0] ? want[0] : want[1];
		}
	}
	if (bad == NULL) {
		l_say_or("after", &after);
		for (unsigned n = 0; banked && n < banks; n++) {
			l_say_bank("after", n, after_b[n]);
		}
		if (banked) {
			printf("icellcc: icellcc_island=%u: programmed and verified on every bank: ATTR0 %#x ATTR1 %#x ATTR2 %#x%s ATTR3 "
			    "%#x%s on %u banks (each through its own view; the OR view the same; %s); %u writes\n", mode, want[0], want[1],
			    want[2], attr2 ? " (written)" : " (kept)", want[3], attr3 ? " (written)" : " (kept)", banks, l_and_state == 1 ?
			    "the AND view the same" : "the AND view not used: it aborts", writes);
		} else {
			printf("icellcc: icellcc_island=4: programmed and verified through the OR view: ATTR0 %#x ATTR1 %#x ATTR2 %#x%s ATTR3 "
			    "%#x%s (%u banks; piano's island4 check, the bank views not read); %u writes\n", want[0], want[1], want[2],
			    attr2 ? " (written)" : " (kept)", want[3], attr3 ? " (written)" : " (kept)", banks, writes);
		}
		return;
	}

	/* 6. a mismatch or an abort: put back what was found (on every bank: they agreed), in the reverse order */
	if (bad_v != bad_want) {
		snprintf(where, sizeof(where), "%#x, %#x wanted", bad_v, bad_want);
	} else {
		snprintf(where, sizeof(where), "an abort");
	}
	printf("icellcc: icellcc_island=%u: READ-BACK FAILED: %s at %#llx (%s): putting back as found\n", mode, bad,
	    (unsigned long long)bad_pa, where);
	for (int k = 3; k >= 0; k--) {
		if ((k == 2 && !attr2) || (k == 3 && !attr3)) {
			continue;
		}
		(void)l_wr(&w, l_attr_off[k], before.attr[k], want[k]);
	}
	bzero(w.bad, sizeof(w.bad));
	done = l_read_or(&w, &after, false);
	for (unsigned k = 0; done && k < 4; k++) {
		done = after.attr[k] == before.attr[k];
	}
	l_say_or("put back", &after);
	for (unsigned n = 0; banked && n < banks; n++) {
		bool ok = l_read_bank(&w, n, after_b[n], 4);

		l_say_bank("put back", n, after_b[n]);
		for (unsigned k = 0; k < 4; k++) {
			ok = ok && after_b[n][k] == before_b[n][k];
		}
		done = done && ok;
	}
	printf("icellcc: icellcc_island=%u: READ-BACK FAILED (%s): put back as found, %s\n", mode, bad, done ?
	    "and that reads back on every view" : "NOT READ BACK");
}

/* read only: the slice's words now (the DSP's teardown and fatal lines); nothing without icellcc_island=; never the AND view
 * unless it answered at the programming */
void
hakios_iceland_llcc_island_look(const char *when)
{
	uint32_t b[L_NBANK][2], and0 = 0xffffffffu, and1 = 0xffffffffu;
	struct l_or r;
	struct l_win w;
	bool banks = false;

	if (l_mode() == 0 || psci_smp_hvc) {
		return;
	}
	bzero(&w, sizeof(w));
	bzero(&r, sizeof(r));
	for (unsigned n = 0; n < L_NBANK; n++) {
		b[n][0] = b[n][1] = 0xffffffffu;        /* (a bank past the count prints all ones) */
	}
	if (!l_read_or(&w, &r, false)) {
		printf("icellcc: %s: not readable (%s at %#llx)\n", when, w.bad[W_OR_ATTR] ? l_why(&w, W_OR_ATTR) : l_why(&w, W_OR_TRP),
		    (unsigned long long)(w.bad[W_OR_ATTR] ? w.bad[W_OR_ATTR] : w.bad[W_OR_TRP]));
		return;
	}
	if (l_banks_ok) {
		banks = true;
		for (unsigned n = 0; n < l_banks_ok && n < L_NBANK; n++) {
			banks = l_read_bank(&w, n, b[n], 2) && banks;
		}
	}
	if (l_and_state == 1) {
		(void)l_rd(&w, W_AND_ATTR, L_ATTR0, &and0);
		(void)l_rd(&w, W_AND_ATTR, L_ATTR1, &and1);
	}
	if (banks) {
		printf("icellcc: %s: OR view ATTR0 %#x ATTR1 %#x ATTR2 %#x ATTR3 %#x, TRP_STATUS %#x; banks' ATTR0/ATTR1 %#x/%#x %#x/%#x "
		    "%#x/%#x %#x/%#x; AND view %#x/%#x%s\n", when, r.attr[0], r.attr[1], r.attr[2], r.attr[3], r.trp, b[0][0], b[0][1],
		    b[1][0], b[1][1], b[2][0], b[2][1], b[3][0], b[3][1], and0, and1, l_and_state == 1 ? "" : " (not read: it aborts)");
	} else {
		printf("icellcc: %s: OR view ATTR0 %#x ATTR1 %#x ATTR2 %#x ATTR3 %#x, TRP_STATUS %#x%s\n", when, r.attr[0], r.attr[1],
		    r.attr[2], r.attr[3], r.trp, l_banks_ok ? "; a bank's view did not answer" : "; the bank views not read");
	}
}
