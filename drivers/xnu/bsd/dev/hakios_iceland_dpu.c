/*
 * iceland w2-direct, boot-arg dpu-direct=1 (default 0: nothing here runs): the SM8850 display scans the compositor's
 * surfaces out itself, through its own SMMU bank, instead of the CPU copying every frame into the panel memory.
 *
 * What the boot loader leaves (tablet run w2-vsync-1, dpu-scanout-probe=1, iokit/Native/GopFramebuffer probeDpu):
 *   - DPU 13.0 in MDSS 0x9800000; CTL0 drives INTF1; VIG0..3 each fetch a quarter of the 3392 x 2400 panel from the
 *     panel memory at 0xfc800000 (REC0 SRC0_ADDR = that address, YSTRIDE0 13568, SRC_XY x = n * 848); ~120 Hz.
 *   - the display's stream (SID 0x800 mask 2, DT qcom,smmu_sde_unsec_cb) matches SMR 5 -> S2CR 4 -> context bank 4,
 *     CBAR 0x1f000 (stage 1, stage 2 bypassed), SCTLR 0xe0: translation off, so the pipes read physical addresses
 *     (32 bits). The compositor's surfaces are 7950 pages of 4 KiB ending near 38 GiB: out of reach without tables.
 * Register facts: linux a2e1ea44d3c3 drivers/gpu/drm/msm/disp/dpu1/dpu_hw_sspp_v13.c:43-77 (REC block: SRC0_ADDR 0x4c,
 * YSTRIDE0 0x5c, CURRENT_SRC0_ADDR 0x64), dpu_hw_ctl.c:51,194-204 (CTL_FLUSH 0x18: VIG0 bit 0, VIG1 1, VIG2 2,
 * VIG3 18, CTL 17), drivers/iommu/arm/arm-smmu/arm-smmu.h:100-246 (SMMUv2 registers). The bank's programming is the
 * one icepcie already makes on this SMMU from EL1 (bsd/dev/hakios_iceland_pcie.c smmu_on): same TCR2 / TCR / MAIR /
 * SCTLR values, 4 KB tables cleaned to the point of coherency.
 *
 * Written, nothing else (the owner's yes for new hardware-write kinds; the list went to the orchestrator first):
 *   - SMMU context bank B only (B read from the S2CR of the SMR that matches the display's stream, never assumed):
 *     TCR2 (only when CBA2R.VA64 reads 1), TTBR0, TCR, MAIR0, MAIR1, TLBIALL + TLBSYNC, FSR (clear), SCTLR. Never an
 *     SMR, S2CR, CBAR, CBA2R, sCR0, a global TLB command or another bank. Undone to the values found.
 *   - DPU: VIG0..3 REC0 SRC0_ADDR and CTL0 FLUSH (VIG0-3 and CTL bits). Stride, size, format: never (a surface whose
 *     stride is not the panel's is copied as before).
 * Tables: one level-1, two level-2 tables; the panel memory identity-mapped (so the switch to translation is seamless
 * and the undo is too); kSlots slots of 32 MiB from 0x80000000 for the surfaces, read-only for the display.
 * Checks: the UFS's route (SMR 0, S2CR 0, bank 0 SCTLR / TTBR0) read before the first write and after the undo,
 * refused when it reads all-ones; the bank's FSR watched for 100 ms after the switch and at each latch: any fault puts
 * the pipes back on the panel memory and translation off, and the display copies as before. QEMU (psci_smp_hvc) and
 * any other panel: refused before the first mapping.
 * The run's end (reset-after) and loader_return undo it; a panic first puts the pipes back on the panel memory only,
 * so its screen stays visible (hakios_iceland_dpu_panic_show).
 */
#if defined(XNU_TARGET_OS_OSX)
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/clock.h>
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <kern/kalloc.h>
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

extern vm_offset_t ml_io_map_unmappable(vm_offset_t, vm_size_t, unsigned int);
extern uint64_t kvtophys(vm_offset_t va);
extern void IOSleep(unsigned int milliseconds);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
extern uint32_t psci_smp_hvc;                                    /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */

bool hakios_iceland_dpu_direct_start(uint64_t panel_pa, uint32_t width, uint32_t height, uint32_t stride);
uint32_t native_ufs_dpu_map(unsigned slot, const uint64_t *pages, unsigned count);
bool hakios_iceland_dpu_flip(uint32_t iova);
bool hakios_iceland_dpu_flushed(void);
bool hakios_iceland_dpu_faulted(void);
uint32_t hakios_iceland_dpu_panel_iova(void);
bool hakios_iceland_dpu_refresh_probe(void);
bool hakios_iceland_dpu_refresh(uint32_t *frame, uint64_t *since_ns, uint32_t *since_q16);
void hakios_iceland_dpu_stop(void);
void hakios_iceland_dpu_panic_show(void);
void hakios_iceland_dpu_quiesce(void);
void hakios_iceland_dpu_trace_next(uint64_t id, uint64_t buf);
void hakios_iceland_dpu_trace_latch(uint64_t id, bool latched, uint32_t us);
bool hakios_iceland_dpu_fix(void);
void hakios_iceland_dpu_trace_samples(uint64_t buf, const uint64_t *pa, uint32_t n);
void hakios_iceland_dpu_scanw_totals(uint64_t *by_latch, uint64_t *before_flip);
static void dtr_flip(uint32_t iova);

/* bit 31: the surfaces can be scanned out (NativeLegacyDisplay's direct path); low bits: the bank */
volatile uint32_t native_ufs_dpu_state = 0;

#define MDSS_PA         0x9800000ull
#define MDSS_SIZE       0x1c9000u
#define CTL0_FLUSH      0x20018u
#define FLUSH_BITS      (1u << 0 | 1u << 1 | 1u << 2 | 1u << 18 | 1u << 17)    /* VIG0..3, CTL */
#define REC_ADDR        0x4cu
#define REC_STRIDE      0x5cu
#define REC_SIZE        0x14u
#define REC_XY          0x18u
#define SMMU_PA         0x15000000ull
#define DISPLAY_SID     0x800u
#define FSR_FAULT       (0x1feu | 1u << 30 | 1u << 31)                 /* TF..UUT, SS, MULTI; 10:9 is the format */
#define SCTLR_ON        (1u << 12 | 1u << 5 | 1u << 2 | 1u << 1 | 1u << 0)  /* ASIDPNE CFRE AFE TRE M (as icepcie) */
#define TCR_32BIT       (1u << 23 | 3u << 12 | 1u << 10 | 1u << 8 | 32u)    /* EPD1, inner shareable WB walks, 4 KB, T0SZ 32 */
#define TCR_LPAE        (1u << 31 | 1u << 23 | 3u << 12 | 1u << 10 | 1u << 8)  /* the same in the AArch32 long format */
#define TCR2_40BIT      (2u | 7u << 15)                                /* PASIZE 40 bits, SEP upstream */
#define MAIR0           (0x44u | 0xffu << 8 | 0x04u << 16 | 0xf4u << 24)  /* index 0: normal non-cacheable */
#define ASID            0x2du
#define SLOT_BASE       0x80000000u
#define SLOT_BYTES      (32u << 20)
#define SLOTS           4u
/* leaf: page | AF | outer shareable | read-only, any level | AttrIndx 0 | nG | XN (icepcie's, read-only) */
#define LEAF(pa)        (((pa) & 0xfffffffff000ull) | 3 | 1ull << 10 | 2ull << 8 | 3ull << 6 | 1ull << 11 | 3ull << 53)

static const uint32_t rec0[4] = { 0x2d000, 0x36000, 0x3f000, 0x48000 };    /* VIG0..3 REC0 (MDSS offsets) */
/* DP10: DP-out's IOVA window (two 32 MiB halves: A the self-test pattern, B the second display), after the four slots */
#define DPO_IOVA        (SLOT_BASE + SLOTS * SLOT_BYTES)
#define DPO_HALF        (32u << 20)
#define DPO_L3          (2 * DPO_HALF >> 21)
static void dpo_kill(int how);          /* DP10: 0 timing engine off; 1 + quiet undo; 2 + logged undo (below) */
static void l2_setup(void);             /* CHK D2 / D4, below the refresh lock */
static void l2_flip(void);

static struct {
	vm_offset_t mdss, gr0, gr1, cb, cb0;
	uint32_t bank, panel, stride, height, flush_mask;
	bool live, va64, failed;
	uint32_t found[8];              /* TCR2, TTBR0 lo, hi, TCR, MAIR0, MAIR1, SCTLR, ACTLR (read only) */
	uint32_t ufs[4];
	vm_offset_t tables;             /* L1, L2 (slots), L2 (panel), then the level-3 tables */
	uint32_t panel_l3;              /* level-3 tables for the panel memory */
	uint32_t faults;
	uint32_t dp_l3;                 /* DP10: DP-out's level-3 tables (DPO_L3 with icedp_out, else 0) */
} d;

static inline uint32_t
rd(vm_offset_t b, uint32_t o)
{
	return *(volatile uint32_t *)(b + o);
}

static inline void
wr(vm_offset_t b, uint32_t o, uint32_t v)
{
	*(volatile uint32_t *)(b + o) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* a set-up or undo write: named, with the value before and the read-back */
static void
pw(vm_offset_t b, const char *n, uint32_t o, uint32_t v)
{
	uint32_t was = rd(b, o);

	wr(b, o, v);
	printf("icedpu: %s %08x > %08x = %08x\n", n, was, v, rd(b, o));
}

static void
clean(vm_offset_t va, vm_size_t size)
{
	for (vm_offset_t l = va & ~63ul; l < va + size; l += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
tlb_all(void)
{
	wr(d.cb, 0x618, 0);             /* TLBIALL (this bank) */
	wr(d.cb, 0x7f0, 0);             /* TLBSYNC */
	for (int i = 0; i < 1000 && (rd(d.cb, 0x7f4) & 1); i++) {
		delay(10);
	}
}

static void
ufs_census(const char *when, bool compare)
{
	uint32_t v[4] = { rd(d.gr0, 0x800), rd(d.gr0, 0xc00), d.cb0 ? rd(d.cb0, 0x0) : 0, d.cb0 ? rd(d.cb0, 0x20) : 0 };

	printf("icedpu: UFS %s: SMR0 %08x S2CR0 %08x bank0 SCTLR %08x TTBR0 %08x%s\n", when, v[0], v[1], v[2], v[3],
	    !compare ? "" : memcmp(v, d.ufs, sizeof(v)) == 0 ? " (unchanged)" : " (CHANGED)");
	if (!compare) {
		memcpy(d.ufs, v, sizeof(v));
	}
}

static uint64_t *
table(uint32_t n)
{
	return (uint64_t *)(d.tables + (vm_offset_t)n * 0x1000);
}

/* the pipes back on the panel memory (identity-mapped: right with translation on or off); true once CTL0 took it */
static bool
pipes_to_panel(bool wait)
{
	for (unsigned p = 0; p < 4; p++) {
		wr(d.mdss, rec0[p] + REC_ADDR, d.panel);
	}
	wr(d.mdss, CTL0_FLUSH, d.flush_mask);
	for (int i = 0; wait && i < 100; i++) {         /* at most 50 ms: six frames at 120 Hz */
		if ((rd(d.mdss, CTL0_FLUSH) & d.flush_mask) == 0) {
			return true;
		}
		delay(500);
	}
	return (rd(d.mdss, CTL0_FLUSH) & d.flush_mask) == 0;
}

/* translation off and the bank's values as found (the pipes read the panel memory first: the caller) */
static void
bank_back(bool say)
{
	if (say) {
		pw(d.cb, "SCTLR (as found)", 0x0, d.found[6]);
	} else {
		wr(d.cb, 0x0, d.found[6]);
	}
	tlb_all();
	wr(d.cb, 0x58, rd(d.cb, 0x58));
	wr(d.cb, 0x20, d.found[1]);
	wr(d.cb, 0x24, d.found[2]);
	wr(d.cb, 0x30, d.found[3]);
	wr(d.cb, 0x38, d.found[4]);
	wr(d.cb, 0x3c, d.found[5]);
	if (d.va64) {
		wr(d.cb, 0x10, d.found[0]);
	}
}

bool
hakios_iceland_dpu_direct_start(uint64_t panel_pa, uint32_t width, uint32_t height, uint32_t stride)
{
	uint32_t on = 0, id0, id1, nsmr, ncb, page, numpage, smr_n = ~0u, s2cr = 0, cbar;
	uint64_t panel_bytes;

	if (!PE_parse_boot_argn("dpu-direct", &on, sizeof(on)) || on != 1 || d.live || d.failed) {
		return false;
	}
	d.failed = true;                /* one try a boot */
	/* only on the Pad's panel as the boot loader leaves it; QEMU's virt never */
	if (psci_smp_hvc != 0 || panel_pa != 0xfc800000ull || width != 3392 || height != 2400 || stride != 13568) {
		printf("icedpu: not the Pad's panel (%#llx %ux%u, %u B a row%s): off\n", panel_pa, width, height, stride,
		    psci_smp_hvc ? ", QEMU" : "");
		return false;
	}
	d.mdss = ml_io_map_unmappable((vm_offset_t)MDSS_PA, MDSS_SIZE, VM_WIMG_IO);
	d.gr0 = ml_io_map_unmappable((vm_offset_t)SMMU_PA, 0x1000, VM_WIMG_IO);
	if (d.mdss == 0 || d.gr0 == 0) {
		printf("icedpu: REFUSED: not mapped\n");
		return false;
	}
	d.panel = (uint32_t)panel_pa;
	d.stride = stride;
	d.height = height;
	d.flush_mask = FLUSH_BITS;
	/* the pipes as the boot loader left them, or nothing */
	for (unsigned p = 0; p < 4; p++) {
		const uint32_t r = rec0[p];

		if (rd(d.mdss, r + REC_ADDR) != d.panel || (rd(d.mdss, r + REC_STRIDE) & 0xffff) != stride ||
		    rd(d.mdss, r + REC_SIZE) != (height << 16 | width / 4) || rd(d.mdss, r + REC_XY) != p * (width / 4)) {
			printf("icedpu: REFUSED: VIG%u not as the boot loader leaves it (addr %08x stride %08x)\n", p,
			    rd(d.mdss, r + REC_ADDR), rd(d.mdss, r + REC_STRIDE));
			return false;
		}
	}
	/* the display stream's route: read, never written */
	id0 = rd(d.gr0, 0x20);
	id1 = rd(d.gr0, 0x24);
	nsmr = id0 & 0xff;
	ncb = id1 & 0xff;
	page = (id1 & (1u << 31)) ? 0x10000 : 0x1000;
	numpage = 1u << (((id1 >> 28) & 7) + 1);
	for (uint32_t i = 0; i < nsmr && i < 128; i++) {
		const uint32_t smr = rd(d.gr0, 0x800 + 4 * i);

		if ((smr >> 31) && ((DISPLAY_SID ^ smr) & ~(smr >> 16) & 0x7fff) == 0) {
			if (smr_n != ~0u) {
				printf("icedpu: REFUSED: two SMRs match the display's stream (%u, %u)\n", smr_n, i);
				return false;
			}
			smr_n = i;
			s2cr = rd(d.gr0, 0xc00 + 4 * i);
		}
	}
	if (smr_n == ~0u || ((s2cr >> 16) & 3) != 0 || (s2cr & 0xff) >= ncb) {
		printf("icedpu: REFUSED: no translating route for the display's stream (SMR %d, S2CR %08x)\n", (int)smr_n, s2cr);
		return false;
	}
	d.bank = s2cr & 0xff;
	d.gr1 = ml_io_map_unmappable((vm_offset_t)(SMMU_PA + page), 0x1000, VM_WIMG_IO);
	d.cb = ml_io_map_unmappable((vm_offset_t)(SMMU_PA + (uint64_t)(numpage + d.bank) * page), 0x1000, VM_WIMG_IO);
	if (d.gr1 == 0 || d.cb == 0) {
		printf("icedpu: REFUSED: bank not mapped\n");
		return false;
	}
	/* the UFS's bank (S2CR 0's), for the census */
	if (((rd(d.gr0, 0xc00) >> 16) & 3) == 0 && (rd(d.gr0, 0xc00) & 0xff) < ncb && (rd(d.gr0, 0xc00) & 0xff) != d.bank) {
		d.cb0 = ml_io_map_unmappable((vm_offset_t)(SMMU_PA + (uint64_t)(numpage + (rd(d.gr0, 0xc00) & 0xff)) * page),
		    0x1000, VM_WIMG_IO);
	}
	cbar = rd(d.gr1, 4 * d.bank);
	d.va64 = rd(d.gr1, 0x800 + 4 * d.bank) & 1;
	d.found[0] = rd(d.cb, 0x10);
	d.found[1] = rd(d.cb, 0x20);
	d.found[2] = rd(d.cb, 0x24);
	d.found[3] = rd(d.cb, 0x30);
	d.found[4] = rd(d.cb, 0x38);
	d.found[5] = rd(d.cb, 0x3c);
	d.found[6] = rd(d.cb, 0x0);
	d.found[7] = rd(d.cb, 0x4);
	printf("icedpu: as found: SMR %u S2CR %08x -> bank %u: CBAR %08x VA64 %u SCTLR %08x TCR %08x TTBR0 %08x%08x FSR %08x "
	    "(%u SMRs, %u banks)\n", smr_n, s2cr, d.bank, cbar, d.va64, d.found[6], d.found[3], d.found[2], d.found[1],
	    rd(d.cb, 0x58), nsmr, ncb);
	if (((cbar >> 16) & 3) != 1 || (d.found[6] & 1)) {
		printf("icedpu: REFUSED: bank %u is not stage 1 with translation off\n", d.bank);
		return false;
	}
	/* tables: L1, L2 for 0x80000000-0xbfffffff (slots), L2 for 0xc0000000-0xffffffff (panel), level-3 tables */
	panel_bytes = (uint64_t)stride * height;
	d.panel_l3 = (uint32_t)((((d.panel & 0x1fffff) + panel_bytes) + 0x1fffff) >> 21);
	/* DP10, icedp_out != 0 only: DP-out's 64 MiB window after the four slots (DPO_IOVA), its 32 level-3 tables between the
	 * slots' and the panel's; without the word dp_l3 is 0 and the layout is the one above, table for table */
	{
		uint32_t dpo_bits = 0;

		d.dp_l3 = PE_parse_boot_argn("icedp_out", &dpo_bits, sizeof(dpo_bits)) && dpo_bits ? DPO_L3 : 0;
	}
	const uint32_t slot_l3 = SLOTS * (SLOT_BYTES >> 21), n = 3 + slot_l3 + d.dp_l3 + d.panel_l3;
	if ((d.panel & 0xfff) || d.panel < 0xc0000000u ||
	    kmem_alloc(kernel_map, &d.tables, (vm_size_t)n * 0x1000, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		printf("icedpu: REFUSED: no tables\n");
		return false;
	}
	table(0)[SLOT_BASE >> 30] = kvtophys(d.tables + 0x1000) | 3;
	table(0)[d.panel >> 30] = kvtophys(d.tables + 0x2000) | 3;
	for (uint32_t k = 0; k < slot_l3; k++) {
		table(1)[((SLOT_BASE >> 21) & 0x1ff) + k] = kvtophys(d.tables + (vm_offset_t)(3 + k) * 0x1000) | 3;
	}
	for (uint32_t k = 0; k < d.dp_l3; k++) {                /* DP10: DP-out's window, empty until it maps a framebuffer */
		table(1)[((DPO_IOVA >> 21) & 0x1ff) + k] = kvtophys(d.tables + (vm_offset_t)(3 + slot_l3 + k) * 0x1000) | 3;
	}
	for (uint32_t k = 0; k < d.panel_l3; k++) {
		table(2)[((d.panel >> 21) & 0x1ff) + k] = kvtophys(d.tables + (vm_offset_t)(3 + slot_l3 + d.dp_l3 + k) * 0x1000) | 3;
	}
	{
		uint64_t *l3 = table(3 + slot_l3 + d.dp_l3);
		const uint32_t first = (d.panel >> 12) & 0x1ff;

		for (uint64_t off = 0; off < panel_bytes; off += 0x1000) {
			l3[first + (off >> 12)] = LEAF(d.panel + off);      /* (consecutive level-3 tables: one array) */
		}
	}
	clean(d.tables, (vm_size_t)n * 0x1000);
	ufs_census("before", false);
	if (d.ufs[0] == 0xffffffffu || d.ufs[1] == 0xffffffffu || (d.cb0 && (d.ufs[2] == 0xffffffffu || d.ufs[3] == 0xffffffffu))) {
		printf("icedpu: REFUSED: the UFS census reads all-ones: nothing written\n");
		return false;
	}
	/* the bank (its own context registers only), then translation on */
	if (d.va64) {
		pw(d.cb, "TCR2", 0x10, TCR2_40BIT);
	}
	pw(d.cb, "TTBR0 lo", 0x20, (uint32_t)kvtophys(d.tables));
	pw(d.cb, "TTBR0 hi", 0x24, (uint32_t)(kvtophys(d.tables) >> 32) | ASID << 16);
	pw(d.cb, "TCR", 0x30, d.va64 ? TCR_32BIT : TCR_LPAE);
	pw(d.cb, "MAIR0", 0x38, MAIR0);
	pw(d.cb, "MAIR1", 0x3c, 0);
	tlb_all();
	pw(d.cb, "FSR", 0x58, rd(d.cb, 0x58));
	const uint32_t frame0 = rd(d.mdss, 0x18f0ac);
	pw(d.cb, "SCTLR", 0x0, SCTLR_ON);
	d.live = true;
	/* 100 ms: any fault, and the pipes still fetching (the frame counter moves) */
	for (int i = 0; i < 100; i++) {
		IOSleep(1);
		if (rd(d.cb, 0x58) & FSR_FAULT) {
			break;
		}
	}
	const uint32_t fsr = rd(d.cb, 0x58), frame1 = rd(d.mdss, 0x18f0ac);
	if ((fsr & FSR_FAULT) || frame1 == frame0) {
		printf("icedpu: FAULT or no frames after the switch: FSR %08x FAR %08x%08x frames %u -> %u: back off\n", fsr,
		    rd(d.cb, 0x64), rd(d.cb, 0x60), frame0, frame1);
		d.live = false;
		bank_back(true);
		ufs_census("after the undo", true);
		return false;
	}
	ufs_census("after", true);
	printf("icedpu: the display reads through bank %u's tables (panel memory identity-mapped, %u slots of 32 MiB at %#x); "
	    "frames %u -> %u in 100 ms\n", d.bank, SLOTS, SLOT_BASE, frame0, frame1);
	native_ufs_dpu_state = 1u << 31 | d.bank;
	l2_setup();                     /* CHK D2: icegop_latch2=1 */
	return true;
}

/* COUNT pages of 4 KiB into slot SLOT (never the one on screen or the one waiting: the caller); its IOVA, or 0 */
uint32_t
native_ufs_dpu_map(unsigned slot, const uint64_t *pages, unsigned count)
{
	if (!d.live || slot >= SLOTS || count == 0 || count > SLOT_BYTES / 0x1000) {
		return 0;
	}
	uint64_t *l3 = table(3 + slot * (SLOT_BYTES >> 21));      /* (the slot's level-3 tables are consecutive) */
	for (unsigned i = 0; i < SLOT_BYTES / 0x1000; i++) {
		l3[i] = i < count ? LEAF(pages[i]) : 0;
	}
	clean((vm_offset_t)l3, SLOT_BYTES / 0x1000 * 8);
	tlb_all();
	return SLOT_BASE + slot * SLOT_BYTES;
}

/* the pipes to IOVA, latched at the next frame; false when off (a fault since: the caller goes back to the copy) */
bool
hakios_iceland_dpu_flip(uint32_t iova)
{
	if (!d.live || hakios_iceland_dpu_faulted()) {
		return false;
	}
	dtr_flip(iova);                 /* gains2: icedtr (and icedtr_fix's wait for a flush still pending) */
	l2_flip();                      /* CHK D2: each link's frame counter before the addresses are written */
	for (unsigned p = 0; p < 4; p++) {
		wr(d.mdss, rec0[p] + REC_ADDR, iova);
	}
	wr(d.mdss, CTL0_FLUSH, d.flush_mask);
	return true;
}

bool
hakios_iceland_dpu_flushed(void)
{
	return !d.live || (rd(d.mdss, CTL0_FLUSH) & d.flush_mask) == 0;
}

uint32_t
hakios_iceland_dpu_panel_iova(void)
{
	return d.panel;
}

/*
 * w6-perf, boot-arg vsync-lock=1 (iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp's refresh tick; default 0: nothing
 * here runs): where the panel's refresh stands, READ ONLY. The panel refreshes at about 120 Hz as the boot loader leaves it
 * (tablet run w2-vsync-1: 12 frames in IOSleep(100); the "frames in 100 ms" line above counts over 100 x IOSleep(1), some
 * 110-117 ms, hence 13-14), dual DSI; Linux drives this panel in video mode (linux a2e1ea44d3c3
 * drivers/gpu/drm/panel/panel-novatek-nt36536.c:914, MIPI_DSI_MODE_VIDEO; its 120 Hz mode :820-831). No interrupt tells the
 * CPU a refresh began, so the tick reads the display interfaces' counters, whichever the boot loader's mode runs:
 *   - INTF_FRAME_COUNT (+0x0ac): frames sent (the caller measures the period over seconds);
 *   - video mode: the timing engine (INTF_TIMING_ENGINE_EN +0x000 bit 0) and its line counter INTF_LINE_COUNT (+0x0b0),
 *     out of INTF_VSYNC_PERIOD_F0 (+0x00c, pixels a frame) / INTF_HSYNC_CTL[31:16] (+0x008, pixels a line) lines a frame:
 *     the fraction of the frame scanned since its vsync;
 *   - command mode: the tear check's read pointer, INTF_TEAR_INT_COUNT_VAL (+0x298) bits 15:0, which the vsync counter loads
 *     with INTF_TEAR_VSYNC_INIT_VAL (+0x294) at the TE and counts up one line every INTF_TEAR_SYNC_CONFIG_VSYNC[15:0]
 *     (+0x288) ticks of the 19.2 MHz vsync clock (bit 19: the counter runs); INTF_TEAR_TEAR_CHECK_EN (+0x284) bit 0.
 * Registers: linux a2e1ea44d3c3 drivers/gpu/drm/msm/disp/dpu1/dpu_hw_intf.c:17-50,80-93 (offsets), :128-135,167,243-244
 * (the timing engine's periods), :360-370 (get_line_count), :382-412 (the tear counter's fields), :483-508
 * (dpu_hw_intf_get_vsync_info); INTF_1 at MDSS +0x18e000, INTF_2 at +0x18f000 (catalog/dpu_13_0_kaanapali.h:399-409).
 * Nothing is written. Never on QEMU (no DPU there: psci_smp_hvc).
 */
#define INTF1_OFF       0x18e000u
#define INTF_COUNT      2u
#define INTF_STEP       0x1000u
#define INTF_ENGINE     0x000u
#define INTF_HSYNC      0x008u
#define INTF_VPERIOD    0x00cu
#define INTF_FRAMES     0x0acu
#define INTF_LINES      0x0b0u
#define TEAR_EN         0x284u
#define TEAR_VSYNC      0x288u
#define TEAR_INIT       0x294u
#define TEAR_RDPTR      0x298u
#define TEAR_AUTOREF    0x2b4u

static struct {
	vm_offset_t intf;               /* INTF_1 and INTF_2, mapped for reads only */
	uint32_t frames;                /* offset (from intf) of the frame counter that moves */
	uint32_t tear;                  /* offset of the interface whose tear check counts lines; ~0u: none */
	uint32_t line_ticks, init;      /* vsync clock ticks a line; the read pointer's value at the TE */
	uint32_t video, vtotal;         /* offset of the interface whose timing engine counts lines (~0u: none); lines a frame */
	bool probed, ok;
} rr;

/* once, from the display's start (may sleep 25 ms): true when a frame counter moves; logs what it found */
bool
hakios_iceland_dpu_refresh_probe(void)
{
	uint32_t lock = 0, f0[INTF_COUNT], l0[INTF_COUNT], v0[INTF_COUNT];

	if (rr.probed) {
		return rr.ok;
	}
	rr.probed = true;
	rr.tear = ~0u;
	rr.video = ~0u;
	if (!PE_parse_boot_argn("vsync-lock", &lock, sizeof(lock)) || lock == 0) {
		return false;
	}
	if (psci_smp_hvc != 0) {
		printf("icedpu: refresh lock: QEMU, no DPU: the tick keeps its own clock\n");
		return false;
	}
	rr.intf = ml_io_map_unmappable((vm_offset_t)(MDSS_PA + INTF1_OFF), INTF_COUNT * INTF_STEP, VM_WIMG_IO);
	if (rr.intf == 0) {
		printf("icedpu: refresh lock: the interfaces not mapped\n");
		return false;
	}
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		f0[i] = rd(rr.intf, i * INTF_STEP + INTF_FRAMES);
		l0[i] = rd(rr.intf, i * INTF_STEP + TEAR_RDPTR);
		v0[i] = rd(rr.intf, i * INTF_STEP + INTF_LINES);
	}
	IOSleep(25);                    /* three refreshes at 120 Hz */
	rr.frames = ~0u;
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		const vm_offset_t b = rr.intf + i * INTF_STEP;
		const uint32_t en = rd(b, TEAR_EN), cfg = rd(b, TEAR_VSYNC), init = rd(b, TEAR_INIT), ptr = rd(b, TEAR_RDPTR);
		const uint32_t f1 = rd(b, INTF_FRAMES), engine = rd(b, INTF_ENGINE), hsync = rd(b, INTF_HSYNC), vper = rd(b, INTF_VPERIOD);
		const uint32_t line = rd(b, INTF_LINES), htotal = hsync >> 16, vtotal = htotal ? vper / htotal : 0;

		printf("icedpu: refresh lock: intf%u frames %u -> %u in 25 ms; engine %08x, hsync %08x, vsync period %08x (%u x %u), "
		    "line %u -> %u; tear check %08x, vsync %08x, init %08x, read pointer %08x -> %08x, autorefresh %08x\n", i + 1, f0[i],
		    f1, engine, hsync, vper, htotal, vtotal, v0[i], line, en, cfg, init, l0[i], ptr, rd(b, TEAR_AUTOREF));
		if (f1 == 0xffffffffu || en == 0xffffffffu || engine == 0xffffffffu) {
			continue;
		}
		if (rr.frames == ~0u && f1 != f0[i]) {
			rr.frames = i * INTF_STEP;
		}
		if (rr.video == ~0u && (engine & 1) && vtotal >= 1000 && vtotal <= 16384 && line != v0[i]) {
			rr.video = i * INTF_STEP;
			rr.vtotal = vtotal;
		}
		if (rr.tear == ~0u && (en & 1) && (cfg & (1u << 19)) && (cfg & 0xffff) != 0 && ptr != l0[i]) {
			rr.tear = i * INTF_STEP;
			rr.line_ticks = cfg & 0xffff;
			rr.init = init & 0xffff;
		}
	}
	rr.ok = rr.frames != ~0u;
	printf("icedpu: refresh lock: %s, %s\n", !rr.ok ? "no frame counter moves: off" : rr.frames ? "frames from intf2" :
	    "frames from intf1", !rr.ok ? "-" : rr.video != ~0u ? "the phase from the video timing engine's line counter" :
	    rr.tear != ~0u ? "the phase from the tear check's read pointer" : "no line counter moves: the period only");
	return rr.ok;
}

/*
 * The frames sent, and where the current refresh stands: *since_ns the time since it began (tear check), or *since_q16 the
 * fraction of the frame scanned since its vsync, in 1/65536 (video mode); each ~0 when not known. False when the probe found
 * nothing.
 */
bool
hakios_iceland_dpu_refresh(uint32_t *frame, uint64_t *since_ns, uint32_t *since_q16)
{
	*since_ns = UINT64_MAX;
	*since_q16 = ~0u;
	if (!rr.ok) {
		return false;
	}
	if (rr.video != ~0u) {
		const uint32_t line = rd(rr.intf, rr.video + INTF_LINES);

		if (line < rr.vtotal) {
			*since_q16 = (uint32_t)(((uint64_t)line << 16) / rr.vtotal);
		}
	} else if (rr.tear != ~0u) {
		const uint32_t ptr = rd(rr.intf, rr.tear + TEAR_RDPTR) & 0xffff;
		const uint64_t ns = (uint64_t)((ptr - rr.init) & 0xffff) * rr.line_ticks * 625u / 12u;

		if (ns < 20000000ull) {         /* longer than a 50 Hz frame: the counter is not what the probe took it for */
			*since_ns = ns;
		}
	}
	*frame = rd(rr.intf, rr.frames + INTF_FRAMES);
	return true;
}

/*
 * gains2, boot-arg icedtr (built in as icedtr=1; icedtr=0 on a line turns it off): the presentation, traced. The owner's
 * 21 Nov video shows the whole frame (Dock and windows) jump sideways by tens of pixels between frames, with no GPU
 * OOM(Device) at all, so the question is the display's own: which buffer each refresh scanned, and when. READ ONLY
 * (nothing here writes a register): at each flip (NativeLegacyDisplay's direct path, the swap's id and buffer handed in
 * first by hakios_iceland_dpu_trace_next) and at each latch (hakios_iceland_dpu_trace_latch) it reads the panel
 * interface's frame and line counters (INTF FRAME_COUNT +0x0ac, LINE_COUNT +0x0b0, FRAME_LINE_COUNT_EN +0x0a8: the
 * probe's interface above; Snapintosh compat/dpu-intf.h / AdrenoDisplayBeam.h use the same offsets, STATE 0z125), the
 * four pipes' CURRENT_SRC0_ADDR (REC +0x64, dpu_hw_sspp_v13.c) and the MDP top INTR_STATUS (mdp 0x9801000 + 0x014,
 * linux a2e1ea44d3c3 drivers/gpu/drm/msm/disp/dpu1/dpu_hwio.h:15) whose bits 26 and 28 are INTF_1's and INTF_2's
 * underrun (catalog/dpu_13_0_kaanapali.h:404,413; nothing clears them here, so a bit that turns on is a first underrun).
 * Anomalies, each one line (the first 200; "late" and "same" at most 20 lines each, counted beyond):
 *   order    the swap id is not above the previous flip's
 *   same     the same buffer flipped twice in a row (a different swap)
 *   pending  a flip written while the previous flush has not latched yet (the four addresses could straddle a refresh)
 *   late     more than one refresh between the flip and its latch (the frame counter jumped > 1)
 *   scanout  at the latch a pipe fetches outside the flipped buffer: another slot, or none of the swap chain's (the four
 *            32 MiB slots and the panel memory); the four pipes disagreeing is a quarter of the frame from elsewhere
 *   underrun an underrun bit turned on (video mode: a lost line start shows as the picture moved sideways)
 *   counter  the frame counter went backwards or jumped by thousands (the counter is not what the probe took it for)
 * Every 5 s a summary: flips, latches and their mean / longest time, refreshes and the rate, the counters, the status
 * word and the anomaly counts. State: one heap block (no __DATA beyond its pointer).
 *
 * gains2, boot-arg icedtr_fix=1 (default 0, for the A/B; works with icedtr=0 too): (1) a flip waits (at most 10 ms) for
 * a flush still pending before it writes the four addresses, so they latch together; (2) NativeLegacyDisplay keeps the
 * slot the panel memory replaces (directToBoot) out of reuse until that flush latched, so its tables are never
 * rewritten under a frame still fetching from it. Both cases were read in the code as possible, neither is measured.
 */
/*
 * perf1, boot-arg icedtr_scanw=1 (default 0; read only with icedtr=1 on the line; laneA: icedtr=3 is both): is the buffer on the screen
 * written while the pipes still fetch it? The owner's video shows whole-desktop jumps that are already in the frames the
 * pipes fetch (icedtr: scanout 0, underrun 0, same ~0 during movement), so this asks the one question icedtr cannot: does
 * the compositor (through the GPU) draw into a buffer between its latch and the latch of the one replacing it? That
 * happens if a swap's buffer goes back to WindowServer's pool when the swap retires at its own latch
 * (NativeLegacyDisplay::latchTick -> finishTransfer) rather than when the next swap replaces it on the screen, and it
 * would show as parts of a newer frame torn into the shown one. NativeLegacyDisplay hands each flip SCANW_N physical
 * addresses spread over the surface (one 8-byte word in each of 16 evenly spaced pages, a different column in each);
 * at a latch the words of the buffer now shown are read (each line cleaned and invalidated first: the GPU writes behind
 * the processor's cache) and read again (1) right before the next flip is written ("before the flip") and (2) at the
 * next latch ("by its latch", which includes (1) and may also catch writes up to one latch poll, ~0.5 ms, after the real
 * latch). Read only: no register, no surface byte is written; ~32 cache lines read a flip. Lines "icedtr: scan-write"
 * every 5 s with the summary, and "icedtr: SCANW" for the first 20 frames that changed. A changed word is proof of a
 * write (or of the pages being reused); an unchanged one is no proof of none (a redraw may write the same pixels).
 */
#define SCANW_N         16
#define TOP_INTR_STATUS 0x1014u
#define TOP_UNDERRUN    (1u << 26 | 1u << 28)
#define REC_CURRENT     0x64u
#define INTF_COUNT_EN   0x0a8u
#define DTR_OFF         ((struct dtr *)(uintptr_t)1)

struct dtr {
	uint32_t on, fix;
	uint64_t next_id, next_buf, flip_id, flip_buf, prev_id, prev_buf, flip_at, sum_at, t0;
	uint32_t flip_iova, flip_frame, flip_line, top_last, sum_frames;
	bool have_flip, have_frames;
	uint32_t flips, boot_flips, latches, lat_sum, lat_max;          /* this window */
	uint32_t anom, lines, n_order, n_same, n_pending, n_late, n_scan, n_under, n_counter, l_late, l_same;
	/* render1 r6g: refreshes between consecutive flips this window (the panel's frame counter): 0 (same refresh), 1, 2, 3,
	 * 4-7, 8-30; longer gaps (> 250 ms at 120 Hz) are idle spells, counted apart */
	uint32_t gap[6], gap_idle;
	/* perf1, icedtr_scanw=1 (see hakios_iceland_dpu_trace_samples): the next flip's samples, the flipped buffer's, and the
	 * buffer on the screen's with the words read at its latch; this window's and the run's counts */
	uint32_t sw_on, sw_next_n, sw_flip_n, sw_cur_n;
	uint64_t sw_next_buf, sw_cur_buf, sw_cur_id;
	uint64_t sw_next_pa[SCANW_N], sw_flip_pa[SCANW_N], sw_cur_pa[SCANW_N], sw_cur_sig[SCANW_N];
	uint32_t sw_checked, sw_early_f, sw_early_s, sw_late_f, sw_late_s, sw_lines;
	uint64_t sw_tot_checked, sw_tot_late_f, sw_tot_early_f;
};
static struct dtr *dtr;                 /* NULL: not read yet; DTR_OFF: off (or no memory) */

static struct dtr *
dtr_get(void)
{
	uint32_t on = 0, fix = 0;
	struct dtr *t;

	if (dtr != NULL) {
		return dtr == DTR_OFF ? NULL : dtr;
	}
	(void)PE_parse_boot_argn("icedtr", &on, sizeof(on));
	(void)PE_parse_boot_argn("icedtr_fix", &fix, sizeof(fix));
	t = (on || fix) ? kalloc_data(sizeof(*t), Z_NOWAIT | Z_ZERO) : NULL;
	if (t == NULL) {
		dtr = DTR_OFF;
		return NULL;
	}
	t->on = on;
	t->fix = fix;
	(void)PE_parse_boot_argn("icedtr_scanw", &t->sw_on, sizeof(t->sw_on));         /* perf1 */
	/* laneA: icedtr=3 (bit 2 of icedtr) is the trace with the scan-write check, so a gesture test line has it without the
	 * 15 bytes of icedtr_scanw=1 (since install65 icedtr is no longer built in and the test line is at 952 usable bytes) */
	t->sw_on = on && (t->sw_on == 1 || (on & 2) != 0);
	t->t0 = t->sum_at = mach_absolute_time();
	t->top_last = d.mdss ? rd(d.mdss, TOP_INTR_STATUS) : 0;
	dtr = t;
	printf("icedtr: presentation trace %s, latch-safe flips %s; the panel's frame counter %s; top status %08x at the start\n",
	    on ? "on" : "off", fix ? "ON (icedtr_fix=1)" : "off", rr.ok ? "read" : "not found (vsync-lock=0?)", t->top_last);
	if (t->sw_on) {
		printf("icedtr: scan-write check ON (icedtr_scanw=1 or icedtr=3): %u words of each shown buffer read at its latch, before the next "
		    "flip and at the next latch\n", SCANW_N);
	}
	return t;
}

/* perf1, icedtr_scanw: one word of memory as the GPU left it (the line cleaned and invalidated first, then read) */
extern void flush_dcache64(addr64_t addr, unsigned count, int phys);

static uint64_t
scanw_read(uint64_t pa)
{
	flush_dcache64((addr64_t)pa, 8, 1);
	return ml_phys_read_double_64((addr64_t)pa);
}

/* the words of the buffer on the screen that differ from what they were at its latch */
static uint32_t
scanw_changed(struct dtr *t)
{
	uint32_t n = 0;

	for (uint32_t i = 0; i < t->sw_cur_n; i++) {
		n += scanw_read(t->sw_cur_pa[i]) != t->sw_cur_sig[i];
	}
	return n;
}

/*
 * GL4, icegl4_log=1 (NativeLegacyDisplay): the scan-write check's run totals, read before and after each latch to know which
 * shown buffer was written while on the screen: written by its replacement's latch, and of those, seen before the next flip.
 * Both 0 while the check is off (icedtr=3 or icedtr=1 icedtr_scanw=1 turn it on). Read only.
 */
void
hakios_iceland_dpu_scanw_totals(uint64_t *by_latch, uint64_t *before_flip)
{
	struct dtr *t = d.live ? dtr_get() : NULL;

	*by_latch = t != NULL && t->sw_on ? t->sw_tot_late_f : 0;
	*before_flip = t != NULL && t->sw_on ? t->sw_tot_early_f : 0;
}

/* NativeLegacyDisplay, right before hakios_iceland_dpu_trace_next for a flip of buffer BUF: N sample addresses in it */
void
hakios_iceland_dpu_trace_samples(uint64_t buf, const uint64_t *pa, uint32_t n)
{
	struct dtr *t = d.live ? dtr_get() : NULL;

	if (t == NULL || !t->sw_on) {
		return;
	}
	n = n > SCANW_N ? SCANW_N : n;
	memcpy(t->sw_next_pa, pa, n * sizeof(pa[0]));
	t->sw_next_n = n;
	t->sw_next_buf = buf;
}

static uint64_t
dtr_us(uint64_t since)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time() - since, &ns);
	return ns / 1000;
}

/* the buffer the address is in: 0..SLOTS-1 a slot, SLOTS the panel memory, -1 none of the swap chain's */
static int
dtr_buffer_of(uint32_t a)
{
	if (a >= SLOT_BASE && a < SLOT_BASE + SLOTS * SLOT_BYTES) {
		return (int)((a - SLOT_BASE) / SLOT_BYTES);
	}
	if (a >= d.panel && a < d.panel + d.stride * d.height) {
		return SLOTS;
	}
	return -1;
}

static void
dtr_anomaly(struct dtr *t, const char *kind, uint32_t latch_frame, const uint32_t *cur, uint32_t top)
{
	t->anom++;
	if (t->lines >= 200) {
		return;
	}
	t->lines++;
	printf("icedtr: ANOMALY %u %s: swap %llu buf %#llx iova %#x (prev swap %llu buf %#llx); frames flip %u latch %u; line %u "
	    "at the flip; pipes %08x %08x %08x %08x; top %08x; t %llu ms\n", t->anom, kind, t->flip_id, t->flip_buf >> 12, t->flip_iova,
	    t->prev_id, t->prev_buf >> 12, t->flip_frame, latch_frame, t->flip_line, cur ? cur[0] : 0, cur ? cur[1] : 0,
	    cur ? cur[2] : 0, cur ? cur[3] : 0, top, dtr_us(t->t0) / 1000);
}

static void
dtr_summary(struct dtr *t)
{
	const uint64_t us = dtr_us(t->sum_at);
	uint32_t frame = 0, line = 0, en = 0;

	if (us < 5000000ull || !t->on) {
		return;
	}
	if (rr.ok) {
		frame = rd(rr.intf, rr.frames + INTF_FRAMES);
		line = rd(rr.intf, rr.frames + INTF_LINES);
		en = rd(rr.intf, rr.frames + INTF_COUNT_EN);
	}
	const uint32_t frames = t->have_frames ? frame - t->sum_frames : 0;
	const uint32_t mhz = (uint32_t)((uint64_t)frames * 1000000000ull / us);       /* refreshes a second, x1000 */
	printf("icedtr: %llu s: flips %u (panel memory %u), latched %u (%u us mean, %u max); refreshes %u (%u.%03u Hz); intf "
	    "count_en %08x frame %u line %u; top status %08x; anomalies %u (order %u same %u pending %u late %u scanout %u underrun "
	    "%u counter %u)\n", us / 1000000ull, t->flips, t->boot_flips, t->latches, t->latches ? t->lat_sum / t->latches : 0,
	    t->lat_max, frames, mhz / 1000, mhz % 1000, en, frame, line, d.mdss ? rd(d.mdss, TOP_INTR_STATUS) : 0, t->anom,
	    t->n_order, t->n_same, t->n_pending, t->n_late, t->n_scan, t->n_under, t->n_counter);
	printf("icedtr: %llu s: refreshes between flips 0/1/2/3/4-7/8-30: %u %u %u %u %u %u; idle gaps %u\n", us / 1000000ull,
	    t->gap[0], t->gap[1], t->gap[2], t->gap[3], t->gap[4], t->gap[5], t->gap_idle);
	if (t->sw_on) {
		printf("icedtr: %llu s: scan-write: %u shown buffers checked; written while on the screen: before the next flip %u (%u "
		    "words), by its latch %u (%u words); run %llu of %llu (before the flip %llu)\n", us / 1000000ull, t->sw_checked,
		    t->sw_early_f, t->sw_early_s, t->sw_late_f, t->sw_late_s, t->sw_tot_late_f, t->sw_tot_checked, t->sw_tot_early_f);
		t->sw_checked = t->sw_early_f = t->sw_early_s = t->sw_late_f = t->sw_late_s = 0;
	}
	bzero(t->gap, sizeof(t->gap));
	t->gap_idle = 0;
	t->sum_at = mach_absolute_time();
	t->sum_frames = frame;
	t->have_frames = rr.ok;
	t->flips = t->boot_flips = t->latches = t->lat_sum = t->lat_max = 0;
}

/* the next flip's swap id and buffer (the surface's first physical page); 0, 0: the panel memory */
void
hakios_iceland_dpu_trace_next(uint64_t id, uint64_t buf)
{
	struct dtr *t = d.live ? dtr_get() : NULL;

	if (t != NULL) {
		t->next_id = id;
		t->next_buf = buf;
	}
}

/* true: icedtr_fix=1 (NativeLegacyDisplay keeps the slot the panel memory replaces until the flush latched) */
bool
hakios_iceland_dpu_fix(void)
{
	struct dtr *t = d.live ? dtr_get() : NULL;

	return t != NULL && t->fix != 0;
}

/* in hakios_iceland_dpu_flip, before the four addresses are written */
static void
dtr_flip(uint32_t iova)
{
	struct dtr *t = dtr_get();

	if (t == NULL) {
		return;
	}
	const bool pending = (rd(d.mdss, CTL0_FLUSH) & d.flush_mask) != 0;
	if (pending && t->fix) {
		for (int i = 0; i < 100 && (rd(d.mdss, CTL0_FLUSH) & d.flush_mask) != 0; i++) {
			delay(100);
		}
	}
	if (t->sw_on) {                         /* perf1, icedtr_scanw: the buffer on the screen, from its latch to now */
		if (t->sw_cur_n != 0) {
			const uint32_t c = scanw_changed(t);

			t->sw_early_s += c;
			t->sw_early_f += c != 0;
			t->sw_tot_early_f += c != 0;
		}
		t->sw_flip_n = t->next_buf != 0 && t->sw_next_buf == t->next_buf ? t->sw_next_n : 0;
		memcpy(t->sw_flip_pa, t->sw_next_pa, sizeof(t->sw_flip_pa));
		t->sw_next_n = 0;
		t->sw_next_buf = 0;
		if (t->sw_flip_n == 0) {
			t->sw_cur_n = 0;                /* the panel memory (no traced latch follows): the old buffer is let go now */
		}
	}
	t->prev_id = t->flip_id;
	t->prev_buf = t->flip_buf;
	t->flip_id = t->next_id;
	t->flip_buf = t->next_buf;
	t->next_id = t->next_buf = 0;
	t->flip_iova = iova;
	t->flip_at = mach_absolute_time();
	{
		const uint32_t frame = rr.ok ? rd(rr.intf, rr.frames + INTF_FRAMES) : 0;

		if (rr.ok && t->have_flip) {
			const uint32_t g = frame - t->flip_frame;       /* refreshes since the previous flip (r6g) */

			if (g > 30) {
				t->gap_idle++;
			} else {
				t->gap[g <= 3 ? g : g <= 7 ? 4 : 5]++;
			}
		}
		t->flip_frame = frame;
	}
	t->flip_line = rr.ok && rr.video != ~0u ? rd(rr.intf, rr.video + INTF_LINES) : ~0u;
	t->flips++;
	t->boot_flips += t->flip_id == 0;
	if (!t->on) {
		t->have_flip = true;
		return;
	}
	if (pending) {
		t->n_pending++;
		dtr_anomaly(t, t->fix ? "pending (waited)" : "pending", 0, NULL, rd(d.mdss, TOP_INTR_STATUS));
	}
	if (t->have_flip && t->flip_id != 0 && t->prev_id != 0 && t->flip_id <= t->prev_id) {
		t->n_order++;
		dtr_anomaly(t, "order", 0, NULL, rd(d.mdss, TOP_INTR_STATUS));
	}
	if (t->have_flip && t->flip_buf != 0 && t->flip_buf == t->prev_buf && t->flip_id != t->prev_id) {
		t->n_same++;
		if (t->l_same++ < 20) {
			dtr_anomaly(t, "same", 0, NULL, rd(d.mdss, TOP_INTR_STATUS));
		}
	}
	t->have_flip = true;
	dtr_summary(t);
}

/*
 * CHK D2 + D4 (UniXNU-caihong 9977d5de package/PadDpuScanout.inc:819-868 and :894-928, BSD-2-Clause-Patent; sheng's
 * GopFramebuffer takes the flush bits alone, as ours did). The two DSI links' interfaces INTF_1 / INTF_2 (MDSS +0x18e000 /
 * +0x18f000, FRAME_COUNT +0x0ac: linux a2e1ea44d3c3 dpu_hw_intf.c:17-50, catalog/dpu_13_0_kaanapali.h:399-409, facts) are read
 * through d.mdss, one 32-bit ldr each; nothing is written.
 *   icegop_latch2=1 (default 0): a flip is latched when the flush bits are clear AND the frame counter of each link that moves
 *     has moved since the flip was written (the frame with the new addresses went out on both links). Links whose counter
 *     does not move in 25 ms at the start are left out; none moving: off, one line.
 *   D4 cadence (read only, always with a direct flip): at each latch, the counter's step since the last latch: 1 (the next
 *     refresh), 0 (the same refresh) or 2+ (refreshes skipped), and the longest run of steps of 1; a line every 4096 latches.
 */
static struct {
	uint32_t mask, f0[INTF_COUNT];
	bool on, probed;
	uint32_t last, n, step1, step0, skip, run, run_max;
	bool have_last;
} l2;

/*
 * The Gunyah MMIO rule: one plain 32-bit ldr, no writeback. The C read let the compiler fold the INTF address step into a
 * pre-indexed "ldr w, [x, #0xac]!" inside hakios_iceland_dpu_flip (seen in d4fa8bd's disassembly), so this read is the
 * inline-asm form of the ADSP accessors (STAB C-S4, the 965d813d / gic_v3_irq.c form).
 */
static inline uint32_t
l2_frames(unsigned i)
{
	const vm_offset_t a = d.mdss + INTF1_OFF + i * INTF_STEP + INTF_FRAMES;
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static void
l2_setup(void)
{
	extern int hakios_chk_word(const char *name, unsigned int bit);   /* pexpert/arm/pe_builtin_args.c */
	uint32_t f0[INTF_COUNT];

	if (l2.probed) {
		return;
	}
	l2.probed = true;
	if (!hakios_chk_word("icegop_latch2", 0x8) || !d.live) {
		return;
	}
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		f0[i] = l2_frames(i);
	}
	IOSleep(25);
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		const uint32_t f1 = l2_frames(i);

		if (f1 != f0[i] && f1 != 0xffffffffu) {
			l2.mask |= 1u << i;
		}
	}
	l2.on = l2.mask != 0;
	printf("icedpu: icegop_latch2=1: links moving %#x: %s\n", l2.mask, l2.on ? "a latch waits for each one's next frame" :
	    "none: off (the flush bits alone)");
}

bool hakios_iceland_dpu_latch2_on(void);
bool hakios_iceland_dpu_latched2(void);

bool
hakios_iceland_dpu_latch2_on(void)
{
	return l2.on;
}

bool
hakios_iceland_dpu_latched2(void)
{
	if (!hakios_iceland_dpu_flushed()) {
		return false;
	}
	for (unsigned i = 0; l2.on && d.live && i < INTF_COUNT; i++) {
		if ((l2.mask & (1u << i)) && l2_frames(i) == l2.f0[i]) {
			return false;
		}
	}
	return true;
}

static void
l2_flip(void)
{
	for (unsigned i = 0; l2.on && i < INTF_COUNT; i++) {
		l2.f0[i] = l2_frames(i);
	}
}

static void
cadence(void)
{
	const uint32_t f = l2_frames(rr.ok && rr.frames ? 1 : 0), step = f - l2.last;

	if (l2.have_last) {
		if (step == 1) {
			l2.step1++;
			if (++l2.run > l2.run_max) {
				l2.run_max = l2.run;
			}
		} else {
			l2.run = 0;
			if (step == 0) {
				l2.step0++;
			} else {
				l2.skip++;
			}
		}
	}
	l2.have_last = true;
	l2.last = f;
	if ((++l2.n & 4095) == 0) {
		printf("icedpu: cadence: latches %u: next refresh %u, same %u, skipped %u; longest run %u\n", l2.n, l2.step1,
		    l2.step0, l2.skip, l2.run_max);
	}
}

/* NativeLegacyDisplay's latch (the flush bits cleared, or 50 ms passed: LATCHED false) of swap ID after US */
void
hakios_iceland_dpu_trace_latch(uint64_t id, bool latched, uint32_t us)
{
	struct dtr *t = d.live ? dtr_get() : NULL;
	uint32_t cur[4], frame = 0;

	if (d.live && latched) {
		cadence();              /* CHK D4 */
	}

	if (t == NULL || !t->on || !t->have_flip) {
		return;
	}
	t->latches++;
	t->lat_sum += us;
	if (us > t->lat_max) {
		t->lat_max = us;
	}
	for (unsigned p = 0; p < 4; p++) {
		cur[p] = rd(d.mdss, rec0[p] + REC_CURRENT);
	}
	const uint32_t top = rd(d.mdss, TOP_INTR_STATUS);
	if (rr.ok) {
		frame = rd(rr.intf, rr.frames + INTF_FRAMES);
		const uint32_t delta = frame - t->flip_frame;

		if (delta > 5000u) {
			t->n_counter++;
			dtr_anomaly(t, "counter", frame, cur, top);
		} else if (delta > 1 && latched) {
			t->n_late++;
			if (t->l_late++ < 20) {
				dtr_anomaly(t, "late", frame, cur, top);
			}
		}
	}
	if (id != t->flip_id) {
		/* the latch of another flip than the last one traced (a panel-memory flip came between): no buffer check */
	} else if (latched) {
		const int want = dtr_buffer_of(t->flip_iova);
		bool off = false;

		for (unsigned p = 0; p < 4; p++) {
			off = off || dtr_buffer_of(cur[p]) != want || want < 0;
		}
		if (off) {
			t->n_scan++;
			dtr_anomaly(t, "scanout", frame, cur, top);
		}
	}
	if ((top & ~t->top_last) & TOP_UNDERRUN) {
		t->n_under++;
		dtr_anomaly(t, "underrun", frame, cur, top);
	}
	t->top_last = top;
	if (t->sw_on) {                         /* perf1, icedtr_scanw: the buffer this latch took off the screen, then the new one */
		if (t->sw_cur_n != 0 && latched && id == t->flip_id) {
			const uint32_t c = scanw_changed(t);

			t->sw_checked++;
			t->sw_tot_checked++;
			t->sw_late_s += c;
			t->sw_late_f += c != 0;
			t->sw_tot_late_f += c != 0;
			if (c != 0 && t->sw_lines < 20) {
				t->sw_lines++;
				printf("icedtr: SCANW %llu: swap %llu buf %#llx: %u of %u words changed while it was on the screen (next swap %llu "
				    "latched after %u us); t %llu ms\n", t->sw_tot_late_f, t->sw_cur_id, t->sw_cur_buf >> 12, c, t->sw_cur_n,
				    id, us, dtr_us(t->t0) / 1000);
			}
		}
		if (latched && id == t->flip_id && t->sw_flip_n != 0) {
			t->sw_cur_n = t->sw_flip_n;
			t->sw_cur_buf = t->flip_buf;
			t->sw_cur_id = t->flip_id;
			memcpy(t->sw_cur_pa, t->sw_flip_pa, sizeof(t->sw_cur_pa));
			for (uint32_t i = 0; i < t->sw_cur_n; i++) {
				t->sw_cur_sig[i] = scanw_read(t->sw_cur_pa[i]);
			}
		} else {
			t->sw_cur_n = 0;                /* the panel memory, no samples, or not known to have latched: nothing watched */
		}
	}
	dtr_summary(t);
}

/* a fault in the bank: the pipes back on the panel memory, translation off, the copy from now on */
bool
hakios_iceland_dpu_faulted(void)
{
	if (!d.live) {
		return d.faults != 0;
	}
	const uint32_t fsr = rd(d.cb, 0x58);
	if (!(fsr & FSR_FAULT)) {
		return false;
	}
	d.faults++;
	printf("icedpu: FAULT: FSR %08x FAR %08x%08x FSYNR0 %08x: back to the panel memory and the copy\n", fsr, rd(d.cb, 0x64),
	    rd(d.cb, 0x60), rd(d.cb, 0x68));
	dpo_kill(1);                    /* DP10: DP-out's fetch stops before translation goes off (nothing without icedp_out) */
	(void)pipes_to_panel(true);
	d.live = false;
	native_ufs_dpu_state = 0;
	bank_back(true);
	return true;
}

void hakios_iceland_dpu_vblirq_off(bool quiet);         /* CH2 item 1, below */

/* the run's end (reset-after's thread): the pipes back, then the bank as found, the census */
void
hakios_iceland_dpu_stop(void)
{
	hakios_iceland_dpu_vblirq_off(false);   /* CH2: icedpu_vblirq's enable as found (nothing without the word) */
	dpo_kill(2);                            /* DP10: DP-out off and undone first (nothing without icedp_out) */
	if (!d.live) {
		return;
	}
	const bool taken = pipes_to_panel(true);
	d.live = false;
	native_ufs_dpu_state = 0;
	bank_back(true);
	ufs_census("after the undo", true);
	printf("icedpu: stopped: the pipes on the panel memory (%s), translation off\n", taken ? "latched" : "NOT latched in 50 ms");
}

/* a panic: the pipes back on the panel memory before anything else (the tables stay: no walk changes), so the panic's
 * screen, drawn there, is what the panel shows; loader_return undoes the rest */
void
hakios_iceland_dpu_panic_show(void)
{
	dpo_kill(0);                    /* DP10: INTF_0's timing engine off only */
	if (d.live) {
		(void)pipes_to_panel(false);
	}
}

/* loader_return (interrupts off, no printing): as hakios_iceland_dpu_stop, quietly */
void
hakios_iceland_dpu_quiesce(void)
{
	hakios_iceland_dpu_vblirq_off(true);    /* CH2: as hakios_iceland_dpu_stop, quietly */
	dpo_kill(1);                            /* DP10: as hakios_iceland_dpu_stop (quiet: interrupts off, no lock) */
	if (!d.live) {
		return;
	}
	(void)pipes_to_panel(true);
	d.live = false;
	native_ufs_dpu_state = 0;
	bank_back(false);
}
/*
 * GAINS-LD D1, boot-arg icedpu_ssip (default 0: nothing here runs, not even a read): kaanapali's MDP SS IP branch clock.
 * DISPCC 0x09ba2000 + 0x8030 is disp_cc_mdss_mdp_ss_ip_clk, enable bit 0, CLK_OFF bit 31, a voted branch fed by the MDP
 * clock source (linux 9045ca65 drivers/clk/qcom/dispcc-kaanapali.c:1611-1627); the DPU's sixth clock, "ssip"
 * (arch/arm64/boot/dts/qcom/kaanapali.dtsi:4609-4620, aa74c6af: without it a boot can scan out a correct top band and
 * stale data below). Kaanapali only: on SM8750 DISPCC 0x0af00000 + 0x8030 is the VSYNC clock (hakios_dada_dpu.c), so the
 * offset is spelled out here as an absolute kaanapali address and shared with nothing.
 * The DISPCC registers sit behind GCC_DISP_AHB_CLK, GCC 0x100000 + 0x27004 (gcc-kaanapali.c:3463, the critical list:
 * Linux only sets its enable bit). It counts as on as piano's DpuAhbVote.h / DpuSurvey.h:102 rule has it: CLK_OFF clear, or
 * enable (bit 0) and hardware gating (bit 1) both set (CLK_OFF then only says idle). Anything else: DISPCC is not read
 * (a read behind a stopped AHB clock never completes: hakios_dada_dpu.c's runs scan1/scan2). Neither sheng (DisplayTimingProbe.cpp:7: the display block
 * is only read while the boot loader keeps its clocks on) nor piano (SM8750, no SS IP branch) touches this clock.
 *   1  read GCC_DISP_AHB and, only when that branch is on (the rule above), the SS IP CBCR; log them: no write
 *   2  as 1; if GCC's enable is clear, set it first (one read-modify-write, read back, <= 100 us for the rule above); then, if the SS IP enable is
 *      clear, set bit 0 (one read-modify-write, read back) and wait <= 100 us for CLK_OFF to clear; log the result.
 *      Left on (as Linux leaves it while the DPU runs).
 * Only on the Pad's panel as the boot loader leaves it; QEMU's virt (psci_smp_hvc) never maps these addresses.
 * Every access: one 32-bit ldr / str (rd / wr above), a write read back.
 */
#define KA_GCC_DISP_AHB_CBCR    0x00127004ull           /* kaanapali GCC 0x100000 + 0x27004 */
#define KA_DISPCC_SSIP_CBCR     0x09baa030ull           /* kaanapali DISPCC 0x09ba2000 + 0x8030 (MDP_SS_IP) */
#define KA_CBCR_OFF             (1u << 31)
#define KA_AHB_ON(v)            (!((v) & KA_CBCR_OFF) || ((v) & 3u) == 3u)

void hakios_iceland_dpu_ssip(void);

void
hakios_iceland_dpu_ssip(void)
{
	static bool once;
	uint32_t mode = 0, ahb, was, now = 0;
	vm_offset_t gcc, cc = 0;
	PE_Video video;
	unsigned us = 0;

	if (once || !PE_parse_boot_argn("icedpu_ssip", &mode, sizeof(mode)) || mode == 0) {
		return;
	}
	once = true;
	bzero(&video, sizeof(video));
	if (mode > 2 || psci_smp_hvc != 0 || PE_current_console(&video) != 0 || video.v_baseAddr != 0xfc800000ul ||
	    video.v_width != 3392 || video.v_height != 2400) {
		printf("icedpu_ssip=%u: %s: nothing read\n", mode, mode > 2 ? "not 1 or 2" : psci_smp_hvc ? "QEMU" : "not the Pad's panel");
		return;
	}
	gcc = ml_io_map_unmappable((vm_offset_t)(KA_GCC_DISP_AHB_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO);
	if (gcc == 0 || (cc = ml_io_map_unmappable((vm_offset_t)(KA_DISPCC_SSIP_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO)) == 0) {
		printf("icedpu_ssip=%u: not mapped\n", mode);
		goto out;
	}
	ahb = rd(gcc, KA_GCC_DISP_AHB_CBCR & 0xfff);
	if (!(ahb & 1) && mode == 2) {
		wr(gcc, KA_GCC_DISP_AHB_CBCR & 0xfff, ahb | 1);
		for (now = rd(gcc, KA_GCC_DISP_AHB_CBCR & 0xfff); !KA_AHB_ON(now) && us < 100; us += 5) {
			delay(5);
			now = rd(gcc, KA_GCC_DISP_AHB_CBCR & 0xfff);
		}
		printf("icedpu_ssip=2: gcc_disp_ahb %08x > %08x = %08x (%u us)\n", ahb, ahb | 1, now, us);
		ahb = now;
		us = 0;
	}
	if (!KA_AHB_ON(ahb)) {
		printf("icedpu_ssip=%u: gcc_disp_ahb %08x: not on (enable %u, hw gating %u, CLK_OFF %u): DISPCC not read\n", mode, ahb,
		    ahb & 1, (ahb >> 1) & 1, ahb >> 31);
		goto out;
	}
	was = rd(cc, KA_DISPCC_SSIP_CBCR & 0xfff);
	if (mode == 2 && !(was & 1)) {
		wr(cc, KA_DISPCC_SSIP_CBCR & 0xfff, was | 1);
		for (now = rd(cc, KA_DISPCC_SSIP_CBCR & 0xfff); (now & KA_CBCR_OFF) && us < 100; us += 5) {
			delay(5);
			now = rd(cc, KA_DISPCC_SSIP_CBCR & 0xfff);
		}
		printf("icedpu_ssip=2: gcc_disp_ahb %08x; mdss_mdp_ss_ip %08x > %08x = %08x: CLK_OFF %s %u us\n", ahb, was, was | 1, now,
		    (now & KA_CBCR_OFF) ? "STILL SET after" : "clear within", us);
	} else {
		printf("icedpu_ssip=%u: gcc_disp_ahb %08x; mdss_mdp_ss_ip %08x (enable %u, CLK_OFF %u)%s\n", mode, ahb, was, was & 1,
		    was >> 31, mode == 2 ? ": already enabled, not written" : ": read only");
	}
out:
	if (cc) {
		ml_io_unmap(cc, 0x1000);
	}
	if (gcc) {
		ml_io_unmap(gcc, 0x1000);
	}
}

/*
 * CH2 item 1 (30 Nov, owner "Go for 1, 2, 3"), boot-arg icedpu_vblirq (default 0: nothing here runs, not even a read): the
 * display's own vblank interrupt instead of a timer that drifts against the panel (NativeLegacyDisplay.cpp's refresh tick).
 * The way: UniXNU-caihong 9977d5de package/PadDpuVblank.inc:47-172 (SM8650: SPI 83, the left INTF's vsync bit 27 of the MDP
 * top's interrupt, one-shot arming, an unhandled summary masks the line) and Thxsry/unixnu-elden e46c7d4
 * drivers/backlight-lcd/NativeLegacyDisplay.cpp:1836-2040 (SM8750: the same, a timer fallback after 64 spurious), both
 * BSD-2-Clause-Patent; sheng has no DPU interrupt (its DisplayTimingProbe only reads). SM8850's facts (linux a2e1ea44d3c3,
 * GPL: facts only): kaanapali.dtsi:4566-4606 MDSS 0x9800000 with GIC SPI 83 level high (INTID 115), the MDP (0x9801000) its
 * summary's hwirq 0, DSI0 / DSI1 4 / 5; msm_mdss.c:103 the summary at MDSS + 0x10; dpu_hw_interrupts.c:212-219 with
 * dpu_hwio.h:14-16, DPU 13's MDP_SSPP_TOP0_INTR: EN MDP + 0x10, STATUS + 0x14, CLEAR + 0x18, INTR2_EN + 0x08;
 * catalog/dpu_13_0_kaanapali.h:399-414 INTF_1 (MDP + 0x18e000 = MDSS + 0x18f000, the interface that runs this panel, the
 * refresh lock's "intf2") vsync bit 27, underrun 26; INTF_2 vsync 29, underrun 28. On the tablet (icedtr's start line, runs
 * chgaf / chgb1f / gpu3s) TOP STATUS reads 0x28000500: both vsync bits latched, no underrun.
 *   1  log only: the summary, TOP EN / STATUS and INTR2_EN read and said; TOP EN set to INTF_1's vsync alone (the value found
 *      kept for the undo); SPI 115 attached. Each interrupt: the edge's time and INTF_1's frame counter (the spread per
 *      refresh, missed refreshes), underrun bits seen with it; each display tick measured against the last edge. A line every
 *      10 s for a minute, then every 60 s. The present path is unchanged.
 *   2  acting: as 1, but one-shot (armed by each tick: no interrupt while the tick is stopped), and the callback wakes
 *      NativeLegacyDisplay's work loop: its refresh tick and the direct path's latch check run at the vblank, the timer
 *      is only a backup.
 * Both: 64 interrupts in a row without a new vsync (no vsync bit: another block holds the shared line; or the bit again on
 * a frame INTF_1's counter says was taken: a status that does not clear) mask SPI 115, turn our enable off, and the timer
 * goes on alone ("FELL BACK"). Refused before any write: QEMU (psci_smp_hvc), another panel, the summary
 * not 0 once our enable is the only one (the line is someone else's). Written: TOP INTR_EN (restored at the run's end and in
 * loader_return) and TOP INTR_CLEAR (bits 26-28 only). Every access one 32-bit ldr / str (inline asm, gic_v3_irq.c's form).
 */
#define VB_SUMMARY      0x10u
#define VB_EN           0x1010u
#define VB_ST           0x1014u
#define VB_CLR          0x1018u
#define VB_EN2          0x1008u
#define VB_FRAMES       0x0acu                  /* in the INTF_1 page (MDSS + 0x18f000) */
#define VB_VSYNC        (1u << 27)
#define VB_UNDER        (1u << 26 | 1u << 28)
#define VB_INTID        115u                    /* GIC SPI 83 */

extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_detach(uint32_t intid);
extern uint64_t mach_continuous_time(void);

uint32_t hakios_iceland_dpu_vblirq_start(void (*cb)(void *), void *ctx);
bool hakios_iceland_dpu_vblirq_arm(void);
void hakios_iceland_dpu_vblirq_tick(bool from_irq);

static struct {
	vm_offset_t m, intf;            /* MDSS's first two pages (summary, MDP top); INTF_1's page */
	uint32_t mode, found;           /* the word (0: off); TOP EN as found */
	volatile uint32_t on, failed, seq;
	void (*cb)(void *);
	void *ctx;
	volatile uint32_t irqs, frames, spur, streak, under, timer, last_frame;
	volatile uint64_t edge, cont;   /* the last vsync edge: absolute and continuous time */
	uint32_t dmin, dmax, pmin, pmax, lines;
	uint64_t dsum, w_at;            /* this window: the edges' spread per refresh (us), the ticks after an edge (us) */
	uint64_t half;                  /* 4 ms in absolute time: less between two edges of one frame is not a new edge */
	uint32_t w_irqs, w_frames, w_spur, w_under, w_timer;
} vb;

static inline uint32_t
vb_rd(vm_offset_t b, uint32_t o)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (b + o) : "memory");
	return v;
}

static inline void
vb_wr(uint32_t o, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (vb.m + o) : "memory");
	__asm__ volatile ("dsb sy" ::: "memory");
}

static uint32_t
vb_us(uint64_t abs)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(abs, &ns);
	return ns / 1000 > UINT32_MAX ? UINT32_MAX : (uint32_t)(ns / 1000);
}

/* SPI 115, interrupt context: O(1), no lock, no print */
static void
vb_irq(__unused void *context, __unused uint32_t intid)
{
	const uint32_t st = vb_rd(vb.m, VB_ST);
	const bool bit = (st & VB_VSYNC) != 0 && vb.on;
	const uint32_t f = bit ? vb_rd(vb.intf, VB_FRAMES) : vb.last_frame, df = f - vb.last_frame;
	const uint64_t now = bit ? mach_absolute_time() : 0, prev = vb.edge;

	/*
	 * A vsync of a frame already taken (INTF_1's frame counter has not moved) less than half a 120 Hz refresh after the
	 * last edge is no new edge: a status bit that does not clear would otherwise hold this processor in the handler for
	 * good. It counts as spurious (the fallback below). (The time keeps an edge whose counter moves a little late.)
	 */
	const bool fresh = bit && (df != 0 || prev == 0 || now - prev >= vb.half);
	if (bit && !fresh) {
		vb_wr(VB_CLR, st & (VB_VSYNC | VB_UNDER));
	}
	if (fresh) {
		if (vb.mode == 2) {
			vb.on = 0;
			vb_wr(VB_EN, 0);        /* one-shot: the next tick arms it again */
		}
		vb_wr(VB_CLR, st & (VB_VSYNC | VB_UNDER));
		vb.under += (st & VB_UNDER) != 0;
		if (prev != 0 && df >= 1 && df <= 8) {
			const uint32_t us = vb_us(now - prev) / df;

			vb.dmin = vb.dmin == 0 || us < vb.dmin ? us : vb.dmin;
			vb.dmax = us > vb.dmax ? us : vb.dmax;
			vb.dsum += (uint64_t)us * df;
			vb.frames += df;
		}
		vb.last_frame = f;
		/*
		 * The edge's times for hakios_iceland_dpu_vblirq_tick() on another processor, as a sequence lock (NXB, B-5:
		 * Thxsry/unixnu-elden 3ff4b89 NativeLegacyDisplay.cpp:2094-2100, BSD-2-Clause-Patent; the ordering only). Plain
		 * volatile stores keep the compiler's order, not the processor's: the odd count is made visible before the
		 * times (release fence, dmb ish) and the times before the even count (release store).
		 */
		__atomic_store_n(&vb.seq, vb.seq + 1, __ATOMIC_RELAXED);
		__atomic_thread_fence(__ATOMIC_RELEASE);
		__atomic_store_n(&vb.edge, now, __ATOMIC_RELAXED);
		__atomic_store_n(&vb.cont, mach_continuous_time(), __ATOMIC_RELAXED);
		__atomic_store_n(&vb.seq, vb.seq + 1, __ATOMIC_RELEASE);
		vb.irqs++;
		vb.streak = 0;
		if (vb.mode == 2 && vb.cb != NULL) {
			vb.cb(vb.ctx);
		}
		return;
	}
	vb.spur++;
	if (++vb.streak >= 64 && !vb.failed) {
		vb.on = 0;
		vb_wr(VB_EN, 0);
		gic_v3_spi_mask(VB_INTID);
		vb.failed = 1;
		if (vb.cb != NULL) {
			vb.cb(vb.ctx);          /* the display's work loop takes the timer back */
		}
	}
}

/* NativeLegacyDisplay's startVsync (thread context, once): 0 off / refused, else the mode that runs */
uint32_t
hakios_iceland_dpu_vblirq_start(void (*cb)(void *), void *ctx)
{
	uint32_t mode = 0, sum = 0, en = 0, st = 0, en2 = 0, now = 0;
	const char *why = "on";
	PE_Video video;

	if (vb.m != 0 || !PE_parse_boot_argn("icedpu_vblirq", &mode, sizeof(mode)) || mode == 0) {
		return 0;
	}
	mode = mode == 2 && cb != NULL ? 2 : 1;
	bzero(&video, sizeof(video));
	if (psci_smp_hvc != 0 || PE_current_console(&video) != 0 || video.v_baseAddr != 0xfc800000ul || video.v_width != 3392 ||
	    video.v_height != 2400) {
		why = "not here: off";
		goto say;
	}
	vb.m = ml_io_map_unmappable((vm_offset_t)MDSS_PA, 0x2000, VM_WIMG_IO);
	vb.intf = ml_io_map_unmappable((vm_offset_t)(MDSS_PA + 0x18f000), 0x1000, VM_WIMG_IO);
	if (vb.m == 0 || vb.intf == 0) {
		why = "not mapped: off";
		goto say;
	}
	sum = vb_rd(vb.m, VB_SUMMARY);
	en = vb.found = vb_rd(vb.m, VB_EN);
	st = vb_rd(vb.m, VB_ST);
	en2 = vb_rd(vb.m, VB_EN2);
	vb.mode = mode;
	vb.cb = mode == 2 ? cb : NULL;
	vb.ctx = ctx;
	nanoseconds_to_absolutetime(4000000ull, &vb.half);
	vb.last_frame = vb_rd(vb.intf, VB_FRAMES);
	vb_wr(VB_EN, 0);
	vb_wr(VB_CLR, VB_VSYNC | VB_UNDER);
	if (vb_rd(vb.m, VB_SUMMARY) != 0) {     /* with our enables off, a summary bit is someone else's */
		vb_wr(VB_EN, vb.found);
		vb.mode = 0;
		why = "busy: off";
	} else if (gic_v3_spi_attach(VB_INTID, false, vb_irq, NULL) != KERN_SUCCESS) {
		vb_wr(VB_EN, vb.found);
		vb.mode = 0;
		why = "no SPI: off";
	} else if (mode == 1) {
		vb.on = 1;
		vb_wr(VB_EN, VB_VSYNC);
	}
	now = vb_rd(vb.m, VB_EN);
say:
	printf("icedpu: vblirq=%u: mdss %x en %x st %x en2 %x -> en %x: %s\n", mode, sum, en, st, en2, now, why);
	return vb.mode;
}

/* mode 2, the display's work loop: the next vsync edge wakes it; false: the timer (failed, or not mode 2) */
bool
hakios_iceland_dpu_vblirq_arm(void)
{
	if (vb.mode != 2 || vb.failed) {
		return false;
	}
	if (!vb.on) {
		vb_wr(VB_CLR, VB_VSYNC);        /* an edge from before the arming is not this one */
		vb.on = 1;
		vb_wr(VB_EN, VB_VSYNC);
	}
	return true;
}

/* each refresh tick of the display (the work loop): the timer's against the last edge, and the window's line */
void
hakios_iceland_dpu_vblirq_tick(bool from_irq)
{
	if (vb.mode == 0) {
		return;
	}
	const uint64_t now = mach_absolute_time();
	if (!from_irq) {
		/* the reader's half (NXB, elden 3ff4b89 :2147-2176): count (acquire), time, acquire fence, count again */
		const uint32_t s = __atomic_load_n(&vb.seq, __ATOMIC_ACQUIRE);
		const uint64_t e = __atomic_load_n(&vb.edge, __ATOMIC_RELAXED);

		__atomic_thread_fence(__ATOMIC_ACQUIRE);
		vb.timer++;
		if (e != 0 && (s & 1) == 0 && s == __atomic_load_n(&vb.seq, __ATOMIC_RELAXED) && now > e) {
			const uint32_t us = vb_us(now - e);

			vb.pmin = vb.pmin == 0 || us < vb.pmin ? us : vb.pmin;
			vb.pmax = us > vb.pmax ? us : vb.pmax;
		}
	}
	if (vb.w_at == 0) {
		vb.w_at = now;
		return;
	}
	const uint32_t w = vb_us(now - vb.w_at) / 1000000;
	if (w < (vb.lines < 6 ? 10u : 60u)) {
		return;
	}
	const uint32_t frames = vb.frames - vb.w_frames;
	icequiet_stat(printf, "icedpu: vblirq %u s: irq %u frames %u spur %u under %u timer %u; dt %u-%u (%u) us; tick %u-%u us after%s\n", w,
	    vb.irqs - vb.w_irqs, frames, vb.spur - vb.w_spur, vb.under - vb.w_under, vb.timer - vb.w_timer, vb.dmin, vb.dmax,
	    frames ? (uint32_t)(vb.dsum / frames) : 0, vb.pmin, vb.pmax, vb.failed ? ": FELL BACK to the timer" : "");
	vb.lines++;
	vb.w_at = now;
	vb.w_irqs = vb.irqs;
	vb.w_frames = vb.frames;
	vb.w_spur = vb.spur;
	vb.w_under = vb.under;
	vb.w_timer = vb.timer;
	vb.dmin = vb.dmax = vb.pmin = vb.pmax = 0;
	vb.dsum = 0;
}

/* the run's end / loader_return: our enable off, TOP EN as found, the line masked (gic_v3_irq_quiesce masks it too) */
void
hakios_iceland_dpu_vblirq_off(bool quiet)
{
	if (vb.mode == 0 || vb.m == 0) {
		return;
	}
	vb.on = 0;
	vb.cb = NULL;
	gic_v3_spi_mask(VB_INTID);
	vb_wr(VB_EN, vb.found);
	vb_wr(VB_CLR, VB_VSYNC | VB_UNDER);
	vb.mode = 0;
	if (!quiet) {
		gic_v3_spi_detach(VB_INTID);    /* (thread context: waits for a handler still running elsewhere) */
		printf("icedpu: vblirq: off, en %x (as found)\n", vb_rd(vb.m, VB_EN));
	}
}
/*
 * DP10 (01 Dec), boot-arg icedp_out=<bits> (default 0 / absent: nothing below runs, not even a read, and the bank's tables keep
 * their layout): DP-out's DPU half, a framebuffer in RAM scanned out on INTF_0 (the DisplayPort controller DP_0) by a pipeline
 * the panel never uses. bit 0: the macOS second display (NativeLegacyDisplay's icedpfake=4 instance, made by
 * NativeGopDisplayProbe.cpp for this bit); bit 1: the self-test pattern (colour bars, a grey ramp, a white frame; no WindowServer),
 * alone for good (=2), or for 10 s before the desktop (=3). icedp_out_pipe=0..3 (DMA0..3, default 0), icedp_out_lm=4..7 (default 4).
 *
 * The pipeline (linux a2e1ea44d3c3 drivers/gpu/drm/msm/disp/dpu1, GPL: facts only; the kaanapali catalog is GPL-2.0-only OR
 * BSD-2-Clause, (c) Qualcomm Technologies, Inc., its offsets used under BSD-2-Clause): block bases are the catalog's + 0x1000
 * (the MDP sits at MDSS + 0x1000: CTL_0 0x1f000 + 0x18 = 0x20018, the panel's flush above).
 *   SSPP DMA0..3   catalog/dpu_13_0_kaanapali.h:85-112 (0x97000 + n x 0x9000, xin 1/5/9/13), REC0 at +0x1000 (dpu_hw_catalog.c:306-314);
 *                  REC registers dpu_hw_sspp_v13.c:43-110, CMN :14-40; the format word of XRGB8888 (mdp_format.c:107-124,374-376
 *                  -> dpu_hw_sspp.c:291-371): 0x000236ff, unpack 0x03020001, op mode PE_OVERRIDE; the CMN QoS words and REC0's CDP
 *                  word copied from the panel's VIG0 (as the boot loader set them)
 *   LM_4..7        catalog :164-191 (0x123000 + ...), v12+ blend registers dpu_hw_lm.c:31-42 (stage 0 at +0x40, sm8750_lm_sblk
 *                  dpu_hw_catalog.c:395-402), the source select :231-283 (DMA = type 0), opaque blend op 0x100 (dpu_crtc.c:360,
 *                  dpu_hw_mdss.h:44-59), constant alpha v12 :150-169; PINGPONG_4..7 have no registers (catalog :240-262, len 0)
 *   CTL_1          catalog :33-37 (0x20000); dpu_hw_ctl.c:15-63 (TOP, FLUSH, INTF/FETCH_PIPE/PIPE/LAYER_ACTIVE), the flush bits
 *                  :190-301 (DMA0 11, DMA1 12, DMA2 24, DMA3 25; LM_4 10, LM_5 20, LM_6 21, LM_7 27; CTL 17; INTF 31 + INTF_FLUSH
 *                  bit 0), intf_cfg_v1 :571-625 (TOP = group 0xf << 28, video mode); NO CTL_START (dpu_encoder.c:3607-3619: on DPU
 *                  13 a CTL_START keeps a video flush from latching)
 *   INTF_0         catalog :389-397 (0x18d000, INTF_DP, prog fetch 24 lines, underrun TOP bit 24, vsync 25); the timing engine
 *                  dpu_hw_intf.c:103-273 with the DP adjustment :210-224, INTF_MUX :321-337 (the PINGPONG index),
 *                  dpu_encoder_phys_vid.c:44-142 (wide bus: porches to the back, horizontal halved), :176-255 (prog fetch),
 *                  :492-549 + :718-735 (flush, then the timing engine on), :634-716 + dpu_encoder.c:3518-3620 (teardown)
 * Its vblank: INTF_0's vsync is TOP bit 25 on the panel's SPI 115, whose handler (icedpu_vblirq=2, on the line) masks the line
 * after 64 interrupts without INTF_1's bit: so no interrupt here; INTF_0's FRAME_COUNT (+0x0ac) is polled. The second display
 * keeps its own 60 Hz tick (NativeLegacyDisplay's fake path).
 * Memory: two 32 MiB halves of a window after the four direct slots (DPO_IOVA), in the display bank's own tables (dpu-direct=1
 * live is required: the bank translates nothing otherwise, and RAM is above 4 GiB), read-only leaves. One layer mixer: at most
 * 2560 pixels a line (DEFAULT_DPU_OUTPUT_LINE_WIDTH); wider needs LM_4 + LM_5 + MERGE_3D_2 (not here).
 * Written (each logged with the value before and the read-back, journalled, restored in reverse at the undo): the DMA pipe's
 * REC0 / CMN words above, the layer mixer's, INTF_0's timing words and MUX, CTL_1's TOP and ACTIVE words; triggers: CTL_1
 * FLUSH / INTF_FLUSH, INTF_0 TIMING_ENGINE_EN, TOP INTR_CLEAR bit 24 only (INTF_0's underrun, write-one-to-clear); the
 * window's level-3 entries and the bank's TLBIALL. Refused before any write: QEMU (only icedp_out_fake's dry run), no
 * translating bank, a CTL claiming INTF_0 / the LM / the pipe, CTL_1 not idle, INTF_0's timing engine on, a mode wider than
 * 2560 or over 32 MiB. The panel's words (CTL0, LM0-3, INTF_1/2) are read before and after: "(unchanged)" or "(CHANGED)".
 * Undone on: link down or changed (DP9's seq), a bank fault (hakios_iceland_dpu_faulted, before translation goes off), the
 * run's end, loader_return; a panic stops INTF_0 only.
 */
#include <kern/thread.h>
#include <kern/locks.h>
#include "hakios_iceland_dp_link.h"

#define DPO_TOP_STATUS  0x1014u
#define DPO_TOP_CLEAR   0x1018u
#define DPO_UNDER       (1u << 24)
#define DPO_CTL(n)      (0x20000u + (n) * 0x1000u)
#define DPO_DMA(n)      (0x98000u + (n) * 0x9000u)
#define DPO_LM(n)       (0x104000u + (n) * 0x8000u)
#define DPO_INTF0       0x18e000u
#define DPO_VIG0        0x2c000u
#define DPO_MAXW        2560u
#define DPO_J           112
#define DPO_PAGES       8192u

typedef int (*dpo_prep_t)(void *ctx, const struct hakios_dp_link *l, uint64_t *pages, uint32_t max, uint32_t *count);
typedef void (*dpo_plug_t)(void *ctx, int on);
uint32_t hakios_iceland_dpout_max_width(void);
void hakios_iceland_dpout_start(void);
int hakios_iceland_dpout_register(void *ctx, dpo_prep_t prep, dpo_plug_t plug);
int hakios_iceland_dpout_set_mode(uint32_t index);

static const uint8_t dpo_dma_flush[4] = { 11, 12, 24, 25 };
static const uint8_t dpo_lm_flush[8] = { 6, 7, 8, 9, 10, 20, 21, 27 };

static struct dpo {
	uint32_t bits, pipe, lm, fake;
	bool dry, tested;
	lck_mtx_t *mtx;
	struct hakios_dp_link l, n;     /* the link the hardware runs; the latest ask */
	volatile uint32_t hw, killed, plugged;
	uint32_t seq, failed_seq, half, last_frame, under;
	uint64_t on_at, test_until, say_at;
	uint32_t jn, jo[DPO_J], jv[DPO_J];      /* the journal: register, value as found */
	vm_offset_t tva;                /* the self-test pattern */
	vm_size_t tsize;
	uint64_t *pages;
	uint32_t census[13];
	void *ctx;                      /* the second display */
	dpo_prep_t prep;
	dpo_plug_t plug;
} *dpo;

/* DPO-TIMING-BEGIN (host-tested: runs/dp10/test) */
struct dpo_t {
	uint32_t hsync, vper, vpw, dhctl, dvs, dve, avs, ave, pol, cfg2, ddhctl, fetch;
};
static void
dpo_timing(const struct hakios_dp_mode *m, uint32_t wide, struct dpo_t *t)
{
	uint32_t w = m->hdisplay, hfp = m->hfp, hsw = m->hsync, hbp = m->hbp;
	uint32_t h = m->vdisplay, vfp = m->vfp, vsw = m->vsync, vbp = m->vbp;

	if (wide) {                     /* dpu_encoder_phys_vid.c:106-123 */
		hbp += hfp;
		hfp = 0;
		vbp += vfp;
		vfp = 0;
		w >>= 1;
		hbp >>= 1;
		hsw >>= 1;
	}
	const uint32_t hper = hsw + hbp + w + hfp, vper = vsw + vbp + h + vfp, hs = hbp + hsw;
	const uint32_t dvs = (vsw + vbp) * hper + hsw + hbp;   /* dpu_hw_intf.c:133-136, + the DP adjustment :212-213 */
	const uint32_t dve = (vper - vfp) * hper - 1 - hfp;

	t->hsync = hper << 16 | hsw;
	t->vper = vper * hper;
	t->vpw = vsw * hper;
	t->dhctl = (hs + w - 1) << 16 | hs;     /* DP: DISPLAY_HCTL = ACTIVE_HCTL (:215-221) */
	t->dvs = t->avs = dvs;
	t->dve = dve;
	t->ave = dvs + h * hper - 1;
	t->pol = (uint32_t)m->vsync_neg << 1 | m->hsync_neg;
	t->cfg2 = 1u << 4 | (wide ? 1u : 0u);   /* DATA_HCTL_EN, DATABUS_WIDEN */
	t->ddhctl = (hs + w - 1) << 16 | hs;
	t->fetch = 0;                   /* programmable fetch: INTF_0's worst case is 24 lines */
	if (vbp + vsw < 24) {
		const uint32_t need = 24 - (vbp + vsw), lines = vfp < need ? vfp : need;

		t->fetch = lines ? (vper - lines) * hper + 1 : 0;
	}
}
/* DPO-TIMING-END */

static uint32_t
dpo_flush_bits(void)
{
	return 1u << dpo_dma_flush[dpo->pipe] | 1u << dpo_lm_flush[dpo->lm] | 1u << 17 | 1u << 31;
}

/* a set-up write: journalled (the first value seen kept), logged with the value before and the read-back */
static void
dpo_w(uint32_t off, uint32_t v)
{
	struct dpo *o = dpo;
	const uint32_t was = rd(d.mdss, off);
	uint32_t i;

	for (i = 0; i < o->jn && o->jo[i] != off; i++) {
	}
	if (i == o->jn) {
		if (o->jn == DPO_J) {
			printf("icedpo: journal full: %05x not written\n", off);
			return;
		}
		o->jo[i] = off;
		o->jv[i] = was;
		o->jn++;
	}
	wr(d.mdss, off, v);
	printf("icedpo: %05x %08x > %08x = %08x\n", off, was, v, rd(d.mdss, off));
}

/* the journal in reverse, then CTL_1's flush (INTF_0's timing engine is already off: the caller) */
static void
dpo_undo(bool say)
{
	struct dpo *o = dpo;
	uint32_t bad = 0, n = o->jn;

	for (uint32_t i = o->jn; i-- > 0;) {
		wr(d.mdss, o->jo[i], o->jv[i]);
		if (rd(d.mdss, o->jo[i]) != o->jv[i]) {
			bad++;
			if (say) {
				printf("icedpo: undo %05x > %08x = %08x\n", o->jo[i], o->jv[i], rd(d.mdss, o->jo[i]));
			}
		}
	}
	o->jn = 0;
	wr(d.mdss, DPO_CTL(1) + 0x110, 1);
	wr(d.mdss, DPO_CTL(1) + 0x18, dpo_flush_bits());
	if (say) {
		printf("icedpo: undo: %u words put back as found, %u read back otherwise; ctl1 flushed\n", n, bad);
	}
}

/* COUNT pages into window half HALF (0 / NULL: emptied); its IOVA, or 0 */
static uint32_t
dpo_map(uint32_t half, const uint64_t *pages, uint32_t count)
{
	if (!d.live || d.dp_l3 == 0 || count > DPO_HALF / 0x1000) {
		return 0;
	}
	uint64_t *l3 = table(3 + SLOTS * (SLOT_BYTES >> 21)) + half * (DPO_HALF / 0x1000);
	for (uint32_t i = 0; i < DPO_HALF / 0x1000; i++) {
		l3[i] = i < count ? LEAF(pages[i]) : 0;
	}
	clean((vm_offset_t)l3, DPO_HALF / 0x1000 * 8);
	tlb_all();
	return DPO_IOVA + half * DPO_HALF;
}

/* the panel's words (read only); compared with the first look */
static void
dpo_census(const char *when, bool compare)
{
	static const uint32_t off[13] = { 0x20014, 0x200f4, 0x20130, 0x2012c, 0x200fc, 0x104004, 0x10c004, 0x114004, 0x11c004,
		                          0x18f000, 0x190000, 0x18f25c, 0x19025c };
	uint32_t v[13];
	bool same = true;

	for (uint32_t i = 0; i < 13; i++) {
		v[i] = rd(d.mdss, off[i]);
		same = same && v[i] == dpo->census[i];
	}
	printf("icedpo: panel %s: ctl0 top %08x intf %x layer %x pipe %x fetch %x; lm0-3 %08x %08x %08x %08x; intf1/2 en %x %x mux %x %x%s\n",
	    when, v[0], v[1], v[2], v[3], v[4], v[5], v[6], v[7], v[8], v[9], v[10], v[11], v[12],
	    !compare ? "" : same ? " (unchanged)" : " (CHANGED)");
	if (!compare) {
		memcpy(dpo->census, v, sizeof(v));
	}
}

/* anything else claiming INTF_0, the layer mixer or the pipe: refused (read only) */
static bool
dpo_busy(void)
{
	struct dpo *o = dpo;

	for (uint32_t c = 0; c < 6; c++) {
		const uint32_t b = DPO_CTL(c), intf = rd(d.mdss, b + 0xf4), layer = rd(d.mdss, b + 0x130);
		const uint32_t pipe = rd(d.mdss, b + 0x12c), fetch = rd(d.mdss, b + 0xfc);

		if (intf == ~0u || (intf & 1) || (layer & (1u << o->lm)) || ((pipe | fetch) & (1u << o->pipe)) ||
		    (c == 1 && (intf | layer | pipe | fetch) != 0)) {   /* (ctl1's flush may stay pending after an undo: no claim) */
			printf("icedpo: REFUSED: ctl%u intf %x layer %x pipe %x fetch %x (INTF_0, LM_%u, DMA%u, ctl1 idle)\n", c, intf, layer,
			    pipe, fetch, o->lm, o->pipe);
			return true;
		}
	}
	if (rd(d.mdss, DPO_INTF0) & 1) {
		printf("icedpo: REFUSED: INTF_0's timing engine runs\n");
		return true;
	}
	return false;
}

static void
dpo_free_test(void)
{
	struct dpo *o = dpo;

	if (o->tva) {
		(void)dpo_map(0, NULL, 0);
		kmem_free(kernel_map, o->tva, o->tsize);
		o->tva = 0;
	}
}

/* the self-test frame: 8 colour bars (3/4 of the height), a grey ramp, an 8-pixel white frame; its pages in o->pages */
static uint32_t
dpo_pattern(uint32_t w, uint32_t h)
{
	static const uint32_t bars[8] = { 0xffffffff, 0xffffff00, 0xff00ffff, 0xff00ff00, 0xffff00ff, 0xffff0000, 0xff0000ff, 0xff000000 };
	struct dpo *o = dpo;
	const uint64_t bytes = (uint64_t)w * h * 4;
	uint32_t n = 0;

	o->tsize = round_page((vm_size_t)bytes);
	if (kmem_alloc(kernel_map, &o->tva, o->tsize, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		o->tva = 0;
		return 0;
	}
	uint32_t *px = (uint32_t *)o->tva;
	for (uint32_t y = 0; y < h; y++) {
		for (uint32_t x = 0; x < w; x++) {
			const uint32_t g = x * 255 / (w - 1);

			px[(uint64_t)y * w + x] = (x < 8 || y < 8 || x >= w - 8 || y >= h - 8) ? 0xffffffffu :
			    y < h * 3 / 4 ? bars[x * 8 / w] : 0xff000000u | g << 16 | g << 8 | g;
		}
	}
	clean(o->tva, (vm_size_t)bytes);
	for (uint64_t off = 0; off < bytes && n < DPO_PAGES; off += 0x1000) {
		o->pages[n++] = kvtophys(o->tva + (vm_offset_t)off);
	}
	return n;
}

/* the pipeline on, scanning window half HALF (COUNT pages), for the link's chosen mode; with the lock */
static bool
dpo_start(uint32_t half, uint32_t count)
{
	struct dpo *o = dpo;
	const struct hakios_dp_mode *m = &o->l.modes[o->l.chosen];
	const uint32_t w = m->hdisplay, h = m->vdisplay, size = (uint32_t)h << 16 | w;
	const uint32_t sb = DPO_DMA(o->pipe), r0 = sb + 0x1000, lm = DPO_LM(o->lm), c1 = DPO_CTL(1), in = DPO_INTF0;
	struct dpo_t t;

	if (w > DPO_MAXW || (uint64_t)w * h * 4 > DPO_HALF || m->interlaced || count < (uint64_t)w * h * 4 / 0x1000) {
		printf("icedpo: REFUSED: %ux%u%s (one layer mixer: <= %u wide, <= 32 MiB; %u pages)\n", w, h, m->interlaced ? "i" : "",
		    DPO_MAXW, count);
		return false;
	}
	dpo_timing(m, o->l.wide_bus, &t);
	printf("icedpo: start: %ux%u@%u.%03u, %u kHz%s; DMA%u > LM_%u > PP_%u > INTF_0 on CTL_1; %s at %#x\n", w, h,
	    m->vrefresh_mhz / 1000, m->vrefresh_mhz % 1000, m->pclk_khz, o->l.wide_bus ? " (wide bus)" : "", o->pipe, o->lm, o->lm,
	    half ? "the second display" : "the self-test pattern", DPO_IOVA + half * DPO_HALF);
	if (o->dry) {
		printf("icedpo: QEMU dry run (icedp_out_fake): no DPU written\n");
		o->hw = 1;
		o->half = half;
		return true;
	}
	if (!d.live || d.dp_l3 == 0) {
		printf("icedpo: REFUSED: the display bank does not translate (dpu-direct=1 live, icedp_out at its start)\n");
		return false;
	}
	if (dpo_busy()) {
		return false;
	}
	dpo_census("before", false);
	printf("icedpo: as found: ctl1 top %08x flush %08x; intf0 cfg %08x mux %08x frames %u; dma rec0 fmt %08x size %08x addr %08x; lm op "
	    "%08x out %08x bg %08x; vig0 rec0 fmt %08x unpack %08x cdp %08x\n", rd(d.mdss, c1 + 0x14), rd(d.mdss, c1 + 0x18),
	    rd(d.mdss, in + 0x04), rd(d.mdss, in + 0x25c), rd(d.mdss, in + 0xac), rd(d.mdss, r0), rd(d.mdss, r0 + 0x14),
	    rd(d.mdss, r0 + 0x4c), rd(d.mdss, lm), rd(d.mdss, lm + 0x04), rd(d.mdss, lm + 0x14), rd(d.mdss, rec0[0]),
	    rd(d.mdss, rec0[0] + 0x04), rd(d.mdss, rec0[0] + 0x78));
	const uint32_t iova = dpo_map(half, o->pages, count);
	if (iova == 0) {
		return false;
	}
	/* SSPP DMA<n>, REC0 (solo) */
	dpo_w(sb + 0x10, 0);                                    /* CMN MULTI_REC_OP_MODE: solo */
	for (uint32_t q = 0x28; q <= 0x38; q += 4) {            /* CMN QOS_CTRL, DANGER, SAFE, CREQ 0/1: the panel's VIG0's */
		dpo_w(sb + q, rd(d.mdss, DPO_VIG0 + q));
	}
	dpo_w(r0 + 0x00, 0x000236ffu);                          /* SRC_FORMAT: XRGB8888 */
	dpo_w(r0 + 0x04, 0x03020001u);                          /* UNPACK: B G R X in memory ('BGRA') */
	dpo_w(r0 + 0x08, 0x80000000u);                          /* OP_MODE: PE_OVERRIDE, no flip */
	dpo_w(r0 + 0x14, size);                                 /* SRC_SIZE */
	dpo_w(r0 + 0x18, 0);                                    /* SRC_XY */
	dpo_w(r0 + 0x1c, size);                                 /* OUT_SIZE */
	dpo_w(r0 + 0x20, 0);                                    /* OUT_XY */
	dpo_w(r0 + 0x24, 0);                                    /* SW_PIX_EXT_LR / TB, the _ODX pair: no extension */
	dpo_w(r0 + 0x28, 0);
	dpo_w(r0 + 0x40, 0);
	dpo_w(r0 + 0x44, 0);
	dpo_w(r0 + 0x4c, iova);                                 /* SRC0_ADDR; SRC1-3 none */
	dpo_w(r0 + 0x50, 0);
	dpo_w(r0 + 0x54, 0);
	dpo_w(r0 + 0x58, 0);
	dpo_w(r0 + 0x5c, w * 4);                                /* YSTRIDE0 */
	dpo_w(r0 + 0x60, 0);
	dpo_w(r0 + 0x78, rd(d.mdss, rec0[0] + 0x78));           /* CDP_CNTL: VIG0's */
	/* LM: out size, no split, border black as the base, stage 0 = the pipe, opaque, alpha 0x3ff; stages 1-10 empty */
	dpo_w(lm + 0x00, rd(d.mdss, lm) & ~(1u << 31));
	dpo_w(lm + 0x04, size);
	dpo_w(lm + 0x14, 0xc0c0);
	dpo_w(lm + 0x1c, 0);
	dpo_w(lm + 0x20, 0);
	dpo_w(lm + 0x40, 0x100);
	dpo_w(lm + 0x44, 0xc000 | o->pipe);
	dpo_w(lm + 0x48, 0x03ff0000);
	for (uint32_t s = 1; s <= 10; s++) {
		if (rd(d.mdss, lm + 0x44 + s * 0x30) != 0xc0c0) {
			dpo_w(lm + 0x44 + s * 0x30, 0xc0c0);
		}
	}
	/* INTF_0: the timing engine (still off), the PINGPONG it takes */
	dpo_w(in + 0x08, t.hsync);
	dpo_w(in + 0x0c, t.vper);
	dpo_w(in + 0x14, t.vpw);
	dpo_w(in + 0x3c, t.dhctl);
	dpo_w(in + 0x1c, t.dvs);
	dpo_w(in + 0x24, t.dve);
	dpo_w(in + 0x40, t.dhctl);
	dpo_w(in + 0x2c, t.avs);
	dpo_w(in + 0x34, t.ave);
	dpo_w(in + 0x44, 0);                                    /* BORDER_COLOR */
	dpo_w(in + 0x48, 0xff);                                 /* UNDERFLOW_COLOR (Linux's) */
	dpo_w(in + 0x4c, 0);                                    /* HSYNC_SKEW */
	dpo_w(in + 0x50, t.pol);
	dpo_w(in + 0xa8, 3);                                    /* FRAME_LINE_COUNT_EN */
	if (t.fetch) {
		dpo_w(in + 0x170, t.fetch);
	}
	dpo_w(in + 0x04, (rd(d.mdss, in + 0x04) & ~(1u << 31)) | 1u << 29 | 1u << 30 | (t.fetch ? 1u << 31 : 0));
	dpo_w(in + 0x90, 0x213f);                               /* PANEL_FORMAT: 8 bpc RGB */
	dpo_w(in + 0x60, t.cfg2);
	dpo_w(in + 0x64, t.ddhctl);
	dpo_w(in + 0x68, 0);
	dpo_w(in + 0x25c, (rd(d.mdss, in + 0x25c) & ~0xfu) | o->lm);
	/* CTL_1: video mode, INTF_0, the pipe, the mixer; then the flush and the timing engine */
	dpo_w(c1 + 0x14, 0xfu << 28);
	dpo_w(c1 + 0xf4, 1);
	dpo_w(c1 + 0xfc, 1u << o->pipe);
	dpo_w(c1 + 0x12c, 1u << o->pipe);
	dpo_w(c1 + 0x130, 1u << o->lm);
	wr(d.mdss, c1 + 0x110, 1);
	wr(d.mdss, c1 + 0x18, dpo_flush_bits());
	const uint32_t f0 = rd(d.mdss, in + 0xac);
	wr(d.mdss, in, 1);
	o->hw = 1;
	o->half = half;
	o->on_at = mach_absolute_time();
	o->say_at = 0;
	hakios_iceland_dp_stream(true);
	uint32_t ms = 0;
	for (; ms < 100 && (rd(d.mdss, c1 + 0x18) & dpo_flush_bits()); ms++) {
		IOSleep(1);
	}
	printf("icedpo: on: flush %08x after %u ms (0: latched), frames %u -> %u, top %08x, bank fsr %08x\n", rd(d.mdss, c1 + 0x18), ms,
	    f0, rd(d.mdss, in + 0xac), rd(d.mdss, DPO_TOP_STATUS), rd(d.cb, 0x58));
	dpo_census("after the start", true);
	return true;
}

/* the running pipe to window half HALF (the second display after the self-test); with the lock */
static bool
dpo_flip(uint32_t half, uint32_t count)
{
	struct dpo *o = dpo;
	const uint32_t bit = 1u << dpo_dma_flush[o->pipe], c1 = DPO_CTL(1);
	uint32_t ms = 0;

	if (o->dry) {
		o->half = half;
		return true;
	}
	const uint32_t iova = dpo_map(half, o->pages, count);
	if (iova == 0) {
		return false;
	}
	dpo_w(DPO_DMA(o->pipe) + 0x1000 + 0x4c, iova);
	wr(d.mdss, c1 + 0x18, bit);
	for (; ms < 100 && (rd(d.mdss, c1 + 0x18) & bit); ms++) {
		IOSleep(1);
	}
	printf("icedpo: flip to %#x: %s after %u ms\n", iova, (rd(d.mdss, c1 + 0x18) & bit) ? "NOT latched" : "latched", ms);
	o->half = half;
	return true;
}

/* the timing engine off, a frame's wait, the journal back, the window emptied (no lock, no sleep: QUIET for the quiet paths) */
static void
dpo_off(bool quiet)
{
	struct dpo *o = dpo;

	if (!o->hw) {
		return;
	}
	o->hw = 0;
	if (o->dry) {
		return;
	}
	if (!quiet) {
		hakios_iceland_dp_stream(false);
	}
	const uint32_t f0 = rd(d.mdss, DPO_INTF0 + 0xac);
	wr(d.mdss, DPO_INTF0, 0);
	for (int i = 0; i < 60 && rd(d.mdss, DPO_INTF0 + 0xac) == f0; i++) {
		delay(1000);                    /* <= 60 ms: one frame at 24 Hz and more (dpu_encoder_phys_vid.c:676-692) */
	}
	dpo_undo(!quiet);
	(void)dpo_map(0, NULL, 0);
	(void)dpo_map(1, NULL, 0);
	if (!quiet) {
		dpo_census("after the undo", true);
	}
}

static void
dpo_kill(int how)
{
	struct dpo *o = dpo;

	if (o == NULL) {
		return;
	}
	if (how == 2) {
		lck_mtx_lock(o->mtx);
		if (o->plugged && o->plug) {
			o->plug(o->ctx, 0);
			o->plugged = 0;
		}
		dpo_off(false);
		o->killed = 1;
		lck_mtx_unlock(o->mtx);
		return;
	}
	if (o->hw && !o->dry) {
		wr(d.mdss, DPO_INTF0, 0);
		if (how == 1) {
			dpo_off(true);
		}
	}
	if (how == 1) {
		o->killed = 1;
	}
}

/* once a second at first, then every 10 s, then every minute: INTF_0's frames, its underrun bit (cleared), CTL_1's flush */
static void
dpo_watch(void)
{
	struct dpo *o = dpo;
	uint64_t now = mach_absolute_time(), ns = 0;

	if (!o->hw || o->dry || now < o->say_at) {
		return;
	}
	absolutetime_to_nanoseconds(now - o->on_at, &ns);
	const uint32_t s = (uint32_t)(ns / 1000000000ull), f = rd(d.mdss, DPO_INTF0 + 0xac), top = rd(d.mdss, DPO_TOP_STATUS);
	printf("icedpo: %u s: frames %u (+%u), line %u, ctl1 flush %08x, underrun %s, bank fsr %08x\n", s, f, f - o->last_frame,
	    rd(d.mdss, DPO_INTF0 + 0xb0), rd(d.mdss, DPO_CTL(1) + 0x18), (top & DPO_UNDER) ? "SEEN (cleared)" : "no", rd(d.cb, 0x58));
	if (top & DPO_UNDER) {
		wr(d.mdss, DPO_TOP_CLEAR, DPO_UNDER);
		o->under++;
	}
	o->last_frame = f;
	nanoseconds_to_absolutetime(s < 10 ? 1000000000ull : s < 60 ? 10000000000ull : 60000000000ull, &ns);
	o->say_at = now + ns;
}

/* the second display takes the link's mode (its RAM surface, its mode list), then scans it: start or flip; with the lock */
static bool
dpo_display(bool start)
{
	struct dpo *o = dpo;
	uint32_t count = 0;

	if (o->prep(o->ctx, &o->l, o->pages, DPO_PAGES, &count) != 0 || count == 0) {
		printf("icedpo: the second display did not take mode %u\n", o->l.chosen);
		return false;
	}
	if (!(start ? dpo_start(1, count) : dpo_flip(1, count))) {
		return false;
	}
	o->plug(o->ctx, 1);
	o->plugged = 1;
	printf("icedpo: the second display: hot plug 1\n");
	return true;
}

static void
dpo_thread(__unused void *arg, __unused wait_result_t wr0)
{
	struct dpo *o = dpo;

	for (;;) {
		IOSleep(100);
		(void)hakios_iceland_dp_link(&o->n);
		const bool want = o->n.up && o->n.n_modes && o->n.n_modes <= HAKIOS_DP_MODES && o->n.chosen < o->n.n_modes;
		const uint64_t now = mach_absolute_time();
		lck_mtx_lock(o->mtx);
		if (o->killed) {
			if (o->plugged && o->plug) {
				o->plug(o->ctx, 0);
				o->plugged = 0;
			}
			dpo_off(false);
			dpo_free_test();
			lck_mtx_unlock(o->mtx);
			printf("icedpo: stopped (a bank fault or the run's end): off for this boot\n");
			return;
		}
		if (o->hw && (!want || o->n.seq != o->seq || (!o->dry && !d.live))) {
			printf("icedpo: link %s (seq %u > %u): unplug, stop\n", want ? "changed" : "down", o->seq, o->n.seq);
			if (o->plugged) {
				o->plug(o->ctx, 0);
				o->plugged = 0;
			}
			dpo_off(false);
			dpo_free_test();
		}
		if (!o->hw && want && o->n.seq != o->failed_seq) {
			bool ok = false, tried = true;

			memcpy(&o->l, &o->n, sizeof(o->l));
			o->seq = o->l.seq;
			printf("icedpo: link seq %u: %u lanes x %u kHz (max pixel clock %u kHz), wide bus %u, %u modes, chosen %u\n", o->l.seq,
			    o->l.lanes, o->l.rate_khz, o->l.max_pclk_khz, o->l.wide_bus, o->l.n_modes, o->l.chosen);
			for (uint32_t i = 0; i < o->l.n_modes; i++) {
				const struct hakios_dp_mode *m = &o->l.modes[i];

				printf("icedpo:  mode %u: %ux%u@%u.%03u %u kHz%s%s\n", i, m->hdisplay, m->vdisplay, m->vrefresh_mhz / 1000,
				    m->vrefresh_mhz % 1000, m->pclk_khz, m->preferred ? " preferred" : "", i == o->l.chosen ? " CHOSEN" : "");
			}
			if ((o->bits & 2) && !o->tested) {
				const struct hakios_dp_mode *m = &o->l.modes[o->l.chosen];
				const uint32_t n = o->dry ? 1 : dpo_pattern(m->hdisplay, m->vdisplay);

				o->tested = true;
				ok = n != 0 && dpo_start(0, o->dry ? (uint32_t)((uint64_t)m->hdisplay * m->vdisplay * 4 / 0x1000 + 1) : n);
				nanoseconds_to_absolutetime((o->bits & 1) ? 10000000000ull : 0, &o->test_until);
				o->test_until = (o->bits & 1) ? now + o->test_until : UINT64_MAX;
				if (ok) {
					printf("icedpo: self-test pattern on (%s)\n", (o->bits & 1) ? "10 s, then the desktop" : "for good");
				}
			} else if ((o->bits & 1) && o->prep) {
				ok = dpo_display(true);
			} else {
				tried = false;          /* nothing to show yet (the display not registered) */
			}
			if (!ok && tried) {
				dpo_free_test();
				o->failed_seq = o->seq;
				printf("icedpo: not started; again at the link's next change\n");
			}
		}
		if (o->hw && o->half == 0 && (o->bits & 1) && o->prep && now >= o->test_until) {
			if (!dpo_display(false)) {
				o->test_until = UINT64_MAX;
			} else if (!o->dry) {
				dpo_free_test();
			}
		}
		dpo_watch();
		lck_mtx_unlock(o->mtx);
	}
}

uint32_t
hakios_iceland_dpout_max_width(void)
{
	return DPO_MAXW;
}

/* NativeLegacyDisplay's panel start (once): the watch thread, with icedp_out only */
void
hakios_iceland_dpout_start(void)
{
	uint32_t bits = 0, fake = 0, pipe = 0, lm = 4;
	thread_t th;

	if (dpo != NULL || !PE_parse_boot_argn("icedp_out", &bits, sizeof(bits)) || bits == 0) {
		return;
	}
	(void)PE_parse_boot_argn("icedp_out_fake", &fake, sizeof(fake));
	(void)PE_parse_boot_argn("icedp_out_pipe", &pipe, sizeof(pipe));
	(void)PE_parse_boot_argn("icedp_out_lm", &lm, sizeof(lm));
	if ((bits & 3) == 0 || pipe > 3 || lm < 4 || lm > 7 || (psci_smp_hvc != 0 && fake == 0)) {
		printf("icedpo: icedp_out=%u pipe %u lm %u%s: off\n", bits, pipe, lm, psci_smp_hvc ? " on QEMU (icedp_out_fake=1|2: a dry run)" : "");
		return;
	}
	struct dpo *o = kalloc_data(sizeof(*o), Z_WAITOK | Z_ZERO);
	if (o == NULL || (o->pages = kalloc_data(DPO_PAGES * sizeof(uint64_t), Z_WAITOK | Z_ZERO)) == NULL) {
		printf("icedpo: no memory: off\n");
		return;
	}
	o->bits = bits & 3;
	o->pipe = pipe;
	o->lm = lm;
	o->fake = fake;
	o->dry = psci_smp_hvc != 0;
	o->mtx = lck_mtx_alloc_init(lck_grp_alloc_init("icedpo", LCK_GRP_ATTR_NULL), LCK_ATTR_NULL);
	dpo = o;
	printf("icedpo: icedp_out=%u: %s; DMA%u > LM_%u > PP_%u > INTF_0 on CTL_1, window %#x (2 x 32 MiB); waiting for the link%s\n",
	    o->bits, o->bits == 1 ? "the desktop" : o->bits == 2 ? "the self-test pattern" : "the pattern 10 s, then the desktop",
	    pipe, lm, lm, DPO_IOVA, o->dry ? " (QEMU dry run)" : "");
	if (kernel_thread_start(dpo_thread, NULL, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
	}
}

/* the second display (NativeLegacyDisplay, icedpfake=4): PREP sizes it to a link's chosen mode and lists its pages; PLUG */
int
hakios_iceland_dpout_register(void *ctx, dpo_prep_t prep, dpo_plug_t plug)
{
	if (dpo == NULL) {
		hakios_iceland_dpout_start();   /* (the panel's start normally came first) */
	}
	if (dpo == NULL || !(dpo->bits & 1)) {
		return -1;
	}
	lck_mtx_lock(dpo->mtx);
	dpo->ctx = ctx;
	dpo->prep = prep;
	dpo->plug = plug;
	lck_mtx_unlock(dpo->mtx);
	return 0;
}

/* macOS chose the link's mode INDEX (the second display's setDigitalOutMode): DP9 re-programs; the seq change does the rest */
int
hakios_iceland_dpout_set_mode(uint32_t index)
{
	const int r = dpo ? hakios_iceland_dp_set_mode(index) : -1;

	printf("icedpo: mode %u asked of the link: %d\n", index, r);
	return r;
}
#endif /* XNU_TARGET_OS_OSX */