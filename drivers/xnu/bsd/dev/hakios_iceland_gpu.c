/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") GPU, an Adreno 840 (Linux a8xx_catalog.c: chip id 0x44050a01,
 * ADRENO_8XX_GEN2, GMU firmware gen80200_gmu.bin): a survey kit. Only with boot-arg icegpu=N; without it nothing here is
 * touched. No command submission: the 3D core's command processor, its SQE / AQE microcode and the zap shader are not
 * loaded (Linux needs none of them for what is done here: a6xx_gmu_resume brings the GMU up and the GPU's power is the
 * GMU's "OOB GPU" answer; the SQE and zap only come in a8xx_hw_init).
 *
 *   icegpu=1  read only. gpucc (always reachable: its bus clock gcc_gpu_cfg_ahb is critical) and GCC's GPU votes and
 *             clocks; then, only if the CX power switch reads on AND the GMU's clocks run, the GMU, its RSCC, cx_misc and
 *             the GX switch; only if CX is on AND the SMMU's clock runs, the GPU's SMMU (globals, stream matching, context
 *             banks). RPMh: cmd-db's levels of gfx / mx / cx / gmxc / gbx and the bus managers SH0 / MC0 / ACV / CN0 (read
 *             only; nothing is voted). The GMU firmware in md1's fw/ checked (block layout, version word).
 *   icegpu=2  ... and powered up the way Linux's a6xx_gmu_resume does it for a8xx: CX switch, GPLL0 vote, PLL0 for the
 *             GMU's 475 MHz, the hub at 150 MHz, the GMU's clocks, an SMMU context for the GMU's stream 5, TrustZone's
 *             gpu_init_regs, the GMU's firmware, its start, HFI, the perf and bus tables, "start", a speed vote, then the
 *             GPU's power asked for ("OOB GPU set") and the chip id read (cx_misc SLICE_ENABLE_FINAL: Linux's
 *             a8xx_gpu_get_slice_info adds the slice count to the DT's 0x44050a01; Fedora reports 0x44050a31, 3 slices)
 *             with the 3D core's first registers; OOB cleared; held 10 s (a line a second); then
 *             the GMU stopped the short way (Linux's a6xx_gmu_force_off) and everything put back as the survey found it
 *   icegpu=3  as 2, but the way down is Linux's clean one (a6xx_gmu_shutdown: idle wait, PREPARE_SLUMBER, busy wait, HFI
 *             stopped, CM3 reset, the RSCC put to sleep, GX checked off and collapsed if stuck), then every clock / PLL /
 *             RCG / switch / SMMU register put back, then a second survey compared register by register with the first
 *   icegpu=4  as 3, and before the hold the 3D core (a8xx_gpu.c hw_init): OOB GPU set again, the core's own SMMU
 *             context (bank 0, streams 0 and 1, ACTLR 0x303, HUPCF), the register init (kaanapali_nonctxt_regs, UBWC
 *             6.0 / hbb 16, bicubic weights, APRIV), fw/gen80200_sqe.fw into memory and the SQE started, CP_ME_INIT,
 *             the zap shader fw/gen80200_zap.mbn through TrustZone (PAS 13, gpu_microcode_mem 0x9959a000),
 *             CP_SET_SECURE_MODE 0, GMEM protection, then a first fence: CP_NOP, CP_MEM_WRITE of a word, CP_EVENT_WRITE7
 *             (CACHE_CLEAN, user 32-bit to memory) of fence 1. On the way down: GBIF halted, SQE off, the zap given up
 *             (PAS shutdown 13), OOB cleared, then stage 3's clean way down and bank 0 put back like the GMU's.
 *             Still no protection table, clock gating, preemption, interrupts, AQE or IB.
 *   icegpu=5  as 4, plus (data-a-live's Adreno 8xx rules, values from the Pad's Linux): TrustZone's wait-queue answer 2
 *             resumed (WAITQ_RESUME, as the ADSP kit) under the shared SCM lock; the CP protect table
 *             (kaanapali_protect_regs, SoC table) in hw_init's order; hardware clock gating (a8xx_set_hwcg) after the zap;
 *             the completion interrupt (GIC SPI 300 = INTID 332, level; RBBM_INT_0_MASK RB_DONE_TS | CACHE_FLUSH_TS,
 *             polling kept as the fallback and the log says which saw it); after the first fence one indirect buffer
 *             (CP_INDIRECT_BUFFER to a CP_MEM_WRITE) and a second fence with CP_EVENT_WRITE7's IRQ bit; then the IB's
 *             page unmapped with a per-page TLB invalidation (TLBIVA + sync). GX_BW_PERF_VOTE before OOB GPU set was
 *             already the order (a6xx_gmu_resume, as Linux on this tablet). ArmSmmu4K-style tables: left for stage 6.
 *   icegpu=6  as 5, then the kernel API (the base of a later IOKit user client / Turnip back end) instead of the plain
 *             hold: TrustZone opens the CP's SMMU aperture for bank 0; two per-process address spaces (own tables and
 *             ASID, a 4 GB window at 4 GB, the kernel's 0..2 GB shared); one IB per space writing to the same GPU
 *             address -> two different pages (the CP switches tables with CP_SMMU_TABLE_UPDATE); 64 submissions
 *             alternating spaces, each fence waited on the interrupt; one submission a second for 10 s (the
 *             GPU kept powered between them); an unmap with per-page TLBIVA for that ASID; the spaces destroyed (ring
 *             back on the kernel's tables first). Then stage 5's way down. Idle power collapse (IFPC) is stage 7.
 *             icegpu_persist=1 (with 6): the GPU as a service for the whole run (the base for Metal / CoreAnimation):
 *             brought up as stage 6 does (stage 5's short core checks kept), then no self-test and no hold,
 *             RedwoodGPU and /dev/icegpu served until the
 *             run ends; the run's orderly end (redwood_adreno_stop: loader_return_after, "xl stop", five fingers) asks
 *             for the way down and waits for it (RedwoodGPU stopped, clients torn down, stage 5's clean way down,
 *             re-survey); a panic's loader_return halts the core's bus (hakios_iceland_gpu_quiesce).
 *             Levels 1-6 without it are unchanged.
 *             With icegpu_persist there is no start delay (3 s without it): the service is up before
 *             launchd. icegpu_metal=1 (with persist): the kernel names the Metal plug-in on IOAcceleratorES
 *             (MetalPluginName RedwoodMetal, MetalPluginClassName NativeAdrenoMetalDevice) as RedwoodGPU starts, and
 *             takes the names away again on the way down (Metal kit 3: the render server through Metal).
 * Any failure stops at once and takes the way down (force-off + put back). Every register write is logged
 * ("icegpu: w NAME @PA: old -> new"); the GMU's TCM words (thousands) and memory contents are counted, not listed.
 * Fixed: a hold of 10 s, perf index 1 = 160 MHz (0 is "off"), the opp-supported-hw mask 0x4 (the Pad's stock speed
 * bin 0xfc = Linux's speedbin index 2).
 * kit2 g-gpu: icegpu_restart=0 (default 1, stage 6) no hang restart; icegpu_hangtest=S (default 0) its proof S s into the
 * persistent service (see gpu_restart / hang_test). STAB: icegpu_restart=2 the restart as a CX power cycle (restart_cycle),
 * icegpu_eco25=1 (default 0) TPL1_DBG_ECO_CNTL1 bit 25.
 * PEER1 item 1.3 (8 Dec), icegpu_restart=3 (opt-in; the absent word stays 1, nothing built in): =2's CX cycle plus
 * per-space hang containment (method: yzddmr6 31ca947 / 5a3ad43, lenzhang-based -- the method only, written fresh here; no
 * CM3 / GMU_BCR choreography, no LLCC access, no new GMU/DDR vote). The space whose submission hung is marked lost
 * (gspace.lost): its queued jobs replay as fence-only packets, innocent jobs replay with their words, the culprit is
 * never re-run, and later submissions to it are fence-only too. The kernel space is never contained (an unidentified
 * or kernel-space hang keeps today's retry-once behaviour, so icegpu_hangtest still proves the same thing).
 * S10G K2 (13 Dec), icegpu_restart=4 (opt-in until the device proof): =2's CX cycle, but only the hung job is skipped (its
 * fence written as done, yz 37f56ffd, MIT; Linux msm recover_worker); its space is NOT marked lost and replays its later jobs;
 * a second hang of the same space inside 2 s falls back to =3's containment for that space.
 * S10G K1 (13 Dec), icegpu_ifpc bit 0x4 (with 0x1; opt-in until the tablet proof, off-word icegpu_ifpc=0): IFPC live,
 * "stage 7" -- in DCVS's idle state the GMU OOB GPU vote is released (core_oob_put) so the GMU can collapse GX after its
 * hysteresis, and re-taken (ifpc_wake, core_oob_get) before any GX register access; CP_RB_WPTR writes go through the
 * GMU AHB fence retry. Method: UniXNU-sheng 1247dd5 GpuIfpc.h / GpuPowerProbe.cpp gIfpc* (BSD-2-Clause-Patent); bits
 * and lists: the owner's Linux a2e1ea44 (facts only). No LLCC, no DDR vote change, no SH0, no other GMU vote.
 *
 * S15-G (14 Dec): icegpu_recover (built in 1, off-word 0; method: yzddmr6 5c7882b4 A830Recovery.cpp, 37f56ffd, 0b18a992, MIT,
 * notice kept: Copyright the yzddmr6 authors; adapted, not copied): the hang recovery as yz runs it -- with icegpu_restart
 * absent, the CX power cycle with only the hung job skipped (the =4 mode), a failed recovery step the only way the GPU is
 * given up (no "third failure in a row" switch-off), and the rows "recover:" (hang detected, reset steps, recovered, time).
 * icegpu_recover=0: as before (restart mode from icegpu_restart, three failures in a row switch restarts off, no rows).
 * S16 K2 (15 Dec): icegpu_recover code default 1 again, the recovery's first step now the warm reset (restart_core, rst1o's
 * method, 3 of 3 on the Pad) with =4's culprit-only replay, the CX cycle only if that stops, the clean gmu_shutdown skipped inside a
 * recovery (GN-01); the collapse verdict row from what CX lost (GN-02); icegpu_cxvote APPS gfx / gmxc votes around a CX power-up
 * (GN-10, 0 off); icegpu_dcvs_refcap (8 refused votes in a row, then DCVS off; 0 off; GN-05); icewake_votelog rows (C2-M06).
 * icegpu_cyc 0x2 / 0x3 (GN-03) are test words only: crec3a / crec3b run them with icegpu_restart=4 given (the cycle path).
 * icegpu_dcvs=2 (icegpu_dcvs=1 stays the governor above): yz's A830Dcvs window policy (0.75 target busy, +2 levels at 0.90,
 * a burst stopped at the sustain level, one level down after 4 / 6 quiet windows), a vote the GMU refuses is kept and voted
 * again next window (Linux a6xx_gmu_set_freq), a vote with no answer goes to the recovery; every boost / floor / cap below
 * the decision is the existing code. Rows "dcvs: full:" (residency per mille, transitions a second).
 *
 * Cross-checked against two ports that run the same Adreno 840 (SM8850) under XNU (method only, read only):
 * data-a-live (ShueiTsuki, APSL-2.0 kernel patches 0162-0170: CX collapsed at boot with waits / RETAIN_FF preset, 24 SMRs
 * free, GMU in reset; GMU boot, HFI, perf / bw tables, GX vote, OOB GPU set, GX on, RBBM_STATUS read) and songyuan
 * (UniXNU, BSD-2-Clause-Patent, MyronGpuPower.cpp: the same Linux order including PLL0 / RCGs). Their deltas taken over
 * (each re-derived from the Pad's Linux): the GMU context bank's ACTLR (arm-smmu-qcom.c: 0x303 for qcom,adreno-gmu),
 * GMU2HOST mask ~CM3_FAULT before the vote and OOB, the GX-on poll after the OOB ack. No code of theirs is copied.
 *
 * Every value is the Pad's own (q90t tree; recorded Fedora state in iceland-mainline docs/tests: area-audio-1 genpd
 * summary has gpu_cc_cx_gdsc off at idle; area-display-1 msm params chip_id 0xfc44050a31; arm-smmu 3da0000: 24 stream
 * match groups, 21 context banks, stage 1 48-bit VA -> 36-bit IPA):
 *   kaanapali.dtsi    gpu@3d00000 (0x6c000) + cx_mem 0x3d9e000 (0x2000); gmu@3d37000 (0x68000), clocks gpucc ahb,
 *                     cx_gmu, cxo, gcc gpu_gemnoc_gfx, gpucc hub_cx_int; power-domains gpucc CX_GDSC, gxclkctl GX_GDSC;
 *                     iommus adreno_smmu 5 (the GPU: 0, 1); gmu OPPs 475/575/700/725/750 MHz; gxclkctl@3d64000 (GX on
 *                     rpmhpd GFX + GMXC + CX GDSC); gpucc@3d90000 (0x9800; parents bi_tcxo_div2, GCC GPLL0, GPLL0_DIV);
 *                     adreno_smmu iommu@3da0000 (0x40000, clock gpucc GPU_SMMU_VOTE, CX GDSC, dma-coherent);
 *                     gpu_opp_table (+ kaanapali-oneplus-iceland.dts: 1000/1050 MHz at 16500000 kBps, 1100 MHz TURBO_L2)
 *   gpucc-kaanapali.c PLL0 Taycan EKO_T (= Taycan ELU layout) 950 MHz: L 0x31 cal_l 0x48 alpha 0x7aaa, config
 *                     0x25c400e7 / 0x0a8062e0 / 0xf51dea20, user 0x408 / 0x2; gmu_clk_src 0x9318 (475 MHz = PLL0 even,
 *                     src 2 div 1), hub_clk_src 0x93f0 (150 MHz = GPLL0_DIV src 6 div 2), both hw_clk_ctrl; branches ahb
 *                     0x90bc, cx_gmu 0x90d4, cxo 0x90e4, hub_cx_int 0x90e8, gpu_smmu_vote 0x7000; CX GDSC 0x9080, hw ctrl
 *                     status 0x9094, VOTABLE, RETAIN_FF, waits 2/2/8; gxclkctl-kaanapali.c GX GDSC 0x4024 (POLL_CFG_GDSCR)
 *   gcc-kaanapali.c   gcc@100000: gpu_gpll0_div vote 0x52000 bit 16 (the hub's parent), gpu_gemnoc_gfx 0x71010,
 *                     gpu_cfg_ahb 0x71004 critical
 *   a8xx_catalog.c    0x44050a01: gmu_chipid 0x8020100, a840_gbif (QSB_SIDE0-3 0x00071e20, CX_CONFIG 0x20023000),
 *                     bcms SH0 /16, MC0 /4, ACV fixed perfmode bit 2 from 10687500 kBps; speedbins 252 -> index 2
 *   a6xx_gmu.c        resume / fw_start / fw_load / start / hfi_start, force_off / shutdown / rpmh_stop (a840: RSCC
 *                     status bit 30), arc / dep / bw votes, memory layout (icache 0x4000 16M-16K, dummy 0x60000000 16K,
 *                     debug 0x60400000 28K, log + hfi 16K each); RSCC at the GPU's base + 0x50000; a6xx_hfi.c
 *                     (a8xx perf table, bw table, core fw start, start, GX_BW_PERF_VOTE, PREPARE_SLUMBER)
 *   qcom_scm.c        gpu_init_regs: SIP service 0x28 command 1, ALWAYS_EN | TSENSE_EN
 *   arm-smmu.h        sCR0 / IDR0 / IDR1 / SMR / S2CR / CB layout
 * Register numbers: hakios_gen8_regs.h (generated from Linux's a6xx.xml / a6xx_gmu.xml; a8xx-generic, not chip data).
 * The method follows HakiOS's hakios_dada_gpu.c phases 1-4 (no value of dada's is used).
 * Not done (as Linux does, left out here): the boot bandwidth vote of the GPU's interconnect path (DDR is up for the
 * CPUs; the GMU votes its own from the bus table), ACD (opp-acd-level + AOSS "gpu acd"), IFPC / BCL / CLX features, the
 * GMU interrupts (masked; the kit polls), the GBIF halt (no command ever reached the core).
 * Lines go to the kernel log, prefixed "icegpu:".
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/sched_prim.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#include "hakios_gen8_regs.h"
#include "hakios_iceland_tsens.h"     /* w4-perf: icegpu_thermal=1 reads the gpuss sensors (tsens5 0-10) */

#define say(...) printf("icegpu: " __VA_ARGS__)
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics; 0x08 = the register-write trace once the GPU serves */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern vm_offset_t ml_io_map_unmappable(vm_offset_t phys_addr, vm_size_t size, unsigned int flags);
extern void ml_io_unmap(vm_offset_t addr, vm_size_t sz);
extern uint64_t kvtophys(vm_offset_t va);
extern boolean_t ml_set_interrupts_enabled(boolean_t enable);
extern const uint8_t *redwood_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

void hakios_iceland_gpu_init(void);

/* one plain load / store (the SMMU's global space may be the hypervisor's imitation: simplest forms only) */
static uint32_t __attribute__((noinline))
rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static void __attribute__((noinline))
wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
}

static void
settle(void)
{
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
sleep_us(uint32_t us)
{
	delay_for_interval(us, NSEC_PER_USEC);
}

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

/* ---- the Pad's blocks ----------------------------------------------------------------------------------------- */

#define GCC_PHYS                0x00100000UL
#define GCC_SIZE                0x80000UL
#define GCC_GPLL0_VOTE          0x52000         /* bit 15 gpu_gpll0_clk_src, bit 16 gpu_gpll0_div_clk_src */
#define GCC_VOTE_GPLL0_DIV      (1u << 16)
#define GCC_GPU_CFG_AHB_CBCR    0x71004         /* critical */
#define GCC_GPU_GEMNOC_GFX_CBCR 0x71010

#define GPU_PHYS                0x03d00000UL    /* gpu 0x6c000, gmu 0x3d37000, gxclkctl 0x3d64000, gpucc, cx_mem */
#define GPU_SIZE                0xa0000UL
#define GPUCC_OFF               0x90000UL
#define RSCC_OFF                0x50000UL       /* a6xx_gmu_init, a8xx: the GPU's base + 0x50000 */
#define CX_MISC_OFF             0x9e000UL       /* gpu reg "cx_mem" 0x3d9e000 */
#define GX_GDSCR_OFF            0x68024UL       /* gxclkctl 0x3d64000 + 0x4024 */

#define SMMU_PHYS               0x03da0000UL
#define SMMU_SIZE               0x40000UL

#define CMD_DB_PHYS             0x81c60000UL
#define CMD_DB_SIZE             0x20000UL

/* gpucc-kaanapali.c */
#define PLL0                    0x0000
#define PLL_MODE                0x00
#define PLL_OPMODE              0x04
#define PLL_STATE               0x08
#define PLL_STATUS              0x0c
#define PLL_L                   0x10
#define PLL_ALPHA               0x14
#define PLL_USER_CTL            0x18
#define PLL_USER_CTL_U          0x1c
#define PLL_CONFIG_CTL          0x20
#define PLL_CONFIG_CTL_U        0x24
#define PLL_CONFIG_CTL_U1       0x28
#define PLL_TEST_CTL            0x2c
#define PLL_TEST_CTL_U          0x30
#define PLL_OUTCTRL             (1u << 0)
#define PLL_RESET_N             (1u << 2)
#define PLL_LOCK_DET            (1u << 31)
#define PLL_RUN                 1u
#define PLL_STANDBY             0u
#define PLL_OUT_MASK            7u
#define PLL_VOTE_RUN            (1u << 25)      /* LUCID_EVO_ENABLE_VOTE_RUN (FSM mode) */
#define GMU_RCGR                0x9318
#define HUB_RCGR                0x93f0
#define HUB_DIV                 0x9430
#define RCG_UPDATE              (1u << 0)
#define RCG_ROOT_EN             (1u << 1)
#define RCG_ROOT_OFF            (1u << 31)
#define RCG_CFG_GMU_475         (2u << 8 | 1u | 1u << 20)       /* PLL0 even, div 1, hw_clk_ctrl */
#define RCG_CFG_HUB_150         (6u << 8 | 3u | 1u << 20)       /* GPLL0_DIV, div 2, hw_clk_ctrl */
#define CBCR_AHB                0x90bc
#define CBCR_CX_GMU             0x90d4
#define CBCR_CXO                0x90e4
#define CBCR_HUB_CX_INT         0x90e8
#define CBCR_MEMNOC_GFX         0x90ec
#define CBCR_GX_GMU             0x9060
#define CBCR_SMMU_VOTE          0x7000
#define CBCR_HUB_AON            0x93ec
#define CBCR_RSCC_HUB_AON       0x93e8
#define CBCR_RSCC_XO_AON        0x9004
#define CBCR_CXO_AON            0x9008
#define CBCR_ENABLE             (1u << 0)
#define CBCR_OFF                (1u << 31)
#define CX_GDSCR                0x9080
#define CX_GDS_HW_CTRL          0x9094
#define GDSC_SW_COLLAPSE        (1u << 0)
#define GDSC_RETAIN_FF          (1u << 11)
#define GDSC_WAIT_MASK          (0xfu << 20 | 0xfu << 16 | 0xfu << 12)
#define GDSC_WAIT_CX            (2u << 20 | 2u << 16 | 8u << 12)
#define GDSC_POWER_ON           (1u << 31)
#define GDSC_DOWN_COMPLETE      (1u << 15)      /* in GDSCR + 4 (POLL_CFG_GDSCR) */

/* a8xx_catalog.c / a6xx_gmu.c */
#define GMU_CHIPID              0x8020100u
#define DT_CHIP_ID              0x44050a01u
#define GMU_STREAM              5u
#define OOB_GPU_SET             (1u << 30)
#define OOB_GPU_ACK             (1u << 31)
#define OOB_GPU_CLEAR           (1u << 31)
#define RSCC_ASLEEP_A840        (1u << 30)
#define CX_BUSY_GPU             (1u << 23)      /* GPUBUSYIGNAHB */
#define CX_BUSY_CXGXCPU         (1u << 30)      /* CXGXCPUBUSYIGNAHB */

static vm_offset_t gcc, gpu, smmu;
static const uint8_t *cmd_db;
static uint32_t writes;

#define GPUCC(off)              (gpu + GPUCC_OFF + (off))

/* kit2 g-gpu (D1): the hang restart's hw_init writes are counted, not listed (its own line says how many) */
static bool wlog_quiet;
/* kit2 QUIET8 (icequiet family 0x08): once the GPU serves, a write is counted, not listed (int3a: 612 lines in 500 s) */
#define ICEQUIET_GPUTRACE 0x08u
static bool wlog_served;

/* every register write: what it was, what it is set to */
static void
wlog(vm_offset_t va, uint64_t pa, const char *name, uint32_t v)
{
	uint32_t was = rd(va);

	wr(va, v);
	writes++;
	/* S12-014 icequiet family 0x100 (repeating traces): the same lines every few ms in every RAM boot; with icequiet=0 they print as before, icequiet=0x100 (or the default 1) leaves them out (the GMU's interrupt set / clear writes, ~650 each per boot) */
	if (!wlog_quiet && !wlog_served && !(hakios_icequiet(0x100u) && strnstr(name, "_INTR_", strlen(name)) != NULL)) {
		say("w %s @%#llx: %#x -> %#x\n", name, pa, was, v);
	}
}

#define W_GCC(off, name, v)     wlog(gcc + (off), GCC_PHYS + (off), name, v)
#define W_CC(off, name, v)      wlog(GPUCC(off), GPU_PHYS + GPUCC_OFF + (off), name, v)
#define W_G(reg, v)             wlog(gpu + 4UL * (reg), GPU_PHYS + 4UL * (reg), #reg, v)
#define W_RSCC(reg, v)          wlog(gpu + RSCC_OFF + 4UL * (reg), GPU_PHYS + RSCC_OFF + 4UL * (reg), #reg, v)
#define W_SMMU(off, name, v)    wlog(smmu + (off), SMMU_PHYS + (off), name, v)
#define G(reg)                  rd(gpu + 4UL * (reg))
#define RSCC(reg)               rd(gpu + RSCC_OFF + 4UL * (reg))
#define CXM(reg)                rd(gpu + CX_MISC_OFF + 4UL * (reg))
#define CC(off)                 rd(GPUCC(off))

static bool
wait_bits(vm_offset_t a, uint32_t mask, uint32_t want, uint32_t us)
{
	for (uint32_t t = 0; t < us; t += 10) {
		if ((rd(a) & mask) == want) {
			return true;
		}
		sleep_us(10);
	}
	return (rd(a) & mask) == want;
}

/* ---- state found, state now ---------------------------------------------------------------------------------- */

static bool
cx_on(void)
{
	return (CC(CX_GDS_HW_CTRL) & GDSC_POWER_ON) != 0;
}

static bool
clock_runs(uint32_t cbcr)
{
	return (CC(cbcr) & CBCR_OFF) == 0;
}

/* Linux reads the GMU block only with CX on and the GMU's ahb / gmu / hub clocks enabled */
static bool
gmu_readable(void)
{
	return cx_on() && clock_runs(CBCR_AHB) && clock_runs(CBCR_CX_GMU) && clock_runs(CBCR_HUB_CX_INT);
}

static bool
smmu_readable(void)
{
	return cx_on() && clock_runs(CBCR_SMMU_VOTE);
}

struct sreg {
	const char *name;
	uint8_t where;                  /* 0 gcc, 1 gpucc, 2 gpu block (gmu readable), 3 rscc, 4 cx_misc */
	uint32_t off;                   /* bytes (gcc, gpucc, gpu block offset) or words (gpu regs, rscc, cx_misc) */
};
#define S_GCC(o)        { #o, 0, o }
#define S_CC(o)         { #o, 1, o }
#define S_G(r)          { #r, 2, r }
#define S_R(r)          { #r, 3, r }
#define S_X(r)          { #r, 4, r }
static const struct sreg survey_regs[] = {
	S_GCC(GCC_GPLL0_VOTE), S_GCC(GCC_GPU_CFG_AHB_CBCR), S_GCC(GCC_GPU_GEMNOC_GFX_CBCR),
	{ "PLL0_MODE", 1, PLL0 + PLL_MODE }, { "PLL0_OPMODE", 1, PLL0 + PLL_OPMODE }, { "PLL0_STATE", 1, PLL0 + PLL_STATE },
	{ "PLL0_STATUS", 1, PLL0 + PLL_STATUS }, { "PLL0_L", 1, PLL0 + PLL_L }, { "PLL0_ALPHA", 1, PLL0 + PLL_ALPHA },
	{ "PLL0_USER_CTL", 1, PLL0 + PLL_USER_CTL }, { "PLL0_USER_CTL_U", 1, PLL0 + PLL_USER_CTL_U },
	{ "PLL0_CONFIG_CTL", 1, PLL0 + PLL_CONFIG_CTL }, { "PLL0_CONFIG_CTL_U", 1, PLL0 + PLL_CONFIG_CTL_U },
	{ "PLL0_CONFIG_CTL_U1", 1, PLL0 + PLL_CONFIG_CTL_U1 }, { "PLL0_TEST_CTL", 1, PLL0 + PLL_TEST_CTL },
	{ "PLL0_TEST_CTL_U", 1, PLL0 + PLL_TEST_CTL_U },
	{ "GMU_RCGR_CMD", 1, GMU_RCGR }, { "GMU_RCGR_CFG", 1, GMU_RCGR + 4 }, { "HUB_RCGR_CMD", 1, HUB_RCGR },
	{ "HUB_RCGR_CFG", 1, HUB_RCGR + 4 }, S_CC(HUB_DIV),
	S_CC(CBCR_AHB), S_CC(CBCR_CX_GMU), S_CC(CBCR_CXO), S_CC(CBCR_HUB_CX_INT), S_CC(CBCR_MEMNOC_GFX), S_CC(CBCR_GX_GMU),
	S_CC(CBCR_SMMU_VOTE), S_CC(CBCR_HUB_AON), S_CC(CBCR_RSCC_HUB_AON), S_CC(CBCR_RSCC_XO_AON), S_CC(CBCR_CXO_AON),
	S_CC(CX_GDSCR), S_CC(CX_GDS_HW_CTRL),
	S_G(G8_GMU_CM3_SYSRESET), S_G(G8_GMU_CM3_FW_INIT_RESULT), S_G(G8_GMU_CORE_FW_VERSION), S_G(G8_GMU_HFI_CTRL_STATUS),
	S_G(G8_GMU_GMU2HOST_INTR_INFO), S_G(G8_GMU_AO_HOST_INTERRUPT_STATUS), S_G(G8_GMU_PWR_CLK_STATUS),
	S_G(G8_GPU_GMU_CX_GMU_RPMH_POWER_STATE), S_G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS), S_G(G8_GMU_GENERAL_8),
	S_G(G8_GMU_GENERAL_9), S_G(G8_GMU_GENERAL_10), S_G(G8_GMU_HFI_QTBL_ADDR), S_G(G8_GMU_CM3_BOOT_CONFIG),
	S_R(G8_GPU_RSCC_RSC_STATUS0_DRV0), S_R(G8_RSCC_SEQ_BUSY_DRV0),
	S_X(G8_CX_MISC_CX_MISC_SW_FUSE_VALUE), S_X(G8_CX_MISC_CX_MISC_SLICE_ENABLE_FINAL), S_X(G8_CX_MISC_CX_MISC_TCM_RET_CNTL),
	S_X(G8_CX_MISC_CX_MISC_GFX_PWR_CLK_STATUS),
	{ "GX_GDSCR", 2, (uint32_t)(GX_GDSCR_OFF / 4) }, { "GX_GDSCR_CFG", 2, (uint32_t)((GX_GDSCR_OFF + 4) / 4) },
};
#define SURVEY_REGS             (sizeof(survey_regs) / sizeof(survey_regs[0]))

#define SMMU_SMRS_MAX           128
#define SMMU_CBS_MAX            128
struct snapshot {
	bool valid[SURVEY_REGS];
	uint32_t value[SURVEY_REGS];
	bool cx, gmu, smmu;
	uint32_t scr0, idr0, idr1, idr2, gfsr, nsmr, ncb;
	uint32_t smr[SMMU_SMRS_MAX], s2cr[SMMU_SMRS_MAX], cb_sctlr[SMMU_CBS_MAX], cbar[SMMU_CBS_MAX];
};
static struct snapshot found, after;
static uint32_t smmu_pgsize = 0x1000, smmu_numpage = 32;

static vm_offset_t
sreg_va(const struct sreg *r)
{
	switch (r->where) {
	case 0: return gcc + r->off;
	case 1: return GPUCC(r->off);
	case 2: return gpu + 4UL * r->off;
	case 3: return gpu + RSCC_OFF + 4UL * r->off;
	default: return gpu + CX_MISC_OFF + 4UL * r->off;
	}
}

static uint64_t
sreg_pa(const struct sreg *r)
{
	return r->where == 0 ? GCC_PHYS + r->off : GPU_PHYS + (sreg_va(r) - gpu);
}

static void
smmu_geometry(uint32_t idr1)
{
	smmu_pgsize = (idr1 & (1u << 31)) ? 0x10000 : 0x1000;
	smmu_numpage = 1u << ((idr1 >> 28 & 7) + 1);
}

#define SMMU_sCR0               0x000
#define SMMU_IDR0               0x020
#define SMMU_IDR1               0x024
#define SMMU_IDR2               0x028
#define SMMU_sGFSR              0x048
#define SMMU_TLBIALLNSNH        0x068
#define SMMU_TLBIALLH           0x06c
#define SMMU_sTLBGSYNC          0x070
#define SMMU_sTLBGSTATUS        0x074
#define SMMU_SMR(n)             (0x800 + 4 * (n))
#define SMMU_S2CR(n)            (0xc00 + 4 * (n))
#define SMMU_CBAR(n)            (smmu_pgsize + 4 * (n))
#define SMMU_CBA2R(n)           (smmu_pgsize + 0x800 + 4 * (n))
#define SMMU_CB(n)              ((smmu_numpage + (n)) * smmu_pgsize)
#define CB_SCTLR                0x00
#define CB_ACTLR                0x04
#define ACTLR_ADRENO_GMU        0x303u          /* arm-smmu-qcom.c "qcom,adreno-gmu": PREFETCH_DEEP | CPRE | CMTLB */
#define CB_TCR2                 0x10
#define CB_TTBR0                0x20
#define CB_TTBR1                0x28
#define CB_TCR                  0x30
#define CB_MAIR0                0x38
#define CB_MAIR1                0x3c
#define CB_FSR                  0x58
#define CB_FAR                  0x60
#define CB_FSYNR0               0x68
#define CB_TLBIASID             0x610
#define CB_TLBSYNC              0x7f0
#define CB_TLBSTATUS            0x7f4
#define sCR0_CLIENTPD           (1u << 0)
#define SMR_VALID               (1u << 31)
#define S2CR_FAULT              (2u << 16)

static void
survey(struct snapshot *s, bool quiet)
{
	char line[200];
	int n = 0;

	bzero(s, sizeof(*s));
	s->cx = cx_on();
	s->gmu = gmu_readable();
	s->smmu = smmu_readable();
	line[0] = 0;
	for (unsigned i = 0; i < SURVEY_REGS; i++) {
		const struct sreg *r = &survey_regs[i];

		if (r->where >= 2 && !s->gmu) {
			continue;
		}
		s->value[i] = rd(sreg_va(r));
		s->valid[i] = true;
		if (!quiet) {
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %s=%#x", r->name, s->value[i]);
			if (n > 120 || i == SURVEY_REGS - 1) {
				say(" %s\n", line);
				n = 0;
				line[0] = 0;
			}
		}
	}
	if (!quiet && n > 0) {
		say(" %s\n", line);
	}
	if (!s->smmu) {
		return;
	}
	s->scr0 = rd(smmu + SMMU_sCR0);
	s->idr0 = rd(smmu + SMMU_IDR0);
	s->idr1 = rd(smmu + SMMU_IDR1);
	s->idr2 = rd(smmu + SMMU_IDR2);
	s->gfsr = rd(smmu + SMMU_sGFSR);
	smmu_geometry(s->idr1);
	s->nsmr = s->idr0 & 0xff;
	s->ncb = s->idr1 & 0xff;
	if (s->nsmr > SMMU_SMRS_MAX || s->ncb > SMMU_CBS_MAX || smmu_numpage * smmu_pgsize * 2 > SMMU_SIZE) {
		say("SMMU: ID registers out of what this knows (idr0 %#x idr1 %#x): not read further\n", s->idr0, s->idr1);
		s->smmu = false;
		return;
	}
	for (uint32_t i = 0; i < s->nsmr; i++) {
		s->smr[i] = rd(smmu + SMMU_SMR(i));
		s->s2cr[i] = rd(smmu + SMMU_S2CR(i));
	}
	for (uint32_t i = 0; i < s->ncb; i++) {
		s->cb_sctlr[i] = rd(smmu + SMMU_CB(i) + CB_SCTLR);
		s->cbar[i] = rd(smmu + SMMU_CBAR(i));
	}
	if (quiet) {
		return;
	}
	say("SMMU: sCR0 %#x (%s) idr0 %#x idr1 %#x idr2 %#x sGFSR %#x: %u stream groups, %u context banks, %u-byte pages, "
	    "%u pages before the banks\n", s->scr0, (s->scr0 & sCR0_CLIENTPD) ? "CLIENTPD: bypass" : "translating", s->idr0,
	    s->idr1, s->idr2, s->gfsr, s->nsmr, s->ncb, smmu_pgsize, smmu_numpage);
	for (uint32_t i = 0; i < s->nsmr; i++) {
		if (s->smr[i] & SMR_VALID) {
			say("SMMU: SMR %u = %#x (stream %#x mask %#x) -> S2CR %#x\n", i, s->smr[i], s->smr[i] & 0xffff,
			    s->smr[i] >> 16 & 0x7fff, s->s2cr[i]);
		}
	}
	for (uint32_t i = 0; i < s->ncb; i++) {
		if (s->cb_sctlr[i] & 1) {
			say("SMMU: context bank %u enabled: sctlr %#x cbar %#x ttbr0 %#x%08x\n", i, s->cb_sctlr[i], s->cbar[i],
			    rd(smmu + SMMU_CB(i) + CB_TTBR0 + 4), rd(smmu + SMMU_CB(i) + CB_TTBR0));
		}
	}
}

static uint32_t
survey_compare(const struct snapshot *a, const struct snapshot *b)
{
	uint32_t differ = 0;

	for (unsigned i = 0; i < SURVEY_REGS; i++) {
		if (a->valid[i] && b->valid[i] && a->value[i] != b->value[i]) {
			differ++;
			say("differs: %s @%#llx: found %#x, now %#x\n", survey_regs[i].name, sreg_pa(&survey_regs[i]), a->value[i],
			    b->value[i]);
		} else if (a->valid[i] != b->valid[i]) {
			differ++;
			say("differs: %s readable %s before, %s now\n", survey_regs[i].name, a->valid[i] ? "was" : "was not",
			    b->valid[i] ? "is" : "is not");
		}
	}
	if (a->smmu && b->smmu) {
		if (a->scr0 != b->scr0) {
			differ++;
			say("differs: SMMU sCR0 found %#x, now %#x\n", a->scr0, b->scr0);
		}
		for (uint32_t i = 0; i < a->nsmr && i < b->nsmr; i++) {
			if (a->smr[i] != b->smr[i] || a->s2cr[i] != b->s2cr[i]) {
				differ++;
				say("differs: SMMU SMR/S2CR %u found %#x/%#x, now %#x/%#x\n", i, a->smr[i], a->s2cr[i], b->smr[i],
				    b->s2cr[i]);
			}
		}
		for (uint32_t i = 0; i < a->ncb && i < b->ncb; i++) {
			if (a->cb_sctlr[i] != b->cb_sctlr[i]) {
				differ++;
				say("differs: SMMU CB %u sctlr found %#x, now %#x\n", i, a->cb_sctlr[i], b->cb_sctlr[i]);
			}
		}
	}
	return differ;
}

/* ---- RPMh: cmd-db (read only) ------------------------------------------------------------------------------------ */

struct cmd_db_slave {
	uint16_t id, header_offset, data_offset, count, version, reserved[3];
};
struct cmd_db_entry {
	char id[8];
	uint32_t priority[2];
	uint32_t address;
	uint16_t length, offset;
};

/*
 * cmd-db is mapped as device memory: one byte at a time, never memcpy (its wide, unaligned loads fault there: run ipad8,
 * "Unaligned kernel data abort" in cmd_db_find)
 */
static void
cmd_db_copy(void *to, const uint8_t *from, size_t n)
{
	uint8_t *t = to;

	for (size_t i = 0; i < n; i++) {
		t[i] = ((const volatile uint8_t *)from)[i];
	}
}

/* cmd_db_read_addr + cmd_db_read_aux_data: the address (0 if absent), its aux data and length */
static uint32_t
cmd_db_find(const char *name, const uint8_t **aux, unsigned *aux_len)
{
	char id[8] = { 0 };
	const uint8_t *data = cmd_db + 8 + 8 * sizeof(struct cmd_db_slave) + 8;

	*aux = NULL;
	*aux_len = 0;
	if (!(cmd_db[4] == 0xdb && cmd_db[5] == 0x30 && cmd_db[6] == 0x03 && cmd_db[7] == 0x0c)) {
		return 0;
	}
	memcpy(id, name, strlen(name) < sizeof(id) ? strlen(name) : sizeof(id));
	for (unsigned s = 0; s < 8; s++) {
		struct cmd_db_slave slave;

		cmd_db_copy(&slave, cmd_db + 8 + s * sizeof(slave), sizeof(slave));
		if (slave.id == 0 || slave.count > 512) {
			continue;
		}
		for (unsigned i = 0; i < slave.count; i++) {
			struct cmd_db_entry e;

			cmd_db_copy(&e, data + slave.header_offset + i * sizeof(e), sizeof(e));
			if (memcmp(e.id, id, sizeof(id)) != 0) {
				continue;
			}
			if ((uint32_t)slave.data_offset + e.offset + e.length <= CMD_DB_SIZE) {
				*aux = data + slave.data_offset + e.offset;
				*aux_len = e.length;
			}
			return e.address;
		}
	}
	return 0;
}

/* a6xx_gmu_rpmh_read_arc: a rail's levels, trailing zero padding left out */
struct arc {
	const char *name;
	uint32_t address;
	uint16_t level[32];          /* (16 cut gfx.lvl short: run ipad9 saw 0..384, Linux reads them all) */
	unsigned count;
};

static bool
arc_read(struct arc *a, bool quiet)
{
	const uint8_t *aux;
	unsigned len;
	char line[240];
	int n = 0;

	a->count = 0;
	a->address = cmd_db_find(a->name, &aux, &len);
	for (unsigned i = 0; a->address != 0 && aux != NULL && i < len / 2 && i < 32; i++) {
		a->level[i] = (uint16_t)(aux[2 * i] | aux[2 * i + 1] << 8);
		a->count = i + 1;
	}
	while (a->count > 0 && a->level[a->count - 1] == 0) {
		a->count--;
	}
	line[0] = 0;
	for (unsigned i = 0; i < a->count && n < (int)sizeof(line) - 8; i++) {
		n += snprintf(line + n, sizeof(line) - (size_t)n, " %u", a->level[i]);
	}
	if (!quiet) {
		say("cmd-db %s at %#x: %u levels:%s\n", a->name, a->address, a->count, a->address ? line : " (not in cmd-db)");
	}
	return a->address != 0 && a->count != 0;
}

/* a6xx_gmu_rpmh_arc_index: the first level at least `level`; clamp to the top, or -1 */
static int
arc_index(const struct arc *a, uint32_t level, bool clamp)
{
	for (unsigned j = 0; j < a->count; j++) {
		if (a->level[j] >= level) {
			return (int)j;
		}
	}
	return clamp && a->count ? (int)a->count - 1 : -1;
}

/* ---- the Pad's speeds (kaanapali.dtsi gpu_opp_table + iceland's overrides; gmu_opp_table) ---------------------- */

static const struct {
	uint32_t mhz, level, kbps, hw;
} gpu_opps[] = {
	{ 160, 50, 2136718, 0x0f }, { 191, 51, 2136718, 0x0f }, { 222, 52, 2136718, 0x0f }, { 282, 54, 5285156, 0x0f },
	{ 342, 56, 5285156, 0x0f }, { 382, 60, 5285156, 0x0f }, { 422, 64, 6074218, 0x0f }, { 461, 76, 6074218, 0x0f },
	{ 500, 80, 6074218, 0x0f }, { 578, 128, 6074218, 0x0f }, { 646, 144, 8171875, 0x0f }, { 726, 192, 8171875, 0x0f },
	{ 826, 224, 12449218, 0x0f }, { 902, 256, 12449218, 0x0f }, { 1000, 384, 16500000, 0x0f },
	{ 1050, 416, 16500000, 0x0f }, { 1100, 432, 20832031, 0x07 }, { 1200, 448, 20832031, 0x07 },
	{ 1300, 452, 20832031, 0x03 },
};
/*
 * INST21P3 P3-9, boot-arg icegpu_acd=1 (code default 0, not built in): the GPU's adaptive clock distribution handshake, the
 * hang check that follows an IB that still moves, and the GMU / hub RCGs parked on XO at power-off. The ACD word per OPP is
 * kaanapali.dtsi's qcom,opp-acd-level (gpu_opp_table; 1100 MHz from kaanapali-oneplus-iceland.dts), read only from the
 * mainline reference at build/wf/up6/wt; the three lowest OPPs have none (ACD off there). Method: yzddmr6 1ce9fd8 (a failed
 * handshake caps the GPU at the fastest OPP with no ACD word) and 2b03ccd (park the RCGs on XO), Adreno740 a7219e6 (a stall
 * sample that finds the CP moving restarts the stall clock); Linux's a6xx_gmu_acd_probe / a6xx_hfi_enable_acd for the message.
 */
static const struct {
	uint32_t mhz, acd;
} gpu_acd[] = {
	{ 282, 0xca2e5ffd }, { 342, 0xe22a5ffd }, { 382, 0xa22c5ffd }, { 422, 0xa22c5ffd }, { 461, 0xe82e5ffd },
	{ 500, 0xe82c5ffd }, { 578, 0xc02c5ffd }, { 646, 0xc02c5ffd }, { 726, 0x882f5ffd }, { 826, 0xa82c5ffd },
	{ 902, 0xa82b5ffd }, { 1000, 0x882a5ffd }, { 1050, 0x88295ffd }, { 1100, 0x88295ffd }, { 1200, 0xa02e5ffd },
	{ 1300, 0x802d5ffd },
};
static unsigned acd_state;              /* 0 not read, 1 off, 2 on */
static unsigned acd_cap;                /* perf index the GPU is capped at after a failed handshake (0: none) */
static unsigned acd_parks, acd_hc_ext;
static bool
acd_on(void)
{
	if (acd_state == 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icegpu_acd", &v, sizeof(v));
		acd_state = v == 1 ? 2 : 1;
	}
	return acd_state == 2;
}
static uint32_t
acd_of(uint32_t mhz)
{
	for (unsigned i = 0; i < sizeof(gpu_acd) / sizeof(gpu_acd[0]); i++) {
		if (gpu_acd[i].mhz == mhz) {
			return gpu_acd[i].acd;
		}
	}
	return 0;
}
extern bool hakios_iceland_adsp_qmp(const char *text);

static const struct {
	uint32_t mhz, level;
} gmu_opps[] = { { 475, 56 }, { 575, 64 }, { 700, 128 }, { 725, 192 }, { 750, 256 } };

#define GX_MAX                  32
#define CX_MAX                  6
#define BW_MAX                  16
static uint32_t gpu_mhz[GX_MAX], gpu_level[GX_MAX], gpu_kbps[GX_MAX], gx_votes[GX_MAX], dep_votes[GX_MAX];
static uint32_t cx_votes[CX_MAX], bw_kbps[BW_MAX];
static unsigned n_gpu, n_gmu, n_bw;

/* HFI messages, built before anything is written */
#define BW_WORDS                160
static uint32_t perf_msg[5 + 3 * GX_MAX + 2 + 2 * CX_MAX], perf_words, bw_msg[BW_WORDS];

/* icegpu_bwtop: on unless =0 (read once; the static is zero-initialised, the answer is cached with bit 1) */
static unsigned bwtop_state;
static bool
bwtop_on(void)
{
	if (bwtop_state == 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icegpu_bwtop", &v, sizeof(v));
		bwtop_state = v != 0 ? 2 : 1;
	}
	return bwtop_state == 2;
}

#define BCM_CMD(commit, valid, x, y) \
	((uint32_t)(commit) << 30 | (uint32_t)(valid) << 29 | ((uint32_t)(x) & 0x3fff) << 14 | ((uint32_t)(y) & 0x3fff))

static bool
tables_build(uint32_t binmask)
{
	struct arc gfx = { .name = "gfx.lvl" }, mx = { .name = "mx.lvl" }, cx = { .name = "cx.lvl" },
	    gmxc = { .name = "gmxc.lvl" }, gbx = { .name = "gbx.lvl" };
	const struct arc *sec;
	static const struct {
		const char *name;
		uint32_t buswidth;
		bool fixed;
		uint32_t perfmode, perfmode_kbps;
	} bcms[] = { { "SH0", 16, false, 0, 0 }, { "MC0", 4, false, 0, 0 }, { "ACV", 0, true, 1u << 2, 10687500 } };
	const uint8_t *aux[3];
	unsigned aux_len[3], at = 0;
	uint32_t unit[3] = { 0 }, width[3] = { 0 }, vcd[3] = { 0 };

	if (!arc_read(&gfx, false) || !arc_read(&mx, false) || !arc_read(&cx, false)) {
		say("cmd-db lacks gfx / mx / cx: no tables\n");
		return false;
	}
	sec = arc_read(&gmxc, false) ? &gmxc : &mx;
	(void)arc_read(&gbx, false);

	/* a6xx_gmu_build_freq_table: "off" + the OPPs this speed bin has; the bandwidths likewise, ascending, unique */
	n_gpu = 1;
	n_bw = 1;
	gpu_mhz[0] = gpu_level[0] = gpu_kbps[0] = 0;
	bw_kbps[0] = 0;
	for (unsigned i = 0; i < sizeof(gpu_opps) / sizeof(gpu_opps[0]) && n_gpu < GX_MAX; i++) {
		if (!(gpu_opps[i].hw & binmask)) {
			continue;
		}
		gpu_mhz[n_gpu] = gpu_opps[i].mhz;
		gpu_level[n_gpu] = gpu_opps[i].level;
		gpu_kbps[n_gpu] = gpu_opps[i].kbps;
		/*
		 * S16 K3 C1-06 (icegpu_bwtop, built in, =0 off): the GPU's DDR peak vote one tier up where it matters, from
		 * OUR tiers only (the bus table above keeps the same steps; no new kB/s value). kaanapali.dtsi gives 826 / 902 /
		 * 1000 MHz 12449218 kB/s and 1050 MHz 20832031; the Pad's table (above) already lifts 1000 and 1050 to
		 * 16500000. With the word: 826 and 902 take 16500000 (the Pad's own middle step), 1000 and 1050 take
		 * 20832031 (the dtsi's top step, which 1050 has in the dtsi). Method: the C1-06 finding (a downstream table
		 * that votes the DDR peak a step higher at the top levels); the values here are none of its numbers, only
		 * steps already in our table and the dtsi. A/B: case cgpubw.
		 */
		if (bwtop_on()) {
			if (gpu_opps[i].mhz == 826 || gpu_opps[i].mhz == 902) {
				gpu_kbps[n_gpu] = 16500000;
			} else if (gpu_opps[i].mhz == 1000 || gpu_opps[i].mhz == 1050) {
				gpu_kbps[n_gpu] = 20832031;
			}
		}
		n_gpu++;
	}
	for (uint32_t floor = 1;;) {
		uint32_t best = 0;

		for (unsigned i = 1; i < n_gpu; i++) {
			if (gpu_kbps[i] >= floor && (best == 0 || gpu_kbps[i] < best)) {
				best = gpu_kbps[i];
			}
		}
		if (best == 0 || n_bw >= BW_MAX) {
			break;
		}
		bw_kbps[n_bw++] = best;
		floor = best + 1;
	}

	/*
	 * a6xx_gmu_rpmh_arc_votes_init (gfx over gmxc / mx) and a6xx_gmu_rpmh_dep_votes_init (mx, gbx). "Off" (index 0):
	 * a6xx_gmu_get_arc_level gives level 0 for frequency 0, whose index is 0 in any list.
	 */
	gx_votes[0] = (uint32_t)gfx.level[0] << 16 | (uint32_t)arc_index(sec, gfx.level[0], true) << 8;
	dep_votes[0] = 0xffffffff;
	/*
	 * PERF1 item 1 (8 Dec), boot-arg icegpu_depfull=1 (built in =1, pexpert/arm/pe_builtin_args.c; icegpu_depfull=0 on a
	 * line = the vote as before): every level's GX dependency vote sets ALL of bits 31:14, as Qualcomm's gen8 driver (KGSL)
	 * does; before, 0x3fff << 14 left bits 31:28 at zero. Sheng's way first: UniXNU-sheng ShengGmuVotes.c (cbf001e,
	 * BSD-2-Clause-Patent) builds only the arc votes (AdrenoHfiArcVotes, gfx over gmxc / mx) and sets no dependency-vote
	 * field anywhere in its tree (all 241 refs searched for the field: none) -- sheng has none. Method: Linux 3957fe87
	 * (a6xx_gmu.c a6xx_gmu_rpmh_dep_votes_init, msm.a8xx_dep_vote_full, GPL: the field layout only, nothing copied):
	 * bits 31:14 = 0x3ffff (no dependency on the rails voted there), MX index in 13:8, no CX dependency in 7:0 (0xff); the
	 * BX corner of gbx.lvl, when cmd-db has it, then replaces bits 25:20 exactly as before (FIELD_MODIFY of 25:20 there).
	 * Values: our own cmd-db mx.lvl / gbx.lvl and our gpu_opps table. Its "Test for": an ALU-bound pass took twice the
	 * time 1/f predicts at 282 MHz and from 646 MHz up on another SM8850 (RedMagic 11 Pro) -- our case perf1c measures it.
	 * The value goes into the HFI perf table the GMU already takes: no new write kind. The "perf N:" lines show each vote.
	 */
	uint32_t depfull = 0;

	(void)PE_parse_boot_argn("icegpu_depfull", &depfull, sizeof(depfull));
	say("perf: icegpu_depfull=%u: GX dependency votes %s\n", depfull == 1 ? 1u : 0u, depfull == 1 ?
	    "0x3ffff << 14 | mx << 8 | 0xff (bits 31:14 all set, KGSL / Linux 3957fe87)" : "0x3fff << 14 | mx << 8 | 0xff (as before)");
	for (unsigned i = 1; i < n_gpu; i++) {
		int p = arc_index(&gfx, gpu_level[i], false), s, m;

		if (p < 0) {
			say("gfx.lvl lacks level %u (%u MHz): no tables (Linux gives up here too)\n", gpu_level[i], gpu_mhz[i]);
			return false;
		}
		s = arc_index(sec, gfx.level[p], true);
		gx_votes[i] = (uint32_t)gfx.level[p] << 16 | (uint32_t)s << 8 | (uint32_t)p;
		m = arc_index(&mx, gpu_level[i], true);
		if (depfull == 1) {
			dep_votes[i] = 0x3ffffu << 14 | ((uint32_t)m & 0x3f) << 8 | 0xff;     /* GENMASK 31:14, 13:8, 7:0 */
		} else {
			dep_votes[i] = 0x3fffu << 14 | (uint32_t)m << 8 | 0xff;
		}
		if (gbx.count) {
			int bx = arc_index(&gbx, gfx.level[p], true);

			dep_votes[i] = (dep_votes[i] & ~(0x3fu << 20)) | ((uint32_t)bx & 0x3f) << 20;
		}
	}
	n_gmu = 1;
	cx_votes[0] = (uint32_t)cx.level[0] << 16 | (uint32_t)arc_index(&mx, cx.level[0], true) << 8;
	for (unsigned i = 0; i < sizeof(gmu_opps) / sizeof(gmu_opps[0]) && n_gmu < CX_MAX; i++, n_gmu++) {
		int p = arc_index(&cx, gmu_opps[i].level, false), s;

		if (p < 0) {
			say("cx.lvl lacks level %u (GMU %u MHz): no tables\n", gmu_opps[i].level, gmu_opps[i].mhz);
			return false;
		}
		s = arc_index(&mx, cx.level[p], true);
		cx_votes[n_gmu] = (uint32_t)cx.level[p] << 16 | (uint32_t)s << 8 | (uint32_t)p;
	}

	/* a8xx_hfi_send_perf_table */
	perf_msg[at++] = 0;
	perf_msg[at++] = 0;
	perf_msg[at++] = 1;                     /* HFI_TABLE_GPU_PERF */
	perf_msg[at++] = n_gpu;
	perf_msg[at++] = 3;
	for (unsigned i = 0; i < n_gpu; i++) {
		perf_msg[at++] = gx_votes[i];
		perf_msg[at++] = dep_votes[i];
		perf_msg[at++] = gpu_mhz[i] * 1000;
	}
	perf_msg[at++] = n_gmu;
	perf_msg[at++] = 2;
	perf_msg[at++] = cx_votes[0];
	perf_msg[at++] = 0;
	for (unsigned i = 1; i < n_gmu; i++) {
		perf_msg[at++] = cx_votes[i];
		perf_msg[at++] = gmu_opps[i - 1].mhz * 1000;
	}
	perf_words = at;
	for (unsigned i = 0; i < n_gpu; i++) {
		say("perf %2u: %4u MHz level %3u: gx vote %#010x dep %#010x\n", i, gpu_mhz[i], gpu_level[i], gx_votes[i],
		    dep_votes[i]);
	}
	for (unsigned i = 0; i < n_gmu; i++) {
		say("gmu %u: %u MHz: cx vote %#010x\n", i, i ? gmu_opps[i - 1].mhz : 0, cx_votes[i]);
	}

	/* a6xx_gmu_rpmh_bw_votes_init + a6xx_generate_bw_table */
	bzero(bw_msg, sizeof(bw_msg));
	for (unsigned j = 0; j < 3; j++) {
		bw_msg[24 + j] = cmd_db_find(bcms[j].name, &aux[j], &aux_len[j]);
		if (bw_msg[24 + j] == 0 || aux[j] == NULL || aux_len[j] < 8) {
			say("cmd-db lacks %s (or its data): no bus table\n", bcms[j].name);
			return false;
		}
		unit[j] = aux[j][0] | aux[j][1] << 8 | aux[j][2] << 16 | (uint32_t)aux[j][3] << 24;
		width[j] = aux[j][4] | aux[j][5] << 8;
		vcd[j] = aux[j][6];
		if (!bcms[j].fixed && unit[j] == 0) {
			say("cmd-db %s has unit 0: no bus table\n", bcms[j].name);
			return false;
		}
	}
	{
		const uint8_t *cn0aux;
		unsigned cn0len;

		bw_msg[6] = cmd_db_find("CN0", &cn0aux, &cn0len);
	}
	say("bus: SH0 %#x (unit %u width %u vcd %u), MC0 %#x (%u %u %u), ACV %#x (%u %u %u), CN0 %#x\n", bw_msg[24], unit[0],
	    width[0], vcd[0], bw_msg[25], unit[1], width[1], vcd[1], bw_msg[26], unit[2], width[2], vcd[2], bw_msg[6]);
	/* SLP0 Phase 0 (12 Dec): the same composed values under the slp0: tag (the "bus:" log above was never persisted
	 * in a run dir; sleepdesign REPORT section 1.1), first tables_build only. ACV evidence for the BIT(3) claim
	 * (owner-Linux icc, no in-tree APPS voter; see the survey's acv-claim line in hakios_iceland_adsp.c): the word
	 * this table sends is bcms[2]'s perfmode at/above its threshold, decoded per level below. */
	static unsigned slp0_bus_seen;
	const bool slp0_first = slp0_bus_seen++ == 0;

	if (slp0_first) {
		printf("slp0: bus-aux SH0 %#x unit %u width %u vcd %u, MC0 %#x unit %u width %u vcd %u, ACV %#x unit %u width %u vcd %u, CN0 %#x\n",
		    bw_msg[24], unit[0], width[0], vcd[0], bw_msg[25], unit[1], width[1], vcd[1], bw_msg[26], unit[2],
		    width[2], vcd[2], bw_msg[6]);
		printf("slp0: acv-gmu perfmode %#x threshold %u kB/s fixed %u (vote_x 0); icc claim BIT(3) is owner-Linux only, resolve from this line + the per-level ACV words\n",
		    bcms[2].perfmode, bcms[2].perfmode_kbps, bcms[2].fixed ? 1u : 0u);
	}
	if (bw_msg[6] == 0) {
		say("cmd-db lacks CN0: no bus table\n");
		return false;
	}
	bw_msg[1] = n_bw;
	bw_msg[2] = 1;
	bw_msg[3] = 3;
	for (unsigned i = 0; i < n_bw; i++) {
		uint32_t *d = &bw_msg[32 + 8 * i];

		for (unsigned j = 0; j < 3; j++) {
			bool commit = j == 2 || vcd[j] != vcd[j + 1];

			if (bw_kbps[i] == 0) {
				d[j] = BCM_CMD(commit, 0, 0, 0);
			} else if (bcms[j].fixed) {
				d[j] = BCM_CMD(commit, 1, 0, bw_kbps[i] >= bcms[j].perfmode_kbps ? bcms[j].perfmode : 0);
			} else {
				uint64_t peak = (uint64_t)bw_kbps[i] * width[j] / bcms[j].buswidth * 1000 / unit[j];
				uint32_t vote = (uint32_t)(peak < 1 ? 1 : peak > 0x3fff ? 0x3fff : peak);

				d[j] = BCM_CMD(commit, 1, vote, vote);
			}
		}
		say("bus %u: %8u kB/s: SH0 %#010x MC0 %#010x ACV %#010x\n", i, bw_kbps[i], d[0], d[1], d[2]);
		if (slp0_first) {
			printf("slp0: bus%u %u kB/s SH0 %#010x (c%u v%u x%u y%u) MC0 %#010x (c%u v%u x%u y%u) ACV %#010x (c%u v%u x%u y%u)\n",
			    i, bw_kbps[i], d[0], d[0] >> 30 & 1, d[0] >> 29 & 1, d[0] >> 14 & 0x3fff, d[0] & 0x3fff, d[1],
			    d[1] >> 30 & 1, d[1] >> 29 & 1, d[1] >> 14 & 0x3fff, d[1] & 0x3fff, d[2], d[2] >> 30 & 1,
			    d[2] >> 29 & 1, d[2] >> 14 & 0x3fff, d[2] & 0x3fff);
		}
	}
	for (unsigned j = 0; j < 3; j++) {
		if (bw_msg[32 + j] & BCM_CMD(1, 0, 0, 0)) {
			bw_msg[5] |= 1u << j;
		}
	}
	bw_msg[12] = BCM_CMD(1, 0, 0, 0);       /* cnoc_cmds_data[0][0] */
	bw_msg[18] = BCM_CMD(1, 1, 0, 1);       /* cnoc_cmds_data[1][0] */
	if (slp0_first) {
		printf("slp0: bus-cnoc CN0 addr %#x cnoc0 %#010x cnoc1 %#010x\n", bw_msg[6], bw_msg[12], bw_msg[18]);
	}
	bw_msg[4] = 1;
	return true;
}

/* ---- the GMU firmware (md1 fw/) ---------------------------------------------------------------------------------- */

#define FW_NAME                 "gen80200_gmu.bin"
#define SQE_NAME                "gen80200_sqe.fw"
#define ZAP_NAME                "gen80200_zap.mbn"

/*
 * The three firmware images as symbols linked into the kernel (owner decision 1, 12 Nov: SHA-pinned files, never
 * executed, strong symbols over weak defaults), in UniXNU's form: Adreno740/NativeAdrenoFirmwareDefaults.cpp
 * defines native_adreno_firmware_image[1] = { 0 } and native_adreno_firmware_image_size = 0 weak, so the kernel
 * links without firmware and a zero length is refused. These are ours, the same shape; a zero length means "no
 * firmware": fw_check() says so and the driver stops after its read-only survey instead of starting the GPU, so
 * nothing touches the hardware with an empty image. base/tools/mk-adreno-firmware-object.py writes the strong
 * definitions from the pinned files and xnu-build.sh links them (XNU_GPU_FIRMWARE_OBJECT); the pins are
 * base/configs/gpu-firmware.pins, the bytes stay in ${ICELAND_ROOT}/build and are never committed. Since SIZE1 (30 Nov,
 * OD-SZ1 / R2 / R3) the private object puts all three into __BOOTDATA,__icekeep (the shared overflow section; GMU was in
 * __DATA,__data, SQE and zap in __DATA_CONST,__const): __BOOTDATA is never freed on this kernel and every image is only
 * read (memcpy into the TCM, the SQE buffer, the zap metadata), so nothing below depends on the section.
 *
 * visibility("hidden") is not decoration: a weak definition of default visibility makes ld64 956.6 emit a weak
 * bind (a chained-fixup import, lib_ordinal 253) for every reference to it, and this kernel's fixup walker applies
 * rebases only (osfmk/mach/dyld_kernel_fixups.h), while the prelink refuses an image with imports. Hidden, the
 * reference is resolved inside the image - imports 0 - and a strong definition from the firmware object still
 * takes the place of these defaults (g5: 6 imports before, 0 after; pinned sizes in the strong build).
 */
__attribute__((weak, visibility("hidden"))) const uint8_t native_adreno_firmware_image[1] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t native_adreno_firmware_image_size = 0;
__attribute__((weak, visibility("hidden"))) const uint8_t native_adreno_sqe_firmware_image[1] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t native_adreno_sqe_firmware_image_size = 0;
__attribute__((weak, visibility("hidden"))) const uint8_t native_adreno_zap_firmware_image[1] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t native_adreno_zap_firmware_image_size = 0;

struct linked_fw {
	const char *name;
	const uint8_t *const image;
	const uint64_t *const size;
};
static const struct linked_fw linked_fws[] = {
	{ FW_NAME, native_adreno_firmware_image, &native_adreno_firmware_image_size },
	{ SQE_NAME, native_adreno_sqe_firmware_image, &native_adreno_sqe_firmware_image_size },
	{ ZAP_NAME, native_adreno_zap_firmware_image, &native_adreno_zap_firmware_image_size },
};

/* A firmware image: the one linked into this kernel when it has bytes (pinned when it was linked), else md1's fw/. */
static const uint8_t *
fw_image(const char *name, uint64_t *size, int *disk)
{
	for (unsigned i = 0; i < sizeof(linked_fws) / sizeof(linked_fws[0]); i++) {
		if (strcmp(linked_fws[i].name, name) != 0) {
			continue;
		}
		if (*linked_fws[i].size != 0) {
			*size = *linked_fws[i].size;
			if (disk != NULL) {
				*disk = -1;                     /* (linked in: not from a disk) */
			}
			return linked_fws[i].image;
		}
	}
	return redwood_image_file("fw", name, size, disk);
}
#define ITCM_BASE               0x00000000u
#define DTCM_BASE               0x10004000u
#define TCM_SIZE                0x4000u

struct fw_block {
	uint32_t addr, size, type, value;
};
static const uint8_t *fw;
static uint64_t fw_size;
static uint32_t fw_version;

static bool
fw_check(void)
{
	uint32_t blocks = 0, itcm = 0, dtcm = 0, other = 0;
	int disk = -1;

	fw = fw_image(FW_NAME, &fw_size, &disk);
	if (fw == NULL) {
		say("no firmware: fw/%s is neither in md1 (userland-ipad/build.sh GPU=1 puts it there) nor linked into this "
		    "kernel; the GPU stays off\n", FW_NAME);
		return false;
	}
	fw_version = 0;
	for (uint64_t at = 0; at + sizeof(struct fw_block) <= fw_size;) {
		struct fw_block b;

		memcpy(&b, fw + at, sizeof(b));
		if (at + sizeof(b) + b.size > fw_size) {
			say("fw/%s: block %u at +%#llx runs past the file's end\n", FW_NAME, blocks, at);
			fw = NULL;
			return false;
		}
		if (b.size != 0) {
			if (b.addr - ITCM_BASE < TCM_SIZE) {
				itcm += b.size;
			} else if (b.addr - DTCM_BASE < TCM_SIZE) {
				dtcm += b.size;
				/* CORE_FW_VERSION = DTCM_START + 0xff8 dwords: DTCM byte 0x3fe0 (run ipad9 read byte 0xff8: 0) */
				if (DTCM_BASE + 0x3fe0 >= b.addr && DTCM_BASE + 0x3fe4 <= b.addr + b.size) {
					memcpy(&fw_version, fw + at + sizeof(b) + (DTCM_BASE + 0x3fe0 - b.addr), 4);
				}
			} else {
				other += b.size;
			}
		}
		blocks++;
		at += sizeof(b) + b.size;
	}
	if (fw_version == 0) {
		say("fw/%s: the version word (DTCM +0x3fe0) is not in the file: read from the GMU after the load\n", FW_NAME);
	}
	char where[24];
	if (disk >= 0) {
		snprintf(where, sizeof(where), "on md%d", disk);
	} else {
		strlcpy(where, "linked into this kernel", sizeof(where));
	}
	say("fw/%s %s: %llu bytes, %u blocks (ITCM %u, DTCM %u, memory %u bytes), version word %#x = %u.%u.%u\n",
	    FW_NAME, where, fw_size, blocks, itcm, dtcm, other, fw_version, fw_version >> 28, fw_version >> 16 & 0xfff,
	    fw_version & 0xffff);
	return blocks != 0 && itcm != 0;
}

/* ---- the GMU's memory and its SMMU context ------------------------------------------------------------------------ */

/* a6xx_gmu_init (a8xx) layout; the log and HFI blocks placed after the dummy page (any free address would do) */
#define ICACHE_IOVA             0x00004000u
#define ICACHE_SIZE             (0x1000000u - 0x4000u)
#define DUMMY_IOVA              0x60000000u
#define DUMMY_SIZE              0x4000u
#define LOG_IOVA                0x60004000u
#define LOG_SIZE                0x4000u
#define HFI_IOVA                0x60008000u
#define HFI_SIZE                0x4000u
#define DEBUG_IOVA              0x60400000u
#define DEBUG_SIZE              0x7000u

#define PTE_VALID               3ull
#define PTE_SHARED              (2ull << 8)
#define PTE_ACCESSED            (1ull << 10)
#define PTE_NOT_GLOBAL          (1ull << 11)
#define PTE_GMU                 (PTE_SHARED | PTE_ACCESSED | PTE_NOT_GLOBAL)    /* attr index 0: normal non-cacheable */
#define PTE_ADDR                0x0000fffffffff000ull
#define TABLES_MAX              32
/*
 * One AArch64 4 KB page table is 512 entries of 8 bytes, whatever the kernel's page size is: the SMMU walks 4 KB
 * tables, as UniXNU's Adreno740 (NativeAdrenoGpuContext.h:30, GpuPageBytes = 0x1000) and donyanchen's PianoA830
 * (adreno830/NativeAdrenoGpuContext.h:28) size theirs. Four of them share one allocation, and the allocation is
 * 4 x 4096 bytes rather than one PAGE_SIZE: on this 4 KB kernel one PAGE_SIZE held a quarter of a group, and
 * tables 1..3 landed in whatever the kernel had put after it (g0, 12 Nov; on iPadOS 4 x 4096 == PAGE_SIZE and the
 * old code was right by accident).
 */
#define TABLE_BYTES             4096u
#define TABLES_PER_GROUP        4

struct block {
	const char *name;
	uint32_t iova, size;
	vm_offset_t va;
	vm_size_t alloc;
	uint64_t attr;                  /* page attributes; 0: the GMU's (PTE_GMU) */
};
/*
 * Stage 4: the 3D core's own blocks, in the same tables (the core's context bank 0 and the GMU's bank share them, each
 * with its own ASID), between the GMU's icache (to 16 MB) and GMEM's range (64 MB + 18 MB, UCHE_*_GC_GMEM_RANGE_MIN).
 * Unprivileged pages for the core as dada's method; the SQE read-only.
 */
#define PTE_UNPRIVILEGED        (1ull << 6)
#define PTE_READ_ONLY           (1ull << 7)
#define PTE_CORE                (PTE_GMU | PTE_UNPRIVILEGED)
/*
 * CHX (G2): the core's page as Linux maps a cached-coherent BO on this GPU (A840 0x44050a01 has ADRENO_QUIRK_HAS_CACHED_COHERENT,
 * linux a2e1ea44 a8xx_catalog.c:1062-1071; msm_gem.c:491-492 IOMMU_CACHE; io-pgtable-arm.c:555-567 AttrIndx 1 + SH inner;
 * adreno_smmu dma-coherent, kaanapali.dtsi:3379-3416): MAIR0 byte 1 is 0xff (write-back RWA, MAIR0_NC), inner shareable.
 * Used only after the coherence probe passed (cc_probe) and only where a word asks (iceagx_cc=2, iceagx_rosnoop=1).
 */
#define PTE_CORE_WB             (PTE_ACCESSED | PTE_NOT_GLOBAL | PTE_UNPRIVILEGED | 3ull << 8 | 1ull << 2)
#define RING_IOVA               0x02000000u
#define RING_SIZE               0x8000u         /* MSM_GPU_RINGBUFFER_SZ 32 KB: CP_RB_CNTL BUFSZ 12, BLKSZ 2 */
#define SQE_IOVA                0x02100000u
#define SQE_SIZE                0x20000u        /* gen80200_sqe.fw: 119156 bytes (vendor 0x094), 121172 (stock) */
#define SCRATCH_IOVA            0x02200000u     /* +0 rptr shadow, +0x40 BV rptr, +0x100 fence, +0x1000 test word */
#define SCRATCH_SIZE            0x4000u
#define PWRUP_IOVA              0x02300000u     /* CP_ME_INIT's power-up register list: left empty */
#define PWRUP_SIZE              0x4000u
#define IB_IOVA                 0x02400000u     /* stage 5: the indirect buffer, its first 4 KB page unmapped at the end */
#define IB_SIZE                 0x4000u
static struct block icache = { "icache", ICACHE_IOVA, ICACHE_SIZE, 0, 0, 0 }, dummy = { "dummy", DUMMY_IOVA, DUMMY_SIZE, 0, 0, 0 },
    gmu_log = { "log", LOG_IOVA, LOG_SIZE, 0, 0, 0 }, hfi_mem = { "hfi", HFI_IOVA, HFI_SIZE, 0, 0, 0 },
    gmu_debug = { "debug", DEBUG_IOVA, DEBUG_SIZE, 0, 0, 0 },
    core_ring = { "ring", RING_IOVA, RING_SIZE, 0, 0, PTE_CORE },
    core_sqe = { "sqe", SQE_IOVA, SQE_SIZE, 0, 0, PTE_CORE | PTE_READ_ONLY },
    core_scratch = { "scratch", SCRATCH_IOVA, SCRATCH_SIZE, 0, 0, PTE_CORE },
    core_pwrup = { "pwrup", PWRUP_IOVA, PWRUP_SIZE, 0, 0, PTE_CORE },
    core_ib = { "ib", IB_IOVA, IB_SIZE, 0, 0, PTE_CORE };
static struct block *const blocks[] = { &icache, &dummy, &gmu_log, &hfi_mem, &gmu_debug, &core_ring, &core_sqe,
	                                &core_scratch, &core_pwrup, &core_ib };
#define BLOCKS                  (sizeof(blocks) / sizeof(blocks[0]))

static vm_offset_t table_pages[(TABLES_MAX + TABLES_PER_GROUP - 1) / TABLES_PER_GROUP];
static uint64_t *tables[TABLES_MAX];
static uint64_t table_pa[TABLES_MAX];
static unsigned n_tables;

static void
to_memory(vm_offset_t start, vm_size_t size)
{
	for (vm_offset_t line = start & ~(vm_offset_t)63; line < start + size; line += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (line) : "memory");
	}
	settle();
}

static int
table_new(void)
{
	if (n_tables == TABLES_MAX) {
		return -1;
	}
	if (n_tables % TABLES_PER_GROUP == 0) {
		if (kmem_alloc(kernel_map, &table_pages[n_tables / TABLES_PER_GROUP], TABLES_PER_GROUP * TABLE_BYTES,
		    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			return -1;
		}
	}
	tables[n_tables] = (uint64_t *)(table_pages[n_tables / TABLES_PER_GROUP] + TABLE_BYTES * (n_tables % TABLES_PER_GROUP));
	table_pa[n_tables] = kvtophys((vm_offset_t)tables[n_tables]);
	return (int)n_tables++;
}

static int
table_of(uint64_t entry)
{
	for (unsigned i = 0; i < n_tables; i++) {
		if (table_pa[i] == (entry & PTE_ADDR)) {
			return (int)i;
		}
	}
	return -1;
}

/* 4 KB granule, 39 bits, three levels; table 0 the root */
static bool
map_page(uint64_t iova, uint64_t pa, uint64_t attr)
{
	int t = 0;

	if ((n_tables == 0 && table_new() != 0) || (iova >> 39)) {
		return false;
	}
	for (unsigned level = 0; level < 2; level++) {
		uint64_t *e = &tables[t][iova >> (30 - 9 * level) & 0x1ff];

		if (!(*e & 1)) {
			int n = table_new();

			if (n < 0) {
				return false;
			}
			*e = table_pa[n] | PTE_VALID;
		}
		t = table_of(*e);
		if (t < 0) {
			return false;
		}
	}
	tables[t][iova >> 12 & 0x1ff] = (pa & PTE_ADDR) | (attr ? attr : PTE_GMU) | PTE_VALID;
	return true;
}

static void
memory_free(void)
{
	for (unsigned i = 0; i < BLOCKS; i++) {
		if (blocks[i]->va) {
			kmem_free(kernel_map, blocks[i]->va, blocks[i]->alloc);
			blocks[i]->va = 0;
		}
	}
	for (unsigned i = 0; i < (n_tables + TABLES_PER_GROUP - 1) / TABLES_PER_GROUP; i++) {
		kmem_free(kernel_map, table_pages[i], TABLES_PER_GROUP * TABLE_BYTES);
	}
	n_tables = 0;
}

static bool
memory_make(void)
{
	for (unsigned i = 0; i < BLOCKS; i++) {
		struct block *b = blocks[i];

		/*
		 * The HFI block and the core's scratch block also get one CPU view each, mapped from their first page's
		 * physical address over the whole size (hfi_init, the fence view): their pages must be physically
		 * contiguous. kmem_alloc does not promise that, and run hw-1 (14 Nov) got "the HFI block is not in one
		 * piece" and no GPU. The GMU and the core see every block page by page through the SMMU, so the others
		 * can stay as they are.
		 */
		const bool contiguous = b == &hfi_mem || b == &core_scratch;
		kern_return_t kr;

		b->alloc = round_page(b->size);
		kr = contiguous ?
		    kmem_alloc_contig(kernel_map, &b->va, b->alloc, PAGE_MASK, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
		    VM_KERN_MEMORY_IOKIT) :
		    kmem_alloc(kernel_map, &b->va, b->alloc, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT);
		if (kr != KERN_SUCCESS) {
			say("no memory for the GMU's %s (%#x bytes%s)\n", b->name, b->size, contiguous ? ", contiguous" : "");
			b->va = 0;
			return false;
		}
		for (uint32_t off = 0; off < b->size; off += 4096) {
			if (!map_page(b->iova + off, kvtophys(b->va + off), b->attr)) {
				say("no page table for %#x\n", b->iova + off);
				return false;
			}
		}
	}
	for (unsigned i = 0; i < n_tables; i++) {
		to_memory((vm_offset_t)tables[i], TABLE_BYTES);
	}
	for (unsigned i = 0; i < BLOCKS; i++) {
		to_memory(blocks[i]->va, blocks[i]->alloc);
	}
	say("GPU memory: icache %#x (%u KB), dummy %#x, log %#x, hfi %#x, debug %#x; core ring %#x, sqe %#x, scratch %#x, "
	    "pwrup %#x; %u page tables, root at %#llx\n", ICACHE_IOVA, ICACHE_SIZE / 1024, DUMMY_IOVA, LOG_IOVA, HFI_IOVA,
	    DEBUG_IOVA, RING_IOVA, SQE_IOVA, SCRATCH_IOVA, PWRUP_IOVA, n_tables, table_pa[0]);
	return true;
}

/* MMU-500 stage 1, 39-bit VA, 36-bit output (the Pad's SMMU: "48-bit VA -> 36-bit IPA") */
#define CBAR_S1                 (1u << 16 | 3u << 8 | 0xfu << 12)
#define TCR_39                  (25u | 1u << 8 | 1u << 10 | 3u << 12 | 1u << 23)
#define TCR2_36                 (1u | 1u << 4 | 7u << 15)
#define MAIR0_NC                0xf404ff44u
#define SCTLR_ON                (1u << 0 | 1u << 1 | 1u << 2 | 1u << 5 | 1u << 12)
#define FSR_ALL                 0xc00001feu

static int ctx_cb = -1, ctx_smr = -1;
static uint32_t ctx_old_smr, ctx_old_s2cr, ctx_old_cbar, ctx_old_cba2r, ctx_old_sctlr, ctx_old_actlr, old_scr0;
static bool scr0_changed;

static bool
smmu_tlb_sync_global(void)
{
	W_SMMU(SMMU_sTLBGSYNC, "sTLBGSYNC", 0);
	return wait_bits(smmu + SMMU_sTLBGSTATUS, 1, 0, 100000);
}

static bool
smmu_context_on(void)
{
	struct snapshot *s = &after;            /* (scratch: the live SMMU state now that CX is on) */
	uint64_t root = table_pa[0] | 1ull << 48;
	uint32_t cb, smr = SMR_VALID | GMU_STREAM;

	survey(s, true);
	if (!s->smmu) {
		say("SMMU not readable with CX and its clock on: stopping\n");
		return false;
	}
	for (uint32_t i = 0; i < s->nsmr; i++) {
		if ((s->smr[i] & SMR_VALID) && ((s->smr[i] ^ GMU_STREAM) & ~(s->smr[i] >> 16) & 0x7fff) == 0) {
			say("SMMU: SMR %u (%#x) already matches stream %u (S2CR %#x): not taking it over\n", i, s->smr[i], GMU_STREAM,
			    s->s2cr[i]);
			return false;
		}
	}
	for (uint32_t i = 0; i < s->nsmr && ctx_smr < 0; i++) {
		if (!(s->smr[i] & SMR_VALID)) {
			ctx_smr = (int)i;
		}
	}
	/* context bank 0 is the GPU's (arm-smmu-qcom adreno); the first other bank off and named by no S2CR */
	for (uint32_t i = 1; i < s->ncb && ctx_cb < 0; i++) {
		bool used = (s->cb_sctlr[i] & 1) != 0;

		for (uint32_t j = 0; j < s->nsmr; j++) {
			used |= (s->smr[j] & SMR_VALID) && (s->s2cr[j] >> 16 & 3) == 0 && (s->s2cr[j] & 0xff) == i;
		}
		if (!used) {
			ctx_cb = (int)i;
		}
	}
	if (ctx_smr < 0 || ctx_cb < 0) {
		say("SMMU: no free SMR (%d) or context bank (%d)\n", ctx_smr, ctx_cb);
		ctx_smr = ctx_cb = -1;
		return false;
	}
	cb = (uint32_t)ctx_cb;
	old_scr0 = s->scr0;
	ctx_old_smr = s->smr[ctx_smr];
	ctx_old_s2cr = s->s2cr[ctx_smr];
	ctx_old_cbar = s->cbar[cb];
	ctx_old_cba2r = rd(smmu + SMMU_CBA2R(cb));
	ctx_old_sctlr = s->cb_sctlr[cb];
	ctx_old_actlr = rd(smmu + SMMU_CB(cb) + CB_ACTLR);
	say("SMMU: sCR0 %#x; SMR %d and context bank %u for the GMU's stream %u\n", s->scr0, ctx_smr, cb, GMU_STREAM);
	W_SMMU(SMMU_CB(cb) + CB_SCTLR, "CB_SCTLR", 0);
	W_SMMU(SMMU_CB(cb) + CB_ACTLR, "CB_ACTLR", ACTLR_ADRENO_GMU);  /* qcom_adreno_smmu_init_context */
	W_SMMU(SMMU_CBA2R(cb), "CBA2R", 1);
	W_SMMU(SMMU_CBAR(cb), "CBAR", CBAR_S1);
	W_SMMU(SMMU_CB(cb) + CB_TCR2, "CB_TCR2", TCR2_36);
	W_SMMU(SMMU_CB(cb) + CB_TCR, "CB_TCR", TCR_39);
	W_SMMU(SMMU_CB(cb) + CB_TTBR0, "CB_TTBR0_LO", (uint32_t)root);
	W_SMMU(SMMU_CB(cb) + CB_TTBR0 + 4, "CB_TTBR0_HI", (uint32_t)(root >> 32));
	W_SMMU(SMMU_CB(cb) + CB_TTBR1, "CB_TTBR1_LO", 0);
	W_SMMU(SMMU_CB(cb) + CB_TTBR1 + 4, "CB_TTBR1_HI", 0);
	W_SMMU(SMMU_CB(cb) + CB_MAIR0, "CB_MAIR0", MAIR0_NC);
	W_SMMU(SMMU_CB(cb) + CB_MAIR1, "CB_MAIR1", 0);
	W_SMMU(SMMU_CB(cb) + CB_FSR, "CB_FSR", FSR_ALL);
	W_SMMU(SMMU_CB(cb) + CB_TLBIASID, "CB_TLBIASID", 1);
	W_SMMU(SMMU_CB(cb) + CB_TLBSYNC, "CB_TLBSYNC", 0);
	if (!wait_bits(smmu + SMMU_CB(cb) + CB_TLBSTATUS, 1, 0, 100000)) {
		say("SMMU: context bank %u: TLB sync does not finish\n", cb);
		return false;
	}
	W_SMMU(SMMU_CB(cb) + CB_SCTLR, "CB_SCTLR", SCTLR_ON);
	W_SMMU(SMMU_S2CR(ctx_smr), "S2CR", cb);
	W_SMMU(SMMU_SMR(ctx_smr), "SMR", smr);
	if (s->scr0 & sCR0_CLIENTPD) {
		/* arm_smmu_device_reset: global TLB invalidate, then translation on (unmatched streams keep their sCR0 setting) */
		W_SMMU(SMMU_TLBIALLNSNH, "TLBIALLNSNH", 0);
		W_SMMU(SMMU_TLBIALLH, "TLBIALLH", 0);
		if (!smmu_tlb_sync_global()) {
			say("SMMU: global TLB sync does not finish\n");
			return false;
		}
		W_SMMU(SMMU_sCR0, "sCR0", s->scr0 & ~sCR0_CLIENTPD);
		scr0_changed = true;
	}
	if (rd(smmu + SMMU_SMR(ctx_smr)) != smr || (rd(smmu + SMMU_S2CR(ctx_smr)) & 0x300ff) != cb ||
	    !(rd(smmu + SMMU_CB(cb) + CB_SCTLR) & 1) || rd(smmu + SMMU_CB(cb) + CB_TTBR0) != (uint32_t)root ||
	    (rd(smmu + SMMU_sCR0) & sCR0_CLIENTPD)) {
		say("SMMU did not take it: smr %#x s2cr %#x sctlr %#x ttbr0 %#x sCR0 %#x\n", rd(smmu + SMMU_SMR(ctx_smr)),
		    rd(smmu + SMMU_S2CR(ctx_smr)), rd(smmu + SMMU_CB(cb) + CB_SCTLR), rd(smmu + SMMU_CB(cb) + CB_TTBR0),
		    rd(smmu + SMMU_sCR0));
		return false;
	}
	return true;
}

static bool
smmu_faulted(const char *when)
{
	uint32_t fsr;

	if (ctx_cb < 0) {
		return false;
	}
	fsr = rd(smmu + SMMU_CB((uint32_t)ctx_cb) + CB_FSR);
	if (!(fsr & FSR_ALL)) {
		return false;
	}
	say("SMMU FAULT (%s): fsr %#x far %#x%08x fsynr0 %#x\n", when, fsr, rd(smmu + SMMU_CB((uint32_t)ctx_cb) + CB_FAR + 4),
	    rd(smmu + SMMU_CB((uint32_t)ctx_cb) + CB_FAR), rd(smmu + SMMU_CB((uint32_t)ctx_cb) + CB_FSYNR0));
	return true;
}

static void
smmu_context_off(void)
{
	uint32_t cb;

	if (ctx_cb < 0) {
		return;
	}
	cb = (uint32_t)ctx_cb;
	if (!smmu_readable()) {
		say("SMMU: CX or its clock is off: context %u left as it is (CX's collapse resets it)\n", cb);
		ctx_cb = ctx_smr = -1;
		return;
	}
	/*
	 * Run ipad11: CX was off at the survey, so what the kit read just after powering CX were the SMMU's reset (UNKNOWN)
	 * values; writing those back (CB_SCTLR 0xb3be71c) and then a TLB sync raised an SError. Now: the stream unrouted,
	 * the bank's TLB invalidated while the bank is still the kit's own valid one, then the bank off (SCTLR 0). The other
	 * words go back to what was read only when the survey had found the SMMU powered (real state worth keeping).
	 */
	W_SMMU(SMMU_SMR(ctx_smr), "SMR", found.smmu ? ctx_old_smr : 0);
	W_SMMU(SMMU_S2CR(ctx_smr), "S2CR", found.smmu ? ctx_old_s2cr : S2CR_FAULT);
	W_SMMU(SMMU_CB(cb) + CB_TLBIASID, "CB_TLBIASID", 1);
	W_SMMU(SMMU_CB(cb) + CB_TLBSYNC, "CB_TLBSYNC", 0);
	if (!wait_bits(smmu + SMMU_CB(cb) + CB_TLBSTATUS, 1, 0, 100000)) {
		say("SMMU: context %u: TLB sync does not finish\n", cb);
	}
	W_SMMU(SMMU_CB(cb) + CB_SCTLR, "CB_SCTLR", found.smmu ? (ctx_old_sctlr & ~1u) : 0);
	if (found.smmu) {
		W_SMMU(SMMU_CBAR(cb), "CBAR", ctx_old_cbar);
		W_SMMU(SMMU_CBA2R(cb), "CBA2R", ctx_old_cba2r);
		W_SMMU(SMMU_CB(cb) + CB_ACTLR, "CB_ACTLR", ctx_old_actlr);
	}
	if (scr0_changed) {
		W_SMMU(SMMU_sCR0, "sCR0", old_scr0);
		scr0_changed = false;
	}
	ctx_cb = ctx_smr = -1;
}

/* ---- TrustZone ------------------------------------------------------------------------------------------------------ */

/* every SiP call of our kernel under one lock (defined in hakios_iceland_adsp.c; Linux: qcom_scm_lock) */
#include <kern/locks.h>
#include <kern/debug.h>                 /* panic_active, kernel_debugger_entry_count (item 7's panic bound) */
#include <machine/machine_routines.h>   /* ml_get_interrupts_enabled */
extern lck_mtx_t hakios_iceland_scm_lock;
static int32_t scm4(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t *answer);

static int32_t
scm3(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t *answer)
{
	return scm4(fn, arginfo, a, b, c, 0, answer);
}

/*
 * Stage 5 (scm_waitq): the ADSP kit's __scm_smc_do handling for answer 2 (the call parked in TZ's wait queue): resumed
 * with QCOM_SCM_WAITQ_RESUME (SiP service 0x24 command 2, one value: the call context TZ returned in x2), every 10 ms
 * for at most 3 s. Stages 2-4 keep their plain loop (only "interrupted" resumed), unchanged.
 */
static uint32_t scm_waitq;

/* one SMC, the session register (x6) carried in and out (the QCOM_A6 quirk) */
static uint64_t
scm_smc(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t *session, uint64_t *r1,
    uint64_t *r2)
{
	register uint64_t x0 __asm__("x0") = fn;
	register uint64_t x1 __asm__("x1") = arginfo;
	register uint64_t x2 __asm__("x2") = a;
	register uint64_t x3 __asm__("x3") = b;
	register uint64_t x4 __asm__("x4") = c;
	register uint64_t x5 __asm__("x5") = d;
	register uint64_t x6 __asm__("x6") = *session;
	register uint64_t x7 __asm__("x7") = 0;

	__asm__ volatile ("smc #0" : "+r" (x0), "+r" (x1), "+r" (x2), "+r" (x3), "+r" (x4), "+r" (x5), "+r" (x6),
	    "+r" (x7) : : "x8", "x9", "x10", "x11", "x12", "x13", "x14", "x15", "x16", "x17", "memory");
	*session = x6;
	*r1 = x1;
	*r2 = x2;
	return x0;
}

/*
 * Survey item 7 (pure fix, no word): "interrupted" is resumed until TrustZone finishes the call, bounded by time, not by
 * a count. 100 resumes lasted 9.6 ms in run p3w (storage interrupts all on core 0): the zap init image failed. Bound
 * 60 s (telegdyd hakios-xnu-kernel ef28e12e0e, method only; Linux qcom_scm-smc.c resumes without a limit): only a call
 * TrustZone never finishes reaches it. In a panic or the debugger (or with interrupts off) 2 s: TrustZone still makes
 * progress there (run gain12-glmh-1: a panic's "TZ shutdown (quiesce)" returned 0), a normal call needs about 0.23 s and
 * loaded ones up to 0.97 s, and a panic must not stand still for a minute. The resumes and time of the
 * last call: scm_resumed / scm_us (every "TZ ..." line prints them). A call that ends unfinished (1, 2 or 3: still in
 * TrustZone, with what it points at) counts in scm_unfinished; zap_load keeps its metadata page then (never freed).
 */
#define SCM_RESUME_NS           (60ull * NSEC_PER_SEC)
#define SCM_RESUME_PANIC_NS     (2ull * NSEC_PER_SEC)
static uint32_t scm_resumed, scm_unfinished, scm_busy;       /* (scm_busy: the last call's "busy" answers, scm4) */
static uint64_t scm_us;
#define SCM_STAT_FMT            "; %u times resumed, %llu.%llu ms, busy %u times"
#define SCM_STAT_ARGS           scm_resumed, scm_us / 1000, scm_us / 100 % 10, scm_busy

static bool
scm_in_panic(void)
{
	return panic_active() || kernel_debugger_entry_count != 0 || !ml_get_interrupts_enabled();
}

/* (stage 6: a fourth argument in x5, for qcom_scm_set_gpu_smmu_aperture; 0 everywhere else, as before) */
static int32_t
scm4_unlocked(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t *answer)
{
	uint64_t session = 0, f = fn, ai = arginfo, xa = a, xb = b, xc = c, xd = d, x0, x1 = 0, x2 = 0, bound, ns;
	const uint64_t t0 = mach_absolute_time();
	const bool short_bound = scm_in_panic();
	uint32_t resumed = 0;
	bool resume = false;
	int waits = 0;

	nanoseconds_to_absolutetime(short_bound ? SCM_RESUME_PANIC_NS : SCM_RESUME_NS, &bound);
	for (;;) {
		x0 = scm_smc(resume ? 1 : f, ai, xa, xb, xc, xd, &session, &x1, &x2);
		resume = false;
		if (mach_absolute_time() - t0 >= bound) {
			break;
		}
		if (x0 == 2 && scm_waitq && waits < 300) {
			if (waits++ == 0) {
				say("TZ call %#llx put in TZ's wait queue (wq %#llx, call %#llx): resumed every 10 ms\n", fn, x1, x2);
			}
			delay_for_interval(10, NSEC_PER_MSEC);
			f = 1ull << 30 | 2ull << 24 | 0x24u << 8 | 2;   /* WAITQ_RESUME */
			ai = 1;
			xa = x2;
			xb = xc = xd = 0;
			session = 0;
			continue;
		}
		if (x0 == 1) {
			f = fn;                         /* "interrupted": the next round passes 1 (SCM_INTERRUPTED) */
			resume = true;
			resumed++;
			continue;
		}
		if (x0 == 3 && waits < 300) {   /* CHK V1 (pure fix): WAITQ_WAKE acknowledged (caihong PadQualcommScm.h:32-37) */
			if (waits++ == 0) {
				say("TZ call %#llx: wait-queue wake (call %#llx): acknowledged\n", fn, x2);
			}
			f = 1ull << 30 | 2ull << 24 | 0x24u << 8 | 1;   /* WAITQ_ACK */
			ai = 1;
			xa = x2 & 0xffffffffull;
			xb = xc = xd = 0;
			session = 0;
			continue;
		}
		break;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	scm_resumed = resumed;
	scm_us = ns / 1000;
	if (x0 == 1 || x0 == 2 || x0 == 3) {
		scm_unfinished++;
		say("TZ call %#llx: not finished (answer %llu) after %u times resumed, %llu ms (%s bound): left in TrustZone, "
		    "its pages kept (%u so far)\n", fn, x0, resumed, scm_us / 1000, short_bound ? "panic 2 s" : "60 s",
		    scm_unfinished);
	}
	if (x0 == 1) {
		return -1;                      /* (as before: still "interrupted" at the bound) */
	}
	*answer = x1;
	return (int32_t)x0;
}

/*
 * Item 7 (review fix 4): every GPU kit call under the lock, and "busy" (-12, SCM_V2_EBUSY) asked again as a new call
 * every 30 ms, up to 20 times, the lock released in between -- as the ADSP kit's scm_do and Linux's __scm_smc_do do.
 * Before, one -12 at the zap init image ended the zap load (CORE FAILED). Each attempt is a new call (x6 = 0).
 */
#define SCM_BUSY                (-12)

static int32_t
scm4(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t *answer)
{
	int32_t r;
	int busy = 0;

	for (;;) {
		lck_mtx_lock(&hakios_iceland_scm_lock);
		r = scm4_unlocked(fn, arginfo, a, b, c, d, answer);
		lck_mtx_unlock(&hakios_iceland_scm_lock);
		if (r != SCM_BUSY || busy >= 20) {
			scm_busy = (uint32_t)busy + (r == SCM_BUSY);
			return r;
		}
		busy++;
		delay_for_interval(30, NSEC_PER_MSEC);
	}
}

static int32_t
scm(uint64_t fn, uint64_t arginfo, uint64_t a, uint64_t *answer)
{
	return scm3(fn, arginfo, a, 0, 0, answer);
}

/* ---- power up: what Linux's runtime resume of the GMU does (cx genpd, clocks), undone in reverse ----------------- */

static struct {
	bool gdsc_waits, cx, gpll0_div, gemnoc, pll_configured, pll_enabled, gmu_rcg, hub_rcg;
	bool ahb, cx_gmu, cxo, hub_cx_int, smmu_vote;
	uint32_t gdscr, gmu_cfg, hub_cfg;
	uint32_t pll[13];
} took;

static const uint32_t pll_regs[13] = { PLL_MODE, PLL_OPMODE, PLL_STATE, PLL_STATUS, PLL_L, PLL_ALPHA, PLL_USER_CTL,
	                               PLL_USER_CTL_U, PLL_CONFIG_CTL, PLL_CONFIG_CTL_U, PLL_CONFIG_CTL_U1,
	                               PLL_TEST_CTL, PLL_TEST_CTL_U };

static bool
branch_on(uint32_t cbcr, const char *name, bool *took_it, bool poll)
{
	if (CC(cbcr) & CBCR_ENABLE) {
		say("%s: enabled already (%#x)\n", name, CC(cbcr));
		return true;
	}
	W_CC(cbcr, name, CC(cbcr) | CBCR_ENABLE);
	*took_it = true;
	if (!poll) {
		sleep_us(10);           /* BRANCH_HALT_DELAY */
		return true;
	}
	if (!wait_bits(GPUCC(cbcr), CBCR_OFF, 0, 2000)) {
		say("%s stays off (%#x)\n", name, CC(cbcr));
		return false;
	}
	return true;
}

static void
branch_back(uint32_t cbcr, const char *name, bool *took_it)
{
	if (*took_it) {
		W_CC(cbcr, name, CC(cbcr) & ~CBCR_ENABLE);
		*took_it = false;
	}
}

/* clk_rcg2_shared: force on, configuration, update, force off */
static bool
rcg_set(uint32_t rcgr, uint32_t cfg, const char *name)
{
	char n_cmd[24], n_cfg[24];

	snprintf(n_cmd, sizeof(n_cmd), "%s_CMD", name);
	snprintf(n_cfg, sizeof(n_cfg), "%s_CFG", name);
	W_CC(rcgr, n_cmd, CC(rcgr) | RCG_ROOT_EN);
	W_CC(rcgr + 4, n_cfg, (CC(rcgr + 4) & ~(0x71fu | 3u << 12 | 1u << 20)) | cfg);
	W_CC(rcgr, n_cmd, CC(rcgr) | RCG_UPDATE);
	if (!wait_bits(GPUCC(rcgr), RCG_UPDATE, 0, 5000)) {
		say("%s does not take its configuration (cmd %#x cfg %#x)\n", name, CC(rcgr), CC(rcgr + 4));
		W_CC(rcgr, n_cmd, CC(rcgr) & ~RCG_ROOT_EN);
		return false;
	}
	W_CC(rcgr, n_cmd, CC(rcgr) & ~RCG_ROOT_EN);
	return true;
}

/* clk_lucid_evo_pll_configure (skipped if running) + alpha_pll_lucid_evo_enable, gpucc-kaanapali.c's 950 MHz */
static bool
pll0_on(void)
{
	vm_offset_t p = GPUCC(PLL0);

	for (unsigned i = 0; i < 13; i++) {
		took.pll[i] = rd(p + pll_regs[i]);
	}
	if (rd(p + PLL_USER_CTL) & PLL_VOTE_RUN) {
		say("PLL0 is in FSM vote mode (user %#x): not this kit's to drive\n", rd(p + PLL_USER_CTL));
		return false;
	}
	if ((rd(p + PLL_OPMODE) & PLL_RUN) && (rd(p + PLL_MODE) & PLL_OUTCTRL)) {
		say("PLL0 runs already (mode %#x L %#x): left as it is\n", rd(p + PLL_MODE), rd(p + PLL_L));
		return true;
	}
	took.pll_configured = true;
	W_CC(PLL0 + PLL_L, "PLL0_L", 0x31u | 0x48u << 16);
	W_CC(PLL0 + PLL_ALPHA, "PLL0_ALPHA", 0x7aaa);
	W_CC(PLL0 + PLL_CONFIG_CTL, "PLL0_CONFIG_CTL", 0x25c400e7);
	W_CC(PLL0 + PLL_CONFIG_CTL_U, "PLL0_CONFIG_CTL_U", 0x0a8062e0);
	W_CC(PLL0 + PLL_CONFIG_CTL_U1, "PLL0_CONFIG_CTL_U1", 0xf51dea20);
	W_CC(PLL0 + PLL_USER_CTL, "PLL0_USER_CTL", 0x00000408);
	W_CC(PLL0 + PLL_USER_CTL_U, "PLL0_USER_CTL_U", 0x00000002);
	W_CC(PLL0 + PLL_MODE, "PLL0_MODE", rd(p + PLL_MODE) & ~PLL_OUTCTRL);
	W_CC(PLL0 + PLL_OPMODE, "PLL0_OPMODE", PLL_STANDBY);
	W_CC(PLL0 + PLL_MODE, "PLL0_MODE", rd(p + PLL_MODE) | PLL_RESET_N);
	took.pll_enabled = true;
	W_CC(PLL0 + PLL_OPMODE, "PLL0_OPMODE", PLL_RUN);
	if (!wait_bits(p + PLL_MODE, PLL_LOCK_DET, PLL_LOCK_DET, 1500)) {
		say("PLL0 does not lock (mode %#x)\n", rd(p + PLL_MODE));
		return false;
	}
	W_CC(PLL0 + PLL_USER_CTL, "PLL0_USER_CTL", rd(p + PLL_USER_CTL) | PLL_OUT_MASK);
	W_CC(PLL0 + PLL_MODE, "PLL0_MODE", rd(p + PLL_MODE) | PLL_OUTCTRL);
	say("PLL0 locked: mode %#x L %#x alpha %#x user %#x\n", rd(p + PLL_MODE), rd(p + PLL_L), rd(p + PLL_ALPHA),
	    rd(p + PLL_USER_CTL));
	return true;
}

static void
pll0_back(void)
{
	if (took.pll_enabled) {
		/* _alpha_pll_lucid_evo_disable (with reset, as unprepare) */
		W_CC(PLL0 + PLL_MODE, "PLL0_MODE", CC(PLL0 + PLL_MODE) & ~PLL_OUTCTRL);
		W_CC(PLL0 + PLL_USER_CTL, "PLL0_USER_CTL", CC(PLL0 + PLL_USER_CTL) & ~PLL_OUT_MASK);
		W_CC(PLL0 + PLL_OPMODE, "PLL0_OPMODE", PLL_STANDBY);
		took.pll_enabled = false;
	}
	if (took.pll_configured) {
		/* the configuration words as found (MODE last: its RESET_N as found) */
		for (unsigned i = 4; i < 13; i++) {
			if (CC(PLL0 + pll_regs[i]) != took.pll[i]) {
				W_CC(PLL0 + pll_regs[i], "PLL0 (as found)", took.pll[i]);
			}
		}
		W_CC(PLL0 + PLL_OPMODE, "PLL0_OPMODE (as found)", took.pll[1]);
		W_CC(PLL0 + PLL_MODE, "PLL0_MODE (as found)", took.pll[0]);
		took.pll_configured = false;
	}
}

static uint32_t ao_hz;

/*
 * S16 K2 GN-10 (icegpu_cxvote, built in 1, off-word 0; method: yzddmr6 3dba7a4, MIT; Linux: the GPU's CX GDSC is a child of the
 * rpmhpd gfx / gmxc domains, so genpd votes them before the GDSC switch is released): the application processor's own RPMh ARC
 * votes for gfx and gmxc (mx if cmd-db has no gmxc), at the first non-off level of OUR cmd-db tables (hakios_iceland_rpmh_arc:
 * the first level >= 1), taken before a CX GDSC power-up that finds CX off and withdrawn (level index 0: the highest vote over all
 * voters stands, the GMU's own among them) once the GMU runs or the way up stopped. The GMU's own gfx / gmxc votes (a6xx_gmu rpmh
 * arc table) are untouched. No LLCC, no DDR, no new GMU vote. Rows "cxvote:".
 */
extern int hakios_iceland_rpmh_arc(const char *name, uint32_t vlvl);
extern int hakios_iceland_rpmh_arc_off(const char *name);
static uint32_t cxvote_on, cxvote_held, cxvote_takes, cxvote_fail;

static void
cxvote_take(void)
{
	int a, b;

	if (!cxvote_on || cxvote_held) {
		return;
	}
	a = hakios_iceland_rpmh_arc("gfx.lvl", 1);
	b = hakios_iceland_rpmh_arc("gmxc.lvl", 1);
	if (b == -1) {
		b = hakios_iceland_rpmh_arc("mx.lvl", 1);
	}
	cxvote_held = (a >= 0 || b >= 0) ? 1 : 0;
	cxvote_takes++;
	cxvote_fail += (a < 0) + (b < 0);
	say("cxvote: APPS votes taken before the CX power-up: gfx level index %d, gmxc/mx %d (%u takes, %u not done)\n", a, b,
	    cxvote_takes, cxvote_fail);
}

static void
cxvote_drop(const char *why)
{
	int a, b;

	if (!cxvote_held) {
		return;
	}
	cxvote_held = 0;
	a = hakios_iceland_rpmh_arc_off("gfx.lvl");
	b = hakios_iceland_rpmh_arc_off("gmxc.lvl");
	if (b == -1) {
		b = hakios_iceland_rpmh_arc_off("mx.lvl");
	}
	say("cxvote: APPS votes withdrawn (%s): gfx %d, gmxc/mx %d\n", why, a, b);
}

static bool
power_up(void)
{
	uint32_t before, after_count;
	uint64_t t0, ns;

	say("power: CX switch (GDSCR %#x, status %#x)\n", CC(CX_GDSCR), CC(CX_GDS_HW_CTRL));
	took.gdscr = CC(CX_GDSCR);
	if (!cx_on()) {
		cxvote_take();          /* S16 K2 GN-10: before the CX switch is released (CX off: a real power-up) */
	}
	if ((took.gdscr & GDSC_WAIT_MASK) != GDSC_WAIT_CX) {
		W_CC(CX_GDSCR, "CX_GDSCR (waits)", (CC(CX_GDSCR) & ~GDSC_WAIT_MASK) | GDSC_WAIT_CX);
		took.gdsc_waits = true;
	}
	if (!cx_on()) {
		W_CC(CX_GDSCR, "CX_GDSCR", CC(CX_GDSCR) & ~GDSC_SW_COLLAPSE);
		took.cx = true;
		sleep_us(1);
		if (!wait_bits(GPUCC(CX_GDS_HW_CTRL), GDSC_POWER_ON, GDSC_POWER_ON, 2000)) {
			say("CX does not come on (GDSCR %#x, status %#x)\n", CC(CX_GDSCR), CC(CX_GDS_HW_CTRL));
			return false;
		}
		sleep_us(1);
	} else {
		say("CX is on already (another voter)\n");
	}
	if (!(CC(CX_GDSCR) & GDSC_RETAIN_FF)) {
		W_CC(CX_GDSCR, "CX_GDSCR (retain ff)", CC(CX_GDSCR) | GDSC_RETAIN_FF);
	}

	say("power: GCC's GPLL0_DIV vote for the hub, gpu_gemnoc_gfx\n");
	if (!(rd(gcc + GCC_GPLL0_VOTE) & GCC_VOTE_GPLL0_DIV)) {
		W_GCC(GCC_GPLL0_VOTE, "GCC_GPLL0_VOTE", rd(gcc + GCC_GPLL0_VOTE) | GCC_VOTE_GPLL0_DIV);
		took.gpll0_div = true;
		sleep_us(10);
	}

	took.gmu_cfg = CC(GMU_RCGR + 4);
	took.hub_cfg = CC(HUB_RCGR + 4);
	say("power: PLL0 (950 MHz, even 475 MHz for the GMU)\n");
	if (!pll0_on()) {
		return false;
	}
	took.gmu_rcg = true;
	if (!rcg_set(GMU_RCGR, RCG_CFG_GMU_475, "GMU_RCGR")) {
		return false;
	}
	took.hub_rcg = true;
	if (!rcg_set(HUB_RCGR, RCG_CFG_HUB_150, "HUB_RCGR")) {
		return false;
	}

	/* a6xx_gmu_resume: clk_bulk_prepare_enable in the DT's order (ahb, gmu, cxo, memnoc, hub), the SMMU's clock */
	if (!branch_on(CBCR_AHB, "CBCR_AHB", &took.ahb, false) || !branch_on(CBCR_CX_GMU, "CBCR_CX_GMU", &took.cx_gmu, true) ||
	    !branch_on(CBCR_CXO, "CBCR_CXO", &took.cxo, true)) {
		return false;
	}
	if (!(rd(gcc + GCC_GPU_GEMNOC_GFX_CBCR) & CBCR_ENABLE)) {
		W_GCC(GCC_GPU_GEMNOC_GFX_CBCR, "GCC_GPU_GEMNOC_GFX_CBCR", rd(gcc + GCC_GPU_GEMNOC_GFX_CBCR) | CBCR_ENABLE);
		took.gemnoc = true;
		if (!wait_bits(gcc + GCC_GPU_GEMNOC_GFX_CBCR, CBCR_OFF, 0, 2000)) {
			say("gcc gpu_gemnoc_gfx reads off (%#x): voted clock, not relied on\n", rd(gcc + GCC_GPU_GEMNOC_GFX_CBCR));
		}
	}
	if (!branch_on(CBCR_HUB_CX_INT, "CBCR_HUB_CX_INT", &took.hub_cx_int, true) ||
	    !branch_on(CBCR_SMMU_VOTE, "CBCR_SMMU_VOTE", &took.smmu_vote, true)) {
		return false;
	}
	if (!gmu_readable()) {
		say("the GMU's clocks do not all read on: stopping\n");
		return false;
	}
	t0 = mach_absolute_time();
	before = G(G8_GMU_ALWAYS_ON_COUNTER_L);
	sleep_ms(10);
	after_count = G(G8_GMU_ALWAYS_ON_COUNTER_L);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	ao_hz = ns ? (uint32_t)((uint64_t)(after_count - before) * NSEC_PER_SEC / ns) : 0;
	say("power: up. GMU always-on counter %u Hz (19.2 MHz expected); sysreset %#x, version word %#x, rscc status0 %#x\n",
	    ao_hz, G(G8_GMU_CM3_SYSRESET), G(G8_GMU_CORE_FW_VERSION), RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0));
	return true;
}

/* everything taken, given back in reverse, to the values found */
static void
power_back(void)
{
	branch_back(CBCR_SMMU_VOTE, "CBCR_SMMU_VOTE", &took.smmu_vote);
	branch_back(CBCR_HUB_CX_INT, "CBCR_HUB_CX_INT", &took.hub_cx_int);
	if (took.gemnoc) {
		W_GCC(GCC_GPU_GEMNOC_GFX_CBCR, "GCC_GPU_GEMNOC_GFX_CBCR", rd(gcc + GCC_GPU_GEMNOC_GFX_CBCR) & ~CBCR_ENABLE);
		took.gemnoc = false;
	}
	branch_back(CBCR_CXO, "CBCR_CXO", &took.cxo);
	branch_back(CBCR_CX_GMU, "CBCR_CX_GMU", &took.cx_gmu);
	branch_back(CBCR_AHB, "CBCR_AHB", &took.ahb);
	/*
	 * P3-9 icegpu_acd=1 (yz 2b03ccd's method): the two RCGs are parked on XO (CFG source 0, no divider: the register's
	 * reset value, where the gpucc driver's tables put bi_tcxo) instead of the configuration found at power-up; nothing in
	 * between write the old one back. Word 0: the found configuration, as before.
	 */
	{
		const uint32_t cfg_mask = 0x71fu | 3u << 12 | 1u << 20;
		const bool park = acd_on();
		const uint32_t hub_to = park ? 0 : took.hub_cfg & cfg_mask, gmu_to = park ? 0 : took.gmu_cfg & cfg_mask;

		if (took.hub_rcg) {
			if ((CC(HUB_RCGR + 4) & cfg_mask) != hub_to) {
				(void)rcg_set(HUB_RCGR, hub_to, "HUB_RCGR");
			}
			took.hub_rcg = false;
		}
		if (took.gmu_rcg) {
			if ((CC(GMU_RCGR + 4) & cfg_mask) != gmu_to) {
				(void)rcg_set(GMU_RCGR, gmu_to, "GMU_RCGR");
			}
			took.gmu_rcg = false;
		}
		if (park && ++acd_parks <= 4) {
			say("icegpu_acd: power-off %u: GMU / hub RCGs parked on XO (found cfg %#x / %#x, now %#x / %#x)\n", acd_parks,
			    took.gmu_cfg & cfg_mask, took.hub_cfg & cfg_mask, CC(GMU_RCGR + 4) & cfg_mask, CC(HUB_RCGR + 4) & cfg_mask);
		}
	}
	pll0_back();
	if (took.gpll0_div) {
		W_GCC(GCC_GPLL0_VOTE, "GCC_GPLL0_VOTE", rd(gcc + GCC_GPLL0_VOTE) & ~GCC_VOTE_GPLL0_DIV);
		took.gpll0_div = false;
	}
	if (took.cx) {
		/* a votable GDSC: collapse asked for, not polled (gdsc_toggle_logic); its state read after 1 ms */
		W_CC(CX_GDSCR, "CX_GDSCR", CC(CX_GDSCR) | GDSC_SW_COLLAPSE);
		took.cx = false;
		sleep_ms(1);
		say("CX switch: collapse asked, status %#x (%s)\n", CC(CX_GDS_HW_CTRL), cx_on() ? "STILL ON: another voter" :
		    "off");
	}
	if (took.gdsc_waits || (CC(CX_GDSCR) & GDSC_RETAIN_FF) != (took.gdscr & GDSC_RETAIN_FF)) {
		uint32_t mask = GDSC_WAIT_MASK | GDSC_RETAIN_FF;

		W_CC(CX_GDSCR, "CX_GDSCR (waits / retain as found)", (CC(CX_GDSCR) & ~mask) | (took.gdscr & mask));
		took.gdsc_waits = false;
	}
}

/* ---- the GMU ------------------------------------------------------------------------------------------------------ */

struct hfi_queue_header {
	uint32_t status, iova, type, size, msg_size, dropped, rx_watermark, tx_watermark, rx_request, tx_request, read_index,
	    write_index;
};
struct hfi_table_header {
	uint32_t version, size, qhdr0_offset, qhdr_size, num_queues, active_queues;
};
#define HFI_QUEUES              3
#define HFI_QUEUE_WORDS         1024

static volatile uint8_t *hfi;           /* uncached view of the HFI block */
static bool gmu_started, oob_set, fw_loaded;
static uint32_t hfi_seq;

static volatile struct hfi_queue_header *
hfi_q(unsigned n)
{
	return (volatile struct hfi_queue_header *)(hfi + sizeof(struct hfi_table_header)) + n;
}

static volatile uint32_t *
hfi_data(unsigned n)
{
	return (volatile uint32_t *)(hfi + 4096 * (n + 1));
}

/* a6xx_hfi_init */
static bool
hfi_init(void)
{
	volatile struct hfi_table_header *t;

	/*
	 * An unmappable I/O view (ml_io_unmap at the end): run ipad12 panicked in vm_map_delete, "Attempting to remove permanent VM
	 * map entry", because ml_io_map_wcomb's mappings are permanent. The kmem_alloc'd blocks themselves are not KMA_PERMANENT.
	 */
	hfi = (volatile uint8_t *)ml_io_map_unmappable((vm_offset_t)kvtophys(hfi_mem.va), HFI_SIZE, VM_WIMG_WCOMB);
	if (hfi == NULL || kvtophys(hfi_mem.va + HFI_SIZE - 1) != kvtophys(hfi_mem.va) + HFI_SIZE - 1) {
		say("the HFI block is not in one piece\n");
		return false;
	}
	to_memory(hfi_mem.va, HFI_SIZE);
	t = (volatile struct hfi_table_header *)hfi;
	t->version = 0;
	t->size = sizeof(struct hfi_table_header) + HFI_QUEUES * sizeof(struct hfi_queue_header);
	t->qhdr0_offset = sizeof(struct hfi_table_header) / 4;
	t->qhdr_size = sizeof(struct hfi_queue_header) / 4;
	t->num_queues = t->active_queues = HFI_QUEUES;
	for (unsigned i = 0; i < HFI_QUEUES; i++) {
		volatile struct hfi_queue_header *h = hfi_q(i);

		h->iova = HFI_IOVA + 4096 * (i + 1);
		h->type = 10u << 8 | i;
		h->status = 1;
		h->size = HFI_QUEUE_WORDS;
		h->msg_size = h->dropped = 0;
		h->rx_watermark = h->tx_watermark = h->rx_request = 1;
		h->tx_request = 0;
		h->read_index = h->write_index = 0;
	}
	settle();
	return true;
}

static void
gmu_log_tail(void)
{
	const volatile uint32_t *log = (const volatile uint32_t *)gmu_log.va;
	uint32_t next = G(G8_GMU_GENERAL_9) & 0xffff;

	to_memory(gmu_log.va, LOG_SIZE);
	say("GMU: init %#x hfi %#x g2h %#x ao %#x pwr %#x rpmh %#x busy %#x rscc %#x, log at %u\n", G(G8_GMU_CM3_FW_INIT_RESULT),
	    G(G8_GMU_HFI_CTRL_STATUS), G(G8_GMU_GMU2HOST_INTR_INFO), G(G8_GMU_AO_HOST_INTERRUPT_STATUS),
	    G(G8_GMU_PWR_CLK_STATUS), G(G8_GPU_GMU_CX_GMU_RPMH_POWER_STATE), G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS),
	    RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0), next);
	for (uint32_t i = next > 16 ? next - 16 : 0; i < next && i + 2 <= LOG_SIZE / 16; i += 2) {
		say("  log %x %x %x %x | %x %x %x %x\n", log[4 * i], log[4 * i + 1], log[4 * i + 2], log[4 * i + 3],
		    log[4 * i + 4], log[4 * i + 5], log[4 * i + 6], log[4 * i + 7]);
	}
	(void)smmu_faulted("GMU state");
}

static bool
hfi_receive(unsigned q, uint32_t seq, uint32_t *error)
{
	volatile struct hfi_queue_header *h = hfi_q(q);
	volatile uint32_t *data = hfi_data(q);
	bool answered = false;

	while (h->read_index != h->write_index) {
		uint32_t m[8] = { 0 }, at = h->read_index % HFI_QUEUE_WORDS, words = data[at] >> 8 & 0xff;

		for (uint32_t i = 0; i < words; i++) {
			if (i < 8) {
				m[i] = data[at];
			}
			at = (at + 1) % HFI_QUEUE_WORDS;
		}
		h->read_index = (at + 3) / 4 * 4 % HFI_QUEUE_WORDS;
		/*
		 * a6xx_hfi_wait_for_ack: the answer is struct a6xx_hfi_msg_response {header, ret_header, error, payload}: its
		 * header carries the id of the message answered and type 1 (bits 19:16), ret_header the original header with
		 * our seqnum in bits 31:20. Run ipad11's "0x1030f 0x104c0f 0" was the perf table's ack (id 15, seq 1, 76
		 * words, error 0), which an id-126 test missed.
		 */
		if ((m[0] >> 16 & 0xf) == 1 && (m[0] & 0xff) != 100 && (m[1] >> 20 & 0xfff) == seq) {
			*error = m[2];
			answered = true;
		} else if ((m[0] & 0xff) == 100) {                      /* HFI_F2H_MSG_ERROR */
			say("THE GMU REPORTS AN ERROR: %#x %#x %#x %#x\n", m[1], m[2], m[3], m[4]);
		} else {
			say("the GMU says (queue %u, %u words): %#x %#x %#x %#x\n", q, words, m[0], m[1], m[2], m[3]);
		}
		if (words == 0) {
			break;
		}
	}
	return answered;
}

static bool hfi_quiet;
static bool hfi_answered;               /* S15-G: the last hfi_send was answered (false return = REFUSED), else NO ANSWER */                 /* (icegpu_dcvs: the level votes' own lines instead of two HFI lines each) */
static uint32_t eld_ifpc;               /* ELD1 icegpu_ifpc bits (the block above eld_dcvs8, with DCVS below) */
static uint32_t slumber_arm(void);      /* GAIN8 item 7 (icegpu_slumber, the block above slumber_kbps): MINBW's bit or 0 */
extern uint32_t hakios_eld_word(const char *name, uint32_t bit, uint32_t on, uint32_t off);
static uint32_t fixed_speed;            /* the level gmu_up voted (icegpu_dcvs falls back to it) */

/*
 * S10G K1 (the header block): icegpu_ifpc bit 0x4 (with 0x1) is IFPC live. ifpc_oob_held is the OOB GPU vote itself
 * (core_oob_get sets it, core_oob_put clears it; atomic because gpu_irq reads it). The counts are the sheng export's
 * (native_gpu_ifpc: off/on cycles, fenced-write retries and failures, IRQ fence timeouts, load pauses and resumes),
 * said in DCVS's 10 s line; irqto is written in interrupt context.
 */
static volatile uint32_t ifpc_oob_held;
static uint32_t ifpc_off, ifpc_on, ifpc_fr, ifpc_ffail, ifpc_pauses, ifpc_resumes, ifpc_paused;
static volatile uint32_t ifpc_irqto;
#define IFPC_LIVE()             ((eld_ifpc & 5u) == 5u)     /* bit 0x1 (feature + list) and bit 0x4 (live) */

/* a6xx_hfi_send_msg + a6xx_hfi_wait_for_ack (polled) */
static bool
hfi_send(const char *what, uint32_t id, uint32_t *msg, uint32_t words)
{
	volatile struct hfi_queue_header *h = hfi_q(0);
	volatile uint32_t *data = hfi_data(0);
	uint32_t at = h->write_index % HFI_QUEUE_WORDS, seq = ++hfi_seq % 0xfff, error = 0;
	bool answered = false;

	msg[0] = seq << 20 | words << 8 | id;
	if (!hfi_quiet) {
		say("HFI > %s (message %u, %u words)\n", what, id, words);
	}
	for (uint32_t i = 0; i < (words + 3) / 4 * 4; i++) {
		data[at] = i < words ? msg[i] : 0xfafafafa;
		at = (at + 1) % HFI_QUEUE_WORDS;
	}
	settle();
	h->write_index = at;
	settle();
	W_G(G8_GMU_HOST2GMU_INTR_SET, 1);
	for (int i = 0; i < 10000 && !answered; i++) {
		sleep_us(100);
		if (G(G8_GMU_GMU2HOST_INTR_INFO) & 1) {
			W_G(G8_GMU_GMU2HOST_INTR_CLR, 1);
			answered = hfi_receive(1, seq, &error);
		}
	}
	(void)hfi_receive(2, ~0u, &error);
	hfi_answered = answered;
	if (!answered || error != 0) {
		say("HFI < %s: %s (%#x)\n", what, answered ? "REFUSED" : "NO ANSWER in 1 s", error);
		gmu_log_tail();
		return false;
	}
	if (!hfi_quiet) {
		say("HFI < %s: ok\n", what);
	}
	return true;
}

static uint32_t chip_id;

/*
 * P3-9: Linux's a6xx_gmu_acd_probe + a6xx_hfi_enable_acd on our table. QMP "{class: gpu, res: acd, val: 1}" to the AOSS (it
 * must be there before the GMU applies a level's word), HFI FEATURE_CTRL (id 11) {ACD = 12, on, 0}, then message 7
 * {version 1, enable_by_level (one bit per perf index with a word), stride 1, num_levels = n_gpu, data[perf index]}. Any
 * step failing caps the GPU at the fastest perf index without an ACD word (acd_cap, 3 = 222 MHz in this bin); the GMU is
 * left up (a refused HFI message leaves it as it was). Said: "icegpu_acd: ...".
 */
static void
acd_handshake(void)
{
	uint32_t msg[5 + GX_MAX] = { 0 }, feature[4] = { 0, 12, 1, 0 }, enable = 0;
	unsigned free_to = 1;
	bool ok = true;

	for (unsigned i = 1; i < n_gpu; i++) {
		const uint32_t v = acd_of(gpu_mhz[i]);

		if (v != 0) {
			enable |= 1u << i;
			msg[5 + i] = v;
		}
	}
	while (free_to < n_gpu && acd_of(gpu_mhz[free_to]) == 0) {
		free_to++;
	}
	acd_cap = free_to > 1 ? free_to - 1 : 1;
	if (enable == 0) {
		say("icegpu_acd: this bin has no ACD level: nothing to enable\n");
		acd_cap = 0;
		return;
	}
	msg[1] = 1;
	msg[2] = enable;
	msg[3] = 1;
	msg[4] = n_gpu;
	if (!hakios_iceland_adsp_qmp("{class: gpu, res: acd, val: 1}")) {
		say("icegpu_acd: the AOSS does not take the ACD request\n");
		ok = false;
	} else if (!hfi_send("ACD feature", 11, feature, 4) || !hfi_send("ACD", 7, msg, 5 + n_gpu)) {
		ok = false;
	}
	if (ok) {
		say("icegpu_acd: handshake done: levels %#x of %u (data words: %#x at %u MHz .. %#x at %u MHz)\n", enable, n_gpu - 1,
		    msg[5 + free_to], gpu_mhz[free_to], msg[5 + n_gpu - 1], gpu_mhz[n_gpu - 1]);
		acd_cap = 0;
	} else {
		say("icegpu_acd: handshake FAILED: capped at perf %u = %u MHz, the fastest level with no ACD word\n", acd_cap,
		    gpu_mhz[acd_cap]);
	}
}

static bool
gmu_up(uint32_t speed)
{
	uint32_t mask, want, result = 0, wrong = 0, words = 0, in_mem = 0, unmatched = 0, slices, granted = 0;
	uint32_t empty[2] = { 0, 0 }, vote[4] = { 0 };
	uint64_t answer = ~0ull;
	int32_t r;

	if (!hfi_init()) {
		return false;
	}
	/* a6xx_gmu_secure_init (a8xx): TrustZone sets the GPU's software fuses */
	r = scm(1ull << 30 | 2ull << 24 | 0x28u << 8 | 1, 1, 1u << 0 | 1u << 3, &answer);
	say("TZ gpu_init_regs (ALWAYS_EN | TSENSE_EN): returns %d (%#llx)" SCM_STAT_FMT "; sw fuse %#x\n", r, answer, SCM_STAT_ARGS,
	    CXM(G8_CX_MISC_CX_MISC_SW_FUSE_VALUE));
	if (r != 0) {
		say("TrustZone refuses gpu_init_regs: stopping (Linux stops here too)\n");
		return false;
	}

	/* a8xx_gpu_get_slice_info: the chip id is the DT's with the slice count in bits 7:4 */
	slices = CXM(G8_CX_MISC_CX_MISC_SLICE_ENABLE_FINAL) & 7;
	chip_id = DT_CHIP_ID | (uint32_t)__builtin_popcount(slices) << 4;
	say("CHIP ID %#x (DT 0x44050a01, slice mask %#x: %u slices; Fedora: 0x44050a31)\n", chip_id, slices,
	    __builtin_popcount(slices));

	W_G(G8_GMU_AO_HOST_INTERRUPT_CLR, 0xffffffff);
	W_G(G8_GMU_AO_HOST_INTERRUPT_MASK, 0xffffffff);
	say("boot: %s (TCM_RET_CNTL %#x)\n", CXM(G8_CX_MISC_CX_MISC_TCM_RET_CNTL) == 1 ? "warm (Linux would skip the load)" :
	    "cold", CXM(G8_CX_MISC_CX_MISC_TCM_RET_CNTL));

	/* a6xx_gmu_fw_start */
	W_G(G8_GPU_GMU_CX_GMU_CX_FALNEXT_INTF, 1);
	W_G(G8_GPU_GMU_CX_GMU_CX_FAL_INTF, 1);
	if (RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0) & RSCC_ASLEEP_A840) {
		/* a6xx_rpmh_start (Linux runs it after its own rpmh_stop; here when the RSCC reads asleep) */
		say("the RSCC reads asleep (status0 %#x): woken\n", RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0));
		W_G(G8_GMU_RSCC_CONTROL_REQ, 1u << 1);
		if (!wait_bits(gpu + 4UL * G8_GMU_RSCC_CONTROL_ACK, 1u << 1, 1u << 1, 10000) ||
		    !wait_bits(gpu + RSCC_OFF + 4UL * G8_RSCC_SEQ_BUSY_DRV0, ~0u, 0, 10000)) {
			say("the RSCC does not wake (ack %#x busy %#x)\n", G(G8_GMU_RSCC_CONTROL_ACK), RSCC(G8_RSCC_SEQ_BUSY_DRV0));
			W_G(G8_GMU_RSCC_CONTROL_REQ, 0);
			return false;
		}
		W_G(G8_GMU_RSCC_CONTROL_REQ, 0);
	}

	/* a6xx_gmu_fw_load: ITCM / DTCM through registers (the CM3 held in reset first, as dada's method), the rest in memory */
	W_G(G8_GMU_CM3_SYSRESET, 1);
	for (int pass = 0; pass < 2; pass++) {
		for (uint64_t at = 0; at + sizeof(struct fw_block) <= fw_size;) {
			struct fw_block b;
			const uint8_t *d = fw + at + sizeof(b);

			memcpy(&b, fw + at, sizeof(b));
			at += sizeof(b) + b.size;
			if (b.size == 0) {
				continue;
			}
			if (b.addr - ITCM_BASE < TCM_SIZE || b.addr - DTCM_BASE < TCM_SIZE) {
				uint32_t reg = b.addr < DTCM_BASE ? G8_GMU_CM3_ITCM_START + (b.addr - ITCM_BASE) / 4 :
				    G8_GMU_CM3_DTCM_START + (b.addr - DTCM_BASE) / 4;

				for (uint32_t o = 0; o + 4 <= b.size; o += 4) {
					uint32_t w;

					memcpy(&w, d + o, 4);
					if (pass == 0) {
						wr(gpu + 4UL * (reg + o / 4), w);
						words++;
					} else if (G(reg + o / 4) != w) {
						wrong++;
					}
				}
				continue;
			}
			if (pass == 1) {
				continue;
			}
			if (b.addr >= ICACHE_IOVA && b.addr + b.size <= ICACHE_IOVA + ICACHE_SIZE) {
				memcpy((void *)(icache.va + (b.addr - ICACHE_IOVA)), d, b.size);
				in_mem += b.size;
			} else if (b.addr >= DUMMY_IOVA && b.addr + b.size <= DUMMY_IOVA + DUMMY_SIZE) {
				memcpy((void *)(dummy.va + (b.addr - DUMMY_IOVA)), d, b.size);
				in_mem += b.size;
			} else {
				unmatched++;
				say("fw block %#x (%u bytes) matches no memory (Linux: \"failed to match fw block\", goes on)\n", b.addr,
				    b.size);
			}
		}
	}
	writes += words;
	fw_loaded = true;
	to_memory(icache.va, icache.alloc);
	to_memory(dummy.va, dummy.alloc);
	to_memory(gmu_debug.va, gmu_debug.alloc);
	to_memory(gmu_log.va, gmu_log.alloc);
	say("fw: %u TCM words written through registers (not listed one by one), %u read back wrong; %u bytes into memory, "
	    "%u blocks unmatched; version word %#x (file %#x)\n", words, wrong, in_mem, unmatched, G(G8_GMU_CORE_FW_VERSION),
	    fw_version);
	if (wrong != 0) {
		return false;
	}
	W_G(G8_GMU_CM3_FW_INIT_RESULT, 0);
	W_G(G8_GMU_CM3_BOOT_CONFIG, 2);
	W_G(G8_GMU_HFI_QTBL_ADDR, HFI_IOVA);
	W_G(G8_GMU_HFI_QTBL_INFO, 1);
	W_G(G8_GMU_AHB_FENCE_RANGE_0, 1u << 31 | 0x32u << 18 | 0x8c0);
	W_G(G8_GMU_CM3_CFG, 0x4052);
	W_G(G8_GMU_GENERAL_10, GMU_CHIPID);
	W_G(G8_GMU_GENERAL_8, (LOG_IOVA & 0xfffff000u) | (LOG_SIZE / 4096 - 1));
	for (unsigned i = 0; i < 4; i++) {
		W_G(G8_GBIF_QSB_SIDE0 + i, 0x00071e20);
	}
	W_G(G8_GBIF_CX_CONFIG, 0x20023000);
	W_G(G8_GBIF_CX_CONFIG, 0x20023000);
	W_G(G8_GMU_MRC_GBIF_QOS_CTRL, 0x33);
	W_G(G8_GMU_SYS_BUS_CONFIG, 1);
	W_G(G8_GMU_ICACHE_CONFIG, 1);
	W_G(G8_GMU_DCACHE_CONFIG, 1);

	/* a6xx_gmu_start */
	if (G(G8_GMU_CORE_FW_VERSION) <= 0x20010004) {
		mask = 0xffffffff;
		want = 0xbabeface;
	} else {
		mask = 0x1ff;
		want = 0x100;
	}
	say("the GMU's CM3 out of reset (firmware %#x)\n", G(G8_GMU_CORE_FW_VERSION));
	/*
	 * STAB (B-S4), default: GMU2HOST_INTR_MASK reads 0 again after the GMU's domain was off; all masked before CM3 boots,
	 * ~CM3_FAULT again after HFI start below (linux 01c0bc8a a6xx_gmu.c:1494, :1529; in q92e). The kit polls the raw
	 * GMU2HOST_INTR_INFO, which the mask does not gate (Linux's HFI boot polls it masked too): no change to what is read.
	 */
	W_G(G8_GMU_GMU2HOST_INTR_MASK, 0xffffffff);
	W_G(G8_GMU_CM3_SYSRESET, 1);
	W_G(G8_GMU_GENERAL_9, 0);
	gmu_started = true;
	W_G(G8_GMU_CM3_SYSRESET, 0);
	for (int i = 0; i < 1000 && (result & mask) != want; i++) {
		sleep_us(100);
		result = G(G8_GMU_CM3_FW_INIT_RESULT);
	}
	if ((result & mask) != want) {
		say("the GMU firmware does not come up (init result %#x)\n", result);
		gmu_log_tail();
		return false;
	}
	say("THE GMU FIRMWARE RUNS (init result %#x)\n", result);
	if (smmu_faulted("GMU start")) {
		return false;
	}

	/* a6xx_gmu_hfi_start */
	W_G(G8_GMU_HFI_CTRL_INIT, 1);
	if (!wait_bits(gpu + 4UL * G8_GMU_HFI_CTRL_STATUS, 1, 1, 100000)) {
		say("the GMU does not start HFI (status %#x)\n", G(G8_GMU_HFI_CTRL_STATUS));
		gmu_log_tail();
		return false;
	}
	say("THE GMU'S HFI QUEUES ARE UP (status %#x)\n", G(G8_GMU_HFI_CTRL_STATUS));
	/*
	 * a6xx_gmu_resume after a6xx_hfi_start: GMU2HOST cleared, its mask ~CM3_FAULT (bit 23). data-a-live's run on the
	 * same Adreno 840 (their patch 0170) got no OOB ack with everything masked and the OOB first; with Linux's order
	 * (mask, vote, then OOB) it did.
	 */
	W_G(G8_GMU_GMU2HOST_INTR_CLR, 0xffffffff);
	W_G(G8_GMU_GMU2HOST_INTR_MASK, ~(1u << 23));

	/* a6xx_hfi_start (non-legacy): perf table, bw table, [ACD / BCL / CLX / IFPC / thinmem left out], core fw start, start */
	if (!hfi_send("perf table", 15, perf_msg, perf_words) || !hfi_send("bw table", 3, bw_msg, BW_WORDS)) {
		return false;
	}
	if (acd_on()) {
		acd_handshake();                /* P3-9 icegpu_acd=1: Linux sends ACD here, after the bw table */
		if (acd_cap != 0 && speed > acd_cap) {
			say("icegpu_acd: the first level %u (%u MHz) is capped to %u (%u MHz)\n", speed, gpu_mhz[speed], acd_cap,
			    gpu_mhz[acd_cap]);
			speed = acd_cap;
		}
	}
	/* ELD1 icegpu_ifpc 0x1 (the block above eld_dcvs8): FEATURE_CTRL (11) {IFPC 9, on, 0x1680} where KGSL sends it; a
	 * refusal is said by hfi_send and the GPU comes up without IFPC (and no power-up list) */
	eld_ifpc = hakios_eld_word("icegpu_ifpc", 0x2000, 3, 0);
	eld_ifpc |= slumber_arm();              /* GAIN8 item 7: icegpu_slumber arms MINBW (0x2) with its host DDR floor */
	if ((eld_ifpc & 1) != 0) {
		uint32_t feature[4] = { 0, 9, 1, 0x1680 };

		if (!hfi_send("IFPC", 11, feature, 4)) {
			eld_ifpc &= ~1u;
		}
	}
	if (!hfi_send("core fw start", 14, empty, 2) || !hfi_send("start", 10, empty, 1)) {
		return false;
	}

	/* a6xx_gmu_set_initial_freq -> a6xx_hfi_set_freq: blocking, perf index, the index of its OPP's bandwidth */
	fixed_speed = speed;
	vote[1] = 1;
	vote[2] = speed;
	for (unsigned i = 1; i < n_bw; i++) {
		if (bw_kbps[i] == gpu_kbps[speed]) {
			vote[3] = i;
		}
	}
	say("speed: perf %u = %u MHz, bus level %u (%u kB/s)\n", speed, gpu_mhz[speed], vote[3], bw_kbps[vote[3]]);
	if (!hfi_send("GX_BW_PERF_VOTE", 30, vote, 4)) {
		return false;
	}

	/* a6xx_gmu_set_oob(GMU_OOB_GPU_SET), non-legacy bits: request 30, ack 31 */
	say("OOB GPU set: asking the GMU for the GPU's power\n");
	oob_set = true;
	W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_SET);
	for (int i = 0; i < 10000 && !(granted & OOB_GPU_ACK); i++) {
		sleep_us(100);
		granted = G(G8_GMU_GMU2HOST_INTR_INFO);
	}
	W_G(G8_GMU_GMU2HOST_INTR_CLR, OOB_GPU_ACK);
	(void)wait_bits(gpu + 4UL * G8_GMU_PWR_CLK_STATUS, 3, 0, 100000);      /* a8xx_gmu_gx_is_on, up to 100 ms */
	say("OOB GPU: g2h %#x, gmu pwr/clk %#x, cx_misc gfx pwr/clk %#x, gx gdscr %#x, rpmh state %#x\n", granted,
	    G(G8_GMU_PWR_CLK_STATUS), CXM(G8_CX_MISC_CX_MISC_GFX_PWR_CLK_STATUS), rd(gpu + GX_GDSCR_OFF),
	    G(G8_GPU_GMU_CX_GMU_RPMH_POWER_STATE));
	if (!(granted & OOB_GPU_ACK)) {
		say("the GMU does not grant the GPU's power in 1 s\n");
		gmu_log_tail();
		return false;
	}
	if (G(G8_GMU_PWR_CLK_STATUS) & 3) {
		say("GX reads off after the grant (pwr/clk %#x): the 3D core's registers not read\n", G(G8_GMU_PWR_CLK_STATUS));
	} else {
		say("THE GPU HAS POWER: rbbm status %#x status1 %#x int0 %#x, cp sqe cntl %#x, cp rb base %#x, "
		    "slice enable %#x; chip id %#x\n", G(G8_RBBM_STATUS), G(G8_RBBM_STATUS1), G(G8_RBBM_INT_0_STATUS),
		    G(G8_CP_SQE_CNTL), G(G8_CP_RB_BASE), CXM(G8_CX_MISC_CX_MISC_SLICE_ENABLE_FINAL), chip_id);
	}
	/* a6xx_gmu_clear_oob(GMU_OOB_GPU_SET): clear bit 31 */
	W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_CLEAR);
	oob_set = false;
	return !smmu_faulted("OOB GPU");
}

/* a6xx_rpmh_stop (a840: status bit 30) */
static void
rpmh_stop(void)
{
	W_G(G8_GMU_RSCC_CONTROL_REQ, 1);
	if (!wait_bits(gpu + RSCC_OFF + 4UL * G8_GPU_RSCC_RSC_STATUS0_DRV0, RSCC_ASLEEP_A840, RSCC_ASLEEP_A840, 10000)) {
		say("the RSCC does not go to sleep (status0 %#x)\n", RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0));
	}
	W_G(G8_GMU_RSCC_CONTROL_REQ, 0);
}

static void
hfi_stop(void)
{
	for (unsigned i = 0; hfi != NULL && i < HFI_QUEUES; i++) {
		if (hfi_q(i)->read_index != hfi_q(i)->write_index) {
			say("HFI queue %u is not empty\n", i);
		}
		hfi_q(i)->read_index = 0;
		hfi_q(i)->write_index = 0;
	}
}

/* a6xx_gmu_force_off (no bus halt / soft reset: no command reached the core) */
static void
gmu_force_off(void)
{
	say("down: the short way (a6xx_gmu_force_off)\n");
	if (oob_set) {
		W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_CLEAR);
		oob_set = false;
	}
	W_G(G8_GMU_GMU_PWR_COL_KEEPALIVE, 0);
	hfi_stop();
	W_G(G8_GMU_AO_HOST_INTERRUPT_MASK, 0xffffffff);
	W_G(G8_GMU_GMU2HOST_INTR_MASK, 0xffffffff);
	W_G(G8_GPU_GMU_CX_GMU_CX_FALNEXT_INTF, 1);
	W_G(G8_GMU_AHB_FENCE_STATUS_CLR, 7);
	W_G(G8_GMU_AO_AHB_FENCE_CTRL, 0);
	settle();
	W_G(G8_GMU_CM3_SYSRESET, 1);
	if (gmu_started) {
		rpmh_stop();
	}
	gmu_started = false;
}

/* a6xx_gmu_shutdown; false if it had to fall back */
static bool
gmu_shutdown(void)
{
	uint32_t prep[3] = { 0, 0, 0 };

	say("down: the clean way (a6xx_gmu_shutdown)\n");
	if (!wait_bits(gpu + 4UL * G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS, CX_BUSY_GPU, 0, 100000)) {
		say("the GMU does not go idle (busy %#x)\n", G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS));
		gmu_force_off();
		return false;
	}
	/* a6xx_gmu_notify_slumber */
	W_G(G8_GMU_CX_GMU_POWER_COUNTER_ENABLE, 0);
	if (!hfi_send("PREPARE_SLUMBER", 33, prep, 3)) {
		W_G(G8_GMU_AO_AHB_FENCE_CTRL, 0);
		W_G(G8_GPU_GMU_CX_GMU_CX_FALNEXT_INTF, 1);
		gmu_force_off();
		return false;
	}
	W_G(G8_GMU_AO_AHB_FENCE_CTRL, 0);
	W_G(G8_GPU_GMU_CX_GMU_CX_FALNEXT_INTF, 1);
	if (!wait_bits(gpu + 4UL * G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS, CX_BUSY_CXGXCPU, 0, 100000)) {
		say("unable to slumber: busy %#x / %#x (going on, as Linux)\n", G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS),
		    G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS2));
	}
	hfi_stop();
	W_G(G8_GMU_AO_HOST_INTERRUPT_MASK, 0xffffffff);
	W_G(G8_GMU_GMU2HOST_INTR_MASK, 0xffffffff);
	W_G(G8_GMU_CM3_SYSRESET, 1);
	rpmh_stop();
	gmu_started = false;
	return true;
}

/* a6xx_gmu_gxpd_put (a8xx): GX collapsed in hardware only if it is stuck on */
static void
gx_check(void)
{
	uint32_t st = G(G8_GMU_PWR_CLK_STATUS);

	if ((st & 3) == 3) {
		say("GX is off (gmu pwr/clk %#x, gx gdscr %#x)\n", st, rd(gpu + GX_GDSCR_OFF));
		return;
	}
	say("GX STUCK ON (gmu pwr/clk %#x): collapsed in hardware (gxclkctl GDSC)\n", st);
	wlog(gpu + GX_GDSCR_OFF, GPU_PHYS + GX_GDSCR_OFF, "GX_GDSCR", rd(gpu + GX_GDSCR_OFF) | GDSC_SW_COLLAPSE);
	if (!wait_bits(gpu + GX_GDSCR_OFF + 4, GDSC_DOWN_COMPLETE, GDSC_DOWN_COMPLETE, 2000)) {
		say("GX does not report power-down complete (cfg %#x)\n", rd(gpu + GX_GDSCR_OFF + 4));
	}
}

static void
heartbeat(uint32_t s)
{
	uint32_t unused = 0;

	say("hold %u s: init %#x hfi %#x rpmh state %#x busy %#x pwr/clk %#x rscc %#x ao %#x\n", s,
	    G(G8_GMU_CM3_FW_INIT_RESULT), G(G8_GMU_HFI_CTRL_STATUS), G(G8_GPU_GMU_CX_GMU_RPMH_POWER_STATE),
	    G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS), G(G8_GMU_PWR_CLK_STATUS), RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0),
	    G(G8_GMU_ALWAYS_ON_COUNTER_L));
	(void)hfi_receive(2, ~0u, &unused);
	(void)smmu_faulted("hold");
}

/* ---- stage 4: the 3D core: its SMMU context, hw_init, SQE, CP_ME_INIT, the zap shader, a first fence ------------ */

/*
 * a8xx_gpu.c hw_init in its order, for ring 0 alone: no preemption, no CP register protection, no hardware clock
 * gating, no interrupts (polled), no AQE (no gen80200_aqe.fw in iceland-firmware; Linux loads it only if present), the
 * KGSL eco values off (msm.a8xx_kgsl_eco=0, Linux's default). OOB GPU is held for all of it (hw_init sets it first).
 * Method: hakios_dada_gpu.c phases 5-6; values: Linux a8xx_gpu.c, catalog/adreno_kaanapali.h, ubwc_config.c.
 */
#define PIPE_NONE               0u
#define PIPE_BR                 1u
#define PIPE_BV                 2u
#define PIPE_LPAC               3u
#define PIPE_DDE_BV             7u
#define B(p)                    (1u << (p))
#define CP_NOP                  0x10u
#define CP_THREAD_CONTROL       0x17u
#define CP_WAIT_FOR_IDLE        0x26u
#define CP_MEM_WRITE            0x3du
#define CP_EVENT_WRITE7         0x46u
#define CP_ME_INIT              0x48u
#define CP_SET_SECURE_MODE      0x66u
#define CP_INDIRECT_BUFFER_OP   0x3fu
#define EV_CACHE_CLEAN          0x31u
#define EV7_WRITE_ENABLED       (1u << 27)      /* WRITE_SRC 0 (user 32 bit), WRITE_DST 0 (RAM) */
#define UCHE_TRAP_BASE          0x1fffffffff000ull      /* Fedora's msm params: uche_trap_base */
#define GMEM_RANGE_MIN          0x4000000ull    /* SZ_64M */
#define GMEM_PROTECT_A840       ((18u * 1024 * 1024 / 4096) << 16)     /* (info->gmem / SZ_4K) << 16, gmem 18 MB */
#define ZAP_PHYS                0x9959a000ull   /* kaanapali.dtsi gpu_microcode_mem, 0x2000, no-map */
#define ZAP_SIZE                0x2000u
/*
 * The metadata buffer TrustZone reads (the zap ELF's header, its program headers and the hash segment behind them)
 * is sized from the image, not by the kernel's page size: on iPadOS one 16 KB PAGE_SIZE always held it, on this
 * 4 KB kernel the old "meta_size > PAGE_SIZE" test refused every image whose hash segment did not fit in 4 KB
 * (g0, 12 Nov). ZAP_META_MAX only bounds what a corrupt header may ask for; a real one is ~3 KB.
 */
#define ZAP_META_MAX            (64 * 1024)
#define PAS_GPU                 13u             /* a8xx_gpu.c GPU_PAS_ID */
#define GBIF_CLIENT_HALT        (1u << 0)
#define GBIF_ARB_HALT           (1u << 1)
#define RING_WORDS              (RING_SIZE / 4)
#define FENCE_OFF               0x100u
#define TEST_OFF                0x1000u
#define FENCE_VALUE             0x00000001u
#define TEST_VALUE              0x1ce6a840u

/*
 * STAB (B-G2), icegpu_eco25=1 (default 0, owner OD6): TPL1_DBG_ECO_CNTL1 bit 25, 1/2-bit alpha filtering precision on all
 * gen8 (linux add56531 = upstream msm-fixes 6e0bbda7b97b, adreno_kaanapali.h:2257 0x02000720; in q92e 9045ca65, Arch's
 * daily kernel on this tablet). A rendering change, so a word until the owner makes it the default. Read in hakios_iceland_gpu_init.
 */
static uint32_t eco25_arg;

/* catalog/adreno_kaanapali.h kaanapali_nonctxt_regs (generated from KGSL): register, value, pipes */
static const struct {
	uint32_t reg, value, pipes;
} nonctxt[] = {
	{ 0x00000008, 0x22122212, B(PIPE_NONE) },	/* RBBM_GBIF_CLIENT_QOS_CNTL */
	{ 0x00000010, 0x00000030, B(PIPE_NONE) },	/* RBBM_WAIT_IDLE_CLOCKS_CNTL */
	{ 0x00000011, 0x00000030, B(PIPE_NONE) },	/* RBBM_WAIT_IDLE_CLOCKS_CNTL2 */
	{ 0x0000002f, 0x0fffffff, B(PIPE_NONE) },	/* RBBM_INTERFACE_HANG_INT_CNTL */
	{ 0x0000007d, 0x70809060, B(PIPE_NONE) },	/* RBBM_POWER_UP_RESET_SW_OVERRIDE */
	{ 0x0000007e, 0x30000000, B(PIPE_NONE) },	/* RBBM_POWER_UP_RESET_SW_BV_OVERRIDE */
	{ 0x0000009d, 0x00000040, B(PIPE_NONE) },	/* RBBM_CGC_P2S_CNTL */
	{ 0x00000440, 0x00000001, B(PIPE_NONE) },	/* RBBM_NC_MODE_CNTL */
	{ 0x000005ec, 0x00000001, B(PIPE_NONE) },	/* RBBM_SLICE_NC_MODE_CNTL */
	{ 0x00000814, 0x00000101, B(PIPE_NONE) },	/* CP_SMMU_STREAM_ID_LPAC */
	{ 0x00000e01, 0x80080000, B(PIPE_NONE) },	/* UCHE_MODE_CNTL */
	{ 0x00000e10, 0x00000020, B(PIPE_NONE) },	/* UCHE_VARB_IDLE_TIMEOUT */
	{ 0x00000e12, 0x010240e0, B(PIPE_NONE) },	/* UCHE_GBIF_GX_CONFIG */
	{ 0x00000f01, 0x00001000, B(PIPE_NONE) },	/* UCHE_CCHE_MODE_CNTL */
	{ 0x00000f02, 0x00000800, B(PIPE_NONE) },	/* UCHE_CCHE_CACHE_WAYS */
	{ 0x00003c00, 0x20023020, B(PIPE_NONE) },	/* GBIF_CX_CONFIG */
	{ 0x00003c01, 0x00000100, B(PIPE_NONE) },	/* GBIF_SCACHE_CNTL0 */
	{ 0x00003c03, 0x00071e20, B(PIPE_NONE) },	/* GBIF_QSB_SIDE0 */
	{ 0x00003c04, 0x00071e20, B(PIPE_NONE) },	/* GBIF_QSB_SIDE1 */
	{ 0x00003c05, 0x00071e20, B(PIPE_NONE) },	/* GBIF_QSB_SIDE2 */
	{ 0x00003c06, 0x00071e20, B(PIPE_NONE) },	/* GBIF_QSB_SIDE3 */
	{ 0x00003c45, 0x00000008, B(PIPE_NONE) },	/* GBIF_HALT */
	{ 0x00008600, 0x00200000, B(PIPE_BR) | B(PIPE_BV) },	/* GRAS_TSEFE_DBG_ECO_CNTL */
	{ 0x00008702, 0x00000800, B(PIPE_BR) | B(PIPE_BV) },	/* GRAS_DBG_ECO_CNTL */
	{ 0x00008e07, 0x00000068, B(PIPE_BR) },	/* RB_CCU_CNTL */
	{ 0x00008f01, 0x00000007, B(PIPE_BR) },	/* RB_RESOLVE_PREFETCH_CNTL */
	{ 0x00008f02, 0x00004000, B(PIPE_BR) },	/* RB_CMP_DBG_ECO_CNTL */
	{ 0x00009741, 0x00000001, B(PIPE_BR) | B(PIPE_BV) },	/* VPC_FLATSHADE_MODE_CNTL */
	{ 0x00009e0a, 0x00000001, B(PIPE_BR) | B(PIPE_BV) },	/* PC_AUTO_VERTEX_STRIDE */
	{ 0x00009e0d, 0x10010000, B(PIPE_BR) | B(PIPE_BV) },	/* PC_VIS_STREAM_CNTL */
	{ 0x00009e22, 0x00400000, B(PIPE_BR) | B(PIPE_BV) },	/* PC_CHICKEN_BITS_3 */
	{ 0x00009e23, 0x00500050, B(PIPE_BR) | B(PIPE_BV) },	/* PC_CHICKEN_BITS_4 */
	{ 0x00009e50, 0x00000003, B(PIPE_BR) | B(PIPE_BV) },	/* PC_CHICKEN_BITS_1 */
	{ 0x00009e64, 0x00000002, B(PIPE_BR) | B(PIPE_BV) },	/* PC_CONTEXT_SWITCH_STABILIZE_CNTL_1 */
	{ 0x00009f20, 0x00000200, B(PIPE_BR) | B(PIPE_BV) },	/* PC_CHICKEN_BITS_2 */
	{ 0x0000a600, 0x00008000, B(PIPE_BR) | B(PIPE_BV) },	/* VFD_DBG_ECO_CNTL */
	{ 0x0000a639, 0x00500050, B(PIPE_BR) | B(PIPE_BV) },	/* VFD_CB_BV_THRESHOLD */
	{ 0x0000a63a, 0x00600060, B(PIPE_BR) | B(PIPE_BV) },	/* VFD_CB_BR_THRESHOLD */
	{ 0x0000a63b, 0x00200020, B(PIPE_BR) | B(PIPE_BV) },	/* VFD_CB_BUSY_REQ_CNT */
	{ 0x0000a63c, 0x00000020, B(PIPE_BR) | B(PIPE_BV) },	/* VFD_CB_LP_REQ_CNT */
	{ 0x0000ae09, 0x00820800, B(PIPE_NONE) },	/* SP_CHICKEN_BITS_2 */
	{ 0x0000ae0a, 0x00300000, B(PIPE_NONE) },	/* SP_CHICKEN_BITS_3 */
	{ 0x0000ae0f, 0x0000003f, B(PIPE_NONE) },	/* SP_PERFCTR_SHADER_MASK */
	{ 0x0000ae6b, 0x00000080, B(PIPE_NONE) },	/* SP_HLSQ_TIMEOUT_THRESHOLD_DP */
	{ 0x0000ae6c, 0x04000000, B(PIPE_NONE) },	/* SP_HLSQ_DBG_ECO_CNTL */
	{ 0x0000ae6d, 0x0001ff00, B(PIPE_NONE) },	/* SP_READ_SEL */
	{ 0x0000b600, 0x10000000, B(PIPE_NONE) },	/* TPL1_DBG_ECO_CNTL */
	{ 0x0000b602, 0x00000720, B(PIPE_NONE) },	/* TPL1_DBG_ECO_CNTL1 */
	{ 0x0001f704, 0x00000005, B(PIPE_NONE) },	/* GMUCX_QUAL_HIST_PWR_DEPTH */
	{ 0x0001f705, 0x0000ffff, B(PIPE_NONE) },	/* GMUCX_QUAL_LM_THRESHOLD */
	{ 0x0001f70c, 0xffffffff, B(PIPE_NONE) },	/* GMUCX_QUAL_SHORT_THRESHOLD */
	{ 0x0001f70d, 0xffffffff, B(PIPE_NONE) },	/* GMUCX_QUAL_MEDIUM_THRESHOLD */
	{ 0x0001f810, 0x00040000, B(PIPE_NONE) },	/* GMUCX_INTR_CLEAR */
	{ 0x0001f950, 0x0000ffff, B(PIPE_NONE) },	/* GMUCX_LM_THRESHOLD */
	{ 0x0001f962, 0x00000008, B(PIPE_NONE) },	/* GMUCX_LM_CONFIG */
	{ 0x0001f963, 0x00000001, B(PIPE_NONE) },	/* GMUCX_QUAL_LM_CONFIG */
	{ 0x0001f965, 0x00000005, B(PIPE_NONE) },	/* GMUCX_HIST_PWR_DEPTH */
	{ 0x0001f969, 0xffffffff, B(PIPE_NONE) },	/* GMUCX_LM_SHORT_THRESHOLD */
	{ 0x0001f96a, 0xffffffff, B(PIPE_NONE) },	/* GMUCX_LM_MEDIUM_THRESHOLD */
	{ 0x0001f96b, 0xffffffff, B(PIPE_NONE) },	/* GMUCX_LM_LONG_THRESHOLD */
	{ 0x0001f97c, 0x00100010, B(PIPE_NONE) },	/* GMUCX_DCE_CDYN_SCALE */
	{ 0x00020002, 0x0000007f, B(PIPE_NONE) },	/* GMUCX_CBCAST_DATA_EN */
};
#define NONCTXT                 (sizeof(nonctxt) / sizeof(nonctxt[0]))

/* hw_init: TPL1_BICUBIC_WEIGHTS_TABLE(0..19) */
static const uint32_t bicubic[20] = { 0, 0x3fe05ff4, 0x3fa0ebee, 0x3f5193ed, 0x3f0243f0, 0, 0x3fd093e8, 0x3f4133dc,
	                              0x3ea1dfdb, 0x3e0283e0, 0x0000ac2b, 0x0000f01d, 0x00114412, 0x0021980a, 0x0051ec05,
	                              0x0000380e, 0x3ff09001, 0x3fc10bfa, 0x3f9193f7, 0x3f7227f7 };

static bool core_oob, core_sqe_on, zap_loaded;
static uint32_t ring_at;
static int core_cb = -1, core_smr[2] = { -1, -1 };
static uint32_t core_old_cbar, core_old_cba2r, core_old_actlr;

#define W_GR(reg, name, v)      wlog(gpu + 4UL * (reg), GPU_PHYS + 4UL * (reg), name, v)

static void
aperture(uint32_t pipe)
{
	W_G(G8_CP_APERTURE_CNTL_HOST, pipe << 12);
}

static void
W_G64(uint32_t reg, const char *name, uint64_t v)
{
	W_GR(reg, name, (uint32_t)v);
	W_GR(reg + 1, name, (uint32_t)(v >> 32));
}

/*
 * The GPU's own SMMU context, as arm-smmu-qcom gives it: bank 0 (qcom_adreno_smmu_alloc_context_bank: the GPU device,
 * stream 0), ACTLR 0x303 (client match "qcom,adreno"), stream 0 and the LPAC stream 1 (CP_SMMU_STREAM_ID_LPAC 0x101)
 * routed to it; HUPCF (SCTLR bit 8) as data-a-live's patch 0316 and dada's method: the context keeps serving after a fault.
 */
static bool
core_smmu_on(void)
{
	struct snapshot *s = &after;
	uint64_t root = table_pa[0];            /* ASID 0 (the GMU's bank: ASID 1) */
	const uint32_t streams[2] = { 0, 1 };

	survey(s, true);
	if (!s->smmu || s->ncb == 0) {
		say("core: SMMU not readable: stopping\n");
		return false;
	}
	if (s->cb_sctlr[0] & 1) {
		say("core: SMMU context bank 0 is in use (sctlr %#x): not taking it over\n", s->cb_sctlr[0]);
		return false;
	}
	for (uint32_t i = 0; i < s->nsmr; i++) {
		for (unsigned k = 0; k < 2; k++) {
			if ((s->smr[i] & SMR_VALID) && ((s->smr[i] ^ streams[k]) & ~(s->smr[i] >> 16) & 0x7fff) == 0) {
				say("core: SMR %u (%#x) already matches stream %u: not taking it over\n", i, s->smr[i], streams[k]);
				return false;
			}
		}
	}
	for (uint32_t i = 0, k = 0; i < s->nsmr && k < 2; i++) {
		if (!(s->smr[i] & SMR_VALID) && (int)i != ctx_smr) {
			core_smr[k++] = (int)i;
		}
	}
	if (core_smr[1] < 0) {
		say("core: no two free SMRs\n");
		core_smr[0] = core_smr[1] = -1;
		return false;
	}
	core_old_cbar = s->cbar[0];
	core_old_cba2r = rd(smmu + SMMU_CBA2R(0));
	core_old_actlr = rd(smmu + SMMU_CB(0) + CB_ACTLR);
	core_cb = 0;
	say("core: SMMU context bank 0, SMRs %d and %d for streams 0 and 1\n", core_smr[0], core_smr[1]);
	W_SMMU(SMMU_CB(0) + CB_SCTLR, "CB0_SCTLR", 0);
	W_SMMU(SMMU_CB(0) + CB_ACTLR, "CB0_ACTLR", 0x303);
	W_SMMU(SMMU_CBA2R(0), "CBA2R0", 1);
	W_SMMU(SMMU_CBAR(0), "CBAR0", CBAR_S1);
	W_SMMU(SMMU_CB(0) + CB_TCR2, "CB0_TCR2", TCR2_36);
	W_SMMU(SMMU_CB(0) + CB_TCR, "CB0_TCR", TCR_39);
	W_SMMU(SMMU_CB(0) + CB_TTBR0, "CB0_TTBR0_LO", (uint32_t)root);
	W_SMMU(SMMU_CB(0) + CB_TTBR0 + 4, "CB0_TTBR0_HI", (uint32_t)(root >> 32));
	W_SMMU(SMMU_CB(0) + CB_TTBR1, "CB0_TTBR1_LO", 0);
	W_SMMU(SMMU_CB(0) + CB_TTBR1 + 4, "CB0_TTBR1_HI", 0);
	W_SMMU(SMMU_CB(0) + CB_MAIR0, "CB0_MAIR0", MAIR0_NC);
	W_SMMU(SMMU_CB(0) + CB_MAIR1, "CB0_MAIR1", 0);
	W_SMMU(SMMU_CB(0) + CB_FSR, "CB0_FSR", FSR_ALL);
	W_SMMU(SMMU_CB(0) + CB_TLBIASID, "CB0_TLBIASID", 0);
	W_SMMU(SMMU_CB(0) + CB_TLBSYNC, "CB0_TLBSYNC", 0);
	if (!wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000)) {
		say("core: context bank 0: TLB sync does not finish\n");
		return false;
	}
	W_SMMU(SMMU_CB(0) + CB_SCTLR, "CB0_SCTLR", SCTLR_ON | 1u << 8);
	for (unsigned k = 0; k < 2; k++) {
		W_SMMU(SMMU_S2CR(core_smr[k]), "S2CR", 0);
		W_SMMU(SMMU_SMR(core_smr[k]), "SMR", SMR_VALID | streams[k]);
	}
	if (rd(smmu + SMMU_SMR(core_smr[0])) != SMR_VALID || !(rd(smmu + SMMU_CB(0) + CB_SCTLR) & 1) ||
	    rd(smmu + SMMU_CB(0) + CB_TTBR0) != (uint32_t)root) {
		say("core: the SMMU did not take it: smr %#x sctlr %#x ttbr0 %#x\n", rd(smmu + SMMU_SMR(core_smr[0])),
		    rd(smmu + SMMU_CB(0) + CB_SCTLR), rd(smmu + SMMU_CB(0) + CB_TTBR0));
		return false;
	}
	return true;
}

/* Q4 (icesmmu_faultend), defined after the spaces below */
static void smmu_fault_end(const char *when, uint32_t fsr);
static void smmu_fault_end_idle(void);

static bool
core_faulted(const char *when)
{
	uint32_t fsr;

	if (core_cb < 0 || !smmu_readable()) {
		return false;
	}
	fsr = rd(smmu + SMMU_CB(0) + CB_FSR);
	if (!(fsr & FSR_ALL)) {
		smmu_fault_end_idle();
		return false;
	}
	say("core SMMU FAULT (%s): fsr %#x far %#x%08x fsynr0 %#x\n", when, fsr, rd(smmu + SMMU_CB(0) + CB_FAR + 4),
	    rd(smmu + SMMU_CB(0) + CB_FAR), rd(smmu + SMMU_CB(0) + CB_FSYNR0));
	smmu_fault_end(when, fsr);
	return true;
}

/* as smmu_context_off (run ipad11's lesson): unroute, invalidate while valid, bank off; the rest only if found powered */
static void
core_smmu_off(void)
{
	if (core_cb < 0) {
		return;
	}
	if (!smmu_readable()) {
		say("core: SMMU off already: bank 0 left (CX's collapse resets it)\n");
		core_cb = core_smr[0] = core_smr[1] = -1;
		return;
	}
	for (unsigned k = 0; k < 2; k++) {
		if (core_smr[k] >= 0) {
			W_SMMU(SMMU_SMR(core_smr[k]), "SMR", found.smmu ? found.smr[core_smr[k]] : 0);
			W_SMMU(SMMU_S2CR(core_smr[k]), "S2CR", found.smmu ? found.s2cr[core_smr[k]] : S2CR_FAULT);
		}
	}
	W_SMMU(SMMU_CB(0) + CB_TLBIASID, "CB0_TLBIASID", 0);
	W_SMMU(SMMU_CB(0) + CB_TLBSYNC, "CB0_TLBSYNC", 0);
	if (!wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000)) {
		say("core: context bank 0: TLB sync does not finish\n");
	}
	W_SMMU(SMMU_CB(0) + CB_SCTLR, "CB0_SCTLR", 0);
	if (found.smmu) {
		W_SMMU(SMMU_CBAR(0), "CBAR0", core_old_cbar);
		W_SMMU(SMMU_CBA2R(0), "CBA2R0", core_old_cba2r);
		W_SMMU(SMMU_CB(0) + CB_ACTLR, "CB0_ACTLR", core_old_actlr);
	}
	core_cb = core_smr[0] = core_smr[1] = -1;
}

static uint32_t
odd_parity(uint32_t v)
{
	return 0x9669 >> (0xf & (v ^ v >> 4 ^ v >> 8 ^ v >> 12 ^ v >> 16 ^ v >> 20 ^ v >> 24 ^ v >> 28)) & 1;
}

static void
ring(uint32_t w)
{
	((volatile uint32_t *)core_ring.va)[ring_at] = w;
	ring_at = (ring_at + 1) % RING_WORDS;
}

static void
ring_pkt7(uint32_t opcode, uint32_t words)
{
	ring(7u << 28 | words | odd_parity(words) << 15 | opcode << 16 | odd_parity(opcode) << 23);
}

static void
core_state(const char *what)
{
	uint32_t pipes[2] = { PIPE_BR, PIPE_BV };

	say("core %s: rptr %u wptr %u, rbbm status %#x int0 %#x, cp global int %#x\n", what, G(G8_CP_RB_RPTR),
	    G(G8_CP_RB_WPTR), G(G8_RBBM_STATUS), G(G8_RBBM_INT_0_STATUS), G(G8_CP_INTERRUPT_STATUS_GLOBAL));
	for (unsigned i = 0; i < 2; i++) {
		aperture(pipes[i]);
		say("core %s: %s: hw fault %#x int %#x protect %#x sqe %#x\n", what, i ? "BV" : "BR",
		    G(G8_CP_HW_FAULT_STATUS_PIPE), G(G8_CP_INTERRUPT_STATUS_PIPE), G(G8_CP_PROTECT_STATUS_PIPE),
		    G(G8_CP_SQE_STATUS_PIPE));
	}
	aperture(PIPE_NONE);
	(void)core_faulted(what);
}

/*
 * S10G-G preempt (14 Dec 2026), HM-07, boot-arg iceagx_preempt: a TEST WORD, default 0 (off), not built in on. With =1 the core
 * bring-up reads (never writes) the A840's CP context-switch registers once and says them in one "pre:" line, so the first tablet
 * run can tell whether the CP and the SQE image answer on the preemption side before any ring-1 work is written.
 *
 * What a real second ring needs on this GPU (facts from the owner's Linux a2e1ea44 a8xx_preempt.c / a6xx_preempt.c /
 * a6xx_gpu.c, GPL-2.0: facts only, and Adreno740 1c9029bc NativeAdrenoPreempt.cpp, MIT, which is a6xx/a7xx and uses
 * a6xx numbers (0x08a0..) that are NOT ours: the A840's are CP_CONTEXT_SWITCH_CNTL 0x8c0, _SMMU_INFO 0x8c1, _PRIV_NON_SECURE_RESTORE_ADDR
 * 0x8c3, _PRIV_SECURE 0x8c5, _NON_PRIV 0x8c7, _LEVEL_STATUS 0x8cb, CP_PREEMPT_THRESHOLD 0x8ec, hakios_gen8_regs.h):
 *  - ring 1 (a second 32 KB ring: only ring 0's base is a register, the CP takes ring 1's base, rptr shadow, BV rptr shadow,
 *    CP_RB_CNTL and write pointer from its 56-byte preemption record), a preemption record per ring (PREEMPT_RECORD_SIZE: 4192 KiB
 *    unless the catalog says otherwise: 8.2 MiB for two rings, against the 32-table pool and the fixed block map here), an
 *    a7xx_cp_smmu_info page per ring (magic 0x241350d5, ttbr0, context_idr), a postamble page;
 *  - RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE 1 (already written by core_regs), CP_CONTEXT_SWITCH_SMMU_INFO 0, RBBM_INT_0_MASK bit 8
 *    (CP_SW, the switch finished: not in int_mask() yet), CP_ME_INIT mask bit 6 (no perf counter save/restore);
 *  - every submission on a preemptible ring starts with CP_SET_PSEUDO_REG (SMMU_INFO 0, NON_SECURE_SAVE_ADDR = its ring's record,
 *    NON_PRIV_SAVE_ADDR 0, COUNTER 0) + CP_SET_AMBLE for the postamble, and ends with CP_CONTEXT_SWITCH_YIELD (4 dwords);
 *  - a switch: keepalive vote GMU_PWR_COL_PREEMPT_KEEPALIVE, SMMU_INFO + PRIV_NON_SECURE_RESTORE_ADDR written (fenced), then
 *    CP_CONTEXT_SWITCH_CNTL = LEVEL(1) | USES_GMEM | SKIP_SAVE_RESTORE | STOP; done when CP_SW fires with STOP clear; the write
 *    pointer of the incoming ring is then written again; a 10 s watchdog.
 * NOT done here, and why: this driver has ONE fence word (fence_view) and every waiter compares retired >= target, which holds only
 * while jobs finish in order; with a second ring a WindowServer job on ring 1 would write a higher fence than an older job it
 * preempted, and the display / AGX waiters would take the preempted job for done (a flip of a half-drawn surface). Per-ring fence
 * words and fence numbering have to exist first (Linux keeps one memptrs per ring); the submit path (ring_at, ring_kick, ring_room,
 * the restart replay, IFPC) is one ring throughout. So no ring-1 work is written: this word only reads. A840's preemption
 * therefore stays UNCONFIRMED (CP and SQE feature support untested); the read below is the first step of confirming it.
 */
/*
 * S12-012 (14 Dec 2026), the CP context-switch module's SHAPE, built in and INERT: the record / SMMU-info writers and the control word, as
 * a8xx_preempt.c / a6xx_preempt.c (owner's Linux a2e1ea44, GPL: facts only) and Adreno740 1c9029bc NativeAdrenoPreempt.cpp (MIT, a6xx numbers not
 * used; its record layout, keepalive order, STOP handshake and refused-write handling are the shape) lay them out, on the A840's offsets
 * (hakios_gen8_regs.h). Nothing here writes a register or calls a writer outside preempt_shape_check: the one ring means there is no ring to
 * switch to, and the gen8 CP_CONTEXT_SWITCH offsets are unproven on the tablet until pre1's `pre:` line is read. Word icegpu_preempt (built
 * in =1, =0 off): the host-memory shape check below, one `pre: shape` line; any value >= 2 asks for the register path, which is REFUSED with a
 * line until the owner has the pre1 result. A840 facts used: record 64 bytes (magic 0xAE399D6E, info, errno, data, cntl, rptr, wptr, pad,
 * rptr_addr, rbase, counter, bv_rptr_addr), SMMU info (magic 0x241350d5, ttbr0, asid, context_idr, context_bank), CNTL = STOP bit 0,
 * LEVEL bits 6..7, USES_GMEM bit 8, SKIP_SAVE_RESTORE bit 9 (the a6xx field positions; the A8XX header names the same fields, bit positions
 * to be confirmed by the pre1 CNTL read-back).
 */
#define PRE_RECORD_MAGIC        0xAE399D6Eu
#define PRE_SMMU_MAGIC          0x241350d5u
#define PRE_CNTL_STOP           (1u << 0)
#define PRE_CNTL_LEVEL(x)       (((x) & 3u) << 6)
#define PRE_CNTL_USES_GMEM      (1u << 8)
#define PRE_CNTL_SKIP_SAVE      (1u << 9)

static void
pre_put32(uint8_t *at, uint32_t v)
{
	at[0] = (uint8_t)v;
	at[1] = (uint8_t)(v >> 8);
	at[2] = (uint8_t)(v >> 16);
	at[3] = (uint8_t)(v >> 24);
}

static void
pre_put64(uint8_t *at, uint64_t v)
{
	pre_put32(at, (uint32_t)v);
	pre_put32(at + 4, (uint32_t)(v >> 32));
}

static uint32_t
pre_get32(const uint8_t *at)
{
	return (uint32_t)at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/* the 64-byte record of a ring's record (the CP writes info / errno / data / rptr itself when it switches the ring out) */
static bool
pre_write_record(uint8_t *rec, uint64_t rbase, uint64_t rptr_addr, uint64_t bv_rptr_addr, uint32_t cntl, uint32_t wptr)
{
	if (rec == NULL || rbase == 0 || rptr_addr == 0) {
		return false;
	}
	bzero(rec, 64);
	pre_put32(rec + 0, PRE_RECORD_MAGIC);
	pre_put32(rec + 16, cntl);
	pre_put32(rec + 24, wptr);
	pre_put64(rec + 32, rptr_addr);
	pre_put64(rec + 40, rbase);
	pre_put64(rec + 48, 0);                 /* counter: 0 disables the block, as the Linux rings do */
	pre_put64(rec + 56, bv_rptr_addr);
	return true;
}

static bool
pre_write_smmu(uint8_t *page, uint64_t ttbr0, uint32_t asid, uint32_t context_idr)
{
	if (page == NULL) {
		return false;
	}
	bzero(page, 32);
	pre_put32(page + 0, PRE_SMMU_MAGIC);
	pre_put64(page + 8, ttbr0);
	pre_put32(page + 16, asid);
	pre_put32(page + 20, context_idr);
	return true;
}

/* the control word a8xx_preempt_trigger writes last: LEVEL(1) | USES_GMEM | SKIP_SAVE_RESTORE | STOP */
static uint32_t
pre_cntl_word(void)
{
	return PRE_CNTL_LEVEL(1) | PRE_CNTL_USES_GMEM | PRE_CNTL_SKIP_SAVE | PRE_CNTL_STOP;
}

/* iceagx / icegpu_preempt: host memory only (a 72-byte stack record and a 32-byte stack page), read back; no register is touched */
static void
preempt_shape_check(void)
{
	uint32_t w = 1;
	uint8_t rec[72], smmu[32];
	bool ok;

	(void)PE_parse_boot_argn("icegpu_preempt", &w, sizeof(w));
	if (w == 0) {
		return;
	}
	ok = pre_write_record(rec, RING_IOVA, SCRATCH_IOVA, SCRATCH_IOVA + 0x40, (12u | 2u << 8), 0x1234) &&
	    pre_write_smmu(smmu, 0x1122334455667788ull, 3, 5);
	ok = ok && pre_get32(rec) == PRE_RECORD_MAGIC && pre_get32(rec + 24) == 0x1234 && pre_get32(rec + 40) == RING_IOVA &&
	    pre_get32(rec + 60) == 0 && pre_get32(smmu) == PRE_SMMU_MAGIC && pre_get32(smmu + 8) == 0x55667788u &&
	    pre_get32(smmu + 12) == 0x11223344u && pre_get32(smmu + 20) == 5;
	say("pre: shape icegpu_preempt=%u: record 64 B + smmu info %s, CNTL word %#x (A840 CP_CONTEXT_SWITCH_CNTL %#x), no register written%s\n", w,
	    ok ? "read back OK" : "MISMATCH", pre_cntl_word(), G8_CP_CONTEXT_SWITCH_CNTL,
	    w >= 2 ? "; the register path (value >= 2) is REFUSED until the pre1 probe is read on the tablet" : "");
}

static void
preempt_probe(void)
{
	uint32_t w = 0, cntl, smmu_lo, smmu_hi, ns_lo, ns_hi, sec_lo, sec_hi, np_lo, np_hi, level, thr, gmem;

	(void)PE_parse_boot_argn("iceagx_preempt", &w, sizeof(w));
	if (w == 0) {
		return;
	}
	cntl = G(G8_CP_CONTEXT_SWITCH_CNTL);
	smmu_lo = G(G8_CP_CONTEXT_SWITCH_SMMU_INFO);
	smmu_hi = G(G8_CP_CONTEXT_SWITCH_SMMU_INFO + 1);
	ns_lo = G(G8_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR);
	ns_hi = G(G8_CP_CONTEXT_SWITCH_PRIV_NON_SECURE_RESTORE_ADDR + 1);
	sec_lo = G(G8_CP_CONTEXT_SWITCH_PRIV_SECURE_RESTORE_ADDR);
	sec_hi = G(G8_CP_CONTEXT_SWITCH_PRIV_SECURE_RESTORE_ADDR + 1);
	np_lo = G(G8_CP_CONTEXT_SWITCH_NON_PRIV_RESTORE_ADDR);
	np_hi = G(G8_CP_CONTEXT_SWITCH_NON_PRIV_RESTORE_ADDR + 1);
	level = G(G8_CP_CONTEXT_SWITCH_LEVEL_STATUS);
	thr = G(G8_CP_PREEMPT_THRESHOLD);
	aperture(PIPE_BR);
	gmem = G(G8_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE);
	aperture(PIPE_NONE);
	say("pre: iceagx_preempt=%u (read only, no ring 1 yet): CP_CONTEXT_SWITCH_CNTL %#x (STOP bit %u) SMMU_INFO %#x_%08x NON_SECURE %#x_%08x "
	    "SECURE %#x_%08x NON_PRIV %#x_%08x LEVEL_STATUS %#x PREEMPT_THRESHOLD %#x GMEM_SAVE_RESTORE %#x; INT mask has CP_SW (bit 8): %s\n",
	    w, cntl, cntl & 1, smmu_hi, smmu_lo, ns_hi, ns_lo, sec_hi, sec_lo, np_hi, np_lo, level, thr, gmem,
	    (G(G8_RBBM_INT_0_MASK) & (1u << 8)) ? "yes" : "no");
}

/* a6xx_flush + a8xx_idle: the ring to the core; wait until it has read it all and only the CX master is busy */
static bool
ring_run(const char *what)
{
	uint32_t rptr = ~0u, status = ~0u;

	to_memory(core_ring.va, RING_SIZE);
	say("core: %s (ring to %u)\n", what, ring_at);
	W_G(G8_CP_RB_WPTR, ring_at);
	for (int i = 0; i < 20000; i++) {
		sleep_us(100);
		rptr = G(G8_CP_RB_RPTR);
		status = G(G8_RBBM_STATUS);
		if (rptr == ring_at && !(status & ~1u)) {
			break;
		}
	}
	if (rptr == ring_at && !(status & ~1u) && !core_faulted(what)) {
		say("core: %s: done (rptr %u, status %#x)\n", what, rptr, status);
		return true;
	}
	say("core: %s: NOT DONE in 2 s\n", what);
	core_state(what);
	return false;
}

/*
 * Item 7: the metadata page is TrustZone's from the init image on. A TZ call left unfinished since then (scm_unfinished
 * moved) may still read it: the page is kept for good (counted and printed), never freed.
 */
static uint32_t zap_meta_kept;

static void
zap_meta_free(vm_offset_t meta, vm_size_t bytes, uint32_t unfinished0)
{
	if (scm_unfinished != unfinished0) {
		zap_meta_kept++;
		say("zap: metadata page %#llx (%lu bytes) kept: a TZ call was left unfinished and may still read it (%u kept)\n",
		    (uint64_t)kvtophys(meta), (unsigned long)bytes, zap_meta_kept);
		return;
	}
	kmem_free(kernel_map, meta, bytes);
}

/* adreno_zap_shader_load -> qcom_mdt_load + qcom_scm_pas_auth_and_reset (PAS 13), into gpu_microcode_mem */
static bool
zap_load(void)
{
	const uint32_t unfinished0 = scm_unfinished;
	const uint8_t *img;
	uint64_t size = 0, answer = ~0ull;
	uint32_t phoff = 0, phnum, hash = ~0u, min_addr = ~0u, max_addr = 0, meta_size;
	uint32_t ph[16][8];
	vm_offset_t meta = 0, window, region;
	/*
	 * Run ipad14 panicked in ml_io_unmap -> pmap_remove_range_options ("PTE write is unaligned"): gpu_microcode_mem
	 * 0x9959a000 (8 KB) is not on a 16 KB page, and the unmap got its own address and size. Now the whole 16 KB
	 * pages around it are mapped (unmappable, device memory) and unmapped; only the 8 KB region is written.
	 */
	const uint64_t win_pa = ZAP_PHYS & ~(uint64_t)PAGE_MASK;
	const vm_size_t win_size = (vm_size_t)round_page(ZAP_PHYS + ZAP_SIZE - win_pa);
	int32_t r;

	img = fw_image(ZAP_NAME, &size, NULL);
	if (img == NULL) {
		say("zap: fw/%s is neither in md1 nor linked into this kernel\n", ZAP_NAME);
		return false;
	}
	if (size < 52 || img[0] != 0x7f || img[1] != 'E' || img[2] != 'L' || img[3] != 'F' || img[4] != 1) {
		say("zap: not an ELF32 image\n");
		return false;
	}
	memcpy(&phoff, img + 28, 4);
	phnum = img[44] | (uint32_t)img[45] << 8;
	if (phnum == 0 || phnum > 16 || (uint64_t)phoff + 32ull * phnum > size) {
		say("zap: %u program headers at %#x: not usable\n", phnum, phoff);
		return false;
	}
	for (uint32_t i = 0; i < phnum; i++) {
		memcpy(ph[i], img + phoff + 32 * i, 32);  /* type offset vaddr paddr filesz memsz flags align */
		if ((ph[i][6] >> 24 & 7) == 2) {
			hash = i;
		} else if (ph[i][0] == 1 && ph[i][5] != 0) {
			min_addr = ph[i][3] < min_addr ? ph[i][3] : min_addr;
			max_addr = ph[i][3] + ph[i][5] > max_addr ? ph[i][3] + ph[i][5] : max_addr;
			if ((uint64_t)ph[i][1] + ph[i][4] > size || ph[i][4] > ph[i][5]) {
				say("zap: segment %u beyond the file\n", i);
				return false;
			}
		}
	}
	max_addr = (max_addr + 0xfff) & ~0xfffu;
	meta_size = 52 + 32 * phnum + (hash != ~0u ? ph[hash][4] : 0);
	say("zap: %llu bytes, %u headers, hash %d (%u bytes), span %#x..%#x -> %#llx (%#x)\n", size, phnum, (int)hash,
	    hash != ~0u ? ph[hash][4] : 0, min_addr, max_addr, ZAP_PHYS, ZAP_SIZE);
	if (hash == ~0u || min_addr == ~0u || max_addr - min_addr > ZAP_SIZE || meta_size > ZAP_META_MAX ||
	    (uint64_t)ph[hash][1] + ph[hash][4] > size) {
		say("zap: does not fit\n");
		return false;
	}
	const vm_size_t meta_bytes = (vm_size_t)round_page(meta_size);
	if (kmem_alloc(kernel_map, &meta, meta_bytes, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return false;
	}
	memcpy((void *)meta, img, 52 + 32 * phnum);
	memcpy((void *)(meta + 52 + 32 * phnum), img + ph[hash][1], ph[hash][4]);
	to_memory(meta, meta_bytes);
	r = scm3(1ull << 30 | 2ull << 24 | 2u << 8 | 1, 2 | 2 << 6, PAS_GPU, kvtophys(meta), 0, &answer);
	say("zap: TZ init image (13, metadata %#llx): returns %d, answer %#llx" SCM_STAT_FMT "\n", kvtophys(meta), r, answer,
	    SCM_STAT_ARGS);
	if (r != 0 || answer != 0) {
		zap_meta_free(meta, meta_bytes, unfinished0);
		return false;
	}
	r = scm3(1ull << 30 | 2ull << 24 | 2u << 8 | 2, 3, PAS_GPU, ZAP_PHYS, max_addr - min_addr, &answer);
	say("zap: TZ mem setup (%#llx, %#x): returns %d, answer %#llx" SCM_STAT_FMT "\n", ZAP_PHYS, max_addr - min_addr, r,
	    answer, SCM_STAT_ARGS);
	if (r != 0 || answer != 0) {
		zap_meta_free(meta, meta_bytes, unfinished0);
		return false;
	}
	window = ml_io_map_unmappable((vm_offset_t)win_pa, win_size, VM_WIMG_IO);  /* device type: no speculative reads of the neighbours */
	region = window + (vm_offset_t)(ZAP_PHYS - win_pa);
	if (window == 0) {
		zap_meta_free(meta, meta_bytes, unfinished0);
		return false;
	}
	for (uint32_t at = 0; at < ZAP_SIZE; at++) {
		*(volatile uint8_t *)(region + at) = 0;
	}
	for (uint32_t i = 0; i < phnum; i++) {
		if (i == hash || ph[i][0] != 1 || ph[i][5] == 0) {
			continue;
		}
		for (uint32_t at = 0; at < ph[i][4]; at++) {
			*(volatile uint8_t *)(region + (ph[i][3] - min_addr) + at) = img[ph[i][1] + at];
		}
	}
	settle();
	ml_io_unmap(window, win_size);
	r = scm(1ull << 30 | 2ull << 24 | 2u << 8 | 5, 1, PAS_GPU, &answer);
	say("zap: TZ auth and reset: returns %d, answer %#llx" SCM_STAT_FMT "\n", r, answer, SCM_STAT_ARGS);
	zap_meta_free(meta, meta_bytes, unfinished0);
	if (r != 0 || answer != 0) {
		return false;
	}
	zap_loaded = true;
	say("TRUSTZONE RUNS THE ZAP SHADER\n");
	return true;
}

/* ---- stage 5: CP protection, clock gating, the completion interrupt, an indirect buffer, per-page TLB invalidation */

static uint32_t stage5;

/* catalog/adreno_kaanapali.h kaanapali_protect_regs (msm.a8xx_legacy_protect=0, Linux's default: the SoC table) */
static const uint32_t protect[] = {
	0x0e6c0008,	/* RDONLY(0x00008, 0x039b) */
	0x022c03b4,	/* RDONLY(0x003b4, 0x008b) */
	0x80000440,	/* NORDWR(0x00440, 0x0000) */
	0x80580449,	/* NORDWR(0x00449, 0x0016) */
	0x0140058f,	/* RDONLY(0x0058f, 0x0050) */
	0x845c05e8,	/* NORDWR(0x005e8, 0x0117) */
	0x0014074a,	/* RDONLY(0x0074a, 0x0005) */
	0x80280775,	/* NORDWR(0x00775, 0x000a) */
	0x00000789,	/* RDONLY(0x00789, 0x0000) */
	0x80a40800,	/* NORDWR(0x00800, 0x0029) */
	0x82640837,	/* NORDWR(0x00837, 0x0099) */
	0x031408eb,	/* RDONLY(0x008eb, 0x00c5) */
	0x830c08ec,	/* NORDWR(0x008ec, 0x00c3) */
	0x894009b1,	/* NORDWR(0x009b1, 0x0250) */
	0x80200c07,	/* NORDWR(0x00c07, 0x0008) */
	0x00040ce0,	/* RDONLY(0x00ce0, 0x0001) */
	0x00000df0,	/* RDONLY(0x00df0, 0x0000) */
	0x80000df1,	/* NORDWR(0x00df1, 0x0000) */
	0x80000e01,	/* NORDWR(0x00e01, 0x0000) */
	0x80700e03,	/* NORDWR(0x00e03, 0x001c) */
	0x837c0e40,	/* NORDWR(0x00e40, 0x00df) */
	0x83143c00,	/* NORDWR(0x03c00, 0x00c5) */
	0xfffc3d00,	/* NORDWR(0x03d00, 0x1fff) */
	0x803c8600,	/* NORDWR(0x08600, 0x000f) */
	0x803c8700,	/* NORDWR(0x08700, 0x000f) */
	0x82fc8740,	/* NORDWR(0x08740, 0x00bf) */
	0x803c8e00,	/* NORDWR(0x08e00, 0x000f) */
	0x83108e3b,	/* NORDWR(0x08e3b, 0x00c4) */
	0x00008f00,	/* RDONLY(0x08f00, 0x0000) */
	0x80088f01,	/* NORDWR(0x08f01, 0x0002) */
	0x867c8f20,	/* NORDWR(0x08f20, 0x019f) */
	0x81bc9600,	/* NORDWR(0x09600, 0x006f) */
	0x803c9680,	/* NORDWR(0x09680, 0x000f) */
	0x803c9740,	/* NORDWR(0x09740, 0x000f) */
	0x823c9770,	/* NORDWR(0x09770, 0x008f) */
	0x0b94981a,	/* RDONLY(0x0981a, 0x02e5) */
	0x80bc9e00,	/* NORDWR(0x09e00, 0x002f) */
	0x82bc9e50,	/* NORDWR(0x09e50, 0x00af) */
	0x837c9f20,	/* NORDWR(0x09f20, 0x00df) */
	0x803ca600,	/* NORDWR(0x0a600, 0x000f) */
	0x873ca630,	/* NORDWR(0x0a630, 0x01cf) */
	0x8000a82e,	/* NORDWR(0x0a82e, 0x0000) */
	0x8000ae00,	/* NORDWR(0x0ae00, 0x0000) */
	0x8010ae02,	/* NORDWR(0x0ae02, 0x0004) */
	0x8018ae08,	/* NORDWR(0x0ae08, 0x0006) */
	0x813cae10,	/* NORDWR(0x0ae10, 0x004f) */
	0x8064ae66,	/* NORDWR(0x0ae66, 0x0019) */
	0x00bcaed0,	/* RDONLY(0x0aed0, 0x002f) */
	0x89fcaf00,	/* NORDWR(0x0af00, 0x027f) */
	0x807cb600,	/* NORDWR(0x0b600, 0x001f) */
	0x8ffcd200,	/* NORDWR(0x0d200, 0x03ff) */
	0xfffcdc00,	/* NORDWR(0x0dc00, 0x1fff) */
	0x80fd8400,	/* NORDWR(0x18400, 0x003f) */
	0x04fd8440,	/* RDONLY(0x18440, 0x013f) */
	0xfffd8580,	/* NORDWR(0x18580, 0x1fff) */
	0xfffdb400,	/* NORDWR(0x1b400, 0x1fff) */
	0x91ddf400,	/* NORDWR(0x1f400, 0x0477) */
	0x8cbdf930,	/* NORDWR(0x1f930, 0x032f) */
	0xfffdfd80,	/* NORDWR(0x1fd80, 0x1fff) */
	0x81fe7800,	/* NORDWR(0x27800, 0x007f) */
	0x00067880,	/* RDONLY(0x27880, 0x0001) */
	0x8df67882,	/* NORDWR(0x27882, 0x037d) */
	0x80027c06,	/* NORDWR(0x27c06, 0x0000) */
};
#define PROTECTS                (sizeof(protect) / sizeof(protect[0]))

/* a8xx_set_cp_protect: PROT_EN | FAULT_ON_VIOL_EN | LAST_SPAN_INF_RANGE | HALT_SQE_RANGE, BR and BV; the table; last span */
static void
cp_protect(void)
{
	const uint32_t cntl = 1u << 0 | 1u << 1 | 1u << 3 | 0xffffu << 16;

	aperture(PIPE_BR);
	W_G(G8_CP_PROTECT_CNTL_PIPE, cntl);
	aperture(PIPE_BV);
	W_G(G8_CP_PROTECT_CNTL_PIPE, cntl);
	aperture(PIPE_NONE);
	for (unsigned i = 0; i < PROTECTS; i++) {
		W_GR(G8_CP_PROTECT_GLOBAL(i), "CP_PROTECT_GLOBAL", protect[i]);
	}
	aperture(PIPE_BR);
	W_GR(G8_CP_PROTECT_PIPE(15), "CP_PROTECT_PIPE(15)", protect[PROTECTS - 1]);
	aperture(PIPE_BV);
	W_GR(G8_CP_PROTECT_PIPE(15), "CP_PROTECT_PIPE(15)", protect[PROTECTS - 1]);
	aperture(PIPE_NONE);
	say("core: CP protection on: %u ranges, last span from %#x\n", (unsigned)PROTECTS, protect[PROTECTS - 1] & 0x3ffff);
}

/* a8xx_set_hwcg(true); the a840 catalog entry sets no gmu_cgc_mode (0) */
static bool
hw_clock_gating(void)
{
	W_G(G8_GPU_GMU_AO_GMU_CGC_MODE_CNTL, 0);
	W_G(G8_GPU_GMU_AO_GMU_CGC_DELAY_CNTL, 0x110111);
	W_G(G8_GPU_GMU_AO_GMU_CGC_HYST_CNTL, 0x55555);
	W_G(G8_RBBM_CLOCK_CNTL_GLOBAL, 1);
	W_G(G8_RBBM_CGC_GLOBAL_LOAD_CMD, 1);
	W_G(G8_RBBM_CGC_P2S_TRIG_CMD, 1);
	if (!wait_bits(gpu + 4UL * G8_RBBM_CGC_P2S_STATUS, 1, 1, 1000)) {
		say("core: clock gating: P2S TXDONE not seen (status %#x): gating left as it is\n", G(G8_RBBM_CGC_P2S_STATUS));
		return false;
	}
	W_G(G8_RBBM_CLOCK_CNTL_GLOBAL, 0);
	say("core: hardware clock gating on\n");
	return true;
}

/*
 * The completion interrupt: kaanapali.dtsi gpu@3d00000 interrupts <GIC_SPI 300 IRQ_TYPE_LEVEL_HIGH> = INTID 332. The
 * handler (interrupt context: no log, no lock) reads RBBM_INT_0_STATUS, writes it to RBBM_INT_CLEAR_CMD (a6xx_irq) and
 * counts; after 8 it masks the SPI (a stuck level line). Its register writes are listed after the test.
 */
#define GPU_INTID               (32u + 300u)
#define INT_RB_DONE_TS          (1u << 17)
#define INT_CACHE_FLUSH_TS      (1u << 20)
#define INT_HANG_DETECT         (1u << 23)      /* kit2 g-gpu D1: RBBM_HANG_DETECT (a6xx.xml), what HANG_INT_CNTL arms */
#define EV7_IRQ                 (1u << 31)

/*
 * kit2 g-gpu D1 (the hang restart, below submit_ex): icegpu_restart=0 off, default on (sheng installs its restart).
 * STAB: icegpu_restart=2 the restart as a CX power cycle (restart_cycle); =1 is unchanged.
 * PEER1 1.3: =3 is =2 plus culprit containment (gspace.lost; the block at the header of this file).
 */
static uint32_t restart_arg = 1;
static uint32_t rpfault_arg = 1;        /* KBT: icegpu_rpfault (gpu_restart): no replay after an SMMU context fault */
/*
 * STAB (B-S1): icegpu_restart=2 power-cycles the GPU (restart_cycle). While CX is down (cyc_busy) nothing may touch a GPU,
 * GMU or SMMU register: B-S8, linux d255291c (a read after suspend began gave a NoC error and an async SError). The readers
 * outside icegpu_submit_lock (the client's tick clock, DCVS, the hang watch, RedwoodGPU's report) enter with gate_in, and the
 * cycle waits for them to leave. cyc_gen counts the finished cycles (DCVS re-arms its counter on a change).
 */
static volatile uint32_t cyc_busy, cyc_readers, cyc_gen, cyc_collapsed, cyc_not_collapsed;

static bool
gate_in(void)
{
	__atomic_add_fetch(&cyc_readers, 1, __ATOMIC_SEQ_CST);
	if (__atomic_load_n(&cyc_busy, __ATOMIC_SEQ_CST) == 0) {
		return true;
	}
	__atomic_sub_fetch(&cyc_readers, 1, __ATOMIC_SEQ_CST);
	return false;
}

static void
gate_out(void)
{
	__atomic_sub_fetch(&cyc_readers, 1, __ATOMIC_SEQ_CST);
}
static volatile uint32_t hang_irqs;     /* RBBM_HANG_DETECT seen by the interrupt (the service thread's watch takes it) */
static volatile bool hang_masked;       /* ... and masked by it until the watch or a restart arms it again */
static int persist_event;               /* (defined with the persistent service below; its thread runs the watch) */
/* IRQA (icegpu_dcvs_park=1, the DCVS block below): DCVS's 16 ms tick parked while the GPU is idle; a submission kicks it */
static volatile uint32_t dcvs_parked;
/* P123-108: a kick the persistent thread has not answered: it finds this before it sleeps, so one that comes while it votes is not lost */
static volatile uint32_t dcvs_pend;
static uint64_t dcvs_kick_at;
static uint32_t dcvs_kicks;

static void
dcvs_kick(void)
{
	/* (P123-108: the caller's fence number is out before the flag is read; dcvs_park_check sets the flag, then reads the number) */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (__atomic_load_n(&dcvs_parked, __ATOMIC_RELAXED) != 0 && __atomic_exchange_n(&dcvs_parked, 0, __ATOMIC_ACQ_REL) != 0) {
		dcvs_kick_at = mach_absolute_time();
		dcvs_kicks++;
		__atomic_store_n(&dcvs_pend, 1, __ATOMIC_RELEASE);
		thread_wakeup((event_t)&persist_event);
	}
}

extern kern_return_t gic_v3_spi_attach(uint32_t intid, bool edge, void (*handler)(void *context, uint32_t intid), void *context);
extern void gic_v3_spi_mask(uint32_t intid);
extern void gic_v3_spi_detach(uint32_t intid);

static volatile uint32_t irq_count, irq_status, irq_masked, irq_zero;
/*
 * S10G-G irqdone (14 Dec 2026), boot-arg iceagx_irqdone (built in =1, =0 off; irq_on reads it): the completion interrupt is trusted
 * longer and the fence waiters re-check on a shorter slice. Empty-status interrupts (the line asserted with RBBM_INT_0_STATUS 0, a
 * stuck level) mask the line after irqd_zero_max in a row instead of 8 (UniXNU-pudding pandora_gpu_wait / gpu IRQ: 64 empty IRQs
 * turn the IRQ off and the waiters fall back to their delay poll, BSD-2-Clause-Patent, credit; our line is GIC SPI 300 and our
 * completion event is the CP timestamp pair INT_RB_DONE_TS | INT_CACHE_FLUSH_TS, both unchanged); hakios_iceland_gpu_wait sleeps
 * irqd_slice_ms (2) instead of 10 and counts irqd_missed: a fence found back at a slice timeout while the line is on, i.e. the
 * interrupt did not wake the waiter. irqd_empty_off: the line was masked by the empty-status rule. Reads only.
 */
static uint32_t irqd_zero_max = 8, irqd_slice_ms = 10, irqd_missed, irqd_empty_off;
static bool irq_attached;
static uint32_t stage6;
static int fence_event;                 /* stage 6: fence waiters sleep on its address, the interrupt wakes them */
static volatile bool core_live;         /* the core runs (SQE on, GBIF open): what a panic's loader_return halts */
static volatile uint32_t *fence_view;   /* uncached view of the scratch page (stage 6) */

/*
 * The GPU's own time, for RedwoodGPU's "the GPU worked N us on each of M" (redwood_gpu_worked): each submission's time
 * runs from when it was handed over, or when the one before it finished if that was later, to the interrupt that sees its
 * fence. An estimate from the CPU's side (no CP timestamps: an always-on counter read by the CP is not in this kit yet),
 * good enough to tell the GPU's share of a frame from the CPU's.
 */
#define GT_SLOTS                64
static uint64_t gt_sub[GT_SLOTS];       /* mach time of each fence's submission, by fence % GT_SLOTS */
static uint64_t gt_back[GT_SLOTS];      /* ... and of its end, as gt_account saw it (P123-flipwait) */
static uint32_t gt_done;                /* the last fence accounted */
static uint64_t gt_last_end, gt_busy;   /* mach time */
static uint32_t gt_count, gt_by[7];
/* 31hk1 / 31hk2 (gpurot): the fence of the last rotated blit, and when the interrupt saw it done (mach time; 0: not yet) */
static volatile uint32_t rot_watch;
static volatile uint64_t rot_end_abs;
static LCK_GRP_DECLARE(icegpu_gt_group, "iceland-gpu-time");
static LCK_SPIN_DECLARE(gt_lock, &icegpu_gt_group);     /* (taken with interrupts off: the handler and the reader) */
/* FT1 (osfmk/arm64/hakios_frametime.c, iceft=1; returns at once without it): each fence as gt_account times it */
extern void hakios_ft_gpu(uint32_t fence, uint64_t sub, uint64_t start, uint64_t end);

/*
 * KFP (6 Dec), the shared status line: the 64 bytes at the start of the one page every GPU connection may map read-only
 * (AGXAccelerator.cpp agx_stat_page, memory type 'STAT', Query flag 32), so that "is this fence back" and "did the GPU
 * restart" cost a client no system call. The method is sheng's GPU driver's (UniXNU/Adreno740 a8a41de, MIT:
 * NativeAdrenoABI.h:210-232 the record, NativeAdrenoPublish.cpp:319-343 publishSharedStatus: a sequence word, odd while a
 * writer is inside); the record is NativeMetal's wire (b17c4b7 backend-xnu-adreno abi.rs:293-305), re-typed. Every value
 * is this kit's own: `submitted` the last fence issued (last_fence), `global_retired` and ring 0 the fence word the A840's
 * CP wrote back (one ring, no preemption: ring 1 stays 0), `fault_epoch` / `suspends` the restart counts GetStatus answers
 * (hakios_iceland_gpu_agx_status), `recovery_epoch` faults+suspends (GAIN10A item4: it moves exactly when either
 * GetStatus count moves, as Adreno740's recovery_epoch moves on a restart; NM caches it beside the other two).
 * Flags: 2 (poisoned) while the API is down, else 1 (fences retire by
 * interrupt) while GIC SPI 300 is attached and not masked -- a client believes "not back yet" from the page only with 1.
 * Writers: the completion interrupt, submit_ex, a wait that saw its fence, the service thread's watch (an interrupt
 * lost), a restart's end, the API's open and close; all under gt_lock with interrupts off. Nothing is written before
 * AGXAccelerator hands the line over (agx-statuspage off: never, GAIN10A item4).
 */
struct ice_stat_line {
	uint32_t magic, version, seq, flags, submitted, global_retired, ring_retired[2], fault_epoch, suspends, recovery_epoch;
	uint32_t reserved[5];
};
_Static_assert(sizeof(struct ice_stat_line) == 64, "NativeAdrenoSharedStatus");
static volatile struct ice_stat_line *stat_line;
static void stat_write(void);           /* with gt_lock held, interrupts off (defined below the restart's counts) */
static void stat_publish(void);         /* thread context: takes gt_lock */
static void stat_touch(void);           /* thread context: publishes only when the line is behind the fence word */

/*
 * INST21P3 P3-1, boot-arg iceagx_aots (code default 0, not built in): the CP's always-on counter stamps every submission, so
 * a job's GPU time is measured by the GPU's own clock and not estimated from the CPU's side (gt_account below keeps its
 * estimate; the two are printed side by side). Method: UniXNU/Adreno740 90ba1e3 / 68fcf46 (+ 88b83dd, e8bee0e; MIT, credit;
 * written here, nothing copied): CP_REG_TO_MEM of CP_ALWAYS_ON_COUNTER (64 bit) into a 16-byte slot of the fence page,
 * the start half before the job's IBs, the end half after them, the slot chosen by fence % GT_SLOTS; the job timeline
 * (16384 jobs, allocated at api_open) keeps the stamps with the fence and the space, read when the fence is accounted.
 * Values from our own sources: CP_REG_TO_MEM opcode 0x3e, its REG / CNT / 64B fields (REG 0..17, CNT 18..29, 64B bit 30) from
 * the owner's Linux tree (registers/adreno/adreno_pm4.xml CP_REG_TO_MEM) and CNT 2 + 64B as a6xx_gpu.c get_stats_counter
 * sends it; the A8XX counter register G8_CP_ALWAYS_ON_COUNTER 0x08e7 (hakios_gen8_regs.h, a6xx.xml A8XX-); the counter runs
 * at the GMU's always-on rate, 19.2 MHz (measured by gmu_up's "power: up" line). The slots stand at scratch +0x800..+0xbff
 * (free: the page uses +0, +0x40, +0x100, +0x108, +0x1000, +0x1010 and +0x2000).
 * iceagx_aots=1: the two stamps (the end stamp is the CP's, taken when it reaches it after the IBs). =2: a CP_WAIT_FOR_IDLE
 * before the end stamp, so the end is the GPU's idle and not the CP's read (one more dword; the CP waits for the pipe before
 * it takes the next packet). The ring room grows by 8 (9) dwords a submission. Lines: "iceagx_aots: <0|1|2>: ..." once at
 * api_open; with the word on, every 10 s in which jobs ran "iceagx_aots: 10 s: ..." (jobs, per-job mean / max ms, the stamped
 * total against the CPU estimate for the same jobs; iceft's "gpu busy" is the CPU estimate over all jobs, so its ratio is the
 * comparison). The per-job time is NOT fed into hakios_ft_gpu / DCVS: iceft keeps its estimate so the two can be compared.
 */
#define CP_REG_TO_MEM_OP        0x3eu
#define AOTS_SLOT_OFF           0x800u
#define AOTS_RING               16384u
struct aots_job {
	uint64_t start, end;            /* always-on counter ticks (19.2 MHz); 0: no stamp */
	uint32_t fence, space;
	uint32_t cpu_us;                /* gt_account's estimate of the same job (0: none) */
	uint32_t flags;                 /* bit 0: both stamps read and end >= start */
};
static int aots_state;                  /* 0 off, 1 stamps, 2 stamps + idle wait (set once, in api_open) */
static struct aots_job *aots_ring;
static uint32_t aots_head, aots_space[GT_SLOTS];
static uint64_t aots_next, aots_w_ticks, aots_w_max, aots_w_cpu_ns;
static uint32_t aots_w_n, aots_w_missing, aots_w_bad;

static inline uint32_t
aots_dwords(void)
{
	return aots_state > 0 ? (aots_state == 2 ? 9u : 8u) : 0u;
}

/* submit_ex (icegpu_submit_lock held): the slot cleared, its space kept */
static void
aots_arm(uint32_t fence, uint32_t id)
{
	volatile uint32_t *v = fence_view + (AOTS_SLOT_OFF + (fence % GT_SLOTS) * 16) / 4;

	v[0] = v[1] = v[2] = v[3] = 0;
	aots_space[fence % GT_SLOTS] = id;
}

/* submit_ex: CP_REG_TO_MEM of the always-on counter into this fence's slot, the start half or the end half */
static void
aots_stamp(uint32_t fence, bool end)
{
	uint64_t to = SCRATCH_IOVA + AOTS_SLOT_OFF + (fence % GT_SLOTS) * 16 + (end ? 8 : 0);

	ring_pkt7(CP_REG_TO_MEM_OP, 3);
	ring(G8_CP_ALWAYS_ON_COUNTER | 2u << 18 | 1u << 30);
	ring((uint32_t)to);
	ring((uint32_t)(to >> 32));
}

/* gt_account (gt_lock held, interrupts off): FENCE is back; read its stamps, record the job, count it in the window */
static void
aots_note(uint32_t fence, uint64_t cpu_ns)
{
	volatile uint32_t *v = fence_view + (AOTS_SLOT_OFF + (fence % GT_SLOTS) * 16) / 4;
	uint64_t s = (uint64_t)v[1] << 32 | v[0], e = (uint64_t)v[3] << 32 | v[2];
	bool good = s != 0 && e != 0 && e >= s;

	if (aots_ring != NULL) {
		struct aots_job *j = &aots_ring[aots_head % AOTS_RING];

		j->start = s;
		j->end = e;
		j->fence = fence;
		j->space = aots_space[fence % GT_SLOTS];
		j->cpu_us = (uint32_t)(cpu_ns / 1000);
		j->flags = good ? 1u : 0u;
		aots_head++;
	}
	if (good) {
		aots_w_n++;
		aots_w_ticks += e - s;
		aots_w_max = e - s > aots_w_max ? e - s : aots_w_max;
		aots_w_cpu_ns += cpu_ns;
	} else if (s == 0 || e == 0) {
		aots_w_missing++;
	} else {
		aots_w_bad++;
	}
}

/* api_open (thread context, before the API is up) */
static void
aots_init(void)
{
	uint32_t v = 0;

	(void)PE_parse_boot_argn("iceagx_aots", &v, sizeof(v));
	aots_state = v == 1 || v == 2 ? (int)v : 0;
	if (aots_state > 0 && aots_ring == NULL) {
		aots_ring = kalloc_data(AOTS_RING * sizeof(*aots_ring), Z_WAITOK | Z_ZERO);
	}
	printf("iceagx_aots: %d: %s (job timeline %s)\n", aots_state, aots_state == 0 ? "no CP always-on counter stamps, GPU time is "
	    "the CPU-side estimate" : aots_state == 1 ? "CP always-on counter stamped before and after every submission's IBs" :
	    "CP always-on counter stamped before the IBs and after a CP_WAIT_FOR_IDLE following them",
	    aots_state == 0 ? "off" : aots_ring != NULL ? "16384 jobs" : "NOT allocated: counts only");
}

/* with gt_lock held */
static void
gt_account(uint64_t now)
{
	volatile uint32_t *view = fence_view;
	uint32_t word;

	if (view == NULL || gt_done == 0) {
		return;
	}
	word = view[FENCE_OFF / 4];
	if ((int32_t)(word - gt_done) <= 0) {
		return;
	}
	if (word - gt_done > GT_SLOTS) {
		gt_done = word - GT_SLOTS;      /* (older ones written over: not timed) */
	}
	while (gt_done != word) {
		uint64_t start = gt_sub[++gt_done % GT_SLOTS], ns;
		unsigned by = 0;
		static const uint32_t under_us[6] = { 100, 250, 500, 1000, 2000, 4000 };

		gt_back[gt_done % GT_SLOTS] = now;
		if (gt_done == rot_watch) {
			rot_end_abs = now;      /* (gpurot: its blit's completion as the interrupt saw it) */
		}
		start = start > gt_last_end ? start : gt_last_end;
		if (start == 0 || start > now) {
			if (aots_state > 0) {
				aots_note(gt_done, 0);  /* P3-1 */
			}
			continue;
		}
		hakios_ft_gpu(gt_done, gt_sub[gt_done % GT_SLOTS], start, now);       /* FT1 */
		absolutetime_to_nanoseconds(now - start, &ns);
		if (aots_state > 0) {
			aots_note(gt_done, ns); /* P3-1 */
		}
		while (by < 6 && ns / 1000 >= under_us[by]) {
			by++;
		}
		gt_by[by]++;
		gt_busy += now - start;
		gt_count++;
		gt_last_end = now;
	}
}

/*
 * P2 (01 Dec), the display's fence watch (NativeLegacyDisplay, boot-arg icep2=1; nothing is ever armed without it). The display
 * names the fence its next flip waits for (hakios_iceland_gpu_fence_watch: the swap's own fence, the last one submitted when
 * WindowServer's swap came) and this completion interrupt calls the display's callback once when the fence word reaches it
 * (interrupt context: one IOInterruptEventSource signal, as the vblank's vb_irq does), so the flip is made from the GPU's
 * completion instead of the next 100-200 us poll. The display keeps a slower poll as the backstop (an interrupt lost, the
 * line masked after a stuck level, or no interrupt at all: the watch is then refused and the display polls as before).
 * Read only on the GPU: the fence word the waiters already read, no register write.
 */
static void (*volatile p2_cb)(void *);
static void *volatile p2_ctx;
static volatile uint32_t p2_target, p2_armed, p2_fired;

/* NativeLegacyDisplay's start (thread context, once; NULL at its stop) */
void hakios_iceland_gpu_fence_watch_start(void (*cb)(void *), void *ctx);
void
hakios_iceland_gpu_fence_watch_start(void (*cb)(void *), void *ctx)
{
	__atomic_store_n(&p2_armed, 0, __ATOMIC_SEQ_CST);
	if (cb == NULL) {
		p2_cb = NULL;
		__atomic_thread_fence(__ATOMIC_SEQ_CST);
		p2_ctx = NULL;
		return;
	}
	p2_ctx = ctx;
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	p2_cb = cb;
}

/* the display's work loop: true when the interrupt will call back once the fence word reaches TARGET, false: poll */
bool hakios_iceland_gpu_fence_watch(uint32_t target);
bool
hakios_iceland_gpu_fence_watch(uint32_t target)
{
	if (p2_cb == NULL || !irq_attached || irq_masked || !stage6 || fence_view == NULL) {
		__atomic_store_n(&p2_armed, 0, __ATOMIC_SEQ_CST);
		return false;
	}
	p2_target = target;
	__atomic_store_n(&p2_armed, 1, __ATOMIC_SEQ_CST);
	return true;
}

void hakios_iceland_gpu_fence_unwatch(void);
void
hakios_iceland_gpu_fence_unwatch(void)
{
	__atomic_store_n(&p2_armed, 0, __ATOMIC_SEQ_CST);
}

/*
 * P2: the one kernel entry for producers that know which surface a GPU job writes (orchestrator / NMPLAN: our Turnip path
 * and a later native driver's Method 19 both feed it). The fact it follows: UniXNU/Adreno740 a5304de (M4.6 OPT-E1,
 * BSD-2-Clause-Patent; facts only, no code): at submit each GPU-written mapping of the job's OBS-3 write manifest (Method 19)
 * is kept as a physical page signature (first / mid / last 4 KiB page) with the job's fence, and the scanout asks for the
 * highest pending fence that may write its surface, any job without a complete manifest counting as a writer. Here: the
 * newest fence each signature was written by, 32 signatures, oldest replaced. GAIN10A item1 (9 Dec): AGXAccelerator
 * manifest submits (agx-manifest=1, methods 19/21) feed it at queue time (recordWrites); Turnip legacy submits still do
 * not, so they count as writers of everything. The display (icep2=1) only reads it at each flip and counts hits
 * and hits whose fence was not back, and never lowers its wait from it: the swap's own fence (every job submitted before the
 * swap) stays the wait until every submission is covered by a manifest (but for a test: P123-flipwait below, icefence_own=2).
 */
#define P2_SURFACES             32
static struct {
	uint64_t first, mid, last;
	uint32_t fence, used;
} p2_surf[P2_SURFACES];
static uint32_t p2_surf_next, p2_surf_writes;
static LCK_SPIN_DECLARE(p2_surf_lock, &icegpu_gt_group);

/*
 * P123-88-0 (22 Dec 2026), iceubwc_look=1 (on the line of that one RAM boot, never built in; without it every call returns at once): two questions before
 * compressed pictures are built on the table above and on the write hold below. Is a shown surface found in the table by its first page? Does a GPU job ever
 * write the picture that is on the screen? Counted only, kern.iceubwc_look; leaves together with hakios_iceland_dpu.c's ub_look().
 */
enum { UB0_FIRST, UB0_FOUND, UB0_PUSHED, UB0_NEVER, UB0_SHOWN, UB0_WAITING, UB0_LEFT, UB0_NOLIST, UB0_COUNTS };
static struct {
	uint64_t pa;                    /* a surface the display was given: its first page */
	uint32_t writes, flips;         /* GPU jobs that wrote it since, and its flips */
} ub0_known[8];
static uint32_t ub0_word = 2, ub0_next, ub0_n[UB0_COUNTS];     /* ub0_word: 2 = not read yet */

static bool
ub0_on(void)
{
	if (ub0_word == 2) {
		uint32_t w = 0;

		(void)PE_parse_boot_argn("iceubwc_look", &w, sizeof(w));
		ub0_word = w == 1;
	}
	return ub0_word == 1;
}

/* with p2_surf_lock: its place among the known ones, 8: none */
static uint32_t
ub0_at(uint64_t pa)
{
	uint32_t i = 0;

	while (i < 8 && ub0_known[i].pa != pa) {
		i++;
	}
	return i;
}

/* the panel took a surface whose first page is PA into a slot */
void agx_ub0_slot(uint64_t pa);
void
agx_ub0_slot(uint64_t pa)
{
	if (!ub0_on() || pa == 0) {
		return;
	}
	lck_spin_lock(&p2_surf_lock);
	uint32_t i = ub0_at(pa);

	i = i < 8 ? i : ub0_next++ & 7;
	ub0_known[i].pa = pa;
	ub0_known[i].writes = ub0_known[i].flips = 0;
	lck_spin_unlock(&p2_surf_lock);
}

/* it is flipped: its first time counts apart; then found in the table, pushed out of it (written since we know it), or never written by a job we saw */
void agx_ub0_flip(uint64_t pa);
void
agx_ub0_flip(uint64_t pa)
{
	bool found = false;

	if (!ub0_on() || pa == 0) {
		return;
	}
	lck_spin_lock(&p2_surf_lock);
	for (uint32_t i = 0; i < P2_SURFACES && !found; i++) {
		found = p2_surf[i].used && p2_surf[i].first == pa;
	}
	const uint32_t k = ub0_at(pa);
	const bool first = k < 8 && ub0_known[k].flips++ == 0;

	ub0_n[first ? UB0_FIRST : found ? UB0_FOUND : k < 8 && ub0_known[k].writes != 0 ? UB0_PUSHED : UB0_NEVER]++;
	lck_spin_unlock(&p2_surf_lock);
}

/* a manifest job of the render server without a complete list (AGXAccelerator.cpp scanoutWait) */
void agx_ub0_nolist(void);
void
agx_ub0_nolist(void)
{
	if (ub0_on()) {
		__atomic_add_fetch(&ub0_n[UB0_NOLIST], 1, __ATOMIC_RELAXED);
	}
}

static int
sysctl_iceubwc_look SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const uint32_t *c = ub0_n;
	char text[192];
	const int n = scnprintf(text, sizeof(text), "%sflips %u first %u found %u pushed %u never %u; writes into shown %u waiting %u left %u; jobs without list %u",
	    ub0_on() ? "" : "off: ", c[UB0_FIRST] + c[UB0_FOUND] + c[UB0_PUSHED] + c[UB0_NEVER], c[UB0_FIRST], c[UB0_FOUND], c[UB0_PUSHED], c[UB0_NEVER],
	    c[UB0_SHOWN], c[UB0_WAITING], c[UB0_LEFT], c[UB0_NOLIST]);

	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, iceubwc_look, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_iceubwc_look, "A",
    "P123-88-0 (iceubwc_look=1): shown surfaces in the GPU's write table, writes into shown pictures");

/* a producer (thread context): FENCE writes the surface whose pages start at FIRST_PA (MID_PA / LAST_PA: 0 = not given) */
void agx_surface_wrote(uint64_t first_pa, uint64_t mid_pa, uint64_t last_pa, uint32_t fence);
void
agx_surface_wrote(uint64_t first_pa, uint64_t mid_pa, uint64_t last_pa, uint32_t fence)
{
	uint32_t i, at = P2_SURFACES;

	if (first_pa == 0 || fence == 0) {
		return;
	}
	lck_spin_lock(&p2_surf_lock);
	for (i = 0; i < P2_SURFACES; i++) {
		if (p2_surf[i].used && p2_surf[i].first == first_pa) {
			at = i;
			break;
		}
	}
	if (at == P2_SURFACES) {
		at = p2_surf_next++ % P2_SURFACES;
	} else if ((int32_t)(fence - p2_surf[at].fence) < 0) {
		fence = p2_surf[at].fence;      /* (an older job's report after a newer one: the newest stays) */
	}
	p2_surf[at].first = first_pa;
	p2_surf[at].mid = mid_pa;
	p2_surf[at].last = last_pa;
	p2_surf[at].fence = fence;
	p2_surf[at].used = 1;
	p2_surf_writes++;
	if (ub0_word == 1 && (i = ub0_at(first_pa)) < 8) {
		ub0_known[i].writes++;          /* P123-88-0 */
	}
	lck_spin_unlock(&p2_surf_lock);
}

/* the display (thread context): the newest fence recorded as writing the surface at FIRST_PA; false: none recorded */
bool agx_surface_fence(uint64_t first_pa, uint32_t *fence);
bool
agx_surface_fence(uint64_t first_pa, uint32_t *fence)
{
	bool found = false;
	uint32_t i;

	if (first_pa == 0 || fence == NULL || p2_surf_writes == 0) {
		return false;
	}
	lck_spin_lock(&p2_surf_lock);
	for (i = 0; i < P2_SURFACES; i++) {
		if (p2_surf[i].used && p2_surf[i].first == first_pa) {
			*fence = p2_surf[i].fence;
			found = true;
			break;
		}
	}
	lck_spin_unlock(&p2_surf_lock);
	return found;
}

/*
 * P123-flipwait (23 Dec 2026): a picture is flipped once its swap's own fence is back: the last job that anybody had sent when the swap came. The jobs
 * end in the order they were sent, so the picture's own job may be done long before that one. How often that happens is only COUNTED here (kern.iceflip,
 * read only; ask for it by name); icefence_own=2 on a line, a test, makes the display act on it (NativeLegacyDisplay.cpp gpuWrote).
 * "Can have drawn it": the newest job whose complete manifest names the surface (agx_surface_wrote), and every later one, up to the swap's own fence,
 * that has not told all it writes (agx_fence_told: a complete manifest, just recorded). A job of the kernel's, of a program without manifests, or one
 * that is only being recorded has told nothing, so it counts as one that draws.
 * Method: UniXNU Adreno740 a5304de (the P2 table above) and zhangxucheng018/UniXNU-iceland ed9dc17c91, dp/NativeLegacyDisplay.cpp gpuWrote
 * (BSD-2-Clause-Patent): only jobs that wrote the surface are waited for. Nothing of either is copied.
 */
static uint32_t fj_told[GT_SLOTS];      /* the fence whose job told all its writes, by fence % GT_SLOTS */
static struct {
	uint32_t flips, unknown, waits, others, late, untimed, most_us;
	uint64_t waits_us, others_us;
} fj;

/* a producer (thread context), after agx_surface_wrote for every surface that FENCE's job writes */
void agx_fence_told(uint32_t fence);
void
agx_fence_told(uint32_t fence)
{
	__atomic_store_n(&fj_told[fence % GT_SLOTS], fence, __ATOMIC_RELEASE);
}

/* the display (its work loop), once a flip: the last fence that can have drawn the surface at FIRST_PA; OWN when that is not known */
uint32_t agx_flip_need(uint64_t first_pa, uint32_t own);
uint32_t
agx_flip_need(uint64_t first_pa, uint32_t own)
{
	const volatile uint32_t *view = fence_view;
	uint32_t drew = 0;

	fj.flips++;
	if (view == NULL || !agx_surface_fence(first_pa, &drew) || (int32_t)(own - drew) < 0) {
		fj.unknown++;
		return own;
	}
	const uint32_t done = view[FENCE_OFF / 4];

	if ((int32_t)(own - done) > GT_SLOTS) {
		fj.unknown++;
		return own;
	}
	for (uint32_t f = own; (int32_t)(f - drew) > 0 && (int32_t)(f - done) > 0; f--) {
		if (__atomic_load_n(&fj_told[f % GT_SLOTS], __ATOMIC_ACQUIRE) != f) {
			return f;
		}
	}
	return drew;
}

/* the same flip, its fence back: it waited since SINCE (0: not at all); INTO: how long ago the panel's refresh began (0: not known) */
void agx_flip_waited(uint32_t need, uint32_t own, uint64_t since, uint64_t into);
void
agx_flip_waited(uint32_t need, uint32_t own, uint64_t since, uint64_t into)
{
	const uint64_t now = mach_absolute_time(), a = gt_back[need % GT_SLOTS];
	uint64_t ns = 0;

	if (since == 0 || now < since) {
		return;
	}
	fj.waits++;
	absolutetime_to_nanoseconds(now - since, &ns);
	fj.waits_us += ns / 1000;
	if (need == own) {
		return;
	}
	if (a < gt_sub[need % GT_SLOTS] || a > now) {           /* (no interrupt saw its end, or the slot is a newer job's) */
		fj.untimed++;
		return;
	}
	absolutetime_to_nanoseconds(now - MAX(a, since), &ns);
	fj.others++;
	fj.others_us += ns / 1000;
	fj.most_us = MAX(fj.most_us, (uint32_t)(ns / 1000));
	fj.late += into != 0 && now - MAX(a, since) > into;     /* the panel's refresh began in between */
}

/*
 * kern.iceflip: flips; of them the ones whose surface no complete manifest has named (unknown: they wait for everything); flips that waited, and how
 * long in all (us); of these the ones that waited on for others' jobs, how long (sum, longest) and how many missed a refresh by it; ends not timed.
 */
static int
sysctl_iceflip SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[192];
	const int n = scnprintf(text, sizeof(text), "flips=%u unknown=%u waits=%u waits_us=%llu others=%u others_us=%llu others_max_us=%u late=%u untimed=%u",
	    fj.flips, fj.unknown, fj.waits, fj.waits_us, fj.others, fj.others_us, fj.most_us, fj.late, fj.untimed);

	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, iceflip, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_iceflip, "A",
    "pictures that wait for a GPU job that did not draw them");

/*
 * INST18W4 K18, iceagx_scansync (code default 1, =0 off): a GPU job that writes a surface the panel is scanning waits for the
 * display to let go of it. Sheng's way first: UniXNU Adreno740 29ae9924 (MIT) NativeAdrenoUserClient submitManifest marks a
 * manifest write entry on an imported buffer whose first physical page the DPU reports busy (native_adreno_scanout_writer),
 * and NativeAdrenoPublish dispatchWithScanoutWait sleeps on the wake lock until native_adreno_scanout_released (the DPU's latch)
 * or 250 ms, then submits again; b3244e08's dual-ring fences and the preempt fix are NOT taken (one ring here: FLAG_PREEMPTION
 * stays clear). Adapted: the busy pages are the display's (NativeLegacyDisplay publishes the shown and the flipped slot's
 * first page with agx_scanout_set, K19 icefb_latch; the key is the first-page PA, as the P2 table above and sheng's
 * scanoutBusy key); the wait is at most SCAN_WAIT_US = two refreshes of our 120 Hz panel (8.33 ms each, vsync=120), not 250 ms,
 * and when it runs out the job is submitted anyway (never failed: sheng returns kIOReturnTimeout to the client). Our GL4 census
 * (icedtr_scanw) saw shown buffers written in 0.6-1 % of move frames: this is the GPU half that keeps such a write off the
 * screen. Counts: [0] checks, [1] waits, [2] ended by the release, [3] ran out, [4] longest us; one line at the first wait
 * and at every 256th, "icegpu: iceagx_scansync: ...". No register is touched.
 */
#define SCAN_WAIT_US            16667u
/* first pages (0: none): the panel's shown / flipped slot; P123-88B: the monitor's shown / flipped window, whose writers wait two refreshes of its own mode */
static uint64_t scan_pa[4];
static uint32_t scan_mon_us = SCAN_WAIT_US;
static uint32_t scan_waiters, scan_stat[5], scan_word = 2;     /* scan_word: 2 = not read yet */

static bool
scan_on(void)
{
	if (scan_word == 2) {
		uint32_t w = 1;

		(void)PE_parse_boot_argn("iceagx_scansync", &w, sizeof(w));
		scan_word = w != 0;
		say("iceagx_scansync=%u: manifest writes to an on-screen surface %s\n", scan_word, scan_word ?
		    "wait for its release (at most 16667 us)" : "are not held");
	}
	return scan_word != 0;
}

/* FIRST_PA is on a screen, or about to be: its place in scan_pa, else -1 */
static int
scan_at(uint64_t first_pa)
{
	for (int i = 0; i < 4; i++) {
		if (__atomic_load_n(&scan_pa[i], __ATOMIC_SEQ_CST) == first_pa) {
			return i;
		}
	}
	return -1;
}

static void
scan_set(uint32_t at, uint64_t shown_pa, uint64_t pending_pa)
{
	const uint64_t os = __atomic_exchange_n(&scan_pa[at], shown_pa, __ATOMIC_SEQ_CST);
	const uint64_t op = __atomic_exchange_n(&scan_pa[at + 1], pending_pa, __ATOMIC_SEQ_CST);

	if (((os != 0 && os != shown_pa && os != pending_pa) || (op != 0 && op != shown_pa && op != pending_pa)) &&
	    __atomic_load_n(&scan_waiters, __ATOMIC_SEQ_CST) != 0) {
		thread_wakeup((event_t)&scan_waiters);
	}
}

/* the display (its work loop): the surfaces on the screen now; a surface that left wakes the writers waiting for it */
void agx_scanout_set(uint64_t shown_pa, uint64_t pending_pa);
void
agx_scanout_set(uint64_t shown_pa, uint64_t pending_pa)
{
	scan_set(0, shown_pa, pending_pa);
}

/* P123-88B: the same for the monitor; a writer waits at most LIMIT_US */
void agx_scanout_monitor(uint64_t shown_pa, uint64_t pending_pa, uint32_t limit_us);
void
agx_scanout_monitor(uint64_t shown_pa, uint64_t pending_pa, uint32_t limit_us)
{
	scan_mon_us = limit_us;
	scan_set(2, shown_pa, pending_pa);
}

/* a submitter (thread context): is the surface whose first page is FIRST_PA on the screen? */
bool agx_scanout_busy(uint64_t first_pa);
bool
agx_scanout_busy(uint64_t first_pa)
{
	if (first_pa == 0 || !scan_on()) {
		return false;
	}
	__atomic_add_fetch(&scan_stat[0], 1, __ATOMIC_RELAXED);
	return scan_at(first_pa) >= 0;
}

/* a submitter (thread context, no lock held): wait until FIRST_PA leaves the screen or SCAN_WAIT_US ran out (true: it left) */
bool agx_scanout_wait(uint64_t first_pa);
bool
agx_scanout_wait(uint64_t first_pa)
{
	const uint64_t start = mach_absolute_time();
	uint64_t deadline = 0, ns = 0;
	bool busy = true;
	uint32_t n, us, prev;

	if (ub0_on()) {                         /* P123-88-0: the picture about to be written is shown, waits for its latch, or has just left */
		n = __atomic_load_n(&scan_pa[0], __ATOMIC_SEQ_CST) == first_pa ? UB0_SHOWN :
		    __atomic_load_n(&scan_pa[1], __ATOMIC_SEQ_CST) == first_pa ? UB0_WAITING : UB0_LEFT;
		__atomic_add_fetch(&ub0_n[n], 1, __ATOMIC_RELAXED);
	}
	if (!agx_scanout_busy(first_pa)) {
		return true;
	}
	clock_interval_to_deadline(scan_at(first_pa) < 2 ? SCAN_WAIT_US : scan_mon_us, NSEC_PER_USEC, &deadline);
	__atomic_add_fetch(&scan_waiters, 1, __ATOMIC_SEQ_CST);
	for (;;) {
		(void)assert_wait_deadline((event_t)&scan_waiters, THREAD_UNINT, deadline);
		busy = scan_at(first_pa) >= 0;
		if (!busy) {
			clear_wait(current_thread(), THREAD_AWAKENED);
			break;
		}
		if (thread_block(THREAD_CONTINUE_NULL) == THREAD_TIMED_OUT) {
			busy = scan_at(first_pa) >= 0;
			break;
		}
	}
	__atomic_sub_fetch(&scan_waiters, 1, __ATOMIC_SEQ_CST);
	absolutetime_to_nanoseconds(mach_absolute_time() - start, &ns);
	us = ns / 1000 > 0xffffffffull ? 0xffffffffu : (uint32_t)(ns / 1000);
	prev = __atomic_load_n(&scan_stat[4], __ATOMIC_RELAXED);
	while (us > prev && !__atomic_compare_exchange_n(&scan_stat[4], &prev, us, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
	}
	__atomic_add_fetch(&scan_stat[busy ? 3 : 2], 1, __ATOMIC_RELAXED);
	n = __atomic_add_fetch(&scan_stat[1], 1, __ATOMIC_RELAXED);
	if (n == 1 || (n & 255) == 0) {
		say("iceagx_scansync: %u writes to an on-screen surface waited (of %u checks): %u ended by its release, %u ran out "
		    "(%u us), longest %u us (iceagx_scansync=0 off)\n", n, scan_stat[0], scan_stat[2], scan_stat[3], SCAN_WAIT_US,
		    scan_stat[4]);
	}
	return !busy;
}

/* interrupt context: O(1), no lock, no print */
static inline void
p2_check(void)
{
	volatile uint32_t *view = fence_view;
	void (*cb)(void *);

	if (__atomic_load_n(&p2_armed, __ATOMIC_ACQUIRE) == 0 || view == NULL) {
		return;
	}
	if ((int32_t)(view[FENCE_OFF / 4] - p2_target) < 0) {
		return;
	}
	if (__atomic_exchange_n(&p2_armed, 0, __ATOMIC_ACQ_REL) == 0) {
		return;
	}
	p2_fired++;
	cb = p2_cb;
	if (cb != NULL) {
		cb(p2_ctx);
	}
}

static void
gpu_irq(__unused void *context, uint32_t intid)
{
	uint32_t s;
	bool keepalive = false;         /* K1: the GMU keepalive was taken below (interrupt context: no OOB get, it sleeps) */

	if (IFPC_LIVE() && __atomic_load_n(&ifpc_oob_held, __ATOMIC_ACQUIRE) == 0) {
		/*
		 * K1, Linux a6xx_irq's way (sheng GpuPowerProbe.cpp gpuIrq, BSD-2-Clause-Patent): with the vote released GX
		 * may be collapsed or collapsing: hold the GMU's keepalive (a GMU register, reachable either way) and poll
		 * AO_AHB_FENCE_CTRL clear (100 us, busy: this context cannot sleep) before any GX register is touched. A
		 * timeout counts irqto and leaves the GX status unread, as sheng's handler does.
		 */
		uint64_t dl;

		wr(gpu + 4UL * G8_GMU_GMU_PWR_COL_KEEPALIVE, 1);
		settle();
		nanoseconds_to_absolutetime(100 * NSEC_PER_USEC, &dl);
		dl += mach_absolute_time();
		while (rd(gpu + 4UL * G8_GMU_AO_AHB_FENCE_CTRL) != 0 && mach_absolute_time() < dl) {
		}
		if (rd(gpu + 4UL * G8_GMU_AO_AHB_FENCE_CTRL) != 0) {
			ifpc_irqto++;
			wr(gpu + 4UL * G8_GMU_GMU_PWR_COL_KEEPALIVE, 0);
			settle();
			return;
		}
		keepalive = true;
	}
	s = rd(gpu + 4UL * G8_RBBM_INT_0_STATUS);

	wr(gpu + 4UL * G8_RBBM_INT_CLEAR_CMD, s);
	irq_status |= s;
	irq_count++;
	if (s & INT_HANG_DETECT) {
		/* kit2 g-gpu D1: masked until the watch says what it is (a hang that stays would interrupt without end) */
		wr(gpu + 4UL * G8_RBBM_INT_0_MASK, INT_RB_DONE_TS | INT_CACHE_FLUSH_TS);
		hang_masked = true;
		hang_irqs++;
		thread_wakeup((event_t)&persist_event);
	}
	if (stage6) {
		/* many interrupts are normal now; a stuck line shows as interrupts with nothing pending */
		lck_spin_lock(&gt_lock);
		gt_account(mach_absolute_time());
		stat_write();                   /* KFP: the status line (nothing without a mapped page) */
		lck_spin_unlock(&gt_lock);
		thread_wakeup((event_t)&fence_event);
		p2_check();                     /* P2, icep2=1: the display's flip, when its fence is back (else nothing) */
		irq_zero = s ? 0 : irq_zero + 1;
		if (irq_zero >= irqd_zero_max) {
			gic_v3_spi_mask(intid);
			irq_masked = 1;
			irqd_empty_off++;
			lck_spin_lock(&gt_lock);
			stat_write();           /* KFP: flag 1 off: fences no longer retire by interrupt */
			lck_spin_unlock(&gt_lock);
		}
	} else if (irq_count >= 8) {
		gic_v3_spi_mask(intid);
		irq_masked = 1;
	}
	if (keepalive) {
		wr(gpu + 4UL * G8_GMU_GMU_PWR_COL_KEEPALIVE, 0);
		settle();
	}
}

/* the interrupts unmasked: the fences', and with the restart (stage 6) RBBM_HANG_DETECT (Linux A8XX_INT_MASK has it) */
static uint32_t
int_mask(void)
{
	return INT_RB_DONE_TS | INT_CACHE_FLUSH_TS | (restart_arg && stage6 ? INT_HANG_DETECT : 0);
}

static void
irq_on(void)
{
	kern_return_t kr = gic_v3_spi_attach(GPU_INTID, false, gpu_irq, NULL);
	uint32_t irqdone = 1;

	(void)PE_parse_boot_argn("iceagx_irqdone", &irqdone, sizeof(irqdone));   /* S10G-G irqdone: 0 = the old 8 / 10 ms */
	irqd_zero_max = irqdone ? 64 : 8;
	irqd_slice_ms = irqdone ? 2 : 10;
	irq_attached = kr == KERN_SUCCESS;
	say("core: GIC SPI 300 (INTID %u, level): %s (%d); iceagx_irqdone=%u (empty-status limit %u, wait slice %u ms)\n", GPU_INTID,
	    irq_attached ? "attached" : "NOT attached, polling", kr, irqdone, irqd_zero_max, irqd_slice_ms);
	W_G(G8_RBBM_INT_CLEAR_CMD, 0xffffffff);
	W_G(G8_RBBM_INT_0_MASK, int_mask());
}

static void
irq_off(void)
{
	if (gmu_readable() && (G(G8_GMU_PWR_CLK_STATUS) & 3) == 0) {
		W_G(G8_RBBM_INT_0_MASK, 0);
		W_G(G8_RBBM_INT_CLEAR_CMD, 0xffffffff);
	}
	if (irq_attached) {
		gic_v3_spi_mask(GPU_INTID);
		gic_v3_spi_detach(GPU_INTID);
		irq_attached = false;
		say("core: GIC SPI 300 detached (%u interrupts, status seen %#x%s)\n", irq_count, irq_status,
		    irq_masked ? ", masked after 8" : "");
	}
}

/* arm_smmu_tlb_inv_range_s1 for one 4 KB page of bank 0 (AArch64: TLBIVA at 0x600 = VA >> 12 | ASID << 48), then sync */
static bool
core_tlb_inv_page(uint64_t iova)
{
	uint64_t v = iova >> 12;                /* ASID 0 */
	vm_offset_t a = smmu + SMMU_CB(0) + 0x600;

	say("w CB0_TLBIVA @%#llx: -> %#llx (64-bit)\n", (uint64_t)SMMU_PHYS + SMMU_CB(0) + 0x600, v);
	writes++;
	__asm__ volatile ("str %0, [%1]" : : "r" (v), "r" (a) : "memory");
	W_SMMU(SMMU_CB(0) + CB_TLBSYNC, "CB0_TLBSYNC", 0);
	return wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000);
}

/* the 4 KB page at iova out of the shared tables: the PTE cleared, the table pushed out, the bank's TLB entry dropped */
static bool
core_unmap_page(uint64_t iova)
{
	int t = 0;

	for (unsigned level = 0; level < 2; level++) {
		uint64_t e = tables[t][iova >> (30 - 9 * level) & 0x1ff];

		if (!(e & 1) || (t = table_of(e)) < 0) {
			return false;
		}
	}
	tables[t][iova >> 12 & 0x1ff] = 0;
	to_memory((vm_offset_t)&tables[t][iova >> 12 & 0x1ff], 8);
	return core_tlb_inv_page(iova);
}

/* one indirect buffer: CP_MEM_WRITE inside it, then a second fence from the ring with CP_EVENT_WRITE7's IRQ bit */
#define TEST2_OFF               0x1010u
#define TEST2_VALUE             0x1b0c0de5u
#define FENCE2_VALUE            2u

static bool
ib_test(void)
{
	volatile uint32_t *ib = (volatile uint32_t *)core_ib.va, *scratch = (volatile uint32_t *)core_scratch.va;
	uint32_t n = 0, seen_by_irq = 0, irq_before = irq_count;
	uint64_t t0 = mach_absolute_time(), ns;

	ib[n++] = 7u << 28 | 3 | odd_parity(3) << 15 | CP_MEM_WRITE << 16 | odd_parity(CP_MEM_WRITE) << 23;
	ib[n++] = SCRATCH_IOVA + TEST2_OFF;
	ib[n++] = 0;
	ib[n++] = TEST2_VALUE;
	scratch[TEST2_OFF / 4] = 0;
	to_memory(core_ib.va, IB_SIZE);
	to_memory(core_scratch.va, SCRATCH_SIZE);
	ring_pkt7(CP_INDIRECT_BUFFER_OP, 3);
	ring(IB_IOVA);
	ring(0);
	ring(n);
	ring_pkt7(CP_WAIT_FOR_IDLE, 0);
	ring_pkt7(CP_EVENT_WRITE7, 4);
	ring(EV_CACHE_CLEAN | EV7_WRITE_ENABLED | EV7_IRQ);
	ring(SCRATCH_IOVA + FENCE_OFF);
	ring(0);
	ring(FENCE2_VALUE);
	if (!ring_run("CP_INDIRECT_BUFFER + CP_EVENT_WRITE7 fence 2 (IRQ)")) {
		return false;
	}
	for (int i = 0; i < 100; i++) {
		if (irq_count != irq_before) {
			seen_by_irq = 1;
			break;
		}
		sleep_ms(1);
	}
	to_memory(core_scratch.va, SCRATCH_SIZE);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	say("core: IB word %#x (%s), fence %#x (%s); completion seen by %s (interrupts %u, status %#x, int0 now %#x)\n",
	    scratch[TEST2_OFF / 4], scratch[TEST2_OFF / 4] == TEST2_VALUE ? "written" : "NOT written", scratch[FENCE_OFF / 4],
	    scratch[FENCE_OFF / 4] == FENCE2_VALUE ? "signalled" : "NOT signalled",
	    seen_by_irq ? "THE INTERRUPT (SPI 300)" : "POLLING (no interrupt within 100 ms)", irq_count, irq_status,
	    G(G8_RBBM_INT_0_STATUS));
	if (irq_count) {
		say("w RBBM_INT_CLEAR_CMD @%#llx: by the interrupt handler, %u times (the status it read each time)\n",
		    (uint64_t)GPU_PHYS + 4UL * G8_RBBM_INT_CLEAR_CMD, irq_count);
		writes += irq_count;
	}
	if (scratch[TEST2_OFF / 4] != TEST2_VALUE || scratch[FENCE_OFF / 4] != FENCE2_VALUE) {
		core_state("IB");
		return false;
	}
	say("AN INDIRECT BUFFER RAN: second fence back (%llu us)\n", ns / 1000);
	return true;
}

/* a8xx_cp_init's words on the ring (from core_up, and again from the hang restart) */
static void
ring_cp_init(void)
{
	ring_pkt7(CP_THREAD_CONTROL, 1);
	ring(1u << 27);
	ring_pkt7(CP_ME_INIT, 7);
	ring(1u << 0 | 1u << 1 | 1u << 3 | 1u << 6 | 1u << 8);
	ring(0x00000003);
	ring(0x20000000);
	ring(0x00000002);
	ring(PWRUP_IOVA);
	ring(0);
	ring(1u << 31);
}

/*
 * hw_init's registers (a8xx_hw_init up to the ring's addresses), the SQE not started. From core_up, and again from the
 * hang restart after RBBM_SW_RESET_CMD (kit2 g-gpu D1: sheng GpuPowerProbe.cpp:1588-1590 "the restart after a hang runs
 * it again, as a6xx_recover's msm_gpu_hw_init does"). Moved here unchanged.
 */
static void
core_regs(void)
{
	const uint32_t hbb = 16 - 13;

	aperture(PIPE_NONE);
	W_G(G8_GBIF_HALT, 0);
	(void)G(G8_GBIF_HALT);
	W_G(G8_RBBM_GBIF_HALT, 0);
	(void)G(G8_RBBM_GBIF_HALT);
	W_G(G8_RBBM_SECVID_TSB_CNTL, 0);
	W_G64(G8_RBBM_SECVID_TSB_TRUSTED_BASE, "RBBM_SECVID_TSB_TRUSTED_BASE", 0);
	W_G(G8_RBBM_SECVID_TSB_TRUSTED_SIZE, 0);
	W_G(G8_RBBM_PERFCTR_GPU_BUSY_MASKED, 0xffffffff);
	W_G64(G8_UCHE_CCHE_GC_GMEM_RANGE_MIN, "UCHE_CCHE_GC_GMEM_RANGE_MIN", GMEM_RANGE_MIN);
	W_G64(G8_SP_HLSQ_GC_GMEM_RANGE_MIN, "SP_HLSQ_GC_GMEM_RANGE_MIN", GMEM_RANGE_MIN);
	W_G64(G8_UCHE_TRAP_BASE, "UCHE_TRAP_BASE", UCHE_TRAP_BASE);
	W_G64(G8_UCHE_WRITE_THRU_BASE, "UCHE_WRITE_THRU_BASE", UCHE_TRAP_BASE);
	W_G64(G8_UCHE_CCHE_TRAP_BASE, "UCHE_CCHE_TRAP_BASE", UCHE_TRAP_BASE);
	W_G64(G8_UCHE_CCHE_WRITE_THRU_BASE, "UCHE_CCHE_WRITE_THRU_BASE", UCHE_TRAP_BASE);
	W_G(G8_RBBM_PERFCTR_CNTL, 1);
	W_G(G8_RBBM_SLICE_PERFCTR_CNTL, 1);
	W_GR(G8_CP_PERFCTR_CP_SEL(0), "CP_PERFCTR_CP_SEL(0)", 1);
	/* a8xx_set_ubwc_config, kaanapali = ubwc_6_0_hbb16: hbb 3 (lo 3, hi 0), swizzle 2/3 on, yuvnotcomptofc, mode 5,
	 * rgb565_predicator, amsbc; not lossless-8888, not fp16compoptdis, not ubwc_mode, no 64-byte min access */
	aperture(PIPE_BV);
	W_G(G8_GRAS_NC_MODE_CNTL, hbb << 5);
	aperture(PIPE_BR);
	W_G(G8_GRAS_NC_MODE_CNTL, hbb << 5);
	W_G(G8_RB_CCU_NC_MODE_CNTL, 1u << 6 | (hbb >> 2) << 3 | (hbb & 3) << 1);
	W_G(G8_RB_CMP_NC_MODE_CNTL, 5u << 15 | 1u << 6 | 1u << 2 | 1u << 1);
	aperture(PIPE_NONE);
	W_G(G8_SP_NC_MODE_CNTL, (hbb >> 2) << 10 | 2u << 4 | (hbb & 3) << 1);
	W_G(G8_TPL1_NC_MODE_CNTL, (hbb >> 2) << 4 | (hbb & 3) << 1);
	for (unsigned i = 0; i < 20; i++) {
		W_GR(G8_TPL1_BICUBIC_WEIGHTS_TABLE(i), "TPL1_BICUBIC_WEIGHTS_TABLE", bicubic[i]);
	}
	W_G(G8_UCHE_CLIENT_PF, 1u << 7 | 1);
	/* a8xx_nonctxt_config */
	for (uint32_t pipe = PIPE_NONE; pipe <= PIPE_DDE_BV; pipe++) {
		if (pipe == PIPE_LPAC) {
			continue;
		}
		aperture(pipe);
		for (unsigned i = 0; i < NONCTXT; i++) {
			if (nonctxt[i].pipes & B(pipe)) {
				/* STAB (B-G2): icegpu_eco25=1 sets TPL1_DBG_ECO_CNTL1 bit 25 (linux add56531: 0x720 -> 0x2000720) */
				W_GR(nonctxt[i].reg, "nonctxt", nonctxt[i].value | (eco25_arg && nonctxt[i].reg == 0xb602 ? 1u << 25 : 0));
			}
		}
	}
	aperture(PIPE_NONE);
	W_G(G8_RBBM_INTERFACE_HANG_INT_CNTL, 1u << 30 | 0xcfffff);
	W_G(G8_RBBM_SLICE_INTERFACE_HANG_INT_CNTL, 1u << 30);
	if (stage5) {
		cp_protect();                   /* hw_init: a8xx_set_cp_protect, here in its order */
	}
	aperture(PIPE_BR);
	W_G(G8_RB_CONTEXT_SWITCH_GMEM_SAVE_RESTORE_ENABLE, 1);
	for (uint32_t pipe = PIPE_BR; pipe <= PIPE_DDE_BV; pipe++) {
		if (pipe == PIPE_LPAC) {
			continue;
		}
		aperture(pipe);
		/* A8XX_APRIV_MASK (icache, rb fetch, rb privileged, rptr writeback); BR also the crash dumper's read / write */
		W_G(G8_CP_APRIV_CNTL_PIPE, pipe == PIPE_BR ? 0x6f : 0x0f);
	}
	aperture(PIPE_NONE);
	W_G64(G8_CP_SQE_INSTR_BASE, "CP_SQE_INSTR_BASE", SQE_IOVA);
	W_G64(G8_CP_RB_BASE, "CP_RB_BASE", RING_IOVA);
	W_G(G8_CP_RB_CNTL, 12u | 2u << 8);      /* MSM_GPU_RB_CNTL_DEFAULT */
	W_G64(G8_CP_RB_RPTR_ADDR, "CP_RB_RPTR_ADDR", SCRATCH_IOVA);
	W_G64(G8_CP_RB_RPTR_ADDR_BV, "CP_RB_RPTR_ADDR_BV", SCRATCH_IOVA + 0x40);
}

/* hw_init's a6xx_gmu_set_oob(GMU_OOB_GPU_SET), held while the core runs (core_up, and restart_cycle's bring-up) */
static bool
core_oob_get(void)
{
	uint32_t granted = 0;

	core_oob = true;
	W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_SET);
	for (int i = 0; i < 10000 && !(granted & OOB_GPU_ACK); i++) {
		sleep_us(100);
		granted = G(G8_GMU_GMU2HOST_INTR_INFO);
	}
	W_G(G8_GMU_GMU2HOST_INTR_CLR, OOB_GPU_ACK);
	if (!(granted & OOB_GPU_ACK) || !wait_bits(gpu + 4UL * G8_GMU_PWR_CLK_STATUS, 3, 0, 100000)) {
		say("core: OOB GPU not granted again (g2h %#x pwr/clk %#x)\n", granted, G(G8_GMU_PWR_CLK_STATUS));
		return false;
	}
	__atomic_store_n(&ifpc_oob_held, 1, __ATOMIC_RELEASE);     /* K1: the vote is taken (see core_oob_put) */
	return true;
}

/*
 * S10G K1: release the vote above (a6xx_gmu_clear_oob(GMU_OOB_GPU_SET), non-legacy clear_new 31 -- the owner's Linux
 * a2e1ea44 a6xx_gmu.c facts; OOB_GPU_CLEAR already matched them). Linux's clear and sheng's gmuClearOobGpuSet
 * (UniXNU-sheng 1247dd5 GpuPowerProbe.cpp, BSD-2-Clause-Patent) write the clear bit with no ack handshake, so the
 * short poll below only clears an ack if the GMU sends one (core_oob_get's style); either way the vote is reckoned
 * released and the GMU collapses GX after the FEATURE_CTRL hysteresis. Thread context only: it sleeps.
 */
static bool
core_oob_put(void)
{
	uint32_t granted = 0;

	if (__atomic_load_n(&ifpc_oob_held, __ATOMIC_ACQUIRE) == 0) {
		return true;
	}
	W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_CLEAR);
	settle();
	for (int i = 0; i < 100 && !(granted & OOB_GPU_ACK); i++) {
		granted = G(G8_GMU_GMU2HOST_INTR_INFO);
		if ((granted & OOB_GPU_ACK) == 0) {
			sleep_us(10);
		}
	}
	if ((granted & OOB_GPU_ACK) != 0) {
		W_G(G8_GMU_GMU2HOST_INTR_CLR, OOB_GPU_ACK);
	}
	__atomic_store_n(&ifpc_oob_held, 0, __ATOMIC_RELEASE);
	core_oob = false;
	ifpc_off++;
	return true;
}

/*
 * S10G K1: take the vote again, before any GX register access (the header block lists the paths). Cheap when it is
 * already held (one atomic load). Thread context only: core_oob_get sleeps; the interrupt handler does not call
 * this (it takes the GMU keepalive instead, gpu_irq above). The AHB fence's stale status goes with the retake, as
 * sheng's resume/restart-restore clears it (GpuPowerProbe.cpp ifpcResumeFromLoad, BSD-2-Clause-Patent).
 */
static bool
ifpc_wake(void)
{
	if (!IFPC_LIVE() || __atomic_load_n(&ifpc_oob_held, __ATOMIC_ACQUIRE) != 0) {
		return true;
	}
	if (!core_oob_get()) {
		return false;
	}
	W_G(G8_GMU_AHB_FENCE_STATUS_CLR, 7);
	W_G(G8_GMU_AO_AHB_FENCE_CTRL, 0);
	settle();
	ifpc_on++;
	return true;
}

/*
 * ELD1, icegpu_ifpc 0x1 (the block above eld_dcvs8): the CP's power-up register list at PWRUP_IOVA, which CP_ME_INIT already
 * names (ring_cp_init: bit 8, bit 31 = with triplets): KGSL gen8_patch_pwrup_reglist for gen8_2_0, our A840 (gen80200 SQE;
 * adreno-gpulist.h gen8_2_0: ADRENO_IFPC | ADRENO_GMU_MINBW | ADRENO_ACD ...), facts only: the header (struct cpu_gpu_lock:
 * gpu_req, cpu_req, turn, then u8 IFPC pairs, u8 IFPC + preemption pairs, u16 triplets), gen8_2_0_ifpc_pwrup_reglist
 * (adreno_gen8.c :342-417), gen8_2_0_pwrup_reglist (:177-228), gen8_2_0_pwrup_extlist (:508-540) as <pipe << 12, reg,
 * value> for BR .. DDE_BV -- LPAC left out (our core never programs it; core_regs skips it too). Each value is the
 * register as core_up left it (after the GMEM protection, clock gating and interrupt masks), read under OOB GPU (held from
 * core_oob_get); filled once: the hang restarts write the same values again (core_regs). The CP reads the list only on an
 * IFPC exit or a preemption, neither of which can happen while the OOB vote is held. Plain non-const tables: __DATA.
 */
static uint16_t eld_ifpc_regs[] = { 0x440, 0x5ec, 0xae02, 0xae03, 0xae05, 0xae08, 0xae09, 0xae0a, 0xae0f, 0x500, 0x58f,
	0xae6c, 0xae73, 0xae74, 0xae76, 0xae12, 0xae13, 0x8b6 };                 /* + CP_PROTECT_REG_GLOBAL 0x850 + 0..52, 63 */
static uint16_t eld_pwr_regs[] = { 0xae6b, 0xae6d, 0xe01, 0xe10, 0xe12, 0xf01, 0xf02, 0xe04, 0xf08, 0xf09, 0xf0a, 0xf0b,
	0xf06, 0xf07, 0xf04, 0xf05, 0xe16, 0xe06, 0xe07, 0xe08, 0xe09, 0xe11, 0x8f00, 0xae10, 0xae11, 0xb604, 0xb600, 0xb602 };
	                                                                        /* + TPL1_BICUBIC_WEIGHTS_TABLE_0..19 0xb606.. */
static uint16_t eld_ext_regs[] = { 0x8600, 0x8700, 0x8702, 0x9e0a, 0x9e50, 0x9f20, 0x9e22, 0x9e23, 0x9e64, 0x9e0d, 0x8e07,
	0x8e06, 0x8e08, 0x8f00, 0x8e01, 0x8f01, 0x8e04, 0x8f02, 0xa600, 0xa639, 0xa63a, 0xa63b, 0xa63c, 0x9741, 0x8b4, 0x8b8,
	0x84e, 0x8af, 0x8e09, 0x8e0a, 0x8e50 };
static uint8_t eld_ext_pipes[] = { 6, 6, 6, 6, 6, 6, 6, 6, 6, 6, 2, 2, 2, 2, 6, 2, 6, 2, 6, 6, 6, 6, 6, 6, 0xfe, 0xfe,
	0xe, 0xe, 2, 2, 2 };                                                    /* B(BR) 2, B(BV) 4, ... as KGSL's masks */

static void
eld_pwrup(void)
{
	volatile uint32_t *p = (volatile uint32_t *)core_pwrup.va;
	uint32_t n = 4, ifpc = 0, pwr = 0, ext = 0;
	const bool quiet = wlog_quiet;

	if ((eld_ifpc & 1) == 0 || p == NULL) {
		return;
	}
	for (uint32_t i = 0; i < sizeof(eld_ifpc_regs) / sizeof(eld_ifpc_regs[0]) + 54; i++, ifpc++) {
		const uint32_t r = i < sizeof(eld_ifpc_regs) / sizeof(eld_ifpc_regs[0]) ? eld_ifpc_regs[i] :
		    0x850u + (i - sizeof(eld_ifpc_regs) / sizeof(eld_ifpc_regs[0]) == 53 ? 63 :
		    i - sizeof(eld_ifpc_regs) / sizeof(eld_ifpc_regs[0]));

		p[n++] = r;
		p[n++] = G(r);
	}
	for (uint32_t i = 0; i < sizeof(eld_pwr_regs) / sizeof(eld_pwr_regs[0]) + 20; i++, pwr++) {
		const uint32_t r = i < sizeof(eld_pwr_regs) / sizeof(eld_pwr_regs[0]) ? eld_pwr_regs[i] :
		    0xb606u + (i - sizeof(eld_pwr_regs) / sizeof(eld_pwr_regs[0]));

		p[n++] = r;
		p[n++] = G(r);
	}
	wlog_quiet = true;
	for (uint32_t pipe = PIPE_BR; pipe <= PIPE_DDE_BV; pipe++) {
		if (pipe == PIPE_LPAC) {
			continue;
		}
		aperture(pipe);
		for (uint32_t i = 0; i < sizeof(eld_ext_regs) / sizeof(eld_ext_regs[0]) && n + 3 < PWRUP_SIZE / 4; i++) {
			if (eld_ext_pipes[i] & B(pipe)) {
				p[n++] = pipe << 12;
				p[n++] = eld_ext_regs[i];
				p[n++] = G(eld_ext_regs[i]);
				ext++;
			}
		}
	}
	aperture(PIPE_NONE);
	wlog_quiet = quiet;
	p[0] = p[1] = p[2] = 0;                 /* gpu_req, cpu_req, turn */
	p[3] = ifpc | pwr << 8 | ext << 16;
	to_memory(core_pwrup.va, PWRUP_SIZE);
	say("ifpc: list %u+%u, %u\n", ifpc, pwr, ext);  /* IFPC pairs + IFPC-and-preemption pairs, triplets */
}

static bool
core_up(void)
{
	const uint8_t *sqe;
	uint64_t sqe_size = 0;
	volatile uint32_t *scratch = (volatile uint32_t *)core_scratch.va;

	sqe = fw_image(SQE_NAME, &sqe_size, NULL);
	if (sqe == NULL || sqe_size < 8 || sqe_size - 4 > SQE_SIZE) {
		say("core: fw/%s %s\n", SQE_NAME,
		    sqe == NULL ? "is neither in md1 nor linked into this kernel" : "has an odd size");
		return false;
	}
	{
		uint32_t ver = 0;

		memcpy(&ver, sqe + 4, 4);
		say("core: fw/gen80200_sqe.fw %llu bytes, first word %#x\n", sqe_size, ver);
	}
	memcpy((void *)core_sqe.va, sqe + 4, sqe_size - 4);     /* adreno_fw_create_bo: past the first word */
	to_memory(core_sqe.va, SQE_SIZE);

	/* hw_init: a6xx_gmu_set_oob(GMU_OOB_GPU_SET) first */
	if (!core_oob_get()) {
		return false;
	}
	if (!core_smmu_on()) {
		return false;
	}

	say("core: hw_init\n");
	core_regs();
	if (core_faulted("hw_init")) {
		return false;
	}

	say("core: the SQE started\n");
	core_sqe_on = true;
	W_G(G8_CP_SQE_CNTL, 1);
	sleep_ms(20);
	say("core: after the SQE start: status %#x int0 %#x rptr %u\n", G(G8_RBBM_STATUS), G(G8_RBBM_INT_0_STATUS),
	    G(G8_CP_RB_RPTR));

	ring_at = 0;
	ring_cp_init();
	if (!ring_run("CP_ME_INIT")) {
		return false;
	}
	say("THE COMMAND PROCESSOR RUNS (CP_ME_INIT done)\n");

	/* a6xx_zap_shader_init, then CP_SET_SECURE_MODE 0, then GMEM protection */
	if (!zap_load()) {
		return false;
	}
	ring_pkt7(CP_SET_SECURE_MODE, 1);
	ring(0);
	if (!ring_run("CP_SET_SECURE_MODE 0")) {
		return false;
	}
	aperture(PIPE_BR);
	W_G(G8_RB_GC_GMEM_PROTECT, GMEM_PROTECT_A840);
	aperture(PIPE_NONE);
	say("OUT OF SECURE MODE\n");
	if (stage5) {
		(void)hw_clock_gating();        /* hw_init's last step: a8xx_set_hwcg(true) */
		irq_on();
	}
	eld_pwrup();                            /* ELD1 icegpu_ifpc 0x1: after every register the list holds is set */

	/* the first fence: CP_NOP, a word by CP_MEM_WRITE, the fence by CP_EVENT_WRITE7 (CACHE_CLEAN, user 32-bit to RAM) */
	scratch[TEST_OFF / 4] = 0;
	scratch[FENCE_OFF / 4] = 0;
	to_memory(core_scratch.va, SCRATCH_SIZE);
	ring_pkt7(CP_NOP, 0);
	ring_pkt7(CP_MEM_WRITE, 3);
	ring(SCRATCH_IOVA + TEST_OFF);
	ring(0);
	ring(TEST_VALUE);
	ring_pkt7(CP_WAIT_FOR_IDLE, 0);
	ring_pkt7(CP_EVENT_WRITE7, 4);
	ring(EV_CACHE_CLEAN | EV7_WRITE_ENABLED);
	ring(SCRATCH_IOVA + FENCE_OFF);
	ring(0);
	ring(FENCE_VALUE);
	if (!ring_run("CP_NOP + CP_MEM_WRITE + CP_EVENT_WRITE7 fence")) {
		return false;
	}
	for (int i = 0; i < 100; i++) {
		to_memory(core_scratch.va, SCRATCH_SIZE);
		if (scratch[FENCE_OFF / 4] == FENCE_VALUE) {
			break;
		}
		sleep_ms(1);
	}
	say("core: test word %#x (%s), fence %#x (%s), rptr shadow %u\n", scratch[TEST_OFF / 4],
	    scratch[TEST_OFF / 4] == TEST_VALUE ? "written" : "NOT written", scratch[FENCE_OFF / 4],
	    scratch[FENCE_OFF / 4] == FENCE_VALUE ? "signalled" : "NOT signalled", scratch[0]);
	if (scratch[TEST_OFF / 4] != TEST_VALUE || scratch[FENCE_OFF / 4] != FENCE_VALUE) {
		core_state("fence");
		return false;
	}
	say("FIRST FENCE BACK: THE 3D CORE RAN OUR COMMANDS (word %#x, fence %u)\n", TEST_VALUE, FENCE_VALUE);
	preempt_shape_check();                  /* S12-012: icegpu_preempt (built in =1): host-memory shape check, inert */
	preempt_probe();                        /* S10G-G preempt: iceagx_preempt=1 (test word, off): the context-switch registers read once */
	if (stage5) {
		if (!ib_test()) {
			return false;
		}
		if (!core_unmap_page(IB_IOVA)) {
			say("core: per-page TLB invalidation of %#x: NOT FINISHED\n", IB_IOVA);
			return false;
		}
		say("core: page %#x unmapped, bank 0's TLB entry invalidated (TLBIVA + sync)\n", IB_IOVA);
	}
	return true;
}

/* the core stopped: a8xx_bus_clear_pending_transactions (GX on), the SQE off, the zap given up, OOB GPU cleared */
static void
core_down(void)
{
	uint64_t answer = 0;

	core_live = false;              /* (from here core_down's own way; loader_return's quiesce keeps out) */
	if (core_sqe_on) {
		(void)ifpc_wake();              /* K1 exit: the way down runs on a taken vote, exactly as before IFPC live */
	}
	irq_off();
	if (core_sqe_on && gmu_readable() && (G(G8_GMU_PWR_CLK_STATUS) & 3) == 0) {
		say("core: down: GBIF halted, SQE off\n");
		W_G(G8_GBIF_HALT, GBIF_CLIENT_HALT);
		if (!wait_bits(gpu + 4UL * G8_GBIF_HALT_ACK, GBIF_CLIENT_HALT, GBIF_CLIENT_HALT, 100000)) {
			say("core: GBIF client halt not acknowledged (%#x)\n", G(G8_GBIF_HALT_ACK));
		}
		W_G(G8_GBIF_HALT, GBIF_ARB_HALT);
		if (!wait_bits(gpu + 4UL * G8_GBIF_HALT_ACK, GBIF_ARB_HALT, GBIF_ARB_HALT, 100000)) {
			say("core: GBIF arbiter halt not acknowledged (%#x)\n", G(G8_GBIF_HALT_ACK));
		}
		W_G(G8_GBIF_HALT, 0);
		W_G(G8_CP_SQE_CNTL, 0);
	}
	core_sqe_on = false;
	if (zap_loaded) {
		int32_t r = scm(1ull << 30 | 2ull << 24 | 2u << 8 | 6, 1, PAS_GPU, &answer);

		say("zap: TZ shutdown (13): returns %d, answer %#llx" SCM_STAT_FMT "\n", r, answer, SCM_STAT_ARGS);
		zap_loaded = false;
	}
	if (core_oob && gmu_readable()) {
		W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_CLEAR);
	}
	core_oob = false;
	__atomic_store_n(&ifpc_oob_held, 0, __ATOMIC_RELEASE);     /* K1: kept in step with core_oob */
}

/* ---- stage 6: per-process address spaces, a submit / wait API, fences waited on the interrupt ---------------------- */

/*
 * The base for a later IOKit user client / Turnip back end, run here by the kit's own self-test.
 *
 * Address spaces (the method: data-a-live's per-client windows and ArmSmmu4K's 4 KB stage-1 tables, MIT; no code of
 * theirs copied; the mechanism Linux's a6xx_set_pagetable): each space has its own root table and ASID (2.. ; the
 * kernel's bank-0 tables are ASID 0, the GMU's bank ASID 1). Root entries 0 and 1 (0..2 GB: the GMU's and the core's
 * kernel blocks, ring, SQE, scratch) are the kernel root's own, shared, so the CP keeps its ring in every space; a space
 * maps only inside its 4 GB window [4 GB, 8 GB) -- the same addresses in every space, different pages. Pages are 4 KB,
 * PTE_CORE (+ read-only on request); an unmap clears the PTE and invalidates that page for that ASID (TLBIVA). The CP
 * switches spaces itself: CP_SMMU_TABLE_UPDATE (TTBR0 + ASID, bank 0) after TrustZone opened the CP's SMMU aperture
 * for bank 0 (adreno_hw_init: qcom_scm_set_gpu_smmu_aperture(0), SiP service 0xc command 0x1b).
 *
 * Submission: one ring (ring 0), one global fence counter. hakios_iceland_gpu_submit(space, IBs) puts, if the space
 * differs from the ring's current one, the table switch (Linux's a6xx_set_pagetable for a8xx, without the perfcounter
 * SRAM init: CP_WAIT_FOR_IDLE in place of CP_WAIT_TIMESTAMP, CP_THREAD_CONTROL sync both, CP_SMMU_TABLE_UPDATE,
 * CP_THREAD_CONTROL sync BR, CP_EVENT_WRITE 0x31), then each IB (CP_INDIRECT_BUFFER), then CP_EVENT_WRITE7
 * (CACHE_CLEAN, write fence to memory, IRQ), and moves WPTR; it returns the fence number. hakios_iceland_gpu_wait(fence,
 * ms) sleeps on the interrupt (GIC SPI 300) and re-checks every 10 ms (a wakeup lost between check and sleep).
 *
 * Kept powered between submissions unless S10G K1 is on (icegpu_ifpc bit 0x4, the header block): idle power collapse
 * (IFPC: HFI feature + the a840 power-up / IFPC register lists the GMU restores after collapsing GX, and fenced
 * register writes around it) is stage 7, written there.
 */
/*
 * Address spaces at once. Was 8 everywhere. On macOS every process that makes a Metal device holds one for as long as
 * the device lives (AGXDeviceUserClient::mount), and the desktop after a login asks for more than 8: run w2-login-2 had
 * RedwoodGPU, WindowServer, SecurityAgent, iconservicesagent, VTDecoderXPCService, loginwindow, AccessibilityVisual and
 * MenuBarAgent on the 8, and "NotificationCenter opens type 0x4147: refused (no GPU space)" at 413.4 s. A space costs
 * its struct here (about 41 KB; macOS allocates the array at init) and the tables its own mappings need. The ASID is
 * 2 + the index, so it stays far below the 8-bit limit.
 *
 * KIT3 G2, boot-arg icegpu_spaces=64 (default: 32, as before; any other value is 32): 64 spaces (ASID 2..65), the array
 * allocated at init (64 x ~41 KB). After yzddmr6/onepluspad-2pro-macos ffd6fce (gpu: 64 client slots, from
 * lenzhang/UniXNU-xiaomipad8pro 179a316 / 35e1825; "opens refused from 26 live connections; Freeform, Chrome and Weather
 * went down without a Metal device"; BSD-2-Clause-Patent / MIT; the number only, nothing copied). sheng 9a69dc2d has no
 * client-slot limit to follow (nothing).
 */
#if defined(XNU_TARGET_OS_OSX)
#define SPACES_CAP              64
static uint32_t spaces_max = 32;        /* KIT3 G2: 32, or 64 with icegpu_spaces=64 (set once in hakios_iceland_gpu_init) */
#define SPACES_MAX              spaces_max
#else
#define SPACES_MAX              8
#endif
/*
 * Tables a space may need for its whole 4 GB window: the root, 4 level-2 tables (1 GB each), 2048 level-3 tables (2 MB
 * each). Was 64 (about 120 MB of mappings): ipad14m's Metal sweep ran out of it ("a buffer of 8388608 bytes cannot be
 * entered into the GPU's address space", m2v "OutOfMemory(Device)" at 75 MiB held, no 1125x2436 target). Tables are
 * found by address (l2_at / l3_at), not by searching their list.
 */
#define SPACE_TABLES            (1 + 4 + 2048)
#define SPACE_L3                2048
#define WINDOW_BASE             0x100000000ull
#define WINDOW_SIZE             0x100000000ull
#define SPACE_KERNEL            0xffffffffu
#define CP_SMMU_TABLE_UPDATE    0x53u
#define CP_EVENT_WRITE          0x46u
#define CACHE_INVALIDATE_EV     0x31u           /* a6xx_set_pagetable's CP_EVENT_WRITE CACHE_INVALIDATE, as Linux sends it */
#define THREAD_SYNC             (1u << 31)
#define THREAD_BR               1u
#define THREAD_BOTH             3u
#define FENCE_START             16u

struct gspace {
	bool used;
	uint32_t asid;
	unsigned n;
	vm_offset_t pages[(SPACE_TABLES + TABLES_PER_GROUP - 1) / TABLES_PER_GROUP];
	uint64_t *t[SPACE_TABLES];
	uint64_t pa[SPACE_TABLES];
	int16_t l2_at[8];                       /* by iova >> 30 (4..7 in the window): table index + 1, 0 none */
	int16_t l3_at[SPACE_L3];                /* by (iova - WINDOW_BASE) >> 21: table index + 1, 0 none */
	uint32_t lost, faults;                  /* PEER1 1.3 (icegpu_restart=3): faults = hangs blamed on this space;
	                                         * lost: contained (queue fence-only, new submits fence-only) */
	uint8_t blk[SPACE_L3 / 8];              /* K07 (icesmmu_blk=1): by (iova - WINDOW_BASE) >> 21: an L2 block, no level-3 table */
	uint32_t nblk;                          /* K07: how many */
};
#if defined(XNU_TARGET_OS_OSX)
/* (macOS: allocated in hakios_iceland_gpu_init; the collection's __DATA has no room) */
static struct gspace *spaces;
#else
static struct gspace spaces[SPACES_MAX];
#endif
static LCK_GRP_DECLARE(icegpu_group, "iceland-gpu");
static LCK_MTX_DECLARE(icegpu_submit_lock, &icegpu_group);
static uint32_t cur_space = SPACE_KERNEL, last_fence, aperture_ok, api_up;
static uint32_t waits_irq, waits_poll;
static uint32_t api_quiet, api_quiet_unmaps;    /* RedwoodGPU's many submissions / unmaps: a line every 256th */

int hakios_iceland_gpu_space_create(uint32_t *space);
int hakios_iceland_gpu_map(uint32_t space, uint64_t gpuva, uint64_t pa, uint64_t size, bool read_only);
int hakios_iceland_gpu_unmap(uint32_t space, uint64_t gpuva, uint64_t size);
void hakios_iceland_gpu_space_destroy(uint32_t space);
int hakios_iceland_gpu_submit(uint32_t space, const uint64_t *ib, const uint32_t *dwords, uint32_t n, uint32_t *fence);
int hakios_iceland_gpu_wait(uint32_t fence, uint32_t ms);

/*
 * K07 (INST18W5, PORT-PLAN K07), boot-arg icesmmu_blk=1 (default 0: every space mapped with 4 KiB pages only, as before):
 * a client buffer's physically contiguous run (hakios_iceland_gpu_agx_map_cc's one call per run) is entered with
 *   - a level-2 BLOCK (2 MiB, descriptor bits[1:0] = 01, the page's attributes) for each 2 MiB chunk of the window that the
 *     run covers whole, whose GPU address and physical address are both 2 MiB-aligned, and that has no level-3 table yet;
 *   - the CONTIGUOUS hint (bit 52) on the 16 level-3 entries of each 64 KiB-aligned group the run covers whole, whose GPU
 *     address and physical address agree modulo 64 KiB (then all 16 entries map one aligned 64 KiB physical span).
 * One TLB entry then covers 2 MiB / 64 KiB of a framebuffer or texture instead of 4 KiB (the window-move stutter's misses).
 * sheng first: its GPU and storage SMMU paths are ArmSmmu4K's (the component's README before c5781541); the method is
 * UniXNU/ArmSmmu4K c5781541 (MIT; ArmSmmu4KLive.c can_l2_block / can_l3_contig / the split in update()), no code copied:
 * our tables are this file's gspace (one root, 4 x L2, L3 by chunk), our bank is the apps SMMU's (MMU-500) context bank 0
 * that core_smmu_on programs from our DT (TCR 4 KiB granule, the CP's ASID switch), and our TLB writes are this file's
 * (CB0_TLBIVA per page + one CB0_TLBSYNC; CB0_TLBIASID at a space's end), unchanged.
 * Adaptation note (what would fault, and why it cannot):
 *   - a block over a range that is not 2 MiB-aligned on BOTH sides, or not covered whole by one run, would translate GPU
 *     addresses of the chunk that belong to other buffers (or none) onto this buffer's neighbours in physical memory: the
 *     GPU would read / write pages the kernel gave to someone else (silent corruption; or, past the end of RAM, an SMMU
 *     fault = a GPU hang). So a block is written only when va, pa and the run's remaining length all allow the full 2 MiB,
 *     and only into an L2 slot that never had a level-3 table (a slot with one may hold other buffers' pages; it stays 4 KiB).
 *     A run that cannot take a block falls back to 4 KiB pages, page for page as before.
 *   - a contiguous group whose 16 entries are not all valid, alike and one aligned physical span is "misprogrammed"
 *     (ARM ARM: CONSTRAINED UNPREDICTABLE: a TLB conflict abort, or any entry's output for the whole group): the bit is set
 *     only on groups inside one run (same attributes, consecutive pages) with va == pa modulo 64 KiB; and an unmap first
 *     takes the bit off all 16 entries of every group it touches, before it clears any of them.
 *   - a PARTIAL unmap of a block (hakios_iceland_gpu_unmap of a range that does not cover the chunk) cannot clear "some of
 *     a block": the SPLIT path makes a level-3 table holding the block's 512 pages (same output, same attributes, groups
 *     contiguous), pushes it to memory, then points the L2 slot at it (Linux io-pgtable-arm's arm_lpae_split_blk_unmap way:
 *     the table replaces the block, the translations unchanged), after which the ordinary page loop clears just the pages
 *     asked for and invalidates each (CB0_TLBIVA invalidates every TLB / walk-cache entry holding that address: the old
 *     block's too). The surviving pages stay mapped; nothing in the chunk faults. No table to be had (kmem_alloc): the
 *     block stays, the unmap answers -1 and says so (never a half-cleared block).
 *   - a whole block unmapped: the L2 entry cleared and pushed, then every page of the range invalidated (the existing loop).
 * Single-pass publish: already ours (ipad14p's pend_add / pend_flush: each touched table pushed out of the cache once).
 * Who: AGXAccelerator's BoMap only (agx_map_cc); the probe, the rotation space and the stage-6 self-test map 4 KiB, as before.
 * Line "icesmmu_blk: gpu blocks2m N contig64k N splits N unmapped2m N" at 1, 2, 4, ... events and on the word's first read.
 */
#define BLK_2M                  0x200000ull
#define CONTIG_64K              0x10000ull
#define PTE_CONTIG              (1ull << 52)
static int smmu_blk = -1;
static uint32_t blk_maps, blk_contig, blk_splits, blk_unmaps, blk_next = 1;

static bool
smmu_blk_on(void)
{
	if (smmu_blk < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icesmmu_blk", &v, sizeof(v));
		smmu_blk = v == 1;
		printf("icesmmu_blk: %s\n", smmu_blk ? "1: client buffers take 2 MiB blocks / 64 KiB contiguous groups where aligned (K07)" :
		    "0: 4 KiB pages only");
	}
	return smmu_blk != 0;
}

static inline bool
blk_is(const struct gspace *s, unsigned k3)
{
	return (s->blk[k3 >> 3] >> (k3 & 7)) & 1;
}

static void
blk_say(void)
{
	const uint32_t n = blk_maps + blk_contig + blk_splits + blk_unmaps;

	if (n >= blk_next) {
		blk_next = n * 2;
		printf("icesmmu_blk: gpu blocks2m %u contig64k %u splits %u unmapped2m %u\n", blk_maps, blk_contig, blk_splits,
		    blk_unmaps);
	}
}

static int
space_table(struct gspace *s)
{
	if (s->n == SPACE_TABLES) {
		return -1;
	}
	if (s->n % TABLES_PER_GROUP == 0 &&
	    kmem_alloc(kernel_map, &s->pages[s->n / TABLES_PER_GROUP], TABLES_PER_GROUP * TABLE_BYTES,
	    KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		return -1;
	}
	s->t[s->n] = (uint64_t *)(s->pages[s->n / TABLES_PER_GROUP] +
	    TABLE_BYTES * (s->n % TABLES_PER_GROUP));
	s->pa[s->n] = kvtophys((vm_offset_t)s->t[s->n]);
	to_memory((vm_offset_t)s->t[s->n], 4096);      /* (its zeros in memory before an entry points the SMMU at it) */
	return (int)s->n++;
}

/* the level-3 table of a window address (made, with its level-2 table, when `make`); -1: none / no room */
static int
space_l3(struct gspace *s, uint64_t iova, bool make)
{
	unsigned k2 = (unsigned)(iova >> 30) & 7, k3 = (unsigned)((iova - WINDOW_BASE) >> 21);
	int t2, t3;

	if (iova < WINDOW_BASE || iova >= WINDOW_BASE + WINDOW_SIZE) {
		return -1;
	}
	if (s->nblk != 0 && blk_is(s, k3)) {
		return -1;                      /* K07: a 2 MiB block there: no level-3 table (never one made over it) */
	}
	if (s->l2_at[k2] == 0) {
		if (!make || (t2 = space_table(s)) < 0) {
			return -1;
		}
		s->t[0][iova >> 30 & 0x1ff] = s->pa[t2] | PTE_VALID;
		to_memory((vm_offset_t)&s->t[0][iova >> 30 & 0x1ff], 8);
		s->l2_at[k2] = (int16_t)(t2 + 1);
	}
	t2 = s->l2_at[k2] - 1;
	if (s->l3_at[k3] == 0) {
		if (!make || (t3 = space_table(s)) < 0) {
			return -1;
		}
		s->t[t2][iova >> 21 & 0x1ff] = s->pa[t3] | PTE_VALID;
		to_memory((vm_offset_t)&s->t[t2][iova >> 21 & 0x1ff], 8);
		s->l3_at[k3] = (int16_t)(t3 + 1);
	}
	return s->l3_at[k3] - 1;
}

static struct gspace *
space_get(uint32_t id)
{
#if defined(XNU_TARGET_OS_OSX)
	if (spaces == NULL) {
		return NULL;
	}
#endif
	return id < SPACES_MAX && spaces[id].used ? &spaces[id] : NULL;
}

/*
 * INST18WA Q4, boot-arg icesmmu_faultend=1 (code default 0: a core context fault is only logged, as before). Methods (facts
 * only, written here): Linux arm-smmu (this tablet's tree, drivers/iommu/arm/arm-smmu/arm-smmu.c arm_smmu_context_fault :478-480,
 * arm_smmu_global_fault :486-) and UniXNU 88241fa / 4afa955 (the global fault status cleared with the context's), 3713f8a (a stalled
 * SMMU fault ended before the GPU restart), 8f219e5 / 8e90985 / 36f2b61 / db69c36 / 98af6bf / 94bd044 (a fault report naming the mapping
 * the address hit or lay beside). What a core-bank (bank 0) fault now does, once per distinct fault (FSR + FAR; the key is
 * dropped when the FSR reads clean again, i.e. after the restart's reinit cleared it):
 *   1. sGFSR (0x48) is read and, if non-zero, written back (the register is write-one-clear; Linux's global fault handler
 *      does the same) so no later register look sees a stale global fault.
 *   2. when FSR.SS (bit 30: the transaction is stalled, only with SCTLR.CFCFG) is set, CB_RESUME (0x08) = TERMINATE (bit 0)
 *      ends it, as arm_smmu_context_fault does for a fault it does not retry. This bank runs CFCFG off (SCTLR_ON has no bit 7),
 *      so SS is not expected: the write is made only when the hardware says it is stalled, and counted.
 *   3. a line names where FAR lies in the tables of the space the CP last switched to (cur_space; the kernel's own tables
 *      have no per-page list): the mapped page it hit (with its physical address), the 2 MiB block, or the nearest mapped page
 *      below and above, outside the window if so. The FSR itself is NOT cleared here (core_faulted's other callers and the
 *      restart's replay decision still read it; the bank's reinit writes FSR_ALL as before).
 * Values: sGFSR 0x048 (SMMU_sGFSR, the driver's), CB_RESUME 0x008 (arm-smmu.h:160), TERMINATE bit 0 (arm-smmu.h:161), FSR.SS bit 30
 * (arm-smmu.h:202), page 4 KiB / L2 block 2 MiB / window 4 GiB at 0x1_0000_0000 (the driver's own). Line "icesmmu_faultend: <0|1>
 * faults N gfsr_cleared N resume_term N hit N near N outside N" on the first read and after every fault report.
 */
static int fe_word = -1;
static uint32_t fe_faults, fe_gfsr, fe_term, fe_hit, fe_near, fe_outside;
static bool fe_key_valid;
static uint32_t fe_key_fsr;
static uint64_t fe_key_far;

static bool
fe_on(void)
{
	if (fe_word < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icesmmu_faultend", &v, sizeof(v));
		fe_word = v == 1;
		printf("icesmmu_faultend: %d faults 0 gfsr_cleared 0 resume_term 0 hit 0 near 0 outside 0 (%s)\n", fe_word,
		    fe_word ? "core fault: sGFSR cleared, a stalled transaction terminated, the mapping at FAR named (Q4)" :
		    "core fault only logged");
	}
	return fe_word != 0;
}

static void
smmu_fault_end_idle(void)
{
	if (fe_on()) {                          /* (the word's state line is said at the first clean look, not only at a fault) */
		fe_key_valid = false;
	}
}

/* the nearest mapped page from the page of `far` (not it) in direction dir (-1 / +1) in this space's window; 0: none */
static uint64_t
fe_near_page(const struct gspace *s, uint64_t far, int dir)
{
	int64_t k3 = (int64_t)((far - WINDOW_BASE) >> 21);
	int64_t pg = (int64_t)((far >> 12) & 0x1ff) + dir;

	for (; k3 >= 0 && k3 < SPACE_L3; k3 += dir, pg = dir > 0 ? 0 : 511) {
		uint64_t base = WINDOW_BASE + ((uint64_t)k3 << 21);

		if (s->nblk != 0 && blk_is(s, (unsigned)k3)) {
			return dir > 0 ? base : base + BLK_2M - 4096;
		}
		if (s->l3_at[k3] == 0) {
			continue;
		}
		for (; pg >= 0 && pg < 512; pg += dir) {
			if (s->t[s->l3_at[k3] - 1][pg] & 1) {
				return base + ((uint64_t)pg << 12);
			}
		}
	}
	return 0;
}

static void
smmu_fault_end(const char *when, uint32_t fsr)
{
	uint64_t far;
	uint32_t g;
	const struct gspace *s;

	if (!fe_on() || !smmu_readable()) {
		return;
	}
	far = (uint64_t)rd(smmu + SMMU_CB(0) + CB_FAR + 4) << 32 | rd(smmu + SMMU_CB(0) + CB_FAR);
	if (fe_key_valid && fe_key_fsr == fsr && fe_key_far == far) {
		return;                         /* the same fault, seen again by another caller */
	}
	fe_key_valid = true;
	fe_key_fsr = fsr;
	fe_key_far = far;
	fe_faults++;
	g = rd(smmu + SMMU_sGFSR);
	if (g != 0) {
		wr(smmu + SMMU_sGFSR, g);       /* write-one-clear */
		writes++;
		fe_gfsr++;
	}
	if (fsr & (1u << 30)) {
		wr(smmu + SMMU_CB(0) + 0x8, 1); /* CB_RESUME: TERMINATE */
		writes++;
		fe_term++;
	}
	s = cur_space == SPACE_KERNEL ? NULL : space_get(cur_space);
	if (s == NULL) {
		fe_outside++;
		say("smmu fault (%s): FAR %#llx: the CP stands on %s tables: no per-page list to name a mapping in (sGFSR was %#x%s)\n",
		    when, far, cur_space == SPACE_KERNEL ? "the kernel's" : "a space no longer here", g,
		    (fsr & (1u << 30)) ? ", stalled transaction terminated" : "");
	} else if (far < WINDOW_BASE || far >= WINDOW_BASE + WINDOW_SIZE) {
		fe_outside++;
		say("smmu fault (%s): space %u FAR %#llx lies outside the client window %#llx..%#llx (sGFSR was %#x%s)\n", when,
		    (unsigned)(s - spaces), far, (uint64_t)WINDOW_BASE, (uint64_t)(WINDOW_BASE + WINDOW_SIZE), g,
		    (fsr & (1u << 30)) ? ", stalled transaction terminated" : "");
	} else {
		unsigned k3 = (unsigned)((far - WINDOW_BASE) >> 21);
		int t = space_l3((struct gspace *)(uintptr_t)s, far, false);

		if (s->nblk != 0 && blk_is(s, k3)) {
			fe_hit++;
			say("smmu fault (%s): space %u FAR %#llx is inside the 2 MiB block mapping at %#llx (a permission / access fault, "
			    "not a hole; sGFSR was %#x%s)\n", when, (unsigned)(s - spaces), far, WINDOW_BASE + ((uint64_t)k3 << 21), g,
			    (fsr & (1u << 30)) ? ", stalled transaction terminated" : "");
		} else if (t >= 0 && (s->t[t][far >> 12 & 0x1ff] & 1)) {
			fe_hit++;
			say("smmu fault (%s): space %u FAR %#llx hit a MAPPED page (pte %#llx, pa %#llx): a permission / access fault, not a "
			    "hole (sGFSR was %#x%s)\n", when, (unsigned)(s - spaces), far, s->t[t][far >> 12 & 0x1ff],
			    s->t[t][far >> 12 & 0x1ff] & PTE_ADDR, g, (fsr & (1u << 30)) ? ", stalled transaction terminated" : "");
		} else {
			uint64_t lo = fe_near_page(s, far, -1), hi = fe_near_page(s, far, 1);

			fe_near++;
			say("smmu fault (%s): space %u FAR %#llx is unmapped; nearest mapped page below %#llx (%s%llu KiB away), above %#llx "
			    "(%s%llu KiB away) (sGFSR was %#x%s)\n", when, (unsigned)(s - spaces), far, lo, lo ? "" : "none: ",
			    lo ? (far - lo) >> 10 : 0, hi, hi ? "" : "none: ", hi ? (hi - far) >> 10 : 0, g,
			    (fsr & (1u << 30)) ? ", stalled transaction terminated" : "");
		}
	}
	printf("icesmmu_faultend: 1 faults %u gfsr_cleared %u resume_term %u hit %u near %u outside %u\n", fe_faults, fe_gfsr, fe_term,
	    fe_hit, fe_near, fe_outside);
}

int
hakios_iceland_gpu_space_create(uint32_t *id)
{
	struct gspace *s = NULL;
	uint32_t i;

#if defined(XNU_TARGET_OS_OSX)
	if (!api_up || spaces == NULL) {
#else
	if (!api_up) {
#endif
		return -1;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	for (i = 0; i < SPACES_MAX && s == NULL; i++) {
		if (!spaces[i].used) {
			s = &spaces[i];
		}
	}
	if (s == NULL) {
		lck_mtx_unlock(&icegpu_submit_lock);
		return -1;
	}
	bzero(s, sizeof(*s));
	if (space_table(s) != 0) {
		lck_mtx_unlock(&icegpu_submit_lock);
		return -1;
	}
	s->t[0][0] = tables[0][0];              /* 0..1 GB and 1..2 GB: the kernel's blocks, shared */
	s->t[0][1] = tables[0][1];
	to_memory((vm_offset_t)s->t[0], 4096);
	s->used = true;
	s->asid = 2 + (uint32_t)(s - spaces);
	*id = (uint32_t)(s - spaces);
	lck_mtx_unlock(&icegpu_submit_lock);
	say("api: space %u created: ASID %u, root %#llx, window %#llx..%#llx\n", *id, s->asid, s->pa[0], WINDOW_BASE,
	    WINDOW_BASE + WINDOW_SIZE);
	return 0;
}

/*
 * Page tables written but not yet pushed out of the CPU's cache (the SMMU walks them in memory). RedwoodGPU maps a buffer
 * page by page and then says so (redwood_gpu_mapped): one cache push per touched table then, instead of one clean + DSB per
 * page (ipad14p: a 3392x2400 surface is 8100 pages, taken ~19 times a second, 3.4 ms each). With icegpu_submit_lock held;
 * also pushed before any submission and any unmap.
 */
#define PEND_MAX                64
static struct gspace *pend_s;
static int16_t pend_t[PEND_MAX];
static unsigned pend_n;

static void
pend_flush(void)
{
	for (unsigned i = 0; i < pend_n; i++) {
		to_memory((vm_offset_t)pend_s->t[pend_t[i]], 4096);
	}
	pend_n = 0;
	pend_s = NULL;
}

static void
pend_add(struct gspace *s, int t)
{
	if (pend_s != s || pend_n == PEND_MAX) {
		pend_flush();
		pend_s = s;
	}
	if (pend_n == 0 || pend_t[pend_n - 1] != t) {
		for (unsigned i = 0; i < pend_n; i++) {
			if (pend_t[i] == t) {
				return;
			}
		}
		pend_t[pend_n++] = (int16_t)t;
	}
}

/* CHX (G2): wb = PTE_CORE_WB (write-back inner-shareable) instead of PTE_CORE; every caller before CHX maps PTE_CORE */
static int space_map_attr(uint32_t id, uint64_t va, uint64_t pa, uint64_t size, bool read_only, bool defer, bool wb);
static int space_map_big(uint32_t id, uint64_t va, uint64_t pa, uint64_t size, bool read_only, bool defer, bool wb, bool big);

static int
space_map(uint32_t id, uint64_t va, uint64_t pa, uint64_t size, bool read_only, bool defer)
{
	return space_map_attr(id, va, pa, size, read_only, defer, false);
}

static int
space_map_attr(uint32_t id, uint64_t va, uint64_t pa, uint64_t size, bool read_only, bool defer, bool wb)
{
	return space_map_big(id, va, pa, size, read_only, defer, wb, false);
}

/*
 * K07: the 2 MiB chunk at iova (2 MiB-aligned, as pa: the caller) entered as one L2 block, its L2 table made if need be;
 * false (nothing written): the chunk has (or had) a level-3 table, or no table to be had: the caller maps it 4 KiB-wise
 */
static bool
space_blk_map(struct gspace *s, uint64_t iova, uint64_t pa, bool read_only, bool wb, bool defer)
{
	unsigned k2 = (unsigned)(iova >> 30) & 7, k3 = (unsigned)((iova - WINDOW_BASE) >> 21);
	int t2;

	if (s->l3_at[k3] != 0 || blk_is(s, k3)) {
		return false;
	}
	if (s->l2_at[k2] == 0) {
		if ((t2 = space_table(s)) < 0) {
			return false;
		}
		s->t[0][iova >> 30 & 0x1ff] = s->pa[t2] | PTE_VALID;
		to_memory((vm_offset_t)&s->t[0][iova >> 30 & 0x1ff], 8);
		s->l2_at[k2] = (int16_t)(t2 + 1);
	}
	t2 = s->l2_at[k2] - 1;
	s->t[t2][iova >> 21 & 0x1ff] = (pa & PTE_ADDR) | (wb ? PTE_CORE_WB : PTE_CORE) | (read_only ? PTE_READ_ONLY : 0) | 1ull;
	if (defer) {
		pend_add(s, t2);
	} else {
		to_memory((vm_offset_t)&s->t[t2][iova >> 21 & 0x1ff], 8);
	}
	s->blk[k3 >> 3] |= (uint8_t)(1u << (k3 & 7));
	s->nblk++;
	blk_maps++;
	return true;
}

static int
space_map_big(uint32_t id, uint64_t va, uint64_t pa, uint64_t size, bool read_only, bool defer, bool wb, bool big)
{
	struct gspace *s = space_get(id);
	int rc = 0;

	if (s == NULL || (va & 0xfff) || (pa & 0xfff) || (size & 0xfff) || va < WINDOW_BASE ||
	    va + size > WINDOW_BASE + WINDOW_SIZE) {
		return -1;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	if (!s->used) {
		/*
		 * kit2 g-gpu (Adreno740 2962e289's class: a map on a connection whose address space was taken away): the space was
		 * destroyed between space_get and the lock; its tables are freed, so nothing is written (the struct itself stays)
		 */
		lck_mtx_unlock(&icegpu_submit_lock);
		return -1;
	}
	for (uint64_t off = 0; off < size && rc == 0; off += 4096) {
		uint64_t iova = va + off;
		int t;
		uint64_t contig = 0;

		if (big && ((iova | (pa + off)) & (BLK_2M - 1)) == 0 && size - off >= BLK_2M &&
		    space_blk_map(s, iova, pa + off, read_only, wb, defer)) {
			off += BLK_2M - 4096;   /* K07: the chunk is one block */
			continue;
		}
		t = space_l3(s, iova, true);
		if (t < 0) {
			rc = -1;
			say("api: space %u: no table for %#llx (%u of %u tables in use)\n", id, iova, s->n, SPACE_TABLES);
		}
		if (big && ((iova ^ (pa + off)) & (CONTIG_64K - 1)) == 0 && (iova & ~(CONTIG_64K - 1)) >= va &&
		    (iova & ~(CONTIG_64K - 1)) + CONTIG_64K <= va + size) {
			contig = PTE_CONTIG;    /* K07: its whole 64 KiB group is in this run (one aligned physical span) */
			blk_contig += (iova & (CONTIG_64K - 1)) == 0;
		}
		if (rc == 0) {
			s->t[t][iova >> 12 & 0x1ff] = ((pa + off) & PTE_ADDR) | (wb ? PTE_CORE_WB : PTE_CORE) |
			    (read_only ? PTE_READ_ONLY : 0) | contig | PTE_VALID;
			if (defer) {
				pend_add(s, t);
			} else {
				to_memory((vm_offset_t)&s->t[t][iova >> 12 & 0x1ff], 8);
			}
		}
	}
	if (big) {
		blk_say();
	}
	lck_mtx_unlock(&icegpu_submit_lock);
	return rc;
}

/*
 * K07, an unmap of [va, va + size) in a space with blocks (icesmmu_submit_lock held, pend flushed): each block chunk the
 * range covers whole is cleared at L2 (*cleared += 512: the caller then invalidates every page of the range); each block it
 * covers in part is SPLIT: a level-3 table of the block's 512 pages (same output and attributes, every group contiguous)
 * pushed to memory, then linked in the block's place. False: a split found no table; that block stays (all its pages mapped).
 */
static bool
blk_unmap(struct gspace *s, uint64_t va, uint64_t size, uint32_t *cleared)
{
	bool ok = true;

	for (uint64_t c = va & ~(BLK_2M - 1); c < va + size; c += BLK_2M) {
		unsigned k3 = (unsigned)((c - WINDOW_BASE) >> 21);
		int t2 = s->l2_at[(c >> 30) & 7] - 1, t3;
		uint64_t blk;

		if (!blk_is(s, k3) || t2 < 0) {
			continue;
		}
		blk = s->t[t2][c >> 21 & 0x1ff];
		if (c >= va && c + BLK_2M <= va + size) {
			s->t[t2][c >> 21 & 0x1ff] = 0;
			pend_add(s, t2);
			*cleared += 512;
			blk_unmaps++;
		} else if ((t3 = space_table(s)) < 0) {
			say("api: space %u: K07: no table to split the 2 MiB block at %#llx: it stays mapped\n",
			    (unsigned)(s - spaces), c);
			ok = false;
			continue;
		} else {
			for (unsigned k = 0; k < 512; k++) {
				s->t[t3][k] = ((blk & PTE_ADDR) + 4096ull * k) | (blk & ~(PTE_ADDR | 3ull)) | PTE_CONTIG | PTE_VALID;
			}
			to_memory((vm_offset_t)s->t[t3], 4096);         /* (the table in memory before the slot points at it) */
			s->t[t2][c >> 21 & 0x1ff] = s->pa[t3] | PTE_VALID;
			to_memory((vm_offset_t)&s->t[t2][c >> 21 & 0x1ff], 8);
			s->l3_at[k3] = (int16_t)(t3 + 1);
			blk_splits++;
		}
		s->blk[k3 >> 3] &= (uint8_t)~(1u << (k3 & 7));
		s->nblk--;
	}
	pend_flush();
	blk_say();
	return ok;
}

/* K07: the contiguous hint off the whole 64 KiB group of t's entry e (before any entry of it is cleared) */
static void
contig_off(struct gspace *s, int t, unsigned e, bool now)
{
	if (s->t[t][e] & PTE_CONTIG) {
		for (unsigned g = e & ~15u; g < (e & ~15u) + 16; g++) {
			s->t[t][g] &= ~PTE_CONTIG;
		}
		if (now) {
			to_memory((vm_offset_t)&s->t[t][e & ~15u], 128);
		}
	}
}

int
hakios_iceland_gpu_map(uint32_t id, uint64_t va, uint64_t pa, uint64_t size, bool read_only)
{
	return space_map(id, va, pa, size, read_only, false);
}

/* one 4 KB page of a space's ASID out of bank 0's TLB (TLBIVA: VA >> 12 | ASID << 48), then sync */
static bool
tlb_inv_page_asid(uint64_t iova, uint32_t asid)
{
	uint64_t v = iova >> 12 | (uint64_t)asid << 48;
	vm_offset_t a = smmu + SMMU_CB(0) + 0x600;

	__asm__ volatile ("str %0, [%1]" : : "r" (v), "r" (a) : "memory");
	wr(smmu + SMMU_CB(0) + CB_TLBSYNC, 0);
	writes += 2;
	return wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000);
}

/*
 * PUD-G2 (hakios-xnu-kernel-pudding fc83e188), boot-arg icegpu_tlbkeep=1 (default 0: as before): memory the SMMU's TLB
 * may still hold stays the GPU's. When the TLBSYNC after an unmap (or a space's TLBIASID) does not finish, a wedged core
 * or a stalled SMMU -- just when a recovery runs -- could write into memory the kernel has reused: the space's tables are
 * then kept (space_destroy), and AGXAccelerator.cpp keeps the buffer's pages (unmapAll, BoFree). Off: the sync's failure
 * is logged and everything is given back, as before.
 */
bool hakios_iceland_gpu_tlbkeep(void);
bool
hakios_iceland_gpu_tlbkeep(void)
{
	static int keep = -1;

	if (keep < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icegpu_tlbkeep", &v, sizeof(v));
		keep = v != 0;
	}
	return keep != 0;
}

/*
 * PUD-G3 (pudding 0afd3499, 7a9ecefe), boot-arg icegpu_subchk=1 (default 0: as before): a submission's IB of more dwords
 * than CP_INDIRECT_BUFFER's 20-bit size field holds (or of none) is refused, where the ring took the count modulo 2^20
 * and the GPU ran it cut short (AGXAccelerator.cpp already refuses one; this is every caller's); and the lines a
 * client's requests can make over and over are said for the first 64 of a boot, then every 1024th.
 */
bool hakios_iceland_gpu_subchk(void);
bool
hakios_iceland_gpu_subchk(void)
{
	static int chk = -1;

	if (chk < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icegpu_subchk", &v, sizeof(v));
		chk = v != 0;
	}
	return chk != 0;
}

/* G3: whether the n-th time of a repeated line is said (always without icegpu_subchk) */
bool hakios_iceland_gpu_say_nth(uint32_t n);
bool
hakios_iceland_gpu_say_nth(uint32_t n)
{
	return !hakios_iceland_gpu_subchk() || n <= 64 || n % 1024 == 0;
}

int
hakios_iceland_gpu_unmap(uint32_t id, uint64_t va, uint64_t size)
{
	struct gspace *s = space_get(id);
	uint32_t pages = 0, slow = 0;

	if (s == NULL || (va & 0xfff) || (size & 0xfff) || va < WINDOW_BASE || va + size > WINDOW_BASE + WINDOW_SIZE) {
		return -1;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	if (!s->used) {
		lck_mtx_unlock(&icegpu_submit_lock);    /* kit2 g-gpu: the space went before the lock (see space_map) */
		return -1;
	}
	if (!ifpc_wake()) {                     /* K1: the TLB writes below (CX-side SMMU, taken with it out of caution) */
		lck_mtx_unlock(&icegpu_submit_lock);
		return -1;
	}
	pend_flush();
	if (s->nblk != 0 && !blk_unmap(s, va, size, &pages)) {
		slow++;                         /* K07: a block that could not be split stays: the unmap answers -1 */
	}
	if (size > 16 * 4096) {
		/*
		 * a big buffer: every PTE cleared, each touched table pushed out of the cache once, then every page's TLBIVA
		 * queued and one TLBSYNC after the last (arm_smmu_tlb_inv_range_s1's way)
		 */
		for (uint64_t off = 0; off < size; off += 4096) {
			uint64_t iova = va + off;
			int t = space_l3(s, iova, false);

			if (t < 0 || !(s->t[t][iova >> 12 & 0x1ff] & 1)) {
				continue;
			}
			contig_off(s, t, iova >> 12 & 0x1ff, false);    /* K07 (pushed with the table) */
			s->t[t][iova >> 12 & 0x1ff] = 0;
			pend_add(s, t);
			pages++;
		}
		pend_flush();
		for (uint64_t off = 0; pages != 0 && off < size; off += 4096) {
			uint64_t v = (va + off) >> 12 | (uint64_t)s->asid << 48;
			vm_offset_t a = smmu + SMMU_CB(0) + 0x600;

			__asm__ volatile ("str %0, [%1]" : : "r" (v), "r" (a) : "memory");
			writes++;
		}
	}
	for (uint64_t off = 0; size <= 16 * 4096 && off < size; off += 4096) {
		uint64_t iova = va + off;
		int t = space_l3(s, iova, false);

		if (t < 0 || !(s->t[t][iova >> 12 & 0x1ff] & 1)) {
			continue;
		}
		contig_off(s, t, iova >> 12 & 0x1ff, true);     /* K07 */
		s->t[t][iova >> 12 & 0x1ff] = 0;
		to_memory((vm_offset_t)&s->t[t][iova >> 12 & 0x1ff], 8);
		slow += !tlb_inv_page_asid(iova, s->asid);
		pages++;
	}
	if (size > 16 * 4096 && pages != 0) {
		wr(smmu + SMMU_CB(0) + CB_TLBSYNC, 0);
		writes++;
		slow += !wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000);
	}
	lck_mtx_unlock(&icegpu_submit_lock);
	if (api_quiet && ++api_quiet_unmaps % 256 != 1) {
		return slow ? -1 : 0;
	}
	say("api: space %u: %u pages unmapped from %#llx, each invalidated (TLBIVA ASID %u)%s; %u writes (CB0_TLBIVA, "
	    "CB0_TLBSYNC) not listed one by one\n", id, pages, va, s->asid, slow ? ", A SYNC DID NOT FINISH" : "", 2 * pages);
	return slow ? -1 : 0;
}

static bool
ring_room(uint32_t words)
{
	for (int i = 0; i < 10000; i++) {
		uint32_t rptr = G(G8_CP_RB_RPTR), room = (rptr + RING_WORDS - ring_at - 1) % RING_WORDS;

		if (room >= words) {
			return true;
		}
		sleep_us(100);
	}
	return false;
}

/*
 * INST18WA Q1, boot-arg icegpu_ctxreset=1 (code default 0: the table switch is the packets it always was). Method: Linux
 * a6xx_set_pagetable (a7xx/a8xx part, drivers/gpu/drm/msm/adreno/a6xx_gpu.c; GPL, facts only, written here): before the
 * CP_SMMU_TABLE_UPDATE of an address-space switch the CP's per-context state is cleared, so the next client's work does not
 * inherit the BV/BR counters, the on-chip timestamps, the resource table or the LRZ of the last one. In Linux's order:
 *   CP_THREAD_CONTROL  SYNC_THREADS | BOTH
 *   CP_RESET_CONTEXT_STATE  CLEAR_ON_CHIP_TS | CLEAR_RESOURCE_TABLE | CLEAR_BV_BR_COUNTER | RESET_GLOBAL_LOCAL_TS
 *   CP_THREAD_CONTROL  SYNC_THREADS | BOTH
 *   CP_EVENT_WRITE  LRZ_FLUSH_INVALIDATE (a7xx+ name LRZ_CACHE_FLUSH, same value)
 *   CP_THREAD_CONTROL  SYNC_THREADS | BR
 *   RBBM_PERFCTR_SRAM_INIT_CMD = 1, RBBM_SLICE_PERFCTR_SRAM_INIT_CMD = 1   (two PKT4 writes: the a8xx branch)
 * Values, all from the Linux tree of this tablet (drivers/gpu/drm/msm/registers/adreno): CP_RESET_CONTEXT_STATE opcode 0x1f
 * (adreno_pm4.xml:662), its bits 0..3 (adreno_pm4.xml:2326-2333); CP_THREAD_CONTROL 0x17 with SYNC_THREADS bit 31, THREAD BR 1 /
 * BOTH 3 (adreno_pm4.xml:2301-2312, the driver's THREAD_*); LRZ_FLUSH_INVALIDATE event 0x26 (adreno_pm4.xml:119-120);
 * RBBM_PERFCTR_SRAM_INIT_CMD 0x0449 and RBBM_SLICE_PERFCTR_SRAM_INIT_CMD 0x05e8 for A8XX (a6xx.xml:722, :737; the driver's
 * hakios_gen8_regs.h G8_*). Linux's sysprof exemption (no perfctr zap while profiling) has no counterpart here: nothing
 * here samples counters across clients.
 * Linux's first packet, the wait for the previous submit, is CP_WAIT_TIMESTAMP on the ring's fence memptr for a7xx+; this ring
 * keeps its CP_WAIT_FOR_IDLE (the switch's first packet, unchanged): the fence memptr exists (FENCE_OFF) but a restart replays
 * switches with fence numbers rewritten, and an idle wait is the stronger one. Ring room: 14 dwords more per switch
 * (ctxreset_dwords), added to submit_ex's reservation and to restart_replay's estimate. Line "icegpu_ctxreset: <0|1> switches N reset
 * N" on the first switch and at 1, 2, 4... resets.
 */
#define CP_RESET_CONTEXT_STATE_OP       0x1fu
#define CRS_CLEAR_ON_CHIP_TS            (1u << 0)
#define CRS_CLEAR_RESOURCE_TABLE        (1u << 1)
#define CRS_CLEAR_BV_BR_COUNTER         (1u << 2)
#define CRS_RESET_GLOBAL_LOCAL_TS       (1u << 3)
#define EV_LRZ_FLUSH_INVALIDATE         0x26u
static int ctxreset = -1;
static uint32_t ctxreset_switches, ctxreset_done, ctxreset_next = 1;

static bool
ctxreset_on(void)
{
	if (ctxreset < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icegpu_ctxreset", &v, sizeof(v));
		ctxreset = v == 1;
		printf("icegpu_ctxreset: %d switches 0 reset 0 (%s)\n", ctxreset,
		    ctxreset ? "CP context state reset before every address-space switch (Q1)" : "plain table switch");
	}
	return ctxreset != 0;
}

/* dwords one switch adds with the word on: 3 x CP_THREAD_CONTROL (2), CP_RESET_CONTEXT_STATE (2), CP_EVENT_WRITE (2), 2 x PKT4 (2) */
#define CTXRESET_DWORDS 14u

static inline uint32_t
ctxreset_dwords(void)
{
	return ctxreset_on() ? CTXRESET_DWORDS : 0;
}

static inline uint32_t
ring_pkt4_word(uint32_t reg)
{
	return 4u << 28 | 1u | odd_parity(1) << 7 | (reg & 0x3ffff) << 8 | odd_parity(reg) << 27;
}

static void
ring_table_switch(uint64_t ttbr, uint32_t asid)
{
	ctxreset_switches++;
	ring_pkt7(CP_WAIT_FOR_IDLE, 0);
	if (ctxreset_on()) {
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_SYNC | THREAD_BOTH);
		ring_pkt7(CP_RESET_CONTEXT_STATE_OP, 1);
		ring(CRS_CLEAR_ON_CHIP_TS | CRS_CLEAR_RESOURCE_TABLE | CRS_CLEAR_BV_BR_COUNTER | CRS_RESET_GLOBAL_LOCAL_TS);
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_SYNC | THREAD_BOTH);
		ring_pkt7(CP_EVENT_WRITE, 1);
		ring(EV_LRZ_FLUSH_INVALIDATE);
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_SYNC | THREAD_BR);
		ring(ring_pkt4_word(G8_RBBM_PERFCTR_SRAM_INIT_CMD));
		ring(1);
		ring(ring_pkt4_word(G8_RBBM_SLICE_PERFCTR_SRAM_INIT_CMD));
		ring(1);
		if (++ctxreset_done >= ctxreset_next) {
			ctxreset_next = ctxreset_done * 2;
			printf("icegpu_ctxreset: 1 switches %u reset %u\n", ctxreset_switches, ctxreset_done);
		}
	}
	ring_pkt7(CP_THREAD_CONTROL, 1);
	ring(THREAD_SYNC | THREAD_BOTH);
	ring_pkt7(CP_SMMU_TABLE_UPDATE, 4);
	ring((uint32_t)ttbr);
	ring(((uint32_t)(ttbr >> 32) & 0xffff) | asid << 16);
	ring(0);                                /* CONTEXTIDR: unused with AArch64 tables */
	ring(0);                                /* CONTEXTBANK 0 */
	ring_pkt7(CP_THREAD_CONTROL, 1);
	ring(THREAD_SYNC | THREAD_BR);
	ring_pkt7(CP_EVENT_WRITE, 1);
	ring(CACHE_INVALIDATE_EV);
}

/* the ring to the core: pushed out of the cache, WPTR moved (logged), not waited for */
static void
ring_kick(void)
{
	to_memory(core_ring.va, RING_SIZE);
	settle();
	if (IFPC_LIVE()) {
		/*
		 * K1: Linux a6xx_fenced_write / sheng sheng_gpu_ifpc_fenced_write (GpuIfpc.h, BSD-2-Clause-Patent): while
		 * IFPC is live the GMU may be waking GX out of a collapse, which drops the write (AHB_FENCE_STATUS bit 0):
		 * re-issue it (two 1 ms windows of 10 us polls), counting retries (fr) and failures (ffail). The caller
		 * (submit_ex, under icegpu_submit_lock) has already re-taken the OOB vote, so a drop here is the race the
		 * fence exists for, not the steady state.
		 */
		bool dropped = true;

		for (unsigned round = 0; round < 2 && dropped; round++) {
			wr(gpu + 4UL * G8_CP_RB_WPTR, ring_at);
			settle();
			for (unsigned poll = 0; poll < 100; poll++) {
				if ((G(G8_GMU_AHB_FENCE_STATUS) & 1) == 0) {
					dropped = false;
					break;
				}
				ifpc_fr++;
				sleep_us(10);
				if (poll + 1 < 100) {
					wr(gpu + 4UL * G8_CP_RB_WPTR, ring_at);
					settle();
				}
			}
		}
		if (dropped) {
			ifpc_ffail++;
		}
	} else {
		wr(gpu + 4UL * G8_CP_RB_WPTR, ring_at);
	}
	writes++;
}

/*
 * Turnip's command buffers (RedwoodGPU, `full`): Linux's a7xx_submit (which a8xx uses) for one ring -- run with both CP
 * threads (CP_THREAD_CONTROL BOTH) and IFPC off (CP_SET_MARKER 0x101) around the IBs, then CCU invalidates on BR, the BV
 * thread's own fence, BR waiting for it (CP_WAIT_TIMESTAMP), the fence with its interrupt, both threads and IFPC on
 * again; hakios_dada_gpu.c's dada_gpu_submit is the same. Run ipad14h: with only BR selected (the plain sequence, which
 * the kit's own one-packet IBs are content with) Turnip's first IB never finished: rptr inside it, no fault.
 */
#define CP_SET_MARKER_OP        0x65u
#define CP_WAIT_TIMESTAMP_OP    0x14u
#define THREAD_BV               2u
#define EV_CCU_INVALIDATE_DEPTH 0x18u
#define EV_CCU_INVALIDATE_COLOR 0x19u
#define BV_FENCE_OFF            (FENCE_OFF + 8)
static uint64_t last_ib_iova;
static uint32_t last_ib_dwords, last_ib_space = ~0u;

/*
 * kit2 g-gpu D1: what each submission left on the ring, for the hang restart's replay (below hakios_iceland_gpu_wait). By
 * fence; made at api_open when icegpu_restart is on (NULL otherwise: nothing recorded). id: its space (SPACE_KERNEL too);
 * ttbr: that space's root at the submission (a space destroyed and made again under the same id has another root, and its
 * old words are then not run again). rp_words: the ring's words kept across the reset.
 */
#define RP_SLOTS                512
struct rp_slot {
	uint32_t fence, start, end, id;
	uint64_t ttbr;
};
static struct rp_slot *rp;
static uint32_t *rp_words;
/* S10G K2: restarts / k4_keep_id declared here (submit_ex reads them; their block stands below the restart) */
static uint32_t restarts, k4_keep_id;

static int submit_ex(uint32_t id, const uint64_t *ib, const uint32_t *dwords, uint32_t n, uint32_t *fence, bool full);

int
hakios_iceland_gpu_submit(uint32_t id, const uint64_t *ib, const uint32_t *dwords, uint32_t n, uint32_t *fence)
{
	return submit_ex(id, ib, dwords, n, fence, false);
}

static int
submit_ex(uint32_t id, const uint64_t *ib, const uint32_t *dwords, uint32_t n, uint32_t *fence, bool full)
{
	struct gspace *s = id == SPACE_KERNEL ? NULL : space_get(id);
	uint32_t need = 16 + 4 * n + 5 + (full ? 42 : 0) + ctxreset_dwords() + aots_dwords(), rp_start;     /* (Q1: the switch grows with icegpu_ctxreset; P3-1: the stamps) */

	if (!api_up || n > 128 || (id != SPACE_KERNEL && s == NULL) || (id != SPACE_KERNEL && !aperture_ok)) {
		return -1;
	}
	if (hakios_iceland_gpu_subchk()) {
		/* PUD-G3 (pudding 0afd3499): no IB the 20-bit size field cannot hold, none of no words */
		static volatile uint32_t refused;

		for (uint32_t i = 0; i < n; i++) {
			if (dwords[i] == 0 || dwords[i] > 0xfffff) {
				uint32_t k = __atomic_add_fetch(&refused, 1, __ATOMIC_RELAXED);

				if (hakios_iceland_gpu_say_nth(k)) {
					say("api: submit to space %d refused: IB %u of %u dwords (CP_INDIRECT_BUFFER holds 1..0xfffff; %u "
					    "refused, icegpu_subchk)\n", id == SPACE_KERNEL ? -1 : (int)id, i, dwords[i], k);
				}
				return -1;
			}
		}
	}
	lck_mtx_lock(&icegpu_submit_lock);
	if (s != NULL && !s->used) {
		lck_mtx_unlock(&icegpu_submit_lock);    /* kit2 g-gpu: the space went while this waited for the lock */
		return -1;
	}
	if (!ifpc_wake()) {                     /* K1: the ring, its RPTR read and the WPTR write need GX */
		lck_mtx_unlock(&icegpu_submit_lock);
		return -1;
	}
	pend_flush();                           /* (tables written for this submission's buffers reach memory first) */
	if (!ring_room(need)) {
		static uint32_t full_said;      /* PUD-G3 (pudding 7a9ecefe): Turnip tries again on -2, so this line can repeat */

		lck_mtx_unlock(&icegpu_submit_lock);
		if (hakios_iceland_gpu_say_nth(__atomic_add_fetch(&full_said, 1, __ATOMIC_RELAXED))) {
			say("api: the ring stays full (rptr %u, wptr %u; %u times)\n", G(G8_CP_RB_RPTR), ring_at, full_said);
		}
		return -2;                      /* (g6b: the ABI's kIOReturnBusy; every other caller tests != 0) */
	}
	rp_start = ring_at;
	if (s != NULL && s->lost) {
		/*
		 * PEER1 1.3 (icegpu_restart=3): a contained space runs nothing more. Its fence still advances (the
		 * bare packet restart_replay emits for its queued jobs), so its waiters complete and the rest of
		 * the ring is untouched; no table switch (cur_space still names the ring's tables), no IB read,
		 * no record (a replay of this fence is bare anyway). No vote of any kind is made here.
		 */
		*fence = ++last_fence;
		gt_sub[*fence % GT_SLOTS] = mach_absolute_time();
		ring_pkt7(CP_EVENT_WRITE7, 4);
		ring(EV_CACHE_CLEAN | EV7_WRITE_ENABLED | EV7_IRQ);
		ring(SCRATCH_IOVA + FENCE_OFF);
		ring(0);
		ring(*fence);
		ring_kick();
		stat_publish();
		lck_mtx_unlock(&icegpu_submit_lock);
		if (!api_quiet || *fence % 256 == 0) {
			say("api: submit to lost space %u: fence %u done without running (icegpu_restart=3/4)\n",
			    id, *fence);
		}
		return 0;
	}
	if (full) {
		/*
		 * Track A4 (Adreno740 PR #43 / Linux a7xx_submit): disable IFPC (CP_SET_MARKER 0x101)
		 * BEFORE context reset and CP_SMMU_TABLE_UPDATE so GMU cannot collapse GX mid-prologue.
		 * Total ring dwords unchanged (same 6 dwords, reordered ahead of ring_table_switch).
		 */
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_BOTH);
		ring_pkt7(CP_SET_MARKER_OP, 1);
		ring(0x101);                    /* IFPC off before reset/SMMU switch */
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_SYNC | THREAD_BR);
	}
	if (id != cur_space) {
		ring_table_switch(s != NULL ? s->pa[0] : table_pa[0], s != NULL ? s->asid : 0);
		cur_space = id;
	}
	if (full) {
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_BOTH);
		if (n > 0) {
			last_ib_iova = ib[0];
			last_ib_dwords = dwords[0];
			last_ib_space = id;
		}
	}
	if (aots_state > 0) {
		aots_arm(last_fence + 1, id);           /* P3-1: the start stamp, this submission's fence is the next one */
		aots_stamp(last_fence + 1, false);
	}
	for (uint32_t i = 0; i < n; i++) {
		ring_pkt7(CP_INDIRECT_BUFFER_OP, 3);
		ring((uint32_t)ib[i]);
		ring((uint32_t)(ib[i] >> 32));
		ring(dwords[i] & 0xfffff);
	}
	*fence = ++last_fence;
	gt_sub[*fence % GT_SLOTS] = mach_absolute_time();
	dcvs_kick();                            /* IRQA: a parked DCVS tick runs again (icegpu_dcvs_park=1; else nothing) */
	if (full) {
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_BR);
		ring_pkt7(CP_EVENT_WRITE7, 1);
		ring(EV_CCU_INVALIDATE_DEPTH);
		ring_pkt7(CP_EVENT_WRITE7, 1);
		ring(EV_CCU_INVALIDATE_COLOR);
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_BV);
		ring_pkt7(CP_EVENT_WRITE7, 4);
		ring(EV_CACHE_CLEAN | EV7_WRITE_ENABLED);
		ring(SCRATCH_IOVA + BV_FENCE_OFF);
		ring(0);
		ring(*fence);
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_BR);
		ring_pkt7(CP_WAIT_TIMESTAMP_OP, 4);
		ring(0);
		ring(SCRATCH_IOVA + BV_FENCE_OFF);
		ring(0);
		ring(*fence);
	}
	if (aots_state > 0) {
		if (aots_state == 2) {
			ring_pkt7(CP_WAIT_FOR_IDLE, 0);         /* P3-1 =2: the end stamp is the pipe's idle */
		}
		aots_stamp(*fence, true);               /* P3-1: the end stamp, before the fence write */
	}
	ring_pkt7(CP_EVENT_WRITE7, 4);
	ring(EV_CACHE_CLEAN | EV7_WRITE_ENABLED | EV7_IRQ);
	ring(SCRATCH_IOVA + FENCE_OFF);
	ring(0);
	ring(*fence);
	if (full) {
		ring_pkt7(CP_THREAD_CONTROL, 1);
		ring(THREAD_BOTH);
		ring_pkt7(CP_SET_MARKER_OP, 1);
		ring(0x100);                    /* IFPC on (the GMU has it off: no IFPC feature sent) */
	}
	if (rp != NULL) {
		struct rp_slot *r = &rp[*fence % RP_SLOTS];

		r->fence = *fence;
		r->start = rp_start;
		r->end = ring_at;
		r->id = id;
		r->ttbr = s != NULL ? s->pa[0] : table_pa[0];
	}
	ring_kick();
	stat_publish();                         /* KFP: `submitted` holds this fence before its caller has the number */
	uint32_t kept_n = 0;

	if (k4_keep_id != 0 && k4_keep_id == id + 1u) {
		k4_keep_id = 0;
		kept_n = restarts;              /* S10G K2: the culprit space still submits after a =4 restart */
	}
	lck_mtx_unlock(&icegpu_submit_lock);
	if (kept_n != 0) {
		say("restart %u: space %d kept, its next fence %u submitted after the restart\n", kept_n,
		    id == SPACE_KERNEL ? -1 : (int)id, *fence);
	}
	if (!api_quiet || *fence % 256 == 0) {
		say("api: submit to space %d: %u IB(s), fence %u, w CP_RB_WPTR @%#llx -> %u\n", id == SPACE_KERNEL ? -1 : (int)id,
		    n, *fence, (uint64_t)GPU_PHYS + 4UL * G8_CP_RB_WPTR, ring_at);
	}
	return 0;
}

int
hakios_iceland_gpu_wait(uint32_t fence, uint32_t ms)
{
	uint64_t deadline;
	bool timed_out = false;         /* S10G-G irqdone: the last sleep ended by its slice, not by the interrupt */

	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &deadline);
	for (;;) {
		wait_result_t wr_;
		volatile uint32_t *view = fence_view;

		if (!api_up || view == NULL) {
			return -1;              /* the API went down while this waited (api_down wakes the waiters first) */
		}
		if ((int32_t)(view[FENCE_OFF / 4] - fence) >= 0) {
			stat_touch();           /* KFP: (a fence seen here before its interrupt, or with none) */
			if (timed_out && irq_attached && !irq_masked && irqd_slice_ms != 10) {
				irqd_missed++;  /* S10G-G irqdone: back by the time the slice ran out, the interrupt did not wake us */
			}
			return 0;
		}
		if (mach_absolute_time() > deadline) {
			return -1;
		}
		assert_wait_timeout((event_t)&fence_event, THREAD_UNINT, irqd_slice_ms, NSEC_PER_MSEC);
		wr_ = thread_block(THREAD_CONTINUE_NULL);
		if (wr_ == THREAD_AWAKENED) {
			waits_irq++;
			timed_out = false;
		} else {
			waits_poll++;
			timed_out = true;
		}
	}
}

/* S10G-G irqdone: the missed-interrupt and empty-status counts (the display's [IRQD] line); reads only */
void hakios_iceland_gpu_irqdone_stat(uint32_t *zero_max, uint32_t *missed, uint32_t *empty_off, uint32_t *slice_ms);
void
hakios_iceland_gpu_irqdone_stat(uint32_t *zero_max, uint32_t *missed, uint32_t *empty_off, uint32_t *slice_ms)
{
	*zero_max = irqd_zero_max;
	*missed = irqd_missed;
	*empty_off = irqd_empty_off;
	*slice_ms = irqd_slice_ms;
}

/*
 * render1 (21 Nov): the fence waits' counters for icerender= (osfmk/arm64/hakios_memtel.c): GPU interrupts, whether the
 * line was masked (then every wait polls at 10 ms), waits woken by the interrupt and by the 10 ms re-check. Reads only.
 */
void hakios_iceland_gpu_waitstat(uint32_t *irqs, uint32_t *masked, uint32_t *woken, uint32_t *polled);
void
hakios_iceland_gpu_waitstat(uint32_t *irqs, uint32_t *masked, uint32_t *woken, uint32_t *polled)
{
	*irqs = irq_count;
	*masked = irq_masked;
	*woken = waits_irq;
	*polled = waits_poll;
}

/*
 * kit2 g-gpu D1: the GPU restarted after a hang, sheng's way, on the A840's registers. Until now a hang was reported and the
 * GPU stayed stopped for the rest of the boot (ice_gpu_recover: "no recovery yet"): the display froze until a reboot.
 *
 * Sources. sheng c8f92b2 package/GpuPowerProbe.cpp:1643-1687 gpuRestart (BSD-2-Clause-Patent): a6xx_recover's reset for a GPU
 * whose GMU is not power-cycled: the SQE halted (CP_SQE_CNTL 3), the GBIF drained with its GX side, RBBM_SW_RESET_CMD held at
 * least 100 us, then hw_init again on the same ring, the CP init waited idle, CP_SET_SECURE_MODE 0 again when the zap shader was
 * loaded; the GMU keeps running and keeps the OOB GPU vote. Hooked as Adreno740 0e81038 NativeAdrenoSubmit.cpp:1132-1244
 * recover (MIT): what completed retires, the oldest unfinished submission is the hung one, the restart, the kernel's tables,
 * the rest replayed with their own fence numbers. The hung one runs again once (NativeAdreno 6cde6305, MIT: an A8xx hang is
 * a CP that stopped taking work, not a bad command stream); the same fence hanging again is dropped, its fence written as
 * done. Each replayed submission is on its own tables before its words and nothing waits for a job not yet replayed
 * (NativeAdreno ed61ae43). Gen8 facts only (no code): amethyst 07fd4aa4 (A8XX RBBM_GBIF_HALT 0x0a / ACK 0x0b,
 * RBBM_SW_RESET_CMD 0x73, CP_SQE_CNTL 3 first); the owner's Linux a2e1ea44 a8xx_gpu.c a8xx_recover :869-935 (SQE 3 while GX
 * is on), a8xx_bus_clear_pending_transactions :1294-1316, a8xx_fault_detect_irq :1120-1134 (no recovery while the SMMU
 * stalls on a fault: RBBM_MISC_STATUS bit 0), A8XX_INT_MASK :544-558 (RBBM_HANG_DETECT, bit 23 in a6xx.xml, behind our
 * HANG_INT_CNTL in core_regs). Our G8_* numbers (hakios_gen8_regs.h). Linux collapses CX through the GMU instead; this kit
 * has no GMU warm boot.
 *
 * Found by the interrupt (RBBM_HANG_DETECT, gpu_irq) or the service thread's watch (persist_wait, every 500 ms: work
 * outstanding, the fence word unmoved, the CP's two read pointers and BR's IB1 / IB2 sizes unchanged; up to 3 grace rounds
 * while they still move: Adreno740 hangCheck / madeProgress). The SMMU is not reset: every space, and so every connection's,
 * survives a restart. icegpu_restart=0: none of this (the mask, the records, the watch). icegpu_hangtest=S: the tablet's
 * proof (hang_test). Lines "icegpu: restart ...", one per restart with the running count.
 */
static uint32_t restart_fails, rp_retried, hangtest_arg, ht_fence[2], ht_restarts[2], ht_release;
static uint64_t restart_last;           /* mach time of the last restart's end */
/* S15-G icegpu_recover (header block): 1 built in (INST16: now 0, see recover_arg). Counts for the "recover:" rows; times in us. */
/* INST16 (15 Dec): recover_arg default 0. Tablet run cs15hang (S15 a9c332e4, icegpu_hangtest=240): the hang was detected but the
 * recovery FAILED at reset step 5, the GPU was given up and the screen froze. icegpu_recover=1 on a line still turns it on. */
static uint32_t recover_arg = 0, rec_detected, rec_recovered, rec_failed, rec_skipped;
static uint64_t rec_last_us, rec_max_us, rec_total_us;
/*
 * S16 K2 (GN-01, 15 Dec; sheng c8f92b2 GpuPowerProbe.cpp:1643-1689 warm software reset, BSD-2-Clause-Patent; yz A830Recovery.cpp:234-328
 * for the order, MIT; methods only, adapted to this driver's own steps): with icegpu_recover on and icegpu_restart absent (the
 * =4 mode), a recovery first takes the warm reset that already passed on the Pad (rst1o, 30 Nov: restart_core, 3 of 3 in 21-22 ms),
 * keeping =4's culprit-only replay; the CX power cycle runs only when that reset stopped at a step. Inside a recovery the clean
 * gmu_shutdown is skipped (its 100 ms idle wait + HFI PREPARE_SLUMBER cost 110 ms in cs15hang, and a hung GMU answers neither).
 * An explicit icegpu_restart wins (no warm-first). All of it is zero-initialised (the __DATA ceiling); icegpu_recover=0 turns it off.
 */
static uint32_t rec_warm_first, rec_warm_ok, rec_warm_bad, rec_cycles, cyc_tcm, cyc_cfg;
static volatile uint32_t dcvs_recover_req;      /* S15-G: DCVS's vote got no answer: persist_wait asks gpu_restart (outside the gate) */
/*
 * NMK (K-NM1): restarts ended DONE / FAILED since boot, never cleared. NMPREP P1: kept in the replay table's extra slot
 * rp[RP_SLOTS] (no fence's slot; heap, made with the table at api_open), not in __DATA (at its ceiling since install-6); a
 * restart runs only with rp made (gpu_restart's first check), so only reads need rp != NULL.
 */
#define restart_done            rp[RP_SLOTS].fence
#define restart_lost            rp[RP_SLOTS].start
/* S10G K2 (icegpu_restart=4): the space of the last skipped hung job (+1; 0 none) and when, and the space whose next submit is logged */
static uint32_t k4_prev_id;
static uint64_t k4_prev_t;

/* KFP: the status line written (the block above struct ice_stat_line). With gt_lock held and interrupts off. */
static void
stat_write(void)
{
	volatile struct ice_stat_line *p = stat_line;
	volatile uint32_t *view = fence_view;
	uint32_t seq, done, flags;

	if (p == NULL) {
		return;
	}
	flags = !api_up || view == NULL ? 2u : irq_attached && !irq_masked ? 1u : 0u;
	done = view != NULL ? view[FENCE_OFF / 4] : p->global_retired;
	seq = p->seq;
	__atomic_store_n(&p->seq, seq + 1, __ATOMIC_RELAXED);
	__atomic_thread_fence(__ATOMIC_RELEASE);        /* (the odd count is out before any value changes) */
	p->flags = flags;
	p->submitted = last_fence;
	p->global_retired = done;
	p->ring_retired[0] = done;
	p->fault_epoch = rp != NULL ? restart_lost : 0;
	p->suspends = rp != NULL ? restart_done : 0;
	p->recovery_epoch = rp != NULL ? restart_lost + restart_done : 0;   /* GAIN10A item4 */
	__atomic_thread_fence(__ATOMIC_RELEASE);
	__atomic_store_n(&p->seq, seq + 2, __ATOMIC_RELEASE);
}

/* thread context */
static void
stat_publish(void)
{
	if (stat_line != NULL) {
		boolean_t on = ml_set_interrupts_enabled(FALSE);

		lck_spin_lock(&gt_lock);
		stat_write();
		lck_spin_unlock(&gt_lock);
		ml_set_interrupts_enabled(on);
	}
}

/* thread context: only when the line is behind the CP's fence word (a completion whose interrupt was lost or is masked) */
static void
stat_touch(void)
{
	volatile struct ice_stat_line *p = stat_line;
	volatile uint32_t *view = fence_view;

	if (p != NULL && view != NULL && api_up && p->global_retired != view[FENCE_OFF / 4]) {
		stat_publish();
	}
}

/* AGXAccelerator.cpp agx_stat_page: the line, zeroed, in a page that is never freed; once */
void hakios_iceland_gpu_agx_stat(void *line);
void
hakios_iceland_gpu_agx_stat(void *line)
{
	struct ice_stat_line *p = line;

	p->magic = 0x41445253;          /* 'ADRS', NativeAdrenoStatusPageMagic */
	p->version = 1;
	__atomic_store_n(&stat_line, p, __ATOMIC_RELEASE);
	stat_publish();
}

#define HT_IB_OFF               0x2000u         /* hang_test's IB in core_ib (stage 5 unmaps only its first page) */
#define HT_WORD_OFF             0x2000u         /* the scratch word its CP_WAIT_REG_MEM polls */
#define CP_WAIT_REG_MEM_OP      0x3cu           /* adreno_pm4.xml */

/* the SQE halted and the bus drained, GX side first (a8xx_recover's CP_SQE_CNTL 3, a8xx_bus_clear_pending_transactions) */
static uint32_t
core_halt(void)
{
	wr(gpu + 4UL * G8_CP_SQE_CNTL, 3);
	wr(gpu + 4UL * G8_RBBM_GBIF_HALT, 1);
	if (!wait_bits(gpu + 4UL * G8_RBBM_GBIF_HALT_ACK, 1, 1, 100000)) {
		return 2;
	}
	wr(gpu + 4UL * G8_GBIF_HALT, GBIF_CLIENT_HALT);
	if (!wait_bits(gpu + 4UL * G8_GBIF_HALT_ACK, GBIF_CLIENT_HALT, GBIF_CLIENT_HALT, 100000)) {
		return 3;
	}
	wr(gpu + 4UL * G8_GBIF_HALT, GBIF_ARB_HALT);
	if (!wait_bits(gpu + 4UL * G8_GBIF_HALT_ACK, GBIF_ARB_HALT, GBIF_ARB_HALT, 100000)) {
		return 3;
	}
	wr(gpu + 4UL * G8_GBIF_HALT, 0);
	writes += 5;
	return 0;
}

static uint32_t core_again(uint32_t completed);

/* the reset and hw_init again (icegpu_submit_lock held); 0 done, else the step it stopped at */
static uint32_t
restart_core(uint32_t completed, uint32_t *status)
{
	uint32_t step;

	if (!gmu_readable() || (G(G8_GMU_PWR_CLK_STATUS) & 3) != 0) {
		return 1;                       /* (GX is not on: nothing of the core can be reached) */
	}
	if ((step = core_halt()) != 0) {
		return step;
	}
	wr(gpu + 4UL * G8_RBBM_SW_RESET_CMD, 1);
	(void)G(G8_RBBM_SW_RESET_CMD);          /* (read back: the write posted) */
	sleep_us(110);
	wr(gpu + 4UL * G8_RBBM_SW_RESET_CMD, 0);
	(void)G(G8_RBBM_SW_RESET_CMD);
	sleep_us(1);
	writes += 2;
	*status = G(G8_RBBM_STATUS);
	return core_again(completed);
}

/*
 * STAB3 (G-1, final survey 30 Nov), icegpu_cyc=<bits> (default 0; used only with icegpu_restart=2): stabhr's cycle failed at
 * step 5 (CP_SET_SECURE_MODE 0 never idle). What the references do on the way back up that restart_cycle did not:
 *   0x1  TZ set_gpu_smmu_aperture(0) again, after the core's SMMU context and before hw_init (KGSL gen8_gpu_boot ->
 *        kgsl_iommu_start -> kgsl_set_smmu_aperture on every GPU boot: adreno_gen8_gmu.c:2200, kgsl_iommu.c:2671, facts;
 *        ours once, api_open)
 *   0x2  TZ SET_REMOTE_STATE(0, 13) before CP_SET_SECURE_MODE 0 (elden e46c7d4 A830Zap.h:38-41, A830Zap.cpp:297-305 and
 *        Sm8750Scm.h:61 FID 0x4200010a, MIT; Linux a5xx_zap_shader_resume)
 *   0x4  both GPU SMMU context banks read back once set again (elden smmuRestore, Adreno830Start.cpp:2313): a register not
 *        as written is written again (then the bank's TLB invalidated), and named
 *   0x8  CX_MISC's five AHB timeouts 0x1b12 (+0x40..+0x50, read back) and its AO counter seeded from CNTVCT (+0x200 / +0x204)
 *        before the GMU starts (elden A830Gmu.cpp:130-200 a830CxTimerSeed / a830CxAhbTimeout, A830PowerState.cpp:487-534)
 *   0x10 RBBM_SECVID_TRUST_CNTL read at a step-5 timeout (secure-only once a zap is in: a read may be an XPU violation,
 *        elden A830Regs.h:144; so a bit of its own)
 * Always with icegpu_restart=2: a status dump at a step-5 timeout (the GMU's state and log), and the collapse checked by what
 * CX loses: the GMU's always-on counter (GMUCX 0x1f840, 64 bit) starts again near 0 and the RSCC's sleep state is gone.
 * stabhr read "rscc status0 0xc0000006" (asleep, as the way down left it) right after its "collapsed after 0 us".
 */
static uint32_t cyc_arg;
static uint64_t cyc_ao;
static uint32_t cyc_rscc;

static uint64_t
cyc_ao_now(void)
{
	uint32_t h = 0, l = 0;

	for (int i = 0; i < 3; i++) {
		h = G(G8_GMU_ALWAYS_ON_COUNTER_H);
		l = G(G8_GMU_ALWAYS_ON_COUNTER_L);
		if (h == G(G8_GMU_ALWAYS_ON_COUNTER_H)) {
			break;
		}
	}
	return (uint64_t)h << 32 | l;
}

/* CX's own state before the collapse (after == false) and after power_up: what a real collapse resets */
static void
cyc_cx_check(bool after)
{
	uint64_t ao;
	uint32_t rscc;

	if (!gmu_readable()) {
		return;
	}
	ao = cyc_ao_now();
	rscc = RSCC(G8_GPU_RSCC_RSC_STATUS0_DRV0);
	if (!after) {
		cyc_ao = ao;
		cyc_rscc = rscc;
		cyc_tcm = CXM(G8_CX_MISC_CX_MISC_TCM_RET_CNTL);
		return;
	}
	say("restart: cycle: CX check: AO counter %#llx -> %#llx, rscc status0 %#x -> %#x: CX state %s\n", cyc_ao, ao, cyc_rscc,
	    rscc, ao < cyc_ao ? (rscc != cyc_rscc ? "LOST (collapsed)" : "LOST (rscc kept)") : "KEPT (no collapse)");
}

/*
 * S16 K2 GN-02 (diagnostic, no word; method: yzddmr6 81748de / 5a3ad43 (from lenzhang 692c7a60, GPL: the method only), a896d18, MIT):
 * the collapse verdict comes from what CX LOST, not from GDS_HW_CTRL's bit alone (cs15hang read "CX GDSC OFF: collapsed after 0 us"
 * and ten ms later the AO counter had kept counting). Three witnesses, each read after the power-up (the AO counter and
 * TCM_RET_CNTL need the GMU's clocks), 0xffffffff counted as no read: the AO counter restarted (below the value before), the
 * TCM retention control changed from the value before, CFG_GDSCR's POWER_DOWN_COMPLETE (bit 15) read at the end of the wait. The verdict is
 * collapsed when more than half of the valid witnesses say so; the line says whether it agrees with the collapsed flag
 * restart_cycle took from GDS_HW_CTRL. It changes nothing (the flag still decides the replay); crec2 reads the line.
 */
static void
cyc_verdict(bool flag)
{
	uint64_t ao;
	uint32_t tcm, valid = 0, yes = 0;
	bool ao_lost = false, tcm_lost = false, cfg_down = false, ao_ok, tcm_ok, cfg_ok;

	if (!gmu_readable()) {
		say("restart: cycle: collapse verdict: CX not readable: none\n");
		return;
	}
	ao = cyc_ao_now();
	tcm = CXM(G8_CX_MISC_CX_MISC_TCM_RET_CNTL);
	ao_ok = ao != ~0ull && cyc_ao != ~0ull && ao != 0;
	tcm_ok = tcm != 0xffffffffu && cyc_tcm != 0xffffffffu;
	cfg_ok = cyc_cfg != 0xffffffffu;
	if (ao_ok) {
		valid++;
		ao_lost = ao < cyc_ao;
		yes += ao_lost;
	}
	if (tcm_ok) {
		valid++;
		tcm_lost = tcm != cyc_tcm;
		yes += tcm_lost;
	}
	if (cfg_ok) {
		valid++;
		cfg_down = (cyc_cfg & GDSC_DOWN_COMPLETE) != 0;
		yes += cfg_down;
	}
	say("restart: cycle: collapse verdict: AO counter %s (%#llx -> %#llx), TCM_RET_CNTL %s (%#x -> %#x), CFG_GDSCR %s (%#x): %s "
	    "(%u of %u witnesses); the GDS_HW_CTRL flag says %s: %s\n", ao_ok ? (ao_lost ? "restarted" : "kept") : "unread", cyc_ao, ao,
	    tcm_ok ? (tcm_lost ? "changed" : "kept") : "unread", cyc_tcm, tcm, cfg_ok ? (cfg_down ? "down complete" : "not down") : "unread",
	    cyc_cfg, valid == 0 ? "NO VERDICT" : yes * 2 > valid ? "COLLAPSED" : "NOT collapsed", yes, valid,
	    flag ? "collapsed" : "not collapsed", valid == 0 ? "no verdict" : ((yes * 2 > valid) == flag ? "agree" : "DISAGREE"));
}

/* 0x1: as api_open (adreno_hw_init: TrustZone opens the CP's SMMU aperture for context bank 0) */
static int32_t
tz_aperture(uint64_t *answer)
{
	return scm4(1ull << 30 | 2ull << 24 | 0xcu << 8 | 0x1b, 4, 0xffff0000u | 0, 0xffffffffu, 0xffffffffu, 0xffffffffu,
	    answer);
}

/* 0x8: CX_MISC AHB timeouts and the AO counter seed (single 32-bit stores; the timeouts read back) */
static void
cyc_cx_misc(void)
{
	uint32_t bad = 0;
	uint64_t t;

	for (uint32_t i = 0x10; i <= 0x14; i++) {
		wr(gpu + CX_MISC_OFF + 4UL * i, 0x1b12);
		bad += CXM(i) != 0x1b12;
	}
	__asm__ volatile ("isb\n\tmrs %0, cntvct_el0" : "=r" (t) : : "memory");
	wr(gpu + CX_MISC_OFF + 4UL * 0x80, (uint32_t)t);
	wr(gpu + CX_MISC_OFF + 4UL * 0x81, (uint32_t)(t >> 32));
	writes += 7;
	say("restart: cycle: cyc 0x8: AHB timeouts 0x1b12 (%u not read back), AO seed %#llx\n", bad, t);
}

/* 0x4: what core_smmu_on / smmu_context_on wrote, read back; a register not so is written again */
static void
cyc_smmu_check(void)
{
	const uint64_t groot = table_pa[0] | 1ull << 48;
	const uint32_t g = (uint32_t)ctx_cb, son = SCTLR_ON | 1u << 8;
	const struct { uint32_t off, val, mask; } r[] = {
		{ SMMU_CB(0) + CB_SCTLR, son, son }, { SMMU_CB(0) + CB_ACTLR, 0x303, ~0u }, { SMMU_CBA2R(0), 1, ~0u },
		{ SMMU_CBAR(0), CBAR_S1, ~0u }, { SMMU_CB(0) + CB_TCR2, TCR2_36, ~0u }, { SMMU_CB(0) + CB_TCR, TCR_39, ~0u },
		{ SMMU_CB(0) + CB_TTBR0, (uint32_t)table_pa[0], ~0u }, { SMMU_CB(0) + CB_TTBR0 + 4, (uint32_t)(table_pa[0] >> 32), ~0u },
		{ SMMU_CB(0) + CB_MAIR0, MAIR0_NC, ~0u },
		{ SMMU_SMR(core_smr[0]), SMR_VALID, ~0u }, { SMMU_S2CR(core_smr[0]), 0, 0x300ff },
		{ SMMU_SMR(core_smr[1]), SMR_VALID | 1, ~0u }, { SMMU_S2CR(core_smr[1]), 0, 0x300ff },
		{ SMMU_CB(g) + CB_SCTLR, SCTLR_ON, son }, { SMMU_CB(g) + CB_ACTLR, ACTLR_ADRENO_GMU, ~0u }, { SMMU_CBA2R(g), 1, ~0u },
		{ SMMU_CBAR(g), CBAR_S1, ~0u }, { SMMU_CB(g) + CB_TCR2, TCR2_36, ~0u }, { SMMU_CB(g) + CB_TCR, TCR_39, ~0u },
		{ SMMU_CB(g) + CB_TTBR0, (uint32_t)groot, ~0u }, { SMMU_CB(g) + CB_TTBR0 + 4, (uint32_t)(groot >> 32), ~0u },
		{ SMMU_CB(g) + CB_MAIR0, MAIR0_NC, ~0u },
		{ SMMU_SMR(ctx_smr), SMR_VALID | GMU_STREAM, ~0u }, { SMMU_S2CR(ctx_smr), g, 0x300ff },
	};
	uint32_t bad = 0;

	if (ctx_cb < 0 || ctx_smr < 0 || core_smr[0] < 0 || core_smr[1] < 0 || !smmu_readable()) {
		return;
	}
	for (unsigned i = 0; i < sizeof(r) / sizeof(r[0]); i++) {
		uint32_t v = rd(smmu + r[i].off);

		if ((v & r[i].mask) != (r[i].val & r[i].mask)) {
			bad++;
			say("restart: cycle: cyc 0x4: smmu +%#x %#x, not %#x: rewritten\n", r[i].off, v, r[i].val);
			wr(smmu + r[i].off, (v & ~r[i].mask) | (r[i].val & r[i].mask));
		}
	}
	if (bad != 0) {
		wr(smmu + SMMU_CB(0) + CB_TLBIASID, 0);
		wr(smmu + SMMU_CB(0) + CB_TLBSYNC, 0);
		wr(smmu + SMMU_CB(g) + CB_TLBIASID, 1);
		wr(smmu + SMMU_CB(g) + CB_TLBSYNC, 0);
	}
	say("restart: cycle: cyc 0x4: %u SMMU registers read back, %u not as written\n", (uint32_t)(sizeof(r) / sizeof(r[0])),
	    bad);
}

/* always with icegpu_restart=2: the state at a step-5 timeout (after core_state's lines) */
static void
cyc_step5_dump(void)
{
	say("restart: step 5 dump: status1 %#x gmu %#x cx %#x gx %#x sqe %#x rpmh %#x\n", G(G8_RBBM_STATUS1),
	    G(G8_GMU_PWR_CLK_STATUS), CXM(G8_CX_MISC_CX_MISC_GFX_PWR_CLK_STATUS), rd(gpu + GX_GDSCR_OFF), G(G8_CP_SQE_CNTL),
	    G(G8_GPU_GMU_CX_GMU_RPMH_POWER_STATE));
	/* PUD2: the TSB write-error status, readable at EL1 with the zap in (KGSL gen8 0xfc00 / 0xfc01; elden A830Irq.cpp:535) */
	say("restart: step 5 dump: tsb status %#x %#x\n", G(G8_RBBM_SECVID_TSB_STATUS), G(G8_RBBM_SECVID_TSB_STATUS + 1));
	if (cyc_arg & 0x10) {
		say("restart: step 5 dump: secvid %#x\n", G(G8_RBBM_SECVID_TRUST_CNTL));
	}
	gmu_log_tail();
}

/*
 * STAB (B-S1), icegpu_restart=2: the restart as a CX power cycle, the way the owner's Linux recovers an A8xx (a6xx_gpu_sw_reset
 * skips RBBM_SW_RESET_CMD on A8xx: linux 7b225a54 a6xx_gpu.c:2199-2203; a8xx_recover a8xx_gpu.c:988-1067: SQE 3, the GMU's CX
 * domain powered off, up to 1 s for the CX GDSC to collapse, then resume + hw_init; 3083a739 :960-997: with no collapse the
 * queued submits complete as faulted, not replayed). Sheng's gpuRestart (UniXNU-sheng 993f6bdd GpuPowerProbe.cpp:1643-1689,
 * BSD-2-Clause-Patent; =1 here) says its power-collapse cycle "needs a GMU stop and warm-boot path"; this kit's own stage-6
 * bring-up is that path: the clean way down (gmu_shutdown, a6xx_gmu_shutdown), both SMMU contexts given back, power_back
 * (the CX switch's collapse asked), the collapse confirmed on GPU_CC's CX GDSC (gds_hw_ctrl 0x9094 bit 31, gpucc-kaanapali.c
 * :373-384), then power_up, the GMU's context, gmu_up, OOB GPU, the core's context and hw_init again (core_again). The zap
 * shader stays loaded (a6xx_zap_shader_init loads it once, :1134-1145: no second PAS 13 auth; pudding 2030fa84's SoC reset
 * came with a second reset after the lock); CP_SET_SECURE_MODE 0 is sent again. No fault register is read between the way
 * down and the GMU's start (B-S8, linux d255291c). Lines "icegpu: restart: cycle: ...". 0 done, else the step it stopped at
 * (6 GMU / power, 7 OOB or the core's SMMU context, 4/5 as restart_core); *collapsed says whether CX went off.
 */
static uint32_t
restart_cycle(uint32_t completed, uint32_t *status, bool *collapsed)
{
	uint32_t t;

	*collapsed = false;
	if (!gmu_readable()) {
		return 1;
	}
	__atomic_store_n(&cyc_busy, 1, __ATOMIC_SEQ_CST);
	for (t = 0; t < 2000000 && __atomic_load_n(&cyc_readers, __ATOMIC_SEQ_CST) != 0; t += 10) {
		sleep_us(10);
	}
	core_live = false;              /* (a panic's quiesce keeps out from here) */
	irq_off();
	if ((G(G8_GMU_PWR_CLK_STATUS) & 3) == 0) {
		*status = G(G8_RBBM_STATUS);
		(void)core_halt();
		wr(gpu + 4UL * G8_CP_SQE_CNTL, 0);
	}
	core_sqe_on = false;
	if (core_oob) {
		W_G(G8_GMU_HOST2GMU_INTR_SET, OOB_GPU_CLEAR);
		core_oob = false;
		__atomic_store_n(&ifpc_oob_held, 0, __ATOMIC_RELEASE);     /* K1: kept in step with core_oob */
	}
	if (recover_arg) {
		/* S16 K2 GN-01: inside a recovery the clean way down is skipped (cs15hang: 110 ms lost on a GMU that does not answer) */
		say("restart: cycle: recovery: the clean way down skipped, the short way\n");
		gmu_force_off();
	} else if (!gmu_shutdown()) {
		say("restart: cycle: the clean way down fell back to the short way\n");
	}
	gx_check();
	core_smmu_off();
	smmu_context_off();
	if (hfi != NULL) {
		ml_io_unmap((vm_offset_t)hfi, HFI_SIZE);
		hfi = NULL;
	}
	cyc_cx_check(false);                    /* STAB3 (G-1): what CX holds now, for the check after power_up */
	power_back();
	for (t = 0; t < 1000000 && cx_on(); t += 100) {
		sleep_us(100);
	}
	*collapsed = !cx_on();
	if (*collapsed) {
		cyc_collapsed++;
	} else {
		cyc_not_collapsed++;
	}
	say("restart: cycle: CX GDSC %s after %u us (GDSCR %#x, status %#x)\n", *collapsed ? "OFF: collapsed" :
	    "STILL ON in 1 s: not collapsed (another voter), queued work ends as faulted", t, CC(CX_GDSCR), CC(CX_GDS_HW_CTRL));
	cyc_cfg = CC(CX_GDSCR + 4);             /* S16 K2 GN-02: CFG_GDSCR, read at the end of the wait, for the verdict */
	if (!power_up()) {
		cxvote_drop("the way up stopped");
		return 6;
	}
	cyc_cx_check(true);
	cyc_verdict(*collapsed);
	if (cyc_arg & 0x8) {
		cyc_cx_misc();
	}
	if (!smmu_context_on() || !gmu_up(fixed_speed)) {
		cxvote_drop("the way up stopped");
		return 6;
	}
	cxvote_drop("the GMU runs");
	say("restart: cycle: CX GDSC on again (GDSCR %#x, status %#x), the GMU up\n", CC(CX_GDSCR), CC(CX_GDS_HW_CTRL));
	if (!core_oob_get() || !core_smmu_on()) {
		return 7;
	}
	if (cyc_arg & 0x4) {
		cyc_smmu_check();
	}
	if (cyc_arg & 0x1) {
		uint64_t answer = ~0ull;
		int32_t r = tz_aperture(&answer);

		say("restart: cycle: cyc 0x1: TZ set_gpu_smmu_aperture(bank 0) again: returns %d, answer %#llx" SCM_STAT_FMT "\n", r,
		    answer, SCM_STAT_ARGS);
	}
	core_sqe_on = true;
	if ((t = core_again(completed)) != 0) {
		return t;
	}
	if (stage5) {
		irq_on();
	}
	core_live = true;
	cyc_gen++;
	__atomic_store_n(&cyc_busy, 0, __ATOMIC_SEQ_CST);
	return 0;
}

/* hw_init again on a ring made new, the fence words at `completed` (restart_core, restart_cycle) */
static uint32_t
core_again(uint32_t completed)
{
	volatile uint32_t *view = fence_view;

	core_regs();                            /* (RBBM_GBIF_HALT 0 again among them) */
	/* the ring as new (NativeAdrenoRing::restart): zeroed, both read pointers 0, the fence words at `completed` */
	bzero((void *)core_ring.va, RING_SIZE);
	ring_at = 0;
	view[0] = 0;
	view[0x40 / 4] = 0;
	view[FENCE_OFF / 4] = completed;
	view[BV_FENCE_OFF / 4] = completed;
	settle();
	W_G(G8_CP_SQE_CNTL, 1);
	sleep_ms(20);
	ring_cp_init();
	if (!ring_run("restart: CP_ME_INIT")) {
		return 4;
	}
	if (zap_loaded) {
		if (restart_arg >= 2 && (cyc_arg & 0x2)) {
			uint64_t answer = ~0ull;
			int32_t r = scm3(1ull << 30 | 2ull << 24 | 0x1u << 8 | 0x0a, 2, 0, 13, 0, &answer);

			say("restart: cycle: cyc 0x2: TZ set_remote_state(0, 13): returns %d, answer %#llx" SCM_STAT_FMT "\n", r,
			    answer, SCM_STAT_ARGS);
		}
		ring_pkt7(CP_SET_SECURE_MODE, 1);
		ring(0);
		if (!ring_run("restart: CP_SET_SECURE_MODE 0")) {
			if (restart_arg >= 2) {
				cyc_step5_dump();       /* STAB3 (G-1) */
			}
			return 5;
		}
	}
	aperture(PIPE_BR);
	W_G(G8_RB_GC_GMEM_PROTECT, GMEM_PROTECT_A840);
	aperture(PIPE_NONE);
	if (stage5) {
		(void)hw_clock_gating();
		W_G(G8_RBBM_INT_CLEAR_CMD, 0xffffffff);
		W_G(G8_RBBM_INT_0_MASK, int_mask());
		hang_masked = false;
	}
	return 0;
}

/*
 * fences from..last on the new ring with their own numbers (icegpu_submit_lock held, the CP on the kernel's tables).
 * PEER1 1.3: a contained space's jobs (icegpu_restart=3; *held) go the fence-only way whatever their words --
 * the bare CP_EVENT_WRITE7 packet below, never their IBs -- while innocent jobs replay word for word.
 */
static void
restart_replay(uint32_t from, uint32_t last, uint32_t *ran, uint32_t *bare, uint32_t *held)
{
	uint32_t cur = SPACE_KERNEL, need = 64 + ctxreset_dwords();
	bool words;

	for (uint32_t f = from; (int32_t)(last - f) >= 0; f++) {
		const struct rp_slot *r = &rp[f % RP_SLOTS];
		const struct gspace *s = r->fence == f && r->id != SPACE_KERNEL ? space_get(r->id) : NULL;

		need += r->fence == f && !(restart_arg >= 3 && s != NULL && s->lost) ?
		    (r->end - r->start + RING_WORDS) % RING_WORDS + 13 + ctxreset_dwords() : 5;
	}
	words = need < RING_WORDS - 64;         /* (more than the ring holds: every one by its fence only) */
	for (uint32_t f = from; (int32_t)(last - f) >= 0; f++) {
		struct rp_slot *r = &rp[f % RP_SLOTS];
		struct gspace *s = r->id == SPACE_KERNEL ? NULL : space_get(r->id);
		uint64_t ttbr = s != NULL ? s->pa[0] : table_pa[0];
		uint32_t start = ring_at;
		const bool held_here = restart_arg >= 3 && r->id != SPACE_KERNEL && s != NULL && s->lost &&
		    ttbr == r->ttbr;      /* PEER1 1.3: its space is contained (and still the space it submitted on) */

		if (!words || r->fence != f || held_here ||
		    (r->id != SPACE_KERNEL && (s == NULL || ttbr != r->ttbr))) {
			/* its words are gone, its space is, or it is contained: only its fence, so every later one still finds its number */
			ring_pkt7(CP_EVENT_WRITE7, 4);
			ring(EV_CACHE_CLEAN | EV7_WRITE_ENABLED | EV7_IRQ);
			ring(SCRATCH_IOVA + FENCE_OFF);
			ring(0);
			ring(f);
			if (r->fence == f) {
				r->fence = 0;
			}
			if (held_here) {
				(*held)++;
			} else {
				(*bare)++;
			}
			continue;
		}
		if (r->id != cur) {
			ring_table_switch(ttbr, s != NULL ? s->asid : 0);
			cur = r->id;
		}
		for (uint32_t i = r->start; i != r->end; i = (i + 1) % RING_WORDS) {
			ring(rp_words[i]);
		}
		r->start = start;
		r->end = ring_at;
		(*ran)++;
	}
	cur_space = cur;
}

static uint64_t ms_since_boot(void);

static bool
gpu_restart(const char *why)
{
	volatile uint32_t *view = fence_view;
	uint32_t done, last, hung, completed, step, status = ~0u, ran = 0, bare = 0, held = 0, n, w0;
	uint64_t t0, ns, second;
	bool retry, faulted;
	bool contain = false;             /* PEER1 1.3: this restart contained a culprit space */
	bool cycled = false;              /* S16 K2 GN-01: this restart ran the CX power cycle (not only the warm reset) */
	uint64_t t_reset = 0, t_replay = 0;
	uint32_t culprit = SPACE_KERNEL, culprit_faults = 0;

	if (!restart_arg || rp == NULL || view == NULL || !api_up || !core_live) {
		return false;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	t0 = mach_absolute_time();
	nanoseconds_to_absolutetime(NSEC_PER_SEC, &second);
	if (restart_last != 0 && t0 - restart_last < second) {
		lck_mtx_unlock(&icegpu_submit_lock);
		return true;                    /* (one a second at most: a second caller finds it done) */
	}
	(void)ifpc_wake();                      /* K1 exit: the restart (core_state, reset, hw_init) runs on a taken vote */
	pend_flush();
	done = view[FENCE_OFF / 4];
	last = last_fence;
	hung = (int32_t)(last - done) > 0 ? done + 1 : 0;
	retry = hung != 0 && hung != rp_retried;
	/*
	 * KBT (27 Nov), icegpu_rpfault=1 (default; 0 = D1 as it was): on sheng's gpuRestart base (D1 above), the hung
	 * submission is not run again when the core's SMMU bank shows a context fault (CB_FSR, read before the reset, which
	 * leaves the SMMU alone): its command stream reached an address its space does not map, so a replay faults the same
	 * way. Amethyst UniXNU-amethyst #3 (a810-no-replay-on-context-fault; facts only): recover() without the hung job's
	 * replay when the context reports a fault. Dropped and written as done, as a second hang of the same fence is.
	 */
	faulted = retry && rpfault_arg != 0 && core_faulted("restart: before the replay decision");
	retry = retry && !faulted;
	/*
	 * PEER1 1.3 (icegpu_restart=3), the containment decision, made here under icegpu_submit_lock before the reset:
	 * the hung fence's space (its record still matches, its root is still the one it submitted on, not already
	 * lost, and no SMMU context fault was read -- a faulted first sight is dropped unmarked, as =1/=2 drop it,
	 * because CB0's FSR alone may not name the faulting space) is the culprit: marked lost, never re-run
	 * (completed = hung), its queued jobs fence-only in restart_replay, innocent jobs replayed. The kernel space
	 * has no gspace and is never contained; an unidentified hang keeps the retry-once way above, unchanged.
	 * No fault counter of the stat line moves for containment (that word purges every client, ours included);
	 * the marking is this restart's own line and the space's faults count.
	 */
	if (restart_arg == 3 && hung != 0 && !faulted) {
		const struct rp_slot *hs = &rp[hung % RP_SLOTS];

		if (hs->fence == hung && hs->id != SPACE_KERNEL) {
			struct gspace *cs = space_get(hs->id);

			if (cs != NULL && cs->pa[0] == hs->ttbr && !cs->lost) {
				cs->lost = 1;
				cs->faults++;
				culprit = hs->id;
				culprit_faults = cs->faults;
				contain = true;
				retry = false;
			}
		}
	}
	/*
	 * S10G K2 (icegpu_restart=4; yz 37f56ffd NativeAdrenoSubmit recover, MIT: only the job the CP stood in is skipped, every
	 * other in-flight job replays, no connection loses its context; Linux msm recover_worker): the hung fence is dropped and
	 * written as done at once (no second run, whatever an SMMU fault read), its space is NOT marked lost, so its later jobs
	 * replay with the rest. A space that hangs again inside 2 s of its last skipped job is contained as =3 does (lost), so a
	 * deterministic hang cannot loop. The kernel space is never contained.
	 */
	if (restart_arg == 4 && hung != 0) {
		const struct rp_slot *hs = &rp[hung % RP_SLOTS];

		retry = false;
		if (hs->fence == hung && hs->id != SPACE_KERNEL) {
			struct gspace *cs = space_get(hs->id);

			if (cs != NULL && cs->pa[0] == hs->ttbr && !cs->lost) {
				uint64_t two_s;

				nanoseconds_to_absolutetime(2 * NSEC_PER_SEC, &two_s);
				if (k4_prev_id == hs->id + 1u && t0 - k4_prev_t < two_s) {
					cs->lost = 1;
					cs->faults++;
					culprit = hs->id;
					culprit_faults = cs->faults;
					contain = true;
				}
				k4_prev_id = hs->id + 1u;
				k4_prev_t = t0;
				k4_keep_id = contain ? 0 : hs->id + 1u;
			}
		}
	}
	rp_retried = retry ? hung : 0;
	completed = hung == 0 ? last : retry ? hung - 1 : hung;
	n = ++restarts;
	if (recover_arg) {
		rec_detected++;
		say("recover: hang detected (%s): fence %u hung of %u outstanding (done %u, last %u), restart %u at %llu ms since boot\n", why,
		    hung, last - done, done, last, n, ms_since_boot());
	}
	say("restart %u (%s): fence %u hung (done %u, last %u): %s\n", n, why, hung, done, last, hung == 0 ?
	    "nothing outstanding" : contain ? "its space is contained (icegpu_restart=3/4), dropped, written as done" :
	    restart_arg == 4 ? "only this job is skipped (icegpu_restart=4), written as done, the rest replays" :
	    retry ? "it runs again once" : faulted ? "SMMU context fault: not replayed (icegpu_rpfault), "
	    "dropped, written as done" : "it hung after its replay: dropped, written as done");
	if (contain) {
		say("restart %u: space %u contained (icegpu_restart=3/4): fence %u dropped, its queued jobs fence-only, "
		    "innocent jobs replayed; space faults %u%s\n", n, culprit, hung, culprit_faults,
		    restart_arg == 4 ? " (a second hang inside 2 s, icegpu_restart=4)" : "");
	}
	core_state("restart");                  /* (where the CP stopped, before the reset clears it) */
	memcpy(rp_words, (const void *)core_ring.va, RING_SIZE);
	w0 = writes;
	wlog_quiet = true;
	t_reset = mach_absolute_time();
	if (restart_arg >= 2) {
		bool collapsed = false;

		step = ~0u;
		if (rec_warm_first && recover_arg) {
			/* S16 K2 GN-01: the warm reset that passed on the Pad (rst1o), steps 1-5; =4's culprit-only replay follows as before */
			step = restart_core(completed, &status);
			if (step == 0) {
				rec_warm_ok++;
				say("recover: warm reset (restart_core, steps 1-5) done, CX kept, %u warm of %u\n", rec_warm_ok,
				    rec_warm_ok + rec_warm_bad);
			} else {
				rec_warm_bad++;
				say("recover: warm reset stopped at step %u (1 GX off, 2/3 GBIF halt, 4 CP_ME_INIT, 5 secure mode): the CX power cycle is next\n", step);
			}
		}
		if (step != 0) {
			rec_cycles++;
			/* STAB (B-S1): no collapse, no reset: every queued submission ends as faulted (3083a739), none replayed.
			 * PEER1 1.3: =3 takes this same cycle (containment chooses WHICH jobs replay, not how the GPU comes back). */
			step = restart_cycle(completed, &status, &collapsed);
			cycled = true;
			if (!collapsed) {
				say("restart %u: cycle: %u queued submission(s) completed as faulted, not replayed\n", n,
				    (uint32_t)(last - completed));
				completed = last;
				view[FENCE_OFF / 4] = view[BV_FENCE_OFF / 4] = last;
				settle();
			}
		}
		if (step != 0) {
			/* the GPU is not back: no register is touched again (cyc_busy stays), submissions refused, waiters let go */
			api_up = 0;
			view[FENCE_OFF / 4] = view[BV_FENCE_OFF / 4] = last;
			restart_arg = 0;
		}
	} else {
		step = restart_core(completed, &status);
	}
	wlog_quiet = false;
	if (step == 0) {
		if (ht_release && ht_fence[0] != 0 && (int32_t)(ht_fence[0] - completed) > 0) {
			view[HT_WORD_OFF / 4] = 1;      /* hang_test 1: the word its replay waits for */
			settle();
		}
		if (aperture_ok) {
			ring_table_switch(table_pa[0], 0);      /* (the kernel's tables first: the CP may stand on a client's) */
		}
		t_replay = mach_absolute_time();
		restart_replay(completed + 1, last, &ran, &bare, &held);
		ring_kick();
	}
	restart_last = mach_absolute_time();
	lck_mtx_unlock(&icegpu_submit_lock);
	thread_wakeup((event_t)&fence_event);
	absolutetime_to_nanoseconds(restart_last - t0, &ns);
	if (step != 0) {
		restart_lost++;
		restart_fails++;
		stat_publish();                 /* KFP: fault_epoch moved (and flag 2 if the GPU is down) */
		if (restart_fails >= 3 && !recover_arg) {
			restart_arg = 0;        /* (S15-G: with icegpu_recover only a failed step gives the GPU up, never a count) */
		}
		if (recover_arg) {
			rec_failed++;
			say("recover: FAILED at reset step %u after %llu us (%s); %u failed, %u recovered\n", step, ns / 1000,
			    restart_arg ? "restarts stay armed" : "the GPU is given up", rec_failed, rec_recovered);
		}
		say("restart %u FAILED at step %u (1 GX off, 2 GX GBIF halt, 3 GBIF halt, 4 CP_ME_INIT, 5 secure mode, 6 cycle: power / "
		    "GMU, 7 cycle: OOB / SMMU) after %llu us; %u failed in a row%s%s\n", n, step, ns / 1000, restart_fails, restart_arg ?
		    "" : ": restarts OFF from here", api_up ? "" : "; THE GPU IS DOWN: submissions refused");
		return false;
	}
	restart_fails = 0;
	restart_done++;
	if (recover_arg) {
		uint64_t reset_ns, replay_ns;

		absolutetime_to_nanoseconds(t_replay - t_reset, &reset_ns);
		absolutetime_to_nanoseconds(restart_last - t_replay, &replay_ns);
		rec_recovered++;
		rec_skipped += hung != 0 && !retry;
		rec_last_us = ns / 1000;
		rec_max_us = rec_last_us > rec_max_us ? rec_last_us : rec_max_us;
		rec_total_us += rec_last_us;
		say("recover: recovered: reset steps %s all done in %llu us (status %#x), replay %llu us (%u replayed, %u by fence only, %u "
		    "held), total %llu us; %u recovered, %u hung jobs skipped\n", cycled ? "(CX cycle, steps 1-7)" : "(reset, steps 1-5)",
		    reset_ns / 1000, status, replay_ns / 1000, ran, bare, held, ns / 1000, rec_recovered, rec_skipped);
	}
	stat_publish();                         /* KFP: suspends moved: a client asks GetStatus again */
	say("restart %u: DONE in %llu us%s: rbbm status %s %#x; %u submission(s) replayed, %u by their fence only, "
	    "%u held (culprit space, icegpu_restart=3); %u hw_init writes not listed; restarts %u\n", n, ns / 1000,
	    cycled ? " (CX power cycle)" : "", cycled ? "before the way down" : "after the reset",
	    status, ran, bare, held, writes - w0, restarts);
	return true;
}

/* P3-1 (thread context: the service's watch): the 10 s line of iceagx_aots, the stamped time against the CPU estimate */
static void
aots_report(void)
{
	uint64_t now = mach_absolute_time(), period, ticks, mx, cpu_ns, mean_us, max_us, stamped_us, cpu_us;
	uint32_t n, missing, bad;
	boolean_t on;

	if (aots_state <= 0 || !api_up || now < aots_next) {
		return;
	}
	nanoseconds_to_absolutetime(10 * NSEC_PER_SEC, &period);
	aots_next = now + period;
	on = ml_set_interrupts_enabled(FALSE);
	lck_spin_lock(&gt_lock);
	gt_account(now);
	n = aots_w_n;
	missing = aots_w_missing;
	bad = aots_w_bad;
	ticks = aots_w_ticks;
	mx = aots_w_max;
	cpu_ns = aots_w_cpu_ns;
	aots_w_n = aots_w_missing = aots_w_bad = 0;
	aots_w_ticks = aots_w_max = aots_w_cpu_ns = 0;
	lck_spin_unlock(&gt_lock);
	ml_set_interrupts_enabled(on);
	if (n + missing + bad == 0) {
		return;
	}
	stamped_us = ticks * 5 / 96;            /* 19.2 MHz: 96 ticks = 5 us */
	mean_us = n != 0 ? stamped_us / n : 0;
	max_us = mx * 5 / 96;
	cpu_us = cpu_ns / 1000;
	printf("iceagx_aots: 10 s: %u jobs stamped (%u without a stamp, %u unreadable), GPU time per job mean %llu.%03llu ms max "
	    "%llu.%03llu ms; stamped %llu us against the CPU estimate %llu us for the same jobs (%llu %%); timeline holds %u jobs\n",
	    n, missing, bad, mean_us / 1000, mean_us % 1000, max_us / 1000, max_us % 1000, stamped_us, cpu_us,
	    stamped_us != 0 ? cpu_us * 100 / stamped_us : 0, aots_head < AOTS_RING ? aots_head : AOTS_RING);
}

/* the service thread's watch (persist_wait, every wake): the interrupt's hang at once, a stall after 500 ms rounds */
static uint64_t hc_next;
static uint32_t hc_irqs, hc_fence, hc_retries, hc_state[4];

static void
hang_check(void)
{
	volatile uint32_t *view = fence_view;
	uint64_t now = mach_absolute_time(), period;
	uint32_t done, st[4];
	bool irq;

	stat_touch();                           /* KFP: the status line follows the fence word even with no interrupt */
	aots_report();                          /* P3-1 (iceagx_aots; returns at once without it) */
	if (!restart_arg || rp == NULL || view == NULL || !api_up) {
		return;
	}
	irq = hang_irqs != hc_irqs;
	if (!irq && now < hc_next) {
		return;
	}
	nanoseconds_to_absolutetime(500 * NSEC_PER_MSEC, &period);
	hc_next = now + period;
	hc_irqs = hang_irqs;
	if (!gate_in()) {
		return;                         /* STAB: a power cycle runs (RedwoodGPU's recover): no register now */
	}
	done = view[FENCE_OFF / 4];
	if ((int32_t)(last_fence - done) > 0 || irq || hang_masked) {
		(void)ifpc_wake();                  /* K1: the GX reads / mask write below (none when idle and unmasked) */
	}
	if ((int32_t)(last_fence - done) <= 0) {
		hc_fence = done;
		hc_retries = 0;
		if (irq) {
			say("restart: RBBM_HANG_DETECT with nothing outstanding: no restart\n");
		} else if (hang_masked) {
			hang_masked = false;    /* (idle now: the interrupt armed again) */
			wr(gpu + 4UL * G8_RBBM_INT_0_MASK, int_mask());
		}
		gate_out();
		return;
	}
	if (irq && (G(G8_RBBM_MISC_STATUS) & 1)) {
		say("restart: RBBM_HANG_DETECT while the SMMU stalls on a fault: no restart (a8xx_fault_detect_irq's rule)\n");
		gate_out();
		return;
	}
	if (!irq) {
		st[0] = G(G8_CP_RB_RPTR);
		st[1] = G(G8_CP_RB_RPTR_BV);
		wr(gpu + 4UL * G8_CP_APERTURE_CNTL_HOST, PIPE_BR << 12);
		st[2] = G(G8_CP_IB1_REM_SIZE);
		st[3] = G(G8_CP_IB2_REM_SIZE);
		wr(gpu + 4UL * G8_CP_APERTURE_CNTL_HOST, PIPE_NONE << 12);
		if (done != hc_fence) {
			hc_fence = done;
			hc_retries = 0;
			memcpy(hc_state, st, sizeof(st));
			gate_out();
			return;
		}
		/*
		 * P3-9 icegpu_acd=1 (Adreno740 a7219e6's method: a sample that finds the CP moving restarts the stall clock): while the ring
		 * / IB progress words keep moving between two 500 ms looks the watch keeps looking, not for three looks only; at most 120
		 * (60 s) as the safety net. Word 0: three, as before.
		 */
		if (memcmp(st, hc_state, sizeof(st)) != 0 && hc_retries < (acd_on() ? 120u : 3u)) {
			if (acd_on() && hc_retries == 3 && ++acd_hc_ext <= 4) {
				say("icegpu_acd: hang check: the IB words still move after 3 looks: looking on (extension %u, at most 120 looks)\n",
				    acd_hc_ext);
			}
			hc_retries++;
			memcpy(hc_state, st, sizeof(st));
			gate_out();
			return;
		}
	}
	gate_out();                             /* (before the restart: a cycle waits for every reader to leave) */
	hc_retries = 0;
	(void)gpu_restart(irq ? "RBBM_HANG_DETECT" : "no progress in 500 ms");
	hc_fence = view[FENCE_OFF / 4];
	hc_next = mach_absolute_time() + period;
}

/*
 * icegpu_hangtest=S (default 0, with icegpu_persist): the tablet's proof of the restart. S s into the service a kernel
 * submission whose IB is a CP_WAIT_REG_MEM on a scratch word nobody writes (the CP waits for ever, as an A8xx hang does).
 * Test 1: the watch restarts the GPU, the restart writes the word, so the hung submission's replay comes back. Test 2
 * (S + 20 s): the word is never written, its replay hangs again, the second restart drops it (written as done). Each
 * has a verdict line 10 s / 15 s later.
 */
static void
hang_test(uint32_t s)
{
	volatile uint32_t *view = fence_view;
	unsigned n = s == hangtest_arg ? 1 : s == hangtest_arg + 20 ? 2 : 0;

	if (view == NULL || !api_up) {
		return;
	}
	if (s == hangtest_arg + 10 || s == hangtest_arg + 35) {
		unsigned k = s == hangtest_arg + 10 ? 1 : 2;
		bool back = ht_fence[k - 1] != 0 && (int32_t)(view[FENCE_OFF / 4] - ht_fence[k - 1]) >= 0;

		uint32_t made = restarts - ht_restarts[k - 1];

		/* STAB: with icegpu_restart=2 a pass also needs every cycle's CX GDSC collapse confirmed (none faulted unreplayed) */
		say("hangtest %u: fence %u %s, word %u, %u restart(s) since (icegpu_restart=%u; CX collapsed %u, not collapsed %u): "
		    "%s\n", k, ht_fence[k - 1], back ? "came back" : "NOT back", view[HT_WORD_OFF / 4], made, restart_arg,
		    cyc_collapsed, cyc_not_collapsed, back && (k == 1 ? view[HT_WORD_OFF / 4] == 1 && made >= 1 : made >= 2) &&
		    cyc_not_collapsed == 0 ? "PASS" : "FAIL");
		return;
	}
	if (n != 0) {
		volatile uint32_t *ib = (volatile uint32_t *)(core_ib.va + HT_IB_OFF);
		uint64_t iova = IB_IOVA + HT_IB_OFF;
		uint32_t k = 0;

		if (rp == NULL) {
			say("hangtest %u: not run: icegpu_restart is off\n", n);
			return;
		}
		view[HT_WORD_OFF / 4] = 0;
		settle();
		ib[k++] = 7u << 28 | 6 | odd_parity(6) << 15 | CP_WAIT_REG_MEM_OP << 16 | odd_parity(CP_WAIT_REG_MEM_OP) << 23;
		ib[k++] = 3u | 1u << 4;         /* WRITE_EQ, POLL_MEMORY */
		ib[k++] = SCRATCH_IOVA + HT_WORD_OFF;
		ib[k++] = 0;
		ib[k++] = 1;                    /* the value nobody writes (the restart does, for test 1) */
		ib[k++] = 0xffffffffu;
		ib[k++] = 16;
		to_memory(core_ib.va + HT_IB_OFF, 64);
		ht_release = n == 1;
		ht_restarts[n - 1] = restarts;
		if (hakios_iceland_gpu_submit(SPACE_KERNEL, &iova, &k, 1, &ht_fence[n - 1]) != 0) {
			say("hangtest %u: the submission was refused\n", n);
			return;
		}
		say("hangtest %u: fence %u: a CP_WAIT_REG_MEM on a word nobody writes: %s\n", n, ht_fence[n - 1], n == 1 ?
		    "the restart writes it, so its replay must come back" : "its replay hangs again, the second restart must drop it");
	}
}

void
hakios_iceland_gpu_space_destroy(uint32_t id)
{
	struct gspace *s = space_get(id);
	uint32_t f;
	bool synced, kept;

	if (s == NULL) {
		return;
	}
	if (cur_space == id) {
		/* the ring back on the kernel's tables before these go */
		if (hakios_iceland_gpu_submit(SPACE_KERNEL, NULL, NULL, 0, &f) != 0 || hakios_iceland_gpu_wait(f, 1000) != 0) {
			say("api: space %u: the ring does not come back to the kernel's tables: its tables are kept\n", id);
			return;
		}
	}
	lck_mtx_lock(&icegpu_submit_lock);
	(void)ifpc_wake();                      /* K1: before the SMMU TLB writes below */
	if (pend_s == s) {
		pend_n = 0;                     /* (its tables go: nothing of theirs is pushed later) */
		pend_s = NULL;
	}
	wr(smmu + SMMU_CB(0) + CB_TLBIASID, s->asid);
	wr(smmu + SMMU_CB(0) + CB_TLBSYNC, 0);
	writes += 2;
	synced = wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000);
	/* PUD-G2, icegpu_tlbkeep=1: a sync that did not finish: the SMMU may still walk these tables: they stay its own */
	kept = !synced && hakios_iceland_gpu_tlbkeep();
	for (unsigned i = 0; !kept && i < (s->n + TABLES_PER_GROUP - 1) / TABLES_PER_GROUP; i++) {
		kmem_free(kernel_map, s->pages[i], TABLES_PER_GROUP * TABLE_BYTES);
	}
	s->used = false;
	lck_mtx_unlock(&icegpu_submit_lock);
	say("api: space %u destroyed (ASID %u invalidated: CB0_TLBIASID + CB0_TLBSYNC written)%s\n", id, s->asid,
	    synced ? "" : kept ? "; THE SYNC DID NOT FINISH: its tables are kept (icegpu_tlbkeep)" :
	    "; THE SYNC DID NOT FINISH (its tables are freed all the same: icegpu_tlbkeep=0)");
}

#if defined(XNU_TARGET_OS_OSX)
/*
 * S11 g6b-1: the GPU half of AGXDeviceUserClient (iokit/Kernel/AGXAccelerator.cpp, NativeAdreno ABI v2). The client is
 * IOKit's; spaces, maps, the ring and its fences stay the stage-6 API above (one space per connection, ASID 2..). These
 * add only what the client needs beyond it: Turnip's submission form (submit_ex `full`, RedwoodGPU's), a buffer's 4 KB
 * pages entered with one table push, a fence looked at without sleeping, the GMU's always-on counter (Linux a2e1ea44d3c3
 * a8xx_gpu.c:1441-1443 reads it high, low, high) and the device facts (below). Every call refuses while the API is down.
 */
bool hakios_iceland_gpu_agx_up(void);
int hakios_iceland_gpu_agx_map(uint32_t id, uint64_t va, const uint64_t *pa, uint32_t pages, bool read_only);
int hakios_iceland_gpu_agx_submit(uint32_t id, const uint64_t *ib, const uint32_t *dwords, uint32_t n, uint32_t *fence);
bool hakios_iceland_gpu_agx_done(uint32_t fence);
uint32_t hakios_iceland_gpu_agx_last(void);
uint32_t hakios_iceland_gpu_agx_retired(void);
void hakios_iceland_gpu_agx_status(uint32_t *lost, uint32_t *back, uint32_t *issued, uint32_t *retired);
uint64_t hakios_iceland_gpu_agx_ticks(void);
void hakios_iceland_gpu_agx_facts(uint32_t *chip, uint64_t *gmem_base, uint64_t *trap, uint64_t *va_start, uint64_t *va_size);
extern void agx_probe_window(void);     /* AGXAccelerator.cpp: the probe's window for the client's self-test (icegpu_run) */

bool
hakios_iceland_gpu_agx_up(void)
{
	return api_up && aperture_ok && fence_view != NULL;
}

int hakios_iceland_gpu_agx_map_cc(uint32_t id, uint64_t va, const uint64_t *pa, uint32_t pages, bool read_only, bool cached);
uint32_t hakios_iceland_gpu_agx_cc(void);

int
hakios_iceland_gpu_agx_map(uint32_t id, uint64_t va, const uint64_t *pa, uint32_t pages, bool read_only)
{
	return hakios_iceland_gpu_agx_map_cc(id, va, pa, pages, read_only, false);
}

/* CHX (G2): cached = write-back inner-shareable PTEs (AGXAccelerator.cpp asks it only while hakios_iceland_gpu_agx_cc() says so) */
int
hakios_iceland_gpu_agx_map_cc(uint32_t id, uint64_t va, const uint64_t *pa, uint32_t pages, bool read_only, bool cached)
{
	int rc = 0;
	uint32_t i = 0;
	const bool big = smmu_blk_on();         /* K07 */

	if (!hakios_iceland_gpu_agx_up() || space_get(id) == NULL || pages == 0) {
		return -1;
	}
	while (i < pages && rc == 0) {
		uint32_t n = 1;

		while (i + n < pages && pa[i + n] == pa[i] + 4096ull * n) {
			n++;                    /* (a physically contiguous run: one call) */
		}
		rc = space_map_big(id, va + 4096ull * i, pa[i], 4096ull * n, read_only, true, cached, big);
		i += n;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	pend_flush();                           /* (the tables in memory before the map is answered) */
	lck_mtx_unlock(&icegpu_submit_lock);
	if (rc != 0) {
		(void)hakios_iceland_gpu_unmap(id, va, 4096ull * i);
	}
	return rc;
}

/*
 * g6b-2 diagnostic switch iceagx_full=0|1 (default 1): 1 is Turnip's submission form (submit_ex `full`: the BR/BV threads,
 * the IFPC markers, the BV fence and CP_WAIT_TIMESTAMP), 0 the kit's own plain form, as the stage-6 API's own submits
 * (hakios_iceland_gpu_submit). Off the default only to tell the form's part in a run: Turnip's IBs need the full form
 * (ipad14h, above), the client self-test's CP_MEM_WRITEs do not.
 */
static bool
agx_full_form(void)
{
	static int full = -1;

	if (full < 0) {
		uint32_t v = 1;

		PE_parse_boot_argn("iceagx_full", &v, sizeof(v));
		full = v != 0;
		if (!full) {
			printf("icegpu: agx: iceagx_full=0: the client's submissions take the kit's plain form\n");
		}
	}
	return full != 0;
}

int
hakios_iceland_gpu_agx_submit(uint32_t id, const uint64_t *ib, const uint32_t *dwords, uint32_t n, uint32_t *fence)
{
	if (!hakios_iceland_gpu_agx_up() || id == SPACE_KERNEL || n == 0) {
		return -1;
	}
	return submit_ex(id, ib, dwords, n, fence, agx_full_form());
}

/* S10G-K1 N3-FE (KERNEL-GAPS.md "K-ready"): the client's submissions end with submit_ex's full-form epilogue (CCU invalidates on BR, the BV CACHE_CLEAN fence, BR's CP_WAIT_TIMESTAMP, the CACHE_CLEAN fence with its interrupt) */
bool
hakios_iceland_gpu_agx_full_epilogue(void)
{
	return agx_full_form();
}

bool
hakios_iceland_gpu_agx_done(uint32_t fence)
{
	volatile uint32_t *view = fence_view;

	return api_up && view != NULL && (int32_t)(view[FENCE_OFF / 4] - fence) >= 0;
}

uint32_t
hakios_iceland_gpu_agx_last(void)
{
	return last_fence;
}

/* w2-vsync: the last fence the GPU wrote back (0 while the API is down), for the display's wait before its CPU copy */
uint32_t
hakios_iceland_gpu_agx_retired(void)
{
	volatile uint32_t *view = fence_view;

	return api_up && view != NULL ? view[FENCE_OFF / 4] : 0;
}

/*
 * NMK (K-NM1, 30 Nov): the counts AGXAccelerator's GetStatus gives (KERN: built in; agx-getstatus=0 refuses), in the ABI's sense
 * (Adreno740 2962e28 NativeAdrenoABI.h:141-144, NativeAdrenoPublish.cpp:381-382): a restart that FAILED is a fault (the GPU
 * did not come back: every connection's context is lost), one DONE a suspend (every connection goes on). Nothing else here
 * loses the GPU's state while the API is up (no IFPC, slumber or system sleep). Plus the fences issued and written back.
 * NMPREP P1 (4 Dec): NativeMetal b17c4b7 reads them so (backend lib.rs:1650-1672: faults changed -> GpuFault + purge,
 * suspends changed -> purge only); Adreno740 a8a41de's record is NativeAdrenoABI.h:148-151.
 */
void
hakios_iceland_gpu_agx_status(uint32_t *lost, uint32_t *back, uint32_t *issued, uint32_t *retired)
{
	*lost = rp != NULL ? restart_lost : 0;
	*back = rp != NULL ? restart_done : 0;
	*issued = last_fence;
	*retired = hakios_iceland_gpu_agx_retired();
}

uint64_t
hakios_iceland_gpu_agx_ticks(void)
{
	uint32_t hi, lo;

	if (!api_up || !gate_in()) {
		return 0;                       /* (STAB: 0 while a power cycle runs, as with the API down) */
	}
	if (!gmu_readable()) {
		gate_out();
		return 0;
	}
	do {
		hi = G(G8_GMU_ALWAYS_ON_COUNTER_H);
		lo = G(G8_GMU_ALWAYS_ON_COUNTER_L);
	} while (hi != G(G8_GMU_ALWAYS_ON_COUNTER_H));
	gate_out();
	return (uint64_t)hi << 32 | lo;
}

/*
 * GetDeviceInfo's facts that live here: the chip id the power-up read (DT 0x44050a01 with the slice count in bits 7:4,
 * Fedora 0x44050a31), the GMEM range base SZ_64M (Linux a2e1ea44d3c3 adreno_gpu.c:386-388 for gen8, a8xx_gpu.c:726-729) and
 * the UCHE trap base (a6xx_gpu.c:2821, a8xx_gpu.c:732-735) this kit programs, and a space's window [4 GB, 8 GB).
 */
void
hakios_iceland_gpu_agx_facts(uint32_t *chip, uint64_t *gmem_base, uint64_t *trap, uint64_t *va_start, uint64_t *va_size)
{
	*chip = chip_id;
	*gmem_base = GMEM_RANGE_MIN;
	*trap = UCHE_TRAP_BASE;
	*va_start = WINDOW_BASE;
	*va_size = WINDOW_SIZE;
}

/*
 * CHX (G2, caihong CH-G2), 29 Nov: does the A840 snoop the CPU's caches through a write-back inner-shareable PTE (PTE_CORE_WB)?
 * Once, when the API is up and before any client, as sheng's coherenceProbe (UniXNU-sheng 993f6bdd package/GpuPowerProbe.cpp
 * :1147-1301, MIT) and caihong's padSelectGpuCoherence / padQualifyImportedReads (breezeczz/UniXNU-caihong 9977d5de
 * package/PadA750Coherence.inc, PadA750ImportedRead.inc, BSD-2-Clause-Patent: a non-cacheable control beside the write-back set,
 * one word per 64-byte line touched in a permuted order so the lines stay dirty, three tries). Two sets of four 4 KB pages of
 * ordinary kernel memory (write-back for the CPU): set 0 mapped PTE_CORE (the control), set 1 PTE_CORE_WB; no page has two GPU
 * attributes; the sources read only. Each try: pages 0 (salt + j) and 2 (salt + 0x4000 + j) written and pushed to memory, then one
 * word of each line of page 0 + 0x2000 (dirty in the CPU's cache, memory still old) and one word of each line of page 3 read (a
 * clean stale line kept); the CP copies page 0 -> 1 and 2 -> 3 of both sets (CP_MEMCPY 0x75 + CP_WAIT_MEM_WRITES 0x12, adreno_pm4.xml
 * A6XX-; Turnip emits CP_MEMCPY on this GPU), each try at GPU addresses of its own.
 *   read:  page 1 after a clean + invalidate: the control holds memory's old words on >= 48 of 64 lines (they were dirty), the WB
 *          set the CPU's new ones on 64 of 64 (the GPU's read found the dirty lines);
 *   write: page 3 read plainly: the control shows the GPU's words on <= 256 of 1024 (the CPU's stale lines were held), the WB set
 *          on all 1024 (the GPU's writes took the CPU's copies away).
 * All four make a pass. Line "icegpu: chx: coherence probe ...". iceagx_ccprobe=1: the line only (log-only). iceagx_cc=2: a pass
 * makes owned buffers IO-coherent (cc_live bit 0, AGXAccelerator.cpp agx_cc_now). iceagx_rosnoop=1: a pass maps GPU-read-only
 * imports of write-back RAM PTE_CORE_WB (bit 1). Anything else: today's mappings. A fence that is not back leaves the space and the
 * pages as they are (never freed: the GPU may still touch them).
 * KIT3 G3, iceagx_rwsnoop=1 (default 0): a pass also maps GPU-WRITABLE imports of write-back RAM PTE_CORE_WB (bit 2) -- the probe's
 * write half is exactly that case (the GPU's writes take the CPU's stale lines away). After yzddmr6/onepluspad-2pro-macos 8e45c11
 * (piano-gpu-cohtest=1: "map GPU-writable shared buffers cached and coherent", level 2: GPU 99 % at 1100 MHz -> 50 % at 443 MHz;
 * BSD-2-Clause-Patent, the rule only) and sheng's way: UniXNU-sheng 9a69dc2d package/GpuPowerProbe.cpp:1146-1156 (BSD-2-Clause-
 * Patent): once both proofs pass, imported user memory -- read-only or not -- is mapped write-back inner-shareable. No new MMIO.
 */
static uint32_t cc_arg, ccprobe_arg, rosnoop_arg, cc_live;
static uint32_t rwsnoop_arg;            /* KIT3 G3 */
#define CC_IOVA                 (WINDOW_BASE + 0x800000ull)
#define CC_IB_IOVA              (CC_IOVA + 0x200000ull)
#define CC_TRIES                3u
#define CP_MEMCPY_OP            0x75u
#define CP_WAIT_MEM_WRITES_OP   0x12u

static uint32_t
cc_pkt7(uint32_t opcode, uint32_t words)
{
	return 7u << 28 | words | odd_parity(words) << 15 | opcode << 16 | odd_parity(opcode) << 23;
}

static void
cc_probe(void)
{
	vm_offset_t set[2] = { 0, 0 }, ibp = 0;
	uint32_t sp = ~0u, f = 0, k[4] = { 0, 0, 0, 0 }, tries = 0, dw = 25, a, s, pg;
	const char *stop = NULL;
	bool pass = false, kept = false;

	if (cc_arg != 2 && ccprobe_arg == 0 && rosnoop_arg == 0 && rwsnoop_arg == 0) {
		return;
	}
	if (kmem_alloc(kernel_map, &set[0], 4 * 4096, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    kmem_alloc(kernel_map, &set[1], 4 * 4096, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    kmem_alloc(kernel_map, &ibp, 4096, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		stop = "no memory";
		goto out;
	}
	if (hakios_iceland_gpu_space_create(&sp) != 0) {
		sp = ~0u;
		stop = "no space";
		goto out;
	}
	for (a = 0; a < CC_TRIES && stop == NULL; a++) {
		volatile uint32_t *ib = (volatile uint32_t *)(ibp + 256 * a);
		uint32_t n = 0;

		for (s = 0; s < 2; s++) {
			const uint64_t base = CC_IOVA + 0x40000ull * a + 0x10000ull * s;

			for (pg = 0; pg < 4 && stop == NULL; pg++) {
				if (space_map_attr(sp, base + 4096ull * pg, kvtophys(set[s] + 4096 * pg), 4096, pg == 0 || pg == 2, true,
				    s == 1) != 0) {
					stop = "map refused";
				}
			}
			for (pg = 0; pg < 4; pg += 2) {
				ib[n++] = cc_pkt7(CP_MEMCPY_OP, 5);
				ib[n++] = 1024;
				ib[n++] = (uint32_t)(base + 4096ull * pg);
				ib[n++] = (uint32_t)((base + 4096ull * pg) >> 32);
				ib[n++] = (uint32_t)(base + 4096ull * (pg + 1));
				ib[n++] = (uint32_t)((base + 4096ull * (pg + 1)) >> 32);
			}
		}
		ib[n++] = cc_pkt7(CP_WAIT_MEM_WRITES_OP, 0);
	}
	if (stop == NULL && space_map_attr(sp, CC_IB_IOVA, kvtophys(ibp), 4096, true, true, false) != 0) {
		stop = "map refused";
	}
	lck_mtx_lock(&icegpu_submit_lock);
	pend_flush();
	lck_mtx_unlock(&icegpu_submit_lock);
	to_memory(ibp, 4096);
	for (a = 0; a < CC_TRIES && stop == NULL && !pass; a++) {
		const uint32_t salt = 0x12500000u + 0x100000u * a;
		const uint64_t ibva = CC_IB_IOVA + 256 * a;

		tries = a + 1;
		for (s = 0; s < 2; s++) {
			volatile uint32_t *p = (volatile uint32_t *)set[s];

			for (uint32_t j = 0; j < 1024; j++) {
				p[j] = salt + j;
				p[1024 + j] = 0;
				p[2048 + j] = salt + 0x4000 + j;
				p[3072 + j] = 0;
			}
			to_memory(set[s], 4 * 4096);
		}
		for (uint32_t line = 0; line < 64; line++) {
			const uint32_t j = ((line * 17 + a) % 64) * 16;

			for (s = 0; s < 2; s++) {
				volatile uint32_t *p = (volatile uint32_t *)set[s];

				p[j] = p[j] + 0x2000;
				(void)p[3072 + j];
			}
		}
		__asm__ volatile ("dsb sy" ::: "memory");
		if (hakios_iceland_gpu_submit(sp, &ibva, &dw, 1, &f) != 0) {
			stop = "submission refused";
			break;
		}
		if (hakios_iceland_gpu_wait(f, 500) != 0) {
			stop = "FENCE NOT BACK in 500 ms (its space and pages kept)";
			kept = true;
			break;
		}
		k[0] = k[1] = k[2] = k[3] = 0;
		for (s = 0; s < 2; s++) {
			volatile uint32_t *p = (volatile uint32_t *)set[s];

			for (uint32_t j = 0; j < 1024; j++) {
				k[2 + s] += p[3072 + j] == salt + 0x4000 + j;
			}
			to_memory(set[s] + 4096, 4096);
			for (uint32_t j = 0; j < 1024; j += 16) {
				k[s] += p[1024 + j] == (s == 0 ? salt + j : salt + 0x2000 + j);
			}
		}
		pass = k[0] >= 48 && k[1] == 64 && k[2] <= 256 && k[3] == 1024;
	}
out:
	if (!kept) {
		if (sp != ~0u) {
			hakios_iceland_gpu_space_destroy(sp);
		}
		for (s = 0; s < 2; s++) {
			if (set[s]) {
				to_memory(set[s], 4 * 4096);
				kmem_free(kernel_map, set[s], 4 * 4096);
			}
		}
		if (ibp) {
			kmem_free(kernel_map, ibp, 4096);
		}
	}
	cc_live = pass ? (cc_arg == 2 ? 1u : 0u) | (rosnoop_arg ? 2u : 0u) : 0u;
	if (rwsnoop_arg != 0) {
		/* KIT3 G3: its own line (the old line below keeps its words); bit 2 only after a pass */
		say("chx: iceagx_rwsnoop=1: the probe %s: GPU-writable imports of write-back RAM %s\n", pass ? "passed" : "did NOT pass",
		    pass ? "mapped write-back inner-shareable (snooped)" : "stay non-cacheable");
		if (pass) {
			cc_live |= 4u;
		}
	}
	say("chx: coherence probe (iceagx_cc=%u iceagx_ccprobe=%u iceagx_rosnoop=%u): try %u of %u: read: control old %u/64 lines, "
	    "WB new %u/64; write: control saw %u/1024, WB saw %u/1024 -> %s; %s\n", cc_arg, ccprobe_arg, rosnoop_arg, tries, CC_TRIES,
	    k[0], k[1], k[2], k[3], stop != NULL ? stop : pass ? "PASS" : "FAIL", !pass ? "nothing changes (non-cacheable PTEs, "
	    "write-combined owned buffers)" : (cc_live & 3) == 0 ? "log only (iceagx_ccprobe=1): nothing changes" : (cc_live & 3) == 3 ?
	    "owned buffers IO-coherent, read-only imports snooped" : (cc_live & 3) == 1 ? "owned buffers IO-coherent" :
	    "read-only imports snooped");
}

uint32_t
hakios_iceland_gpu_agx_cc(void)
{
	return cc_live;
}
#endif /* XNU_TARGET_OS_OSX */

/* the self-test of the API: two spaces, one VA, two pages; 64 submissions; the GPU kept powered between them */
#define T_DATA                  (WINDOW_BASE + 0x0)
#define T_IB                    (WINDOW_BASE + 0x10000)
#define VAL_A                   0xaaaa0001u
#define VAL_B                   0xbbbb0002u

/* the API opened: the CP's SMMU aperture (TrustZone), the fence view, submissions taken from here on */
static bool
api_open(void)
{
	uint64_t answer = ~0ull;
	int32_t r;

	/* adreno_hw_init: TrustZone opens the CP's SMMU aperture for context bank 0 (STAB3: tz_aperture, as before) */
	r = tz_aperture(&answer);
	aperture_ok = r == 0;
	say("api: TZ set_gpu_smmu_aperture(bank 0): returns %d, answer %#llx" SCM_STAT_FMT "%s\n", r, answer, SCM_STAT_ARGS,
	    aperture_ok ? "" :
	    ": per-space submissions refused");
	fence_view = (volatile uint32_t *)ml_io_map_unmappable((vm_offset_t)kvtophys(core_scratch.va), SCRATCH_SIZE,
	    VM_WIMG_WCOMB);
	if (fence_view == NULL) {
		return false;
	}
	/*
	 * The fence words start where the counter starts. core_up's own fences left the word at 2; with no self-test after it
	 * (icegpu_persist) "the last fence" was 16 while the GPU's word said 2, so a RedwoodGPU client that waited for "all
	 * submitted" before submitting anything waited for a fence nobody would write (ipad14n: "redwood: no answer: fence 16
	 * done 2 .. submissions 0"), and RedwoodGPU then stopped waiting for good (gGPUReported). The GPU is idle here.
	 */
	fence_view[FENCE_OFF / 4] = FENCE_START;
	fence_view[BV_FENCE_OFF / 4] = FENCE_START;
	settle();
	last_fence = FENCE_START;
	gt_done = FENCE_START;
	if (restart_arg && rp == NULL) {
		/* kit2 g-gpu D1: the replay's records and the ring's copy (heap, ~44 KB; kept for the boot) */
		rp = kalloc_data((RP_SLOTS + 1) * sizeof(*rp), Z_WAITOK | Z_ZERO);     /* (+1: the restart counts, NMPREP P1) */
		rp_words = kalloc_data(RING_SIZE, Z_WAITOK | Z_ZERO);
		if (rp == NULL || rp_words == NULL) {
			restart_arg = 0;
			rp = NULL;              /* (leaked if half made: never at boot) */
		}
		say("api: hang restart %s (icegpu_restart=0 turns it off)%s\n", !restart_arg ? "OFF: no memory" : restart_arg == 4 ?
	    "ON as a CX power cycle, only the hung job skipped (icegpu_restart=4)" : restart_arg == 3 ?
		    "ON as a CX power cycle with culprit containment (icegpu_restart=3)" : restart_arg == 2 ?
		    "ON as a CX power cycle (icegpu_restart=2)" : "ON",
		    hangtest_arg ? "; icegpu_hangtest set: the restart's proof runs in the service" : "");
	}
	aots_init();                            /* P3-1 (iceagx_aots) */
	api_up = 1;
	stat_publish();                         /* KFP */
	return true;
}

static bool
api_selftest(uint32_t hold)
{
	vm_offset_t page[4] = { 0, 0, 0, 0 };    /* A data, A ib, B data, B ib (16 KB each, 4 KB used) */
	uint32_t a = ~0u, b = ~0u, f = 0, fa = 0, fb = 0, words = 4, ok = 0;
	uint64_t ibva = T_IB, t0, ns;
	bool pass = false;

	if (!api_up && !api_open()) {
		return false;
	}
	for (unsigned i = 0; i < 4; i++) {
		if (kmem_alloc(kernel_map, &page[i], PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
		    KERN_SUCCESS) {
			goto out;
		}
	}
	if (hakios_iceland_gpu_space_create(&a) || hakios_iceland_gpu_space_create(&b) ||
	    hakios_iceland_gpu_map(a, T_DATA, kvtophys(page[0]), 4096, false) ||
	    hakios_iceland_gpu_map(a, T_IB, kvtophys(page[1]), 4096, true) ||
	    hakios_iceland_gpu_map(b, T_DATA, kvtophys(page[2]), 4096, false) ||
	    hakios_iceland_gpu_map(b, T_IB, kvtophys(page[3]), 4096, true)) {
		say("api: spaces / maps not made\n");
		goto out;
	}
	for (unsigned k = 0; k < 2; k++) {
		volatile uint32_t *ib = (volatile uint32_t *)page[1 + 2 * k];

		ib[0] = 7u << 28 | 3 | odd_parity(3) << 15 | CP_MEM_WRITE << 16 | odd_parity(CP_MEM_WRITE) << 23;
		ib[1] = (uint32_t)T_DATA;
		ib[2] = (uint32_t)(T_DATA >> 32);
		ib[3] = k ? VAL_B : VAL_A;
		to_memory(page[1 + 2 * k], 4096);
		to_memory(page[2 * k], 4096);
	}
	/* the same VA in two spaces: each IB writes its own page */
	if (hakios_iceland_gpu_submit(a, &ibva, &words, 1, &fa) || hakios_iceland_gpu_submit(b, &ibva, &words, 1, &fb)) {
		say("api: submissions refused\n");
		goto out;
	}
	if (hakios_iceland_gpu_wait(fb, 1000) != 0) {
		say("api: fence %u NOT back in 1 s (fence now %u)\n", fb, fence_view[FENCE_OFF / 4]);
		core_state("api");
		goto out;
	}
	to_memory(page[0], 4096);
	to_memory(page[2], 4096);
	say("api: fences %u, %u back; space %u's page reads %#x, space %u's %#x (same GPU address %#llx)\n", fa, fb, a,
	    *(volatile uint32_t *)page[0], b, *(volatile uint32_t *)page[2], T_DATA);
	if (*(volatile uint32_t *)page[0] != VAL_A || *(volatile uint32_t *)page[2] != VAL_B) {
		core_faulted("api");
		goto out;
	}
	say("PER-PROCESS ADDRESS SPACES WORK: one GPU address, two pages, switched by the CP (CP_SMMU_TABLE_UPDATE)\n");
	/* 64 submissions alternating between the spaces, each waited on its fence */
	t0 = mach_absolute_time();
	for (unsigned i = 0; i < 64; i++) {
		if (hakios_iceland_gpu_submit(i & 1 ? b : a, &ibva, &words, 1, &f) || hakios_iceland_gpu_wait(f, 1000)) {
			say("api: submission %u (fence %u) failed\n", i, f);
			core_state("api burst");
			goto out;
		}
		ok++;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	say("api: 64 submissions, alternating spaces, each waited: %u ok in %llu us (%llu us each); waits woken by the "
	    "interrupt %u, by the 10 ms re-check %u\n", ok, ns / 1000, ns / 64000, waits_irq, waits_poll);
	/* kept powered between submissions: one a second for `hold` seconds, the GMU's state with it */
	for (uint32_t sec = 1; sec <= hold; sec++) {
		sleep_ms(1000);
		t0 = mach_absolute_time();
		if (hakios_iceland_gpu_submit(sec & 1 ? b : a, &ibva, &words, 1, &f) || hakios_iceland_gpu_wait(f, 1000)) {
			say("api: idle submission %u failed\n", sec);
			goto out;
		}
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
		say("hold %u s: fence %u in %llu us; gx pwr/clk %#x rpmh state %#x busy %#x, interrupts %u\n", sec, f, ns / 1000,
		    G(G8_GMU_PWR_CLK_STATUS), G(G8_GPU_GMU_CX_GMU_RPMH_POWER_STATE), G(G8_GPU_GMU_AO_GPU_CX_BUSY_STATUS),
		    irq_count);
	}
	if (hakios_iceland_gpu_unmap(a, T_DATA, 4096) != 0) {
		goto out;
	}
	pass = true;
out:
	if (a != ~0u) {
		hakios_iceland_gpu_space_destroy(a);
	}
	if (b != ~0u) {
		hakios_iceland_gpu_space_destroy(b);
	}
	if (cur_space != SPACE_KERNEL || (a != ~0u && space_get(a)) || (b != ~0u && space_get(b))) {
		say("api: a space could not be given back: its pages are kept (never freed)\n");
	} else {
		for (unsigned i = 0; i < 4; i++) {
			if (page[i]) {
				kmem_free(kernel_map, page[i], PAGE_SIZE);
			}
		}
	}
	say("api: self-test %s; %u fences in all, waits by interrupt %u, by re-check %u\n", pass ? "PASSED" : "FAILED",
	    last_fence - FENCE_START, waits_irq, waits_poll);
	return pass;
}

/* the API closed: no more submissions; the fence view unmapped (after the self-test, or after /dev/icegpu's service) */
static void
api_down(void)
{
	api_up = 0;
	stat_publish();                         /* KFP: flag 2: the page answers nothing from here on */
	if (fence_view != NULL) {
		/* a waiter still asleep on a fence wakes, sees the API down and leaves before the view goes */
		thread_wakeup((event_t)&fence_event);
		sleep_ms(50);
		ml_io_unmap((vm_offset_t)fence_view, SCRATCH_SIZE);
		fence_view = NULL;
	}
}

/* ---- /dev/icegpu: the API for one userland client at a time (icegpu=6 icegpu_persist=1) --------------------------------- */

/*
 * A first user interface for a userland test tool (userland-ipad/src/icegpu_test.c), the step before an IOKit user
 * client / Turnip back end. One open at a time; the opener gets its own address space (closed with the descriptor).
 * Buffers are kernel pages mapped into that space at addresses the kernel hands out in the 4 GB window; userland fills
 * and reads them with ioctls (copyin / copyout; no user mapping yet). A buffer is freed only after the client's own last
 * fence (data-a-live's buffer-release lesson). Live while the persistent service runs; then the device
 * refuses everything, whatever is still open is torn down, and the kit's way down runs. Commands are logged
 * ("icegpu: dev:"), the ring writes by the API's submit lines.
 */
#include <sys/conf.h>
#include <sys/fcntl.h>
#include <sys/proc.h>
#include <vm/vm_map_xnu.h>
#include <sys/ioccom.h>
#include <miscfs/devfs/devfs.h>

struct icegpu_info {
	uint32_t chip_id, version, ready, gmu_fw;
	uint64_t window_base, window_size;
};
struct icegpu_bo_new {
	uint64_t size;                  /* in: bytes (rounded up to 16 KB) */
	uint64_t gpuva;                 /* out */
	uint32_t flags;                 /* in: 1 = read-only for the GPU */
	uint32_t handle;                /* out */
};
struct icegpu_bo_rw {
	uint32_t handle, pad;
	uint64_t offset, len, uptr;     /* at most 64 KB a call */
};
#define ICEGPU_IB_MAX           8
struct icegpu_submit {
	uint32_t count, fence;          /* in: IBs; out: the fence */
	uint64_t iova[ICEGPU_IB_MAX];
	uint32_t dwords[ICEGPU_IB_MAX];
};
struct icegpu_wait {
	uint32_t fence, ms;
};
#define ICEGPU_INFO             _IOR('G', 1, struct icegpu_info)
#define ICEGPU_BO_NEW           _IOWR('G', 2, struct icegpu_bo_new)
#define ICEGPU_BO_WRITE         _IOW('G', 3, struct icegpu_bo_rw)
#define ICEGPU_BO_READ          _IOW('G', 4, struct icegpu_bo_rw)
#define ICEGPU_SUBMIT           _IOWR('G', 5, struct icegpu_submit)
#define ICEGPU_WAIT             _IOW('G', 6, struct icegpu_wait)
#define ICEGPU_BO_FREE          _IOW('G', 7, uint32_t)
/*
 * interface 2: zero-copy. The client's own memory (16 KB aligned, e.g. posix_memalign / mmap) wired and mapped into its
 * GPU space (data-a-live's bo-import method; mmap of a character device is ENODEV in this XNU). The kernel keeps the CPU
 * caches right around the GPU (it maps with non-cacheable attributes): imported ranges are cleaned + invalidated at every
 * SUBMIT and when a WAIT returns, in the client's own context.
 */
struct icegpu_bo_import {
	uint64_t uptr, size;            /* in: 16 KB aligned */
	uint64_t gpuva;                 /* out */
	uint32_t flags, handle;         /* in: 1 = GPU read-only; out: handle */
};
#define ICEGPU_BO_IMPORT        _IOWR('G', 8, struct icegpu_bo_import)

#define DEV_BOS                 64
#define DEV_BO_MAX              (4u * 1024 * 1024)
static struct {
	vm_offset_t va;                 /* kernel pages, or (imported) the client's address */
	vm_size_t size;
	uint64_t gpuva;
	vm_map_t map;                   /* imported: the client's map (a reference held), else NULL */
} dev_bo[DEV_BOS];
extern uint64_t pmap_find_pa(pmap_t map, addr64_t va);          /* (pmap_paddr_t: osfmk/arm/pmap/pmap.h) */

/* the client's imported ranges through the CPU caches (clean + invalidate by its own addresses), in its context */
static void
dev_sync_imports(void)
{
	for (uint32_t h = 0; h < DEV_BOS; h++) {
		if (dev_bo[h].va != 0 && dev_bo[h].map != NULL && dev_bo[h].map == current_map()) {
			to_memory(dev_bo[h].va, dev_bo[h].size);
		}
	}
}
static LCK_MTX_DECLARE(icegpu_dev_lock, &icegpu_group);
static bool dev_serving, dev_open, dev_node;
static uint32_t dev_space = ~0u, dev_last_fence, dev_cmds;
static uint64_t dev_next_va;
static int dev_major = -1;

static void
dev_bo_free(uint32_t h)
{
	if (dev_bo[h].va == 0) {
		return;
	}
	if (dev_last_fence) {
		(void)hakios_iceland_gpu_wait(dev_last_fence, 1000);     /* the client's own last fence */
	}
	(void)hakios_iceland_gpu_unmap(dev_space, dev_bo[h].gpuva, dev_bo[h].size);
	if (dev_bo[h].map != NULL) {
		kern_return_t kr = vm_map_unwire(dev_bo[h].map, (vm_map_offset_t)dev_bo[h].va,
		    (vm_map_offset_t)(dev_bo[h].va + dev_bo[h].size), TRUE);

		say("dev: import %u unwired (%d)\n", h, kr);
		vm_map_deallocate(dev_bo[h].map);
		dev_bo[h].map = NULL;
	} else {
		kmem_free(kernel_map, dev_bo[h].va, dev_bo[h].size);
	}
	dev_bo[h].va = 0;
}

/* the client's space and buffers gone (close, or the end of the service) */
static void
dev_teardown(const char *why)
{
	for (uint32_t h = 0; h < DEV_BOS; h++) {
		dev_bo_free(h);
	}
	if (dev_space != ~0u) {
		hakios_iceland_gpu_space_destroy(dev_space);
		dev_space = ~0u;
	}
	say("dev: client gone (%s): %u commands, last fence %u\n", why, dev_cmds, dev_last_fence);
	dev_last_fence = 0;
	dev_cmds = 0;
}

static int
icegpu_open(__unused dev_t dev, __unused int flags, __unused int devtype, proc_t p)
{
	int rc = 0;

	lck_mtx_lock(&icegpu_dev_lock);
	if (!dev_serving || !api_up) {
		rc = ENXIO;
	} else if (dev_open) {
		rc = EBUSY;
	} else if (hakios_iceland_gpu_space_create(&dev_space) != 0) {
		rc = ENOMEM;
	} else {
		dev_open = true;
		dev_next_va = WINDOW_BASE;
	}
	lck_mtx_unlock(&icegpu_dev_lock);
	say("dev: open by pid %d: %s (%d), space %d\n", proc_pid(p), rc ? "refused" : "ok", rc, rc ? -1 : (int)dev_space);
	return rc;
}

static int
icegpu_close(__unused dev_t dev, __unused int flags, __unused int devtype, __unused proc_t p)
{
	lck_mtx_lock(&icegpu_dev_lock);
	if (dev_open) {
		dev_teardown("closed");
		dev_open = false;
	}
	lck_mtx_unlock(&icegpu_dev_lock);
	return 0;
}

static int
dev_bo_rw(struct icegpu_bo_rw *a, bool write)
{
	vm_offset_t at;
	int rc;

	if (a->handle >= DEV_BOS || dev_bo[a->handle].va == 0 || dev_bo[a->handle].map != NULL || a->len > 65536 || a->offset > dev_bo[a->handle].size ||
	    a->len > dev_bo[a->handle].size - a->offset) {
		return EINVAL;
	}
	at = dev_bo[a->handle].va + (vm_offset_t)a->offset;
	if (write) {
		rc = copyin((user_addr_t)a->uptr, (void *)at, (vm_size_t)a->len);
		to_memory(at, (vm_size_t)a->len);
	} else {
		to_memory(at, (vm_size_t)a->len);          /* clean (unchanged by us) + invalidate: the GPU's bytes */
		rc = copyout((const void *)at, (user_addr_t)a->uptr, (vm_size_t)a->len);
	}
	return rc;
}

static int
icegpu_ioctl(__unused dev_t dev, u_long cmd, caddr_t data, __unused int fflag, __unused proc_t p)
{
	int rc = 0;

	lck_mtx_lock(&icegpu_dev_lock);
	if (!dev_serving || !dev_open || !api_up) {
		lck_mtx_unlock(&icegpu_dev_lock);
		return ENXIO;
	}
	dev_cmds++;
	switch (cmd) {
	case ICEGPU_INFO: {
		struct icegpu_info *i = (struct icegpu_info *)data;

		i->chip_id = chip_id;
		i->version = 2;
		i->ready = api_up;
		i->gmu_fw = G(G8_GMU_CORE_FW_VERSION);
		i->window_base = WINDOW_BASE;
		i->window_size = WINDOW_SIZE;
		break;
	}
	case ICEGPU_BO_NEW: {
		struct icegpu_bo_new *b = (struct icegpu_bo_new *)data;
		vm_size_t size = round_page((vm_size_t)b->size);
		uint32_t h;

		for (h = 0; h < DEV_BOS && dev_bo[h].va != 0; h++) {
		}
		if (h == DEV_BOS || b->size == 0 || b->size > DEV_BO_MAX || dev_next_va + size > WINDOW_BASE + WINDOW_SIZE) {
			rc = h == DEV_BOS ? ENOSPC : EINVAL;
			break;
		}
		if (kmem_alloc(kernel_map, &dev_bo[h].va, size, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
		    KERN_SUCCESS) {
			dev_bo[h].va = 0;
			rc = ENOMEM;
			break;
		}
		to_memory(dev_bo[h].va, size);
		dev_bo[h].size = size;
		dev_bo[h].gpuva = dev_next_va;
		for (vm_size_t off = 0; off < size && rc == 0; off += PAGE_SIZE) {
			/* a 16 KB kernel page is one physical page: four 4 KB GPU pages */
			if (hakios_iceland_gpu_map(dev_space, dev_bo[h].gpuva + off, kvtophys(dev_bo[h].va + off), PAGE_SIZE,
			    (b->flags & 1) != 0) != 0) {
				rc = ENOMEM;
			}
		}
		if (rc != 0) {
			(void)hakios_iceland_gpu_unmap(dev_space, dev_bo[h].gpuva, size);
			kmem_free(kernel_map, dev_bo[h].va, size);
			dev_bo[h].va = 0;
			break;
		}
		dev_next_va += size + 0x10000;          /* a 64 KB gap: an overrun faults instead of hitting the next buffer */
		b->gpuva = dev_bo[h].gpuva;
		b->handle = h;
		say("dev: buffer %u: %lu bytes at GPU %#llx%s\n", h, (unsigned long)size, b->gpuva, (b->flags & 1) ? ", read-only" :
		    "");
		break;
	}
	case ICEGPU_BO_WRITE:
		rc = dev_bo_rw((struct icegpu_bo_rw *)data, true);
		break;
	case ICEGPU_BO_READ:
		rc = dev_bo_rw((struct icegpu_bo_rw *)data, false);
		break;
	case ICEGPU_SUBMIT: {
		struct icegpu_submit *s = (struct icegpu_submit *)data;

		if (s->count == 0 || s->count > ICEGPU_IB_MAX) {
			rc = EINVAL;
			break;
		}
		for (uint32_t i = 0; i < s->count; i++) {
			if (s->iova[i] < WINDOW_BASE || s->iova[i] + 4ull * s->dwords[i] > WINDOW_BASE + WINDOW_SIZE ||
			    s->dwords[i] == 0 || s->dwords[i] > 0xfffff) {
				rc = EINVAL;
			}
		}
		if (rc == 0) {
			dev_sync_imports();
		}
		if (rc == 0 && hakios_iceland_gpu_submit(dev_space, s->iova, s->dwords, s->count, &s->fence) != 0) {
			rc = EIO;
		}
		if (rc == 0) {
			dev_last_fence = s->fence;
		}
		break;
	}
	case ICEGPU_WAIT: {
		struct icegpu_wait *w = (struct icegpu_wait *)data;

		lck_mtx_unlock(&icegpu_dev_lock);
		rc = hakios_iceland_gpu_wait(w->fence, w->ms > 5000 ? 5000 : w->ms) == 0 ? 0 : ETIMEDOUT;
		lck_mtx_lock(&icegpu_dev_lock);
		if (dev_open) {
			dev_sync_imports();
		}
		lck_mtx_unlock(&icegpu_dev_lock);
		return rc;
	}
	case ICEGPU_BO_IMPORT: {
		struct icegpu_bo_import *b = (struct icegpu_bo_import *)data;
		vm_map_t map = current_map();
		uint32_t h;
		kern_return_t kr;

		for (h = 0; h < DEV_BOS && dev_bo[h].va != 0; h++) {
		}
		if (h == DEV_BOS || b->size == 0 || b->size > DEV_BO_MAX || (b->uptr & PAGE_MASK) || (b->size & PAGE_MASK) ||
		    dev_next_va + b->size > WINDOW_BASE + WINDOW_SIZE) {
			rc = h == DEV_BOS ? ENOSPC : EINVAL;
			break;
		}
		kr = vm_map_wire_kernel(map, (vm_map_offset_t)b->uptr, (vm_map_offset_t)(b->uptr + b->size),
		    VM_PROT_READ | VM_PROT_WRITE, VM_KERN_MEMORY_IOKIT, TRUE);
		if (kr != KERN_SUCCESS) {
			say("dev: import of %#llx (%llu bytes): wiring refused (%d)\n", b->uptr, b->size, kr);
			rc = EFAULT;
			break;
		}
		vm_map_reference(map);
		dev_bo[h].va = (vm_offset_t)b->uptr;
		dev_bo[h].size = (vm_size_t)b->size;
		dev_bo[h].gpuva = dev_next_va;
		dev_bo[h].map = map;
		for (vm_size_t off = 0; off < dev_bo[h].size && rc == 0; off += PAGE_SIZE) {
			uint64_t pa = pmap_find_pa(vm_map_get_pmap(map), (addr64_t)(b->uptr + off));

			if (pa == 0 || hakios_iceland_gpu_map(dev_space, dev_bo[h].gpuva + off, pa & ~(uint64_t)PAGE_MASK,
			    PAGE_SIZE, (b->flags & 1) != 0) != 0) {
				rc = EFAULT;
			}
		}
		if (rc != 0) {
			uint32_t keep = dev_last_fence;

			dev_last_fence = 0;
			dev_bo_free(h);
			dev_last_fence = keep;
			break;
		}
		to_memory(dev_bo[h].va, dev_bo[h].size);
		dev_next_va += dev_bo[h].size + 0x10000;
		b->gpuva = dev_bo[h].gpuva;
		b->handle = h;
		say("dev: import %u: the client's %#llx (%llu bytes) wired, at GPU %#llx%s\n", h, b->uptr, b->size, b->gpuva,
		    (b->flags & 1) ? ", read-only" : "");
		break;
	}
	case ICEGPU_BO_FREE: {
		uint32_t h = *(uint32_t *)data;

		if (h >= DEV_BOS || dev_bo[h].va == 0) {
			rc = EINVAL;
		} else {
			dev_bo_free(h);
		}
		break;
	}
	default:
		rc = ENOTTY;
	}
	lck_mtx_unlock(&icegpu_dev_lock);
	return rc;
}

static const struct cdevsw icegpu_cdevsw = {
	.d_open = icegpu_open, .d_close = icegpu_close, .d_read = eno_rdwrt, .d_write = eno_rdwrt,
	.d_ioctl = icegpu_ioctl, .d_stop = eno_stop, .d_reset = eno_reset, .d_select = eno_select,
	.d_mmap = eno_mmap, .d_strategy = eno_strat, .d_type = 0
};

/* /dev/icegpu live until the run's end; then closed for good, whatever is open torn down */
static volatile bool redwood_stop_asked, redwood_started;  /* (defined with the RedwoodGPU back end below) */
static bool redwood_begin(void);
static void redwood_end(void);
static uint32_t rw_submits_seen(void);
static void redwood_accelerator_say(void);
static bool redwood_plugin_named(void);
static void redwood_plugin_name_again(uint32_t s);
static uint32_t persist;                /* boot-arg icegpu_persist=1 (with icegpu=6): served until the run ends */
static volatile bool persist_stop;      /* the run's end asked for the way down (hakios_iceland_gpu_end) */
static volatile uint32_t kit_phase;     /* 0 not started, 1 coming up, 2 serving (persist), 3 down and done */
static int persist_event;               /* the persistent service sleeps on its address; the run's end wakes it */
static uint32_t metal_arg;              /* boot-arg icegpu_metal=1 (with icegpu_persist=1): name the Metal plug-in */
/* 31hk1 / 31hk2 (the rotated A2D blit, further below) */
static void rot_down_all(void);

static uint64_t
ms_since_boot(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / NSEC_PER_MSEC;
}

/*
 * The same moment as the userland logs see it: ms since the kit was started (hakios_iceland_gpu_init, in
 * redwood_input_init before launchd) and the wall clock (UTC; launchd's lines are local time). mach_absolute_time is
 * the SoC counter, which also counts ABL, U-Boot and the USB staging before this kernel ran.
 */
static uint64_t kit_init_at;

static void
say_when(const char *what)
{
	clock_sec_t secs = 0;
	clock_usec_t usecs = 0;
	uint64_t ns = 0;

	clock_get_calendar_microtime(&secs, &usecs);
	if (kit_init_at != 0) {
		absolutetime_to_nanoseconds(mach_absolute_time() - kit_init_at, &ns);
	}
	say("persist: %s: %llu ms after the kit's start, %02lu:%02lu:%02lu.%03u UTC (counter %llu ms)\n", what,
	    ns / NSEC_PER_MSEC, (unsigned long)(secs / 3600 % 24), (unsigned long)(secs / 60 % 60), (unsigned long)(secs % 60),
	    (unsigned)(usecs / 1000), ms_since_boot());
}

/*
 * What the panel shows, without a photo: every 10 s, 256 points of the console framebuffer (the memory the display scans
 * out; MiniIOMobileFramebuffer copies each swapped surface there) on a 16 x 16 grid, read one word at a time (no memcpy
 * from it): how many are not black, how many colours (up to 16 told apart), how many changed since the last look, the
 * centre and the four quarters' centres. Software or Metal composition alike: with the render server on Metal (kit 3) a
 * screen that is not black and changes is the GPU's drawing reaching the panel.
 */
#include <console/video_console.h>     /* struct vc_info */
extern struct vc_info vinfo;            /* the boot framebuffer, as the text console knows it (video_console.c) */
static uint32_t screen_last[256];

static uint32_t
screen_px(uint32_t x, uint32_t y)
{
	return rd((vm_offset_t)vinfo.v_baseaddr + (vm_offset_t)y * vinfo.v_rowbytes + 4UL * x) & 0xffffff;
}

/* (looked at every second; said every 10 s, or at once when 8 or more points changed, with the boot clock) */
static void
screen_look(uint32_t s)
{
	uint32_t w = (uint32_t)vinfo.v_width, h = (uint32_t)vinfo.v_height, lit = 0, changed = 0, colours[16], n_colours = 0;
	bool more = false;

	if (vinfo.v_baseaddr == 0 || vinfo.v_depth != 32 || w < 16 || h < 16) {
		return;
	}
	for (uint32_t j = 0; j < 16; j++) {
		for (uint32_t i = 0; i < 16; i++) {
			uint32_t p = screen_px((2 * i + 1) * w / 32, (2 * j + 1) * h / 32), k;

			lit += p != 0;
			changed += p != screen_last[16 * j + i];
			screen_last[16 * j + i] = p;
			for (k = 0; k < n_colours && colours[k] != p; k++) {
			}
			if (k == n_colours) {
				if (n_colours < 16) {
					colours[n_colours++] = p;
				} else {
					more = true;
				}
			}
		}
	}
	if (s % 10 != 0 && changed < 8) {
		return;
	}
	/* (ipad14r: 2-4 points lit all run long -- which ones and what colour: the lock screen's clock, or something else) */
	char where[120];
	size_t used = 0;

	where[0] = 0;
	for (uint32_t k = 0; lit != 0 && lit <= 16 && k < 256 && used + 20 < sizeof(where); k++) {
		if (screen_last[k] != 0) {
			used += (size_t)snprintf(where + used, sizeof(where) - used, " %u,%u=%06x", k % 16, k / 16, screen_last[k]);
		}
	}
	say("persist: screen %ux%u at %u s (%llu ms since boot): %u of 256 points not black, %u%s colours, %u changed since the "
	    "last look; centre %06x, quarters %06x %06x %06x %06x%s%s\n", w, h, s, ms_since_boot(), lit, n_colours, more ? "+" : "",
	    changed, screen_px(w / 2, h / 2), screen_px(w / 4, h / 4), screen_px(3 * w / 4, h / 4), screen_px(w / 4, 3 * h / 4),
	    screen_px(3 * w / 4, 3 * h / 4), where[0] ? "; lit (column,row of 16)" : "", where);
}

/*
 * Boot-arg icegpu_dcvs=1 (kit 19c, owner's OK 31 Oct "Go for the speed scaling kit"; with icegpu_persist=1): GPU frequency
 * scaling while the GPU serves, after ShueiTsuki/data-a-live wsl/pandora_gpu.c patch 0198 (same SoC, same Adreno 840;
 * method, code written here). The busy counter of Linux a8xx_gpu_busy: the GMU's CX power counter XOCLK_0 counts XO
 * (19.2 MHz) ticks while the GPU is busy -- three writes, logged, the old values kept and put back at the way down:
 *   GMU_AO_GPU_CX_BUSY_MASK (0x23b0e) = 0xff000000, POWER_COUNTER_SELECT_XOCLK_0 (0x1fc40) low byte = 0x20 (countable 5),
 *   POWER_COUNTER_ENABLE (0x1fc10) = 1.
 * Every 16 ms the frequency that would have kept the window 50 % busy: up at once to the lowest level at or above 1.1 x
 * that, to the top after a window over 85 % busy or 50 ms busy without a break; down one level after 4 windows in a row
 * that needed at most 0.8 x the next lower level (one more right after a step up); 80 ms without work: back to the
 * fixed level (perf index 1). Levels: only this bin's table gmu_up uses (1 .. n_gpu-1; icegpu_dcvs_max=N caps it lower;
 * never above the stock bin's top), each voted as gmu_up votes the fixed level: HFI GX_BW_PERF_VOTE, blocking, with the
 * level's own bus index. Refused unless the GMU firmware is 0x50030021. On any HFI error or timeout: the fixed level
 * voted again and scaling off for the rest of the run. Lines "icegpu: dcvs: " (every change, up to 400, and every 10 s).
 * icegpu_thermal=1 adds a temperature cap on top of all that (the block below the statics): the hottest of the GPU's
 * sensors, one level down every 100 ms from 105 C, the lowest from 115 C, one up a second under 100 C.
 */
static uint32_t dcvs_arg, dcvs_max, dcvs_cur, dcvs_saved[3];
static bool dcvs_on;
static uint64_t dcvs_last_busy, dcvs_last_t, dcvs_idle_since, dcvs_run_ns, dcvs_win_busy, dcvs_win_ns;
static uint64_t dcvs_at[GX_MAX];
static uint32_t dcvs_down, dcvs_hold, dcvs_changes, dcvs_said, dcvs_last_fence;
static uint32_t dcvs_floor_level, dcvs_floor_held;      /* 20u: icegpu_uifloor */
static uint64_t dcvs_ui_window;
/*
 * IRQA (01 Dec), boot-arg icegpu_dcvs_park=1 (default 0: the tick as before): IRQ-PLAN P7. With DCVS on, persist_wait woke
 * every 16 ms (8 with icegpu_dcvs8) forever, about 62 wakes a second at idle. Parked: once the GPU has had no work for 200 ms
 * (dcvs_idle_since) and none was submitted for 200 ms (dcvs_kick_at), the level is back at the fixed one (DCVS's own idle
 * rule after 80 ms) and MINBW, when icegpu_ifpc has it, is voted, the tick sleeps 1 s (the once-a-second rest runs on each
 * of those) until a submission kicks it (dcvs_kick, from submit_ex: the flag taken, persist_event woken). The 1 s timeout
 * is the backstop (IRQ-PLAN §3 P7: a lost kick would hold DCVS at its last level). The first tick after a kick measures
 * the parked span (no work in it) and the next 16 ms window the new work, as after any idle stretch. No register is
 * touched to park or unpark. A line every 10 s with the counts while parking happened: "dcvs: park: ...".
 */
static uint32_t dcvs_park_arg, dcvs_parks, dcvs_parked_ticks;
/*
 * kit1 (25 Nov), boot-arg icegpu_dcvs_pct=<n> (default 1, sheng's rule; 0 = the rule before kit1): a 16 ms window counts
 * as work only when the GPU was busy for n % of it or more, or the ring holds words the CP has not read (our A840's
 * CP_RB_RPTR, 0x806, against ring_at, the WPTR we wrote). Before, any busy tick or any new fence made a window work, and
 * every idle window has a trace of busy time: the 80 ms rest never came, so the GPU stayed off the fixed level at rest.
 * UniXNU-sheng package/GpuPowerProbe.cpp:1941-1948 (its finding, porting.toml "The GPU governor counts a 16 ms window
 * as work only when the GPU was busy for 1 % of it or the ring holds jobs"; run54: 96 % of the time above the floor).
 * The 10 s line counts the faint windows (busy, under n %) and those that were work by the ring alone.
 */
static uint32_t dcvs_pct = 1, dcvs_faint, dcvs_ring;
/*
 * w4-perf, boot-arg ice_floor_yield=1 (default off): the GPU's ui floor yields to the pressure level. The floor is
 * 726 MHz, built in on macOS (icegpu_uifloor); the target removes it at trapping (bsd/dev/hakios_iceland_cpu.c's
 * hakios_iceland_pressure). Yielding only ever lowers a vote, never raises one: the load, the thermal cap and the idle
 * branch still decide below it.
 */
static uint32_t dcvs_yield;
extern uint32_t hakios_iceland_pressure(void);           /* 0 .. 3, the higher of the die's and the shell's pressure */
extern volatile uint32_t hakios_pm_lpm;                   /* G3 icepm_lpm (bsd/dev/hakios_iceland_cpu.c) */

/*
 * w4-perf, boot-arg icegpu_thermal=1 (with icegpu_dcvs=1): the GPU had no thermal input at all -- DCVS followed the busy
 * counter and the ui floor, nothing else -- while Linux on this tablet caps it from the gpuss sensors (thermal-zones
 * gpuss-0..10: passive 105 C with hysteresis 5, cooling device gpu). dcvs_tcap is a level cap started at dcvs_max: the
 * hottest gpuss sensor (tsens5 0-10, hakios_iceland_tsens_group_deci) is read every 6th tick (about 100 ms at the 16 ms
 * one) and the cap goes one level down from 105 C, to the lowest level from 115 C, and one level up a second under 100 C
 * (a missing reading, -1000, rises too: the cap is the load's then). It is only ever a ceiling on the vote: the load,
 * the ui floor and the idle branch still decide below it.
 */
static uint32_t dcvs_thermal, dcvs_tcap, dcvs_tchanges;
static uint32_t dcvs_tcheck;                            /* ticks since the last thermal look */
static uint64_t dcvs_trise_at;                          /* when dcvs_tcap last came up a level */

/*
 * w4-perf, boot-arg icegpu_caps=1 (with icegpu_dcvs=1, default off): the target table's GPU caps by pressure level --
 * 826 MHz at moderate, 726 at heavy, 422 at trapping (hakios_iceland_pressure, bsd/dev/hakios_iceland_cpu.c) -- as a
 * ceiling on every vote of the tick, as dcvs_tcap is: the load, the ui floor and the idle branch still decide below it.
 * dcvs_pcap[p] is the highest level of 1..dcvs_max whose clock is at most that MHz (at least level 1), computed once in
 * dcvs_start; index 0, no pressure, is dcvs_max. dcvs_off / dcvs_end are unchanged: the cap is a vote like the others.
 */
static uint32_t dcvs_caps, dcvs_pcap[4], dcvs_pcap_seen, dcvs_cchanges;
static uint32_t dcvs_gen;               /* STAB: the power cycles DCVS has re-armed after (cyc_gen) */
/* S15-G icegpu_dcvs=2 (header block): yz's window policy (A830Dcvs.cpp, MIT) on our tick; dcvs_sust = its sustain level */
static uint32_t dcvs_full, dcvs_sust, dcvs_sat, dcvs_refused, dcvs_sust_holds, dcvs_noans;
/* S16 K2 GN-05: refused votes in a row, and the cap (icegpu_dcvs_refcap, set in init: 8, 0 off) after which DCVS goes off */
static uint32_t dcvs_ref_run, dcvs_refcap;
/*
 * ELD1 (30 Nov, BRIEF-eld1 items 7 / 8; the words' set: bsd/dev/hakios_iceland_cpu.c hakios_eld_word, iceeld=<bits>):
 * icegpu_dcvs8=1: an 8 ms window instead of 16 (elden drivers/adreno830/A830Dcvs.cpp:80-94 e46c7d4, MIT: windowMs 8, one
 * TE at 120 Hz; its 10 / 14 windows down -> 8 here, the 64 ms of our 4 x 16; the thermal look every 12th window).
 * icegpu_touch=MHz: not under the lowest level at or above MHz for 260 ms after a finger-down frame (A830Dcvs.cpp:82-83:
 * touchBoostKhz 1050000, touchHoldMs 260). icegpu_wake=1: the first work window after more than 50 ms without work holds
 * max(2 x the clock, 578 MHz) for 50 ms (UniXNU-sheng package/GpuPowerProbe.cpp:1996-1999, BSD-2-Clause-Patent). The
 * lower UI floor is the existing icegpu_uifloor=MHz on the line (726 built in). icegpu_ifpc=<bits> (G-4, its first part):
 * 0x2 MINBW -- in DCVS's idle state (80 ms without work, back at the fixed level) the vote carries the bus table's lowest
 * non-zero level instead of the level's own (KGSL GPU_HW_MINBW: gen8_gmu.c:682, :1331-1347, facts only), the level's own
 * again with the first work window; 0x1 arms IFPC: HFI FEATURE_CTRL {IFPC 9, on, hysteresis 0x1680} after the bw table
 * (KGSL adreno_gen8_hfi.c gen8_hfi_start order, adreno_gen8_gmu.c:1956; elden A830Hfi.cpp:481-488) and the CP's power-up
 * register list filled (gen8_3_0's static lists + the per-pipe fault / interrupt masks, adreno_gen8.c:229-470,
 * :1311-1460; layout kgsl_util.h struct cpu_gpu_lock). =1 alone proves the GMU and the CP take IFPC, through a hang
 * restart too, with the OOB GPU vote (core_oob_get) held for life. S10G K1 adds bit 0x4: at DCVS idle the vote is
 * released (core_oob_put, in dcvs_tick) and re-taken before any GX access (ifpc_wake). A refused FEATURE_CTRL is
 * said and the GPU comes up without it (bit 0x1 cleared there, so bit 0x4 alone is never live).
 */
static uint32_t eld_dcvs8, eld_touch_lv, eld_wake, eld_wake_lv, eld_minbw_on, eld_touches, eld_wakes, eld_minbws;
static uint32_t eld_gen;
/*
 * GAIN8 item 7 (8 Dec), icegpu_slumber=<DDR MHz> (code default 0 = as before; NOT built in until the floor is measured):
 * GPU idle slumber with a host DDR floor. Port method: yzddmr6 eb1b431 (+ 4173cfa) (onepluspad-2pro-macos,
 * BSD-2-Clause-Patent; piano's driver idle mode 2 with a host DDR floor: between bursts the GPU votes no bus of its own
 * while the host keeps DDR at a floor its panel scans out from without underruns -- level 8 on THEIR 3392x2400 dual-DSI
 * panel; theirs, not ours). Sheng: nothing (Adreno740 keeps IFPC off). Ours, the vote half only: with the word, ELD1's
 * MINBW (icegpu_ifpc 0x2: in DCVS's idle state, 80 ms without work at the fixed level, the level voted with bus level 0,
 * the same zero bus vote PREPARE_SLUMBER sends, 4173cfa = ours already) is armed, and it is entered only once the CPU
 * governor's MC0 vote carries the floor: this side asks (hakios_iceland_gpu_ddr_floor_kbps), bsd/dev/hakios_iceland_cpu.c
 * ddr_gpu_floor folds it into MC0's one APPS vote while a display is lit and says so (..._ack); the first window with
 * work votes the GPU's own bus again BEFORE the floor is dropped. MC0 (DDR) ONLY: no SH0, no LLCC, no ACV. The floor: a
 * level of OUR GPU bus table (cmd-db, "bus N:" lines), MHz x 3906.25 kB/s; any other value is refused with a line. The
 * value comes from the GAIN8 measurement step (runs/gain8/stage: icedtr's underrun count, the DDR / DCVS / slumber lines,
 * idle and under load, at each candidate floor). GX stays powered (gpu.c "no IFPC / slumber after hw_init"): GX
 * collapse is not part of this. Line "dcvs: slumber: 10 s ..." while armed.
 */
extern volatile uint32_t hakios_iceland_gpu_ddr_floor_kbps, hakios_iceland_gpu_ddr_floor_ack;
static uint32_t slumber_kbps, slumber_mhz, slumber_ins, slumber_waits;
static uint64_t slumber_since, slumber_abs;

/* gmu_up (each power cycle): 0x2 (MINBW) when icegpu_slumber names a level of our bus table, else 0 */
static uint32_t
slumber_arm(void)
{
	uint32_t mhz = 0;

	__atomic_store_n(&hakios_iceland_gpu_ddr_floor_kbps, 0, __ATOMIC_RELEASE);     /* (gmu_up voted the GPU's own bus) */
	if (!PE_parse_boot_argn("icegpu_slumber", &mhz, sizeof(mhz)) || mhz == 0) {
		slumber_kbps = 0;
		return 0;
	}
	const uint32_t kbps = (uint32_t)((uint64_t)mhz * 15625 / 4);      /* MHz x 3906.25, as the bus table */

	for (unsigned i = 1; i < n_bw; i++) {
		if (bw_kbps[i] == kbps) {
			if (slumber_mhz != mhz) {
				say("dcvs: slumber: icegpu_slumber=%u: in DCVS's idle state the GPU votes no bus (MINBW) once the CPU "
				    "governor's MC0 vote holds %u kB/s (bus level %u) while a display is lit\n", mhz, kbps, i);
			}
			slumber_mhz = mhz;
			slumber_kbps = kbps;
			return 2;
		}
	}
	say("dcvs: slumber: icegpu_slumber=%u: not a DDR level of this GPU's bus table (\"bus N:\" lines): refused\n", mhz);
	slumber_kbps = 0;
	return 0;
}

/* GAIN8 item 7: may MINBW start? (asks the CPU governor for the floor first; true without icegpu_slumber) */
static bool
slumber_floor_ready(void)
{
	if (slumber_kbps == 0) {
		return true;
	}
	__atomic_store_n(&hakios_iceland_gpu_ddr_floor_kbps, slumber_kbps, __ATOMIC_RELEASE);
	if (__atomic_load_n(&hakios_iceland_gpu_ddr_floor_ack, __ATOMIC_ACQUIRE) != slumber_kbps) {
		slumber_waits++;
		return false;
	}
	return true;
}

/* GAIN8 item 7: the GPU votes its own bus again (or never went without it): the floor may go */
static void
slumber_floor_drop(uint64_t now)
{
	if (slumber_since != 0) {
		slumber_abs += now - slumber_since;
		slumber_since = 0;
	}
	if (slumber_kbps != 0) {
		__atomic_store_n(&hakios_iceland_gpu_ddr_floor_kbps, 0, __ATOMIC_RELEASE);
	}
}
static uint64_t eld_touch_abs, eld_50ms, eld_wake_until;
extern volatile uint64_t hakios_ui_htouch_at;           /* bsd/dev/hakios_iceland_cpu.c: real or played finger-down */
extern volatile uint64_t hakios_ui_swap_at;             /* the last SwapEnd (iokit/Kernel/MiniIOMobileFramebuffer.cpp) */
extern volatile uint64_t hakios_ui_touch_at;            /* a finger last down (bsd/dev/hakios_iceland_touch.c) */
/* WS1 (01 Dec), iceramp=1 (bsd/dev/hakios_iceland_cpu.c hakios_ui_kick, bit 0 of hakios_ui_ramp): the DCVS tick at once at the
 * start of an animation, and the ui floor also for a key report and a played finger (dcvs_tick) */
extern volatile uint32_t hakios_ui_ramp;
extern volatile uint64_t hakios_ui_hid_at;              /* bsd/dev/hakios_iceland_cpu.c: a key report (NativeIcelandHid) */
void hakios_iceland_gpu_kick(void);
uint32_t hakios_iceland_gpu_cur_mhz(void);
/*
 * APP3 R5 (5 Dec), boot-arg icegpu_dwb=1 (built in =1, pexpert/arm/pe_builtin_args.c; icegpu_dwb=0 = off, the tick exactly as
 * before): GPU boost on display wait. The method is UniXNU-sheng's (875bfbd GpuPowerProbe.cpp gpuDcvsThread + GopFramebuffer
 * 3b1ec23: the display stamps the first swap that waits on the producer's GPU fence and the GPU governor holds a higher level
 * while such waits are recent). Our signal and values, not theirs: our own NativeLegacyDisplay counter native_legacy_direct[13]
 * (iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp:78, :968) counts direct-scanout swaps whose GPU fence wait lasted 8 ms
 * or more -- longer than one refresh of our 120 Hz panel (vsync=120, built in), so the frame missed a flip. When it moved
 * since the last tick, DCVS keeps at least our 826 MHz level (gpu_opps, kaanapali.dtsi gpu_opp_table: the level right above
 * the built-in 726 MHz ui floor, the same 826 icegpu_caps uses) for dcvs_ui_window (our 200 ms ui window). The thermal cap,
 * the pressure caps and ice_floor_yield still win (applied after it). Sheng's 250 ms / 400 ms windows, its 3 % light-load
 * test and the A740 top level are theirs and not used. TO BE MEASURED ON OUR TABLET (PLAN §1b row 5): the swap-to-fence wait
 * distribution at 120 Hz and whether 826 MHz is enough; icegpu_dwb=<MHz> (> 1) on a line sets another target.
 * Lines: "icegpu: dcvs: dwb: ..." once at DCVS start, "icegpu: icegpu_dwb: ..." for the first 64 boosts, and a 10 s count.
 */
extern volatile uint32_t native_legacy_direct[14];
static uint32_t dwb_arg, dwb_level, dwb_seen, dwb_boosts, dwb_win, dwb_held;
static uint64_t dwb_until;
/*
 * PERF1 (8 Dec), TEST ONLY: boot-arg icegpu_fixtest=1 (default 0, not built in, on no install line; for case perf1c) lets
 * kern.icegpu_fixmhz=<MHz> (written by the run's pull as the ssh user, as split-1's kern.icesplit_go) hold DCVS at the lowest
 * level at or above MHz (under icegpu_dcvs_max); 0 gives the level back to DCVS. The method of Linux 3957fe87's test (an
 * ALU-bound pass timed at fixed clocks: devfreq's min_freq / max_freq in sysfs there). The thermal cap and the pressure caps
 * still win (applied after it); the vote is DCVS's own HFI vote: no new write kind. Without the word a write is refused
 * (EPERM) and nothing changes.
 */
static uint32_t fixtest_arg, fixtest_level, fixtest_sets;
/*
 * PERF1 item 3 (8 Dec), boot-arg icegpu_fboost=1 (built in =1, pexpert/arm/pe_builtin_args.c; icegpu_fboost=0 on a line = as
 * before): the fence-deadline boost, one feature in two parts.
 * Sheng's way first: UniXNU-sheng 875bfbd (GpuPowerProbe.cpp gpuDcvsThread + GopFramebuffer 3b1ec23, BSD-2-Clause-Patent):
 * the display stamps a swap that waits on its producer's GPU fence and the GPU governor holds a higher level while such waits
 * are recent (our icegpu_dwb, APP3 R5, is that, counted after the fence came back).
 * Methods: Linux msm devfreq's fence deadline boost (msm_fence.c msm_fence_set_deadline / deadline_work -> msm_devfreq_boost,
 * kept by d6ebe836 "Fence deadlines still boost a late frame"; GPL, method only) and yzddmr6 f442736 (BSD-2-Clause-Patent:
 * "if the fence has not retired 3 ms before that deadline, the clock doubles ... for 50 ms ... Every ceiling still wins");
 * lenzhang 9ca09d8 (NativeGopDisplay GopLateBoost.h, BSD-2-Clause-Patent at that commit, read in runs/portq/m/lenzhang.git:
 * "enter at a 3000 us fence wait", one request per 50 ms, to its GPU governor).
 * (b) the pre-deadline kick: NativeLegacyDisplay's take-up whose own fence is still out 3 ms into its wait names it here
 * (hakios_iceland_gpu_fence_late, the display's work loop, once per take-up); the DCVS tick runs at once and votes the top
 * level (dcvs_max: the owner's "top level for that frame"; Linux / yzddmr6 double the clock) until that fence is back, at
 * most 50 ms (yzddmr6's 50 ms). (a) icegpu_dwb's target: dcvs_level_for(826) sat below the line's icegpu_uifloor=1000
 * (PORTQ: "98 late swaps, 2 ticks held"); with icegpu_fboost=1 a plain icegpu_dwb=1 holds the top level instead (yzddmr6
 * f442736: the boost never under the floor); icegpu_dwb=<MHz> on a line and icegpu_dwb=0 work as before. The thermal cap,
 * the pressure caps and ice_floor_yield (pressure level 3: no boost) still win. No new write kind: DCVS's own HFI vote.
 * Lines: "icegpu: dcvs: fboost: ..." at the start, "icegpu_fboost: ..." for the first 32 boosts, a count every 256 more.
 */
static uint32_t fb_arg, fb_boosts, fb_held, fb_back, fb_timeouts;
static volatile uint32_t fb_target, fb_armed;
static uint64_t fb_until, fb_50ms;
void hakios_iceland_gpu_fence_late(uint32_t target);
/*
 * P123-108 (22 Dec 2026), icesw_run (built in =1; the rule, its reasons and its sources: the block at hakios_ui_slow in
 * bsd/dev/hakios_iceland_cpu.c), the GPU's half: while a slow animation is all the screen shows, the clock rests as soon as the
 * work it was raised for is back, not 200 ms after the picture. kc1: 0.6 ms of work a picture, then about 95 ms at 1000 / 1200 MHz.
 * Only the waiting goes. While anything the GPU was given is not back, the tick decides as before: the ui floor, the wake boost,
 * the load, icegpu_dwb and icegpu_fboost; so a picture's work runs at the clock it always had. At rest the tick parks at once and
 * the next submission wakes it (icegpu_dcvs_park, without which this half stays out), as after 200 ms without work today: what a
 * picture can lose is that wake and one vote, two if the clock is just being let go (kern.icesw_run counts and times the votes), and
 * only one that comes less than 200 ms after the last, which found the clock still up.
 * The work of others is not the animation's: how long the clock waits for more once everything is back depends on the last burst
 * (what the GPU was given until a tick found it all back):
 *    0 ms  a picture's own, alone: a SwapEnd came since it began, nothing ran in the 20 ms before it and it took less than 20 ms;
 *   20 ms  a picture's with other work shortly before it (what a page draws for it), or a long one;
 *   80 ms  one without a SwapEnd (a program that computes, an external display: its pictures are no SwapEnd here), and a picture's
 *          that began 20 to 50 ms after the burst before it did, so in the middle of such work. The idle rule waits as long.
 * So a program or an external display whose work comes less than 80 ms apart keeps its clock as before; only its first job after a
 * picture of the animation can find it at rest. (The SwapEnd follows a picture's last job, in kc1 by 0.14 ms: in the iceft records of
 * 155 old boots more work came between it and the take-up for 13 of 62896 slow pictures.)
 * A swap that waited 8 ms on its fence (icegpu_dwb) keeps its 200 ms. A burst's first look comes after 3 ms, not 8: a small picture
 * is done by then. When a finger or a run of pictures ends the animation, the next 50 ms get the clock it used to hold, the wake
 * boost on top of the ui floor (1200 MHz), not the floor alone.
 * Line "dcvs: run: 10 s ..." with the statistics; kern.icesw_run has the counts since boot.
 */
extern bool hakios_ui_slow(uint64_t now);
extern volatile uint32_t hakios_ui_slow_stat[3];
static uint32_t rest_fence, rest_lets, rest_win, rest_seen;    /* the last fence issued at the last tick; clocks let go: all, this window; pictures at the last line */
/* a slow animation, and work outstanding, at the last tick; that burst of work was alone, or in a row with the one before; the clock is
 * at rest; look again in 3 ms */
static bool rest_slow, rest_open, rest_alone, rest_dense, rest_now, rest_soon;
/* the last tick with work; the one that found the burst, the last one before it, and the burst from whose begin a row is measured */
static uint64_t rest_work_at, rest_began, rest_from, rest_chain, rest_20ms, rest_3ms;
static uint32_t vote_n, vote_max_us;                           /* DCVS's votes: how many, the longest and all their time (what a picture can lose) */
static uint64_t vote_us;

/* WS1: hakios_ui_kick (any thread context): the persistent thread's 16 ms wait ends now, so dcvs_tick runs at once */
void
hakios_iceland_gpu_kick(void)
{
	if (dcvs_on) {
		/*
		 * MERGE (kit2-all): with IRQA's icegpu_dcvs_park=1 a parked tick is unparked as a submission does (dcvs_kick: the
		 * flag taken, the 200 ms no-park window from now), else the wakeup below would run one tick and park again for 1 s.
		 * Without the park word dcvs_kick does nothing.
		 */
		dcvs_kick();
		__atomic_store_n(&dcvs_pend, 1, __ATOMIC_RELEASE);
		thread_wakeup((event_t)&persist_event);
	}
}

/* PERF1 item 3 (the block above fb_arg): the display's take-up still waits on TARGET 3 ms in (its work loop, thread context) */
void
hakios_iceland_gpu_fence_late(uint32_t target)
{
	if (!dcvs_on || fb_arg != 1) {
		return;
	}
	__atomic_store_n(&fb_until, mach_absolute_time() + fb_50ms, __ATOMIC_RELAXED);
	__atomic_store_n(&fb_target, target, __ATOMIC_RELAXED);
	__atomic_store_n(&fb_armed, 1, __ATOMIC_RELEASE);
	hakios_iceland_gpu_kick();
}

/* WS1: the clock DCVS last voted, in MHz (0 without DCVS), for the frame-time probe's "f:" line; read only */
uint32_t
hakios_iceland_gpu_cur_mhz(void)
{
	return dcvs_on && dcvs_cur < GX_MAX ? gpu_mhz[dcvs_cur] : 0;
}

static uint64_t
dcvs_busy_ticks(void)
{
	uint32_t hi = G(G8_GMU_CX_GMU_POWER_COUNTER_XOCLK_0_H), lo = G(G8_GMU_CX_GMU_POWER_COUNTER_XOCLK_0_L);
	uint32_t hi2 = G(G8_GMU_CX_GMU_POWER_COUNTER_XOCLK_0_H);

	if (hi2 != hi) {
		lo = G(G8_GMU_CX_GMU_POWER_COUNTER_XOCLK_0_L);
	}
	return (uint64_t)hi2 << 32 | lo;
}

#if defined(XNU_TARGET_OS_OSX)
/*
 * P123-118 (iceagx_stats, iokit/Kernel/AGXAccelerator.cpp agx_perf_stats): how much of the time since the last look the GPU worked, in
 * percent: DCVS's busy counter, read only when somebody asks. Looks less than 250 ms apart get the same answer, so that two readers
 * do not take each other's time. -1: no answer (without DCVS the counter does not run; a power cycle of the GPU).
 */
static LCK_MTX_DECLARE(load_lock, &icegpu_group);
static uint64_t load_busy, load_at;             /* the counter and the mach time at the last look */
static int load_pct;

int hakios_iceland_gpu_agx_load(void);
int
hakios_iceland_gpu_agx_load(void)
{
	uint64_t busy, t, ns = 0;
	int pct;

	if (!dcvs_on || !api_up || !gate_in()) {
		return -1;
	}
	if (!gmu_readable()) {
		gate_out();
		return -1;
	}
	lck_mtx_lock(&load_lock);
	busy = dcvs_busy_ticks();
	t = mach_absolute_time();
	absolutetime_to_nanoseconds(t - load_at, &ns);
	if (ns >= 250 * NSEC_PER_MSEC) {
		/* (after a power cycle the counter begins at 0 again: what it has since then) */
		const uint64_t work = (busy >= load_busy ? busy - load_busy : busy) * 625 / 12;        /* 52.083 ns an XO tick */

		load_pct = work < ns ? (int)(work * 100 / ns) : 100;
		load_busy = busy;
		load_at = t;
	}
	pct = load_pct;
	lck_mtx_unlock(&load_lock);
	gate_out();
	return pct;
}
#endif

static bool
dcvs_vote(uint32_t level)
{
	static uint32_t vote[4];

	vote[1] = 1;
	vote[2] = level;
	vote[3] = 0;
	for (unsigned i = 1; i < n_bw && !eld_minbw_on; i++) {  /* ELD1 icegpu_ifpc 0x2: bus level 0 while MINBW */
		if (bw_kbps[i] == gpu_kbps[level]) {
			vote[3] = i;
		}
	}
	const uint64_t began = mach_absolute_time();
	uint64_t ns = 0;

	hfi_quiet = true;
	bool ok = hfi_send("GX_BW_PERF_VOTE", 30, vote, 4);
	hfi_quiet = false;
	absolutetime_to_nanoseconds(mach_absolute_time() - began, &ns);        /* P123-108: the time a level change takes */
	vote_n++;
	vote_us += ns / 1000;
	vote_max_us = ns / 1000 > vote_max_us ? (uint32_t)(ns / 1000) : vote_max_us;
	return ok;
}

/* the lowest level up to the cap whose frequency is at least mhz (the cap when none is) */
static uint32_t
dcvs_level_for(uint64_t mhz)
{
	uint32_t l = 1;

	while (l < dcvs_max && gpu_mhz[l] < mhz) {
		l++;
	}
	return l;
}

/* G3 icepm_lpm: the GPU Low Power Mode ceiling in MHz: the lowest GMU level at or above the icegpu_uifloor value (726 MHz built in), so the UI floor stays satisfiable; 0 before DCVS starts */
uint32_t
hakios_iceland_lpm_gpu_mhz(void)
{
	return dcvs_max != 0 ? gpu_mhz[dcvs_floor_level != 0 ? dcvs_floor_level : dcvs_level_for(726)] : 0;
}

static void
dcvs_off(const char *why)
{
	dcvs_on = false;
	eld_minbw_on = 0;                       /* ELD1: the fixed level with its own bus level */
	say("dcvs: OFF (%s): back to the fixed level %u (%u MHz): %s\n", why, fixed_speed, gpu_mhz[fixed_speed],
	    dcvs_vote(fixed_speed) ? "voted" : "NOT voted (the GMU does not answer)");
	slumber_floor_drop(mach_absolute_time());       /* GAIN8 item 7: no MINBW from here, no floor asked */
}

/*
 * S16-K7 / S15-11 (SURV15 FINDINGS, L1-07), part 1: which icegpu_wake value won. PE_parse_boot_argn tries the command line, then the
 * iceset words, then the built-in string, and inside one string the LAST occurrence of a word wins (pexpert/gen/bootargs.c: a match
 * does not stop the scan). The 7.15 built-in string (pe_builtin_args.c) carries icegpu_wake=1 and a line may carry another, so
 * this prints the value in force, the occurrences on the command line (in order) and where the decision came from. LOG ONLY.
 *
 * Part 2, icegpu_wakelow (code default 0 = the old rule since INST17R3C; icegpu_wakelow=1 opts in): the wake boost's target is the LOWEST active A840 OPP
 * of this bin, gpu_mhz[1] (our table gpu_opps = the kaanapali.dtsi gpu_opp_table: opp-160000000, supported-hw 0x0f; read only),
 * not max(2 x the current clock, 578 MHz). Method: yzddmr6/onepluspad-2pro-macos PR 299 (A830Dcvs.cpp checkDeadlineBoost /
 * wantedLevel, MIT; open): a static desktop at 2.7 % GPU busy spent 50.7 % at 660 MHz and 27.2 % at 1100 MHz because a non-input
 * wake boost and the deadline boost doubling stacked; they take the wake boost to the Linux msm_gpu_devfreq floor for 50 ms and
 * compute the doubling without the transient wake boost (Linux a2e1ea44 drivers/gpu/drm/msm/msm_gpu_devfreq.c, facts only).
 * Ours: the wake target read dcvs_cur, which may itself be a boosted level (a fboost's top level, a ui floor, an earlier wake), so
 * a wake right after one doubled it; icegpu_fboost votes dcvs_max outright (it never doubles), so the stacking here is the wake
 * rule alone and it no longer reads dcvs_cur. The 50 ms hold, the idle test and the thermal / pressure caps are unchanged.
 */
static uint32_t eld_wake_low, eld_wake_low_lv;
/*
 * INST17R5 E / F-149 (16 Dec 2026), icegpu_wakend (code default 1; =0 = the r3c rule as before): the wake boost is never doubled. It
 * reconciles icegpu_wakelow's two outcomes: the old rule max(2 x the clock, 578 MHz) stacked on a clock that was itself still
 * boosted (opp PR 299: a static desktop at 2.7 % busy spent 50.7 % at 660 MHz and 27.2 % at 1100 MHz), but the lowest OPP
 * (icegpu_wakelow=1, 160 MHz) made the first frame after the idle spell too slow (cinst17r3b class b 1309 = 18.3 % against r2's 5; opp
 * reverted its own wake floor, 753e85895e). So the target is max(578 MHz, the clock now): the 578 MHz level of OUR gpu_opps table
 * (the old rule's floor, which r2 ran clean) as the floor, never 2 x the clock, so a wake after 50-80 ms of idle on a clock still
 * raised by a ui floor or a touch boost asks for nothing above it. icegpu_wakelow=1 still wins when set (the lowest OPP, opt in).
 * Method: opp PR 299 fe63848a / 753e85895e, A830Dcvs.cpp checkDeadlineBoost / wantedLevel (MIT); Linux msm_gpu_devfreq.c boosts to
 * a fixed floor, not a multiple (facts only). The 50 ms hold, the idle test and the thermal / pressure caps are unchanged.
 */
static uint32_t eld_wake_nd;

static void
wake_say(void)
{
	char vals[16];
	const char *line = PE_boot_args(), *p = line;
	unsigned n = 0, at = 0;
	uint32_t seen = 0, mask = 0;
	const bool found = PE_parse_boot_argn("icegpu_wake", &seen, sizeof(seen));

	vals[0] = 0;
	while (p != NULL && *p != 0 && (p = strnstr(p, "icegpu_wake=", 1024 - (size_t)(p - line))) != NULL) {   /* (BOOT_LINE_LENGTH) */
		p += strlen("icegpu_wake=");
		if (at + 2 < sizeof(vals)) {
			vals[at++] = *p >= '0' && *p <= '9' ? *p : '?';
			vals[at++] = ',';
			vals[at] = 0;
		}
		n++;
	}
	if (at > 0) {
		vals[at - 1] = 0;
	}
	(void)PE_parse_boot_argn("iceeld", &mask, sizeof(mask));
	say("dcvs: wake: icegpu_wake=%u in force (%s; command line: %u occurrence%s%s%s, the last of a string wins; iceeld %#x bit 0x1000 "
	    "%s)\n", eld_wake, found ? (n != 0 ? "value from the command line" : "value from an iceset word or the built-in string") :
	    "no word: iceeld's bit decides", n, n == 1 ? "" : "s", n != 0 ? " = " : "", vals, mask, (mask & 0x1000) != 0 ? "set" : "clear");
}

static void
dcvs_start(void)
{
	PE_parse_boot_argn("icegpu_dcvs", &dcvs_arg, sizeof(dcvs_arg));
	if (dcvs_arg == 0) {
		return;
	}
	if (fw_version != 0x50030021) {
		say("dcvs: REFUSED: GMU firmware %#x, not 0x50030021 (the vendor 5.3.33 this kit was checked with)\n", fw_version);
		return;
	}
	if (fixed_speed == 0 || fixed_speed >= n_gpu) {
		say("dcvs: REFUSED: no fixed level to fall back to (%u)\n", fixed_speed);
		return;
	}
	dcvs_max = n_gpu - 1;
	PE_parse_boot_argn("icegpu_dcvs_max", &dcvs_max, sizeof(dcvs_max));
	dcvs_max = dcvs_max < 1 ? 1 : dcvs_max > n_gpu - 1 ? n_gpu - 1 : dcvs_max;
	if (acd_cap != 0 && dcvs_max > acd_cap) {       /* P3-9 icegpu_acd=1: the handshake failed, no level above the fastest ACD-free one */
		say("icegpu_acd: dcvs max %u capped to %u\n", dcvs_max, acd_cap);
		dcvs_max = acd_cap;
	}
	dcvs_full = dcvs_arg >= 2;      /* S15-G: icegpu_dcvs=2 (=1 stays our governor) */
	if (dcvs_full) {
		dcvs_sust = dcvs_level_for(826);
		say("dcvs: full: icegpu_dcvs=2: yz's window policy; sustain level %u MHz (level %u of %u); a refused vote is kept and voted "
		    "again, one with no answer asks the recovery%s\n", gpu_mhz[dcvs_sust], dcvs_sust, dcvs_max,
		    restart_arg >= 2 ? "" : " (not armed: icegpu_restart < 2, so DCVS goes off as before)");
	}
	PE_parse_boot_argn("icegpu_dcvs_pct", &dcvs_pct, sizeof(dcvs_pct));    /* kit1: sheng's 1 % rule (0: the old one) */
	dcvs_pct = dcvs_pct > 100 ? 100 : dcvs_pct;
	say("dcvs: a window is work at %s\n", dcvs_pct != 0 ? "n % busy or ring words pending (icegpu_dcvs_pct)" :
	    "any busy tick or a new fence (icegpu_dcvs_pct=0)");
	/* w4-perf: the temperature cap (dcvs_tick): parsed here, where dcvs_max is final */
	dcvs_tcap = dcvs_max;
	dcvs_thermal = hakios_iceland_thermal_arg("icegpu_thermal", 1);
	if (dcvs_thermal != 0) {
		say("dcvs: thermal: icegpu_thermal=1: the hottest gpuss sensor (tsens5 0-10) caps the level: one down every 100 ms "
		    "from 105 C (Linux's gpuss alert0), the lowest from 115 C, one up a second under 100 C\n");
	}
	/* w4-perf: the pressure level's caps (dcvs_pcap, the block above the statics); parsed here, where dcvs_max is final */
	dcvs_caps = hakios_iceland_thermal_arg("icegpu_caps", 1);
	if (dcvs_caps != 0) {
		static const uint32_t cap_mhz[3] = { 826, 726, 422 };

		dcvs_pcap[0] = dcvs_max;
		for (uint32_t p = 1; p <= 3; p++) {
			uint32_t l = 1;

			for (uint32_t k = 1; k <= dcvs_max; k++) {
				if (gpu_mhz[k] <= cap_mhz[p - 1]) {
					l = k;
				}
			}
			dcvs_pcap[p] = l;
		}
		dcvs_pcap_seen = dcvs_pcap[0];
		say("dcvs: caps: icegpu_caps=1: at most %u / %u / %u MHz at pressure level 1 / 2 / 3\n", gpu_mhz[dcvs_pcap[1]],
		    gpu_mhz[dcvs_pcap[2]], gpu_mhz[dcvs_pcap[3]]);
	}
	dcvs_saved[0] = G(G8_GPU_GMU_AO_GPU_CX_BUSY_MASK);
	dcvs_saved[1] = G(G8_GMU_CX_GMU_POWER_COUNTER_SELECT_XOCLK_0);
	dcvs_saved[2] = G(G8_GMU_CX_GMU_POWER_COUNTER_ENABLE);
	say("dcvs: the busy counter (found: CX busy mask %#x, XO counter 0 select %#x, counter enable %#x)\n", dcvs_saved[0],
	    dcvs_saved[1], dcvs_saved[2]);
	W_G(G8_GPU_GMU_AO_GPU_CX_BUSY_MASK, 0xff000000u);
	W_G(G8_GMU_CX_GMU_POWER_COUNTER_SELECT_XOCLK_0, (dcvs_saved[1] & ~0xffu) | 0x20u);
	W_G(G8_GMU_CX_GMU_POWER_COUNTER_ENABLE, 1);
	dcvs_cur = fixed_speed > dcvs_max ? dcvs_max : fixed_speed;
	{
		uint32_t mhz = 0;

		PE_parse_boot_argn("icegpu_uifloor", &mhz, sizeof(mhz));
		nanoseconds_to_absolutetime(200 * NSEC_PER_MSEC, &dcvs_ui_window);
		dcvs_floor_level = mhz != 0 ? dcvs_level_for(mhz) : 0;
		if (dcvs_floor_level != 0) {
			say("dcvs: ui floor %u MHz (level %u) while a SwapEnd or a finger down came in the last 200 ms (icegpu_uifloor=%u)\n",
			    gpu_mhz[dcvs_floor_level], dcvs_floor_level, mhz);
		}
	}
	/* ELD1 (the block above eld_dcvs8): the 8 ms window, the touch and wake boosts, MINBW */
	{
		const uint32_t touch_mhz = hakios_eld_word("icegpu_touch", 0x800, 1050, 0);

		eld_dcvs8 = hakios_eld_word("icegpu_dcvs8", 0x400, 1, 0);
		eld_touch_lv = touch_mhz != 0 ? dcvs_level_for(touch_mhz) : 0;
		eld_wake = hakios_eld_word("icegpu_wake", 0x1000, 1, 0);
		nanoseconds_to_absolutetime(260 * NSEC_PER_MSEC, &eld_touch_abs);   /* (eld_ifpc: parsed in gmu_up) */
		nanoseconds_to_absolutetime(50 * NSEC_PER_MSEC, &eld_50ms);
		/* S16-K7 / S15-11 (the block above wake_say): part 1 the log, part 2 icegpu_wakelow (code default 0 = the old rule, =1 opt in) */
		/* INST17R3C: code default 0: cinst17r3b class b 1309 (18.3 %) vs r2 5 with the wake target at 160 MHz; opp reverted its wake floor 753e85895e */
		eld_wake_low = 0;
		(void)PE_parse_boot_argn("icegpu_wakelow", &eld_wake_low, sizeof(eld_wake_low));
		eld_wake_low_lv = dcvs_level_for(gpu_mhz[1]);
		eld_wake_nd = 0;                /* INST17R5D: code default 0 (no RAM run measured a gain; r3c class b lesson); icegpu_wakend=1 = never doubled */
		(void)PE_parse_boot_argn("icegpu_wakend", &eld_wake_nd, sizeof(eld_wake_nd));
		eld_wake_nd = eld_wake_nd != 0;
		wake_say();
		say("dcvs: wake: icegpu_wakend=%u: %s\n", eld_wake_nd, eld_wake_low != 0 ? "inactive (icegpu_wakelow=1 decides: the lowest OPP)" :
		    eld_wake_nd != 0 ? "the target is max(578 MHz level, the clock now): never 2 x the clock" : "off: max(2 x the clock, 578 MHz) as before");
		say("dcvs: wake: icegpu_wakelow=%u: the wake boost's target is %s (level %u, %u MHz of %u; table's lowest OPP %u MHz)\n",
		    eld_wake_low, eld_wake_low != 0 ? "the lowest A840 OPP" : "max(2 x the clock, 578 MHz) as before", eld_wake_low != 0 ? eld_wake_low_lv : 0,
		    eld_wake_low != 0 ? gpu_mhz[eld_wake_low_lv] : 0, gpu_mhz[dcvs_max], gpu_mhz[1]);
		if (eld_dcvs8 | eld_touch_lv | eld_wake | eld_ifpc) {
			say("dcvs: eld: %u ms, touch %u, wake %u, ifpc %#x\n", eld_dcvs8 ? 8 : 16,
			    eld_touch_lv ? gpu_mhz[eld_touch_lv] : 0, eld_wake, eld_ifpc);
		}
	}
	/* APP3 R5 icegpu_dwb (the block above dwb_arg): parsed here, where dcvs_max and dcvs_ui_window are final */
	dwb_arg = 0;
	PE_parse_boot_argn("icegpu_dwb", &dwb_arg, sizeof(dwb_arg));
	/* PERF1 item 3 icegpu_fboost (the block above fb_arg): parsed before icegpu_dwb, whose plain =1 it raises to the top */
	fb_arg = 0;
	PE_parse_boot_argn("icegpu_fboost", &fb_arg, sizeof(fb_arg));
	nanoseconds_to_absolutetime(50 * NSEC_PER_MSEC, &fb_50ms);
	__atomic_store_n(&fb_armed, 0, __ATOMIC_RELAXED);
	if (fb_arg == 1) {
		say("dcvs: fboost: icegpu_fboost=1: a take-up whose GPU fence is still out 3 ms into its wait holds the top level "
		    "%u MHz (level %u) until that fence is back (at most 50 ms); icegpu_dwb=1 holds the top level too\n",
		    gpu_mhz[dcvs_max], dcvs_max);
	}
	if (dwb_arg != 0) {
		dwb_level = dwb_arg > 1 ? dcvs_level_for(dwb_arg) : fb_arg == 1 ? dcvs_max : dcvs_level_for(826);
		dwb_seen = native_legacy_direct[13];
		dwb_until = 0;
		say("dcvs: dwb: icegpu_dwb=%u: a direct swap that waited 8 ms or more on its GPU fence holds at least %u MHz (level %u) "
		    "for 200 ms\n", dwb_arg, gpu_mhz[dwb_level], dwb_level);
	}
	/* PERF1 icegpu_fixtest (test only, the block below dwb_until): parsed here, where dcvs_max is final */
	fixtest_arg = 0;
	fixtest_level = 0;
	PE_parse_boot_argn("icegpu_fixtest", &fixtest_arg, sizeof(fixtest_arg));
	if (fixtest_arg == 1) {
		say("dcvs: fixtest: icegpu_fixtest=1 (TEST): kern.icegpu_fixmhz=<MHz> holds a level, 0 gives it back\n");
	}
	/* w4-perf: the ui floor yields (see dcvs_yield above); parsed here, where the floor itself is settled */
	dcvs_yield = hakios_iceland_thermal_arg("ice_floor_yield", 1);
	if (dcvs_yield != 0) {
		say("dcvs: ui floor yields: off at pressure level 3 (ice_floor_yield=1)\n");
	}
	dcvs_last_busy = dcvs_busy_ticks();
	dcvs_last_t = dcvs_idle_since = mach_absolute_time();
	dcvs_trise_at = dcvs_last_t;            /* w4-perf: the thermal cap's first rise needs a second from here */
	dcvs_last_fence = last_fence;
	PE_parse_boot_argn("icegpu_dcvs_park", &dcvs_park_arg, sizeof(dcvs_park_arg));     /* IRQA (the block above) */
	if (dcvs_park_arg != 0) {
		say("dcvs: park: icegpu_dcvs_park=1: the tick sleeps 1 s after 200 ms without work, back at the fixed level; a "
		    "submission wakes it\n");
	}
	nanoseconds_to_absolutetime(20 * NSEC_PER_MSEC, &rest_20ms);    /* P123-108 (the block above rest_fence) */
	nanoseconds_to_absolutetime(3 * NSEC_PER_MSEC, &rest_3ms);
	rest_fence = last_fence;
	rest_work_at = dcvs_last_t;
	dcvs_on = true;
	sleep_ms(20);
	say("dcvs: ON: levels 1..%u (%u..%u MHz), every 16 ms, from %u MHz; counter %llu -> %llu in 20 ms\n", dcvs_max,
	    gpu_mhz[1], gpu_mhz[dcvs_max], gpu_mhz[dcvs_cur], dcvs_last_busy, dcvs_busy_ticks());
	dcvs_last_busy = dcvs_busy_ticks();
	dcvs_last_t = mach_absolute_time();
#if defined(XNU_TARGET_OS_OSX)
	lck_mtx_lock(&load_lock);
	load_busy = dcvs_last_busy;             /* P123-118: the first look counts from here */
	load_at = dcvs_last_t;
	lck_mtx_unlock(&load_lock);
#endif
}

/*
 * S15-G icegpu_dcvs=2: the decision of one window, yz's A830Dcvs::decide (5c7882b4, MIT; Copyright the yzddmr6 authors),
 * adapted: busy in per mille of the window; demand = this level's MHz x busy / 0.75; busy >= 0.90: at least two levels up and
 * at least the level of demand x 1.25, else demand above the level: the lowest level >= demand x 1.1; one level down after 4
 * windows (6 right after a step up, dcvs_hold) of demand <= 0.85 x the next lower level (above the sustain level: <= that
 * level). A burst stops at the sustain level: past it only 12 saturated windows in a row allow one level more. Our numbers:
 * yz's sustain is 734 MHz of its 1100 top (A830 table), ours is the level at 826 MHz (the level above our 726 MHz ui floor,
 * the one icegpu_caps / icegpu_dwb already use) under icegpu_dcvs_max; the idle branch is ours (back to the fixed level after
 * 80 ms, not yz's 64 ms to a 160 MHz floor: our fixed level is the GPU's floor for the display). The window is our 16 / 8 ms
 * tick (yz: two display TEs); no temperature rule here (ours stays in dcvs_tick, dcvs_tcap: nothing else limits this GPU).
 */
static uint32_t
dcvs_full_want(uint64_t busy_ns, uint64_t ns, bool active, uint64_t t)
{
	const uint64_t pm = busy_ns * 1000 / ns, cur_mhz = gpu_mhz[dcvs_cur], demand = cur_mhz * pm / 750;
	uint32_t want = dcvs_cur;

	if (!active) {
		uint64_t idle;

		absolutetime_to_nanoseconds(t - dcvs_idle_since, &idle);
		if (idle >= 80 * NSEC_PER_MSEC && dcvs_cur != fixed_speed && fixed_speed <= dcvs_max) {
			want = fixed_speed;
		}
		dcvs_sat = 0;
		return want;
	}
	dcvs_sat = pm >= 900 && dcvs_cur >= dcvs_sust ? dcvs_sat + 1 : 0;
	if (pm >= 900) {
		const uint32_t jump = dcvs_cur + 2 > dcvs_max ? dcvs_max : dcvs_cur + 2, lv = dcvs_level_for(demand * 1250 / 1000);

		want = jump > lv ? jump : lv;
	} else if (demand > cur_mhz) {
		want = dcvs_level_for(demand * 1100 / 1000);
	} else if (dcvs_cur > 1) {
		const uint64_t below = gpu_mhz[dcvs_cur - 1];

		if (demand * 1000 <= below * (dcvs_cur > dcvs_sust ? 1000u : 850u)) {
			if (++dcvs_down >= 4 + 2 * dcvs_hold) {
				want = dcvs_cur - 1;
			}
		} else {
			dcvs_down = 0;
		}
	}
	if (want > dcvs_sust && want > dcvs_cur) {
		if (dcvs_cur < dcvs_sust) {
			want = dcvs_sust;
		} else if (dcvs_sat >= 12) {
			want = dcvs_cur + 1 > dcvs_max ? dcvs_max : dcvs_cur + 1;
			dcvs_sat = 0;
		} else {
			want = dcvs_cur;
			dcvs_sust_holds++;
		}
	}
	return want;
}

static void
dcvs_tick(void)
{
	uint64_t busy, t, ns, busy_ns, need;
	uint32_t want;
	bool active;

	if (!dcvs_on) {
		return;
	}
	busy = dcvs_busy_ticks();
	t = mach_absolute_time();
	absolutetime_to_nanoseconds(t - dcvs_last_t, &ns);
	busy_ns = (busy - dcvs_last_busy) * 625 / 12;   /* 52.083 ns an XO tick */
	busy_ns = busy_ns > ns ? ns : busy_ns;
	const uint64_t looked = dcvs_last_t;            /* (P123-108: the tick before this one) */

	dcvs_last_busy = busy;
	dcvs_last_t = t;
	if (ns == 0) {
		return;
	}
	dcvs_win_busy += busy_ns;
	dcvs_win_ns += ns;
	dcvs_at[dcvs_cur] += ns;
	if (dcvs_pct == 0) {
		active = busy_ns > 0 || last_fence != dcvs_last_fence;
	} else {
		/* kit1, sheng's rule (the block above the statics): n % busy, or words in the ring */
		active = busy_ns * 100 >= ns * dcvs_pct;
		/* K1: with IFPC live the tick reads the ring's RPTR shadow in memory (scratch +0, as sheng's ringPendingNoMmio), never GX */
		if (!active && ((IFPC_LIVE() && fence_view != NULL) ? fence_view[0] : G(G8_CP_RB_RPTR)) != ring_at) {
			active = true;
			dcvs_ring++;
		}
		dcvs_faint += busy_ns > 0 && busy_ns * 100 < ns * dcvs_pct;
	}
	dcvs_last_fence = last_fence;
	/* P123-108 (the block above rest_fence): is everything the GPU was given back, and what kind of burst was it? */
	volatile uint32_t *word = fence_view;
	const uint32_t done = word != NULL ? word[FENCE_OFF / 4] : 0;

	__atomic_thread_fence(__ATOMIC_ACQUIRE);        /* (the fence word first: a submission in between leaves the two apart) */
	const uint32_t issued = __atomic_load_n(&last_fence, __ATOMIC_RELAXED);
	const bool back = word != NULL && done == issued;

	if (issued != rest_fence && !rest_open) {
		rest_alone = t - rest_work_at >= rest_20ms;
		if (t - rest_chain >= rest_20ms) {      /* (nearer ones belong together: a picture of two jobs, many small jobs) */
			rest_dense = t - rest_chain <= eld_50ms;
			rest_chain = t;
		}
		rest_began = t;
		rest_from = looked;
	} else if (rest_open && t - rest_began >= rest_20ms) {
		rest_alone = false;
	}
	if (issued != rest_fence || rest_open) {
		rest_work_at = t;
	}
	rest_fence = issued;
	rest_open = !back;
	const bool slow = dcvs_park_arg != 0 && fixed_speed <= dcvs_max && hakios_ui_slow(t);
	const bool slow_over = rest_slow && !slow;

	rest_slow = slow;
	need = busy_ns * gpu_mhz[dcvs_cur] * 2 / ns;    /* MHz that would have kept the window 50 % busy */
	dcvs_run_ns = busy_ns * 100 >= ns * 95 ? dcvs_run_ns + ns : 0;
	want = dcvs_cur;
	if (dcvs_full) {
		want = dcvs_full_want(busy_ns, ns, active, t);
	} else if (busy_ns * 100 > ns * 85 || dcvs_run_ns >= 50 * NSEC_PER_MSEC) {
		want = dcvs_max;
	} else if (dcvs_level_for(need * 11 / 10) > dcvs_cur) {
		want = dcvs_level_for(need * 11 / 10);
	} else if (active) {
		if (dcvs_cur > 1 && need * 10 <= (uint64_t)gpu_mhz[dcvs_cur - 1] * 8) {
			if (++dcvs_down >= (eld_dcvs8 ? 8 : 4) + dcvs_hold) {   /* (ELD1 icegpu_dcvs8: the same 64 ms) */
				want = dcvs_cur - 1;
			}
		} else {
			dcvs_down = 0;
		}
	} else {
		uint64_t idle;

		absolutetime_to_nanoseconds(t - dcvs_idle_since, &idle);
		if (idle >= 80 * NSEC_PER_MSEC && dcvs_cur != fixed_speed && fixed_speed <= dcvs_max) {
			want = fixed_speed;
		}
	}
	/* ELD1 icegpu_wake: the first work window after more than 50 ms without work opens a 50 ms wake boost */
	if (eld_wake != 0 && active && t - dcvs_idle_since > eld_50ms) {
		eld_wake_until = t + eld_50ms;
		eld_wake_lv = eld_wake_low != 0 ? eld_wake_low_lv :     /* S16-K7 / S15-11 icegpu_wakelow: never from dcvs_cur */
		    eld_wake_nd != 0 ? dcvs_level_for(gpu_mhz[dcvs_cur] > 578u ? gpu_mhz[dcvs_cur] : 578u) :   /* INST17R5 E: never doubled */
		    dcvs_level_for(2u * gpu_mhz[dcvs_cur] > 578u ? 2u * gpu_mhz[dcvs_cur] : 578u);
		eld_wakes++;
	}
	const uint64_t idle_for = t - dcvs_idle_since;  /* (ELD1 MINBW: how long without work, before this window) */
	if (active) {
		dcvs_idle_since = t;
	}
	/*
	 * w4-perf, icegpu_thermal=1: the temperature cap, every 6th tick (about 100 ms at the 16 ms one). 105 C is Linux's
	 * gpuss passive trip (alert0; hysteresis 5) on this tablet, and CPUSCALE2 W7/R12: the lowest level is now
	 * reserved for the DT's gpuss hot trip itself, 120000 mC (kaanapali-oneplus-iceland.flat.dts gpuss-0-hot
	 * :9491-9495, hysteresis 5000; alert0 105000 at :9484-9489, critical 125000 at :9497-9501) -- it was an
	 * invented 115 C cliff from whatever level the cap had reached straight to level 1 in one check (tb710fu's
	 * complaint shape). Between 105 and 120 C the cap now steps down one level per check through the whole
	 * band, as the CPU side stages 105/112/114. The way back up is one level a second -- the CPU governor's
	 * rate, slow enough that a boost does not run into the next look. A change is said once, with the reading
	 * and the level it leaves the cap at (at most 100 lines).
	 */
	if (dcvs_thermal != 0 && ++dcvs_tcheck >= (eld_dcvs8 ? 12u : 6u)) {
		const int32_t temp = hakios_iceland_tsens_group_deci(ICETSENS_GPU);
		const uint32_t before = dcvs_tcap;

		dcvs_tcheck = 0;
		if (temp >= 1200) {
			dcvs_tcap = 1;                  /* DT gpuss hot (120 C): the lowest level this table has */
		} else if (temp >= 1050) {
			if (dcvs_tcap > 1) {
				dcvs_tcap--;
			}
		} else if (temp < 1000 && dcvs_tcap < dcvs_max) {
			uint64_t since = 0;

			absolutetime_to_nanoseconds(t - dcvs_trise_at, &since);
			if (since >= NSEC_PER_SEC) {
				dcvs_tcap++;
				dcvs_trise_at = t;
			}
		}
		if (dcvs_tcap != before && dcvs_tchanges++ < 100) {
			const int32_t a = temp < 0 ? -temp : temp;

			if (temp > -1000) {
				say("dcvs: thermal: gpuss %s%d.%d C: cap %u MHz (level %u of %u)\n", temp < 0 ? "-" : "", a / 10,
				    a % 10, gpu_mhz[dcvs_tcap], dcvs_tcap, dcvs_max);
			} else {
				say("dcvs: thermal: no gpuss reading: cap %u MHz (level %u of %u)\n", gpu_mhz[dcvs_tcap], dcvs_tcap,
				    dcvs_max);
			}
		}
	}
	/*
	 * 20u, boot-arg icegpu_uifloor=MHz: while the screen is being drawn or touched (a SwapEnd or a finger down in the last
	 * 200 ms) not below the lowest level at or above MHz (under icegpu_dcvs_max): a frame's GPU work, which icegate makes
	 * backboardd's next frame wait for, no longer runs at 282-461 MHz between DCVS's steps up. Counted in the 10 s line.
	 * w4-perf, ice_floor_yield=1: not at pressure level 3 (trapping), where the target removes the floor.
	 */
	const bool floor_yields = dcvs_yield != 0 && hakios_iceland_pressure() >= 3;
	/* WS1 iceramp=1: a key report or a played finger (the gesture player's, which hakios_ui_touch_at never sees) holds it too */
	const bool ramp_ui = (hakios_ui_ramp & 1) != 0 &&
	    ((hakios_ui_hid_at != 0 && t - hakios_ui_hid_at < dcvs_ui_window) ||
	    (hakios_ui_htouch_at != 0 && t - hakios_ui_htouch_at < dcvs_ui_window));
	const bool ui_now = (hakios_ui_swap_at != 0 && t - hakios_ui_swap_at < dcvs_ui_window) ||
	    (hakios_ui_touch_at != 0 && t - hakios_ui_touch_at < dcvs_ui_window) || ramp_ui;

	if (dcvs_floor_level != 0 && !floor_yields && want < dcvs_floor_level && ui_now) {
		want = dcvs_floor_level;
		dcvs_floor_held++;
	}
	/* P123-108: a finger or a run of pictures ended a slow animation (not 1.5 s without a picture): what begins finds the clock that
	 * animation used to hold, the wake boost on top of the ui floor */
	if (slow_over && ui_now && !floor_yields && eld_wake != 0 && eld_wake_low == 0 && eld_wake_nd == 0 && dcvs_floor_level != 0) {
		eld_wake_until = t + eld_50ms;
		eld_wake_lv = dcvs_level_for(2u * gpu_mhz[dcvs_floor_level]);
	}
	/* APP3 R5 icegpu_dwb=1 (the block above dwb_arg): a swap that missed a flip waiting on its GPU fence since the last tick */
	if (dwb_arg != 0) {
		const uint32_t late = native_legacy_direct[13];

		if (late != dwb_seen) {
			dwb_seen = late;
			dwb_until = t + dcvs_ui_window;
			dwb_win++;
			if (dwb_boosts++ < 64) {
				say("icegpu_dwb: a direct swap waited >= 8 ms on its GPU fence (%u so far): at least %u MHz for 200 ms (was %u "
				    "MHz, busy %llu%%)\n", late, gpu_mhz[dwb_level], gpu_mhz[dcvs_cur], busy_ns * 100 / ns);
			}
		}
		if (!floor_yields && t < dwb_until && want < dwb_level) {
			want = dwb_level;
			dwb_held++;
		}
	}
	/* PERF1 item 3 icegpu_fboost (the block above fb_arg): a take-up still waiting on its fence 3 ms in -> the top level */
	if (fb_arg == 1 && __atomic_load_n(&fb_armed, __ATOMIC_ACQUIRE) != 0) {
		static uint32_t said_target;
		volatile uint32_t *view = fence_view;
		const uint32_t tg = __atomic_load_n(&fb_target, __ATOMIC_RELAXED);

		if (view == NULL || (int32_t)(view[FENCE_OFF / 4] - tg) >= 0) {
			__atomic_store_n(&fb_armed, 0, __ATOMIC_RELAXED);
			fb_back++;
		} else if (t >= __atomic_load_n(&fb_until, __ATOMIC_RELAXED)) {
			__atomic_store_n(&fb_armed, 0, __ATOMIC_RELAXED);
			fb_timeouts++;
		} else if (!floor_yields) {
			if (tg != said_target) {
				said_target = tg;
				fb_boosts++;
				if (fb_boosts <= 32 || fb_boosts % 256 == 0) {
					say("icegpu_fboost: fence %u still out 3 ms into the display's wait: top level %u MHz (was %u MHz, busy "
					    "%llu%%); %u boosts, %u ticks held, %u ended by the fence, %u at 50 ms\n", tg, gpu_mhz[dcvs_max],
					    gpu_mhz[dcvs_cur], busy_ns * 100 / ns, fb_boosts, fb_held, fb_back, fb_timeouts);
				}
			}
			if (want < dcvs_max) {
				want = dcvs_max;
			}
			fb_held++;
		}
	}
	/* ELD1 icegpu_touch / icegpu_wake (the block above eld_dcvs8); the caps below still win */
	const uint64_t touch_at = hakios_ui_touch_at > hakios_ui_htouch_at ? hakios_ui_touch_at : hakios_ui_htouch_at;

	if (eld_touch_lv != 0 && want < eld_touch_lv && touch_at != 0 && t - touch_at < eld_touch_abs) {
		want = eld_touch_lv;
		eld_touches++;
	}
	if (eld_wake != 0 && t < eld_wake_until && want < eld_wake_lv) {
		want = eld_wake_lv;
	}
	/* P123-108 (the block above rest_fence): a slow animation and nothing left to do: all of the above was waiting for a next picture */
	const uint64_t pause = hakios_ui_swap_at < rest_from || rest_dense ? eld_50ms * 8 / 5 : rest_alone ? 0 : rest_20ms;    /* (80 / 0 / 20 ms) */

	rest_now = slow && back && t >= dwb_until && t - rest_work_at >= pause;
	rest_soon = slow && !back && rest_alone && t - rest_began < rest_3ms;
	if (rest_now) {
		rest_lets += dcvs_cur != fixed_speed;
		rest_win += dcvs_cur != fixed_speed;
		want = fixed_speed;
		eld_wake_until = 0;
	}
	/* PERF1 icegpu_fixtest=1 (test only, the block above sysctl_icegpu_fixmhz): the level kern.icegpu_fixmhz holds */
	if (fixtest_level != 0) {
		want = fixtest_level;
	}
	/* w4-perf: the thermal cap wins over every vote above -- the load's, the ui floor's, the idle branch's fixed level */
	if (dcvs_thermal != 0 && want > dcvs_tcap) {
		want = dcvs_tcap;
	}
	/* w4-perf, icegpu_caps=1 (its block above): the pressure level's ceiling, on every vote of the tick as dcvs_tcap is;
	 * each change of the level it holds the vote at is said once (at most 100 lines) */
	if (dcvs_caps != 0) {
		uint32_t p = hakios_iceland_pressure();

		if (p > 3) {
			p = 3;
		}
		if (want > dcvs_pcap[p]) {
			want = dcvs_pcap[p];
		}
		if (dcvs_pcap[p] != dcvs_pcap_seen) {
			dcvs_pcap_seen = dcvs_pcap[p];
			if (dcvs_cchanges++ < 100) {
				say("dcvs: caps: pressure level %u: at most %u MHz (level %u)\n", p, gpu_mhz[dcvs_pcap[p]],
				    dcvs_pcap[p]);
			}
		}
	}
	/* G3 icepm_lpm: macOS Low Power Mode ceiling, as dcvs_tcap is: the load, the ui floor and the idle branch still decide below it; the ceiling is the ui floor's own level, so the floor stays satisfiable */
	if (__atomic_load_n(&hakios_pm_lpm, __ATOMIC_RELAXED) != 0) {
		const uint32_t l = dcvs_floor_level != 0 ? dcvs_floor_level : dcvs_level_for(726);

		if (want > l) {
			want = l;
		}
	}
	/*
	 * ELD1 icegpu_ifpc 0x2 (MINBW, the block above eld_dcvs8): 80 ms without work at the fixed level -> the same level
	 * voted with bus level 0; the first window that wants anything again gets the level's own bus level back. A refused
	 * MINBW vote turns MINBW off (the level's own bus voted again), not DCVS. A power cycle's gmu_up voted the fixed level
	 * with its own bus: MINBW starts over (eld_gen).
	 */
	if (eld_gen != cyc_gen) {
		eld_gen = cyc_gen;
		eld_minbw_on = 0;
		slumber_floor_drop(t);          /* GAIN8 item 7: gmu_up voted the GPU's own bus */
	}
	if ((eld_ifpc & 2) != 0 && !eld_minbw_on && !active && want == dcvs_cur && dcvs_cur == fixed_speed &&
	    idle_for >= eld_50ms * 8 / 5 && slumber_floor_ready()) {    /* (80 ms in mach time; GAIN8 item 7: the floor held) */
		eld_minbw_on = 1;
		if (dcvs_vote(dcvs_cur)) {
			eld_minbws++;
			if (slumber_kbps != 0) {
				slumber_ins++;
				slumber_since = t;
			}
		} else {
			eld_minbw_on = 0;
			eld_ifpc &= ~2u;
			(void)dcvs_vote(dcvs_cur);
			slumber_floor_drop(t);
		}
	} else if (eld_minbw_on && (active || want != dcvs_cur)) {
		eld_minbw_on = 0;
		if (want == dcvs_cur && !dcvs_vote(dcvs_cur)) {
			slumber_floor_drop(t);  /* (dcvs_off votes the fixed level with its own bus) */
			dcvs_off("a level vote was not answered or refused");
			return;
		}
		if (want == dcvs_cur) {
			slumber_floor_drop(t);  /* GAIN8 item 7: the GPU's own bus voted again first */
		}
	} else if (!eld_minbw_on && active && slumber_kbps != 0) {
		slumber_floor_drop(t);          /* GAIN8 item 7: work came before MINBW began: the asked floor goes */
	}
	if (want != dcvs_cur) {
		if (!dcvs_vote(want)) {
			if (dcvs_full && hfi_answered) {
				/* S15-G (yz 0b18a992; Linux a6xx_gmu_set_freq): the GMU refused: the level stays, the next window decides and votes again */
				dcvs_ref_run++;
				if (dcvs_refused++ < 16) {
					say("dcvs: full: the GMU refused %u -> %u MHz: level kept, voted again next window (%u refused, %u in a row)\n",
					    gpu_mhz[dcvs_cur], gpu_mhz[want], dcvs_refused, dcvs_ref_run);
				}
				if (dcvs_refcap != 0 && dcvs_ref_run >= dcvs_refcap) {
					/* S16 K2 GN-05 (yz 0b18a992's refusal handling has no end; Linux's has the next window): a cap, then off */
					say("dcvs: full: %u refused votes in a row (icegpu_dcvs_refcap=%u): DCVS goes off\n", dcvs_ref_run, dcvs_refcap);
					dcvs_off("refused votes in a row (icegpu_dcvs_refcap)");
				}
				return;
			}
			if (dcvs_full && restart_arg >= 2 && recover_arg) {     /* S16 K2 GN-05: the recovery takes it only once icegpu_recover is on */
				/* yz: a vote with no answer is a GMU failure: the recovery (persist_wait asks it outside the gate); DCVS re-arms after */
				dcvs_noans++;
				say("dcvs: full: no answer to %u -> %u MHz: the GMU is asked to recover (%u)\n", gpu_mhz[dcvs_cur], gpu_mhz[want],
				    dcvs_noans);
				__atomic_store_n(&dcvs_recover_req, 1, __ATOMIC_RELEASE);
				return;
			}
			dcvs_off("a level vote was not answered or refused");
			return;
		}
		dcvs_ref_run = 0;               /* S16 K2 GN-05: an answered vote ends the run of refusals */
		if (!eld_minbw_on) {
			slumber_floor_drop(t);  /* GAIN8 item 7: a level with its own bus voted */
		}
		if (!wlog_served && dcvs_said++ < 400) {
			say("dcvs: %u -> %u MHz (busy %llu%% of %llu ms) at %llu ms since boot\n", gpu_mhz[dcvs_cur], gpu_mhz[want],
			    busy_ns * 100 / ns, ns / NSEC_PER_MSEC, ms_since_boot());
		}
		dcvs_hold = want > dcvs_cur ? 1 : 0;
		dcvs_cur = want;
		dcvs_changes++;
		dcvs_down = 0;
	}
	/*
	 * S10G K1 (icegpu_ifpc bit 0x4, the header block; sheng's load keepalive, our numbers): under sustained load --
	 * the level at or above the ui floor's (726 MHz built in) or a quarter of this window busy -- the vote stays
	 * taken (paused), so GX does not collapse and restore between submits; the pause is taken under
	 * icegpu_submit_lock, which serializes it with submit_ex's wake. Resume after a quiet window at 80 ms idle
	 * (idle_for, MINBW's own measure). The release itself, under the same lock: IFPC live, not paused, no work
	 * this window, 80 ms idle, back at the fixed level, and re-checked under the lock -- the fence word at
	 * last_fence and the RPTR shadow at ring_at (nothing queued). The busy counter and the HFI vote above are
	 * GMU-side and run either way; thermal reads the tsens TM block (hakios_iceland_tsens.c, gpuss at 0x0c22e000),
	 * not a GX register.
	 */
	if (IFPC_LIVE()) {
		const uint32_t floor_lv = dcvs_floor_level != 0 ? dcvs_floor_level : dcvs_level_for(726);
		const bool load = dcvs_cur >= floor_lv || busy_ns * 100 >= ns * 25;
		const bool idle80 = idle_for >= eld_50ms * 8 / 5;

		if (load && ifpc_paused == 0) {
			lck_mtx_lock(&icegpu_submit_lock);
			if (ifpc_wake()) {
				ifpc_paused = 1;
				ifpc_pauses++;
			}
			lck_mtx_unlock(&icegpu_submit_lock);
		} else if (!load && ifpc_paused != 0 && idle80) {
			ifpc_paused = 0;
			ifpc_resumes++;
		}
		if (ifpc_paused == 0 && !active && idle80 && dcvs_cur == fixed_speed && fence_view != NULL) {
			lck_mtx_lock(&icegpu_submit_lock);
			if (fence_view[FENCE_OFF / 4] == last_fence && fence_view[0] == ring_at) {
				(void)core_oob_put();
			}
			lck_mtx_unlock(&icegpu_submit_lock);
		}
	}
	if (dcvs_win_ns >= 10ull * NSEC_PER_SEC) {
		char used[200], permille[200];
		size_t n = 0, np = 0;

		used[0] = permille[0] = 0;
		for (uint32_t l = 1; l < n_gpu && n < sizeof(used) - 16; l++) {
			if (dcvs_at[l] * 100 / dcvs_win_ns >= 1) {
				n += (size_t)snprintf(used + n, sizeof(used) - n, " %u:%llu%%", gpu_mhz[l], dcvs_at[l] * 100 / dcvs_win_ns);
			}
			if (dcvs_full && dcvs_at[l] * 1000 / dcvs_win_ns >= 1 && np < sizeof(permille) - 20) {
				np += (size_t)snprintf(permille + np, sizeof(permille) - np, " %u:%llu", gpu_mhz[l], dcvs_at[l] * 1000 / dcvs_win_ns);
			}
			dcvs_at[l] = 0;
		}
		if (dcvs_full) {
			icequiet_stat(say, "dcvs: full: 10 s: residency (MHz:permille)%s; %u transitions, %llu.%llu a second; refused %u, no answer %u, "
			    "held at the sustain level %u windows; now %u MHz\n", permille, dcvs_changes,
			    dcvs_changes * NSEC_PER_SEC / dcvs_win_ns, dcvs_changes * NSEC_PER_SEC * 10 / dcvs_win_ns % 10, dcvs_refused, dcvs_noans,
			    dcvs_sust_holds, gpu_mhz[dcvs_cur]);
			dcvs_sust_holds = 0;
		}
		icequiet_stat(say, "dcvs: 10 s: busy %llu%%, MHz:time%s, %u changes, now %u MHz; ui floor %u MHz held %u ticks; faint %u, ring %u; "
		    "eld %u/%u/%u\n", dcvs_win_busy * 100 / dcvs_win_ns, used, dcvs_changes, gpu_mhz[dcvs_cur],
		    dcvs_floor_level ? gpu_mhz[dcvs_floor_level] : 0, dcvs_floor_held, dcvs_faint, dcvs_ring, eld_touches, eld_wakes,
		    eld_minbws);
		if (IFPC_LIVE()) {          /* S10G K1: sheng's native_gpu_ifpc export, on this line's cadence (cumulative) */
			icequiet_stat(say, "gpu ifpc: en=1 active=%u off=%u on=%u fr=%u ffail=%u irqto=%u pauses=%u resumes=%u\n",
			    ifpc_paused ? 0 : 1, ifpc_off, ifpc_on, ifpc_fr, ifpc_ffail, (uint32_t)ifpc_irqto, ifpc_pauses, ifpc_resumes);
		}
		if (rest_win != 0 || hakios_ui_slow_stat[0] != rest_seen) {     /* P123-108: only a window that had such pictures */
			icequiet_stat(say, "dcvs: run: 10 s: %u pictures 50 ms to 1.5 s after the last, the clock let go %u times when their work was "
			    "back; slow animations so far %u, ended %u times by a picture within 50 ms; %s now; a vote takes %llu us (longest %u)\n",
			    hakios_ui_slow_stat[0] - rest_seen, rest_win, hakios_ui_slow_stat[1], hakios_ui_slow_stat[2], slow ? "slow" : "not slow",
			    vote_n != 0 ? vote_us / vote_n : 0, vote_max_us);
			rest_seen = hakios_ui_slow_stat[0];
			rest_win = 0;
		}
		dcvs_win_busy = dcvs_win_ns = 0;
		dcvs_changes = 0;
		dcvs_floor_held = 0;
		dcvs_faint = dcvs_ring = 0;
		if (slumber_kbps != 0) {
			/* GAIN8 item 7: the measurement's line (with icedtr's underruns and icecpu's "ddr:" lines beside it) */
			uint64_t in_ns = 0, open = slumber_since != 0 ? t - slumber_since : 0;

			absolutetime_to_nanoseconds(slumber_abs + open, &in_ns);
			icequiet_stat(say, "dcvs: slumber: 10 s: %u entries, %llu ms with no GPU bus vote, %u windows waited for the "
			    "floor; host floor %u MHz (%u kB/s) asked %s, carried %s; now %s\n", slumber_ins, in_ns / NSEC_PER_MSEC,
			    slumber_waits, slumber_mhz, slumber_kbps, hakios_iceland_gpu_ddr_floor_kbps != 0 ? "yes" : "no",
			    hakios_iceland_gpu_ddr_floor_ack == slumber_kbps ? "yes" : "no", eld_minbw_on ? "slumbering" : "voting");
			slumber_ins = slumber_waits = 0;
			slumber_abs = 0;
			if (slumber_since != 0) {
				slumber_since = t;
			}
		}
		if (dwb_arg != 0 && dwb_win != 0) {     /* APP3 R5: only a window that had a late swap */
			icequiet_stat(say, "dcvs: dwb: 10 s: %u late swaps, %u ticks held at %u MHz or more; %u in all\n", dwb_win, dwb_held,
			    gpu_mhz[dwb_level], dwb_boosts);
			dwb_win = dwb_held = 0;
		}
		if (dcvs_park_arg != 0 && (dcvs_parks | dcvs_kicks | dcvs_parked_ticks) != 0) {
			icequiet_stat(say, "dcvs: park: 10 s: parked %u times, %u ticks parked (1 s), %u kicks by a submission; now %s\n", dcvs_parks,
			    dcvs_parked_ticks, dcvs_kicks, dcvs_parked ? "parked" : "ticking");
			dcvs_parks = dcvs_parked_ticks = dcvs_kicks = 0;
		}
	}
}

/* IRQA icegpu_dcvs_park=1 (the block above the statics): after a tick, park when the GPU has settled idle */
static void
dcvs_park_check(void)
{
	uint64_t t, idle_ns = 0, kick_ns = 0;

	if (dcvs_park_arg == 0 || !dcvs_on || dcvs_parked != 0) {
		return;
	}
	t = mach_absolute_time();
	absolutetime_to_nanoseconds(t - dcvs_idle_since, &idle_ns);
	absolutetime_to_nanoseconds(t - dcvs_kick_at, &kick_ns);
	/* (P123-108: at rest between the pictures of a slow animation the 200 ms and MINBW's 80 ms are left out: until the tick is parked
	 * a submission does not wake it. The level below is not left out) */
	if (!rest_now && (idle_ns < 200 * NSEC_PER_MSEC || kick_ns < 200 * NSEC_PER_MSEC || last_fence != dcvs_last_fence)) {
		return;                 /* work in the last 200 ms, or a submission this tick has not seen */
	}
	if (dcvs_cur != fixed_speed && fixed_speed <= dcvs_max && (dcvs_thermal == 0 || fixed_speed <= dcvs_tcap)) {
		return;                 /* not back at the fixed level yet (the idle rule takes it there) */
	}
	if (!rest_now && (eld_ifpc & 2) != 0 && !eld_minbw_on) {
		return;                 /* MINBW not voted yet */
	}
	if (eld_wake != 0 && t < eld_wake_until) {
		return;
	}
	__atomic_store_n(&dcvs_parked, 1, __ATOMIC_SEQ_CST);
	dcvs_parks++;
	/*
	 * P123-108: a submission after this tick's look at the fences but before the flag found nothing parked to wake, and its work would
	 * have had the fixed level until the next kick or the 1 s backstop: taken back here (either it sees the flag or this its fence).
	 */
	__atomic_thread_fence(__ATOMIC_SEQ_CST);
	if (__atomic_load_n(&last_fence, __ATOMIC_RELAXED) != rest_fence) {
		dcvs_kick();
	}
}

/* the way down: the fixed level again, the counter's three registers as they were found */
static void
dcvs_end(void)
{
	if (dcvs_arg == 0 || dcvs_max == 0 || cyc_busy) {
		return;                 /* (STAB: a power cycle that did not come back leaves no register to put back) */
	}
	if (dcvs_on) {
		dcvs_off("the way down");
	}
	W_G(G8_GMU_CX_GMU_POWER_COUNTER_ENABLE, dcvs_saved[2]);
	W_G(G8_GMU_CX_GMU_POWER_COUNTER_SELECT_XOCLK_0, dcvs_saved[1]);
	W_G(G8_GPU_GMU_AO_GPU_CX_BUSY_MASK, dcvs_saved[0]);
	say("dcvs: put back: CX busy mask %#x, XO counter 0 select %#x, counter enable %#x\n",
	    G(G8_GPU_GMU_AO_GPU_CX_BUSY_MASK), G(G8_GMU_CX_GMU_POWER_COUNTER_SELECT_XOCLK_0), G(G8_GMU_CX_GMU_POWER_COUNTER_ENABLE));
}

/* icegpu_persist=1: until the run's end asks (persist_stop / redwood_stop_asked); a line a minute */
static void
persist_wait(void)
{
	uint32_t s = 0, ticks = 0;

	dcvs_start();
	while (!persist_stop && !redwood_stop_asked) {
		/* IRQA icegpu_dcvs_park=1: parked, the tick sleeps 1 s; a submission clears the flag and wakes this thread */
		const bool parked = dcvs_on && __atomic_load_n(&dcvs_parked, __ATOMIC_ACQUIRE) != 0;
		const uint32_t tick_ms = rest_soon ? 3 : eld_dcvs8 ? 8 : 16;    /* (P123-108 rest_soon: a slow animation's picture, just begun) */

		/* (a wakeup between the check and the sleep costs at most this second; with icegpu_dcvs a tick of 16 ms) */
		assert_wait_timeout((event_t)&persist_event, THREAD_UNINT, dcvs_on && !parked ? tick_ms : 1000, NSEC_PER_MSEC);
		if (__atomic_exchange_n(&dcvs_pend, 0, __ATOMIC_ACQ_REL) != 0 ||
		    (parked && __atomic_load_n(&dcvs_parked, __ATOMIC_ACQUIRE) == 0)) {
			clear_wait(current_thread(), THREAD_AWAKENED);  /* (IRQA: kicked between the check and the wait; P123-108: or before it) */
		} else {
			(void)thread_block(THREAD_CONTINUE_NULL);
			(void)__atomic_exchange_n(&dcvs_pend, 0, __ATOMIC_ACQ_REL);    /* (the kick that woke it: the tick below answers it) */
		}
		hang_check();                   /* kit2 g-gpu D1 (the hang interrupt wakes this thread too) */
		if (__atomic_exchange_n(&dcvs_recover_req, 0, __ATOMIC_ACQ_REL) != 0 && restart_arg != 0) {
			(void)gpu_restart("DCVS vote got no answer");   /* S15-G: outside the gate, as hang_check calls it */
		}
		const bool still = parked && __atomic_load_n(&dcvs_parked, __ATOMIC_ACQUIRE) != 0;      /* IRQA: a parked second */

		dcvs_parked_ticks += still;
		if (dcvs_on) {
			if (gate_in()) {
				if (dcvs_gen != cyc_gen) {
					/* STAB (B-S1): after a CX power cycle the GMU's busy counter is new, gmu_up voted the fixed level */
					dcvs_gen = cyc_gen;
					W_G(G8_GPU_GMU_AO_GPU_CX_BUSY_MASK, 0xff000000u);
					W_G(G8_GMU_CX_GMU_POWER_COUNTER_SELECT_XOCLK_0, (dcvs_saved[1] & ~0xffu) | 0x20u);
					W_G(G8_GMU_CX_GMU_POWER_COUNTER_ENABLE, 1);
					dcvs_last_busy = dcvs_busy_ticks();
					dcvs_last_t = mach_absolute_time();
					dcvs_cur = fixed_speed > dcvs_max ? dcvs_max : fixed_speed;
					say("dcvs: re-armed after the power cycle (%u MHz)\n", gpu_mhz[dcvs_cur]);
				}
				dcvs_tick();
				dcvs_park_check();      /* IRQA: icegpu_dcvs_park=1 only */
				gate_out();
			}
			if (!still && ++ticks < (eld_dcvs8 ? 124u : 62u)) {     /* (62 x 16 ms: the rest once a second, as before) */
				continue;
			}
			ticks = 0;
		}
		s++;
		if (metal_arg && redwood_started && !redwood_plugin_named() && !persist_stop && !redwood_stop_asked) {
			redwood_plugin_name_again(s);   /* (the accelerator service was not there yet at the start) */
		}
		if (!hakios_icequiet(ICEQUIET_STATS)) {
			screen_look(s);
		}
		if (hangtest_arg != 0 && s >= hangtest_arg && s <= hangtest_arg + 35) {
			hang_test(s);
		}
		if (recover_arg && rec_detected != 0 && s % 60 == 0) {
			icequiet_stat(say, "recover: 60 s: %u hangs detected, %u recovered, %u failed, last %llu us, max %llu us, mean %llu us\n",
			    rec_detected, rec_recovered, rec_failed, rec_last_us, rec_max_us, rec_recovered ? rec_total_us / rec_recovered : 0);
		}
		if (restarts != 0 && s % 60 == 0) {
			say("persist: restarts %u (the last one's lines above), %u failed in a row%s\n", restarts, restart_fails,
			    restart_arg ? "" : ": restarts OFF");
		}
		if (s % 60 == 0 && gate_in()) {
			icequiet_stat(say, "persist: serving %u s: RedwoodGPU %s (%u submissions), /dev/icegpu client %s, fences %u, interrupts %u%s, gx "
			    "pwr/clk %#x\n", s, redwood_started ? "on" : "OFF", rw_submits_seen(), dev_open ? "open" : "none",
			    last_fence - FENCE_START, irq_count, irq_masked ? " (line masked: waits poll)" : "", G(G8_GMU_PWR_CLK_STATUS));
			gate_out();
		}
	}
	say("persist: the way down asked after %u s (%s) at %llu ms since boot\n", s, persist_stop ? "the run's end" :
	    "RedwoodGPU stopped", ms_since_boot());
	dcvs_end();
}

static void
dev_serve(void)
{
	if (!dev_node) {
		dev_major = cdevsw_add(-1, &icegpu_cdevsw);
		dev_node = dev_major >= 0 && devfs_make_node(makedev(dev_major, 0), DEVFS_CHAR, UID_ROOT, GID_WHEEL, 0666,
		    "icegpu") != NULL;
	}
	if (!dev_node) {
		say("dev: /dev/icegpu not made (major %d)\n", dev_major);
		return;
	}
	lck_mtx_lock(&icegpu_dev_lock);
	dev_serving = true;
	lck_mtx_unlock(&icegpu_dev_lock);
	say("dev: /dev/icegpu SERVING until the run ends (one client at a time)\n");
	if (!persist_stop && redwood_begin()) {
		api_quiet = 1;
	}
	kit_phase = 2;
	wlog_served = hakios_icequiet(ICEQUIET_GPUTRACE) != 0;  /* QUIET8: the bring-up's writes are all above */
	say("persist: THE GPU IS A SERVICE: RedwoodGPU %s, /dev/icegpu on, at %llu ms since boot\n", redwood_started ?
	    "started" : "NOT started", ms_since_boot());
	say_when("THE GPU IS A SERVICE");
	sleep_ms(500);         /* (registerService's matching is asynchronous) */
	redwood_accelerator_say();
	persist_wait();
	if (redwood_started) {
		redwood_end();
		api_quiet = 0;
	}
	lck_mtx_lock(&icegpu_dev_lock);
	dev_serving = false;
	if (dev_open) {
		dev_teardown("the service ended");
		dev_open = false;
	}
	lck_mtx_unlock(&icegpu_dev_lock);
	say("dev: /dev/icegpu closed (refuses from now on)\n");
}

/* ---- RedwoodGPU's back end: dada's Turnip path (icegpu=6 icegpu_persist=1) ------------------------- */

/*
 * The service RedwoodGPU (iokit/Kernel/RedwoodGPU.cpp: an IOUserClient speaking Linux msm's interface, which Mesa's
 * Turnip talks to through its darwin KMD, gpu2/patches/mesa-85fda3b-dada.patch) asks redwood_adreno.c's redwood_gpu_*,
 * which hand over to these when hakios_iceland_gpu_redwood_ready() (as they do to hakios_dada_gpu.c on the Xiaomi).
 * As dada ran it: one GPU address space for every RedwoodGPU client (a space of this kit's API, ASID 2..), addresses
 * handed out of its 4 GB window first-fit with a 64 KB guard after each buffer, 4 KB pages mapped as RedwoodGPU asks;
 * submissions through hakios_iceland_gpu_submit (fence + interrupt). GET_PARAM's answers are the Pad's (Fedora's msm
 * params: chip_id 0xfc44050a31, gmem 18 MB, highest bank bit 16, UBWC swizzle 6, macrotile 1, UCHE trap base); AQE,
 * PRR and ray tracing are not offered (no AQE microcode loaded; conservative first kit). Live while the kit serves;
 * at its end (or RedwoodGPUStop from a run's end) RedwoodGPU is told the GPU is gone, then the space is destroyed.
 */
extern void RedwoodGPUStart(void);
extern void RedwoodGPUStop(void);
bool hakios_iceland_gpu_redwood_ready(void);
bool ice_gpu_parameter(uint32_t which, uint64_t *value);
uint64_t ice_gpu_address(uint64_t size);
void ice_gpu_address_free(uint64_t address, uint64_t size);
void ice_gpu_space(uint64_t *used, uint32_t *live, uint64_t *largest, unsigned *holes, unsigned *most, uint64_t *lost,
    uint32_t *refused);
bool ice_gpu_map(uint64_t address, uint64_t phys, bool read_only);
void ice_gpu_mapped(void);
void ice_gpu_unmap(uint64_t address, uint64_t size);
void ice_gpu_to_memory(void *start, uint64_t size);
bool ice_gpu_done(uint32_t fence);
uint32_t ice_gpu_last(void);
void ice_gpu_worked(uint64_t *microseconds, uint32_t *submissions, uint32_t by[7]);
uint32_t ice_gpu_submit(const uint64_t *addresses, const uint32_t *words, uint32_t count);
void ice_gpu_report(const char *why);
bool ice_gpu_recover(void);
void ice_gpu_stop(void);

#define RW_GRANULE              0x10000ull
#define RW_FREE_MAX             512
static volatile bool redwood_on, redwood_stop_asked, redwood_kit_ending, redwood_started;
static volatile bool redwood_owned;     /* RedwoodGPU was started on this GPU in this boot (sticky: see below) */
static uint32_t rw_space = ~0u, rw_submits, rw_maps, rw_unmaps, rw_refused, rw_live;
static uint64_t rw_used;
static struct {
	uint64_t start, size;
} rw_free[RW_FREE_MAX];
static unsigned rw_free_count;

bool hakios_iceland_gpu_redwood_owned(void);
void hakios_iceland_gpu_end(void);
void hakios_iceland_gpu_quiesce(void);
extern int RedwoodGPUAcceleratorState(void);
extern bool RedwoodGPUNameMetalPlugin(const char *name, const char *class_name);
static uint32_t metal_named;            /* boot-arg icegpu_metal=1 (with icegpu_persist=1): the plug-in named by the kernel */

static uint32_t
rw_submits_seen(void)
{
	return rw_submits;
}

static bool
redwood_plugin_named(void)
{
	return metal_named != 0;
}

static void
redwood_plugin_name_again(uint32_t s)
{
	metal_named = RedwoodGPUNameMetalPlugin("RedwoodMetal", "NativeAdrenoMetalDevice");
	if (metal_named || s % 30 == 0) {
		say("redwood: Metal plug-in RedwoodMetal %s after %u s\n", metal_named ? "NAMED" : "still NOT named", s);
	}
}

bool
hakios_iceland_gpu_redwood_ready(void)
{
	return redwood_on && api_up;
}

/*
 * redwood_adreno.c routes RedwoodGPU's redwood_gpu_* here for as long as this is true, ready or not: once RedwoodGPU has
 * been started on the Adreno 840 its callers stay ours, and the ice_gpu_* below answer "stopped" safely after the GPU
 * is gone (a client still waiting, freeing or mapping when the service ends). Before, they fell through to
 * redwood_adreno.c's own back end, whose blocks were never mapped on this tablet.
 */
bool
hakios_iceland_gpu_redwood_owned(void)
{
	return redwood_owned;
}

/* the accelerator entry iOS's Metal looks for (MiniIOMobileFramebuffer's IOAcceleratorES) and RedwoodGPU, as found */
static void
redwood_accelerator_say(void)
{
	int st = RedwoodGPUAcceleratorState();

	say("persist: registry: IOAcceleratorES %s, MetalPluginName %s, RedwoodGPU %s\n", (st & 1) ? "PRESENT" : "MISSING",
	    (st & 2) ? "set" : "not set (software rendering until kit 3)", (st & 4) ? "registered" : "NOT registered");
}

bool
ice_gpu_parameter(uint32_t which, uint64_t *value)
{
	switch (which) {
	case 0x01: case 0x06: case 0x08: case 0x09: case 0x0a:  /* GPU_ID, GMEM_BASE, PP_PGTABLE, FAULTS, SUSPENDS */
	case 0x11: case 0x15: case 0x17:                        /* RAYTRACING, HAS_PRR, AQE: not offered */
		*value = 0;
		return true;
	case 0x02:                              /* GMEM_SIZE (Fedora: 18874368) */
		*value = 18u * 1024 * 1024;
		return true;
	case 0x03:                              /* CHIP_ID, speed bin 0xfc above it (Fedora: 0xfc44050a31) */
		*value = (uint64_t)chip_id | 0xfcull << 32;
		return true;
	case 0x04:                              /* MAX_FREQ: the bin's top OPP */
		*value = (uint64_t)gpu_mhz[n_gpu - 1] * 1000000;
		return true;
	case 0x05:                              /* TIMESTAMP */
		*value = mach_absolute_time();
		return true;
	case 0x07:                              /* PRIORITIES */
		*value = 1;
		return true;
	case 0x10:                              /* HIGHEST_BANK_BIT (ubwc_6_0_hbb16) */
		*value = 16;
		return true;
	case 0x12:                              /* UBWC_SWIZZLE */
		*value = 6;
		return true;
	case 0x13:                              /* MACROTILE_MODE */
		*value = 1;
		return true;
	case 0x14:                              /* UCHE_TRAP_BASE */
		*value = UCHE_TRAP_BASE;
		return true;
	default:                                /* (VA_START / VA_SIZE refused, as dada: one space for every client) */
		return false;
	}
}

uint64_t
ice_gpu_address(uint64_t size)
{
	uint64_t span = ((size + RW_GRANULE - 1) & ~(RW_GRANULE - 1)) + RW_GRANULE;

	if (!redwood_on) {
		rw_refused++;
		return 0;
	}
	for (unsigned i = 0; i < rw_free_count; i++) {
		if (rw_free[i].size >= span) {
			uint64_t a = rw_free[i].start;

			rw_free[i].start += span;
			rw_free[i].size -= span;
			if (rw_free[i].size == 0) {
				memmove(&rw_free[i], &rw_free[i + 1], (--rw_free_count - i) * sizeof(rw_free[0]));
			}
			rw_used += span;
			rw_live++;
			return a;
		}
	}
	rw_refused++;
	return 0;
}

void
ice_gpu_address_free(uint64_t address, uint64_t size)
{
	uint64_t span = ((size + RW_GRANULE - 1) & ~(RW_GRANULE - 1)) + RW_GRANULE;
	unsigned at;

	rw_used -= span;
	rw_live--;
	for (at = 0; at < rw_free_count && rw_free[at].start < address; at++) {
	}
	if (at > 0 && rw_free[at - 1].start + rw_free[at - 1].size == address) {
		rw_free[at - 1].size += span;
		if (at < rw_free_count && address + span == rw_free[at].start) {
			rw_free[at - 1].size += rw_free[at].size;
			memmove(&rw_free[at], &rw_free[at + 1], (--rw_free_count - at) * sizeof(rw_free[0]));
		}
	} else if (at < rw_free_count && address + span == rw_free[at].start) {
		rw_free[at].start = address;
		rw_free[at].size += span;
	} else if (rw_free_count < RW_FREE_MAX) {
		memmove(&rw_free[at + 1], &rw_free[at], (rw_free_count++ - at) * sizeof(rw_free[0]));
		rw_free[at].start = address;
		rw_free[at].size = span;
	}
}

void
ice_gpu_space(uint64_t *used, uint32_t *live, uint64_t *largest, unsigned *holes, unsigned *most, uint64_t *lost,
    uint32_t *refused)
{
	*largest = 0;
	for (unsigned i = 0; i < rw_free_count; i++) {
		*largest = rw_free[i].size > *largest ? rw_free[i].size : *largest;
	}
	*used = rw_used;
	*live = rw_live;
	*holes = *most = rw_free_count;
	*lost = 0;
	*refused = rw_refused;
}

/*
 * S16-K7 / S15-03 census (SURV15 FINDINGS, L1-03 / L1-17), icecensus3 (built in on; icecensus3=0 off): LOG ONLY, no behaviour change.
 * The GPU-late (b) variance is bimodal per boot: "heavy" boots show 4.1 ms of GPU work per frame and 3.2 ms of WindowServer CPU per
 * frame against 1.8 / 1.4 ms on "light" ones (same kernel), so the mode has to be known before a word is judged. Two more things
 * are counted here, in RedwoodGPU's own entry points (the path NativeMetal's userland takes), attributed to WindowServer or the
 * rest by process name (cached per pid):
 *  - IOSurface import churn (L1-17; method: yzddmr6/onepluspad-2pro-macos PR 110 / 111, BSD-2-Clause-Patent: WindowServer imported
 *    and unmapped a 15.6 MB surface 1.03-1.12 times per frame, 23.7 ms an import before retaining the render-server imports):
 *    GPU-page maps (ice_gpu_map, one 4 KiB page a call) and unmaps (ice_gpu_unmap, a range a call) per window. If WindowServer's
 *    unmaps come to more than 0.1 per frame the retention A/B (nm-impkeep) is the next step; not built here.
 *  - ring contention (PR 128: "external work ahead of render-server work", one ring): at each submit, is work still unretired
 *    that another process submitted, and how many fences deep (last fence minus the retired one).
 * One line "census: gpu: ..." every 10 s, in the first map / unmap / submit that finds the window over (no thread, no lock; the
 * counters are relaxed atomics, so a line may mix two windows' edges). Values: our counters only.
 */
static uint32_t cen3_on = ~0u;
static uint64_t cen3_iv;
static volatile uint64_t cen3_next;
static volatile int cen3_pid = -1, cen3_ws;
static volatile int cen3_last_ws;               /* the last submitter was WindowServer */
static volatile uint32_t cen3_sub[2], cen3_behind, cen3_deep, cen3_deepmax;
static volatile uint32_t cen3_map[2], cen3_unmap[2];
static volatile uint64_t cen3_unmap_kb[2];

static bool
cen3_enabled(void)
{
	if (cen3_on == ~0u) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icecensus3", &v, sizeof(v));
		nanoseconds_to_absolutetime(10ull * NSEC_PER_SEC, &cen3_iv);
		cen3_on = v != 0 ? 1 : 0;
	}
	return cen3_on == 1;
}

static int
cen3_is_ws(void)
{
	const int pid = proc_selfpid();

	if (pid != cen3_pid) {
		char name[20] = { 0 };

		proc_selfname(name, sizeof(name));
		cen3_ws = strncmp(name, "WindowServer", 12) == 0;
		cen3_pid = pid;
	}
	return cen3_ws;
}

static void
cen3_poll(void)
{
	const uint64_t t = mach_absolute_time();
	uint64_t next = __atomic_load_n(&cen3_next, __ATOMIC_RELAXED);
	uint32_t sub[2], map[2], unmap[2], behind, deep, deepmax;
	uint64_t kb[2];

	if (t < next) {
		return;
	}
	if (!__atomic_compare_exchange_n(&cen3_next, &next, t + cen3_iv, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED) || next == 0) {
		return;                         /* another caller took this window's line, or this was the first look (a window starts) */
	}
	for (int i = 0; i < 2; i++) {
		sub[i] = __atomic_exchange_n(&cen3_sub[i], 0, __ATOMIC_RELAXED);
		map[i] = __atomic_exchange_n(&cen3_map[i], 0, __ATOMIC_RELAXED);
		unmap[i] = __atomic_exchange_n(&cen3_unmap[i], 0, __ATOMIC_RELAXED);
		kb[i] = __atomic_exchange_n(&cen3_unmap_kb[i], 0, __ATOMIC_RELAXED);
	}
	behind = __atomic_exchange_n(&cen3_behind, 0, __ATOMIC_RELAXED);
	deep = __atomic_exchange_n(&cen3_deep, 0, __ATOMIC_RELAXED);
	deepmax = __atomic_exchange_n(&cen3_deepmax, 0, __ATOMIC_RELAXED);
	if (sub[0] + sub[1] + map[0] + map[1] + unmap[0] + unmap[1] == 0) {
		return;
	}
	say("census: gpu: 10 s window (icecensus3=0 off): submits WindowServer %u, others %u; WindowServer submits behind another process's "
	    "unretired work %u (fences ahead at WindowServer submits: total %u, max %u); GPU page maps WindowServer %u, others %u; "
	    "unmaps WindowServer %u (%llu KiB), others %u (%llu KiB)\n", sub[1], sub[0], behind, deep, deepmax, map[1], map[0], unmap[1],
	    kb[1], unmap[0], kb[0]);
}

bool
ice_gpu_map(uint64_t address, uint64_t phys, bool read_only)
{
	if (!redwood_on) {
		return false;
	}
	if (cen3_enabled()) {
		__atomic_fetch_add(&cen3_map[cen3_is_ws()], 1, __ATOMIC_RELAXED);
		cen3_poll();
	}
	rw_maps++;
	/* (the table's cache push waits for ice_gpu_mapped, after the buffer's last page) */
	return space_map(rw_space, address & ~0xfffull, phys & ~0xfffull, 4096, read_only, true) == 0;
}

void
ice_gpu_mapped(void)
{
	lck_mtx_lock(&icegpu_submit_lock);
	pend_flush();
	lck_mtx_unlock(&icegpu_submit_lock);
}

void
ice_gpu_unmap(uint64_t address, uint64_t size)
{
	if (!redwood_on) {
		return;                         /* (the space and its tables are gone with the service) */
	}
	if (cen3_enabled()) {
		const int ws = cen3_is_ws();

		__atomic_fetch_add(&cen3_unmap[ws], 1, __ATOMIC_RELAXED);
		__atomic_fetch_add(&cen3_unmap_kb[ws], (size + 1023) / 1024, __ATOMIC_RELAXED);
		cen3_poll();
	}
	rw_unmaps++;
	(void)hakios_iceland_gpu_unmap(rw_space, address & ~0xfffull, (size + 0xfff) & ~0xfffull);
}

void
ice_gpu_to_memory(void *start, uint64_t size)
{
	to_memory((vm_offset_t)start, (vm_size_t)size);
}

bool
ice_gpu_done(uint32_t fence)
{
	volatile uint32_t *view = fence_view;

	/* stopped (redwood_on cleared under RedwoodGPU's lock before the view goes): nothing is waited for any more */
	return !redwood_on || view == NULL || (int32_t)(view[FENCE_OFF / 4] - fence) >= 0;
}

uint32_t
ice_gpu_last(void)
{
	return last_fence;
}

void
ice_gpu_worked(uint64_t *microseconds, uint32_t *submissions, uint32_t by[7])
{
	uint64_t ns;
	boolean_t on = ml_set_interrupts_enabled(FALSE);  /* (the interrupt handler adds to these) */

	lck_spin_lock(&gt_lock);
	gt_account(mach_absolute_time());
	absolutetime_to_nanoseconds(gt_busy, &ns);
	*microseconds = ns / 1000;
	*submissions = gt_count;
	memcpy(by, gt_by, 7 * sizeof(uint32_t));
	gt_busy = 0;
	gt_count = 0;
	bzero(gt_by, sizeof(gt_by));
	lck_spin_unlock(&gt_lock);
	ml_set_interrupts_enabled(on);
}

uint32_t
ice_gpu_submit(const uint64_t *addresses, const uint32_t *words, uint32_t count)
{
	uint32_t f = 0;
	const bool cen = hakios_iceland_gpu_redwood_ready() && cen3_enabled();
	int cen_ws = 0;

	if (cen) {
		/* S16-K7 / S15-03 ring census (above ice_gpu_map): work still unretired when this submit arrives, and whose it was */
		volatile uint32_t *view = fence_view;
		const int32_t ahead = view != NULL ? (int32_t)(last_fence - view[FENCE_OFF / 4]) : 0;

		cen_ws = cen3_is_ws();
		__atomic_fetch_add(&cen3_sub[cen_ws], 1, __ATOMIC_RELAXED);
		if (cen_ws && ahead > 0) {
			__atomic_fetch_add(&cen3_deep, (uint32_t)ahead, __ATOMIC_RELAXED);
			if ((uint32_t)ahead > cen3_deepmax) {
				cen3_deepmax = (uint32_t)ahead;
			}
			if (!cen3_last_ws) {
				__atomic_fetch_add(&cen3_behind, 1, __ATOMIC_RELAXED);
			}
		}
		cen3_poll();
	}
	if (!hakios_iceland_gpu_redwood_ready() || count == 0 || count > 128 ||
	    submit_ex(rw_space, addresses, words, count, &f, true) != 0) {
		return 0;
	}
	if (cen) {
		cen3_last_ws = cen_ws;
	}
	rw_submits++;
	return f;
}

/* the physical address behind a space's GPU address (0: not mapped) */
static uint64_t
space_pa(struct gspace *s, uint64_t iova)
{
	int t = space_l3(s, iova, false);

	if (t < 0 && s->nblk != 0 && iova >= WINDOW_BASE && iova < WINDOW_BASE + WINDOW_SIZE &&
	    blk_is(s, (unsigned)((iova - WINDOW_BASE) >> 21)) && s->l2_at[(iova >> 30) & 7] > 0) {
		/* K07: inside a 2 MiB block */
		return (s->t[s->l2_at[(iova >> 30) & 7] - 1][iova >> 21 & 0x1ff] & PTE_ADDR) + (iova & (BLK_2M - 1));
	}
	if (t < 0 || !(s->t[t][iova >> 12 & 0x1ff] & 1)) {
		return 0;
	}
	return (s->t[t][iova >> 12 & 0x1ff] & PTE_ADDR) | (iova & 0xfff);
}

/* a hang: fences, ring, both pipes' IB1 / IB2, SQE and protect status, bank 0's fault registers, the first IB's words */
void
ice_gpu_report(const char *why)
{
	struct gspace *s = space_get(last_ib_space);
	uint64_t pa = s != NULL ? space_pa(s, last_ib_iova) : 0;
	const uint32_t pipes[2] = { PIPE_BR, PIPE_BV };

	if (!redwood_on || !api_up || !gate_in()) {
		say("redwood: %s: the GPU service has stopped or is power-cycling (no registers read)\n", why);
		return;
	}
	(void)ifpc_wake();                      /* K1: the GX dump below (a hang's report: work is out, DCVS will not release) */
	say("redwood: %s: fence %u done %u (BV fence %u), submissions %u; ring rptr %u wptr %u, rbbm status %#x int0 %#x\n", why,
	    last_fence, fence_view ? fence_view[FENCE_OFF / 4] : 0, fence_view ? fence_view[BV_FENCE_OFF / 4] : 0, rw_submits,
	    G(G8_CP_RB_RPTR), ring_at, G(G8_RBBM_STATUS), G(G8_RBBM_INT_0_STATUS));
	for (unsigned i = 0; i < 2; i++) {
		aperture(pipes[i]);
		say("redwood: %s: IB1 %#x%08x rem %u (init %u), IB2 %#x%08x rem %u; sqe %#x, protect %#x, hw fault %#x, int %#x\n",
		    i ? "BV" : "BR", G(G8_CP_IB1_BASE + 1), G(G8_CP_IB1_BASE), G(G8_CP_IB1_REM_SIZE), G(G8_CP_IB1_INIT_SIZE),
		    G(G8_CP_IB2_BASE + 1), G(G8_CP_IB2_BASE), G(G8_CP_IB2_REM_SIZE), G(G8_CP_SQE_STATUS_PIPE),
		    G(G8_CP_PROTECT_STATUS_PIPE), G(G8_CP_HW_FAULT_STATUS_PIPE), G(G8_CP_INTERRUPT_STATUS_PIPE));
	}
	aperture(PIPE_NONE);
	if (smmu_readable()) {
		say("redwood: SMMU bank 0: fsr %#x far %#x%08x fsynr0 %#x\n", rd(smmu + SMMU_CB(0) + CB_FSR),
		    rd(smmu + SMMU_CB(0) + CB_FAR + 4), rd(smmu + SMMU_CB(0) + CB_FAR), rd(smmu + SMMU_CB(0) + CB_FSYNR0));
	}
	if (pa != 0) {
		vm_offset_t page = ml_io_map_unmappable((vm_offset_t)(pa & ~(uint64_t)PAGE_MASK), PAGE_SIZE, VM_WIMG_IO);

		if (page != 0) {
			const volatile uint32_t *w = (const volatile uint32_t *)(page + (pa & PAGE_MASK));
			uint32_t left = (uint32_t)((PAGE_SIZE - (pa & PAGE_MASK)) / 4), n = last_ib_dwords < 32 ? last_ib_dwords : 32;

			n = n < left ? n : left;
			for (uint32_t i = 0; i < n; i += 8) {
				say("redwood: first IB at %#llx (%u words) +%u: %08x %08x %08x %08x %08x %08x %08x %08x\n", last_ib_iova,
				    last_ib_dwords, i, w[i], i + 1 < n ? w[i + 1] : 0, i + 2 < n ? w[i + 2] : 0, i + 3 < n ? w[i + 3] : 0,
				    i + 4 < n ? w[i + 4] : 0, i + 5 < n ? w[i + 5] : 0, i + 6 < n ? w[i + 6] : 0, i + 7 < n ? w[i + 7] : 0);
			}
			ml_io_unmap(page, PAGE_SIZE);
		}
	} else {
		say("redwood: the first IB %#llx is not mapped in space %d\n", last_ib_iova, (int)last_ib_space);
	}
	core_state(why);
	gate_out();                     /* (STAB: held for the whole report: a cycle waits for it) */
}

bool
ice_gpu_recover(void)
{
	/* kit2 g-gpu D1: the hang restart (gpu_restart; false with icegpu_restart=0: a hang is reported and the run ends it) */
	return gpu_restart("RedwoodGPU's recover");
}

/* RedwoodGPUStop (gGPULock held): RedwoodGPU sees no GPU from now on; from another thread, the kit's teardown is waited */
void
ice_gpu_stop(void)
{
	redwood_on = false;
	if (redwood_kit_ending) {
		return;
	}
	redwood_stop_asked = true;
	thread_wakeup((event_t)&persist_event);
	for (int i = 0; i < 1000 && redwood_started; i++) {
		sleep_ms(10);
	}
}

/*
 * icegpu_persist=1: the run is ending in order (redwood_adreno_stop, after RedwoodGPUStop, from a thread that may wait):
 * the persistent service is asked for its way down and waited for -- clients torn down, stage 5's clean way down, the
 * re-survey -- so loader_return finds the GPU given back. At most 20 s; then the run ends anyway and a panic's quiesce
 * halts the core's bus. Without icegpu_persist nothing (the timed levels end on their own, as before).
 */
void
hakios_iceland_gpu_end(void)
{
	uint64_t t0 = ms_since_boot();
	uint32_t i;

	if (!persist || kit_phase == 0 || kit_phase == 3) {
		return;
	}
	persist_stop = true;
	thread_wakeup((event_t)&persist_event);
	for (i = 0; i < 2000 && kit_phase != 3; i++) {
		sleep_ms(10);
	}
	say("persist: the run's end: the GPU %s after %llu ms\n", kit_phase == 3 ? "IS GIVEN BACK (way down done)" :
	    "is NOT down in 20 s (the core's bus is halted at loader_return)", ms_since_boot() - t0);
}

/*
 * loader_return (through redwood_adreno_quiesce), the other processors stopped, nothing may sleep or lock: if the core
 * still runs (a panic, or the 20 s above ran out), its bus is halted and the SQE stopped (as core_down, spinning), so
 * nothing the GPU does reaches memory U-Boot and the next kernel reuse. The GMU / power are left (the run is followed by
 * a reset); no line is printed.
 */
void
hakios_iceland_gpu_quiesce(void)
{
	if (!core_live || gpu == 0 || !gmu_readable() || (G(G8_GMU_PWR_CLK_STATUS) & 3) != 0) {
		return;
	}
	core_live = false;
	wr(gpu + 4UL * G8_RBBM_INT_0_MASK, 0);
	wr(gpu + 4UL * G8_GBIF_HALT, GBIF_CLIENT_HALT);
	for (int n = 0; n < 1000000 && (G(G8_GBIF_HALT_ACK) & GBIF_CLIENT_HALT) != GBIF_CLIENT_HALT; n++) {
	}
	wr(gpu + 4UL * G8_GBIF_HALT, GBIF_ARB_HALT);
	for (int n = 0; n < 1000000 && (G(G8_GBIF_HALT_ACK) & GBIF_ARB_HALT) != GBIF_ARB_HALT; n++) {
	}
	wr(gpu + 4UL * G8_CP_SQE_CNTL, 0);
	settle();
}

/* within the kit's serve window: RedwoodGPU started on a space of its own */
static bool
redwood_begin(void)
{
	if (hakios_iceland_gpu_space_create(&rw_space) != 0) {
		say("redwood: no space\n");
		return false;
	}
	rw_free[0].start = WINDOW_BASE;
	rw_free[0].size = WINDOW_SIZE;
	rw_free_count = 1;
	redwood_started = true;
	redwood_on = true;
	RedwoodGPUStart();
	redwood_owned = true;                   /* (after the start: RedwoodGPU's lock exists from here on) */
	if (persist && metal_arg) {
		/* Metal kit 3: the plug-in named before the render server asks (RedwoodMetal.bundle through /redwood/Extensions) */
		metal_named = RedwoodGPUNameMetalPlugin("RedwoodMetal", "NativeAdrenoMetalDevice");
		say("redwood: Metal plug-in RedwoodMetal %s on IOAcceleratorES (icegpu_metal=1)\n", metal_named ? "NAMED" :
		    "NOT named (no accelerator service)");
	}
	say("redwood: RedwoodGPU started on the Adreno 840 (space %u, ASID %u): Turnip's darwin KMD may open it\n", rw_space,
	    2 + rw_space);
	return true;
}

static void
redwood_end(void)
{
	redwood_kit_ending = true;
	rot_down_all();                         /* 31hk2: no blit taken from here; its space given back */
	if (metal_named) {
		/* processes started from here on stay on the software renderer */
		metal_named = !RedwoodGPUNameMetalPlugin("", "");
		say("redwood: Metal plug-in name %s\n", metal_named ? "NOT taken away" : "taken away");
	}
	if (!redwood_stop_asked) {
		RedwoodGPUStop();               /* -> redwood_gpu_stop -> ice_gpu_stop: not ready from here */
	}                                       /* (else the run's end holds RedwoodGPU's lock and waits for this) */
	redwood_on = false;
	if (last_fence) {
		(void)hakios_iceland_gpu_wait(last_fence, 2000);
	}
	say("redwood: RedwoodGPU stopped: %u submissions, %u pages mapped, %u unmaps, %u buffers live, %llu bytes of "
	    "addresses in use\n", rw_submits, rw_maps, rw_unmaps, rw_live, rw_used);
	hakios_iceland_gpu_space_destroy(rw_space);
	rw_space = ~0u;
	redwood_started = false;
}

/* ---- 31hk1 / 31hk2: the A8xx 2D engine's rotated blit (MiniIOMobileFramebuffer's gpurot=1) --------- */

/*
 * Approach from hakios-metal 362a01b (oosexgang/hakios-metal, MIT: render.cpp encodeBlit and probe.cpp, the measured quarter
 * turns of the 2D engine's ROTATE: on A6XX 1 = clockwise, 2 = half, 3 = anticlockwise) and SnapMetal Blit.m
 * (Snapintosh/SnapMetal, MIT: the A8xx 2D blit's packet order); register numbers and fields from Mesa (MIT:
 * src/freedreno/registers/adreno/a6xx.xml A8XX variants, freedreno/vulkan/tu_clear_blit.cc r2d_*). Credited, written
 * here, nothing copied. The sense of ROTATE on A8XX was measured by the 31hk1 probe (gone with C3, K5b).
 *
 * One IB, BR only: CCU colour clean + invalidate; GRAS_A2D_BLT_CNTL (0x8500 on A8XX) with the source rectangle and the
 * destination's; RB_A2D_BLT_CNTL (0x8c00) the same word; RB_A2D_PIXEL_CNTL 0; TPL1_A2D_BLT_CNTL TYPE 2D; SP_A2D_OUTPUT_INFO;
 * TPL1_A2D_SRC_TEXTURE_INFO / SIZE / BASE / PITCH, its flag base / pitch 0; RB_A2D_DEST_BUFFER_INFO / BASE / PITCH, its flag
 * base / pitch 0; CP_BLIT (BLIT_OP_SCALE); CCU colour clean; CP_WAIT_FOR_IDLE. FMT6_8_8_8_8_UNORM on both sides with the
 * same swap (a raw copy of 32-bit pixels, whatever their channel order), R2D_UNORM8, no filter, no scissor, linear, no UBWC.
 * These are GPU context registers written by the command stream (PKT4), as Turnip writes them: no MMIO write, and the
 * a840 has no RB_DBG_ECO_CNTL blit value and no blit_wfi_quirk (Mesa freedreno_devices.py), so no non-context register.
 * RB_CCU_CACHE_CNTL is left as found: either of Turnip's layouts (sysmem / GMEM) serves a sysmem blit.
 * Submitted the way Turnip's IBs are (submit_ex `full`: both CP threads, BV fence, BR waiting for it, then the fence with
 * its interrupt), on an address space of its own (ASID 2 + n): its IB page, its destination, its sources.
 * Lines "icegpu: gpurot".
 */
#define A2D_GRAS_BLT_CNTL       0x8500u         /* (A6XX / A7XX: 0x8400); then SRC_XMIN..YMAX 0x8501-4, DEST_TL / BR 0x8505-6 */
#define A2D_RB_BLT_CNTL         0x8c00u         /* + RB_A2D_PIXEL_CNTL 0x8c01 */
#define A2D_RB_DEST_INFO        0x8c17u         /* + BASE lo / hi 0x8c18-9, PITCH 0x8c1a (bytes >> 6) */
#define A2D_RB_DEST_FLAG        0x8c20u         /* flag base lo / hi, flag pitch */
#define A2D_SP_OUTPUT_INFO      0xa9bfu
#define A2D_TPL1_SRC_INFO       0xb2c0u         /* + SIZE 0xb2c1, BASE lo / hi 0xb2c2-3, PITCH 0xb2c4 (bytes << 3) */
#define A2D_TPL1_SRC_FLAG       0xb2cau         /* flag base lo / hi, flag pitch */
#define A2D_TPL1_BLT_CNTL       0xb2d2u
#define CP_BLIT_OP              0x2cu
#define BLIT_OP_SCALE           3u
#define EV_CCU_CLEAN_COLOR      0x21u
#define FMT6_8_8_8_8_UNORM      0x30u
#define ROT_IB_IOVA             (WINDOW_BASE + 0x00000000ull)   /* one 16 KB page, GPU read-only */
#define ROT_DST_IOVA            (WINDOW_BASE + 0x01000000ull)   /* the panel (31hk2): 64 MB */
#define ROT_DST_BYTES           0x04000000ull
#define ROT_SLOTS               4u
#define ROT_SLOT_BYTES          0x04000000ull
#define ROT_SLOT_IOVA(i)        (WINDOW_BASE + 0x08000000ull + ROT_SLOT_BYTES * (i))  /* sources, GPU read-only */

static uint32_t rot_space = ~0u;
static vm_offset_t rot_ib;              /* the IB page (kernel VA) */
static bool rot_dst_mapped, rot_down;
static uint64_t rot_dst_pa;
static uint32_t rot_dst_w, rot_dst_h, rot_dst_pitch;
static struct {
	const void *key;                /* the surface object, its number and its first page: what is mapped in the slot */
	uint32_t sid, pages;
	uint64_t pa0, used;
} rot_slot[ROT_SLOTS];
static uint64_t rot_use;
static uint32_t rot_last_fence, rot_blits, rot_slot_maps;
static uint64_t rot_submit_abs;
static LCK_GRP_DECLARE(icegpu_rot_group, "iceland-gpurot");
static LCK_MTX_DECLARE(rot_lock, &icegpu_rot_group);

static inline uint32_t
rot_pkt4(uint32_t reg, uint32_t n)
{
	return 4u << 28 | n | odd_parity(n) << 7 | (reg & 0x3ffff) << 8 | odd_parity(reg) << 27;
}

static inline uint32_t
rot_pkt7(uint32_t op, uint32_t n)
{
	return 7u << 28 | n | odd_parity(n) << 15 | op << 16 | odd_parity(op) << 23;
}

/* the blit's IB into rot_ib (the GPU is done with the one before: every blit is waited for); its words */
static uint32_t
rot_build(uint64_t src, uint32_t sw, uint32_t sh, uint32_t spitch, uint64_t dst, uint32_t dw, uint32_t dh, uint32_t dpitch,
    uint32_t rot)
{
	volatile uint32_t *ib = (volatile uint32_t *)rot_ib;
	uint32_t n = 0, cntl = (rot & 7) | FMT6_8_8_8_8_UNORM << 8 | 0xfu << 20;   /* MASK 0xf, IFMT R2D_UNORM8 (0) */

	ib[n++] = rot_pkt7(CP_THREAD_CONTROL, 1);
	ib[n++] = THREAD_BR;
	ib[n++] = rot_pkt7(CP_EVENT_WRITE7, 1);
	ib[n++] = EV_CCU_CLEAN_COLOR;
	ib[n++] = rot_pkt7(CP_EVENT_WRITE7, 1);
	ib[n++] = EV_CCU_INVALIDATE_COLOR;
	ib[n++] = rot_pkt4(A2D_GRAS_BLT_CNTL, 7);
	ib[n++] = cntl;
	ib[n++] = 0;                            /* SRC_XMIN (<< 8) */
	ib[n++] = (sw - 1) << 8;                /* SRC_XMAX */
	ib[n++] = 0;                            /* SRC_YMIN */
	ib[n++] = (sh - 1) << 8;                /* SRC_YMAX */
	ib[n++] = 0;                            /* DEST_TL 0, 0 */
	ib[n++] = (dw - 1) | (dh - 1) << 16;    /* DEST_BR */
	ib[n++] = rot_pkt4(A2D_RB_BLT_CNTL, 2);
	ib[n++] = cntl;
	ib[n++] = 0;                            /* RB_A2D_PIXEL_CNTL: PIXEL_OP_DISABLED */
	ib[n++] = rot_pkt4(A2D_TPL1_BLT_CNTL, 1);
	ib[n++] = 1u << 29;                     /* TYPE A6XX_TEX_2D, RAW_COPY 0 */
	ib[n++] = rot_pkt4(A2D_SP_OUTPUT_INFO, 1);
	ib[n++] = FMT6_8_8_8_8_UNORM << 3 | 0xfu << 12;    /* OUTPUT_IFMT_2D_FLOAT, MASK 0xf */
	ib[n++] = rot_pkt4(A2D_TPL1_SRC_INFO, 5);
	ib[n++] = FMT6_8_8_8_8_UNORM | 1u << 20 | 1u << 22; /* linear, WZYX, UNK20 + UNK22 as Turnip sets them, no filter */
	ib[n++] = sw | sh << 15;                /* SIZE */
	ib[n++] = (uint32_t)src;
	ib[n++] = (uint32_t)(src >> 32);
	ib[n++] = spitch << 3;                  /* PITCH (bits 3..23; a multiple of 128 bytes for TYPE 2D) */
	ib[n++] = rot_pkt4(A2D_TPL1_SRC_FLAG, 3);
	ib[n++] = 0;
	ib[n++] = 0;
	ib[n++] = 0;
	ib[n++] = rot_pkt4(A2D_RB_DEST_INFO, 4);
	ib[n++] = FMT6_8_8_8_8_UNORM;           /* linear, WZYX */
	ib[n++] = (uint32_t)dst;
	ib[n++] = (uint32_t)(dst >> 32);
	ib[n++] = dpitch >> 6;
	ib[n++] = rot_pkt4(A2D_RB_DEST_FLAG, 3);
	ib[n++] = 0;
	ib[n++] = 0;
	ib[n++] = 0;
	ib[n++] = rot_pkt7(CP_BLIT_OP, 1);
	ib[n++] = BLIT_OP_SCALE;
	ib[n++] = rot_pkt7(CP_EVENT_WRITE7, 1);
	ib[n++] = EV_CCU_CLEAN_COLOR;
	ib[n++] = rot_pkt7(CP_WAIT_FOR_IDLE, 0);
	to_memory(rot_ib, (vm_size_t)n * 4);
	return n;
}

/* the space's table pages out to memory (after space_map(..., defer)) */
static void
rot_flush_tables(void)
{
	lck_mtx_lock(&icegpu_submit_lock);
	pend_flush();
	lck_mtx_unlock(&icegpu_submit_lock);
}

/* `bytes` of kernel memory at `kva` (4 KB aligned) into the rotation space at `iova`, 4 KB page by page */
static bool
rot_map_kva(uint64_t iova, vm_offset_t kva, uint64_t bytes, bool read_only)
{
	uint32_t pages = (uint32_t)((bytes + 0xfff) >> 12);

	for (uint32_t i = 0; i < pages; i++) {
		uint64_t pa = kvtophys(kva + 4096ul * i);

		if (pa == 0 || space_map(rot_space, iova + 4096ull * i, pa & ~0xfffull, 4096, read_only, true) != 0) {
			rot_flush_tables();
			return false;
		}
	}
	rot_flush_tables();
	return true;
}

/* PTEs `from`..`to` (pages) of a slot cleared (a smaller surface now in it) */
static void
rot_clear(uint64_t iova, uint32_t from, uint32_t to)
{
	struct gspace *s = space_get(rot_space);

	if (s == NULL) {
		return;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	for (uint32_t i = from; i < to; i++) {
		int t = space_l3(s, iova + 4096ull * i, false);

		if (t >= 0) {
			s->t[t][(iova + 4096ull * i) >> 12 & 0x1ff] = 0;
			pend_add(s, t);
		}
	}
	pend_flush();
	lck_mtx_unlock(&icegpu_submit_lock);
}

/*
 * The space's TLB entries dropped (CB0_TLBIASID + TLBSYNC, the writes hakios_iceland_gpu_space_destroy makes) and the next
 * submission made to switch tables again (the CP's CACHE_INVALIDATE event with CP_SMMU_TABLE_UPDATE): a slot remapped
 */
static void
rot_tlb_all(void)
{
	struct gspace *s = space_get(rot_space);

	if (s == NULL) {
		return;
	}
	lck_mtx_lock(&icegpu_submit_lock);
	(void)ifpc_wake();                      /* K1: before the SMMU TLB writes below */
	wr(smmu + SMMU_CB(0) + CB_TLBIASID, s->asid);
	wr(smmu + SMMU_CB(0) + CB_TLBSYNC, 0);
	writes += 2;
	(void)wait_bits(smmu + SMMU_CB(0) + CB_TLBSTATUS, 1, 0, 100000);
	if (cur_space == rot_space) {
		cur_space = SPACE_KERNEL - 1;   /* (no space has this number: the next submit switches tables) */
	}
	lck_mtx_unlock(&icegpu_submit_lock);
}

/* rot_lock held: the space and its IB page */
static bool
rot_space_up(void)
{
	if (rot_space != ~0u) {
		return true;
	}
	if (!api_up || !aperture_ok || rot_down) {
		return false;
	}
	if (rot_ib == 0 && kmem_alloc(kernel_map, &rot_ib, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) !=
	    KERN_SUCCESS) {
		rot_ib = 0;
		return false;
	}
	if (hakios_iceland_gpu_space_create(&rot_space) != 0) {
		rot_space = ~0u;
		return false;
	}
	if (!rot_map_kva(ROT_IB_IOVA, rot_ib, PAGE_SIZE, true)) {
		hakios_iceland_gpu_space_destroy(rot_space);
		rot_space = ~0u;
		return false;
	}
	bzero(rot_slot, sizeof(rot_slot));
	rot_dst_mapped = false;
	say("gpurot: space %u (ASID %u): IB page %#llx at GPU %#llx, read-only\n", rot_space, 2 + rot_space,
	    kvtophys(rot_ib), ROT_IB_IOVA);
	return true;
}

/* rot_lock held: the space given back (the ring off its tables first) and the IB page freed; false: kept (hung) */
static bool
rot_space_down(void)
{
	if (rot_space == ~0u) {
		return true;
	}
	hakios_iceland_gpu_space_destroy(rot_space);
	if (space_get(rot_space) != NULL) {
		say("gpurot: space %u could not be given back: kept, with its pages (never freed)\n", rot_space);
		return false;
	}
	rot_space = ~0u;
	rot_dst_mapped = false;
	if (rot_ib != 0) {
		kmem_free(kernel_map, rot_ib, PAGE_SIZE);
		rot_ib = 0;
	}
	return true;
}

/* rot_lock held: one blit submitted (not waited for); false: refused */
static bool
rot_submit(uint64_t src, uint32_t sw, uint32_t sh, uint32_t spitch, uint64_t dst, uint32_t dw, uint32_t dh, uint32_t dpitch,
    uint32_t rot, uint32_t *fence)
{
	uint64_t ibva = ROT_IB_IOVA;
	uint32_t words;

	if ((rot & 1) ? (dw != sh || dh != sw) : (dw != sw || dh != sh)) {
		return false;                   /* a quarter turn swaps the sides; anything else would be a scale */
	}
	if (sw == 0 || sh == 0 || sw > 16384 || sh > 16384 || spitch % 128 || dpitch % 64 || (src & 63) || (dst & 63) ||
	    rot > 5) {
		return false;
	}
	words = rot_build(src, sw, sh, spitch, dst, dw, dh, dpitch, rot);
	rot_end_abs = 0;
	rot_submit_abs = mach_absolute_time();
	if (submit_ex(rot_space, &ibva, &words, 1, fence, true) != 0) {
		return false;
	}
	rot_watch = *fence;
	rot_last_fence = *fence;
	rot_blits++;
	return true;
}

/* the GPU's time for the last blit: its submission to the interrupt that saw its fence (us; 0: not seen) */
static uint64_t
rot_gpu_us(void)
{
	uint64_t end = rot_end_abs, ns;

	if (end == 0 || end < rot_submit_abs) {
		return 0;
	}
	absolutetime_to_nanoseconds(end - rot_submit_abs, &ns);
	return ns / 1000;
}

/*
 * 31hk2 (MiniIOMobileFramebuffer gpurot=1): the panel as the blit's destination and the frames' surfaces as its sources.
 * The panel's memory (the boot framebuffer, outside the kernel's DRAM) is mapped into the rotation space read-write: THE
 * GPU WRITES THE MEMORY THE DISPLAY SCANS (a new kind of write target) through a NEW GPU SMMU mapping of that range. Each
 * blit is waited for by the caller (a fence and its interrupt); a slot is remapped only when no blit is in flight.
 */
bool hakios_iceland_gpurot_on(void);
int hakios_iceland_gpurot_target(uint64_t pa, uint32_t w, uint32_t h, uint32_t pitch);
int hakios_iceland_gpurot_blit(const void *key, uint32_t sid, const uint8_t *pixels, uint64_t bytes, uint32_t w, uint32_t h,
    uint32_t pitch, uint32_t rot, uint32_t *fence);
int hakios_iceland_gpurot_wait(uint32_t fence, uint32_t ms, uint64_t *gpu_us);
bool hakios_iceland_gpurot_done(uint32_t fence);

bool
hakios_iceland_gpurot_on(void)
{
	return redwood_on && api_up && aperture_ok && !rot_down;
}

int
hakios_iceland_gpurot_target(uint64_t pa, uint32_t w, uint32_t h, uint32_t pitch)
{
	uint64_t bytes = (uint64_t)pitch * h;
	int rc = -1;

	if (!hakios_iceland_gpurot_on() || pa == 0 || (pa & 0xfff) || bytes == 0 || bytes > ROT_DST_BYTES) {
		return -1;
	}
	lck_mtx_lock(&rot_lock);
	if (rot_dst_mapped && rot_dst_pa == pa && rot_dst_w == w && rot_dst_h == h && rot_dst_pitch == pitch) {
		rc = 0;
	} else if (!rot_dst_mapped && rot_space_up()) {
		if (space_map(rot_space, ROT_DST_IOVA, pa, (bytes + 0xfff) & ~0xfffull, false, true) == 0) {
			rot_flush_tables();
			rot_dst_mapped = true;
			rot_dst_pa = pa;
			rot_dst_w = w;
			rot_dst_h = h;
			rot_dst_pitch = pitch;
			rc = 0;
			say("gpurot: the panel %#llx (%llu KB, %ux%u, %u bytes a row) mapped at GPU %#llx in space %u (ASID %u), "
			    "READ-WRITE: the GPU may write the memory the display scans\n", pa, bytes >> 10, w, h, pitch, ROT_DST_IOVA,
			    rot_space, 2 + rot_space);
		} else {
			rot_flush_tables();
		}
	}
	lck_mtx_unlock(&rot_lock);
	return rc;
}

int
hakios_iceland_gpurot_blit(const void *key, uint32_t sid, const uint8_t *pixels, uint64_t bytes, uint32_t w, uint32_t h,
    uint32_t pitch, uint32_t rot, uint32_t *fence)
{
	vm_offset_t first = (vm_offset_t)pixels & ~(vm_offset_t)0xfff;
	uint64_t off = (vm_offset_t)pixels & 0xfff, pa0;
	uint32_t pages = (uint32_t)((off + bytes + 0xfff) >> 12), slot = ROT_SLOTS;
	int rc = -1;

	if (!hakios_iceland_gpurot_on() || pixels == NULL || off + bytes > ROT_SLOT_BYTES || (off & 63)) {
		return -1;
	}
	lck_mtx_lock(&rot_lock);
	if (!rot_dst_mapped || rot_space == ~0u || (rot_last_fence != 0 && fence_view != NULL &&
	    (int32_t)(fence_view[FENCE_OFF / 4] - rot_last_fence) < 0)) {
		goto out;                       /* (no panel, or the blit before still in flight: the caller copies) */
	}
	pa0 = kvtophys(first);
	for (uint32_t i = 0; i < ROT_SLOTS && slot == ROT_SLOTS; i++) {
		if (rot_slot[i].key == key && rot_slot[i].sid == sid && rot_slot[i].pa0 == pa0 && rot_slot[i].pages >= pages) {
			slot = i;
		}
	}
	if (slot == ROT_SLOTS) {
		bool had;

		slot = 0;
		for (uint32_t i = 1; i < ROT_SLOTS; i++) {
			slot = rot_slot[i].used < rot_slot[slot].used ? i : slot;
		}
		had = rot_slot[slot].pages != 0;
		rot_slot[slot].pages = 0;
		rot_slot[slot].key = NULL;
		if (pa0 == 0 || !rot_map_kva(ROT_SLOT_IOVA(slot), first, (uint64_t)pages << 12, true)) {
			goto out;
		}
		if (had) {
			rot_clear(ROT_SLOT_IOVA(slot), pages, (uint32_t)(ROT_SLOT_BYTES >> 12));
			rot_tlb_all();
		}
		rot_slot[slot].key = key;
		rot_slot[slot].sid = sid;
		rot_slot[slot].pa0 = pa0;
		rot_slot[slot].pages = pages;
		rot_slot_maps++;
	}
	rot_slot[slot].used = ++rot_use;
	rc = rot_submit(ROT_SLOT_IOVA(slot) + off, w, h, pitch, ROT_DST_IOVA, rot_dst_w, rot_dst_h, rot_dst_pitch, rot, fence) ?
	    0 : -1;
out:
	lck_mtx_unlock(&rot_lock);
	return rc;
}

int
hakios_iceland_gpurot_wait(uint32_t fence, uint32_t ms, uint64_t *gpu_us)
{
	int rc = hakios_iceland_gpu_wait(fence, ms);

	if (gpu_us != NULL) {
		*gpu_us = rc == 0 && rot_watch == fence ? rot_gpu_us() : 0;
	}
	return rc;
}

bool
hakios_iceland_gpurot_done(uint32_t fence)
{
	volatile uint32_t *view = fence_view;

	return view == NULL || !api_up || (int32_t)(view[FENCE_OFF / 4] - fence) >= 0;
}

/* the service's end (redwood_end): no blit taken from here; the last waited for (200 ms), the space given back */
static void
rot_down_all(void)
{
	lck_mtx_lock(&rot_lock);
	rot_down = true;
	if (rot_space != ~0u) {
		if (rot_last_fence != 0 && hakios_iceland_gpu_wait(rot_last_fence, 200) != 0) {
			say("gpurot: the last blit (fence %u) is not done at the way down: space %u kept\n", rot_last_fence, rot_space);
		} else {
			(void)rot_space_down();
		}
		say("gpurot: down: %u blits, %u slot maps\n", rot_blits, rot_slot_maps);
	}
	lck_mtx_unlock(&rot_lock);
}

/*
 * 31bm1 / 31st1: kern.icebench_phase (world-writable int): the touch script's phase (libhakios.input.dylib inject_bench.c);
 * MiniIOMobileFramebuffer.cpp reads hakios_icebench_phase each frame and splits its frame statistics by it.
 */
volatile int hakios_icebench_phase;
volatile uint64_t hakios_icebench_at;

static int
sysctl_icebench_phase SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = hakios_icebench_phase, error, changed = 0;

	error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value < 0 || value > 9999) {
		return EINVAL;
	}
	hakios_icebench_at = mach_absolute_time();
	hakios_icebench_phase = value;
	return 0;
}

SYSCTL_PROC(_kern, OID_AUTO, icebench_phase, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    sysctl_icebench_phase, "I", "31bm1: the touch benchmark's phase (frame statistics split by it)");

/* PERF1 icegpu_fixtest=1 (TEST ONLY, the block below dwb_until): kern.icegpu_fixmhz, the MHz DCVS is held at (0 = free) */
static int
sysctl_icegpu_fixmhz SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = fixtest_level != 0 ? (int)gpu_mhz[fixtest_level] : 0, error, changed = 0;

	error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (fixtest_arg != 1 || !dcvs_on) {
		return EPERM;
	}
	if (value < 0 || value > 5000) {
		return EINVAL;
	}
	fixtest_level = value == 0 ? 0 : dcvs_level_for((uint32_t)value);
	if (fixtest_sets++ < 64) {
		say("dcvs: fixtest: kern.icegpu_fixmhz=%d: %s%u MHz (level %u)\n", value, fixtest_level ? "held at " : "free, DCVS from ",
		    fixtest_level ? gpu_mhz[fixtest_level] : gpu_mhz[dcvs_cur], fixtest_level ? fixtest_level : dcvs_cur);
	}
	hakios_iceland_gpu_kick();
	return 0;
}

SYSCTL_PROC(_kern, OID_AUTO, icegpu_fixmhz, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    sysctl_icegpu_fixmhz, "I", "PERF1 test (icegpu_fixtest=1 only): hold the GPU at the level at or above this MHz, 0 = DCVS");

/*
 * P123-108: kern.icesw_run, read only: is a slow animation on the screen now; since boot the pictures that came 50 ms to 1.5 s after
 * the last, the slow animations found, how often a picture at most 50 ms after the last ended one (each time at most two pictures lose
 * one vote), the times the clock was let go; the level votes with their mean and longest time; the GPU's clock now
 */
static int
sysctl_icesw_run SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char line[200];

	snprintf(line, sizeof(line), "slow %u pictures %u found %u runs %u rests %u votes %u vote_us %llu longest_us %u mhz %u",
	    hakios_ui_slow(mach_absolute_time()) ? 1u : 0u, hakios_ui_slow_stat[0], hakios_ui_slow_stat[1], hakios_ui_slow_stat[2], rest_lets,
	    vote_n, vote_n != 0 ? vote_us / vote_n : 0, vote_max_us, hakios_iceland_gpu_cur_mhz());
	return SYSCTL_OUT(req, line, strlen(line) + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icesw_run, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_icesw_run, "A", "P123-108: slow animations and the GPU clock let go between their pictures (icesw_run=0 off)");

/* ---- all of it ------------------------------------------------------------------------------------------------------ */

/*
 * S11 g6, the tablet probe (icegpu_early=1 on the UniXNU route, before the root): what the run reached, said in one line at its
 * end ("icegpu: PROBE PASS ..." / "icegpu: PROBE FAIL ..."), for a grep of the log A3 brings back. Not with icegpu_persist.
 */
static const char *probe_stop;          /* why the run stopped before the GPU was up, or NULL */
static bool probe_fw, probe_tables, probe_up, probe_clean = true, probe_core, probe_api, probe_cx_on;
static uint32_t probe_differ = UINT32_MAX;

static void
probe_report(uint32_t stage, bool early)
{
	const char *at = NULL;
	char why[48];

	/* (short strings: the kernel's __TEXT has ~4 KB to spare in the collection's hole) */
	why[0] = 0;
	if (probe_stop != NULL) {
		at = probe_stop;
	} else if (stage < 2) {
		at = !probe_fw ? "firmware" : !probe_tables ? "cmd-db tables" : NULL;
	} else if (!probe_up) {
		at = "GMU start";
	} else if (stage >= 4 && !probe_core) {
		at = "core (SQE, zap, CP init, fence)";
	} else if (stage >= 6 && !probe_api) {
		at = "API self-test";
	} else if (stage >= 3 && !probe_clean) {
		at = "clean way down";
	} else if (probe_cx_on) {
		at = "CX left on";
	} else if (stage >= 3 && probe_differ != 0) {
		snprintf(why, sizeof(why), "re-survey (%u differ)", probe_differ);
		at = why;
	}
	if (at != NULL) {
		say("PROBE FAIL stage %u%s: at %s; fw %s, tables %s\n", stage, early ? " early" : "", at, probe_fw ? "ok" : "NO",
		    probe_tables ? "ok" : "NO");
		return;
	}
	say("PROBE PASS stage %u%s: %s%s%s%s%s\n", stage, early ? " early" : "", stage < 2 ? "survey, fw, tables" : "GMU up",
	    stage >= 4 ? ", SQE, zap, CP init, fence" : "", stage >= 5 ? ", IB + IRQ fence" : "",
	    stage >= 6 ? ", spaces, submit, wait" : "", stage >= 3 ? ", down clean, all put back" : "");
}

static void
icegpu_run(uint32_t stage)
{
	const uint32_t speed = 1, binmask = 0x4;
	uint32_t hold = 10, found_sysreset = 1, found_pwrclk = 3, delay = 3000;
	bool have_fw, have_tables, up = false, clean = true, memory = false, core_ok = false, api_ok = false;

	PE_parse_boot_argn("icegpu_metal", &metal_arg, sizeof(metal_arg));
	if (persist) {
		/*
		 * ipad14m: the kit thread starts ~0.8 s before launchd (redwood_input_init) and the whole bring-up takes ~70 ms; only
		 * the 3 s start delay put the service (07:30:49.1) after launchd (07:30:46.9). Without it the GPU serves before
		 * launchd starts the render server.
		 */
		delay = 0;
	}
	stage5 = stage >= 5;
	stage6 = stage >= 6;
	scm_waitq = stage >= 5;
	if (delay != 0) {
		sleep_ms(delay);
	}
	gcc = ml_io_map(GCC_PHYS, GCC_SIZE);
	gpu = ml_io_map(GPU_PHYS, GPU_SIZE);
	smmu = ml_io_map(SMMU_PHYS, SMMU_SIZE);
	cmd_db = (const uint8_t *)ml_io_map_unmappable(CMD_DB_PHYS, CMD_DB_SIZE, VM_WIMG_WCOMB);
	if (!gcc || !gpu || !smmu || !cmd_db) {
		say("cannot map the blocks\n");
		probe_stop = "mapping";
		return;
	}
	say("Adreno 840 survey kit, stage %u (hold %u s, speed index %u, bin mask %#x)%s\n", stage, hold, speed, binmask,
	    persist ? ": PERSISTENT SERVICE (icegpu_persist=1)" : "");
	if (persist) {
		say("persist: coming up at %llu ms since boot (self-test off, start delay %u ms)\n", ms_since_boot(), delay);
		say_when("after the start delay");
	}

	/* 1: the survey */
	say("survey: CX %s (GDSCR %#x status %#x), GMU block %s, SMMU %s\n", cx_on() ? "ON" : "off", CC(CX_GDSCR),
	    CC(CX_GDS_HW_CTRL), gmu_readable() ? "readable" : "NOT read (CX or its clocks off)",
	    smmu_readable() ? "readable" : "NOT read (CX or its clock off)");
	survey(&found, false);
	if (found.gmu) {
		uint32_t slices = CXM(G8_CX_MISC_CX_MISC_SLICE_ENABLE_FINAL) & 7;

		found_sysreset = G(G8_GMU_CM3_SYSRESET);
		found_pwrclk = G(G8_GMU_PWR_CLK_STATUS);
		say("survey: GMU sysreset %#x init %#x (%s), GX %s; slices %#x -> chip id %#x\n", found_sysreset,
		    G(G8_GMU_CM3_FW_INIT_RESULT), (found_sysreset & 1) ? "held in reset" : "RUNNING",
		    (found_pwrclk & 3) == 3 ? "off" : "ON", slices, DT_CHIP_ID | (uint32_t)__builtin_popcount(slices) << 4);
	}
	have_fw = fw_check();
	have_tables = tables_build(binmask);
	probe_fw = have_fw;
	probe_tables = have_tables;
	say("survey done: %u register writes so far (0 expected)\n", writes);
	if (stage < 2) {
		return;
	}
	if (!have_fw || !have_tables) {
		say("stage %u needs the firmware and the tables: stopping after the survey\n", stage);
		probe_stop = !have_fw ? "firmware" : "cmd-db tables";
		return;
	}
	if (speed >= n_gpu) {
		say("speed index %u is not a level 1..%u: stopping\n", speed, n_gpu - 1);
		probe_stop = "speed index";
		return;
	}
	if (!(found_sysreset & 1)) {
		say("the GMU's CM3 is out of reset already: an earlier kernel or the boot chain left it; not starting over it\n");
		probe_stop = "survey (GMU runs)";
		return;
	}
	if ((found_pwrclk & 3) != 3) {
		say("GX has power already: not starting over it\n");
		probe_stop = "survey (GX on)";
		return;
	}

	/* 2: up */
	if (!memory_make()) {
		memory_free();
		probe_stop = "GMU memory";
		return;
	}
	memory = true;
	if (persist) {
		say_when("survey, firmware and tables done");
	}
	up = power_up() && smmu_context_on() && gmu_up(speed);
	cxvote_drop(up ? "the GMU runs" : "the GMU did not come up");  /* S16 K2 GN-10 */
	if (persist) {
		say_when(up ? "the GMU is up" : "the GMU did NOT come up");
	}
	if (up && stage >= 4) {      /* (stage 5: the same, plus its additions inside core_up) */
		core_ok = core_up();
		core_live = core_sqe_on;        /* (a panic's loader_return halts its bus from here: hakios_iceland_gpu_quiesce) */
		if (persist) {
			say_when(core_ok ? "the core is up (stage 5's checks done)" : "the core did NOT come up");
		}
		if (!core_ok) {
			say("CORE FAILED: the GMU's way down follows (clean)\n");
		} else if (stage6 && persist) {
			/* the GPU kept for the system: no hold, no self-test */
			hold = 0;
			api_ok = api_open() && aperture_ok;
#if defined(XNU_TARGET_OS_OSX)
			if (api_ok) {
				cc_probe();     /* CHX (G2): before any client; nothing without its words */
			}
#endif
			if (api_ok) {
				dev_serve();    /* until the run's end (hakios_iceland_gpu_end / RedwoodGPUStop) */
			} else {
				say("persist: THE API DID NOT COME UP (%s): no service; the way down follows\n", !api_up ?
				    "fence view not mapped" : !aperture_ok ? "TZ refused the SMMU aperture" : "the API did not open");
			}
			api_down();
		} else if (stage6) {
			api_ok = api_selftest(hold);
			hold = 0;               /* (the self-test held the GPU with its submissions) */
#if defined(XNU_TARGET_OS_OSX)
			if (api_ok) {
				/* g6b-1 (iceagx_client=1 iceagx_selftest=2): the ABI v2 client driven on this GPU, then withdrawn */
				agx_probe_window();
			}
#endif
			api_down();
		}
	}
	if (up) {
		for (uint32_t s = 1; s <= hold; s++) {
			sleep_ms(1000);
			heartbeat(s);
		}
	} else {
		say("UP FAILED: back the short way\n");
	}

	/* down */
	if (core_oob || core_sqe_on || zap_loaded) {
		core_down();
	}
	if (gmu_readable() && (gmu_started || fw_loaded)) {
		if (up && stage >= 3) {
			clean = gmu_shutdown();
		} else {
			gmu_force_off();
		}
		gx_check();
	}
	if (gmu_readable() && G(G8_GMU_CM3_SYSRESET) != 1) {
		say("THE GMU IS NOT IN RESET (%#x): its memory is kept (never freed)\n", G(G8_GMU_CM3_SYSRESET));
		memory = false;
	}
	if (core_cb >= 0 && !smmu_readable()) {
		say("the SMMU is not readable any more: the core's context is left (memory kept)\n");
		memory = false;
	}
	core_smmu_off();
	if (smmu_readable()) {
		smmu_context_off();
	} else if (ctx_cb >= 0) {
		say("the SMMU is not readable any more: its context is left (memory kept)\n");
		memory = false;
	}
	if (hfi != NULL) {
		ml_io_unmap((vm_offset_t)hfi, HFI_SIZE);
		hfi = NULL;
	}
	power_back();
	if (memory) {
		memory_free();
	}
	say("down: %s; CX %s, %u register writes in all\n", up ? (stage >= 3 ? (clean ? "clean" : "clean way FAILED, forced")
	    : "forced (stage 2)") : "after a failure", cx_on() ? "STILL ON" : "off", writes);
	if (up) {
		say("RESULT: chip id %#x, GMU firmware %#x, always-on %u Hz, %u GPU levels, %u bus levels%s\n", chip_id, fw_version,
		    ao_hz, n_gpu, n_bw, stage < 4 ? "" : !core_ok ? "; CORE FAILED" : persist ? (api_ok ? "; CORE OK, PERSISTENT SERVICE: served until the run's end" :
		    "; CORE OK, PERSISTENT SERVICE FAILED") : stage6 ? (api_ok ? "; CORE OK, API: spaces, submit, wait, hold OK" : "; CORE OK, API FAILED") : stage5 ? "; CORE: SQE, zap, secure exit, FENCE OK, protect, hwcg, IB + FENCE 2 OK, TLBIVA OK" : "; CORE: SQE, zap, secure exit, FENCE OK");
	}
	probe_up = up;
	probe_clean = clean;
	probe_core = core_ok;
	probe_api = api_ok;
	probe_cx_on = cx_on();
	if (stage >= 3) {
		uint32_t differ;

		survey(&after, true);
		differ = survey_compare(&found, &after);
		probe_differ = differ;
		say("re-survey: %u registers differ from what was found%s\n", differ, differ ? "" : ": ALL PUT BACK");
	}
}

static bool kit_early;                  /* icegpu_early=1: started from GenericARMPE, before the root */

static void
icegpu_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t stage = (uint32_t)(uintptr_t)parameter;

	icegpu_run(stage);
	if (persist) {
		say("persist: the kit's thread is done at %llu ms since boot%s\n", ms_since_boot(), persist_stop ?
		    " (the run's end is waiting for this)" : "");
	} else {
		probe_report(stage, kit_early);
	}
	kit_phase = 3;
}

void hakios_iceland_gpu_init_early(void);

void
hakios_iceland_gpu_init(void)
{
	static bool started;    /* (from GenericARMPE with icegpu_early=1, else from redwood_input_init: once) */
	uint32_t stage = 0;
	thread_t thread;

	if (started || !PE_parse_boot_argn("icegpu", &stage, sizeof(stage)) || stage == 0) {
		return;
	}
	started = true;
#if defined(XNU_TARGET_OS_OSX)
	{
		uint32_t want = 0, k3 = 0;      /* KIT3 G2: icegpu_spaces=64 (or icekit3 bit 1) */

		if (!PE_parse_boot_argn("icegpu_spaces", &want, sizeof(want)) && PE_parse_boot_argn("icekit3", &k3, sizeof(k3)) &&
		    (k3 & 2)) {
			want = SPACES_CAP;
		}
		if (want == SPACES_CAP) {
			spaces_max = SPACES_CAP;
			printf("icegpu: icegpu_spaces=%u: %u GPU address spaces (ASID 2..%u), %u bytes\n", want, spaces_max,
			    spaces_max + 1, (unsigned)(spaces_max * sizeof(struct gspace)));
		}
	}
	spaces = kalloc_data(SPACES_MAX * sizeof(*spaces), Z_WAITOK | Z_ZERO);
	if (spaces == NULL) {
		printf("icegpu: no memory for the %u address spaces; the GPU stays off\n",
		    (unsigned)(SPACES_MAX * sizeof(*spaces)));
		return;
	}
	/* CHX (G2): the coherence probe's words, all off by default (cc_probe) */
	PE_parse_boot_argn("iceagx_cc", &cc_arg, sizeof(cc_arg));
	PE_parse_boot_argn("iceagx_ccprobe", &ccprobe_arg, sizeof(ccprobe_arg));
	PE_parse_boot_argn("iceagx_rosnoop", &rosnoop_arg, sizeof(rosnoop_arg));
	PE_parse_boot_argn("iceagx_rwsnoop", &rwsnoop_arg, sizeof(rwsnoop_arg));      /* KIT3 G3 */
	{
		uint32_t k3 = 0;        /* KIT3: icekit3 bit 2 */

		if (rwsnoop_arg == 0 && PE_parse_boot_argn("icekit3", &k3, sizeof(k3)) && (k3 & 4)) {
			rwsnoop_arg = 1;
		}
	}
	if (cc_arg == 2 || ccprobe_arg != 0 || rosnoop_arg != 0 || rwsnoop_arg != 0) {
		say("chx: iceagx_cc=%u iceagx_ccprobe=%u iceagx_rosnoop=%u: the IO coherence probe runs once the API is up, before any "
		    "client%s\n", cc_arg, ccprobe_arg, rosnoop_arg, rwsnoop_arg != 0 ? " (iceagx_rwsnoop=1: writable imports too)" : "");
	}
#endif
	if (stage > 6) {
		stage = 6;
	}
	PE_parse_boot_argn("icegpu_persist", &persist, sizeof(persist));
	if (persist && stage != 6) {
		say("icegpu_persist=1 needs icegpu=6 (stage %u): ignored\n", stage);
		persist = 0;
	}
	/* kit2 g-gpu D1: the hang restart (default on, as sheng's) and its tablet proof (default off) */
	{
		bool restart_given = PE_parse_boot_argn("icegpu_restart", &restart_arg, sizeof(restart_arg));
		uint32_t rec_in = 1;    /* S16 K2 (GN-01): code default 1 again, now that the recovery takes the warm reset first; icegpu_recover=0 is off */

		PE_parse_boot_argn("icegpu_recover", &rec_in, sizeof(rec_in));        /* S15-G, S16 K2: built in 1, off-word 0 */
		recover_arg = rec_in != 0;
		if (recover_arg && !restart_given && restart_arg == 1) {
			restart_arg = 4;        /* yz 37f56ffd: only the hung job skipped (an explicit icegpu_restart wins) */
			rec_warm_first = 1;     /* S16 K2 GN-01: the warm reset first, the CX cycle only if its steps stop */
		}
		if (recover_arg) {
			say("icegpu_recover=1: hang recovery: icegpu_restart %u%s, %s, a failed step the only loss; rows \"recover:\"\n",
			    restart_arg, restart_given ? " (given)" : " (the built-in mode)", rec_warm_first ?
			    "the warm reset first (restart_core), the CX power cycle only if it stops" : "the CX cycle / reset as icegpu_restart says");
		}
		/* S16 K2 GN-05: a cap on refused DCVS votes in a row (icegpu_dcvs=2); built in 8, icegpu_dcvs_refcap=0 off */
		dcvs_refcap = 8;
		PE_parse_boot_argn("icegpu_dcvs_refcap", &dcvs_refcap, sizeof(dcvs_refcap));
		/* S16 K2 GN-10: APPS votes gfx / gmxc around a CX power-up; INST17R1: code default 0 (GMU no answer to GX_BW_PERF_VOTE on SM8850 with early AP ARC votes, bisect cbis2 16 Dec; opt-in via icegpu_cxvote=1) */
		cxvote_on = 0;
		PE_parse_boot_argn("icegpu_cxvote", &cxvote_on, sizeof(cxvote_on));
		cxvote_on = cxvote_on != 0;
	}
	PE_parse_boot_argn("icegpu_rpfault", &rpfault_arg, sizeof(rpfault_arg));       /* KBT, default 1 */
	PE_parse_boot_argn("icegpu_hangtest", &hangtest_arg, sizeof(hangtest_arg));
	if (restart_arg > 4) {
		restart_arg = 1;        /* (STAB: 0 off, 1 the reset, 2 the CX power cycle; PEER1 1.3: 3 that cycle plus
					 * containment; S10G K2: 4 that cycle, only the hung job skipped; anything else is today's 1) */
	}
	PE_parse_boot_argn("icegpu_cyc", &cyc_arg, sizeof(cyc_arg));   /* STAB3 (G-1), default 0, with icegpu_restart>=2 */
	if (cyc_arg != 0) {
		say("icegpu_cyc=%#x: the CX cycle's extra steps%s\n", cyc_arg, restart_arg >= 2 ? "" : " (inert)");
	}
	PE_parse_boot_argn("icegpu_eco25", &eco25_arg, sizeof(eco25_arg));     /* STAB (B-G2), default 0 */
	if (eco25_arg) {
		say("icegpu_eco25=1: TPL1_DBG_ECO_CNTL1 gets bit 25 (0x02000720, linux add56531)\n");
	}
	kit_init_at = mach_absolute_time();
	kit_phase = 1;
	if (kernel_thread_start(icegpu_thread, (void *)(uintptr_t)stage, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	} else {
		kit_phase = 3;
	}
}

/*
 * S16 K2 C2-M06 (icewake_votelog, built in 1, off-word 0; log only, no write): the GPU's side of the wake vote census. cs15sl
 * (S15 sleep run) showed the CX votes withdrawn for the sleep (icesleep_cx) but no line that the GPU's own votes came back.
 * Called by the sleep driver at will-sleep and after the wake's re-vote (tags "pre-sleep", "wake"); lists what this driver holds:
 * the CX GDSC, the GMU, DCVS's level and bus vote, the ui floor, the APPS ARC vote of GN-10. Reads no GPU register (cx_on() reads
 * GPU_CC, always on) and takes no lock.
 */
void hakios_iceland_gpu_votelog(const char *tag, uint64_t ms);

void
hakios_iceland_gpu_votelog(const char *tag, uint64_t ms)
{
	if (gpu == 0 || gcc == 0) {
		return;                 /* (the kit never ran: nothing mapped, nothing held) */
	}
	say("votes: %s +%llu ms: CX %s (GDSCR %#x), GMU %s, api %s, DCVS %s at %u MHz (bus floor %u kB/s), ui floor %u MHz, cxvote held %u "
	    "(takes %u, not done %u), dcvs refused %u in a row of %u\n", tag, ms, cx_on() ? "ON" : "off", CC(CX_GDSCR),
	    gmu_started ? "started" : "stopped", api_up ? "up" : "DOWN", dcvs_on ? "on" : "off", dcvs_on ? gpu_mhz[dcvs_cur] : 0,
	    slumber_kbps, dcvs_floor_level ? gpu_mhz[dcvs_floor_level] : 0, cxvote_held, cxvote_takes, cxvote_fail, dcvs_ref_run,
	    dcvs_refused);
}

/*
 * S11 g6, boot-arg icegpu_early=1 (with icegpu=N): the kit started from GenericARMPE once the processors are registered,
 * before the root is mounted, so a tablet run that stops at the root wait (the UniXNU route, until S8's root) still runs it;
 * A3's re-entry brings its lines back (reset-after; loader_return quiesces the core first). Without it the kit starts
 * from redwood_input_init, after the root, as before. Nothing here reads or writes storage: the firmware is the images
 * linked into the kernel (fw_image), and none of the stages touches a disk.
 */
void
hakios_iceland_gpu_init_early(void)
{
	uint32_t early = 0, stage = 0;

	if (!PE_parse_boot_argn("icegpu_early", &early, sizeof(early)) || early == 0 ||
	    !PE_parse_boot_argn("icegpu", &stage, sizeof(stage)) || stage == 0) {
		return;
	}
	kit_early = true;
	say("early start, stage %u: before the root\n", stage);
	hakios_iceland_gpu_init();
}

/*
 * gains1 (21 Nov): the GPU row of the memory telemetry (osfmk/arm64/hakios_memtel.c, icemem=). What this driver holds,
 * read when asked, with no state of its own: the GPU spaces in use, the page-table memory they took (their table
 * groups), the 4 KB pages their windows map (the valid entries of their level-3 tables -- every client's buffers,
 * Turnip's and RedwoodGPU's, as the GPU sees them), and the icegpu device's buffers (kernel pages / imported, i.e.
 * wired user pages). Under icegpu_submit_lock (the spaces) and icegpu_dev_lock (the buffers), each held only for its
 * own walk.
 */
void hakios_iceland_gpu_mem_row(uint32_t *spaces_used, uint64_t *table_bytes, uint64_t *mapped_pages, uint64_t *dev_kernel,
    uint64_t *dev_wired);

void
hakios_iceland_gpu_mem_row(uint32_t *spaces_used, uint64_t *table_bytes, uint64_t *mapped_pages, uint64_t *dev_kernel,
    uint64_t *dev_wired)
{
	*spaces_used = 0;
	*table_bytes = 0;
	*mapped_pages = 0;
	*dev_kernel = 0;
	*dev_wired = 0;
#if defined(XNU_TARGET_OS_OSX)
	if (spaces == NULL) {
		return;
	}
#endif
	lck_mtx_lock(&icegpu_submit_lock);
	for (uint32_t i = 0; i < SPACES_MAX; i++) {
		const struct gspace *s = &spaces[i];

		if (!s->used) {
			continue;
		}
		(*spaces_used)++;
		*table_bytes += (uint64_t)((s->n + TABLES_PER_GROUP - 1) / TABLES_PER_GROUP) * TABLES_PER_GROUP * TABLE_BYTES;
		*mapped_pages += 512ull * s->nblk;      /* K07: the 2 MiB blocks' pages */
		for (uint32_t k3 = 0; k3 < SPACE_L3; k3++) {
			const uint64_t *t;

			if (s->l3_at[k3] <= 0 || (unsigned)(s->l3_at[k3] - 1) >= s->n) {
				continue;
			}
			t = s->t[s->l3_at[k3] - 1];
			for (uint32_t e = 0; e < 512; e++) {
				*mapped_pages += t[e] & 1;
			}
		}
	}
	lck_mtx_unlock(&icegpu_submit_lock);
	lck_mtx_lock(&icegpu_dev_lock);
	for (uint32_t h = 0; h < DEV_BOS; h++) {
		if (dev_bo[h].va == 0) {
			continue;
		}
		if (dev_bo[h].map != NULL) {
			*dev_wired += dev_bo[h].size;
		} else {
			*dev_kernel += dev_bo[h].size;
		}
	}
	lck_mtx_unlock(&icegpu_dev_lock);
}
