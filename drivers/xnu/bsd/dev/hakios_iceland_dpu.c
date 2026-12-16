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
#include <kern/thread.h>
#include <mach/mach_types.h>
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
/* SLP0 Phase 0 (#9 measurement, 12 Dec): log-only display snapshot/diff, defined below panel_iova */
void hakios_iceland_slp0_snap_boot(void);
void hakios_iceland_slp0_display(int on);
void hakios_iceland_slp0_system_wake(uint64_t asleep_ms);

/* bit 31: the surfaces can be scanned out (NativeLegacyDisplay's direct path); low bits: the bank */
volatile uint32_t native_ufs_dpu_state = 0;
static volatile uint64_t vr_flip_at;    /* DEVS V1: mach_absolute_time of the last flip (icevrr) */
static volatile uint32_t vr_req;        /* S12-018: lines a frame the next VSYNC interrupt writes (0: none; icevrr) */
static void vrr_irq(void);
static void vrr_wd_latch(bool latched, uint32_t us);
bool hakios_iceland_dpu_vblirq_ok(void);
bool hakios_iceland_dpu_vblirq_arm(void);
/* S12-006: the hardware cursor plane (below hakios_iceland_dpu_stop's neighbours) */
bool hakios_iceland_dpu_cursor_arm(void);
uint32_t hakios_iceland_dpu_cursor_map(const uint64_t *pages, unsigned count);
bool hakios_iceland_dpu_cursor_put(uint32_t iova, uint32_t stride, uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, int32_t x, int32_t y);
void hakios_iceland_dpu_cursor_hide(void);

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
/* S12-006: CUR_IOVA = SLOT_BASE + 4 x 32 MiB (slots) + 64 MiB (DPO) = 0x8c000000, two 2 MiB windows (L2 slots 96, 97 of the 0x80000000 gigabyte;
 * slots use 0-63, DPO 64-95). Nothing else is in this bank's tables: the panel is identity-mapped in the 0xc0000000 gigabyte (own L2), and the
 * GPU / GMU / zero-copy windows live in the GPU's own context bank 0 (gpu.c: GMU 0x60000000.., rings 0x02000000.., WINDOW_BASE 0x100000000),
 * not in the display's bank (stream id DISPLAY_SID 0x800). K1's s10g-k1-zc / s12-k1-wave do not touch this file. */
#define CUR_IOVA        0x8c000000u
static void cur_off(bool quiet);        /* S12-006: the hardware cursor off, the stage / pipe bits as found (below) */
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
	uint32_t cur_l3, cur_idx;       /* S12-006: the cursor's two 2 MiB windows (2 with icedisp_hwcur, else 0); the first one's table number */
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
	{
		uint32_t hc = 1;        /* S12-006: icedisp_hwcur (built in =1; =0 off): two more level-3 tables, the cursor's windows (CUR_IOVA) */

		(void)PE_parse_boot_argn("icedisp_hwcur", &hc, sizeof(hc));
		d.cur_l3 = hc ? 2 : 0;
	}
	const uint32_t slot_l3 = SLOTS * (SLOT_BYTES >> 21), n = 3 + slot_l3 + d.dp_l3 + d.panel_l3 + d.cur_l3;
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
	d.cur_idx = 3 + slot_l3 + d.dp_l3 + d.panel_l3;
	for (uint32_t k = 0; k < d.cur_l3; k++) {
		table(1)[((CUR_IOVA >> 21) & 0x1ff) + k] = kvtophys(d.tables + (vm_offset_t)(d.cur_idx + k) * 0x1000) | 3;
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
	vr_flip_at = mach_absolute_time();      /* DEVS V1: icevrr's idle clock (a flip at 60 Hz brings 120 Hz back) */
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
 * SLP0 Phase 0 (#9 measurement, 12 Dec; sleepdesign REPORT section 2.2): log-only snapshot/diff of the panel
 * display config words this tree's init paths write or depend on. NO writeback anywhere below: reads only.
 * Baseline at NativeLegacyDisplay::start() end (hakios_iceland_slp0_snap_boot); re-read and diff at the first
 * display wake >= 60 s after display-off (hakios_iceland_slp0_display, from doPowerStateChange) and at a system
 * wake >= 60 s (hakios_iceland_slp0_system_wake, from IcelandSleep's kIOMessageSystemHasPoweredOn). After a
 * diff the wake values become the baseline (re-snapshot), so each wake measures loss since the last wake.
 *
 * Word set (minimal stable config; status/transient/per-flip words excluded on purpose):
 *   MDSS CTL0 top/intf/fetch/pipe/layer (offsets as probeDpu and the DP-out census read them) and TOP_INTR_EN2.
 *   TOP_INTR_EN (VB_EN, +0x1010) is NOT taken: this file's vblirq tick writes it 0/VSYNC in normal operation, so
 *   a diff there cannot evidence loss. VIG0..3 REC0 format/size/xy/stride (rec0[] bases above); REC0 SRC_ADDR
 *   (+0x4c) is NOT taken: the flip path rewrites it every frame by design.
 *   DSI0/DSI1 ctrl, cmd-dma-ctrl, trig-ctrl, intr-ctrl (offsets from hakios_iceland_dsi.c R_*; the panel() DCS
 *   path restores the first three around each command and intr-ctrl carries a done status bit, so a lone
 *   done-bit diff is noise while a wholesale diff/reset pattern is the CX-loss signature).
 *   DSI PLL0/PLL1 PERF_OPTIMIZE candidate at PLL+0x260 (owner-Linux dsi_phy_7nm.xml fact for the 7nm ops this
 *   3nm PHY reuses; UNVERIFIED on this silicon -- the boot value logged here is the measurement, never a
 *   restore value). VBIF, DISPCC branches and DSC are not mapped by this tree's panel path (REPORT 2.2):
 *   not surveyed in Phase 0. Mappings are made as the vblirq path does (ml_io_map_unmappable) and only read;
 *   on QEMU or a foreign panel nothing is mapped (psci_smp_hvc / PE_current_console checks as in vblirq_start).
 */
#define SLP0_N          32
#define SLP0_MDSS_PA    0x9800000ull
#define SLP0_DSI_PA     0x09ac0000u
#define SLP0_PHY_PA     0x09ac1000u   /* phy0 common; pll0 at +0x500, phy1 at +0x3000, pll1 at +0x3500 (DT) */

static const char *const slp0_label[SLP0_N] = {
	"ctl0-top", "ctl0-intf", "ctl0-fetch", "ctl0-pipe", "ctl0-layer", "top-intr-en2",
	"vig0-fmt", "vig0-size", "vig0-xy", "vig0-stride",
	"vig1-fmt", "vig1-size", "vig1-xy", "vig1-stride",
	"vig2-fmt", "vig2-size", "vig2-xy", "vig2-stride",
	"vig3-fmt", "vig3-size", "vig3-xy", "vig3-stride",
	"dsi0-ctrl", "dsi0-cmd-dma-ctrl", "dsi0-trig-ctrl", "dsi0-intr-ctrl",
	"dsi1-ctrl", "dsi1-cmd-dma-ctrl", "dsi1-trig-ctrl", "dsi1-intr-ctrl",
	"pll0-perfopt-cand", "pll1-perfopt-cand",
};
/* block (0 mdss, 1 dsi, 2 phy) in bits 31:28, offset in the block mapping in bits 27:0; vig bases are rec0[] */
static const uint32_t slp0_word[SLP0_N] = {
	0x00020014, 0x000200f4, 0x000200fc, 0x0002012c, 0x00020130, 0x00001008,
	0x0002d000, 0x0002d014, 0x0002d018, 0x0002d05c,
	0x00036000, 0x00036014, 0x00036018, 0x0003605c,
	0x0003f000, 0x0003f014, 0x0003f018, 0x0003f05c,
	0x00048000, 0x00048014, 0x00048018, 0x0004805c,
	0x10000004, 0x1000003c, 0x10000084, 0x10000110,
	0x10003004, 0x1000303c, 0x10003084, 0x10003110,
	0x20000760, 0x20003760,
};
static vm_offset_t slp0_map[3];
static uint32_t slp0_base[SLP0_N];
static bool slp0_valid, slp0_skip_logged;
static uint64_t slp0_off_at;          /* mach time of the last display-off edge, 0 = none */

static bool
slp0_read_all(uint32_t *out)
{
	PE_Video video;

	if (slp0_map[0] == 0) {
		bzero(&video, sizeof(video));
		if (psci_smp_hvc != 0 || PE_current_console(&video) != 0 || video.v_baseAddr != 0xfc800000ul ||
		    video.v_width != 3392 || video.v_height != 2400) {
			return false;
		}
		slp0_map[0] = ml_io_map_unmappable((vm_offset_t)SLP0_MDSS_PA, MDSS_SIZE, VM_WIMG_IO);
		slp0_map[1] = ml_io_map_unmappable((vm_offset_t)SLP0_DSI_PA, 0x4000, VM_WIMG_IO);
		slp0_map[2] = ml_io_map_unmappable((vm_offset_t)SLP0_PHY_PA, 0x4000, VM_WIMG_IO);
		if (slp0_map[0] == 0 || slp0_map[1] == 0 || slp0_map[2] == 0) {
			return false;
		}
	}
	for (unsigned i = 0; i < SLP0_N; i++) {
		out[i] = rd(slp0_map[slp0_word[i] >> 28], slp0_word[i] & 0x0fffffff);
	}
	return true;
}

void
hakios_iceland_slp0_snap_boot(void)
{
	if (!slp0_read_all(slp0_base)) {
		if (!slp0_skip_logged) {
			slp0_skip_logged = true;
			printf("slp0: snap boot skipped (QEMU or not the Pad panel): nothing read\n");
		}
		return;
	}
	slp0_valid = true;
	printf("slp0: snap boot begin (%u words)\n", SLP0_N);
	for (unsigned i = 0; i < SLP0_N; i++) {
		printf("slp0: snap boot %s %#010x\n", slp0_label[i], slp0_base[i]);
	}
	printf("slp0: snap boot done valid=1\n");
}

static void
slp0_diff(const char *when, uint64_t elapsed_ms)
{
	uint32_t cur[SLP0_N];
	unsigned diffs = 0;

	if (!slp0_valid) {
		printf("slp0: wake-diff %s skipped (no boot snapshot) elapsed_ms=%llu\n", when,
		    (unsigned long long)elapsed_ms);
		return;
	}
	if (!slp0_read_all(cur)) {
		printf("slp0: wake-diff %s skipped (no read: QEMU or panel changed) elapsed_ms=%llu\n", when,
		    (unsigned long long)elapsed_ms);
		return;
	}
	for (unsigned i = 0; i < SLP0_N; i++) {
		if (cur[i] != slp0_base[i]) {
			diffs++;
			printf("slp0: diff %s %s %#010x -> %#010x\n", when, slp0_label[i], slp0_base[i], cur[i]);
		}
	}
	printf("slp0: wake-diff %s elapsed_ms=%llu diffs=%u/%u (%s)\n", when, (unsigned long long)elapsed_ms, diffs,
	    SLP0_N, diffs != 0 ? "config NOT retained: CX-loss candidate" : "config retained");
	memcpy(slp0_base, cur, sizeof(cur));      /* re-snapshot: the wake state is the next baseline */
}

void
hakios_iceland_slp0_display(int on)
{
	uint64_t ns = 0;

	if (!on) {
		slp0_off_at = mach_absolute_time();
		return;
	}
	if (slp0_off_at != 0) {
		absolutetime_to_nanoseconds(mach_absolute_time() - slp0_off_at, &ns);
		slp0_off_at = 0;
		if (ns >= 60ull * 1000000000ull) {
			slp0_diff("display-wake", ns / 1000000ull);
		}
	}
}

void
hakios_iceland_slp0_system_wake(uint64_t asleep_ms)
{
	slp0_off_at = 0;
	if (asleep_ms >= 60000) {
		slp0_diff("system-wake", asleep_ms);
	}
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
static volatile bool vrr_at60;          /* DEVS V1 (icevrr, below) */
static uint32_t vrr_frame(uint32_t hw);
static void vrr_start(void);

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
	if (rr.ok) {
		vrr_start();            /* DEVS V1: icevrr (opt-in: icevrr=1 on a line; nothing without it) */
	}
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

		/* DEVS V1: at 60 Hz a frame is two 120 Hz frames long: the phase within the 120 Hz grid (see icevrr below) */
		const uint32_t l = vrr_at60 ? line % rr.vtotal : line;

		if (l < rr.vtotal) {
			*since_q16 = (uint32_t)(((uint64_t)l << 16) / rr.vtotal);
		}
	} else if (rr.tear != ~0u) {
		const uint32_t ptr = rd(rr.intf, rr.tear + TEAR_RDPTR) & 0xffff;
		const uint64_t ns = (uint64_t)((ptr - rr.init) & 0xffff) * rr.line_ticks * 625u / 12u;

		if (ns < 20000000ull) {         /* longer than a 50 Hz frame: the counter is not what the probe took it for */
			*since_ns = ns;
		}
	}
	*frame = vrr_frame(rd(rr.intf, rr.frames + INTF_FRAMES));
	return true;
}

/*
 * ---- DEVS V1, boot-arg icevrr (opt-in, SURV10G K1: icevrr=1 on a line turns it on; default 0, nothing here runs, the panel stays at 120 Hz) ----
 * Owner decision 7 Dec (a new hardware-write kind, DPU INTF timing): 60 Hz while nothing is drawn, 120 Hz again at the
 * next swap. Our panel (the owner's tree, panel-novatek-nt36536.c csot_iceland_modes, "csot,xn251", video mode, dual DSI,
 * GPL: facts only): 120 Hz V 2400 + VFP 26 + 2 + 272 = 2700 lines, 60 Hz the same but VFP 2726 = 5400 lines, H and the
 * pixel clock unchanged: 60 Hz is a vertical front porch change only. sheng first (UniXNU-sheng 2026-11-27b, every ref:
 * ShengDpuObservation / DisplayTimingProbe read INTF_VSYNC_PERIOD_F0, HSYNC_CTL and the frame / line counters, and take
 * the refresh from the counters; no timing write there): our check is that observation. The switch's method is
 * lenzhang cd5303ad PianoDpu B1c (GPL-2.0-or-later: method only, no code): a VFP-only change of INTF_VSYNC_PERIOD_F0 on
 * both interfaces (and INTF_PROG_FETCH_START by the same number of pixels when INTF_CONFIG bit 31 has programmable fetch
 * on, keeping the fetch's lead), staged inside the front porch and latched by the CTL's INTF flush (CTL_INTF_FLUSH +0x110
 * INTF_1 | INTF_2, CTL_FLUSH bit 31: dpu_hw_ctl.c facts), then verified. Their method also rewrites the DSI controllers'
 * TOTAL; that is a DSI register, not in this decision: NOT written here (logged as the open point; the check below
 * reverts if the panel does not follow).
 *   when      a thread from the refresh probe (video mode, both interfaces at 2700 lines, the direct path live): 60 Hz after
 *             1 s without a flip; back to 120 Hz at the first flip after that (polled every 4 ms while at 60 Hz);
 *   write     both INTF_VSYNC_PERIOD_F0 (+ INTF_PROG_FETCH_START if on), when the counting interface's line is inside the
 *             front porch (after line 2674 + 8 and 16 lines before the end), then CTL_INTF_FLUSH 0x6 and CTL_FLUSH bit 31;
 *   verify    the flush latched (bit 31 clear within a frame of the old rate + 4 ms), both periods read back, and the frames
 *             of both interfaces over ~100 ms match the new rate (+-1, and each other's +-1);
 *   revert    on any mismatch the old values the same way, verified the same way; a revert not verified, or 3 failures,
 *             stops the switch for the boot (120 Hz written back once more). The run's end, loader_return and a panic put
 *             120 Hz back first.
 * The frame counter handed to NativeLegacyDisplay's tick stays in 120 Hz frames (a 60 Hz frame counts two), so its period
 * stays 120 Hz's (vsync=120 remains the advertised rate). Lines "icevrr: ...". Never on QEMU (no DPU).
 *
 * DEVS2 (8 Dec, run devsvrr 7 Dec: "icevrr: intf1 found: htotal 0, period 0 (0 lines), config 00800000": off, no write):
 * the two interfaces were taken from the refresh lock's window rr.intf = MDSS + INTF1_OFF 0x18e000, which is INTF_0 (the
 * DisplayPort interface, idle: engine 0) and INTF_1 -- the catalog's bases are MDP-relative and the MDP sits at MDSS +
 * 0x1000 (catalog/dpu_13_0_kaanapali.h:391-411: INTF_0 0x18d000 DP, INTF_1 0x18e000 DSI0, INTF_2 0x18f000 DSI1; DPO_INTF0
 * and vblirq's INTF_1 page below use MDSS + 0x18e000 / + 0x18f000 accordingly). The refresh lock's "intf2" is INTF_1, the
 * DSI0 link (its counter and line moved: 700 x 2700); INTF_2, the DSI1 link of our dual-DSI panel (DT mdss_dsi0 / mdss_dsi1
 * qcom,dual-dsi-mode, qcom,sync-dual-dsi), was never read, so not reading too early but the wrong page was the cause. Now
 * icevrr reads and writes INTF_1 and INTF_2 at MDSS + 0x18f000 / + 0x190000 through d.mdss (mapped by the direct path),
 * after the first flip of the direct path, with piano's bonded check (lenzhang UniXNU-xiaomipad8pro cd5303ad
 * package/PianoDpu/DpuFlip.h:416-430 bondedDirect, GPL-2.0-or-later: method only, no code): CTL INTF_ACTIVE = INTF_1 |
 * INTF_2 and INTF_MASTER = INTF_1 (dpu_hw_ctl.c:35,47 offsets +0x0f4 / +0x134: facts), both timing engines on, the same
 * HSYNC_CTL line length, the same VSYNC_PERIOD_F0 in whole lines, the line counters within 12 lines of each other; every
 * value from our panel as read (our 120 Hz mode must read 2700 lines on both). CTL_INTF_FLUSH and CTL_FLUSH take the bits
 * as Linux's trigger writes them (dpu_hw_ctl.c:151, :287: the mask, no read-modify-write).
 * WHAT IS WRITTEN (the owner's 7 Dec yes, DPU INTF timing, a new hardware-write kind): INTF_1 / INTF_2 VSYNC_PERIOD_F0
 * (+0x00c), INTF_PROG_FETCH_START (+0x170) only where INTF_CONFIG bit 31 is set, CTL_0 CTL_INTF_FLUSH (MDSS + 0x20110) = 0x6
 * and CTL_0 CTL_FLUSH (MDSS + 0x20018) = bit 31 (the latch of those two). NO DSI register (no TOTAL, no timing shadow, no
 * DB mode), no clock, no DCS. piano's own B1c (DpuRefresh.h:5-17) says both timing generators, the DSI video engine's
 * TOTAL and the INTF's period, must agree, and its built-in panel since cd5303ad keeps the hardware at 120 Hz and paces
 * 60 Hz in software (docs/drivers/dpu-m3.md "Runtime 60/120 Hz pair"): without DSI TOTAL the panel may not follow; then
 * the check reverts and 3 failures turn icevrr off for the boot.
 */
#define CTL0_INTF_FLUSH 0x20110u
#define CTL0_INTF_ACTIVE 0x200f4u       /* CTL_0 + CTL_INTF_ACTIVE 0x0f4 (dpu_hw_ctl.c:35) */
#define CTL0_INTF_MASTER 0x20134u       /* CTL_0 + CTL_INTF_MASTER 0x134 (dpu_hw_ctl.c:47) */
#define CTL_FLUSH_INTF  (1u << 31)
#define VRR_INTF1       0x18f000u       /* INTF_1 (DSI0) at MDSS + 0x18f000, INTF_2 (DSI1) one INTF_STEP on */
#define VRR_INTF_BITS   0x6u            /* BIT(INTF_1 - INTF_0) | BIT(INTF_2 - INTF_0) */
#define INTF_CONFIG     0x004u
#define INTF_PROG_FETCH 0x170u
#define VRR_VT120       2700u           /* 2400 + 26 + 2 + 272 */
#define VRR_VT60        5400u           /* 2400 + 2726 + 2 + 272 */
#define VRR_ACTIVE_END  2674u           /* pulse 2 + back porch 272 + 2400 active lines */
#define VRR_IDLE_US     1000000ull
#define VRR_DWELL_US    3000000ull      /* S12-018: idle needed with the watchdog on, and the least time between switches */

static struct {
	uint32_t htotal[INTF_COUNT], cfg[INTF_COUNT], fetch[INTF_COUNT];       /* found at 120 Hz */
	uint32_t vt;                    /* lines a frame now: VRR_VT120 or VRR_VT60 */
	uint32_t hw0, v0;               /* the 120 Hz frame count handed out: v0 + (hw - hw0) x (1 or 2) */
	uint32_t to60, to120, fails;
	uint64_t sw_at, slow_t0;        /* S12-018: the last switch (us); the start of the watchdog's 3 s window (absolute time) */
	uint32_t slow, irq_ticks, slow_all;     /* slow latches in the window; the ticks the interrupt's write took; all since icevrr runs */
	bool off, wd, run;
} vr;

static uint32_t
vrr_frame(uint32_t hw)
{
	return vr.v0 + (hw - vr.hw0) * (vrr_at60 ? 2u : 1u);
}

/* DEVS2: INTF_1 (link 0) / INTF_2 (link 1) through the direct path's MDSS map; one plain 32-bit ldr / str each (the Gunyah
 * MMIO rule, as l2_frames below: no address step folded into a writeback form) */
static uint32_t
vrr_rd(unsigned link, uint32_t reg)
{
	const vm_offset_t a = d.mdss + VRR_INTF1 + link * INTF_STEP + reg;
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static void
vrr_wr(unsigned link, uint32_t reg, uint32_t v)
{
	const vm_offset_t a = d.mdss + VRR_INTF1 + link * INTF_STEP + reg;

	__asm__ volatile ("str %w0, [%1]\n\tdsb sy" :: "r" (v), "r" (a) : "memory");
}

static uint64_t
vrr_us(void)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

/*
 * S12-018 (14 Dec), boot-arg icevrr_wd (built in =1; icevrr_wd=0 off: no dwell, no watchdog, the 1 s idle of DEVS V1): the safety
 * design of icevrr, from the hardware failures sheng's DFPS v3 met (UniXNU-huanmeng HANDOFF.md, SM8550 / NT36532E; facts only, none of
 * their offsets or thresholds): (1) a rate written outside the blanking gave garbage and a latch over 50 ms; (2) the failure ended in a
 * black panel (DSI status 0x200b, DCS timeouts). Our adaptation, every value ours (INTF_1 / INTF_2 of the NT36536 pair, read above):
 *   - the write happens ONLY in the VSYNC interrupt (icedpu_vblirq=1 or 2, the one the display's tick uses), both interfaces and the
 *     INTF flush in one go, a few microseconds long, inside the vertical back porch (272 lines, 800 us) that follows the edge. The
 *     DEVS V1 poll of the line counter (a 26-line, 80 us window) is gone. No interrupt: icevrr does not start (no write).
 *   - the DSI controllers are never written (no TOTAL, no timing shadow, no DCS): INTF timing only; icevrr says "DSI writes 0".
 *   - dwell: a drop to 60 Hz needs 3 s without a flip and 3 s since the last switch; the return to 120 Hz is never delayed (a flip
 *     at 60 Hz would double that frame's time), but it counts toward the watchdog like any switch.
 *   - watchdog: 3 flips in 3 s whose latch took over 50 ms (or never came), or a switch whose flush did not latch in 50 ms: icevrr is
 *     off for the boot, 120 Hz written back (the same interrupt route; direct only as the last resort).
 * sheng's policy fix (a game classed by MHz of GPU work, not load) has no counterpart: our trigger is the flip clock, not GPU load.
 */
/* both interfaces to vt lines a frame, then the INTF flush: from the VSYNC interrupt (vrr_irq), or direct only where no interrupt can
 * be waited for (vrr_home: the run's end / loader_return / a panic; the watchdog's last resort) */
static void
vrr_stage(uint32_t vt)
{
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		vrr_wr(i, INTF_VPERIOD, vr.htotal[i] * vt);
		if (vr.cfg[i] >> 31) {
			vrr_wr(i, INTF_PROG_FETCH, vr.fetch[i] + (vt - VRR_VT120) * vr.htotal[i]);
		}
	}
	wr(d.mdss, CTL0_INTF_FLUSH, VRR_INTF_BITS);
	wr(d.mdss, CTL0_FLUSH, CTL_FLUSH_INTF);
}

/* the VSYNC interrupt (vb_irq, fresh edge): the one place a rate is written */
static void
vrr_irq(void)
{
	const uint32_t vt = vr_req;

	if (vt != 0) {
		const uint64_t t0 = mach_absolute_time();

		vr_req = 0;
		vrr_stage(vt);
		vr.irq_ticks = (uint32_t)(mach_absolute_time() - t0);
	}
}

/* thread context: vt written by the next VSYNC interrupt (armed here: the one-shot mode too); false: none in 30 ms, nothing written */
static bool
vrr_irq_stage(uint32_t vt)
{
	const uint64_t t0 = vrr_us();

	vr_req = vt;
	while (__atomic_load_n(&vr_req, __ATOMIC_ACQUIRE) != 0 && vrr_us() - t0 < 30000) {
		(void)hakios_iceland_dpu_vblirq_arm();
		IOSleep(1);
	}
	return __atomic_exchange_n(&vr_req, 0, __ATOMIC_ACQ_REL) == 0;
}

/* the display's latch poll (trace_latch): a latch over 50 ms, or none, three times in 3 s turns icevrr off */
static void
vrr_wd_latch(bool latched, uint32_t us)
{
	if (!vr.run || vr.off || (latched && us <= 50000)) {
		return;
	}
	vr.slow_all++;
	if (!vr.wd) {
		return;
	}
	const uint64_t now = mach_absolute_time();
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(now - vr.slow_t0, &ns);
	if (vr.slow == 0 || ns > 3000000000ull) {
		vr.slow_t0 = now;
		vr.slow = 0;
	}
	if (++vr.slow >= 3) {
		vr.off = true;
	}
}

/* the latch, the read-back and the frames over ~100 ms at vt lines a frame; why: what did not match */
static bool
vrr_check(uint32_t vt, const char **why)
{
	const uint32_t hz = vt == VRR_VT60 ? 60 : 120;
	uint32_t f0[INTF_COUNT], f1[INTF_COUNT];
	uint64_t t0 = vrr_us(), t1;

	while ((rd(d.mdss, CTL0_FLUSH) & CTL_FLUSH_INTF) && vrr_us() - t0 < (vr.wd ? 50000u : 21000u)) {
		delay(100);
	}
	if (rd(d.mdss, CTL0_FLUSH) & CTL_FLUSH_INTF) {
		*why = "the INTF flush did not latch";
		return false;
	}
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		if (vrr_rd(i, INTF_VPERIOD) != vr.htotal[i] * vt) {
			*why = "a period did not read back";
			return false;
		}
	}
	delay(2000);                    /* past the frame the latch began */
	t0 = vrr_us();
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		f0[i] = vrr_rd(i, INTF_FRAMES);
	}
	IOSleep(100);
	t1 = vrr_us();
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		f1[i] = vrr_rd(i, INTF_FRAMES);
	}
	const uint32_t want = (uint32_t)(((t1 - t0) * hz + 500000) / 1000000), n1 = f1[0] - f0[0], n2 = f1[1] - f0[1];

	printf("icevrr: check %u Hz: frames INTF_1 %u, INTF_2 %u in %llu us (want %u +-1)\n", hz, n1, n2, t1 - t0, want);
	if (n1 + 1 < want || n1 > want + 1 || n2 + 1 < want || n2 > want + 1 || n1 + 1 < n2 || n2 + 1 < n1) {
		*why = "the frame count is not the new rate's";
		return false;
	}
	return true;
}

/* one switch (written in a VSYNC interrupt) with its check; on a mismatch the old timing back, checked; false: not switched */
static bool
vrr_switch(uint32_t vt)
{
	const uint32_t old = vr.vt, hw = rd(rr.intf, rr.frames + INTF_FRAMES);
	const char *why = NULL, *why2 = NULL;

	vr.v0 = vrr_frame(hw);
	vr.hw0 = hw;
	vr.sw_at = vrr_us();
	if (!vrr_irq_stage(vt)) {
		vr.fails++;
		printf("icevrr: %u Hz: no VSYNC interrupt in 30 ms: nothing written; failure %u of 3\n", vt == VRR_VT60 ? 60 : 120, vr.fails);
		vr.off = vr.off || vr.fails >= 3;
		return false;
	}
	vr.vt = vt;
	vrr_at60 = vt == VRR_VT60;
	if (vrr_check(vt, &why)) {
		vt == VRR_VT60 ? vr.to60++ : vr.to120++;
		printf("icevrr: %u Hz (VFP %u): verified, written in the VSYNC interrupt (%u ticks); %u to 60, %u to 120, latches over 50 ms: %u\n",
		    vt == VRR_VT60 ? 60 : 120, vt - 2400 - 2 - 272, vr.irq_ticks, vr.to60, vr.to120, vr.slow_all);
		return true;
	}
	vr.fails++;
	vr.v0 = vrr_frame(rd(rr.intf, rr.frames + INTF_FRAMES));
	vr.hw0 = rd(rr.intf, rr.frames + INTF_FRAMES);
	if (!vrr_irq_stage(old)) {
		vrr_stage(old);         /* no interrupt for the revert: direct, the last resort */
	}
	vr.vt = old;
	vrr_at60 = old == VRR_VT60;
	const bool back = vrr_check(old, &why2);

	printf("icevrr: %u Hz NOT taken (%s): reverted to %u Hz, %s; failure %u of 3\n", vt == VRR_VT60 ? 60 : 120, why,
	    old == VRR_VT60 ? 60 : 120, back ? "verified" : why2, vr.fails);
	if (!back || vr.fails >= 3) {
		vr.off = true;
		vrr_stage(VRR_VT120);
		vr.vt = VRR_VT120;
		vrr_at60 = false;
		printf("icevrr: OFF for this boot (%s): 120 Hz written back\n", back ? "3 failures" : "the revert was not verified");
	}
	return false;
}

#define KA_GCC_DISP_AHB_CBCR    0x00127004ull           /* kaanapali GCC 0x100000 + 0x27004 */
#define KA_DISPCC_SSIP_CBCR     0x09baa030ull           /* kaanapali DISPCC 0x09ba2000 + 0x8030 (MDP_SS_IP) */
#define KA_CBCR_OFF             (1u << 31)
#define KA_AHB_ON(v)            (!((v) & KA_CBCR_OFF) || ((v) & 3u) == 3u)

/* GCC_DISP_AHB and the SS IP branch, read only (the rule of hakios_iceland_dpu_ssip: an INTF read behind a stopped clock never completes) */
static bool
vrr_clk_ok(void)
{
	const vm_offset_t gcc = ml_io_map_unmappable((vm_offset_t)(KA_GCC_DISP_AHB_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO);
	vm_offset_t cc = 0;
	uint32_t ahb = 0, ss = 0;
	bool ok = false;

	if (gcc != 0) {
		ahb = rd(gcc, KA_GCC_DISP_AHB_CBCR & 0xfff);
		if (KA_AHB_ON(ahb) && (cc = ml_io_map_unmappable((vm_offset_t)(KA_DISPCC_SSIP_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO)) != 0) {
			ss = rd(cc, KA_DISPCC_SSIP_CBCR & 0xfff);
			ok = KA_AHB_ON(ss);
		}
	}
	printf("icevrr: clocks: gcc_disp_ahb %08x, mdss_mdp_ss_ip %08x: %s\n", ahb, ss, ok ? "on" : "NOT on: off (no INTF read)");
	if (cc) {
		ml_io_unmap(cc, 0x1000);
	}
	if (gcc) {
		ml_io_unmap(gcc, 0x1000);
	}
	return ok;
}

static void
vrr_thread(void *arg __unused, wait_result_t w __unused)
{
	for (int i = 0; i < 600 && !(d.live && native_ufs_dpu_state); i++) {      /* the direct path up (at most 60 s) */
		IOSleep(100);
	}
	/* DEVS2: the timing is read once the direct path has flipped (piano reads it at its direct flip: bondedDirect) */
	for (int i = 0; i < 1200 && d.live && vr_flip_at == 0; i++) {     /* the first flip (at most 120 s) */
		IOSleep(100);
	}
	if (!d.live || vr_flip_at == 0) {
		printf("icevrr: %s: off (no write)\n", !d.live ? "the direct path is not live" : "no flip of the direct path in 120 s");
		return;
	}
	/*
	 * vrr1 (51686690) panicked here-abouts: an external abort 21 s after the last log line, with no icevrr line at all (the first
	 * INTF read comes before the first print). So: (a) the display's AHB and SS IP branches must be on (sheng's rule, as
	 * icedpu_ssip above); (b) CTL_0 (read first, as before) must drive INTF_1 + INTF_2, the dual-DSI pair of our panel (the
	 * owner's tree: nt36536 csot,xn251, qcom,dual-dsi-mode), or no INTF is read; (c) a breadcrumb line before the first read of
	 * each INTF, so a hang names the block.
	 */
	const uint32_t act = rd(d.mdss, CTL0_INTF_ACTIVE), mst = rd(d.mdss, CTL0_INTF_MASTER);
	uint32_t per[INTF_COUNT], eng[INTF_COUNT], ln[INTF_COUNT];

	if (act != VRR_INTF_BITS || mst != 0x2u) {
		printf("icevrr: CTL_0 INTF_ACTIVE %#x, INTF_MASTER %#x: does not drive INTF_1 + INTF_2 with INTF_1 the master: off (no INTF read)\n", act, mst);
		return;
	}
	if (!vrr_clk_ok()) {
		return;
	}
	if (!hakios_iceland_dpu_vblirq_ok()) {          /* S12-018: no rate is written outside a VSYNC interrupt */
		printf("icevrr: no VSYNC interrupt (icedpu_vblirq=1 or 2 is needed, and not fallen back): off (no write)\n");
		return;
	}
	for (unsigned i = 0; i < INTF_COUNT; i++) {
		printf("icevrr: first read INTF_%u (DSI%u) pa 0x%llx (MDSS + 0x%x), CTL_0 %#x/%#x, clocks on\n", i + 1, i,
		    (unsigned long long)(MDSS_PA + VRR_INTF1 + i * INTF_STEP), VRR_INTF1 + i * INTF_STEP, act, mst);
		vr.htotal[i] = vrr_rd(i, INTF_HSYNC) >> 16;
		per[i] = vrr_rd(i, INTF_VPERIOD);
		eng[i] = vrr_rd(i, INTF_ENGINE);
		ln[i] = vrr_rd(i, INTF_LINES);
		vr.cfg[i] = vrr_rd(i, INTF_CONFIG);
		vr.fetch[i] = vrr_rd(i, INTF_PROG_FETCH);
		printf("icevrr: INTF_%u (DSI%u) found after the first flip: engine %x, htotal %u, period %u (%u lines), line %u, config "
		    "%08x (programmable fetch %s, start %08x)\n", i + 1, i, eng[i], vr.htotal[i], per[i], vr.htotal[i] ? per[i] /
		    vr.htotal[i] : 0, ln[i], vr.cfg[i], (vr.cfg[i] >> 31) ? "on" : "off", vr.fetch[i]);
	}
	const uint32_t phase = ln[0] > ln[1] ? ln[0] - ln[1] : ln[1] - ln[0];
	const char *no = act != VRR_INTF_BITS || mst != 0x2u ? "CTL_0 does not drive INTF_1 + INTF_2 with INTF_1 the master" :
	    !(eng[0] & eng[1] & 1u) ? "a timing engine is off" :
	    vr.htotal[0] == 0 || vr.htotal[0] != vr.htotal[1] ? "the two links' line lengths differ (or are 0)" :
	    per[0] != per[1] || per[0] % vr.htotal[0] != 0 ? "the two links' periods differ (or are not whole lines)" :
	    per[0] != vr.htotal[0] * VRR_VT120 ? "not 2700 lines (our 120 Hz mode)" :
	    phase > 12 && VRR_VT120 - phase > 12 ? "the two links' line counters are not in step" : NULL;

	printf("icevrr: CTL_0 INTF_ACTIVE %#x, INTF_MASTER %#x; the links %u lines apart: %s\n", act, mst, phase,
	    no ? no : "bonded, as piano's direct flip checks");
	if (no != NULL) {
		printf("icevrr: off (no write)\n");
		return;
	}
	uint32_t wd = 1;

	(void)PE_parse_boot_argn("icevrr_wd", &wd, sizeof(wd));
	vr.wd = wd != 0;
	vr.vt = VRR_VT120;
	vr.hw0 = vr.v0 = rd(rr.intf, rr.frames + INTF_FRAMES);
	vr_flip_at = mach_absolute_time();
	vr.sw_at = vrr_us();
	vr.run = true;
	printf("icevrr: on: 60 Hz after %llu ms without a flip%s, 120 Hz at the next flip; written in the VSYNC interrupt only; DSI writes 0; "
	    "watchdog %s\n", (vr.wd ? VRR_DWELL_US : VRR_IDLE_US) / 1000, vr.wd ? " and 3 s since the last switch" : "",
	    vr.wd ? "on (3 latches over 50 ms in 3 s)" : "OFF (icevrr_wd=0)");
	while (!vr.off && d.live) {
		uint64_t idle_ns = 0;

		absolutetime_to_nanoseconds(mach_absolute_time() - vr_flip_at, &idle_ns);
		const uint64_t need = vr.wd ? VRR_DWELL_US : VRR_IDLE_US;

		if (vrr_at60 && idle_ns / 1000 < VRR_IDLE_US) {
			(void)vrr_switch(VRR_VT120);            /* a flip came: the swap burst at 120 Hz */
		} else if (!vrr_at60 && idle_ns / 1000 >= need && (!vr.wd || vrr_us() - vr.sw_at >= VRR_DWELL_US)) {
			(void)vrr_switch(VRR_VT60);
			if (!vrr_at60) {
				vr_flip_at = mach_absolute_time();    /* not again before another idle spell */
			}
		}
		IOSleep(vrr_at60 ? 4 : 50);
	}
	if (vr.off && vr.wd && vr.slow >= 3) {
		printf("icevrr: WATCHDOG: %u latches over 50 ms in 3 s: icevrr OFF for this boot\n", vr.slow);
	}
	if (vrr_at60) {
		if (!vrr_irq_stage(VRR_VT120)) {
			vrr_stage(VRR_VT120);                   /* no interrupt: direct, the last resort */
		}
		vr.vt = VRR_VT120;
		vrr_at60 = false;
	}
	vr.run = false;
	printf("icevrr: ended (%s): %u to 60, %u to 120, %u failures, latches over 50 ms: %u\n", vr.off ? "off" : "the direct path stopped",
	    vr.to60, vr.to120, vr.fails, vr.slow_all);
}

/* from the refresh probe, video mode found: the thread, only with icevrr=1 */
static void
vrr_start(void)
{
	uint32_t on = 0;
	thread_t t;

	if (!PE_parse_boot_argn("icevrr", &on, sizeof(on)) || on != 1) {
		return;
	}
	/*
	 * S16 K6 DK-24 (icedpo_vrrguard, code default 1; =0 off = as before): vrr1 (13 Dec) ended in a panic, esr 0x96000010 (an external
	 * abort on an MMIO access), with icevrr=1 beside DP. The timing-engine switch of icevrr and DP-out's INTF_0 / link share the DPU
	 * and the link's clocks, which nothing has measured together, so icevrr is refused while icedp_out is on the line. Our own
	 * evidence only (DK/ITEMS.md vrr1); no other port's code.
	 */
	{
		uint32_t g = 1, o = 0;

		(void)PE_parse_boot_argn("icedpo_vrrguard", &g, sizeof(g));
		if (g != 0 && PE_parse_boot_argn("icedp_out", &o, sizeof(o)) && o != 0) {
			printf("icevrr: refused: icedp_out=%u is on the line (icedpo_vrrguard; =0 lifts it)\n", o);
			return;
		}
	}
	if (rr.video == ~0u || rr.vtotal != VRR_VT120) {
		printf("icevrr: no video timing engine at 2700 lines: off\n");
		return;
	}
	if (kernel_thread_start(vrr_thread, NULL, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
	}
}

/* the run's end, loader_return, a panic: 120 Hz back at once (no wait, no line) */
static void
vrr_home(void)
{
	if (d.mdss != 0 && vrr_at60) {
		vr.off = true;
		vrr_stage(VRR_VT120);
		vr.vt = VRR_VT120;
		vrr_at60 = false;
	}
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

	vrr_wd_latch(latched, us);      /* S12-018: icevrr's watchdog (nothing unless icevrr runs) */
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

/*
 * S12-006 (14 Dec), boot-arg icedisp_hwcur (built in =1; =0 off): the pointer on a plane of its own, so a moving pointer is a
 * register write and not a frame. Improves S11-014. Method: yzddmr6/onepluspad-2pro-macos DpuCursor (BSD-2-Clause-Patent): two layers,
 * the cursor a 256 x 256 BGRA surface on a DMA pipe above the desktop, a cursor-only swap, the glyph cleaned to the point of
 * coherency on every update, MaxNumLayers read once at login (so published only when this is armed); sheng's traps (layer 1 only
 * swaps, 128 x 128 BGRA). yz's flip protocol (v5) is NOT taken. Every value below is OUR hardware's, read live or from the Linux
 * kaanapali DPU 13 facts (GPL: facts only): DMA4 / DMA5 (CMN 0xbc000 / 0xc5000, REC0 +0x1000: catalog 0xbb000 / 0xc4000, the
 * cursor-capable pair, dpu_13_0_kaanapali.h) are the left / right mixer's cursor pipes; the mixers (OUT_SIZE half the panel wide,
 * LM_OP bit 31 the right one) and their stage 10 (BLEND_OP +0x220, source +0x224, const alpha +0x228) come from the census below;
 * premultiplied blend = FG const alpha, BG alpha the FG pixel inverted (BLEND_BG_ALPHA_FG_PIXEL | BLEND_BG_INV_ALPHA = 0x600).
 * The census is read only and refuses (the cursor stays unarmed: WindowServer keeps drawing the pointer) unless: CTL_0 drives the
 * two panel interfaces, two mixers carry the half panel, their stage 10 is empty (0xc0c0) and no CTL has DMA4 / DMA5 active.
 * A failure later is soft: the plane is switched off (restored as found) and put() says false; the desktop never depends on it.
 */
#define CUR_WIN         (2u << 20)
#define CUR_CMN(h)      (0xbc000u + (h) * 0x9000u)
#define CUR_LM(n)       (0x104000u + (n) * 0x8000u)
#define CUR_STAGE       0x220u
#define CUR_CTL(n)      (0x20000u + (n) * 0x1000u)

static struct {
	bool armed, shown;
	uint8_t lm[2];
	uint32_t lw, mask, act, op[2], fetch, pipe;
	uint32_t puts, waits;
} cur;

/* the stage back as found / the plane in */
static void
cur_stage(unsigned h, uint32_t src)
{
	const uint32_t lm = CUR_LM(cur.lm[h]) + CUR_STAGE;

	wr(d.mdss, lm + 0x04, src);
	wr(d.mdss, lm + 0x00, src == 0xc0c0 ? cur.op[h] : 0x600);
	wr(d.mdss, lm + 0x08, 0x03ff0000u);
}

/* false: a flush (the frame's or ours) still pending after ~9 ms: nothing written */
static bool
cur_ready(bool wait)
{
	for (int i = 0; wait && i < 90 && (rd(d.mdss, CTL0_FLUSH) & (d.flush_mask | cur.mask)); i++) {
		delay(100);
	}
	return !wait || !(rd(d.mdss, CTL0_FLUSH) & (d.flush_mask | cur.mask));
}

static void
cur_off(bool quiet)
{
	if (!cur.armed || !cur.shown || !d.live) {
		return;
	}
	(void)cur_ready(!quiet);
	for (unsigned h = 0; h < 2; h++) {
		cur_stage(h, 0xc0c0);
	}
	wr(d.mdss, CUR_CTL(0) + 0xfc, cur.fetch);
	wr(d.mdss, CUR_CTL(0) + 0x12c, cur.pipe);
	wr(d.mdss, CTL0_FLUSH, cur.mask);
	cur.shown = false;
}

/* read only; true: armed (the caller publishes two layers) */
bool
hakios_iceland_dpu_cursor_arm(void)
{
	static const uint8_t lmfl[4] = { 6, 7, 8, 9 };
	uint32_t k = 0, found[2] = { 0, 0 };

	if (!d.live || d.cur_l3 == 0 || cur.armed) {
		return cur.armed;
	}
	for (unsigned n = 0; n < 4; n++) {
		const uint32_t lm = CUR_LM(n), size = rd(d.mdss, lm + 0x04);

		if ((size >> 16) == d.height && (size & 0xffff) != 0 && (size & 0xffff) * 2 * 4 == d.stride && k < 2) {
			const uint32_t r = rd(d.mdss, lm) >> 31;

			if (!found[r]) {
				found[r] = 1;
				cur.lm[r] = (uint8_t)n;
				cur.lw = size & 0xffff;
				k++;
			}
		}
	}
	const uint32_t i0 = rd(d.mdss, CTL0_INTF_ACTIVE), m0 = rd(d.mdss, CTL0_INTF_MASTER);
	uint32_t busy = 0, st[2] = { 0, 0 };

	for (unsigned c = 0; c < 4; c++) {
		busy |= (rd(d.mdss, CUR_CTL(c) + 0xfc) | rd(d.mdss, CUR_CTL(c) + 0x12c)) & 0x30;
	}
	if (k == 2) {
		for (unsigned h = 0; h < 2; h++) {
			st[h] = rd(d.mdss, CUR_LM(cur.lm[h]) + CUR_STAGE + 0x04);
			cur.op[h] = rd(d.mdss, CUR_LM(cur.lm[h]) + CUR_STAGE);
		}
	}
	printf("icecur: census: INTF_ACTIVE %#x MASTER %#x, %u mixers (left LM%u right LM%u, %u px wide), stage 10 %#x %#x, DMA4/5 active in a CTL: %#x, "
	    "VIG0 format %#x unpack %#x, DMA4 %#x DMA5 %#x\n", i0, m0, k, cur.lm[0], cur.lm[1], cur.lw, st[0], st[1], busy,
	    rd(d.mdss, rec0[0]), rd(d.mdss, rec0[0] + 4), rd(d.mdss, CUR_CMN(0) + 0x1000), rd(d.mdss, CUR_CMN(1) + 0x1000));
	if (i0 != 6 || m0 != 2 || k != 2 || st[0] != 0xc0c0 || st[1] != 0xc0c0 || busy != 0 ||
	    rd(d.mdss, CUR_CMN(0) + 0x1000) == 0xffffffffu || rd(d.mdss, CUR_CMN(1) + 0x1000) == 0xffffffffu) {
		printf("icecur: the census does not match the panel's own set-up: not armed (WindowServer draws the pointer)\n");
		return false;
	}
	cur.fetch = rd(d.mdss, CUR_CTL(0) + 0xfc);
	cur.pipe = rd(d.mdss, CUR_CTL(0) + 0x12c);
	cur.mask = 1u << 17 | 1u << 13 | 1u << 14 | 1u << lmfl[cur.lm[0]] | 1u << lmfl[cur.lm[1]];
	cur.armed = true;
	printf("icecur: armed: DMA4 left / DMA5 right, stage 10, flush mask %#x\n", cur.mask);
	return true;
}

/* COUNT pages (<= 512) into the window the pipes are not using; its IOVA, or 0 */
uint32_t
hakios_iceland_dpu_cursor_map(const uint64_t *pages, unsigned count)
{
	if (!cur.armed || !d.live || count == 0 || count > CUR_WIN / 0x1000) {
		return 0;
	}
	const uint32_t win = cur.act ^ 1;
	uint64_t *l3 = table(d.cur_idx + win);

	for (unsigned i = 0; i < CUR_WIN / 0x1000; i++) {
		l3[i] = i < count ? LEAF(pages[i]) : 0;
	}
	clean((vm_offset_t)l3, 0x1000);
	tlb_all();
	return CUR_IOVA + win * CUR_WIN;
}

/* the w x h glyph at (sx, sy) of the surface at IOVA (rows stride bytes apart) shown at (x, y) of the panel (either may be negative:
 * off the edge); each half clipped to its mixer. false: not written (a flush pending; or not armed) */
bool
hakios_iceland_dpu_cursor_put(uint32_t iova, uint32_t stride, uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, int32_t x, int32_t y)
{
	if (!cur.armed || !d.live || iova < CUR_IOVA || w == 0 || h == 0 || w > 256 || h > 256 || stride < w * 4 ||
	    hakios_iceland_dpu_faulted()) {
		return false;
	}
	if (!cur_ready(true)) {
		cur.waits++;
		return false;
	}
	uint32_t fetch = cur.fetch, pipe = cur.pipe;
	const int32_t y0 = y < 0 ? 0 : y, y1 = y + (int32_t)h > (int32_t)d.height ? (int32_t)d.height : y + (int32_t)h;

	for (unsigned k = 0; k < 2; k++) {
		const int32_t x0 = (int32_t)(k * cur.lw), vl = x > x0 ? x : x0;
		const int32_t vr = x + (int32_t)w < x0 + (int32_t)cur.lw ? x + (int32_t)w : x0 + (int32_t)cur.lw;

		if (vr <= vl || y1 <= y0) {
			cur_stage(k, 0xc0c0);
			continue;
		}
		const uint32_t cm = CUR_CMN(k), r0 = cm + 0x1000, size = (uint32_t)(y1 - y0) << 16 | (uint32_t)(vr - vl);

		wr(d.mdss, cm + 0x10, 0);
		for (uint32_t q = 0x28; q <= 0x38; q += 4) {
			wr(d.mdss, cm + q, rd(d.mdss, 0x2c000u + q));
		}
		wr(d.mdss, r0 + 0x00, 0x000237ffu);             /* XRGB8888's proven format (DP-out) with the pixel's alpha (BIT 8) */
		wr(d.mdss, r0 + 0x04, 0x03020001u);             /* its unpack: B G R A in memory */
		wr(d.mdss, r0 + 0x08, 0x80000000u);
		wr(d.mdss, r0 + 0x14, size);
		wr(d.mdss, r0 + 0x18, (uint32_t)(sy + (uint32_t)(y0 - y)) << 16 | (sx + (uint32_t)(vl - x)));
		wr(d.mdss, r0 + 0x1c, size);
		wr(d.mdss, r0 + 0x20, (uint32_t)y0 << 16 | (uint32_t)(vl - x0));
		wr(d.mdss, r0 + 0x24, 0);
		wr(d.mdss, r0 + 0x28, 0);
		wr(d.mdss, r0 + 0x40, 0);
		wr(d.mdss, r0 + 0x44, 0);
		wr(d.mdss, r0 + 0x4c, iova);
		wr(d.mdss, r0 + 0x5c, stride);
		wr(d.mdss, r0 + 0x78, rd(d.mdss, rec0[0] + 0x78));
		cur_stage(k, 0xc000 | (4 + k));
		fetch |= 1u << (4 + k);
		pipe |= 1u << (4 + k);
	}
	wr(d.mdss, CUR_CTL(0) + 0xfc, fetch);
	wr(d.mdss, CUR_CTL(0) + 0x12c, pipe);
	wr(d.mdss, CTL0_FLUSH, cur.mask);
	cur.act = (iova - CUR_IOVA) / CUR_WIN;
	cur.shown = true;
	if (cur.puts++ < 3) {
		printf("icecur: put %ux%u at %d,%d (surface %u,%u stride %u, iova %#x): halves %s%s\n", w, h, x, y, sx, sy, stride, iova,
		    (fetch & 0x10) ? "L" : "-", (fetch & 0x20) ? "R" : "-");
	}
	return true;
}

void
hakios_iceland_dpu_cursor_hide(void)
{
	cur_off(false);
}


/* the run's end (reset-after's thread): the pipes back, then the bank as found, the census */
void
hakios_iceland_dpu_stop(void)
{
	vrr_home();                             /* DEVS V1: 120 Hz back first (nothing without icevrr) */
	cur_off(false);                         /* S12-006: the cursor plane back (nothing unless armed and shown) */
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
	vrr_home();                     /* DEVS V1: 120 Hz back (nothing without icevrr) */
	cur_off(true);                  /* S12-006 */
	dpo_kill(0);                    /* DP10: INTF_0's timing engine off only */
	if (d.live) {
		(void)pipes_to_panel(false);
	}
}

/* loader_return (interrupts off, no printing): as hakios_iceland_dpu_stop, quietly */
void
hakios_iceland_dpu_quiesce(void)
{
	vrr_home();                             /* DEVS V1: as hakios_iceland_dpu_stop */
	cur_off(true);                          /* S12-006 */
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
void hakios_iceland_dpu_vblirq_pause(bool pause);

static struct {
	vm_offset_t m, intf;            /* MDSS's first two pages (summary, MDP top); INTF_1's page */
	uint32_t mode, found;           /* the word (0: off); TOP EN as found */
	volatile uint32_t on, failed, seq;
	uint8_t paused;                 /* icedisp_wake: in the padding before cb */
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
		vrr_irq();                      /* S12-018: icevrr's rate, written in the interrupt (nothing without a request) */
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

/* S12-018: the VSYNC interrupt is attached and has not fallen back (icevrr's condition) */
bool
hakios_iceland_dpu_vblirq_ok(void)
{
	return vb.mode != 0 && !vb.failed;
}

/* mode 2, the display's work loop: the next vsync edge wakes it; false: the timer (failed, or not mode 2) */
bool
hakios_iceland_dpu_vblirq_arm(void)
{
	if (vb.paused) {
		return false;             /* icedisp_wake: the timer alone drives the tick while paused */
	}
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

/*
 * icedisp_wake (NativeLegacyDisplay: default on, =0 off): while the panel display is off, its vblank edge would
 * otherwise keep waking the work loop at 120 Hz for nothing. Pause masks the one-shot enable (the enable as found);
 * arm() returns false meanwhile, so the timer alone drives the tick, and the next arm() after the wake re-enables the
 * edge. Method: sheng's display standby (UniXNU GopFramebuffer 8851b4c5 / ac8a31af, UniXNU-sheng PR183,
 * BSD-2-Clause-Patent; written fresh here). Nothing when not mode 2 acting (the default: icedpu_vblirq is not on).
 */
void
hakios_iceland_dpu_vblirq_pause(bool pause)
{
	if (vb.mode != 2 || vb.failed) {
		return;
	}
	if (pause) {
		vb.paused = 1;
		if (vb.on) {
			vb.on = 0;
			vb_wr(VB_EN, vb.found);
			vb_wr(VB_CLR, VB_VSYNC | VB_UNDER);
		}
		printf("icedpu: vblirq=2: masked while the display is off\n");
	} else {
		vb.paused = 0;
		printf("icedpu: vblirq=2: unmasked at the display's wake\n");
	}
}

/* S13 NB-UF1 (bsd/dev/hakios_iceland_cpu.c uf_tick): the underruns seen at the vsync edges so far; 0 without icedpu_vblirq */
uint32_t hakios_iceland_dpu_underruns(void);
uint32_t
hakios_iceland_dpu_underruns(void)
{
	return vb.mode != 0 ? __atomic_load_n(&vb.under, __ATOMIC_RELAXED) : 0;
}

/*
 * S16-K1 C2-M11 (SURV14, OB S13-034), for hakios_iceland_backlight.c icebl_vbl: microseconds from now to just after the panel's next
 * vsync edge, from the last edge the interrupt stamped (vb.edge, read as the tick reads it) and the measured refresh (the mean of
 * the edges so far, 8333 us until 16 are seen) on the panel's own grid; 0 = not known (the interrupt is off or fell back, no edge
 * yet, or the last one is over 2 s old: the display is idle, nothing is being scanned from new frames). Read only, no register.
 * The 300 us after the edge keeps the I2C start inside the vertical blanking, not on the edge itself.
 */
uint32_t hakios_iceland_dpu_vbl_in_us(void);
uint32_t
hakios_iceland_dpu_vbl_in_us(void)
{
	if (vb.mode == 0 || vb.failed) {
		return 0;
	}
	const uint32_t s = __atomic_load_n(&vb.seq, __ATOMIC_ACQUIRE);
	const uint64_t e = __atomic_load_n(&vb.edge, __ATOMIC_RELAXED);

	__atomic_thread_fence(__ATOMIC_ACQUIRE);
	if (e == 0 || (s & 1) != 0 || s != __atomic_load_n(&vb.seq, __ATOMIC_RELAXED)) {
		return 0;
	}
	const uint64_t now = mach_absolute_time();
	if (now <= e || vb_us(now - e) > 2000000u) {
		return 0;
	}
	const uint32_t frames = vb.frames;
	uint64_t per = frames >= 16 ? vb.dsum / frames : 8333;
	if (per < 4000 || per > 20000) {
		per = 8333;
	}
	const uint64_t el = vb_us(now - e), k = el / per + 1;
	return (uint32_t)(k * per - el + 300);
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
 * 2560 pixels a line (DEFAULT_DPU_OUTPUT_LINE_WIDTH); wider needs LM_4 + LM_5 + MERGE_3D_2: DPX item 2 (8 Dec, owner yes to
 * this write kind), icedpo_4k=1 (built in): a mode wider than 2560 runs on the LM pair (lm & ~1, +1; catalog lm_pair) fed by
 * the DMA pair (pipe, pipe ^ 1), each its half of the same frame (SRC_XY x = w / 2, stride w x 4), PINGPONG_4 / 5 into
 * MERGE_3D_2 (LM_6 / 7: MERGE_3D_3; catalog 0x165000 / 0x166000 + 0x1000) in BLEND_3D_H_ROW_INT, CTL_1's MERGE_3D_ACTIVE
 * (0x0e4) / MERGE_3D_FLUSH (0x100, flush bit 23); the link's wide bus (two pixels a clock) as Linux's for kaanapali DP
 * (Linux ca263e6f, f739c596, 20206399, dpu_hw_merge3d.c, dpu_hw_ctl.c; facts only; sheng has no DP-out). 3840 x 2160 x 4 =
 * 8100 pages fits a 32 MiB half (8192).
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
#define DPO_M3D(i)      (0x164000u + (i) * 0x1000u)     /* DPX item 2: MERGE_3D_<i> (catalog 0x163000 + i x 0x1000, i <= 3) */
#define DPO_M3D_FLUSH   23                              /* CTL flush bit MERGE_3D_IDX (dpu_hw_ctl.c:54) */
#define DPO_J           176
#define DPO_PAGES       8192u

typedef int (*dpo_prep_t)(void *ctx, const struct hakios_dp_link *l, uint64_t *pages, uint32_t max, uint32_t *count);
typedef void (*dpo_plug_t)(void *ctx, int on);
typedef int (*dpo_back_t)(void *ctx, uint64_t *pages, uint32_t max, uint32_t *count);   /* DISP3 kit 3 */
uint32_t hakios_iceland_dpout_max_width(void);
int hakios_iceland_dpout_register_back(dpo_back_t back);
int hakios_iceland_dpout_target(uint32_t wait_us);
int hakios_iceland_dpout_present(uint32_t half);
void hakios_iceland_dpout_stats(uint32_t *out, uint32_t n);
void hakios_iceland_dpout_start(void);
int hakios_iceland_dpout_register(void *ctx, dpo_prep_t prep, dpo_plug_t plug);
int hakios_iceland_dpout_lazy(void (*create)(void));
int hakios_iceland_dpout_set_mode(uint32_t index);

static const uint8_t dpo_dma_flush[4] = { 11, 12, 24, 25 };
static const uint8_t dpo_lm_flush[8] = { 6, 7, 8, 9, 10, 20, 21, 27 };

static struct dpo {
	uint32_t bits, pipe, lm, fake;
	uint32_t pipe2, lm1, lm2, m3d;  /* DPX item 2 (merged only): the right half's DMA pipe, the left / right mixers, MERGE_3D's index */
	bool dry, tested, merged, desk, once, recover, quiet;  /* desk = the desktop step has run for this link (cleared in dpo_off); once = icedpo_once (default 1); recover = icedpo_recover (default 1) */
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
	void (*create)(void);           /* icedpo_lazyreg: makes the second display, once, at the first link up with modes */
	/* DISP3 kit 3 (icedpo_dbuf): the back buffer's pages (window half 0) and its lister; on = half 0 holds it (set after the
	 * self-test's pattern is gone); shown = the half SRC0 names; pending = its flip not seen latched yet */
	dpo_back_t back;
	uint64_t *pages2;
	uint32_t count2, bits2;         /* bits2: icedpo_dbuf (1, 2 strict) */
	volatile uint32_t on2, shown, pending;
	uint32_t flip_f;                /* INTF_0's FRAME_COUNT read right before the flip's flush */
	uint32_t consec, rearm;         /* consecutive latch timeouts now; flush re-issues done for this stuck flip */
	uint64_t flip_at;
	uint32_t st[10];                /* flips, latch waits, waited max us, latch max us, timeouts, busy, underruns seen, NOT read back; st[8] = stuck-flip recoveries (late latch accepted or flush re-issued), st[9] = longest run of consecutive latch timeouts */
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
	const struct dpo *o = dpo;

	if (o->merged) {                /* DPX item 2: both pipes, both mixers, MERGE_3D (its own mask in CTL +0x100) */
		return 1u << dpo_dma_flush[o->pipe] | 1u << dpo_dma_flush[o->pipe2] | 1u << dpo_lm_flush[o->lm1] |
		       1u << dpo_lm_flush[o->lm2] | 1u << DPO_M3D_FLUSH | 1u << 17 | 1u << 31;
	}
	return 1u << dpo_dma_flush[o->pipe] | 1u << dpo_lm_flush[o->lm] | 1u << 17 | 1u << 31;
}

/* DPX item 2: CTL_1's flush; merged, MERGE_3D's mask first (CTL_MERGE_3D_FLUSH 0x100, dpu_hw_ctl.c:147-149) */
static void
dpo_ctl_flush(uint32_t bits)
{
	if (dpo->merged && (bits & (1u << DPO_M3D_FLUSH))) {
		wr(d.mdss, DPO_CTL(1) + 0x100, 1u << dpo->m3d);
	}
	wr(d.mdss, DPO_CTL(1) + 0x18, bits);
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
	dpo_ctl_flush(dpo_flush_bits());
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
	/* DPX item 2, merged: both mixers, both pipes and MERGE_3D (CTL_MERGE_3D_ACTIVE 0x0e4) must be free */
	const uint32_t lms = o->merged ? (1u << o->lm1 | 1u << o->lm2) : 1u << o->lm;
	const uint32_t pipes = o->merged ? (1u << o->pipe | 1u << o->pipe2) : 1u << o->pipe, m3 = o->merged ? 1u << o->m3d : 0;

	for (uint32_t c = 0; c < 6; c++) {
		const uint32_t b = DPO_CTL(c), intf = rd(d.mdss, b + 0xf4), layer = rd(d.mdss, b + 0x130);
		const uint32_t pipe = rd(d.mdss, b + 0x12c), fetch = rd(d.mdss, b + 0xfc), merge = m3 ? rd(d.mdss, b + 0xe4) : 0;

		if (intf == ~0u || (intf & 1) || (layer & lms) || ((pipe | fetch) & pipes) || (merge & m3) ||
		    (c == 1 && (intf | layer | pipe | fetch | merge) != 0)) {   /* (ctl1's flush may stay pending after an undo: no claim) */
			printf("icedpo: REFUSED: ctl%u intf %x layer %x pipe %x fetch %x merge_3d %x (INTF_0, LMs %x, DMAs %x, MERGE_3D %x, "
			    "ctl1 idle)\n", c, intf, layer, pipe, fetch, merge, lms, pipes, m3);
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

/*
 * DISP3 kit 6 (8 Dec, owner's yes 8 Dec for the DP bandwidth vote), boot-arg icedpo_bw=1 (built in; =0 on a line: no vote,
 * as before): the display's MM0 (qns_mem_noc_hf, the mdp0-mem path's BCM) vote counts the DP head. Method: Linux
 * dpu_core_perf (GPL; facts only, re-implemented): per plane src_w x vtotal x fps x 4 B, its prefill (x 35 lines over
 * vbp + vpw, or over vbp + vpw + vfp when that is under 35, else over 35) when larger, the heads summed, x 1.2
 * (bw_inefficiency 120), AB in kB/s, IB the 800000 kB/s floor (min_dram_ib), one path; icc-rpmh's bcm_aggregate: AB x width
 * / (buswidth 32 x 2 channels) and IB x width / 32, x 1000 / unit. Sheng: votes no interconnect for its scan-out (the boot
 * chain's settings stay). Values from our hardware: MM0's address, unit and width from cmd-db (hakios_iceland_rpmh_bcm_aux),
 * the panel's 144 Hz mode of our nt36536 (3392 wide, vtotal 2480, vbp + vpw 54: its larger share), the link's chosen mode.
 * Sent from the APPS RSC (hakios_iceland_rpmh_bcm_cmd, this RSC's MM0 vote replaced in place) before INTF_0 starts; on
 * the link's end (dpo_off, not the quiet paths) the panel's share alone (never 0: the panel keeps its bandwidth). MM0 only:
 * no MC0 (iceddr_disp / iceusbh_ddr keep DDR's), no SH0, nothing of the LLCC.
 */
extern int hakios_iceland_rpmh_bcm_cmd(const char *name, uint32_t cmd);
extern int hakios_iceland_rpmh_bcm_aux(const char *name, uint32_t *unit, uint32_t *width);

static uint64_t
dpo_bw_head(uint64_t w, uint64_t vtotal, uint64_t mhz, uint64_t vfp, uint64_t vpw, uint64_t vbp)
{
	const uint64_t bw = w * vtotal * mhz * 4 / 1000;        /* B/s */
	uint64_t prefill;

	if (vbp + vpw > 35) {
		prefill = bw * 35 / (vbp + vpw);
	} else if (vbp + vpw + vfp < 35) {
		prefill = vbp + vpw + vfp ? bw * 35 / (vbp + vpw + vfp) : bw;
	} else {
		prefill = bw;
	}
	return prefill > bw ? prefill : bw;
}

static void
dpo_bw(bool dp)
{
	static int on = -1;
	static uint32_t unit, width;

	if (on < 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icedpo_bw", &v, sizeof(v));
		on = v == 1 && hakios_iceland_rpmh_bcm_aux("MM0", &unit, &width) == 0 && unit != 0 && width != 0;
		printf("icedpo_bw: MM0 %s (unit %u, width %u)\n", on ? "voted" : "NOT voted (off, or no cmd-db data)", unit, width);
	}
	if (on != 1) {
		return;
	}
	/*
	 * SURV10G K1 (display G6): the panel term from OUR readback, not the 144 Hz mode of the owner's tree. The refresh lock reads
	 * the running timing engine: 700 x 2700 (INTF_VSYNC_PERIOD_F0 0x1cd6d0 / HSYNC_CTL 700; run i78s, 8333.26 us a frame = 120 Hz;
	 * 5400 lines is the icevrr idle timing, 60 Hz). The panel runs 120 Hz (3392 wide, 2400 + vfp 26 + vpw 2 + vbp 272 = 2700): its
	 * share is 3392 x 2700 x 120 x 4 B, whichever of the two the readback shows (the vote stays at the 120 Hz level at idle too).
	 * Without that readback (no video timing engine found) the older 144 Hz term stays, the larger one.
	 */
	const bool run120 = rr.video != ~0u && (rr.vtotal == 2700 || rr.vtotal == 5400);
	const uint64_t panel = run120 ? dpo_bw_head(3392, 2700, 120000, 26, 2, 272) : dpo_bw_head(3392, 2480, 144000, 26, 2, 52);
	uint64_t head = 0;
	if (dp && dpo != NULL) {
		const struct hakios_dp_mode *m = &dpo->l.modes[dpo->l.chosen];

		head = dpo_bw_head(m->hdisplay, (uint64_t)m->vdisplay + m->vfp + m->vsync + m->vbp, m->vrefresh_mhz, m->vfp,
		    m->vsync, m->vbp);
	}
	const uint64_t kbps = (panel + head) * 120 / 100 / 1000, ib = 800000;
	uint64_t ab = (kbps * width / (32 * 2) * 1000 + unit - 1) / unit, iv = (ib * width / 32 * 1000 + unit - 1) / unit;

	ab = ab > 0x3fff ? 0x3fff : ab;
	iv = iv > 0x3fff ? 0x3fff : iv;
	const uint32_t cmd = 1u << 30 | 1u << 29 | (uint32_t)ab << 14 | (uint32_t)iv;
	const int r = hakios_iceland_rpmh_bcm_cmd("MM0", cmd);
	printf("icedpo_bw: MM0 AB %llu kB/s (panel %llu %s + DP %llu B/s, x 1.2), IB %llu kB/s: cmd %#x %s (%d)\n", kbps, panel,
	    run120 ? "from the 120 Hz readback" : "from the 144 Hz mode", head, ib, cmd, r == 0 ? "sent" : "NOT sent", r);
}

/* the pipeline on, scanning window half HALF (COUNT pages), for the link's chosen mode; with the lock */
static bool
dpo_start(uint32_t half, uint32_t count)
{
	struct dpo *o = dpo;
	const struct hakios_dp_mode *m = &o->l.modes[o->l.chosen];
	const uint32_t w = m->hdisplay, h = m->vdisplay;
	const uint32_t c1 = DPO_CTL(1), in = DPO_INTF0;
	struct dpo_t t;

	/* DPX item 2 (icedpo_4k): wider than one mixer = two: LM_4 + LM_5 (or 6 + 7, the catalog's lm_pair) into MERGE_3D_2 (3)
	 * by PINGPONG_4 / 5 (6 / 7), each mixer fed its half by its own DMA pipe (the pair's other pipe for the right half) */
	o->merged = w > DPO_MAXW;
	o->lm1 = o->lm & ~1u;
	o->lm2 = o->lm1 + 1;
	o->pipe2 = o->pipe ^ 1u;
	o->m3d = 2 + (o->lm1 - 4) / 2;
	const uint32_t nh = o->merged ? 2 : 1, hw = w / nh, hsize = (uint32_t)h << 16 | hw;
	const uint32_t mux = o->merged ? o->lm1 : o->lm;

	if (w > hakios_iceland_dpout_max_width() || (o->merged && (w & 1)) || (uint64_t)w * h * 4 > DPO_HALF || m->interlaced ||
	    count < (uint64_t)w * h * 4 / 0x1000) {
		printf("icedpo: REFUSED: %ux%u%s (<= %u wide: %s; <= 32 MiB; %u pages)\n", w, h, m->interlaced ? "i" : "",
		    hakios_iceland_dpout_max_width(), hakios_iceland_dpout_max_width() > DPO_MAXW ? "two layer mixers, an even width" :
		    "one layer mixer", count);
		return false;
	}
	dpo_timing(m, o->l.wide_bus, &t);
	if (o->merged) {
		printf("icedpo: start: %ux%u@%u.%03u, %u kHz%s; DMA%u > LM_%u + DMA%u > LM_%u (right) > PP_%u + PP_%u > MERGE_3D_%u > INTF_0 "
		    "on CTL_1; %s at %#x\n", w, h, m->vrefresh_mhz / 1000, m->vrefresh_mhz % 1000, m->pclk_khz, o->l.wide_bus ? " (wide bus)" :
		    "", o->pipe, o->lm1, o->pipe2, o->lm2, o->lm1, o->lm2, o->m3d, half ? "the second display" : "the self-test pattern",
		    DPO_IOVA + half * DPO_HALF);
	} else {
		printf("icedpo: start: %ux%u@%u.%03u, %u kHz%s; DMA%u > LM_%u > PP_%u > INTF_0 on CTL_1; %s at %#x\n", w, h,
		    m->vrefresh_mhz / 1000, m->vrefresh_mhz % 1000, m->pclk_khz, o->l.wide_bus ? " (wide bus)" : "", o->pipe, o->lm, o->lm,
		    half ? "the second display" : "the self-test pattern", DPO_IOVA + half * DPO_HALF);
	}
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
	    rd(d.mdss, in + 0x04), rd(d.mdss, in + 0x25c), rd(d.mdss, in + 0xac), rd(d.mdss, DPO_DMA(o->pipe) + 0x1000),
	    rd(d.mdss, DPO_DMA(o->pipe) + 0x1014), rd(d.mdss, DPO_DMA(o->pipe) + 0x104c), rd(d.mdss, DPO_LM(mux)),
	    rd(d.mdss, DPO_LM(mux) + 0x04), rd(d.mdss, DPO_LM(mux) + 0x14), rd(d.mdss, rec0[0]), rd(d.mdss, rec0[0] + 0x04),
	    rd(d.mdss, rec0[0] + 0x78));
	if (o->merged) {
		printf("icedpo: as found (merged): dma%u rec0 fmt %08x size %08x; lm_%u op %08x out %08x; merge_3d_%u mux %08x mode %08x; "
		    "ctl1 merge_3d active %08x\n", o->pipe2, rd(d.mdss, DPO_DMA(o->pipe2) + 0x1000), rd(d.mdss, DPO_DMA(o->pipe2) + 0x1014),
		    o->lm2, rd(d.mdss, DPO_LM(o->lm2)), rd(d.mdss, DPO_LM(o->lm2) + 0x04), o->m3d, rd(d.mdss, DPO_M3D(o->m3d)),
		    rd(d.mdss, DPO_M3D(o->m3d) + 0x04), rd(d.mdss, c1 + 0xe4));
	}
	const uint32_t iova = dpo_map(half, o->pages, count);
	if (iova == 0) {
		return false;
	}
	for (uint32_t k = 0; k < nh; k++) {
		/* the k-th half (merged: k 0 left, 1 right; else the whole line) */
		const uint32_t pipe = k ? o->pipe2 : o->pipe, sb = DPO_DMA(pipe), r0 = sb + 0x1000;
		const uint32_t lm = DPO_LM(o->merged ? (k ? o->lm2 : o->lm1) : o->lm);

		/* SSPP DMA<n>, REC0 (solo); merged: its half of the same frame (SRC_XY's x, the full line's stride; dpu_hw_sspp
		 * setup_rects: the plane split per mixer as dpu_plane's two pipes) */
		dpo_w(sb + 0x10, 0);                                    /* CMN MULTI_REC_OP_MODE: solo */
		for (uint32_t q = 0x28; q <= 0x38; q += 4) {            /* CMN QOS_CTRL, DANGER, SAFE, CREQ 0/1: the panel's VIG0's */
			dpo_w(sb + q, rd(d.mdss, DPO_VIG0 + q));
		}
		dpo_w(r0 + 0x00, 0x000236ffu);                          /* SRC_FORMAT: XRGB8888 */
		dpo_w(r0 + 0x04, 0x03020001u);                          /* UNPACK: B G R X in memory ('BGRA') */
		dpo_w(r0 + 0x08, 0x80000000u);                          /* OP_MODE: PE_OVERRIDE, no flip */
		dpo_w(r0 + 0x14, hsize);                                /* SRC_SIZE */
		dpo_w(r0 + 0x18, k * hw);                               /* SRC_XY */
		dpo_w(r0 + 0x1c, hsize);                                /* OUT_SIZE */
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
		/* LM: out size, no split (merged: bit 31 the right mixer, dpu_hw_lm.c:73-83), border black as the base, stage 0 =
		 * the pipe, opaque, alpha 0x3ff; stages 1-10 empty */
		dpo_w(lm + 0x00, (rd(d.mdss, lm) & ~(1u << 31)) | (k ? 1u << 31 : 0));
		dpo_w(lm + 0x04, hsize);
		dpo_w(lm + 0x14, 0xc0c0);
		dpo_w(lm + 0x1c, 0);
		dpo_w(lm + 0x20, 0);
		dpo_w(lm + 0x40, 0x100);
		dpo_w(lm + 0x44, 0xc000 | pipe);
		dpo_w(lm + 0x48, 0x03ff0000);
		for (uint32_t s = 1; s <= 10; s++) {
			if (rd(d.mdss, lm + 0x44 + s * 0x30) != 0xc0c0) {
				dpo_w(lm + 0x44 + s * 0x30, 0xc0c0);
			}
		}
	}
	if (o->merged) {
		/* MERGE_3D: BLEND_3D_H_ROW_INT (2): MODE = BIT(0) | (2 - 1) << 1 (dpu_hw_merge3d.c:19-33; the mode
		 * dpu_encoder_helper_get_3d_blend_mode gives two mixers, no DSC); MUX left as found (Linux writes it only at off) */
		dpo_w(DPO_M3D(o->m3d) + 0x04, 0x3);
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
	dpo_w(in + 0x25c, (rd(d.mdss, in + 0x25c) & ~0xfu) | mux);     /* merged: the left PINGPONG (dpu_encoder's master pp) */
	/* CTL_1: video mode, INTF_0, the pipe(s), the mixer(s) (merged: MERGE_3D active, intf_cfg_v1 dpu_hw_ctl.c:575-618); then
	 * the flush and the timing engine */
	dpo_w(c1 + 0x14, 0xfu << 28);
	dpo_w(c1 + 0xf4, 1);
	if (o->merged) {
		dpo_w(c1 + 0xe4, 1u << o->m3d);
		dpo_w(c1 + 0xfc, 1u << o->pipe | 1u << o->pipe2);
		dpo_w(c1 + 0x12c, 1u << o->pipe | 1u << o->pipe2);
		dpo_w(c1 + 0x130, 1u << o->lm1 | 1u << o->lm2);
	} else {
		dpo_w(c1 + 0xfc, 1u << o->pipe);
		dpo_w(c1 + 0x12c, 1u << o->pipe);
		dpo_w(c1 + 0x130, 1u << o->lm);
	}
	dpo_bw(true);                                           /* DISP3 kit 6: MM0 counts the DP head before its first fetch */
	wr(d.mdss, c1 + 0x110, 1);
	dpo_ctl_flush(dpo_flush_bits());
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
	const uint32_t bit = 1u << dpo_dma_flush[o->pipe] | (o->merged ? 1u << dpo_dma_flush[o->pipe2] : 0), c1 = DPO_CTL(1);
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
	if (o->merged) {
		dpo_w(DPO_DMA(o->pipe2) + 0x1000 + 0x4c, iova); /* DPX item 2: the right half's pipe reads the same frame */
	}
	wr(d.mdss, c1 + 0x18, bit);
	for (; ms < 100 && (rd(d.mdss, c1 + 0x18) & bit); ms++) {
		IOSleep(1);
	}
	printf("icedpo: flip to %#x: %s after %u ms\n", iova, (rd(d.mdss, c1 + 0x18) & bit) ? "NOT latched" : "latched", ms);
	o->half = half;
	return true;
}

/*
 * DISP3 kit 3 (8 Dec, owner yes: ~33 MB more wired RAM at 4K), boot-arg icedpo_dbuf=1 (built in; =0 on a line: one buffer, as
 * before; =2: the strict release, below): DP-out double buffered. SURV8 MIRROR-EXTENDED.md 2 causes 1 and 3: the DMA pipe
 * scanned the one RAM surface that each swap's CPU copy rewrote (tearing, flicker on motion) and that a blank swap filled black
 * (black flashes). Now the display copies (and blanks) into the buffer NOT on the screen, then flips: SRC0_ADDR of the DMA
 * pipe (both pipes of a merged 4K mode) to that buffer's window half and CTL_1's flush of the pipe bits; the flip latches at
 * INTF_0's next vblank (the flush bits clear and FRAME_COUNT moved, SRC0 read back), and the buffer that was on the screen is
 * written again only after that (hakios_iceland_dpout_target waits for it, at most WAIT_US, else the frame is dropped: a
 * buffer on the screen is never rewritten). icedpo_dbuf=2 waits one more frame after the latch (the old frame may still be
 * fetched right after the flush reads 0: jstockdale/ubuntu-oneplus-pad-4 b4be056, our tablet, GPL: the fact only).
 * Method: piano's PianoDpu DP scan-out (lenzhang/UniXNU-xiaomipad8pro 3b3262a / 7eb5378, DpuDpScanout.cpp present / latch:
 * a guarded slot, present() refuses the slot on the screen, stage SRC0 + flush, latch = INTF_0's frame counter and SRC0 read
 * back on both SSPPs; GPL-2.0-or-later: method only, nothing copied). Sheng has no DP-out (its GopFramebuffer d0848aa latches
 * the panel only). Values ours: the two 32 MiB halves of DPO_IOVA (half 1 the display's own surface, half 0 the back buffer,
 * the self-test's half once its 10 s are over), INTF_0 FRAME_COUNT +0x0ac, CTL_1 FLUSH +0x018, TOP status bit 24 (INTF_0's
 * underrun, counted here at each swap and cleared, as dpo_watch does). Called from the display's work loop: the lock only by
 * try (the watch thread holds it while it asks the display's work loop for prep / plug): busy = the frame is dropped.
 */
static uint32_t
dpo_dma_bits(void)
{
	return 1u << dpo_dma_flush[dpo->pipe] | (dpo->merged ? 1u << dpo_dma_flush[dpo->pipe2] : 0);
}

static void
dpo_back_on(void)
{
	struct dpo *o = dpo;

	if (o->count2 == 0 || !o->hw) {
		return;
	}
	if (!o->dry && dpo_map(0, o->pages2, o->count2) == 0) {
		printf("icedpo: dbuf: the back buffer not mapped: single buffer\n");
		return;
	}
	o->shown = 1;
	o->pending = 0;
	o->on2 = 1;
	printf("icedpo: dbuf: back buffer in half 0 at %#x (%u pages); copies go to the buffer not on the screen, flips latch at "
	    "INTF_0's vblank%s\n", DPO_IOVA, o->count2, o->bits2 == 2 ? ", released one frame after the latch" : "");
}

/* with the lock (taken by try for at most ~2 ms: the watch thread may be waiting on our work loop) */
static bool
dpo_trylock(void)
{
	for (int i = 0; i < 20; i++) {
		if (lck_mtx_try_lock(dpo->mtx)) {
			return true;
		}
		delay(100);
	}
	dpo->st[5]++;
	return false;
}

/* the buffer the next frame may be written to (0 / 1), with the lock: the one not on the screen once the last flip latched */
/* Recovery (icedpo_recover, default on), after yzddmr6/onepluspad-2pro-macos 98c96428 "recover per frame" (BSD-2-Clause-Patent; written fresh): a flush
 * that does not latch in time refuses only that frame; after 3 consecutive timeouts read back and recover below. */
/* bank fsr 00000400 (seen every 60 s in the i78s log) is the FSR FORMAT field (bits 10:9, see FSR_FAULT's comment), not a fault: FSR_FAULT excludes it. */
static int
dpo_target_locked(uint32_t wait_us)
{
	struct dpo *o = dpo;
	const uint64_t t0 = mach_absolute_time();
	uint64_t ns = 0;
	bool waited = false;

	if (o->recover && o->l.chosen < o->l.n_modes) {	/* never wait longer than 2 frame periods for a latch (but at least 8 ms) */
		const struct hakios_dp_mode *m = &o->l.modes[o->l.chosen];

		if (m->vrefresh_mhz != 0) {
			const uint64_t period_us = 1000000000ull / m->vrefresh_mhz;
			uint64_t eff = 2 * period_us;

			if (eff < 8000) {
				eff = 8000;
			}
			if (eff < wait_us) {
				wait_us = (uint32_t)eff;
			}
		}
	}

	if (!o->dry) {
		const uint32_t top = rd(d.mdss, DPO_TOP_STATUS);

		if (top & DPO_UNDER) {          /* INTF_0's underrun since the last look (cleared, as dpo_watch does) */
			wr(d.mdss, DPO_TOP_CLEAR, DPO_UNDER);
			o->under++;
			o->st[6]++;
		}
	}
	while (o->pending) {
		if (o->dry) {
			o->pending = 0;
			break;
		}
		const uint32_t f = rd(d.mdss, DPO_INTF0 + 0xac);
		const bool flushed = (rd(d.mdss, DPO_CTL(1) + 0x18) & dpo_dma_bits()) == 0;

		if (flushed && f - o->flip_f >= (o->bits2 == 2 ? 2u : 1u)) {
			const uint32_t want = DPO_IOVA + o->shown * DPO_HALF;

			if (rd(d.mdss, DPO_DMA(o->pipe) + 0x1000 + 0x4c) != want ||
			    (o->merged && rd(d.mdss, DPO_DMA(o->pipe2) + 0x1000 + 0x4c) != want)) {
				o->st[7]++;             /* SRC0 does not read back as flipped: say so, count it, go on */
			}
			absolutetime_to_nanoseconds(mach_absolute_time() - o->flip_at, &ns);
			if (ns / 1000 > o->st[3]) {
				o->st[3] = (uint32_t)(ns / 1000);
			}
			o->pending = 0;
			o->consec = 0;
			o->rearm = 0;
			break;
		}
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
		if (ns / 1000 >= wait_us) {
			o->st[4]++;
			if (o->recover) {	/* a timeout refuses only this frame; 3 in a row mean the flip is stuck: recover */
				o->consec++;
				if (o->consec > o->st[9]) {
					o->st[9] = o->consec;
				}
				if (o->consec >= 3) {
					const uint32_t want = DPO_IOVA + o->shown * DPO_HALF;
					const bool src0 = rd(d.mdss, DPO_DMA(o->pipe) + 0x1000 + 0x4c) == want &&
					    (!o->merged || rd(d.mdss, DPO_DMA(o->pipe2) + 0x1000 + 0x4c) == want);
					const uint32_t cur = rd(d.mdss, DPO_INTF0 + 0xac);

					if (src0 && cur != o->flip_f) {	/* late latch: the DPU kept scanning and took the address, it is on screen */
						o->pending = 0;
						o->st[8]++;
						o->consec = 0;
						o->rearm = 0;
						printf("icedpo: dbuf: late latch accepted (SRC0 reads back, frames moved)\n");
						break;
					} else if (o->rearm == 0) {	/* not taken: re-issue the flush once for this flip */
						wr(d.mdss, DPO_CTL(1) + 0x18, dpo_dma_bits());
						o->flip_f = rd(d.mdss, DPO_INTF0 + 0xac);
						o->flip_at = mach_absolute_time();
						o->rearm = 1;
						o->st[8]++;
						printf("icedpo: dbuf: flip not latched after %u timeouts: flush re-issued\n", o->consec);
					} else {	/* stuck even after the re-issue: single buffer (on2 = 0, so this runs once per plug) */
						o->on2 = 0;
						o->pending = 0;
						o->consec = 0;
						o->rearm = 0;
						/* the display writes its own surface (half 1) from now on: best effort, point the scan-out back at it */
						wr(d.mdss, DPO_DMA(o->pipe) + 0x1000 + 0x4c, DPO_IOVA + DPO_HALF);
						if (o->merged) {
							wr(d.mdss, DPO_DMA(o->pipe2) + 0x1000 + 0x4c, DPO_IOVA + DPO_HALF);
						}
						wr(d.mdss, DPO_CTL(1) + 0x18, dpo_dma_bits());
						o->shown = 1;
						printf("icedpo: dbuf: stuck flip, single buffer\n");
						return -1;
					}
				}
			}
			return -3;
		}
		waited = true;
		delay(100);
	}
	if (waited) {
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
		o->st[1]++;
		if (ns / 1000 > o->st[2]) {
			o->st[2] = (uint32_t)(ns / 1000);
		}
	}
	return (int)(o->shown ^ 1);
}

/* DISP3 kit 3: the second display's back-buffer lister (NativeLegacyDisplay, icedpo_dbuf); called once at its start */
int
hakios_iceland_dpout_register_back(dpo_back_t back)
{
	if (dpo == NULL || !(dpo->bits & 1)) {
		return -1;
	}
	lck_mtx_lock(dpo->mtx);
	if (dpo->pages2 == NULL) {
		dpo->pages2 = kalloc_data(DPO_PAGES * sizeof(uint64_t), Z_WAITOK | Z_ZERO);
	}
	dpo->back = dpo->pages2 != NULL ? back : NULL;
	dpo->bits2 = 1;
	(void)PE_parse_boot_argn("icedpo_dbuf", &dpo->bits2, sizeof(dpo->bits2));
	lck_mtx_unlock(dpo->mtx);
	return dpo->back != NULL ? 0 : -1;
}

/*
 * The buffer the display may write the next frame into: 0 (half 0, the back buffer) or 1 (half 1, its own surface); -1 no
 * double buffer now (one buffer: write the own surface, as before; also while unplugged or during the self-test); -2 the lock
 * was busy, -3 the last flip did not latch within WAIT_US: drop the frame.
 */
int
hakios_iceland_dpout_target(uint32_t wait_us)
{
	int r = -1;

	if (dpo == NULL || !dpo->on2) {
		return -1;
	}
	if (!dpo_trylock()) {
		return -2;
	}
	if (dpo->hw && dpo->on2) {
		r = dpo_target_locked(wait_us);
	}
	lck_mtx_unlock(dpo->mtx);
	return r;
}

/* HALF (written, cleaned) to the screen: SRC0 + CTL_1's flush; the latch is seen by the next target. 0 done, <0 not flipped */
int
hakios_iceland_dpout_present(uint32_t half)
{
	struct dpo *o = dpo;
	int r = -1;

	if (o == NULL || !o->on2 || half > 1) {
		return -1;
	}
	if (!dpo_trylock()) {
		return -2;
	}
	if (o->hw && o->on2 && !o->pending && half != o->shown) {
		if (!o->dry) {
			const uint32_t iova = DPO_IOVA + half * DPO_HALF;

			wr(d.mdss, DPO_DMA(o->pipe) + 0x1000 + 0x4c, iova);     /* (journalled at the start: the undo puts it back) */
			if (o->merged) {
				wr(d.mdss, DPO_DMA(o->pipe2) + 0x1000 + 0x4c, iova);
			}
			o->flip_f = rd(d.mdss, DPO_INTF0 + 0xac);
			o->flip_at = mach_absolute_time();
			wr(d.mdss, DPO_CTL(1) + 0x18, dpo_dma_bits());
		}
		o->shown = half;
		o->half = half;
		o->pending = 1;
		o->st[0]++;
		r = 0;
	}
	lck_mtx_unlock(o->mtx);
	return r;
}

/*
 * DISP3 kit 5 (icedpo_vsync, NativeLegacyDisplay's DP-out tick): INTF_0's frame counter, the time since its frame began (its
 * line counter INTF_LINE_COUNT +0x0b0 in lines of the running mode, each htotal / pclk long) and the frame's period (htotal x
 * vtotal / pclk) of the mode the link runs. Read only, no lock (two register reads; the mode is only replaced by the watch
 * thread while INTF_0 is off). False: INTF_0 not scanning (unplugged, off, QEMU's dry run).
 */
bool hakios_iceland_dpout_refresh(uint32_t *frame, uint64_t *since_ns, uint64_t *period_ns);

bool
hakios_iceland_dpout_refresh(uint32_t *frame, uint64_t *since_ns, uint64_t *period_ns)
{
	const struct dpo *o = dpo;

	if (o == NULL || !o->hw || o->dry || o->l.chosen >= o->l.n_modes) {
		return false;
	}
	const struct hakios_dp_mode *m = &o->l.modes[o->l.chosen];
	const uint64_t ht = (uint64_t)m->hdisplay + m->hfp + m->hsync + m->hbp, vt = (uint64_t)m->vdisplay + m->vfp + m->vsync + m->vbp;

	if (m->pclk_khz == 0 || vt == 0) {
		return false;
	}
	const uint32_t f = rd(d.mdss, DPO_INTF0 + 0xac), line = rd(d.mdss, DPO_INTF0 + 0xb0);

	if (line >= vt) {
		return false;
	}
	*frame = f;
	*since_ns = (uint64_t)line * ht * 1000000ull / m->pclk_khz;
	*period_ns = ht * vt * 1000000ull / m->pclk_khz;
	return true;
}

/* the counters for the display's report: flips, latch waits, longest wait (us), longest flip-to-latch (us), latch timeouts,
 * busy, underruns seen at a swap, SRC0 not read back */
void
hakios_iceland_dpout_stats(uint32_t *out, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		out[i] = dpo != NULL && i < 10 ? dpo->st[i] : 0;
	}
}

/* the timing engine off, a frame's wait, the journal back, the window emptied (no lock, no sleep: QUIET for the quiet paths) */
static void
dpo_off(bool quiet)
{
	struct dpo *o = dpo;

	if (!o->hw) {
		return;
	}
	o->on2 = 0;                     /* DISP3 kit 3: no more flips; the display writes its own buffer again */
	o->pending = 0;
	o->consec = 0;
	o->rearm = 0;
	o->hw = 0;
	o->desk = 0;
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
		dpo_bw(false);                  /* DISP3 kit 6: MM0 back to the panel's share */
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
	/* DISP3 kit 3: the back buffer of the same size (the display made it in prep), its pages for half 0 */
	o->count2 = 0;
	if (o->back != NULL && o->pages2 != NULL && (o->back(o->ctx, o->pages2, DPO_PAGES, &o->count2) != 0 || o->count2 != count)) {
		printf("icedpo: dbuf: no back buffer of %u pages (%u): single buffer\n", count, o->count2);
		o->count2 = 0;
	}
	if (!(start ? dpo_start(1, count) : dpo_flip(1, count))) {
		return false;
	}
	if (start) {
		dpo_back_on();          /* (no self-test pattern in half 0) */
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
		/*
		 * icedpo_lazyreg (code default 0 since INST17R4, =1 opts in; made here WindowServer never opens it: cdock3): the second display is made here, outside the lock (its start registers
		 * with the lock), the first time the link is up with modes, and never before: registered at boot, WindowServer
		 * opened it beside the panel with no sink (cinst17r1: 1899 c-flips; cdpo0, without it: 8). An unplug only unplugs it
		 * (below), as before. One try a boot: a start that failed is not repeated.
		 */
		if (want && !o->killed && o->prep == NULL && o->create != NULL) {
			void (*create)(void) = o->create;

			o->create = NULL;
			printf("icedpo: icedpo_lazyreg: the link is up (seq %u, %u modes): the second display is made now\n", o->n.seq, o->n.n_modes);
			create();
		}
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
		/*
		 * Only with something to start: dock1 (icedp_out=1, no registered display, so no prep) printed the link and its
		 * 12 modes every 100 ms, 1676 times, for a link that had not changed. (Before D-G1 too: the loop, not the gain.)
		 */
		if (!o->hw && want && o->n.seq != o->failed_seq && (((o->bits & 2) && !o->tested && !(o->quiet && (o->bits & 1))) || ((o->bits & 1) && o->prep))) {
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
			if ((o->bits & 2) && !o->tested && !(o->quiet && (o->bits & 1))) {   /* D-G8: icedp_out=3 skips the 10 s pattern */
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
				if (ok) {
					o->desk = 1;
					if (o->once) {
						printf("icedpo: desktop shown once for link seq %u (icedpo_once=0 would repeat it)\n", o->seq);
					}
				}
			} else {
				tried = false;          /* nothing to show yet (the display not registered) */
			}
			if (!ok && tried) {
				dpo_free_test();
				o->failed_seq = o->seq;
				printf("icedpo: not started; again at the link's next change\n");
			}
		}
		if (o->hw && !(o->desk && o->once) && o->half == 0 && (o->bits & 1) && o->prep && now >= o->test_until) {
			if (!dpo_display(false)) {
				o->test_until = UINT64_MAX;
			} else {
				o->desk = 1;
				printf("icedpo: desktop shown once for link seq %u (icedpo_once=0 would repeat it)\n", o->seq);
				if (!o->dry) {
					dpo_free_test();
				}
				dpo_back_on();  /* DISP3 kit 3: half 0 is free now: the back buffer goes there */
			}
		}
		dpo_watch();
		lck_mtx_unlock(o->mtx);
	}
}

/* DPX item 2, icedpo_4k=1 (built in; =0 on a line: one mixer, 2560 as before): two mixers merged, 2 x 2560 */
uint32_t
hakios_iceland_dpout_max_width(void)
{
	static volatile int four_k = -1;

	if (four_k < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icedpo_4k", &v, sizeof(v));
		four_k = v == 1;
	}
	return four_k == 1 ? 2 * DPO_MAXW : DPO_MAXW;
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
	uint32_t once = 1, recover = 1;
	(void)PE_parse_boot_argn("icedpo_once", &once, sizeof(once));
	o->once = once != 0;
	(void)PE_parse_boot_argn("icedpo_recover", &recover, sizeof(recover));
	o->recover = recover != 0;
	{
		uint32_t quiet = 1;

		(void)PE_parse_boot_argn("icedpo_quiet", &quiet, sizeof(quiet));   /* D-G8: default 1; =0 keeps the 10 s self-test pattern of icedp_out=3 */
		o->quiet = quiet != 0;
		if (o->quiet && (o->bits & 3) == 3) {
			printf("icedpo: icedpo_quiet: icedp_out=3 goes straight to the desktop (no self-test pattern; icedp_out=2 alone is the pattern test)\n");
		}
	}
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

/* icedpo_lazyreg: CREATE makes the second display (it calls the register above) when the link first comes up; -1: no watch (the caller makes it now) */
int
hakios_iceland_dpout_lazy(void (*create)(void))
{
	if (dpo == NULL) {
		hakios_iceland_dpout_start();
	}
	if (dpo == NULL || !(dpo->bits & 1)) {
		return -1;
	}
	lck_mtx_lock(dpo->mtx);
	dpo->create = create;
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