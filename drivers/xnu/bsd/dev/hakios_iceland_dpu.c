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
/* P123-64, icevrr (its block is the last one of this file; without the word every one of these does nothing) */
static void vrr_start(void);
static void vrr_home(bool quiet);
static void vrr_dark(bool dark);
static void vrr_away(void);
static bool vrr_steady(void);
static void vrr_late(void);
static void ctl0_flush(uint32_t mask, bool alone);
static bool vrr_clocks(uint32_t *ahb, uint32_t *ssip);
void hakios_iceland_dpu_awake(void);
uint32_t hakios_iceland_dpu_rate_epoch(void);
uint32_t hakios_iceland_dpu_long_left(void);
/* P123-65, icepanel_hz=144 (the same block; without the word nothing changes) */
extern volatile uint32_t hakios_iceland_panel_ddr_kbps; /* bsd/dev/hakios_iceland_cpu.c: DDR's floor of the lit display (0: as at 120 Hz) */
static uint32_t vrr_frame_us(void);
void hakios_iceland_dpu_panel_start(void);
uint32_t hakios_iceland_dpu_panel_hz(void);
uint32_t hakios_iceland_dpu_frame_ns(void);
bool hakios_iceland_dpu_vblirq_arm(void);
/* S12-006: the hardware cursor plane (below hakios_iceland_dpu_stop's neighbours) */
bool hakios_iceland_dpu_cursor_arm(void);
uint32_t hakios_iceland_dpu_cursor_map(const uint64_t *pages, unsigned count);
bool hakios_iceland_dpu_cursor_put(uint32_t iova, uint32_t stride, uint32_t sx, uint32_t sy, uint32_t w, uint32_t h, int32_t x, int32_t y);
void hakios_iceland_dpu_cursor_hide(void);
/* Track B1 (icedpu_ubwc=1, opt-in default 0): OPD2513 DPU 13.0 UBWC 6.0 direct scanout */
bool hakios_iceland_dpu_ubwc_on(void);
bool hakios_iceland_dpu_ubwc_flip(uint32_t iova, uint32_t meta_off);
void hakios_iceland_dpu_ubwc_restore_linear(void);

#define MDSS_PA         0x9800000ull
#define MDSS_SIZE       0x1c9000u
#define CTL0_FLUSH      0x20018u
#define CTL0_INTF_ACTIVE 0x200f4u       /* CTL_0 + CTL_INTF_ACTIVE 0x0f4 (dpu_hw_ctl.c:35) */
#define CTL0_INTF_MASTER 0x20134u       /* CTL_0 + CTL_INTF_MASTER 0x134 (dpu_hw_ctl.c:47) */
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
/* Track B1: OPD2513 DPU 13.0 UBWC 6.0 constants (verified against SM8850P msm_drm & ub_look) */
#define REC_FMT                 0x00u
#define REC_UNPACK              0x04u
#define REC_OP_MODE             0x08u
#define REC_META_ADDR           0x54u
#define REC_STRIDE1             0x60u
#define REC_UBWC_CTL            0x90u
#define REC_UBWC_ERR            0xd0u
#define MDSS_UBWC_STATIC        0x144u
#define UBWC_FMT_XB24           0x800237ffu
#define UBWC_UNPACK_AB24        0x03010002u
#define UBWC_CTL_RGB32          0xc0000000u
#define UBWC_YSTRIDE0           0x01003500u     /* 13568 B pixel pitch | (256 B flag pitch << 16) */
#define UBWC_META_BYTES_DEF     0x26000u        /* align(256 * align(2400/4, 16), 4096) */

struct dpu_ubwc_state {
	bool enabled, active, err;
	uint32_t flips, errs;
	uint32_t lin_fmt[4], lin_unpack[4], lin_op[4], lin_uctl[4];
	uint32_t lin_str0[4], lin_str1[4], lin_meta[4], lin_xy[4];
	uint32_t last_err[4];
};
static struct dpu_ubwc_state *ub;       /* heap-allocated only when icedpu_ubwc=1 (zero static __DATA) */
static void ubwc_setup(void);
static void ubwc_restore_linear_regs(void);
/* DP10: DP-out's IOVA window (two 32 MiB halves: A the self-test pattern, B the second display), after the four slots */
#define DPO_IOVA        (SLOT_BASE + SLOTS * SLOT_BYTES)
#define DPO_HALF        (32u << 20)
#define DPO_L3          (2 * DPO_HALF >> 21)
/* S12-006: CUR_IOVA = SLOT_BASE + 4 x 32 MiB (slots) + 64 MiB (DPO) = 0x8c000000, two 2 MiB windows (L2 slots 96, 97 of the 0x80000000 gigabyte;
 * slots use 0-63, DPO 64-95). Nothing else is in this bank's tables: the panel is identity-mapped in the 0xc0000000 gigabyte (own L2), and the
 * GPU / GMU / zero-copy windows live in the GPU's own context bank 0 (gpu.c: GMU 0x60000000.., rings 0x02000000.., WINDOW_BASE 0x100000000),
 * not in the display's bank (stream id DISPLAY_SID 0x800). K1's s10g-k1-zc / s12-k1-wave do not touch this file. */
#define CUR_IOVA        0x8c000000u
/* P123-88B: the monitor's direct route: four windows of 32 MiB (level-2 slots 192-255), their tables after the cursor's, only with icedpo_direct=1 on the line.
 * 0x90000000 and 0xa0000000 stay free for the compressed partners of both screens (item 88) */
#define MON_IOVA        0x98000000u
#define MON_WINDOWS     4u
#define MON_L3          (MON_WINDOWS * SLOT_BYTES >> 21)
static void cur_off(bool quiet);        /* S12-006: the hardware cursor off, the stage / pipe bits as found (below) */
static void dpo_kill(int how);          /* DP10: 0 timing engine off; 1 + quiet undo; 2 + logged undo (below) */
static bool mon_word(void);             /* P123-88B: icedpo_direct=1 (below) */
static void l2_setup(void);             /* CHK D2 / D4, below the refresh lock */
static void l2_flip(void);
static void ub_look(void);              /* P123-88-0 (iceubwc_look=1), below the vblank's reads */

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
	uint32_t mon_l3, mon_idx;       /* P123-88B: the monitor's four windows (MON_L3 with icedpo_direct=1, else 0); the first one's table number */
	uint64_t black;                 /* P123-88B: a leaf for one black page of our own: what an empty place in the monitor's windows holds (0 without the word) */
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

/*
 * K07 (INST18W5, PORT-PLAN K07), boot-arg icesmmu_blk=1 (default 0: 4 KiB pages only, as before): the display bank's own
 * tables (this file's, stream DISPLAY_SID's bank as the boot loader routes it: SMR / S2CR / CBAR read, never written) take
 *   - 2 MiB level-2 BLOCKS for the panel memory's identity map (0xfc800000 + 3392 x 2400 x 4: every chunk the panel covers
 *     whole; the panel is one physical span, the IOVA is its PA, so both sides are 2 MiB-aligned by construction), the
 *     tail chunk keeping its level-3 table;
 *   - the CONTIGUOUS hint (bit 52) on each 64 KiB group of a scanout slot (native_ufs_dpu_map) whose 16 pages are one
 *     aligned 64 KiB physical span (the slot base is 32 MiB-aligned, so the group's IOVA is too).
 * Method: UniXNU/ArmSmmu4K c5781541 (MIT; sheng's SMMU component), no code copied; gpu.c's K07 note has the fault analysis.
 * No split is ever needed here: the panel map is never unmapped while live (bank_back turns translation off whole), and a
 * slot is always rewritten whole (all 8192 entries, then TLBIALL) while it is off screen, never in part.
 * Line "icesmmu_blk: dpu blocks2m N contig64k N splits 0" at set-up and at 1, 2, 4, ... slot groups.
 */
static int k07_on = -1;
static uint32_t k07_blocks, k07_contig, k07_next = 1;

static bool
k07(void)
{
	if (k07_on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icesmmu_blk", &v, sizeof(v));
		k07_on = v == 1;
	}
	return k07_on != 0;
}

static void
k07_say(bool now)
{
	if (now || k07_blocks + k07_contig >= k07_next) {
		k07_next = (k07_blocks + k07_contig) * 2;
		printf("icesmmu_blk: dpu blocks2m %u contig64k %u splits 0\n", k07_blocks, k07_contig);
	}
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

/*
 * A window of the monitor, 32 MiB, its 16 level-3 tables from number T on: COUNT pages, the rest empty; what the display's memory unit remembers of it is
 * forgotten. P123-88B: empty is black, not a fault: one fault of either screen ends both direct routes until the next start of the system, and a pipe that is
 * started again may read the address of the time before for a moment (its words are taken with a frame's start; no log of ours has a second start yet).
 */
static void
window(uint32_t t, const uint64_t *pages, uint32_t count)
{
	uint64_t *l3 = table(t);

	for (uint32_t i = 0; i < SLOT_BYTES / 0x1000; i++) {
		l3[i] = i < count ? LEAF(pages[i]) : d.black;
	}
	clean((vm_offset_t)l3, SLOT_BYTES / 0x1000 * 8);
	tlb_all();
}

/* the pipes back on the panel memory (identity-mapped: right with translation on or off); true once CTL0 took it */
static bool
pipes_to_panel(bool wait)
{
	if (ub != NULL && ub->active) {
		ubwc_restore_linear_regs();
	}
	for (unsigned p = 0; p < 4; p++) {
		wr(d.mdss, rec0[p] + REC_ADDR, d.panel);
	}
	ctl0_flush(d.flush_mask, !wait);        /* (no wait: a panic) */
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
	if (d.mdss == 0) {              /* (P123-65: icepanel_hz=144 mapped it before) */
		d.mdss = ml_io_map_unmappable((vm_offset_t)MDSS_PA, MDSS_SIZE, VM_WIMG_IO);
	}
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
	d.mon_l3 = d.dp_l3 != 0 && mon_word() ? MON_L3 : 0;     /* P123-88B */
	const uint32_t slot_l3 = SLOTS * (SLOT_BYTES >> 21), n = 3 + slot_l3 + d.dp_l3 + d.panel_l3 + d.cur_l3 + d.mon_l3 + (d.mon_l3 ? 1 : 0);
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
	d.mon_idx = d.cur_idx + d.cur_l3;
	for (uint32_t k = 0; k < d.mon_l3; k++) {
		table(1)[((MON_IOVA >> 21) & 0x1ff) + k] = kvtophys(d.tables + (vm_offset_t)(d.mon_idx + k) * 0x1000) | 3;
	}
	if (d.mon_l3) {
		d.black = LEAF(kvtophys(d.tables + (vm_offset_t)(n - 1) * 0x1000));     /* (the last page, zero) */
		for (uint32_t i = 0; i < (d.dp_l3 + d.mon_l3) * 512; i++) {
			(i < d.dp_l3 * 512 ? table(3 + slot_l3) : table(d.mon_idx) - d.dp_l3 * 512)[i] = d.black;
		}
	}
	{
		uint64_t *l3 = table(3 + slot_l3 + d.dp_l3);
		const uint32_t first = (d.panel >> 12) & 0x1ff;

		for (uint64_t off = 0; off < panel_bytes; off += 0x1000) {
			l3[first + (off >> 12)] = LEAF(d.panel + off);      /* (consecutive level-3 tables: one array) */
		}
	}
	if (k07()) {
		/* K07: each 2 MiB chunk the panel covers whole: one L2 block (its level-3 table stays filled, unreferenced) */
		for (uint64_t c = ((uint64_t)d.panel + 0x1fffff) & ~0x1fffffull; c + 0x200000 <= (uint64_t)d.panel + panel_bytes;
		    c += 0x200000) {
			table(2)[(c >> 21) & 0x1ff] = LEAF(c) & ~2ull;
			k07_blocks++;
		}
		k07_say(true);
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
	ub_look();                      /* P123-88-0: the pipes are still as the boot chain left them */
	ubwc_setup();                   /* Track B1: opt-in icedpu_ubwc=1 (saves linear VIG0..3 baseline) */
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
	if (k07()) {
		const uint32_t was = k07_contig;

		/* K07: a group of 16 that is one aligned 64 KiB physical span: the contiguous hint on all 16 */
		for (unsigned g = 0; g + 16 <= count; g += 16) {
			const uint64_t p0 = pages[g] & 0xfffffffff000ull;
			unsigned j = (p0 & 0xffff) == 0 ? 1 : 16;

			while (j < 16 && (pages[g + j] & 0xfffffffff000ull) == p0 + 0x1000ull * j) {
				j++;
			}
			if (j == 16 && (p0 & 0xffff) == 0) {
				for (j = 0; j < 16; j++) {
					l3[g + j] |= 1ull << 52;
				}
				k07_contig++;
			}
		}
		if (k07_contig != was) {
			k07_say(false);
		}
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
	hakios_iceland_dpu_awake();     /* P123-64: 120 Hz again before the picture is on the screen (icevrr) */
	dtr_flip(iova);                 /* gains2: icedtr (and icedtr_fix's wait for a flush still pending) */
	l2_flip();                      /* CHK D2: each link's frame counter before the addresses are written */
	if (ub != NULL && ub->active) {
		ubwc_restore_linear_regs();
	}
	for (unsigned p = 0; p < 4; p++) {
		wr(d.mdss, rec0[p] + REC_ADDR, iova);
	}
	ctl0_flush(d.flush_mask, false);
	vrr_late();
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
		vrr_start();            /* P123-64: icevrr */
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

		/* P123-64: icevrr's long frame at rest is two or four 120 Hz frames long: the phase within the 120 Hz grid */
		const uint32_t l = line > rr.vtotal ? line % rr.vtotal : line;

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
	if (wait && hakios_iceland_dpu_long_left() > 500) {     /* P123-64: a long frame latches nothing before its end: the newest place counts */
		return true;
	}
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
	ctl0_flush(cur.mask, quiet);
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
	ctl0_flush(cur.mask, false);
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
	vrr_home(false);                        /* P123-64: 120 Hz back first (nothing without icevrr) */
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
	vrr_home(true);                         /* P123-64: as hakios_iceland_dpu_stop */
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

/*
 * P123-88-0 (22 Dec 2026), iceubwc_look=1 (on the line of that one RAM boot, never built in; without it nothing here is read): what the boot chain left in
 * the words that compressed pictures need, before a line of that code is written (DESIGN-88-v2.md, section 12). Read only, one plain ldr each, once. Its
 * other half counts in hakios_iceland_gpu.c (kern.iceubwc_look). Both leave again with the first commit of the real thing.
 * The values to compare with are this tablet's own, from its register dumps under our own Linux.
 */
static void
ub_look(void)
{
	static const uint8_t at[10] = { 0x10, 0x48, 0x60, 0x78, 0x7c, 0x80, 0x84, 0x8c, 0x90, 0x94 };
	static const uint32_t free_vig[10] = { 0, 0, 0, 0xf, 0, 0, 0, 0x00070502, 0xc0000000, 1 };      /* an unused VIG0 */
	uint32_t on = 0, ahb = 0, ssip = 0, cfg = 0, l = 0, a = 0, khz = 0;
	char s[256];
	int n;

	if (!PE_parse_boot_argn("iceubwc_look", &on, sizeof(on)) || on != 1) {
		return;
	}
	const uint32_t w0 = vb_rd(d.mdss, 0x144), w1 = vb_rd(d.mdss, 0x150), w2 = vb_rd(d.mdss, 0x154);

	printf("icedpu: ub0: decoder %08x, shared words %08x %x %x (want 103e 5 1): %s\n", vb_rd(d.mdss, 0x58), w0, w1, w2,
	    w0 == 0x103e && w1 == 5 && w2 == 1 ? "right" : "DIFFERENT");
	/* the display clock: DISPCC 0x09ba2000, MDP RCG CFG +0x8168 (divider 4:0 in halves, source 10:8), PLL0 L +0x10 / ALPHA +0x14, 19.2 MHz */
	if (vrr_clocks(&ahb, &ssip)) {
		const vm_offset_t pll = ml_io_map_unmappable((vm_offset_t)0x09ba2000, 0x1000, VM_WIMG_IO);
		const vm_offset_t cc = ml_io_map_unmappable((vm_offset_t)(KA_DISPCC_SSIP_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO);

		if (pll != 0 && cc != 0) {
			cfg = vb_rd(cc, 0x168);
			l = vb_rd(pll, 0x10) & 0xffff;
			a = vb_rd(pll, 0x14) & 0xffff;
			if (((cfg >> 8) & 7) == 1) {
				khz = (19200 * l + (uint32_t)(((uint64_t)19200 * a) >> 16)) * 2 / (((cfg & 0x1f) ? (cfg & 0x1f) : 1) + 1);
			}
		}
		if (pll) {
			ml_io_unmap(pll, 0x1000);
		}
		if (cc) {
			ml_io_unmap(cc, 0x1000);
		}
	}
	printf("icedpu: ub0: display clock %u kHz (cfg %08x, pll0 l %x alpha %x): %s\n", khz, cfg, l, a, khz == 0 ? "not known" :
	    khz >= 289000 ? "enough" : "TOO LOW, 289000 needed");
	for (uint32_t o = 0; o <= 0x44; o += 0x20) {
		n = scnprintf(s, sizeof(s), "icedpu: ub0: vig0 common +%02x:", o);
		for (uint32_t q = o; q < o + 0x20 && q <= 0x44; q += 4) {
			n += scnprintf(s + n, sizeof(s) - (size_t)n, " %08x", vb_rd(d.mdss, rec0[0] - 0x1000 + q));
		}
		printf("%s\n", s);
	}
	for (uint32_t o = 0; o <= 0xe4; o += 0x20) {
		n = scnprintf(s, sizeof(s), "icedpu: ub0: vig0 pipe +%02x:", o);
		for (uint32_t q = o; q < o + 0x20 && q <= 0xe4; q += 4) {
			n += scnprintf(s + n, sizeof(s) - (size_t)n, " %08x", vb_rd(d.mdss, rec0[0] + q));
		}
		printf("%s\n", s);
	}
	for (unsigned p = 1; p < 4; p++) {      /* only what differs from VIG0: c = a common word */
		n = scnprintf(s, sizeof(s), "icedpu: ub0: vig%u against vig0:", p);
		const int none = n;

		for (uint32_t q = 0; q <= 0x44; q += 4) {
			const uint32_t v = vb_rd(d.mdss, rec0[p] - 0x1000 + q);

			if (v != vb_rd(d.mdss, rec0[0] - 0x1000 + q)) {
				n += scnprintf(s + n, sizeof(s) - (size_t)n, " c%02x=%x", q, v);
			}
		}
		for (uint32_t q = 0; q <= 0xe4; q += 4) {
			const uint32_t v = vb_rd(d.mdss, rec0[p] + q);

			if (v != vb_rd(d.mdss, rec0[0] + q)) {
				n += scnprintf(s + n, sizeof(s) - (size_t)n, " %02x=%x", q, v);
			}
		}
		printf("%s%s\n", s, n == none ? " the same" : "");
	}
	for (unsigned p = 0; p < 4; p++) {      /* each pipe against an unused one under our own Linux: offset=ours/its */
		n = scnprintf(s, sizeof(s), "icedpu: ub0: vig%u against Linux' unused pipe:", p);
		const int none = n;

		for (unsigned i = 0; i < 10; i++) {
			const uint32_t v = vb_rd(d.mdss, rec0[p] + at[i]);

			if (v != free_vig[i]) {
				n += scnprintf(s + n, sizeof(s) - (size_t)n, " %02x=%x/%x", at[i], v, free_vig[i]);
			}
		}
		printf("%s%s\n", s, n == none ? " the same" : "");
	}
	/* +0x60, +0x64: for 144 Hz on the panel (item 65): is the data window of its own (+0x64) in use (bit 4 of +0x60)? The other port for this tablet leaves
	 * +0x64 out when it changes the rate (UniXNU-iceland ed9dc17c91 IcelandDpuDirect.cpp, BSD-2-Clause-Patent) */
	for (unsigned i = 1; i <= 2; i++) {
		const uint32_t b = 0x18e000 + i * 0x1000;

		printf("icedpu: ub0: intf%u config %08x period %x fetch %x +60 %08x +64 %08x\n", i, vb_rd(d.mdss, b + 0x04), vb_rd(d.mdss, b + 0x0c),
		    vb_rd(d.mdss, b + 0x170), vb_rd(d.mdss, b + 0x60), vb_rd(d.mdss, b + 0x64));
	}
	/* the monitor's pipe while nothing uses it: 00010303 under our own Linux (P123-88A waits for this after an unplug) */
	printf("icedpu: ub0: dma0 at rest %08x\n", vb_rd(d.mdss, 0x98044));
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
		if (prev != 0 && df >= 1 && df <= 8 && vrr_steady()) {  /* P123-64: a long frame is no measure of the refresh */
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
	vrr_dark(pause);                /* P123-64: icevrr: 120 Hz while the display is off */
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
 * this window's edges, a full-rate frame's own length until 16 are seen) on the panel's own grid; 0 = not known (the interrupt is off or fell back, no edge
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
	const uint32_t frames = vb.frames - vb.w_frames;        /* (dsum starts anew with every window of hakios_iceland_dpu_vblirq_tick) */
	uint64_t per = frames >= 16 ? vb.dsum / frames : vrr_frame_us();
	if (per < 4000 || per > 20000) {
		per = vrr_frame_us();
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
	volatile uint32_t hw, killed, plugged;  /* killed: 1 a stop without the lock runs, 2 it is over (P123-88A6) */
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
	uint32_t rest;                  /* P123-88A: the pipe's own status word while nothing used it (before the start) */
	volatile uint32_t replug;       /* P123-88A: unplug the second display and plug it again, the link untouched (kern.icedpo_scale) */
	/* P123-88B, icedpo_direct */
	void (*gone)(void *ctx);        /* the display may let its surfaces go: nothing reads them any more */
	volatile uint32_t direct;       /* kern.icedpo_direct */
	uint32_t want, row;             /* the picture the pipe was told last; bytes a row of the copy's buffers */
	uint32_t wins, names;           /* the windows in use, a bit each; the pipe has once named the picture it reads (+0x64) */
	uint32_t errs, err;             /* pictures with an error word, and all their bits */
	bool still;                     /* INTF_0 has been seen stopped, and the display not told yet */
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
	/* programmable fetch: INTF_0's worst case is 24 lines at 60 Hz. P123-88A: a time, not a number of lines: at 144 Hz it is 57 (the vendor's driver scales
	 * it with the rate as well; GPL, the fact only). Nothing changes up to 62 Hz */
	const uint32_t ahead = m->vrefresh_mhz > 60000 ? (uint32_t)((uint64_t)24 * m->vrefresh_mhz / 60000) : 24;

	t->fetch = 0;
	if (vbp + vsw < ahead) {
		const uint32_t need = ahead - (vbp + vsw), lines = vfp < need ? vfp : need;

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
	window(3 + (SLOTS + half) * (SLOT_BYTES >> 21), pages, count);  /* (a half is as large as a slot) */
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

/* FAST (P123-65): the panel is about to run at 144 Hz. True: the vote is made */
static bool
dpo_bw(bool dp, bool fast)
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
		return false;
	}
	/*
	 * SURV10G K1 (display G6): the panel term from OUR readback, not the 144 Hz mode of the owner's tree. The refresh lock reads
	 * the running timing engine: 700 x 2700 (INTF_VSYNC_PERIOD_F0 0x1cd6d0 / HSYNC_CTL 700; run i78s, 8333.26 us a frame = 120 Hz;
	 * 5400 lines is the icevrr idle timing, 60 Hz). The panel runs 120 Hz (3392 wide, 2400 + vfp 26 + vpw 2 + vbp 272 = 2700): its
	 * share is 3392 x 2700 x 120 x 4 B, whichever of the two the readback shows (the vote stays at the 120 Hz level at idle too).
	 * Without that readback (no video timing engine found) the older 144 Hz term stays, the larger one.
	 */
	const bool run120 = !fast && rr.video != ~0u && (rr.vtotal == 2700 || rr.vtotal == 5400);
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
	return r == 0;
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
	vrr_away();                     /* P123-64 / 65: the panel at 120 Hz while a second display runs */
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
	o->rest = vb_rd(d.mdss, DPO_DMA(o->pipe) + 0x44);       /* P123-88A: how this pipe looks at rest */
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
	(void)dpo_bw(true, false);                              /* DISP3 kit 6: MM0 counts the DP head before its first fetch */
	wr(d.mdss, c1 + 0x110, 1);
	dpo_ctl_flush(dpo_flush_bits());
	const uint32_t f0 = rd(d.mdss, in + 0xac);
	if (o->killed) {                                        /* P123-88A6: a fault while this start was under way: not on */
		dpo_undo(true);
		return false;
	}
	wr(d.mdss, in, 1);
	o->hw = 1;
	o->half = half;
	o->on_at = mach_absolute_time();
	o->say_at = 0;
	o->want = iova;
	o->row = w * 4;
	o->names = 0;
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
	o->want = iova;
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

/*
 * P123-88B, boot-arg icedpo_direct=1 (code default 0 until a dock test: then no table, no window and no register more than before; live kern.icedpo_direct):
 * the monitor's pipe reads WindowServer's own picture. The processor's copy stays for all that does not fit (another size, letterboxed, 10 bit, two mixers)
 * and at any doubt. The display (NativeLegacyDisplay, monTake) decides, waits for the picture's GPU work and holds the surfaces. Here:
 *   dpo_put      the only writer of a picture into the running pipe(s), the copy's too: all six words, then the flush; never while a flush waits. Before it
 *                the pipe's two error words are counted for the picture shown until now, and cleared (+0xcc, +0xd0; Linux dpu_hw_sspp_v13.c, BSD-3-Clause)
 *   dpo_latched  the flush bit clear, INTF_0's frame counter moved AND the pipe names the new address (+0x64): the old picture may still be read right after the
 *                flush reads clear (this tablet model under Linux: jstockdale/ubuntu-oneplus-pad-4 b4be056, GPL, the fact only). Has the pipe never named one,
 *                a second frame instead
 *   dpo_off      INTF_0 has stopped; the windows are emptied; only then "gone": the display lets its surfaces go
 * Method: UniXNU-sheng ShengDp.cpp (BSD-2-Clause-Patent) and the panel's own direct route. UniXNU-iceland IcelandDpuDirect.cpp (BSD-2-Clause-Patent) has 8 MiB
 * windows and ends a wait for the latch after 25 ms: not taken (1920x1080 is 7.9 MiB, and a frame takes 42 ms at 24 Hz).
 */
static int mon_on = -1;                 /* -1: not read yet */

static bool
mon_word(void)
{
	if (mon_on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icedpo_direct", &v, sizeof(v));
		mon_on = v == 1;
	}
	return mon_on == 1;
}

/* with the lock, no flush waiting: the picture at IOVA, STRIDE bytes a row, from the next frame on */
static void
dpo_put(uint32_t iova, uint32_t stride)
{
	struct dpo *o = dpo;

	for (uint32_t k = 0; k <= o->merged; k++) {     /* DPX item 2: the right half's pipe reads the same frame */
		const uint32_t r = DPO_DMA(k ? o->pipe2 : o->pipe) + 0x1000;

		if (d.mon_l3 != 0) {    /* (without the word only the address changes, as before) */
			const uint32_t e = vb_rd(d.mdss, r + 0xcc) | vb_rd(d.mdss, r + 0xd0);

			o->names |= vb_rd(d.mdss, r + 0x64) == o->want;
			if (e != 0) {
				o->errs++;
				o->err |= e;
				wr(d.mdss, r + 0xcc, 0x80000000u);
				wr(d.mdss, r + 0xd0, 0x80000000u);
			}
			wr(d.mdss, r + 0x00, 0x000236ffu);      /* the words of dpo_start: XRGB8888, 'BGRA' in memory, no flip */
			wr(d.mdss, r + 0x08, 0x80000000u);
			wr(d.mdss, r + 0x04, 0x03020001u);
			wr(d.mdss, r + 0x5c, stride);
			wr(d.mdss, r + 0x54, 0);
		}
		wr(d.mdss, r + 0x4c, iova);             /* (journalled at the start: the undo puts it back) */
	}
	o->want = iova;
	o->flip_f = rd(d.mdss, DPO_INTF0 + 0xac);
	o->flip_at = mach_absolute_time();
	wr(d.mdss, DPO_CTL(1) + 0x18, dpo_dma_bits());
}

/* with the lock: the last picture is on the screen, and the one before it is not read any more */
static bool
dpo_latched(void)
{
	struct dpo *o = dpo;
	const uint32_t n = rd(d.mdss, DPO_INTF0 + 0xac) - o->flip_f;

	if (n == 0 || (rd(d.mdss, DPO_CTL(1) + 0x18) & dpo_dma_bits()) != 0) {
		return false;
	}
	return vb_rd(d.mdss, DPO_DMA(o->pipe) + 0x1064) == o->want || (o->names == 0 && n >= 2);
}

/* INTF_0's underrun since the last look (cleared, as dpo_watch does) */
static void
dpo_under_look(void)
{
	if (rd(d.mdss, DPO_TOP_STATUS) & DPO_UNDER) {
		wr(d.mdss, DPO_TOP_CLEAR, DPO_UNDER);
		dpo->under++;
		dpo->st[6]++;
	}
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
		dpo_under_look();
	}
	while (o->pending) {
		if (o->dry) {
			o->pending = 0;
			break;
		}
		const uint32_t f = rd(d.mdss, DPO_INTF0 + 0xac);
		const bool flushed = (rd(d.mdss, DPO_CTL(1) + 0x18) & dpo_dma_bits()) == 0;

		if (d.mon_l3 != 0 ? dpo_latched() : flushed && f - o->flip_f >= (o->bits2 == 2 ? 2u : 1u)) {    /* (P123-88B: the better rule with its word) */
			if (rd(d.mdss, DPO_DMA(o->pipe) + 0x1000 + 0x4c) != o->want ||
			    (o->merged && rd(d.mdss, DPO_DMA(o->pipe2) + 0x1000 + 0x4c) != o->want)) {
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
					const bool src0 = rd(d.mdss, DPO_DMA(o->pipe) + 0x1000 + 0x4c) == o->want &&
					    (!o->merged || rd(d.mdss, DPO_DMA(o->pipe2) + 0x1000 + 0x4c) == o->want);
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
						dpo_put(DPO_IOVA + DPO_HALF, o->row);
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
			dpo_put(DPO_IOVA + half * DPO_HALF, o->row);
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

/* P123-88B: the display's calls. None of them waits: the lock is only tried (the watch thread holds it while it asks the display's own work loop) */
int hakios_iceland_dpout_register_gone(void (*gone)(void *ctx));
bool hakios_iceland_dpout_direct_on(void);
bool hakios_iceland_dpout_map(uint32_t w, const uint64_t *pages, uint32_t count);
int hakios_iceland_dpout_show(uint32_t w, uint32_t stride);
int hakios_iceland_dpout_latched(void);

/* once at its start: GONE is called when nothing reads its surfaces any more. -1: no direct route (icedpo_direct is not on the line) */
int
hakios_iceland_dpout_register_gone(void (*gone)(void *ctx))
{
	if (dpo == NULL || !mon_word()) {
		return -1;
	}
	lck_mtx_lock(dpo->mtx);
	dpo->gone = gone;
	dpo->direct = 1;
	lck_mtx_unlock(dpo->mtx);
	return 0;
}

/* a picture may go to the pipe itself: the monitor runs, on one mixer, with the windows made */
bool
hakios_iceland_dpout_direct_on(void)
{
	const struct dpo *o = dpo;

	return o != NULL && o->direct != 0 && o->hw && !o->dry && !o->merged && d.live && d.mon_l3 != 0;
}

/* COUNT pages into window W, 0: W emptied. Never one that is or may be on the screen (the display knows). False: not now */
bool
hakios_iceland_dpout_map(uint32_t w, const uint64_t *pages, uint32_t count)
{
	struct dpo *o = dpo;

	if (o == NULL || d.mon_l3 == 0 || w >= MON_WINDOWS || count > SLOT_BYTES / 0x1000 || !lck_mtx_try_lock(o->mtx)) {
		return false;
	}
	const bool ok = count == 0 || (o->hw && d.live);

	if (ok) {
		window(d.mon_idx + w * (SLOT_BYTES >> 21), pages, count);
		o->wins = (o->wins & ~(1u << w)) | (count != 0 ? 1u << w : 0);
	}
	lck_mtx_unlock(o->mtx);
	return ok;
}

/* window W on the screen from the next frame on. 0 done; 1 not now (a flush waits, or the lock is taken): again; -1 no direct route any more */
int
hakios_iceland_dpout_show(uint32_t w, uint32_t stride)
{
	struct dpo *o = dpo;
	int r = -1;

	if (!hakios_iceland_dpout_direct_on() || w >= MON_WINDOWS) {
		return -1;
	}
	if (!lck_mtx_try_lock(o->mtx)) {
		return 1;
	}
	if (hakios_iceland_dpout_direct_on() && (o->wins & 1u << w)) {
		r = (rd(d.mdss, DPO_CTL(1) + 0x18) & dpo_dma_bits()) != 0;
		if (r == 0) {
			dpo_under_look();
			dpo_put(MON_IOVA + w * SLOT_BYTES, stride);
			o->pending = 1;
		}
	}
	lck_mtx_unlock(o->mtx);
	return r;
}

/* 1 the last picture is on the screen and the one before it is free; 0 not yet (or the lock is taken); -1 nothing is scanned any more */
int
hakios_iceland_dpout_latched(void)
{
	struct dpo *o = dpo;
	int r = -1;

	if (o == NULL || !o->hw || o->dry) {
		return -1;
	}
	if (!lck_mtx_try_lock(o->mtx)) {
		return 0;
	}
	if (o->hw) {
		r = dpo_latched();
		if (r == 1) {
			o->pending = 0;         /* (the copy's next look needs no wait: dpo_target_locked) */
			o->consec = 0;
			o->rearm = 0;
		}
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

/*
 * P123-88A: INTF_0's timing engine off, and the proof that it has stopped, while its pixel clock still runs: bit 0 of its status word clear (+0x26c, Linux
 * dpu_hw_intf.c INTF_STATUS; GPL, the fact only. INTF_1 and INTF_2 read 1 there while they run, seen on this tablet) and its frame and line counters
 * still over 0.2 ms (a line takes 7 to 60 us). It ends the frame it is in. Before, only the frame counter was waited for, and that never moves after the
 * stop: both unplugs in our logs used the whole 60 ms up and nobody knew. At most LIMIT us; *US: how long it took.
 */
static bool
dpo_halt(uint32_t limit, bool sleep, uint32_t *us)
{
	const uint64_t t0 = mach_absolute_time();

	wr(d.mdss, DPO_INTF0, 0);
	for (;;) {
		const uint32_t f = vb_rd(d.mdss, DPO_INTF0 + 0xac), l = vb_rd(d.mdss, DPO_INTF0 + 0xb0);

		delay(200);
		const bool still = !(vb_rd(d.mdss, DPO_INTF0 + 0x26c) & 1) && vb_rd(d.mdss, DPO_INTF0 + 0xac) == f && vb_rd(d.mdss, DPO_INTF0 + 0xb0) == l;

		*us = (uint32_t)dtr_us(t0);
		if (still || *us >= limit) {
			return still;
		}
		if (sleep) {
			IOSleep(1);
		}
	}
}

/* the pipe fetches nothing: as before the start, or as every unused DMA pipe of this tablet reads (0x00010303 on DMA1-5, 0x00010003 on the VIG pipes; 0x00010030
 * while it fetches). Bits 1:0 the memory side, 5:4 the fetch side; the name SSPP_CMN_STATUS is Linux' (dpu_hw_sspp_v13.c, BSD-3-Clause) */
static bool
dpo_rests(uint32_t v)
{
	return v == dpo->rest || ((v & 0x30) == 0 && (v & 3) == 3);
}

/* two frames of the mode the link runs, 60 ms at least: one takes 17 ms at 60 Hz, 33 at 30, 42 at 24 */
static uint32_t
dpo_two_frames(void)
{
	const struct hakios_dp_link *l = &dpo->l;
	const uint32_t mhz = l->chosen < l->n_modes ? l->modes[l->chosen].vrefresh_mhz : 0;

	return MAX(60000u, mhz != 0 ? (uint32_t)(2000000000ull / mhz) + 5000u : 0u);
}

/*
 * The timing engine off, the journal back, the window emptied (no lock, no sleep: QUIET for the quiet paths).
 * P123-88A, the order: the link shows its idle pattern; INTF_0 stops and has stopped, with the pixel clock running; the pipe is at rest; only now the DP
 * side may take the clock, the link and the PHY away (hakios_iceland_dp_let_go: an unplug and a new mode wait for it, 1.5 s at most), and the pipeline's
 * words and the windows go. INTF_0 gets two frames; the thread waits up to a second for it before it goes on all the same, as before.
 */
static void
dpo_off(bool quiet)
{
	struct dpo *o = dpo;
	uint32_t us = 0, st = 0;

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
	const bool still = dpo_halt(quiet ? dpo_two_frames() : 1000000u, !quiet, &us);

	for (int i = 0; i < 100 && !dpo_rests(st = vb_rd(d.mdss, DPO_DMA(o->pipe) + 0x44)); i++) {      /* (said, never waited for longer: 20 ms) */
		delay(200);
	}
	if (!quiet) {
		printf("icedpo: off: INTF_0 %s after %u us (two frames %u), DMA%u %s: %08x (%08x before)\n", still ? "stopped" : "STILL RUNS", us,
		    dpo_two_frames(), o->pipe, dpo_rests(st) ? "at rest" : "NOT at rest", st, o->rest);
		hakios_iceland_dp_let_go();
	}
	dpo_undo(!quiet);
	(void)dpo_map(0, NULL, 0);
	(void)dpo_map(1, NULL, 0);
	if (still) {                    /* P123-88B: (not seen stopped: the display's surfaces stay mapped and held) */
		for (uint32_t w = 0; w < MON_WINDOWS; w++) {
			if (o->wins & 1u << w) {
				window(d.mon_idx + w * (SLOT_BYTES >> 21), NULL, 0);
			}
		}
		o->wins = 0;
		o->still = true;
	}
	if (!quiet) {
		dpo_census("after the undo", true);
		(void)dpo_bw(false, false);     /* DISP3 kit 6: MM0 back to the panel's share */
	}
}

/* P123-88B: with the lock, where sleeping is allowed, after a stop: the display lets its surfaces go */
static void
dpo_gone(void)
{
	if (dpo->still && dpo->gone != NULL) {
		dpo->gone(dpo->ctx);
	}
	dpo->still = false;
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
		dpo_gone();
		o->killed = 2;
		lck_mtx_unlock(o->mtx);
		return;
	}
	/*
	 * P123-88A6: first this, then the stop. The stop takes up to two frames, and until now the watch thread, which looks every 100 ms, could find INTF_0 off
	 * and the link up in the meantime and start the monitor again, right before the caller switches the bank's translation off: the pipe would then read
	 * its window's number as a real address.
	 */
	if (how == 1) {
		o->killed = 1;
	}
	if (o->hw && !o->dry) {
		wr(d.mdss, DPO_INTF0, 0);
		if (how == 1) {
			dpo_off(true);
		}
	}
	if (how == 1) {
		o->killed = 2;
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
		if (o->killed == 1) {
			lck_mtx_unlock(o->mtx);
			continue;
		}
		if (o->killed) {
			if (o->plugged && o->plug) {
				o->plug(o->ctx, 0);
				o->plugged = 0;
			}
			dpo_off(false);
			dpo_gone();
			hakios_iceland_dp_let_go();             /* P123-88A: the quiet stop could not say so: an unplug would wait 1.5 s for nobody */
			dpo_free_test();
			lck_mtx_unlock(o->mtx);
			printf("icedpo: stopped (a bank fault or the run's end): off for this boot\n");
			return;
		}
		const bool anew = o->replug != 0;       /* P123-88A: asked for: unplugged and plugged again below, on the same link */

		o->replug = 0;
		if (o->hw && (!want || o->n.seq != o->seq || (!o->dry && !d.live) || anew)) {
			printf("icedpo: link %s (seq %u > %u): unplug, stop\n", !want ? "down" : o->n.seq != o->seq ? "changed" : "kept", o->seq, o->n.seq);
			if (o->plugged) {
				o->plug(o->ctx, 0);
				o->plugged = 0;
			}
			dpo_off(false);
			dpo_gone();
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

/*
 * P123-88A, icedpo_scale (two digits, code default 11; 44 = as before): what the second display says it can do with a picture that has not the mode's size:
 * the first digit how many times larger the picture may be (IOMFBScalingLimits RGBLayer_MinScaleFraction), the second how many times it may be enlarged
 * (RGBLayer_MaxScale). We said 4 and 4, because the processor's copy scales; that is why WindowServer drew 1280x720 pictures for a 1920x1080 monitor
 * (cdock5, cdock8). With 1 and 1 Core Animation gives every picture the mode's size, whatever size WindowServer remembers (QuartzCore 27.3 18def4e44,
 * 18dfd3128, SkyLight 18291e674; UniXNU-sheng and -caihong say 1 and 1 too, BSD-2-Clause-Patent). The kernel still takes scaled pictures (icedpo_mirror).
 * 41 and 44 are for the mirror test. kern.icedpo_scale (root) changes it in a running system: the second display is unplugged and plugged again.
 */
#include <sys/errno.h>
#include <sys/sysctl.h>

static uint32_t dpo_scale;              /* 0: not read yet */
uint32_t hakios_iceland_dpout_scale(void);

static bool
dpo_scale_ok(uint32_t v)
{
	return v >= 11 && v <= 44 && v % 10 >= 1 && v % 10 <= 4;
}

uint32_t
hakios_iceland_dpout_scale(void)
{
	if (dpo_scale == 0) {
		uint32_t v = 11;

		(void)PE_parse_boot_argn("icedpo_scale", &v, sizeof(v));
		dpo_scale = dpo_scale_ok(v) ? v : 11;
	}
	return dpo_scale;
}

static int
sysctl_icedpo_scale SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int v = (int)hakios_iceland_dpout_scale(), changed = 0;
	const int error = sysctl_io_number(req, v, sizeof(v), &v, &changed);

	if (error || !changed) {
		return error;
	}
	if (v < 0 || !dpo_scale_ok((uint32_t)v)) {
		return EINVAL;
	}
	dpo_scale = (uint32_t)v;
	if (dpo != NULL) {
		dpo->replug = 1;
	}
	printf("icedpo: kern.icedpo_scale=%d%s\n", v, dpo != NULL && dpo->plugged ? ": plugged again" : "");
	return 0;
}

SYSCTL_PROC(_kern, OID_AUTO, icedpo_scale, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_icedpo_scale, "I",
    "the monitor's scaling claim");

/* P123-88B: the direct route live, on and off, when icedpo_direct=1 was on the line (its windows are made at the start of the system) */
static int
sysctl_icedpo_direct SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int v = dpo != NULL ? (int)dpo->direct : 0, changed = 0;
	const int error = sysctl_io_number(req, v, sizeof(v), &v, &changed);

	if (error || !changed) {
		return error;
	}
	if (dpo == NULL || dpo->gone == NULL) {
		return ENOTSUP;
	}
	dpo->direct = v != 0;
	return 0;
}

SYSCTL_PROC(_kern, OID_AUTO, icedpo_direct, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED, NULL, 0, sysctl_icedpo_direct, "I", "");

/* the display's counts (NativeLegacyDisplay.cpp): pictures shown directly, seen latched, given up, the longest flip to latch (us), copies made meanwhile,
 * surfaces taken, surfaces let go */
extern volatile uint32_t native_legacy_mon[7];

static int
sysctl_icedpo_stat SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const volatile uint32_t *c = native_legacy_mon;
	char text[192];
	const int n = scnprintf(text, sizeof(text), "%s shown=%u latched=%u late=%u max_us=%u copied=%u taken=%u freed=%u wins=%x names=%u errs=%u/%x under=%u",
	    hakios_iceland_dpout_direct_on() ? "on" : "off", c[0], c[1], c[2], c[3], c[4], c[5], c[6], dpo != NULL ? dpo->wins : 0,
	    dpo != NULL ? dpo->names : 0, dpo != NULL ? dpo->errs : 0, dpo != NULL ? dpo->err : 0, dpo != NULL ? dpo->under : 0);

	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icedpo_stat, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_icedpo_stat, "A", "");

/* macOS chose the link's mode INDEX (the second display's setDigitalOutMode): DP9 re-programs; the seq change does the rest */
int
hakios_iceland_dpout_set_mode(uint32_t index)
{
	const int r = dpo ? hakios_iceland_dp_set_mode(index) : -1;

	printf("icedpo: mode %u asked of the link: %d\n", index, r);
	return r;
}

/*
 * ---- P123-64 (22 Dec 2026), boot-arg icevrr: fewer refreshes of the panel while nothing on it changes ----------------------------
 *   icevrr=0   off: nothing here runs, the panel stays at 120 Hz (built in, until a boot has proven the rest)
 *   icevrr=30  30 Hz at rest (1 or any other number: the same); icevrr=60: 60 Hz at rest
 * Our panel's own table (csot,xn251 in the owner's device tree) lists 120, 60 and 30 Hz with the same pixel clock, line and picture; only
 * the front porch after the last picture line differs: 2700, 5400 and 10800 lines a frame, 3.086 us each. The one measurement under our
 * own Linux on this tablet said 466 mW less at 30 Hz and 64 mW at 60 Hz, inside the noise of that run: the saving is still to be measured.
 *
 * What the earlier icevrr left out: the DSI hosts count the frame's lines as well. Both hosts' TOTAL and both interfaces'
 * VSYNC_PERIOD_F0 must change at the same frame, or the links run dry. Method: breezeczz/UniXNU-caihong fef30ed5
 * package/PadDpuPanel.inc padApplyPeriods (BSD-2-Clause-Patent). Where in the frame: measured on this tablet under our own Linux
 * (GPL: facts only). Written anywhere in the frame, 16 of 23 changes made both links underrun once, about the share of the picture
 * lines; begun late in the front porch, none of 218 did, and the 105 of them that ended after the frame's end (line 8 of the next one
 * or later) took effect one frame later, with nothing odd.
 *
 * To rest: 1 s without a picture, a touch or a key, no flush waiting, no second display running, the display on.
 * Back to 120 Hz: asked for by a touch or a side key (hakios_iceland_backlight_input), by the first sign of a picture (the display's
 * kick, before it is drawn), by a flip and by the pointer. Written in the running frame's front porch and in force when that frame
 * ends; a picture flipped meanwhile is latched at the same end, so the first picture already runs at 120 Hz. It may have to wait for that
 * end: up to 25 ms longer than at 120 Hz (8 ms with icevrr=60). kern.icevrr counts those pictures (late).
 * Checked after every change, first one new frame later, and every 5 s at rest: the registers, the interfaces' underrun bits, both DSI hosts'
 * FIFO errors (a host can stand still while its interface counts on), and both links' line and frame counters against the clock.
 * Anything wrong: 120 Hz written again and checked; three failures: off for this boot.
 * Written: the two DSI hosts' timing words (as found, only TOTAL changes) through their double buffer, the two interfaces' period (and
 * their fetch start where it is used), CTL_0's INTF flush; an error bit from before is cleared, the interfaces' as the vblank interrupt does
 * it, the hosts' as our own Linux does. No clock, no command to the panel. Lines "icevrr: ...".
 *
 * ---- P123-65 (23 Dec 2026), boot-arg icepanel_hz=144: the panel at 144 Hz -------------------------------------------------------------
 *   icepanel_hz=0    (built in) the panel as the boot chain left it, 120 Hz: nothing of this runs
 *   icepanel_hz=144  144.2 Hz from the display's start on; 120 Hz while a monitor runs, and for the rest of the boot after the first sign of
 *                    trouble (an underrun, a DSI host's error, a rate or a word that is not as written)
 * The maker's table for this panel, in the device tree saved from this tablet, has both rates with one pixel clock and changes between them on
 * the running picture without a command to the panel (dfps_immediate_porch_mode_both_hv_porch): only the borders differ, 634 pixels x 2480
 * lines instead of 700 x 2700. The words of both rows are computed from that table; the 120 Hz row is also what these registers read under
 * our own Linux, which has run this panel at 144 (GPL: facts only). zhangxucheng018/UniXNU-iceland ed9dc17c91 IcelandDpuDirect.cpp
 * (BSD-2-Clause-Patent) writes the same registers for the same tablet, but for INTF +0x64. Where in the frame, the check and the way
 * back are icevrr's, above. 144 Hz is never written inside a picture, not even as the last resort.
 * Needed first, or the panel stays at 120: every word of both links as in the 120 Hz row (INTF +0x64 only where bit 4 of +0x60 says it is used);
 * the display clock known and at least 319 MHz (a mixer has 848 columns: x 2480 x 144.2, and 5 %); the display bus's own vote (MM0). DDR's floor
 * is one level higher meanwhile (hakios_iceland_cpu.c).
 * macOS is told the rate that runs, before a program can open the display (NativeLegacyDisplay.cpp startHardware); while a monitor runs it still
 * says 144, and the refresh tick follows the panel. With icevrr the rest is as many times longer: 36 or 72 Hz.
 */
#include <kern/locks.h>
#include <kern/thread_call.h>
#include <sys/sysctl.h>

#define CTL0_INTF_FLUSH 0x20110u
#define CTL_FLUSH_INTF  (1u << 31)
#define INTF_CONFIG     0x004u                          /* bit 31: the fetch starts at INTF_PROG_FETCH, not at the frame's start */
#define INTF_PROG_FETCH 0x170u
#define VRR_INTF(i)     (0x18f000u + (i) * INTF_STEP)   /* INTF_1 (DSI0), INTF_2 (DSI1) in the MDSS */
#define VRR_INTF_BITS   6u                              /* both of them, in CTL_INTF_ACTIVE and CTL_INTF_FLUSH */
#define VRR_DSI_PA      0x09ac0000ull                   /* DSI0; DSI1 one VRR_DSI_STEP on (as slp0_word) */
#define VRR_DSI_STEP    0x3000u
#define VRR_DSI_CTRL    0x004u                          /* bit 0 the host, bit 1 its video engine */
#define VRR_DSI_FIFO    0x00cu                          /* FIFO_STATUS: an error stays set until it is written back */
#define VRR_FIFO_ERR    0xcccc0009u                     /* the video FIFO (bits 0, 3) or a lane's (18/19, 22/23, 26/27, 30/31) ran over / dry */
#define VRR_DSI_TOTAL   0x02cu                          /* lines - 1, pixels - 1 */
#define VRR_DSI_FLUSH   0x1e4u                          /* TIMING_FLUSH: the double buffer in force at the next frame */
#define VRR_DSI_DB      0x1e8u                          /* TIMING_DB_MODE */
#define VRR_FULL        (vrr_row[vrr.row].vt)           /* lines a frame at the full rate, as written last */
#define VRR_REST_US     1000000u
#define VRR_WATCH_US    5000000u

/* the hosts' timing words that go through the double buffer with TOTAL: ACTIVE_H, ACTIVE_V, HSYNC, VSYNC_HPOS, VSYNC_VPOS, compression */
static const uint16_t vrr_word[6] = { 0x024, 0x028, 0x030, 0x034, 0x038, 0x2a0 };
/* P123-65: an interface's words beside VSYNC_PERIOD_F0: HSYNC_CTL, VSYNC_PULSE_WIDTH_F0, DISPLAY_V_START_F0 and _END_F0, DISPLAY_HCTL, DISPLAY_DATA_HCTL */
static const uint16_t vrr_iword[6] = { 0x008, 0x014, 0x01c, 0x024, 0x03c, 0x064 };

static const struct vrr_row {
	uint32_t hz, ht, vt, ps;        /* the rate; pixels a line, lines a frame; a line's time (ps; 120 Hz: 3660 pixels at 1185.84 MHz) */
	uint32_t intf[6], dsi[3];       /* the words at vrr_iword[], and at vrr_word[0..2] */
} vrr_row[2] = {
	{ 120, 700, 2700, 3086420, { 0x02bc0020, 0x00000578, 0x0002ed38, 0x001c8fb7, 0x02890054, 0x016e0054 }, { 0x028a0054, 0x0a720112, 0x00200000 } },
	{ 144, 634, 2480, 2795414, { 0x027a0010, 0x000004f4, 0x000085bc, 0x0017bd7b, 0x02590024, 0x013e0024 }, { 0x025a0024, 0x09960036, 0x00100000 } },
};

struct vrr_look {
	uint64_t at, gone;              /* when; how far the clock that runs through sleep is ahead of it */
	uint32_t f[2], l[2];            /* both interfaces' frame and line counters */
};

static struct {
	uint32_t hz, mul, vt;           /* the rate at rest (0: off), how many times longer its frame is, its lines */
	uint32_t row, want;             /* P123-65: the full rate written last and the one asked for: 0 120 Hz, 1 144 Hz */
	uint32_t words;                 /* how many of vrr_iword[] the interfaces use: 6, or 5 without DISPLAY_DATA_HCTL */
	bool ok;                        /* the links are as this code knows them: it may write */
	bool rest;                      /* icevrr has seen the first picture: the panel may rest */
	bool both, fast;                /* both rows' words are this panel's (icepanel_hz=144): all of them are written; 144 Hz is allowed */
	bool end, turn, stale, seen;    /* the run's end; the last write changed the row; the display was off since the last look; a monitor ran then */
	uint8_t bad;                    /* at 144 Hz, before the last write: bit 0 an underrun, bit 1 a host's FIFO error */
	volatile bool slow;             /* the long frame is the one written last */
	bool back, dark, sharp;         /* the full rate asked for and not written yet; the display is off; the next look is timed to the line */
	uint32_t step, tries, lead, good, fails;
	uint32_t was, now, from;        /* lines a frame before the last write and after it; INTF_1's first frame with the new ones */
	volatile uint32_t epoch;        /* even: the full rate and checked; odd: at rest or on the way to another rate */
	uint32_t ht, first, last;       /* an interface's pixels a line; the lines of a full-rate frame a write may start at */
	uint32_t word[2][6], total[2], db[2], fetch[2];         /* as found (fetch 0: not used) */
	vm_offset_t dsi;
	thread_call_t call;
	volatile uint64_t busy;         /* the last picture, touch or key */
	uint64_t ask;                   /* when the full rate was asked for */
	uint32_t under0, fifo0[2];      /* before the last write: underruns; the hosts' FIFO errors that could not be cleared */
	struct vrr_look a;              /* the last look */
	uint32_t rests, backs, missed, late, late_max, under, fifo, us, us_max, mhz[2]; /* kern.icevrr */
	uint32_t waits;                 /* looks before the first picture */
	uint32_t turns, khz, told;      /* rows changed and checked; the display clock; the rate macOS was told (0: vsync=) */
	uint64_t mon;                   /* the last sign of a monitor */
} vrr;

static LCK_GRP_DECLARE(vrr_grp, "icevrr");
static LCK_SPIN_DECLARE(vrr_lock, &vrr_grp);    /* with interrupts off: a write is timed to the line, and the hooks come from any thread */

static boolean_t
vrr_enter(void)
{
	const boolean_t on = ml_set_interrupts_enabled(FALSE);

	lck_spin_lock(&vrr_lock);
	return on;
}

static void
vrr_leave(boolean_t on)
{
	lck_spin_unlock(&vrr_lock);
	(void)ml_set_interrupts_enabled(on);
}

/* one plain 32-bit str (the Gunyah MMIO rule: as vb_rd's ldr) */
static void
vrr_wr(vm_offset_t b, uint32_t o, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]\n\tdsb sy" : : "r" (v), "r" (b + o) : "memory");
}

static uint32_t
vrr_intf(unsigned i, uint32_t o)
{
	return vb_rd(d.mdss, VRR_INTF(i) + o);
}

/* DSI host I's FIFO errors */
static uint32_t
vrr_fifo(unsigned i)
{
	return vb_rd(vrr.dsi + i * VRR_DSI_STEP, VRR_DSI_FIFO) & VRR_FIFO_ERR;
}

static uint32_t
vrr_us(uint32_t lines)
{
	return (uint32_t)((uint64_t)lines * vrr_row[vrr.row].ps / 1000000);
}

/* a frame at the full rate, as written last */
static uint32_t
vrr_frame_us(void)
{
	return vrr_us(VRR_FULL);
}

/* for the display's tick: the same in ns */
uint32_t
hakios_iceland_dpu_frame_ns(void)
{
	return (uint32_t)((uint64_t)VRR_FULL * vrr_row[vrr.row].ps / 1000);
}

/* the lines of INTF_1's frame F, now at line L: the last write counts from frame vrr.from on */
static uint32_t
vrr_len(uint32_t f, uint32_t l)
{
	const uint32_t n = (int32_t)(f - vrr.from) >= 0 ? vrr.now : vrr.was;

	return l > n ? vrr.vt : n;
}

/* the next look in US microseconds (the lock held, so the last one to set it knows everything) */
static void
vrr_next(uint32_t us, bool sharp)
{
	uint64_t at;

	clock_interval_to_deadline(us, NSEC_PER_USEC, &at);
	vrr.sharp = sharp;
	(void)thread_call_enter_delayed_with_leeway(vrr.call, NULL, at, 0, sharp ? THREAD_CALL_DELAY_SYS_CRITICAL : THREAD_CALL_DELAY_SYS_NORMAL);
}

static void
vrr_see(struct vrr_look *s)
{
	for (unsigned i = 0; i < 2; i++) {
		for (unsigned n = 0; n < 3; n++) {      /* again when a frame began in between */
			s->f[i] = vrr_intf(i, INTF_FRAMES);
			s->l[i] = vrr_intf(i, INTF_LINES);
			if (vrr_intf(i, INTF_FRAMES) == s->f[i]) {
				break;
			}
		}
	}
	s->at = mach_absolute_time();
	s->gone = mach_continuous_time() - s->at;
}

/* an underrun of a link, FIFO errors of the hosts (their bits) since the last write */
static bool
vrr_dry(void)
{
	return vb.under != vrr.under0 || (vb_rd(d.mdss, VB_ST) & VB_UNDER) != 0;
}

static uint32_t
vrr_fifos(void)
{
	return (vrr_fifo(0) & ~vrr.fifo0[0]) | (vrr_fifo(1) & ~vrr.fifo0[1]);
}

/* the system slept since the last look: the frames went on, the clock did not (GONE: how far the clock that runs through sleep is ahead now) */
static bool
vrr_slept(uint64_t gone)
{
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(gone > vrr.a.gone ? gone - vrr.a.gone : 0, &ns);
	return ns > 1000000;
}

/* what was wrong until now is no new fault: the underruns counted, the hosts' FIFO errors cleared (one that stays set is no new one) */
static void
vrr_base(void)
{
	const uint32_t old = vb_rd(d.mdss, VB_ST) & VB_UNDER;

	if (old != 0) {                         /* one that the vblank interrupt, armed only while the tick runs, has not taken */
		vb.under++;
		vrr_wr(d.mdss, VB_CLR, old);
	}
	vrr.under0 = vb.under;
	for (unsigned i = 0; i < 2; i++) {
		if ((vrr.fifo0[i] = vrr_fifo(i)) != 0) {
			vrr_wr(vrr.dsi + i * VRR_DSI_STEP, VRR_DSI_FIFO, vrr.fifo0[i]);
			vrr.fifo0[i] = vrr_fifo(i);
		}
	}
}

/* P123-65: link I's words are row R's (the two lengths apart) */
static bool
vrr_holds(unsigned i, const struct vrr_row *r)
{
	const vm_offset_t h = vrr.dsi + i * VRR_DSI_STEP;
	bool same = (vb_rd(h, VRR_DSI_TOTAL) & 0xffff) == r->ht - 1;

	for (unsigned k = 0; k < vrr.words; k++) {
		same &= vrr_intf(i, vrr_iword[k]) == r->intf[k];
	}
	for (unsigned k = 0; k < 3; k++) {
		same &= vb_rd(h, vrr_word[k]) == r->dsi[k];
	}
	return same;
}

/*
 * Both links to the row wanted, at its full rate or (REST) at rest. Only between the last picture line and the end of the running frame, else
 * false and nothing is written (ANYWHERE: the last resort). The words first, then the four triggers in one go, so the hosts and the interfaces
 * always change at the same frame: with under 8 lines (25 us) left they wait for line 8 of the next one. Before that line nobody has measured
 * them: the late changes under our own Linux ended in line 8 or later, and the hosts may start their frame some lines after the counter. False
 * as well while a change of before still waits for its frame's end: words written over at that end would be taken half old and half new.
 */
static bool
vrr_put(bool rest, bool anywhere)
{
	const struct vrr_row *r = &vrr_row[vrr.want];
	const uint32_t vt = r->vt * (rest ? vrr.mul : 1), ht = vrr.both ? r->ht : vrr.ht;
	const uint32_t f = vrr_intf(0, INTF_FRAMES), l0 = vrr_intf(0, INTF_LINES), l1 = vrr_intf(1, INTF_LINES), len = vrr_len(f, l0);

	if (!anywhere && (MIN(l0, l1) < vrr.first || MAX(l0, l1) > len - VRR_FULL + vrr.last || (vb_rd(d.mdss, CTL0_FLUSH) & CTL_FLUSH_INTF))) {
		return false;
	}
	if (vrr.row != 0 && vrr.want != 0 && !vrr_slept(mach_continuous_time() - mach_absolute_time())) {
		const uint32_t fifo = vrr_fifos();              /* P123-65: at 144 Hz it counts all the same: the look after this write says so */

		vrr.fifo |= fifo;
		vrr.bad |= vrr_dry() | (fifo != 0) << 1;
	}
	vrr_base();
	for (unsigned i = 0; i < 2; i++) {
		const vm_offset_t h = vrr.dsi + i * VRR_DSI_STEP;

		vrr_wr(h, VRR_DSI_DB, 1);
		for (unsigned k = 0; k < 6; k++) {
			vrr_wr(h, vrr_word[k], vrr.both && k < 3 ? r->dsi[k] : vrr.word[i][k]);
		}
		vrr_wr(h, VRR_DSI_TOTAL, (vt - 1) << 16 | (vrr.both ? ht - 1 : vrr.total[i] & 0xffff));
		vrr_wr(d.mdss, VRR_INTF(i) + INTF_VPERIOD, ht * vt);
		for (unsigned k = 0; vrr.both && k < vrr.words; k++) {
			vrr_wr(d.mdss, VRR_INTF(i) + vrr_iword[k], r->intf[k]);
		}
		if (vrr.fetch[i] != 0) {                /* (never with both rows) */
			vrr_wr(d.mdss, VRR_INTF(i) + INTF_PROG_FETCH, vrr.fetch[i] + (vt - VRR_FULL) * vrr.ht);
		}
	}
	for (unsigned n = 0; n < 80; n++) {
		const uint32_t l = vrr_intf(0, INTF_LINES);

		if (l >= 8 && l <= len - 8) {
			break;
		}
		delay(1);
	}
	const uint32_t pipes = vb_rd(d.mdss, CTL0_FLUSH);       /* a picture's flush that waits is asked for again, not taken back */

	vrr_wr(vrr.dsi, VRR_DSI_FLUSH, 1);
	vrr_wr(vrr.dsi + VRR_DSI_STEP, VRR_DSI_FLUSH, 1);
	vrr_wr(d.mdss, CTL0_INTF_FLUSH, VRR_INTF_BITS);
	vrr_wr(d.mdss, CTL0_FLUSH, pipes | CTL_FLUSH_INTF);
	vrr.was = len;
	vrr.now = vt;
	vrr.from = vrr_intf(0, INTF_FRAMES) + 1;
	if (vrr.row != vrr.want) {
		vrr.row = vrr.want;
		vrr.turn = true;
		vrr.epoch += !(vrr.epoch & 1);
		vrr.ht = ht;
		vrr.vt = r->vt * vrr.mul;
		vrr.first = (r->dsi[1] >> 16) + 4;
		vrr.last = r->vt - 12;
		rr.vtotal = r->vt;
	}
	return true;
}

/* the full rate again (P123-65: of the row wanted), now if the running frame is in its front porch; returns when to look again (us). *SHARP: the
 * running frame is a full-rate one already (a look found something wrong, or the row changes): its front porch has a few lines only, so the next
 * look is timed to the line as vrr_rest's */
static uint32_t
vrr_full(bool *sharp)
{
	const uint32_t f = vrr_intf(0, INTF_FRAMES), l = vrr_intf(0, INTF_LINES), len = vrr_len(f, l), left = len > l ? len - l : 0;
	uint64_t ns = 0;

	absolutetime_to_nanoseconds(mach_absolute_time() - vrr.ask, &ns);
	if (vrr.want > vrr.row && ns > 150000000) {     /* 144 Hz is not written inside a picture: then it stays as it is */
		vrr.want = vrr.row;
		vrr.fast = vrr.back = false;
		return VRR_WATCH_US;
	}
	bool done = vrr_put(false, ns > 150000000);     /* (150 ms: four long frames gone by) */

	for (unsigned n = 0; !done && n < 40 && len == VRR_FULL; n++) {
		const uint32_t at = vrr_intf(0, INTF_LINES);

		if (at + 12 < vrr.first || at > vrr.last) {
			break;
		}
		delay(1);
		done = vrr_put(false, false);
	}
	if (!done) {
		const uint32_t us = 10 + vrr_us(l < vrr.first ? vrr.first - l : left + vrr.first);

		*sharp = len == VRR_FULL;
		if (*sharp && vrr.sharp) {                      /* woken too late for the few lines: earlier next time */
			vrr.lead = MIN(vrr.lead * 2, 1200);
		}
		return *sharp ? MAX(us, vrr.lead + 1) - vrr.lead : us;
	}
	vrr.back = vrr.slow = false;
	vrr.step = 1;
	vrr.tries = 0;
	vrr.us = (uint32_t)(ns / 1000) + vrr_us(left + (vrr.from - f - 1) * len);
	vrr.us_max = MAX(vrr.us_max, vrr.us);
	return vrr_us(left + 2 * VRR_FULL);
}

/* the rest, when it is due: the long frame, in the front porch's few lines; returns when to look again (us) */
static uint32_t
vrr_rest(bool *sharp)
{
	const uint64_t busy = vrr.busy;
	uint64_t ns = 0;
	bool done = false;

	absolutetime_to_nanoseconds(mach_absolute_time() - busy, &ns);
	if (ns / 1000 < VRR_REST_US) {
		return VRR_REST_US - (uint32_t)(ns / 1000);
	}
	if (!d.live || vrr.dark || (dpo != NULL && dpo->hw)) {
		return VRR_WATCH_US;
	}
	if (vb_rd(d.mdss, CTL0_FLUSH) & (d.flush_mask | cur.mask | CTL_FLUSH_INTF)) {
		return 20000;
	}
	const uint32_t l = vrr_intf(0, INTF_LINES);

	if (l + 12 >= vrr.first && l <= vrr.last) {
		vrr.slow = true;                        /* first: a picture or a touch from here on asks for 120 Hz */
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		for (unsigned n = 0; n < 100 && vrr.busy == busy && !(done = vrr_put(true, false)) && vrr_intf(0, INTF_LINES) <= vrr.last; n++) {
			delay(1);
		}
		vrr.slow = done;
	}
	if (done) {
		vrr.epoch += !(vrr.epoch & 1);
		vrr.step = 1;
		vrr.tries = 0;
		return vrr_us(VRR_FULL + vrr.vt);
	}
	if (vrr.busy != busy) {
		return VRR_REST_US;
	}
	if (vrr.sharp) {                                /* woken too late for the few lines: earlier next time; not again and again */
		vrr.missed++;
		vrr.lead = MIN(vrr.lead * 2, 1200);
		if (++vrr.tries > 16) {
			vrr.tries = 0;
			return VRR_WATCH_US;
		}
	}
	*sharp = true;
	return MAX(vrr_us((l < vrr.first - 400 ? 0 : VRR_FULL) + vrr.first - l), vrr.lead + 1) - vrr.lead;
}

/* what is wrong with the links since the last write (NULL: nothing); over NS since the last look also their rate, *mhz (0: the first look) */
static const char *
vrr_wrong(const struct vrr_look *b, uint64_t ns, uint32_t *mhz)
{
	const int64_t want = (int64_t)(ns * 1000 / vrr_row[vrr.row].ps), tol = want / 100 + 40;
	const bool dry = vrr_dry() || (vrr.bad & 1);
	const uint32_t fifo = vrr_fifos();

	vrr.under += dry;
	vrr.fifo |= fifo;
	if (vb_rd(d.mdss, CTL0_FLUSH) & CTL_FLUSH_INTF) {
		return "the frame length was not taken";
	}
	for (unsigned i = 0; i < 2; i++) {
		const int64_t got = (int64_t)(b->f[i] - vrr.a.f[i]) * vrr.now + b->l[i] - vrr.a.l[i];

		if (vrr_intf(i, INTF_VPERIOD) != vrr.ht * vrr.now || vb_rd(vrr.dsi + i * VRR_DSI_STEP, VRR_DSI_TOTAL) >> 16 != vrr.now - 1 ||
		    (vrr.both && !vrr_holds(i, &vrr_row[vrr.row]))) {
			return "a frame length does not read back";
		}
		if (ns != 0 && (got < want - tol || got > want + tol)) {
			return "a link does not keep the rate";
		}
		if (ns != 0 && i == 0) {
			*mhz = (uint32_t)(got * 1000000000000ll / (int64_t)(ns * vrr.now));
		}
	}
	return dry ? "a link ran dry (underrun)" : fifo != 0 || vrr.bad != 0 ? "a DSI host's FIFO ran over or dry" : NULL;
}

/* a look found something wrong: 120 Hz, written again whatever was there; 144 Hz not again in this boot */
static uint32_t
vrr_failed(bool *sharp)
{
	vrr.good = 0;
	vrr.fails++;
	vrr.want = 0;
	vrr.fast = false;
	vrr.bad = 0;
	vrr.slow = vrr.back = true;
	vrr.ask = mach_absolute_time();
	return vrr_full(sharp);
}

/* after a write a first look one whole new frame later (the registers and the error bits) and a second one some frames on (the rate as well); at
 * rest one every 5 s; when to look again (us) */
static uint32_t
vrr_check(const char **why, bool *sharp)
{
	struct vrr_look b;
	uint64_t ns = 0;
	uint32_t mhz = 0;

	vrr_see(&b);
	if (vrr.step == 1) {
		if ((int32_t)(b.f[0] - vrr.from) < 1 && vrr.tries++ < 8) {
			return vrr_us(VRR_FULL);
		}
		if ((*why = vrr_wrong(&b, 0, &mhz)) == NULL) {
			vrr.a = b;
			vrr.step = 2;
			return vrr_us(vrr.now * (vrr.slow ? 3 : 6));
		}
		return vrr_failed(sharp);
	}
	absolutetime_to_nanoseconds(b.at - vrr.a.at, &ns);
	if (vrr_slept(b.gone) || ns > 20ull * NSEC_PER_SEC) {
		vrr_base();                                     /* (what happened to the links meanwhile is no fault of the last write) */
		vrr.a = b;
		return vrr_us(vrr.now * 6);
	}
	if ((*why = vrr_wrong(&b, ns, &mhz)) == NULL) {
		vrr.mhz[vrr.slow] = mhz;
		vrr.a = b;
		if (vrr.step == 2) {
			vrr.step = 0;
			vrr.slow ? vrr.rests++ : vrr.turn ? vrr.turns++ : vrr.backs++;
			vrr.turn = false;
			vrr.epoch += !vrr.slow && (vrr.epoch & 1);      /* steady at the full rate again */
			if (vrr.fails != 0 && ++vrr.good >= 32) {
				vrr.fails = 0;
			}
		}
		return vrr.slow || vrr.hz == 0 ? VRR_WATCH_US : VRR_REST_US;
	}
	return vrr_failed(sharp);
}

/* P123-65: a second display runs, or was started or seen in the last 5 s (its end counts from the first look that finds it gone) */
static bool
vrr_monitor(void)
{
	const bool on = dpo != NULL && dpo->hw;
	uint64_t ns = 0;

	if (on || vrr.seen) {
		vrr.mon = mach_absolute_time();
	}
	vrr.seen = on;
	absolutetime_to_nanoseconds(mach_absolute_time() - vrr.mon, &ns);
	return vrr.mon != 0 && ns / 1000 < VRR_WATCH_US;
}

/* P123-65: 144 Hz is looked at every 5 s as well; not while the display is off, and not for what the panel's own commands left behind */
static bool
vrr_due(void)
{
	uint64_t ns = 0;

	if (vrr.row == 0) {
		return false;
	}
	if (vrr.dark || vrr.stale) {
		vrr.stale = vrr.dark;
		vrr_base();
		vrr_see(&vrr.a);
		return false;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - vrr.a.at, &ns);
	return ns > 4500000000ull;
}

/*
 * The display's AHB branch in GCC is on, so its registers and DISPCC's can be read (read only; hakios_iceland_dpu_ssip's rule: a read behind a stopped
 * clock never completes). *AHB: that branch's word; *SSIP: DISPCC's SS IP branch, only to be said: the links do not need it, our own Linux runs this
 * panel with it off (every clock list stored from this tablet).
 */
static bool
vrr_clocks(uint32_t *ahb, uint32_t *ssip)
{
	const vm_offset_t gcc = ml_io_map_unmappable((vm_offset_t)(KA_GCC_DISP_AHB_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO);
	const vm_offset_t cc = ml_io_map_unmappable((vm_offset_t)(KA_DISPCC_SSIP_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO);

	*ahb = gcc != 0 ? vb_rd(gcc, KA_GCC_DISP_AHB_CBCR & 0xfff) : KA_CBCR_OFF;
	const bool on = KA_AHB_ON(*ahb);

	*ssip = on && cc != 0 ? vb_rd(cc, KA_DISPCC_SSIP_CBCR & 0xfff) : 0;
	if (gcc) {
		ml_io_unmap(gcc, 0x1000);
	}
	if (cc) {
		ml_io_unmap(cc, 0x1000);
	}
	return on;
}

/* P123-65: the display clock in kHz, 0: not known. DISPCC 0x09ba2000: MDP's RCG CFG +0x8168 (divider in halves 4:0, source 10:8: 1 = PLL0), PLL0's
 * L +0x10 and ALPHA +0x14 (16 bits), of 19.2 MHz (linux a2e1ea44d3c3 dispcc-kaanapali.c, clk-alpha-pll.c, GPL: facts only). Read only */
static uint32_t
vrr_mdp_khz(void)
{
	uint32_t ahb, ssip, khz = 0;

	if (!vrr_clocks(&ahb, &ssip)) {
		return 0;
	}
	const vm_offset_t pll = ml_io_map_unmappable((vm_offset_t)0x09ba2000, 0x1000, VM_WIMG_IO);
	const vm_offset_t cc = ml_io_map_unmappable((vm_offset_t)(KA_DISPCC_SSIP_CBCR & ~0xfffull), 0x1000, VM_WIMG_IO);

	if (pll != 0 && cc != 0) {
		const uint32_t cfg = vb_rd(cc, 0x168), half = cfg & 0x1f;

		if (((cfg >> 8) & 7) == 1) {
			khz = (19200 * (vb_rd(pll, 0x10) & 0xffff) + (uint32_t)((19200ull * (vb_rd(pll, 0x14) & 0xffff)) >> 16)) * 2 / (MAX(half, 1) + 1);
		}
	}
	if (pll) {
		ml_io_unmap(pll, 0x1000);
	}
	if (cc) {
		ml_io_unmap(cc, 0x1000);
	}
	return khz;
}

/* P123-65: what 144 Hz needs beside its words, before the change (thread context, no lock): NULL, or what is missing. The two memory votes are made */
static const char *
vrr_needs(void)
{
	if ((vrr.khz = vrr_mdp_khz()) < 319000) {
		return "the display clock is not known or under 319 MHz";
	}
	if (!dpo_bw(false, true)) {
		return "the display's bus takes no vote";
	}
	hakios_iceland_panel_ddr_kbps = 6074218;                /* DDR 1555 MHz: the level above the lit display's own, 1353 */
	return NULL;
}

/* once, before anything is written: NULL when both links run as our 120 Hz mode says, else what does not */
static const char *
vrr_found(void)
{
	uint32_t end = VRR_FULL, ahb, ssip;

	if (vb_rd(d.mdss, CTL0_INTF_ACTIVE) != VRR_INTF_BITS || vb_rd(d.mdss, CTL0_INTF_MASTER) != 2) {
		return "CTL_0 does not drive INTF_1 and INTF_2";
	}
	const bool clocks = vrr_clocks(&ahb, &ssip);

	printf("icevrr: clocks: gcc_disp_ahb %08x (%s); mdss_mdp_ss_ip %08x, not needed\n", ahb, clocks ? "on" : "NOT on", ssip);
	if (!clocks) {
		return "the display's AHB clock is not on";
	}
	if (vrr.dsi == 0) {
		vrr.dsi = ml_io_map_unmappable((vm_offset_t)VRR_DSI_PA, VRR_DSI_STEP + 0x1000, VM_WIMG_IO);
	}
	if (vrr.dsi == 0) {
		return "the DSI hosts are not mapped";
	}
	for (unsigned i = 0; i < 2; i++) {
		const vm_offset_t h = vrr.dsi + i * VRR_DSI_STEP;
		const uint32_t ver = vb_rd(h, 0), ctrl = vb_rd(h, VRR_DSI_CTRL), engine = vrr_intf(i, INTF_ENGINE), cfg = vrr_intf(i, INTF_CONFIG);
		const uint32_t ht = vrr_intf(i, INTF_HSYNC) >> 16, per = vrr_intf(i, INTF_VPERIOD);

		vrr.fetch[i] = cfg >> 31 ? vrr_intf(i, INTF_PROG_FETCH) : 0;
		vrr.total[i] = vb_rd(h, VRR_DSI_TOTAL);
		vrr.db[i] = vb_rd(h, VRR_DSI_DB);
		for (unsigned k = 0; k < 6; k++) {
			vrr.word[i][k] = vb_rd(h, vrr_word[k]);
		}
		const uint32_t v0 = vrr.word[i][1] & 0xffff, v1 = vrr.word[i][1] >> 16;

		printf("icevrr: link %u: engine %x, %u pixels a line, period %u, config %08x, fetch %u; DSI %08x ctrl %03x total %08x active %08x %08x "
		    "buffered %u fifo %08x\n", i, engine, ht, per, cfg, vrr.fetch[i], ver, ctrl, vrr.total[i], vrr.word[i][0], vrr.word[i][1], vrr.db[i],
		    vb_rd(h, VRR_DSI_FIFO));
		if (!(engine & 1) || (ctrl & 3) != 3 || ver >> 16 < 0x2002) {
			return "a link is not a running video link with a double buffer";
		}
		if (ht == 0 || per != ht * VRR_FULL || (i != 0 && ht != vrr.ht) || vrr.total[i] >> 16 != VRR_FULL - 1 || v1 - v0 != 2400 || v1 > 2690) {
			return "a link does not run our 120 Hz mode (2700 lines, 2400 of them picture)";
		}
		vrr.ht = ht;
		vrr.first = MAX(vrr.first, v1 + 4);
		end = vrr.fetch[i] != 0 ? MIN(end, vrr.fetch[i] / ht + 1) : end;     /* a frame's words are taken where its fetch starts */
	}
	vrr.last = end - 12;
	if (vrr.last < vrr.first + 6 || vrr.last > VRR_FULL) {
		return "the next frame's fetch leaves no room in the front porch";
	}
	const uint32_t l0 = vrr_intf(0, INTF_LINES), l1 = vrr_intf(1, INTF_LINES), apart = MAX(l0, l1) - MIN(l0, l1);

	return apart > 4 && apart < VRR_FULL - 4 ? "the two links are not in step" : NULL;
}

/* the one thread call: whatever is due next */
static void
vrr_run(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	const char *why = NULL, *no = NULL;
	bool sharp = false, off = false;
	const bool fast = vrr.fast;
	uint32_t us;

	if (vrr.end || (vrr.hz == 0 && !vrr.both)) {
		return;
	}
	if (vrr.hz != 0 && !vrr.rest) {
		if (d.live && vrr.busy != 0) {                  /* once the display scans the pictures out itself (dpu-direct) and shows one */
			vrr.rest = true;
			why = vrr.ok ? NULL : vrr_found();
		} else if (vrr.waits++ >= 60) {
			why = "no picture of the direct path in 5 minutes";
		} else if (!vrr.both) {
			vrr_next(VRR_WATCH_US, false);
			return;
		}
		if (why != NULL) {
			vrr.hz = 0;
			printf("icevrr: off, nothing written: %s\n", why);
			if (!vrr.both) {
				return;
			}
			why = NULL;
		} else if (vrr.rest) {
			printf("icevrr: on: %u Hz (%u lines a frame) after 1 s without a picture, a touch or a key; 120 Hz with the first one; written "
			    "in lines %u to %u; checked after each change (icevrr=0 off)\n", vrr_row[vrr.row].hz / vrr.mul, vrr.vt, vrr.first, vrr.last);
			vrr.lead = 300;
			vrr.ok = true;
		}
	}
	bool up = fast && vrr.row == 0 && !vrr.back && vrr.step == 0 && !vrr_monitor();

	if (up && (no = vrr_needs()) != NULL) {                 /* 144 Hz again: the monitor has been gone for 5 s */
		vrr.fast = up = false;
	}
	for (unsigned n = 0; vrr.sharp && n < 1500; n++) {      /* the few lines are near: wait for them here, with interrupts on */
		const uint32_t l = vrr_intf(0, INTF_LINES);

		if (l + 10 >= vrr.first || l + 500 < vrr.first) {
			break;
		}
		delay(1);
	}
	const boolean_t s = vrr_enter();
	const uint32_t backs = vrr.backs, turns = vrr.turns;

	if (vrr.end || (vrr.hz == 0 && !vrr.both)) {            /* the run's end came first */
		vrr_leave(s);
		return;
	}
	if (up && !vrr.back && !vrr_monitor()) {
		vrr.want = 1;
		vrr.back = true;
		vrr.ask = mach_absolute_time();
	}
	if (vrr.back) {
		us = vrr_full(&sharp);
	} else if (vrr.step != 0 || vrr.slow || vrr_due()) {
		us = vrr_check(&why, &sharp);
	} else {
		us = vrr.hz != 0 && vrr.rest ? vrr_rest(&sharp) : VRR_WATCH_US;
	}
	if (vrr.fails >= 3 && !vrr.back && ((vrr.step == 0 && !vrr.slow) || vrr.fails >= 8)) {
		off = true;                                     /* 120 Hz is written and checked (or its counters do not say so) */
		vrr.hz = 0;
		vrr.slow = vrr.back = false;
	} else if (vrr.hz != 0 || vrr.fast || vrr.back || vrr.step != 0) {
		vrr_next(us, sharp);
	}
	const bool slower = vrr.both && vrr.row == 0 && vrr.want == 0;

	vrr_leave(s);
	if (slower) {
		hakios_iceland_panel_ddr_kbps = 0;              /* DDR's floor of the lit display as at 120 Hz */
	}
	if (why != NULL) {
		printf("icevrr: %s: 120 Hz written again (failure %u, off after 3; FIFO errors %x)\n", why, vrr.fails, vrr.fifo);
	}
	if (vrr.turns != turns) {
		printf("icepanel_hz: the panel runs at %u.%03u Hz (change %u)\n", vrr.mhz[0] / 1000, vrr.mhz[0] % 1000, vrr.turns);
	}
	if (fast && !vrr.fast) {
		printf("icepanel_hz: 120 Hz for the rest of this boot%s%s\n", no != NULL ? ": " : "", no != NULL ? no : "");
	}
	if (off) {
		printf("icevrr: OFF for this boot: the panel stays at 120 Hz%s\n", vrr.fails >= 8 ? ", NOT confirmed by its counters" : "");
	}
	if (vrr.backs != backs && (vrr.backs & (vrr.backs - 1)) == 0) {
		printf("icevrr: %u rests: %u.%03u Hz at rest, %u.%03u Hz at work; 120 Hz back after %u us (longest %u); pictures late %u (at most %u "
		    "refreshes); underruns %u, FIFO errors %x\n", vrr.rests, vrr.mhz[1] / 1000, vrr.mhz[1] % 1000, vrr.mhz[0] / 1000, vrr.mhz[0] % 1000,
		    vrr.us, vrr.us_max, vrr.late, vrr.late_max, vrr.under, vrr.fifo);
	}
}

/* a picture is coming, a finger or a side key is down (any thread): the rest starts anew; at rest: 120 Hz */
void
hakios_iceland_dpu_awake(void)
{
	if (vrr.hz == 0) {
		return;
	}
	vrr.busy = mach_absolute_time();
	__atomic_thread_fence(__ATOMIC_SEQ_CST);        /* against vrr_rest: it sees this time, or this sees vrr.slow */
	if (vrr.slow) {
		const boolean_t s = vrr_enter();

		if (vrr.slow && vrr.hz != 0) {
			if (!vrr.back) {
				vrr.back = true;
				vrr.ask = mach_absolute_time();
			}
			bool sharp = false;
			const uint32_t us = vrr_full(&sharp);

			vrr_next(us, sharp);
		}
		vrr_leave(s);
	}
}

/* the display goes off (its vblank is paused) or on again: no rest while it is off */
static void
vrr_dark(bool dark)
{
	vrr.dark = dark;
	vrr.stale |= dark;
	hakios_iceland_dpu_awake();
}

/* the second display is about to start (thread context): 120 Hz first; the picture lines of a long frame take 8 ms. P123-65: from 144 Hz as well, and
 * checked; 144 Hz again when none was started or seen for 5 s */
static void
vrr_away(void)
{
	if (vrr.both) {
		const boolean_t s = vrr_enter();

		vrr.mon = mach_absolute_time();
		if (vrr.want != 0 && !vrr.end) {
			bool sharp = false;

			vrr.want = 0;
			vrr.back = true;
			vrr.ask = vrr.mon;
			const uint32_t us = vrr_full(&sharp);

			vrr_next(us, sharp);
		}
		vrr_leave(s);
	}
	hakios_iceland_dpu_awake();
	for (unsigned n = 0; (vrr.slow || (vrr.both && (vrr.back || vrr.step != 0))) && n < (vrr.both ? 150 : 30); n++) {
		IOSleep(1);
	}
}

static bool
vrr_steady(void)
{
	return !(vrr.epoch & 1);
}

/* for the display's tick: another number: the rate changed since; odd: not (yet) the plain full rate */
uint32_t
hakios_iceland_dpu_rate_epoch(void)
{
	return vrr.epoch;
}

/* us until the long frame being scanned ends; 0: the frame is a full-rate one */
uint32_t
hakios_iceland_dpu_long_left(void)
{
	if (vrr_steady()) {
		return 0;
	}
	const uint32_t f = vrr_intf(0, INTF_FRAMES), l = vrr_intf(0, INTF_LINES), len = vrr_len(f, l);

	return len <= vrr_row[0].vt || l > len ? 0 : vrr_us(len - l) + 1;
}

/* right after a flip: how many full-rate refreshes later its picture shows because a long frame is being scanned */
static void
vrr_late(void)
{
	const uint32_t n = MIN(hakios_iceland_dpu_long_left() / vrr_us(VRR_FULL), vrr.vt / VRR_FULL - 1);

	if (n != 0) {
		vrr.late++;
		vrr.late_max = MAX(vrr.late_max, n);
	}
}

/* CTL_0's flush of the panel's pipes MASK. An INTF flush of ours that still waits is asked for again with it, never taken back.
 * ALONE (a panic, loader_return): no lock */
static void
ctl0_flush(uint32_t mask, bool alone)
{
	if (!vrr.ok) {
		wr(d.mdss, CTL0_FLUSH, mask);
		return;
	}
	const boolean_t s = alone ? FALSE : vrr_enter();

	vrr_wr(d.mdss, CTL0_FLUSH, mask | (vb_rd(d.mdss, CTL0_FLUSH) & CTL_FLUSH_INTF));
	if (!alone) {
		vrr_leave(s);
	}
}

/*
 * The run's end, and loader_return (QUIET, also after a panic): 120 Hz, the hosts as found. The other processors still run in both. So first the
 * hooks and the thread call are told to write nothing more, and then only the lock says which length was written last: a change that is being
 * written at this moment is finished before. QUIET waits for the lock 2 ms at most, the processor that panicked may hold it: then nobody knows,
 * and 120 Hz is written in any case.
 */
static void
vrr_home(bool quiet)
{
	bool done = false, lock = true;

	vrr.hz = 0;
	vrr.end = true;
	if (!vrr.ok) {
		return;
	}
	for (unsigned n = 0; !done && n <= 5000; n++) {         /* the front porch comes within 9 ms */
		const boolean_t s = ml_set_interrupts_enabled(FALSE);

		for (unsigned k = 0; lock && !lck_spin_try_lock(&vrr_lock); k++) {
			lock = !quiet || k < 2000;
			delay(1);
		}
		vrr.want = 0;
		done = (lock && vrr.row == 0 && vrr.now == VRR_FULL) || vrr_put(false, n == 5000);
		if (lock) {
			lck_spin_unlock(&vrr_lock);
		}
		(void)ml_set_interrupts_enabled(s);
		delay(10);
	}
	for (unsigned n = 0; n < 500 && (vb_rd(d.mdss, CTL0_FLUSH) & CTL_FLUSH_INTF); n++) {
		delay(100);
	}
	delay(100);                             /* (the hosts may take their length some lines after the interfaces) */
	for (unsigned i = 0; i < 2; i++) {
		vrr_wr(vrr.dsi + i * VRR_DSI_STEP, VRR_DSI_DB, vrr.db[i]);
	}
	vrr.ok = vrr.slow = false;
}

/* from the refresh probe (the panel's video timing engine found) */
static void
vrr_start(void)
{
	uint32_t w = 0, p = 0;

	(void)PE_parse_boot_argn("icevrr", &w, sizeof(w));
	(void)PE_parse_boot_argn("icepanel_hz", &p, sizeof(p));
	if (w == 0 && p != 144) {
		return;
	}
	vrr.call = thread_call_allocate_with_options(vrr_run, NULL, THREAD_CALL_PRIORITY_HIGH, THREAD_CALL_OPTIONS_ONCE);
	if (vrr.call != NULL) {
		vrr.hz = w == 0 ? 0 : w == 60 ? 60 : 30;
		vrr.mul = w == 0 ? 1 : 120 / vrr.hz;
		vrr.vt = VRR_FULL * vrr.mul;
		vrr.was = vrr.now = VRR_FULL;
		if (w != 0) {
			vrr_next(VRR_WATCH_US, false);
		}
	}
}

/*
 * P123-65, icepanel_hz=144: once, from the display's start (thread context), before macOS is told a rate and before a program can open the display.
 * The change is made by the thread call, as every later one; this waits until it is checked, about 0.1 s.
 */
void
hakios_iceland_dpu_panel_start(void)
{
	const char *why = NULL;
	uint32_t p = 0;

	if (vrr.both || !PE_parse_boot_argn("icepanel_hz", &p, sizeof(p)) || p != 144) {
		return;
	}
	if (!hakios_iceland_dpu_refresh_probe() || rr.video == ~0u || vrr.call == NULL) {
		why = "no running video timing is known (vsync-lock=1)";
	} else if (d.mdss == 0 && (d.mdss = ml_io_map_unmappable((vm_offset_t)MDSS_PA, MDSS_SIZE, VM_WIMG_IO)) == 0) {
		why = "the display is not mapped";
	} else {
		why = vrr_found();
	}
	for (unsigned i = 0; i < 2 && why == NULL; i++) {
		const uint32_t words = vrr_intf(i, 0x060) & 0x10 ? 6 : 5;

		vrr.words = i == 0 ? words : vrr.words;
		printf("icepanel_hz: link %u: %x %x %x %x %x %x, cfg2 %x; DSI %x\n", i, vrr_intf(i, vrr_iword[0]), vrr_intf(i, vrr_iword[1]),
		    vrr_intf(i, vrr_iword[2]), vrr_intf(i, vrr_iword[3]), vrr_intf(i, vrr_iword[4]), vrr_intf(i, vrr_iword[5]), vrr_intf(i, 0x060),
		    vrr.word[i][2]);
		/* (bits 31 to 29 of the config: a fetch start, active windows of its own: words that are in no row here) */
		if (words != vrr.words || !vrr_holds(i, &vrr_row[0]) || vrr_intf(i, INTF_CONFIG) >> 29 != 0) {
			why = "a link's words are not our 120 Hz row";
		}
	}
	if (why == NULL && (why = vrr_needs()) == NULL) {
		const boolean_t s = vrr_enter();

		vrr.ok = vrr.both = vrr.fast = vrr.back = true;
		vrr.lead = 300;
		vrr.want = 1;
		vrr.ask = mach_absolute_time();
		vrr_next(0, false);
		vrr_leave(s);
		for (unsigned n = 0; n < 80 && (vrr.back || vrr.step != 0); n++) {
			IOSleep(5);
		}
		if (vrr.row == 0 || vrr.back || vrr.step != 0) {
			why = "the change is not confirmed";
			vrr.fast = false;
			vrr_away();
		} else {
			vrr.told = vrr_row[1].hz;
		}
	}
	printf("icepanel_hz: %s%s (display clock %u kHz)\n", why == NULL ? "144 Hz" : "stays at 120 Hz: ", why == NULL ? "" : why, vrr.khz);
}

/* the rate macOS is told when it is not the one of vsync= (0: that one) */
uint32_t
hakios_iceland_dpu_panel_hz(void)
{
	return vrr.told;
}

/*
 * kern.icevrr (read only; ask for it by name): the rate at rest asked for (0: off), the rate written now, rests and returns checked, the
 * two measured rates (mHz), how long 120 Hz took to be in force again (last, longest), pictures shown later than at 120 Hz and by how many
 * refreshes at most, underruns, the DSI hosts' FIFO error bits seen (VRR_FIFO_ERR), failures, wakes too late for the few lines. P123-65: the rate
 * macOS was told (0: vsync=), changes between 120 and 144 Hz checked, the display clock (0: not read).
 */
static int
sysctl_icevrr SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[320];
	const int n = scnprintf(text, sizeof(text), "hz=%u now=%u rests=%u backs=%u rest_mhz=%u full_mhz=%u back_us=%u back_max_us=%u late=%u late_max=%u "
	    "under=%u fifo=%x fails=%u missed=%u panel=%u turns=%u mdp_khz=%u", vrr.hz, vrr_row[vrr.row].hz / (vrr.slow ? vrr.mul : 1), vrr.rests,
	    vrr.backs, vrr.mhz[1], vrr.mhz[0], vrr.us, vrr.us_max, vrr.late, vrr.late_max, vrr.under, vrr.fifo, vrr.fails, vrr.missed, vrr.told, vrr.turns,
	    vrr.khz);

	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icevrr, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_icevrr, "A",
    "the Pad 4's panel at rest (icevrr): rates, returns to 120 Hz, late pictures");

/* ---- Track B1: OPD2513 DPU 13.0 UBWC 6.0 direct scanout (opt-in icedpu_ubwc=1, default 0) ---------------------- */

static void
ubwc_setup(void)
{
	uint32_t on = 0;

	if (!PE_parse_boot_argn("icedpu_ubwc", &on, sizeof(on)) || on == 0 || !d.live) {
		return;
	}
	if (ub == NULL) {
		ub = kalloc_data(sizeof(*ub), Z_WAITOK | Z_ZERO);
		if (ub == NULL) {
			printf("icedpu: ubwc: allocation failed\n");
			return;
		}
	}
	for (unsigned p = 0; p < 4; p++) {
		const uint32_t r = rec0[p];

		ub->lin_fmt[p] = rd(d.mdss, r + REC_FMT);
		ub->lin_unpack[p] = rd(d.mdss, r + REC_UNPACK);
		ub->lin_op[p] = rd(d.mdss, r + REC_OP_MODE);
		ub->lin_uctl[p] = rd(d.mdss, r + REC_UBWC_CTL);
		ub->lin_str0[p] = rd(d.mdss, r + REC_STRIDE);
		ub->lin_str1[p] = rd(d.mdss, r + REC_STRIDE1);
		ub->lin_meta[p] = rd(d.mdss, r + REC_META_ADDR);
		ub->lin_xy[p] = rd(d.mdss, r + REC_XY);
	}
	ub->enabled = true;
	ub->active = false;
	ub->err = false;
	printf("icedpu: ubwc: armed (icedpu_ubwc=1, mdss_static=%#x, lin_fmt0=%#x, lin_op0=%#x)\n",
	    rd(d.mdss, MDSS_UBWC_STATIC), ub->lin_fmt[0], ub->lin_op[0]);
}

static void
ubwc_restore_linear_regs(void)
{
	if (ub == NULL || !d.live) {
		return;
	}
	for (unsigned p = 0; p < 4; p++) {
		const uint32_t r = rec0[p];

		wr(d.mdss, r + REC_UBWC_ERR, 0x80000000u);
		wr(d.mdss, r + REC_FMT, ub->lin_fmt[p]);
		wr(d.mdss, r + REC_UNPACK, ub->lin_unpack[p]);
		wr(d.mdss, r + REC_OP_MODE, ub->lin_op[p]);
		wr(d.mdss, r + REC_UBWC_CTL, ub->lin_uctl[p]);
		wr(d.mdss, r + REC_STRIDE, ub->lin_str0[p]);
		wr(d.mdss, r + REC_STRIDE1, ub->lin_str1[p]);
		wr(d.mdss, r + REC_META_ADDR, ub->lin_meta[p]);
		wr(d.mdss, r + REC_XY, ub->lin_xy[p]);
	}
	ub->active = false;
}

bool
hakios_iceland_dpu_ubwc_on(void)
{
	return d.live && ub != NULL && ub->enabled && !ub->err;
}

void
hakios_iceland_dpu_ubwc_restore_linear(void)
{
	if (ub != NULL && ub->active && d.live) {
		ubwc_restore_linear_regs();
		ctl0_flush(d.flush_mask, false);
	}
}

bool
hakios_iceland_dpu_ubwc_flip(uint32_t iova, uint32_t meta_off)
{
	if (!hakios_iceland_dpu_ubwc_on() || hakios_iceland_dpu_faulted()) {
		return false;
	}
	if (ub->active) {
		bool any_err = false;

		for (unsigned p = 0; p < 4; p++) {
			const uint32_t e = rd(d.mdss, rec0[p] + REC_UBWC_ERR) & 0x7fffffffu;

			if (e != 0u) {
				ub->last_err[p] = e;
				any_err = true;
			}
		}
		if (any_err) {
			ub->errs++;
			ub->err = true;
			ubwc_restore_linear_regs();
			ctl0_flush(d.flush_mask, false);
			printf("icedpu: ubwc: decode error (%x/%x/%x/%x): falling back to linear\n",
			    ub->last_err[0], ub->last_err[1], ub->last_err[2], ub->last_err[3]);
			return false;
		}
	}
	const uint32_t pix_off = meta_off != 0u ? meta_off : UBWC_META_BYTES_DEF;

	hakios_iceland_dpu_awake();
	dtr_flip(iova + pix_off);
	l2_flip();
	for (unsigned p = 0; p < 4; p++) {
		const uint32_t r = rec0[p];

		wr(d.mdss, r + REC_UBWC_ERR, 0x80000000u);
		wr(d.mdss, r + REC_FMT, UBWC_FMT_XB24);
		wr(d.mdss, r + REC_UNPACK, UBWC_UNPACK_AB24);
		wr(d.mdss, r + REC_OP_MODE, ub->lin_op[p] | 0x0001u);
		wr(d.mdss, r + REC_UBWC_CTL, UBWC_CTL_RGB32);
		wr(d.mdss, r + REC_STRIDE, UBWC_YSTRIDE0);
		wr(d.mdss, r + REC_STRIDE1, 0u);
		wr(d.mdss, r + REC_META_ADDR, iova);
		wr(d.mdss, r + REC_ADDR, iova + pix_off);
	}
	ub->active = true;
	ub->flips++;
	ctl0_flush(d.flush_mask, false);
	vrr_late();
	return true;
}

static int
sysctl_icedpu_ubwc SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[192];
	const uint32_t st = d.mdss != 0 ? rd(d.mdss, MDSS_UBWC_STATIC) : 0u;
	int n;

	if (ub == NULL) {
		n = scnprintf(text, sizeof(text), "en=0 act=0 err=0 errs=0 flips=0 static=%#x last=0/0/0/0", st);
	} else {
		n = scnprintf(text, sizeof(text), "en=%u act=%u err=%u errs=%u flips=%u static=%#x last=%x/%x/%x/%x",
		    (unsigned)ub->enabled, (unsigned)ub->active, (unsigned)ub->err, ub->errs, ub->flips, st,
		    ub->last_err[0], ub->last_err[1], ub->last_err[2], ub->last_err[3]);
	}
	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icedpu_ubwc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_icedpu_ubwc, "A",
    "OPD2513 DPU 13.0 UBWC 6.0 direct scanout status (icedpu_ubwc=1)");
#endif /* XNU_TARGET_OS_OSX */