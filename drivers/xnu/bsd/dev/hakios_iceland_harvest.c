/*
 * Harvest kits 18 / 19 (31 Oct 2026): items other ports of iOS to Qualcomm phones solved, each behind its own boot-arg,
 * nothing at all without it. Lines "iceh: ", "icepath: ", "icedpu: ", "iceidle: " (the loader keeps "ice" lines).
 *
 *   icepathlog=NAME   (log only) every FAILED open/openat of a process called NAME (the first 400): path, flags,
 *                     errno. After ShueiTsuki/data-a-live patches 0285/0323 (pathlog; same SoC, xnu-8796). For the
 *                     poster store ("errno=-1"), cfprefsd and the daemons that crash-loop.
 *   icedpu=1          (class B: reads only) the display controller (MDSS 0x09800000, DPU 13.0) as the bootloader left
 *                     it: control paths, every source pipe with an address (format, sizes, stride, the address it
 *                     fetches), mixers, DSI interfaces 1-2, a second look 100 ms later (frame counters move?), and
 *                     the apps-SMMU route of the display stream (SID 0x800). Registers and offsets from data-a-live
 *                     wsl/pandora_dpu.c (patch 0215, read-only probe on SM8850) = mainline dpu_13_0_kaanapali.h.
 *                     Step 1 towards the display reading the GPU's frames itself (their 0217: 60 -> 110 fps, no CPU
 *                     copy); the writes that would need are kit 19 material and NOT here.
 *   iceidle=1         (class C stage 1: PSCI queries only) PSCI_VERSION and PSCI_FEATURES(CPU_SUSPEND /
 *                     SET_SUSPEND_MODE / STAT_RESIDENCY) asked once, logged; nothing changed.
 *   iceidle=2         (class C stage 2: NEW firmware call) idle cores enter the DT's "retention" state, PSCI
 *                     CPU_SUSPEND(0x4) (standby, context kept, no entry point), when the next timer is >= 560 us
 *                     (cpu 0-5) / 686 us (cpu 6-7) away; WFI otherwise; 8 refusals on a core -> WFI only again.
 *                     After data-a-live wsl/pandora_cpu_idle.c (0215). Started 20 s after this init; a census every 30 s.
 *   (icebl_ui=1: the brightness service, iokit/Kernel/HakiosIcelandBacklightUI.cpp)
 */
#include <sys/param.h>
#include <sys/systm.h>
#include <sys/proc.h>
#include <sys/errno.h>
#include <kern/clock.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>

#include <stdarg.h>
/*
 * macOS: nothing of this file is built: it is the iPadOS harvest kit, and the prelinked collection
 * has no room for it. What the ath12k driver needs there (the PCIe0 bring-up, the getters, the
 * firmware) is bsd/dev/hakios_iceland_pcie.c. The iOS build is this file unchanged.
 */
#if !defined(XNU_TARGET_OS_OSX)
/* 46cn4e: every line still goes to the console; the Wi-Fi ones (icepcie / icewifi) are also kept in the board layer's
 * Wi-Fi log buffer (hakios_iceland_ath12k.c), dumped at the first SYS_ERR and at 285 s */
extern void hakios_iceland_wifilog_add(const char *line);
static void say_f(const char *fmt, ...) __printflike(1, 2);
static void
say_f(const char *fmt, ...)
{
	char b[768];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	printf("%s", b);
	if (strncmp(b, "icepcie", 7) == 0 || strncmp(b, "icewifi", 7) == 0) {
		hakios_iceland_wifilog_add(b);
	}
}
#define say(...) say_f(__VA_ARGS__)

extern vm_offset_t ml_io_map_unmappable(vm_offset_t, vm_size_t, unsigned int);
extern uint64_t kvtophys(vm_offset_t va);
extern void IOSleep(unsigned int milliseconds);

void hakios_iceland_harvest_init(void);
void iceland_ath12k_link(void);   /* (B) route: fill the ath12k board layer's getters after the link-up */

/* ---- icepathlog=NAME ------------------------------------------------------------------------------------------- */

static char pathlog_name[MAXCOMLEN + 1];
static uint32_t pathlog_said;

int hakios_pathlog_want(void);
int
hakios_pathlog_want(void)
{
	char name[MAXCOMLEN + 1];

	if (pathlog_name[0] == 0 || pathlog_said >= 400) {
		return 0;
	}
	proc_selfname(name, sizeof(name));
	return strncmp(name, pathlog_name, MAXCOMLEN) == 0;
}

void hakios_pathlog_open(user_addr_t path, int kernel_path, int flags, int error);
void
hakios_pathlog_open(user_addr_t path, int kernel_path, int flags, int error)
{
	char buf[256];
	size_t len = 0;
	int e;

	if (kernel_path) {
		e = copystr(CAST_DOWN(const void *, path), buf, sizeof(buf), &len);
	} else {
		e = copyinstr(path, buf, sizeof(buf), &len);
	}
	if (e != 0 && e != ENAMETOOLONG) {
		strlcpy(buf, "?", sizeof(buf));
	}
	buf[sizeof(buf) - 1] = 0;
	pathlog_said++;
	say("icepath: %s[%d] open %s flags %#x -> errno %d\n", pathlog_name, proc_selfpid(), buf, flags, error);
}

/* ---- icedpu=1: the display controller, read only ------------------------------------------------------------ */

#define DPU_MDSS_PA   0x09800000u
#define DPU_MDSS_LEN  0x001c8800u
#define DPU_MDP       0x1000u
#define DPU_CTL(n)    (DPU_MDP + 0x1f000u + 0x1000u * (n))
#define DPU_LM(n)     (DPU_MDP + 0x103000u + 0x8000u * (n))
#define DPU_INTF(n)   (DPU_MDP + 0x18d000u + 0x1000u * (n))
#define DPU_REC0      0x1000u
#define DPU_REC1      0x3000u
#define DPU_SMMU_PA   0x15000000u
#define DPU_SID       0x800u

static const struct {
	const char *name;
	uint32_t base;
} dpu_sspp[] = {
	{ "vig0", 0x2b000 }, { "vig1", 0x34000 }, { "vig2", 0x3d000 }, { "vig3", 0x46000 },
	{ "dma0", 0x97000 }, { "dma1", 0xa0000 }, { "dma2", 0xa9000 }, { "dma3", 0xb2000 },
	{ "dma4", 0xbb000 }, { "dma5", 0xc4000 },
};

static vm_offset_t dpu_va;

static inline uint32_t
dpu_rd(uint32_t off)
{
	return *(volatile uint32_t *)(dpu_va + off);
}

static inline uint32_t
io_rd(vm_offset_t va, uint32_t off)
{
	return *(volatile uint32_t *)(va + off);
}

static void
dpu_sample(const char *when, uint32_t pipes)
{
	say("icedpu: %s: intf1 frame %u line %u status %08x | intf2 frame %u line %u | ctl0 flush %08x ctl1 flush %08x\n", when,
	    dpu_rd(DPU_INTF(1) + 0xac), dpu_rd(DPU_INTF(1) + 0xb0), dpu_rd(DPU_INTF(1) + 0x26c), dpu_rd(DPU_INTF(2) + 0xac),
	    dpu_rd(DPU_INTF(2) + 0xb0), dpu_rd(DPU_CTL(0) + 0x18), dpu_rd(DPU_CTL(1) + 0x18));
	for (unsigned p = 0; p < sizeof(dpu_sspp) / sizeof(dpu_sspp[0]); p++) {
		if (pipes & (1u << p)) {
			const uint32_t b = DPU_MDP + dpu_sspp[p].base;
			say("icedpu: %s: %s current %08x / %08x\n", when, dpu_sspp[p].name, dpu_rd(b + DPU_REC0 + 0x64),
			    dpu_rd(b + DPU_REC1 + 0x64));
		}
	}
}

/* the apps-SMMU's route for the display stream: stream match, bank, the bank's translation (registers only) */
static void
dpu_smmu(uint32_t fetch)
{
	vm_offset_t gr0 = ml_io_map_unmappable(DPU_SMMU_PA, PAGE_SIZE, VM_WIMG_IO);
	bool any = false;

	if (!gr0) {
		say("icedpu: apps SMMU not mapped\n");
		return;
	}
	const uint32_t id1 = io_rd(gr0, 0x24), nsmr = io_rd(gr0, 0x20) & 0xff;
	const uint64_t page = (id1 & (1u << 31)) ? 0x10000 : 0x1000;
	const uint64_t numpage = 1ull << (((id1 >> 28) & 7) + 1);
	vm_offset_t gr1 = 0;

	for (unsigned i = 0; i < nsmr; i++) {
		const uint32_t smr = io_rd(gr0, 0x800 + 4 * i);
		if (!(smr & 0x80000000u) || ((DPU_SID ^ smr) & ~(smr >> 16) & 0x7fff) != 0) {
			continue;
		}
		any = true;
		const uint32_t s2cr = io_rd(gr0, 0xc00 + 4 * i), type = (s2cr >> 16) & 3, cb = s2cr & 0xff;
		say("icedpu: SMMU SMR %u %08x (id %#x mask %#x) S2CR %08x (%s, bank %u)\n", i, smr, smr & 0x7fff, (smr >> 16) & 0x7fff,
		    s2cr, type == 0 ? "translate" : type == 1 ? "bypass" : "fault", cb);
		if (type != 0) {
			continue;
		}
		if (gr1 == 0) {
			gr1 = ml_io_map_unmappable(DPU_SMMU_PA + page, PAGE_SIZE, VM_WIMG_IO);
		}
		vm_offset_t cbv = ml_io_map_unmappable(DPU_SMMU_PA + numpage * page + cb * page, PAGE_SIZE, VM_WIMG_IO);
		if (!gr1 || !cbv) {
			say("icedpu: SMMU bank %u not mapped\n", cb);
			continue;
		}
		say("icedpu: SMMU bank %u: cbar %08x cba2r %08x sctlr %08x actlr %08x tcr %08x ttbr0 %08x%08x fsr %08x%s\n", cb,
		    io_rd(gr1, 4 * cb), io_rd(gr1, 0x800 + 4 * cb), io_rd(cbv, 0x0), io_rd(cbv, 0x4), io_rd(cbv, 0x30),
		    io_rd(cbv, 0x24), io_rd(cbv, 0x20), io_rd(cbv, 0x58),
		    (io_rd(cbv, 0x0) & 1) ? " (translation ON)" : " (translation off: the pipes fetch physical addresses)");
	}
	if (!any) {
		say("icedpu: no SMMU stream match for %#x (of %u entries)%s\n", DPU_SID, nsmr, fetch ? "" : "");
	}
}

static void
dpu_probe(const char *when)
{
	uint32_t pipes = 0, fetch = 0;

	if (dpu_va == 0) {
		dpu_va = ml_io_map_unmappable(DPU_MDSS_PA, DPU_MDSS_LEN, VM_WIMG_IO);
		if (dpu_va == 0) {
			say("icedpu: MDSS not mapped\n");
			return;
		}
	}
	say("icedpu: %s: MDSS hw %08x, DPU top %08x %08x %08x %08x\n", when, dpu_rd(0), dpu_rd(DPU_MDP), dpu_rd(DPU_MDP + 4),
	    dpu_rd(DPU_MDP + 8), dpu_rd(DPU_MDP + 0xc));
	for (unsigned n = 0; n < 6; n++) {
		const uint32_t c = DPU_CTL(n);
		const uint32_t intf = dpu_rd(c + 0xf4), fetchact = dpu_rd(c + 0xfc), pipe = dpu_rd(c + 0x12c);
		if (intf == 0 && fetchact == 0 && pipe == 0) {
			continue;
		}
		say("icedpu: ctl%u: top %08x flush %08x start %08x intf %08x master %08x fetch %08x pipe %08x layer %08x "
		    "merge3d %08x dsc %08x\n", n, dpu_rd(c + 0x14), dpu_rd(c + 0x18), dpu_rd(c + 0x1c), intf, dpu_rd(c + 0x134),
		    fetchact, pipe, dpu_rd(c + 0x130), dpu_rd(c + 0xe4), dpu_rd(c + 0xe8));
	}
	for (unsigned p = 0; p < sizeof(dpu_sspp) / sizeof(dpu_sspp[0]); p++) {
		const uint32_t b = DPU_MDP + dpu_sspp[p].base;
		for (unsigned r = 0; r < 2; r++) {
			const uint32_t q = b + (r ? DPU_REC1 : DPU_REC0);
			const uint32_t size = dpu_rd(q + 0x14), addr = dpu_rd(q + 0x4c), cur = dpu_rd(q + 0x64);
			if (size == 0 && addr == 0 && cur == 0) {
				continue;
			}
			pipes |= 1u << p;
			if (!fetch && cur) {
				fetch = cur;
			}
			say("icedpu: %s rec%u: format %08x unpack %08x op %08x src %08x xy %08x out %08x out-xy %08x addr %08x %08x "
			    "stride %08x current %08x\n", dpu_sspp[p].name, r, dpu_rd(q + 0x0), dpu_rd(q + 0x4), dpu_rd(q + 0x8), size,
			    dpu_rd(q + 0x18), dpu_rd(q + 0x1c), dpu_rd(q + 0x20), addr, dpu_rd(q + 0x50), dpu_rd(q + 0x5c), cur);
		}
	}
	if (!pipes) {
		say("icedpu: no source pipe has an address or size\n");
	}
	for (unsigned n = 0; n < 4; n++) {
		const uint32_t m = DPU_LM(n);
		say("icedpu: lm%u: op %08x out %08x stage0 op %08x fg-sel %08x stage1 op %08x\n", n, dpu_rd(m + 0x0), dpu_rd(m + 0x4),
		    dpu_rd(m + 0x40), dpu_rd(m + 0x44), dpu_rd(m + 0x70));
	}
	for (unsigned n = 1; n <= 2; n++) {
		const uint32_t i = DPU_INTF(n);
		say("icedpu: intf%u (dsi%u): engine %08x config %08x format %08x cmd-trigger %08x status %08x autorefresh %08x\n", n,
		    n - 1, dpu_rd(i + 0x0), dpu_rd(i + 0x4), dpu_rd(i + 0x90), dpu_rd(i + 0x84), dpu_rd(i + 0x26c), dpu_rd(i + 0x2b4));
	}
	dpu_sample(when, pipes);
	IOSleep(100);
	dpu_sample("100 ms later", pipes);
	dpu_smmu(fetch);
}

/*
 * ---- icehw=1 (kit 23a, class B: reads only): what the boot chain left powered for the radios and the USB ----------
 * GCC (0x00100000, always clocked; Linux reads it any time) branch / GDSC registers from gcc-kaanapali.c: bit 31 of a
 * branch's CBCR = CLK_OFF, bit 0 = enable; bit 31 of a GDSCR = PWR_ON. TLMM pads Linux uses for the WCN7860
 * (wlan-enable gpio16, PCIe0 reset gpio102 / wake gpio104; none in gpio-reserved-ranges <36 4>). The DWC3's own
 * registers are read only when its GDSC is on and its master and NoC clocks run (U-Boot's fastboot left it as a
 * device just before us); the PCIe controller and the BT UART's serial engine are NOT read (unclocked MMIO kills
 * the kernel), only whether their clocks run.
 */
#define GCC_PA          0x00100000u
#define TLMM_PA         0x0f100000u

static void
hw_probe(void)
{
	static const struct {
		const char *name;
		uint32_t off;
	} regs[] = {
		{ "pcie0 gdsc", 0x6b004 }, { "pcie0 phy gdsc", 0x6c000 }, { "pcie0 cfg_ahb", 0x6b040 }, { "pcie0 aux", 0x6b044 },
		{ "pcie0 pipe", 0x6b064 }, { "usb30 gdsc", 0x39004 }, { "usb30 master", 0x39018 }, { "usb30 sleep", 0x39028 },
		{ "usb3 noc axi", 0x39090 }, { "usb3 phy gdsc", 0x50018 }, { "qup3 s5 (BT uart)", 0xa8630 },
	};
	static const unsigned pins[] = { 16, 102, 104 };
	vm_offset_t gcc = ml_io_map_unmappable(GCC_PA, 0xb0000, VM_WIMG_IO);
	uint32_t v[sizeof(regs) / sizeof(regs[0])];

	if (gcc == 0) {
		say("icehw: GCC not mapped\n");
		return;
	}
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		v[i] = io_rd(gcc, regs[i].off);
		say("icehw: gcc %-18s +%05x = %08x (%s)\n", regs[i].name, regs[i].off, v[i],
		    (regs[i].off == 0x6b004 || regs[i].off == 0x6c000 || regs[i].off == 0x39004 || regs[i].off == 0x50018) ?((v[i] >> 31) ? "power on" : "power OFF") : ((v[i] >> 31) ? "clock OFF" : "clock on"));
	}
	for (unsigned i = 0; i < sizeof(pins) / sizeof(pins[0]); i++) {
		vm_offset_t p = ml_io_map_unmappable(TLMM_PA + 0x1000u * pins[i], PAGE_SIZE, VM_WIMG_IO);
		if (p != 0) {
			uint32_t ctl = io_rd(p, 0), io = io_rd(p, 4);
			say("icehw: tlmm gpio%u: ctl %08x (func %u, pull %u, drive %u, oe %u) io %08x (in %u, out %u)\n", pins[i], ctl,
			    (ctl >> 2) & 0xf, ctl & 3, (ctl >> 6) & 7, (ctl >> 9) & 1, io, io & 1, (io >> 1) & 1);
		}
	}
	/* the DWC3: GDSC on, master and NoC AXI clocks running */
	if ((v[5] >> 31) && !(v[6] >> 31) && !(v[8] >> 31)) {
		vm_offset_t d = ml_io_map_unmappable(0x0a600000u + 0xc000u, PAGE_SIZE, VM_WIMG_IO);
		if (d != 0) {
			say("icehw: dwc3: GSNPSID %08x GCTL %08x GSTS %08x GUSB2PHYCFG %08x GUSB3PIPECTL %08x DCFG %08x DCTL %08x DSTS %08x\n",
			    io_rd(d, 0x120), io_rd(d, 0x110), io_rd(d, 0x118), io_rd(d, 0x200), io_rd(d, 0x2c0), io_rd(d, 0x700),
			    io_rd(d, 0x704), io_rd(d, 0x70c));
		}
	} else {
		say("icehw: dwc3 not read (power or clocks off)\n");
	}
}

/*
 * ---- icewifi=1 (kit 23c, CLASS C: new RPMh votes and a new pin write) -----------------------------------------------
 * The WCN7860's power chip (DT wcn7860-pmu) as Linux's pwrseq-qcom-wcn powers it, and nothing else (no PCIe, no BT):
 *   1. 23a's reads again (icehw); refused unless gpio16 (wlan-enable) is a plain GPIO (function 0) not driven high.
 *   2. RPMh votes on the apps RSC through hakios_iceland_rpmh_vote (the audio agent's export, one lock for TCS 0), as
 *      rpmh-regulator sends them for the DT's values: L2G_E0 (vddio, "vreg_l2g_1p8", nldo530) MODE 5 (AUTO -> NORMAL
 *      -> PMIC530 OPM) VOLTAGE 1800 mV ENABLE 1; L3G_E0 (vddio1p2, "vreg_l3g_1p2") MODE 5 VOLTAGE 1200 mV ENABLE 1.
 *      Not voted: the shared bucks S1J_E1 / S2J_E1 (vddaon / vdddig 0.8 V), S7F_E0 (vddrfa1p2), S8F_E0 (vddrfa1p8) -
 *      other consumers keep them up and a vote we would have to release could drop someone else's rail.
 *      Any vote not done -> the votes already made are released and nothing else happens.
 *   3. 20 ms, then gpio16: output value 1 first (io bit 1), then OE (ctl bit 9), function 0 and pull kept; read back.
 *   4. 50 ms (pwrseq's), reads: gpio18 (wcn_sw_ctrl: the chip's own output), the PCIe0 / BT UART clock states again;
 *      held 10 s, read again.
 *   5. Undone in reverse: gpio16 low, then ctl and io as found; 10 ms; the two votes released (enable 0) only with
 *      icewifi_release=1 - by default they stay, as the mic kit's did (the boot chain may hold the same apps-side vote,
 *      which a release would drop; Linux had to add the L2G vote itself, iceland-linux 0167).
 */
extern int hakios_iceland_rpmh_vote(const char *name, int32_t mode, uint32_t uv, bool enable);
extern int hakios_iceland_rpmh_release(const char *name);
extern int hakios_iceland_rpmh_bcm(const char *name, bool up);
/* scan45 (34ux2): the adsp driver's VOLTAGE -> MODE -> ENABLE vote, and a VOLTAGE-only command */
extern int hakios_iceland_rpmh_vote_vme(const char *name, uint32_t mv, int32_t mode, int enable);
extern int hakios_iceland_rpmh_volt(const char *name, uint32_t mv);

/*
 * ---- icepcie=1 (kit 23d1, CLASS C: new GDSC, branch-clock and TCSR writes) -------------------------------------------
 * Runs inside icewifi=2 (23c2) while the WCN7860 is powered, and REFUSES unless that power-up held (gpio18 sw_ctrl = 1).
 * PCIe0's power and clocks only - no PHY table, no PERST, no link (23d2). Values from Linux (gcc-kaanapali.c,
 * tcsrcc-kaanapali.c, the iceland DT's pcie@1c00000 / phy@1c06000):
 *   1. RPMh: the PHY's supplies L3I_E0 (vdda-phy, "vreg_l3i_0p8", 880 mV) and L1D_E0 (vdda-pll, "vreg_l1d_1p2",
 *      1200 mV), mode 5 (nldo530 AUTO -> OPM), enable; a failure -> refused (votes made released).
 *   2. GDSCs: GCC 0x6b004 (PCIE_0_GDSC) then 0x6c000 (PCIE_0_PHY_GDSC): SW_COLLAPSE (bit 0) cleared, PWR_ON (bit 31)
 *      waited for up to 100 ms; not on -> everything undone, refused.
 *   3. TCSR 0x01fc0000 + 0x15044 (TCSR_PCIE_0_CLKREF_EN) bit 0 set (the PHY's reference clock).
 *   4. Branch-clock votes (APCS vote registers, read-modify-write, the found values kept): GCC 0x52008 |= bits 0 slv_axi,
 *      1 mstr_axi, 2 cfg_ahb, 3 aux, 5 slv_q2a, 6 cnoc_pcie_sf_axi (NOT bit 4, the pipe clock: the PHY makes it, 23d2);
 *      0x52000 |= bits 12 aggre_noc_pcie_axi, 19 ddrss_pcie_sf_qtb, 22 phy_rchng; 0x52018 |= bit 31 phy_aux.
 *      The RCGs (aux 0x6b094, rchng 0x6b078) are only read: rchng's 100 MHz is 23d2's.
 *   5. 1 ms: every branch's CBCR read (bit 31 CLK_OFF); with cfg_ahb running and the PHY GDSC on, the PHY's first
 *      words read (serdes 0x1c07000.., pcs 0x1c07400..) - reads only.
 *   6. Held 2 s, then undone in reverse: 0x52018 / 0x52000 / 0x52008 back to the found values, TCSR back, PHY GDSC
 *      then PCIe GDSC back to the found GDSCR (collapse), power-off read; L3I / L1D stay voted (icepcie_release=1
 *      releases them).
 */
static int icepcie;
static int icepcie_lx;  /* (B) route: hand the chip to the Linux ath12k driver (hakios_iceland_ath12k.c) */
extern vm_offset_t iceland_ath12k_bar;  /* set by iceland_ath12k_link() at the handoff (46cn3y: "after the handoff") */
extern int hakios_iceland_omni(int bit);  /* 46cn4b: dadawifi_omni (hakios_iceland_ath12k.c) - G6 0x200, G7 0x400, G9 0x1000 */
extern int hakios_iceland_rpmh_arc(const char *name, uint32_t vlvl);  /* 46cn4b G6 (hakios_iceland_adsp.c) */
extern int hakios_iceland_rpmh_vote_vme(const char *name, uint32_t mv, int32_t mode, int enable);

#define GCC_RD(o)       (*(volatile uint32_t *)(gcc + (o)))
#define GCC_WR(o, v)    do { *(volatile uint32_t *)(gcc + (o)) = (v); __asm__ volatile ("dsb sy" ::: "memory"); \
	                      say("icepcie: gcc +%05x <- %08x (read back %08x)\n", (o), (uint32_t)(v), GCC_RD(o)); } while (0)

static bool
pcie_gdsc_on(vm_offset_t gcc, uint32_t off)
{
	GCC_WR(off, GCC_RD(off) & ~1u);
	for (int i = 0; i < 1000; i++) {
		if (GCC_RD(off) >> 31) {
			say("icepcie: gdsc +%05x on after %d x 100 us (%08x)\n", off, i, GCC_RD(off));
			return true;
		}
		delay(100);
	}
	say("icepcie: gdsc +%05x NOT on in 100 ms (%08x)\n", off, GCC_RD(off));
	return false;
}

/*
 * ---- icepcie=2 (kit 23d2, CLASS C: the PHY, PERST#, the link) - inside 23d1 once its clocks run --------------------
 * Linux's order (pcie-qcom.c host_init with ops_1_9_0 = the DT's "qcom,pcie-sm8550" fallback; phy-qcom-qmp-pcie.c
 * qmp_pcie_init / power_on):
 *   a. PERST# asserted: TLMM gpio102 output 0 (OE on).
 *   b. rchng RCG (GCC 0x6b078 CMD, 0x6b07c CFG) to 100 MHz: CFG src 6 (GPLL0_OUT_EVEN) div 3 -> low bits 0x605,
 *      CMD bit 0 (UPDATE), polled 10 ms; not done -> refused (CFG back).
 *   c. PHY resets: BCR 0x6c01c (phy) and 0x6c028 (phy nocsr) = 1, 1 ms, 0x6c01c = 0 (nocsr stays in reset).
 *   d. controller reset BCR 0x6b000 = 1, 1 ms, = 0, 1 ms; PARF (0x01c00000): DEVICE_TYPE +0x1000 = 4 (RC),
 *      PHY_CTRL +0x40 &= ~1, DBI_BASE_ADDR_V2 +0x350/+0x354 = 0x40000000 / 0, ATU_BASE_ADDR +0x634/+0x638 =
 *      0x40001000 / 0, SLV_ADDR_SPACE_SIZE_V2 +0x358 = 0, +0x35c = 0x80000000, SYS_CTRL +0x0 &= ~bit 29,
 *      MHI_CLOCK_RESET_CTRL +0x174 |= bit 4, PM_CTRL +0x20 &= ~bit 5, AXI_MSTR_WR_ADDR_HALT_V2 +0x1a8 |= bit 31.
 *   e. PHY (0x01c06000): POWER_DOWN_CONTROL pcs+0x40 |= 3 (SW_PWRDN | REFCLK_DRV_DSBL), the 128 table writes
 *      (hakios_iceland_pcie_tbl.h; tx / rx to both lanes), pipe mux GCC 0x6b090 = 0 (the PHY's pipe clock) and its
 *      vote 0x52008 |= bit 4, nocsr BCR 0x6c028 = 0, SW_RESET pcs+0x0 &= ~1, START_CONTROL pcs+0x44 |= 3, 1 ms,
 *      PCS_STATUS1 pcs+0x14 bit 7 (PHYSTATUS) polled clear for 10 ms; not clear -> undone, refused.
 *   f. DBI (0x40000000): PRIMARY_BUS +0x18 = 0x00ff0100 (bus 0, secondary 1, subordinate 0xff).
 *   g. 100 ms (PERST# held), PERST# released: gpio102 output 1; PARF_LTSSM +0x1b0 |= bit 8 (LTSSM_EN).
 *   h. link up = the Express capability's LNKSTA (found from DBI +0x34) bit 13 (DLLLA), polled for 100 ms; the
 *      LTSSM state (PARF_LTSSM bits 5:0) logged either way. Only with the link up: iATU region 0 (ATU +0x0..+0x20:
 *      CTRL1 = 4 (CFG0), LOWER_BASE = 0x40100000, LIMIT = 0x401fffff, LOWER_TARGET = 0x01000000 (bus 1 dev 0),
 *      CTRL2 = bit 31 enable) and one 32-bit read of config space 0x40100000: 0x110e17cb expected (17cb:110e).
 *   i. 1 s, then undone in reverse: ATU region 0 disabled, LTSSM_EN cleared, PERST# asserted (0), the PHY:
 *      START_CONTROL 0, SW_RESET 1, POWER_DOWN_CONTROL as found, nocsr + phy BCRs = 1 then 0, pipe mux back to
 *      what was found, rchng CFG back + UPDATE, gpio102 ctl / io as found. (23d1 then takes votes, TCSR and the
 *      GDSCs back - collapsing the PCIe GDSC resets the controller's registers.)
 * Not done (Linux does): the interconnect bandwidth votes (pcie-mem / cpu-pcie BCMs) and the CX level vote.
 */
#include "hakios_iceland_pcie_tbl.h"

/*
 * ---- icepcie=3 (kit 23e1, CLASS C: the endpoint's BAR0 and memory decoding; reads of its MHI registers) -------------
 * Inside 23d2 once bus 1 dev 0 read 17cb:110e. Config space writes to the WCN7860 only: BAR0 sized (0xffffffff
 * written, read, the found value written back) and set to 0x40400000 (2 MB aligned, inside the DT's 32-bit memory
 * window 0x40300000-0x63ffffff), BAR1 (its upper half) 0, COMMAND bit 1 (memory space) - NOT bus master (no DMA in
 * this kit). The root port (DBI): MEMORY_BASE/LIMIT +0x20 = 0x405f4040 (0x40400000-0x405fffff), COMMAND +0x4 |= bit 1.
 * iATU region 1 (ATU +0x200..): MEM (type 0), CPU 0x40400000-0x405fffff -> PCI 0x40400000, enabled.
 * Then reads only, through BAR0: MHI MHIREGLEN +0x0, MHIVER +0x8, MHICFG +0x10, CHDBOFF +0x18, ERDBOFF +0x20,
 * BHIOFF +0x28, BHIEOFF +0x2c, MHICTRL +0x38, MHISTATUS +0x48; at BHIOFF: BHI version minor/major +0x0/+0x4,
 * EXECENV +0x28, STATUS +0x2c, ERRCODE +0x30, SERIALNU +0x40, MSMHWID +0x4c.
 * Undo in reverse: the endpoint's COMMAND and BAR0 / BAR1 back to the found values, iATU region 1 disabled, the root
 * port's COMMAND and memory window back; 23d2's undo follows.
 */
/*
 * ---- icepcie=4 (kit 23e2a, CLASS C: a new apps-SMMU stream route and context bank for PCIe0) ---------------------
 * The method of the audio agent's C2 (bsd/dev/hakios_iceland_adsp.c c2_setup / c2_teardown, proven in 17i) for the
 * DT's iommu-map of pcie@1c00000: RID 0 -> SID 0x1400 (root port), RID 0x100 -> SID 0x1401 (bus 1 dev 0 = the
 * WCN7860), one SMR with mask 1 for both; TCR2 with SEP = 7 as the scanout kit learned (25a: IOVA bit 31 otherwise
 * falls in the disabled TTBR1 half). Bus mastering stays OFF: nothing can use the mapping in this kit; it is set,
 * held 1 s, its fault status read, and taken down.
 *   checks (else nothing written): SMR 13 invalid, no SMR already matching 0x1400 / 0x1401, bank 9 routed by no valid
 *   SMR, its SCTLR.M 0, its CBAR 0 or exactly ours (a leftover of an earlier 23e2a in the same boot).
 *   tables: one zeroed 16 KB page (level 1 / 2 / 3 at +0 / +4 / +8 KB), 1 MB buffer at IOVA 0x10000000: 256 level-3
 *   pages, normal write-back (AttrIndx 1; PCIe0 is dma-coherent), inner shareable, access flag, read/write, XN.
 *   bank 9 (as arm_smmu_write_context_bank): CBA2R(9) = 1 (VA64), CBAR(9) = 0x1f300 (stage 1, stage 2 bypass, NSH, WB),
 *   TCR2 = 2 | 7 << 15 (PASIZE 40 bit, SEP upstream), TTBR0 = level 1 | ASID 10 << 48, TCR = EPD1 | 4K | ISH WBWA |
 *   T0SZ 32, MAIR0 = 0xf404ff44, MAIR1 = 0, TLBIASID 10 + TLBSYNC, FSR cleared, SCTLR = CFRE | AFE | TRE | M |
 *   ASIDPNE; then S2CR(13) = translate | bank 9, SMR(13) = VALID | 1 << 16 | 0x1400 last.
 *   teardown as c2_teardown (17i): SMR(13) as found, S2CR(13) as found, SCTLR 0, TLBIASID + TLBSYNC, FSR cleared,
 *   TTBR0 / TCR / TCR2 / MAIR0 = 0; CBAR / CBA2R left as set (the hypervisor refuses a stage-2 CBAR write from EL1;
 *   unrouted with M off the bank is inert). The 16 KB + 1 MB are kept (a bank pointing at freed memory is never left).
 */
#define E2A_SMR         13u
#define E2A_BANK        9u
#define E2A_ASID        10u
/*
 * 23dd1 (icepcie_lowdma=1): dada's (same chip, 17cb:110e) DMA arena - one physically contiguous region below 4 GB, out
 * of the loader's lowdma= (0xf4800000, 128 MB, outside the kernel's RAM window; the iceland kits use none of it), from
 * +4 MB (dada's first 4 MB are its sound's), mapped write-combined in the kernel as Normal non-cacheable
 * (hakios_normal_nc_lo / hi, pmap.c), 1 MB aligned to its size, and entered in bank 9 at IOVA == PA with the Normal
 * non-cacheable attribute (MAIR0 index 0 = 0x44), outer shareable. Default: kmem_alloc pages at IOVA 0x10000000, WB.
 */
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern uint64_t hakios_normal_nc_lo, hakios_normal_nc_hi;   /* osfmk/arm/pmap/pmap.c */
static uint64_t e2_iova = 0x10000000ull, e2_buf_pa;    /* e2_buf_pa != 0: the 23dd1 arena (contiguous) */
#define E2A_IOVA        e2_iova
#define E2A_BUF         (1024u * 1024u)
#define E2A_CBAR        (1u << 16 | 3u << 8 | 0xfu << 12)
static int e2n_afprobe;                 /* 23e2n0: icepcie_afprobe=1 */
/*
 * 23e3 (icepcie_bhie=1|2): the BHIe arena - a second identity-mapped Normal-NC region, 8 MB at lowdma + 8 MB rounded up
 * to 2 MB (0xf5000000 with the loader's lowdma 0xf4800000), outside 23dd1's 1 MB (whose layout stays 23e2q2's). Set up
 * in pcie_e2a before bank 9 is enabled, in four level-3 tables of its own (one 16 KB page); used only after MHI READY.
 */
#define E3_ARENA        (8u << 20)
#define E3_SEG          0x80000u        /* ath12k: sbl_size = seg_len = SZ_512K */
static int e3_mode, e3_m0;              /* icepcie_bhie (1 = Linux's rule, 2 = whole file), icepcie_bhie_m0 */
static uint64_t e3_pa;
static vm_offset_t e3_va, e3_tables;
/* scan139 46cn2p (icepcie_rddm_sep=1): the crash-dump (RDDM) receive table + segments in their own 8 MB arena, off the BHIe
 * image (Linux: a separate rddm_image), so the image stays intact through a dump; 0 = the old layout in the BHIe arena */
static uint64_t r6_pa;
static vm_offset_t r6_va, r6_tables;
static int r6_sep;
#define E6PA (r6_va != 0 ? r6_pa : e3_pa)
#define E6VA (r6_va != 0 ? r6_va : e3_va)
static bool e3_ran;
static bool e3_mission;                 /* 23e4: 23e3's loop ended in MISSION MODE (EXECENV AMSS + M0) */
/*
 * scan80 (icepcie_qmi>=1, kit 46qm1): the QMI arena - a third identity-mapped Normal-NC region, 64 MB at lowdma + 24 MB
 * rounded up to 2 MB (0xf6000000 with the loader's lowdma 0xf4800000, inside its 128 MB, below the framebuffer at
 * 0xfc800000), in thirty-two level-3 tables of its own, same page attributes as the BHIe arena's. HOST MEMORY ONLY: the
 * firmware's REQUEST_MEM segments, m3.bin and aux_ucode.bin go here (bump allocation, each chunk zeroed and aligned to its
 * size rounded up to a power of two, at most 2 MB, at least 4 KB). 46cn2m8: grown 32 -> 64 MB - the (B) route's ath12k DP
 * init (wbm_idle_ring and the data-path rings on top of the ~12 MB of QMI segments) ran the 32 MB arena out ("failed to
 * setup wbm_idle_ring: -12", run 46cn2m7); the RDDM arena (r6, 8 MB) follows at q_pa + Q_ARENA and still fits (0xfa800000
 * < 0xfc800000).
 */
#define Q_ARENA         (52u << 20)
static int q_on;
static uint64_t q_pa;
static vm_offset_t q_va, q_tables;
/* scan136 46cn2b: the firmware's host DDR segment (type 1: its paging store) and the ELF part of amss.bin it copies there */
static uint64_t qm_ddr_pa;
static uint32_t qm_ddr_size;
static const uint8_t *e3_img;
static uint64_t e3_img_len;
static uint32_t q_used;
static int e4_watch, e4_ipcr;           /* 23e4: icepcie_mmw=1 (watch), icepcie_ipcr=1|2 (IPCR channels / + HELLO) */
static int e5_diag, e5_l1ss, e5_rddm;   /* 23e5: icepcie_diag5=1, icepcie_l1ss=1|2 (23e5f), icepcie_rddm=1 (23e5d) */
                                        /* 23e6: icepcie_l1ss=3|4|5, icepcie_rddm=2|3 (see the 23e6 block) */
static int e6_watch;                    /* 23e6: icepcie_watch=N: the post-mission-mode watch in s (0 = 23e4's 20 s) */
static vm_offset_t e5_gr0, e5_gr1;      /* 23e5: the SMMU's global register pages (pcie_e2a's gr0 / gr1), reads only */
static vm_offset_t e5_cb;               /* scan139 46cn2p: bank 9's register page, for the probe's reads only */
static vm_offset_t e5_cbs;              /* 46cn2m21: the whole context-bank register region (fault sweep, reads only) */
static uint32_t e5_cbs_stride, e5_cbs_count;
static void e6_rddm_early(vm_offset_t bar, uint32_t bhi);      /* 23e6r: the RDDM table at Linux's time (23e5 block) */

static void
e2a_clean(vm_offset_t va, vm_size_t size)
{
	for (vm_offset_t l = va & ~63ul; l < va + size; l += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

/*
 * ---- icepcie=5 (kit 23e2, CLASS C: bus mastering on, the WCN7860 reads its first image over MHI BHI) ----------------
 * Inside 23e2a's mapping (bank 9, IOVA 0x10000000), Linux mhi boot.c mhi_fw_load_bhi as ath12k sets it up
 * (fbc_download, sbl_size 512 KB):
 *   refused unless: fw/ath12k_amss.bin is in the small image (md1) with sha256
 *   23811bd6abe91a89ef00057e0a4d2e85ea3d0defcad377334cdef987ec4df820 (iceland-firmware ath12k/WCN7860/hw2.0/amss.bin),
 *   BHIOFF plausible, BHI_EXECENV 0 (PBL) and BHI_STATUS not ERROR.
 *   its first 512 KB copied into the mapped buffer (cache cleaned), then: endpoint COMMAND |= bit 2 (bus master);
 *   BHI_INTVEC +0x20 = 0; BHI_IMGADDR_HIGH +0xc = 0, LOW +0x8 = 0x10000000; BHI_IMGSIZE +0x10 = 0x80000;
 *   BHI_IMGTXDB +0x18 = a nonzero 30-bit session id; BHI_STATUS bits 31:30 polled for 2 s (2 = success, 3 = error),
 *   ERRCODE / EXECENV / MHISTATUS logged at every change; the bank's FSR / FAR read.
 *   undo: COMMAND bus master OFF first (dada: before any power is cut), then MHI reset: MHICTRL +0x38 |= bit 1,
 *   polled 100 ms for it to clear; then 23e2a's teardown and the rest in reverse.
 */
extern const uint8_t *redwood_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);
#include <libkern/crypto/sha2.h>

static const uint8_t e2_amss_sha[32] = {
	0x23, 0x81, 0x1b, 0xd6, 0xab, 0xe9, 0x1a, 0x89, 0xef, 0x00, 0x05, 0x7e, 0x0a, 0x4d, 0x2e, 0x85,
	0xea, 0x3d, 0x0d, 0xef, 0xca, 0xd3, 0x77, 0x33, 0x4c, 0xde, 0xf9, 0x87, 0xec, 0x4d, 0xf8, 0x20,
};

/*
 * 23e2b (31 Oct, after 23e2: MHIVER read 0xdeadbeef, SERIALNU / MSMHWID changed between boots, BHI STATUS went to
 * 0xffffffff 10 ms after the doorbell): Linux ath12k never starts BHI on a chip it has not reset first. Its
 * ath12k_pci_power_up -> ath12k_pci_sw_reset(power_on) runs before mhi_sync_power_up, through the chip's register
 * window (wifi7/pci.c: WCN7860 = 0x110e uses WINDOW_REG_ADDRESS_QCC2072 0x3278 and the qcc2072 register set:
 * gcc_gcc_pcie_hot_rst 0x1e65304; window: BAR0 + 0x3278 = 0x40000000 | (offset >> 19 & 0x3f), the register at
 * BAR0 + 0x80000 + (offset & 0x7ffff)). NEW KIND of write: the WCN7860's own SoC registers (its PCIe PARF, GCC hot
 * reset, WLAON, the SoC global reset), each logged with its read-back:
 *   window select; PCIE_PCIE_PARF_LTSSM 0x1e081b0 = 0x111 (if not already); GCC_PCIE_HOT_RST 0x1e65304 |= 0x10;
 *   5 ms; PCIE_PCIE_INT_ALL_CLEAR 0x1e08228 = 0xffffffff; WLAON_QFPROM_PWR_CTRL 0x1f8031c &= ~0x4; MHI vectors
 *   TXVECDB 0x360 / TXVECSTATUS 0x368 / RXVECDB 0x394 / RXVECSTATUS 0x39c = 0; WLAON_WARM_SW_ENTRY 0x1f80504 = 0
 *   (10 ms either side); PCIE_SOC_GLOBAL_RESET 0x3008 |= 1, 10 ms, &= ~1, 10 ms; MHICTRL 0x38 = 0x2 (RESET).
 * Then, as Linux mhi_fw_load_bhi: BHI_STATUS = 0 before IMGADDR (23e2 did not write it).
 */
static vm_offset_t e2_bar1m;
static uint32_t e2_window = ~0u;

static void
e2_win(uint32_t off)
{
	uint32_t w = (off >> 19) & 0x3f;

	if (w != e2_window) {
		*(volatile uint32_t *)(e2_bar1m + 0x3278) = 0x40000000u | w;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: chip window +3278 <- %08x (read back %08x)\n", 0x40000000u | w, io_rd(e2_bar1m, 0x3278));
		e2_window = w;
	}
}

static uint32_t
e2_rd(uint32_t off)
{
	if (off < 0x80000) {
		return io_rd(e2_bar1m, off);
	}
	e2_win(off);
	return io_rd(e2_bar1m, 0x80000 + (off & 0x7ffff));
}

static void
e2_wr(const char *name, uint32_t off, uint32_t val)
{
	vm_offset_t a;

	if (off < 0x80000) {
		a = e2_bar1m + off;
	} else {
		e2_win(off);
		a = e2_bar1m + 0x80000 + (off & 0x7ffff);
	}
	*(volatile uint32_t *)a = val;
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icepcie: chip %s %#x <- %08x (read back %08x)\n", name, off, val, e2_rd(off));
}

/* 23e2e: MHI state after each step of the sw reset (reads only) */
static void
e2_mhilog(const char *when)
{
	say("icepcie: 23e2e: %s: MHISTATUS %08x MHICTRL %08x\n", when, e2_rd(0x48), e2_rd(0x38));
}

/*
 * 23e2e: as mhi_async_power_up: BHI_INTVEC = 0; on SYS_ERR MHICTRL |= RESET; RESET polled every 25 ms for up to ms;
 * INTVEC = 0 again once it cleared. true = RESET clear and the state is not SYS_ERR.
 */
static bool
e2_mhi_reset_wait(const char *tag, int ms)
{
	uint32_t bhi = e2_rd(0x28), st = 0, ctl = 0, ee = 0, lst = ~0u, lctl = ~0u, lee = ~0u;
	int t;
	bool ok;

	if (bhi == 0 || bhi >= 0x1f00 || (bhi & 3)) {
		say("icepcie: %s: BHIOFF %08x not plausible: stopping\n", tag, bhi);
		return false;
	}
	e2_wr("BHI_INTVEC (mhi_async_power_up)", bhi + 0x20, 0);
	st = e2_rd(0x48);
	if (st == 0xffffffffu) {
		say("icepcie: %s: MHISTATUS reads 0xffffffff (no answer): stopping\n", tag);
		return false;
	}
	if (((st >> 8) & 0xff) == 0xff) {
		e2_wr("MHICTRL (reset: state SYS_ERR, mhi_async_power_up)", 0x38, e2_rd(0x38) | 2u);
	}
	for (t = 0; t <= ms; t += 25) {
		st = e2_rd(0x48);
		ctl = e2_rd(0x38);
		ee = e2_rd(bhi + 0x28);
		if (st != lst || ctl != lctl || ee != lee) {
			say("icepcie: %s: +%d ms MHISTATUS %08x (ready %u, syserr %u, state %#x) MHICTRL %08x EXECENV %08x\n", tag, t,
			    st, st & 1, (st >> 2) & 1, (st >> 8) & 0xff, ctl, ee);
			lst = st;
			lctl = ctl;
			lee = ee;
		}
		if (st == 0xffffffffu) {
			say("icepcie: %s: the chip stopped answering: stopping\n", tag);
			return false;
		}
		if (!(ctl & 2u)) {
			break;
		}
		IOSleep(25);
	}
	ok = !(ctl & 2u) && ((st >> 8) & 0xff) != 0xff;
	say("icepcie: %s: MHI RESET %s after ~%d ms: MHISTATUS %08x MHICTRL %08x EXECENV %08x MHIVER %08x\n", tag,
	    ok ? "CLEARED" : "NOT cleared", t, e2_rd(0x48), e2_rd(0x38), e2_rd(bhi + 0x28), e2_rd(0x8));
	if (ok) {
		e2_wr("BHI_INTVEC (after RESET)", bhi + 0x20, 0);
	}
	return ok;
}

/*
 * 23e2e: the generic MHI SoC reset (Linux mhi_soc_reset: MHI_SOC_RESET_REQ_OFFSET 0xb0 = MHI_SOC_RESET_REQ, read back).
 * The endpoint's config space is watched for 2 s (mhi_pci_reset_prepare waits, then mhi_pci_reset_done restores the
 * saved config state): BAR0 / BAR1 / COMMAND put back as found before the reset if they were cleared (23e1's writes);
 * no MMIO read while BAR0 is not set. Refused (false) if the device ID no longer reads 17cb:110e (link down).
 */
static vm_offset_t e2_cfg;

static bool
e2_soc_reset(void)
{
	uint32_t id, b0, b1, cmd, lid = ~0u, lb0 = ~0u, lcmd = ~0u, fb0, fb1, fcmd;
	int t;

	if (e2_cfg == 0) {
		return false;
	}
	fb0 = io_rd(e2_cfg, 0x10);
	fb1 = io_rd(e2_cfg, 0x14);
	fcmd = io_rd(e2_cfg, 0x04) & 0xffffu;
	say("icepcie: 23e2e: MHI SoC reset (mhi_soc_reset): before: id %08x BAR0 %08x BAR1 %08x COMMAND %04x MHISTATUS %08x\n",
	    io_rd(e2_cfg, 0), fb0, fb1, fcmd, e2_rd(0x48));
	*(volatile uint32_t *)(e2_bar1m + 0xb0) = 1u;
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icepcie: chip MHI_SOC_RESET_REQ 0xb0 <- 00000001 (read back %08x)\n", io_rd(e2_bar1m, 0xb0));
	e2_window = ~0u;
	for (t = 0; t <= 2000; t += 25) {
		id = io_rd(e2_cfg, 0);
		b0 = io_rd(e2_cfg, 0x10);
		cmd = io_rd(e2_cfg, 0x04);
		if (id != lid || b0 != lb0 || cmd != lcmd) {
			say("icepcie: 23e2e: +%d ms config id %08x BAR0 %08x COMMAND %08x%s\n", t, id, b0, cmd,
			    (id == 0x110e17cbu && b0 == fb0 && (cmd & 2u)) ? "" : " (not as before the reset)");
			lid = id;
			lb0 = b0;
			lcmd = cmd;
		}
		IOSleep(25);
	}
	if (id != 0x110e17cbu) {
		say("icepcie: 23e2e: after the SoC reset the device ID reads %08x (link down?): stopping\n", id);
		return false;
	}
	if (b0 != fb0 || io_rd(e2_cfg, 0x14) != fb1 || (io_rd(e2_cfg, 0x04) & 0xffffu) != fcmd) {
		/* as pci_restore_state: BARs first, COMMAND last */
		*(volatile uint32_t *)(e2_cfg + 0x10) = fb0;
		*(volatile uint32_t *)(e2_cfg + 0x14) = fb1;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: ep cfg +010 <- %08x (read back %08x), +014 <- %08x (read back %08x)\n", fb0, io_rd(e2_cfg, 0x10), fb1,
		    io_rd(e2_cfg, 0x14));
		*(volatile uint32_t *)(e2_cfg + 0x04) = (io_rd(e2_cfg, 0x04) & ~0xffffu) | fcmd;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: ep cfg +004 <- COMMAND %04x (read back %08x)\n", fcmd, io_rd(e2_cfg, 0x04));
		if (io_rd(e2_cfg, 0x10) != fb0 || (io_rd(e2_cfg, 0x04) & 0xffffu) != fcmd) {
			say("icepcie: 23e2e: config space not put back: stopping\n");
			return false;
		}
	}
	say("icepcie: 23e2e: after the SoC reset: MHIVER %08x MHISTATUS %08x MHICTRL %08x BHIOFF %08x\n", e2_rd(0x8),
	    e2_rd(0x48), e2_rd(0x38), e2_rd(0x28));
	return e2_rd(0x48) != 0xffffffffu;
}

static bool
e2_sw_reset(void)
{
	uint32_t v;
	int i;

	e2_bar1m = ml_io_map_unmappable(0x40400000u, 0x100000, VM_WIMG_IO);
	if (e2_bar1m == 0) {
		say("icepcie: 23e2b: BAR0 (1 MB) not mapped\n");
		return false;
	}
	say("icepcie: 23e2b sw reset (ath12k_pci_sw_reset): before: LTSSM %08x HOT_RST %08x MHISTATUS %08x SOC_GLOBAL_RESET %08x "
	    "Q6 cookie %08x warm entry %08x reset cause %08x\n", e2_rd(0x1e081b0), e2_rd(0x1e65304), e2_rd(0x48), e2_rd(0x3008),
	    e2_rd(0x1f80500), e2_rd(0x1f80504), e2_rd(0x1f8060c));
	for (i = 0; i < 5 && (v = e2_rd(0x1e081b0)) != 0x111; i++) {
		if (v == 0xffffffffu) {
			delay(5000);
		}
		e2_wr("PARF_LTSSM", 0x1e081b0, 0x111);
	}
	/* 23e2c: 23e2b read 0xffffffff here and wrote it back | 0x10 - never write a register that reads all-ones */
	v = e2_rd(0x1e65304);
	if (v != 0xffffffffu) {
		e2_wr("GCC_PCIE_HOT_RST", 0x1e65304, v | 0x10u);
	} else {
		say("icepcie: 23e2c: GCC_PCIE_HOT_RST 0x1e65304 reads 0xffffffff (not this chip's register): not written\n");
	}
	delay(5000);
	e2_wr("PCIE_INT_ALL_CLEAR", 0x1e08228, 0xffffffffu);
	e2_wr("WLAON_QFPROM_PWR_CTRL", 0x1f8031c, e2_rd(0x1f8031c) & ~0x4u);
	e2_mhilog("after LTSSM / INT_ALL_CLEAR / QFPROM_PWR_CTRL");
	e2_wr("TXVECDB", 0x360, 0);
	e2_wr("TXVECSTATUS", 0x368, 0);
	e2_wr("RXVECDB", 0x394, 0);
	e2_wr("RXVECSTATUS", 0x39c, 0);
	delay(10000);
	e2_wr("WLAON_WARM_SW_ENTRY", 0x1f80504, 0);
	delay(10000);
	e2_mhilog("after the MHI vectors / WARM_SW_ENTRY");
	v = e2_rd(0x3008);
	e2_wr("SOC_GLOBAL_RESET (set)", 0x3008, v | 1u);
	delay(10000);
	e2_wr("SOC_GLOBAL_RESET (clear)", 0x3008, v & ~1u);
	delay(10000);
	if (e2_rd(0x3008) == 0xffffffffu) {
		say("icepcie: 23e2b: the chip reads 0xffffffff after its global reset: stopping\n");
		return false;
	}
	e2_window = ~0u;        /* (ath12k restores its window after the reset) */
	/*
	 * 23e2c: 23e2b went to BHI at once and the chip was not alive (MHIVER 0xdeadbeef, MHISTATUS 0xff04 = SYSERR with
	 * state 0xff, MHICTRL RESET never cleared). Linux mhi_async_power_up only starts BHI on a device whose MHI answers:
	 * here the chip gets up to 3 s after its global reset for MHIVER to read a real version (not 0xdeadbeef /
	 * 0xffffffff), then MHICTRL RESET (as ath12k_mhi_set_mhictrl_reset) and up to 1 s for RESET to clear and
	 * MHISTATUS READY (bit 0); TCSR_SOC_HW_VERSION (0x1b00000) read for the record. Refused if MHI never answers.
	 */
	say("icepcie: 23e2c: TCSR_SOC_HW_VERSION %08x\n", e2_rd(0x01b00000));
	/*
	 * 23e2e (23e2d: MHISTATUS 0xff04 = SYSERR / state SYS_ERR after the global reset, MHICTRL RESET not cleared in 1 s;
	 * at link-up and before the sw reset MHISTATUS read 0): Linux's order, no 3 s MHIVER wait any more -
	 * ath12k_mhi_set_mhictrl_reset (MHISTATUS logged, MHICTRL = RESET, 10 ms) right after the global reset, then
	 * mhi_async_power_up: BHI_INTVEC = 0, EXECENV read, and on SYS_ERR MHICTRL RESET again, polled every 25 ms for up
	 * to timeout_ms (ath12k_mhi_start sets MHI_TIMEOUT_DEFAULT_MS = 90 s; here 10 s), then INTVEC = 0 again.
	 * If RESET still does not clear: the generic MHI SoC reset (mhi_soc_reset: MHI_SOC_RESET_REQ_OFFSET 0xb0 = 1), up to
	 * 2 s with the endpoint's config space checked first (a SoC reset may clear BAR0 / COMMAND: then put back as 23e1
	 * set them, link down = stop), and on SYS_ERR once more MHICTRL RESET + 10 s. MHISTATUS / MHICTRL / EXECENV logged at
	 * every change. BHI only if MHICTRL RESET is clear and the state is not SYS_ERR.
	 */
	say("icepcie: 23e2e: after the global reset: MHIVER %08x MHISTATUS %08x MHICTRL %08x BHIOFF %08x EXECENV %08x\n",
	    e2_rd(0x8), e2_rd(0x48), e2_rd(0x38), e2_rd(0x28), e2_rd(e2_rd(0x28) + 0x28));
	e2_wr("MHICTRL (reset, ath12k_mhi_set_mhictrl_reset)", 0x38, 0x2u);
	delay(10000);
	if (!e2_mhi_reset_wait("23e2e", 10000)) {
		if (!e2_soc_reset()) {
			return false;
		}
		if (!e2_mhi_reset_wait("23e2e after the SoC reset", 10000)) {
			say("icepcie: 23e2e: MHI RESET did not clear after the SoC reset either: no BHI\n");
			return false;
		}
	}
	return true;
}

/*
 * 23e2g (23e2f: MHI RESET cleared with bus master on, BHI STATUS 0xffffffff / ERRCODE 0xef120700 10 ms after the
 * doorbell, no SMMU fault): the root port's own COMMAND had memory space only (23e1: 0x00100002) - bus master was set
 * on the endpoint alone. A PCIe root port forwards upstream memory requests (the chip's DMA read of the image) only
 * with its Bus Master Enable set; else they complete as Unsupported Request, the device never reaches the SMMU (no
 * fault) and its PBL reports the transfer as failed. Linux: pci_enable_device -> pci_enable_bridge -> pci_set_master on
 * every bridge above the device, before ath12k's own pci_set_master. Now set on both (the root port's DBI +0x4 bit 2,
 * the same register 23e1 writes), off on both in every undo, endpoint first.
 */
static vm_offset_t e2_dbi;

static void e2_devctl_log(const char *when);   /* 46cn2m22: DevCtl at link-up and at the fault, + root port link/LTSSM */

static void
e2_bm_on(vm_offset_t cfg, const char *why)
{
	if (e2_dbi != 0) {
		*(volatile uint32_t *)(e2_dbi + 0x04) = io_rd(e2_dbi, 0x04) | 4u;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: rp dbi +004 |= bus master (%s; read back %08x)\n", why, io_rd(e2_dbi, 0x04));
	}
	*(volatile uint32_t *)(cfg + 0x04) = io_rd(cfg, 0x04) | 4u;
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icepcie: ep cfg +004 |= bus master (%s; read back %08x)\n", why, io_rd(cfg, 0x04));
	e2_devctl_log("at link-up");
}

/* bus master OFF (the first undo step, dada: before anything else is taken down) - endpoint, then the root port */
static void
e2_bm_off(vm_offset_t cfg)
{
	if (io_rd(cfg, 0x04) & 4u) {
		*(volatile uint32_t *)(cfg + 0x04) = io_rd(cfg, 0x04) & ~4u;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: ep cfg +004 bus master OFF (read back %08x)\n", io_rd(cfg, 0x04));
	}
	if (e2_dbi != 0 && (io_rd(e2_dbi, 0x04) & 4u)) {
		*(volatile uint32_t *)(e2_dbi + 0x04) = io_rd(e2_dbi, 0x04) & ~4u;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: rp dbi +004 bus master OFF (read back %08x)\n", io_rd(e2_dbi, 0x04));
	}
}

/*
 * 23e2g: the link and both functions' error bits (reads only): endpoint ID / COMMAND+STATUS (bit 29 received master
 * abort = its request got UR, bit 28 received target abort), root port COMMAND+STATUS, secondary status (+0x1c bits
 * 31:16), link control / status (express cap 0x70 + 0x10), BHI ERRDBG1-3 (as mhi_fw_load_error_dump).
 */
static void
e2_linkdiag(const char *when, vm_offset_t cfg, vm_offset_t bar, uint32_t bhi)
{
	uint32_t lnk = e2_dbi ? io_rd(e2_dbi, 0x80) : 0;

	say("icepcie: 23e2g %s: ep id %08x cmd/status %08x; rp cmd/status %08x sec status %04x lnkctl/sta %08x (speed %u width "
	    "x%u DLLLA %u); BHI ERRCODE %08x ERRDBG1 %08x ERRDBG2 %08x ERRDBG3 %08x\n", when, io_rd(cfg, 0), io_rd(cfg, 0x04),
	    e2_dbi ? io_rd(e2_dbi, 0x04) : 0, e2_dbi ? io_rd(e2_dbi, 0x1c) >> 16 : 0, lnk, (lnk >> 16) & 0xf, (lnk >> 20) & 0x3f,
	    (lnk >> 29) & 1, io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x34), io_rd(bar, bhi + 0x38), io_rd(bar, bhi + 0x3c));
}

/*
 * 23e2i (reads only): what tells a DMA that never completed from an image the PBL refused -
 *  - the endpoint's PCIe Device Status (express cap + 0xa: bits 0-3 correctable / non-fatal / fatal / UR detected) and
 *    its AER uncorrectable status (bit 14 COMPLETION TIMEOUT = its read of our buffer got no completion, 15 completer
 *    abort, 16 unexpected completion, 19 ECRC, 20 UR, 12 poisoned TLP), correctable status and the header log; the
 *    same for the root port (DBI);
 *  - the DMA path's GCC branches (PCIe0 mstr_axi 0x6b030, aggre_noc_pcie_axi 0x10068, ddrss_pcie_sf_qtb 0x1007c: all
 *    BRANCH_HALT_SKIP in Linux, so CLK_OFF there may only mean "gated while idle").
 */
static void
e2_capdiag(const char *who, vm_offset_t base)
{
	uint32_t p = io_rd(base, 0x34) & 0xfc, exp = 0, aer = 0, x = 0x100;

	for (int i = 0; p != 0 && i < 48; i++) {
		uint32_t h = io_rd(base, p);
		if ((h & 0xff) == 0x10) {
			exp = p;
			break;
		}
		p = (h >> 8) & 0xfc;
	}
	for (int i = 0; x != 0 && x < 0x1000 && i < 64; i++) {
		uint32_t h = io_rd(base, x);
		if (h == 0 || h == 0xffffffffu) {
			break;
		}
		if ((h & 0xffff) == 0x0001) {
			aer = x;
			break;
		}
		x = h >> 20;
	}
	say("icepcie: 23e2i %s: DevCtl/Sta %08x (UR %u fatal %u nonfatal %u corr %u)%s; AER %s uncor %08x (CmplTO %u CmplAbort %u "
	    "UnexpCmpl %u UR %u poisoned %u) mask %08x sev %08x cor %08x hdr %08x %08x %08x %08x\n", who,
	    exp ? io_rd(base, exp + 8) : 0, exp ? (io_rd(base, exp + 8) >> 19) & 1 : 0, exp ? (io_rd(base, exp + 8) >> 18) & 1 : 0,
	    exp ? (io_rd(base, exp + 8) >> 17) & 1 : 0, exp ? (io_rd(base, exp + 8) >> 16) & 1 : 0, exp ? "" : " (no express cap)",
	    aer ? "at +ext" : "NOT FOUND", aer ? io_rd(base, aer + 4) : 0, aer ? (io_rd(base, aer + 4) >> 14) & 1 : 0,
	    aer ? (io_rd(base, aer + 4) >> 15) & 1 : 0, aer ? (io_rd(base, aer + 4) >> 16) & 1 : 0,
	    aer ? (io_rd(base, aer + 4) >> 20) & 1 : 0, aer ? (io_rd(base, aer + 4) >> 12) & 1 : 0, aer ? io_rd(base, aer + 8) : 0,
	    aer ? io_rd(base, aer + 0xc) : 0, aer ? io_rd(base, aer + 0x10) : 0, aer ? io_rd(base, aer + 0x1c) : 0,
	    aer ? io_rd(base, aer + 0x20) : 0, aer ? io_rd(base, aer + 0x24) : 0, aer ? io_rd(base, aer + 0x28) : 0);
	if (exp) {
		/* Linux on this tablet: 8 GT/s x1 (DT num-lanes 2); ours read x2 at link-up - what each side can do */
		uint32_t cap = io_rd(base, exp + 0xc), st = io_rd(base, exp + 0x10) >> 16;
		say("icepcie: 23e2i %s link: LnkCap %08x (max speed %u, max width x%u) LnkSta %04x (speed %u, width x%u)\n", who, cap,
		    cap & 0xf, (cap >> 4) & 0x3f, st, st & 0xf, (st >> 4) & 0x3f);
	}
}

static void
e2_dmadiag(const char *when, vm_offset_t cfg)
{
	vm_offset_t gcc = ml_io_map_unmappable(GCC_PA, 0xb0000, VM_WIMG_IO);

	if (gcc != 0) {
		say("icepcie: 23e2i %s: DMA-path CBCRs mstr_axi %08x aggre_noc_pcie_axi %08x ddrss_pcie_sf_qtb %08x; votes 52000 %08x "
		    "52008 %08x\n", when, io_rd(gcc, 0x6b030), io_rd(gcc, 0x10068), io_rd(gcc, 0x1007c), io_rd(gcc, 0x52000),
		    io_rd(gcc, 0x52008));
	}
	e2_capdiag("endpoint", cfg);
	if (e2_dbi != 0) {
		e2_capdiag("root port", e2_dbi);
	}
}

/*
 * 23e2k, icepcie_ctx=1: the MHI context arrays and their base registers BEFORE BHI (UniXNU's SM8850 WCN7860 notes:
 * the PBL refused the image when it was offered with no contexts programmed; their order: settle, contexts, image -
 * approach only, their code is unlicensed and not used). Written as Linux builds them (mhi_init_dev_ctxt for
 * ath12k's WCN7850-class config, then mhi_init_mmio's register writes - Linux itself does this only after READY):
 *   in the upper half of 23e2a's mapped 1 MB (IOVA 0x10080000.., below it the 512 KB SBL), each naturally aligned:
 *     +0x80000 128 channel contexts (44 B: chcfg, chtype, erindex, rbase, rlen, rp, wp): all DISABLED; 20 (IPCR,
 *              outbound, chtype 1) and 21 (IPCR, inbound, 2): event ring 1, burst mode 2 (MHI_DB_BRST_DISABLE)
 *     +0x82000 2 event contexts: intmodt 0 / 1 (bits 31:16), ertype 1 (VALID), msivec 1 / 2, ring 32 / 256 x 16 B
 *     +0x83000 1 command context: ring 128 x 16 B
 *     +0x84000 event ring 0 (512 B), +0x85000 event ring 1 (4 KB), +0x86000 command ring (2 KB); rp = wp = rbase
 *   registers (BAR0, the MHI block): the wake doorbell (CHDBOFF + 8 x 127: +4 then +0 = 0), CCABAP / ECABAP / CRCBAP
 *   high + low, MHICTRLBASE / MHIDATABASE = 0, MHICTRLLIMIT / MHIDATALIMIT = 0xffffffff (ath12k's 32-bit DMA mask),
 *   MHICFG NER (23:16) = 2, NHWER (31:24) = 0. Same kind of writes as 23e2's (the chip's MHI / BHI registers, our DMA
 *   memory behind bank 9); undone by the MHI reset and the chip's power-off.
 * Alignment (asked for 23e3): the BHI image is at IOVA 0x10000000 (256 MB aligned, 512 KB). Linux's BHIe segments
 * (seg_len 512 KB each) and the vector table (entries x 16 B) come from dma_alloc_coherent, whose IOVAs are aligned to
 * their power-of-two size; 23e3 must place each 512 KB segment 512 KB-aligned and the table at its rounded-up size.
 */
#define E2K_CTX         0x80000u
#define E2K_LEN         0x7000u
static int e2k_full;            /* scan74: icepcie_ctxfull (0 off, 1 ch 20 / 21 rings, 2 all channels' rings) */
static int w3_pre;              /* scan79: icepcie_rddm_pre (45wf3): RDDM RX table before BHI + 36-bit MHI limits */

static void
e2k_w32(vm_offset_t a, uint32_t v)
{
	*(volatile uint32_t *)a = v;
}

static void
e2k_w64(vm_offset_t a, uint64_t v)
{
	e2k_w32(a, (uint32_t)v);
	e2k_w32(a + 4, (uint32_t)(v >> 32));
}

static uint32_t
e2k_sum(vm_offset_t buf)
{
	uint32_t s = 0;

	for (uint32_t o = E2K_CTX; o < E2K_CTX + E2K_LEN; o += 4) {
		s = s * 31u + *(volatile uint32_t *)(buf + o);
	}
	return s;
}

static bool
e2k_contexts(vm_offset_t bar, vm_offset_t buf)
{
	static const struct {
		uint32_t off, elems, intmodt, msi;
	} ev[2] = { { 0x84000, 32, 0, 1 }, { 0x85000, 256, 1, 2 } };
	uint32_t chdb = io_rd(bar, 0x18), erdb = io_rd(bar, 0x20), mcfg = io_rd(bar, 0x10), len = io_rd(bar, 0x0);
	uint64_t cc = E2A_IOVA + 0x80000, ec = E2A_IOVA + 0x82000, mc = E2A_IOVA + 0x83000;

#define KW(name, o, val) do { *(volatile uint32_t *)(bar + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: 23e2k mhi %s +%#x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(bar, o)); } while (0)
	say("icepcie: 23e2k as found: MHIREGLEN %08x MHICFG %08x CHDBOFF %08x ERDBOFF %08x CCABAP %08x_%08x ECABAP %08x_%08x "
	    "CRCBAP %08x_%08x\n", len, mcfg, chdb, erdb, io_rd(bar, 0x5c), io_rd(bar, 0x58), io_rd(bar, 0x64), io_rd(bar, 0x60),
	    io_rd(bar, 0x6c), io_rd(bar, 0x68));
	if (chdb == 0 || (chdb & 7) || chdb + 8 * 128 > 0x1000 || erdb == 0 || erdb >= 0x1000 || len == 0xffffffffu ||
	    mcfg == 0xffffffffu) {
		say("icepcie: 23e2k REFUSED: doorbell offsets / MHI block not plausible: no context written\n");
		return false;
	}
	bzero((void *)(buf + E2K_CTX), E2K_LEN);
	PE_parse_boot_argn("icepcie_ctxfull", &e2k_full, sizeof(e2k_full));
	for (uint32_t i = 0; i < 128; i++) {
		vm_offset_t c = buf + 0x80000 + 44 * i;
		bool ipcr = i == 20 || i == 21;
		e2k_w32(c, ipcr ? 2u << 8 : 0);                 /* chstate DISABLED (0), brstmode */
		e2k_w32(c + 4, i == 20 ? 1 : i == 21 ? 2 : 0);  /* chtype = DMA direction */
		e2k_w32(c + 8, ipcr ? 1 : 0);                   /* erindex */
		/*
		 * scan74 (34ux1e), icepcie_ctxfull=1|2 (host memory only, no new device write): every channel context gets a
		 * valid, zeroed transfer ring (rbase = rp = wp, rlen), chstate still DISABLED. 1: channels 20 / 21 only, on 23e4q's
		 * own rings (+0x87000 / +0x88000, 64 x 16 B: what e4_start writes later, as Linux's mhi_init_chan_ctxt does at
		 * channel prepare); 2: also the other 126, each a 16 x 16 B zeroed ring at +0xf1000 + 256 x channel (to +0xf9000,
		 * inside bank 9's 1 MB; the MSI sink at +0xf0000 is untouched). Linux's mhi_init_dev_ctxt leaves rbase / rlen / rp /
		 * wp of a channel at 0 until that channel is prepared, so 2 goes BEYOND Linux: it only rules out a firmware read
		 * of a zero ring base. Off (0, the default): the contexts exactly as before (= Linux's).
		 */
		if (e2k_full >= 1 && ipcr) {
			uint64_t rb = E2A_IOVA + (i == 20 ? 0x87000u : 0x88000u);
			bzero((void *)(buf + (i == 20 ? 0x87000u : 0x88000u)), 64 * 16);
			e2a_clean(buf + (i == 20 ? 0x87000u : 0x88000u), 64 * 16);
			e2k_w64(c + 12, rb);
			e2k_w64(c + 20, 64 * 16ull);
			e2k_w64(c + 28, rb);
			e2k_w64(c + 36, rb);
		} else if (e2k_full >= 2) {
			uint64_t rb = E2A_IOVA + 0xf1000u + 256u * i;
			bzero((void *)(buf + 0xf1000u + 256u * i), 256);
			e2a_clean(buf + 0xf1000u + 256u * i, 256);
			e2k_w64(c + 12, rb);
			e2k_w64(c + 20, 256ull);
			e2k_w64(c + 28, rb);
			e2k_w64(c + 36, rb);
		}
	}
	if (e2k_full != 0) {
		say("icepcie: scan74 icepcie_ctxfull=%d: %s (host memory only; chstate DISABLED; ch 20 rbase %08x rlen %u, ch 0 rbase "
		    "%08x rlen %u, ch 127 rbase %08x)\n", e2k_full, e2k_full >= 2 ? "all 128 channel contexts with valid zeroed rings" :
		    "channels 20 / 21 with valid zeroed rings", *(volatile uint32_t *)(buf + 0x80000 + 44 * 20 + 12),
		    *(volatile uint32_t *)(buf + 0x80000 + 44 * 20 + 20), *(volatile uint32_t *)(buf + 0x80000 + 12),
		    *(volatile uint32_t *)(buf + 0x80000 + 20), *(volatile uint32_t *)(buf + 0x80000 + 44 * 127 + 12));
	}
	for (uint32_t i = 0; i < 2; i++) {
		vm_offset_t e = buf + 0x82000 + 44 * i;
		e2k_w32(e, ev[i].intmodt << 16);
		e2k_w32(e + 4, 1);                              /* MHI_ER_TYPE_VALID */
		e2k_w32(e + 8, ev[i].msi);
		e2k_w64(e + 12, E2A_IOVA + ev[i].off);          /* rbase */
		e2k_w64(e + 20, ev[i].elems * 16ull);           /* rlen */
		e2k_w64(e + 28, E2A_IOVA + ev[i].off);          /* rp */
		e2k_w64(e + 36, E2A_IOVA + ev[i].off);          /* wp */
	}
	e2k_w64(buf + 0x83000 + 12, E2A_IOVA + 0x86000);
	e2k_w64(buf + 0x83000 + 20, 128 * 16ull);
	e2k_w64(buf + 0x83000 + 28, E2A_IOVA + 0x86000);
	e2k_w64(buf + 0x83000 + 36, E2A_IOVA + 0x86000);
	e2a_clean(buf + E2K_CTX, E2K_LEN);
	KW("wake db hi", chdb + 8 * 127 + 4, 0);
	KW("wake db lo", chdb + 8 * 127, 0);
	KW("CCABAP_HIGHER", 0x5c, (uint32_t)(cc >> 32));
	KW("CCABAP_LOWER", 0x58, (uint32_t)cc);
	KW("ECABAP_HIGHER", 0x64, (uint32_t)(ec >> 32));
	KW("ECABAP_LOWER", 0x60, (uint32_t)ec);
	KW("CRCBAP_HIGHER", 0x6c, (uint32_t)(mc >> 32));
	KW("CRCBAP_LOWER", 0x68, (uint32_t)mc);
	KW("MHICTRLBASE_HIGHER", 0x84, 0);
	KW("MHICTRLBASE_LOWER", 0x80, 0);
	KW("MHIDATABASE_HIGHER", 0x9c, 0);
	KW("MHIDATABASE_LOWER", 0x98, 0);
	/* scan79 icepcie_rddm_pre=1 (45wf3): ath12k's iova_stop = DMA_BIT_MASK(36) -> the limits' high words 0xF (Linux 7.3) */
	/* scan80: icepcie_rddm_pre 1 = both (45wf3), 2 = the RDDM table only (45wf3a), 3 = the limit high words only (45wf3b) */
	PE_parse_boot_argn("icepcie_rddm_pre", &w3_pre, sizeof(w3_pre));
	KW("MHICTRLLIMIT_HIGHER", 0x8c, (w3_pre == 1 || w3_pre == 3) ? 0xfu : 0);
	KW("MHICTRLLIMIT_LOWER", 0x88, 0xffffffffu);
	KW("MHIDATALIMIT_HIGHER", 0xa4, (w3_pre == 1 || w3_pre == 3) ? 0xfu : 0);
	KW("MHIDATALIMIT_LOWER", 0xa0, 0xffffffffu);
	KW("MHICFG (NER 2, NHWER 0)", 0x10, (mcfg & 0x0000ffffu) | 2u << 16);
#undef KW
	say("icepcie: 23e2k contexts written (chan %#llx, event %#llx, cmd %#llx; checksum %08x); MHISTATUS %08x EXECENV %08x\n",
	    cc, ec, mc, e2k_sum(buf), io_rd(bar, 0x48), io_rd(bar, io_rd(bar, 0x28) + 0x28));
	return true;
}

/*
 * 23dd2 (icepcie_msi=1): the endpoint's MSI pointed into our mapped memory before BHI, as dada's endpoint_setup
 * (approach): MSI address = IOVA + 0xf0000 (inside bank 9's 1 MB, past the contexts), data 0, Multiple Message Enable
 * 2 (4 vectors), MSI enable. Put back as found after bus master is off. Same kind of write as 23e1's config writes.
 */
static uint32_t e2m_cap, e2m_found[4], e2m_maskoff, e2m_mask_found;
static bool e2m_on;
/*
 * scan79, icepcie_msi16 (0 = 23dd2 as before): 1 (kit 45wf1) = MSI as Fedora's lspci shows it under ath12k
 * (ath12k_wifi7_msi_config: 16 vectors, MHI 3 / CE 5 / DP 8): Multiple Message Enable 4 (16 vectors) and, if the
 * capability is per-vector maskable, the mask register = 0xffff8000; address (the sink) and data 0 as 23dd2. All 16
 * vectors write the same address (MSI multi-message varies the data's low bits only), so the one sink word takes any of
 * them; nothing on our side waits for an MSI (we poll). 2 (kit 45wf1o) = MSI left DISABLED (enable bit 0, address / data
 * untouched): the host polls as before. Both put back as found (control, address, data, mask) at the undo.
 */
static int e2m_16;

static void
e2_msi(vm_offset_t cfg, bool on)
{
	if (on) {
		PE_parse_boot_argn("icepcie_msi16", &e2m_16, sizeof(e2m_16));
		uint32_t p = io_rd(cfg, 0x34) & 0xfc;
		e2m_cap = 0;
		for (int i = 0; p >= 0x40 && i < 48; i++) {
			uint32_t w = io_rd(cfg, p);
			if ((w & 0xff) == 0x05) {
				e2m_cap = p;
				break;
			}
			p = (w >> 8) & 0xfc;
		}
		if (e2m_cap == 0) {
			say("icepcie: 23dd2 no MSI capability: not set\n");
			return;
		}
		for (int i = 0; i < 4; i++) {
			e2m_found[i] = io_rd(cfg, e2m_cap + 4 * i);
		}
		/* per-vector masking (control bit 8): the mask register at +0x0c (32-bit cap) or +0x10 (64-bit cap) */
		e2m_maskoff = ((e2m_found[0] >> 16) & 0x100) ? (((e2m_found[0] >> 16) & 0x80) ? 0x10u : 0x0cu) : 0;
		e2m_mask_found = e2m_maskoff ? io_rd(cfg, e2m_cap + e2m_maskoff) : 0;
		if (e2m_16 == 2) {
			*(volatile uint32_t *)(cfg + e2m_cap) = e2m_found[0] & ~(1u << 16);
			__asm__ volatile ("dsb sy" ::: "memory");
			e2m_on = true;
			say("icepcie: scan79 icepcie_msi16=2 (45wf1o): MSI left DISABLED at cfg +%#x (control %08x, found %08x; address / data "
			    "untouched): the host polls\n", e2m_cap, io_rd(cfg, e2m_cap), e2m_found[0]);
			return;
		}
		{
			bool is64 = (e2m_found[0] >> 16) & 0x80;
			uint64_t sink = E2A_IOVA + 0xf0000;
			*(volatile uint32_t *)(cfg + e2m_cap + 4) = (uint32_t)sink;
			if (is64) {
				*(volatile uint32_t *)(cfg + e2m_cap + 8) = (uint32_t)(sink >> 32);
				*(volatile uint32_t *)(cfg + e2m_cap + 0xc) = 0;
			} else {
				*(volatile uint32_t *)(cfg + e2m_cap + 8) = 0;
			}
			if (e2m_16 == 1 && e2m_maskoff) {
				*(volatile uint32_t *)(cfg + e2m_cap + e2m_maskoff) = 0xffff8000u;
			}
			*(volatile uint32_t *)(cfg + e2m_cap) = (e2m_found[0] & 0xffff) |
			    ((((e2m_found[0] >> 16) & ~0x70u) | (e2m_16 == 1 ? 0x40u : 0x20u) | 1u) << 16);
			__asm__ volatile ("dsb sy" ::: "memory");
			e2m_on = true;
			if (e2m_16 == 1) {
				say("icepcie: scan79 icepcie_msi16=1 (45wf1): MME 4 = 16 vectors (MMC %u), mask register %s (read back %08x, found "
				    "%08x); control read back %08x\n", 1u << ((e2m_found[0] >> 17) & 7), e2m_maskoff ? "= ffff8000" :
				    "ABSENT (not maskable)", e2m_maskoff ? io_rd(cfg, e2m_cap + e2m_maskoff) : 0, e2m_mask_found, io_rd(cfg, e2m_cap));
			}
			say("icepcie: 23dd2 MSI at cfg +%#x: %s, address %#llx data 0, MME 2, enabled (read back ctl %08x lo %08x %08x %08x; "
			    "found %08x %08x %08x %08x)\n", e2m_cap, is64 ? "64-bit" : "32-bit", sink, io_rd(cfg, e2m_cap),
			    io_rd(cfg, e2m_cap + 4), io_rd(cfg, e2m_cap + 8), io_rd(cfg, e2m_cap + 0xc), e2m_found[0], e2m_found[1],
			    e2m_found[2], e2m_found[3]);
		}
		return;
	}
	if (!e2m_on) {
		return;
	}
	*(volatile uint32_t *)(cfg + e2m_cap) = e2m_found[0] & ~(1u << 16);
	*(volatile uint32_t *)(cfg + e2m_cap + 4) = e2m_found[1];
	*(volatile uint32_t *)(cfg + e2m_cap + 8) = e2m_found[2];
	*(volatile uint32_t *)(cfg + e2m_cap + 0xc) = e2m_found[3];
	if (e2m_maskoff == 0x10u) {
		*(volatile uint32_t *)(cfg + e2m_cap + 0x10) = e2m_mask_found;     /* scan79: the 64-bit cap's mask */
	}
	*(volatile uint32_t *)(cfg + e2m_cap) = e2m_found[0];
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icepcie: 23dd2 MSI put back: ctl %08x (found %08x)\n", io_rd(cfg, e2m_cap), e2m_found[0]);
	e2m_on = false;
}

/*
 * ---- 23e3, icepcie_bhie=1|2 (CLASS C: the SBL's BHIe load of the WLAN image) -----------------------------------------
 * Runs only after 23e2q2's steps ended in BHI SUCCESS and MHI READY with EXECENV 1 (SBL); everything before is unchanged.
 * The method is the MHI host's for ath12k (fbc_download, sbl_size = seg_len = 512 KB): Linux drivers/bus/mhi/host/boot.c
 * (mhi_fw_load_handler, mhi_alloc_bhie_table, mhi_firmware_copy_bhie, mhi_fw_load_bhie) was read as a reference only -
 * this is our own code. SnapQCC2072 (Snapintosh, MIT licence) src/qcc2072-mhi.c prepares the same layout (512 KB SBL
 * chunk skipped when an ELF header follows it, 16 B vectors {IOVA, length}): credited, not copied.
 *   image: icepcie_bhie=1 = Linux's current rule: if amss.bin has an ELF header at sbl_size (ours: the ARM SBL ELF in the
 *     first 512 KB, the Hexagon WLAN ELF at 0x80000) only the bytes from 0x80000 on go over BHIe (6950976 B, 14 segments),
 *     else the whole file; icepcie_bhie=2 = always the whole file (7475264 B, 15 segments; Linux before the ELF rule).
 *   memory: the 8 MB arena (IOVA == PA); segment i at +i x 512 KB (512 KB aligned, as dma_alloc_coherent's), the vector
 *     table (16 B per segment: IOVA, then length; the last segment's length is the remainder) in the next 512 KB slot.
 *   registers (the BHIe block at BHIEOFF = MHI +0x2c, as Linux reads it): TXVECADDR_HIGH +0x30, TXVECADDR_LOW +0x2c,
 *     TXVECSIZE +0x34 = 16 x segments, TXVECDB +0x3c bits 29:0 = a nonzero sequence number (read-modify-write as
 *     mhi_write_reg_field); TXVECSTATUS +0x44 polled every 1 ms: bits 31:30 2 = XFER_COMPL (bits 29:0 echo the sequence),
 *     3 = ERROR; no status in 8 s = stop.
 *   then reads only (up to 20 s in all): EXECENV (2 = AMSS, mission mode), MHISTATUS state (2 = M0), MHICTRL, the event
 *     contexts' rp and the MSI sink word, logged at every change; stop at AMSS + M0, AMSS held 3 s, SYS_ERR, RDDM.
 *   icepcie_bhie_m0=1 (kit 23e3m; Linux's order - mhi_ready_state_transition runs before the SBL's EE event starts BHIe):
 *     first 23e2k's context writes again (mhi_init_mmio), both event rings' context wp = base + len - 16 with their
 *     doorbells (ERDBOFF + 8 i: high, then low), MHICTRL MHISTATE (bits 15:8) = 2 (M0), up to 1 s for MHISTATUS M0.
 *   No channel is started and no firmware message is sent. The undo is 23e2q2's (bus master off, MSI back, MHI reset).
 */
static const char *
e3_ee(uint32_t ee)
{
	static const char *const n[] = { "PBL", "SBL", "AMSS", "RDDM", "WFW", "PTHRU", "EDL", "FP" };

	return ee < 8 ? n[ee] : ee == 0xffffffffu ? "no answer" : "?";
}

static const char *
e3_state(uint32_t ms)
{
	static const char *const n[] = { "RESET", "READY", "M0", "M1", "M2", "M3", "M3_FAST", "BHI" };
	uint32_t s = (ms >> 8) & 0xff;

	return ms == 0xffffffffu ? "no answer" : s < 8 ? n[s] : s == 0xff ? "SYS_ERR" : "?";
}

#define E3W(name, o, val) do { *(volatile uint32_t *)(bar + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: 23e3 mhi %s +%#x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(bar, o)); } while (0)

/*
 * scan79, icepcie_wake=1|2 (kits 45wf2 / 45wf2h): the device-wake doorbell around the MHI state changes, as OpenBSD qwz(4)
 * does it (sys/dev/ic/qwz.c, ISC licence, Stefan Sperling: qwz_mhi_mission_mode_state_transition / the M0 path; approach
 * adapted with credit) and Linux's mhi_pm_m0_transition / mhi_pm_mission_mode_transition (read as a reference only):
 * wake doorbell (CHDBOFF + 8 x 127, high then low) = 1, each event ring's doorbell (ERDBOFF + 8 i) = its context wp
 * (base + len - 16 since 23e3m), the command doorbell only if the command ring is not empty, wake = 0.
 *   at the SBL M0 (right after 23e3m's M0) and at the AMSS execution-environment change (first EXECENV 2 in 23e3's loop,
 *   within ~1 ms). icepcie_wake=2: at the AMSS change the wake stays 1 (23e4q's wake_put is skipped) until the end of the
 *   watch (diagnostic, beyond Linux). Same register kinds as 23e3m / 23e4q (the wake and event doorbells); new timing only.
 */
static int w_mode;
static bool w_held;

static void
w_db(vm_offset_t bar, uint32_t off, uint64_t v, const char *name)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(bar + off + 4) = (uint32_t)(v >> 32);
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(bar + off) = (uint32_t)v;
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icepcie: scan79 mhi %s +%#x/+%#x <- %08x_%08x (read back %08x_%08x)\n", name, off + 4, off, (uint32_t)(v >> 32),
	    (uint32_t)v, io_rd(bar, off + 4), io_rd(bar, off));
}

static void
w_pulse(vm_offset_t bar, vm_offset_t buf, const char *when, bool hold)
{
	uint32_t chdb = io_rd(bar, 0x18), erdb = io_rd(bar, 0x20), crp, cwp;

	if (chdb == 0 || (chdb & 7) || chdb + 8 * 128 > 0x1000 || erdb == 0 || (erdb & 7) || erdb + 16 > 0x1000) {
		say("icepcie: scan79 wake %s REFUSED: CHDBOFF %08x ERDBOFF %08x not plausible\n", when, chdb, erdb);
		return;
	}
	w_db(bar, chdb + 8 * 127, 1, "device wake = 1 (wake_get)");
	for (uint32_t i = 0; i < 2; i++) {
		vm_offset_t e = buf + 0x82000 + 44 * i;
		uint64_t wp = (uint64_t)*(volatile uint32_t *)(e + 36) | (uint64_t)*(volatile uint32_t *)(e + 40) << 32;
		w_db(bar, erdb + 8 * i, wp, i == 0 ? "event ring 0 doorbell (context wp)" : "event ring 1 doorbell (context wp)");
	}
	crp = *(volatile uint32_t *)(buf + 0x83000 + 28);
	cwp = *(volatile uint32_t *)(buf + 0x83000 + 36);
	if (crp != cwp) {
		uint64_t w = (uint64_t)cwp | (uint64_t)*(volatile uint32_t *)(buf + 0x83000 + 40) << 32;
		w_db(bar, 0x70, w, "command ring doorbell CRDB (ring not empty)");
	}
	if (hold) {
		w_held = true;
	} else {
		w_db(bar, chdb + 8 * 127, 0, "device wake = 0 (wake_put)");
	}
	say("icepcie: scan79 icepcie_wake=%d %s: wake pulse done%s; command ring %s; MHISTATUS %08x EXECENV %08x\n", w_mode, when,
	    hold ? " - wake HELD at 1 until the end of the watch" : " (wake 1 -> event doorbells -> wake 0)", crp != cwp ?
	    "rung" : "empty (no doorbell)", io_rd(bar, 0x48), io_rd(bar, io_rd(bar, 0x28) + 0x28));
}

static void
w_release(vm_offset_t bar, const char *when)
{
	uint32_t chdb = io_rd(bar, 0x18);

	if (!w_held) {
		return;
	}
	w_held = false;
	if (chdb != 0 && !(chdb & 7) && chdb + 8 * 128 <= 0x1000) {
		w_db(bar, chdb + 8 * 127, 0, when);
	}
}

/* 23e3m: Linux's mhi_ready_state_transition after READY - contexts (mhi_init_mmio), event ring doorbells, M0 */
static bool
e3_linux_m0(vm_offset_t bar, vm_offset_t buf)
{
	static const uint32_t ring[2] = { 0x84000, 0x85000 }, rlen[2] = { 32 * 16, 256 * 16 };
	uint32_t erdb = io_rd(bar, 0x20), ms = 0, lms = ~0u;
	int t;

	if (erdb == 0 || erdb == 0xffffffffu || (erdb & 7) || erdb + 16 > 0x1000) {
		say("icepcie: 23e3m REFUSED: ERDBOFF %08x not plausible: no M0\n", erdb);
		return false;
	}
	if (!e2k_contexts(bar, buf)) {
		return false;
	}
	for (uint32_t i = 0; i < 2; i++) {
		uint64_t wp = E2A_IOVA + ring[i] + rlen[i] - 16;
		e2k_w64(buf + 0x82000 + 44 * i + 36, wp);
		e2a_clean(buf + 0x82000 + 44 * i, 44);
		E3W("event ring doorbell hi", erdb + 8 * i + 4, (uint32_t)(wp >> 32));
		E3W("event ring doorbell lo", erdb + 8 * i, (uint32_t)wp);
	}
	E3W("MHICTRL MHISTATE = M0", 0x38, (io_rd(bar, 0x38) & ~0xff00u) | 2u << 8);
	for (t = 0; t <= 1000; t++) {
		ms = io_rd(bar, 0x48);
		if (ms != lms) {
			say("icepcie: 23e3m +%d ms: MHISTATUS %08x (%s) MHICTRL %08x EXECENV %08x; event ctxt 0 rp %08x, 1 rp %08x\n", t, ms,
			    e3_state(ms), io_rd(bar, 0x38), io_rd(bar, io_rd(bar, 0x28) + 0x28), *(volatile uint32_t *)(buf + 0x82000 + 28),
			    *(volatile uint32_t *)(buf + 0x82000 + 44 + 28));
			lms = ms;
		}
		if (ms == 0xffffffffu || ((ms >> 8) & 0xff) == 2 || ((ms >> 8) & 0xff) == 0xff) {
			break;
		}
		IOSleep(1);
	}
	say("icepcie: 23e3m M0 %s after ~%d ms (MHISTATUS %08x)\n", ((ms >> 8) & 0xff) == 2 && ms != 0xffffffffu ? "REACHED" :
	    "NOT reached", t, ms);
	PE_parse_boot_argn("icepcie_wake", &w_mode, sizeof(w_mode));
	if (w_mode != 0 && ms != 0xffffffffu && ((ms >> 8) & 0xff) == 2) {
		w_pulse(bar, buf, "at the SBL M0 (mhi_pm_m0_transition)", false);
	}
	return ms != 0xffffffffu && ((ms >> 8) & 0xff) != 0xff;
}

/* 34ux1 (icepcie_ux1=1): the read-only AMSS-window census - the block follows the 23e5 helpers */
static int u1_on;
static bool u1_live;
static void u1_start(vm_offset_t bar, uint32_t bhi, vm_offset_t cb, const uint8_t *img, uint64_t len, uint32_t nseg);
static void u1_tick(void);
static void u1_finish(const char *why);

static void
e3_bhie(vm_offset_t bar, vm_offset_t buf, vm_offset_t cb, const uint8_t *fw, uint64_t size, uint32_t bhi)
{
	uint32_t bhie = io_rd(bar, 0x2c), chdb = io_rd(bar, 0x18), off = 0, nseg, seq, db, vsum = 0;
	uint32_t st = 0, ee = 0, ms = 0, ctl = 0, lst = ~0u, lee = ~0u, lms = ~0u, lctl = ~0u, r0 = 0, r1 = 0, lr0 = ~0u, lr1 = ~0u;
	uint64_t len, vec;
	int t, done = -1, amss = -1;
	bool bad = false, err = false;

	e3_ran = true;
	say("icepcie: 23e3 BHIe (icepcie_bhie=%d%s): BHIEOFF %08x CHDBOFF %08x; EXECENV %08x (%s) MHISTATUS %08x (%s) MHICTRL %08x\n",
	    e3_mode, e3_m0 ? " icepcie_bhie_m0=1" : "", bhie, chdb, io_rd(bar, bhi + 0x28), e3_ee(io_rd(bar, bhi + 0x28)),
	    io_rd(bar, 0x48), e3_state(io_rd(bar, 0x48)), io_rd(bar, 0x38));
	if (e3_va == 0) {
		say("icepcie: 23e3 REFUSED: no BHIe arena (needs icepcie_lowdma=1 and 16 MB of lowdma)\n");
		return;
	}
	if (bhie == 0 || bhie == 0xffffffffu || (bhie & 3) || bhie < bhi + 0x50 || bhie + 0x48 > 0x1000 ||
	    (chdb != 0 && chdb != 0xffffffffu && bhie + 0x48 > chdb)) {
		say("icepcie: 23e3 REFUSED: BHIEOFF %08x not plausible (BHIOFF %08x CHDBOFF %08x)\n", bhie, bhi, chdb);
		return;
	}
	if (io_rd(bar, bhi + 0x28) != 1) {
		say("icepcie: 23e3 REFUSED: EXECENV %08x is not SBL\n", io_rd(bar, bhi + 0x28));
		return;
	}
	say("icepcie: 23e3 BHIe as found: MSMSOCID %08x TXVECADDR %08x_%08x TXVECSIZE %08x TXVECDB %08x TXVECSTATUS %08x\n",
	    io_rd(bar, bhie + 0x0), io_rd(bar, bhie + 0x30), io_rd(bar, bhie + 0x2c), io_rd(bar, bhie + 0x34),
	    io_rd(bar, bhie + 0x3c), io_rd(bar, bhie + 0x44));
	if (e3_mode == 1 && size > E3_SEG + 4 && memcmp(fw + E3_SEG, "\177ELF", 4) == 0) {
		off = E3_SEG;
	}
	len = size - off;
	e3_img = fw + off;
	e3_img_len = len;
	nseg = (uint32_t)((len + E3_SEG - 1) / E3_SEG);
	if (len == 0 || (uint64_t)(nseg + 1) * E3_SEG > E3_ARENA) {
		say("icepcie: 23e3 REFUSED: %llu bytes do not fit the 8 MB arena\n", len);
		return;
	}
	for (uint32_t i = 0; i < nseg; i++) {
		uint64_t n = len - (uint64_t)i * E3_SEG < E3_SEG ? len - (uint64_t)i * E3_SEG : E3_SEG;
		memcpy((void *)(e3_va + (vm_offset_t)i * E3_SEG), fw + off + (uint64_t)i * E3_SEG, (size_t)n);
		if (n < E3_SEG) {
			bzero((void *)(e3_va + (vm_offset_t)i * E3_SEG + n), (size_t)(E3_SEG - n));
		}
	}
	vec = e3_pa + (uint64_t)nseg * E3_SEG;
	bzero((void *)(e3_va + (vm_offset_t)nseg * E3_SEG), 0x1000);
	for (uint32_t i = 0; i < nseg; i++) {
		vm_offset_t v = e3_va + (vm_offset_t)nseg * E3_SEG + 16 * i;
		uint64_t n = len - (uint64_t)i * E3_SEG < E3_SEG ? len - (uint64_t)i * E3_SEG : E3_SEG;
		e2k_w64(v, e3_pa + (uint64_t)i * E3_SEG);
		e2k_w64(v + 8, n);
	}
	e2a_clean(e3_va, (vm_size_t)(nseg + 1) * E3_SEG);
	for (uint32_t i = 0; i < nseg; i++) {
		uint64_t n = len - (uint64_t)i * E3_SEG < E3_SEG ? len - (uint64_t)i * E3_SEG : E3_SEG;
		vm_offset_t v = e3_va + (vm_offset_t)nseg * E3_SEG + 16 * i;
		if (memcmp((const void *)(e3_va + (vm_offset_t)i * E3_SEG), fw + off + (uint64_t)i * E3_SEG, (size_t)n) != 0) {
			bad = true;
		}
		vsum = vsum * 31u + *(volatile uint32_t *)v;
		vsum = vsum * 31u + *(volatile uint32_t *)(v + 8);
		if (i == 0 || i + 1 == nseg) {
			say("icepcie: 23e3 vector %u: IOVA %08x_%08x length %08x_%08x\n", i, *(volatile uint32_t *)(v + 4),
			    *(volatile uint32_t *)v, *(volatile uint32_t *)(v + 12), *(volatile uint32_t *)(v + 8));
		}
	}
	say("icepcie: 23e3 image: amss.bin bytes %#x..%#llx (%llu B, %s) in %u segments of 512 KB at IOVA %#llx; vector table "
	    "at IOVA %#llx, %u B (checksum %08x); copy %s\n", off, (uint64_t)size, len, off ? "Linux's rule: the ELF at 0x80000 on" :
	    "the whole file", nseg, e3_pa, vec, nseg * 16, vsum, bad ? "DIFFERS from the file" : "verified");
	if (bad) {
		say("icepcie: 23e3 REFUSED: the arena does not hold the file\n");
		return;
	}
	if (e3_m0) {
		if (!e3_linux_m0(bar, buf)) {
			say("icepcie: 23e3m: no BHIe without M0\n");
			return;
		}
		if (io_rd(bar, bhi + 0x28) != 1) {
			say("icepcie: 23e3m REFUSED: EXECENV %08x after M0 is not SBL\n", io_rd(bar, bhi + 0x28));
			return;
		}
	}
	db = io_rd(bar, bhie + 0x3c);
	if (db == 0xffffffffu) {
		say("icepcie: 23e3 REFUSED: TXVECDB reads 0xffffffff\n");
		return;
	}
	/* nonzero, 30 bits, not BHI's session id (as MHI_RANDOM_U32_NONZERO(BHIE_TXVECSTATUS_SEQNUM_BMSK)) */
	seq = (((uint32_t)mach_absolute_time() * 2654435761u >> 2) & 0x3fffffffu) | 1u;
	if (seq == (io_rd(bar, bhi + 0x2c) & 0x3fffffffu)) {
		seq ^= 2u;
	}
	if (u1_on) {
		/* 34ux1: resolve + baselines now; its clock starts here, right before the BHIe doorbell */
		u1_start(bar, bhi, cb, fw + off, len, nseg);
	}
	E3W("BHIE TXVECADDR_HIGH", bhie + 0x30, (uint32_t)(vec >> 32));
	E3W("BHIE TXVECADDR_LOW", bhie + 0x2c, (uint32_t)vec);
	E3W("BHIE TXVECSIZE", bhie + 0x34, nseg * 16);
	E3W("BHIE TXVECDB", bhie + 0x3c, (db & ~0x3fffffffu) | seq);
	for (t = 0; t <= 20000; t++) {
		st = io_rd(bar, bhie + 0x44);
		ee = io_rd(bar, bhi + 0x28);
		ms = io_rd(bar, 0x48);
		ctl = io_rd(bar, 0x38);
		r0 = *(volatile uint32_t *)(buf + 0x82000 + 28);
		r1 = *(volatile uint32_t *)(buf + 0x82000 + 44 + 28);
		if (u1_live) {
			u1_tick();              /* 34ux1: every 2 ms of wall time (reads only) */
		}
		if (st != lst || ee != lee || ms != lms || ctl != lctl || r0 != lr0 || r1 != lr1) {
			say("icepcie: 23e3 +%d ms: TXVECSTATUS %08x (status %u, seq %s) EXECENV %08x (%s) MHISTATUS %08x (%s, ready %u, syserr "
			    "%u) MHICTRL %08x ERRCODE %08x; event ctxt rp %08x %08x; MSI sink %08x; bank FSR %08x\n", t, st, st >> 30,
			    (st & 0x3fffffffu) == seq ? "ours" : "not ours", ee, e3_ee(ee), ms, e3_state(ms), ms & 1, (ms >> 2) & 1, ctl,
			    io_rd(bar, bhi + 0x30), r0, r1, *(volatile uint32_t *)(buf + 0xf0000), io_rd(cb, 0x58));
			lst = st;
			lee = ee;
			lms = ms;
			lctl = ctl;
			lr0 = r0;
			lr1 = r1;
		}
		if (done < 0 && st != 0xffffffffu && ((st >> 30) == 2 || (st >> 30) == 3)) {
			done = t;
			err = (st >> 30) == 3 || (st & 0x3fffffffu) != seq;
			say("icepcie: 23e3 BHIe %s after ~%d ms: TXVECSTATUS %08x (sequence %08x %s) EXECENV %08x (%s) ERRCODE %08x ERRDBG1 %08x "
			    "ERRDBG2 %08x ERRDBG3 %08x; bank FSR %08x FAR %08x_%08x\n", (st >> 30) == 2 ? "XFER_COMPL (the SBL took the image)" :
			    "ERROR (bits 31:30 = 3)", t, st, seq, (st & 0x3fffffffu) == seq ? "echoed" : "NOT echoed", ee, e3_ee(ee),
			    io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x34), io_rd(bar, bhi + 0x38), io_rd(bar, bhi + 0x3c), io_rd(cb, 0x58),
			    io_rd(cb, 0x64), io_rd(cb, 0x60));
			if (e5_rddm == 3 && !err) {
				/* 23e6r: the SBL has the image: the receive table now, before the AMSS starts (Linux: before power-up) */
				e6_rddm_early(bar, bhi);
			}
		}
		if (ms == 0xffffffffu) {
			say("icepcie: 23e3 +%d ms: the chip stopped answering\n", t);
			break;
		}
		if (((ms >> 8) & 0xff) == 0xff || ((ms >> 2) & 1)) {
			say("icepcie: 23e3 +%d ms: SYS_ERR (MHISTATUS %08x EXECENV %08x ERRCODE %08x)\n", t, ms, ee, io_rd(bar, bhi + 0x30));
			break;
		}
		if (ee == 3) {
			say("icepcie: 23e3 +%d ms: EXECENV RDDM (the firmware crashed and waits for a ramdump)\n", t);
			break;
		}
		if (ee == 2) {
			if (amss < 0) {
				amss = t;
				if (w_mode != 0) {
					/* scan79: the AMSS execution-environment change (mhi_pm_mission_mode_transition / qwz) */
					w_pulse(bar, buf, "at the AMSS EE change (mission mode transition)", w_mode == 2);
				}
			}
			if (((ms >> 8) & 0xff) == 2) {
				say("icepcie: 23e3 MISSION MODE: EXECENV 2 (AMSS) and MHI M0 after ~%d ms (BHIe status after ~%d ms)\n", t, done);
				e3_mission = true;
				break;
			}
			if (t >= amss + 3000) {
				say("icepcie: 23e3 AMSS UP: EXECENV 2 for 3 s, MHI state %s (MHISTATUS %08x)%s\n", e3_state(ms), ms,
				    e3_m0 ? "" : " - no host M0 request in this kit (23e3m's)");
				break;
			}
		}
		if (done < 0 && t >= 8000) {
			say("icepcie: 23e3 no BHIe status in 8 s (TXVECSTATUS %08x EXECENV %08x MHISTATUS %08x)%s\n", st, ee, ms,
			    e3_m0 ? "" : " - the SBL may start BHIe only in M0 (23e3m)");
			break;
		}
		if (err && t >= done + 2000) {
			break;
		}
		IOSleep(1);
	}
	if (!e3_mission) {
		w_release(bar, "device wake = 0 (45wf2h: released, no mission mode watch follows)");
	}
	say("icepcie: 23e3 END after ~%d ms: TXVECSTATUS %08x EXECENV %08x (%s) MHISTATUS %08x (%s) MHICTRL %08x ERRCODE %08x; bank FSR "
	    "%08x\n", t, io_rd(bar, bhie + 0x44), io_rd(bar, bhi + 0x28), e3_ee(io_rd(bar, bhi + 0x28)), io_rd(bar, 0x48),
	    e3_state(io_rd(bar, 0x48)), io_rd(bar, 0x38), io_rd(bar, bhi + 0x30), io_rd(cb, 0x58));
}
#undef E3W

/*
 * ---- 23e5 (1 Nov, after 23e3m / 23e4 / 23e4q / 23e4h: in every run EXECENV goes AMSS -> RDDM 16-18 ms after mission
 * mode, whatever the host does in MHI) ---------------------------------------------------------------------------------
 * The firmware itself names the likely cause. amss.bin (sha 23811bd6..., the Hexagon ELF at 0x80000) has, in its small
 * plain-text log segment (vaddr 0xd4000000), "_pcielp_init" and "Invalid LTR threshold programmed by PCIe RC - PANIC";
 * the code at 0x1875664 logs "_pcielp_init", calls a ROM routine (0x1234bcc) for the threshold, and when it returns 0
 * logs that PANIC line and zeroes its L1.2 timing window (else window = threshold -/+ 5), which it then arms (0x1f31924).
 * The threshold "programmed by the RC" is the endpoint's L1 PM Substates Control 1 LTR_L1.2_THRESHOLD (ext cap 0x1e,
 * +8 bits 25:16 value, 31:29 scale). Linux writes it at enumeration, before ath12k ever powers the chip
 * (drivers/pci/pcie/aspm.c aspm_calc_l12_info: T_POWER_ON in both ports' Control 2, Common_Mode_Restore_Time in the root
 * port's Control 1, LTR_L1.2_THRESHOLD = 2 + 4 + T_COMMON_MODE + T_POWER_ON us in both ports' Control 1; probe.c
 * pci_configure_ltr: DevCtl2 LTR enable, root port first) - read as a reference only, GPL, not copied. On this tablet
 * Fedora shows both ends with L1SubCtl1 L1.2+ and DevCtl2 LTR+ (optscan run-20261026b B4). We never write any of it:
 * after PERST# the endpoint's Control 1 is 0, so the firmware reads a zero threshold.
 *   icepcie_diag5=1 (kit 23e5, READS ONLY): before BHI, at mission mode, at RDDM and at the end of the watch: both ports'
 *     LnkCtl / DevCap2 / DevCtl2 / L1SS cap + Control 1 + Control 2 (threshold decoded) / LTR ext cap, the endpoint's MSI
 *     capability, the MHI header, BHI (no serial number, no MSMHWID / OEMPKHASH: unit data) and BHIe (TX and RX vector
 *     registers - Linux zeroes the RX ones before power-up: "POR values are undefined"), the event contexts as the device
 *     sees them, the DEBUGOFF block if plausible (16 words), and the SMMU: bank 9 SCTLR / FSR (fault bits and FORMAT
 *     decoded) / FAR / FSYNR0-1 / CBFRSYNRA, global sCR0 / GFSR / GFAR / GFSYNR0-1, SMR / S2CR 13. In the 1 ms watch the
 *     BHIe RXVECSTATUS and BHI STATUS are logged at every change too.
 *   icepcie_l1ss=1 (kit 23e5f, implies diag): right after the chip's reset and before BHI, the timing fields Linux's
 *     aspm_calc_l12_info computes, from both ports' L1SS capabilities (refused unless both have L1 PM substates and L1.2,
 *     and no L1.2 enable is set): root port Control 2, endpoint Control 2 = the larger T_POWER_ON; root port Control 1
 *     bits 15:8 = the larger Common_Mode_Restore_Time; root port then endpoint Control 1 bits 31:16 = LTR_L1.2_THRESHOLD.
 *     No enable bit, no ASPM: the link behaves as before. =2 also sets DevCtl2 LTR Mechanism Enable (bit 10), root port
 *     then endpoint, when both DevCap2 say LTR supported (not in a kit yet). All put back as found after bus master off.
 *   icepcie_rddm=1 (kit 23e5d, implies diag; NEW KIND of DMA: the device writes a RAM dump into our memory): when the
 *     watch sees RDDM, the receive vector table of mhi_rddm_prepare: 9 x 512 KB (ath12k's rddm_size 0x420000 fits) in the
 *     BHIe arena's slots 0-8 (the image the SBL already took), the table in slot 15; RXVECADDR_HIGH +0x64, LOW +0x60,
 *     RXVECSIZE +0x68 = 144, RXVECDB +0x70 bits 29:0 = a nonzero sequence; RXVECSTATUS +0x78 polled 5 s (2 = done);
 *     then bytes per segment, the first 64 B, and every printable string of 12+ characters with a crash keyword that is
 *     NOT in amss.bin (a run-time message) - at most 64 checked, 40 logged. Linux programs the table before power-up;
 *     here it comes after the crash so the run up to RDDM stays 23e5's (a device that ignores a late doorbell shows no
 *     status: then a third arena is needed for Linux's timing).
 */
/*
 * ---- 23e6 (1 Nov, after 23e5 / 23e5f / 23e5d) -----------------------------------------------------------------------
 * 23e5f (L1SS threshold 65536 ns, CM restore 70 us, T_POWER_ON 0) still went AMSS -> RDDM at +16 ms. 23e5d's upload ran
 * (RXVECSTATUS ERROR after ~148 ms with 9 x 512 KB: the dump is bigger; 3.55 MB with data) and showed the RDDM table
 * header (version 1, header 0x308 = 12 entries of 64 B: base, phys, size, description[20], file name[20]; entry 0
 * "Q6-SFR" / "Q6-SFR.bin", 80 B at Q6 0x015748d8, at dump +0x308) and the SFR text "...t: wdog or kernel error
 * suspected." plus "QURT_fatalNotif": QuRT's own fatal path (a kernel exception or a watchdog), not an err_fatal with a
 * file:line. The bytes were not kept. Fedora on this tablet (lspci, the Wi-Fi working) has, on BOTH ends: DevCtl2 LTR+,
 * L1SubCtl1 L1.2/L1.1 PCI-PM and ASPM enables +, LTR1.2_Threshold 156672 ns (Linux's encode_l12_threshold rounds UP:
 * scale 2, value 153), L1SubCtl2 T_PwrOn 80 us (scale 1, value 8), root port T_CommonMode 70 us, LnkCtl CommClk+; the
 * endpoint's LTR max snoop / no-snoop stay 0 ns (Linux writes none on this platform). 23e5f's truncating encoder and the
 * caps' T_POWER_ON 0 gave a different state; LTR enable was never set.
 *   icepcie_l1ss=3 (kit 23e6, the top fix): Linux's state of the link at ath12k's power-up, in Linux's order (probe.c /
 *     aspm.c pci_configure_ltr at device add, then aspm_calc_l12_info), each write logged with its read-back:
 *     root port DevCtl2 |= LTR enable (bit 10), endpoint DevCtl2 |= bit 10; root port L1SS Control 2 = endpoint L1SS
 *     Control 2 = 0x41 (T_POWER_ON 80 us); root port L1SS Control 1 = CM restore 70 us + threshold 0x40990000 (156672
 *     ns); endpoint L1SS Control 1 = threshold 0x40990000. No enable bit, no ASPM.
 *   icepcie_l1ss=4 (kit 23e6e): 3 + the four L1SS enable bits (Control 1 bits 3:0) root port then endpoint, as Linux's
 *     pcie_config_aspm_l1ss. LnkCtl ASPM stays 0 (ath12k_pci_aspm_disable keeps it off during the download), so no L1
 *     substate is entered.
 *   icepcie_l1ss=5 (kit 23e6c): 4 + Common Clock Configuration (LnkCtl bit 6, endpoint then root port) and a link
 *     retrain (root port LnkCtl bit 5), as pcie_aspm_configure_common_clock; up to 1 s for Link Training to clear and
 *     DLLLA; the link is refused (no BHI) if it does not come back. NEW KIND of action: a link retrain.
 *   Undo (all): after bus master off, each register written as found (LnkCtl without a retrain: the power-off follows).
 *   icepcie_rddm=2 (kits 23e6d / 23e6 / 23e6e / 23e6c): 23e5d's late upload with 15 x 512 KB (ath12k's wcn7860
 *     rddm_size 0x780000), the table in slot 15; then the dump is SAVED: zlib (deflate, level 1) of a 4 KB header +
 *     the 15 segments into a contiguous 4 MB buffer, handed to the loader as its "recording" in the pipeline-cache pack
 *     format ("SHEXP001", u32 stream bytes, u32 packed bytes, zlib) - the loader writes it into xnulog.bin's second half
 *     (tools/iceland/xnulog.py export) and the kit's capture already fetches xnulog.bin. A pack that does not fit is
 *     truncated (a partial zlib stream still inflates). Also logged: the RDDM table, small regions (the SFR) in hex /
 *     text, and +/-128 B around crash keywords. UNIT DATA: the dump may hold MAC / calibration: private logs only.
 *   icepcie_rddm=3 (kit 23e6r): as 2, but the receive table (RXVECADDR / RXVECSIZE / RXVECDB) is written right after
 *     BHIe XFER_COMPL, before the AMSS starts - Linux's mhi_rddm_prepare timing (its POR values are junk: 23e5's
 *     7f7dfce6_67ffdeb5); at RDDM the device's own upload is awaited 1 s, then 23e5d's late doorbell.
 *   icepcie_watch=60 (the fix kits): the watch after mission mode runs 60 s of wall time (mach_absolute_time), logs
 *     EXECENV / MHI state / SYS_ERR changes and every QRTR packet with "+N ms", and ends with one "23e6 STABILITY" line.
 */
/*
 * ---- 23e7 (1 Nov, after 23e6*: LTR / L1SS / enables / common clock + retrain changed nothing; the crash is ~29 ms of
 * wall time after AMSS in every run - the earlier "+16 ms" were 1 ms loop steps) -------------------------------------
 * 23e6d's upload completed (XFER_COMPL, 15 segments) and the pack was made, but the kits carried the default loader
 * (loader-iceland.efi fd88d1cc, 31 Oct), which has no esp_export_write: the export went nowhere. 23e7's kits take
 * loader-iceland-20pc.efi (f430b818, the GPU agent's export loader, 20pc1 read back 3.87 MB). The table walk now also
 * shows the SYS_ERR pointer's 1 KB (Q6 0x0140855c: Q6-SRAM). 23e6r: the RX table written at BHIe XFER_COMPL sent the SBL
 * into RDDM before the AMSS (do not use icepcie_rddm=3). The fix candidate (icewifi_hpm=1, 23e2j's mode votes) and the
 * x1 cap (icepcie_x1=1, 23e2m) are existing code; only the kits' args are new.
 */
#define E5_RDDM_SEGS    9u
#define E6_RDDM_SEGS    15u             /* ath12k wcn7860 hw2.0 rddm_size 0x780000 = 15 x 512 KB */
#define E5_RDDM_TAB     (15u * E3_SEG)
#define E6_PACK_MAX     ((4u << 20) - 0x10000u)  /* xnulog.bin's second half less the loader's header block, with margin */
#define E6_ZHEAP        (1u << 20)      /* deflate's state (level 1, 15-bit window, memLevel 8: ~270 KB) */

static const uint8_t *e5_fw;
static uint64_t e5_fwsize;
static uint32_t e5_l1_ep, e5_l1_rp, e5_exp_ep, e5_exp_rp, e5_found[6];
static bool e5_l1_set, e5_ltr_set, e5_rddm_done;
static uint32_t e6_lnk_ep, e6_lnk_rp, e6_rxseq, e6_segs = E5_RDDM_SEGS;
static bool e6_ccc_set, e6_early;
static vm_offset_t e6_pack, e6_zheap;
static vm_size_t e6_packsz, e6_zused;
static uint64_t e7_errptr;              /* 23e7: the SYS_ERR event's pointer field (0x0140855c in every run so far) */
static uint32_t e5_lrx = ~0u, e5_lbs = ~0u;

/* standard capability id in a config space mapping (0 = none) */
static uint32_t
e5_cap(vm_offset_t base, uint32_t id)
{
	uint32_t p = io_rd(base, 0x34) & 0xfc;

	for (int i = 0; p >= 0x40 && i < 48; i++) {
		uint32_t h = io_rd(base, p);
		if ((h & 0xff) == id) {
			return p;
		}
		p = (h >> 8) & 0xfc;
	}
	return 0;
}

/* extended capability id (0x100 on) */
static uint32_t
e5_extcap(vm_offset_t base, uint32_t id)
{
	uint32_t x = 0x100;

	for (int i = 0; x >= 0x100 && x < 0x1000 && i < 64; i++) {
		uint32_t h = io_rd(base, x);
		if (h == 0 || h == 0xffffffffu) {
			return 0;
		}
		if ((h & 0xffff) == id) {
			return x;
		}
		x = (h >> 20) & 0xffc;
	}
	return 0;
}

/*
 * ---- 34ux1 (icepcie_ux1=1; kit 34ux1 = 23e7's args + icepcie_ux1=1): a READ-ONLY census of the AMSS window -----------
 * 23e7 (the bucks' HPM mode votes) still went AMSS -> RDDM ~29 ms after mission mode, same SFR ("wdog or kernel error
 * suspected", QURT fatal); 23e7x's x1 cap did not train. UniXNU-sheng's WCN7850 bring-up differs from ours in the rail
 * votes (mode + VOLTAGE + enable), a PMIC sleep-clock pin, and the image it keeps for the firmware's demand pager. From the
 * BHIe doorbell until 200 ms after the first EXECENV AMSS (or after RDDM / SYS_ERR if no AMSS), every 2 ms of wall time,
 * change-only lines of:
 *  (a) the four shared WCN bucks through the 23f1b observer path (the arbiter's EE 0 observer channel of the peripheral's
 *      APID: CMD = EXT_READL, STATUS polled, RDATA0/1 - an SPMI bus READ; the votes themselves go through RPMh):
 *      S1J_E1 / S2J_E1 = pmh0104 (SID 9, bus 1) SMPS1 / SMPS2, S7F_E0 / S8F_E0 = pmh0110 (SID 5, bus 0) SMPS7 / SMPS8, at
 *      the classic SMPS control address 0x1400 + 0x300 (n - 1) (Linux qcom_spmi-regulator's tables). Read only if the
 *      arbiter's channel map has an APID for that PPID and its TYPE (0x04) is a buck (0x03 / 0x1c / 0x22), else skipped
 *      (the PPIDs the map has for SIDs 9 / 5 / 0 are listed once - arbiter MMIO, no bus traffic - for the next kit).
 *      Registers: STATUS1-4 0x08-0x0b, RT_STS 0x10, 0x40-0x46 (VOLTAGE LSB/MSB = mV on FTSMPS426 and later, MODE 0x45,
 *      ENABLE 0x46).
 *  (b) the sleep-clock pin. The DT names none for the WCN7860 PMU (its pinctrl: wlan-en = TLMM gpio16, bt-default =
 *      pmh0104 gpio5; its clock: rpmhcc RF_CLK1 = the XO) and pmk8850 gpio@b800 configures only gpio1 / gpio2 (camera
 *      MCLKs). The candidate is pmk8850 GPIO3 (0xba00: SID 0, bus 0) as SM8550 QRD's pmk8550_sleep_clk (gpio3, func1)
 *      and UniXNU's (0x42 = 5, 0x41 = 0, 0x44 = 2, 0x40 = 1, 0x46 = 0x80): STATUS1, RT_STS (bit 0 = the pin level, not
 *      compared), MODE_CTL..EN_CTL 0x40-0x46. "32 kHz out" = EN_CTL bit 7, mode output, DIG_OUT_SOURCE func1 (2); the
 *      level sampled 16 times at the start and counted at every sample.
 *  (c) the BHIe image in host memory (the 8 MB arena, Normal NC): per sample one 64-bit word per 4 KB page (a rotating
 *      slot) and a rolling 64 KB window compared with amss.bin, the vector table and bank 9's level-3 tables for the
 *      arena (e3_tables: an unmap would show there) checksummed; a full per-segment checksum of the file at the doorbell
 *      and of the arena at the first RDDM / SYS_ERR and at the end.
 *  (d) PCIe: the root port's LnkSta and AER (uncorrectable / correctable / root error status) through DBI; the endpoint's
 *      DevSta, LnkSta and AER only while the root port reads DLLLA (config reads over the live link, as 23e5's).
 * No new writes. The RDDM upload (icepcie_rddm=2) waits for the window's end (~170 ms; the device holds RDDM until read).
 */
#define U1_NP           5
#define U1_LINES        400u
static bool u1_crash, u1_atcrash;
static uint64_t u1_t0;
static int64_t u1_amss_us = -1, u1_crash_us = -1, u1_last_us = -1000000, u1_gap_us;
static vm_offset_t u1_bar, u1_cb;
static uint32_t u1_bhi, u1_nseg, u1_n, u1_lines, u1_supp, u1_roll, u1_pass, u1_bad, u1_lbad, u1_badoff = ~0u;
static uint32_t u1_rexp, u1_raer, u1_eexp, u1_eaer, u1_g1, u1_gn;
static const uint8_t *u1_img;
static uint64_t u1_len, u1_vsum0, u1_tsum0;
static char u1_prev[640];
static struct {
	const char *name;
	uint16_t ppid;
	uint8_t bus;
	bool gpio;
	int apid;
	int errs;
	bool ok;
	vm_offset_t obs;
	uint8_t v[12];          /* 0x08-0x0b, 0x10, 0x40-0x46 */
} u1_p[U1_NP] = {
	{ "S1J", 0x914, 1, false, -1, 0, false, 0, { 0 } }, { "S2J", 0x917, 1, false, -1, 0, false, 0, { 0 } },
	{ "S7F", 0x526, 0, false, -1, 0, false, 0, { 0 } }, { "S8F", 0x529, 0, false, -1, 0, false, 0, { 0 } },
	{ "G3", 0x0ba, 0, true, -1, 0, false, 0, { 0 } },
};

static int64_t
u1_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time() - u1_t0, &ns);
	return (int64_t)(ns / 1000);
}

/* one observer read of n (1-8) bytes at the peripheral's addr; 0 = done */
static int
u1_rd(vm_offset_t obs, uint8_t addr, uint32_t n, uint8_t *out)
{
	uint32_t st = 0, d0, d1;

	*(volatile uint32_t *)(obs + 0x0) = 1u << 27 | (uint32_t)addr << 4 | (n - 1);
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int t = 0; t < 250; t++) {
		st = io_rd(obs, 0x8);
		if (st & 1) {
			break;
		}
		delay(1);
	}
	if (st != 1) {
		return -1;
	}
	d0 = io_rd(obs, 0x18);
	d1 = n > 4 ? io_rd(obs, 0x1c) : 0;
	for (uint32_t i = 0; i < n; i++) {
		out[i] = (uint8_t)((i < 4 ? d0 >> (8 * i) : d1 >> (8 * (i - 4))) & 0xff);
	}
	return 0;
}

static bool
u1_read_p(int k)
{
	uint8_t *v = u1_p[k].v;

	if (!u1_p[k].ok) {
		return false;
	}
	if (u1_rd(u1_p[k].obs, 0x08, 4, v) != 0 || u1_rd(u1_p[k].obs, 0x10, 1, v + 4) != 0 ||
	    u1_rd(u1_p[k].obs, 0x40, 7, v + 5) != 0) {
		if (++u1_p[k].errs >= 8) {
			u1_p[k].ok = false;
			say("icepcie: 34ux1 %s: 8 observer reads not done: no more reads of it\n", u1_p[k].name);
		}
		return false;
	}
	return true;
}

static uint64_t
u1_sum(const volatile uint8_t *p, uint64_t n)
{
	uint64_t h = 0xcbf29ce484222325ull, w, i = 0;

	for (; i + 8 <= n; i += 8) {
		memcpy(&w, (const void *)(uintptr_t)(p + i), 8);
		h = (h ^ w) * 0x100000001b3ull;
	}
	for (; i < n; i++) {
		h = (h ^ p[i]) * 0x100000001b3ull;
	}
	return h ^ (h >> 32);
}

/* full per-segment checksums: the file's (arena = false) or the arena's against the file's */
static void
u1_full(const char *when, bool arena)
{
	char b[300];
	int o = 0;
	uint32_t diff = 0;

	for (uint32_t i = 0; i < u1_nseg && o < (int)sizeof(b) - 12; i++) {
		uint64_t n = u1_len - (uint64_t)i * E3_SEG < E3_SEG ? u1_len - (uint64_t)i * E3_SEG : E3_SEG;
		uint32_t f = (uint32_t)u1_sum(u1_img + (uint64_t)i * E3_SEG, n), a = f;
		if (arena) {
			a = (uint32_t)u1_sum((const volatile uint8_t *)(e3_va + (vm_offset_t)i * E3_SEG), n);
			if (a != f) {
				diff |= 1u << i;
			}
		}
		o += snprintf(b + o, sizeof(b) - (size_t)o, " %08x", a);
	}
	say("icepcie: 34ux1 %s: %s per-segment checksums (%u x 512 KB):%s%s; vector table %s, bank 9 level-3 tables %s\n",
	    when, arena ? "ARENA" : "file", u1_nseg, b, arena ? (diff ? " - DIFFER from the file in mask" : " = the file's") : "",
	    u1_sum((const volatile uint8_t *)(e3_va + (vm_offset_t)u1_nseg * E3_SEG), u1_nseg * 16) == u1_vsum0 ? "as at the doorbell" :
	    "CHANGED", e3_tables == 0 ? "not mapped" : u1_sum((const volatile uint8_t *)e3_tables, PAGE_SIZE) == u1_tsum0 ?
	    "as at the doorbell" : "CHANGED");
	if (diff) {
		say("icepcie: 34ux1 %s: segment mask %05x differs\n", when, diff);
	}
}

/*
 * scan45: 34ux1's SPMI part (arbiter map, the four bucks' and G3's observer channels, the G3 sleep-clock read) on its
 * own, done once: 34ux2 (icewifi_uv=1) runs it before its rail votes for their readback; u1_start runs it otherwise.
 */
static bool u1_spmi_up;

static void
u1_spmi(void)
{
	vm_offset_t core, map, own0, own1;
	uint32_t b1 = 0, n1 = 0, lvl = 0;
	static const uint8_t sids[3] = { 9, 5, 0 };

	if (u1_spmi_up) {
		return;
	}
	u1_spmi_up = true;
	core = ml_io_map_unmappable(0x0c400000u, 0x3000, VM_WIMG_IO);
	map = ml_io_map_unmappable(0x0c403000u, 0x8000, VM_WIMG_IO);
	own0 = ml_io_map_unmappable(0x0c42a000u, 0x8000, VM_WIMG_IO);
	own1 = ml_io_map_unmappable(0x0c43b000u, 0x8000, VM_WIMG_IO);
	if (core != 0 && map != 0) {
		b1 = io_rd(core, 0x4) & 0x1fff;
		n1 = io_rd(core, 0x8) & 0x1fff;
	}
	if (core == 0 || map == 0 || own0 == 0 || own1 == 0 || b1 == 0 || b1 + n1 > 0x2000) {
		say("icepcie: 34ux1 SPMI: arbiter not mapped / FEATURES not usable (bus 1 = %u + %u): no PMIC reads\n", b1, n1);
	} else {
		/* the PPIDs the channel map has for SIDs 9 (bus 1), 5 and 0 (bus 0): arbiter MMIO only */
		for (int s = 0; s < 3; s++) {
			char l[420];
			int o = 0, cnt = 0, last = -1;
			uint32_t lo = sids[s] == 9 ? b1 : 0, hi = sids[s] == 9 ? b1 + n1 : b1;
			l[0] = 0;
			for (uint32_t n = lo; n < hi && o < (int)sizeof(l) - 4; n++) {
				uint32_t v = io_rd(map, 4 * n);
				if (v == 0 || ((v >> 8) & 0xf) != sids[s] || (int)(v & 0xff) == last) {
					continue;
				}
				last = (int)(v & 0xff);
				o += snprintf(l + o, sizeof(l) - (size_t)o, " %02x", v & 0xff);
				cnt++;
			}
			say("icepcie: 34ux1 SPMI map SID %u (bus %u): %d peripherals:%s\n", sids[s], sids[s] == 9 ? 1 : 0, cnt, l);
		}
		for (int k = 0; k < U1_NP; k++) {
			uint32_t lo = u1_p[k].bus ? b1 : 0, hi = u1_p[k].bus ? b1 + n1 : b1, w = 0, ob;
			uint8_t id[2] = { 0, 0 };
			for (uint32_t n = lo; n < hi; n++) {
				uint32_t v = io_rd(map, 4 * n);
				/* _pmic_arb_read_apid_map: the first mapping, overridden by the IRQ owner's (bit 31) */
				if (v != 0 && (v & 0xfff) == u1_p[k].ppid && (u1_p[k].apid < 0 || (v >> 31))) {
					u1_p[k].apid = (int)n;
				}
			}
			if (u1_p[k].apid < 0) {
				say("icepcie: 34ux1 %s PPID %#05x: NO APID in the channel map - not readable from the apps, skipped\n",
				    u1_p[k].name, u1_p[k].ppid);
				continue;
			}
			w = u1_p[k].bus ? io_rd(own1, 4 * ((uint32_t)u1_p[k].apid - b1)) : io_rd(own0, 4 * (uint32_t)u1_p[k].apid);
			ob = 0x0c4c0000u + 0x20u * (uint32_t)u1_p[k].apid;
			u1_p[k].obs = ml_io_map_unmappable(ob & ~0xfffu, PAGE_SIZE, VM_WIMG_IO);
			if (u1_p[k].obs == 0) {
				continue;
			}
			u1_p[k].obs += ob & 0xfffu;
			if (u1_rd(u1_p[k].obs, 0x04, 2, id) != 0) {
				say("icepcie: 34ux1 %s PPID %#05x APID %d (owner EE %u): the identity read was not done: skipped\n",
				    u1_p[k].name, u1_p[k].ppid, u1_p[k].apid, w & 7);
				continue;
			}
			u1_p[k].ok = u1_p[k].gpio ? id[0] == 0x10 : (id[0] == 0x03 || id[0] == 0x1c || id[0] == 0x22);
			say("icepcie: 34ux1 %s PPID %#05x (addr %#x) APID %d owner EE %u: TYPE %02x SUBTYPE %02x -> %s\n", u1_p[k].name,
			    u1_p[k].ppid, (u1_p[k].ppid & 0xff) << 8, u1_p[k].apid, w & 7, id[0], id[1], u1_p[k].ok ? (u1_p[k].gpio ?
			    "a GPIO: read every sample" : "a buck: read every sample") : "NOT the expected type: no further reads");
		}
		if (u1_read_p(4)) {
			const uint8_t *g = u1_p[4].v;
			uint32_t mode = g[5] & 3, src = g[9] & 0xf;
			uint8_t lv[1];
			for (int i = 0; i < 16; i++) {
				if (u1_rd(u1_p[4].obs, 0x10, 1, lv) == 0) {
					lvl = lvl << 1 | (lv[0] & 1);
				}
			}
			say("icepcie: 34ux1 G3 (pmk8850 GPIO3, the sleep-clock candidate): STATUS1 %02x RT_STS %02x MODE_CTL %02x (%s) "
			    "DIG_VIN %02x DIG_PULL %02x DIG_IN %02x DIG_OUT_SRC %02x (source %u = %s%s) DIG_OUT %02x EN_CTL %02x; level x16 "
			    "%04x -> 32 kHz sleep-clock OUTPUT %s\n", g[0], g[4], g[5], mode == 0 ? "input" : mode == 1 ? "output" : mode == 2 ?
			    "in+out" : "analog", g[6], g[7], g[8], g[9], src, src == 0 ? "normal" : src == 1 ? "paired" : src == 2 ? "func1" :
			    src == 3 ? "func2" : "other", (g[9] >> 7) ? ", inverted" : "", g[10], g[11], lvl & 0xffff, (g[11] >> 7) &&
			    (mode == 1 || mode == 2) && src == 2 ? ((lvl & 0xffff) != 0 && (lvl & 0xffff) != 0xffff ? "ON (func1, toggling)" :
			    "SET UP (func1) but the level did not toggle in 16 reads") : "NOT set up");
		}
	}
}

static void
u1_start(vm_offset_t bar, uint32_t bhi, vm_offset_t cb, const uint8_t *img, uint64_t len, uint32_t nseg)
{
	u1_bar = bar;
	u1_bhi = bhi;
	u1_cb = cb;
	u1_img = img;
	u1_len = len;
	u1_nseg = nseg;
	u1_spmi();
	if (e2_dbi != 0) {
		u1_rexp = e5_cap(e2_dbi, 0x10);
		u1_raer = e5_extcap(e2_dbi, 0x0001);
	}
	if (e2_cfg != 0) {
		u1_eexp = e5_cap(e2_cfg, 0x10);
		u1_eaer = e5_extcap(e2_cfg, 0x0001);
	}
	u1_vsum0 = u1_sum((const volatile uint8_t *)(e3_va + (vm_offset_t)nseg * E3_SEG), nseg * 16);
	u1_tsum0 = e3_tables ? u1_sum((const volatile uint8_t *)e3_tables, PAGE_SIZE) : 0;
	say("icepcie: 34ux1 PCIe: root port express %#x AER %#x, endpoint express %#x AER %#x; image %llu B in %u segments\n",
	    u1_rexp, u1_raer, u1_eexp, u1_eaer, len, nseg);
	u1_full("at the doorbell", false);
	u1_prev[0] = 0;
	u1_live = true;
	u1_t0 = mach_absolute_time();
}

static void
u1_image(void)
{
	uint64_t pages = (u1_len + 0xfff) >> 12, slot = (uint64_t)((u1_n * 67u) % 512u) * 8, a, f, n;

	for (uint64_t p = 0; p < pages; p++) {
		uint64_t o = (p << 12) + slot;
		if (o + 8 > u1_len) {
			continue;
		}
		memcpy(&a, (const void *)(e3_va + (vm_offset_t)o), 8);
		memcpy(&f, u1_img + o, 8);
		if (a != f) {
			u1_bad |= 1u << (o / E3_SEG);
			if (u1_badoff == ~0u) {
				u1_badoff = (uint32_t)o;
			}
		}
	}
	n = u1_len - u1_roll < 0x10000 ? u1_len - u1_roll : 0x10000;
	if (memcmp((const void *)(e3_va + (vm_offset_t)u1_roll), u1_img + u1_roll, (size_t)n) != 0) {
		for (uint64_t i = 0; i < n; i++) {
			if (*(volatile uint8_t *)(e3_va + (vm_offset_t)(u1_roll + i)) != u1_img[u1_roll + i]) {
				u1_bad |= 1u << ((u1_roll + i) / E3_SEG);
				if (u1_badoff == ~0u || u1_roll + i < u1_badoff) {
					u1_badoff = (uint32_t)(u1_roll + i);
				}
				break;
			}
		}
	}
	u1_roll += (uint32_t)n;
	if (u1_roll >= u1_len) {
		u1_roll = 0;
		u1_pass++;
		if (u1_pass == 1 || u1_bad != u1_lbad) {
			say("icepcie: 34ux1 +%lld ms: rolling compare pass %u of the whole image: %s (mask %05x, first differing byte "
			    "%#x)\n", u1_us() / 1000, u1_pass, u1_bad ? "DIFFERS from amss.bin" : "equal to amss.bin", u1_bad, u1_badoff);
			u1_lbad = u1_bad;
		}
	}
}

/*
 * scan52: the census ends silently at the first crash sample; its END line waits until after the RDDM upload
 * (pcie_e4_watch prints it), so nothing stands between the main loop's RDDM read and the doorbell.
 */
static bool u1_endlate;

static void
u1_bail(void)
{
	if (!u1_crash) {
		u1_crash = true;
		u1_crash_us = u1_us();
	}
	u1_atcrash = true;
	u1_live = false;
	u1_endlate = true;
}

/* two MHI register reads: RDDM (EXECENV 3) or SYS_ERR now */
static bool
u1_crashed_now(void)
{
	uint32_t ee = io_rd(u1_bar, u1_bhi + 0x28), ms = io_rd(u1_bar, 0x48);

	return ee == 3 || (ms != 0xffffffffu && (((ms >> 2) & 1) || ((ms >> 8) & 0xff) == 0xff));
}

static void
u1_tick(void)
{
	int64_t now = u1_us(), rel;
	uint32_t ee, ms, rl = 0, ru = 0, rc = 0, rs = 0, el = 0, ed = 0, eu = 0, ec = 0;
	bool force = false, crash;
	char cur[640], rb[24];
	int o = 0;

	if (now - u1_last_us < 2000) {
		return;
	}
	if (u1_n > 0 && now - u1_last_us > u1_gap_us) {
		u1_gap_us = now - u1_last_us;
	}
	u1_last_us = now;
	ee = io_rd(u1_bar, u1_bhi + 0x28);
	ms = io_rd(u1_bar, 0x48);
	if (ee == 2 && u1_amss_us < 0) {
		u1_amss_us = now;
		force = true;
	}
	crash = ee == 3 || (ms != 0xffffffffu && (((ms >> 2) & 1) || ((ms >> 8) & 0xff) == 0xff));
	if (crash && !u1_crash) {
		u1_crash = true;
		u1_crash_us = now;
		force = true;
	}
	if (crash) {
		/*
		 * scan52 (34ux1d): at the first crash sample NOTHING more in the tick - no SPMI / PCIe / image reads and no log line
		 * (the END line is printed after the RDDM upload). In 34ux1c the main loop already read EXECENV 3 at +19 ms, then
		 * this tick took ~7 ms (reads + a console line) before the RDDM branch; by then the device had posted ERRCODE 0x3086
		 * + RXVECSTATUS ffff0000 and ignored the doorbells. 23e7 (no census) rang ~1 ms after RDDM with ERRCODE still 0.
		 */
		u1_bail();
		return;
	}
	if (u1_n == 0) {
		force = true;
	}
	for (int k = 0; k < U1_NP; k++) {
		const uint8_t *v = u1_p[k].v;
		if (!u1_p[k].ok) {
			o += snprintf(cur + o, sizeof(cur) - (size_t)o, "%s - ", u1_p[k].name);
			continue;
		}
		if (!u1_read_p(k)) {
			o += snprintf(cur + o, sizeof(cur) - (size_t)o, "%s rd! ", u1_p[k].name);
			continue;
		}
		if (u1_p[k].gpio) {
			u1_gn++;
			u1_g1 += v[4] & 1;
			o += snprintf(cur + o, sizeof(cur) - (size_t)o, "G3 s%02x m%02x v%02x p%02x i%02x o%02x d%02x e%02x | ",
			    v[0] & 0xfe, v[5], v[6], v[7], v[8], v[9], v[10], v[11]);
		} else {
			o += snprintf(cur + o, sizeof(cur) - (size_t)o, "%s %02x%02x%02x%02x/%02x %umV m%02x e%02x [%02x%02x%02x] ",
			    u1_p[k].name, v[0], v[1], v[2], v[3], v[4], (uint32_t)v[6] << 8 | v[5], v[10], v[11], v[7], v[8], v[9]);
		}
	}
	if (e2_dbi != 0 && u1_rexp != 0) {
		rl = io_rd(e2_dbi, u1_rexp + 0x10) >> 16;
	}
	if (e2_dbi != 0 && u1_raer != 0) {
		ru = io_rd(e2_dbi, u1_raer + 0x4);
		rc = io_rd(e2_dbi, u1_raer + 0x10);
		rs = io_rd(e2_dbi, u1_raer + 0x30);
	}
	if ((rl >> 13) & 1) {
		/* the endpoint only over a live link (DLLLA) */
		if (u1_eexp != 0) {
			ed = io_rd(e2_cfg, u1_eexp + 0x8) >> 16;
			el = io_rd(e2_cfg, u1_eexp + 0x10) >> 16;
		}
		if (u1_eaer != 0) {
			eu = io_rd(e2_cfg, u1_eaer + 0x4);
			ec = io_rd(e2_cfg, u1_eaer + 0x10);
		}
		o += snprintf(cur + o, sizeof(cur) - (size_t)o, "rp %04x u%08x c%08x r%08x ep %04x ds%04x u%08x c%08x | ", rl, ru, rc,
		    rs, el, ed, eu, ec);
	} else {
		o += snprintf(cur + o, sizeof(cur) - (size_t)o, "rp %04x u%08x c%08x r%08x ep - (no DLLLA) | ", rl, ru, rc, rs);
	}
	if (u1_crashed_now()) {
		/* scan52: a crash during this tick's reads - no image compare and no line: the RDDM branch comes first */
		u1_bail();
		return;
	}
	if (e3_va != 0) {
		u1_image();
		o += snprintf(cur + o, sizeof(cur) - (size_t)o, "img %s%05x vec %s tab %s", u1_bad ? "BAD " : "ok ", u1_bad,
		    u1_sum((const volatile uint8_t *)(e3_va + (vm_offset_t)u1_nseg * E3_SEG), u1_nseg * 16) == u1_vsum0 ? "ok" : "CHANGED",
		    e3_tables == 0 ? "-" : u1_sum((const volatile uint8_t *)e3_tables, PAGE_SIZE) == u1_tsum0 ? "ok" : "CHANGED");
	}
	(void)o;
	u1_n++;
	if (force || strcmp(cur, u1_prev) != 0) {
		if (u1_amss_us < 0) {
			snprintf(rb, sizeof(rb), "pre-AMSS");
		} else {
			rel = (now - u1_amss_us) / 1000;
			snprintf(rb, sizeof(rb), "A+%lld", rel);
		}
		if (u1_lines < U1_LINES) {
			u1_lines++;
			say("icepcie: 34ux1 +%lld.%lld ms %s EE%u %s: %s\n", now / 1000, (now / 100) % 10, rb, ee, e3_state(ms), cur);
		} else {
			u1_supp++;
		}
		strlcpy(u1_prev, cur, sizeof(u1_prev));
	}
	if ((u1_amss_us >= 0 && now > u1_amss_us + 200000) || (u1_amss_us < 0 && u1_crash_us >= 0 && now > u1_crash_us + 200000) ||
	    now > 30000000) {
		u1_finish(u1_amss_us >= 0 ? "200 ms after AMSS" : u1_crash_us >= 0 ? "200 ms after the crash (no AMSS)" : "30 s");
	}
}

static void
u1_finish(const char *why)
{
	int64_t now = u1_us();

	if (!u1_live && !u1_endlate) {
		return;
	}
	u1_live = false;
	u1_endlate = false;
	if (e3_va != 0 && !e5_rddm_done && !u1_atcrash) {
		u1_full("at the end", true);
	}
	say("icepcie: 34ux1 END (%s) at +%lld ms: %u samples, largest gap %lld us, %u lines (%u suppressed); AMSS at %s%lld ms, "
	    "crash at %s%lld ms; G3 level 1 in %u of %u samples; image %s (mask %05x, first differing byte %#x, %u full rolling "
	    "passes); SPMI read errors S1J %d S2J %d S7F %d S8F %d G3 %d\n", why, now / 1000, u1_n, u1_gap_us, u1_lines, u1_supp,
	    u1_amss_us >= 0 ? "+" : "never ", u1_amss_us >= 0 ? u1_amss_us / 1000 : 0, u1_crash_us >= 0 ? "+" : "never ",
	    u1_crash_us >= 0 ? u1_crash_us / 1000 : 0, u1_g1, u1_gn, u1_bad ? "DIFFERED from amss.bin" : "equal to amss.bin at every "
	    "sample", u1_bad, u1_badoff, u1_pass, u1_p[0].errs, u1_p[1].errs, u1_p[2].errs, u1_p[3].errs, u1_p[4].errs);
}

/* LTR_L1.2_THRESHOLD of a Control 1 word in ns (scale 0-5: 1, 32, 1024, 32768, 1048576, 33554432 ns; else invalid) */
static uint64_t
e5_thr_ns(uint32_t ctl1)
{
	uint32_t v = (ctl1 >> 16) & 0x3ff, s = (ctl1 >> 29) & 7;

	return s > 5 ? 0 : (uint64_t)v << (5 * s);
}

/* a T_POWER_ON (scale 2 bits, value 5 bits) in us; 0 = reserved scale */
static uint32_t
e5_pwron_us(uint32_t scale, uint32_t value)
{
	static const uint32_t mul[4] = { 2, 10, 100, 0 };

	return mul[scale & 3] * value;
}

static void
e5_portdiag(const char *when, const char *who, vm_offset_t base)
{
	uint32_t exp = e5_cap(base, 0x10), l1 = e5_extcap(base, 0x1e), ltr = e5_extcap(base, 0x18);
	uint32_t lc = exp ? io_rd(base, exp + 0x10) & 0xffff : 0, dc2 = exp ? io_rd(base, exp + 0x24) : 0;
	uint32_t dctl2 = exp ? io_rd(base, exp + 0x28) & 0xffff : 0;
	uint32_t cap = l1 ? io_rd(base, l1 + 4) : 0, c1 = l1 ? io_rd(base, l1 + 8) : 0, c2 = l1 ? io_rd(base, l1 + 0xc) : 0;
	uint32_t lat = ltr ? io_rd(base, ltr + 4) : 0;

	say("icepcie: 23e5 %s %s: LnkCtl %04x (ASPM %u) DevCap2 %08x (LTR supported %u) DevCtl2 %04x (LTR enable %u); L1SS %s%#x "
	    "cap %08x (PCI-PM L1.2 %u L1.1 %u ASPM L1.2 %u L1.1 %u, CM restore %u us, T_POWER_ON %u us) ctl1 %08x (enables %x, CM "
	    "restore %u us, LTR_L1.2_THRESHOLD %llu ns%s) ctl2 %08x (T_POWER_ON %u us); LTR cap %s%#x max snoop %04x no-snoop %04x\n",
	    when, who, lc, lc & 3, dc2, (dc2 >> 11) & 1, dctl2, (dctl2 >> 10) & 1, l1 ? "at +" : "NOT FOUND ", l1, cap, cap & 1,
	    (cap >> 1) & 1, (cap >> 2) & 1, (cap >> 3) & 1, (cap >> 8) & 0xff, e5_pwron_us((cap >> 16) & 3, (cap >> 19) & 0x1f), c1,
	    c1 & 0xf, (c1 >> 8) & 0xff, e5_thr_ns(c1), e5_thr_ns(c1) == 0 ? " = ZERO: the firmware's 'Invalid LTR threshold'" : "",
	    c2, e5_pwron_us(c2 & 3, (c2 >> 3) & 0x1f), ltr ? "at +" : "NOT FOUND ", ltr, lat & 0xffff, lat >> 16);
}

static void
e5_diag_all(const char *when, vm_offset_t cfg, vm_offset_t bar, uint32_t bhi, vm_offset_t buf, vm_offset_t cb)
{
	uint32_t bhie = io_rd(bar, 0x2c), dbg = io_rd(bar, 0x30), chdb = io_rd(bar, 0x18), m = e5_cap(cfg, 0x05);
	uint32_t fsr = cb ? io_rd(cb, 0x58) : 0, f = fsr & ~0x600u;
	char fb[64];
	int n = 0;

	if (!e5_diag) {
		return;
	}
	e5_portdiag(when, "endpoint", cfg);
	if (e2_dbi != 0) {
		e5_portdiag(when, "root port", e2_dbi);
	}
	if (m != 0) {
		uint32_t ctl = io_rd(cfg, m) >> 16;
		bool is64 = (ctl >> 7) & 1, pvm = (ctl >> 8) & 1;
		uint32_t d = is64 ? 0xc : 8;
		say("icepcie: 23e5 %s endpoint MSI at +%#x: ctl %04x (enable %u, MMC %u = %u vectors capable, MME %u = %u enabled, %s, "
		    "per-vector mask %u) address %08x_%08x data %04x mask %08x pending %08x; MSI sink word %08x\n", when, m, ctl, ctl & 1,
		    (ctl >> 1) & 7, 1u << ((ctl >> 1) & 7), (ctl >> 4) & 7, 1u << ((ctl >> 4) & 7), is64 ? "64-bit" : "32-bit", pvm,
		    is64 ? io_rd(cfg, m + 8) : 0, io_rd(cfg, m + 4), io_rd(cfg, m + d) & 0xffff, pvm ? io_rd(cfg, m + d + 4) : 0,
		    pvm ? io_rd(cfg, m + d + 8) : 0, *(volatile uint32_t *)(buf + 0xf0000));
	}
	say("icepcie: 23e5 %s MHI: REGLEN %08x VER %08x CFG %08x CHDBOFF %08x ERDBOFF %08x BHIOFF %08x BHIEOFF %08x MISCOFF %08x "
	    "DEBUGOFF %08x MHICTRL %08x MHISTATUS %08x\n", when, io_rd(bar, 0x0), io_rd(bar, 0x8), io_rd(bar, 0x10), chdb,
	    io_rd(bar, 0x20), bhi, bhie, io_rd(bar, 0x24), dbg, io_rd(bar, 0x38), io_rd(bar, 0x48));
	if (bhi != 0 && bhi < 0xf00 && !(bhi & 3)) {
		say("icepcie: 23e5 %s BHI: VERSION %08x.%08x IMGADDR %08x_%08x IMGSIZE %08x IMGTXDB %08x INTVEC %08x EXECENV %08x (%s) "
		    "STATUS %08x ERRCODE %08x ERRDBG1 %08x ERRDBG2 %08x ERRDBG3 %08x SBLANTIROLLVER %08x NUMSEG %08x (SERIALNU / MSMHWID / "
		    "OEMPKHASH not read)\n", when, io_rd(bar, bhi + 4), io_rd(bar, bhi), io_rd(bar, bhi + 0xc), io_rd(bar, bhi + 8),
		    io_rd(bar, bhi + 0x10), io_rd(bar, bhi + 0x18), io_rd(bar, bhi + 0x20), io_rd(bar, bhi + 0x28),
		    e3_ee(io_rd(bar, bhi + 0x28)), io_rd(bar, bhi + 0x2c), io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x34),
		    io_rd(bar, bhi + 0x38), io_rd(bar, bhi + 0x3c), io_rd(bar, bhi + 0x44), io_rd(bar, bhi + 0x48));
	}
	if (bhie != 0 && bhie != 0xffffffffu && !(bhie & 3) && bhie + 0x80 <= 0x1000 && (chdb == 0 || bhie + 0x7c < chdb)) {
		say("icepcie: 23e5 %s BHIe: MSMSOCID %08x TXVECADDR %08x_%08x TXVECSIZE %08x TXVECDB %08x TXVECSTATUS %08x; RXVECADDR "
		    "%08x_%08x RXVECSIZE %08x RXVECDB %08x RXVECSTATUS %08x (status %u)\n", when, io_rd(bar, bhie), io_rd(bar, bhie + 0x30),
		    io_rd(bar, bhie + 0x2c), io_rd(bar, bhie + 0x34), io_rd(bar, bhie + 0x3c), io_rd(bar, bhie + 0x44),
		    io_rd(bar, bhie + 0x64), io_rd(bar, bhie + 0x60), io_rd(bar, bhie + 0x68), io_rd(bar, bhie + 0x70),
		    io_rd(bar, bhie + 0x78), io_rd(bar, bhie + 0x78) >> 30);
	}
	if (dbg >= 0x100 && dbg <= 0xfc0 && !(dbg & 3)) {
		say("icepcie: 23e5 %s MHI DEBUGOFF +%#x: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n",
		    when, dbg, io_rd(bar, dbg), io_rd(bar, dbg + 4), io_rd(bar, dbg + 8), io_rd(bar, dbg + 0xc), io_rd(bar, dbg + 0x10),
		    io_rd(bar, dbg + 0x14), io_rd(bar, dbg + 0x18), io_rd(bar, dbg + 0x1c), io_rd(bar, dbg + 0x20), io_rd(bar, dbg + 0x24),
		    io_rd(bar, dbg + 0x28), io_rd(bar, dbg + 0x2c), io_rd(bar, dbg + 0x30), io_rd(bar, dbg + 0x34), io_rd(bar, dbg + 0x38),
		    io_rd(bar, dbg + 0x3c));
	}
	for (uint32_t r = 0; r < 2; r++) {
		vm_offset_t e = buf + 0x82000 + 44 * r;
		e2a_clean(e, 44);
		say("icepcie: 23e5 %s event context %u: intmod %08x ertype %08x msivec %08x rbase %08x_%08x rlen %08x rp %08x wp %08x\n",
		    when, r, *(volatile uint32_t *)e, *(volatile uint32_t *)(e + 4), *(volatile uint32_t *)(e + 8),
		    *(volatile uint32_t *)(e + 16), *(volatile uint32_t *)(e + 12), *(volatile uint32_t *)(e + 20),
		    *(volatile uint32_t *)(e + 28), *(volatile uint32_t *)(e + 36));
	}
	if (cb != 0) {
		static const char *const nm[9] = { "", "TF ", "AFF ", "PF ", "EF ", "TLBMCF ", "TLBLKF ", "ASF ", "UUT " };
		fb[0] = 0;
		for (int b = 1; b <= 8; b++) {
			if ((f >> b) & 1) {
				for (const char *s = nm[b]; *s && n < 60; s++) {
					fb[n++] = *s;
				}
			}
		}
		if (((f >> 30) & 1) && n < 58) {
			fb[n++] = 'S';
			fb[n++] = 'S';
			fb[n++] = ' ';
		}
		if (((f >> 31) & 1) && n < 55) {
			for (const char *s = "MULTI "; *s; s++) {
				fb[n++] = *s;
			}
		}
		fb[n] = 0;
		say("icepcie: 23e5 %s smmu bank %u: SCTLR %08x FSR %08x (fault bits %08x%s%s; FORMAT %u = %s) FAR %08x_%08x FSYNR0 %08x "
		    "FSYNR1 %08x CBFRSYNRA %08x; global sCR0 %08x GFSR %08x GFAR %08x_%08x GFSYNR0 %08x GFSYNR1 %08x; SMR %u %08x S2CR "
		    "%08x\n", when, E2A_BANK, io_rd(cb, 0), fsr, f, f ? ": " : " = none", fb, (fsr >> 9) & 3, ((fsr >> 9) & 3) == 2 ?
		    "AArch64, not a fault" : ((fsr >> 9) & 3) == 1 ? "AArch32 long" : "AArch32 short", io_rd(cb, 0x64), io_rd(cb, 0x60),
		    io_rd(cb, 0x68), io_rd(cb, 0x6c), e5_gr1 ? io_rd(e5_gr1, 0x400 + 4 * E2A_BANK) : 0, e5_gr0 ? io_rd(e5_gr0, 0) : 0,
		    e5_gr0 ? io_rd(e5_gr0, 0x48) : 0, e5_gr0 ? io_rd(e5_gr0, 0x44) : 0, e5_gr0 ? io_rd(e5_gr0, 0x40) : 0,
		    e5_gr0 ? io_rd(e5_gr0, 0x50) : 0, e5_gr0 ? io_rd(e5_gr0, 0x54) : 0, E2A_SMR,
		    e5_gr0 ? io_rd(e5_gr0, 0x800 + 4 * E2A_SMR) : 0, e5_gr0 ? io_rd(e5_gr0, 0xc00 + 4 * E2A_SMR) : 0);
	}
}

#define E5W(base, who, o, val) do { *(volatile uint32_t *)((base) + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: 23e5f %s +%#x <- %08x (read back %08x)\n", who, (uint32_t)(o), (uint32_t)(val), io_rd(base, o)); } while (0)

/*
 * 23e6: icepcie_l1ss=3|4|5 - Linux's link state as Fedora shows it on this tablet (see the 23e6 block). Returns false
 * when the link did not come back from 5's retrain (the caller then skips BHI); true otherwise, also when refused.
 */
#define E6_CTL2         0x00000041u     /* T_POWER_ON 80 us: scale 1 (10 us), value 8 */
#define E6_THR          0x40990000u     /* LTR_L1.2_THRESHOLD 156672 ns: scale 2 (1024 ns), value 153 */
#define E6_CM           70u             /* the root port's Common_Mode_Restore_Time, us (both caps say 70) */
static bool e6_link_lost;

static bool
e6_l1ss_linux(vm_offset_t cfg)
{
	vm_offset_t rp = e2_dbi;
	uint32_t ecap, rcap, ec1, rc1, ec2, rc2, edc2, rdc2;

	if (rp == 0) {
		say("icepcie: 23e6 REFUSED: no root port mapping: nothing written\n");
		return true;
	}
	e5_l1_ep = e5_extcap(cfg, 0x1e);
	e5_l1_rp = e5_extcap(rp, 0x1e);
	e5_exp_ep = e5_cap(cfg, 0x10);
	e5_exp_rp = e5_cap(rp, 0x10);
	if (e5_l1_ep == 0 || e5_l1_rp == 0 || e5_exp_ep == 0 || e5_exp_rp == 0) {
		say("icepcie: 23e6 REFUSED: L1SS endpoint +%#x root port +%#x, express endpoint +%#x root port +%#x (0 = none): nothing "
		    "written\n", e5_l1_ep, e5_l1_rp, e5_exp_ep, e5_exp_rp);
		return true;
	}
	ecap = io_rd(cfg, e5_l1_ep + 4);
	rcap = io_rd(rp, e5_l1_rp + 4);
	ec1 = io_rd(cfg, e5_l1_ep + 8);
	rc1 = io_rd(rp, e5_l1_rp + 8);
	ec2 = io_rd(cfg, e5_l1_ep + 0xc);
	rc2 = io_rd(rp, e5_l1_rp + 0xc);
	edc2 = io_rd(cfg, e5_exp_ep + 0x28);
	rdc2 = io_rd(rp, e5_exp_rp + 0x28);
	e6_lnk_ep = io_rd(cfg, e5_exp_ep + 0x10) & 0xffff;
	e6_lnk_rp = io_rd(rp, e5_exp_rp + 0x10) & 0xffff;
	say("icepcie: 23e6 as found (icepcie_l1ss=%d): endpoint L1SS cap %08x ctl1 %08x ctl2 %08x DevCap2 %08x DevCtl2 %04x LnkCtl "
	    "%04x; root port L1SS cap %08x ctl1 %08x ctl2 %08x DevCap2 %08x DevCtl2 %04x LnkCtl %04x -> Fedora's: ctl2 %08x (80 us), "
	    "threshold %08x (156672 ns), CM %u us, LTR enable both%s%s\n", e5_l1ss, ecap, ec1, ec2, io_rd(cfg, e5_exp_ep + 0x24),
	    edc2 & 0xffff, e6_lnk_ep, rcap, rc1, rc2, io_rd(rp, e5_exp_rp + 0x24), rdc2 & 0xffff, e6_lnk_rp, E6_CTL2, E6_THR, E6_CM,
	    e5_l1ss >= 4 ? ", L1SS enables both" : "", e5_l1ss >= 5 ? ", common clock + retrain" : "");
	if (ecap == 0xffffffffu || rcap == 0xffffffffu || (ecap & rcap & 0x1f) != 0x1f || ((ec1 | rc1) & 0xf) ||
	    !((io_rd(cfg, e5_exp_ep + 0x24) >> 11) & 1) || !((io_rd(rp, e5_exp_rp + 0x24) >> 11) & 1)) {
		say("icepcie: 23e6 REFUSED: need L1 PM substates with all four kinds and LTR on both ends, and no L1SS enable already "
		    "set: nothing written\n");
		return true;
	}
	e5_found[0] = ec1;
	e5_found[1] = ec2;
	e5_found[2] = rc1;
	e5_found[3] = rc2;
	e5_found[4] = edc2;
	e5_found[5] = rdc2;
	/* probe.c / aspm.c pci_configure_ltr at device add: the root port first, then the endpoint */
	e5_ltr_set = true;
	E5W(rp, "root port DevCtl2 (LTR enable)", e5_exp_rp + 0x28, (rdc2 & 0xffff) | 1u << 10);
	E5W(cfg, "endpoint DevCtl2 (LTR enable)", e5_exp_ep + 0x28, (edc2 & 0xffff) | 1u << 10);
	if (e5_l1ss >= 5) {
		/* pcie_aspm_configure_common_clock: the endpoint, then the root port, then the retrain */
		uint32_t sta = 0;
		int i;
		e6_ccc_set = true;
		E5W(cfg, "endpoint LnkCtl (Common Clock Configuration)", e5_exp_ep + 0x10, e6_lnk_ep | 1u << 6);
		E5W(rp, "root port LnkCtl (Common Clock Configuration)", e5_exp_rp + 0x10, e6_lnk_rp | 1u << 6);
		E5W(rp, "root port LnkCtl (Retrain Link)", e5_exp_rp + 0x10, e6_lnk_rp | 1u << 6 | 1u << 5);
		for (i = 0; i < 1000; i++) {
			IOSleep(1);
			sta = io_rd(rp, e5_exp_rp + 0x10) >> 16;
			if (!((sta >> 11) & 1) && ((sta >> 13) & 1)) {
				break;
			}
		}
		say("icepcie: 23e6c retrain: LnkSta %04x after ~%d ms (speed %u, width x%u, training %u, DLLLA %u); endpoint id %08x\n",
		    sta, i, sta & 0xf, (sta >> 4) & 0x3f, (sta >> 11) & 1, (sta >> 13) & 1, io_rd(cfg, 0));
		if (i >= 1000 || io_rd(cfg, 0) != 0x110e17cbu) {
			say("icepcie: 23e6c LINK NOT BACK after the retrain: no BHI in this run\n");
			e6_link_lost = true;
			return false;
		}
	}
	/* aspm_calc_l12_info: T_POWER_ON in both, CM restore in the root port, the threshold in the root port, the endpoint */
	e5_l1_set = true;
	E5W(rp, "root port L1SS ctl2 (T_POWER_ON 80 us)", e5_l1_rp + 0xc, (rc2 & ~0xfbu) | E6_CTL2);
	E5W(cfg, "endpoint L1SS ctl2 (T_POWER_ON 80 us)", e5_l1_ep + 0xc, (ec2 & ~0xfbu) | E6_CTL2);
	E5W(rp, "root port L1SS ctl1 (CM restore 70 us + LTR_L1.2_THRESHOLD 156672 ns)", e5_l1_rp + 8,
	    (rc1 & ~(0xffu << 8 | 0x3ffu << 16 | 7u << 29)) | E6_CM << 8 | E6_THR);
	E5W(cfg, "endpoint L1SS ctl1 (LTR_L1.2_THRESHOLD 156672 ns)", e5_l1_ep + 8, (ec1 & ~(0x3ffu << 16 | 7u << 29)) | E6_THR);
	if (e5_l1ss >= 4) {
		/* pcie_config_aspm_l1ss: the enables, the root port first (LnkCtl ASPM stays off: no substate is entered) */
		E5W(rp, "root port L1SS ctl1 (enables PCI-PM L1.2 / L1.1, ASPM L1.2 / L1.1)", e5_l1_rp + 8,
		    io_rd(rp, e5_l1_rp + 8) | 0xfu);
		E5W(cfg, "endpoint L1SS ctl1 (enables PCI-PM L1.2 / L1.1, ASPM L1.2 / L1.1)", e5_l1_ep + 8,
		    io_rd(cfg, e5_l1_ep + 8) | 0xfu);
	}
	return true;
}

/* 23e5f: the L1SS timing fields (aspm_calc_l12_info's values; no enable bit), + LTR enable at icepcie_l1ss=2 */
static void
e5_l1ss_set(vm_offset_t cfg)
{
	vm_offset_t rp = e2_dbi;
	uint32_t ecap, rcap, ec1, rc1, ec2, rc2, cm, es, ev, rs, rv, eon, ron, ctl2, ton, thr_us, scale, value;
	uint64_t ns;

	if (e5_l1ss >= 3) {
		(void)e6_l1ss_linux(cfg);
		return;
	}
	if (rp == 0) {
		say("icepcie: 23e5f REFUSED: no root port mapping: nothing written\n");
		return;
	}
	e5_l1_ep = e5_extcap(cfg, 0x1e);
	e5_l1_rp = e5_extcap(rp, 0x1e);
	if (e5_l1_ep == 0 || e5_l1_rp == 0) {
		say("icepcie: 23e5f REFUSED: L1 PM Substates capability endpoint +%#x root port +%#x (0 = none): nothing written\n",
		    e5_l1_ep, e5_l1_rp);
		return;
	}
	ecap = io_rd(cfg, e5_l1_ep + 4);
	rcap = io_rd(rp, e5_l1_rp + 4);
	ec1 = io_rd(cfg, e5_l1_ep + 8);
	rc1 = io_rd(rp, e5_l1_rp + 8);
	ec2 = io_rd(cfg, e5_l1_ep + 0xc);
	rc2 = io_rd(rp, e5_l1_rp + 0xc);
	es = (ecap >> 16) & 3;
	ev = (ecap >> 19) & 0x1f;
	rs = (rcap >> 16) & 3;
	rv = (rcap >> 19) & 0x1f;
	eon = e5_pwron_us(es, ev);
	ron = e5_pwron_us(rs, rv);
	if (ecap == 0xffffffffu || rcap == 0xffffffffu || !(ecap & rcap & 0x10) || !(ecap & rcap & 0x5) || es == 3 || rs == 3 ||
	    ((ec1 | rc1) & 0x5)) {
		say("icepcie: 23e5f REFUSED: L1SS cap endpoint %08x root port %08x (need L1 PM substates and L1.2 on both, valid "
		    "T_POWER_ON scales), ctl1 %08x / %08x (no L1.2 enable may be set): nothing written\n", ecap, rcap, ec1, rc1);
		return;
	}
	/* the larger of the two ports' Common_Mode_Restore_Time and T_POWER_ON; threshold = 2 + 4 + both, in us */
	cm = ((rcap >> 8) & 0xff) > ((ecap >> 8) & 0xff) ? (rcap >> 8) & 0xff : (ecap >> 8) & 0xff;
	if (ron > eon) {
		ctl2 = rs | rv << 3;
		ton = ron;
	} else {
		ctl2 = es | ev << 3;
		ton = eon;
	}
	thr_us = 2 + 4 + cm + ton;
	ns = (uint64_t)thr_us * 1000;
	/*
	 * 23e6: Linux's encode_l12_threshold: the smallest scale whose unit x 1023 holds the value, value ROUNDED UP (23e5f
	 * truncated at the scale below the next unit: 76 us gave 65536 ns; Linux gives 76800 ns)
	 */
	for (scale = 0; scale < 5 && ns > (1023ull << (5 * scale)); scale++) {
	}
	value = (uint32_t)((ns + (1ull << (5 * scale)) - 1) >> (5 * scale));
	if (value > 0x3ff) {
		value = 0x3ff;
	}
	if (value == 0) {
		say("icepcie: 23e5f REFUSED: threshold %u us encodes to 0: nothing written\n", thr_us);
		return;
	}
	e5_found[0] = ec1;
	e5_found[1] = ec2;
	e5_found[2] = rc1;
	e5_found[3] = rc2;
	say("icepcie: 23e5f L1SS as found: endpoint +%#x cap %08x ctl1 %08x ctl2 %08x; root port +%#x cap %08x ctl1 %08x ctl2 %08x; "
	    "-> T_POWER_ON %u us (ctl2 %02x), CM restore %u us, LTR_L1.2_THRESHOLD %u us = value %u scale %u (%llu ns); no enable bit\n",
	    e5_l1_ep, ecap, ec1, ec2, e5_l1_rp, rcap, rc1, rc2, ton, ctl2, cm, thr_us, value, scale, (uint64_t)value << (5 * scale));
	e5_l1_set = true;
	/* Linux's order: T_POWER_ON in both, CM restore in the root port, then the threshold in the root port and the endpoint */
	E5W(rp, "root port L1SS ctl2 (T_POWER_ON)", e5_l1_rp + 0xc, (rc2 & ~0xfbu) | ctl2);
	E5W(cfg, "endpoint L1SS ctl2 (T_POWER_ON)", e5_l1_ep + 0xc, (ec2 & ~0xfbu) | ctl2);
	E5W(rp, "root port L1SS ctl1 (Common_Mode_Restore_Time)", e5_l1_rp + 8, (rc1 & ~0xff00u) | cm << 8);
	E5W(rp, "root port L1SS ctl1 (LTR_L1.2_THRESHOLD)", e5_l1_rp + 8,
	    (io_rd(rp, e5_l1_rp + 8) & ~(0x3ffu << 16 | 7u << 29)) | value << 16 | scale << 29);
	E5W(cfg, "endpoint L1SS ctl1 (LTR_L1.2_THRESHOLD)", e5_l1_ep + 8,
	    (ec1 & ~(0x3ffu << 16 | 7u << 29)) | value << 16 | scale << 29);
	if (e5_l1ss >= 2) {
		e5_exp_ep = e5_cap(cfg, 0x10);
		e5_exp_rp = e5_cap(rp, 0x10);
		if (e5_exp_ep == 0 || e5_exp_rp == 0 || !((io_rd(cfg, e5_exp_ep + 0x24) >> 11) & 1) ||
		    !((io_rd(rp, e5_exp_rp + 0x24) >> 11) & 1)) {
			say("icepcie: 23e5f LTR enable not written: DevCap2 LTR not supported on both (endpoint %08x root port %08x)\n",
			    e5_exp_ep ? io_rd(cfg, e5_exp_ep + 0x24) : 0, e5_exp_rp ? io_rd(rp, e5_exp_rp + 0x24) : 0);
		} else {
			e5_found[4] = io_rd(cfg, e5_exp_ep + 0x28);
			e5_found[5] = io_rd(rp, e5_exp_rp + 0x28);
			e5_ltr_set = true;
			E5W(rp, "root port DevCtl2 (LTR enable)", e5_exp_rp + 0x28, e5_found[5] | 1u << 10);
			E5W(cfg, "endpoint DevCtl2 (LTR enable)", e5_exp_ep + 0x28, e5_found[4] | 1u << 10);
		}
	}
}

/* 23e5f undo, after bus master off: everything as found (the root port's registers outlive the chip's power-off) */
static void
e5_l1ss_back(vm_offset_t cfg)
{
	vm_offset_t rp = e2_dbi;

	if (e6_ccc_set) {
		/* 23e6c: LnkCtl as found, no retrain (the chip's power-off follows) */
		E5W(cfg, "endpoint LnkCtl (as found, no retrain)", e5_exp_ep + 0x10, e6_lnk_ep);
		E5W(rp, "root port LnkCtl (as found, no retrain)", e5_exp_rp + 0x10, e6_lnk_rp);
		e6_ccc_set = false;
	}
	if (e5_ltr_set) {
		E5W(cfg, "endpoint DevCtl2 (as found)", e5_exp_ep + 0x28, e5_found[4]);
		E5W(rp, "root port DevCtl2 (as found)", e5_exp_rp + 0x28, e5_found[5]);
		e5_ltr_set = false;
	}
	if (e5_l1_set) {
		E5W(cfg, "endpoint L1SS ctl1 (as found)", e5_l1_ep + 8, e5_found[0]);
		E5W(rp, "root port L1SS ctl1 (as found)", e5_l1_rp + 8, e5_found[2]);
		E5W(cfg, "endpoint L1SS ctl2 (as found)", e5_l1_ep + 0xc, e5_found[1]);
		E5W(rp, "root port L1SS ctl2 (as found)", e5_l1_rp + 0xc, e5_found[3]);
		e5_l1_set = false;
	}
}
#undef E5W

/* 23e5d: is this run of bytes anywhere in amss.bin? (a string that is not was made at run time) */
static bool
e5_in_fw(const uint8_t *s, uint32_t n)
{
	if (e5_fw == NULL || n == 0 || e5_fwsize < n) {
		return false;
	}
	for (uint64_t i = 0; i + n <= e5_fwsize; i++) {
		if (e5_fw[i] == s[0] && memcmp(e5_fw + i, s, n) == 0) {
			return true;
		}
	}
	return false;
}

static bool
e5_keyword(const uint8_t *s, uint32_t n)
{
	static const char *const kw[] = { "PANIC", "anic", "rr_fatal", "ERR_FATAL", "ssert", "ASSERT", "LTR", "rash", "CRASH",
		                          "xception", "atal", "rror", "fail", ".c:", "pcie", "PCIE", "mhi", "MHI" };

	for (unsigned k = 0; k < sizeof(kw) / sizeof(kw[0]); k++) {
		size_t l = strlen(kw[k]);
		for (uint32_t i = 0; i + l <= n; i++) {
			if (memcmp(s + i, kw[k], l) == 0) {
				return true;
			}
		}
	}
	return false;
}

/* ---- 23e6: the receive table, the dump's text views, the dump saved for the loader ---------------------------------- */
extern uint64_t loader_recording[3];    /* osfmk/arm64/loader_return.c: { physical address, bytes, kernel address } */
#include <libkern/zlib.h>

#define E6DW(name, o, val) do { *(volatile uint32_t *)(bar + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: 23e6 mhi %s +%#x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(bar, o)); } while (0)

/* mhi_rddm_prepare: e6_segs x 512 KB in the arena's slots 0.., the table in slot 15; returns the sequence written */
static uint32_t
e6_rx_arm(vm_offset_t bar, uint32_t bhie, uint32_t db, const char *when)
{
	uint64_t tab = E6PA + E5_RDDM_TAB, t0 = mach_absolute_time(), ns;
	uint32_t seq;

	bzero((void *)E6VA, (size_t)e6_segs * E3_SEG);
	bzero((void *)(E6VA + E5_RDDM_TAB), 0x1000);
	for (uint32_t i = 0; i < e6_segs; i++) {
		e2k_w64(E6VA + E5_RDDM_TAB + 16 * i, E6PA + (uint64_t)i * E3_SEG);
		e2k_w64(E6VA + E5_RDDM_TAB + 16 * i + 8, E3_SEG);
	}
	e2a_clean(E6VA, (vm_size_t)e6_segs * E3_SEG);
	e2a_clean(E6VA + E5_RDDM_TAB, 0x1000);
	/* nonzero, 30 bits, not the BHIe TX sequence (MHI_RANDOM_U32_NONZERO(BHIE_RXVECSTATUS_SEQNUM_BMSK)) */
	seq = (((uint32_t)mach_absolute_time() * 2246822519u >> 2) & 0x3fffffffu) | 1u;
	if (seq == (io_rd(bar, bhie + 0x3c) & 0x3fffffffu)) {
		seq ^= 4u;
	}
	E6DW("BHIE RXVECADDR_HIGH", bhie + 0x64, (uint32_t)(tab >> 32));
	E6DW("BHIE RXVECADDR_LOW", bhie + 0x60, (uint32_t)tab);
	E6DW("BHIE RXVECSIZE", bhie + 0x68, e6_segs * 16);
	E6DW("BHIE RXVECDB", bhie + 0x70, (db & ~0x3fffffffu) | seq);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	say("icepcie: 23e6 receive table (%s): %u x 512 KB at IOVA %#llx, table at IOVA %#llx, sequence %08x; %llu ms\n", when,
	    e6_segs, E6PA, tab, seq, ns / 1000000);
	return seq;
}

/*
 * RXVECSTATUS polled in 1 ms steps, logged at every change; returns the ms waited.
 * scan48: a status counts only with OUR sequence. 34ux1 / 34ux2 found the device's own ffff0000 (status 3, sequence
 * 0x3fff0000, posted at RDDM before any doorbell of ours) and the old poll took it as the upload's ERROR at ~0 ms. A
 * foreign status 2 / 3 is now logged and the poll goes on; after 1 s with no status of ours the table and doorbell are
 * armed once more with a new sequence (the same RX vector writes as 23e5d's), then the poll goes on to the limit.
 */
static uint32_t e6_rx_rearm_db;
static bool e6_rx_ours;         /* the last poll ended on a status with our sequence */

static int
e6_rx_poll(vm_offset_t bar, uint32_t bhi, uint32_t bhie, uint32_t seq, int ms, uint32_t *stp)
{
	uint32_t st = 0, lst = ~0u;
	int t;
	bool rearmed = false;

	for (t = 0; t <= ms; t++) {
		st = io_rd(bar, bhie + 0x78);
		if (st != lst) {
			say("icepcie: 23e5d +%d ms: RXVECSTATUS %08x (status %u, seq %s) EXECENV %08x MHISTATUS %08x\n", t, st, st >> 30,
			    (st & 0x3fffffffu) == seq ? "ours" : "not ours", io_rd(bar, bhi + 0x28), io_rd(bar, 0x48));
			lst = st;
		}
		if (st == 0xffffffffu || (((st >> 30) == 2 || (st >> 30) == 3) && (st & 0x3fffffffu) == seq)) {
			break;
		}
		if (!rearmed && t >= 1000 && ms > 1000 && e6_rx_rearm_db != 0) {
			rearmed = true;
			say("icepcie: scan48 RDDM: no status with our sequence %08x after 1 s (RXVECSTATUS %08x): the table and the doorbell "
			    "once more\n", seq, st);
			seq = e6_rx_arm(bar, bhie, e6_rx_rearm_db, "scan48 re-arm after 1 s");
			lst = ~0u;
		}
		IOSleep(1);
	}
	e6_rx_ours = st != 0xffffffffu && (st & 0x3fffffffu) == seq;
	*stp = st;
	return t;
}

/* 23e6r: at BHIe XFER_COMPL (the SBL has the image, the AMSS has not started): the table, as Linux has it from power-up */
static void
e6_rddm_early(vm_offset_t bar, uint32_t bhi)
{
	uint32_t bhie = io_rd(bar, 0x2c), chdb = io_rd(bar, 0x18), db;

	if (e6_early || e3_va == 0 || e3_pa == 0 || bhie == 0 || bhie == 0xffffffffu || (bhie & 3) || bhie + 0x80 > 0x1000 ||
	    (chdb != 0 && chdb != 0xffffffffu && bhie + 0x7c >= chdb)) {
		say("icepcie: 23e6r REFUSED: no arena or BHIEOFF %08x not plausible: the late doorbell only\n", bhie);
		return;
	}
	db = io_rd(bar, bhie + 0x70);
	if (db == 0xffffffffu) {
		say("icepcie: 23e6r REFUSED: RXVECDB reads 0xffffffff\n");
		return;
	}
	say("icepcie: 23e6r at BHIe XFER_COMPL: RX registers as found: RXVECADDR %08x_%08x RXVECSIZE %08x RXVECDB %08x RXVECSTATUS "
	    "%08x; EXECENV %08x\n", io_rd(bar, bhie + 0x64), io_rd(bar, bhie + 0x60), io_rd(bar, bhie + 0x68), db,
	    io_rd(bar, bhie + 0x78), io_rd(bar, bhi + 0x28));
	e6_rxseq = e6_rx_arm(bar, bhie, db, "23e6r early, Linux's mhi_rddm_prepare time");
	e6_early = true;
}

/*
 * scan79, icepcie_rddm_pre=1 (kit 45wf3; the owner's go 2 Nov for this NEW write kind, told that 23e6r's SBL-time write
 * sent the SBL into RDDM): the RDDM receive table at Linux's / qwz's time, in PBL before BHI. Linux mhi_prepare_for_power_up
 * clears BHIe RXVECADDR_LOW .. RXVECSTATUS ("POR values are undefined"), then mhi_rddm_prepare writes RXVECADDR_HIGH,
 * RXVECADDR_LOW, RXVECSIZE and RXVECDB's sequence; qwz_rddm_prepare (ISC) the same before the firmware load. The table
 * (15 x {IOVA, 512 KB}) sits in the arena's slot 15, the segments are slots 0-14 (still empty now: 23e3 copies the image
 * there later; a dump overwrites it only after a crash). At RDDM e5_rddm_dump then waits 1 s for the device's own upload
 * with this sequence (as 23e6r), else rings the late doorbell. With it: the MHI limits' high words 0xF (e2k_contexts).
 */
static void
w3_rddm_pre(vm_offset_t bar, uint32_t bhi)
{
	uint32_t bhie = io_rd(bar, 0x2c), chdb = io_rd(bar, 0x18);

	if (e6_early || e3_va == 0 || e3_pa == 0 || e6_segs != E6_RDDM_SEGS || bhie == 0 || bhie == 0xffffffffu || (bhie & 3) ||
	    bhie + 0x80 > 0x1000 || (chdb != 0 && chdb != 0xffffffffu && bhie + 0x7c >= chdb) || io_rd(bar, bhi + 0x28) != 0) {
		say("icepcie: scan79 45wf3 REFUSED: no arena / segments %u / BHIEOFF %08x / EXECENV %08x (need PBL): no early table\n",
		    e6_segs, bhie, io_rd(bar, bhi + 0x28));
		return;
	}
	say("icepcie: scan79 45wf3 before BHI: RX registers as found: RXVECADDR %08x_%08x RXVECSIZE %08x RXVECDB %08x RXVECSTATUS "
	    "%08x; EXECENV %08x (PBL)\n", io_rd(bar, bhie + 0x64), io_rd(bar, bhie + 0x60), io_rd(bar, bhie + 0x68),
	    io_rd(bar, bhie + 0x70), io_rd(bar, bhie + 0x78), io_rd(bar, bhi + 0x28));
	for (uint32_t o = 0x60; o <= 0x78; o += 4) {
		E6DW("BHIE RX clear (mhi_prepare_for_power_up)", bhie + o, 0);
	}
	e6_rxseq = e6_rx_arm(bar, bhie, 0, "scan79 45wf3 before BHI, Linux's / qwz's mhi_rddm_prepare time");
	e6_early = true;
	say("icepcie: scan79 45wf3: RDDM table armed before BHI (sequence %08x); RXVECSTATUS %08x EXECENV %08x\n", e6_rxseq,
	    io_rd(bar, bhie + 0x78), io_rd(bar, bhi + 0x28));
}
#undef E6DW

static uint8_t
e6_b(uint64_t o)
{
	return *(const volatile uint8_t *)(E6VA + (vm_offset_t)o);
}

static uint32_t
e6_w(uint64_t o)
{
	return (uint32_t)e6_b(o) | (uint32_t)e6_b(o + 1) << 8 | (uint32_t)e6_b(o + 2) << 16 | (uint32_t)e6_b(o + 3) << 24;
}

static uint64_t
e6_q(uint64_t o)
{
	return (uint64_t)e6_w(o) | (uint64_t)e6_w(o + 4) << 32;
}

/* the dump in lines of 32 B: hex and text */
static void
e6_hexlines(const char *what, uint64_t from, uint64_t len, uint64_t lim)
{
	static const char hd[] = "0123456789abcdef";

	for (uint64_t o = from; o < from + len && o + 32 <= lim; o += 32) {
		char hx[80], tx[33];
		uint32_t h = 0;
		for (uint32_t i = 0; i < 32; i++) {
			uint8_t c = e6_b(o + i);
			hx[h++] = hd[c >> 4];
			hx[h++] = hd[c & 15];
			if ((i & 3) == 3) {
				hx[h++] = ' ';
			}
			tx[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '.';
		}
		hx[h] = 0;
		tx[32] = 0;
		say("icepcie: 23e6 %s +%#llx: %s|%s|\n", what, o, hx, tx);
	}
}

/* the RDDM table (version, header size, 64-B entries: base, phys, size, description[20], file name[20]), small regions in
 * full, and +/-128 B around the first two hits of each crash keyword */
static void
e6_crashlog(uint32_t segs)
{
	static const char *const kw[] = { "wdog", "QURT_fatal", "err_fatal", "ERR_FATAL", "xception", "PANIC", "FATAL" };
	uint64_t lim = (uint64_t)segs * E3_SEG, at;
	uint32_t ver = e6_w(0), hsz = e6_w(4), hits = 0, per[7] = { 0 };

	if (ver == 1 && hsz >= 72 && hsz <= 0x2000 && ((hsz - 8) % 64) == 0) {
		uint32_t n = (hsz - 8) / 64;
		/*
		 * 23e7: the Q6 memory around the SYS_ERR event's pointer (0x0140855c in every run: in the Q6-SRAM region, the
		 * firmware's error record?) - 1 KB, in case the saved dump does not reach the host again
		 */
		{
			uint64_t want = e7_errptr != 0 ? e7_errptr : 0x0140855cull, a = hsz;
			for (uint32_t i = 0; i < n && i < 32; i++) {
				uint64_t e = 8 + 64ull * i, base = e6_q(e), size = e6_q(e + 16);
				if (size > lim) {
					break;
				}
				if (want >= base && want < base + size && a + (want - base) < lim) {
					uint64_t o = a + (want - base), from = o >= 0x200 ? (o - 0x200) & ~31ull : 0;
					say("icepcie: 23e7 Q6 %#llx (the SYS_ERR pointer%s) is region %u +%#llx = dump +%#llx; 1 KB around it:\n", want,
					    e7_errptr != 0 ? "" : ", from earlier runs", i, want - base, o);
					e6_hexlines("Q6 err", from, 0x400, lim);
					break;
				}
				a += size;
			}
		}
		say("icepcie: 23e6 RDDM table: version %u, header %#x B, %u entries (regions follow the header in table order)\n", ver,
		    hsz, n);
		at = hsz;
		for (uint32_t i = 0; i < n; i++) {
			uint64_t e = 8 + 64ull * i, base = e6_q(e), phys = e6_q(e + 8), size = e6_q(e + 16);
			char d[21], f[21];
			for (uint32_t k = 0; k < 20; k++) {
				uint8_t c = e6_b(e + 24 + k), g = e6_b(e + 44 + k);
				d[k] = (c >= 0x20 && c < 0x7f) ? (char)c : 0;
				f[k] = (g >= 0x20 && g < 0x7f) ? (char)g : 0;
			}
			d[20] = 0;
			f[20] = 0;
			say("icepcie: 23e6 RDDM region %u: base %#llx phys %#llx size %#llx (%llu KB) \"%s\" file \"%s\" at dump +%#llx%s\n",
			    i, base, phys, size, size >> 10, d, f, at, at + size > lim ? " (PAST the received segments)" : "");
			if (size != 0 && size <= 0x400 && at + size <= lim) {
				e6_hexlines(d[0] ? d : "region", at, (size + 31) & ~31ull, lim);
			}
			if (size > lim) {
				say("icepcie: 23e6 RDDM region %u: size implausible: the table walk stops\n", i);
				break;
			}
			at += size;
		}
		say("icepcie: 23e6 RDDM regions end at dump +%#llx (%s the %llu B received)\n", at, at <= lim ? "within" : "PAST", lim);
	} else {
		say("icepcie: 23e6 RDDM table not recognised (first words %08x %08x)\n", ver, hsz);
	}
	for (uint64_t o = 0; o + 16 <= lim && hits < 14; o++) {
		uint8_t c = e6_b(o);
		if (c != 'w' && c != 'Q' && c != 'e' && c != 'E' && c != 'x' && c != 'P' && c != 'F') {
			continue;
		}
		for (uint32_t k = 0; k < sizeof(kw) / sizeof(kw[0]); k++) {
			size_t l = strlen(kw[k]);
			bool m = per[k] < 2 && o + l <= lim;
			for (size_t i = 0; m && i < l; i++) {
				m = e6_b(o + i) == (uint8_t)kw[k][i];
			}
			if (m) {
				uint64_t from = o >= 128 ? (o - 128) & ~31ull : 0;
				per[k]++;
				hits++;
				say("icepcie: 23e6 keyword \"%s\" at dump +%#llx (hit %u):\n", kw[k], o, per[k]);
				e6_hexlines(kw[k], from, 288, lim);
				o += l - 1;
				break;
			}
		}
	}
	say("icepcie: 23e6 keyword views: %u\n", hits);
}

/* deflate's memory: a bump allocator in one 1 MB piece taken before BHI (nothing is freed during one pack) */
static void *
e6_zalloc(void *opaque, unsigned int items, unsigned int size)
{
	vm_size_t n = ((vm_size_t)items * size + 15) & ~(vm_size_t)15;
	void *p;

	(void)opaque;
	if (e6_zheap == 0 || e6_zused + n > E6_ZHEAP) {
		return NULL;
	}
	p = (void *)(e6_zheap + e6_zused);
	e6_zused += n;
	return p;
}

static void
e6_zfree(void *opaque, void *p)
{
	(void)opaque;
	(void)p;
}

/*
 * The dump for the host: stream = a 4 KB header ("ICERDDM1", version 1, segments, segment size, RXVECSTATUS, sequence,
 * upload ms, EXECENV, MHISTATUS, ERRCODE, ERRDBG1-3, early flag, icepcie_l1ss; a text tag at +128) + the segments as
 * received; zlib level 1 into the contiguous pack after "SHEXP001", u32 stream bytes, u32 packed bytes (the format the
 * loader's esp_export_write accepts); handed to the loader as its recording.
 */
static void
e6_export(vm_offset_t bar, uint32_t bhi, uint32_t bhie, uint32_t st, uint32_t seq, int ms, uint32_t segs)
{
	static uint8_t hdr[4096];
	const uint32_t hv[14] = { 1, segs, E3_SEG, st, seq, (uint32_t)ms, io_rd(bar, bhi + 0x28), io_rd(bar, 0x48),
		                  io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x34), io_rd(bar, bhi + 0x38), io_rd(bar, bhi + 0x3c),
		                  e6_early ? 1u : 0u, (uint32_t)e5_l1ss };
	uint32_t stream = 4096 + segs * E3_SEG;
	uint64_t t0 = mach_absolute_time(), ns, prev = loader_recording[0];
	z_stream zs;
	int zr = Z_OK;

	(void)bhie;
	if (e6_pack == 0 || e6_zheap == 0 || e6_packsz <= 16) {
		say("icepcie: 23e6 dump NOT saved: no pack / zlib memory (taken before BHI)\n");
		return;
	}
	bzero(hdr, sizeof(hdr));
	memcpy(hdr, "ICERDDM1", 8);
	memcpy(hdr + 8, hv, sizeof(hv));
	snprintf((char *)hdr + 128, 128, "iceland xnu 23e6: icepcie_l1ss=%d icepcie_rddm=%d icepcie_watch=%d", e5_l1ss, e5_rddm,
	    e6_watch);
	bzero(&zs, sizeof(zs));
	zs.zalloc = e6_zalloc;
	zs.zfree = e6_zfree;
	zs.opaque = NULL;
	e6_zused = 0;
	if (deflateInit(&zs, Z_BEST_SPEED) != Z_OK) {
		say("icepcie: 23e6 dump NOT saved: deflateInit failed (%llu B of zlib memory used)\n", (uint64_t)e6_zused);
		return;
	}
	zs.next_out = (Bytef *)(e6_pack + 16);
	zs.avail_out = (uInt)(e6_packsz - 16);
	for (uint32_t i = 0; i <= segs; i++) {
		zs.next_in = i == 0 ? (Bytef *)hdr : (Bytef *)(E6VA + (vm_offset_t)(i - 1) * E3_SEG);
		zs.avail_in = i == 0 ? (uInt)sizeof(hdr) : (uInt)E3_SEG;
		zr = deflate(&zs, i == segs ? Z_FINISH : Z_NO_FLUSH);
		if (zr == Z_STREAM_END || (zr != Z_OK && zr != Z_BUF_ERROR) || zs.avail_out == 0) {
			break;
		}
	}
	deflateEnd(&zs);
	memcpy((void *)e6_pack, "SHEXP001", 8);
	*(volatile uint32_t *)(e6_pack + 8) = stream;
	*(volatile uint32_t *)(e6_pack + 12) = (uint32_t)zs.total_out;
	loader_recording[0] = kvtophys(e6_pack);
	loader_recording[1] = 16 + zs.total_out;
	loader_recording[2] = (uint64_t)e6_pack;
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	say("icepcie: 23e6 dump SAVED for the loader: %u B stream (4 KB header + %u x 512 KB) -> %llu B zlib%s in %llu ms (deflate "
	    "%d); pack PA %#llx, %llu B%s. Host: xnulog.py export after/xnulog.bin (SHEXP001 + zlib). UNIT DATA: private logs only\n",
	    stream, segs, (uint64_t)zs.total_out, zr == Z_STREAM_END ? "" : " TRUNCATED (pack full or zlib error: inflate what is "
	    "there)", ns / 1000000, zr, loader_recording[0], loader_recording[1], prev != 0 ? " (REPLACES an earlier recording)" : "");
}

static void
e5_rddm_dump(vm_offset_t bar, uint32_t bhi)
{
	uint32_t bhie = io_rd(bar, 0x2c), chdb = io_rd(bar, 0x18), db, seq, st = 0, lst = ~0u, checked = 0, logged = 0, strs = 0;
	uint64_t tab = E6PA + E5_RDDM_TAB, total = 0;
	uint32_t segs = e6_segs;
	int t;

#define DW(name, o, val) do { *(volatile uint32_t *)(bar + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: 23e5d mhi %s +%#x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(bar, o)); } while (0)
	e5_rddm_done = true;
	if (e3_va == 0 || e3_pa == 0) {
		say("icepcie: 23e5d REFUSED: no BHIe arena\n");
		return;
	}
	if (io_rd(bar, bhi + 0x28) != 3 || bhie == 0 || bhie == 0xffffffffu || (bhie & 3) || bhie + 0x80 > 0x1000 ||
	    (chdb != 0 && chdb != 0xffffffffu && bhie + 0x7c >= chdb)) {
		say("icepcie: 23e5d REFUSED: EXECENV %08x (need 3 = RDDM) or BHIEOFF %08x not plausible\n", io_rd(bar, bhi + 0x28), bhie);
		return;
	}
	db = io_rd(bar, bhie + 0x70);
	if (db == 0xffffffffu) {
		say("icepcie: 23e5d REFUSED: RXVECDB reads 0xffffffff\n");
		return;
	}
	say("icepcie: 23e5d RDDM: RX registers as found: RXVECADDR %08x_%08x RXVECSIZE %08x RXVECDB %08x RXVECSTATUS %08x; %u x 512 KB "
	    "at IOVA %#llx, table at IOVA %#llx%s\n", io_rd(bar, bhie + 0x64), io_rd(bar, bhie + 0x60), io_rd(bar, bhie + 0x68), db,
	    io_rd(bar, bhie + 0x78), segs, E6PA, tab, e6_early ? " (23e6r: written at BHIe XFER_COMPL)" : "");
	if (e6_early) {
		/* 23e6r: Linux's flow - the table and sequence are in place since before the AMSS: the device uploads by itself */
		seq = e6_rxseq;
		say("icepcie: 23e6r RDDM: waiting 1 s for the device's own upload (sequence %08x)\n", seq);
		t = e6_rx_poll(bar, bhi, bhie, seq, 1000, &st);
		if (st == 0xffffffffu || !e6_rx_ours || ((st >> 30) != 2 && (st >> 30) != 3)) {
			say("icepcie: 23e6r no upload by itself after ~%d ms (RXVECSTATUS %08x): 23e5d's late doorbell\n", t, st);
			seq = e6_rx_arm(bar, bhie, db, "late");
			t = e6_rx_poll(bar, bhi, bhie, seq, 5000, &st);
		}
	} else {
		seq = e6_rx_arm(bar, bhie, db, "late");
		e6_rx_rearm_db = db;    /* scan48: one re-arm after 1 s without a status of ours */
		t = e6_rx_poll(bar, bhi, bhie, seq, 5000, &st);
		e6_rx_rearm_db = 0;
	}
	(void)lst;
#undef DW
	say("icepcie: 23e5d RDDM upload %s after ~%d ms (RXVECSTATUS %08x)\n", !e6_rx_ours ? "NO status with our sequence (scan48: "
	    "a foreign status is not the upload's; a late doorbell may be ignored)" : (st >> 30) == 2 ? "XFER_COMPL" :
	    (st >> 30) == 3 ? "ERROR" : "NO status", t, st);
	e2a_clean(E6VA, (vm_size_t)segs * E3_SEG);
	for (uint32_t i = 0; i < segs; i++) {
		const volatile uint32_t *w = (const volatile uint32_t *)(E6VA + (vm_offset_t)i * E3_SEG);
		uint32_t last = 0;
		for (uint32_t k = 0; k < E3_SEG / 4; k++) {
			if (w[k] != 0) {
				last = (k + 1) * 4;
			}
		}
		total += last;
		say("icepcie: 23e5d segment %u: data up to +%#x\n", i, last);
	}
	{
		const volatile uint32_t *w = (const volatile uint32_t *)E6VA;
		say("icepcie: 23e5d dump +0: %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x %08x\n", w[0], w[1],
		    w[2], w[3], w[4], w[5], w[6], w[7], w[8], w[9], w[10], w[11], w[12], w[13], w[14], w[15]);
	}
	/* printable runs of 12+ bytes with a crash keyword and not in amss.bin: the run-time messages */
	if (e5_rddm >= 2) {
		/* 23e6: the bytes first (the analysis below takes ~20 s), then the text views */
		e6_export(bar, bhi, bhie, st, seq, t, segs);
		e6_crashlog(segs);
	}
	for (uint64_t o = 0, run = 0; o <= (uint64_t)segs * E3_SEG && total != 0; o++) {
		uint8_t c = o < (uint64_t)segs * E3_SEG ? *(const volatile uint8_t *)(E6VA + (vm_offset_t)o) : 0;
		if (c >= 0x20 && c < 0x7f) {
			run++;
			continue;
		}
		if (run >= 12) {
			const uint8_t *s = (const uint8_t *)(E6VA + (vm_offset_t)(o - run));
			uint32_t n = run > 120 ? 120 : (uint32_t)run;
			strs++;
			if (checked < 64 && e5_keyword(s, n)) {
				checked++;
				if (!e5_in_fw(s, n) && logged < 40) {
					char line[121];
					memcpy(line, s, n);
					line[n] = 0;
					logged++;
					say("icepcie: 23e5d run-time string at dump +%#llx: \"%s\"\n", o - run, line);
				}
			}
		}
		run = 0;
	}
	say("icepcie: 23e5d dump: %llu bytes with data, %u strings of 12+ characters, %u with a crash keyword checked against amss.bin, "
	    "%u not in it (logged above)\n", total, strs, checked, logged);
}

/*
 * ---- 23e4, icepcie_mmw=1 / icepcie_ipcr=1|2 (after 23e3m's MISSION MODE; CLASS C for 23e4q) ---------------------------
 * Runs only when 23e3's loop ended in "MISSION MODE" (EXECENV 2 and MHI M0); everything before is 23e3m's, unchanged.
 * Method: the MHI host's event / command / channel handling for ath12k's WCN7850-class config (IPCR 20 out / 21 in, 64
 * elements, event ring 1; buf_len 8 KB; timeout 2 s) and the QRTR-over-MHI transport. Linux drivers/bus/mhi/host
 * (main.c mhi_process_ctrl_ev_ring / parse_xfer_event / mhi_prepare_channel / mhi_update_channel_state / mhi_ring_*_db,
 * pm.c mhi_pm_mission_mode_transition / mhi_pm_disable_transition, init.c mhi_init_chan_ctxt), drivers/bus/mhi/common.h
 * and net/qrtr (mhi.c, af_qrtr.c, ns.c) were read as a reference only (GPL) - this is our own code.
 *   ring element (16 B): ptr (64 bit), dword0, dword1; type = dword1 23:16. Events: 0x20 STATE_CHANGE (state = dword0
 *   31:24), 0x40 EE (EE = dword0 31:24), 0x21 CMD_COMPLETION (ptr = the command element, code = dword0 31:24, 1 =
 *   SUCCESS), 0x22 TX (ptr = the transfer element, code 31:24 (2 EOT, 3 OVERFLOW, 4 EOB), length 15:0, channel = dword1
 *   31:24), 0x48 TSYNC, 0x50 BW_REQ.
 *   icepcie_mmw=1 (kit 23e4): READS ONLY for 20 s (1 ms steps): EXECENV, MHISTATUS, MHICTRL, ERRCODE, both event
 *     contexts' rp, the command context's rp, the MSI sink word and the bank FSR, logged at every change; every element the
 *     device posts to either event ring (from the ring base on, so the two posted at 23e3m's M0 are decoded first) is
 *     decoded and logged. No doorbell: event ring 0 has 31 free elements (wp = base + len - 16 since 23e3m).
 *   icepcie_ipcr=1 (kit 23e4q), the order of mhi_prepare_for_transfer (outbound first) after mission mode; refused unless
 *     EXECENV 2, MHI M0, MHICTRL RESET 0 and CHDBOFF plausible:
 *     device wake doorbell (CHDBOFF + 8 x 127) = 1 (wake_get), for each of channel 20 then 21: its context (chstate 1
 *     ENABLED, burst mode 2 kept, rbase = its 64-element ring, rlen 1 KB, rp = wp = rbase), a START_CHAN element on the
 *     command ring (ptr 0, dword0 0, dword1 = chid << 24 | 0x12 << 16), the command context's wp, the command ring
 *     doorbell CRDB_HIGHER +0x74 then CRDB_LOWER +0x70 = the new wp, up to 2 s for its CMD_COMPLETION; then 48 inbound
 *     buffers of 8 KB on channel 21 (TRE: ptr, dword0 = 8192, dword1 = 0x00020200 = TRANSFER, IEOT; Linux queues 63),
 *     the channel context's wp and channel 21's doorbell (CHDBOFF + 0xa8: +4 high then +0 low); wake doorbell = 0.
 *     Then the 20 s watch, now as Linux: every consumed event element is given back (event context wp + the event ring
 *     doorbell, the 23e3m registers), every completed inbound buffer is logged as a raw QRTR packet (v1 / v2 header
 *     decoded, control commands decoded - NEW_SERVER service 0x45 = WLAN firmware QMI - and up to 64 B in hex) and queued
 *     again (TRE + channel 21 doorbell). No QMI message, no WLAN configuration is sent.
 *   icepcie_ipcr=2 (kit 23e4h): as 1, plus the one packet Linux's QRTR name service sends by itself: on the firmware's
 *     HELLO, ns.c ctrl_cmd_hello answers with a HELLO (af_qrtr: v1 header, 32 B: version 1, type 2, src node 1 port
 *     0xfffffffe, confirm_rx 0, size 20, dst = the firmware's node, port 0xfffffffe; payload 20 B: cmd 2, zeros). Linux
 *     does not send it unprompted on MHI (ns.c's broadcast HELLO at its init precedes the endpoint); it is the reply.
 *     One outbound TRE on channel 20 (ptr = the packet, 52 B, dword1 0x00020200), its context wp, wake 1, channel 20's
 *     doorbell (CHDBOFF + 0xa0), wake 0.
 *   memory: all in 23dd1's 1 MB arena, past the contexts / rings (+0x87000 channel 20 ring, +0x88000 channel 21 ring,
 *     +0x89000 the HELLO, +0x8a000..0xe9fff the 48 inbound buffers; the MSI sink stays at +0xf0000).
 *   end: 23e2q2's undo (bus master off, MSI back, MHI reset); 23e4: when EXECENV is RDDM the MHI reset is skipped (Linux's
 *     rule; 23e3's never cleared there) and the power-off follows at once - no wait, no hang.
 */
#define E4_CMDR         0x86000u
#define E4_TR20         0x87000u
#define E4_TR21         0x88000u
#define E4_TX           0x89000u
#define E4_RX           0x8a000u
#define E4_NTRE         64u
#define E4_NRX          48u
#define E4_RXLEN        0x2000u
#define E4_LOGMAX       400

static const uint32_t e4_ring[2] = { 0x84000, 0x85000 }, e4_rlen[2] = { 32 * 16, 256 * 16 };

static struct {
	uint32_t chdb, erdb;
	uint32_t rd[2], wp[2];          /* host cursors: offsets in each event ring */
	bool bad[2];
	uint32_t cmd_wp, w20, w21, r21; /* command ring offset; transfer ring indices */
	uint8_t rxb[E4_NTRE];           /* channel 21 element -> inbound buffer */
	bool recycle, cc_seen, hello_seen, hello_sent, wlfw_seen, rq_pending;
	uint64_t cc_ptr;
	uint32_t cc_code, rnode;
	uint32_t events, pkts, dbs, logged, suppressed;
} e4;

static uint32_t e4_logmax = E4_LOGMAX;  /* 23e6: 2000 with icepcie_watch (60 s of traffic) */
static int e4_now;                      /* 23e6: the watch's time in ms (wall time with icepcie_watch, else 1 ms steps) */
#define E4SAY(...) do { if (e4.logged < e4_logmax) { e4.logged++; say(__VA_ARGS__); } else { e4.suppressed++; } } while (0)

static uint64_t
e4_r64(vm_offset_t a)
{
	return (uint64_t)*(volatile uint32_t *)a | (uint64_t)*(volatile uint32_t *)(a + 4) << 32;
}

static uint32_t
e4_le32(const volatile uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
}

static uint32_t
e4_le16(const volatile uint8_t *p)
{
	return (uint32_t)p[0] | (uint32_t)p[1] << 8;
}

/* a 64-bit doorbell as mhi_write_db: high word, then low; the first few of each run logged with their read-back */
static void
e4_db(vm_offset_t bar, uint32_t off, uint64_t v, const char *name, bool loud)
{
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(bar + off + 4) = (uint32_t)(v >> 32);
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(bar + off) = (uint32_t)v;
	__asm__ volatile ("dsb sy" ::: "memory");
	e4.dbs++;
	if (loud) {
		E4SAY("icepcie: 23e4 mhi %s +%#x/+%#x <- %08x_%08x (read back %08x_%08x)\n", name, off + 4, off, (uint32_t)(v >> 32),
		    (uint32_t)v, io_rd(bar, off + 4), io_rd(bar, off));
	}
}

static const char *
e4_qtype(uint32_t t)
{
	static const char *const n[] = { "?", "DATA", "HELLO", "BYE", "NEW_SERVER", "DEL_SERVER", "DEL_CLIENT", "RESUME_TX",
		                         "EXIT", "PING", "NEW_LOOKUP", "DEL_LOOKUP" };

	return t < 12 ? n[t] : "?";
}

/* scan80 46qm1: the WLFW server (from NEW_SERVER service 0x45) and the QMI receive hook (defined after e4_hello) */
static bool q_srv;
static uint32_t q_srv_node, q_srv_port;
static void q_rx(const volatile uint8_t *p, uint32_t len, uint32_t sn, uint32_t sp, uint32_t dp, uint32_t cf);

/* one completed inbound buffer: the raw QRTR packet */
static void
e4_pkt(vm_offset_t va, uint32_t len, uint32_t code, uint32_t b)
{
	const volatile uint8_t *p = (const volatile uint8_t *)va;
	uint32_t n = len < E4_RXLEN ? len : E4_RXLEN, ver = 0, type = 0, sn = 0, sp = 0, dn = 0, dp = 0, size = 0, cf = 0, hl = 0;
	char hex[2][100];

	e4.pkts++;
	e2a_clean(va, n ? n : 64);
	if (n >= 32 && e4_le32(p) == 1) {
		ver = 1;
		type = e4_le32(p + 4);
		sn = e4_le32(p + 8);
		sp = e4_le32(p + 12);
		cf = e4_le32(p + 16);
		size = e4_le32(p + 20);
		dn = e4_le32(p + 24);
		dp = e4_le32(p + 28);
		hl = 32;
	} else if (n >= 16 && p[0] == 2) {
		ver = 2;
		type = p[1];
		cf = p[2];                      /* flags (bit 0 = confirm_rx) */
		size = e4_le32(p + 4);
		sn = e4_le16(p + 8);
		sp = e4_le16(p + 10);
		dn = e4_le16(p + 12);
		dp = e4_le16(p + 14);
		hl = 16 + p[3];
	}
	for (uint32_t l = 0; l < 2; l++) {
		uint32_t o = 0;
		hex[l][0] = 0;
		for (uint32_t i = l * 32; i < l * 32 + 32 && i < n && i < 64; i++) {
			static const char h[] = "0123456789abcdef";
			hex[l][o++] = h[p[i] >> 4];
			hex[l][o++] = h[p[i] & 15];
			if ((i & 3) == 3) {
				hex[l][o++] = ' ';
			}
		}
		hex[l][o] = 0;
	}
	if (ver == 0) {
		E4SAY("icepcie: 23e4 QRTR? rx #%u buffer %u: %u B (MHI code %u), no v1/v2 header at +%d ms\n", e4.pkts, b, len, code,
		    e4_now);
	} else {
		E4SAY("icepcie: 23e4 QRTR rx #%u: v%u %s (type %u) from node %u port %#x to node %u port %#x, size %u, confirm %u "
		    "(MHI %u B, code %u, buffer %u) at +%d ms\n", e4.pkts, ver, e4_qtype(type), type, sn, sp, dn, dp, size, cf, len, code, b,
		    e4_now);
		if (type >= 2 && type <= 11 && n >= hl + 4) {
			uint32_t cmd = e4_le32(p + hl);
			if ((cmd == 4 || cmd == 5) && n >= hl + 20) {
				uint32_t svc = e4_le32(p + hl + 4), ins = e4_le32(p + hl + 8);
				E4SAY("icepcie: 23e4 QRTR %s: service %#x%s version %u instance %#x node %u port %#x\n", e4_qtype(cmd), svc,
				    svc == 0x45 ? " (WLAN firmware QMI, WLFW)" : "", ins & 0xff, ins >> 8, e4_le32(p + hl + 12),
				    e4_le32(p + hl + 16));
				if (svc == 0x45 && cmd == 4) {
					e4.wlfw_seen = true;
					q_srv = true;
					q_srv_node = e4_le32(p + hl + 12);
					q_srv_port = e4_le32(p + hl + 16);
				}
			} else if (n >= hl + 12) {
				E4SAY("icepcie: 23e4 QRTR control cmd %u (%s): node %u port %#x\n", cmd, e4_qtype(cmd), e4_le32(p + hl + 4),
				    e4_le32(p + hl + 8));
			}
		}
		if (type == 2 && !e4.hello_seen) {
			e4.hello_seen = true;
			e4.rnode = sn;
		}
		if (type == 1 && q_on && n > hl) {
			/* scan80 46qm1: a QRTR DATA packet = one QMI message */
			q_rx(p + hl, size < n - hl ? size : n - hl, sn, sp, dp, cf);
		}
	}
	E4SAY("icepcie: 23e4 QRTR rx #%u hex +0:  %s\n", e4.pkts, hex[0]);
	if (n > 32) {
		E4SAY("icepcie: 23e4 QRTR rx #%u hex +32: %s\n", e4.pkts, hex[1]);
	}
}

/* a TX event on channel 21: every element from our read cursor up to the one named is done (parse_xfer_event's rule) */
static void
e4_rx(vm_offset_t buf, uint64_t ptr, uint32_t len, uint32_t code)
{
	uint64_t base = E2A_IOVA + E4_TR21;
	uint32_t idx;

	if (ptr < base || ptr >= base + E4_NTRE * 16 || ((ptr - base) & 15)) {
		E4SAY("icepcie: 23e4 channel 21 event names %#llx, outside its ring: ignored\n", ptr);
		return;
	}
	idx = (uint32_t)((ptr - base) / 16);
	for (uint32_t k = 0; k < E4_NTRE; k++) {
		uint32_t b = e4.rxb[e4.r21];
		bool last = e4.r21 == idx;
		if (last) {
			e4_pkt(buf + E4_RX + b * E4_RXLEN, len, code, b);
		} else {
			E4SAY("icepcie: 23e4 channel 21 element %u (buffer %u) completed without its own event\n", e4.r21, b);
		}
		if (e4_ipcr != 0) {
			/* queued again (auto_queue): same buffer at the ring's wp */
			vm_offset_t t = buf + E4_TR21 + e4.w21 * 16;
			e2k_w64(t, E2A_IOVA + E4_RX + b * E4_RXLEN);
			e2k_w32(t + 8, E4_RXLEN);
			e2k_w32(t + 12, 0x00020200u);
			e2a_clean(t, 16);
			e4.rxb[e4.w21] = (uint8_t)b;
			e4.w21 = (e4.w21 + 1) % E4_NTRE;
			e4.rq_pending = true;
		}
		e4.r21 = (e4.r21 + 1) % E4_NTRE;
		if (last) {
			break;
		}
	}
}

static void
e4_event(vm_offset_t buf, uint32_t r, uint32_t off, uint64_t ptr, uint32_t d0, uint32_t d1)
{
	uint32_t type = (d1 >> 16) & 0xff, hi = d0 >> 24;

	e4.events++;
	switch (type) {
	case 0x20:
		E4SAY("icepcie: 23e4 ev%u +%03x: STATE_CHANGE to %s (%u) [%08x_%08x %08x %08x] at +%d ms\n", r, off, hi == 0xff ?
		    "SYS_ERR" : hi < 8 ? e3_state(hi << 8) : "?", hi, (uint32_t)(ptr >> 32), (uint32_t)ptr, d0, d1, e4_now);
		if (hi == 0xff) {
			e7_errptr = ptr;
		}
		break;
	case 0x40:
		E4SAY("icepcie: 23e4 ev%u +%03x: EE event %s (%u) [%08x_%08x %08x %08x] at +%d ms\n", r, off, e3_ee(hi), hi,
		    (uint32_t)(ptr >> 32), (uint32_t)ptr, d0, d1, e4_now);
		break;
	case 0x21:
		E4SAY("icepcie: 23e4 ev%u +%03x: CMD_COMPLETION code %u%s for command element %#llx [%08x %08x]\n", r, off, hi,
		    hi == 1 ? " (SUCCESS)" : "", ptr, d0, d1);
		e4.cc_seen = true;
		e4.cc_ptr = ptr;
		e4.cc_code = hi;
		break;
	case 0x22:
	{
		uint32_t ch = d1 >> 24;
		if (ch == 21) {
			e4_rx(buf, ptr, d0 & 0xffff, hi);
		} else {
			E4SAY("icepcie: 23e4 ev%u +%03x: TX event channel %u code %u length %u element %#llx%s\n", r, off, ch, hi, d0 & 0xffff,
			    ptr, ch == 20 ? " (our packet sent)" : "");
		}
		break;
	}
	default:
		E4SAY("icepcie: 23e4 ev%u +%03x: type %#x%s [%08x_%08x %08x %08x]\n", r, off, type, type == 0x48 ? " (TSYNC)" :
		    type == 0x50 ? " (BW_REQ)" : type == 0 ? " (INVALID)" : "", (uint32_t)(ptr >> 32), (uint32_t)ptr, d0, d1);
		break;
	}
}

/* decode what the device posted (its context rp) since our cursor; 23e4q gives the elements back as Linux does */
static void
e4_poll(vm_offset_t bar, vm_offset_t buf)
{
	for (uint32_t r = 0; r < 2; r++) {
		vm_offset_t c = buf + 0x82000 + 44 * r;
		uint64_t base = E2A_IOVA + e4_ring[r], dev = e4_r64(c + 28);
		uint32_t n = 0;

		if (dev < base || dev >= base + e4_rlen[r] || (dev & 15)) {
			if (!e4.bad[r]) {
				e4.bad[r] = true;
				E4SAY("icepcie: 23e4 event ring %u: context rp %#llx outside the ring - not followed\n", r, dev);
			}
			continue;
		}
		while (e4.rd[r] != (uint32_t)(dev - base) && n < e4_rlen[r] / 16) {
			vm_offset_t el = buf + e4_ring[r] + e4.rd[r];
			e2a_clean(el, 16);
			e4_event(buf, r, e4.rd[r], e4_r64(el), *(volatile uint32_t *)(el + 8), *(volatile uint32_t *)(el + 12));
			e4.rd[r] = (e4.rd[r] + 16) % e4_rlen[r];
			if (e4.recycle) {
				e4.wp[r] = (e4.wp[r] + 16) % e4_rlen[r];
			}
			n++;
		}
		if (n != 0 && e4.recycle) {
			e2k_w64(c + 36, base + e4.wp[r]);
			e2a_clean(c, 44);
			e4_db(bar, e4.erdb + 8 * r, base + e4.wp[r], r ? "event ring 1 doorbell (elements given back)" :
			    "event ring 0 doorbell (elements given back)", e4.dbs < 12);
		}
	}
	if (e4.rq_pending) {
		vm_offset_t c = buf + 0x80000 + 44 * 21;
		e4.rq_pending = false;
		e2k_w64(c + 36, E2A_IOVA + E4_TR21 + e4.w21 * 16);
		e2a_clean(c, 44);
		e4_db(bar, e4.chdb + 8 * 21, E2A_IOVA + E4_TR21 + e4.w21 * 16, "channel 21 doorbell (buffer queued again)",
		    e4.dbs < 12);
	}
}

static void
e4_wake(vm_offset_t bar, uint32_t v)
{
	if (v == 0 && w_held) {
		/* scan79 icepcie_wake=2 (45wf2h): the wake stays 1 until the end of the watch */
		E4SAY("icepcie: scan79 45wf2h: wake_put skipped, the wake is held\n");
		return;
	}
	e4_db(bar, e4.chdb + 8 * 127, v, v ? "device wake doorbell = 1 (wake_get)" : "device wake doorbell = 0 (wake_put)", true);
}

/* channel context (mhi_init_chan_ctxt) + START_CHAN on the command ring; true on CMD_COMPLETION SUCCESS */
static bool
e4_start(vm_offset_t bar, vm_offset_t buf, uint32_t ch, uint32_t ring)
{
	vm_offset_t c = buf + 0x80000 + 44 * ch, el = buf + E4_CMDR + e4.cmd_wp;
	uint64_t rb = E2A_IOVA + ring, cel = E2A_IOVA + E4_CMDR + e4.cmd_wp;
	uint32_t ms = 0;
	int t;

	bzero((void *)(buf + ring), E4_NTRE * 16);
	e2a_clean(buf + ring, E4_NTRE * 16);
	e2k_w32(c, (*(volatile uint32_t *)c & ~0xffu) | 1u);       /* chstate ENABLED, burst mode as 23e2k set it */
	e2k_w64(c + 12, rb);
	e2k_w64(c + 20, E4_NTRE * 16ull);
	e2k_w64(c + 28, rb);
	e2k_w64(c + 36, rb);
	e2a_clean(c, 44);
	E4SAY("icepcie: 23e4q channel %u context: chcfg %08x chtype %u erindex %u ring %#llx, %u B\n", ch, *(volatile uint32_t *)c,
	    *(volatile uint32_t *)(c + 4), *(volatile uint32_t *)(c + 8), rb, E4_NTRE * 16);
	e2k_w64(el, 0);
	e2k_w32(el + 8, 0);
	e2k_w32(el + 12, ch << 24 | 0x12u << 16);
	e2a_clean(el, 16);
	e4.cmd_wp = (e4.cmd_wp + 16) % (128 * 16);
	e2k_w64(buf + 0x83000 + 36, E2A_IOVA + E4_CMDR + e4.cmd_wp);
	e2a_clean(buf + 0x83000, 44);
	e4.cc_seen = false;
	e4_db(bar, 0x70, E2A_IOVA + E4_CMDR + e4.cmd_wp, ch == 20 ? "command ring doorbell CRDB (START_CHAN 20)" :
	    "command ring doorbell CRDB (START_CHAN 21)", true);
	for (t = 0; t <= 2000; t++) {
		e4_poll(bar, buf);
		if (e4.cc_seen && e4.cc_ptr == cel) {
			break;
		}
		ms = io_rd(bar, 0x48);
		if (ms == 0xffffffffu || ((ms >> 8) & 0xff) == 0xff || ((ms >> 2) & 1)) {
			break;
		}
		IOSleep(1);
	}
	E4SAY("icepcie: 23e4q START_CHAN %u: %s after ~%d ms (code %u); channel context chcfg %08x (chstate %u: 2 = RUNNING) rp "
	    "%08x wp %08x; command context rp %08x; MHISTATUS %08x EXECENV %08x\n", ch, e4.cc_seen && e4.cc_ptr == cel ?
	    (e4.cc_code == 1 ? "SUCCESS" : "FAILED") : "NO completion", t, e4.cc_seen ? e4.cc_code : 0, *(volatile uint32_t *)c,
	    *(volatile uint32_t *)c & 0xff, *(volatile uint32_t *)(c + 28), *(volatile uint32_t *)(c + 36),
	    *(volatile uint32_t *)(buf + 0x83000 + 28), io_rd(bar, 0x48), io_rd(bar, io_rd(bar, 0x28) + 0x28));
	return e4.cc_seen && e4.cc_ptr == cel && e4.cc_code == 1;
}

static void
e4_ipcr_start(vm_offset_t bar, vm_offset_t buf, uint32_t bhi)
{
	uint32_t ee = io_rd(bar, bhi + 0x28), ms = io_rd(bar, 0x48), ctl = io_rd(bar, 0x38);
	vm_offset_t c21 = buf + 0x80000 + 44 * 21;

	if (ee != 2 || ((ms >> 8) & 0xff) != 2 || ms == 0xffffffffu || (ctl & 2u) || e4.chdb == 0 || (e4.chdb & 7) ||
	    e4.chdb + 8 * 128 > 0x1000 || e4.erdb == 0 || (e4.erdb & 7) || e4.erdb + 16 > 0x1000) {
		E4SAY("icepcie: 23e4q REFUSED: EXECENV %08x MHISTATUS %08x MHICTRL %08x CHDBOFF %08x ERDBOFF %08x (need AMSS, M0, no "
		    "reset, plausible doorbells): no channel started\n", ee, ms, ctl, e4.chdb, e4.erdb);
		return;
	}
	e4.recycle = true;
	e4_wake(bar, 1);
	if (!e4_start(bar, buf, 20, E4_TR20) || !e4_start(bar, buf, 21, E4_TR21)) {
		E4SAY("icepcie: 23e4q channels NOT started: watch only from here\n");
		e4_wake(bar, 0);
		return;
	}
	for (uint32_t i = 0; i < E4_NRX; i++) {
		vm_offset_t t = buf + E4_TR21 + i * 16;
		bzero((void *)(buf + E4_RX + i * E4_RXLEN), E4_RXLEN);
		e2a_clean(buf + E4_RX + i * E4_RXLEN, E4_RXLEN);
		e2k_w64(t, E2A_IOVA + E4_RX + i * E4_RXLEN);
		e2k_w32(t + 8, E4_RXLEN);
		e2k_w32(t + 12, 0x00020200u);
		e4.rxb[i] = (uint8_t)i;
	}
	e2a_clean(buf + E4_TR21, E4_NTRE * 16);
	e4.w21 = E4_NRX;
	e4.r21 = 0;
	e2k_w64(c21 + 36, E2A_IOVA + E4_TR21 + e4.w21 * 16);
	e2a_clean(c21, 44);
	E4SAY("icepcie: 23e4q channel 21: %u inbound buffers of %u B at IOVA %#llx..%#llx queued (TRE dword1 00020200)\n", E4_NRX,
	    E4_RXLEN, E2A_IOVA + E4_RX, E2A_IOVA + E4_RX + E4_NRX * E4_RXLEN - 1);
	e4_db(bar, e4.chdb + 8 * 21, E2A_IOVA + E4_TR21 + e4.w21 * 16, "channel 21 doorbell (inbound buffers)", true);
	e4_wake(bar, 0);
	E4SAY("icepcie: 23e4q IPCR UP: channels 20 / 21 started, listening (no QMI, no WLAN configuration sent)\n");
}

/* 23e4h: the HELLO Linux's name service answers the firmware's HELLO with (af_qrtr v1 header + qrtr_ctrl_pkt) */
static void
e4_hello(vm_offset_t bar, vm_offset_t buf)
{
	const uint32_t w[13] = { 1, 2, 1, 0xfffffffeu, 0, 20, e4.rnode, 0xfffffffeu, 2, 0, 0, 0, 0 };
	vm_offset_t c = buf + 0x80000 + 44 * 20, t = buf + E4_TR20 + e4.w20 * 16;

	e4.hello_sent = true;
	for (uint32_t i = 0; i < 13; i++) {
		e2k_w32(buf + E4_TX + 4 * i, w[i]);
	}
	e2a_clean(buf + E4_TX, 64);
	e2k_w64(t, E2A_IOVA + E4_TX);
	e2k_w32(t + 8, 52);
	e2k_w32(t + 12, 0x00020200u);
	e2a_clean(t, 16);
	e4.w20 = (e4.w20 + 1) % E4_NTRE;
	e2k_w64(c + 36, E2A_IOVA + E4_TR20 + e4.w20 * 16);
	e2a_clean(c, 44);
	E4SAY("icepcie: 23e4h QRTR tx: HELLO (v1, node 1 port 0xfffffffe -> node %u port 0xfffffffe, 52 B at IOVA %#llx) - "
	    "Linux ns.c's answer to the firmware's HELLO, at +%d ms\n", e4.rnode, E2A_IOVA + E4_TX, e4_now);
	e4_wake(bar, 1);
	e4_db(bar, e4.chdb + 8 * 20, E2A_IOVA + E4_TR20 + e4.w20 * 16, "channel 20 doorbell (HELLO)", true);
	e4_wake(bar, 0);
}

/*
 * ---- scan80, icepcie_qmi=1 (kit 46qm1): the QMI WLFW handshake over IPCR, up to the firmware's FW_READY ----------------
 * After 45wf3 (AMSS held, IPCR up, NEW_SERVER service 0x45 version 1 instance 1 at node 7 port 1). The order and contents
 * are ath12k's for WCN7860 hw2.0 (drivers/net/wireless/ath/ath12k/qmi.c + wifi7/hw.c, read as a reference only, no code
 * taken); OpenBSD qwz(4) (sys/dev/ic/qwz.c, ISC licence, Stefan Sperling) for the approach of a bare-bones QMI client.
 *   PHY_CAP 0x57 (empty), IND_REGISTER 0x20 (fw_ready, request_mem, fw_mem_ready, fw_init_done, cal_done, client id
 *   0x4b4e454c), HOST_CAP 0x34 (num_clients 1, nm_modem 0x0e = cstate + internal sleep clock + PCIe global reset as for
 *   internal_sleep_clock chips, bdf_support 1, m3_support / m3_cache_support 1, cal_done 0, mem_cfg_mode 0, feature list
 *   PERST_NO_PULL | AUX_UC_SUPPORT = 0x50; no MLO), then the firmware's REQUEST_MEM indication 0x35 -> RESPOND_MEM 0x36
 *   (each segment of a supported type - host DDR 1, M3 dump 3, CALDB 4, pageable 9, LPASS shared 0xb - from the QMI arena,
 *   others with address 0, as ath12k), FW_MEM_READY 0x37 -> CAP 0x24 (chip / board / soc id, fw version, build id logged),
 *   BDF_DOWNLOAD 0x25 of regdb.bin (type 4) then board.bin (type ELF 1 or BIN 0 by its magic) in 6144 B segments (file id =
 *   the board id; total_size = the bytes left, as ath12k), M3_INFO 0x3C (m3.bin in the arena), AUX_UC_INFO 0x5A
 *   (aux_ucode.bin in the arena), QDSS_DOWNLOAD 0x44 (qdss.cfg: the WCN7860 feature list has no QDSS_CFG_MISS bit), then
 *   the FW_READY indication 0x38. STOP there: no WLAN_CFG / WLAN_MODE (ath12k sends them only after FW_READY, from core
 *   start), no WMI / HTC, no copy engine, no radio. Every message and every response / indication is logged with its TLVs.
 *   Transport: QRTR v1 DATA, node 1 port 0x4000 -> the server's node / port, on channel 20 (one TRE per message, the
 *   request at +0xfa000 of the 1 MB buffer); a received DATA packet with confirm_rx set is answered with RESUME_TX (+0xfc000).
 *   Files from md1 fw/: ath12k_regdb.bin, ath12k_board.bin, ath12k_m3.bin, ath12k_aux_ucode.bin, ath12k_qdss.cfg, each
 *   sha256-checked against our extraction (iceland-firmware WCN7860/hw2.0); a mismatch stops the handshake.
 * Device writes: none of a new register kind (channel 20 doorbells and the wake doorbell as 23e4h's HELLO); the device
 * DMA-writes into the REQUEST_MEM segments (host memory in the new QMI arena, bank 9 identity map - the RDDM table's kind).
 */
#define Q_TX            0xfa000u
#define Q_TXMAX         0x2000u
#define Q_CTL           0xfc000u
#define Q_PORT          0x4000u
#define Q_SEGMAX        52u
#define Q_DATA          6144u

static struct {
	int st, files;
	uint16_t txn, wtxn, wmsg;
	int wt;                         /* e4_now when the awaited request went out */
	bool got, ind_mem, ind_memready, ind_ready, ind_initdone, delayed, stopped;
	uint16_t res, err;
	uint8_t rb[2048];               /* the awaited response's TLVs */
	uint32_t rlen;
	uint8_t mb[2048];               /* the last REQUEST_MEM indication's TLVs */
	uint32_t mlen;
	uint32_t board_id, chip_id, chip_family, soc_id, fw_ver;
	const uint8_t *f;               /* the file being sent in segments */
	uint32_t flen, foff, fseg;
	uint16_t fmsg;
	uint8_t ftype;
	const char *fname;
	uint32_t sent, rcvd, resumes;
	vm_offset_t bar, buf;
} qw;
static uint8_t q_msg[Q_DATA + 256];

static const struct {
	const char *name, *sha;
} q_files[5] = {
	{ "ath12k_regdb.bin", "365026525f6a9a1ebf0668b8c61fb1300bfdb2450148e994b9a4ca66257e7e43" },
	{ "ath12k_board.bin", "355578ce4162b885c9371e8df7eac20bb4bcd28c8b9d11cf0bdd5114ec6cfe3c" },
	{ "ath12k_m3.bin", "c1a1295b1808ba204676c03967aea91effc5d85b55a9d269ba858c5e80c92b9c" },
	{ "ath12k_aux_ucode.bin", "4db9df6fdac982752f71c513f174da7e22307a769a9d49fd336b054919c9451e" },
	{ "ath12k_qdss.cfg", "4683d8683437a11172723dc5820801aaaf5eb082336875a7664142582cc90cbb" },
};

/* one firmware file from md1 fw/, sha256-checked; NULL (and the handshake stopped) if absent or different */
static const uint8_t *
q_file(int i, uint32_t *len)
{
	uint64_t size = 0;
	int disk = -1;
	const uint8_t *d = redwood_image_file("fw", q_files[i].name, &size, &disk);
	uint8_t dg[32];
	char hex[65];
	SHA256_CTX c;

	if (d == NULL || size == 0 || size > (16u << 20)) {
		say("icepcie: 46qm1 STOP: fw/%s not in md1 / md0 (or empty / too big)\n", q_files[i].name);
		qw.stopped = true;
		return NULL;
	}
	SHA256_Init(&c);
	SHA256_Update(&c, d, (size_t)size);
	SHA256_Final(dg, &c);
	for (int k = 0; k < 32; k++) {
		static const char h[] = "0123456789abcdef";
		hex[2 * k] = h[dg[k] >> 4];
		hex[2 * k + 1] = h[dg[k] & 15];
	}
	hex[64] = 0;
	if (strcmp(hex, q_files[i].sha) != 0) {
		say("icepcie: 46qm1 STOP: fw/%s (%llu B, md%d) sha256 %.16s... is not our extraction's %.16s...\n", q_files[i].name,
		    size, disk, hex, q_files[i].sha);
		qw.stopped = true;
		return NULL;
	}
	say("icepcie: 46qm1 file fw/%s: %llu B from md%d, sha256 %.16s... = our extraction's\n", q_files[i].name, size, disk, hex);
	*len = (uint32_t)size;
	return d;
}

/* bump allocation in the QMI arena: zeroed, aligned to the size's power of two (4 KB .. 2 MB); 0 = no room */
static uint64_t
q_alloc(uint32_t size, vm_offset_t *va)
{
	uint32_t a = 0x1000, off;

	while (a < size && a < (2u << 20)) {
		a <<= 1;
	}
	off = (q_used + a - 1) & ~(a - 1);
	if (q_va == 0 || size == 0 || off > Q_ARENA || size > Q_ARENA - off) {
		return 0;
	}
	q_used = off + ((size + 0xfffu) & ~0xfffu);
	bzero((void *)(q_va + off), size);
	if (va != NULL) {
		*va = q_va + off;
	}
	return q_pa + off;
}

/* TLV writers into q_msg (after the 7 B QMI header); they return the new offset */
static uint32_t
q_put(uint32_t o, uint8_t type, const void *v, uint32_t len)
{
	q_msg[o] = type;
	q_msg[o + 1] = (uint8_t)len;
	q_msg[o + 2] = (uint8_t)(len >> 8);
	memcpy(q_msg + o + 3, v, len);
	return o + 3 + len;
}

static uint32_t
q_u8(uint32_t o, uint8_t type, uint8_t v)
{
	return q_put(o, type, &v, 1);
}

static uint32_t
q_u32(uint32_t o, uint8_t type, uint32_t v)
{
	uint8_t b[4] = { (uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24) };
	return q_put(o, type, b, 4);
}

static uint32_t
q_u64(uint32_t o, uint8_t type, uint64_t v)
{
	uint8_t b[8];
	for (int i = 0; i < 8; i++) {
		b[i] = (uint8_t)(v >> (8 * i));
	}
	return q_put(o, type, b, 8);
}

/* the TLVs of a QMI body on one log line (type:len and up to 12 bytes each) */
static void
q_tlvlog(const char *what, const uint8_t *b, uint32_t len)
{
	char l[400];
	int o = 0;

	l[0] = 0;
	for (uint32_t i = 0; i + 3 <= len && o < (int)sizeof(l) - 48;) {
		uint32_t tl = b[i + 1] | (uint32_t)b[i + 2] << 8;
		o += snprintf(l + o, sizeof(l) - (size_t)o, " [%02x:%u", b[i], tl);
		for (uint32_t k = 0; k < tl && k < 12 && i + 3 + k < len; k++) {
			o += snprintf(l + o, sizeof(l) - (size_t)o, "%s%02x", k ? "" : " ", b[i + 3 + k]);
		}
		o += snprintf(l + o, sizeof(l) - (size_t)o, "%s]", tl > 12 ? ".." : "");
		i += 3 + tl;
	}
	say("icepcie: 46qm1 %s TLVs:%s\n", what, l);
}

static const uint8_t *
q_tlv(const uint8_t *b, uint32_t len, uint8_t type, uint32_t *tl)
{
	for (uint32_t i = 0; i + 3 <= len;) {
		uint32_t l = b[i + 1] | (uint32_t)b[i + 2] << 8;
		if (i + 3 + l > len) {
			break;
		}
		if (b[i] == type) {
			*tl = l;
			return b + i + 3;
		}
		i += 3 + l;
	}
	*tl = 0;
	return NULL;
}

/* a QRTR v1 packet on channel 20 from (node 1, port src): header, payload, 4 B padding */
static void
q_qrtr(uint32_t off, uint32_t type, uint32_t src, uint32_t dn, uint32_t dpt, const uint8_t *pl, uint32_t plen, const char *what)
{
	vm_offset_t buf = qw.buf, c = buf + 0x80000 + 44 * 20, t = buf + E4_TR20 + e4.w20 * 16;
	const uint32_t h[8] = { 1, type, 1, src, 0, plen, dn, dpt };
	uint32_t tot = 32 + ((plen + 3) & ~3u);

	for (uint32_t i = 0; i < 8; i++) {
		e2k_w32(buf + off + 4 * i, h[i]);
	}
	memcpy((void *)(buf + off + 32), pl, plen);
	for (uint32_t i = plen; i < ((plen + 3) & ~3u); i++) {
		*(volatile uint8_t *)(buf + off + 32 + i) = 0;
	}
	e2a_clean(buf + off, tot);
	e2k_w64(t, E2A_IOVA + off);
	e2k_w32(t + 8, tot);
	e2k_w32(t + 12, 0x00020200u);
	e2a_clean(t, 16);
	e4.w20 = (e4.w20 + 1) % E4_NTRE;
	e2k_w64(c + 36, E2A_IOVA + E4_TR20 + e4.w20 * 16);
	e2a_clean(c, 44);
	__asm__ volatile ("dsb sy" ::: "memory");
	e4_wake(qw.bar, 1);
	e4_db(qw.bar, e4.chdb + 8 * 20, E2A_IOVA + E4_TR20 + e4.w20 * 16, what, qw.sent < 6);
	e4_wake(qw.bar, 0);
}

/* a QMI request: body (TLVs) at q_msg + 7, len bytes; the response is awaited */
static void
q_req(uint16_t msg, uint32_t len, const char *name)
{
	qw.txn++;
	q_msg[0] = 0;                   /* request */
	q_msg[1] = (uint8_t)qw.txn;
	q_msg[2] = (uint8_t)(qw.txn >> 8);
	q_msg[3] = (uint8_t)msg;
	q_msg[4] = (uint8_t)(msg >> 8);
	q_msg[5] = (uint8_t)len;
	q_msg[6] = (uint8_t)(len >> 8);
	qw.wtxn = qw.txn;
	qw.wmsg = msg;
	qw.got = false;
	qw.wt = e4_now;
	qw.sent++;
	if ((msg != 0x25 && msg != 0x44) || qw.fseg == 0) {
		char what[64];
		snprintf(what, sizeof(what), "QMI %s", name);
		q_tlvlog(what, q_msg + 7, len);
	}
	say("icepcie: 46qm1 tx QMI request %s (msg %#06x, txn %u, %u B) -> node %u port %#x at +%d ms\n", name, msg, qw.txn, len + 7,
	    q_srv_node, q_srv_port, e4_now);
	q_qrtr(Q_TX, 1, Q_PORT, q_srv_node, q_srv_port, q_msg, len + 7, "channel 20 doorbell (QMI request)");
}

static void
q_rx(const volatile uint8_t *p, uint32_t len, uint32_t sn, uint32_t sp, uint32_t dp, uint32_t cf)
{
	static uint8_t b[2048];         /* not on the kernel stack */
	uint32_t n = len < sizeof(b) ? len : sizeof(b), mlen, tl;
	uint16_t txn, msg;
	const uint8_t *r;
	char what[80];

	for (uint32_t i = 0; i < n; i++) {
		b[i] = p[i];
	}
	qw.rcvd++;
	if (cf) {
		/* QRTR flow control: the sender wants RESUME_TX back (Linux qrtr_send_resume_tx) */
		const uint32_t w[5] = { 7, 1, dp, 0, 0 };
		uint8_t pl[20];
		memcpy(pl, w, sizeof(pl));
		qw.resumes++;
		q_qrtr(Q_CTL, 7, dp, sn, sp, pl, 20, "channel 20 doorbell (QRTR RESUME_TX)");
	}
	if (n < 7) {
		say("icepcie: 46qm1 rx DATA from node %u port %#x to port %#x: %u B, too short for QMI\n", sn, sp, dp, len);
		return;
	}
	txn = (uint16_t)(b[1] | b[2] << 8);
	msg = (uint16_t)(b[3] | b[4] << 8);
	mlen = b[5] | (uint32_t)b[6] << 8;
	if (mlen > n - 7) {
		mlen = n - 7;
	}
	say("icepcie: 46qm1 rx QMI %s msg %#06x txn %u, %u B from node %u port %#x%s at +%d ms\n", b[0] == 2 ? "response" :
	    b[0] == 4 ? "INDICATION" : b[0] == 0 ? "request" : "?", msg, txn, mlen, sn, sp, cf ? " (confirm_rx: RESUME_TX sent)" : "",
	    e4_now);
	snprintf(what, sizeof(what), "rx msg %#06x", msg);
	if (!(msg == 0x25 || msg == 0x44) || qw.fseg <= 1 || b[0] != 2) {
		q_tlvlog(what, b + 7, mlen);
	}
	if (b[0] == 2) {
		r = q_tlv(b + 7, mlen, 0x02, &tl);
		if (txn == qw.wtxn && msg == qw.wmsg) {
			qw.res = r != NULL && tl >= 4 ? (uint16_t)(r[0] | r[1] << 8) : 0xffff;
			qw.err = r != NULL && tl >= 4 ? (uint16_t)(r[2] | r[3] << 8) : 0xffff;
			memcpy(qw.rb, b + 7, mlen);
			qw.rlen = mlen;
			qw.got = true;
		} else {
			say("icepcie: 46qm1 response txn %u msg %#x is not the awaited one (txn %u msg %#x): ignored\n", txn, msg, qw.wtxn,
			    qw.wmsg);
		}
	} else if (b[0] == 4) {
		if (msg == 0x35) {
			memcpy(qw.mb, b + 7, mlen);
			qw.mlen = mlen;
			qw.ind_mem = true;
		} else if (msg == 0x37) {
			qw.ind_memready = true;
		} else if (msg == 0x38) {
			qw.ind_ready = true;
			say("icepcie: 46qm1 FW_READY indication received at +%d ms\n", e4_now);
		} else if (msg == 0x39 || msg == 0x3e) {
			qw.ind_initdone = true;
		}
	}
}

/* REQUEST_MEM: the segments from the arena (or none: "delayed", the firmware then asks again in smaller chunks) */
static void
q_respond_mem(void)
{
	uint32_t tl, cnt, o = 7, need = 0, so;
	const uint8_t *s = q_tlv(qw.mb, qw.mlen, 0x01, &tl), *e;
	bool ok = true;

	if (s == NULL || tl < 1) {
		say("icepcie: 46qm1 STOP: REQUEST_MEM without its segment TLV\n");
		qw.stopped = true;
		return;
	}
	cnt = s[0];
	if (cnt > Q_SEGMAX) {
		cnt = Q_SEGMAX;
	}
	/* first pass: sizes, types (each segment: u32 size, u32 type, u8 mem_cfg_len, mem_cfg_len x 13 B) */
	e = s + 1;
	for (uint32_t i = 0; i < cnt && e + 9 <= s + tl; i++) {
		uint32_t size = e[0] | e[1] << 8 | e[2] << 16 | (uint32_t)e[3] << 24, type = e[4] | e[5] << 8 | e[6] << 16 |
		    (uint32_t)e[7] << 24, ncfg = e[8];
		say("icepcie: 46qm1 REQUEST_MEM segment %u: type %u (%s) size %u B (%u KB), %u mem_cfg\n", i, type, type == 1 ? "host DDR" :
		    type == 2 ? "BDF" : type == 3 ? "M3 dump" : type == 4 ? "CALDB" : type == 8 ? "MLO global" : type == 9 ? "pageable" :
		    type == 0xb ? "LPASS shared" : "?", size, size >> 10, ncfg);
		if (type == 1 || type == 3 || type == 4 || type == 9 || type == 0xb) {
			need += ((size + 0x1fffffu) & ~0x1fffffu);
		}
		e += 9 + 13 * ncfg;
	}
	if (need > Q_ARENA - q_used) {
		ok = false;
	}
	q_msg[o] = 0x01;
	so = o + 3;
	q_msg[so] = ok ? (uint8_t)cnt : 0;
	o = so + 1;
	e = s + 1;
	for (uint32_t i = 0; ok && i < cnt && e + 9 <= s + tl; i++) {
		uint32_t size = e[0] | e[1] << 8 | e[2] << 16 | (uint32_t)e[3] << 24, type = e[4] | e[5] << 8 | e[6] << 16 |
		    (uint32_t)e[7] << 24, ncfg = e[8];
		uint64_t a = 0;
		if (type == 1 || type == 3 || type == 4 || type == 9 || type == 0xb) {
			a = q_alloc(size, NULL);
		}
		if (type == 1 && a != 0 && qm_ddr_pa == 0) {
			qm_ddr_pa = a;
			qm_ddr_size = size;
		}
		say("icepcie: 46qm1 RESPOND_MEM segment %u: type %u size %u B at IOVA %#llx%s\n", i, type, size, a,
		    a == 0 ? " (not a type the host provides: address 0, as ath12k)" : "");
		for (int k = 0; k < 8; k++) {
			q_msg[o++] = (uint8_t)(a >> (8 * k));
		}
		for (int k = 0; k < 4; k++) {
			q_msg[o++] = (uint8_t)(size >> (8 * k));
		}
		for (int k = 0; k < 4; k++) {
			q_msg[o++] = (uint8_t)(type >> (8 * k));
		}
		q_msg[o++] = 0;                 /* restore */
		e += 9 + 13 * ncfg;
	}
	q_msg[8] = (uint8_t)(o - so);
	q_msg[9] = (uint8_t)((o - so) >> 8);
	qw.delayed = !ok;
	say("icepcie: 46qm1 RESPOND_MEM: %s (%u segments, arena used %u of %u KB)\n", ok ? "all segments given" :
	    "DELAYED (0 segments: not enough arena; the firmware asks again in smaller chunks)", ok ? cnt : 0, q_used >> 10,
	    Q_ARENA >> 10);
	q_req(0x36, o - 7, "RESPOND_MEM");
}

/*
 * scan136 46cn2b: at a firmware crash, do the read-only pages of the firmware's paging store (host DDR segment, type 1: the
 * ELF part of amss.bin at its file offsets, as UniXNU's ath12k notes describe) still equal the file? Counts only: per ELF
 * load segment without write permission, pages compared / differing, the first differing page offset. No bytes logged.
 */
static void
qm_page_check(const char *when)
{
	const uint8_t *e = e3_img;
	uint32_t phoff, phnum, phes, tot = 0, bad = 0, lines = 0;

	if (e == NULL || e3_img_len < 0x34 || memcmp(e, "\177ELF", 4) != 0 || qm_ddr_pa < q_pa || q_va == 0 || qm_ddr_size == 0 ||
	    qm_ddr_pa + qm_ddr_size > q_pa + Q_ARENA) {
		say("icepcie: 46cn2b page check %s: not possible (image %s, host DDR segment %s)\n", when, e ? "kept" : "not kept",
		    qm_ddr_pa ? "known" : "not given");
		return;
	}
	phoff = e[0x1c] | (uint32_t)e[0x1d] << 8 | (uint32_t)e[0x1e] << 16 | (uint32_t)e[0x1f] << 24;
	phes = e[0x2a] | (uint32_t)e[0x2b] << 8;
	phnum = e[0x2c] | (uint32_t)e[0x2d] << 8;
	for (uint32_t i = 0; i < phnum && i < 64 && (uint64_t)phoff + (uint64_t)(i + 1) * phes <= e3_img_len; i++) {
		const uint8_t *p = e + phoff + i * phes;
		uint32_t type = p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24;
		uint32_t off = p[4] | (uint32_t)p[5] << 8 | (uint32_t)p[6] << 16 | (uint32_t)p[7] << 24;
		uint32_t va = p[8] | (uint32_t)p[9] << 8 | (uint32_t)p[10] << 16 | (uint32_t)p[11] << 24;
		uint32_t fsz = p[16] | (uint32_t)p[17] << 8 | (uint32_t)p[18] << 16 | (uint32_t)p[19] << 24;
		uint32_t fl = p[24] | (uint32_t)p[25] << 8 | (uint32_t)p[26] << 16 | (uint32_t)p[27] << 24;
		uint32_t n = 0, d = 0, first = ~0u;
		if (type != 1 || fsz < 0x1000 || (fl & 2) || (fl & 5) == 0) {
			continue;
		}
		for (uint32_t o = (off + 0xfff) & ~0xfffu; o + 0x1000 <= off + fsz && o + 0x1000 <= qm_ddr_size &&
		    (uint64_t)o + 0x1000 <= e3_img_len; o += 0x1000) {
			n++;
			if (memcmp((const void *)(q_va + (vm_offset_t)(qm_ddr_pa - q_pa) + o), e + o, 0x1000) != 0) {
				if (d++ == 0) {
					first = o;
				}
			}
		}
		tot += n;
		bad += d;
		if (n && lines < 12) {
			lines++;
			say("icepcie: 46cn2b page check %s: ELF segment %u (va %#x, flags %#x, offset %#x, %u KB): %u pages, %u differ "
			    "(first at offset %#x)\n", when, i, va, fl, off, fsz >> 10, n, d, first);
		}
	}
	say("icepcie: 46cn2b page check %s: %u of %u read-only pages of the paging store differ from amss.bin (store %u KB)\n", when,
	    bad, tot, qm_ddr_size >> 10);
}

/*
 * scan139 46cn2p (icepcie_qmi=17, owner-approved read-only probe, 3 Nov 2026): where does the firmware's pager (DLpager)
 * get its pages from? (1) the type-1 store's layout: all-zero pages, and for every 16th page of each paged code segment
 * (ELF flag 0x100000) whether its 4 KB appear anywhere in the store (4 KB-aligned) - hit offsets; (2) the BHIe image in our
 * e3 arena against amss.bin: differing pages, and the page of the 46cn2a-2e crash (ELF offset 0x2b9000). Counts and
 * offsets only, no bytes.
 */
#define QP_CRASH_OFF    0x2b9000u
static void
qm_probe(const char *when)
{
	const uint8_t *e = e3_img;
	const volatile uint8_t *st;
	uint32_t pages, zero = 0, phoff, phnum, phes, samples = 0, hits = 0, lines = 0, ediff = 0, enp, first = ~0u;
	bool crash_ok = false;

	if (e == NULL || e3_img_len < 0x34 || memcmp(e, "\177ELF", 4) != 0 || qm_ddr_pa < q_pa || q_va == 0 || qm_ddr_size == 0 ||
	    qm_ddr_pa + qm_ddr_size > q_pa + Q_ARENA || e3_va == 0) {
		say("icepcie: 46cn2p probe %s: not possible (image %s, store %s)\n", when, e ? "kept" : "not kept", qm_ddr_pa ? "known" :
		    "not given");
		return;
	}
	st = (const volatile uint8_t *)(q_va + (vm_offset_t)(qm_ddr_pa - q_pa));
	pages = qm_ddr_size / 0x1000;
	/* (1a) all-zero pages of the store */
	for (uint32_t p = 0; p < pages; p++) {
		const volatile uint64_t *w = (const volatile uint64_t *)(st + (vm_offset_t)p * 0x1000);
		uint64_t acc = 0;
		for (uint32_t i = 0; i < 512 && acc == 0; i++) {
			acc |= w[i];
		}
		zero += acc == 0;
	}
	/* (1b) samples of the paged code segments, searched in the store */
	phoff = e[0x1c] | (uint32_t)e[0x1d] << 8 | (uint32_t)e[0x1e] << 16 | (uint32_t)e[0x1f] << 24;
	phes = e[0x2a] | (uint32_t)e[0x2b] << 8;
	phnum = e[0x2c] | (uint32_t)e[0x2d] << 8;
	for (uint32_t i = 0; i < phnum && i < 64 && (uint64_t)phoff + (uint64_t)(i + 1) * phes <= e3_img_len; i++) {
		const uint8_t *ph = e + phoff + i * phes;
		uint32_t type = ph[0] | (uint32_t)ph[1] << 8, off = ph[4] | (uint32_t)ph[5] << 8 | (uint32_t)ph[6] << 16 | (uint32_t)ph[7] << 24;
		uint32_t fsz = ph[16] | (uint32_t)ph[17] << 8 | (uint32_t)ph[18] << 16 | (uint32_t)ph[19] << 24;
		uint32_t fl = ph[24] | (uint32_t)ph[25] << 8 | (uint32_t)ph[26] << 16 | (uint32_t)ph[27] << 24;
		if (type != 1 || !(fl & 0x100000u) || (fl & 2) || fsz < 0x1000) {
			continue;
		}
		for (uint32_t k = 0; (uint64_t)off + (uint64_t)(k + 1) * 0x1000 <= (uint64_t)off + fsz && (uint64_t)off + (uint64_t)(k + 1) *
		    0x1000 <= e3_img_len; k += 16) {
			const uint8_t *pg = e + off + k * 0x1000;
			uint32_t at = ~0u;
			samples++;
			for (uint32_t p = 0; p < pages; p++) {
				const volatile uint8_t *s = st + (vm_offset_t)p * 0x1000;
				uint32_t b = 0;
				while (b < 64 && s[b] == pg[b]) {
					b++;
				}
				if (b == 64 && memcmp((const void *)(q_va + (vm_offset_t)(qm_ddr_pa - q_pa) + (vm_offset_t)p * 0x1000), pg, 0x1000) ==
				    0) {
					at = p * 0x1000;
					break;
				}
			}
			if (at != ~0u) {
				hits++;
				if (lines < 6) {
					lines++;
					say("icepcie: 46cn2p probe %s: ELF segment %u page %u (file offset %#x) found in the store at %#x\n", when, i, k,
					    off + k * 0x1000, at);
				}
			}
		}
	}
	/* (2) the BHIe image in the e3 arena against the file */
	enp = (uint32_t)(e3_img_len / 0x1000);
	for (uint32_t p = 0; p < enp; p++) {
		if (memcmp((const void *)(e3_va + (vm_offset_t)p * 0x1000), e + (vm_offset_t)p * 0x1000, 0x1000) != 0) {
			if (ediff++ == 0) {
				first = p * 0x1000;
			}
		}
	}
	if ((uint64_t)QP_CRASH_OFF + 0x1000 <= e3_img_len) {
		crash_ok = memcmp((const void *)(e3_va + QP_CRASH_OFF), e + QP_CRASH_OFF, 0x1000) == 0;
	}
	say("icepcie: 46cn2p probe %s: store %u pages, %u all-zero; %u of %u sampled paged-code pages found in the store; BHIe image "
	    "in the e3 arena: %u of %u pages differ from amss.bin (first %#x), the crash page (ELF %#x) %s\n", when, pages, zero, hits,
	    samples, ediff, enp, first, QP_CRASH_OFF, crash_ok ? "intact" : "DIFFERS");
}

/* scan139 46cn2p: the IOMMU around the frame - bank 9 FSR / FAR / FSYNR and the global fault registers (reads only) */
static void
qm_smmu(const char *when)
{
	uint32_t fsr;

	if (e5_cb == 0) {
		say("icepcie: 46cn2p smmu %s: bank 9 not mapped\n", when);
		return;
	}
	fsr = io_rd(e5_cb, 0x58);
	say("icepcie: 46cn2p smmu %s: bank 9 FSR %08x (fault bits %08x) FAR %08x_%08x FSYNR0 %08x FSYNR1 %08x; global GFSR %08x GFAR "
	    "%08x_%08x GFSYNR0 %08x GFSYNR1 %08x\n", when, fsr, fsr & ~0x600u, io_rd(e5_cb, 0x64), io_rd(e5_cb, 0x60), io_rd(e5_cb, 0x68),
	    io_rd(e5_cb, 0x6c), e5_gr0 ? io_rd(e5_gr0, 0x48) : 0, e5_gr0 ? io_rd(e5_gr0, 0x44) : 0, e5_gr0 ? io_rd(e5_gr0, 0x40) : 0,
	    e5_gr0 ? io_rd(e5_gr0, 0x50) : 0, e5_gr0 ? io_rd(e5_gr0, 0x54) : 0);
}

/* the next segment of the file being downloaded (BDF_DOWNLOAD 0x25 / QDSS_DOWNLOAD 0x44) */
static void
q_seg(void)
{
	uint32_t o = 7, n = qw.flen - qw.foff > Q_DATA ? Q_DATA : qw.flen - qw.foff;
	uint8_t end = qw.foff + n >= qw.flen;

	if (qw.fmsg == 0x25) {
		o = q_u8(o, 0x01, 1);
		o = q_u32(o, 0x10, qw.board_id);
		o = q_u32(o, 0x11, qw.flen - qw.foff);
		o = q_u32(o, 0x12, qw.fseg);
		q_msg[o] = 0x13;
		q_msg[o + 1] = (uint8_t)(n + 2);
		q_msg[o + 2] = (uint8_t)((n + 2) >> 8);
		q_msg[o + 3] = (uint8_t)n;
		q_msg[o + 4] = (uint8_t)(n >> 8);
		memcpy(q_msg + o + 5, qw.f + qw.foff, n);
		o += 5 + n;
		o = q_u8(o, 0x14, end);
		o = q_u8(o, 0x15, qw.ftype);
	} else {
		o = q_u32(o, 0x10, qw.flen - qw.foff);
		o = q_u32(o, 0x11, qw.fseg);
		q_msg[o] = 0x12;
		q_msg[o + 1] = (uint8_t)(n + 2);
		q_msg[o + 2] = (uint8_t)((n + 2) >> 8);
		q_msg[o + 3] = (uint8_t)n;
		q_msg[o + 4] = (uint8_t)(n >> 8);
		memcpy(q_msg + o + 5, qw.f + qw.foff, n);
		o += 5 + n;
		o = q_u8(o, 0x13, end);
	}
	say("icepcie: 46qm1 %s %s segment %u: bytes %u..%u of %u%s\n", qw.fmsg == 0x25 ? "BDF_DOWNLOAD" : "QDSS_DOWNLOAD", qw.fname, qw.fseg,
	    qw.foff, qw.foff + n - 1, qw.flen, end ? " (end)" : "");
	qw.foff += n;
	q_req(qw.fmsg, o - 7, qw.fmsg == 0x25 ? "BDF_DOWNLOAD" : "QDSS_DOWNLOAD");
	qw.fseg++;
}

static bool
q_file_start(int i, uint16_t msg, int type)
{
	uint32_t len = 0;
	const uint8_t *d = q_file(i, &len);

	if (d == NULL) {
		return false;
	}
	if (i == 1 && len > 256u * 1024) {
		len = 256u * 1024;              /* ath12k: min(board_size 256 KB, file) */
	}
	qw.f = d;
	qw.flen = len;
	qw.foff = 0;
	qw.fseg = 0;
	qw.fmsg = msg;
	qw.fname = q_files[i].name;
	qw.ftype = type < 0 ? (len >= 4 && d[0] == 0x7f && d[1] == 'E' && d[2] == 'L' && d[3] == 'F' ? 1 : 0) : (uint8_t)type;
	if (msg == 0x25) {
		say("icepcie: 46qm1 %s: bdf_type %u (%s), %u B, file id (board id) %#x\n", qw.fname, qw.ftype, qw.ftype == 4 ? "REGDB" :
		    qw.ftype == 1 ? "ELF" : "BIN", len, qw.board_id);
	}
	q_seg();
	return true;
}

/* a blob the firmware fetches itself (M3_INFO 0x3C / AUX_UC_INFO 0x5A): into the arena, address + size sent */
static bool
q_blob(int i, uint16_t msg, const char *name)
{
	uint32_t len = 0, o = 7;
	const uint8_t *d = q_file(i, &len);
	vm_offset_t va = 0;
	uint64_t a;

	if (d == NULL) {
		return false;
	}
	a = q_alloc(len, &va);
	if (a == 0) {
		say("icepcie: 46qm1 STOP: no arena room for %s (%u B)\n", q_files[i].name, len);
		qw.stopped = true;
		return false;
	}
	memcpy((void *)va, d, len);
	e2a_clean(va, len);
	say("icepcie: 46qm1 %s: %s %u B at IOVA %#llx\n", name, q_files[i].name, len, a);
	o = q_u64(o, 0x01, a);
	o = q_u32(o, 0x02, len);
	q_req(msg, o - 7, name);
	return true;
}

static void
q_capdecode(void)
{
	uint32_t tl;
	const uint8_t *v;
	char s[132];

	if ((v = q_tlv(qw.rb, qw.rlen, 0x10, &tl)) != NULL && tl >= 8) {
		qw.chip_id = e4_le32(v);
		qw.chip_family = e4_le32(v + 4);
	}
	if ((v = q_tlv(qw.rb, qw.rlen, 0x11, &tl)) != NULL && tl >= 4) {
		qw.board_id = e4_le32(v);
	}
	if ((v = q_tlv(qw.rb, qw.rlen, 0x12, &tl)) != NULL && tl >= 4) {
		qw.soc_id = e4_le32(v);
	}
	s[0] = 0;
	if ((v = q_tlv(qw.rb, qw.rlen, 0x13, &tl)) != NULL && tl >= 4) {
		uint32_t k = 0;
		qw.fw_ver = e4_le32(v);
		/* then the build timestamp: a length byte and the characters */
		for (uint32_t i = 5; i < tl && k < 40; i++) {
			s[k++] = v[i] >= 0x20 && v[i] < 0x7f ? (char)v[i] : '.';
		}
		s[k] = 0;
	}
	say("icepcie: 46qm1 CAP: chip id %#x family %#x, board id %#x, soc id %#x, fw version %#x, build timestamp '%s'\n", qw.chip_id,
	    qw.chip_family, qw.board_id, qw.soc_id, qw.fw_ver, s);
	if ((v = q_tlv(qw.rb, qw.rlen, 0x14, &tl)) != NULL) {
		uint32_t k = 0;
		for (uint32_t i = 0; i < tl && k < 128; i++) {
			s[k++] = v[i] >= 0x20 && v[i] < 0x7f ? (char)v[i] : '.';
		}
		s[k] = 0;
		say("icepcie: 46qm1 CAP: fw build id '%s'\n", s);
	}
}

/*
 * ---- scan83, icepcie_qmi=3 (kit 46wm1): the host copy engines, HTC and the first WMI events ----------------------------
 * The WCN7860's copy engines as ath12k drives a WCN7850-class chip (ce.c, wifi7/ce.c, hal.c, wifi7/hal.c,
 * wifi7/hal_qcc2072.c, htc.c - read as references only, no code taken; OpenBSD qwz(4), ISC, for the approach):
 *   rings (host memory in the QMI arena, IOVA == PA): CE0 src 16 x 16 B (HTC control out), CE1 dst 512 x 8 B + status
 *   512 x 16 B (HTT / HTC in), CE2 dst 64 + status 64 (WMI / HTC control in), CE3 src 32 (WMI out), CE4 src 2048 x 16 B
 *   (HTT out; set up, unused). Receive buffers 2 KB each (CE1 510, CE2 62 posted, as ath12k: nentries - 2).
 *   SRNG registers (NEW WRITE KIND, the owner's go "Yes for all"), through the BAR window, each logged with its read-back:
 *     src-type ring (CE src, CE dst) at R0 = CE base (src 0x1b80000 / dst 0x1b81000 + 0x2000 n): +0 BASE_LSB = ring
 *     address, +4 BASE_MSB = address bits 39:32 | (entry dwords x entries) << 8, +8 ID = entry dwords, +0x30 / +0x34
 *     consumer interrupt setup = 0, +0x1c / +0x20 TP_ADDR = the ring's word in our rdp page, HP (+0x400) = TP (+0x404) = 0,
 *     +0x10 MISC = 0x42 (SRNG_ENABLE | MSI_LOOPCNT_DISABLE); CE dst also +0xb0 DEST_CTRL max length = 2048.
 *     CE dst status ring at R0 = CE dst base + 0x58: +0 / +4 base, +8 ID = ring id << 8 | 4, +0x24 producer interrupt
 *     setup = 0, +0x14 / +0x18 HP_ADDR = its rdp word, HP (+0x408) = TP (+0x40c) = 0, +0x10 MISC = 0x40 (SRNG_ENABLE).
 *   No MSI on these rings (the host polls). Head / tail pointer updates afterwards go to the shadow registers (BAR0 +
 *   0x8fc + 4 i, i as in WLAN_CFG's shadow_reg_v3 list), the device's pointers are read from the rdp page.
 *   The device wake is held (1) from the ring setup to the end of the watch (as 45wf2h's: harmless there).
 *   HTC: wait for READY on EP0 (credits), connect WMI_CONTROL (0x100) with all credits, SETUP_COMPLETE_EX; then every
 *   message on the WMI endpoint is logged: SERVICE_READY (0x1) decoded, its memory requests listed, SERVICE_READY_EXT
 *   (0x4009) / EXT2 (0x4022) / READY (0x2) and any other event as TLV tags / lengths. NO WMI command is sent (WMI_INIT
 *   is 46wm2's), no MAC address appears before READY (and only masked then).
 */
#define W_NCE           5
#define W_NSH           7
#define W_RXSZ          2048u
#define W_CE_SRC(n)     (0x01b80000u + 0x2000u * (n))
#define W_CE_DST(n)     (0x01b81000u + 0x2000u * (n))

static const struct {
	uint8_t ce, src, dst;           /* entries (0 = none) as log2 */
	uint16_t nsrc, ndst;
} w_cfg[W_NCE] = { { 0, 1, 0, 16, 0 }, { 1, 0, 1, 0, 512 }, { 2, 0, 1, 0, 64 }, { 3, 1, 0, 32, 0 }, { 4, 1, 0, 2048, 0 } };

static struct {
	bool up;
	uint64_t rdp_pa;
	vm_offset_t rdp;
	struct {
		uint64_t pa;
		vm_offset_t va;
		uint32_t n, esz, hp, tp;        /* hp / tp in dwords, as the hardware counts them */
		int sh;                         /* shadow index */
	} src[W_NCE], dst[W_NCE], sts[W_NCE];
	uint64_t rxpa[W_NCE], txpa[W_NCE];
	vm_offset_t rxva[W_NCE], txva[W_NCE];
	uint32_t credits, credit_size, max_ep, wmi_eid, wmi_maxlen, seq[8], rx[W_NCE], ev, htc_st;
	bool ready, conn, svc_ready, svc_ext, svc_ext2, wmi_ready;
	/* scan87: WMI_INIT / READY (46wm2) and the scans (46sc1) */
	uint32_t wcred, wsent, pdev_id, pdev_bands, rf_chains, ready_status, hwmode_st, reg_ev, scan_ev, mgmt_rx;
	bool pdev_seen, hwmode_resp, scan_started, scan_done, scan_failed;
	uint8_t mac[6];                 /* READY's address: kept for VDEV_CREATE, never logged beyond its last 2 bytes */
	uint32_t scan_phase;            /* 1 passive, 2 active */
	/* scan90 46sc2: the HTT endpoint (connected before WMI, as ath12k_core_start) and its version exchange */
	uint32_t htt_eid, htt_maj, htt_min, htt_rx;
	bool htt_conn, htt_ver;
	struct {
		uint32_t bss;           /* 32-bit hash of the BSSID (the address itself is not kept) */
		uint16_t freq, ssid_h;
		int16_t rssi;
		uint8_t ssid_len, phases, frames;
	} bss[96];
	uint32_t nbss;
} wm;

/*
 * scan135 46cn2a: the pdev id our pdev-targeted WMI commands carry (PDEV_SET_PARAM, SCAN_CHAN_LIST, VDEV_CREATE,
 * STOP_SCAN, SET_CURRENT_COUNTRY) and the TCL metadata's: 0, as Linux ath12k sends on this chip (Fedora trace of
 * 2 Nov 2026), not the MAC_PHY_CAPABILITIES' pdev id 1 that 46cn1a-46cn1a5 used (the vdev then had no chains: status 8)
 */
#define W_PDEV (q_on >= 14 ? 0u : wm.pdev_id)

/* FNV-1a, for the masked SSID / BSSID labels (privacy: never the names or addresses themselves) */
static uint32_t
w_hash(const volatile uint8_t *p, uint32_t n)
{
	uint32_t h = 0x811c9dc5u;

	for (uint32_t i = 0; i < n; i++) {
		h = (h ^ p[i]) * 0x01000193u;
	}
	return h;
}

/* the target register shadow index i stands for (WLAN_CFG's list): CE0 src HP, CE1 dst HP + status TP, CE2 dst HP +
 * status TP, CE3 src HP, CE4 src HP */
static uint32_t
w_shadow_target(int i)
{
	static const uint32_t t[W_NSH] = { 0x01b80000u + 0x400, 0x01b83000u + 0x400, 0x01b83000u + 0x40c, 0x01b85000u + 0x400,
		                           0x01b85000u + 0x40c, 0x01b86000u + 0x400, 0x01b88000u + 0x400 };
	return t[i];
}

static void
w_shadow(int i, uint32_t v)
{
	*(volatile uint32_t *)(e2_bar1m + 0x8fc + 4 * (uint32_t)i) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static uint32_t
w_rdp(uint32_t ring_id)
{
	return *(volatile uint32_t *)(wm.rdp + 4 * ring_id);
}

/* one src-type ring (CE src or CE dst: the host produces) */
static void
w_src_ring(const char *what, uint32_t r0, uint32_t ring_id, uint64_t pa, uint32_t n, uint32_t esz)
{
	char nm[48];

	snprintf(nm, sizeof(nm), "%s BASE_LSB", what);
	e2_wr(nm, r0 + 0x00, (uint32_t)pa);
	snprintf(nm, sizeof(nm), "%s BASE_MSB", what);
	e2_wr(nm, r0 + 0x04, (uint32_t)((pa >> 32) & 0xff) | ((esz * n) << 8));
	snprintf(nm, sizeof(nm), "%s ID", what);
	e2_wr(nm, r0 + 0x08, esz);
	snprintf(nm, sizeof(nm), "%s CONSR_INT_IX0", what);
	e2_wr(nm, r0 + 0x30, 0);
	snprintf(nm, sizeof(nm), "%s CONSR_INT_IX1", what);
	e2_wr(nm, r0 + 0x34, 0);
	snprintf(nm, sizeof(nm), "%s TP_ADDR_LSB", what);
	e2_wr(nm, r0 + 0x1c, (uint32_t)(wm.rdp_pa + 4 * ring_id));
	snprintf(nm, sizeof(nm), "%s TP_ADDR_MSB", what);
	e2_wr(nm, r0 + 0x20, (uint32_t)((wm.rdp_pa + 4 * ring_id) >> 32));
	snprintf(nm, sizeof(nm), "%s HP", what);
	e2_wr(nm, (r0 & ~0xfffu) + 0x400, 0);
	snprintf(nm, sizeof(nm), "%s TP", what);
	e2_wr(nm, (r0 & ~0xfffu) + 0x404, 0);
	*(volatile uint32_t *)(wm.rdp + 4 * ring_id) = 0;
	snprintf(nm, sizeof(nm), "%s MISC", what);
	e2_wr(nm, r0 + 0x10, 0x42);
}

static bool
w_ce_setup(void)
{
	static const int shidx[W_NCE][2] = { { 0, -1 }, { 1, 2 }, { 3, 4 }, { 5, -1 }, { 6, -1 } };
	vm_offset_t va;

	if (e2_bar1m == 0) {
		say("icepcie: 46wm1 STOP: BAR0 window not mapped\n");
		return false;
	}
	bzero(&wm, sizeof(wm));
	wm.rdp_pa = q_alloc(0x1000, &wm.rdp);
	if (wm.rdp_pa == 0) {
		say("icepcie: 46wm1 STOP: no arena room\n");
		return false;
	}
	w_held = true;
	e4_wake(qw.bar, 1);
	say("icepcie: 46wm1 copy engines: device wake held; rdp page at IOVA %#llx; shadow registers at BAR0 +0x8fc\n", wm.rdp_pa);
	for (int i = 0; i < W_NCE; i++) {
		uint32_t c = w_cfg[i].ce;
		char what[24];
		if (w_cfg[i].src) {
			wm.src[i].n = w_cfg[i].nsrc;
			wm.src[i].esz = 4;
			wm.src[i].pa = q_alloc(wm.src[i].n * 16, &wm.src[i].va);
			/* transmit buffers for CE0 / CE3 only (CE4, HTT, is set up but not used in this stage) */
			wm.txpa[i] = c == 4 && q_on < 6 ? 1 : q_alloc(wm.src[i].n * W_RXSZ, &wm.txva[i]);  /* scan90: CE4 (HTT) too */
			wm.src[i].sh = shidx[i][0];
			if (wm.src[i].pa == 0 || wm.txpa[i] == 0) {
				say("icepcie: 46wm1 STOP: no arena room for CE%u src\n", c);
				return false;
			}
			snprintf(what, sizeof(what), "CE%u src", c);
			w_src_ring(what, W_CE_SRC(c), 64 + c, wm.src[i].pa, wm.src[i].n, 4);
			say("icepcie: 46wm1 CE%u src ring: %u x 16 B at IOVA %#llx, tx buffers at %#llx, shadow %d (target %#x)\n", c,
			    wm.src[i].n, wm.src[i].pa, wm.txpa[i], wm.src[i].sh, w_shadow_target(wm.src[i].sh));
		}
		if (w_cfg[i].dst) {
			uint32_t n = w_cfg[i].ndst, r0 = W_CE_DST(c) + 0x58, v;
			wm.dst[i].n = n;
			wm.dst[i].esz = 2;
			wm.sts[i].n = n;
			wm.sts[i].esz = 4;
			wm.dst[i].pa = q_alloc(n * 8, &wm.dst[i].va);
			wm.sts[i].pa = q_alloc(n * 16, &wm.sts[i].va);
			wm.rxpa[i] = q_alloc(n * W_RXSZ, &wm.rxva[i]);
			wm.dst[i].sh = shidx[i][0];
			wm.sts[i].sh = shidx[i][1];
			if (wm.dst[i].pa == 0 || wm.sts[i].pa == 0 || wm.rxpa[i] == 0) {
				say("icepcie: 46wm1 STOP: no arena room for CE%u dst\n", c);
				return false;
			}
			snprintf(what, sizeof(what), "CE%u dst", c);
			w_src_ring(what, W_CE_DST(c), 81 + c, wm.dst[i].pa, n, 2);
			v = e2_rd(W_CE_DST(c) + 0xb0);
			snprintf(what, sizeof(what), "CE%u DEST_CTRL", c);
			e2_wr(what, W_CE_DST(c) + 0xb0, (v & ~0xffffu) | W_RXSZ);
			/* the dst status ring (the device produces) */
			e2_wr("CE dst status BASE_LSB", r0 + 0x00, (uint32_t)wm.sts[i].pa);
			e2_wr("CE dst status BASE_MSB", r0 + 0x04, (uint32_t)((wm.sts[i].pa >> 32) & 0xff) | ((4 * n) << 8));
			e2_wr("CE dst status ID", r0 + 0x08, (100 + c) << 8 | 4);
			e2_wr("CE dst status PRDR_INT", r0 + 0x24, 0);
			e2_wr("CE dst status HP_ADDR_LSB", r0 + 0x14, (uint32_t)(wm.rdp_pa + 4 * (100 + c)));
			e2_wr("CE dst status HP_ADDR_MSB", r0 + 0x18, (uint32_t)((wm.rdp_pa + 4 * (100 + c)) >> 32));
			e2_wr("CE dst status HP", W_CE_DST(c) + 0x408, 0);
			e2_wr("CE dst status TP", W_CE_DST(c) + 0x40c, 0);
			*(volatile uint32_t *)(wm.rdp + 4 * (100 + c)) = 0;
			e2_wr("CE dst status MISC", r0 + 0x10, 0x40);
			/* receive buffers: slot k always holds buffer k; n - 2 posted */
			for (uint32_t k = 0; k < n - 2; k++) {
				vm_offset_t d = wm.dst[i].va + 8 * k;
				uint64_t b = wm.rxpa[i] + (uint64_t)k * W_RXSZ;
				*(volatile uint32_t *)d = (uint32_t)b;
				*(volatile uint32_t *)(d + 4) = (uint32_t)((b >> 32) & 0xff);
			}
			__asm__ volatile ("dsb sy" ::: "memory");
			wm.dst[i].hp = 2 * (n - 2);
			w_shadow(wm.dst[i].sh, wm.dst[i].hp);
			say("icepcie: 46wm1 CE%u dst ring %u x 8 B at %#llx (%u buffers of %u B from %#llx posted: HP %u via shadow %d), "
			    "status ring %u x 16 B at %#llx (TP via shadow %d)\n", c, n, wm.dst[i].pa, n - 2, W_RXSZ, wm.rxpa[i],
			    wm.dst[i].hp, wm.dst[i].sh, n, wm.sts[i].pa, wm.sts[i].sh);
		}
	}
	(void)va;
	wm.up = true;
	say("icepcie: 46wm1 copy engines up; waiting for HTC READY on EP0 (CE2 / CE1) - arena used %u KB\n", q_used >> 10);
	return true;
}

/* send one HTC frame (8 B header + payload) on a CE src ring */
static bool
w_send(int i, uint32_t eid, uint32_t flags, const uint8_t *pl, uint32_t len, const char *what)
{
	uint32_t slot, tp;
	vm_offset_t b, d;
	uint64_t bpa;

	if (!wm.up || !w_cfg[i].src || len + 8 > W_RXSZ) {
		return false;
	}
	tp = w_rdp(64 + w_cfg[i].ce);
	if ((wm.src[i].hp + 4) % (4 * wm.src[i].n) == tp) {
		say("icepcie: 46wm1 CE%u src ring full (HP %u TP %u): %s not sent\n", w_cfg[i].ce, wm.src[i].hp, tp, what);
		return false;
	}
	slot = wm.src[i].hp / 4;
	b = wm.txva[i] + (vm_offset_t)slot * W_RXSZ;
	bpa = wm.txpa[i] + (uint64_t)slot * W_RXSZ;
	*(volatile uint32_t *)b = eid | (flags & 0xff) << 8 | len << 16;  /* HTC: endpoint, flags, payload length */
	*(volatile uint32_t *)(b + 4) = (wm.seq[eid & 7]++ & 0xff) << 8;
	memcpy((void *)(b + 8), pl, len);
	d = wm.src[i].va + 16 * slot;
	*(volatile uint32_t *)d = (uint32_t)bpa;
	*(volatile uint32_t *)(d + 4) = (uint32_t)((bpa >> 32) & 0xff) | (len + 8) << 16;
	*(volatile uint32_t *)(d + 8) = eid;                    /* meta: the transfer id (ath12k: the endpoint) */
	*(volatile uint32_t *)(d + 12) = 0;
	__asm__ volatile ("dsb sy" ::: "memory");
	wm.src[i].hp = (wm.src[i].hp + 4) % (4 * wm.src[i].n);
	w_shadow(wm.src[i].sh, wm.src[i].hp);
	say("icepcie: 46wm1 tx CE%u slot %u: HTC ep %u, %u B payload (%s); HP %u (shadow %d), TP %u at +%d ms\n", w_cfg[i].ce, slot,
	    eid, len, what, wm.src[i].hp, wm.src[i].sh, tp, e4_now);
	return true;
}

static void
w_le(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)v;
	p[1] = (uint8_t)(v >> 8);
	p[2] = (uint8_t)(v >> 16);
	p[3] = (uint8_t)(v >> 24);
}

/*
 * ---- scan96, icepcie_qmi=7 (kit 46sc3): the LMAC receive rings ath12k sets up through HTT ---------------------------------
 * As ath12k_dp_rx_htt_setup / ath12k_dp_tx_htt_srng_setup / ath12k_dp_tx_htt_rx_filter_setup do for a WCN7860 hw2.0 (hal
 * ops and rx descriptor of qcc2072, RBM SW1; dp_rx.c, dp_htt.c, wifi7/hal_wcn7850.c - read as references only, no code
 * taken). Host memory (QMI arena, IOVA == PA) and HTT H2T messages on CE4 only: NO chip register write of a new kind - the
 * LMAC rings' head / tail pointers live in two host pages (rdp by ring id, wrp by ring id - 160) the firmware reads and
 * writes itself.
 *   160 refill (SW2RXDMA_BUF0 = HOST1_TO_FW_RXBUF, SW_TO_SW, pdev 0): 512 x 8 B, 510 buffers of 2 KB posted (RBM SW1)
 *   161 / 169 rx_mac_buf (RXDMA_HOST_BUF, SW_TO_HW, pdev 1 / 2): 1024 x 8 B each, empty (the firmware fills them)
 *   186 rxdma_err_dst (RXDMA_NON_MONITOR_DEST, HW_TO_SW, pdev 1): 256 x 32 B (entries counted and consumed, not read)
 *   185 / 193 mon status refill (RXDMA_MONITOR_STATUS, SW_TO_HW, pdev 1 / 2): 128 x 8 B, 126 buffers of 2 KB each
 *   then RX_RING_SELECTION_CFG on 161 / 169: buffer 2048, FP ctrl BAR, FP data MCAST | UCAST | NULL_DATA (no management
 *   type: those stay with the firmware, which reports them as WMI_MGMT_RX), TLVs MPDU_START | RX_PACKET | MSDU_END,
 *   offsets packet 392 / header 264 / mpdu start 140 / msdu end 0.
 * The summaries add the rings' pointers and how many posted buffers the device wrote (first word no longer zero) -
 * counts only, never contents.
 */
#define WR_N 6
static const struct {
	uint16_t id, n;
	uint8_t esz, src, htt_id, htt_type, pdev, low;
	uint16_t nbuf, batch, timer;
	const char *nm;
} wr_cfg[WR_N] = {
	{ 160, 512, 2, 1, 5, 2, 0, 1, 510, 0, 200, "refill" },
	{ 161, 1024, 2, 1, 0, 1, 1, 1, 0, 0, 200, "rx_mac_buf0" },
	{ 169, 1024, 2, 1, 0, 1, 2, 1, 0, 0, 200, "rx_mac_buf1" },
	{ 186, 256, 8, 0, 7, 0, 1, 0, 0, 1, 256, "rxdma_err_dst" },
	{ 185, 128, 2, 1, 1, 1, 1, 1, 126, 1, 200, "mon_status0" },
	{ 193, 128, 2, 1, 1, 1, 2, 1, 126, 1, 200, "mon_status1" },
};

static struct {
	bool up;
	uint64_t wrp_pa, pa[WR_N], bpa[WR_N];
	vm_offset_t wrp, va[WR_N], bva[WR_N];
	uint32_t sent, err_tp, err_n;
} wr;

static uint32_t
wr_wrp(uint32_t ring_id)
{
	return *(volatile uint32_t *)(wr.wrp + 4 * (ring_id - 160));
}

/* the destination ring's entries: counted, the tail pointer follows the head (nothing read from them) */
static void
wr_poll(void)
{
	uint32_t hp = w_rdp(186), sz = 256 * 8;

	if (!wr.up || hp >= sz || hp == wr.err_tp) {
		return;
	}
	wr.err_n += ((hp + sz - wr.err_tp) % sz) / 8;
	wr.err_tp = hp;
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(wr.wrp + 4 * (186 - 160)) = hp;
	__asm__ volatile ("dsb sy" ::: "memory");
}

static void
wr_log(const char *when)
{
	uint32_t used[WR_N];

	if (!wr.up) {
		return;
	}
	for (int i = 0; i < WR_N; i++) {
		used[i] = 0;
		for (uint32_t k = 0; k < wr_cfg[i].nbuf; k++) {
			used[i] += *(volatile uint32_t *)(wr.bva[i] + (vm_offset_t)k * W_RXSZ) != 0;
		}
	}
	say("icepcie: 46sc3 rx rings %s: refill HP %u TP %u (%u of %u buffers written); rx_mac_buf0 HP %u TP %u, rx_mac_buf1 HP %u "
	    "TP %u; err dst HP %u (%u entries); mon status0 TP %u (%u of %u written), status1 TP %u (%u written); HTT msgs in %u\n",
	    when, wr_wrp(160), w_rdp(160), used[0], wr_cfg[0].nbuf, wr_wrp(161), w_rdp(161), wr_wrp(169), w_rdp(169), w_rdp(186),
	    wr.err_n, w_rdp(185), used[4], wr_cfg[4].nbuf, w_rdp(193), used[5], wm.htt_rx);
}

/* the rings, their buffers, then SRING_SETUP x 6 and RX_RING_SELECTION_CFG x 2 on the HTT endpoint */
static bool
wr_setup(void)
{
	uint8_t m[72];

	if (!wm.htt_conn || wm.htt_eid == 0xff) {
		say("icepcie: 46sc3 STOP: no HTT endpoint - no rx rings\n");
		return false;
	}
	bzero(&wr, sizeof(wr));
	wr.wrp_pa = q_alloc(0x1000, &wr.wrp);
	if (wr.wrp_pa == 0) {
		say("icepcie: 46sc3 STOP: no arena room for the wrp page\n");
		return false;
	}
	for (int i = 0; i < WR_N; i++) {
		uint32_t id = wr_cfg[i].id, n = wr_cfg[i].n, es = wr_cfg[i].esz;
		wr.pa[i] = q_alloc(n * es * 4, &wr.va[i]);
		wr.bpa[i] = wr_cfg[i].nbuf ? q_alloc(n * W_RXSZ, &wr.bva[i]) : 1;
		if (wr.pa[i] == 0 || wr.bpa[i] == 0) {
			say("icepcie: 46sc3 STOP: no arena room for ring %u (%s)\n", id, wr_cfg[i].nm);
			return false;
		}
		*(volatile uint32_t *)(wm.rdp + 4 * id) = 0;
		*(volatile uint32_t *)(wr.wrp + 4 * (id - 160)) = 0;
		for (uint32_t k = 0; k < wr_cfg[i].nbuf; k++) {
			vm_offset_t d = wr.va[i] + 8 * k;
			uint64_t b = wr.bpa[i] + (uint64_t)k * W_RXSZ;
			*(volatile uint32_t *)d = (uint32_t)b;
			*(volatile uint32_t *)(d + 4) = (uint32_t)((b >> 32) & 0xff) | 6u << 8 | ((uint32_t)i << 16 | k) << 12;
		}
		__asm__ volatile ("dsb sy" ::: "memory");
		if (wr_cfg[i].nbuf) {
			*(volatile uint32_t *)(wr.wrp + 4 * (id - 160)) = wr_cfg[i].nbuf * es;
			__asm__ volatile ("dsb sy" ::: "memory");
		}
	}
	wr.up = true;
	say("icepcie: 46sc3 rx rings in host memory: wrp page %#llx, rdp page %#llx; arena used %u KB\n", wr.wrp_pa, wm.rdp_pa,
	    q_used >> 10);
	for (int i = 0; i < WR_N; i++) {
		uint32_t id = wr_cfg[i].id, n = wr_cfg[i].n, es = wr_cfg[i].esz;
		uint64_t hp = wr_cfg[i].src ? wr.wrp_pa + 4 * (id - 160) : wm.rdp_pa + 4 * id;
		uint64_t tp = wr_cfg[i].src ? wm.rdp_pa + 4 * id : wr.wrp_pa + 4 * (id - 160);
		char what[48];
		bzero(m, sizeof(m));
		w_le(m, 0xbu | (uint32_t)wr_cfg[i].pdev << 8 | (uint32_t)wr_cfg[i].htt_id << 16 | (uint32_t)wr_cfg[i].htt_type << 24);
		w_le(m + 4, (uint32_t)wr.pa[i]);
		w_le(m + 8, (uint32_t)(wr.pa[i] >> 32));
		w_le(m + 12, (n * es) | es << 16 | (wr_cfg[i].htt_type == 1 ? 1u << 25 : 0));
		w_le(m + 16, (uint32_t)hp);
		w_le(m + 20, (uint32_t)(hp >> 32));
		w_le(m + 24, (uint32_t)tp);
		w_le(m + 28, (uint32_t)(tp >> 32));
		w_le(m + 44, (wr_cfg[i].batch * es) | (uint32_t)(wr_cfg[i].timer >> 3) << 16);
		w_le(m + 48, wr_cfg[i].low ? n >> 3 : 0);
		snprintf(what, sizeof(what), "HTT SRING_SETUP %u %s", id, wr_cfg[i].nm);
		say("icepcie: 46sc3 ring %u %s: %u x %u B at %#llx, %u buffers posted, HP word %#llx, TP word %#llx, htt ring %u type %u "
		    "pdev %u\n", id, wr_cfg[i].nm, n, es * 4, wr.pa[i], wr_cfg[i].nbuf, hp, tp, wr_cfg[i].htt_id, wr_cfg[i].htt_type,
		    wr_cfg[i].pdev);
		if (!w_send(4, wm.htt_eid, 0, m, 52, what)) {
			return false;
		}
		wr.sent++;
	}
	for (int i = 1; i <= 2; i++) {
		bzero(m, sizeof(m));
		w_le(m, 0xcu | (uint32_t)wr_cfg[i].pdev << 8 | 1u << 26 | 1u << 28);   /* ring 0 RXDMA_HOST_BUF, OFFSET_VALID, EN_RXMON */
		w_le(m + 4, W_RXSZ);
		w_le(m + 16, 1u << 24);                                         /* FP ctrl BAR */
		w_le(m + 20, 1u << 18 | 1u << 21 | 1u << 24);                   /* FP data MCAST UCAST NULL_DATA */
		w_le(m + 24, 0x1u | 0x4u | 0x8u);                               /* MPDU_START RX_PACKET MSDU_END */
		w_le(m + 28, 392u | 264u << 16);
		w_le(m + 32, 140u << 16);
		if (!w_send(4, wm.htt_eid, 0, m, 68, i == 1 ? "HTT RX_RING_SELECTION_CFG 161" : "HTT RX_RING_SELECTION_CFG 169")) {
			return false;
		}
		wr.sent++;
	}
	if (q_on >= 16) {
		/*
		 * scan137 46cn2d: HTT PPDU_STATS_CFG (type 0x11) as Linux sends it after the rx ring selection (the reload trace:
		 * words 0x0e670211 and 0x0e670411 = pdev masks 2 and 4, TLV bitmask 0x0e67, ath12k_dp_tx_htt_h2t_ppdu_stats_req)
		 */
		for (uint32_t pm = 2; pm <= 4; pm += 2) {
			bzero(m, sizeof(m));
			w_le(m, 0x11u | pm << 8 | 0x0e67u << 16);
			if (!w_send(4, wm.htt_eid, 0, m, 4, pm == 2 ? "HTT PPDU_STATS_CFG pdev mask 2" : "HTT PPDU_STATS_CFG pdev mask 4")) {
				return false;
			}
			wr.sent++;
		}
		say("icepcie: 46cn2d HTT PPDU_STATS_CFG sent for pdev masks 2 and 4 (TLV bitmask 0x0e67, as Linux)\n");
	}
	return true;
}

/*
 * ---- scan109, icepcie_qmi=9 (kit 46cn1b1): the data-path rings (NEW WRITE KINDS: UMAC REO / WBM / TCL registers) ---------
 * As ath12k's ath12k_dp_srng_common_setup / ath12k_dp_rx_pdev_reo_setup / ath12k_dp_link_desc_setup /
 * ath12k_wifi7_hal_srng_{src,dst}_hw_init / ath12k_wifi7_hal_reo_hw_setup for a WCN7860 (qcc2072 register set; reference
 * only, no code taken), host memory in the QMI arena, each register write logged with its read-back:
 *   WBM idle link ring (id 120, R0 WBM 0xa34000 + 0xd3c, R2 + 0x30b8): 2048 x 8 B, 2047 link descriptors of 128 B posted
 *     (ring mode: no scatter list; RBM WBM_DEV0_IDLE_DESC_LIST)
 *   REO2SW1 (id 1, R0 REO 0xa38000 + 0x500, R2 + 0x3048): 512 x 32 B   - the data destination ring
 *   REO2SW0 (id 0, R0 REO + 0x8c0, R2 + 0x3088): 128 x 32 B              - the exception ring (frag / BAR)
 *   WBM2SW3 (id 131, R0 WBM + 0xf70, R2 + 0x30e0): 256 x 32 B            - rx error release
 *   SW2TCL1 (id 24, R0 TCL 0xa44000 + 0x918, R2 + 0x2000): 64 x 32 B    - transmit (set up, unused until 46cn1b2)
 *   WBM2SW0 (id 128, R0 WBM + 0xe08, R2 + 0x30c8): 64 x 32 B             - transmit completion (set up, unused)
 *   REO general: GEN_ENABLE |= aging list / flush; MISC_CTL frag / BAR destination = REO2SW0; aging thresholds 100 / 100 /
 *     100 / 40 ms; DEST_RING_CTRL_IX_2 / IX_3 = 0x11111111 (every hash -> REO2SW1).
 *   NOT written: cookie conversion (REO / WBM SW_COOKIE_CFG) - entries carry the buffer address; REO command / status /
 *   reinject rings (not needed to receive).
 * The head / tail words of these rings live in a host page of their own (by ring id); the host's tail pointer updates go
 * to the R2 registers directly (device wake held). With 46cn1a's PEER_CREATE, the peer's 17 receive queue descriptors
 * (WMI_PEER_REORDER_QUEUE_SETUP, as ath12k_dp_peer_setup: ba window 1, no PN check). Logged per received entry: push
 * reason, error code, MSDU length, TID; an EAPOL frame is recognised by its LLC / SNAP header (88 8e) and logged by its
 * EAPOL type, length, descriptor type and key-information bits only - never nonces, MICs or key data.
 */
/* scan117 46cn1b2: used by the data-path code below, defined with the handshake code further down */
static int cn_dp;
static void nx_peer_map(const volatile uint8_t *m, uint32_t len);
static void nx_rx_buffers(void);
static void nx_txc(const volatile uint32_t *e);
static void nx_diag(void);
static bool nx_setup(void);

#define DP_REO          0x00a38000u
#define DP_WBM          0x00a34000u
#define DP_TCL          0x00a44000u
#define DP_N            7               /* scan195 46cn2v: Peach's host-programmed ring set (was 10) */
#define DP_NLD          2048u

static struct {                       /* scan200 46cn2aa: non-const - the ring sizes are overridden at runtime */
	const char *nm;
	uint32_t id, r0, r2, n, esz;
	bool dst;
} dp_cfg[DP_N] = {
	{ "WBM_IDLE_LINK", 120, DP_WBM + 0xd3c, DP_WBM + 0x30b8, DP_NLD, 2, false },
	{ "REO2SW1", 1, DP_REO + 0x500, DP_REO + 0x3048, 512, 8, true },
	{ "REO2SW0 (exception)", 0, DP_REO + 0x8c0, DP_REO + 0x3088, 128, 8, true },
	{ "WBM2SW3 (rx error)", 131, DP_WBM + 0xf70, DP_WBM + 0x30e0, 256, 8, true },
	{ "SW2TCL1", 24, DP_TCL + 0x918, DP_TCL + 0x2000, 64, 8, false },
	{ "WBM2SW0 (tx completion)", 128, DP_WBM + 0xe08, DP_WBM + 0x30c8, 64, 8, true },
	/* scan195 46cn2v (Peach PeachSrng.c:21): SW2WBM is a SOURCE ring - the host releases tx buffers into it - at
	 * 0xa3437c, not the destination ring at 0xa34d70 the 3 Nov hand edit guessed; its MISC 0x42 follows from the class.
	 * WBM2SW1 is firmware-owned (PeachTx.c:10) and WBM2SW2 / WBM2SW4 are not in Peach's host ring table at all. */
	{ "SW2WBM (tx release)", 121, DP_WBM + 0x37c, DP_WBM + 0x3010, 64, 8, false },
};

static struct {
	bool up;
	uint64_t pg_pa, pa[DP_N], ld_pa, q_pa;
	vm_offset_t pg, va[DP_N], ld, q;
	uint32_t tp[DP_N], cnt[DP_N], logged, eapol, eapol_bufs[8], q_tid;
	/* scan137 46cn2d: WBM hardware cookie conversion (ath12k's): one SPT page in host memory, PPT entry 0 in CMEM */
	bool cc_on;
	uint64_t spt_pa;
	vm_offset_t spt;
} dp;

/* a quiet register write (the R2 tail pointers at run time): the window as e2_win, no log line */
static void
dp_wq(uint32_t off, uint32_t val)
{
	uint32_t w = (off >> 19) & 0x3f;

	if (w != e2_window) {
		*(volatile uint32_t *)(e2_bar1m + 0x3278) = 0x40000000u | w;
		__asm__ volatile ("dsb sy" ::: "memory");
		e2_window = w;
	}
	*(volatile uint32_t *)(e2_bar1m + 0x80000 + (off & 0x7ffff)) = val;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* scan136 46cn2b: a quiet register read through the same window (only the UMAC ring registers we program) */
static uint32_t
dp_rq(uint32_t off)
{
	uint32_t w = (off >> 19) & 0x3f;

	if (w != e2_window) {
		*(volatile uint32_t *)(e2_bar1m + 0x3278) = 0x40000000u | w;
		__asm__ volatile ("dsb sy" ::: "memory");
		e2_window = w;
	}
	return *(volatile uint32_t *)(e2_bar1m + 0x80000 + (off & 0x7ffff));
}

/*
 * scan137 46cn2d (icepcie_qmi=16, owner-approved NEW WRITE KINDS, 3 Nov 2026): WBM hardware cookie conversion as ath12k's
 * ath12k_dp_cc_init / ath12k_dp_cmem_init / ath12k_wifi7_hal_cc_config, before WMI_INIT as Linux does (the Fedora reload
 * trace: 280 CMEM writes at 0x113000.., then REO / WBM SW_COOKIE_CFG). Here only the transmit side: one SPT page (512
 * 8-byte entries, the value WBM puts into a completion for cookie (ppt 0, spt i)), PPT entry 0 in CMEM at 0x113000 = the
 * page's address >> 12, WBM SW_COOKIE_CFG0 / CFG1 / CFG2 / CONVERT_CFG with Linux's values. REO stays as found (its
 * conversion would turn our receive entries' buffer addresses into SPT values).
 */
#define DP_CMEM_BASE    0x00113000u     /* the QMI device memory (CMEM) base Linux used on this chip (reload trace) */
static void
dp_cc_setup(void)
{
	uint32_t v;

	if (dp.cc_on) {
		return;
	}
	dp.spt_pa = q_alloc(0x1000, &dp.spt);
	if (dp.spt_pa == 0 || (dp.spt_pa & 0xfff)) {
		say("icepcie: 46cn2d cookie conversion NOT set up: no 4 KB-aligned SPT page in the arena\n");
		return;
	}
	bzero((void *)dp.spt, 0x1000);
	__asm__ volatile ("dsb sy" ::: "memory");
	e2_wr("CMEM PPT entry 0 (the SPT page >> 12)", DP_CMEM_BASE, (uint32_t)(dp.spt_pa >> 12));
	e2_wr("WBM SW_COOKIE_CFG0 (CMEM base)", DP_WBM + 0x40, DP_CMEM_BASE);
	e2_wr("WBM SW_COOKIE_CFG1 (base MSB 0x10, PPT MSB 0x13, SPT MSB 8, align)", DP_WBM + 0x44,
	    0x10u | 0x13u << 8 | 8u << 13 | 1u << 18);
	/*
	 * Linux sets CFG2 |= release + error path + indication and CONVERT_CFG = global + WBM2SW0 / 2 / 3 / 4 (0x13a), with every
	 * buffer cookie in its PPT. Our receive buffers carry no PPT cookie, so only the transmit-completion path is converted
	 * here: CFG2 |= release path + indication, CONVERT_CFG |= global + WBM2SW0 (a receive-error release would otherwise make
	 * WBM read an SPT at an unset PPT entry).
	 */
	v = dp_rq(DP_WBM + 0x90);
	e2_wr("WBM SW_COOKIE_CFG2 (release path, conversion indication)", DP_WBM + 0x90, v | 0x1u | 0x8u);
	v = dp_rq(DP_WBM + 0x94);
	e2_wr("WBM SW_COOKIE_CONVERT_CFG (global + WBM2SW0)", DP_WBM + 0x94, v | 0x100u | 0x2u);
	dp.cc_on = true;
	say("icepcie: 46cn2d cookie conversion on (WBM): SPT page %#llx, PPT entry 0 at CMEM %#x; transmit cookies are now (0 << 9) | "
	    "slot\n", dp.spt_pa, DP_CMEM_BASE);
}

static void
dp_ring_init(int i)
{
	uint32_t r0 = dp_cfg[i].r0, n = dp_cfg[i].n, es = dp_cfg[i].esz, id = dp_cfg[i].id;
	uint64_t pa = dp.pa[i], wa = dp.pg_pa + 4 * id;
	char nm[56];
	bool v23 = q_on >= 23;

	/* scan195 46cn2v (Peach peach_srng_start_host, PeachSrng.c:68-79): a ring that reads 0xffffffff, or still has the
	 * DMA bit (0x40) set in r0+0x10, belongs to a live owner - Fedora's ath12k before this RAM boot. Peach refuses to
	 * replace live DMA; so do we, and say which ring */
	if (v23) {
		uint32_t en = dp_rq(r0 + 0x10);

		if (en == 0xffffffffu || (en & 0x40u)) {
			say("icepcie: 46cn2v ring %s NOT programmed: EN %#x (%s) at +%d ms\n", dp_cfg[i].nm, en,
			    en == 0xffffffffu ? "dead" : "DMA bit set, live owner", e4_now);
			return;
		}
		snprintf(nm, sizeof(nm), "%s EN off", dp_cfg[i].nm);
		e2_wr(nm, r0 + 0x10, 0);
	}

	snprintf(nm, sizeof(nm), "%s BASE_LSB", dp_cfg[i].nm);
	e2_wr(nm, r0, (uint32_t)pa);
	snprintf(nm, sizeof(nm), "%s BASE_MSB", dp_cfg[i].nm);
	e2_wr(nm, r0 + 4, (uint32_t)((pa >> 32) & 0xff) | (es * n) << 8);
	if (dp_cfg[i].dst) {
		/* scan192 46cn2s: Linux's consumer config trio comes before the ring block (reload trace order): +0x48
		 * 0xfffff040, +0x4c 0x00000100, +0x50 the consumer ix (WBM2SW0 0xa34e58 = 8, WBM2SW3 0xa34fc0 = 8, REO2SW0
		 * 0xa38910 = 8, REO2SW1 0xa38550 = 0xb) */
		/* scan193 46cn2t (bisect after the 46cn2s regression, see WORKLOG): ONLY WBM2SW0 takes Linux's trio this
		 * generation; the other rings are back to scan191's state */
		if (!v23 && q_on >= 21 && i == 5) {
			e2_wr("DST CONSR_IX0", r0 + 0x48, 0xfffff040u);
			e2_wr("DST CONSR_IX1", r0 + 0x4c, 0x00000100u);
			say("icepcie: 46cn2t ring parity: WBM2SW0 only (trio + PRD_INT), everything else is scan191's state\n");
			e2_wr("DST CONSR_IX", r0 + 0x50, 0x00000008u);
		}
		snprintf(nm, sizeof(nm), "%s ID", dp_cfg[i].nm);
		e2_wr(nm, r0 + 8, id << 8 | es);
		snprintf(nm, sizeof(nm), "%s PRDR_INT", dp_cfg[i].nm);
		/* scan191 46cn2r: WBM2SW0 gets Linux's producer interrupt setup (reload trace 0xa34e2c = 0x007d0800).
		 * scan192 46cn2s: all four dst rings get Linux's PRD_INT values (reload trace): WBM2SW0 0x007d0800
		 * (0xa34e2c), WBM2SW3 0x00200008 (0xa34f94), REO2SW0 0x00200008 (0xa388e4), REO2SW1 0x00190400 (0xa38524) */
		/* scan195 46cn2v (PeachSrng.c:80-88): Peach zeroes a destination ring's near-full / MSI and coalescing
		 * registers; Linux's PRDR_INT 0x007d0800 and the 46cn2t trio above stay available under q_on < 23 */
		e2_wr(nm, r0 + 0x24, v23 ? 0 : q_on >= 19 && i == 5 ? 0x007d0800u : 0);
		if (v23) {
			e2_wr("46cn2v COALESCE 0x4c 0", r0 + 0x4c, 0);
			e2_wr("46cn2v COALESCE 0x54 0", r0 + 0x54, 0);
			e2_wr("46cn2v COALESCE 0x5c 0", r0 + 0x5c, 0);
			e2_wr("46cn2v COALESCE 0x74 0", r0 + 0x74, 0);
		}
		snprintf(nm, sizeof(nm), "%s HP_ADDR_LSB", dp_cfg[i].nm);
		e2_wr(nm, r0 + 0x14, (uint32_t)wa);
		snprintf(nm, sizeof(nm), "%s HP_ADDR_MSB", dp_cfg[i].nm);
		e2_wr(nm, r0 + 0x18, (uint32_t)(wa >> 32));
	} else {
		snprintf(nm, sizeof(nm), "%s ID", dp_cfg[i].nm);
		e2_wr(nm, r0 + 8, es);
		snprintf(nm, sizeof(nm), "%s CONSR_INT_IX0", dp_cfg[i].nm);
		/* scan193 46cn2t (bisect): CONSR_INT_IX0 back to 0 = scan191's state */
		e2_wr(nm, r0 + 0x30, 0);
		if (v23) {
			/* scan195 46cn2v (PeachSrng.c:80): Peach writes 0x4c = 0 on source rings too */
			e2_wr("46cn2v COALESCE 0x4c 0", r0 + 0x4c, 0);
		}
		snprintf(nm, sizeof(nm), "%s CONSR_INT_IX1", dp_cfg[i].nm);
		e2_wr(nm, r0 + 0x34, 0);
		if (id != 120) {
			snprintf(nm, sizeof(nm), "%s TP_ADDR_LSB", dp_cfg[i].nm);
			e2_wr(nm, r0 + 0x1c, (uint32_t)wa);
			snprintf(nm, sizeof(nm), "%s TP_ADDR_MSB", dp_cfg[i].nm);
			e2_wr(nm, r0 + 0x20, (uint32_t)(wa >> 32));
		}
	}
	*(volatile uint32_t *)(dp.pg + 4 * id) = 0;
	snprintf(nm, sizeof(nm), "%s HP", dp_cfg[i].nm);
	e2_wr(nm, dp_cfg[i].r2, 0);
	snprintf(nm, sizeof(nm), "%s TP", dp_cfg[i].nm);
	e2_wr(nm, dp_cfg[i].r2 + 4, 0);
	snprintf(nm, sizeof(nm), "%s MISC", dp_cfg[i].nm);
	uint32_t misc = dp_cfg[i].dst ? 0x40u : (id == 120 ? 0x43u : 0x42u);
	e2_wr(nm, r0 + 0x10, misc);
	if (v23) {
		/* scan195 46cn2v (PeachSrng.c:105-112): Peach enables the ring last and requires the read-back to agree */
		uint32_t rb = dp_rq(r0 + 0x10);

		say("icepcie: 46cn2v ring %s MISC %#x read back %#x (%s) at +%d ms\n", dp_cfg[i].nm, misc, rb,
		    (rb & 0x7fu) == misc ? "ok" : "MISMATCH", e4_now);
	}
}

static bool
dp_setup(void)
{
	uint32_t v;
	/* scan138: keep 46cn2d's cookie-conversion state (set before WMI_INIT) across this reset (46cn2d lost it: cookie stayed slot + 1) */
	bool cc_on = dp.cc_on;
	uint64_t spt_pa = dp.spt_pa;
	vm_offset_t spt = dp.spt;

	bzero(&dp, sizeof(dp));
	dp.cc_on = cc_on;
	dp.spt_pa = spt_pa;
	dp.spt = spt;
	dp.pg_pa = q_alloc(0x1000, &dp.pg);
	dp.ld_pa = q_alloc(DP_NLD * 128, &dp.ld);
	dp.q_pa = q_alloc(17 * 2048, &dp.q);
	if (dp.pg_pa == 0 || dp.ld_pa == 0 || dp.q_pa == 0) {
		say("icepcie: 46cn1b1 STOP: no arena room for the data-path pages\n");
		return false;
	}
	/* scan200 46cn2aa: Linux/Peach's ring sizes (SW2TCL1 512, WBM2SW0 32768) instead of ours (64/64). The tx
	 * completion ring (WBM2SW0) has never fired even for ACKed EAPOL; this tests whether a 64-entry ring is what the
	 * firmware refuses to write into. The arena has room (32 MB, ~24 MB used, +1 MB here). Gated q_on >= 28. */
	if (q_on >= 28) {
		dp_cfg[4].n = 512;    /* SW2TCL1 */
		dp_cfg[5].n = 32768;  /* WBM2SW0 */
		say("icepcie: 46cn2aa ring sizes: SW2TCL1 512, WBM2SW0 32768 (Linux/Peach) at +%d ms\n", e4_now);
	}
	for (int i = 0; i < DP_N; i++) {
		dp.pa[i] = q_alloc(dp_cfg[i].n * dp_cfg[i].esz * 4, &dp.va[i]);
		if (dp.pa[i] == 0) {
			say("icepcie: 46cn1b1 STOP: no arena room for %s\n", dp_cfg[i].nm);
			return false;
		}
	}
	say("icepcie: 46cn1b1 data-path rings: pointer page %#llx, %u link descriptors at %#llx, queue descriptors at %#llx; arena "
	    "used %u KB\n", dp.pg_pa, DP_NLD - 1, dp.ld_pa, dp.q_pa, q_used >> 10);
	/* the idle link list: entry k -> link descriptor k (128 B), RBM 1 (WBM_DEV0_IDLE_DESC_LIST), cookie k + 1 */
	for (uint32_t k = 0; k < DP_NLD - 1; k++) {
		uint64_t a = dp.ld_pa + 128ull * k;
		*(volatile uint32_t *)(dp.va[0] + 8 * k) = (uint32_t)a;
		*(volatile uint32_t *)(dp.va[0] + 8 * k + 4) = (uint32_t)((a >> 32) & 0xff) | 1u << 8 | (k + 1) << 12;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int i = 0; i < DP_N; i++) {
		dp_ring_init(i);
	}
	e2_wr("WBM_IDLE_LINK HP (2047 link descriptors)", dp_cfg[0].r2, (DP_NLD - 1) * 2);
	/* REO general configuration (ath12k_wifi7_hal_reo_hw_setup) */
	v = e2_rd(DP_REO + 0x0);
	e2_wr("REO1_GEN_ENABLE (aging list + flush)", DP_REO + 0x0, v | 1u << 2 | 1u << 3);
	v = e2_rd(DP_REO + 0xba0);
	e2_wr("REO1_MISC_CTL (frag / BAR dst REO2SW0)", DP_REO + 0xba0, v & ~(0xfu << 17 | 0xfu << 21));
	e2_wr("REO1_AGING_THRESH_IX_0", DP_REO + 0xb2c, 100000);
	e2_wr("REO1_AGING_THRESH_IX_1", DP_REO + 0xb30, 100000);
	e2_wr("REO1_AGING_THRESH_IX_2", DP_REO + 0xb34, 100000);
	e2_wr("REO1_AGING_THRESH_IX_3", DP_REO + 0xb38, 40000);
	e2_wr("REO1_DEST_RING_CTRL_IX_2 (all -> SW1)", DP_REO + 0xc, 0x11111111u);
	e2_wr("REO1_DEST_RING_CTRL_IX_3 (all -> SW1)", DP_REO + 0x10, 0x11111111u);
	say("icepcie: 46cn1b1 cookie conversion left as found: REO SW_COOKIE_CFG1 %08x, WBM SW_COOKIE_CFG1 %08x / CONVERT_CFG %08x\n",
	    e2_rd(DP_REO + 0x70), e2_rd(DP_WBM + 0x44), e2_rd(DP_WBM + 0x94));
	dp.up = true;
	if (cn_dp >= 2 && !nx_setup()) {
		return false;                   /* scan117 46cn1b2: the TCL bank and the transmit buffers */
	}
	return true;
}

/* the peer's receive queue descriptor for one TID (ath12k_wifi7_hal_reo_qdesc_setup: ba window 1, no PN), in its 2 KB slot */
static uint64_t dp_qdesc_w(uint32_t tid, uint32_t win, uint32_t ssn);

static uint64_t
dp_qdesc(uint32_t tid)
{
	return dp_qdesc_w(tid, 1, 0);
}

/* scan191 46cn2r: with a block-ack window and starting sequence (ath12k_wifi7_hal_reo_qdesc_setup's rules: window 1 on a QoS
 * TID becomes 2, retry only for window 1, window up to 256 here) */
static uint64_t
dp_qdesc_w(uint32_t tid, uint32_t win, uint32_t ssn)
{
	vm_offset_t q = dp.q + 2048 * tid;
	uint32_t ac = tid == 0 || tid == 3 ? 0 : tid == 1 || tid == 2 ? 1 : tid == 4 || tid == 5 ? 2 : 3;
	uint32_t ba = win < 1 ? 1 : win > 256 ? 256 : win, info0;

	if (ba == 1 && tid != 16) {
		ba = 2;
	}
	bzero((void *)q, 2048);
	info0 = 1u | 1u << 1 | ac << 5 | (ba - 1) << 11 | 1u << 27 | (ba == 1 ? 1u << 8 : 0);
	*(volatile uint32_t *)q = 4u | 8u << 4;                 /* owner REO, type REO queue */
	*(volatile uint32_t *)(q + 4) = tid;
	*(volatile uint32_t *)(q + 8) = info0;
	*(volatile uint32_t *)(q + 12) = ssn & 0xfff;           /* SSN (0 before a block-ack session) */
	if (tid != 16) {
		for (int e = 0; e < 3; e++) {
			*(volatile uint32_t *)(q + 128 + 128 * e) = 4u | 9u << 4;       /* REO queue ext */
		}
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	return dp.q_pa + 2048ull * tid;
}

/* EAPOL inside a received buffer: LLC / SNAP aa aa 03 00 00 00 88 8e; only the type / lengths / key info are read */
static void
dp_eapol(const volatile uint8_t *b, uint32_t len, const char *where)
{
	for (uint32_t o = 0; o + 16 <= len; o++) {
		if (b[o] == 0xaa && b[o + 1] == 0xaa && b[o + 2] == 3 && b[o + 3] == 0 && b[o + 4] == 0 && b[o + 5] == 0 &&
		    b[o + 6] == 0x88 && b[o + 7] == 0x8e) {
			const volatile uint8_t *e = b + o + 8;
			dp.eapol++;
			say("icepcie: 46cn1b1 EAPOL frame %u in %s: version %u, type %u, body %u B, descriptor %u, key info %#06x, key "
			    "length %u at +%d ms\n", dp.eapol, where, e[0], e[1], (uint32_t)e[2] << 8 | e[3], e[4],
			    (uint32_t)e[5] << 8 | e[6], (uint32_t)e[7] << 8 | e[8], e4_now);
			return;
		}
	}
}

/* the destination rings: entries counted, the first ones logged (codes / lengths), the tail pointer follows */
static void
dp_poll(void)
{
	if (q_on >= 15 && cn_dp >= 2) {
		nx_diag();                      /* scan136 46cn2b: the transmit ring pointers after a transmit */
	}
	for (int i = 1; i < DP_N; i++) {
		uint32_t id = dp_cfg[i].id, n = dp_cfg[i].n, es = dp_cfg[i].esz, hp, k = 0;
		if (!dp_cfg[i].dst) {
			continue;
		}
		hp = *(volatile uint32_t *)(dp.pg + 4 * id);
		if (q_on >= 18) {
			/* scan190 46cn2q: every head-pointer change of REO2SW1 / REO2SW0 (exception) / WBM2SW3 (rx error) / WBM2SW0 */
			static uint32_t last[DP_N], shown;
			static bool init;
			if (!init) {
				for (int j = 0; j < DP_N; j++) {
					last[j] = ~0u;
				}
				init = true;
			}
			if (hp != last[i] && shown < 120) {
				shown++;
				say("icepcie: 46cn2q ring %s HP %u -> %u (our TP %u) at +%d ms\n", dp_cfg[i].nm, last[i], hp, dp.tp[i], e4_now);
			}
			last[i] = hp;
		}
		if (hp >= n * es || hp % es) {
			continue;
		}
		while (dp.tp[i] != hp && k < n) {
			const volatile uint32_t *e = (const volatile uint32_t *)(dp.va[i] + 4 * dp.tp[i]);
			uint64_t ba = e[0] | (uint64_t)(e[1] & 0xff) << 32;
			dp.cnt[i]++;
			if (i == 5 && cn_dp >= 2) {
				nx_txc(e);              /* scan117 46cn1b2: a transmit completion */
			} else if (dp.logged < 60) {
				dp.logged++;
				if (i == 3) {
					say("icepcie: 46cn1b1 %s entry %u: release source %u, rxdma push %u error %u, reo push %u error %u at +%d ms\n",
					    dp_cfg[i].nm, dp.cnt[i], e[2] & 7, (e[2] >> 17) & 3, (e[2] >> 19) & 0x1f, (e[2] >> 24) & 3,
					    (e[2] >> 26) & 0x1f, e4_now);
				} else {
					say("icepcie: 46cn1b1 %s entry %u: push reason %u, error %u, buffer type %u, MSDU length %u, TID %u, MSDU "
					    "count %u, rbm %u, buffer %s at +%d ms\n", dp_cfg[i].nm, dp.cnt[i], (e[7] >> 1) & 3, (e[7] >> 3) & 0x1f,
					    e[7] & 1, (e[4] >> 3) & 0x3fff, e[2] >> 28, e[2] & 0xff, (e[1] >> 8) & 0xf,
					    ba >= wr.bpa[0] && ba < wr.bpa[0] + 512ull * W_RXSZ ? "in our refill pool" : "elsewhere", e4_now);
				}
			}
			if (i != 3 && i != 5 && cn_dp < 2 && ba >= wr.bpa[0] && ba < wr.bpa[0] + 512ull * W_RXSZ) {
				dp_eapol((const volatile uint8_t *)(wr.bva[0] + (vm_offset_t)(ba - wr.bpa[0])), W_RXSZ - (uint32_t)((ba - wr.bpa[0]) %
				    W_RXSZ), dp_cfg[i].nm);
			}
			dp.tp[i] = (dp.tp[i] + es) % (n * es);
			k++;
		}
		if (k) {
			dp_wq(dp_cfg[i].r2 + 4, dp.tp[i]);
			if ((i == 1 || i == 2) && cn_dp >= 2) {
				nx_rx_buffers();        /* scan117 46cn1b2: process the received buffers, give them back */
			}
		}
	}
}

/* fallback: any refill buffer the device wrote, searched for EAPOL (if the entries do not carry the buffer address) */
static void
dp_scan_bufs(void)
{
	uint32_t before = dp.eapol;

	for (uint32_t k = 0; k < wr_cfg[0].nbuf && dp.eapol < 8; k++) {
		const volatile uint8_t *b = (const volatile uint8_t *)(wr.bva[0] + (vm_offset_t)k * W_RXSZ);
		if (*(const volatile uint32_t *)b != 0) {
			dp_eapol(b, W_RXSZ, "a refill buffer (scan)");
		}
	}
	say("icepcie: 46cn1b1 data path: REO2SW1 %u, exception %u, rx error %u, tx completion %u entries; EAPOL frames %u (%u by the "
	    "buffer scan); idle link TP %u\n", dp.cnt[1], dp.cnt[2], dp.cnt[3], dp.cnt[5], dp.eapol, dp.eapol - before,
	    *(volatile uint32_t *)(dp.pg + 4 * 120));
}

/*
 * ---- scan108, icepcie_qmi=8 (kit 46cn1a): authentication + association with the owner's test network (WMI only) ----------
 * The network is chosen by its SSID's FNV-1a hash and length (icecn_h1 / l1, h2 / l2: two spellings) - the kit carries no
 * SSID text; the SSID bytes come from the network's own beacon and are never logged. As ath12k + mac80211 do for a station
 * (mac.c / wmi.c, reference only): VDEV_START on the network's channel, PEER_CREATE (the AP), Open System authentication
 * and an association request (SSID, the AP's rates, an RSN element built from the AP's: its group cipher, CCMP pairwise,
 * PSK AKM; no HT / WMM) sent with WMI_MGMT_TX_SEND (frame in host memory), PEER_ASSOC (legacy, NEED_PTK_4_WAY), VDEV_UP;
 * 5 s held (EAPOL message 1 would arrive on the data path, not set up: only the rx ring counts are logged), then deauth,
 * VDEV_DOWN, PEER_DELETE, VDEV_STOP. No passphrase, no key. Logged: BSSID last 2 bytes, channel, RSSI, hash label, codes.
 */
static uint32_t cn_h[2], cn_l[2];
/*
 * scan116 (kits 46cn1a3 / 46cn1b1h, icepcie_qmi=11): the owner's two home networks (icecn_h1 / l1, h2 / l2 = two different
 * SSIDs now, hashes + lengths only); icecn_dp=1 adds 46cn1b1's data-path rings (0 = association only); icecn_cc=XX sets the
 * country with WMI_SET_CURRENT_COUNTRY (0x3a001, as ath12k for current_cc_support chips) after the hw mode, before the scans.
 * Every matching BSS is a candidate; the strongest untried one is joined, a failed one is cleaned up and the next tried.
 */
static int cn_dp;
static char cn_cc[4];
static int cn_qmlo, cn_qodm;            /* scan138: HOST_CAP MLO fields (icecn_qmlo=1) / dynamic_mem_support (icecn_qodm=1) */
static bool nx_td_peer;                 /* scan190 46cn2q: the teardown's PEER_DELETE (after VDEV_STOP) is done */
static uint32_t cn_unmap;               /* scan191 46cn2r: HTT peer unmaps seen */
/* scan191 46cn2r: an ADDBA request of the AP, answered from the station loop */
static struct {
	bool pending, resp_sent;
	uint32_t token, tid, win, timeout, ssn, amsdu, n, answered;
} cn_ba;
static uint32_t cn_ba_win[17];          /* the negotiated window per TID (0 = none) */
static uint32_t w_chan(uint32_t f);
static bool cn_ev(uint32_t id, const volatile uint8_t *p, uint32_t len);

static struct {
	bool found, auth_rx, assoc_rx, up, deauth_rx, sae_only;
	uint8_t bssid[6], ssid[32], rates[16], ie_rsn[32];
	uint32_t ssid_len, nrates, rsn_len, freq, cap, bint, variant, rsn_caps, rsn_group, akms;
	int rssi;
	uint32_t ev_vstart, vstart_st, txc, txc_st, auth_st, assoc_st, assoc_cap, aid, peer_conf, stopped, peer_del, kick;
	uint32_t vs_try, reg_flags_5g;          /* scan114 46cn1a2: VDEV_START attempt; the FW's rule flags for the network */
	bool reg_seen, reg_covers, skip5;
	uint32_t deauth_reason, tries, rounds, desc, seq, other_rx;
	uint64_t fpa;
	vm_offset_t fva;
	/* scan136 46cn2b: the AP's WMM / HT / VHT elements (as mac80211 + ath12k use them for the peer) */
	bool wmm, ht, vht, qos;                 /* qos: this association uses WMM + HT (q_on >= 15, the AP has both) */
	uint32_t ht_cap, ht_ampdu, vht_cap, vht_rxmap, vht_rxhi, vht_txmap, vht_txhi;
	uint8_t ht_mcs[10];
} cn;

static uint32_t
cn_le16(const volatile uint8_t *p)
{
	return p[0] | (uint32_t)p[1] << 8;
}

/* the AP's RSN element: group / pairwise / AKM suites (00-0F-AC types) -> ours: its group, CCMP, PSK (or PSK-SHA256) */
static void
cn_rsn(const volatile uint8_t *b, uint32_t l)
{
	uint32_t o = 2, n, pair_ccmp = 0, akm = 0, caps = 0, g = 0;

	cn.rsn_len = 0;
	cn.akms = 0;
	if (l < 8) {
		return;
	}
	g = b[5];
	o = 6;
	n = cn_le16(b + o);
	o += 2;
	for (uint32_t i = 0; i < n && o + 4 <= l; i++, o += 4) {
		pair_ccmp |= b[o] == 0 && b[o + 1] == 0x0f && b[o + 2] == 0xac && b[o + 3] == 4;
	}
	if (o + 2 > l) {
		return;
	}
	n = cn_le16(b + o);
	o += 2;
	for (uint32_t i = 0; i < n && o + 4 <= l; i++, o += 4) {
		if (b[o] == 0 && b[o + 1] == 0x0f && b[o + 2] == 0xac && b[o + 3] < 32) {
			cn.akms |= 1u << b[o + 3];
		}
	}
	caps = o + 2 <= l ? cn_le16(b + o) : 0;
	cn.rsn_caps = caps;
	cn.rsn_group = g;
	cn.sae_only = (cn.akms & ((1u << 2) | (1u << 6))) == 0;
	akm = (cn.akms & (1u << 2)) ? 2 : 6;
	if (!pair_ccmp || cn.sae_only) {
		return;
	}
	/* ours: version 1, group, 1 x CCMP, 1 x AKM, caps (MFPC / MFPR only when the AP requires PMF or the AKM is PSK-SHA256) */
	{
		uint8_t *r = cn.ie_rsn;
		bool mfp = (caps & 0x40) || akm == 6;
		r[0] = 48;
		r[2] = 1; r[3] = 0;
		r[4] = 0; r[5] = 0x0f; r[6] = 0xac; r[7] = (uint8_t)g;
		r[8] = 1; r[9] = 0; r[10] = 0; r[11] = 0x0f; r[12] = 0xac; r[13] = 4;
		r[14] = 1; r[15] = 0; r[16] = 0; r[17] = 0x0f; r[18] = 0xac; r[19] = (uint8_t)akm;
		r[20] = mfp ? 0xc0 & (uint8_t)(0x80 | (caps & 0x40)) : 0; r[21] = 0;
		cn.rsn_len = 22;
		if (mfp) {
			r[22] = 0; r[23] = 0;                                   /* no PMKIDs */
			r[24] = 0; r[25] = 0x0f; r[26] = 0xac; r[27] = 6;       /* group management cipher BIP-CMAC-128 */
			cn.rsn_len = 28;
		}
		r[1] = (uint8_t)(cn.rsn_len - 2);
	}
}

/* scan116: the candidate list (whole-state copies; only the network fields are used from them) */
static __typeof__(cn) cn_cand[6], cn_tmp;
static uint32_t cn_ncand;
static bool cn_filling, cn_tried[6];

/* a beacon / probe response of a matching SSID: keep what the association needs (bytes in memory only) */
static void
cn_take(const volatile uint8_t *fr, uint32_t frl, uint32_t freq, int rssi, uint32_t variant)
{
	uint32_t i = 36;

	if (q_on >= 11 && !cn_filling) {
		/* scan116: every matching BSS becomes a candidate (a known one is refreshed when it is heard stronger) */
		uint32_t s;
		for (s = 0; s < cn_ncand; s++) {
			bool same = true;
			for (int b = 0; b < 6; b++) {
				same = same && cn_cand[s].bssid[b] == fr[16 + b];
			}
			if (same) {
				break;
			}
		}
		if (s == cn_ncand) {
			if (cn_ncand >= 6) {
				return;
			}
			cn_ncand++;
		} else if (rssi <= cn_cand[s].rssi) {
			return;
		}
		cn_tmp = cn;
		bzero(&cn, sizeof(cn));
		cn_filling = true;
		cn_take(fr, frl, freq, rssi, variant);
		cn_filling = false;
		cn_cand[s] = cn;
		cn = cn_tmp;
		return;
	}
	/* scan114 46cn1a2: 2.4 GHz first (allowed in every regulatory domain), then the stronger one */
	if (cn.skip5 && freq >= 3000) {
		return;
	}
	if (cn.found && q_on >= 10 && (freq < 3000) != (cn.freq < 3000)) {
		if (freq >= 3000) {
			say("icepcie: 46cn1a2 the network also on %u MHz (rssi %d dBm): the 2.4 GHz one is kept\n", freq, rssi);
			return;
		}
	} else if (cn.found && rssi <= cn.rssi) {
		return;
	}
	cn.found = true;
	cn.variant = variant;
	cn.rssi = rssi;
	cn.freq = freq;
	cn.bint = cn_le16(fr + 32);
	cn.cap = cn_le16(fr + 34);
	cn.nrates = 0;
	cn.rsn_len = 0;
	cn.akms = 0;
	cn.wmm = cn.ht = cn.vht = false;
	for (int b = 0; b < 6; b++) {
		cn.bssid[b] = fr[16 + b];
	}
	while (i + 2 <= frl) {
		uint32_t id = fr[i], l = fr[i + 1];
		if (i + 2 + l > frl) {
			break;
		}
		if (id == 0 && l <= 32) {
			cn.ssid_len = l;
			for (uint32_t z = 0; z < l; z++) {
				cn.ssid[z] = fr[i + 2 + z];
			}
		} else if (id == 1 || id == 50) {
			for (uint32_t z = 0; z < l && cn.nrates < 16; z++) {
				cn.rates[cn.nrates++] = fr[i + 2 + z];
			}
		} else if (id == 48) {
			cn_rsn(fr + i + 2, l);
		} else if (id == 45 && l >= 26) {
			/* scan136 46cn2b: HT capabilities: info, A-MPDU parameters, the rx MCS bitmask */
			cn.ht = true;
			cn.ht_cap = cn_le16(fr + i + 2);
			cn.ht_ampdu = fr[i + 4];
			for (int z = 0; z < 10; z++) {
				cn.ht_mcs[z] = fr[i + 5 + z];
			}
		} else if (id == 191 && l >= 12) {
			/* VHT capabilities: info, rx MCS map / highest, tx MCS map / highest */
			cn.vht = true;
			cn.vht_cap = cn_le16(fr + i + 2) | cn_le16(fr + i + 4) << 16;
			cn.vht_rxmap = cn_le16(fr + i + 6);
			cn.vht_rxhi = cn_le16(fr + i + 8) & 0x1fff;
			cn.vht_txmap = cn_le16(fr + i + 10);
			cn.vht_txhi = cn_le16(fr + i + 12) & 0x1fff;
		} else if (id == 221 && l >= 7 && fr[i + 2] == 0 && fr[i + 3] == 0x50 && fr[i + 4] == 0xf2 && fr[i + 5] == 2) {
			cn.wmm = true;                          /* WMM information / parameter element */
		}
		i += 2 + l;
	}
	say("icepcie: 46cn1a network found: %s GHz ch %u (%u MHz) rssi %d dBm, SSID spelling %u (%u chars), BSSID xx:xx:xx:xx:%02x:%02x, "
	    "beacon %u TU, cap %#x, %u rates; RSN group %u, AKMs %#x (PSK %u, PSK-SHA256 %u, SAE %u), caps %#x -> our RSN %u B%s\n",
	    freq < 3000 ? "2.4" : "5", w_chan(freq), freq, rssi, variant + 1, cn.ssid_len, cn.bssid[4], cn.bssid[5], cn.bint, cn.cap,
	    cn.nrates, cn.rsn_group, cn.akms, (cn.akms >> 2) & 1, (cn.akms >> 6) & 1, (cn.akms >> 8) & 1, cn.rsn_caps, cn.rsn_len,
	    cn.sae_only ? " (SAE only: WPA3, no PSK - the association will not be tried)" : "");
	if (q_on >= 15) {
		say("icepcie: 46cn2b   its WMM %s, HT %s (cap %#x, A-MPDU %#x, MCS %02x %02x), VHT %s (cap %#x, rx map %#x, tx map %#x)\n",
		    cn.wmm ? "yes" : "no", cn.ht ? "yes" : "no", cn.ht_cap, cn.ht_ampdu, cn.ht_mcs[0], cn.ht_mcs[1], cn.vht ? "yes" : "no",
		    cn.vht_cap, cn.vht_rxmap, cn.vht_txmap);
	}
}

/* scan116: the strongest untried usable candidate becomes the network (its fields copied; the per-attempt state reset) */
static bool
cn_pick(void)
{
	int best = -1;

	for (uint32_t s = 0; s < cn_ncand; s++) {
		if (!cn_tried[s] && cn_cand[s].rsn_len && !cn_cand[s].sae_only && (best < 0 || cn_cand[s].rssi > cn_cand[best].rssi)) {
			best = (int)s;
		}
	}
	if (best < 0) {
		return false;
	}
	cn_tried[best] = true;
	cn.found = true;
	cn.variant = cn_cand[best].variant;
	cn.rssi = cn_cand[best].rssi;
	cn.freq = cn_cand[best].freq;
	cn.bint = cn_cand[best].bint;
	cn.cap = cn_cand[best].cap;
	cn.ssid_len = cn_cand[best].ssid_len;
	cn.nrates = cn_cand[best].nrates;
	cn.rsn_len = cn_cand[best].rsn_len;
	cn.akms = cn_cand[best].akms;
	cn.rsn_caps = cn_cand[best].rsn_caps;
	cn.rsn_group = cn_cand[best].rsn_group;
	cn.sae_only = false;
	memcpy(cn.bssid, cn_cand[best].bssid, 6);
	memcpy(cn.ssid, cn_cand[best].ssid, 32);
	memcpy(cn.rates, cn_cand[best].rates, 16);
	memcpy(cn.ie_rsn, cn_cand[best].ie_rsn, 32);
	/* scan136 46cn2b: the AP's WMM / HT / VHT elements too */
	cn.wmm = cn_cand[best].wmm;
	cn.ht = cn_cand[best].ht;
	cn.vht = cn_cand[best].vht;
	cn.ht_cap = cn_cand[best].ht_cap;
	cn.ht_ampdu = cn_cand[best].ht_ampdu;
	memcpy(cn.ht_mcs, cn_cand[best].ht_mcs, 10);
	cn.vht_cap = cn_cand[best].vht_cap;
	cn.vht_rxmap = cn_cand[best].vht_rxmap;
	cn.vht_rxhi = cn_cand[best].vht_rxhi;
	cn.vht_txmap = cn_cand[best].vht_txmap;
	cn.vht_txhi = cn_cand[best].vht_txhi;
	cn.qos = q_on >= 15 && cn.wmm && cn.ht;
	cn.auth_rx = cn.assoc_rx = cn.up = cn.deauth_rx = false;
	cn.ev_vstart = cn.vstart_st = cn.auth_st = cn.assoc_st = cn.aid = cn.peer_conf = cn.stopped = cn.peer_del = cn.kick = 0;
	cn.tries = cn.vs_try = 0;
	say("icepcie: 46cn1a3 candidate %d of %u chosen: network %u (%u chars), %s GHz ch %u, rssi %d dBm, BSSID xx:xx:xx:xx:%02x:%02x\n",
	    best + 1, cn_ncand, cn.variant + 1, cn.ssid_len, cn.freq < 3000 ? "2.4" : "5", w_chan(cn.freq), cn.rssi, cn.bssid[4],
	    cn.bssid[5]);
	return true;
}

/* frames for us from the chosen AP: authentication / association responses, deauthentication / disassociation */
static void
cn_rx(const volatile uint8_t *fr, uint32_t frl)
{
	bool from = true, to = true;

	if (frl < 26) {
		return;
	}
	for (int b = 0; b < 6; b++) {
		from = from && fr[10 + b] == cn.bssid[b];
		to = to && fr[4 + b] == wm.mac[b];
	}
	if (q_on >= 18 && cn.up) {
		/* scan190 46cn2q: every management frame after VDEV_UP: type / subtype, action category / code, length (no bytes) */
		static uint32_t shown;
		if (shown < 60) {
			shown++;
			say("icepcie: 46cn2q mgmt rx after VDEV_UP: fc %#04x (subtype %u%s), %u B, from the AP %s, to us %s%s at +%d ms\n", fr[0],
			    (fr[0] >> 4) & 0xf, fr[0] == 0xd0 ? " action" : fr[0] == 0xe0 ? " action no-ack" : "", frl, from ? "yes" : "no",
			    to ? "yes" : "no", "", e4_now);
			if ((fr[0] == 0xd0 || fr[0] == 0xe0) && frl >= 26) {
				say("icepcie: 46cn2q   action category %u, code %u%s\n", fr[24], fr[25], fr[24] == 3 ? (fr[25] == 0 ?
				    " (block ack: ADDBA request)" : fr[25] == 1 ? " (block ack: ADDBA response)" : fr[25] == 2 ? " (block ack: DELBA)" :
				    " (block ack)") : fr[24] == 8 ? " (SA query)" : fr[24] == 10 ? " (WNM)" : fr[24] == 5 ? " (radio measurement)" : "");
			}
		}
	}
	if (!from || !to) {
		cn.other_rx++;
		return;
	}
	if (q_on >= 19 && cn.up && fr[0] == 0xd0 && frl >= 33 && fr[24] == 3 && fr[25] == 0) {
		/*
		 * scan191 46cn2r: an ADDBA request (block ack, IEEE 802.11 9.6.4.2): dialog token, block ack parameter set (A-MSDU bit
		 * 0, policy bit 1, TID bits 5:2, buffer size bits 15:6), timeout, starting sequence control (SSN bits 15:4). Answered
		 * from the station loop as mac80211 + ath12k do: ADDBA response (status 0), then the TID's reorder queue with the
		 * window and SSN. A repeat of the request being answered is answered again.
		 */
		uint32_t ps = cn_le16(fr + 27);
		cn_ba.token = fr[26];
		cn_ba.amsdu = ps & 1;
		cn_ba.tid = (ps >> 2) & 0xf;
		cn_ba.win = ps >> 6;
		cn_ba.timeout = cn_le16(fr + 29);
		cn_ba.ssn = cn_le16(fr + 31) >> 4;
		cn_ba.n++;
		cn_ba.pending = true;
		cn_ba.resp_sent = false;
		say("icepcie: 46cn2r ADDBA request %u: token %u, TID %u, buffer %u, timeout %u TU, SSN %u, A-MSDU %u at +%d ms\n", cn_ba.n,
		    cn_ba.token, cn_ba.tid, cn_ba.win, cn_ba.timeout, cn_ba.ssn, cn_ba.amsdu, e4_now);
		return;
	}
	if (fr[0] == 0xb0 && frl >= 30) {
		cn.auth_rx = true;
		cn.auth_st = cn_le16(fr + 28);
		say("icepcie: 46cn1a AUTH response: algorithm %u, transaction %u, status %u at +%d ms\n", cn_le16(fr + 24), cn_le16(fr + 26),
		    cn.auth_st, e4_now);
	} else if ((fr[0] == 0x10 || fr[0] == 0x30) && frl >= 30) {
		cn.assoc_rx = true;
		cn.assoc_cap = cn_le16(fr + 24);
		cn.assoc_st = cn_le16(fr + 26);
		cn.aid = cn_le16(fr + 28) & 0x3fff;
		say("icepcie: 46cn1a ASSOC response: status %u, AID %u, capability %#x, %u B at +%d ms\n", cn.assoc_st, cn.aid, cn.assoc_cap,
		    frl, e4_now);
	} else if (fr[0] == 0xc0 || fr[0] == 0xa0) {
		cn.deauth_rx = true;
		cn.deauth_reason = cn_le16(fr + 24);
		say("icepcie: 46cn1a %s from the AP: reason %u at +%d ms\n", fr[0] == 0xc0 ? "DEAUTH" : "DISASSOC", cn.deauth_reason, e4_now);
	} else {
		say("icepcie: 46cn1a management frame type %#x from the AP, %u B at +%d ms\n", fr[0], frl, e4_now);
	}
}

/*
 * scan114 46cn1a2: WMI_REG_CHAN_LIST_CC_EXT (0x3a003) - the firmware's own regulatory domain (it is unprovisioned: no
 * country was set) and its 2.4 / 5 GHz rules (start-end MHz, max bandwidth, power, flags; bit 1 = NO_IR / passive), as
 * ath12k_pull_reg_chan_list_ext_update_ev reads it (reference only). The 5 GHz rules are kept to check the network's channel.
 */
static struct {
	uint16_t s, e, f;
} cn_r5[16];
static uint32_t cn_nr5;

static void
cn_reg(const volatile uint8_t *p, uint32_t len)
{
	uint32_t fl, o, n2, n5, a;
	const volatile uint8_t *f;

	if (len < 8 + 64) {
		return;
	}
	fl = e4_le32(p + 4) & 0xffff;
	f = p + 8;
	a = e4_le32(f + 8);
	n2 = e4_le32(f + 48);
	n5 = e4_le32(f + 52);
	cn.reg_seen = true;
	say("icepcie: 46cn1a2 firmware regulatory: status %u, phy %u, country %c%c (alpha2 %#x), country id %u, domain %#x, DFS region %u, "
	    "2.4 GHz bw %u-%u / 5 GHz bw %u-%u MHz, rules 2.4 GHz %u / 5 GHz %u, client type %u\n", e4_le32(f), e4_le32(f + 4),
	    (a & 0xff) >= 0x20 && (a & 0xff) < 0x7f ? (int)(a & 0xff) : '?', ((a >> 8) & 0xff) >= 0x20 && ((a >> 8) & 0xff) < 0x7f ?
	    (int)((a >> 8) & 0xff) : '?', a, e4_le32(f + 16), e4_le32(f + 20), e4_le32(f + 24), e4_le32(f + 32), e4_le32(f + 36),
	    e4_le32(f + 40), e4_le32(f + 44), n2, n5, e4_le32(f + 56));
	o = 8 + fl;                     /* the rules: an array TLV of {tlv, freq, bw/power, flags, psd} */
	if (o + 4 > len) {
		return;
	}
	o += 4;
	cn_nr5 = 0;
	for (uint32_t r = 0; r < n2 + n5 && o + 20 <= len && r < 32; r++, o += 20) {
		uint32_t fq = e4_le32(p + o + 4), bp = e4_le32(p + o + 8), fg = e4_le32(p + o + 12) & 0xffff;
		say("icepcie: 46cn1a2   rule %u (%s): %u-%u MHz, max bw %u MHz, power %u dBm, flags %#x%s%s\n", r, r < n2 ? "2.4 GHz" :
		    "5 GHz", fq & 0xffff, fq >> 16, bp & 0xffff, (bp >> 16) & 0xff, fg, (fg & 2) ? " (NO_IR)" : "", "");
		if (r >= n2 && cn_nr5 < 16) {
			cn_r5[cn_nr5].s = (uint16_t)(fq & 0xffff);
			cn_r5[cn_nr5].e = (uint16_t)(fq >> 16);
			cn_r5[cn_nr5].f = (uint16_t)fg;
			cn_nr5++;
		}
	}
}

/* does a 5 GHz rule of the firmware cover the 20 MHz channel at f */
static bool
cn_reg_covers(uint32_t f, uint32_t *flags)
{
	for (uint32_t i = 0; i < cn_nr5; i++) {
		if (f - 10 >= cn_r5[i].s && f + 10 <= cn_r5[i].e) {
			*flags = cn_r5[i].f;
			return true;
		}
	}
	return false;
}

/*
 * scan87 46sc1: a received management frame (WMI_MGMT_RX 0x7001: the MGMT_RX_HDR TLV, then the frame as a byte array).
 * Beacons (0x80) and probe responses (0x50) go into the table by a 32-bit hash of their BSSID; only the channel, the RSSI
 * (snr - 95 dBm, as ath12k), the SSID's length and a 16-bit hash of it are kept. Nothing of a frame is printed.
 */
static void
w_mgmt(const volatile uint8_t *p, uint32_t len)
{
	uint32_t o = 4, h0 = 0, freq, snr, blen, k;
	const volatile uint8_t *hd = NULL, *fr = NULL;
	uint32_t frl = 0;

	wm.mgmt_rx++;
	for (int t = 0; o + 4 <= len && t < 4; t++) {
		uint32_t h = e4_le32(p + o), tag = h >> 16, ln = h & 0xffff;
		if (o + 4 + ln > len) {
			break;
		}
		if (tag == 0x2c && ln >= 68) {
			hd = p + o + 4;
		} else if (tag == 0x11 && hd != NULL) {
			fr = p + o + 4;
			frl = ln;
		}
		o += 4 + ((ln + 3) & ~3u);
	}
	if (hd == NULL || fr == NULL) {
		return;
	}
	snr = e4_le32(hd + 4);
	blen = e4_le32(hd + 16);
	freq = e4_le32(hd + 64);
	if (blen < frl) {
		frl = blen;
	}
	if (q_on >= 8 && cn.found && frl >= 24 && fr[0] != 0x80 && fr[0] != 0x50) {
		cn_rx(fr, frl);         /* scan108 46cn1a: auth / assoc responses, deauth */
		return;
	}
	if (frl < 36 || (fr[0] != 0x80 && fr[0] != 0x50)) {
		return;
	}
	h0 = w_hash(fr + 16, 6);
	for (k = 0; k < wm.nbss && wm.bss[k].bss != h0; k++) {
	}
	if (k < wm.nbss && q_on >= 10 && !cn.found && wm.bss[k].ssid_len != 0) {
		/* scan114 46cn1a2: a known BSS seen again (e.g. the hotspot back on 2.4 GHz after a 5 GHz refusal): match it again */
		uint32_t i = 36;
		while (i + 2 <= frl) {
			uint32_t id = fr[i], l = fr[i + 1];
			if (i + 2 + l > frl) {
				break;
			}
			if (id == 0) {
				for (uint32_t v = 0; v < 2; v++) {
					if (cn_l[v] != 0 && l == cn_l[v] && w_hash(fr + i + 2, l) == cn_h[v]) {
						cn_take(fr, frl, freq, (int)snr - 95, v);
						break;
					}
				}
				break;
			}
			i += 2 + l;
		}
	}
	if (k == wm.nbss) {
		uint32_t i = 36;
		if (wm.nbss >= sizeof(wm.bss) / sizeof(wm.bss[0])) {
			return;
		}
		wm.nbss++;
		bzero(&wm.bss[k], sizeof(wm.bss[k]));
		wm.bss[k].bss = h0;
		wm.bss[k].rssi = -127;
		/* the SSID element (id 0) among the elements after timestamp / interval / capability */
		while (i + 2 <= frl) {
			uint32_t id = fr[i], l = fr[i + 1];
			if (i + 2 + l > frl) {
				break;
			}
			if (id == 0) {
				bool zero = true;
				for (uint32_t z = 0; z < l; z++) {
					zero = zero && fr[i + 2 + z] == 0;
				}
				wm.bss[k].ssid_len = (uint8_t)(zero ? 0 : l);
				wm.bss[k].ssid_h = (uint16_t)(zero ? 0 : w_hash(fr + i + 2, l));
				/* scan108 46cn1a: the test network by hash + length (either spelling) */
				for (uint32_t v = 0; v < 2 && q_on >= 8 && !zero; v++) {
					if (cn_l[v] != 0 && l == cn_l[v] && w_hash(fr + i + 2, l) == cn_h[v]) {
						cn_take(fr, frl, freq, (int)snr - 95, v);
						break;
					}
				}
				break;
			}
			i += 2 + l;
		}
	}
	wm.bss[k].freq = (uint16_t)freq;
	wm.bss[k].phases |= (uint8_t)wm.scan_phase;
	if (wm.bss[k].frames < 255) {
		wm.bss[k].frames++;
	}
	if ((int)snr - 95 > wm.bss[k].rssi) {
		wm.bss[k].rssi = (int16_t)((int)snr - 95);
	}
}

static uint32_t
w_chan(uint32_t f)
{
	return f >= 2412 && f <= 2472 ? (f - 2407) / 5 : f == 2484 ? 14 : f >= 5000 && f < 5900 ? (f - 5000) / 5 :
	       f >= 5955 ? (f - 5950) / 5 : 0;
}

/* the BSS table so far, per band (masked labels only) */
static void
w_bss_summary(const char *what)
{
	static const char *const bn[3] = { "2.4 GHz", "5 GHz", "6 GHz" };
	uint32_t c[3] = { 0, 0, 0 };

	for (uint32_t k = 0; k < wm.nbss; k++) {
		uint32_t f = wm.bss[k].freq;
		c[f < 3000 ? 0 : f < 5925 ? 1 : 2]++;
	}
	say("icepcie: 46sc1 %s: %u BSS (2.4 GHz %u, 5 GHz %u, 6 GHz %u), %u management frames received\n", what, wm.nbss, c[0], c[1],
	    c[2], wm.mgmt_rx);
	wr_log(what);
	for (int b = 0; b < 3; b++) {
		for (uint32_t k = 0; k < wm.nbss; k++) {
			uint32_t f = wm.bss[k].freq;
			if ((f < 3000 ? 0 : f < 5925 ? 1 : 2) != b) {
				continue;
			}
			if (wm.bss[k].ssid_len) {
				say("icepcie: 46sc1   %s ch %u (%u MHz) rssi %d dBm, SSID %u chars #%04x, BSSID #%04x, %u frames, seen in %s\n",
				    bn[b], w_chan(f), f, wm.bss[k].rssi, wm.bss[k].ssid_len, wm.bss[k].ssid_h, wm.bss[k].bss & 0xffff,
				    wm.bss[k].frames, wm.bss[k].phases == 3 ? "both scans" : wm.bss[k].phases == 2 ? "the active scan" :
				    "the passive scan");
			} else {
				say("icepcie: 46sc1   %s ch %u (%u MHz) rssi %d dBm, hidden SSID, BSSID #%04x, %u frames, seen in %s\n", bn[b],
				    w_chan(f), f, wm.bss[k].rssi, wm.bss[k].bss & 0xffff, wm.bss[k].frames, wm.bss[k].phases == 3 ?
				    "both scans" : wm.bss[k].phases == 2 ? "the active scan" : "the passive scan");
			}
		}
	}
}

static void
w_scanev(const volatile uint8_t *p, uint32_t len)
{
	static const char *const en[9] = { "STARTED", "COMPLETED", "BSS_CHANNEL", "FOREIGN_CHAN", "DEQUEUED", "PREEMPTED",
		                           "START_FAILED", "RESTARTED", "FOREIGN_CHAN_EXIT" };
	/* scan100 46sc4: wmi_scan_completion_reason as ath12k's wmi.h - 0 COMPLETED (46sc1-46sc3 read 0 as "none" / failure) */
	static const char *const rn[6] = { "COMPLETED", "CANCELLED", "PREEMPTED", "TIMEDOUT", "INTERNAL_FAILURE", "?" };
	uint32_t ty, rs, f;
	const char *n = "?";

	wm.scan_ev++;
	if (len < 8 + 28) {
		return;
	}
	ty = e4_le32(p + 8);
	rs = e4_le32(p + 12);
	f = e4_le32(p + 16);
	for (int b = 0; b < 9; b++) {
		if (ty == (1u << b)) {
			n = en[b];
		}
	}
	if (ty == 1) {
		wm.scan_started = true;
	} else if (ty == 2 || ty == 0x10 || ty == 0x40) {
		wm.scan_done = true;
		wm.scan_failed = ty != 2 || rs != 0;
		say("icepcie: 46sc4 scan end: event %#x reason %u = %s -> %s\n", ty, rs, rs < 5 ? rn[rs] : "?",
		    wm.scan_failed ? "failure" : "COMPLETED (ok)");
	}
	if (ty != 4 && ty != 8 && ty != 0x100) {
		say("icepcie: 46sc1 scan event %s (%#x) reason %s, scan id %u, vdev %u at +%d ms\n", n, ty, rs < 6 ? rn[rs] : "?",
		    e4_le32(p + 24), e4_le32(p + 28), e4_now);
	} else if (wm.scan_ev < 400) {
		say("icepcie: 46sc1 scan event %s %u MHz (ch %u) at +%d ms\n", n, f, w_chan(f), e4_now);
	}
}

/* one WMI event (after the HTC header): id, TLVs, the service-ready fields */
static void
w_wmi(const volatile uint8_t *p, uint32_t len)
{
	uint32_t id, o = 4;
	char l[440];
	int lo = 0;

	if (len < 4) {
		return;
	}
	id = e4_le32(p) & 0xffffffu;
	wm.ev++;
	if (id == 0x7001) {
		w_mgmt(p, len);         /* no TLV / hex lines: they would carry names and addresses */
		return;
	}
	if (id == 0x3001) {
		w_scanev(p, len);
		return;
	}
	if (q_on >= 8 && cn_ev(id, p, len)) {
		return;                 /* scan108 46cn1a: the station's events */
	}
	if (id == 0x4010) {
		wm.hwmode_resp = true;
		wm.hwmode_st = len >= 12 ? e4_le32(p + 8) : ~0u;
	} else if (id == 0x3a003 || id == 0x3a001) {
		wm.reg_ev++;
		if (id == 0x3a003 && q_on >= 10) {
			cn_reg(p, len);         /* scan114 46cn1a2: the firmware's regulatory rules */
		}
	}
	l[0] = 0;
	while (o + 4 <= len && lo < (int)sizeof(l) - 24) {
		uint32_t h = e4_le32(p + o), tag = h >> 16, tl = h & 0xffff;
		lo += snprintf(l + lo, sizeof(l) - (size_t)lo, " [%u:%u]", tag, tl);
		o += 4 + ((tl + 3) & ~3u);
	}
	say("icepcie: 46wm1 WMI event %#x%s, %u B at +%d ms, TLVs (tag:len):%s\n", id, id == 1 ? " SERVICE_READY" : id == 2 ?
	    " READY" : id == 0x4009 ? " SERVICE_READY_EXT" : id == 0x4022 ? " SERVICE_READY_EXT2" : "", len, e4_now, l);
	if (id == 1 && len >= 8 + 128) {
		const volatile uint8_t *f = p + 8;      /* the fixed-parameter TLV's value */
		uint32_t tl = e4_le32(p + 4) & 0xffff;
		wm.svc_ready = true;
		wm.rf_chains = e4_le32(f + 36);
		say("icepcie: 46wm1 SERVICE_READY: fw build %#x, abi %#x / %#x, phy capability %#x, num rf chains %u, ht cap %#x, vht "
		    "cap %#x, vht mcs %#x, tx power %u..%u, sys cap %#x, num mem reqs %u, max scan channels %u, hw bd id %#x, max "
		    "macs %u, sub feat %#x, dbs hw modes %u, txrx chainmask %#x (2G tx %#x rx %#x, 5G tx %#x rx %#x), msdu desc %u "
		    "(fixed TLV %u B)\n", e4_le32(f), e4_le32(f + 4), e4_le32(f + 8), e4_le32(f + 28), e4_le32(f + 36), e4_le32(f + 40),
		    e4_le32(f + 44), e4_le32(f + 48), e4_le32(f + 52), e4_le32(f + 56), e4_le32(f + 60), e4_le32(f + 72), e4_le32(f + 76),
		    e4_le32(f + 80), e4_le32(f + 104), e4_le32(f + 108), e4_le32(f + 112), e4_le32(f + 116), e4_le32(f + 116) & 0xff,
		    (e4_le32(f + 116) >> 8) & 0xff, (e4_le32(f + 116) >> 16) & 0xff, e4_le32(f + 116) >> 24, e4_le32(f + 124), tl);
		/* the other TLVs: the service bitmap (uint32 array), hal reg capabilities, mem reqs (struct array) */
		o = 4;
		for (int t = 0; o + 4 <= len && t < 12; t++) {
			uint32_t h = e4_le32(p + o), tag = h >> 16, ln = h & 0xffff;
			const volatile uint8_t *v = p + o + 4;
			if (t > 0 && ln >= 16 && tag == 0x12 /* WMI_TAG_ARRAY_STRUCT (18) */) {
				/* the memory requests: TLV-wrapped structs {req_id, unit_size, num_unit_info, num_units} */
				for (uint32_t k = 0; k + 20 <= ln && k < 20 * 16; k += 20) {
					say("icepcie: 46wm1 SERVICE_READY mem req: tag %u id %u unit size %u unit info %#x units %u\n",
					    e4_le32(v + k) >> 16, e4_le32(v + k + 4), e4_le32(v + k + 8), e4_le32(v + k + 12), e4_le32(v + k + 16));
				}
			}
			o += 4 + ((ln + 3) & ~3u);
		}
	} else if (id == 0x4009) {
		wm.svc_ext = true;
		/* scan87: the MAC / PHY capabilities (tag 0x210 inside the struct arrays): their pdev id and bands */
		o = 4;
		for (int t = 0; o + 4 <= len && t < 24; t++) {
			uint32_t h = e4_le32(p + o), tag = h >> 16, ln = h & 0xffff;
			if (o + 4 + ln > len) {
				break;
			}
			if (tag == 0x12) {
				for (uint32_t k = 0; k + 8 <= ln;) {
					uint32_t sh = e4_le32(p + o + 4 + k), st = sh >> 16, sl = sh & 0xffff;
					if (st == 0x210 && sl >= 20) {
						const volatile uint8_t *v = p + o + 4 + k + 4;
						say("icepcie: 46wm2 MAC_PHY_CAPABILITIES: hw mode %u, pdev id %u, phy id %u, bands %#x (%s%s)\n",
						    e4_le32(v), e4_le32(v + 4) & 0xffff, e4_le32(v + 8), e4_le32(v + 16), (e4_le32(v + 16) & 1) ?
						    "2.4 GHz " : "", (e4_le32(v + 16) & 2) ? "5 GHz" : "");
						if (!wm.pdev_seen) {
							wm.pdev_seen = true;
							wm.pdev_id = e4_le32(v + 4) & 0xffff;
						}
						wm.pdev_bands |= e4_le32(v + 16);
					}
					k += 4 + ((sl + 3) & ~3u);
				}
			}
			o += 4 + ((ln + 3) & ~3u);
		}
	} else if (id == 0x4022) {
		wm.svc_ext2 = true;
	} else if (id == 2) {
		wm.wmi_ready = true;
	}
	if (id == 1 || id == 0x4009 || id == 0x4022 || id == 2 || wm.ev <= 40) {
		/* the first 64 B in hex (no address data before READY; READY's MAC is not printed here) */
		char hx[200];
		int ho = 0;
		for (uint32_t k = 0; k < len && k < 64 && id != 2; k += 4) {
			ho += snprintf(hx + ho, sizeof(hx) - (size_t)ho, " %08x", e4_le32(p + k));
		}
		if (ho) {
			say("icepcie: 46wm1 WMI %#x hex:%s\n", id, hx);
		}
	}
	if (id == 2 && len >= 4 + 4 + 24 + 8) {
		/* READY: abi (24 B) then the MAC address (wmi_mac_addr: 6 B in 8): only its last 2 bytes are logged */
		const volatile uint8_t *m = p + 8 + 24;
		for (int b = 0; b < 6; b++) {
			wm.mac[b] = m[b];
		}
		wm.ready_status = e4_le32(p + 8 + 32);
		say("icepcie: 46wm2 READY: status %#x, MAC xx:xx:xx:xx:%02x:%02x (masked), extra MACs %u, peers %u + %u at +%d ms\n",
		    wm.ready_status, m[4], m[5], e4_le32(p + 8 + 40), e4_le32(p + 8 + 44), e4_le32(p + 8 + 48), e4_now);
		if (q_on >= 15) {
			qm_page_check("at WMI READY (baseline)");       /* scan136 46cn2b */
		}
		if (q_on >= 17) {
			qm_probe("at WMI READY");                       /* scan139 46cn2p */
			qm_smmu("at WMI READY");
		}
	}
}

/* one received HTC frame */
static void
w_htc(int i, const volatile uint8_t *p, uint32_t len)
{
	uint32_t info, eid, flags, plen, tlen = 0;

	if (len < 8) {
		say("icepcie: 46wm1 CE%u rx %u B: shorter than the HTC header\n", w_cfg[i].ce, len);
		return;
	}
	info = e4_le32(p);
	eid = info & 0xff;
	flags = (info >> 8) & 0xff;
	plen = info >> 16;
	if (flags & 2) {
		tlen = e4_le32(p + 4) & 0xff;
		if (tlen <= plen && tlen >= 4) {
			/* trailer records: credit reports {eid, credits, 0, 0} */
			const volatile uint8_t *t = p + 8 + plen - tlen;
			for (uint32_t k = 0; k + 4 <= tlen;) {
				uint32_t rid = t[k], rl = t[k + 1];
				if (rid == 1) {
					for (uint32_t c = 0; c + 4 <= rl; c += 4) {
						if (wm.conn && t[k + 4 + c] == wm.wmi_eid) {
							wm.wcred += t[k + 5 + c];
						}
						if (q_on < 4 || wm.ev < 12) {
							say("icepcie: 46wm1 HTC credit report: ep %u +%u credits (WMI credits now %u)\n", t[k + 4 + c],
							    t[k + 5 + c], wm.wcred);
						}
					}
				}
				k += 4 + rl;
			}
		}
	}
	if (eid == 0) {
		uint32_t mid = plen >= 2 ? (p[8] | (uint32_t)p[9] << 8) : 0;
		if (mid == 1 && plen >= 8) {
			wm.credits = e4_le32(p + 8) >> 16;
			wm.credit_size = e4_le32(p + 12) & 0xffff;
			wm.max_ep = (e4_le32(p + 12) >> 16) & 0xff;
			wm.ready = true;
			say("icepcie: 46wm1 HTC READY: %u credits of %u B, %u endpoints%s at +%d ms\n", wm.credits, wm.credit_size,
			    wm.max_ep, plen >= 12 ? " (extended)" : "", e4_now);
		} else if (mid == 3 && plen >= 12 && (e4_le32(p + 8) >> 16) == 0x300) {
			/* scan90 46sc2: the HTT data-message service's endpoint */
			uint32_t fl = e4_le32(p + 12);
			wm.htt_eid = (fl >> 8) & 0xff;
			wm.htt_conn = (fl & 0xff) == 0;
			say("icepcie: 46sc2 HTC CONNECT_SERVICE_RESP: service 0x300 (HTT) status %u, endpoint %u, max message %u B at +%d ms\n",
			    fl & 0xff, wm.htt_eid, fl >> 16, e4_now);
			if (!wm.htt_conn) {
				wm.htt_eid = 0xff;
				wm.htt_conn = true;     /* go on with WMI anyway (logged) */
			}
		} else if (mid == 3 && plen >= 12) {
			uint32_t fl = e4_le32(p + 12);
			wm.htc_st = fl & 0xff;
			wm.wmi_eid = (fl >> 8) & 0xff;
			wm.wmi_maxlen = fl >> 16;
			wm.conn = true;
			wm.wcred = wm.credits;          /* the connect asked for all of them (RECV_ALLOC) */
			say("icepcie: 46wm1 HTC CONNECT_SERVICE_RESP: service %#x status %u (%s), endpoint %u, max message %u B at +%d ms\n",
			    e4_le32(p + 8) >> 16, wm.htc_st, wm.htc_st == 0 ? "SUCCESS" : "FAILED", wm.wmi_eid, wm.wmi_maxlen, e4_now);
		} else {
			say("icepcie: 46wm1 HTC EP0 message %u, %u B\n", mid, plen);
		}
		return;
	}
	if (wm.conn && eid == wm.wmi_eid) {
		w_wmi(p + 8, plen - tlen);
	} else if (q_on >= 6 && wm.htt_conn && eid == wm.htt_eid) {
		/* scan90 46sc2: HTT target-to-host: message type in bits 7:0 of the first word (0 = VERSION_CONF) */
		uint32_t w0 = plen - tlen >= 4 ? e4_le32(p + 8) : 0;
		wm.htt_rx++;
		if (q_on >= 11 && ((w0 & 0xff) == 3 || (w0 & 0xff) == 0x1e || (w0 & 0xff) == 0x2b)) {
			nx_peer_map(p + 8, plen - tlen);        /* scan117 46cn1b2: the AP's peer id / AST */
		}
		if (q_on >= 19 && ((w0 & 0xff) == 4 || (w0 & 0xff) == 0x1f || (w0 & 0xff) == 0x2c)) {
			/* scan191 46cn2r: HTT peer unmap (PEER_UNMAP / UNMAP2 / UNMAP3): the firmware let go of a peer */
			cn_unmap++;
			say("icepcie: 46cn2r HTT peer unmap (type %#x): peer id %u at +%d ms\n", w0 & 0xff, w0 >> 16, e4_now);
		}
		if ((w0 & 0xff) == 0 && !wm.htt_ver) {
			wm.htt_ver = true;
			wm.htt_min = (w0 >> 8) & 0xff;
			wm.htt_maj = (w0 >> 16) & 0xff;
			say("icepcie: 46sc2 HTT VERSION_CONF: %u.%u (ath12k expects major 3) at +%d ms\n", wm.htt_maj, wm.htt_min, e4_now);
		} else if (wm.htt_rx <= 40) {
			say("icepcie: 46sc2 HTT message type %u, %u B (word0 %08x)\n", w0 & 0xff, plen - tlen, w0);
		}
	} else {
		say("icepcie: 46wm1 HTC ep %u (not WMI's %u): %u B on CE%u, flags %#x\n", eid, wm.wmi_eid, plen, w_cfg[i].ce, flags);
	}
}

/* everything the device completed on CE1 / CE2: process, give the buffers back */
static void
w_rx_poll(void)
{
	for (int i = 1; i <= 2; i++) {
		uint32_t hp = w_rdp(100 + w_cfg[i].ce), n = wm.sts[i].n, k = 0;
		if (hp >= 4 * n || (hp & 3)) {
			continue;
		}
		while (wm.sts[i].tp != hp && k < n) {
			uint32_t slot = wm.sts[i].tp / 4, b = (wm.dst[i].tp / 2), len;
			vm_offset_t s = wm.sts[i].va + 16 * slot;
			len = *(volatile uint32_t *)s >> 16;
			*(volatile uint32_t *)s &= 0xffffu;
			wm.rx[i]++;
			if (len == 0 || len > W_RXSZ) {
				say("icepcie: 46wm1 CE%u rx slot %u: length %u (bad)\n", w_cfg[i].ce, b, len);
			} else {
				w_htc(i, (const volatile uint8_t *)(wm.rxva[i] + (vm_offset_t)b * W_RXSZ), len);
			}
			/* the same buffer back at the dst ring's HP */
			{
				uint32_t hs = wm.dst[i].hp / 2;
				vm_offset_t d = wm.dst[i].va + 8 * hs;
				uint64_t pa = wm.rxpa[i] + (uint64_t)hs * W_RXSZ;
				*(volatile uint32_t *)d = (uint32_t)pa;
				*(volatile uint32_t *)(d + 4) = (uint32_t)((pa >> 32) & 0xff);
				wm.dst[i].hp = (wm.dst[i].hp + 2) % (2 * n);
			}
			wm.dst[i].tp = (wm.dst[i].tp + 2) % (2 * n);
			wm.sts[i].tp = (wm.sts[i].tp + 4) % (4 * n);
			k++;
		}
		if (k) {
			__asm__ volatile ("dsb sy" ::: "memory");
			w_shadow(wm.sts[i].sh, wm.sts[i].tp);
			w_shadow(wm.dst[i].sh, wm.dst[i].hp);
		}
	}
}

/*
 * ---- scan87: WMI commands (46wm2: WMI_INIT; 46sc1: hw mode, channel list, vdev, scans) on the WMI endpoint (CE3) -------
 * Layouts as ath12k's (wmi.c / wmi.h: reference only): a 4 B command header (id, bits 23:0), then TLVs - header = tag
 * << 16 | value length; a fixed-parameter TLV's length excludes its own header. HTC credits: ceil(frame / credit size),
 * returned by the target's credit reports; a command waits for them (logged).
 */
static uint8_t w_cmd[W_RXSZ];
static uint32_t w_credit_wait;

static uint32_t
w_tlv(uint32_t o, uint32_t tag, uint32_t len)
{
	w_le(w_cmd + o, tag << 16 | len);
	return o + 4;
}

static uint32_t
w_u32(uint32_t o, uint32_t v)
{
	w_le(w_cmd + o, v);
	return o + 4;
}

/* the command at w_cmd + 4, len bytes after the header: false = not sent now (no credits) */
static bool
w_wmi_send(uint32_t cmd, uint32_t len, const char *name)
{
	uint32_t need = (len + 4 + 8 + wm.credit_size - 1) / (wm.credit_size ? wm.credit_size : 1);

	if (wm.wcred < need) {
		if (w_credit_wait++ % 1000 == 0) {
			say("icepcie: 46wm2 %s waits for HTC credits (have %u, need %u)\n", name, wm.wcred, need);
		}
		return false;
	}
	w_credit_wait = 0;
	w_le(w_cmd, cmd & 0xffffffu);
	if (!w_send(3, wm.wmi_eid, 1 /* NEED_CREDIT_UPDATE */, w_cmd, len + 4, name)) {
		return false;
	}
	wm.wcred -= need;
	wm.wsent++;
	say("icepcie: 46wm2 WMI command %#x %s: %u B, %u credit(s) used, %u left at +%d ms\n", cmd, name, len + 4, need, wm.wcred,
	    e4_now);
	return true;
}

/* WMI_INIT: init TLV (host abi 0, no host memory chunks), resource config (ath12k's WCN7850 values), empty chunk array */
static bool
w_init(void)
{
	const uint32_t rf = wm.rf_chains >= 1 && wm.rf_chains <= 4 ? wm.rf_chains : 2, cm = (1u << rf) - 1;
	const uint32_t rc[72] = { 4, 16, 3, 3, 2, 32, 16, cm, cm, 100, 100, 100, 40, 1, 4, 3, 3, 8, 0, 0, 0, 1024, 0, 0, 0, 0, 0, 2,
		0x400, 0xa, 1, 8, 2, 0x20, 0x16, 0, 0, 0, 0, 0, 0, 0, 0, (1u << 5) | (1u << 18), 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 1, 0,
		0, 0, 0, 0, 0, 0, 0, 0, 0, (1u << 9) | (1u << 18), 1u << 4, 0, 0, 0 };
	uint32_t o = 4;

	if (q_on >= 16 && cn_dp >= 2) {
		dp_cc_setup();                  /* scan137 46cn2d: WBM cookie conversion before WMI_INIT, as Linux */
	}

	o = w_tlv(o, 0x4a, 28);         /* WMI_TAG_INIT_CMD: host abi (6 words) = 0, num_host_mem_chunks = 0 */
	for (int i = 0; i < 7; i++) {
		o = w_u32(o, 0);
	}
	o = w_tlv(o, 0x4b, 4 * 72);     /* WMI_TAG_RESOURCE_CONFIG */
	for (int i = 0; i < 72; i++) {
		o = w_u32(o, rc[i]);
	}
	o = w_tlv(o, 0x12, 0);          /* the host memory chunks: none (SERVICE_READY asked for 0) */
	say("icepcie: 46wm2 WMI_INIT: resource config = ath12k's WCN7850 values (vdevs 4, peers 16, tids 32, chain masks %#x, "
	    "decap native wifi, use_pdev_id 1, flag1 %#x, flags2 %#x, host service flags %#x: REG_CC_EXT), 0 host memory chunks\n",
	    cm, rc[43], rc[67], rc[68]);
	return w_wmi_send(0x1, o - 4, "WMI_INIT");
}

static bool
w_hwmode(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x203, 12);        /* WMI_TAG_PDEV_SET_HW_MODE_CMD: pdev SOC (0), hw mode DBS (1), no band-to-mac */
	o = w_u32(o, 0);
	o = w_u32(o, 1);
	o = w_u32(o, 0);
	return w_wmi_send(0x401e, o - 4, "PDEV_SET_HW_MODE (DBS)");
}

/*
 * the scan channel list (ours, conservative): 2.4 GHz ch 1-11 and 5 GHz ch 36-48 may be scanned actively; 2.4 GHz 12-13,
 * 5 GHz 52-64 / 100-144 (DFS) and 149-165 passive only. Mode 11g / 11a, 17 dBm (reg / tx) as the power limit.
 */
static const uint16_t w_freqs[38] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472, 5180, 5200,
	                              5220, 5240, 5260, 5280, 5300, 5320, 5500, 5520, 5540, 5560, 5580, 5600, 5620, 5640, 5660, 5680,
	                              5700, 5720, 5745, 5765, 5785, 5805, 5825 };

static bool
w_active_ok(uint32_t f)
{
	return (f >= 2412 && f <= 2462) || (f >= 5180 && f <= 5240);
}

static bool
w_chanlist(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x4f, 12);         /* WMI_TAG_SCAN_CHAN_LIST_CMD: num, flags, pdev */
	o = w_u32(o, 38);
	o = w_u32(o, 0);
	o = w_u32(o, W_PDEV);
	o = w_tlv(o, 0x12, 38 * 28);
	for (int i = 0; i < 38; i++) {
		uint32_t f = w_freqs[i], info = f < 3000 ? 1 : 0;      /* MODE_11G / MODE_11A */
		if (!w_active_ok(f)) {
			info |= 1u << 7;                                     /* PASSIVE */
		}
		if (f >= 5260 && f <= 5720) {
			info |= 1u << 10;                                    /* DFS */
		}
		o = w_tlv(o, 0x50, 24);                                      /* WMI_TAG_CHANNEL */
		o = w_u32(o, f);
		o = w_u32(o, f);                                             /* band_center_freq1 (20 MHz) */
		o = w_u32(o, 0);
		o = w_u32(o, info);
		o = w_u32(o, 17u << 8 | 17u << 16);                          /* max / max reg power 17 dBm */
		o = w_u32(o, 17u << 8);                                      /* max tx power */
	}
	say("icepcie: 46sc1 SCAN_CHAN_LIST: 38 channels for pdev %u (15 active-allowed: 2.4 GHz 1-11, 5 GHz 36-48; 23 passive: 12-13, "
	    "52-64 / 100-144 DFS, 149-165)\n", wm.pdev_id);
	return w_wmi_send(0x3003, o - 4, "SCAN_CHAN_LIST");
}

static bool
w_vdev(void)
{
	uint32_t o = 4, rf = wm.rf_chains >= 1 && wm.rf_chains <= 4 ? wm.rf_chains : 2;

	o = w_tlv(o, 0x56, 44);         /* WMI_TAG_VDEV_CREATE_CMD */
	o = w_u32(o, 0);                /* vdev id */
	o = w_u32(o, 2);                /* STA */
	o = w_u32(o, 0);                /* subtype none */
	memcpy(w_cmd + o, wm.mac, 6);   /* the READY address (the vdev's own, never logged in full) */
	w_cmd[o + 6] = 0;
	w_cmd[o + 7] = 0;
	o += 8;
	o = w_u32(o, 2);                /* num_cfg_txrx_streams */
	o = w_u32(o, W_PDEV);
	o = w_u32(o, q_on >= 13 ? 1u : 0);      /* mbssid flags (scan119: NON_MBSSID_AP, as ath12k's vdev create) */
	o = w_u32(o, 0);                /* mbssid tx vdev */
	o = w_u32(o, 0);                /* vdev stats id valid */
	o = w_u32(o, 0);
	o = w_tlv(o, 0x12, 2 * 16);
	for (uint32_t b = 0; b < 2; b++) {
		o = w_tlv(o, 0x19b, 12);        /* WMI_TAG_VDEV_TXRX_STREAMS: band 0 2G / 1 5G */
		o = w_u32(o, b);
		o = w_u32(o, rf);
		o = w_u32(o, rf);
	}
	say("icepcie: 46sc1 VDEV_CREATE: vdev 0, STA, pdev %u, address xx:xx:xx:xx:%02x:%02x, %u tx / rx streams per band\n",
	    wm.pdev_id, wm.mac[4], wm.mac[5], rf);
	return w_wmi_send(0x5001, o - 4, "VDEV_CREATE");
}

/* START_SCAN: phase 1 passive on all 38 channels, phase 2 active (wildcard SSID, broadcast probe) on the 15 allowed ones */
static bool
w_scan(uint32_t ph)
{
	uint32_t o = 4, nch = 0, chl[38];

	for (int i = 0; i < 38; i++) {
		if (ph == 1 || w_active_ok(w_freqs[i])) {
			chl[nch++] = w_freqs[i];
		}
	}
	o = w_tlv(o, 0x4d, 156);        /* WMI_TAG_START_SCAN_CMD */
	if (q_on >= 6) {
		/* scan90 46sc2: ath12k's ids - scan id ATH12K_SCAN_ID (0xa000), scan req id 1 (46sc1 had them the other way) */
		o = w_u32(o, 0xa000u);
		o = w_u32(o, 1);
	} else {
		o = w_u32(o, ph);               /* scan id */
		o = w_u32(o, 0xa000u | ph);     /* scan req id */
	}
	o = w_u32(o, 0);                /* vdev */
	o = w_u32(o, 1);                /* priority LOW */
	o = w_u32(o, 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x40);    /* STARTED COMPLETED BSS_CHANNEL FOREIGN_CHAN DEQUEUED START_FAILED */
	o = w_u32(o, 50);               /* dwell active */
	o = w_u32(o, 150);              /* dwell passive */
	o = w_u32(o, 50);               /* min rest */
	o = w_u32(o, 500);              /* max rest */
	o = w_u32(o, 0);                /* repeat probe */
	o = w_u32(o, 0);                /* probe spacing */
	o = w_u32(o, 0);                /* idle */
	o = w_u32(o, 20000);            /* max scan time */
	o = w_u32(o, 5);                /* probe delay */
	o = w_u32(o, ph == 1 ? 0x1 : 0x2);      /* ctrl flags: PASSIVE / ADD_BCAST_PROBE_REQ */
	o = w_u32(o, 0);                /* burst duration */
	o = w_u32(o, nch);
	o = w_u32(o, 1);                /* num bssid (broadcast) */
	o = w_u32(o, ph == 1 ? 0 : 1);  /* num ssids (active: one wildcard) */
	o = w_u32(o, 0);                /* ie len */
	o = w_u32(o, 0);                /* n_probes */
	for (int i = 0; i < 4; i++) {
		o = w_u32(o, 0);        /* mac addr / mask: no randomisation */
	}
	for (int i = 0; i < 8; i++) {
		o = w_u32(o, 0);        /* ie bitmap */
	}
	for (int i = 0; i < 6; i++) {
		o = w_u32(o, 0);        /* vendor oui, ctrl ext, dwell 2g / 6g / passive 6g, start offset */
	}
	o = w_tlv(o, 0x10, 4 * nch);
	for (uint32_t i = 0; i < nch; i++) {
		o = w_u32(o, chl[i]);
	}
	o = w_tlv(o, 0x13, ph == 1 ? 0 : 36);
	if (ph != 1) {
		o = w_u32(o, 0);        /* ssid_len 0 = wildcard */
		bzero(w_cmd + o, 32);
		o += 32;
	}
	o = w_tlv(o, 0x13, 8);
	memset(w_cmd + o, 0xff, 6);     /* bssid ff:ff:ff:ff:ff:ff */
	w_cmd[o + 6] = 0;
	w_cmd[o + 7] = 0;
	o += 8;
	o = w_tlv(o, 0x11, 0);          /* no extra IEs */
	wm.scan_phase = ph;
	wm.scan_started = wm.scan_done = wm.scan_failed = false;
	say("icepcie: 46sc1 START_SCAN %u (%s): %u channels, dwell %u ms, max 20 s%s\n", ph, ph == 1 ? "PASSIVE, receive only" :
	    "ACTIVE, wildcard probe requests", nch, ph == 1 ? 150 : 50, ph == 1 ? "" : " (2.4 GHz 1-11, 5 GHz 36-48 only)");
	return w_wmi_send(0x3001, o - 4, ph == 1 ? "START_SCAN passive" : "START_SCAN active");
}

/* scan90 46sc2: WMI_PDEV_SET_PARAM (as ath12k_mac_start: PMF_QOS 1, DYNAMIC_BW 1, ARP_AC_OVERRIDE 0) */
static bool
w_pdev_param(uint32_t id, uint32_t v, const char *name)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x52, 12);
	o = w_u32(o, W_PDEV);
	o = w_u32(o, id);
	o = w_u32(o, v);
	return w_wmi_send(0x4003, o - 4, name);
}

/* scan90 46sc2: WMI_VDEV_SET_PARAM NSS (= the rf chains), as ath12k_mac_vdev_create */
static bool
w_vdev_nss(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x5f, 12);
	o = w_u32(o, 0);
	o = w_u32(o, 0x22);             /* WMI_VDEV_PARAM_NSS */
	o = w_u32(o, wm.rf_chains >= 1 && wm.rf_chains <= 4 ? wm.rf_chains : 2);
	return w_wmi_send(0x5008, o - 4, "VDEV_SET_PARAM NSS");
}

/*
 * scan118 46cn1a4 (icepcie_qmi>=12): the rest of ath12k's start sequence that 46cn1a-46cn1b2 lacked (status 8 with
 * "chain mask 0"): ath12k_mac_start's __ath12k_set_antenna (PDEV_SET_PARAM TX_CHAIN_MASK / RX_CHAIN_MASK = the pdev's
 * chain masks), and ath12k_mac_vdev_create's station parameters (STA_POWERSAVE_PARAM RX_WAKE_POLICY WAKE /
 * TX_WAKE_THRESHOLD ALWAYS / PSPOLL_COUNT NO_MAX, STA_POWERSAVE_MODE disabled, VDEV_SET_PARAM RTS_THRESHOLD).
 */
static bool
w_vdev_param(uint32_t id, uint32_t v, const char *name)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x5f, 12);         /* WMI_TAG_VDEV_SET_PARAM_CMD */
	o = w_u32(o, 0);
	o = w_u32(o, id);
	o = w_u32(o, v);
	return w_wmi_send(0x5008, o - 4, name);
}

static bool
w_sta_ps(uint32_t param, uint32_t v, const char *name)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x6d, 12);         /* WMI_TAG_STA_POWERSAVE_PARAM_CMD: vdev, param, value */
	o = w_u32(o, 0);
	o = w_u32(o, param);
	o = w_u32(o, v);
	return w_wmi_send(0x9002, o - 4, name);
}

static bool
w_ps_mode_off(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x6c, 8);          /* WMI_TAG_STA_POWERSAVE_MODE_CMD: vdev, mode 0 (disabled) */
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	return w_wmi_send(0x9001, o - 4, "STA_POWERSAVE_MODE disabled");
}

/* scan90 46sc2: HTT VERSION_REQ on the HTT endpoint (CE4; no HTC credit flow): type 0, TCL metadata version option v2 */
static bool
w_htt_ver(void)
{
	uint8_t m[8];

	if (!wm.htt_conn || wm.htt_eid == 0xff) {
		return false;
	}
	w_le(m, 0);                                     /* HTT_H2T_MSG_TYPE_VERSION_REQ */
	w_le(m + 4, 5u | 4u << 8 | 2u << 16);           /* option tag TCL_METADATA_VERSION, len 4, value 2 */
	return w_send(4, wm.htt_eid, 0, m, 8, "HTT VERSION_REQ");
}

/* scan90 46sc2: WMI_STOP_SCAN of our scan (requestor / scan id 0xa000, req type 0 = one scan) */
static bool
w_stop_scan(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x4e, 20);
	o = w_u32(o, 0xa000u);
	o = w_u32(o, 0xa000u);
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_u32(o, W_PDEV);
	return w_wmi_send(0x3002, o - 4, "STOP_SCAN");
}

/* ---- scan108 46cn1a: the station's WMI commands (layouts as ath12k's wmi.c / wmi.h) ---- */
static uint32_t
cn_mac(uint32_t o, const uint8_t *a)
{
	for (int b = 0; b < 6; b++) {
		w_cmd[o + b] = a[b];
	}
	w_cmd[o + 6] = 0;
	w_cmd[o + 7] = 0;
	return o + 8;
}

static bool
cn_vstart(void)
{
	uint32_t o = 4, f = cn.freq, info = f < 3000 ? 1 : 0;   /* MODE_11G / MODE_11A */

	/* scan114 46cn1a2: attempt 0 as 46cn1a; 1 without PASSIVE; 2 HT20 (11ng / 11na) with ALLOW_HT, without PASSIVE */
	if (cn.vs_try == 2) {
		info = (f < 3000 ? 5u : 4u) | 1u << 11;
	}
	/* scan136 46cn2b: a WMM + HT association runs at 20 MHz: 11ng HT20 / 11na HT20, 11ac VHT20 when the AP has VHT (5 GHz) */
	cn.qos = q_on >= 15 && cn.wmm && cn.ht;
	if (cn.qos) {
		info = f < 3000 ? 5u | 1u << 11 : cn.vht ? 8u | 1u << 11 | 1u << 12 : 4u | 1u << 11;
	}
	if (!w_active_ok(f) && cn.vs_try == 0) {
		info |= 1u << 7;                                 /* PASSIVE (as our channel list) */
	}
	if (q_on >= 10 && f >= 5000) {
		uint32_t rf = 0;
		cn.reg_covers = cn_reg_covers(f, &rf);
		cn.reg_flags_5g = rf;
		say("icepcie: 46cn1a2 %u MHz in the firmware's 5 GHz rules: %s (flags %#x)\n", f, !cn.reg_seen ? "no regulatory event seen" :
		    cn.reg_covers ? "yes" : "NO", rf);
	}
	if (f >= 5260 && f <= 5720) {
		info |= 1u << 10;                                /* DFS */
	}
	o = w_tlv(o, 0x58, 112);        /* WMI_TAG_VDEV_START_REQUEST_CMD */
	o = w_u32(o, 0);                /* vdev */
	o = w_u32(o, 0);                /* requestor */
	o = w_u32(o, cn.bint ? cn.bint : 100);
	o = w_u32(o, 1);                /* dtim */
	o = w_u32(o, 1u << 3);          /* LDPC_RX_ENABLED, as ath12k */
	for (int i = 0; i < 9; i++) {
		o = w_u32(o, 0);        /* ssid (a station sends none) */
	}
	for (int i = 0; i < 14; i++) {
		/* ... preferred tx / rx streams 2 ...; scan119 46cn1a5: as ath12k_mac_vdev_start_restart, mbssid_flags
		 * NON_MBSSID_AP (index 10) and punct_bitmap = ~0 (index 13: no 20 MHz subchannel punctured; 0 = all) */
		o = w_u32(o, i == 4 || i == 5 ? 2 : q_on >= 13 && i == 10 ? 1u : q_on >= 13 && i == 13 ? 0xffffffffu : 0);
	}
	o = w_tlv(o, 0x50, 24);         /* WMI_TAG_CHANNEL */
	o = w_u32(o, f);
	o = w_u32(o, f);
	o = w_u32(o, 0);
	o = w_u32(o, info);
	/* scan135 46cn2a: max / max reg / tx power 20 dBm (Linux sends the channel's own, e.g. 36 / 36 / 36, antenna 6) */
	o = w_u32(o, q_on >= 14 ? 20u << 8 | 20u << 16 : 17u << 8 | 17u << 16);
	o = w_u32(o, q_on >= 14 ? 20u << 8 : 17u << 8);
	o = w_tlv(o, 0x12, 0);          /* no NoA descriptors */
	say("icepcie: 46cn1a VDEV_START: vdev 0 on %u MHz (ch %u), mode %s, channel info %#x, beacon %u TU (attempt %u), punct_bitmap "
	    "%#x, mbssid flags %u\n", f, w_chan(f), cn.qos ? (f < 3000 ? "11ng HT20" : cn.vht ? "11ac VHT20" : "11na HT20") :
	    cn.vs_try == 2 ? (f < 3000 ? "11ng HT20" : "11na HT20") : f < 3000 ? "11g" : "11a",
	    info, cn.bint, cn.vs_try + 1, q_on >= 13 ? 0xffffffffu : 0, q_on >= 13 ? 1u : 0);
	return w_wmi_send(0x5003, o - 4, "VDEV_START_REQUEST");
}

static bool
cn_peer_create(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x61, 16);         /* WMI_TAG_PEER_CREATE_CMD */
	o = w_u32(o, 0);
	o = cn_mac(o, cn.bssid);
	o = w_u32(o, 0);                /* WMI_PEER_TYPE_DEFAULT */
	o = w_tlv(o, 0x12, 8);
	o = w_tlv(o, 0x3d5, 4);         /* WMI_TAG_MLO_PEER_CREATE_PARAMS: flags 0 (no MLO) */
	o = w_u32(o, 0);
	say("icepcie: 46cn1a PEER_CREATE: the AP xx:xx:xx:xx:%02x:%02x on vdev 0\n", cn.bssid[4], cn.bssid[5]);
	return w_wmi_send(0x6001, o - 4, "PEER_CREATE");
}

/* scan135 46cn2a: WMI_PEER_SET_PARAM for the AP (SET_DEFAULT_ROUTING, MIMO_PS_STATE, as Linux sends them) */
static bool
cn_peer_param(uint32_t id, uint32_t val, const char *name)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x64, 20);         /* WMI_TAG_PEER_SET_PARAM_CMD: vdev, peer, param, value */
	o = w_u32(o, 0);
	o = cn_mac(o, cn.bssid);
	o = w_u32(o, id);
	o = w_u32(o, val);
	return w_wmi_send(0x6004, o - 4, name);
}

/* a management frame (header to the AP, body b / bl) through WMI_MGMT_TX_SEND: the frame in host memory, 64 B inline */
static bool
cn_mgmt_tx(uint8_t fc, const uint8_t *b, uint32_t bl, const char *name)
{
	uint32_t o = 4, len = 24 + bl, bufl = len < 64 ? len : 64, slot;
	uint8_t *f;

	if (cn.fpa == 0) {
		cn.fpa = q_alloc(0x1000, &cn.fva);
		if (cn.fpa == 0) {
			say("icepcie: 46cn1a STOP: no arena room for the frames\n");
			return false;
		}
	}
	if (len > 512 || wm.wcred < 1) {
		return false;
	}
	slot = cn.desc % 8;
	f = (uint8_t *)(cn.fva + 512 * slot);
	bzero(f, 512);
	f[0] = fc;
	for (int i = 0; i < 6; i++) {
		f[4 + i] = cn.bssid[i];
		f[10 + i] = wm.mac[i];
		f[16 + i] = cn.bssid[i];
	}
	f[22] = (uint8_t)(cn.seq << 4);
	f[23] = (uint8_t)(cn.seq >> 4);
	memcpy(f + 24, b, bl);
	__asm__ volatile ("dsb sy" ::: "memory");
	o = w_tlv(o, 0x1a6, 32);        /* WMI_TAG_MGMT_TX_SEND_CMD */
	o = w_u32(o, 0);
	o = w_u32(o, cn.desc);
	o = w_u32(o, 0);                /* chanfreq 0: the vdev's channel */
	o = w_u32(o, (uint32_t)(cn.fpa + 512 * slot));
	o = w_u32(o, (uint32_t)((cn.fpa + 512 * slot) >> 32));
	o = w_u32(o, len);
	o = w_u32(o, bufl);
	o = w_u32(o, 0);
	o = w_tlv(o, 0x11, (bufl + 3) & ~3u);
	bzero(w_cmd + o, (bufl + 3) & ~3u);
	memcpy(w_cmd + o, f, bufl);
	o += (bufl + 3) & ~3u;
	if (!w_wmi_send(0x7008, o - 4, name)) {
		return false;
	}
	say("icepcie: 46cn1a tx %s: %u B frame, desc %u, seq %u\n", name, len, cn.desc, cn.seq);
	cn.desc++;
	cn.seq = (cn.seq + 1) & 0xfff;
	return true;
}

static bool
cn_auth(void)
{
	static const uint8_t b[6] = { 0, 0, 1, 0, 0, 0 };       /* Open System, transaction 1, status 0 */

	return cn_mgmt_tx(0xb0, b, 6, "AUTH (open system)");
}

static bool
cn_assoc(void)
{
	uint8_t b[256];
	uint32_t o = 0, cap = 0x0001, nr = cn.nrates < 8 ? cn.nrates : 8;

	if (cn.freq < 3000) {
		cap |= cn.cap & (0x0020 | 0x0400);              /* short preamble / short slot as the AP */
	}
	b[o++] = (uint8_t)cap;
	b[o++] = (uint8_t)(cap >> 8);
	b[o++] = 10;                                            /* listen interval */
	b[o++] = 0;
	b[o++] = 0;
	b[o++] = (uint8_t)cn.ssid_len;
	memcpy(b + o, cn.ssid, cn.ssid_len);
	o += cn.ssid_len;
	b[o++] = 1;
	b[o++] = (uint8_t)nr;
	memcpy(b + o, cn.rates, nr);
	o += nr;
	if (cn.nrates > 8) {
		b[o++] = 50;
		b[o++] = (uint8_t)(cn.nrates - 8);
		memcpy(b + o, cn.rates + 8, cn.nrates - 8);
		o += cn.nrates - 8;
	}
	memcpy(b + o, cn.ie_rsn, cn.rsn_len);
	o += cn.rsn_len;
	if (cn.qos) {
		/*
		 * scan136 46cn2b: our HT capabilities at 20 MHz (LDPC, SM power save disabled, short GI 20, TX STBC, RX STBC 1;
		 * A-MPDU 64 KB, no density limit; MCS 0-15 = 2 streams), the WMM information element (QoS info 0); on 5 GHz with
		 * a VHT AP also VHT capabilities (rx LDPC, short GI 80, TX STBC, RX STBC 1, A-MPDU exponent 7, MCS 0-9 x 2
		 * streams) + an operating mode notification: 20 MHz, 2 rx streams (the vdev runs at 20 MHz)
		 */
		/* id, len, cap info 0x01ad, A-MPDU 0x03, rx MCS mask (10 B), rx highest (2 B), tx MCS set defined, ext / TxBF / ASEL 0 */
		static const uint8_t ht[28] = { 45, 26, 0xad, 0x01, 0x03, 0xff, 0xff, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 0, 0, 0, 0,
			0, 0, 0, 0, 0 };
		static const uint8_t wmm[9] = { 221, 7, 0x00, 0x50, 0xf2, 2, 0, 1, 0 };
		static const uint8_t vht[14] = { 191, 12, 0xb0, 0x01, 0x80, 0x03, 0xfa, 0xff, 0, 0, 0xfa, 0xff, 0, 0 };
		static const uint8_t omn[3] = { 199, 1, 0x10 };
		memcpy(b + o, ht, sizeof(ht));
		o += sizeof(ht);
		if (cn.vht && cn.freq >= 5000) {
			memcpy(b + o, vht, sizeof(vht));
			o += sizeof(vht);
			memcpy(b + o, omn, sizeof(omn));
			o += sizeof(omn);
		}
		memcpy(b + o, wmm, sizeof(wmm));
		o += sizeof(wmm);
		return cn_mgmt_tx(0x00, b, o, cn.vht && cn.freq >= 5000 ? "ASSOC_REQ (SSID, rates, RSN, HT, VHT, OMN 20 MHz, WMM)" :
		    "ASSOC_REQ (SSID, rates, RSN, HT 20 MHz, WMM)");
	}
	return cn_mgmt_tx(0x00, b, o, "ASSOC_REQ (SSID, rates, RSN)");
}

static bool
cn_deauth(void)
{
	static const uint8_t b[2] = { 3, 0 };                   /* reason 3: leaving */

	return cn_mgmt_tx(0xc0, b, 2, "DEAUTH (reason 3)");
}

/* PEER_ASSOC: legacy rates (500 kb/s units, CCK marked), NEED_PTK_4_WAY (as ath12k for RSN: AUTH cleared until the keys) */
static bool
cn_peer_assoc(void)
{
	uint32_t o = 4, nr = 0, ra, nh = 0, ha, flags = 0x4, phymode = cn.freq < 3000 ? 1 : 0, htcap = 0, mpdu = 0, dens = 0, rcap = 0;
	uint32_t nss = 1, vhtcap = 0, vrxmap = 0, vtxmap = 0;
	uint8_t r[16], h[16];
	bool vht = false;

	for (uint32_t i = 0; i < cn.nrates; i++) {
		uint32_t v = cn.rates[i] & 0x7f;
		bool cck = v == 2 || v == 4 || v == 11 || v == 22;
		r[nr++] = (uint8_t)(v | (cck ? 0x80 : 0));
	}
	ra = (nr + 3) & ~3u;
	if (cn.qos) {
		/*
		 * scan136 46cn2b: as ath12k_peer_assoc_h_qos / _ht / _vht / _smps for a WMM + HT AP (the AP's capabilities as
		 * mac80211 limits them to ours: 20 MHz, 2 streams): QOS, HT (+ LDPC / STBC / SM power save), VHT on 5 GHz
		 */
		static const uint8_t dmap[8] = { 0, 1, 1, 1, 2, 4, 8, 16 };      /* ath12k_parse_mpdudensity, in us */
		uint32_t smps = (cn.ht_cap >> 2) & 3;
		htcap = cn.ht_cap & (0x0001 | 0x000c | 0x0020 | 0x0080 | 0x0300 | 0x0800);    /* no 40 MHz / SGI 40 */
		flags |= 0x2 | 0x1000;                                          /* QOS, HT */
		mpdu = (1u << (13 + (cn.ht_ampdu & 3))) - 1;
		dens = dmap[(cn.ht_ampdu >> 2) & 7];
		rcap = 0x08;                                                    /* RC_HT */
		if (htcap & 0x0001) {
			flags |= 0x10000;                                       /* LDPC */
		}
		if (htcap & 0x0020) {
			rcap |= 0x04;                                           /* SGI */
		}
		if (htcap & 0x0080) {
			rcap |= 0x20;                                           /* TX STBC */
			flags |= 0x8000;
		}
		if (htcap & 0x0300) {
			rcap |= ((htcap >> 8) & 3) << 6;                        /* RX STBC */
			flags |= 0x8000;
		}
		for (uint32_t i = 0; i < 16; i++) {
			if (cn.ht_mcs[i / 8] & (1u << (i % 8))) {
				h[nh++] = (uint8_t)i;
				nss = i / 8 + 1;
			}
		}
		if (nh == 0) {
			for (uint32_t i = 0; i < 8; i++) {
				h[nh++] = (uint8_t)i;           /* as ath12k: MCS 0-7 when the AP gives no rx mask */
			}
		}
		if (cn.ht_mcs[1]) {
			rcap |= 0x01;                                           /* DS */
		}
		flags |= smps == 0 ? 0x40000 : smps == 1 ? 0x20000 : nss > 1 ? 0x200000 : 0;
		phymode = cn.freq < 3000 ? 5 : 4;                               /* MODE_11NG_HT20 / MODE_11NA_HT20 */
		if (cn.vht && cn.freq >= 5000) {
			uint32_t f2 = (cn.vht_cap >> 23) & 7, m2 = (1u << (13 + f2)) - 1;
			vht = true;
			flags |= 0x02000000;                                    /* VHT */
			vhtcap = cn.vht_cap;
			mpdu = m2 > mpdu ? m2 : mpdu;
			vrxmap = cn.vht_rxmap | 0xfff0;                         /* at most 2 streams (ours) */
			vtxmap = cn.vht_txmap | 0xfff0;
			phymode = 8;                                            /* MODE_11AC_VHT20 */
			nss = (cn.vht_rxmap & 3) == 3 ? 1 : ((cn.vht_rxmap >> 2) & 3) == 3 ? 1 : 2;
		}
		nss = nss > 2 ? 2 : nss;
	}
	ha = (nh + 3) & ~3u;
	o = w_tlv(o, 0x65, 244);        /* WMI_TAG_PEER_ASSOC_COMPLETE_CMD: 61 words */
	{
		/* value words: 0-1 peer mac, 2 vdev, 3 new assoc, 4 aid, 5 flags, 6 caps, 7 listen, 8 ht caps, 9 max mpdu,
		 * 10 mpdu density, 11 rate caps, 12 nss, 13 vht caps, 14 phymode, 15-16 ht info, 17 legacy rates, 18 ht rates,
		 * 19 bw rxnss override, 20-60 ppet / HE / EHT fields (0) */
		uint32_t s = o;
		bzero(w_cmd + s, 244);
		(void)cn_mac(s, cn.bssid);
		w_le(w_cmd + s + 4 * 2, 0);
		w_le(w_cmd + s + 4 * 3, 1);
		w_le(w_cmd + s + 4 * 4, cn.aid);
		w_le(w_cmd + s + 4 * 5, flags);                 /* NEED_PTK_4_WAY (+ 46cn2b: QOS, HT, ...) */
		w_le(w_cmd + s + 4 * 6, cn.assoc_cap);
		w_le(w_cmd + s + 4 * 7, 10);
		w_le(w_cmd + s + 4 * 8, htcap);
		w_le(w_cmd + s + 4 * 9, mpdu);
		w_le(w_cmd + s + 4 * 10, dens);
		w_le(w_cmd + s + 4 * 11, rcap);
		w_le(w_cmd + s + 4 * 12, nss);
		w_le(w_cmd + s + 4 * 13, vhtcap);
		w_le(w_cmd + s + 4 * 14, phymode);
		w_le(w_cmd + s + 4 * 17, nr);
		w_le(w_cmd + s + 4 * 18, nh);
		if (q_on >= 13) {
			w_le(w_cmd + s + 4 * 44, 0xffffffffu);  /* scan119: punct_bitmap ~0 (word 44), as ath12k's peer assoc */
		}
		o = s + 244;
	}
	o = w_tlv(o, 0x11, ra);
	bzero(w_cmd + o, ra);
	memcpy(w_cmd + o, r, nr);
	o += ra;
	o = w_tlv(o, 0x11, ha);         /* HT rates (none for a legacy association) */
	bzero(w_cmd + o, ha);
	memcpy(w_cmd + o, h, nh);
	o += ha;
	o = w_tlv(o, 0x66, 20);         /* WMI_TAG_VHT_RATE_SET: rx max / mcs (the AP's tx), tx max / mcs (its rx), tx max mcs nss */
	if (vht) {
		/* as ath12k: the firmware takes rx_* as the peer's transmit side; MCS 10 / 11 disabled (bit 24) */
		o = w_u32(o, cn.vht_txhi);
		o = w_u32(o, (vtxmap & ~0x00ff0000u) | 1u << 24);
		o = w_u32(o, cn.vht_rxhi);
		o = w_u32(o, vrxmap);
		o = w_u32(o, 0xff);
	} else {
		for (int i = 0; i < 5; i++) {
			o = w_u32(o, 0);
		}
	}
	o = w_tlv(o, 0x12, 0);          /* HE rate sets */
	o = w_tlv(o, 0x12, 0);          /* MLO params */
	o = w_tlv(o, 0x12, 0);          /* EHT rate sets */
	o = w_tlv(o, 0x12, 0);          /* MLO partner links */
	if (cn.qos) {
		say("icepcie: 46cn2b PEER_ASSOC: AID %u, %u legacy + %u HT rates, phymode %u (%s), flags %#x, ht caps %#x, max mpdu %#x, "
		    "density %u us, rate caps %#x, nss %u, vht caps %#x, vht rx / tx map %#x / %#x, caps %#x\n", cn.aid, nr, nh, phymode,
		    phymode == 8 ? "11ac VHT20" : phymode == 5 ? "11ng HT20" : "11na HT20", flags, htcap, mpdu, dens, rcap, nss, vhtcap,
		    vrxmap, vtxmap, cn.assoc_cap);
	} else {
		say("icepcie: 46cn1a PEER_ASSOC: AID %u, %u legacy rates, phymode %s, flags NEED_PTK_4_WAY, caps %#x\n", cn.aid, nr,
		    cn.freq < 3000 ? "11g" : "11a", cn.assoc_cap);
	}
	return w_wmi_send(0x6005, o - 4, "PEER_ASSOC");
}

static bool
cn_vdev_up(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x5c, 32);         /* WMI_TAG_VDEV_UP_CMD */
	o = w_u32(o, 0);
	o = w_u32(o, cn.aid);
	o = cn_mac(o, cn.bssid);
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	return w_wmi_send(0x5005, o - 4, "VDEV_UP");
}

static bool
cn_vdev_simple(uint32_t tag, uint32_t cmd, const char *name)
{
	uint32_t o = 4;

	o = w_tlv(o, tag, 4);
	o = w_u32(o, 0);
	return w_wmi_send(cmd, o - 4, name);
}

static bool
cn_peer_delete(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x62, 12);         /* WMI_TAG_PEER_DELETE_CMD */
	o = w_u32(o, 0);
	o = cn_mac(o, cn.bssid);
	return w_wmi_send(0x6002, o - 4, "PEER_DELETE");
}

/* scan109 46cn1b1: WMI_PEER_REORDER_QUEUE_SETUP for one TID (queue descriptor in host memory) */
static bool
dp_reorder_setup_w(uint32_t tid, uint32_t win, uint32_t ssn, const char *name)
{
	uint32_t o = 4;
	uint64_t qa = dp_qdesc_w(tid, win, ssn);

	o = w_tlv(o, 0x225, 36);        /* WMI_TAG_REORDER_QUEUE_SETUP_CMD */
	o = w_u32(o, 0);
	o = cn_mac(o, cn.bssid);
	o = w_u32(o, tid);
	o = w_u32(o, (uint32_t)qa);
	o = w_u32(o, (uint32_t)(qa >> 32));
	o = w_u32(o, tid);
	o = w_u32(o, 1);                /* ba_window_size_valid */
	o = w_u32(o, win < 1 ? 1 : win);
	return w_wmi_send(0x6013, o - 4, name);
}

static bool
dp_reorder_setup(uint32_t tid)
{
	return dp_reorder_setup_w(tid, 1, 0, tid == 16 ? "PEER_REORDER_QUEUE_SETUP tid 16 (non-QoS)" : "PEER_REORDER_QUEUE_SETUP");
}

/* scan191 46cn2r: the ADDBA response (block ack action, code 1) for the pending request, then the TID's queue (as mac80211's
 * ieee80211_process_addba_request + ath12k's ampdu RX_START -> ath12k_dp_rx_peer_tid_setup) */
static bool
cn_addba_answer(void)
{
	uint8_t b[9];
	uint32_t win = cn_ba.win == 0 || cn_ba.win > 64 ? 64 : cn_ba.win;
	uint32_t ps = (cn_ba.amsdu & 1) | 1u << 1 | (cn_ba.tid & 0xf) << 2 | win << 6;      /* immediate block ack */

	b[0] = 3;                       /* category block ack */
	b[1] = 1;                       /* ADDBA response */
	b[2] = (uint8_t)cn_ba.token;
	b[3] = 0;                       /* status 0: success */
	b[4] = 0;
	b[5] = (uint8_t)ps;
	b[6] = (uint8_t)(ps >> 8);
	b[7] = (uint8_t)cn_ba.timeout;
	b[8] = (uint8_t)(cn_ba.timeout >> 8);
	if (!cn_ba.resp_sent) {
		if (!cn_mgmt_tx(0xd0, b, 9, "ADDBA response (block ack, status 0)")) {
			return false;
		}
		cn_ba.resp_sent = true;
	}
	if (cn_ba.tid > 15 || !dp.up) {
		return true;
	}
	if (!dp_reorder_setup_w(cn_ba.tid, win, cn_ba.ssn, "PEER_REORDER_QUEUE_SETUP (block ack window)")) {
		say("icepcie: 46cn2r reorder queue for TID %u NOT sent (no WMI credit): kept for the next pass\n", cn_ba.tid);
		return false;
	}
	cn_ba_win[cn_ba.tid] = win;
	cn_ba.answered++;
	say("icepcie: 46cn2r ADDBA answered %u: TID %u, window %u, SSN %u, timeout %u TU; reorder queue re-set with that window\n",
	    cn_ba.answered, cn_ba.tid, win, cn_ba.ssn, cn_ba.timeout);
	return true;
}

/* ---- scan117 46cn1b2: crypto (cn1b2/wc_crypto.c, tested on the PC against public vectors) ---- */
/*
 * 46cn1b2: the WPA2-PSK crypto the station needs, written for the XNU harvest module (no libc beyond memcpy / memset):
 * SHA-1 (FIPS 180-4), HMAC-SHA1 (RFC 2104), PBKDF2-HMAC-SHA1 (RFC 8018; PC-side PMK only), the IEEE 802.11 PRF
 * (12.7.1.2, used as PRF-384 for the CCMP PTK), AES-128 (FIPS 197) and AES key unwrap (RFC 3394) for the GTK.
 * Own implementation from the public specifications. No key material is ever printed by the module.
 */
#ifndef WC_STANDALONE
#define WC_STATIC static __attribute__((unused))
#else
#include <stdint.h>
#include <string.h>
#define WC_STATIC
#endif

/* ---- SHA-1 ---- */
typedef struct {
	uint32_t h[5];
	uint64_t len;
	uint8_t buf[64];
	uint32_t n;
} wc_sha1_ctx;

static uint32_t
wc_rol(uint32_t x, int n)
{
	return (x << n) | (x >> (32 - n));
}

static void
wc_sha1_block(wc_sha1_ctx *c, const uint8_t *p)
{
	uint32_t w[80], a, b, d, e, f, k, t, cc;

	for (int i = 0; i < 16; i++) {
		w[i] = (uint32_t)p[4 * i] << 24 | (uint32_t)p[4 * i + 1] << 16 | (uint32_t)p[4 * i + 2] << 8 | p[4 * i + 3];
	}
	for (int i = 16; i < 80; i++) {
		w[i] = wc_rol(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
	}
	a = c->h[0];
	b = c->h[1];
	cc = c->h[2];
	d = c->h[3];
	e = c->h[4];
	for (int i = 0; i < 80; i++) {
		if (i < 20) {
			f = (b & cc) | (~b & d);
			k = 0x5a827999;
		} else if (i < 40) {
			f = b ^ cc ^ d;
			k = 0x6ed9eba1;
		} else if (i < 60) {
			f = (b & cc) | (b & d) | (cc & d);
			k = 0x8f1bbcdc;
		} else {
			f = b ^ cc ^ d;
			k = 0xca62c1d6;
		}
		t = wc_rol(a, 5) + f + e + k + w[i];
		e = d;
		d = cc;
		cc = wc_rol(b, 30);
		b = a;
		a = t;
	}
	c->h[0] += a;
	c->h[1] += b;
	c->h[2] += cc;
	c->h[3] += d;
	c->h[4] += e;
}

WC_STATIC void
wc_sha1_init(wc_sha1_ctx *c)
{
	c->h[0] = 0x67452301;
	c->h[1] = 0xefcdab89;
	c->h[2] = 0x98badcfe;
	c->h[3] = 0x10325476;
	c->h[4] = 0xc3d2e1f0;
	c->len = 0;
	c->n = 0;
}

WC_STATIC void
wc_sha1_update(wc_sha1_ctx *c, const uint8_t *p, uint32_t len)
{
	c->len += len;
	while (len) {
		uint32_t m = 64 - c->n < len ? 64 - c->n : len;
		memcpy(c->buf + c->n, p, m);
		c->n += m;
		p += m;
		len -= m;
		if (c->n == 64) {
			wc_sha1_block(c, c->buf);
			c->n = 0;
		}
	}
}

WC_STATIC void
wc_sha1_final(wc_sha1_ctx *c, uint8_t out[20])
{
	uint64_t bits = c->len * 8;
	uint8_t pad = 0x80, z = 0, l[8];

	wc_sha1_update(c, &pad, 1);
	while (c->n != 56) {
		wc_sha1_update(c, &z, 1);
	}
	for (int i = 0; i < 8; i++) {
		l[i] = (uint8_t)(bits >> (56 - 8 * i));
	}
	wc_sha1_update(c, l, 8);
	for (int i = 0; i < 5; i++) {
		out[4 * i] = (uint8_t)(c->h[i] >> 24);
		out[4 * i + 1] = (uint8_t)(c->h[i] >> 16);
		out[4 * i + 2] = (uint8_t)(c->h[i] >> 8);
		out[4 * i + 3] = (uint8_t)c->h[i];
	}
	memset(c, 0, sizeof(*c));
}

/* ---- HMAC-SHA1 over a list of (pointer, length) parts ---- */
WC_STATIC void
wc_hmac_sha1(const uint8_t *key, uint32_t klen, const uint8_t *const *parts, const uint32_t *plen, int np, uint8_t out[20])
{
	uint8_t k[64], pad[64], inner[20];
	wc_sha1_ctx c;

	memset(k, 0, sizeof(k));
	if (klen > 64) {
		wc_sha1_init(&c);
		wc_sha1_update(&c, key, klen);
		wc_sha1_final(&c, k);
	} else {
		memcpy(k, key, klen);
	}
	for (int i = 0; i < 64; i++) {
		pad[i] = k[i] ^ 0x36;
	}
	wc_sha1_init(&c);
	wc_sha1_update(&c, pad, 64);
	for (int i = 0; i < np; i++) {
		wc_sha1_update(&c, parts[i], plen[i]);
	}
	wc_sha1_final(&c, inner);
	for (int i = 0; i < 64; i++) {
		pad[i] = k[i] ^ 0x5c;
	}
	wc_sha1_init(&c);
	wc_sha1_update(&c, pad, 64);
	wc_sha1_update(&c, inner, 20);
	wc_sha1_final(&c, out);
	memset(k, 0, sizeof(k));
	memset(pad, 0, sizeof(pad));
	memset(inner, 0, sizeof(inner));
}

/* ---- PBKDF2-HMAC-SHA1 (the PC computes the PMK with it; kept here to test SHA-1 / HMAC against the 802.11 vectors) ---- */
WC_STATIC void
wc_pbkdf2_sha1(const uint8_t *pw, uint32_t pwlen, const uint8_t *salt, uint32_t slen, uint32_t iter, uint8_t *out, uint32_t olen)
{
	for (uint32_t blk = 1; olen; blk++) {
		uint8_t idx[4] = { (uint8_t)(blk >> 24), (uint8_t)(blk >> 16), (uint8_t)(blk >> 8), (uint8_t)blk }, u[20], t[20];
		const uint8_t *pp[2] = { salt, idx };
		uint32_t pl[2] = { slen, 4 }, m;
		wc_hmac_sha1(pw, pwlen, pp, pl, 2, u);
		memcpy(t, u, 20);
		for (uint32_t i = 1; i < iter; i++) {
			const uint8_t *p1[1] = { u };
			uint32_t l1[1] = { 20 };
			wc_hmac_sha1(pw, pwlen, p1, l1, 1, u);
			for (int j = 0; j < 20; j++) {
				t[j] ^= u[j];
			}
		}
		m = olen < 20 ? olen : 20;
		memcpy(out, t, m);
		out += m;
		olen -= m;
	}
}

/* ---- IEEE 802.11 PRF: HMAC-SHA1(K, label || 0x00 || data || i), i = 0.. ---- */
WC_STATIC void
wc_prf(const uint8_t *key, uint32_t klen, const char *label, const uint8_t *data, uint32_t dlen, uint8_t *out, uint32_t olen)
{
	uint8_t zero = 0, i = 0, h[20];
	uint32_t ll = 0;

	while (label[ll]) {
		ll++;
	}
	while (olen) {
		const uint8_t *pp[4] = { (const uint8_t *)label, &zero, data, &i };
		uint32_t pl[4] = { ll, 1, dlen, 1 }, m;
		wc_hmac_sha1(key, klen, pp, pl, 4, h);
		m = olen < 20 ? olen : 20;
		memcpy(out, h, m);
		out += m;
		olen -= m;
		i++;
	}
	memset(h, 0, sizeof(h));
}

/* ---- AES-128 (tables built once from GF(2^8) arithmetic) ---- */
static uint8_t wc_sb[256], wc_isb[256];
static int wc_aes_ready;

static uint8_t
wc_xt(uint8_t x)
{
	return (uint8_t)((x << 1) ^ ((x & 0x80) ? 0x1b : 0));
}

static uint8_t
wc_mul(uint8_t a, uint8_t b)
{
	uint8_t r = 0;

	while (b) {
		if (b & 1) {
			r ^= a;
		}
		a = wc_xt(a);
		b >>= 1;
	}
	return r;
}

static void
wc_aes_tables(void)
{
	uint8_t p = 1, q = 1;

	if (wc_aes_ready) {
		return;
	}
	/* p walks the multiplicative group by 3, q by its inverse (0xf6): q = p^-1 */
	do {
		uint8_t x;
		p = p ^ wc_xt(p);
		q ^= q << 1;
		q ^= q << 2;
		q ^= q << 4;
		if (q & 0x80) {
			q ^= 0x09;
		}
		x = q ^ (uint8_t)((q << 1) | (q >> 7)) ^ (uint8_t)((q << 2) | (q >> 6)) ^ (uint8_t)((q << 3) | (q >> 5)) ^
		    (uint8_t)((q << 4) | (q >> 4));
		wc_sb[p] = x ^ 0x63;
	} while (p != 1);
	wc_sb[0] = 0x63;
	for (int i = 0; i < 256; i++) {
		wc_isb[wc_sb[i]] = (uint8_t)i;
	}
	wc_aes_ready = 1;
}

static void
wc_aes_expand(const uint8_t key[16], uint8_t rk[176])
{
	uint8_t rc = 1;

	wc_aes_tables();
	memcpy(rk, key, 16);
	for (int i = 16; i < 176; i += 4) {
		uint8_t t[4] = { rk[i - 4], rk[i - 3], rk[i - 2], rk[i - 1] };
		if (i % 16 == 0) {
			uint8_t u = t[0];
			t[0] = wc_sb[t[1]] ^ rc;
			t[1] = wc_sb[t[2]];
			t[2] = wc_sb[t[3]];
			t[3] = wc_sb[u];
			rc = wc_xt(rc);
		}
		for (int j = 0; j < 4; j++) {
			rk[i + j] = rk[i - 16 + j] ^ t[j];
		}
	}
}

WC_STATIC void
wc_aes_encrypt(const uint8_t rk[176], uint8_t s[16])
{
	for (int r = 0; r <= 10; r++) {
		if (r > 0) {
			uint8_t t[16];
			for (int i = 0; i < 16; i++) {
				t[i] = wc_sb[s[(i + 4 * (i % 4)) % 16]];          /* SubBytes + ShiftRows */
			}
			if (r < 10) {
				for (int c = 0; c < 4; c++) {
					uint8_t *a = t + 4 * c, b0 = a[0], b1 = a[1], b2 = a[2], b3 = a[3];
					s[4 * c] = wc_xt(b0) ^ wc_xt(b1) ^ b1 ^ b2 ^ b3;
					s[4 * c + 1] = b0 ^ wc_xt(b1) ^ wc_xt(b2) ^ b2 ^ b3;
					s[4 * c + 2] = b0 ^ b1 ^ wc_xt(b2) ^ wc_xt(b3) ^ b3;
					s[4 * c + 3] = wc_xt(b0) ^ b0 ^ b1 ^ b2 ^ wc_xt(b3);
				}
			} else {
				memcpy(s, t, 16);
			}
		}
		for (int i = 0; i < 16; i++) {
			s[i] ^= rk[16 * r + i];
		}
	}
}

WC_STATIC void
wc_aes_decrypt(const uint8_t rk[176], uint8_t s[16])
{
	for (int r = 10; r >= 0; r--) {
		for (int i = 0; i < 16; i++) {
			s[i] ^= rk[16 * r + i];
		}
		if (r == 0) {
			break;
		}
		if (r < 10) {
			for (int c = 0; c < 4; c++) {
				uint8_t *a = s + 4 * c, b0 = a[0], b1 = a[1], b2 = a[2], b3 = a[3];
				a[0] = wc_mul(b0, 14) ^ wc_mul(b1, 11) ^ wc_mul(b2, 13) ^ wc_mul(b3, 9);
				a[1] = wc_mul(b0, 9) ^ wc_mul(b1, 14) ^ wc_mul(b2, 11) ^ wc_mul(b3, 13);
				a[2] = wc_mul(b0, 13) ^ wc_mul(b1, 9) ^ wc_mul(b2, 14) ^ wc_mul(b3, 11);
				a[3] = wc_mul(b0, 11) ^ wc_mul(b1, 13) ^ wc_mul(b2, 9) ^ wc_mul(b3, 14);
			}
		}
		{
			uint8_t t[16];
			for (int i = 0; i < 16; i++) {
				t[(i + 4 * (i % 4)) % 16] = wc_isb[s[i]];         /* InvShiftRows + InvSubBytes */
			}
			memcpy(s, t, 16);
		}
	}
}

/* ---- AES key unwrap (RFC 3394), kek 16 B, in n*8+8 B -> out n*8 B; 0 = integrity check passed ---- */
WC_STATIC int
wc_aes_unwrap(const uint8_t kek[16], const uint8_t *in, uint32_t inlen, uint8_t *out)
{
	uint8_t rk[176], a[8], b[16];
	uint32_t n = inlen / 8 - 1;

	if (inlen < 24 || inlen % 8) {
		return -1;
	}
	wc_aes_expand(kek, rk);
	memcpy(a, in, 8);
	memcpy(out, in + 8, 8 * n);
	for (int j = 5; j >= 0; j--) {
		for (uint32_t i = n; i >= 1; i--) {
			uint64_t t = (uint64_t)n * (uint32_t)j + i;
			memcpy(b, a, 8);
			for (int k = 0; k < 8; k++) {
				b[7 - k] ^= (uint8_t)(t >> (8 * k));
			}
			memcpy(b + 8, out + 8 * (i - 1), 8);
			wc_aes_decrypt(rk, b);
			memcpy(a, b, 8);
			memcpy(out + 8 * (i - 1), b + 8, 8);
		}
	}
	memset(rk, 0, sizeof(rk));
	memset(b, 0, sizeof(b));
	for (int k = 0; k < 8; k++) {
		if (a[k] != 0xa6) {
			return -2;
		}
	}
	return 0;
}

/* for the PC test only: wrap (RFC 3394) to cross-check unwrap */
#ifdef WC_STANDALONE
WC_STATIC void
wc_aes_wrap(const uint8_t kek[16], const uint8_t *in, uint32_t inlen, uint8_t *out)
{
	uint8_t rk[176], a[8], b[16];
	uint32_t n = inlen / 8;

	wc_aes_expand(kek, rk);
	memset(a, 0xa6, 8);
	memcpy(out + 8, in, inlen);
	for (int j = 0; j <= 5; j++) {
		for (uint32_t i = 1; i <= n; i++) {
			uint64_t t = (uint64_t)n * (uint32_t)j + i;
			memcpy(b, a, 8);
			memcpy(b + 8, out + 8 * i, 8);
			wc_aes_encrypt(rk, b);
			memcpy(a, b, 8);
			for (int k = 0; k < 8; k++) {
				a[7 - k] ^= (uint8_t)(t >> (8 * k));
			}
			memcpy(out + 8 * i, b + 8, 8);
		}
	}
	memcpy(out, a, 8);
}
WC_STATIC void
wc_aes_expand_pub(const uint8_t key[16], uint8_t rk[176])
{
	wc_aes_expand(key, rk);
}
#endif

/* ---- scan117 46cn1b2: the station side of the 4-way handshake (cn1b2/wc_eapol.c, PC-tested) ---- */
/*
 * 46cn1b2: the station side of the WPA2-PSK 4-way handshake (IEEE 802.11-2020 12.7.6, key descriptor version 2 =
 * HMAC-SHA1-128 MIC + AES key wrap, CCMP-128). Works on EAPOL frames (from the 802.1X header on); the caller wraps them in
 * 802.11 + LLC/SNAP. Nothing here logs; the caller logs step names, status codes and lengths only.
 * Needs wc_crypto.c.
 */
#define WC_EAPOL_HDR    4       /* version, type, body length */
#define WC_KEY_INFO     5       /* offsets inside the EAPOL frame */
#define WC_KEY_LEN      7
#define WC_REPLAY       9
#define WC_NONCE        17
#define WC_IV           49
#define WC_RSC          65
#define WC_MIC          81
#define WC_KDLEN        97
#define WC_KD           99

#define WC_KI_VER2      0x0002
#define WC_KI_PAIRWISE  0x0008
#define WC_KI_INSTALL   0x0040
#define WC_KI_ACK       0x0080
#define WC_KI_MIC       0x0100
#define WC_KI_SECURE    0x0200
#define WC_KI_ENC       0x1000

typedef struct {
	uint8_t kck[16], kek[16], tk[16];
	uint8_t snonce[32], anonce[32];
	uint8_t gtk[32];
	uint32_t gtk_len, gtk_idx;
	uint8_t replay[8];
	uint8_t rsc[8];
} wc_hs;

static uint32_t
wc_be16(const uint8_t *p)
{
	return (uint32_t)p[0] << 8 | p[1];
}

static int
wc_cmp(const uint8_t *a, const uint8_t *b, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		if (a[i] != b[i]) {
			return a[i] < b[i] ? -1 : 1;
		}
	}
	return 0;
}

/* PTK = PRF-384(PMK, "Pairwise key expansion", min(AA,SPA) || max(AA,SPA) || min(ANonce,SNonce) || max(...)) */
WC_STATIC void
wc_ptk(wc_hs *h, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6])
{
	uint8_t d[76], ptk[48];
	int a = wc_cmp(aa, spa, 6) < 0, n = wc_cmp(h->anonce, h->snonce, 32) < 0;

	memcpy(d, a ? aa : spa, 6);
	memcpy(d + 6, a ? spa : aa, 6);
	memcpy(d + 12, n ? h->anonce : h->snonce, 32);
	memcpy(d + 44, n ? h->snonce : h->anonce, 32);
	wc_prf(pmk, 32, "Pairwise key expansion", d, 76, ptk, 48);
	memcpy(h->kck, ptk, 16);
	memcpy(h->kek, ptk + 16, 16);
	memcpy(h->tk, ptk + 32, 16);
	memset(ptk, 0, sizeof(ptk));
	memset(d, 0, sizeof(d));
}

/* MIC = HMAC-SHA1(KCK, the whole EAPOL frame with the MIC field zero)[0..15] */
WC_STATIC void
wc_mic(const uint8_t kck[16], uint8_t *f, uint32_t len, uint8_t mic[16])
{
	uint8_t save[16], h[20];
	const uint8_t *pp[1] = { f };
	uint32_t pl[1] = { len };

	memcpy(save, f + WC_MIC, 16);
	memset(f + WC_MIC, 0, 16);
	wc_hmac_sha1(kck, 16, pp, pl, 1, h);
	memcpy(f + WC_MIC, save, 16);
	memcpy(mic, h, 16);
	memset(h, 0, sizeof(h));
}

/* an EAPOL-Key frame skeleton (version from the AP's message, RSN descriptor 2); returns its length */
static uint32_t
wc_key_frame(uint8_t *f, uint8_t ver, uint32_t info, const uint8_t replay[8], const uint8_t *nonce, const uint8_t *kd,
    uint32_t kdlen)
{
	uint32_t body = 95 + kdlen;

	memset(f, 0, WC_KD + kdlen);
	f[0] = ver;
	f[1] = 3;                               /* EAPOL-Key */
	f[2] = (uint8_t)(body >> 8);
	f[3] = (uint8_t)body;
	f[4] = 2;                               /* RSN key descriptor */
	f[WC_KEY_INFO] = (uint8_t)(info >> 8);
	f[WC_KEY_INFO + 1] = (uint8_t)info;
	memcpy(f + WC_REPLAY, replay, 8);
	if (nonce) {
		memcpy(f + WC_NONCE, nonce, 32);
	}
	f[WC_KDLEN] = (uint8_t)(kdlen >> 8);
	f[WC_KDLEN + 1] = (uint8_t)kdlen;
	if (kdlen) {
		memcpy(f + WC_KD, kd, kdlen);
	}
	return WC_KD + kdlen;
}

/*
 * message 1 in -> message 2 out (in m2, returns its length; 0 = not a valid message 1). snonce must be fresh random
 * bytes; rsn_ie = our RSN element exactly as in the association request.
 */
WC_STATIC uint32_t
wc_m1_to_m2(wc_hs *h, const uint8_t *m1, uint32_t len, const uint8_t pmk[32], const uint8_t aa[6], const uint8_t spa[6],
    const uint8_t snonce[32], const uint8_t *rsn_ie, uint32_t rsn_len, uint8_t *m2)
{
	uint32_t info, n;
	uint8_t mic[16];

	if (len < WC_KD || m1[1] != 3 || m1[4] != 2) {
		return 0;
	}
	info = wc_be16(m1 + WC_KEY_INFO);
	if ((info & 7) != 2 || !(info & WC_KI_PAIRWISE) || !(info & WC_KI_ACK) || (info & WC_KI_MIC)) {
		return 0;
	}
	memcpy(h->anonce, m1 + WC_NONCE, 32);
	memcpy(h->snonce, snonce, 32);
	memcpy(h->replay, m1 + WC_REPLAY, 8);
	wc_ptk(h, pmk, aa, spa);
	n = wc_key_frame(m2, m1[0], WC_KI_VER2 | WC_KI_PAIRWISE | WC_KI_MIC, h->replay, h->snonce, rsn_ie, rsn_len);
	wc_mic(h->kck, m2, n, mic);
	memcpy(m2 + WC_MIC, mic, 16);
	return n;
}

/*
 * message 3 in -> message 4 out. Returns the length of m4, or a negative step code: -1 not message 3, -2 replay counter
 * not newer, -3 ANonce differs, -4 MIC wrong, -5 key data does not unwrap, -6 no GTK KDE.
 */
WC_STATIC int
wc_m3_to_m4(wc_hs *h, uint8_t *m3, uint32_t len, uint8_t *m4)
{
	uint32_t info, kdl, n;
	uint8_t mic[16], kd[256];

	if (len < WC_KD || m3[1] != 3 || m3[4] != 2) {
		return -1;
	}
	info = wc_be16(m3 + WC_KEY_INFO);
	if ((info & 7) != 2 || !(info & WC_KI_PAIRWISE) || !(info & WC_KI_ACK) || !(info & WC_KI_MIC) || !(info & WC_KI_INSTALL)) {
		return -1;
	}
	if (wc_cmp(m3 + WC_REPLAY, h->replay, 8) <= 0) {
		return -2;
	}
	if (wc_cmp(m3 + WC_NONCE, h->anonce, 32) != 0) {
		return -3;
	}
	wc_mic(h->kck, m3, len, mic);
	if (wc_cmp(mic, m3 + WC_MIC, 16) != 0) {
		return -4;
	}
	kdl = wc_be16(m3 + WC_KDLEN);
	if (kdl > len - WC_KD || kdl > sizeof(kd) + 8 || !(info & WC_KI_ENC) || wc_aes_unwrap(h->kek, m3 + WC_KD, kdl, kd) != 0) {
		return -5;
	}
	/* the GTK KDE: dd len 00 0f ac 01 | key id (bits 1:0) tx, reserved | GTK */
	h->gtk_len = 0;
	for (uint32_t o = 0; o + 2 <= kdl - 8;) {
		uint32_t id = kd[o], l = kd[o + 1];
		if (id == 0xdd && l >= 6 && o + 2 + l <= kdl - 8 && kd[o + 2] == 0 && kd[o + 3] == 0x0f && kd[o + 4] == 0xac &&
		    kd[o + 5] == 1 && l - 6 <= 32) {
			h->gtk_idx = kd[o + 6] & 3;
			h->gtk_len = l - 6;
			memcpy(h->gtk, kd + o + 8, h->gtk_len);
			break;
		}
		if (id == 0xdd && l == 0) {
			break;          /* padding */
		}
		o += 2 + l;
	}
	memcpy(h->rsc, m3 + WC_RSC, 8);
	memset(kd, 0, sizeof(kd));
	if (h->gtk_len == 0) {
		return -6;
	}
	memcpy(h->replay, m3 + WC_REPLAY, 8);
	n = wc_key_frame(m4, m3[0], WC_KI_VER2 | WC_KI_PAIRWISE | WC_KI_MIC | WC_KI_SECURE, h->replay, NULL, NULL, 0);
	wc_mic(h->kck, m4, n, mic);
	memcpy(m4 + WC_MIC, mic, 16);
	return (int)n;
}

/*
 * ---- scan117 (kit 46cn1b2, icecn_dp=2 / 3): the 4-way handshake, the keys, then DHCP, ARP and ping (icecn_dp=3) --------
 * On top of 46cn1b1's rings (the owner approved the data-path register kinds incl. the TCL bank configuration register):
 *   TCL bank 0 (0xa4408c) = encap native Wi-Fi, index lookup, address-Y search, vdev id check (ath12k's STA bank); data
 *   frames go out on SW2TCL1 as ath12k's TCL data command (buffer in host memory, RBM SW0 -> completion on WBM2SW0,
 *   TCL metadata type vdev, the AP's AST index / hash from the HTT peer map). Received buffers are processed when a REO
 *   entry arrives (LLC / SNAP located after the 392 B receive descriptor) and posted back to the refill ring.
 *   EAPOL: wc_m1_to_m2 / wc_m3_to_m4 (WPA2-PSK, tested on the PC against public vectors); the PMK comes from
 *   md1 fw/wifi-pmk.bin (mode 600: per network the SSID's FNV-1a hash + the 32 B PMK, made on the PC). Then
 *   VDEV_INSTALL_KEY pairwise (index 0) and group (the GTK's index), PEER_SET_PARAM AUTHORIZE.
 *   icecn_dp=3: DHCP DISCOVER / REQUEST (our own code), ARP for the gateway, 5 ICMP echo requests to it.
 * Logged: step names, status / step codes, lengths, our address and the gateway's with only the last octet, RTTs.
 * Never logged: the PMK, PTK, GTK, nonces, MICs, key data.
 */
#include <sys/random.h>

#define NX_TXN          16
static struct {
	bool pmk_ok, ptk_ok, gtk_ok, auth_ok, m1, m3, net_done;
	int hs_st, net_st;
	wc_hs hs;
	uint8_t pmk[32];
	uint64_t tx_pa;
	vm_offset_t tx_va;
	uint32_t tx_hp, tx_n, txc, txc_ok, rx_n, rx_eapol, rx_ip, rx_arp, repost, hs_err, tx_generation;
	int t_hs, t_net;
	/* the AP peer (HTT peer map) */
	bool peer_seen;
	uint32_t peer_id, hw_peer_id, ast_hash;
	/* DHCP / ARP / ping */
	uint32_t xid, my_ip, srv_ip, gw_ip, mask, lease, ping_seq, ping_ok;
	uint8_t gw_mac[6];
	bool gw_mac_ok;
	uint64_t ping_t[5];
	uint8_t m1buf[256], m3buf[512];
	uint32_t m1len, m3len;
	/* scan136 46cn2b: ring-pointer diagnostics after each transmit; the summary printed once */
	int diag_t;
	uint32_t diag_n, diag_tp, diag_hp;
	bool summarized;
} nx;

/* the PMK of the chosen network from md1 fw/wifi-pmk.bin (records of 4 B hash + 32 B PMK) */
static bool
nx_pmk_load(void)
{
	uint64_t size = 0;
	int disk = -1;
	const uint8_t *d = redwood_image_file("fw", "wifi-pmk.bin", &size, &disk);
	uint32_t want = cn_h[cn.variant & 1];

	nx.pmk_ok = false;
	if (d == NULL || size < 36 || size % 36) {
		say("icepcie: 46cn1b2 STOP: fw/wifi-pmk.bin not in md1 (or not 36 B records)\n");
		return false;
	}
	for (uint64_t o = 0; o + 36 <= size; o += 36) {
		uint32_t h = d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24;
		if (h == want) {
			memcpy(nx.pmk, d + o + 4, 32);
			nx.pmk_ok = true;
		}
	}
	say("icepcie: 46cn1b2 PMK for network %u: %s (%llu B file, %llu records, md%d)\n", (cn.variant & 1) + 1, nx.pmk_ok ? "loaded" :
	    "NOT in the file", size, size / 36, disk);
	return nx.pmk_ok;
}

/* the TCL bank 0 configuration and the transmit buffers (with 46cn1b1's dp_setup) */
static bool
nx_setup(void)
{
	nx.tx_pa = q_alloc(NX_TXN * W_RXSZ, &nx.tx_va);
	if (nx.tx_pa == 0) {
		say("icepcie: 46cn1b2 STOP: no arena room for the transmit buffers\n");
		return false;
	}
	if (q_on >= 24) {
		say("icepcie: 46cn2w transmit buffers at the slot base, 4-byte aligned (NET_IP_ALIGN +2 off) at +%d ms\n", e4_now);
	}
	/* scan197 46cn2x: the encap field is bits 2:1 (ath12k wifi7 hal_tx.h HAL_TX_BANK_CONFIG_ENCAP_TYPE = GENMASK(2, 1))
	 * and its enum is RAW 0 / NATIVE_WIFI 1 / ETHERNET 2. This data path builds the whole 802.11 header itself, so the
	 * hardware must be told NATIVE_WIFI. 46cn2r ran with 1 and the AP answered msg 2 with msg 3; the 3 Nov hand edit
	 * took Peach's 2, which is right for Peach because Peach hands the hardware an Ethernet frame and lets it
	 * encapsulate. With 2 the AP never sends msg 3 (46cn2v and 46cn2w both, state 1). */
	e2_wr("TCL_SW_CONFIG_BANK 0 (encap native wifi, index lookup, addr-Y, vdev id check)", 0xa4408c,
	    (q_on >= 25 ? 1u : 2u) << 1 | 1u << 9 | 1u << 11 | 1u << 14);
	if (q_on >= 25) {
		say("icepcie: 46cn2x TCL bank 0 encap NATIVE_WIFI (1), not ETHERNET (2), at +%d ms\n", e4_now);
	}
	/* scan: program the DSCP->TID map (Linux ath12k_wifi7_hal_tx_set_dscp_tid_map), bank 0 */
	{
		uint8_t hw[24];
		uint32_t dscp, tid, i, v, addr, cmn;

		for (i = 0, dscp = 0; i < 24; i += 3) {
			v = 0;
			for (int j = 0; j < 8; j++) {
				tid = dscp >> 3;
				v |= (tid & 7) << (3 * j);
				dscp++;
			}
			hw[i]     = (uint8_t)(v & 0xff);
			hw[i + 1] = (uint8_t)((v >> 8) & 0xff);
			hw[i + 2] = (uint8_t)((v >> 16) & 0xff);
		}
		cmn = e2_rd(DP_TCL + 0x20);
		e2_wr("TCL CMN_CTRL (DSCP_TID map PROG_EN on)", DP_TCL + 0x20, cmn | (1u << 23));
		addr = DP_TCL + 0x240;
		for (i = 0; i < 24; i += 4) {
			uint32_t w = (uint32_t)hw[i] | ((uint32_t)hw[i + 1] << 8) |
			              ((uint32_t)hw[i + 2] << 16) | ((uint32_t)hw[i + 3] << 24);
			e2_wr("TCL DSCP_TID_MAP", addr, w);
			addr += 4;
		}
		cmn = e2_rd(DP_TCL + 0x20);
		e2_wr("TCL CMN_CTRL (DSCP_TID map PROG_EN off)", DP_TCL + 0x20, cmn & ~(1u << 23));
		say("icepcie: DSCP->TID map programmed (64 DSCPs, bank 0) at +%d ms\n", e4_now);
	}
	/* Unixnu: cookie generation tracking */
	nx.tx_generation = 0;
	if (dp.cc_on) {
		/* scan137 46cn2d: SPT entry i = the transmit slot's buffer address (what WBM returns for cookie (0, i)) */
		for (uint32_t i = 0; i < NX_TXN && i < 512; i++) {
			*(volatile uint64_t *)(dp.spt + 8 * (vm_offset_t)i) = nx.tx_pa + (uint64_t)i * W_RXSZ;
		}
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: 46cn2d SPT page: %u entries = the transmit slots' buffer addresses\n", NX_TXN);
	}
	return true;
}

/* one data frame (802.11 non-QoS header + LLC / SNAP + payload, built by the caller) onto SW2TCL1 */
static bool
nx_tx(const uint8_t *f, uint32_t len, const char *what)
{
	uint32_t n = dp_cfg[4].n, es = dp_cfg[4].esz, tp = *(volatile uint32_t *)(dp.pg + 4 * 24), slot = nx.tx_n % NX_TXN;
	volatile uint32_t *e;
	uint64_t pa = nx.tx_pa + (uint64_t)slot * W_RXSZ;
	uint32_t meta = 1u | 0u << 3 | (W_PDEV & 3) << 11;
	uint32_t tid = q_on >= 15 && len >= 32 && f[30] == 0x88 && f[31] == 0x8e ? 7u : 0u;
	/* scan196 46cn2w: the 3 Nov hand edit put the frame at pa+2 (Peach's NET_IP_ALIGN), which leaves a 2048-byte
	 * aligned buffer at 2 mod 4. 46cn2r delivered msg 2 from the aligned address and the AP answered with msg 3;
	 * 46cn2v sends from pa+2 and the AP never does. 0 = the slot base again */
	uint32_t aoff = q_on >= 24 ? 0u : 2u;

	if (!dp.up || nx.tx_pa == 0 || len > W_RXSZ || (nx.tx_hp + es) % (n * es) == tp) {
		say("icepcie: 46cn1b2 tx %s NOT queued (ring HP %u TP %u)\n", what, nx.tx_hp, tp);
		return false;
	}
	if (q_on >= 17 && nx.tx_n == 0) {
		qm_probe("before message 2");
		qm_smmu("before message 2");
	}
	memcpy((void *)(nx.tx_va + (vm_offset_t)slot * W_RXSZ + aoff), f, len);
	e = (volatile uint32_t *)(dp.va[4] + 4 * nx.tx_hp);
	e[0] = (uint32_t)(pa + aoff);
	unsigned gen = nx.tx_generation++;
	e[1] = (uint32_t)(((pa + aoff) >> 32) & 0xff) | 5u << 8 | ((gen << 6) | slot) << 12;
	e[2] = 0;
	e[3] = meta << 16;
	e[4] = len < 60 ? 60 : len;
	e[5] = 1u | tid << 4 | 0u << 9 | 0u << 24;
	e[6] = (nx.hw_peer_id & 0xfffff) | (nx.ast_hash & 0xf) << 20;
	e[7] = 0;
	__asm__ volatile ("dsb sy" ::: "memory");
	nx.tx_hp = (nx.tx_hp + es) % (n * es);
	dp_wq(dp_cfg[4].r2, nx.tx_hp);
	nx.tx_n++;
	say("icepcie: 46cn1b2 tx %s: %u B frame, slot %u, gen %u, ring HP %u at +%d ms\n", what, len, slot, gen, nx.tx_hp, e4_now);
	if (q_on >= 15) {
		/* scan136 46cn2b: the descriptor as written (no addresses), the ring pointers before the hardware takes it */
		say("icepcie: 46cn2b tx desc: rbm %u cookie %u, info0 %#x, metadata %#x, len %u, info3 %#x (TID %u), search index %u, cache "
		    "set %u; SW2TCL1 TP %u (shadow %u), WBM2SW0 HP %u (shadow %u)\n", (e[1] >> 8) & 0xf, e[1] >> 12, e[2], e[3] >> 16, e[4],
		    e[5], tid, e[6] & 0xfffff, (e[6] >> 20) & 0xf, dp_rq(dp_cfg[4].r2 + 4), *(volatile uint32_t *)(dp.pg + 4 * 24),
		    dp_rq(dp_cfg[5].r2), *(volatile uint32_t *)(dp.pg + 4 * 128));
		nx.diag_t = e4_now;
		nx.diag_n = 0;
	}
	return true;
}

/* 802.11 data header to the AP (ToDS), addr3 = the destination, + LLC / SNAP; returns the header length (32) */
static uint32_t
nx_hdr(uint8_t *f, const uint8_t *da, uint16_t ethertype)
{
	bzero(f, 32);
	f[0] = 0x08;
	f[1] = 0x01 | (nx.ptk_ok ? 0x40 : 0);   /* ToDS; Protected once the pairwise key is installed (HW encrypts) */
	memcpy(f + 4, cn.bssid, 6);
	memcpy(f + 10, wm.mac, 6);
	memcpy(f + 16, da, 6);
	f[24] = 0xaa;
	f[25] = 0xaa;
	f[26] = 3;
	f[30] = (uint8_t)(ethertype >> 8);
	f[31] = (uint8_t)ethertype;
	return 32;
}

static uint16_t
nx_csum(const uint8_t *p, uint32_t n, uint32_t s)
{
	for (uint32_t i = 0; i + 1 < n; i += 2) {
		s += (uint32_t)p[i] << 8 | p[i + 1];
	}
	if (n & 1) {
		s += (uint32_t)p[n - 1] << 8;
	}
	while (s >> 16) {
		s = (s & 0xffff) + (s >> 16);
	}
	return (uint16_t)~s;
}

static void
nx_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24);
	p[1] = (uint8_t)(v >> 16);
	p[2] = (uint8_t)(v >> 8);
	p[3] = (uint8_t)v;
}

static uint32_t
nx_rd32(const volatile uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

/* ---- EAPOL ---- */
static void
nx_eapol_rx(const volatile uint8_t *p, uint32_t avail)
{
	uint32_t len, info;

	if (avail < 4) {
		return;
	}
	len = 4 + ((uint32_t)p[2] << 8 | p[3]);
	if (len > avail || len < 99 || len > sizeof(nx.m3buf)) {
		say("icepcie: 46cn1b2 EAPOL frame of %u B (avail %u): not a key frame we handle\n", len, avail);
		return;
	}
	info = (uint32_t)p[5] << 8 | p[6];
	nx.rx_eapol++;
	if ((info & WC_KI_ACK) && !(info & WC_KI_MIC)) {
		if (len <= sizeof(nx.m1buf)) {
			for (uint32_t i = 0; i < len; i++) {
				nx.m1buf[i] = p[i];
			}
			nx.m1len = len;
			nx.m1 = true;
		}
		say("icepcie: 46cn1b2 EAPOL message 1 received: %u B, key info %#06x at +%d ms\n", len, info, e4_now);
	} else if ((info & WC_KI_ACK) && (info & WC_KI_MIC) && (info & WC_KI_INSTALL)) {
		for (uint32_t i = 0; i < len; i++) {
			nx.m3buf[i] = p[i];
		}
		nx.m3len = len;
		nx.m3 = true;
		say("icepcie: 46cn1b2 EAPOL message 3 received: %u B, key info %#06x, key data %u B at +%d ms\n", len, info,
		    (uint32_t)p[97] << 8 | p[98], e4_now);
	} else {
		say("icepcie: 46cn1b2 EAPOL key frame %u B, key info %#06x (not message 1 / 3) at +%d ms\n", len, info, e4_now);
	}
}

static void
nx_send_eapol(const uint8_t *m, uint32_t len, const char *what)
{
	uint8_t f[600];

	if (len + 32 > sizeof(f)) {
		return;
	}
	(void)nx_hdr(f, cn.bssid, 0x888e);
	memcpy(f + 32, m, len);
	(void)nx_tx(f, 32 + len, what);
}

/* the handshake driver (from the w_step hold state): message 2 on message 1, message 4 on message 3 */
static void
nx_hs_step(void)
{
	uint8_t out[300], sn[32];
	int r;

	if (nx.m1 && nx.pmk_ok) {
		nx.m1 = false;
		read_random(sn, sizeof(sn));
		r = (int)wc_m1_to_m2(&nx.hs, nx.m1buf, nx.m1len, nx.pmk, cn.bssid, wm.mac, sn, cn.ie_rsn, cn.rsn_len, out);
		bzero(sn, sizeof(sn));
		if (r > 0) {
			nx_send_eapol(out, (uint32_t)r, "EAPOL message 2");
			nx.hs_st = 1;
			nx.t_hs = e4_now;
		} else {
			say("icepcie: 46cn1b2 message 1 not accepted (not a WPA2 version-2 pairwise message 1)\n");
		}
		bzero(out, sizeof(out));
	}
	if (nx.m3 && nx.hs_st >= 1) {
		nx.m3 = false;
		r = wc_m3_to_m4(&nx.hs, nx.m3buf, nx.m3len, out);
		if (r > 0) {
			nx_send_eapol(out, (uint32_t)r, "EAPOL message 4");
			say("icepcie: 46cn1b2 message 3 verified (MIC ok, group key %u B, index %u unwrapped): message 4 sent; the keys "
			    "go in after its completion\n", nx.hs.gtk_len, nx.hs.gtk_idx);
			nx.hs_st = 2;
			nx.t_hs = e4_now;
		} else {
			nx.hs_err = (uint32_t)-r;
			say("icepcie: 46cn1b2 message 3 REJECTED at step %d (%s)\n", r, r == -1 ? "not message 3" : r == -2 ? "replay counter" :
			    r == -3 ? "ANonce differs" : r == -4 ? "MIC wrong (PMK / passphrase?)" : r == -5 ? "key data does not unwrap" :
			    "no group key");
		}
		bzero(out, sizeof(out));
	}
}

/* VDEV_INSTALL_KEY (ath12k's layout: 100 B fixed part, then the key as a byte array) */
static uint32_t nx_gtk_saved = 1;      /* scan191 46cn2r: the group key's index, for its removal after the summary */
static uint32_t nx_keys_in;             /* scan191 46cn2r: bit 0 pairwise / bit 1 group installed (commands sent) */

static bool
nx_install_key(bool group)
{
	uint32_t o = 4;

	if (group) {
		nx_gtk_saved = nx.hs.gtk_idx;
	}
	nx_keys_in |= group ? 2u : 1u;
	/* scan199 46cn2z: the group key's cipher and length follow the AP's RSN group cipher. TKIP (cn.rsn_group 2) is a
	 * 32 B key (16 TK + 8 TX MIC + 8 RX MIC) installed as WMI_CIPHER_TKIP (2) with txmic/rxmic 8, exactly as ath12k's
	 * ath12k_install_key (mac.c) does; CCMP (4) is 16 B WMI_CIPHER_AES_CCM. The pairwise key is always CCMP (the
	 * association requires it). Before this the group key was always installed as 16 B CCMP, so a TKIP-group AP failed
	 * the MIC on our broadcast frames and never answered the DHCP DISCOVER (unicast CCMP still worked: the handshake). */
	uint32_t cipher = group ? (cn.rsn_group == 2 ? 2 : 4) : 4;
	uint32_t klen = group ? nx.hs.gtk_len : 16;
	uint32_t txmic = (group && cn.rsn_group == 2) ? 8 : 0;
	uint32_t rxmic = (group && cn.rsn_group == 2) ? 8 : 0;
	if (group && q_on >= 27) {
		say("icepcie: 46cn2z group key: cipher %u (%s), %u B, key id %u at +%d ms\n", cipher,
		    cipher == 2 ? "TKIP" : "CCMP", klen, nx.hs.gtk_idx, e4_now);
	}

	o = w_tlv(o, 0x60, 100);        /* WMI_TAG_VDEV_INSTALL_KEY_CMD */
	o = w_u32(o, 0);                /* vdev */
	o = cn_mac(o, cn.bssid);        /* the AP (pairwise) / the BSS (group), as ath12k for a station */
	o = w_u32(o, group ? nx.hs.gtk_idx : 0);
	o = w_u32(o, group ? 1 : 0);    /* WMI_KEY_GROUP / WMI_KEY_PAIRWISE */
	o = w_u32(o, cipher);           /* key cipher: TKIP (2) for a TKIP group, else CCMP (4) */
	/* key_rsc_counter (the group key's RSC from message 3), then global rsc, tsc and the two WPI counters: 14 words */
	o = w_u32(o, group ? (uint32_t)nx.hs.rsc[0] | (uint32_t)nx.hs.rsc[1] << 8 | (uint32_t)nx.hs.rsc[2] << 16 |
	    (uint32_t)nx.hs.rsc[3] << 24 : 0);
	o = w_u32(o, group ? (uint32_t)nx.hs.rsc[4] | (uint32_t)nx.hs.rsc[5] << 8 : 0);
	for (int i = 0; i < 12; i++) {
		o = w_u32(o, 0);
	}
	o = w_u32(o, klen);             /* key length */
	o = w_u32(o, txmic);            /* key_txmic_len (8 for TKIP) */
	o = w_u32(o, rxmic);            /* key_rxmic_len (8 for TKIP) */
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_tlv(o, 0x11, klen);
	memcpy(w_cmd + o, group ? nx.hs.gtk : nx.hs.tk, klen);
	o += klen;
	if (!w_wmi_send(0x5009, o - 4, group ? "VDEV_INSTALL_KEY group (CCMP)" : "VDEV_INSTALL_KEY pairwise (CCMP)")) {
		bzero(w_cmd, o);
		return false;
	}
	bzero(w_cmd, o);                /* no key bytes left in the command buffer */
	return true;
}

/* scan191 46cn2r: remove a key before VDEV_DOWN, as Linux's teardown (ath12k DISABLE_KEY: cipher NONE, key length 0, no key) */
static bool
nx_remove_key(bool group)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x60, 100);        /* WMI_TAG_VDEV_INSTALL_KEY_CMD */
	o = w_u32(o, 0);                /* vdev */
	o = cn_mac(o, cn.bssid);
	o = w_u32(o, group ? nx_gtk_saved : 0);
	o = w_u32(o, group ? 1 : 0);    /* WMI_KEY_GROUP / WMI_KEY_PAIRWISE */
	o = w_u32(o, 0);                /* WMI_CIPHER_NONE */
	for (int i = 0; i < 14; i++) {
		o = w_u32(o, 0);        /* RSC / TSC / WPI counters */
	}
	o = w_u32(o, 0);                /* key length 0 */
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_u32(o, 0);
	o = w_tlv(o, 0x11, 0);          /* no key bytes */
	return w_wmi_send(0x5009, o - 4, group ? "VDEV_INSTALL_KEY group REMOVE (cipher none)" :
	    "VDEV_INSTALL_KEY pairwise REMOVE (cipher none)");
}

static bool
nx_authorize(void)
{
	uint32_t o = 4;

	o = w_tlv(o, 0x64, 20);         /* WMI_TAG_PEER_SET_PARAM_CMD */
	o = w_u32(o, 0);
	o = cn_mac(o, cn.bssid);
	o = w_u32(o, 3);                /* WMI_PEER_AUTHORIZE */
	o = w_u32(o, 1);
	return w_wmi_send(0x6004, o - 4, "PEER_SET_PARAM AUTHORIZE");
}

/* ---- IPv4: DHCP, ARP, ICMP ---- */
static const uint8_t nx_bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static uint32_t
nx_ip(uint8_t *ip, uint32_t src, uint32_t dst, uint8_t proto, uint32_t plen)
{
	bzero(ip, 20);
	ip[0] = 0x45;
	ip[2] = (uint8_t)((20 + plen) >> 8);
	ip[3] = (uint8_t)(20 + plen);
	ip[6] = 0x40;                           /* DF */
	ip[8] = 64;
	ip[9] = proto;
	nx_be32(ip + 12, src);
	nx_be32(ip + 16, dst);
	{
		uint16_t c = nx_csum(ip, 20, 0);
		ip[10] = (uint8_t)(c >> 8);
		ip[11] = (uint8_t)c;
	}
	return 20;
}

static void
nx_dhcp_send(int type)
{
	uint8_t f[600];
	uint32_t o = nx_hdr(f, nx_bcast, 0x0800), b, n;
	uint8_t *udp = f + o + 20, *bp = udp + 8;

	bzero(udp, 8 + 300);
	bp[0] = 1;
	bp[1] = 1;
	bp[2] = 6;
	nx_be32(bp + 4, nx.xid);
	bp[10] = 0x80;                          /* broadcast reply */
	memcpy(bp + 28, wm.mac, 6);
	nx_be32(bp + 236, 0x63825363);
	b = 240;
	bp[b++] = 53;
	bp[b++] = 1;
	bp[b++] = (uint8_t)type;
	if (type == 3) {
		bp[b++] = 50;
		bp[b++] = 4;
		nx_be32(bp + b, nx.my_ip);
		b += 4;
		bp[b++] = 54;
		bp[b++] = 4;
		nx_be32(bp + b, nx.srv_ip);
		b += 4;
	}
	bp[b++] = 55;
	bp[b++] = 3;
	bp[b++] = 1;
	bp[b++] = 3;
	bp[b++] = 6;
	bp[b++] = 255;
	if (b < 300) {
		b = 300;
	}
	n = 8 + b;
	udp[0] = 0;
	udp[1] = 68;
	udp[2] = 0;
	udp[3] = 67;
	udp[4] = (uint8_t)(n >> 8);
	udp[5] = (uint8_t)n;                    /* UDP checksum 0 (allowed for IPv4) */
	(void)nx_ip(f + o, 0, 0xffffffffu, 17, n);
	(void)nx_tx(f, o + 20 + n, type == 1 ? "DHCP DISCOVER" : "DHCP REQUEST");
}

static void
nx_arp_send(void)
{
	uint8_t f[80];
	uint32_t o = nx_hdr(f, nx_bcast, 0x0806);
	uint8_t *a = f + o;

	bzero(a, 28);
	a[1] = 1;
	a[2] = 8;
	a[4] = 6;
	a[5] = 4;
	a[7] = 1;
	memcpy(a + 8, wm.mac, 6);
	nx_be32(a + 14, nx.my_ip);
	nx_be32(a + 24, nx.gw_ip);
	(void)nx_tx(f, o + 28, "ARP request (gateway)");
}

static void
nx_ping_send(void)
{
	uint8_t f[120];
	uint32_t o = nx_hdr(f, nx.gw_mac, 0x0800);
	uint8_t *ic = f + o + 20;
	uint16_t c;

	bzero(ic, 40);
	ic[0] = 8;
	ic[4] = 0x1c;
	ic[5] = 0xe5;
	ic[6] = (uint8_t)(nx.ping_seq >> 8);
	ic[7] = (uint8_t)nx.ping_seq;
	for (int i = 8; i < 40; i++) {
		ic[i] = (uint8_t)i;
	}
	c = nx_csum(ic, 40, 0);
	ic[2] = (uint8_t)(c >> 8);
	ic[3] = (uint8_t)c;
	(void)nx_ip(f + o, nx.my_ip, nx.gw_ip, 1, 40);
	if (nx.ping_seq < 5) {
		nx.ping_t[nx.ping_seq] = mach_absolute_time();
	}
	(void)nx_tx(f, o + 60, "ICMP echo request (gateway)");
	nx.ping_seq++;
}

static void
nx_ip_rx(const volatile uint8_t *ip, uint32_t avail)
{
	uint32_t ihl, tot, proto;

	if (avail < 20 || (ip[0] >> 4) != 4) {
		return;
	}
	ihl = (ip[0] & 15) * 4u;
	tot = (uint32_t)ip[2] << 8 | ip[3];
	proto = ip[9];
	if (tot > avail || ihl < 20) {
		return;
	}
	nx.rx_ip++;
	/* scan198 46cn2y: log every IPv4 frame (read-only) - src/dst/proto/total length, and the UDP ports when it is UDP -
	 * to see whether the AP's DHCP OFFER reaches us and, if it does, why nx_ip_rx's OFFER path (proto 17, dport 68,
	 * tot >= ihl+8+240, xid match, type 2) never fires. Gated q_on >= 26; capped to 64 frames. */
	if (q_on >= 26) {
		static uint32_t ip46y;
		if (ip46y < 64) {
			ip46y++;
			say("icepcie: 46cn2y IPv4 rx: src %u.%u.%u.%u dst %u.%u.%u.%u proto %u tot %u at +%d ms\n",
			    ip[12], ip[13], ip[14], ip[15], ip[16], ip[17], ip[18], ip[19], proto, tot, e4_now);
			if (proto == 17 && tot >= ihl + 8) {
				say("icepcie: 46cn2y   UDP sport %u dport %u len %u\n",
				    (uint32_t)ip[ihl] << 8 | ip[ihl + 1], (uint32_t)ip[ihl + 2] << 8 | ip[ihl + 3],
				    (uint32_t)ip[ihl + 4] << 8 | ip[ihl + 5]);
			}
		}
	}
	if (proto == 17 && tot >= ihl + 8 + 240 && ip[ihl + 2] == 0 && ip[ihl + 3] == 68) {
		const volatile uint8_t *bp = ip + ihl + 8;
		uint32_t blen = tot - ihl - 8, o = 240, type = 0, srv = 0, gw = 0, mask = 0, lease = 0;
		if (nx_rd32(bp + 4) != nx.xid || bp[0] != 2) {
			return;
		}
		while (o + 2 <= blen && bp[o] != 255) {
			uint32_t c = bp[o], l = bp[o + 1];
			if (c == 0) {
				o++;
				continue;
			}
			if (o + 2 + l > blen) {
				break;
			}
			if (c == 53 && l >= 1) {
				type = bp[o + 2];
			} else if (c == 54 && l >= 4) {
				srv = nx_rd32(bp + o + 2);
			} else if (c == 3 && l >= 4) {
				gw = nx_rd32(bp + o + 2);
			} else if (c == 1 && l >= 4) {
				mask = nx_rd32(bp + o + 2);
			} else if (c == 51 && l >= 4) {
				lease = nx_rd32(bp + o + 2);
			}
			o += 2 + l;
		}
		if (type == 2 && nx.net_st == 1) {
			nx.my_ip = nx_rd32(bp + 16);
			nx.srv_ip = srv;
			nx.net_st = 2;
			say("icepcie: 46cn1b3 DHCP OFFER: address x.x.x.%u, server x.x.x.%u at +%d ms\n", nx.my_ip & 0xff, srv & 0xff, e4_now);
		} else if (type == 5 && nx.net_st == 3) {
			nx.my_ip = nx_rd32(bp + 16);
			nx.gw_ip = gw ? gw : nx.srv_ip;
			nx.mask = mask;
			nx.lease = lease;
			nx.net_st = 4;
			say("icepcie: 46cn1b3 DHCP ACK: LEASE address x.x.x.%u, gateway x.x.x.%u, prefix /%u, lease %u s at +%d ms\n",
			    nx.my_ip & 0xff, nx.gw_ip & 0xff, (uint32_t)__builtin_popcount(mask), lease, e4_now);
		} else if (type == 6) {
			say("icepcie: 46cn1b3 DHCP NAK at +%d ms\n", e4_now);
			nx.net_st = 9;
		}
	} else if (proto == 1 && tot >= ihl + 8 && ip[ihl] == 0 && ip[ihl + 4] == 0x1c && ip[ihl + 5] == 0xe5) {
		uint32_t seq = (uint32_t)ip[ihl + 6] << 8 | ip[ihl + 7];
		if (seq < 5 && nx.ping_t[seq]) {
			uint64_t ns;
			absolutetime_to_nanoseconds(mach_absolute_time() - nx.ping_t[seq], &ns);
			nx.ping_ok++;
			say("icepcie: 46cn1b3 PING reply %u from the gateway x.x.x.%u: rtt %llu.%03llu ms\n", seq + 1,
			    nx_rd32(ip + 12) & 0xff, ns / 1000000, (ns / 1000) % 1000);
			nx.ping_t[seq] = 0;
		}
	}
}

static void
nx_arp_rx(const volatile uint8_t *a, uint32_t avail)
{
	if (avail < 28 || a[7] != 2) {
		return;
	}
	nx.rx_arp++;
	if (nx.gw_ip && nx_rd32(a + 14) == nx.gw_ip && !nx.gw_mac_ok) {
		for (int i = 0; i < 6; i++) {
			nx.gw_mac[i] = a[8 + i];
		}
		nx.gw_mac_ok = true;
		say("icepcie: 46cn1b3 ARP reply: the gateway x.x.x.%u is at xx:xx:xx:xx:%02x:%02x at +%d ms\n", nx.gw_ip & 0xff,
		    nx.gw_mac[4], nx.gw_mac[5], e4_now);
	}
}

/* every refill buffer the device wrote: classify, process, give back to the refill ring */
static void
nx_rx_buffers(void)
{
	uint32_t n = wr_cfg[0].n, es = wr_cfg[0].esz;

	for (uint32_t k = 0; k < wr_cfg[0].nbuf; k++) {
		volatile uint8_t *b = (volatile uint8_t *)(wr.bva[0] + (vm_offset_t)k * W_RXSZ);
		uint32_t o, et;
		if (*(volatile uint32_t *)b == 0) {
			continue;
		}
		nx.rx_n++;
		for (o = 392; o + 8 <= 392 + 96; o++) {
			if (b[o] == 0xaa && b[o + 1] == 0xaa && b[o + 2] == 3 && b[o + 3] == 0 && b[o + 4] == 0 && b[o + 5] == 0) {
				break;
			}
		}
		if (o + 8 <= 392 + 96) {
			et = (uint32_t)b[o + 6] << 8 | b[o + 7];
			if (et == 0x888e) {
				nx_eapol_rx(b + o + 8, W_RXSZ - o - 8);
			} else if (et == 0x0800) {
				nx_ip_rx(b + o + 8, W_RXSZ - o - 8);
			} else if (et == 0x0806) {
				nx_arp_rx(b + o + 8, W_RXSZ - o - 8);
			}
		}
		*(volatile uint32_t *)b = 0;
		/* back to the refill ring (ring 160: host HP in the wrp page, the device's TP in the rdp page) */
		{
			uint32_t hp = *(volatile uint32_t *)(wr.wrp), tp = w_rdp(160);
			if ((hp + es) % (n * es) != tp) {
				vm_offset_t d = wr.va[0] + 4 * hp;
				uint64_t pa = wr.bpa[0] + (uint64_t)k * W_RXSZ;
				*(volatile uint32_t *)d = (uint32_t)pa;
				*(volatile uint32_t *)(d + 4) = (uint32_t)((pa >> 32) & 0xff) | 6u << 8 | k << 12;
				__asm__ volatile ("dsb sy" ::: "memory");
				*(volatile uint32_t *)(wr.wrp) = (hp + es) % (n * es);
				nx.repost++;
			}
		}
	}
}

/* the HTT peer map of the AP (types 3 / 0x1e / 0x2b): its peer id, hardware peer id (AST index) and AST hash */
static void
nx_peer_map(const volatile uint8_t *m, uint32_t len)
{
	uint32_t w0, w1, w2, w3, type;

	if (len < 16) {
		return;
	}
	w0 = e4_le32(m);
	w1 = e4_le32(m + 4);
	w2 = e4_le32(m + 8);
	w3 = e4_le32(m + 12);
	type = w0 & 0xff;
	if (!cn.found || (uint8_t)w1 != cn.bssid[0] || (uint8_t)(w1 >> 8) != cn.bssid[1] || (uint8_t)(w1 >> 16) != cn.bssid[2] ||
	    (uint8_t)(w1 >> 24) != cn.bssid[3] || (uint8_t)w2 != cn.bssid[4] || (uint8_t)(w2 >> 8) != cn.bssid[5]) {
		return;
	}
	nx.peer_seen = true;
	nx.peer_id = w0 >> 16;
	if (type == 0x2b) {
		nx.hw_peer_id = w3 & 0xffff;
		nx.ast_hash = w3 >> 16;
	} else {
		nx.hw_peer_id = w2 >> 16;
		nx.ast_hash = w3 & 0xffff;
	}
	say("icepcie: 46cn1b2 HTT peer map (type %#x) of the AP: vdev %u, peer id %u, hw peer id %u, AST hash %u\n", type,
	    (w0 >> 8) & 0xff, nx.peer_id, nx.hw_peer_id, nx.ast_hash);
}

/*
 * the post-association driver (called from the hold state while icecn_dp >= 2): returns true when the hold may end.
 * hs_st: 0 wait message 1, 1 message 2 sent, 2 message 4 sent, 3 pairwise key sent, 4 group key sent, 5 authorized.
 * net_st: 0 idle, 1 DISCOVER sent, 2 OFFER in, 3 REQUEST sent, 4 ACK in, 5 ARP sent, 6 pinging, 7 done, 9 failed.
 */
static bool
nx_step(void)
{
	nx_hs_step();
	switch (nx.hs_st) {
	case 2:
		if (e4_now - nx.t_hs > 100 && nx_install_key(false)) {
			nx.ptk_ok = true;
			nx.hs_st = 3;
		}
		break;
	case 3:
		if (nx_install_key(true)) {
			nx.gtk_ok = true;
			nx.hs_st = 4;
		}
		break;
	case 4:
		if (nx_authorize()) {
			nx.auth_ok = true;
			nx.hs_st = 5;
			nx.t_net = e4_now;
			say("icepcie: 46cn1b2 PASS: 4-way handshake complete, pairwise + group keys installed, the AP authorized at +%d ms\n",
			    e4_now);
		}
		break;
	default:
		break;
	}
	if (nx.hs_st < 5) {
		return false;
	}
	if (cn_dp < 3) {
		return e4_now - nx.t_net > 3000;
	}
	switch (nx.net_st) {
	case 0:
		if (e4_now - nx.t_net > 300) {
			read_random(&nx.xid, sizeof(nx.xid));
			nx_dhcp_send(1);
			nx.net_st = 1;
			nx.t_net = e4_now;
		}
		break;
	case 1:
	case 3:
		if (e4_now - nx.t_net > 4000) {
			say("icepcie: 46cn1b3 no DHCP %s in 4 s: %s\n", nx.net_st == 1 ? "OFFER" : "ACK", nx.net_st == 1 ? "DISCOVER again" :
			    "REQUEST again");
			nx_dhcp_send(nx.net_st == 1 ? 1 : 3);
			nx.t_net = e4_now;
		}
		break;
	case 2:
		nx_dhcp_send(3);
		nx.net_st = 3;
		nx.t_net = e4_now;
		break;
	case 4:
		nx_arp_send();
		nx.net_st = 5;
		nx.t_net = e4_now;
		break;
	case 5:
		if (nx.gw_mac_ok) {
			nx.net_st = 6;
			nx.t_net = e4_now - 1000;
		} else if (e4_now - nx.t_net > 2000) {
			nx_arp_send();
			nx.t_net = e4_now;
		}
		break;
	case 6:
		if (nx.ping_seq < 5 && e4_now - nx.t_net >= 1000) {
			nx_ping_send();
			nx.t_net = e4_now;
		} else if (nx.ping_seq >= 5 && e4_now - nx.t_net > 2000) {
			say("icepcie: 46cn1b3 %s: DHCP lease x.x.x.%u, gateway x.x.x.%u, %u of 5 ping replies at +%d ms\n", nx.ping_ok ? "PASS" :
			    "NO PING REPLY", nx.my_ip & 0xff, nx.gw_ip & 0xff, nx.ping_ok, e4_now);
			nx.net_st = 7;
		}
		break;
	default:
		return true;
	}
	return false;
}

/* a transmit completion on WBM2SW0 (release source, TQM reason, transmit count; the first 12 are logged) */
static void
nx_txc(const volatile uint32_t *e)
{
	uint32_t src = e[2] & 7, why = (e[2] >> 13) & 0xf, cnt = (e[3] >> 24) & 0x7f;

	nx.txc++;
	nx.txc_ok += src == 0 && why == 0;
	if (nx.txc <= 12 && dp.cc_on) {
		/* scan137 46cn2d: words 0 / 1 are the converted value (SPT entry = the slot's buffer address), info0 bit 30 CC done */
		uint64_t va = e[0] | (uint64_t)e[1] << 32;
		say("icepcie: 46cn2d tx completion %u: release source %u (%s), reason %u (%s), conversion %s, slot %s at +%d ms\n", nx.txc,
		    src, src == 0 ? "TQM" : src == 3 ? "FW" : "?", why, src == 0 && why == 0 ? "ACKED" : "not acked / dropped",
		    (e[2] >> 30) & 1 ? "done" : "NOT done", va >= nx.tx_pa && va < nx.tx_pa + (uint64_t)NX_TXN * W_RXSZ ?
		    "found (the SPT value)" : "unknown value", e4_now);
	} else if (nx.txc <= 12) {
		say("icepcie: 46cn1b2 tx completion %u: release source %u (%s), reason %u (%s), transmit count %u, cookie %u at +%d ms\n",
		    nx.txc, src, src == 0 ? "TQM" : src == 3 ? "FW" : "?", why, src == 0 && why == 0 ? "ACKED" : "not acked / dropped", cnt,
		    e[1] >> 12, e4_now);
	}
}

/*
 * scan136 46cn2b: after a transmit, each change of the SW2TCL1 tail pointer (the hardware took the descriptor) and of the
 * WBM2SW0 head pointer (a completion came), from the host-memory shadows the hardware writes (no register read here, so
 * nothing touches the device if the firmware has crashed meanwhile); up to 8 lines per transmit, within 2 s
 */
static void
nx_diag(void)
{
	uint32_t tp, hp;
	static uint32_t smmu_n, rq_tx, rq_done;

	if (q_on >= 19 && nx.tx_n > 0 && nx.tx_n <= 20) {
		/* scan191 46cn2r: the WBM2SW0 head pointer and SW2TCL1 tail pointer REGISTERS 1 ms and 50 ms after each transmit
		 * (the firmware is alive then; the shadows alone could miss a head pointer that is never written back) */
		if (rq_tx != nx.tx_n) {
			rq_tx = nx.tx_n;
			rq_done = 0;
		}
		for (uint32_t k = 0; k < 2; k++) {
			int at = k == 0 ? 1 : 50;
			if (!(rq_done & (1u << k)) && e4_now - nx.diag_t >= at) {
				rq_done |= 1u << k;
				say("icepcie: 46cn2r registers +%d ms after tx %u: WBM2SW0 HP %u (shadow %u), SW2TCL1 TP %u (shadow %u)\n",
				    e4_now - nx.diag_t, nx.tx_n, dp_rq(dp_cfg[5].r2), *(volatile uint32_t *)(dp.pg + 4 * 128), dp_rq(dp_cfg[4].r2 + 4),
				    *(volatile uint32_t *)(dp.pg + 4 * 24));
				/* scan194 46cn2u: the release-ring census (read-only; the census is the only change this generation).
				 * WBM2SW0 = 0x30c8 (the tx-completion ring ath12k_hal_tcl_to_wbm_rbm_map_wcn7850 maps TCL0 to), then
				 * SW1 0x30d0, SW2 0x30d8, SW3 0x30e0, SW4 0x30e8; the SW->WBM release HPs (0x3010, 0x3018, 0x3020); the
				 * REO->SW HPs (REO2SW0 0x3088, REO2SW1 0x3048) */
				say("icepcie: 46cn2u release-ring census +%d ms after tx %u: WBM2SW1 %u, WBM2SW2 %u, WBM2SW3 %u, WBM2SW4 %u, SW_REL %u, SW1_REL %u, PPE_REL %u, REO2SW0 %u, REO2SW1 %u\n",
				    e4_now - nx.diag_t, nx.tx_n, dp_rq(DP_WBM + 0x30d0), dp_rq(DP_WBM + 0x30d8), dp_rq(DP_WBM + 0x30e0),
				    dp_rq(DP_WBM + 0x30e8), dp_rq(DP_WBM + 0x3010), dp_rq(DP_WBM + 0x3018), dp_rq(DP_WBM + 0x3020),
				    dp_rq(DP_REO + 0x3088), dp_rq(DP_REO + 0x3048));
			}
		}
	}

	if (q_on >= 17 && nx.tx_n > 0 && smmu_n < 20 && e4_now - nx.diag_t >= 20 * (int)(smmu_n + 1)) {
		/* scan139 46cn2p: the IOMMU every 20 ms after the first data frame, 20 times (SoC registers: safe after a crash) */
		char w[40];
		smmu_n++;
		snprintf(w, sizeof(w), "+%d ms after tx %u", e4_now - nx.diag_t, nx.tx_n);
		qm_smmu(w);
	}
	if (nx.tx_n == 0 || nx.diag_n >= 8 || e4_now - nx.diag_t > 2000) {
		return;
	}
	tp = *(volatile uint32_t *)(dp.pg + 4 * 24);
	hp = *(volatile uint32_t *)(dp.pg + 4 * 128);
	if (nx.diag_n > 0 && tp == nx.diag_tp && hp == nx.diag_hp) {
		return;
	}
	nx.diag_n++;
	nx.diag_tp = tp;
	nx.diag_hp = hp;
	say("icepcie: 46cn2b ring pointers +%d ms after tx %u: SW2TCL1 HP %u TP %u, WBM2SW0 HP %u TP %u (shadows)\n",
	    e4_now - nx.diag_t, nx.tx_n, nx.tx_hp, tp, hp, dp.tp[5]);
}

static void
nx_summary(void)
{
	nx.summarized = true;
	say("icepcie: 46cn1b2 summary: handshake state %d (error step %u), PMK %s, keys pairwise %s / group %s, authorized %s; tx %u "
	    "(completions %u, ok %u); rx buffers %u (EAPOL %u, IPv4 %u, ARP %u), reposted %u; DHCP / ping state %d\n", nx.hs_st,
	    nx.hs_err, nx.pmk_ok ? "loaded" : "missing", nx.ptk_ok ? "yes" : "no", nx.gtk_ok ? "yes" : "no", nx.auth_ok ? "yes" : "no",
	    nx.tx_n, nx.txc, nx.txc_ok, nx.rx_n, nx.rx_eapol, nx.rx_ip, nx.rx_arp, nx.repost, nx.net_st);
	bzero(nx.pmk, sizeof(nx.pmk));
	bzero(&nx.hs, sizeof(nx.hs));
}

/* the station's events: true = taken */
static bool
cn_ev(uint32_t id, const volatile uint8_t *p, uint32_t len)
{
	const volatile uint8_t *v = p + 8;

	if (len < 12) {
		return false;
	}
	switch (id) {
	case 0x5001:
		cn.ev_vstart++;
		cn.vstart_st = len >= 8 + 16 ? e4_le32(v + 12) : ~0u;
		say("icepcie: 46cn1a VDEV_START_RESP: vdev %u, type %u, status %u (%s), chain mask %#x, max tx power %u at +%d ms\n",
		    e4_le32(v), len >= 24 ? e4_le32(v + 8) : 0, cn.vstart_st, cn.vstart_st == 0 ? "SUCCESS" : "failed",
		    len >= 28 ? e4_le32(v + 16) : 0, len >= 48 ? e4_le32(v + 36) : 0, e4_now);
		return true;
	case 0x7006:
		cn.txc++;
		cn.txc_st = len >= 16 ? e4_le32(v + 4) : ~0u;
		say("icepcie: 46cn1a MGMT_TX_COMPLETION: desc %u status %u (%s), ack rssi %d at +%d ms\n", e4_le32(v), cn.txc_st,
		    cn.txc_st == 0 ? "acked" : cn.txc_st == 1 ? "discarded" : cn.txc_st == 3 ? "no ack" : "?",
		    len >= 28 ? (int)e4_le32(v + 16) : 0, e4_now);
		return true;
	case 0x6006:
		cn.peer_conf++;
		say("icepcie: 46cn1a PEER_ASSOC_CONF: vdev %u at +%d ms\n", e4_le32(v), e4_now);
		return true;
	case 0x5002:
		cn.stopped++;
		say("icepcie: 46cn1a VDEV_STOPPED: vdev %u at +%d ms\n", e4_le32(v), e4_now);
		return true;
	case 0x6007:
		cn.peer_del++;
		say("icepcie: 46cn1a PEER_DELETE_RESP: vdev %u at +%d ms\n", e4_le32(v), e4_now);
		return true;
	case 0x6001:
		cn.kick++;
		say("icepcie: 46cn1a PEER_STA_KICKOUT: reason %u at +%d ms\n", len >= 20 ? e4_le32(v + 8) : 0, e4_now);
		return true;
	case 0x5003:
		/* scan117 46cn1b2: WMI_VDEV_INSTALL_KEY_COMPLETE {vdev, mac, key idx, key flags, status} */
		say("icepcie: 46cn1b2 VDEV_INSTALL_KEY_COMPLETE: vdev %u, key index %u, %s key, status %u (%s) at +%d ms\n", e4_le32(v),
		    len >= 24 ? e4_le32(v + 12) : 0, len >= 28 && e4_le32(v + 16) ? "group" : "pairwise", len >= 32 ? e4_le32(v + 20) : ~0u,
		    len >= 32 && e4_le32(v + 20) == 0 ? "ok" : "FAILED", e4_now);   /* scan190: the event is 32 B (status at +28) */
		return true;
	default:
		return false;
	}
}

/* 20 wait READY, 21 wait CONNECT resp, 22 setup done: log WMI events until the end */
static void
w_step(void)
{
	uint8_t m[12];

	if (!wm.up) {
		return;
	}
	w_rx_poll();
	wr_poll();
	if (dp.up) {
		dp_poll();              /* scan109 46cn1b1 */
	}
	switch (qw.st) {
	case 20:
		if (wm.ready && q_on >= 6) {
			/* scan90 46sc2: HTT first (ath12k_dp_htt_connect before ath12k_wmi_connect): no credits, credit flow off */
			bzero(m, sizeof(m));
			w_le(m, 2u | 0x300u << 16);
			w_le(m + 4, 1u << 3);                           /* DISABLE_CREDIT_FLOW_CTRL */
			qw.st = w_send(0, 0, 0, m, 8, "HTC CONNECT_SERVICE HTT_DATA_MSG") ? 26 : 25;
			qw.wt = e4_now;
		} else if (wm.ready) {
			bzero(m, sizeof(m));
			w_le(m, 2u | 0x100u << 16);                      /* CONNECT_SERVICE, WMI_CONTROL */
			w_le(m + 4, (wm.credits & 0xff) << 8);           /* connection flags: RECV_ALLOC = all credits */
			qw.st = w_send(0, 0, 0, m, 8, "HTC CONNECT_SERVICE WMI_CONTROL") ? 21 : 25;
			qw.wt = e4_now;
		} else if (e4_now - qw.wt > 5000) {
			say("icepcie: 46wm1 STOP: no HTC READY within 5 s (CE1 rx %u, CE2 rx %u; rdp CE1 status HP %u, CE2 status HP %u, CE1 "
			    "dst TP %u, CE2 dst TP %u)\n", wm.rx[1], wm.rx[2], w_rdp(101), w_rdp(102), w_rdp(82), w_rdp(83));
			qw.st = 25;
		}
		break;
	case 21:
		if (wm.conn) {
			if (wm.htc_st != 0) {
				qw.st = 25;
				break;
			}
			bzero(m, sizeof(m));
			w_le(m, 5);                                      /* SETUP_COMPLETE_EX */
			qw.st = w_send(0, 0, 0, m, 12, "HTC SETUP_COMPLETE_EX") ? 22 : 25;
			qw.wt = e4_now;
		} else if (e4_now - qw.wt > 5000) {
			say("icepcie: 46wm1 STOP: no HTC CONNECT_SERVICE_RESP within 5 s (CE0 TP %u)\n", w_rdp(64));
			qw.st = 25;
		}
		break;
	case 22:
		if (wm.svc_ready && !wm.svc_ext && e4_now - qw.wt > 3000) {
			say("icepcie: 46wm1 SERVICE_READY seen, no SERVICE_READY_EXT within 3 s\n");
			qw.st = 23;
			qw.wt = e4_now;
		} else if (wm.svc_ready && wm.svc_ext) {
			say("icepcie: 46wm1 DONE: HTC up (WMI ep %u, %u credits), SERVICE_READY + EXT%s received at +%d ms; WMI_INIT is 46wm2's "
			    "- the watch keeps logging\n", wm.wmi_eid, wm.credits, wm.svc_ext2 ? " + EXT2" : "", e4_now);
			qw.st = 23;
			qw.wt = e4_now;
		} else if (!wm.svc_ready && e4_now - qw.wt > 10000) {
			say("icepcie: 46wm1 STOP: no WMI SERVICE_READY within 10 s of SETUP_COMPLETE (WMI events %u)\n", wm.ev);
			qw.st = 23;
		}
		break;
	case 23:
		/* scan87: WMI_INIT once EXT2 is in (or 1 s after EXT), as ath12k waits for the ext events */
		if (q_on >= 4 && wm.svc_ready && (wm.svc_ext2 || e4_now - qw.wt > 1000)) {
			qw.st = 30;
		}
		break;
	case 30:
		if (w_init()) {
			qw.st = 31;
			qw.wt = e4_now;
		}
		break;
	case 31:
		if (wm.wmi_ready) {
			say("icepcie: 46wm2 DONE: WMI READY status %#x at +%d ms (%u WMI commands, %u events); pdev id %u, bands %#x, rf chains "
			    "%u%s\n", wm.ready_status, e4_now, wm.wsent, wm.ev, wm.pdev_id, wm.pdev_bands, wm.rf_chains, q_on >= 5 ?
			    " - 46sc1 continues" : "");
			qw.st = q_on >= 5 ? 32 : 39;
			qw.wt = e4_now;
		} else if (e4_now - qw.wt > 10000) {
			say("icepcie: 46wm2 STOP: no WMI READY within 10 s of WMI_INIT (events %u, credits %u)\n", wm.ev, wm.wcred);
			qw.st = 39;
		}
		break;
	case 32:
		if (w_hwmode()) {
			qw.st = 33;
			qw.wt = e4_now;
		}
		break;
	case 33:
		if (wm.hwmode_resp || e4_now - qw.wt > 3000) {
			say("icepcie: 46sc1 PDEV_SET_HW_MODE: %s (status %#x)\n", wm.hwmode_resp ? "response" : "NO response in 3 s",
			    wm.hwmode_st);
			qw.st = q_on >= 11 && cn_cc[0] ? 88 : q_on >= 6 ? 41 : 34;
			qw.wt = e4_now;
		}
		break;
	case 26:
		/* scan90 46sc2: the HTT connect answered (or 3 s), then WMI_CONTROL as before */
		if (wm.htt_conn || e4_now - qw.wt > 3000) {
			if (!wm.htt_conn) {
				say("icepcie: 46sc2 no HTT CONNECT_SERVICE_RESP in 3 s: WMI goes on without HTT\n");
				wm.htt_eid = 0xff;
			}
			bzero(m, sizeof(m));
			w_le(m, 2u | 0x100u << 16);
			w_le(m + 4, (wm.credits & 0xff) << 8);
			qw.st = w_send(0, 0, 0, m, 8, "HTC CONNECT_SERVICE WMI_CONTROL") ? 21 : 25;
			qw.wt = e4_now;
		}
		break;
	case 41:
		/* scan90 46sc2: HTT version (ath12k: after the hw mode), then ath12k_mac_start's pdev parameters */
		if (!w_htt_ver()) {
			say("icepcie: 46sc2 HTT VERSION_REQ not sent (no HTT endpoint)\n");
		}
		qw.st = 42;
		qw.wt = e4_now;
		break;
	case 42:
		if (wm.htt_ver || e4_now - qw.wt > 2000) {
			if (!wm.htt_ver) {
				say("icepcie: 46sc2 no HTT VERSION_CONF in 2 s (HTT messages %u)\n", wm.htt_rx);
			}
			qw.st = q_on >= 7 ? 50 : 43;
		}
		break;
	case 50:
		/* scan96 46sc3: the receive rings (HTT only), then the pdev parameters and scans as 46sc2 */
		if (!wr_setup()) {
			say("icepcie: 46sc3 rx ring setup incomplete (%u of 8 HTT messages sent): the scans run anyway\n", wr.sent);
		} else {
			say("icepcie: 46sc3 rx ring setup sent (8 HTT messages) at +%d ms\n", e4_now);
		}
		qw.st = 51;
		qw.wt = e4_now;
		break;
	case 51:
		if (e4_now - qw.wt > 500) {
			wr_log("500 ms after the setup");
			if (q_on >= 11 && cn_dp >= 1 && !dp_setup()) {
				say("icepcie: 46cn1b1 data-path setup incomplete: the connect runs without it\n");
			}
			qw.st = 43;
		}
		break;
	case 43:
		if (w_pdev_param(0x22, 1, "PDEV_SET_PARAM PMF_QOS 1")) {
			qw.st = 44;
		}
		break;
	case 44:
		if (w_pdev_param(0xa, 1, "PDEV_SET_PARAM DYNAMIC_BW 1")) {
			qw.st = 45;
		}
		break;
	case 45:
		if (w_pdev_param(0x23, 0, "PDEV_SET_PARAM ARP_AC_OVERRIDE 0")) {
			qw.st = q_on >= 12 ? 90 : 34;
			qw.wt = e4_now;
		}
		break;
	case 90:
	case 91:
		/* scan118 46cn1a4: ath12k_mac_start's __ath12k_set_antenna: the pdev's chain masks ((1 << rf chains) - 1) */
		{
			uint32_t rf = wm.rf_chains >= 1 && wm.rf_chains <= 4 ? wm.rf_chains : 2, cm = (1u << rf) - 1;
			if (w_pdev_param(qw.st == 90 ? 1 : 2, cm, qw.st == 90 ? "PDEV_SET_PARAM TX_CHAIN_MASK" :
			    "PDEV_SET_PARAM RX_CHAIN_MASK")) {
				say("icepcie: 46cn1a4 %s chain mask %#x (%u chains)\n", qw.st == 90 ? "tx" : "rx", cm, rf);
				qw.st = qw.st == 90 ? 91 : 34;
				qw.wt = e4_now;
			}
		}
		break;
	case 46:
		if (w_vdev_nss()) {
			qw.st = q_on >= 14 ? 97 : q_on >= 12 ? 92 : 36;
			qw.wt = e4_now;
		}
		break;
	case 97:
		/* scan135 46cn2a: as Linux right after VDEV_CREATE: TX_ENCAP_TYPE / RX_DECAP_TYPE 1 (native Wi-Fi) */
		if (w_vdev_param(0x30, 1, "VDEV_SET_PARAM TX_ENCAP_TYPE native wifi")) {
			qw.st = 98;
		}
		break;
	case 98:
		if (w_vdev_param(0x5b, 1, "VDEV_SET_PARAM RX_DECAP_TYPE native wifi")) {
			qw.st = 92;
		}
		break;
	case 92:
		/* scan118 46cn1a4: ath12k_mac_vdev_create's station parameters, then the scans */
		if (w_sta_ps(0, 0, "STA_POWERSAVE_PARAM RX_WAKE_POLICY WAKE")) {
			qw.st = 93;
		}
		break;
	case 93:
		if (w_sta_ps(1, 1, "STA_POWERSAVE_PARAM TX_WAKE_THRESHOLD ALWAYS")) {
			qw.st = 94;
		}
		break;
	case 94:
		if (w_sta_ps(2, 0, "STA_POWERSAVE_PARAM PSPOLL_COUNT NO_MAX")) {
			qw.st = 95;
		}
		break;
	case 95:
		if (w_ps_mode_off()) {
			qw.st = 96;
		}
		break;
	case 96:
		if (w_vdev_param(1, 0xffffffffu, "VDEV_SET_PARAM RTS_THRESHOLD (off)")) {
			qw.st = 36;
			qw.wt = e4_now;
		}
		break;
	case 47:
		/* scan90 46sc2: the passive scan never STARTED: stop it, and no second scan (46sc1's second scan hit an assert) */
		if (w_stop_scan()) {
			qw.st = 48;
			qw.wt = e4_now;
		}
		break;
	case 48:
		if (wm.scan_done || e4_now - qw.wt > 3000) {
			say("icepcie: 46sc2 STOP_SCAN: %s; no active scan in this run (it needs a passive scan that starts)\n",
			    wm.scan_done ? "the scan ended" : "no scan event in 3 s");
			w_bss_summary("after the stopped passive scan");
			qw.st = 39;
		}
		break;
	case 34:
		/* 1.5 s for the regulatory events (REG_CHAN_LIST_CC(_EXT)), then our channel list */
		if (e4_now - qw.wt > 1500 && w_chanlist()) {
			say("icepcie: 46sc1 regulatory events seen so far: %u\n", wm.reg_ev);
			qw.st = 35;
			qw.wt = e4_now;
		}
		break;
	case 35:
		if (e4_now - qw.wt > 300 && w_vdev()) {
			qw.st = q_on >= 6 ? 46 : 36;
			qw.wt = e4_now;
		}
		break;
	case 36:
		if (e4_now - qw.wt > 500 && w_scan(1)) {
			qw.st = 37;
			qw.wt = e4_now;
		}
		break;
	case 37:
	case 38:
		if (q_on >= 6 && !wm.scan_started && !wm.scan_done && e4_now - qw.wt > 5000) {
			say("icepcie: 46sc2 scan %u: no STARTED event in 5 s - STOP_SCAN, no further scan\n", qw.st == 37 ? 1 : 2);
			qw.st = 47;
			break;
		}
		if (q_on >= 6 && qw.st == 37 && wm.scan_done && wm.scan_failed) {
			say("icepcie: 46sc2 the passive scan ended with a failure: no active scan in this run\n");
			w_bss_summary("after the failed passive scan");
			qw.st = 39;
			break;
		}
		if (wm.scan_done || e4_now - qw.wt > 30000) {
			uint32_t ph = qw.st == 37 ? 1 : 2;
			say("icepcie: 46sc1 scan %u %s after %d ms (%u scan events)\n", ph, !wm.scan_done ? "NOT completed (30 s)" :
			    wm.scan_failed ? "ENDED WITH A FAILURE" : "COMPLETED", e4_now - qw.wt, wm.scan_ev);
			w_bss_summary(ph == 1 ? "after the passive scan" : "after the active scan (both scans together)");
			if (q_on >= 8 && wm.scan_done && !wm.scan_failed) {
				/* scan108 46cn1a: connect once the network is seen; else scan again (rounds start until +75 s) */
				if (q_on >= 11 && qw.st == 38 && !cn.found && cn_ncand) {
					say("icepcie: 46cn1a3 %u candidate BSS(s) after scan round %u\n", cn_ncand, cn.rounds + 1);
					(void)cn_pick();        /* scan116: after both scans of a round */
				}
				if (cn.found && !cn.sae_only && cn.rsn_len) {
					say("icepcie: 46cn1a the network is in the scan (round %u): connecting\n", cn.rounds + 1);
					qw.st = 60;
					qw.wt = e4_now;
					break;
				}
				if (cn.found) {
					say("icepcie: 46cn1a STOP: the network offers no PSK / CCMP association (AKMs %#x, our RSN %u B)\n", cn.akms,
					    cn.rsn_len);
					qw.st = 39;
					break;
				}
				if (qw.st == 38 && e4_now < (q_on >= 10 ? 200000 : 75000)) {
					cn.rounds++;
					say("icepcie: 46cn1a the network is not in scan round %u (hash spellings %u / %u chars): next round\n",
					    cn.rounds, cn_l[0], cn_l[1]);
					qw.st = 36;
					qw.wt = e4_now;
					break;
				}
				if (qw.st == 38) {
					say("icepcie: 46cn1a STOP: the network was not found in %u scan rounds (until +%d ms)\n", cn.rounds + 1, e4_now);
					qw.st = 39;
					break;
				}
			}
			if (qw.st == 37) {
				qw.st = 40;     /* the active scan next */
				qw.wt = e4_now;
			} else {
				say("icepcie: 46sc1 DONE: %u BSS, %u management frames, %u scan events, %u WMI commands. Stopped before any "
				    "association (46cn1)\n", wm.nbss, wm.mgmt_rx, wm.scan_ev, wm.wsent);
				qw.st = 39;
			}
		}
		break;
	case 40:
		if (e4_now - qw.wt > 500 && w_scan(2)) {
			qw.st = 38;
			qw.wt = e4_now;
		}
		break;
	/* ---- scan108 46cn1a: the connect ---- */
	case 60:
		if (q_on >= 14) {
			qw.st = 100;    /* scan135 46cn2a: Linux's order - parameters, peer, routing, queues, then VDEV_START */
			break;
		}
		if (cn_vstart()) {
			qw.st = 61;
			qw.wt = e4_now;
		}
		break;
	case 100:
		if (w_vdev_param(0x7, 1, "VDEV_SET_PARAM SLOT_TIME 1")) {
			qw.st = 101;
		}
		break;
	case 101:
		if (w_vdev_param(0x8, 1, "VDEV_SET_PARAM PREAMBLE 1")) {
			qw.st = 102;
		}
		break;
	case 102:
		if (w_pdev_param(0x3, 40, "PDEV_SET_PARAM TXPOWER_LIMIT2G 40 (20 dBm)")) {
			qw.st = 103;
		}
		break;
	case 103:
		if (w_pdev_param(0x4, 40, "PDEV_SET_PARAM TXPOWER_LIMIT5G 40 (20 dBm)")) {
			qw.st = 104;
		}
		break;
	case 104:
		if (w_vdev_param(0x3, cn.bint ? cn.bint : 100, "VDEV_SET_PARAM BEACON_INTERVAL")) {
			qw.st = 105;
		}
		break;
	case 105:
		if (w_vdev_param(0x19, 0x10000103u, "VDEV_SET_PARAM MGMT_RATE 0x10000103")) {
			qw.st = 106;
		}
		break;
	case 106:
		if (w_vdev_param(0x5e, 0x10000103u, "VDEV_SET_PARAM BEACON_RATE 0x10000103")) {
			qw.st = 107;
		}
		break;
	case 107:
		if (cn_peer_create()) {
			qw.st = 108;
			qw.wt = e4_now;
		}
		break;
	case 108:
		if (e4_now - qw.wt > 300) {
			cn.tries = 0;
			dp.q_tid = 0;
			if (cn_dp >= 2) {
				bzero(&nx.hs, sizeof(nx.hs));
				nx.hs_st = 0;
				nx.m1 = nx.m3 = false;
				(void)nx_pmk_load();
			}
			qw.st = 109;
		}
		break;
	case 109:
		if (cn_peer_param(0x13, 3, "PEER_SET_PARAM SET_DEFAULT_ROUTING 3")) {
			qw.st = dp.up ? 80 : 111;
		}
		break;
	case 111:
		if (cn_vstart()) {
			qw.st = 112;
			qw.wt = e4_now;
		}
		break;
	case 112:
		if (cn.ev_vstart) {
			qw.st = cn.vstart_st == 0 ? 64 : 75;    /* refused: delete the peer, stop, next candidate */
			qw.wt = e4_now;
		} else if (e4_now - qw.wt > 3000) {
			say("icepcie: 46cn1a no VDEV_START_RESP in 3 s\n");
			qw.st = 75;
		}
		break;
	case 113:
		if (cn_peer_param(0x1, 0, "PEER_SET_PARAM MIMO_PS_STATE 0")) {
			qw.st = 70;
		}
		break;
	case 61:
		if (cn.ev_vstart) {
			qw.st = cn.vstart_st == 0 ? 62 : q_on >= 10 && cn.vs_try < 2 ? 84 : q_on == 10 && cn.freq >= 5000 &&
			    e4_now < 200000 ? 86 : 78;
			qw.wt = e4_now;
		} else if (e4_now - qw.wt > 3000) {
			say("icepcie: 46cn1a no VDEV_START_RESP in 3 s\n");
			qw.st = 78;
		}
		break;
	case 62:
		if (cn_peer_create()) {
			qw.st = 63;
			qw.wt = e4_now;
		}
		break;
	case 63:
		if (e4_now - qw.wt > 500) {
			say("icepcie: 46cn1a 500 ms after PEER_CREATE: HTT messages in %u\n", wm.htt_rx);
			cn.tries = 0;
			dp.q_tid = 0;
			if (cn_dp >= 2) {
				bzero(&nx.hs, sizeof(nx.hs));   /* scan117 46cn1b2: a fresh handshake per attempt */
				nx.hs_st = 0;
				nx.m1 = nx.m3 = false;
				(void)nx_pmk_load();
			}
			qw.st = dp.up ? 80 : 64;
		}
		break;
	case 80:
		/* scan109 46cn1b1: the peer's 17 receive queues (TID 0-16), then the authentication */
		if (dp_reorder_setup(dp.q_tid) && ++dp.q_tid > 16) {
			say("icepcie: 46cn1b1 17 receive queues set up for the AP at +%d ms\n", e4_now);
			qw.st = q_on >= 14 ? 111 : 64;
		}
		break;
	case 88:
		/* scan116: the country (icecn_cc) with WMI_SET_CURRENT_COUNTRY, before the channel list and the scans */
		{
			uint32_t o = 4;
			o = w_tlv(o, 0x25f, 8);         /* WMI_TAG_SET_CURRENT_COUNTRY_CMD: pdev id, alpha2 */
			o = w_u32(o, W_PDEV);
			o = w_u32(o, (uint32_t)(uint8_t)cn_cc[0] | (uint32_t)(uint8_t)cn_cc[1] << 8);
			cn.reg_seen = false;
			if (w_wmi_send(0x3a001, o - 4, "SET_CURRENT_COUNTRY")) {
				say("icepcie: 46cn1a3 country %c%c requested (pdev %u); waiting for the firmware's regulatory event\n", cn_cc[0],
				    cn_cc[1], wm.pdev_id);
				qw.st = 89;
				qw.wt = e4_now;
			}
		}
		break;
	case 89:
		if (cn.reg_seen || e4_now - qw.wt > 3000) {
			say("icepcie: 46cn1a3 country %c%c: %s - the scans go on with the rules the firmware now reports\n", cn_cc[0], cn_cc[1],
			    cn.reg_seen ? "a new regulatory event arrived (rules above)" : "NO regulatory event in 3 s (the world default stays)");
			qw.st = 41;
		}
		break;
	case 64:
		if (cn_auth()) {
			cn.tries++;
			cn.auth_rx = false;
			qw.st = 65;
			qw.wt = e4_now;
		}
		break;
	case 65:
		if (cn.auth_rx) {
			cn.tries = 0;
			qw.st = cn.auth_st == 0 ? 66 : 75;
		} else if (e4_now - qw.wt > 1000) {
			say("icepcie: 46cn1a no AUTH response in 1 s (try %u, tx completions %u, last status %u)\n", cn.tries, cn.txc, cn.txc_st);
			qw.st = cn.tries < 4 ? 64 : 75;
		}
		break;
	case 66:
		if (cn_assoc()) {
			cn.tries++;
			cn.assoc_rx = false;
			qw.st = 67;
			qw.wt = e4_now;
		}
		break;
	case 67:
		if (cn.assoc_rx) {
			qw.st = cn.assoc_st == 0 ? 68 : 75;
		} else if (cn.deauth_rx) {
			qw.st = 75;
		} else if (e4_now - qw.wt > 1000) {
			say("icepcie: 46cn1a no ASSOC response in 1 s (try %u, tx completions %u, last status %u)\n", cn.tries, cn.txc, cn.txc_st);
			qw.st = cn.tries < 4 ? 66 : 75;
		}
		break;
	case 68:
		if (cn_peer_assoc()) {
			qw.st = 69;
			qw.wt = e4_now;
		}
		break;
	case 69:
		if (cn.peer_conf || e4_now - qw.wt > 2000) {
			if (!cn.peer_conf) {
				say("icepcie: 46cn1a no PEER_ASSOC_CONF in 2 s\n");
			}
			qw.st = q_on >= 14 ? 113 : 70;
		}
		break;
	case 70:
		if (cn_vdev_up()) {
			cn.up = true;
			say("icepcie: 46cn1a VDEV_UP sent: vdev 0, AID %u, BSSID xx:xx:xx:xx:%02x:%02x at +%d ms; holding 5 s (EAPOL 1 would come on the "
			    "data path: ring counts below)\n", cn.aid, cn.bssid[4], cn.bssid[5], e4_now);
			qw.st = 71;
			qw.wt = e4_now;
		}
		break;
	case 71:
		if (q_on >= 19 && cn_ba.pending && cn_addba_answer()) {
			cn_ba.pending = false;  /* scan191 46cn2r: the AP's ADDBA request answered */
			cn_ba.resp_sent = false;
		}
		if (cn_dp >= 2 && dp.up) {
			/* scan117 46cn1b2 / 1b3: the handshake, the keys, DHCP and ping; up to 45 s */
			bool nd = nx_step();
			if (!(nd || e4_now - qw.wt > 45000 || cn.deauth_rx || cn.kick)) {
				break;
			}
			nx_summary();
		}
		if (cn_dp >= 2 || e4_now - qw.wt > (dp.up ? 8000 : 5000) || cn.deauth_rx || cn.kick) {
			wr_log("5 s after VDEV_UP");
			if (dp.up) {
				dp_scan_bufs();
				say("icepcie: 46cn1b1 %s: %u EAPOL frame(s) received on the data path after the association\n", dp.eapol ? "PASS" :
				    "NO EAPOL", dp.eapol);
			}
			say("icepcie: 46cn1a ASSOCIATED: %s; firmware alive (WMI events %u), AP %s%u, kickouts %u, other frames %u\n",
			    cn.deauth_rx ? "the AP ended it" : "held 5 s", wm.ev, cn.deauth_rx ? "deauth / disassoc reason " : "no deauth ",
			    cn.deauth_rx ? cn.deauth_reason : 0, cn.kick, cn.other_rx);
			qw.st = 72;
		}
		break;
	case 72:
		if (cn_deauth()) {
			qw.st = 73;
			qw.wt = e4_now;
		}
		break;
	case 73:
		/* scan191 46cn2r: Linux removes the keys first (the Fedora trace: 4 x INSTALL_KEY between DEAUTH and VDEV_DOWN) */
		if (q_on >= 19 && (nx_keys_in & 1)) {
			if (nx_remove_key(false)) {
				nx_keys_in &= ~1u;
			}
			break;
		}
		if (q_on >= 19 && (nx_keys_in & 2)) {
			if (nx_remove_key(true)) {
				nx_keys_in &= ~2u;
				say("icepcie: 46cn2r keys removed (pairwise, group) before VDEV_DOWN at +%d ms\n", e4_now);
			}
			break;
		}
		/* scan190 46cn2q: Linux's order (the Fedora trace): DEAUTH, VDEV_DOWN, VDEV_STOP (wait), PEER_DELETE (wait) */
		if (e4_now - qw.wt > 300 && cn_vdev_simple(0x5e, 0x5007, "VDEV_DOWN")) {
			qw.st = q_on >= 18 ? 78 : 75;
			if (q_on >= 18) {
				say("icepcie: 46cn2q teardown as Linux: DEAUTH, VDEV_DOWN, VDEV_STOP (wait for STOPPED), PEER_DELETE (wait for its "
				    "response)\n");
			}
		}
		break;
	case 75:
		cn_unmap = 0;
		if (cn_peer_delete()) {
			qw.st = 77;
			qw.wt = e4_now;
		}
		break;
	case 77:
		/* scan191 46cn2r: the PEER_DELETE response (0x6007) OR the HTT peer unmap counts */
		if (cn.peer_del || (q_on >= 19 && cn_unmap) || e4_now - qw.wt > 2000) {
			if (q_on >= 19) {
				say("icepcie: 46cn2r PEER_DELETE: response event %s, HTT unmap %s at +%d ms\n", cn.peer_del ? "received" : "not received",
				    cn_unmap ? "received" : "not received", e4_now);
			} else if (q_on >= 18) {
				say("icepcie: 46cn2q PEER_DELETE %s at +%d ms\n", cn.peer_del ? "answered" : "NOT answered in 2 s", e4_now);
			}
			qw.st = q_on >= 18 ? 79 : 78;
		}
		break;
	case 84:
		/* scan114 46cn1a2: a refused VDEV_START: stop, then the next attempt */
		if (cn_vdev_simple(0x5d, 0x5006, "VDEV_STOP (before the next VDEV_START attempt)")) {
			cn.stopped = 0;
			qw.st = 85;
			qw.wt = e4_now;
		}
		break;
	case 85:
		if (cn.stopped || e4_now - qw.wt > 2000) {
			cn.vs_try++;
			cn.ev_vstart = 0;
			qw.st = 60;
		}
		break;
	case 86:
		/* scan114 46cn1a2: all three VDEV_START attempts on 5 GHz refused: wait for the network on 2.4 GHz */
		if (cn_vdev_simple(0x5d, 0x5006, "VDEV_STOP (5 GHz refused)")) {
			cn.stopped = 0;
			qw.st = 87;
			qw.wt = e4_now;
		}
		break;
	case 87:
		if (cn.stopped || e4_now - qw.wt > 2000) {
			say("icepcie: 46cn1a2 5 GHz %u MHz refused three times (last status %u): scanning on for the network on 2.4 GHz "
			    "(Maximize Compatibility on the iPhone) until +200 s\n", cn.freq, cn.vstart_st);
			cn.skip5 = true;
			cn.found = false;
			cn.vs_try = 0;
			cn.ev_vstart = 0;
			qw.st = 36;
			qw.wt = e4_now;
		}
		break;
	case 78:
		if (cn_vdev_simple(0x5d, 0x5006, "VDEV_STOP")) {
			qw.st = 79;
			qw.wt = e4_now;
		}
		break;
	case 79:
		if (q_on >= 18 && !nx_td_peer && (cn.stopped || e4_now - qw.wt > 2000)) {
			/* scan190 46cn2q: the vdev is stopped (or 2 s passed): now the peer, as Linux */
			say("icepcie: 46cn2q VDEV_STOP %s at +%d ms: PEER_DELETE next\n", cn.stopped ? "answered (STOPPED)" : "NOT answered in 2 s",
			    e4_now);
			nx_td_peer = true;
			qw.st = 75;
			break;
		}
		if (cn.stopped || e4_now - qw.wt > 2000) {
			say("icepcie: 46cn1a DONE: %s - vdev start %u, auth status %d, assoc status %d (AID %u), peer assoc conf %u, VDEV_UP %s, "
			    "tx completions %u, peer delete %u, vdev stopped %u at +%d ms\n", cn.up ? "PASS (associated, VDEV_UP accepted)" :
			    "NOT associated", cn.vstart_st, cn.auth_rx ? (int)cn.auth_st : -1, cn.assoc_rx ? (int)cn.assoc_st : -1, cn.aid,
			    cn.peer_conf, cn.up ? "sent" : "not sent", cn.txc, cn.peer_del, cn.stopped, e4_now);
			qw.st = 39;
			nx_td_peer = false;
			if (q_on >= 11 && !cn.up && e4_now < 200000 && cn_pick()) {
				say("icepcie: 46cn1a3 the next candidate is tried\n");    /* scan116 */
				qw.st = 60;
				qw.wt = e4_now;
			}
		}
		break;
	default:
		break;                  /* 25 / 39: keep receiving and logging */
	}
}

/*
 * states: 0 wait for the server, 1 PHY_CAP, 2 IND_REGISTER, 3 HOST_CAP, 4 wait REQUEST_MEM, 5 RESPOND_MEM, 6 wait
 * FW_MEM_READY, 7 CAP, 8 regdb, 9 board, 10 M3_INFO, 11 AUX_UC_INFO, 12 qdss, 13 wait FW_READY, 14 done
 */
static void
q_step(void)
{
	uint32_t o = 7;

	if (!q_on || qw.stopped || qw.st == 14 || qw.st == 19 || qw.buf == 0) {
		return;
	}
	if (qw.st >= 20) {
		w_step();               /* scan83 46wm1: copy engines, HTC, WMI events */
		return;
	}
	if (qw.st == 0) {
		if (!q_srv || !e4.hello_sent) {
			return;
		}
		say("icepcie: 46qm1 START: WLFW server node %u port %#x; our client node 1 port %#x; QMI arena %#llx (32 MB)\n", q_srv_node,
		    q_srv_port, Q_PORT, q_pa);
		if (q_va == 0) {
			say("icepcie: 46qm1 STOP: no QMI arena\n");
			qw.stopped = true;
			return;
		}
		qw.board_id = 0xff;
		q_req(0x57, 0, "PHY_CAP");
		qw.st = 1;
		return;
	}
	if ((qw.st == 4 && !qw.ind_mem) || (qw.st == 6 && !qw.ind_memready && !qw.ind_mem) || (qw.st == 13 && !qw.ind_ready)) {
		if (e4_now - qw.wt > 10000) {
			say("icepcie: 46qm1 STOP: no %s indication within 10 s (state %d)\n", qw.st == 4 ? "REQUEST_MEM" : qw.st == 6 ?
			    "FW_MEM_READY" : "FW_READY", qw.st);
			qw.stopped = true;
		}
		return;
	}
	if (qw.st != 4 && qw.st != 6 && qw.st != 13) {
		if (!qw.got) {
			if (e4_now - qw.wt > 10000) {
				say("icepcie: 46qm1 STOP: no response to msg %#x txn %u within 10 s (state %d)\n", qw.wmsg, qw.wtxn, qw.st);
				qw.stopped = true;
			}
			return;
		}
		qw.got = false;
		say("icepcie: 46qm1 response to msg %#06x: result %u error %u%s\n", qw.wmsg, qw.res, qw.err, qw.res == 0 ? " (SUCCESS)" :
		    " (FAILURE)");
		if (qw.res != 0 && qw.st != 1 && !(qw.st == 5 && qw.delayed)) {
			say("icepcie: 46qm1 STOP: msg %#x failed (result %u error %u)\n", qw.wmsg, qw.res, qw.err);
			qw.stopped = true;
			return;
		}
	}
	switch (qw.st) {
	case 1:                         /* PHY_CAP answered (a failure is only logged, as ath12k) */
		o = q_u8(o, 0x10, 1);           /* fw_ready_enable */
		o = q_u32(o, 0x15, 0x4b4e454cu);/* client_id */
		o = q_u8(o, 0x16, 1);           /* request_mem_enable */
		o = q_u8(o, 0x17, 1);           /* fw_mem_ready_enable */
		o = q_u8(o, 0x18, 1);           /* fw_init_done_enable */
		o = q_u8(o, 0x1b, 1);           /* cal_done_enable */
		q_req(0x20, o - 7, "IND_REGISTER");
		qw.st = 2;
		break;
	case 2:
		o = q_u32(o, 0x10, 1);          /* num_clients */
		o = q_u8(o, 0x13, 0x0e);        /* nm_modem: HOST_CSTATE | SLEEP_CLOCK_SELECT_INTERNAL | PCIE_GLOBAL_RESET */
		o = q_u8(o, 0x14, 1);           /* bdf_support */
		o = q_u8(o, 0x16, 1);           /* m3_support */
		o = q_u8(o, 0x17, 1);           /* m3_cache_support */
		o = q_u8(o, 0x1a, 0);           /* cal_done */
		o = q_u8(o, 0x1c, 0);           /* mem_cfg_mode */
		if (cn_qmlo) {
			/*
			 * scan138 (icecn_qmlo=1): the MLO fields Linux sends for a WCN7850-family chip whose PHY_CAP says
			 * single_chip_mlo_support (ours: TLV 0x13 = 1, num_phy 2; no firmware-2.bin, so ath12k's mlo_capable = that bit):
			 * ath12k_host_cap_parse_mlo - capable 1, chip id 0, group id 0, max MLO peers 32 (hw params), 1 chip, chip info
			 * {chip 0, 2 local links, hw link ids 0 / 1, both valid} + 2 empty entries. UniXNU: without them the WCN7850
			 * firmware fails an allocation in WMI_INIT.
			 */
			static const uint8_t ci[18] = { 0, 2, 0, 1, 1, 1 };
			uint8_t u16v[2] = { 0, 0 };
			o = q_u8(o, 0x21, 1);
			o = q_put(o, 0x22, u16v, 2);
			o = q_u8(o, 0x23, 0);
			u16v[0] = 32;
			o = q_put(o, 0x24, u16v, 2);
			o = q_u8(o, 0x25, 1);
			o = q_put(o, 0x26, ci, sizeof(ci));
			say("icepcie: 46cn2e HOST_CAP + MLO fields (0x21-0x26: capable 1, chip 0, group 0, 32 MLO peers, 1 chip, 2 links), as Linux\n");
		}
		o = q_u64(o, 0x27, 0x50);       /* feature_list: CNSS_PCIE_PERST_NO_PULL (4) | CNSS_AUX_UC_SUPPORT (6) */
		if (cn_qodm) {
			/* scan138 (icecn_qodm=1): dynamic_mem_support = 1 (TLV 0x33), as UniXNU's patch sends it whatever PHY_CAP says
			 * (Linux sends it only when PHY_CAP has TLV 0x17 = 1; ours has no 0x17) */
			o = q_u8(o, 0x33, 1);
			say("icepcie: 46cn2e HOST_CAP + dynamic_mem_support (TLV 0x33) = 1\n");
		}
		q_req(0x34, o - 7, "HOST_CAP");
		qw.st = 3;
		break;
	case 3:
		qw.st = 4;
		qw.wt = e4_now;
		break;
	case 4:
		qw.ind_mem = false;
		q_respond_mem();
		if (!qw.stopped) {
			qw.st = 5;
		}
		break;
	case 5:
		qw.st = qw.delayed ? 4 : 6;
		qw.wt = e4_now;
		break;
	case 6:
		if (qw.ind_mem) {
			qw.st = 4;               /* asked again (smaller chunks) */
			break;
		}
		qw.ind_memready = false;
		say("icepcie: 46qm1 FW_MEM_READY indication received at +%d ms\n", e4_now);
		q_req(0x24, 0, "CAP");
		qw.st = 7;
		break;
	case 7:
		q_capdecode();
		qw.st = q_file_start(0, 0x25, 4) ? 8 : 14;
		break;
	case 8:
	case 9:
	case 12:
		if (qw.foff < qw.flen) {
			q_seg();
			break;
		}
		if (qw.st == 8) {
			qw.st = q_file_start(1, 0x25, -1) ? 9 : 14;
		} else if (qw.st == 9) {
			qw.st = q_blob(2, 0x3c, "M3_INFO") ? 10 : 14;
		} else {
			qw.st = 13;
			qw.wt = e4_now;
			say("icepcie: 46qm1 all downloads done: waiting for FW_READY\n");
		}
		break;
	case 10:
		qw.st = q_blob(3, 0x5a, "AUX_UC_INFO") ? 11 : 14;
		break;
	case 11:
		qw.st = q_file_start(4, 0x44, 0) ? 12 : 14;
		break;
	case 13:
		say("icepcie: 46qm1 DONE: FW_READY at +%d ms - %u requests, %u QMI messages received, %u RESUME_TX; chip %#x board %#x "
		    "soc %#x fw %#x; arena used %u KB. Stopped before WLAN_CFG / WLAN_MODE (no radio)\n", e4_now, qw.sent, qw.rcvd,
		    qw.resumes, qw.chip_id, qw.board_id, qw.soc_id, qw.fw_ver, q_used >> 10);
		qw.st = 14;
		if (q_on >= 2) {
			/* scan82 46qm2: ath12k_qmi_firmware_start's order - WLAN_INI (fw log on), WLAN_CFG, WLAN_MODE */
			o = q_u8(o, 0x10, 1);           /* enable_fwlog */
			q_req(0x2f, o - 7, "WLAN_INI");
			qw.st = 15;
		}
		break;
	case 15:
	{
		/*
		 * WLAN_CFG: host_version "WIN" (a top-level QMI string: no length byte), the target's CE pipes and the HTC service
		 * map as ath12k's WCN7850-class tables (wifi7/ce.c; values only): pipe {num, dir 1 IN / 2 OUT / 3 INOUT / 4
		 * INOUT_H2H, nentries, nbytes_max, flags 0 / 8 = DIS_INTR}; service {id, dir, pipe}: WMI data VO / BK / BE / VI
		 * (0x104 / 0x102 / 0x101 / 0x103) and WMI control (0x100) out 3 / in 2, RSVD control (0x001) out 0 / in 2, HTT data
		 * (0x300) out 4 / in 1. NO shadow_reg_v3 list in this stage: the host's SRNG / CE rings are not set up yet (46wm1).
		 */
		static const uint32_t ce[9][5] = { { 0, 2, 32, 2048, 0 }, { 1, 1, 32, 2048, 0 }, { 2, 1, 32, 2048, 0 },
			{ 3, 2, 32, 2048, 0 }, { 4, 2, 256, 256, 8 }, { 5, 1, 32, 2048, 0 }, { 6, 3, 32, 16384, 0 }, { 7, 4, 0, 0, 8 },
			{ 8, 3, 32, 16384, 0 } };
		static const uint32_t svc[14][3] = { { 0x104, 2, 3 }, { 0x104, 1, 2 }, { 0x102, 2, 3 }, { 0x102, 1, 2 },
			{ 0x101, 2, 3 }, { 0x101, 1, 2 }, { 0x103, 2, 3 }, { 0x103, 1, 2 }, { 0x100, 2, 3 }, { 0x100, 1, 2 },
			{ 0x001, 2, 0 }, { 0x001, 1, 2 }, { 0x300, 2, 4 }, { 0x300, 1, 1 } };
		uint8_t v[1 + 9 * 20];
		uint32_t k = 0;
		o = q_put(o, 0x10, "WIN", 3);
		v[k++] = 9;
		for (int i = 0; i < 9; i++) {
			for (int j = 0; j < 5; j++, k += 4) {
				v[k] = (uint8_t)ce[i][j];
				v[k + 1] = (uint8_t)(ce[i][j] >> 8);
				v[k + 2] = (uint8_t)(ce[i][j] >> 16);
				v[k + 3] = (uint8_t)(ce[i][j] >> 24);
			}
		}
		o = q_put(o, 0x11, v, k);
		k = 0;
		{
			uint8_t s[1 + 14 * 12];
			s[k++] = 14;
			for (int i = 0; i < 14; i++) {
				for (int j = 0; j < 3; j++, k += 4) {
					s[k] = (uint8_t)svc[i][j];
					s[k + 1] = (uint8_t)(svc[i][j] >> 8);
					s[k + 2] = (uint8_t)(svc[i][j] >> 16);
					s[k + 3] = (uint8_t)(svc[i][j] >> 24);
				}
			}
			o = q_put(o, 0x12, s, k);
		}
		if (q_on >= 3) {
			/*
			 * scan83 46wm1: shadow_reg_v3 - one target register per host-updated CE ring pointer, in ath12k's CE order
			 * (src HP; dst HP + dst status TP): shadow index i is then BAR0 + 0x8fc + 4 i (HAL_SHADOW_REG)
			 */
			uint8_t sh[1 + W_NSH * 4];
			k = 0;
			sh[k++] = W_NSH;
			for (int i = 0; i < W_NSH; i++, k += 4) {
				uint32_t a = w_shadow_target(i);
				sh[k] = (uint8_t)a;
				sh[k + 1] = (uint8_t)(a >> 8);
				sh[k + 2] = (uint8_t)(a >> 16);
				sh[k + 3] = (uint8_t)(a >> 24);
			}
			o = q_put(o, 0x17, sh, k);
		}
		q_req(0x23, o - 7, "WLAN_CFG");
		qw.st = 16;
		break;
	}
	case 16:
		o = q_u32(o, 0x01, 0);          /* mode: MISSION (ATH12K_FIRMWARE_MODE_NORMAL 0) */
		o = q_u8(o, 0x10, 0);           /* hw_debug */
		q_req(0x22, o - 7, "WLAN_MODE");
		qw.st = 17;
		break;
	case 17:
		say("icepcie: 46qm2 WLAN_MODE MISSION accepted at +%d ms: the firmware's WLAN side is starting.%s\n", e4_now, q_on >= 3 ?
		    " 46wm1: the host copy engines, HTC and WMI follow" : " No host copy engine, HTC or WMI in this kit (46wm1 next): "
		    "everything the firmware does from here (QMI indications, MHI state, bank 9 faults, RDDM) is logged by the watch");
		qw.st = 19;
		if (q_on >= 3) {
			qw.st = w_ce_setup() ? 20 : 19;
			qw.wt = e4_now;
		}
		break;
	}
	if (qw.stopped) {
		say("icepcie: 46qm1 handshake stopped in state %d (%u requests sent, %u messages received)\n", qw.st, qw.sent, qw.rcvd);
	}
}

static void
e4_run(vm_offset_t bar, vm_offset_t buf, vm_offset_t cb, uint32_t bhi)
{
	uint32_t ee = 0, ms = 0, ctl = 0, err = 0, r0 = 0, r1 = 0, rc = 0, msi = 0, fsr = 0;
	uint32_t lee = ~0u, lms = ~0u, lctl = ~0u, lerr = ~0u, lr0 = ~0u, lr1 = ~0u, lrc = ~0u, lmsi = ~0u, lfsr = ~0u;
	int t, end = 20000, e5_rddm_t = -1, now = 0, brk = -1;
	const char *why = "20 s";
	char whyb[24];
	bool ext = false, amss_all = true;
	uint32_t m0n = 0, rd = 0, mchg = 0, syserr = 0, eechg = 0, lsys = 0;
	uint64_t w0 = mach_absolute_time(), wns;

	bzero(&e4, sizeof(e4));
	qw.bar = bar;                   /* scan80 46qm1 */
	qw.buf = buf;
	if (e6_watch > 0) {
		/* 23e6: wall-time watch of icepcie_watch s (the fix kits: 60), every change and packet with +N ms */
		end = e6_watch * 1000;
		e4_logmax = 2000;
		snprintf(whyb, sizeof(whyb), "%d s", e6_watch);
		why = whyb;
	}
	e4.chdb = io_rd(bar, 0x18);
	e4.erdb = io_rd(bar, 0x20);
	for (uint32_t r = 0; r < 2; r++) {
		uint64_t base = E2A_IOVA + e4_ring[r], w = e4_r64(buf + 0x82000 + 44 * r + 36);
		e4.wp[r] = (w >= base && w < base + e4_rlen[r] && !(w & 15)) ? (uint32_t)(w - base) : e4_rlen[r] - 16;
	}
	e4.cmd_wp = (uint32_t)((e4_r64(buf + 0x83000 + 36) - (E2A_IOVA + E4_CMDR)) % (128 * 16)) & ~15u;
	say("icepcie: 23e4 START (icepcie_mmw=%d icepcie_ipcr=%d): EXECENV %08x (%s) MHISTATUS %08x (%s) MHICTRL %08x CHDBOFF %08x "
	    "ERDBOFF %08x; event ctxt 0 rp %08x wp %08x, 1 rp %08x wp %08x; command ctxt rp %08x wp %08x; MSI sink %08x\n",
	    e4_watch, e4_ipcr, io_rd(bar, bhi + 0x28), e3_ee(io_rd(bar, bhi + 0x28)), io_rd(bar, 0x48), e3_state(io_rd(bar, 0x48)),
	    io_rd(bar, 0x38), e4.chdb, e4.erdb, *(volatile uint32_t *)(buf + 0x82000 + 28), *(volatile uint32_t *)(buf + 0x82000 + 36),
	    *(volatile uint32_t *)(buf + 0x82000 + 44 + 28), *(volatile uint32_t *)(buf + 0x82000 + 44 + 36),
	    *(volatile uint32_t *)(buf + 0x83000 + 28), *(volatile uint32_t *)(buf + 0x83000 + 36), *(volatile uint32_t *)(buf + 0xf0000));
	e5_diag_all("at mission mode", e2_cfg, bar, bhi, buf, cb);
	e4_poll(bar, buf);              /* what was posted since 23e3m's M0 (ring base on) */
	if (e4_ipcr != 0) {
		e4_ipcr_start(bar, buf, bhi);
	}
	for (t = 0;; t++) {
		if (e6_watch > 0) {
			absolutetime_to_nanoseconds(mach_absolute_time() - w0, &wns);
			now = (int)(wns / 1000000);
		} else {
			now = t;
		}
		e4_now = now;
		if (now > end) {
			break;
		}
		if (e5_diag) {
			/* 23e5: the BHIe receive status and BHI STATUS at every change (reads only) */
			uint32_t bhie = io_rd(bar, 0x2c), rx = 0, bs = io_rd(bar, bhi + 0x2c);
			if (bhie != 0 && bhie != 0xffffffffu && !(bhie & 3) && bhie + 0x80 <= 0x1000) {
				rx = io_rd(bar, bhie + 0x78);
			}
			if (rx != e5_lrx || bs != e5_lbs) {
				E4SAY("icepcie: 23e5 +%d ms: BHIe RXVECSTATUS %08x BHI STATUS %08x\n", now, rx, bs);
				e5_lrx = rx;
				e5_lbs = bs;
			}
		}
		ee = io_rd(bar, bhi + 0x28);
		ms = io_rd(bar, 0x48);
		ctl = io_rd(bar, 0x38);
		err = io_rd(bar, bhi + 0x30);
		r0 = *(volatile uint32_t *)(buf + 0x82000 + 28);
		r1 = *(volatile uint32_t *)(buf + 0x82000 + 44 + 28);
		rc = *(volatile uint32_t *)(buf + 0x83000 + 28);
		msi = *(volatile uint32_t *)(buf + 0xf0000);
		fsr = io_rd(cb, 0x58);
		if (u1_live) {
			u1_tick();              /* 34ux1: every 2 ms of wall time until 200 ms after AMSS (reads only) */
		}
		/* 23e6: the stability counts (every read) */
		rd++;
		if (ee == 2 && ((ms >> 8) & 0xff) == 2) {
			m0n++;
		}
		if (ee != 2 && amss_all) {
			amss_all = false;
			brk = now;
		}
		if (lms != ~0u && ((ms >> 8) & 0xff) != ((lms >> 8) & 0xff)) {
			mchg++;
		}
		if (lee != ~0u && ee != lee) {
			eechg++;
		}
		if ((((ms >> 2) & 1) || ((ms >> 8) & 0xff) == 0xff) && !lsys) {
			syserr++;
		}
		lsys = ms != 0xffffffffu && (((ms >> 2) & 1) || ((ms >> 8) & 0xff) == 0xff);
		if (ee != lee || ms != lms || ctl != lctl || err != lerr || r0 != lr0 || r1 != lr1 || rc != lrc || msi != lmsi ||
		    fsr != lfsr) {
			E4SAY("icepcie: 23e4 +%d ms: EXECENV %08x (%s) MHISTATUS %08x (%s, ready %u, syserr %u) MHICTRL %08x ERRCODE %08x; "
			    "event ctxt rp %08x %08x; command ctxt rp %08x; MSI sink %08x; bank FSR %08x\n", now, ee, e3_ee(ee), ms, e3_state(ms),
			    ms & 1, (ms >> 2) & 1, ctl, err, r0, r1, rc, msi, fsr);
			lee = ee;
			lms = ms;
			lctl = ctl;
			lerr = err;
			lr0 = r0;
			lr1 = r1;
			lrc = rc;
			lmsi = msi;
			lfsr = fsr;
		}
		e4_poll(bar, buf);
		if (e4_ipcr == 2 && e4.hello_seen && !e4.hello_sent && ee == 2 && ((ms >> 8) & 0xff) == 2) {
			e4_hello(bar, buf);
		}
		if (q_on && e4_ipcr == 2 && ee == 2 && ((ms >> 8) & 0xff) == 2) {
			q_step();               /* scan80 46qm1: the QMI WLFW handshake */
		}
		if (ms == 0xffffffffu) {
			why = "the chip stopped answering";
			break;
		}
		if (!ext && (ee == 3 || ((ms >> 8) & 0xff) == 0xff || ((ms >> 2) & 1))) {
			E4SAY("icepcie: 23e4 +%d ms: %s (EXECENV %08x MHISTATUS %08x ERRCODE %08x ERRDBG1 %08x ERRDBG2 %08x ERRDBG3 %08x): 1 s "
			    "more of reads\n", now, ee == 3 ? "RDDM (the firmware crashed)" : "SYS_ERR", ee, ms, err, io_rd(bar, bhi + 0x34),
			    io_rd(bar, bhi + 0x38), io_rd(bar, bhi + 0x3c));
			ext = true;
			end = now + 1000;
			why = ee == 3 ? "RDDM" : "SYS_ERR";
			e5_diag_all(ee == 3 ? "at RDDM" : "at SYS_ERR", e2_cfg, bar, bhi, buf, cb);
		}
		if (ee == 3 && e5_rddm_t < 0) {
			e5_rddm_t = now;
		}
		/*
		 * 23e5d: the dump once the device is in RDDM and has raised SYS_ERR (or 50 ms after RDDM). 34ux1: not before
		 * the census window ends (200 ms after AMSS): the upload reuses the image's slots, and the device holds RDDM.
		 */
		if (e5_rddm && !e5_rddm_done && ee == 3 && (((ms >> 2) & 1) || now >= e5_rddm_t + 50) && !u1_live) {
			e5_rddm_dump(bar, bhi);
			e5_diag_all("after the RDDM upload", e2_cfg, bar, bhi, buf, cb);
			if (e6_watch > 0) {
				/* 23e6: the dump takes ~20 s of wall time: still 1 s of reads after it, as 23e5d had */
				absolutetime_to_nanoseconds(mach_absolute_time() - w0, &wns);
				end = (int)(wns / 1000000) + 1000;
			}
		}
		if (u1_endlate && (!e5_rddm || e5_rddm_done)) {
			u1_finish("scan52: stopped silently at the first crash sample; this line waited for the RDDM upload");
		}
		IOSleep(1);
	}
	if (u1_endlate) {
		u1_finish("scan52: stopped silently at the first crash sample; the watch ended before an RDDM upload");
	}
	w_release(bar, "device wake = 0 (45wf2h: released at the end of the watch)");
	if (q_on >= 15 && brk >= 0) {
		/* scan136 46cn2b: after a crash the paging store vs amss.bin (counts), the last ring pointers, the summary */
		qm_page_check("after the crash");
		if (q_on >= 17) {
			/* scan139 46cn2p: with icepcie_rddm_sep=1 the dump went to its own arena, so the image's crash page is still ours */
			qm_probe(r6_va != 0 ? "after the crash (dump in its own arena)" : "after the crash (dump over the image)");
			qm_smmu("after the crash");
		}
		if (cn_dp >= 2) {
			/* host-memory shadows only: no device register reads after a crash */
			say("icepcie: 46cn2b ring pointers after the crash (shadows): SW2TCL1 HP %u TP %u, WBM2SW0 HP %u TP %u; tx %u, "
			    "completions %u\n", nx.tx_hp, *(volatile uint32_t *)(dp.pg + 4 * 24), *(volatile uint32_t *)(dp.pg + 4 * 128),
			    dp.tp[5], nx.tx_n, nx.txc);
			if (!nx.summarized) {
				nx_summary();
			}
		}
	}
	e5_diag_all("at the end of the watch", e2_cfg, bar, bhi, buf, cb);
	say("icepcie: 23e4 END (%s) after ~%d ms: EXECENV %08x (%s) MHISTATUS %08x (%s) MHICTRL %08x ERRCODE %08x; %u events "
	    "decoded, %u QRTR packets, HELLO %s / %s, WLFW (service 0x45) NEW_SERVER %s; %u doorbell writes; %u log lines "
	    "suppressed; bank FSR %08x\n", why, now, io_rd(bar, bhi + 0x28), e3_ee(io_rd(bar, bhi + 0x28)), io_rd(bar, 0x48),
	    e3_state(io_rd(bar, 0x48)), io_rd(bar, 0x38), io_rd(bar, bhi + 0x30), e4.events, e4.pkts, e4.hello_seen ? "received" :
	    "not received", e4.hello_sent ? "answered" : "not answered", e4.wlfw_seen ? "SEEN" : "not seen", e4.dbs, e4.suppressed,
	    io_rd(cb, 0x58));
	if (e6_watch > 0) {
		/* 23e6: the one-line verdict of the run */
		if (amss_all && syserr == 0 && now >= e6_watch * 1000) {
			say("icepcie: 23e6 STABILITY: AMSS + M0 HELD %d s (EXECENV 2 at all %u reads, M0 at %u = %u%%), %u QRTR packets, %u "
			    "events, 0 SYS_ERR, %u MHI state changes; WLFW (0x45) NEW_SERVER %s\n", now / 1000, rd, m0n,
			    rd ? (uint32_t)((uint64_t)m0n * 100 / rd) : 0, e4.pkts, e4.events, mchg, e4.wlfw_seen ? "SEEN" : "not seen");
		} else {
			say("icepcie: 23e6 STABILITY: NOT HELD - AMSS left at +%d ms (EXECENV now %08x), %u SYS_ERR, %u EXECENV changes, %u MHI "
			    "state changes, M0 at %u of %u reads; %u QRTR packets, %u events; watch ended at +%d ms (%s); WLFW (0x45) "
			    "NEW_SERVER %s\n", brk, io_rd(bar, bhi + 0x28), syserr, eechg, mchg, m0n, rd, e4.pkts, e4.events, now, why,
			    e4.wlfw_seen ? "SEEN" : "not seen");
		}
	}
}

static void
pcie_e2_bhi(vm_offset_t cfg, vm_offset_t bar, vm_offset_t buf, vm_offset_t cb)
{
	uint64_t size = 0;
	int disk = -1;
	const uint8_t *fw = redwood_image_file("fw", "ath12k_amss.bin", &size, &disk);
	uint8_t digest[32];
	SHA256_CTX c;
	uint32_t bhi = io_rd(bar, 0x28), st = 0, last = ~0u, sid, ctxsum = 0;
	int i, bm = 0, ctx = 0;

#define BW(name, o, val) do { *(volatile uint32_t *)(bar + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: bhi %s +%#x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(bar, o)); } while (0)
	if (fw == NULL || size < 0x80000) {
		say("icepcie: 23e2 REFUSED: no fw/ath12k_amss.bin (512 KB or more) in md1 / md0\n");
		return;
	}
	SHA256_Init(&c);
	SHA256_Update(&c, fw, (size_t)size);
	SHA256_Final(digest, &c);
	if (memcmp(digest, e2_amss_sha, 32) != 0) {
		say("icepcie: 23e2 REFUSED: ath12k_amss.bin (%llu bytes, md%d) sha256 is not iceland-firmware's %02x%02x%02x%02x...\n",
		    size, disk, digest[0], digest[1], digest[2], digest[3]);
		return;
	}
	/*
	 * 23e2e: icepcie_bm=1 (kit 23e2f) = Linux's order: ath12k_pci_claim's pci_set_master comes before
	 * ath12k_pci_power_up's sw reset, so the chip's PBL runs its MHI reset with bus mastering on (bank 9 is routed: any
	 * DMA outside the 1 MB buffer faults there and is logged). Default 0: bus master only right before BHI, as 23e2d.
	 */
	e2_cfg = cfg;
	/* (B) route (icepcie_lx=1): hand off to the Linux ath12k driver. Its own MHI does the sw reset + BHI + QMI on the
	 * board layer's thread (started by hakios_iceland_ath12k_init), so leave the chip powered and the link up, bus
	 * mastering off, and stop this bring-up here. */
	{
		int lx = 0;

		PE_parse_boot_argn("icepcie_lx", &lx, sizeof(lx));
		if (lx) {
			iceland_ath12k_link();
			return;
		}
	}
	/* 23e5: icepcie_diag5=1 (reads only), icepcie_l1ss=1|2 (23e5f), icepcie_rddm=1 (23e5d); both of the latter log as diag5 */
	PE_parse_boot_argn("icepcie_diag5", &e5_diag, sizeof(e5_diag));
	PE_parse_boot_argn("icepcie_l1ss", &e5_l1ss, sizeof(e5_l1ss));
	PE_parse_boot_argn("icepcie_rddm", &e5_rddm, sizeof(e5_rddm));
	PE_parse_boot_argn("icepcie_watch", &e6_watch, sizeof(e6_watch));
	if (e6_watch < 0 || e6_watch > 240) {          /* scan114: up to 240 s (the connect kits wait for the hotspot) */
		say("icepcie: 23e6 icepcie_watch=%d out of 0..240: 23e4's 20 s\n", e6_watch);
		e6_watch = 0;
	}
	PE_parse_boot_argn("icepcie_ux1", &u1_on, sizeof(u1_on));
	if (u1_on) {
		say("icepcie: 34ux1 icepcie_ux1=%d: read-only census from the BHIe doorbell to 200 ms after AMSS, every 2 ms "
		    "(WCN bucks + sleep-clock pin over the SPMI observer, the BHIe image in host memory, LnkSta / AER); scan52: ends "
		    "silently at the first crash sample (no reads, no line before the RDDM doorbell), the RDDM poll takes only our "
		    "sequence\n", u1_on);
	}
	if (e5_l1ss != 0 || e5_rddm != 0) {
		e5_diag = 1;
	}
	if (e5_rddm >= 2) {
		/* 23e6: 15 segments (rddm_size 0x780000), and the pack + deflate memory now, while 4 MB contiguous is easy to get */
		e6_segs = E6_RDDM_SEGS;
		for (vm_size_t sz = E6_PACK_MAX; sz >= (1u << 20) && e6_pack == 0; sz >>= 1) {
			if (kmem_alloc_contig(kernel_map, &e6_pack, sz, PAGE_MASK, 0, 0, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
			    VM_KERN_MEMORY_IOKIT) == KERN_SUCCESS) {
				e6_packsz = sz;
			} else {
				e6_pack = 0;
			}
		}
		if (kmem_alloc(kernel_map, &e6_zheap, E6_ZHEAP, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
			e6_zheap = 0;
		}
		say("icepcie: 23e6 dump memory: pack %llu KB at PA %#llx, deflate %u KB %s; %u segments of 512 KB\n",
		    (uint64_t)e6_packsz >> 10, e6_pack ? kvtophys(e6_pack) : 0ull, E6_ZHEAP >> 10, e6_zheap ? "taken" : "NOT taken",
		    e6_segs);
	}
	e5_fw = fw;
	e5_fwsize = size;
	if (e5_diag) {
		say("icepcie: 23e5 (icepcie_diag5=%d icepcie_l1ss=%d icepcie_rddm=%d): diagnostics before BHI, at mission mode, at RDDM "
		    "and at the end%s%s\n", e5_diag, e5_l1ss, e5_rddm, e5_l1ss ? "; L1SS timing fields before BHI (23e5f)" : "",
		    e5_rddm ? "; RDDM upload at the crash (23e5d)" : "");
	}
	PE_parse_boot_argn("icepcie_bm", &bm, sizeof(bm));
	if (bm) {
		e2_bm_on(cfg, "23e2e icepcie_bm=1: BEFORE the sw reset, as Linux");
	}
	if (!e2_sw_reset()) {
		say("icepcie: 23e2b REFUSED: the chip's reset did not complete; bank FSR %08x\n", io_rd(cb, 0x58));
		e2_bm_off(cfg);
		return;
	}
	bhi = io_rd(bar, 0x28);
	if (bhi == 0 || bhi >= 0x1f00 || (bhi & 3)) {
		say("icepcie: 23e2 REFUSED: BHIOFF %08x not plausible\n", bhi);
		e2_bm_off(cfg);
		return;
	}
	say("icepcie: 23e2: amss.bin %llu bytes from md%d, sha256 matches; BHI at +%#x: EXECENV %08x STATUS %08x\n", size, disk,
	    bhi, io_rd(bar, bhi + 0x28), io_rd(bar, bhi + 0x2c));
	if (io_rd(bar, bhi + 0x28) != 0 || (io_rd(bar, bhi + 0x2c) >> 30) == 3) {
		say("icepcie: 23e2 REFUSED: not in PBL (EXECENV %08x) or BHI already in error (STATUS %08x)\n",
		    io_rd(bar, bhi + 0x28), io_rd(bar, bhi + 0x2c));
		e2_bm_off(cfg);
		return;
	}
	memcpy((void *)buf, fw, 0x80000);
	e2a_clean(buf, 0x80000);
	PE_parse_boot_argn("icepcie_ctx", &ctx, sizeof(ctx));
	if (ctx) {
		/* 23e2k: settle 200 ms, contexts, 200 ms, then BHI (covers both orders reported for UniXNU) */
		IOSleep(200);
		if (!e2k_contexts(bar, buf)) {
			e2_bm_off(cfg);
			return;
		}
		ctxsum = e2k_sum(buf);
		IOSleep(200);
	}
	{
		int msi = 0;
		PE_parse_boot_argn("icepcie_msi", &msi, sizeof(msi));
		if (msi) {
			*(volatile uint32_t *)(buf + 0xf0000) = 0xdeadbeefu;
			e2a_clean(buf + 0xf0000, 64);
			e2_msi(cfg, true);
		}
	}
	if (e5_l1ss != 0) {
		/* 23e5f: the L1SS timing fields Linux has written by now (enumeration), before the firmware's _pcielp_init reads them */
		e5_l1ss_set(cfg);
		if (e6_link_lost) {
			/* 23e6c: the retrain lost the link - no BHI; registers back, then the usual end */
			e5_l1ss_back(cfg);
			if (e2m_on) {
				e2_msi(cfg, false);
			}
			e2_bm_off(cfg);
			return;
		}
	}
	PE_parse_boot_argn("icepcie_rddm_pre", &w3_pre, sizeof(w3_pre));
	if ((w3_pre == 1 || w3_pre == 2) && e5_rddm >= 2) {
		w3_rddm_pre(bar, bhi);  /* scan79 45wf3 / scan80 45wf3a: the RDDM RX table in PBL, before BHI */
	}
	if (w3_pre != 0) {
		say("icepcie: scan80 icepcie_rddm_pre=%d: %s\n", w3_pre, w3_pre == 1 ? "RDDM table before BHI + limit high words 0xF (45wf3)" :
		    w3_pre == 2 ? "RDDM table before BHI ONLY, limit high words 0 (45wf3a)" : w3_pre == 3 ?
		    "limit high words 0xF ONLY, no early RDDM table (45wf3b)" : "unknown value: nothing");
	}
	e5_diag_all("before BHI", cfg, bar, bhi, buf, cb);
	e2_bm_on(cfg, "before BHI");
	e2_linkdiag("before BHI", cfg, bar, bhi);
	e2_dmadiag("before BHI", cfg);
	BW("INTVEC", bhi + 0x20, 0);
	BW("STATUS", bhi + 0x2c, 0);
	BW("IMGADDR_HIGH", bhi + 0x0c, 0);
	BW("IMGADDR_LOW", bhi + 0x08, (uint32_t)E2A_IOVA);
	BW("IMGSIZE", bhi + 0x10, 0x80000);
	sid = ((uint32_t)mach_absolute_time() & 0x3fffffffu) | 1u;
	BW("IMGTXDB", bhi + 0x18, sid);
	/* 23e2i: 1 ms steps for 2 s (23e2g/h: 10 ms steps, STATUS changed between +30 and +40 ms) */
	for (i = 0; i < 2000; i++) {
		st = io_rd(bar, bhi + 0x2c);
		if (st != last) {
			say("icepcie: +%d ms: BHI STATUS %08x ERRCODE %08x EXECENV %08x MHISTATUS %08x; bank FSR %08x\n", i, st,
			    io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x28), io_rd(bar, 0x48), io_rd(cb, 0x58));
			last = st;
		}
		if ((st >> 30) == 2 || (st >> 30) == 3) {
			break;
		}
		IOSleep(1);
	}
	/*
	 * 23e2i: ath12k's mhi read_reg is a plain readl (no PCI_INVALID_READ check: that is mhi pci_generic's), so
	 * mhi_fw_load_bhi masks STATUS with BHI_STATUS_MASK (bits 31:30) and 0xffffffff gives 3 = BHI_STATUS_ERROR ->
	 * "Image transfer failed". 23e2h's reading ("Linux: not an error") was wrong: all ones is the PBL's ERROR, with
	 * ERRCODE / ERRDBG1-3 valid (they echo our address and size).
	 */
	say("icepcie: 23e2 BHI %s after ~%d ms: STATUS %08x ERRCODE %08x EXECENV %08x; bank FSR %08x FAR %08x_%08x\n",
	    (st >> 30) == 2 ? "SUCCESS (the SBL is running)" : (st >> 30) == 3 ? "ERROR (bits 31:30 = 3; ath12k: Image transfer "
	    "failed)" : "no answer", i, st,
	    io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x28), io_rd(cb, 0x58), io_rd(cb, 0x64), io_rd(cb, 0x60));
	e2_linkdiag("right after BHI", cfg, bar, bhi);
	e2_dmadiag("right after BHI", cfg);
	say("icepcie: 23e2i buffer after BHI: first 512 KB %s the file (a device write into it would show here)\n",
	    memcmp((const void *)buf, fw, 0x80000) == 0 ? "still equal to" : "DIFFERS from");
	if (ctx) {
		say("icepcie: 23e2k after BHI: context area checksum %08x (%s); event ctxt 0 rp %08x wp %08x; MHICFG %08x CCABAP %08x "
		    "ECABAP %08x CRCBAP %08x\n", e2k_sum(buf), e2k_sum(buf) == ctxsum ? "unchanged" : "CHANGED: the device wrote it",
		    *(volatile uint32_t *)(buf + 0x82000 + 28), *(volatile uint32_t *)(buf + 0x82000 + 36), io_rd(bar, 0x10),
		    io_rd(bar, 0x58), io_rd(bar, 0x60), io_rd(bar, 0x68));
	}
	/*
	 * 23e2h (23e2g: STATUS read 0xffffffff after ~40 ms while ERRCODE / MHISTATUS / the link read normally, and the
	 * undo's MHI reset came 0.5 s later): Linux does not take BHI_STATUS 0xffffffff as an error - mhi_read_reg returns
	 * -EIO for an all-ones read (PCI_INVALID_READ), which ENDS mhi_fw_load_bhi's wait with tx_status still 0, so
	 * mhi_fw_load_handler goes on as after a success: the BHIe table is prepared and mhi_ready_state_transition waits
	 * (timeout_ms, 90 s for ath12k) for MHICTRL RESET 0 and MHISTATUS READY. dada's hakios_mhi_boot.c likewise reads
	 * 0xffffffff as "the device does not answer while its boot loader starts", not a status. Only STATUS bits 31:30 = 3
	 * with a readable register (not all ones) is an error now. Then, with bus master kept on and NO write, up to 15 s:
	 * EXECENV / MHISTATUS / MHICTRL / BHI STATUS / ERRCODE / the endpoint ID logged at every change; stop at READY with
	 * EXECENV past PBL (the SBL waits for its BHIe image: 23e3), at SYS_ERR, or after 15 s.
	 */
	if ((st >> 30) == 2) {
		uint32_t ee = 0, ms = 0, ctl = 0, bs = 0, id = 0, lee = ~0u, lms = ~0u, lctl = ~0u, lbs = ~0u, lid = ~0u;
		int t;
		say("icepcie: 23e2h: BHI STATUS %08x: taken as Linux does (transfer accepted / device in transition); waiting up to "
		    "15 s for READY, nothing written\n", st);
		for (t = 0; t <= 15000; t += 25) {
			id = io_rd(cfg, 0);
			ee = io_rd(bar, bhi + 0x28);
			ms = io_rd(bar, 0x48);
			ctl = io_rd(bar, 0x38);
			bs = io_rd(bar, bhi + 0x2c);
			if (ee != lee || ms != lms || ctl != lctl || bs != lbs || id != lid) {
				say("icepcie: 23e2h +%d ms: EXECENV %08x MHISTATUS %08x (ready %u, syserr %u, state %#x) MHICTRL %08x BHI STATUS "
				    "%08x ERRCODE %08x ep id %08x; bank FSR %08x\n", t, ee, ms, ms & 1, (ms >> 2) & 1, (ms >> 8) & 0xff, ctl, bs,
				    io_rd(bar, bhi + 0x30), id, io_rd(cb, 0x58));
				lee = ee;
				lms = ms;
				lctl = ctl;
				lbs = bs;
				lid = id;
			}
			if (ms != 0xffffffffu && (ms & 1) && !(ctl & 2u) && ee != 0 && ee != 0xffffffffu) {
				say("icepcie: 23e2h SBL UP: MHI READY with EXECENV %08x after ~%d ms (23e3 next: BHIe of the rest of amss.bin)\n",
				    ee, t);
				if (e3_mode != 0) {
					/* 23e3: the BHIe load, then reads only; the undo below is 23e2q2's */
					e3_bhie(bar, buf, cb, fw, size, bhi);
					if (e4_watch != 0) {
						/* 23e4: after 23e3m's MISSION MODE only - 20 s watch (+ 23e4q: the IPCR channels) */
						if (e3_mission) {
							e4_run(bar, buf, cb, bhi);
						} else {
							say("icepcie: 23e4 not started: 23e3 did not reach MISSION MODE\n");
						}
					}
					if (u1_live) {
						u1_finish("the BHIe loop / watch ended first");
					}
				}
				break;
			}
			if (ms != 0xffffffffu && ((ms >> 8) & 0xff) == 0xff) {
				say("icepcie: 23e2h: SYS_ERR after ~%d ms\n", t);
				break;
			}
			IOSleep(25);
		}
		if (t > 15000) {
			say("icepcie: 23e2h: no READY in 15 s (EXECENV %08x MHISTATUS %08x)\n", ee, ms);
		}
	} else {
		/* 23e2i: after an ERROR, 2 s of reads only (any later change: EXECENV / MHISTATUS / STATUS), then the undo */
		uint32_t l0 = io_rd(bar, bhi + 0x28), l1 = io_rd(bar, 0x48), l2 = io_rd(bar, bhi + 0x2c);
		for (i = 0; i < 2000; i += 10) {
			if (io_rd(bar, bhi + 0x28) != l0 || io_rd(bar, 0x48) != l1 || io_rd(bar, bhi + 0x2c) != l2) {
				l0 = io_rd(bar, bhi + 0x28);
				l1 = io_rd(bar, 0x48);
				l2 = io_rd(bar, bhi + 0x2c);
				say("icepcie: 23e2i +%d ms after the end of the wait: EXECENV %08x MHISTATUS %08x STATUS %08x ERRCODE %08x\n", i,
				    l0, l1, l2, io_rd(bar, bhi + 0x30));
			}
			IOSleep(10);
		}
	}
	say("icepcie: +end: EXECENV %08x MHISTATUS %08x BHI STATUS %08x\n", io_rd(bar, bhi + 0x28), io_rd(bar, 0x48),
	    io_rd(bar, bhi + 0x2c));
	e2_linkdiag("at the end", cfg, bar, bhi);
	/* undo: bus master off first (endpoint, root port), then MHI reset */
	e2_bm_off(cfg);
	if (e2m_on) {
		__asm__ volatile ("dc civac, %0" :: "r"(buf + 0xf0000) : "memory");
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: 23dd2 MSI sink word after BHI: %08x (deadbeef = no MSI written)\n",
		    *(volatile uint32_t *)(buf + 0xf0000));
		e2_msi(cfg, false);
	}
	e5_l1ss_back(cfg);              /* 23e5f: as found (nothing when 23e5f wrote nothing) */
	if (e3_ran && (io_rd(bar, bhi + 0x28) == 3 || io_rd(bar, 0x48) == 0xffffffffu)) {
		/*
		 * 23e4: Linux mhi_pm_disable_transition skips the MHI reset when the device is in RDDM (it never clears there:
		 * 23e3 waited 2.1 s with MHICTRL RESET set and MHISTATUS 0000ff05). No write, no wait: the bus master is already
		 * off, and the chip's power-off below (PERST#, GPIOs, GDSCs, votes) is what stops it, as ath12k's power-down.
		 */
		say("icepcie: 23e4 MHI reset SKIPPED (EXECENV %08x MHISTATUS %08x: RDDM or no answer - Linux skips it in RDDM); the "
		    "chip's power-off follows\n", io_rd(bar, bhi + 0x28), io_rd(bar, 0x48));
		return;
	}
	BW("MHICTRL (reset)", 0x38, io_rd(bar, 0x38) | 2u);
	for (i = 0; i < 100 && (io_rd(bar, 0x38) & 2u); i++) {
		IOSleep(1);
	}
	say("icepcie: MHI reset %s (MHICTRL %08x MHISTATUS %08x)\n", (io_rd(bar, 0x38) & 2u) ? "NOT cleared in 100 ms" : "done",
	    io_rd(bar, 0x38), io_rd(bar, 0x48));
	if (e3_ran && (io_rd(bar, 0x38) & 2u)) {
		/* 23e3: the AMSS may take longer than the SBL to take the reset - reads only, up to 2 s more */
		for (i = 0; i < 2000 && (io_rd(bar, 0x38) & 2u); i += 10) {
			IOSleep(10);
		}
		say("icepcie: 23e3 MHI reset %s after a further ~%d ms (MHICTRL %08x MHISTATUS %08x EXECENV %08x)\n",
		    (io_rd(bar, 0x38) & 2u) ? "still NOT cleared" : "cleared", i, io_rd(bar, 0x38), io_rd(bar, 0x48),
		    io_rd(bar, bhi + 0x28));
	}
#undef BW
}

static void
pcie_e2a(vm_offset_t cfg, vm_offset_t bar)
{
	vm_offset_t gr0 = ml_io_map_unmappable(0x15000000u, PAGE_SIZE, VM_WIMG_IO), gr1, cb, tables = 0, buf = 0;
	uint32_t id0, id1, nsmr, ncb, page, numpage, smr0, s2cr0, cbar0, sctlr0;
	uint64_t *l1, *l2, *l3, pa1;

#define SW(base, name, o, val) do { *(volatile uint32_t *)((base) + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: smmu %s +%#x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(base, o)); } while (0)
	if (gr0 == 0) {
		say("icepcie: 23e2a: SMMU not mapped: refused\n");
		return;
	}
	id0 = io_rd(gr0, 0x20);
	id1 = io_rd(gr0, 0x24);
	nsmr = id0 & 0xff;
	ncb = id1 & 0xff;
	page = (id1 & (1u << 31)) ? 0x10000 : 0x1000;
	numpage = 1u << (((id1 >> 28) & 7) + 1);
	gr1 = ml_io_map_unmappable(0x15000000u + page, PAGE_SIZE, VM_WIMG_IO);
	cb = ml_io_map_unmappable(0x15000000u + numpage * page + E2A_BANK * page, PAGE_SIZE, VM_WIMG_IO);
	if (gr1 == 0 || cb == 0 || E2A_SMR >= nsmr || E2A_BANK >= ncb) {
		say("icepcie: 23e2a: SMR %u / bank %u out of range (%u SMRs, %u banks) or not mapped: refused\n", E2A_SMR, E2A_BANK,
		    nsmr, ncb);
		return;
	}
	e5_gr0 = gr0;                   /* 23e5: for the diagnostics' reads of the global fault registers */
	e5_gr1 = gr1;
	e5_cb = cb;
	/* the context banks' whole register region, so the crash reader can sweep every bank's CFSR: a fault that is
	 * routed to a bank other than 9 (or unmatched, which lands in GFSR) must not be invisible (46cn2m21) */
	{
		uint32_t banks = ncb < 32u ? ncb : 32u;

		e5_cbs = ml_io_map_unmappable(0x15000000u + numpage * page, page * banks, VM_WIMG_IO);
		e5_cbs_stride = page;
		e5_cbs_count = e5_cbs ? banks : 0;
	}
	smr0 = io_rd(gr0, 0x800 + 4 * E2A_SMR);
	s2cr0 = io_rd(gr0, 0xc00 + 4 * E2A_SMR);
	cbar0 = io_rd(gr1, 4 * E2A_BANK);
	sctlr0 = io_rd(cb, 0);
	say("icepcie: 23e2a as found: SMR %u %08x S2CR %08x; bank %u CBAR %08x SCTLR %08x (%u SMRs, %u banks, page %#x)\n",
	    E2A_SMR, smr0, s2cr0, E2A_BANK, cbar0, sctlr0, nsmr, ncb, page);
	if ((smr0 >> 31) || (sctlr0 & 1) || (cbar0 != 0 && cbar0 != E2A_CBAR)) {
		say("icepcie: 23e2a REFUSED: SMR %u or bank %u not free\n", E2A_SMR, E2A_BANK);
		return;
	}
	for (uint32_t i = 0; i < nsmr; i++) {
		uint32_t smr = io_rd(gr0, 0x800 + 4 * i), s2cr = io_rd(gr0, 0xc00 + 4 * i);
		if (!(smr >> 31)) {
			continue;
		}
		if ((((0x1400u ^ smr) & ~(smr >> 16) & 0x7fff) == 0) || (((0x1401u ^ smr) & ~(smr >> 16) & 0x7fff) == 0)) {
			say("icepcie: 23e2a REFUSED: SMR %u (%08x) already matches PCIe0's streams\n", i, smr);
			return;
		}
		if (((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == E2A_BANK) {
			say("icepcie: 23e2a REFUSED: bank %u routed by SMR %u\n", E2A_BANK, i);
			return;
		}
	}
	{
		int lowdma = 0;
		uint64_t low = 0, mb = 0;
		PE_parse_boot_argn("icepcie_lowdma", &lowdma, sizeof(lowdma));
		if (lowdma) {
			if (!PE_parse_boot_argn("lowdma", &low, sizeof(low)) || !PE_parse_boot_argn("lowdma_mb", &mb, sizeof(mb)) ||
			    low == 0 || mb < 8 || low + (mb << 20) > 0x100000000ULL) {
				say("icepcie: 23dd1 REFUSED: no lowdma= / lowdma_mb= below 4 GB from the loader\n");
				return;
			}
			e2_buf_pa = (low + (4ull << 20) + (E2A_BUF - 1)) & ~(uint64_t)(E2A_BUF - 1);
			if (e2_buf_pa + E2A_BUF > low + (mb << 20)) {
				say("icepcie: 23dd1 REFUSED: lowdma too small\n");
				e2_buf_pa = 0;
				return;
			}
			hakios_normal_nc_lo = e2_buf_pa;
			hakios_normal_nc_hi = e2_buf_pa + E2A_BUF;
			PE_parse_boot_argn("icepcie_bhie", &e3_mode, sizeof(e3_mode));
			PE_parse_boot_argn("icepcie_bhie_m0", &e3_m0, sizeof(e3_m0));
			PE_parse_boot_argn("icepcie_mmw", &e4_watch, sizeof(e4_watch));
			PE_parse_boot_argn("icepcie_ipcr", &e4_ipcr, sizeof(e4_ipcr));
			if (e4_ipcr != 0) {
				e4_watch = 1;           /* 23e4q: the channels come with the watch */
			}
			if (e3_mode != 0) {
				/* 23e3: the BHIe arena, 8 MB at lowdma + 8 MB (2 MB aligned); the NC range then covers both arenas */
				e3_pa = (low + (8ull << 20) + 0x1fffffull) & ~0x1fffffull;
				if (e3_pa < e2_buf_pa + E2A_BUF || e3_pa + E3_ARENA > low + (mb << 20) ||
				    (e3_pa >> 30) != (e2_buf_pa >> 30) || ((e3_pa + E3_ARENA - 1) >> 30) != (e2_buf_pa >> 30) ||
				    ((e3_pa >> 21) & 0x1ff) <= ((e2_buf_pa >> 21) & 0x1ff) || PAGE_SIZE < 0x4000) {
					say("icepcie: 23e3: BHIe arena %#llx does not fit lowdma %#llx + %llu MB (or another 1 GB slot): no BHIe\n",
					    e3_pa, low, mb);
					e3_pa = 0;
				} else {
					hakios_normal_nc_hi = e3_pa + E3_ARENA;
				}
			}
			PE_parse_boot_argn("icepcie_qmi", &q_on, sizeof(q_on));
			/* scan108 46cn1a: the test network's SSID as FNV-1a hashes + lengths only (two spellings) */
			PE_parse_boot_argn("icecn_h1", &cn_h[0], sizeof(cn_h[0]));
			PE_parse_boot_argn("icecn_l1", &cn_l[0], sizeof(cn_l[0]));
			PE_parse_boot_argn("icecn_h2", &cn_h[1], sizeof(cn_h[1]));
			PE_parse_boot_argn("icecn_l2", &cn_l[1], sizeof(cn_l[1]));
			PE_parse_boot_argn("icecn_dp", &cn_dp, sizeof(cn_dp));
			PE_parse_boot_argn("icecn_cc", cn_cc, sizeof(cn_cc));
			PE_parse_boot_argn("icecn_qmlo", &cn_qmlo, sizeof(cn_qmlo));
			PE_parse_boot_argn("icecn_qodm", &cn_qodm, sizeof(cn_qodm));
			if (cn_qmlo || cn_qodm) {
				say("icepcie: 46cn2e HOST_CAP additions: MLO fields %s (icecn_qmlo), dynamic_mem_support TLV 0x33 %s (icecn_qodm)\n",
				    cn_qmlo ? "ON" : "off", cn_qodm ? "ON" : "off");
			}
			if ((q_on || icepcie_lx) && e3_pa != 0) {
				/* scan80: the QMI arena, 32 MB at lowdma + 24 MB (2 MB aligned), same 1 GB slot; the NC range covers it too.
				 * (B) route (icepcie_lx=1): the same arena becomes the Linux driver's DMA heap, so set it up even with
				 * q_on == 0. */
				q_pa = (low + (24ull << 20) + 0x1fffffull) & ~0x1fffffull;
				if (q_pa < e3_pa + E3_ARENA || q_pa + Q_ARENA > low + (mb << 20) || (q_pa >> 30) != (e2_buf_pa >> 30) ||
				    ((q_pa + Q_ARENA - 1) >> 30) != (e2_buf_pa >> 30)) {
					say("icepcie: 46qm1: QMI arena %#llx does not fit lowdma %#llx + %llu MB (or another 1 GB slot): no QMI\n",
					    q_pa, low, mb);
					q_pa = 0;
				} else {
					hakios_normal_nc_hi = q_pa + Q_ARENA;
				}
				/* scan139 46cn2p, icepcie_rddm_sep=1: the RDDM arena, 8 MB right after the QMI arena, same 1 GB slot, NC */
				r6_sep = q_on >= 18 ? 1 : 0;    /* scan190 46cn2q: option A is the default from icepcie_qmi=18 on */
				PE_parse_boot_argn("icepcie_rddm_sep", &r6_sep, sizeof(r6_sep));
				if (r6_sep && q_pa != 0) {
					r6_pa = q_pa + Q_ARENA;
					if (r6_pa + E3_ARENA > low + (mb << 20) || (r6_pa >> 30) != (e2_buf_pa >> 30) ||
					    ((r6_pa + E3_ARENA - 1) >> 30) != (e2_buf_pa >> 30)) {
						say("icepcie: 46cn2p RDDM arena %#llx does not fit lowdma %#llx + %llu MB: the dump stays in the BHIe arena\n",
						    r6_pa, low, mb);
						r6_pa = 0;
					} else {
						hakios_normal_nc_hi = r6_pa + E3_ARENA;
					}
				}
			} else if (q_on) {
				say("icepcie: 46qm1: no BHIe arena: no QMI arena\n");
			}
			buf = ml_io_map_wcomb((vm_offset_t)e2_buf_pa, E2A_BUF);
			if (buf == 0) {
				say("icepcie: 23dd1 REFUSED: arena not mapped\n");
				e2_buf_pa = 0;
				return;
			}
			bzero((void *)buf, E2A_BUF);
			e2_iova = e2_buf_pa;
			say("icepcie: 23dd1 arena: PA %#llx (lowdma %#llx + 4 MB, %llu MB), 1 MB, write-combined / Normal NC, IOVA == PA\n",
			    e2_buf_pa, low, mb);
			if (e3_pa != 0) {
				e3_va = ml_io_map_wcomb((vm_offset_t)e3_pa, E3_ARENA);
				if (e3_va == 0 || kmem_alloc(kernel_map, &e3_tables, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
				    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
					say("icepcie: 23e3: BHIe arena or its tables not mapped: no BHIe\n");
					e3_va = 0;
					e3_tables = 0;
				} else {
					bzero((void *)e3_va, E3_ARENA);
					say("icepcie: 23e3 BHIe arena: PA %#llx, 8 MB, write-combined / Normal NC, IOVA == PA (icepcie_bhie=%d%s)\n",
					    e3_pa, e3_mode, e3_m0 ? ", icepcie_bhie_m0=1" : "");
				}
			}
			if (q_pa != 0 && e3_va != 0) {
				q_va = ml_io_map_wcomb((vm_offset_t)q_pa, Q_ARENA);
				if (q_va == 0 || kmem_alloc(kernel_map, &q_tables, 26 * 0x1000, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
				    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
					say("icepcie: 46qm1: QMI arena or its tables not mapped: no QMI\n");
					q_va = 0;
					q_tables = 0;
				} else {
					bzero((void *)q_va, Q_ARENA);
					say("icepcie: 46qm1 QMI arena: PA %#llx, 64 MB, write-combined / Normal NC, IOVA == PA (host memory for the "
					    "firmware's REQUEST_MEM segments, m3.bin, aux_ucode.bin)\n", q_pa);
				}
			}
			if (r6_pa != 0 && q_va != 0) {
				vm_offset_t rv = ml_io_map_wcomb((vm_offset_t)r6_pa, E3_ARENA);
				if (rv == 0 || kmem_alloc(kernel_map, &r6_tables, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA,
				    VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
					say("icepcie: 46cn2p RDDM arena or its tables not mapped: the dump stays in the BHIe arena\n");
					r6_tables = 0;
				} else {
					bzero((void *)rv, E3_ARENA);
					r6_va = rv;
					say("icepcie: 46cn2p RDDM arena: PA %#llx, 8 MB, Normal NC, IOVA == PA - the crash-dump table and segments "
					    "move off the BHIe image (as Linux's separate rddm_image)\n", r6_pa);
				}
			}
		}
	}
	if (kmem_alloc(kernel_map, &tables, PAGE_SIZE, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    (e2_buf_pa == 0 &&
	    kmem_alloc(kernel_map, &buf, E2A_BUF, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS)) {
		say("icepcie: 23e2a: no memory: refused\n");
		return;
	}
	l1 = (uint64_t *)tables;
	l2 = (uint64_t *)(tables + 0x1000);
	l3 = (uint64_t *)(tables + 0x2000);
	pa1 = kvtophys(tables);
	l1[(E2A_IOVA >> 30) & 0x1ff] = kvtophys(tables + 0x1000) | 3;
	l2[(E2A_IOVA >> 21) & 0x1ff] = kvtophys(tables + 0x2000) | 3;
	/*
	 * 23e2n0, icepcie_afprobe=1 (diagnostic): the image's FIRST page mapped WITHOUT the access flag (bank SCTLR AFE 1,
	 * AFFD 0): if the chip's BHI read really goes through bank 9 it takes an access-flag fault there (FSR AFF, FAR
	 * 0x10000000) - the proof that its stream reaches our context; no fault = its reads land somewhere else (the
	 * BDF -> SID path, 23e2n). BHI fails by design in this kit.
	 */
	PE_parse_boot_argn("icepcie_afprobe", &e2n_afprobe, sizeof(e2n_afprobe));
	for (uint32_t i = 0; i < E2A_BUF / 0x1000; i++) {
		uint64_t pa = e2_buf_pa ? e2_buf_pa + i * 0x1000ull : kvtophys(buf + i * 0x1000);
		/* WB inner shareable (AttrIndx 1, SH 3), or for the 23dd1 arena Normal non-cacheable (AttrIndx 0, SH 2) */
		l3[((E2A_IOVA >> 12) & 0x1ff) + i] = (pa & 0xfffffffff000ull) | 3 |
		    (e2n_afprobe && i == 0 ? 0 : 1ull << 10) | (e2_buf_pa ? 2ull << 8 : 3ull << 8) | 1ull << 6 |
		    (e2_buf_pa ? 0 : 1ull << 2) | 1ull << 11 | 3ull << 53;
	}
	if (e2n_afprobe) {
		say("icepcie: 23e2n0 AF probe: IOVA %#llx mapped without the access flag\n", E2A_IOVA);
	}
	if (e3_va != 0 && e3_tables != 0) {
		/* 23e3: the BHIe arena, same page attributes as 23dd1's (Normal NC, outer shareable), its own 4 level-3 tables */
		for (uint32_t k = 0; k < E3_ARENA >> 21; k++) {
			l2[((e3_pa >> 21) & 0x1ff) + k] = kvtophys(e3_tables + k * 0x1000) | 3;
		}
		for (uint32_t i = 0; i < E3_ARENA / 0x1000; i++) {
			uint64_t pa = e3_pa + i * 0x1000ull;
			((uint64_t *)e3_tables)[i] = (pa & 0xfffffffff000ull) | 3 | 1ull << 10 | 2ull << 8 | 1ull << 6 | 1ull << 11 |
			    3ull << 53;
		}
		e2a_clean(e3_tables, PAGE_SIZE);
		say("icepcie: 23e3 BHIe arena in bank 9: IOVA %#llx..%#llx, level-3 tables at %#llx\n", e3_pa, e3_pa + E3_ARENA - 1,
		    (uint64_t)kvtophys(e3_tables));
	}
	if (q_va != 0 && q_tables != 0) {
		/* scan80: the QMI arena, same page attributes as the BHIe arena's, thirty-two level-3 tables of its own */
		for (uint32_t k = 0; k < Q_ARENA >> 21; k++) {
			l2[((q_pa >> 21) & 0x1ff) + k] = kvtophys(q_tables + k * 0x1000) | 3;
		}
		for (uint32_t i = 0; i < Q_ARENA / 0x1000; i++) {
			uint64_t pa = q_pa + i * 0x1000ull;
			((uint64_t *)q_tables)[i] = (pa & 0xfffffffff000ull) | 3 | 1ull << 10 | 2ull << 8 | 1ull << 6 | 1ull << 11 |
			    3ull << 53;
		}
		e2a_clean(q_tables, 26 * 0x1000);
		say("icepcie: 46qm1 QMI arena in bank 9: IOVA %#llx..%#llx, level-3 tables at %#llx..\n", q_pa, q_pa + Q_ARENA - 1,
		    (uint64_t)kvtophys(q_tables));
	}
	if (r6_va != 0 && r6_tables != 0) {
		/* scan139 46cn2p: the RDDM arena, same page attributes as the BHIe arena's, four level-3 tables of its own */
		for (uint32_t k = 0; k < E3_ARENA >> 21; k++) {
			l2[((r6_pa >> 21) & 0x1ff) + k] = kvtophys(r6_tables + k * 0x1000) | 3;
		}
		for (uint32_t i = 0; i < E3_ARENA / 0x1000; i++) {
			uint64_t pa = r6_pa + i * 0x1000ull;
			((uint64_t *)r6_tables)[i] = (pa & 0xfffffffff000ull) | 3 | 1ull << 10 | 2ull << 8 | 1ull << 6 | 1ull << 11 |
			    3ull << 53;
		}
		e2a_clean(r6_tables, PAGE_SIZE);
		say("icepcie: 46cn2p RDDM arena in bank 9: IOVA %#llx..%#llx, level-3 tables at %#llx\n", r6_pa, r6_pa + E3_ARENA - 1,
		    (uint64_t)kvtophys(r6_tables));
	} else if (r6_va != 0) {
		r6_va = 0;              /* not mapped in the IOMMU: keep the dump in the BHIe arena */
	}
	e2a_clean(tables, PAGE_SIZE);
	say("icepcie: 23e2a tables at %#llx, 1 MB at IOVA %#llx (first page %#llx)\n", pa1, E2A_IOVA,
	    e2_buf_pa ? e2_buf_pa : kvtophys(buf));
	SW(gr1, "CBA2R", 0x800 + 4 * E2A_BANK, 1);
	SW(gr1, "CBAR", 4 * E2A_BANK, E2A_CBAR);
	SW(cb, "TCR2", 0x10, 2u | 7u << 15);
	SW(cb, "TTBR0 lo", 0x20, (uint32_t)pa1);
	SW(cb, "TTBR0 hi", 0x24, (uint32_t)(pa1 >> 32) | E2A_ASID << 16);
	SW(cb, "TCR", 0x30, 1u << 23 | 3u << 12 | 1u << 10 | 1u << 8 | 32u);
	SW(cb, "MAIR0", 0x38, 0x44u | 0xffu << 8 | 0x04u << 16 | 0xf4u << 24);
	SW(cb, "MAIR1", 0x3c, 0);
	SW(cb, "TLBIASID", 0x610, E2A_ASID);
	SW(cb, "TLBSYNC", 0x7f0, 0);
	for (int i = 0; i < 1000 && (io_rd(cb, 0x7f4) & 1); i++) {
		delay(10);
	}
	SW(cb, "FSR (clear)", 0x58, io_rd(cb, 0x58));
	SW(cb, "SCTLR", 0x0, 1u << 5 | 1u << 2 | 1u << 1 | 1u << 0 | 1u << 12);
	SW(gr0, "S2CR", 0xc00 + 4 * E2A_SMR, E2A_BANK);
	SW(gr0, "SMR", 0x800 + 4 * E2A_SMR, 1u << 31 | 1u << 16 | 0x1400u);
	IOSleep(1000);
	/* FSR bits 10:9 are FORMAT (2 = AArch64, the audio banks read 0x400 too), not a fault: only the fault bits count */
	say("icepcie: 23e2a held 1 s: bank %u FSR %08x (fault bits %08x) FAR %08x_%08x FSYNR0 %08x (no bus master: no fault "
	    "expected)\n", E2A_BANK, io_rd(cb, 0x58), io_rd(cb, 0x58) & ~0x600u, io_rd(cb, 0x64), io_rd(cb, 0x60), io_rd(cb, 0x68));
	if ((io_rd(cb, 0x58) & ~0x600u) == 0) {
		say("icepcie: 23e2a PASS: SMR %u -> bank %u set for SIDs 0x1400/0x1401, no fault in 1 s\n", E2A_SMR, E2A_BANK);
	} else {
		say("icepcie: 23e2a FAULT bits set on bank %u: FSR %08x\n", E2A_BANK, io_rd(cb, 0x58));
	}
	if (icepcie >= 5) {
		int sn4 = 0;
		PE_parse_boot_argn("icepcie_sn4", &sn4, sizeof(sn4));
		/*
		 * 23e2i, icepcie_sn4=1: the PCIe0 -> DDR path's bus vote. Linux's qcom-pcie votes the DT interconnect "pcie-mem"
		 * (pcie_noc MASTER_PCIE_0 -> mc_virt SLAVE_EBI1, TAG_ALWAYS) before the link comes up (qcom_pcie_icc_init) and
		 * after it (qcom_pcie_icc_opp_update). On that path (kaanapali.c icc-rpmh: xm_pcie -> qns_pcie_gemnoc ->
		 * qnm_pcie -> qns_llcc -> llcc_mc -> ebi) BCM "SN4" (qns_pcie_gemnoc) is the one that is not keep-alive; SH0 /
		 * MC0 are keep-alive and already held for the display. Without SN4 the endpoint's reads of our buffer pass the
		 * SMMU (no fault) and die in the unclocked NoC -> the PBL's transfer fails. Same kind of command as the ADSP
		 * kit's CE0 / LP0 votes (BCM peak max, released at the end).
		 */
		if (sn4 && hakios_iceland_rpmh_bcm("SN4", true) != 0) {
			say("icepcie: 23e2i REFUSED: the SN4 vote was not taken: BHI not started\n");
		} else if ((io_rd(cb, 0x58) & ~0x600u) == 0 && bar != 0) {
			if (sn4) {
				say("icepcie: 23e2i SN4 (PCIe0 -> DDR NoC) voted for the BHI step\n");
			}
			pcie_e2_bhi(cfg, bar, buf, cb);
			if (sn4 && icepcie_lx && iceland_ath12k_bar != 0) {
				/* 46cn3y: the chip now belongs to the Linux driver and DMAs to DDR through this NoC path (Linux holds
				 * its pcie-mem interconnect vote for the device's lifetime): the vote stays */
				say("icepcie: 46cn3y harvest after handoff: SN4 (PCIe0 -> DDR NoC) vote KEPT for the Linux driver (route B; "
				    "was released here before scan236)\n");
			} else if (sn4) {
				say("icepcie: 23e2i SN4 released -> %d (bus master already off)\n", hakios_iceland_rpmh_bcm("SN4", false));
			}
			/* 23e2g: an unmatched stream would show as a GLOBAL fault, not in bank 9 (reads only) */
			say("icepcie: 23e2g smmu sCR0 %08x GFSR %08x GFSYNR0 %08x GFSYNR1 %08x; bank 9 FSR %08x FSYNR0 %08x\n",
			    io_rd(gr0, 0x0), io_rd(gr0, 0x48), io_rd(gr0, 0x50), io_rd(gr0, 0x54), io_rd(cb, 0x58), io_rd(cb, 0x68));
			if (e2n_afprobe) {
				uint32_t fsr = io_rd(cb, 0x58);
				say("icepcie: 23e2n0 AF probe verdict: bank 9 FSR %08x (fault bits %08x) FAR %08x_%08x FSYNR0 %08x FSYNR1 %08x "
				    "CBFRSYNRA %08x -> %s\n", fsr, fsr & ~0x600u, io_rd(cb, 0x64), io_rd(cb, 0x60), io_rd(cb, 0x68),
				    io_rd(cb, 0x6c), io_rd(gr1, 0x400 + 4 * E2A_BANK),
				    (fsr & ~0x600u) ? "the chip's DMA DOES reach bank 9 (our stream / context)" :
				    "NO fault: the chip's reads did not go through bank 9");
			}
		} else {
			say("icepcie: 23e2 REFUSED: 23e2a's bank shows a fault (FSR %08x) or BAR0 not mapped\n", io_rd(cb, 0x58));
			if (sn4) {
				say("icepcie: 23e2i SN4 released -> %d\n", hakios_iceland_rpmh_bcm("SN4", false));
			}
		}
	}
	if (icepcie_lx) {
		return;  /* (B) route: leave the SMMU bank 9 + its tables in place for the Linux ath12k driver */
	}
	/* teardown, as c2_teardown */
	SW(gr0, "SMR (as found)", 0x800 + 4 * E2A_SMR, smr0);
	SW(gr0, "S2CR (as found)", 0xc00 + 4 * E2A_SMR, s2cr0);
	SW(cb, "SCTLR (M off)", 0x0, 0);
	SW(cb, "TLBIASID", 0x610, E2A_ASID);
	SW(cb, "TLBSYNC", 0x7f0, 0);
	for (int i = 0; i < 1000 && (io_rd(cb, 0x7f4) & 1); i++) {
		delay(10);
	}
	SW(cb, "FSR (clear)", 0x58, io_rd(cb, 0x58));
	SW(cb, "TTBR0 lo", 0x20, 0);
	SW(cb, "TTBR0 hi", 0x24, 0);
	SW(cb, "TCR", 0x30, 0);
	SW(cb, "TCR2", 0x10, 0);
	SW(cb, "MAIR0", 0x38, 0);
	say("icepcie: 23e2a put back: SMR %u %08x S2CR %08x, bank %u SCTLR %08x; CBAR %08x CBA2R %08x left as set (unrouted, "
	    "M off)\n", E2A_SMR, io_rd(gr0, 0x800 + 4 * E2A_SMR), io_rd(gr0, 0xc00 + 4 * E2A_SMR), E2A_BANK, io_rd(cb, 0),
	    io_rd(gr1, 4 * E2A_BANK), io_rd(gr1, 0x800 + 4 * E2A_BANK));
#undef SW
}

static void
pcie_e1(vm_offset_t dbi, vm_offset_t atu, vm_offset_t cfg)
{
	uint32_t bar0 = io_rd(cfg, 0x10), bar1 = io_rd(cfg, 0x14), cmd = io_rd(cfg, 0x04) & 0xffff;
	uint32_t rp_cmd = io_rd(dbi, 0x04), rp_win = io_rd(dbi, 0x20), size;
	vm_offset_t bar;

#define CW(base, name, o, val) do { *(volatile uint32_t *)((base) + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: %s +%03x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(base, o)); } while (0)
	say("icepcie: 23e1 as found: ep command %04x bar0 %08x bar1 %08x; root port command %08x window %08x\n", cmd, bar0,
	    bar1, rp_cmd, rp_win);
	CW(cfg, "ep cfg", 0x10, 0xffffffffu);
	size = io_rd(cfg, 0x10);
	CW(cfg, "ep cfg", 0x10, bar0);
	say("icepcie: BAR0 sizing read %08x: %s, %s, %u KB\n", size, (size & 6) == 4 ? "64-bit" : "32-bit",
	    (size & 1) ? "I/O" : "memory", (~(size & ~0xfu) + 1) >> 10);
	if ((size & 1) || (~(size & ~0xfu) + 1) > 0x200000u) {
		say("icepcie: 23e1 REFUSED: BAR0 is not a memory BAR of at most 2 MB\n");
		return;
	}
	CW(cfg, "ep cfg", 0x10, 0x40400000u | (bar0 & 0xfu));
	if ((size & 6) == 4) {
		CW(cfg, "ep cfg", 0x14, 0);
	}
	CW(dbi, "rp dbi", 0x20, 0x405f4040u);
	CW(dbi, "rp dbi", 0x04, rp_cmd | 2u);
	CW(atu, "atu", 0x208, 0x40400000u);
	CW(atu, "atu", 0x20c, 0);
	CW(atu, "atu", 0x210, 0x405fffffu);
	CW(atu, "atu", 0x214, 0x40400000u);
	CW(atu, "atu", 0x218, 0);
	CW(atu, "atu", 0x200, 0);
	CW(atu, "atu", 0x204, 1u << 31);
	CW(cfg, "ep cfg", 0x04, (io_rd(cfg, 0x04) & 0xffff0000u) | cmd | 2u);
	bar = ml_io_map_unmappable(0x40400000u, 0x2000, VM_WIMG_IO);
	if (bar != 0) {
		uint32_t bhi = io_rd(bar, 0x28);
		say("icepcie: MHI: REGLEN %08x VER %08x CFG %08x CHDBOFF %08x ERDBOFF %08x BHIOFF %08x BHIEOFF %08x CTRL %08x "
		    "STATUS %08x\n", io_rd(bar, 0x0), io_rd(bar, 0x8), io_rd(bar, 0x10), io_rd(bar, 0x18), io_rd(bar, 0x20), bhi,
		    io_rd(bar, 0x2c), io_rd(bar, 0x38), io_rd(bar, 0x48));
		if (bhi != 0 && bhi < 0x1f00 && !(bhi & 3)) {
			say("icepcie: BHI at +%x: version %u.%u EXECENV %08x STATUS %08x ERRCODE %08x SERIALNU %08x MSMHWID %08x\n",
			    bhi, io_rd(bar, bhi + 0x4), io_rd(bar, bhi + 0x0), io_rd(bar, bhi + 0x28), io_rd(bar, bhi + 0x2c),
			    io_rd(bar, bhi + 0x30), io_rd(bar, bhi + 0x40), io_rd(bar, bhi + 0x4c));
		} else {
			say("icepcie: BHI offset %08x not plausible: not read\n", bhi);
		}
	}
	if (icepcie >= 4) {
		e2_dbi = dbi;           /* 23e2g: the root port's COMMAND (bus master) and status for 23e2's BHI */
		pcie_e2a(cfg, bar);     /* bus mastering off, except inside 23e2's BHI load (icepcie=5) */
	}
	if (icepcie_lx) {
		return;  /* (B) route: leave the iATU + config space in place for the Linux ath12k driver */
	}
	IOSleep(500);
	/* undo, in reverse */
	CW(cfg, "ep cfg", 0x04, (io_rd(cfg, 0x04) & 0xffff0000u) | cmd);
	CW(atu, "atu", 0x204, 0);
	CW(dbi, "rp dbi", 0x04, rp_cmd);
	CW(dbi, "rp dbi", 0x20, rp_win);
	if ((size & 6) == 4) {
		CW(cfg, "ep cfg", 0x14, bar1);
	}
	CW(cfg, "ep cfg", 0x10, bar0);
	say("icepcie: 23e1 done, put back (ep command %04x bar0 %08x)\n", io_rd(cfg, 0x04) & 0xffff, io_rd(cfg, 0x10));
#undef CW
}

/*
 * 23e2n, icepcie_sid=1: the controller's BDF -> SMMU stream-ID table as Linux's qcom_pcie_config_sid_1_9_0 programs it
 * (kaanapali = cfg_1_9_0) - we never did. PARF_BDF_TO_SID_CFG 0x2c00 bit 0 BYPASS cleared, the 256-entry hash table
 * PARF_BDF_TO_SID_TABLE_N 0x2000 zeroed, then one entry per DT iommu-map line (RID 0 -> 0x1400, RID 0x100 -> 0x1401,
 * SID base 0x1400): at index crc8(poly 0x07, MSB first, over the big-endian RID) the value RID << 16 | (SID - base)
 * << 8 | next 0. Same kind of write as 23d2's PARF writes; table and CFG put back as found at 23d2's undo. Every run of
 * this kernel logs the CFG and the non-zero entries as found (read only).
 */
static uint32_t e2n_tbl0[256], e2n_cfg0;
static bool e2n_done;

static uint8_t
e2n_crc8(uint16_t rid)
{
	uint8_t p[2] = { (uint8_t)(rid >> 8), (uint8_t)rid }, c = 0;

	for (int i = 0; i < 2; i++) {
		c ^= p[i];
		for (int k = 0; k < 8; k++) {
			c = (c & 0x80) ? (uint8_t)((c << 1) ^ 0x07) : (uint8_t)(c << 1);
		}
	}
	return c;
}

static void
e2n_sid(vm_offset_t p2, bool on)
{
	static const uint16_t rid[2] = { 0x0000, 0x0100 };
	static const uint16_t sid[2] = { 0x1400, 0x1401 };
	int used = 0;

	if (!on) {
		if (!e2n_done) {
			return;
		}
		for (int i = 0; i < 256; i++) {
			*(volatile uint32_t *)(p2 + 4 * i) = e2n_tbl0[i];
		}
		*(volatile uint32_t *)(p2 + 0xc00) = e2n_cfg0;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: 23e2n BDF_TO_SID put back: CFG %08x (found %08x), table as found\n", io_rd(p2, 0xc00), e2n_cfg0);
		e2n_done = false;
		return;
	}
	e2n_cfg0 = io_rd(p2, 0xc00);
	for (int i = 0; i < 256; i++) {
		e2n_tbl0[i] = io_rd(p2, 4 * i);
		if (e2n_tbl0[i] != 0 && used++ < 8) {
			say("icepcie: 23e2n BDF_TO_SID as found [%d] = %08x\n", i, e2n_tbl0[i]);
		}
	}
	say("icepcie: 23e2n BDF_TO_SID_CFG as found %08x (bypass %u), %d non-zero table entries\n", e2n_cfg0, e2n_cfg0 & 1, used);
	*(volatile uint32_t *)(p2 + 0xc00) = e2n_cfg0 & ~1u;
	for (int i = 0; i < 256; i++) {
		*(volatile uint32_t *)(p2 + 4 * i) = 0;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int j = 0; j < 2; j++) {
		uint8_t h = e2n_crc8(rid[j]);
		uint32_t v = io_rd(p2, 4 * h);
		while (v != 0) {
			uint8_t cur = h++;
			if (!(v & 0xff)) {
				*(volatile uint32_t *)(p2 + 4 * cur) = v | h;
			}
			v = io_rd(p2, 4 * h);
		}
		*(volatile uint32_t *)(p2 + 4 * h) = (uint32_t)rid[j] << 16 | (uint32_t)(sid[j] - sid[0]) << 8;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: 23e2n BDF_TO_SID RID %04x -> SID %04x: entry [%u] = %08x\n", rid[j], sid[j], h, io_rd(p2, 4 * h));
	}
	say("icepcie: 23e2n BDF_TO_SID_CFG <- %08x (bypass off; read back %08x)\n", e2n_cfg0 & ~1u, io_rd(p2, 0xc00));
	e2n_done = true;
}

static void
pcie_d2(vm_offset_t gcc)
{
	vm_offset_t parf = ml_io_map_unmappable(0x01c00000u, 0x3000, VM_WIMG_IO);  /* DT parf size 0x3000 */
	vm_offset_t phy = ml_io_map_unmappable(0x01c06000u, 0x2000, VM_WIMG_IO);
	vm_offset_t dbi = ml_io_map_unmappable(0x40000000u, 0x2000, VM_WIMG_IO);   /* DBI 0x40000000 + ATU 0x40001000 */
	vm_offset_t p102 = ml_io_map_unmappable(TLMM_PA + 0x1000u * 102, PAGE_SIZE, VM_WIMG_IO);
	vm_offset_t cfg = 0;
	static const uint32_t blk[5][2] = { { 0x1000, 0x1000 }, { 0x0000, 0x0800 }, { 0x0200, 0x0a00 }, { 0x1400, 0x1400 },
		                            { 0x1800, 0x1800 } };
	uint32_t ctl102, io102, rcg_cfg, pd0, mux0, v, link = 0, ltssm = 0, x1cap = 0, x1_710 = 0, x1_80c = 0, x1_lnkcap = 0;
	bool phy_ok = false, rcg_ok = false, x1done = false;
	int i, x1 = 0;

#define WR(base, name, o, val) do { *(volatile uint32_t *)((base) + (o)) = (val); __asm__ volatile ("dsb sy" ::: "memory"); \
	say("icepcie: %s +%04x <- %08x (read back %08x)\n", name, (uint32_t)(o), (uint32_t)(val), io_rd(base, o)); } while (0)
	if (parf == 0 || phy == 0 || dbi == 0 || p102 == 0) {
		say("icepcie: 23d2: PARF / PHY / DBI / TLMM not mapped: refused\n");
		return;
	}
	ctl102 = io_rd(p102, 0);
	io102 = io_rd(p102, 4);
	rcg_cfg = GCC_RD(0x6b07c);
	mux0 = GCC_RD(0x6b090);
	pd0 = io_rd(phy, 0x1440);
	say("icepcie: 23d2 as found: gpio102 ctl %08x io %08x, rchng cmd %08x cfg %08x, pipe mux %08x, phy pwrdn %08x "
	    "status %08x, parf ltssm %08x\n", ctl102, io102, GCC_RD(0x6b078), rcg_cfg, mux0, pd0, io_rd(phy, 0x1414),
	    io_rd(parf, 0x1b0));
	/* a. PERST# asserted */
	WR(p102, "gpio102 io", 4, io102 & ~2u);
	WR(p102, "gpio102 ctl", 0, (ctl102 & ~(0xfu << 2)) | (1u << 9));
	/* b. rchng 100 MHz */
	GCC_WR(0x6b07c, (rcg_cfg & ~0x7ffu) | 0x605u);
	GCC_WR(0x6b078, GCC_RD(0x6b078) | 1u);
	for (i = 0; i < 100 && (GCC_RD(0x6b078) & 1u); i++) {
		delay(100);
	}
	rcg_ok = !(GCC_RD(0x6b078) & 1u);
	say("icepcie: rchng update %s (cmd %08x)\n", rcg_ok ? "done" : "NOT DONE in 10 ms", GCC_RD(0x6b078));
	if (!rcg_ok) {
		goto undo;
	}
	/* c. PHY resets */
	GCC_WR(0x6c01c, 1);
	GCC_WR(0x6c028, 1);
	delay(1000);
	GCC_WR(0x6c01c, 0);
	/* d. controller reset and PARF */
	GCC_WR(0x6b000, 1);
	delay(1000);
	GCC_WR(0x6b000, 0);
	delay(1000);
	WR(parf, "parf", 0x1000, 4);
	WR(parf, "parf", 0x40, io_rd(parf, 0x40) & ~1u);
	WR(parf, "parf", 0x350, 0x40000000u);
	WR(parf, "parf", 0x354, 0);
	WR(parf, "parf", 0x634, 0x40001000u);
	WR(parf, "parf", 0x638, 0);
	WR(parf, "parf", 0x358, 0);
	WR(parf, "parf", 0x35c, 0x80000000u);
	WR(parf, "parf", 0x0, io_rd(parf, 0x0) & ~(1u << 29));
	WR(parf, "parf", 0x174, io_rd(parf, 0x174) | (1u << 4));
	WR(parf, "parf", 0x20, io_rd(parf, 0x20) & ~(1u << 5));
	WR(parf, "parf", 0x1a8, io_rd(parf, 0x1a8) | (1u << 31));
	/*
	 * (23e2n / 23e2n1 touched PARF_BDF_TO_SID HERE - before the PHY was powered and its pipe clock ran; six runs hung the
	 * SoC. Linux (qcom_pcie_host_init: after phy_power_on + post_init) and dada (after link-up) touch it only with the
	 * PHY up. 23e2q does it the dada way, after link-up: see below.)
	 */
	/* e. the PHY */
	WR(phy, "phy", 0x1440, io_rd(phy, 0x1440) | 3u);
	for (unsigned t = 0; t < sizeof(pcie0_phy_tbl) / sizeof(pcie0_phy_tbl[0]); t++) {
		unsigned b = pcie0_phy_tbl[t].block, lanes = (b == QB_TX || b == QB_RX) ? 2 : 1;
		for (unsigned l = 0; l < lanes; l++) {
			if (pcie0_phy_tbl[t].lane != 0 && pcie0_phy_tbl[t].lane != l + 1) {
				continue;
			}
			WR(phy, "phy tbl", blk[b][l] + pcie0_phy_tbl[t].off, pcie0_phy_tbl[t].val);
		}
	}
	GCC_WR(0x6b090, 0);
	GCC_WR(0x52008, GCC_RD(0x52008) | (1u << 4));
	GCC_WR(0x6c028, 0);
	WR(phy, "phy", 0x1400, io_rd(phy, 0x1400) & ~1u);
	WR(phy, "phy", 0x1444, io_rd(phy, 0x1444) | 3u);
	delay(1000);
	for (i = 0; i < 100 && (io_rd(phy, 0x1414) & 0x80u); i++) {
		delay(100);
	}
	phy_ok = !(io_rd(phy, 0x1414) & 0x80u);
	say("icepcie: PHY %s (pcs status1 %08x, pipe cbcr %08x)\n", phy_ok ? "READY" : "NOT ready in 10 ms",
	    io_rd(phy, 0x1414), GCC_RD(0x6b064));
	if (!phy_ok) {
		goto undo;
	}
	/* f. bus numbers */
	WR(dbi, "dbi", 0x18, 0x00ff0100u);
	/*
	 * 23e2m: gpio103 = PCIe0 CLKREQ# (DT pinctrl default "pcie0_clk_req_n"): read only, logged with its function.
	 * icepcie_x1=1 (NEW KIND of write, owner's yes first): cap the root port to x1 before the LTSSM starts, as Linux's
	 * dw_pcie_link_set_max_link_width() would for num-lanes 1: PORT_LINK_CONTROL 0x710 LINK_CAPABLE (21:16) = 1,
	 * GEN2_CTRL 0x80c NUM_OF_LANES (12:8) = 1, LnkCap MLW (9:4) = 1 under MISC_CONTROL_1 0x8bc DBI_RO_WR_EN (bit 0).
	 * Linux on this tablet trains 8 GT/s x1; ours trained x2 with LnkSta LBMS (bit 15) set. All three put back at the
	 * undo.
	 */
	x1cap = io_rd(dbi, 0x34) & 0xfc;
	for (int n = 0; x1cap != 0 && n < 16 && (io_rd(dbi, x1cap) & 0xff) != 0x10; n++) {
		x1cap = (io_rd(dbi, x1cap) >> 8) & 0xfc;
	}
	{
		vm_offset_t p103 = ml_io_map_unmappable(TLMM_PA + 0x1000u * 103, PAGE_SIZE, VM_WIMG_IO);
		if (p103 != 0) {
			say("icepcie: 23e2m gpio103 (CLKREQ#) ctl %08x (function %u, oe %u, pull %u, drive %u) io %08x (in %u)\n",
			    io_rd(p103, 0), (io_rd(p103, 0) >> 2) & 0xf, (io_rd(p103, 0) >> 9) & 1, io_rd(p103, 0) & 3,
			    (io_rd(p103, 0) >> 6) & 7, io_rd(p103, 4), io_rd(p103, 4) & 1);
		}
	}
	x1_710 = io_rd(dbi, 0x710);
	x1_80c = io_rd(dbi, 0x80c);
	x1_lnkcap = x1cap ? io_rd(dbi, x1cap + 0xc) : 0;
	say("icepcie: 23e2m root port as found: PORT_LINK_CONTROL %08x (link capable %#x) GEN2_CTRL %08x (lanes %u) LnkCap %08x "
	    "(max width x%u, speed %u)\n", x1_710, (x1_710 >> 16) & 0x3f, x1_80c, (x1_80c >> 8) & 0x1f, x1_lnkcap,
	    (x1_lnkcap >> 4) & 0x3f, x1_lnkcap & 0xf);
	PE_parse_boot_argn("icepcie_x1", &x1, sizeof(x1));
	if (x1 && x1cap != 0) {
		WR(dbi, "dbi MISC_CONTROL_1 (DBI_RO_WR_EN on)", 0x8bc, io_rd(dbi, 0x8bc) | 1u);
		WR(dbi, "dbi LnkCap (MLW x1)", x1cap + 0xc, (x1_lnkcap & ~(0x3fu << 4)) | (1u << 4));
		WR(dbi, "dbi MISC_CONTROL_1 (DBI_RO_WR_EN off)", 0x8bc, io_rd(dbi, 0x8bc) & ~1u);
		WR(dbi, "dbi PORT_LINK_CONTROL (link capable x1)", 0x710, (x1_710 & ~(0x3fu << 16)) | (1u << 16));
		WR(dbi, "dbi GEN2_CTRL (lanes 1)", 0x80c, (x1_80c & ~(0x1fu << 8)) | (1u << 8));
		x1done = true;
	} else if (x1) {
		say("icepcie: 23e2m icepcie_x1: no express capability found: not capped\n");
	}
	if (!x1 && hakios_iceland_omni(0x400)) {
		/*
		 * 46cn4b G7 (owner's yes 7 Nov): x1 as Peach forces it (pandora_wifi.c:432-433, before its link training):
		 * DBI 0x714 |= bit 5, then GEN2_CTRL 0x80c NUM_OF_LANES (12:8) = 1. Fedora trains x1 on this tablet. The link
		 * wait below is 1 s (as with icepcie_x1); LnkSta logged by the "link UP" line. Under icepcie_lx kept (no undo).
		 */
		say("icepcie: 46cn4b G7 before: dbi +714 %08x +80c %08x\n", io_rd(dbi, 0x714), io_rd(dbi, 0x80c));
		WR(dbi, "dbi +714 (46cn4b G7: bit 5, as Peach)", 0x714, io_rd(dbi, 0x714) | (1u << 5));
		WR(dbi, "dbi GEN2_CTRL (46cn4b G7: lanes 1, as Peach)", 0x80c, (io_rd(dbi, 0x80c) & ~(0x1fu << 8)) | (1u << 8));
		x1done = true;
	}
	/* g. PERST# released after 100 ms, LTSSM on */
	IOSleep(100);
	WR(p102, "gpio102 io", 4, io_rd(p102, 4) | 2u);
	WR(parf, "parf", 0x1b0, io_rd(parf, 0x1b0) | (1u << 8));
	/* h. link up? */
	{
		uint32_t cap = io_rd(dbi, 0x34) & 0xfc;
		for (int n = 0; cap != 0 && n < 16 && (io_rd(dbi, cap) & 0xff) != 0x10; n++) {
			cap = (io_rd(dbi, cap) >> 8) & 0xfc;
		}
		/* 23e2m (x1 cap) did not come up in 100 ms (LTSSM 0x4, Polling.Configuration): 1 s with the cap */
		for (i = 0; i < (x1done ? 1000 : 100); i++) {
			link = cap ? io_rd(dbi, cap + 0x10) >> 16 : 0;
			ltssm = io_rd(parf, 0x1b0) & 0x3f;
			if (link & (1u << 13)) {
				break;
			}
			delay(1000);
		}
		say("icepcie: link %s after %d ms: lnksta %04x (speed %u, width x%u), ltssm state %#x, express cap at %#x\n",
		    (link & (1u << 13)) ? "UP" : "NOT up", i, link, link & 0xf, (link >> 4) & 0x3f, ltssm, cap);
	}
	if (link & (1u << 13)) {
		int sidarg = 0;
		PE_parse_boot_argn("icepcie_sid", &sidarg, sizeof(sidarg));
		if (sidarg > 0) {
			/*
			 * 23e2q: the BDF -> SID table the dada way (hakios-arm64e-dada hakios_dada_wifi.c link_up, same chip
			 * 17cb:110e, same PCIe0 addresses; APSL, approach): right after the link is UP, before the iATU - the PHY
			 * powered and its pipe clock running -, through the PARF mapping itself (0x3000: PARF + 0x2000 / + 0x2c00).
			 * dada: "left in its default bypass the controller tags the chip's DMA with a stream nobody let through".
			 * Values as Linux qcom_pcie_config_sid_1_9_0. Put back before the LTSSM goes off at the undo.
			 */
			say("icepcie: 23e2q BDF_TO_SID after link-up (PHY up): CFG %08x\n", io_rd(parf, 0x2c00));
			e2n_sid(parf + 0x2000, true);
		}
		vm_offset_t atu = dbi + 0x1000;
		WR(atu, "atu", 0x08, 0x40100000u);
		WR(atu, "atu", 0x0c, 0);
		WR(atu, "atu", 0x10, 0x401fffffu);
		WR(atu, "atu", 0x14, 0x01000000u);
		WR(atu, "atu", 0x18, 0);
		WR(atu, "atu", 0x00, 4);
		WR(atu, "atu", 0x04, 1u << 31);
		cfg = ml_io_map_unmappable(0x40100000u, PAGE_SIZE, VM_WIMG_IO);
		if (cfg != 0) {
			v = io_rd(cfg, 0);
			say("icepcie: config space of bus 1 dev 0: %08x (vendor %04x device %04x)%s; class %08x\n", v, v & 0xffff,
			    v >> 16, v == 0x110e17cbu ? " = THE WCN7860 (17cb:110e)" : " (not 17cb:110e)", io_rd(cfg, 8));
			if (v == 0x110e17cbu) {
				/* 23e2m: both ends' link capability / status and AER (correctable included) right at link-up */
				e2_capdiag("endpoint at link-up", cfg);
				e2_capdiag("root port at link-up", dbi);
			}
			if (icepcie >= 3 && v == 0x110e17cbu) {
				pcie_e1(dbi, atu, cfg);
			} else if (icepcie >= 3) {
				say("icepcie: 23e1 REFUSED: bus 1 dev 0 is not 17cb:110e\n");
			}
		}
		if (icepcie_lx) {
			/* 46cn3y: 46cn3t's config reads went all-ones from here (44.507 s): the driver keeps its config access */
			say("icepcie: 46cn3y: config window kept (route B): iATU region 0 ctrl2 %08x not disabled\n",
			    io_rd(atu, 0x04));
		} else {
			IOSleep(1000);
			WR(atu, "atu", 0x04, 0);
		}
	}
	if (icepcie_lx) {
		return;  /* (B) route: leave the PCIe link up for the Linux ath12k driver */
	}
undo:
	say("icepcie: 23d2: undoing\n");
	if (e2n_done) {
		e2n_sid(parf + 0x2000, false);  /* 23e2q: before the LTSSM goes off, PHY still up */
	}
	WR(parf, "parf", 0x1b0, io_rd(parf, 0x1b0) & ~(1u << 8));
	if (x1done) {
		WR(dbi, "dbi GEN2_CTRL (as found)", 0x80c, x1_80c);
		WR(dbi, "dbi PORT_LINK_CONTROL (as found)", 0x710, x1_710);
		WR(dbi, "dbi MISC_CONTROL_1 (DBI_RO_WR_EN on)", 0x8bc, io_rd(dbi, 0x8bc) | 1u);
		WR(dbi, "dbi LnkCap (as found)", x1cap + 0xc, x1_lnkcap);
		WR(dbi, "dbi MISC_CONTROL_1 (DBI_RO_WR_EN off)", 0x8bc, io_rd(dbi, 0x8bc) & ~1u);
	}
	WR(p102, "gpio102 io", 4, io_rd(p102, 4) & ~2u);
	if (rcg_ok) {
		WR(phy, "phy", 0x1444, 0);
		WR(phy, "phy", 0x1400, io_rd(phy, 0x1400) | 1u);
		WR(phy, "phy", 0x1440, pd0);
		GCC_WR(0x6c028, 1);
		GCC_WR(0x6c01c, 1);
		delay(100);
		GCC_WR(0x6c01c, 0);
		GCC_WR(0x6c028, 0);
		GCC_WR(0x6b090, mux0);
	}
	GCC_WR(0x6b07c, rcg_cfg);
	GCC_WR(0x6b078, GCC_RD(0x6b078) | 1u);
	WR(p102, "gpio102 ctl", 0, ctl102);
	WR(p102, "gpio102 io", 4, io102);
	say("icepcie: 23d2 %s; put back: gpio102 %08x/%08x, pipe mux %08x, rchng cfg %08x\n",
	    (link & (1u << 13)) ? "PASS (link up)" : phy_ok ? "PHY ready, link NOT up" : "FAILED / refused", io_rd(p102, 0),
	    io_rd(p102, 4), GCC_RD(0x6b090), GCC_RD(0x6b07c));
#undef WR
}

static void
pcie_d1(void)
{
	static const struct {
		const char *name;
		uint32_t off;
	} cbcr[] = {
		{ "slv_axi", 0x6b020 }, { "mstr_axi", 0x6b030 }, { "cfg_ahb", 0x6b040 }, { "aux", 0x6b044 }, { "slv_q2a", 0x6b01c },
		{ "cnoc_sf_axi", 0x10058 }, { "aggre_noc_axi", 0x10068 }, { "ddrss_sf_qtb", 0x1007c }, { "phy_rchng", 0x6b074 },
		{ "phy_aux", 0x6b054 }, { "pipe (not voted)", 0x6b064 },
	};
	vm_offset_t gcc = ml_io_map_unmappable(GCC_PA, 0x70000, VM_WIMG_IO);
	vm_offset_t tcsr = ml_io_map_unmappable(0x01fc0000u + 0x15000u, PAGE_SIZE, VM_WIMG_IO);
	uint32_t g0, g1, v0, v8, v18, t0;
	int release = 0;
	bool ok = true;

	PE_parse_boot_argn("icepcie_release", &release, sizeof(release));
	if (gcc == 0 || tcsr == 0) {
		say("icepcie: GCC / TCSR not mapped: refused\n");
		return;
	}
	g0 = GCC_RD(0x6b004);
	g1 = GCC_RD(0x6c000);
	v0 = GCC_RD(0x52000);
	v8 = GCC_RD(0x52008);
	v18 = GCC_RD(0x52018);
	t0 = *(volatile uint32_t *)(tcsr + 0x44);
	say("icepcie: as found: gdsc %08x / phy gdsc %08x, votes 52000 %08x 52008 %08x 52018 %08x, tcsr clkref %08x, "
	    "rcg aux %08x/%08x rchng %08x/%08x, pipe mux %08x\n", g0, g1, v0, v8, v18, t0, GCC_RD(0x6b094), GCC_RD(0x6b098),
	    GCC_RD(0x6b078), GCC_RD(0x6b07c), GCC_RD(0x6b090));
	if ((g0 >> 31) || (g1 >> 31)) {
		say("icepcie: a PCIe GDSC is already on (someone else's): REFUSED, nothing done\n");
		return;
	}
	int r1 = hakios_iceland_rpmh_vote("L3I_E0", 5, 880000, true);
	int r2 = r1 == 0 ? hakios_iceland_rpmh_vote("L1D_E0", 5, 1200000, true) : -9;
	say("icepcie: vote L3I_E0 mode 5 880000 uV -> %d, L1D_E0 mode 5 1200000 uV -> %d\n", r1, r2);
	if (r1 != 0 || r2 != 0) {
		if (r1 == 0) {
			say("icepcie: release L3I_E0 -> %d\n", hakios_iceland_rpmh_release("L3I_E0"));
		}
		say("icepcie: a PHY supply vote was not done: REFUSED\n");
		return;
	}
	ok = pcie_gdsc_on(gcc, 0x6b004) && pcie_gdsc_on(gcc, 0x6c000);
	if (ok) {
		*(volatile uint32_t *)(tcsr + 0x44) = t0 | 1u;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: tcsr +15044 <- %08x (read back %08x)\n", t0 | 1u, *(volatile uint32_t *)(tcsr + 0x44));
		GCC_WR(0x52008, v8 | 0x6fu);
		GCC_WR(0x52000, v0 | (1u << 12) | (1u << 19) | (1u << 22));
		GCC_WR(0x52018, v18 | (1u << 31));
		delay(1000);
		for (unsigned i = 0; i < sizeof(cbcr) / sizeof(cbcr[0]); i++) {
			uint32_t c = GCC_RD(cbcr[i].off);
			say("icepcie: cbcr %-16s +%05x = %08x (%s)\n", cbcr[i].name, cbcr[i].off, c, (c >> 31) ? "clock OFF" : "clock on");
		}
		if (!(GCC_RD(0x6b040) >> 31) && (GCC_RD(0x6c000) >> 31)) {
			vm_offset_t phy = ml_io_map_unmappable(0x01c06000u, 0x2000, VM_WIMG_IO);
			if (phy != 0) {
				say("icepcie: phy serdes +1000: %08x %08x %08x %08x; pcs +1400: %08x %08x %08x %08x %08x %08x %08x %08x\n",
				    io_rd(phy, 0x1000), io_rd(phy, 0x1004), io_rd(phy, 0x1008), io_rd(phy, 0x100c), io_rd(phy, 0x1400),
				    io_rd(phy, 0x1404), io_rd(phy, 0x1408), io_rd(phy, 0x140c), io_rd(phy, 0x1410), io_rd(phy, 0x1414),
				    io_rd(phy, 0x1418), io_rd(phy, 0x141c));
			}
		} else {
			say("icepcie: PHY not read (cfg_ahb not running or the PHY GDSC off)\n");
		}
		if (icepcie >= 2) {
			if (!(GCC_RD(0x6b040) >> 31) && !(GCC_RD(0x6b044) >> 31) && !(GCC_RD(0x6b054) >> 31) &&
			    !(GCC_RD(0x6b074) >> 31) && (GCC_RD(0x6c000) >> 31)) {
				pcie_d2(gcc);
			} else {
				say("icepcie: 23d2 REFUSED: 23d1's clocks / PHY GDSC not all on in this run\n");
			}
		}
		IOSleep(2000);
		say("icepcie: PCIe0 power and clocks HELD 2 s: undoing\n");
	} else {
		say("icepcie: a GDSC did not come on: undoing what was done\n");
	}
	if (icepcie_lx) {
		return;  /* (B) route: leave the PCIe0 power/clocks on for the Linux ath12k driver */
	}
	/* undo, in reverse */
	if (ok) {
		GCC_WR(0x52018, v18);
		GCC_WR(0x52000, v0);
		GCC_WR(0x52008, v8);
		*(volatile uint32_t *)(tcsr + 0x44) = t0;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icepcie: tcsr +15044 back <- %08x (read back %08x)\n", t0, *(volatile uint32_t *)(tcsr + 0x44));
	}
	GCC_WR(0x6c000, g1);
	GCC_WR(0x6b004, g0);
	IOSleep(10);
	say("icepcie: put back: gdsc %08x (found %08x), phy gdsc %08x (found %08x), votes %08x %08x %08x\n", GCC_RD(0x6b004), g0,
	    GCC_RD(0x6c000), g1, GCC_RD(0x52000), GCC_RD(0x52008), GCC_RD(0x52018));
	if (release) {
		say("icepcie: release L1D_E0 -> %d, L3I_E0 -> %d\n", hakios_iceland_rpmh_release("L1D_E0"),
		    hakios_iceland_rpmh_release("L3I_E0"));
	} else {
		say("icepcie: L3I_E0 / L1D_E0 stay voted (icepcie_release=1 releases them)\n");
	}
	say("icepcie: %s\n", ok ? "done (23d1 PASS if every CBCR above said clock on)" : "REFUSED / FAILED, all put back");
}

/* 23f2 (icespmi=3): bt-enable inside 23c2's power-up; resolved and written by the SPMI code further down */
static bool f2_ready;
static void f2_bt(void);
static bool hr_on;                      /* scan40 23bt3: the BT controller is resident (nothing of its power-up put back) */

/* 34ux2: one readback of a WCN buck through 34ux1's SPMI observer channel (reads only) */
static void
ux2_rb(const char *rail, int k, const char *when)
{
	const uint8_t *v = u1_p[k].v;

	if (!u1_read_p(k)) {
		say("icewifi: 34ux2 readback %s %s: no SPMI read (%s)\n", rail, when, u1_p[k].ok ? "the read was not done" :
		    "no observer channel for this buck");
		return;
	}
	say("icewifi: 34ux2 readback %s %s: STATUS1 %02x (VREG_OK %u) STATUS2-4 %02x %02x %02x RT_STS %02x VSET %u mV "
	    "(0x40 %02x 0x41 %02x) MODE 0x45 %02x EN_CTL 0x46 %02x (enabled %u)\n", rail, when, v[0], v[0] >> 7, v[1], v[2],
	    v[3], v[4], (uint32_t)v[6] << 8 | v[5], v[5], v[6], v[10], v[11], v[11] >> 7);
}

/*
 * 34ux2: the four WCN bucks, the wcn7860-pmu consumer's voltage request (none: 0) and the DT range of this tablet's
 * regulators (vreg_s1j_0p8, vreg_s2j_0p8, vreg_s7f_1p2, vreg_s8f_1p8); u1 = the buck's u1_p index
 */
#define UX2_N   4
static const struct {
	const char *name;
	int u1;
	uint32_t req_uv, min_uv, max_uv;
} ux2_r[UX2_N] = {
	{ "S1J_E1", 0, 0, 400000, 1000000 }, { "S2J_E1", 1, 0, 500000, 1100000 },
	{ "S7F_E0", 2, 0, 1224000, 1372000 }, { "S8F_E0", 3, 0, 1800000, 2000000 },
};
static bool ux2_voted[UX2_N];

/* 34ux2: the voltage votes released (VOLTAGE 0) in reverse, only when the enables' undo releases (icewifi_release=1) */
static void
ux2_release(int release, const char *why)
{
	bool any = false;

	for (int q = UX2_N - 1; q >= 0; q--) {
		any |= ux2_voted[q];
	}
	if (!any) {
		return;
	}
	if (!release) {
		say("icewifi: 34ux2 at %s: the voltage votes stay, as the enables (icewifi_release=1 releases them)\n", why);
		return;
	}
	for (int q = UX2_N - 1; q >= 0; q--) {
		if (ux2_voted[q]) {
			int r = hakios_iceland_rpmh_volt(ux2_r[q].name, 0);
			say("icewifi: 34ux2 release %s VOLTAGE -> %d (at %s)\n", ux2_r[q].name, r, why);
			ux2_voted[q] = false;
			ux2_rb(ux2_r[q].name, ux2_r[q].u1, "after the release");
		}
	}
}

/*
 * icewifi=2 (kit 23c2, CLASS C, after 23c: votes done, gpio16 high and read back, but gpio18 stayed 0): the rest of what
 * Linux's pwrseq-qcom-wcn turns on for a wcn7850-class chip before its enable pin (vregs vdd, vddio, vddio1p2, vddaon,
 * vdddig, vddrfa1p2, vddrfa1p8, then the clock, then wlan-enable, then 50 ms): ENABLE-ONLY votes (no MODE, no VOLTAGE
 * command: whatever voltage the rail already has stays) for S1J_E1 (vddaon), S2J_E1 (vdddig), S7F_E0 (vddrfa1p2),
 * S8F_E0 (vddrfa1p8), and the PMU's XO: rpmhcc RPMH_RF_CLK1 = "C1A_E0" (clk-rpmh.c kaanapali: VRM clock, ENABLE at +4 =
 * 1, exactly what an enable-only vote sends). These are never released (shared rails; cmd-db has addresses only, no
 * state, so whether the boot chain already votes them cannot be read: an enable vote adds, a release could take away).
 * gpio18 / gpio104 (PCIe WAKE#) sampled at +50 ms, +1 s, +10 s.
 */
static void
wifi_power(int level)
{
	static const struct {
		const char *name;
		int32_t mode;
		uint32_t uv;
		int level;          /* the icewifi level that votes it */
		int releasable;     /* 1: released on a refusal / with icewifi_release=1; 0: never */
	} rails[] = {
		{ "L2G_E0", 5, 1800000, 1, 1 }, { "L3G_E0", 5, 1200000, 1, 1 },
		{ "S1J_E1", -1, 0, 2, 0 }, { "S2J_E1", -1, 0, 2, 0 }, { "S7F_E0", -1, 0, 2, 0 }, { "S8F_E0", -1, 0, 2, 0 },
		{ "C1A_E0", -1, 0, 2, 0 },
	};
	vm_offset_t p104 = ml_io_map_unmappable(TLMM_PA + 0x1000u * 104, PAGE_SIZE, VM_WIMG_IO);
	vm_offset_t p16 = ml_io_map_unmappable(TLMM_PA + 0x1000u * 16, PAGE_SIZE, VM_WIMG_IO);
	vm_offset_t p18 = ml_io_map_unmappable(TLMM_PA + 0x1000u * 18, PAGE_SIZE, VM_WIMG_IO);
	int release = 0, voted = 0, hpm = 0, uvon = 0;
	uint32_t ctl0, io0;
	/*
	 * 34ux2 (scan45, icewifi_uv=1; owner's yes 1 Nov ~22:30: a NEW write class, VOLTAGE votes on the four shared WCN
	 * bucks). Linux / Fedora on this tablet (pwrseq-qcom-wcn + rpmh-regulator) and UniXNU's WifiProbe send each rail
	 * VOLTAGE, then MODE, then ENABLE. The value is the consumer's request clipped into the DT's
	 * [regulator-min-microvolt, regulator-max-microvolt]: the wcn7860-pmu consumers (vddcx = vreg_s1j_0p8, vdddig =
	 * vreg_s2j_0p8, vddrfa1p2 = vreg_s7f_1p2, vddrfa1p8 = vreg_s8f_1p8) request no voltage (0 / 0 mV in Fedora's
	 * regulator_summary), so the vote is the DT minimum - the voltage Fedora's regulator core votes for them (its
	 * regulator modes list: s1j 400000, s2j 500000, s7f 1224000, s8f 1800000 uV, mode fast, enabled). Never above max.
	 * Each vote is read back through 34ux1's SPMI observer path (the buck's STATUS1, VSET 0x40/0x41 in mV, MODE 0x45,
	 * EN_CTL 0x46), before and after. Released (VOLTAGE 0 = no request from the apps DRV) exactly when the enables'
	 * undo releases (icewifi_release=1, at gpio16's put-back or a refusal); never while the BT controller is resident.
	 * The table and the release: ux2_r / ux2_release above.
	 */

	PE_parse_boot_argn("icewifi_release", &release, sizeof(release));
	/*
	 * 23e2j, icewifi_hpm=1: the four shared bucks get the MODE vote Linux sends for them - the DT's
	 * regulator-initial-mode = RPMH_REGULATOR_MODE_HPM on vreg_s1j_0p8 / s2j_0p8 / s7f_1p2 / s8f_1p8 (pmh0104 /
	 * pmh0110 smps = pmic5_ftsmps530: HPM -> REGULATOR_MODE_FAST -> PMIC5_SMPS_MODE_PWM = 7); rpmh-regulator sends it
	 * at probe. Still no VOLTAGE vote (Linux's is the constraint minimum, a floor below what the rail has). A mode vote
	 * is the kind 23c already sends (L2G / L3G MODE 5); RPMh takes the highest mode over all voters, so it can only
	 * raise the rail's mode; never released (as the enable-only votes). UniXNU (SM8550 WCN7850): without the mode
	 * request rails stayed off and the link never trained.
	 */
	PE_parse_boot_argn("icewifi_hpm", &hpm, sizeof(hpm));
	PE_parse_boot_argn("icewifi_uv", &uvon, sizeof(uvon));
	if (uvon) {
		say("icewifi: 34ux2 icewifi_uv=%d: VOLTAGE, MODE, ENABLE on S1J_E1 / S2J_E1 / S7F_E0 / S8F_E0 (the request clipped "
		    "into the DT range), each read back over SPMI\n", uvon);
		u1_spmi();
	}
	if (p16 == 0 || p18 == 0) {
		say("icewifi: TLMM not mapped: refused\n");
		return;
	}
	ctl0 = io_rd(p16, 0);
	io0 = io_rd(p16, 4);
	if (hakios_iceland_omni(0x200)) {
		/*
		 * 46cn4b G6 (owner's yes 7 Nov): the MX ARC rail at Peach's level (pandora_wifi.c:292: "GCC's captured mx provider
		 * has init-voltage-level=384" = RPMH_REGULATOR_LEVEL_TURBO; same SoC). Verified here: lmx.lvl is in this
		 * tablet's cmd-db (the ADSP kit votes it). NOT done, unverifiable or not applicable on kaanapali: sheng's BCM SN7
		 * (SM8750; kaanapali's PCIe BCM is SN4 - kaanapali.c icc-rpmh qns_pcie_gemnoc - which harvest already votes at
		 * peak and keeps), Peach's CESTA / CRM PERF_OL writes (0x1d01000 / 0x1d05e00: not described by our device tree).
		 */
		say("icepcie: 46cn4b G6 lmx.lvl >= 384 -> %d (the level index sent, < 0 = not sent)\n",
		    hakios_iceland_rpmh_arc("lmx.lvl", 384));
	}
	if (hakios_iceland_omni(0x1000)) {
		/* 46cn4b G9 (owner's yes 7 Nov): L3K_E1 1200 mV, mode 7, enable, as Peach (pandora_wifi.c:220) / popsicle; our
		 * device tree has no consumer for it. Not fatal: a resource missing from cmd-db sends nothing. */
		say("icewifi: 46cn4b G9 L3K_E1 1200 mV mode 7 enable -> %d (0 done, -1 not in cmd-db, -2 not done)\n",
		    hakios_iceland_rpmh_vote_vme("L3K_E1", 1200, 7, 1));
	}
	say("icewifi: as found: gpio16 ctl %08x io %08x; gpio18 (sw_ctrl) ctl %08x io %08x\n", ctl0, io0, io_rd(p18, 0),
	    io_rd(p18, 4));
	if (((ctl0 >> 2) & 0xf) != 0 || (((ctl0 >> 9) & 1) && ((io0 >> 1) & 1))) {
		say("icewifi: gpio16 is not a plain GPIO left low (function %u, oe %u, out %u): REFUSED, nothing done\n",
		    (ctl0 >> 2) & 0xf, (ctl0 >> 9) & 1, (io0 >> 1) & 1);
		return;
	}
	for (unsigned i = 0; i < sizeof(rails) / sizeof(rails[0]); i++) {
		if (rails[i].level > level) {
			continue;
		}
		int32_t mode = rails[i].mode;
		if (hpm && mode < 0 && rails[i].name[0] == 'S') {
			mode = 7;               /* 23e2j: PMIC5_SMPS_MODE_PWM = Linux's HPM */
		}
		int u = -1, r;
		for (int q = 0; uvon && q < UX2_N; q++) {
			if (strcmp(ux2_r[q].name, rails[i].name) == 0) {
				u = q;
			}
		}
		if (u >= 0) {
			/* 34ux2: the request clipped into [min, max], in whole mV (the VRM's unit), never above max */
			uint32_t v = ux2_r[u].req_uv < ux2_r[u].min_uv ? ux2_r[u].min_uv : ux2_r[u].req_uv;
			v = v > ux2_r[u].max_uv ? ux2_r[u].max_uv : v;
			uint32_t mv = v / 1000;
			if (mv * 1000 < ux2_r[u].min_uv) {
				mv++;
			}
			if (mv == 0 || mv * 1000 > ux2_r[u].max_uv) {
				say("icewifi: 34ux2 %s: %u mV is outside the DT range: REFUSED, gpio16 not touched\n", rails[i].name, mv);
				r = -3;
			} else {
				ux2_rb(rails[i].name, ux2_r[u].u1, "before");
				say("icewifi: 34ux2 vote %s: VOLTAGE %u mV (request %u uV, DT min %u max %u uV), MODE %d, ENABLE 1\n",
				    rails[i].name, mv, ux2_r[u].req_uv, ux2_r[u].min_uv, ux2_r[u].max_uv, mode);
				r = hakios_iceland_rpmh_vote_vme(rails[i].name, mv, mode, 1);
				ux2_voted[u] = r == 0 || r == -2;       /* -2: a command may have landed; released as a done one */
				IOSleep(1);
				ux2_rb(rails[i].name, ux2_r[u].u1, "after the vote");
			}
		} else {
			r = hakios_iceland_rpmh_vote(rails[i].name, mode, rails[i].uv, true);
		}
		say("icewifi: vote %s %s%d %u uV enable -> %d%s%s\n", rails[i].name, mode < 0 ? "(enable only) mode " : "mode ",
		    mode, rails[i].uv, r, mode != rails[i].mode ? " (23e2j icewifi_hpm=1: HPM/PWM as Linux)" : "",
		    u >= 0 ? " (34ux2: voltage first)" : "");
		if (r != 0) {
			for (int j = (int)i - 1; j >= 0; j--) {
				if (rails[j].releasable && rails[j].level <= level) {
					say("icewifi: release %s -> %d\n", rails[j].name, hakios_iceland_rpmh_release(rails[j].name));
				}
			}
			ux2_release(release, "a refusal");
			say("icewifi: a vote was not done: REFUSED, gpio16 not touched (enable-only votes stay)\n");
			return;
		}
		voted = (int)i + 1;
	}
	IOSleep(20);
	*(volatile uint32_t *)(p16 + 4) = io0 | 2u;                 /* output value 1 */
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(p16 + 0) = (ctl0 & ~(0xfu << 2)) | (1u << 9);   /* function 0, output enabled */
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icewifi: gpio16 high: wrote io %08x ctl %08x, read back ctl %08x io %08x\n", io0 | 2u,
	    (ctl0 & ~(0xfu << 2)) | (1u << 9), io_rd(p16, 0), io_rd(p16, 4));
	IOSleep(50);
	say("icewifi: +50 ms: gpio18 (sw_ctrl) io %08x (in %u), gpio104 (wake) io %08x\n", io_rd(p18, 4), io_rd(p18, 4) & 1,
	    p104 ? io_rd(p104, 4) : 0);
	hw_probe();
	if (f2_ready) {
		if ((io_rd(p18, 4) & 1) && level >= 2) {
			f2_bt();
		} else {
			say("icespmi: 23f2 REFUSED: 23c2's power-up did not hold (icewifi=%d, gpio18 io %08x): bt-enable not touched\n",
			    level, io_rd(p18, 4));
		}
	}
	if (icepcie) {
		if ((io_rd(p18, 4) & 1) && level >= 2) {
			say("icepcie: 23c2 held (gpio18 sw_ctrl 1, all votes done): PCIe0 power and clocks (23d1)\n");
			pcie_d1();
		} else {
			say("icepcie: REFUSED: 23c2's power-up did not hold in this run (icewifi=%d, gpio18 io %08x)\n", level,
			    io_rd(p18, 4));
		}
	}
	IOSleep(950);
	say("icewifi: +1 s: gpio18 io %08x (in %u), gpio104 io %08x\n", io_rd(p18, 4), io_rd(p18, 4) & 1, p104 ? io_rd(p104, 4) : 0);
	IOSleep(9 * 1000);
	say("icewifi: +10 s: gpio16 io %08x, gpio18 io %08x (in %u), gpio104 io %08x\n", io_rd(p16, 4), io_rd(p18, 4),
	    io_rd(p18, 4) & 1, p104 ? io_rd(p104, 4) : 0);
	if (icepcie_lx && iceland_ath12k_bar != 0) {
		/* 46cn3y: the Linux driver owns the powered chip: gpio16 and every vote stay, as for a resident BT controller */
		say("icepcie: 46cn3y harvest after handoff: gpio16 (WLAN_EN) stays high (io %08x) and the votes stay - the Linux "
		    "ath12k driver owns the chip (route B; was put back low here before scan236)\n", io_rd(p16, 4));
		return;
	}
	if (hr_on) {
		/* scan40 (23bt3): the BT controller is resident on this power-up - gpio16 and every vote stay */
		say("icewifi: gpio16 stays high and the votes stay: the BT controller is resident (23bt3)%s\n",
		    ux2_voted[0] || ux2_voted[1] || ux2_voted[2] || ux2_voted[3] ? " - 34ux2's voltage votes too" : "");
		return;
	}
	/* undo, in reverse */
	*(volatile uint32_t *)(p16 + 4) = io0 & ~2u;
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(p16 + 0) = ctl0;
	*(volatile uint32_t *)(p16 + 4) = io0;
	__asm__ volatile ("dsb sy" ::: "memory");
	IOSleep(10);
	say("icewifi: gpio16 put back: ctl %08x io %08x (as found %08x %08x); gpio18 io %08x\n", io_rd(p16, 0), io_rd(p16, 4),
	    ctl0, io0, io_rd(p18, 4));
	for (int q = 0; q < UX2_N; q++) {
		if (ux2_voted[q]) {
			ux2_rb(ux2_r[q].name, ux2_r[q].u1, "at the undo");
		}
	}
	ux2_release(release, "the undo (gpio16 put back)");
	if (release) {
		for (int j = voted - 1; j >= 0; j--) {
			if (rails[j].releasable && rails[j].level <= level) {
				say("icewifi: release %s -> %d\n", rails[j].name, hakios_iceland_rpmh_release(rails[j].name));
			}
		}
	} else {
		say("icewifi: the votes stay (icewifi_release=1 releases L2G_E0 / L3G_E0; the enable-only ones never)\n");
	}
	say("icewifi: done\n");
}

/*
 * ---- icedsi=1 (kit 26a, class B: reads only) - the two DSI hosts (DT dsi@9ac0000, dsi@9ac3000, "qcom,kaanapali-dsi-ctrl")
 * as the bootloader left them, the prerequisite of a screen off/on kit (25d). DSI 6G: the registers sit 4 bytes up
 * (Linux msm dsi_host DSI_6G_REG_SHIFT): HW_VERSION +0x0, CTRL +0x4, STATUS0 +0x8, VID_CFG0 +0x10, CMD_CFG0 +0x40,
 * TRIG_CTRL +0x84, LANE_STATUS +0xa8, LANE_CTRL +0xac, INTR_CTRL +0x110, CLK_CTRL +0x11c, CLK_STATUS +0x120. Read only
 * while the display controller is on (it scans out the boot framebuffer: 18i's icedpu showed its frame counters
 * running), at 20 s and 60 s.
 */
static void
dsi_probe(const char *when)
{
	static const uint32_t base[2] = { 0x09ac0000u, 0x09ac3000u };

	for (int n = 0; n < 2; n++) {
		vm_offset_t d = ml_io_map_unmappable(base[n], PAGE_SIZE, VM_WIMG_IO);
		if (d == 0) {
			continue;
		}
		say("icedsi: %s: dsi%d %#x: version %08x ctrl %08x status0 %08x vid_cfg0 %08x cmd_cfg0 %08x trig %08x lane_status "
		    "%08x lane_ctrl %08x intr %08x clk_ctrl %08x clk_status %08x\n", when, n, base[n], io_rd(d, 0x0), io_rd(d, 0x4),
		    io_rd(d, 0x8), io_rd(d, 0x10), io_rd(d, 0x40), io_rd(d, 0x84), io_rd(d, 0xa8), io_rd(d, 0xac), io_rd(d, 0x110),
		    io_rd(d, 0x11c), io_rd(d, 0x120));
	}
}

/*
 * ---- icespmi=1 (kit 23f1, class B: reads only) - where the WCN7860's bt-enable is: PMIC GPIO 5 of pmh0104 (DT
 * pmic@9 -> gpio@8800, phandle 0xfe; GPIO n at peripheral 0x8800 + (n - 1) * 0x100: GPIO 5 = 0x8c00, PPID 0x98c) on
 * the SPMI arbiter "qcom,kaanapali-spmi-pmic-arb" (glymur-class, v8): core 0xc400000 (VERSION +0), chnl_map 0xc403000
 * (one word per APID, Linux spmi-pmic-arb.c apid_map_offset_v8 = 4 * n), bus 0 chnl_owner 0xc42a000 (owner EE in bits
 * 2:0 per APID). Logged: the version, every map entry naming SID 9 (both encodings: bits 11:0 and 19:8), the APID of
 * PPID 0x98c and its owner. Nothing written.
 * icespmi=2 (23f1b, CLASS C-light: one write per read to the arbiter's OWN observer command register, an SPMI read on
 * the bus, never a PMIC write): the GPIO's SUBTYPE 0x8c04/05, STATUS1 0x8c08, MODE_CTL 0x8c40, DIG_VIN 0x8c41,
 * DIG_PULL 0x8c42, DIG_OUT_SRC 0x8c44, DIG_OUT 0x8c45, EN_CTL 0x8c46 through observer channel apid (obsrvr 0xc4c0000
 * + 0x40000 * EE 0 + 0x20 * apid): CMD +0x0 = 1 << 27 (EXT_READL) | (addr & 0xff) << 4 | (bytes - 1), STATUS +0x8 bit 0
 * polled, RDATA0 / 1 +0x18 / +0x1c.
 */
/*
 * ---- icespmi=3 (kit 23f2, CLASS C: the first PMIC write - WCN7860 bt-enable = pmh0104 GPIO 5 high) -----------------
 * Resolution (reads, at the thread's start), as Linux spmi-pmic-arb.c v8 for the bus the PMIC sits on (pmic@9 is under
 * spmi@c437000 = bus 1): bus 1's APID range = [FEATURES(core + 0x4) & 0x1fff, + FEATURES(core + 0x8) & 0x1fff)
 * (_pmic_arb_init_apid_v7 with PMIC_ARB_FEATURES_V8_PERIPH_MASK); every APID there whose chnl_map word (bits 12:0)
 * names PPID 0x98c is logged with its owner from bus 1's chnl_owner table (0xc43b000 + 4 * (apid - base), bits 2:0 =
 * EE, pmic_arb_apid_owner_v8); the APID chosen as _pmic_arb_read_apid_map does (the first mapping, overridden by one
 * owned by EE 0). REFUSED unless that APID's owner is EE 0 (the apps; DT qcom,ee = <0>) - Linux would refuse the
 * write too (pmic_arb_offset_v8: "disallowed SPMI write"). Write channel = chnls 0xc900000 + 0x200 * apid (global
 * APID: 0x200 * 8192 = the DT's 0x400000; APID 2234 = +0x117400), observer = obsrvr 0xc4c0000 + 0x40000 * 0 + 0x20 *
 * apid. Write = WDATA0 (+0x10) = byte, CMD (+0x0) = EXT_WRITEL (opcode 0) | (addr & 0xff) << 4 | 0 (one byte,
 * fmt_cmd_v2), STATUS (+0x8) polled for 1 ms: 1 = done (bits 1/2/3 = failed / denied / dropped); every write read back
 * through the observer.
 * The write (f2_bt), only inside 23c2's power-up (icewifi=2: votes done, gpio16 high, gpio18 sw_ctrl read 1 - never a
 * driven pin into an unpowered chip): REFUSED unless SUBTYPE 0x12 (GPIO_LV_VIN2: the LV/MV register layout), EN_CTL
 * 0x80 and MODE_CTL 0 (an input: nobody drives it). Then the DT's bt_default state (pinctrl-spmi-gpio
 * pmic_gpio_config_set order, lv_mv): DIG_VIN_CTL 0x8c41 = 1 (power-source 1), DIG_PULL_CTL 0x8c42 = 5 (bias-disable),
 * MODE_CTL 0x8c40 = 1 (digital output, output-low), 10 ms, then bt-enable as pwrseq-qcom-wcn's gpiod_set_value:
 * LV_MV_DIG_OUT_SOURCE_CTL 0x8c44 = 0x80 (OUTPUT_INVERT = output high, source 0). Held 3 s: RT_STS 0x8c10 / STATUS1
 * 0x8c08 and the BT UART's pads (uart18 = qup3_se5: gpio24 CTS, 25 RTS, 26 TX, 27 RX; TLMM reads only, pads Linux
 * uses) sampled at +50 ms, +500 ms, +3 s. Undo: DIG_OUT_SOURCE_CTL as found (low) first, 10 ms, then MODE_CTL /
 * DIG_PULL_CTL / DIG_VIN_CTL as found, each read back.
 */
#define F2_PPID 0x98cu
static vm_offset_t f2_obsv, f2_chnv;
static int f2_apid = -1;

static int
f2_rd(uint16_t addr, uint32_t *stp)
{
	uint32_t st = 0;

	*(volatile uint32_t *)(f2_obsv + 0x0) = 1u << 27 | (uint32_t)(addr & 0xff) << 4;
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int t = 0; t < 100; t++) {
		st = io_rd(f2_obsv, 0x8);
		if (st & 1) {
			break;
		}
		delay(10);
	}
	if (stp != NULL) {
		*stp = st;
	}
	return st == 1 ? (int)(io_rd(f2_obsv, 0x18) & 0xff) : -1;
}

static bool
f2_wr(const char *name, uint16_t addr, uint8_t val)
{
	uint32_t cmd = (uint32_t)(addr & 0xff) << 4, st = 0, ost = 0;
	int rb;

	*(volatile uint32_t *)(f2_chnv + 0x10) = val;
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(f2_chnv + 0x0) = cmd;
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int t = 0; t < 1000; t++) {
		st = io_rd(f2_chnv, 0x8);
		if (st & 1) {
			break;
		}
		delay(1);
	}
	rb = f2_rd(addr, &ost);
	say("icespmi: 23f2 write %s %#x <- %02x: cmd %08x status %08x (%s); observer read back %02x (status %08x)\n", name,
	    addr, val, cmd, st, st == 1 ? "done" : "NOT done / failed / denied / dropped", (uint32_t)rb & 0xff, ost);
	return st == 1 && rb == (int)val;
}

static void
f2_resolve(vm_offset_t core, vm_offset_t map)
{
	uint32_t feat0 = io_rd(core, 0x4), feat1 = io_rd(core, 0x8), base = feat0 & 0x1fff, cnt = feat1 & 0x1fff, owner = ~0u;
	vm_offset_t own1 = ml_io_map_unmappable(0x0c43b000u, 0x8000, VM_WIMG_IO), o, c;
	int chosen = -1;

	say("icespmi: 23f2: FEATURES %08x %08x %08x %08x: bus 0 = %u APIDs, bus 1 = APIDs %u..%u\n", feat0, feat1,
	    io_rd(core, 0xc), io_rd(core, 0x10), base, base, base + cnt - 1);
	if (own1 == 0 || cnt == 0 || base + cnt > 0x2000 || 4 * cnt > 0x8000) {
		say("icespmi: 23f2 REFUSED: bus 1's APID range / owner table not usable\n");
		return;
	}
	for (uint32_t n = base; n < base + cnt; n++) {
		uint32_t v = io_rd(map, 4 * n), w;
		if (v == 0 || (v & 0x1fff) != F2_PPID) {
			continue;
		}
		w = io_rd(own1, 4 * (n - base));
		say("icespmi: 23f2: APID %u maps PPID 0x98c (map %08x, irq owner %u), bus 1 owner word %08x = EE %u\n", n, v, v >> 31,
		    w, w & 7);
		if (chosen < 0 || (w & 7) == 0) {       /* _pmic_arb_read_apid_map: first mapping, or one for this EE */
			chosen = (int)n;
			owner = w;
		}
	}
	if (chosen < 0) {
		say("icespmi: 23f2 REFUSED: PPID 0x98c not mapped on bus 1\n");
		return;
	}
	if ((owner & 7) != 0) {
		say("icespmi: 23f2 REFUSED: APID %d is owned by EE %u, not the apps (EE 0): no write\n", chosen, owner & 7);
		return;
	}
	o = 0x0c4c0000u + 0x20u * (uint32_t)chosen;
	c = 0x0c900000u + 0x200u * (uint32_t)chosen;
	f2_obsv = ml_io_map_unmappable(o & ~0xfffull, PAGE_SIZE, VM_WIMG_IO);
	f2_chnv = ml_io_map_unmappable(c & ~0xfffull, PAGE_SIZE, VM_WIMG_IO);
	if (f2_obsv == 0 || f2_chnv == 0) {
		say("icespmi: 23f2 REFUSED: channels not mapped\n");
		f2_obsv = f2_chnv = 0;
		return;
	}
	f2_obsv += o & 0xfff;
	f2_chnv += c & 0xfff;
	f2_apid = chosen;
	f2_ready = true;
	say("icespmi: 23f2: APID %d owned by EE 0: write channel %#lx, observer %#lx; the write waits for 23c2's power-up "
	    "(icewifi=2)\n", chosen, (unsigned long)c, (unsigned long)o);
}

static void
f2_pins(const char *when)
{
	static const uint32_t pins[] = { 24, 25, 26, 27 };
	uint32_t v[8] = { 0 };

	for (int i = 0; i < 4; i++) {
		vm_offset_t p = ml_io_map_unmappable(TLMM_PA + 0x1000u * pins[i], PAGE_SIZE, VM_WIMG_IO);
		if (p != 0) {
			v[2 * i] = io_rd(p, 0);
			v[2 * i + 1] = io_rd(p, 4);
		}
	}
	say("icespmi: 23f2 %s: RT_STS %02x STATUS1 %02x; uart18 pads gpio24 CTS ctl %08x in %u, gpio25 RTS ctl %08x in %u, "
	    "gpio26 TX ctl %08x in %u, gpio27 RX ctl %08x in %u\n", when, (uint32_t)f2_rd(0x8c10, NULL) & 0xff,
	    (uint32_t)f2_rd(0x8c08, NULL) & 0xff, v[0], v[1] & 1, v[2], v[3] & 1, v[4], v[5] & 1, v[6], v[7] & 1);
}

/*
 * ---- icespmi=4 (kit 23f3, CLASS C: the BT UART, inside 23f2's bt-enable hold) ------------------------------------
 * 23f2: with bt-enable high the WCN7860 drives its UART TX (our RX, gpio27) and RTS (our CTS, gpio24) high within
 * 50 ms - the chip's ROM UART is up. The pads are in function 0 (plain GPIO, ctl 0x1) under XNU.
 * The serial engine (uart18 = QUP wrap3 SE5, 0x1994000) is NOT driven here: its registers need the wrapper's GCC
 * clocks (0x52018 bits 8 m_ahb, 9 s_ahb, 10 core, 11 core_2x, 17 s5) AND the QUP-core / config interconnect votes
 * (DT interconnects clk_virt MASTER_QUP_CORE_3, gem_noc -> config_noc SLAVE_QUP_3: RPMh BCM commands = a NEW kind of
 * write, not built), its protocol firmware must already be UART and its S5 RCG set for 115200 x 16; reading an
 * unclocked QUP register can hang the bus (the touch driver avoids the same engine type for that reason). 23f3 only
 * READS that state: the five GCC votes and CBCRs, and - only if every one of them reads ON - the SE's
 * GENI_FW_REVISION_RO (+0x68, protocol in bits 15:8: 2 = UART) and GENI_STATUS (+0x40).
 * The bytes go instead over the same pads as GPIOs (the method of hakios_iceland_touch.c's SPI): 8N1 at 115200
 * (8.68 us a bit), TX gpio26 driven by deadline (mach_absolute_time), RX gpio27 sampled in a tight loop with
 * interrupts off and every edge time-stamped, then decoded (start bit, samples at 1.5 + k bit times, stop bit checked).
 * Our RTS (gpio25) is left as found: pulled down = asserted (the chip may send); the chip's RTS (gpio24) only logged.
 *   writes (TLMM, the kind 23c2 / 23d2 write for gpio16 / gpio102): gpio26 io = out 1 (idle), ctl = function 0 +
 *   output enable (2 mA, no pull); then per byte the io register; undo: gpio26 ctl / io as found.
 *   sent (H4): HCI_Reset 01 03 0c 00 (expect 04 0e 04 01 03 0c 00), then QCA's version request (btqca
 *   qca_read_soc_version: EDL_PATCH_CMD 0xfc00, EDL_PATCH_VER_REQ_CMD 0x19 = 01 00 fc 01 19; expect a 04 ff vendor
 *   event); a 5 ms quiet capture first; each reply captured for 30 ms (interrupts off at most ~31 ms at a time).
 */
#define F3_TX                   26
#define F3_RX                   27
#define F3_MAXEDGE              2048
static int f3_level_arg;                /* icespmi; 4 = 23f3 */
static uint32_t f3_et[F3_MAXEDGE];
static uint8_t f3_ev[F3_MAXEDGE];

static int
f3_txrx(vm_offset_t tx, vm_offset_t rx, uint32_t io_idle, const uint8_t *b, int n, uint32_t cap_us, uint32_t *maxgap_ns)
{
	uint64_t t0, now, bit = 0, end, last_s, maxgap = 0, dl;
	uint32_t lv;
	int edges = 0;
	boolean_t ie;

	nanoseconds_to_absolutetime(cap_us * 1000ull, &end);
	ie = ml_set_interrupts_enabled(FALSE);
	t0 = mach_absolute_time();
	/* TX: start bit, 8 data bits LSB first, stop bit; each level written at its deadline */
	for (int i = 0; i < n; i++) {
		for (int k = 0; k < 10; k++) {
			uint32_t level = k == 0 ? 0 : k == 9 ? 1 : (b[i] >> (k - 1)) & 1;
			nanoseconds_to_absolutetime((bit * 1000000000ull) / 115200, &dl);
			while (mach_absolute_time() - t0 < dl) {
			}
			*(volatile uint32_t *)(tx + 4) = level ? (io_idle | 2u) : (io_idle & ~2u);
			__asm__ volatile ("dsb sy" ::: "memory");
			bit++;
		}
	}
	nanoseconds_to_absolutetime((bit * 1000000000ull) / 115200, &dl);
	while (mach_absolute_time() - t0 < dl) {
	}
	/* RX: every edge of gpio27 for cap_us */
	t0 = last_s = mach_absolute_time();
	lv = io_rd(rx, 4) & 1;
	while ((now = mach_absolute_time()) - t0 < end) {
		uint32_t v = io_rd(rx, 4) & 1;
		if (now - last_s > maxgap) {
			maxgap = now - last_s;
		}
		last_s = now;
		if (v != lv) {
			if (edges < F3_MAXEDGE) {
				f3_et[edges] = (uint32_t)(now - t0);
				f3_ev[edges] = (uint8_t)v;
			}
			edges++;
			lv = v;
		}
	}
	ml_set_interrupts_enabled(ie);
	absolutetime_to_nanoseconds(maxgap, &maxgap);
	*maxgap_ns = (uint32_t)maxgap;
	return edges;
}

/* the level at t (abs ticks since the capture start), from the edge list; idle 1 before the first edge */
static uint32_t
f3_level(int edges, uint64_t t)
{
	uint32_t v = 1;

	for (int i = 0; i < edges && i < F3_MAXEDGE && f3_et[i] <= t; i++) {
		v = f3_ev[i];
	}
	return v;
}

static int
f3_decode(int edges, uint8_t *out, int max, int *framing)
{
	uint64_t T, half, t;
	int n = 0, e = 0;

	nanoseconds_to_absolutetime(1000000000ull / 115200, &T);
	half = T / 2;
	*framing = 0;
	while (e < edges && e < F3_MAXEDGE && n < max) {
		uint32_t byte = 0;
		if (f3_ev[e] != 0) {                    /* a start bit begins with a falling edge */
			e++;
			continue;
		}
		t = f3_et[e];
		for (int k = 0; k < 8; k++) {
			byte |= f3_level(edges, t + T + half + (uint64_t)k * T) << k;
		}
		if (f3_level(edges, t + 9 * T + half) != 1) {
			(*framing)++;
		}
		out[n++] = (uint8_t)byte;
		while (e < edges && e < F3_MAXEDGE && f3_et[e] < t + 9 * T + half) {
			e++;
		}
	}
	return n;
}

static void
f3_cmd(const char *name, vm_offset_t tx, vm_offset_t rx, uint32_t io_idle, const uint8_t *b, int n, uint32_t cap_us)
{
	uint8_t r[96];
	char hex[96 * 3 + 1];
	uint32_t gap = 0;
	int edges = f3_txrx(tx, rx, io_idle, b, n, cap_us, &gap), framing = 0, m;

	m = f3_decode(edges, r, (int)sizeof(r), &framing);
	for (int i = 0; i < m; i++) {
		snprintf(hex + 3 * i, 4, "%02x ", r[i]);
	}
	hex[m ? 3 * m - 1 : 0] = 0;
	say("icespmi: 23f3 %s: sent %d bytes, %u us captured: %d edges (max sample gap %u ns), %d bytes [%s], framing errors %d\n",
	    name, n, cap_us, edges, gap, m, hex, framing);
	if (edges > 0 && m == 0) {
		say("icespmi: 23f3 %s: first edges (ticks/level): %u/%u %u/%u %u/%u %u/%u %u/%u %u/%u\n", name, f3_et[0], f3_ev[0],
		    f3_et[1], f3_ev[1], f3_et[2], f3_ev[2], f3_et[3], f3_ev[3], f3_et[4], f3_ev[4], f3_et[5], f3_ev[5]);
	}
}

/*
 * ---- icespmi=6 (kit 23f4, CLASS C: the WCN7860's BT firmware over the 23f3 GPIO UART at 115200) --------------------
 * btqca qca_uart_setup for QCA_WCN7860 (soc_id 0x40210200, ROM 0x0200 -> rom_ver 0x20), after 23f3's version request:
 *   rampatch fw/brhbtfw20.mbn (ELF_TYPE_PATCH, sha256 74ee832c... = iceland-firmware qca/brhbtfw20.mbn): the whole
 *   file in 243-byte segments, each the H4 command 01 00 fc <n+2> 1e <n> <data> (EDL_PATCH_TLV_REQ_CMD); download mode
 *   SKIP_EVT_VSE_CC: no reply to any segment but the last, which gets a command complete (opcode fc00, rtype 0x1e);
 *   10 ms; board id (EDL 0x23: bid = data[1] << 8 | data[2]) -> NVM fw/brhbtnv20.b<bid %02x>, or brhbtnv20.bin for bid
 *   0 / 0xffff or a missing file (qca_get_alt_nvm_file); its sha256 must be one of iceland-firmware's four NVM
 *   contents; TLV_TYPE_NVM: same segment command, each one answered (command complete, rtype 0x1e) before the next.
 *   NVM tags changed in our copy (btqca changes the same tags): 17 (HCI) data[0] bit 7 (in-band sleep) CLEARED (Linux
 *   sets it), data[1] (UART baud) = 0 = QCA_BAUDRATE_115200 (file: 0x11 = 3.2 Mbaud; Linux writes its operating
 *   speed); 27 (deep sleep) data[0] bit 0 CLEARED (file and Linux: set) - no IBS wake protocol on our side. The BD
 *   address tag (2) is sent as in the file and never logged; Read_BD_ADDR is not sent.
 *   then QCA_DISABLE_LOGGING (01 17 fc 02 14 00), HCI_Reset, EDL 0x20 build info, HCI Read_Local_Version (01 01 10 00).
 * TX with interrupts off per command (<= ~22 ms for 248 bytes); RX captured in 20 ms interrupts-off windows, edges
 * time-stamped on one clock across windows (the gap between windows is logged as the largest sample gap).
 * Writes: none beyond 23f3's (gpio26 io / ctl, then put back); the chip's RAM patch is volatile (bt-enable low at
 * 23f2's undo resets it).
 */
static const uint8_t f4_fw_sha[32] = {
	0x74, 0xee, 0x83, 0x2c, 0xd7, 0x24, 0xfb, 0x6a, 0x43, 0x91, 0xbc, 0x06, 0xf4, 0xb0, 0xd9, 0x69,
	0x7d, 0x36, 0xb4, 0x60, 0xe7, 0xf4, 0xb1, 0x4f, 0xb6, 0xbc, 0x14, 0xb6, 0x9e, 0x7c, 0xc2, 0x87,
};
static const uint8_t f4_nvm_sha[4][32] = {
	{ 0xaa, 0xa2, 0x26, 0x1d, 0x86, 0xb7, 0x9d, 0xa1, 0x56, 0x1a, 0xc6, 0x42, 0xf5, 0x92, 0x50, 0x6a,
	  0x3d, 0x4d, 0x7d, 0x71, 0xb7, 0xd2, 0x87, 0x73, 0x06, 0x33, 0x4f, 0xbc, 0xe4, 0x39, 0xd8, 0x60 },   /* .b2e */
	{ 0x83, 0xda, 0xa4, 0x43, 0x10, 0x1d, 0x92, 0x8b, 0x47, 0x8c, 0x0a, 0x8e, 0xd9, 0xaa, 0x64, 0x0e,
	  0x4f, 0xed, 0x37, 0x4e, 0x3a, 0x62, 0x01, 0x90, 0x09, 0x3e, 0x01, 0x76, 0x42, 0xd0, 0xd4, 0x06 },   /* .b34-39 .b41 .b44 .b46 .b47 */
	{ 0x06, 0x90, 0xba, 0x88, 0x94, 0x98, 0xdc, 0x37, 0xd7, 0x61, 0x1d, 0x0b, 0x8f, 0x37, 0x43, 0xd3,
	  0xb2, 0x25, 0xb1, 0xfd, 0xd4, 0xfd, 0xf3, 0xf6, 0x8e, 0x60, 0x46, 0x1d, 0x50, 0x97, 0xe1, 0x7a },   /* .b3e */
	{ 0x96, 0x71, 0xc2, 0xf0, 0xc1, 0xa8, 0x60, 0xd0, 0xc4, 0x95, 0x5e, 0x04, 0x27, 0xc5, 0x1b, 0x0f,
	  0x8a, 0xe1, 0x77, 0xb7, 0x3f, 0xb2, 0xa9, 0x33, 0xb8, 0x38, 0x10, 0x2a, 0x5f, 0x05, 0x56, 0x98 },   /* .bin */
};
static uint8_t f4_nvm[16384];

/*
 * ---- icegeni (kits 23h0 / 23h): the BT UART on its own serial engine, uart18 = QUP wrapper 3 (0x19c0000) SE5 0x1994000.
 * References (read, not copied): Linux drivers/soc/qcom/qcom-geni-se.c + drivers/tty/serial/qcom_geni_serial.c and
 * U-Boot drivers/serial/serial_msm_geni.c (both GPL-2.0) for the GENI SE / UART registers and their order; Linux
 * drivers/bluetooth/hci_qca.c / btqca.c (GPL-2.0) and Android hardware/qcom/bt libbt-vendor (Apache-2.0) for the QCA
 * UART sequence (version at 115200, peripheral + HCI baud change to the operating speed, download at that speed).
 *   icegeni=1 (23h0): reads + the SE clock's branch vote only, no bt-enable needed: GCC wrap3 votes / CBCRs, the S5 RCG
 *     (CMD/CFG/M/N, CMD_DFSR and the 8 DFS levels decoded to Hz), then gcc 0x52018 |= bit 17 (gcc_qupv3_wrap3_s5_clk,
 *     the vote Linux's "se" clock makes) and, only with every wrap3 clock ON, the wrapper's QUP_HW_VER and SE5's GENI
 *     registers (FW revision = protocol, 2 = UART; status; FIFO params; clock select / divider; UART config; IOS);
 *     the vote put back as found.
 *   icegeni=2/3 (23h): inside 23f2's bt-enable hold (icewifi=2 icespmi=3), instead of 23f3's GPIO UART: refused unless
 *     the SE runs UART firmware (nothing loads SE firmware here: Linux on this tablet finds UART loaded by the boot
 *     chain - no qupv3 firmware file exists in iceland-firmware) and the DFS table has a rate for 115200 x oversampling.
 *     GENI init as geni_se_init + FIFO mode, 1 byte per FIFO word (U-Boot's packing 0xf / 0), 8N1, CTS ignored at
 *     115200 (23f3 talked without it), RFR automatic; pads gpio24-27 -> function 1 qup3_se5 (DT: 26/27 pull-up,
 *     24/25 pull-down, 2 mA). HCI_Reset, EDL version, board id. icegeni=3: as hci_qca for WCN7860: IBS wake 0xfd,
 *     peripheral baud 31 00 f1 ff 02 02 11, 100 ms; RFR not ready, HCI 01 48 fc 01 11 (QCA_BAUDRATE_3200000), the host
 *     to 3.2 Mbaud (DT max-speed), RFR automatic, 20 ms discarded; version again at 3.2 Mbaud (CTS honoured if the chip
 *     asserts it); then 23f4b's download over the engine (NVM tag 17 baud kept at the file's 0x11 = 3.2 Mbaud).
 *     icegeni=2: the download at 115200 over the engine (NVM baud 0).
 *   Undo: RX / TX commands aborted, every SE register we wrote back to its value as found, pads as found, the S5 vote
 *   as found; then 23f2's bt-enable low.
 */
#define QUP3_PA         0x019c0000u
#define SE5_PA          0x01994000u
#define S5_RCG          0xa8640u
static int icegeni;
static int f4_geni;                     /* 1: f4_xfer2 goes over the GENI engine */
static int f4_nvm_keepbaud;             /* 1: NVM tag 17 baud left as in the file (the engine runs at 3.2 Mbaud) */
static vm_offset_t h_se, h_gcc;
static uint32_t h_txdepth = 16, h_rxdepth = 16, h_os = 16, h_dfs[8];
static bool h_dfs_en;

static void
h_w(uint32_t off, uint32_t v)
{
	*(volatile uint32_t *)(h_se + off) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
}

/* the S5 RCG's DFS levels in Hz (clk_rcg2_dfs_populate_freq: XO 19.2 MHz, GPLL0 600 MHz, GPLL0 even 300 MHz) */
static void
h_dfs_read(vm_offset_t gcc)
{
	h_dfs_en = io_rd(gcc, S5_RCG + 0x14) & 1;
	for (int l = 0; l < 8; l++) {
		uint32_t cfg = io_rd(gcc, S5_RCG + 0x1c + 4 * l), src = (cfg >> 8) & 7, hid = cfg & 0x1f, mode = (cfg >> 12) & 3;
		uint64_t p = src == 0 ? 19200000ull : src == 1 ? 600000000ull : src == 6 ? 300000000ull : 0, f = p;
		if (hid) {
			f = f * 2 / (hid + 1);
		}
		if (mode && p) {
			uint32_t m = io_rd(gcc, S5_RCG + 0x5c + 4 * l) & 0xffff, n = ((~io_rd(gcc, S5_RCG + 0x9c + 4 * l)) & 0xffff) + m;
			f = n ? f * m / n : 0;
		}
		h_dfs[l] = (uint32_t)f;
	}
	say("icegeni: S5 RCG cmd %08x cfg %08x m %08x n %08x d %08x; CMD_DFSR %08x (DFS %s); levels Hz: %u %u %u %u %u %u %u %u\n",
	    io_rd(gcc, S5_RCG), io_rd(gcc, S5_RCG + 4), io_rd(gcc, S5_RCG + 8), io_rd(gcc, S5_RCG + 0xc), io_rd(gcc, S5_RCG + 0x10),
	    io_rd(gcc, S5_RCG + 0x14), h_dfs_en ? "on" : "off", h_dfs[0], h_dfs[1], h_dfs[2], h_dfs[3], h_dfs[4], h_dfs[5],
	    h_dfs[6], h_dfs[7]);
}

/*
 * 23h0's reads; the S5 branch vote is left ON when keep (23h) - *vote0 gets the vote register as found. Returns the SE's
 * protocol (2 = UART), -1 if the registers were not read.
 */
static int
h0_probe(bool keep, uint32_t *vote0)
{
	vm_offset_t gcc = ml_io_map_unmappable(GCC_PA, 0xb0000, VM_WIMG_IO);
	vm_offset_t qup = ml_io_map_unmappable(QUP3_PA, PAGE_SIZE, VM_WIMG_IO);
	vm_offset_t se = ml_io_map_unmappable(SE5_PA, 0x4000, VM_WIMG_IO);
	static const uint32_t cbcr[] = { 0x233f0, 0x233f4, 0x233f8, 0x2340c, 0xa8630 };
	static const char *const cn[] = { "m_ahb", "s_ahb", "core", "core2x", "s5" };
	uint32_t v18;
	bool on = true;
	int proto;

	if (gcc == 0 || qup == 0 || se == 0) {
		say("icegeni: not mapped\n");
		return -1;
	}
	h_gcc = gcc;
	v18 = io_rd(gcc, 0x52018);
	*vote0 = v18;
	say("icegeni: 23h0 wrap3 votes 0x52018 %08x (m_ahb %u s_ahb %u core %u core2x %u s5 %u)\n", v18, (v18 >> 8) & 1,
	    (v18 >> 9) & 1, (v18 >> 10) & 1, (v18 >> 11) & 1, (v18 >> 17) & 1);
	h_dfs_read(gcc);
	if (!((v18 >> 17) & 1)) {
		*(volatile uint32_t *)(gcc + 0x52018) = v18 | (1u << 17);
		__asm__ volatile ("dsb sy" ::: "memory");
		for (int i = 0; i < 100 && (io_rd(gcc, 0xa8630) >> 31); i++) {
			delay(10);
		}
		say("icegeni: gcc 0x52018 <- %08x (s5 branch vote, as Linux's se clock; read back %08x)\n", v18 | (1u << 17),
		    io_rd(gcc, 0x52018));
	}
	for (int i = 0; i < 5; i++) {
		say("icegeni: CBCR %s +%#x = %08x (%s)\n", cn[i], cbcr[i], io_rd(gcc, cbcr[i]), io_rd(gcc, cbcr[i]) >> 31 ? "OFF" : "on");
		on = on && !(io_rd(gcc, cbcr[i]) >> 31);
	}
	if (!on) {
		say("icegeni: 23h0 a wrap3 clock is OFF: the wrapper / SE registers are NOT read\n");
		proto = -1;
	} else {
		uint32_t fw = io_rd(se, 0x68), p0 = io_rd(se, 0xe24), p1 = io_rd(se, 0xe28);
		proto = (int)((fw >> 8) & 0xff);
		say("icegeni: 23h0 QUP_HW_VER %08x; SE5 GENI_FW_REVISION_RO %08x (protocol %d: %s, version %#x) S_FW_REVISION %08x "
		    "IF_DISABLE %08x\n", io_rd(qup, 4), fw, proto, proto == 2 ? "UART" : proto == 0 ? "NONE (no firmware)" :
		    proto == 1 ? "SPI" : proto == 3 ? "I2C" : "other", fw & 0xff, io_rd(se, 0x6c), io_rd(se, 0x64));
		say("icegeni: 23h0 SE5 STATUS %08x HW_PARAM_0 %08x (tx depth %u width %u) HW_PARAM_1 %08x (rx depth %u) CLK_SEL %08x "
		    "M_CLK_CFG %08x S_CLK_CFG %08x CLK_CTRL_RO %08x IOS %08x (CTS in %u)\n", io_rd(se, 0x40), p0, (p0 >> 16) & 0xff,
		    (p0 >> 24) & 0x3f, p1, (p1 >> 16) & 0xff, io_rd(se, 0x7c), io_rd(se, 0x48), io_rd(se, 0x4c), io_rd(se, 0x60),
		    io_rd(se, 0x908), (io_rd(se, 0x908) >> 1) & 1);
		say("icegeni: 23h0 SE5 CGC %08x OUTPUT_CTRL %08x DMA_MODE %08x SE_IRQ_EN %08x M_IRQ_EN %08x S_IRQ_EN %08x M_IRQ %08x "
		    "S_IRQ %08x TX_FIFO %08x RX_FIFO %08x; UART TX_TRANS %08x RX_TRANS %08x TX_WORD %08x RX_WORD %08x STOP %08x "
		    "STALE %08x MANUAL_RFR %08x PACK TX %08x/%08x RX %08x/%08x\n", io_rd(se, 0x28), io_rd(se, 0x24), io_rd(se, 0x258),
		    io_rd(se, 0xe1c), io_rd(se, 0x614), io_rd(se, 0x644), io_rd(se, 0x610), io_rd(se, 0x640), io_rd(se, 0x800),
		    io_rd(se, 0x804), io_rd(se, 0x25c), io_rd(se, 0x280), io_rd(se, 0x268), io_rd(se, 0x28c), io_rd(se, 0x26c),
		    io_rd(se, 0x294), io_rd(se, 0x2ac), io_rd(se, 0x260), io_rd(se, 0x264), io_rd(se, 0x284), io_rd(se, 0x288));
		h_txdepth = (p0 >> 16) & 0x3f;
		h_rxdepth = (p1 >> 16) & 0x3f;
		h_os = io_rd(qup, 4) >= 0x20050000u ? 16 : 32;
	}
	if (!keep && !((v18 >> 17) & 1)) {
		*(volatile uint32_t *)(gcc + 0x52018) = v18;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icegeni: gcc 0x52018 put back %08x (read back %08x)\n", v18, io_rd(gcc, 0x52018));
	}
	h_se = se;
	return proto;
}

/*
 * 23h3: 23h0 read CMD_DFSR 0x8020 = DFS OFF and the S5 RCG at XO (cfg 0x00100000, 19.2 MHz): no rate divides 115200 x 16,
 * so 23h0b / 23h stopped before any byte. With DFS off Linux sets the rate through the RCG itself (clk_rcg2 set_rate
 * from ftbl_gcc_qupv3_wrap3_s5_clk_src): M / N / D and CFG (pre_div 2h-1, source, dual-edge mode for M/N), then
 * CMD UPDATE. Entries used (all h = 1): 7.3728 MHz = GPLL0 even (300 MHz, source 6) x 384 / 15625 -> 115200 x 16 x 4;
 * 51.2 MHz = 300 MHz x 64 / 375 -> 3.2 Mbaud x 16 x 1; 19.2 MHz XO. CFG bit 20 (HW_CLK_CTRL) kept as found (the boot
 * chain's: the branch vote turns the root on). Same kind of write as 23d2's rchng RCG; CFG / M / N / D put back as
 * found + UPDATE at the end.
 */
static bool h_rcg_saved;
static uint32_t h_rcg0[4];              /* CFG, M, N, D as found */

static bool
h_rcg_set(uint32_t src, uint32_t m, uint32_t n)
{
	uint32_t cfg, d;

	if (h_gcc == 0) {
		return false;
	}
	if (!h_rcg_saved) {
		for (int i = 0; i < 4; i++) {
			h_rcg0[i] = io_rd(h_gcc, S5_RCG + 4 + 4 * i);
		}
		h_rcg_saved = true;
	}
	cfg = (h_rcg0[0] & ~(0x1fu | 7u << 8 | 3u << 12)) | 1u | src << 8 | (n != 0 && m != n ? 2u << 12 : 0);
	if (n != 0) {
		d = n;
		if (d < m) {
			d = m;
		}
		if (d > 2 * (n - m)) {
			d = 2 * (n - m);
		}
		*(volatile uint32_t *)(h_gcc + S5_RCG + 8) = m & 0xffff;
		*(volatile uint32_t *)(h_gcc + S5_RCG + 0xc) = ~(n - m) & 0xffff;
		*(volatile uint32_t *)(h_gcc + S5_RCG + 0x10) = ~d & 0xffff;
	}
	*(volatile uint32_t *)(h_gcc + S5_RCG + 4) = cfg;
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(h_gcc + S5_RCG) = io_rd(h_gcc, S5_RCG) | 1u;
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int i = 0; i < 500 && (io_rd(h_gcc, S5_RCG) & 1u); i++) {
		delay(2);
	}
	say("icegeni: 23h3 S5 RCG <- src %u m %u n %u: cfg %08x m %08x n %08x d %08x cmd %08x (%s)\n", src, m, n,
	    io_rd(h_gcc, S5_RCG + 4), io_rd(h_gcc, S5_RCG + 8), io_rd(h_gcc, S5_RCG + 0xc), io_rd(h_gcc, S5_RCG + 0x10),
	    io_rd(h_gcc, S5_RCG), (io_rd(h_gcc, S5_RCG) & 1u) ? "UPDATE NOT taken" : "updated");
	return !(io_rd(h_gcc, S5_RCG) & 1u);
}

static void
h_rcg_restore(void)
{
	if (!h_rcg_saved || h_gcc == 0) {
		return;
	}
	*(volatile uint32_t *)(h_gcc + S5_RCG + 8) = h_rcg0[1];
	*(volatile uint32_t *)(h_gcc + S5_RCG + 0xc) = h_rcg0[2];
	*(volatile uint32_t *)(h_gcc + S5_RCG + 0x10) = h_rcg0[3];
	*(volatile uint32_t *)(h_gcc + S5_RCG + 4) = h_rcg0[0];
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(h_gcc + S5_RCG) = io_rd(h_gcc, S5_RCG) | 1u;
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int i = 0; i < 500 && (io_rd(h_gcc, S5_RCG) & 1u); i++) {
		delay(2);
	}
	say("icegeni: S5 RCG put back: cfg %08x m %08x n %08x d %08x (found %08x %08x %08x %08x) cmd %08x\n",
	    io_rd(h_gcc, S5_RCG + 4), io_rd(h_gcc, S5_RCG + 8), io_rd(h_gcc, S5_RCG + 0xc), io_rd(h_gcc, S5_RCG + 0x10),
	    h_rcg0[0], h_rcg0[1], h_rcg0[2], h_rcg0[3], io_rd(h_gcc, S5_RCG));
	h_rcg_saved = false;
}

/* the DFS level (or, with DFS off, the RCG rate) and divider for baud; false if none fits */
static bool
h_baud(uint32_t baud)
{
	uint64_t want = (uint64_t)baud * h_os;

	if (!h_dfs_en) {
		static const struct {
			uint32_t hz, src, m, n;
		} f[] = { { 7372800, 6, 384, 15625 }, { 14745600, 6, 768, 15625 }, { 19200000, 0, 0, 0 },
			  { 29491200, 6, 1536, 15625 }, { 32000000, 6, 8, 75 }, { 48000000, 6, 4, 25 }, { 51200000, 6, 64, 375 },
			  { 64000000, 6, 16, 75 }, { 96000000, 6, 8, 25 } };
		for (unsigned i = 0; i < sizeof(f) / sizeof(f[0]); i++) {
			if (f[i].hz % want == 0) {
				uint32_t div = (uint32_t)(f[i].hz / want);
				if (!h_rcg_set(f[i].src, f[i].m, f[i].n)) {
					return false;
				}
				h_w(0x7c, 0);
				h_w(0x48, div << 4 | 1);
				h_w(0x4c, div << 4 | 1);
				say("icegeni: %u baud: RCG %u Hz / %u / oversampling %u (M_CLK_CFG %08x)\n", baud, f[i].hz, div, h_os,
				    io_rd(h_se, 0x48));
				return true;
			}
		}
		say("icegeni: no RCG table rate is a multiple of %u x %u\n", baud, h_os);
		return false;
	}
	for (int l = 0; l < 8; l++) {
		if (h_dfs[l] != 0 && h_dfs[l] % want == 0 && (!h_dfs_en ? l == 0 : true)) {
			uint32_t div = (uint32_t)(h_dfs[l] / want);
			h_w(0x7c, (uint32_t)l);
			h_w(0x48, div << 4 | 1);
			h_w(0x4c, div << 4 | 1);
			say("icegeni: %u baud: DFS level %d (%u Hz) / %u / oversampling %u (CLK_SEL %08x M_CLK_CFG %08x)\n", baud, l, h_dfs[l],
			    div, h_os, io_rd(h_se, 0x7c), io_rd(h_se, 0x48));
			return true;
		}
	}
	say("icegeni: no DFS level is a multiple of %u x %u\n", baud, h_os);
	return false;
}

/* TX of b then b2 over the M sequencer (FIFO mode, one byte per word); false on a timeout (command cancelled) */
static bool
h_tx(const uint8_t *b, int n, const uint8_t *b2, int n2)
{
	int total = n + n2;
	uint64_t dl, t0;

	h_w(0x618, 0xffffffffu);
	h_w(0x270, (uint32_t)total);
	h_w(0x600, 1u << 27);                   /* UART_START_TX */
	nanoseconds_to_absolutetime(50000000ull + (uint64_t)total * 100000ull, &dl);
	t0 = mach_absolute_time();
	for (int i = 0; i < total; i++) {
		while ((io_rd(h_se, 0x800) & 0x0fffffffu) >= h_txdepth) {
			if (mach_absolute_time() - t0 > dl) {
				goto stuck;
			}
		}
		h_w(0x700, i < n ? b[i] : b2[i - n]);
	}
	while (!(io_rd(h_se, 0x610) & 1u)) {
		if (mach_absolute_time() - t0 > dl) {
			goto stuck;
		}
	}
	h_w(0x618, 1u);
	return true;
stuck:
	say("icegeni: TX stuck (%d bytes; TX_FIFO %08x M_IRQ %08x STATUS %08x IOS %08x): cancelled\n", total, io_rd(h_se, 0x800),
	    io_rd(h_se, 0x610), io_rd(h_se, 0x40), io_rd(h_se, 0x908));
	h_w(0x604, 1u << 2);                    /* M_GENI_CMD_CANCEL */
	delay(1000);
	if (!(io_rd(h_se, 0x610) & (1u << 4))) {
		h_w(0x604, 1u << 1);                /* M_GENI_CMD_ABORT */
		delay(1000);
	}
	h_w(0x618, 0xffffffffu);
	return false;
}

/* RX for cap_us (or until one whole H4 event is in r); bytes beyond rmax are counted and dropped */
static int
h_rx(uint32_t cap_us, uint8_t *r, int rmax)
{
	uint64_t dl, t0 = mach_absolute_time();
	int m = 0, drop = 0;

	nanoseconds_to_absolutetime((uint64_t)cap_us * 1000ull, &dl);
	do {
		while (io_rd(h_se, 0x804) & 0x1ffffffu) {
			uint32_t v = io_rd(h_se, 0x780);
			if (m < rmax) {
				r[m++] = (uint8_t)v;
			} else {
				drop++;
			}
		}
		if (m >= 3 && r[0] == 0x04 && m >= 3 + r[2]) {
			break;
		}
	} while (mach_absolute_time() - t0 < dl);
	if (drop) {
		say("icegeni: RX: %d bytes beyond the %d-byte buffer dropped\n", drop, rmax);
	}
	return m;
}

/*
 * TX with interrupts already masked by the caller: b (n bytes), then b2 (n2 bytes, may be NULL) on one bit clock.
 * 23f4b: the TLV segment goes out as its 6-byte H4 header + the data read straight from the file buffer (23f4 copied
 * header + 243 data bytes into a 248-byte packet: 249 needed -> "string operation caused an overflow" panic).
 */
/*
 * 23f4c (icespmi=7): RTS/CTS flow control honoured. 23f4b's rampatch ran clean to segment 817, then the chip's RTS
 * (gpio24, our CTS; active low: 0 = send) went high more and more often while we kept sending: bytes lost, replies
 * misaligned, the last segment unanswered. Now, before every byte's start bit, gpio24 is read; while it is 1 the
 * line stays idle (stop bit level) for up to F4_CTS_MAX_US, then the bit clock restarts from that byte. A byte that
 * would wait longer ends the transfer (f4_cts_timeout) instead of sending blind.
 */
/*
 * 23f4d: 23f4c (40 ms hold limit, spun with interrupts off) stopped at segment 184: the chip holds RTS off far longer
 * while it processes. Linux's hci_uart just waits on CTS. Now a pause longer than 200 us ends the interrupts-off TX
 * burst at that byte (f4_tx_raw2 returns the next index); f4_xfer2 then waits with interrupts ON (IOSleep 1 ms steps)
 * up to F4_CTS_PAUSE_MS per pause and F4_CTS_TOTAL_MS over the whole download, and resumes from that byte. Longest
 * pause, count and total are logged.
 */
#define F4_CTS_SPIN_US          200u
#define F4_CTS_PAUSE_MS         2000u
#define F4_CTS_TOTAL_MS         60000u
static vm_offset_t f4_cts;              /* gpio24 (the chip's RTS = our CTS) */
static bool f4_honour;                  /* icespmi >= 7 */
static uint32_t f4_cts_waits, f4_cts_maxwait_us, f4_cts_total_ms;
static bool f4_cts_timeout;

/* sends bytes [from, n + n2); returns the index of the first byte not sent (n + n2 when all went out) */
static int
f4_tx_raw2(vm_offset_t tx, uint32_t io_idle, const uint8_t *b, int n, const uint8_t *b2, int n2, int from)
{
	uint64_t t0, dl, bit = 0, spin;

	nanoseconds_to_absolutetime(F4_CTS_SPIN_US * 1000ull, &spin);
	t0 = mach_absolute_time();
	for (int i = from; i < n + n2; i++) {
		uint8_t c = i < n ? b[i] : b2[i - n];
		if (f4_honour && f4_cts != 0) {
			/* finish the previous byte's stop bit first, then look at CTS */
			nanoseconds_to_absolutetime((bit * 1000000000ull) / 115200, &dl);
			while (mach_absolute_time() - t0 < dl) {
			}
			if (io_rd(f4_cts, 4) & 1) {
				uint64_t w0 = mach_absolute_time();
				while ((io_rd(f4_cts, 4) & 1) && mach_absolute_time() - w0 < spin) {
				}
				if (io_rd(f4_cts, 4) & 1) {
					return i;           /* a long pause: the caller waits with interrupts on */
				}
				t0 = mach_absolute_time();
				bit = 0;
			}
		}
		for (int k = 0; k < 10; k++) {
			uint32_t level = k == 0 ? 0 : k == 9 ? 1 : (c >> (k - 1)) & 1;
			nanoseconds_to_absolutetime((bit * 1000000000ull) / 115200, &dl);
			while (mach_absolute_time() - t0 < dl) {
			}
			*(volatile uint32_t *)(tx + 4) = level ? (io_idle | 2u) : (io_idle & ~2u);
			__asm__ volatile ("dsb sy" ::: "memory");
			bit++;
		}
	}
	nanoseconds_to_absolutetime((bit * 1000000000ull) / 115200, &dl);
	while (mach_absolute_time() - t0 < dl) {
	}
	return n + n2;
}

/*
 * RX for total_us in 20 ms interrupts-off windows; edges into f3_et / f3_ev on one time base; returns the edge count.
 * premasked >= 0: the caller has interrupts masked already (right after its TX, so no reply byte is missed between the
 * two); the first window is then 4 ms and ends by restoring premasked.
 */
static int
f4_rx(vm_offset_t rx, uint32_t total_us, uint32_t *maxgap_ns, int premasked)
{
	uint64_t t0, end, win, win1, now, last_s, ws, maxgap = 0;
	uint32_t lv;
	int edges = 0;
	bool first = premasked >= 0;

	nanoseconds_to_absolutetime(total_us * 1000ull, &end);
	nanoseconds_to_absolutetime(20000000ull, &win);
	nanoseconds_to_absolutetime(4000000ull, &win1);
	t0 = last_s = mach_absolute_time();
	lv = io_rd(rx, 4) & 1;
	while (mach_absolute_time() - t0 < end) {
		boolean_t ie = first ? (boolean_t)premasked : ml_set_interrupts_enabled(FALSE);
		uint64_t w = first ? win1 : win;
		first = false;
		ws = mach_absolute_time();
		while ((now = mach_absolute_time()) - ws < w && now - t0 < end) {
			uint32_t v = io_rd(rx, 4) & 1;
			if (now - last_s > maxgap) {
				maxgap = now - last_s;
			}
			last_s = now;
			if (v != lv) {
				if (edges < F3_MAXEDGE) {
					f3_et[edges] = (uint32_t)(now - t0);
					f3_ev[edges] = (uint8_t)v;
				}
				edges++;
				lv = v;
			}
		}
		ml_set_interrupts_enabled(ie);
	}
	absolutetime_to_nanoseconds(maxgap, &maxgap);
	*maxgap_ns = (uint32_t)maxgap;
	return edges;
}

/* one H4 command (b, then b2 if not NULL) and its reply: bytes into r, count returned */
static int
f4_xfer2(vm_offset_t tx, vm_offset_t rx, uint32_t io, const uint8_t *b, int n, const uint8_t *b2, int n2, uint32_t cap_us,
    uint8_t *r, int rmax, int *framing, uint32_t *gap)
{
	int edges;
	boolean_t ie;

	if (f4_geni) {
		*gap = 0;
		*framing = 0;
		if (!h_tx(b, n, b2, b2 != NULL ? n2 : 0)) {
			*framing = -1;
			return 0;
		}
		return h_rx(cap_us, r, rmax);
	}
	ie = ml_set_interrupts_enabled(FALSE);
	f4_cts_timeout = false;
	{
		int total = n + (b2 != NULL ? n2 : 0), idx = 0;
		for (;;) {
			uint64_t p0, pw;
			uint32_t ms = 0;
			idx = f4_tx_raw2(tx, io, b, n, b2, b2 != NULL ? n2 : 0, idx);
			if (idx >= total) {
				break;
			}
			/* 23f4d: a long CTS pause - wait with interrupts on, then resume from byte idx */
			ml_set_interrupts_enabled(ie);
			p0 = mach_absolute_time();
			while ((io_rd(f4_cts, 4) & 1) && ms < F4_CTS_PAUSE_MS) {
				IOSleep(1);
				ms++;
			}
			absolutetime_to_nanoseconds(mach_absolute_time() - p0, &pw);
			f4_cts_waits++;
			f4_cts_total_ms += (uint32_t)(pw / 1000000);
			if (pw / 1000 > f4_cts_maxwait_us) {
				f4_cts_maxwait_us = (uint32_t)(pw / 1000);
			}
			if ((io_rd(f4_cts, 4) & 1) || f4_cts_total_ms > F4_CTS_TOTAL_MS) {
				f4_cts_timeout = true;
				*gap = 0;
				*framing = -2;
				return 0;
			}
			ie = ml_set_interrupts_enabled(FALSE);
		}
	}
	edges = f4_rx(rx, cap_us, gap, (int)ie);
	return f3_decode(edges, r, rmax, framing);
}

static int
f4_xfer(vm_offset_t tx, vm_offset_t rx, uint32_t io, const uint8_t *b, int n, uint32_t cap_us, uint8_t *r, int rmax,
    int *framing, uint32_t *gap)
{
	return f4_xfer2(tx, rx, io, b, n, NULL, 0, cap_us, r, rmax, framing, gap);
}


/* the status of a command complete for opcode (and EDL rtype if >= 0) in r, -1 if none */
static int
f4_cc(const uint8_t *r, int m, uint16_t opcode, int rtype)
{
	for (int i = 0; i + 6 < m; i++) {
		if (r[i] == 0x04 && r[i + 1] == 0x0e && r[i + 4] == (opcode & 0xff) && r[i + 5] == (opcode >> 8)) {
			if (rtype >= 0 && (i + 7 >= m || r[i + 7] != rtype)) {
				continue;
			}
			return r[i + 6];
		}
	}
	return -1;
}

static void
f4_hex(char *hex, const uint8_t *r, int m, int maxb)
{
	int k = m < maxb ? m : maxb;

	for (int i = 0; i < k; i++) {
		snprintf(hex + 3 * i, 4, "%02x ", r[i]);
	}
	hex[k ? 3 * k - 1 : 0] = 0;
}

/*
 * 23f4c: frame the reply as H4 events (04, event code, length, payload), skipping stray bytes until a 04 that starts a
 * complete event; each event logged (when log) with its code and first bytes. Returns the number of error events: a
 * command complete / status with a nonzero status, a hardware error (0x10) or a vendor event (0xff, which QCA sends
 * for TLV download errors when it does not skip them). *stray gets the bytes that belonged to no event.
 */
static int
f4_events(const uint8_t *r, int m, bool log, const char *what, uint32_t seg, int *stray)
{
	int i = 0, errs = 0;

	*stray = 0;
	while (i < m) {
		if (r[i] == 0x04 && i + 2 < m && i + 3 + r[i + 2] <= m) {
			uint8_t ev = r[i + 1], len = r[i + 2];
			int status = ev == 0x0e && len >= 4 ? r[i + 6] : ev == 0x0f && len >= 1 ? r[i + 3] : -1;
			bool err = (status > 0) || ev == 0x10 || ev == 0xff;
			if (log) {
				char hex[16 * 3 + 1];
				f4_hex(hex, r + i + 3, len, 16);
				say("icespmi: 23f4c %s segment %u: event %02x len %u status %d%s [%s]\n", what, seg, ev, len, status,
				    err ? " ERROR" : "", hex);
			}
			errs += err;
			i += 3 + len;
		} else {
			(*stray)++;
			i++;
		}
	}
	return errs;
}

/* segments of 243 as qca_download_firmware; ack_each: every segment answered (NVM), else only the last (ELF patch) */
static bool
f4_send_file(const char *what, vm_offset_t tx, vm_offset_t rx, uint32_t io, const uint8_t *d, uint32_t size, bool ack_each)
{
	/* H4 command header (01, opcode fc00, plen n + 2), EDL_PATCH_TLV_REQ_CMD 0x1e, n; the n data bytes follow from d */
	uint8_t hdr[6], r[96];
	char hex[96 * 3 + 1];
	uint32_t off = 0, gap = 0, maxgap = 0, seg = 0, noisy = 0, cts0 = f4_cts ? io_rd(f4_cts, 4) & 1 : 2, ctsdiff = 0;
	uint32_t ctsfirst = ~0u;
	int framing = 0, m, st;
	uint64_t t0 = mach_absolute_time(), el;

	say("icespmi: 23f4b %s: %u bytes, %u segments of <= 243 sent from the file buffer (no copy); CTS gpio24 at start %u\n",
	    what, size, (size + 242) / 243, cts0);
	while (off < size) {
		uint32_t n = size - off < 243 ? size - off : 243;
		bool last = off + n >= size || n < 243;
		hdr[0] = 0x01;
		hdr[1] = 0x00;
		hdr[2] = 0xfc;
		hdr[3] = (uint8_t)(n + 2);
		hdr[4] = 0x1e;
		hdr[5] = (uint8_t)n;
		if (f4_cts && (io_rd(f4_cts, 4) & 1) != cts0) {
			if (ctsdiff++ == 0) {
				ctsfirst = seg;
			}
		}
		if (ack_each || last) {
			m = f4_xfer2(tx, rx, io, hdr, 6, d + off, (int)n, last ? 1000000 : 60000, r, (int)sizeof(r), &framing, &gap);
			st = f4_cc(r, m, 0xfc00, 0x1e);
			if (gap > maxgap) {
				maxgap = gap;
			}
			f4_hex(hex, r, m, 24);
			if (st != 0) {
				int stray = 0;
				say("icespmi: 23f4 %s segment %u (%u bytes at %u%s): no good command complete (status %d): %d bytes [%s] "
				    "framing %d\n", what, seg, n, off, last ? ", last" : "", st, m, hex, framing);
				(void)f4_events(r, m, true, what, seg, &stray);
				return false;
			}
			say("icespmi: 23f4b %s segment %u (%u bytes at %u%s): event status %d [%s]\n", what, seg, n, off,
			    last ? ", last" : "", st, hex);
		} else {
			m = f4_xfer2(tx, rx, io, hdr, 6, d + off, (int)n, f4_geni ? 100 : 1500, r, (int)sizeof(r), &framing, &gap);
			if (framing < 0) {
				say("icespmi: 23f4 %s segment %u: TX %s\n", what, seg, framing == -2 ?
				    "stopped: the chip held CTS off longer than 2 s, or 60 s in all (23f4d)" : "over the engine failed");
				return false;
			}
			if (seg % 128 == 0) {
				absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
				say("icespmi: 23f4b %s progress: segment %u at %u (%llu ms), unexpected replies %u, CTS differed %u, CTS pauses "
				    "%u (longest %u us, %u ms in all)\n", what, seg, off, el / 1000000, noisy, ctsdiff, f4_cts_waits,
				    f4_cts_maxwait_us, f4_cts_total_ms);
			}
			if (gap > maxgap) {
				maxgap = gap;
			}
			if (m > 0) {
				int stray = 0, errs = f4_events(r, m, f4_honour && noisy < 8, what, seg, &stray);
				if (noisy++ < 5) {
					f4_hex(hex, r, m, 16);
					say("icespmi: 23f4 %s segment %u: unexpected %d bytes [%s...] (%d error events, %d stray bytes)\n", what,
					    seg, m, hex, errs, stray);
				}
				if (f4_cc(r, m, 0xfc00, -1) > 0 || (f4_honour && errs > 0)) {
					say("icespmi: 23f4 %s segment %u: the chip reported an error: stopping instead of sending on blind\n",
					    what, seg);
					return false;
				}
			}
		}
		off += n;
		seg++;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
	say("icespmi: 23f4 %s: %u bytes in %u segments acknowledged (%llu ms; largest sample gap %u ns, %u unexpected replies)\n",
	    what, size, seg, el / 1000000, maxgap, noisy);
	say("icespmi: 23f4b %s: CTS gpio24 read other than %u before %u segments (first: segment %d); 23f4d CTS pauses %u "
	    "(longest %u us, %u ms in all, honoured %d)\n", what, cts0, ctsdiff, ctsdiff ? (int)ctsfirst : -1, f4_cts_waits,
	    f4_cts_maxwait_us, f4_cts_total_ms, f4_honour);
	return true;
}

static bool
f4_sha(const uint8_t *d, uint64_t n, const uint8_t *want)
{
	uint8_t dg[32];
	SHA256_CTX c;

	SHA256_Init(&c);
	SHA256_Update(&c, d, (size_t)n);
	SHA256_Final(dg, &c);
	return memcmp(dg, want, 32) == 0;
}

static bool f4_ok;                      /* 23bt: the last f4_download ended with its PASS line */

static void
f4_download(vm_offset_t tx, vm_offset_t rx, uint32_t io)
{
	static const uint8_t bid_cmd[] = { 0x01, 0x00, 0xfc, 0x01, 0x23 };
	static const uint8_t nolog[] = { 0x01, 0x17, 0xfc, 0x02, 0x14, 0x00 };
	static const uint8_t reset[] = { 0x01, 0x03, 0x0c, 0x00 };
	static const uint8_t build[] = { 0x01, 0x00, 0xfc, 0x01, 0x20 };
	static const uint8_t lver[] = { 0x01, 0x01, 0x10, 0x00 };
	uint8_t r[96];
	char hex[96 * 3 + 1], name[32];
	uint64_t fsz = 0, nsz = 0;
	uint32_t gap = 0, bid = 0, idx, len, type;
	int disk = -1, framing = 0, m, st, which = -1;
	bool patched = false;
	const uint8_t *fw = redwood_image_file("fw", "brhbtfw20.mbn", &fsz, &disk), *nv;

	f4_ok = false;
	if (fw == NULL || !f4_sha(fw, fsz, f4_fw_sha)) {
		say("icespmi: 23f4 REFUSED: fw/brhbtfw20.mbn %s\n", fw == NULL ? "not in md1 / md0" : "sha256 is not iceland-firmware's");
		return;
	}
	say("icespmi: 23f4 rampatch brhbtfw20.mbn %llu bytes (md%d), sha256 matches iceland-firmware\n", fsz, disk);
	f4_cts = ml_io_map_unmappable(TLMM_PA + 0x1000u * 24, PAGE_SIZE, VM_WIMG_IO);
	f4_honour = f3_level_arg >= 7 && !f4_geni;
	f4_cts_waits = f4_cts_maxwait_us = f4_cts_total_ms = 0;
	say("icespmi: 23f4c RTS/CTS flow control %s (gpio24 %u now)\n", f4_honour ? "HONOURED (icespmi=7)" : "not honoured",
	    f4_cts ? io_rd(f4_cts, 4) & 1 : 9);
	if (!f4_send_file("rampatch", tx, rx, io, fw, (uint32_t)fsz, false)) {
		say("icespmi: 23f4 FAILED in the rampatch\n");
		return;
	}
	IOSleep(10);
	m = f4_xfer(tx, rx, io, bid_cmd, (int)sizeof(bid_cmd), 60000, r, (int)sizeof(r), &framing, &gap);
	st = f4_cc(r, m, 0xfc00, 0x23);
	f4_hex(hex, r, m, 32);
	if (st == 0) {
		for (int i = 0; i + 10 < m; i++) {
			if (r[i] == 0x04 && r[i + 1] == 0x0e && r[i + 7] == 0x23) {
				bid = (uint32_t)r[i + 9] << 8 | r[i + 10];
				break;
			}
		}
	}
	say("icespmi: 23f4 board id: status %d, bid %#x [%s]\n", st, bid, hex);
	if (bid == 0 || bid == 0xffff) {
		snprintf(name, sizeof(name), "brhbtnv20.bin");
	} else {
		snprintf(name, sizeof(name), "brhbtnv20.b%02x", bid);
	}
	nv = redwood_image_file("fw", name, &nsz, &disk);
	if (nv == NULL) {
		say("icespmi: 23f4 fw/%s not in the image: brhbtnv20.bin (qca_get_alt_nvm_file)\n", name);
		snprintf(name, sizeof(name), "brhbtnv20.bin");
		nv = redwood_image_file("fw", name, &nsz, &disk);
	}
	for (int i = 0; nv != NULL && i < 4; i++) {
		if (f4_sha(nv, nsz, f4_nvm_sha[i])) {
			which = i;
		}
	}
	if (nv == NULL || which < 0 || nsz < 8 || nsz > sizeof(f4_nvm)) {
		say("icespmi: 23f4 REFUSED: NVM %s %s\n", name, nv == NULL ? "missing" : "not one of iceland-firmware's");
		return;
	}
	memcpy(f4_nvm, nv, (size_t)nsz);
	/* the tags, as qca_tlv_check_data walks them (type 4 = an enclosing header) */
	idx = 4;
	type = f4_nvm[0];
	len = (uint32_t)f4_nvm[1] | (uint32_t)f4_nvm[2] << 8 | (uint32_t)f4_nvm[3] << 16;
	if (type == 4) {
		type = f4_nvm[4];
		len = (uint32_t)f4_nvm[5] | (uint32_t)f4_nvm[6] << 8 | (uint32_t)f4_nvm[7] << 16;
		idx = 8;
	}
	if (type == 2 && idx + len <= nsz) {
		uint32_t p = 0;
		while (p + 12 <= len) {
			uint8_t *t = f4_nvm + idx + p;
			uint32_t tid = (uint32_t)t[0] | (uint32_t)t[1] << 8, tlen = (uint32_t)t[2] | (uint32_t)t[3] << 8;
			if (p + 12 + tlen > len) {
				break;
			}
			if (tid == 17 && tlen >= 3) {
				say("icespmi: 23f4 NVM tag 17 (HCI): data[0] %02x -> %02x (in-band sleep off), data[1] %02x -> %02x (%s)\n",
				    t[12], t[12] & 0x7f, t[13], f4_nvm_keepbaud ? t[13] : 0,
				    f4_nvm_keepbaud ? "kept: the engine runs at 3.2 Mbaud" : "115200");
				t[12] &= 0x7f;
				if (!f4_nvm_keepbaud) {
					t[13] = 0;
				}
			} else if (tid == 27 && tlen >= 1) {
				say("icespmi: 23f4 NVM tag 27 (deep sleep): data[0] %02x -> %02x (off)\n", t[12], t[12] & ~1u);
				t[12] &= (uint8_t)~1u;
			}
			p += 12 + tlen;
		}
	}
	say("icespmi: 23f4 NVM %s %llu bytes (md%d), sha256 = iceland-firmware's (set %d)\n", name, nsz, disk, which);
	if (!f4_send_file("NVM", tx, rx, io, f4_nvm, (uint32_t)nsz, true)) {
		say("icespmi: 23f4 FAILED in the NVM\n");
		return;
	}
	m = f4_xfer(tx, rx, io, nolog, (int)sizeof(nolog), 60000, r, (int)sizeof(r), &framing, &gap);
	f4_hex(hex, r, m, 32);
	say("icespmi: 23f4 disable SoC logging: status %d [%s]\n", f4_cc(r, m, 0xfc17, -1), hex);
	m = f4_xfer(tx, rx, io, reset, (int)sizeof(reset), 200000, r, (int)sizeof(r), &framing, &gap);
	f4_hex(hex, r, m, 32);
	say("icespmi: 23f4 HCI_Reset: status %d [%s]\n", f4_cc(r, m, 0x0c03, -1), hex);
	m = f4_xfer(tx, rx, io, build, (int)sizeof(build), 60000, r, (int)sizeof(r), &framing, &gap);
	f4_hex(hex, r, m, 96);
	say("icespmi: 23f4 build info: status %d [%s]\n", f4_cc(r, m, 0xfc00, -1), hex);
	{
		/*
		 * 23f4b PASS test (Linux on this tablet, 1 Nov): the patch version reads 0x6d58 BEFORE and after the download,
		 * so it proves nothing; the build string does: ROM "BTFW.GANGES.2.0-01584-ROM-1" (23f3) -> after the rampatch
		 * Linux reads "BTFW.BRAHMA.2.0.1-00204-PATCHZ-...". EDL 0x20 reply: 04 0e plen 01 00 fc cresp 20 len string.
		 */
		char txt[97];
		int k = 0, at = -1;
		for (int i = 0; i + 9 < m; i++) {
			if (r[i] == 0x04 && r[i + 1] == 0x0e && r[i + 7] == 0x20) {
				at = i + 9;
				break;
			}
		}
		for (int i = at; at >= 0 && i < m && k < 96; i++) {
			txt[k++] = (r[i] >= 0x20 && r[i] < 0x7f) ? (char)r[i] : '.';
		}
		txt[k] = 0;
		patched = strnstr(txt, "BRAHMA", sizeof(txt)) != NULL;
		say("icespmi: 23f4b build string \"%s\" -> %s\n", txt, patched ? "PATCHED (BTFW.BRAHMA, as Linux after the download)" :
		    "NOT the patched build (ROM string or none)");
	}
	{
		/* 23f4b: the version again after the download (23f3 before it: product 0x21, patch 0x6d58, ROM 0x0200) */
		static const uint8_t ver[] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
		m = f4_xfer(tx, rx, io, ver, (int)sizeof(ver), 60000, r, (int)sizeof(r), &framing, &gap);
		st = f4_cc(r, m, 0xfc00, 0x19);
		f4_hex(hex, r, m, 32);
		for (int i = 0; st == 0 && i + 20 < m; i++) {
			if (r[i] == 0x04 && r[i + 1] == 0x0e && r[i + 7] == 0x19) {
				say("icespmi: 23f4b version after the download: product %#x patch %#x ROM %#x SoC %#x (before: 0x21 / 0x6d58 / "
				    "0x200 / 0x40210200)\n", (uint32_t)r[i + 9] | (uint32_t)r[i + 10] << 8 | (uint32_t)r[i + 11] << 16 |
				    (uint32_t)r[i + 12] << 24, (uint32_t)r[i + 13] | (uint32_t)r[i + 14] << 8,
				    (uint32_t)r[i + 15] | (uint32_t)r[i + 16] << 8, (uint32_t)r[i + 17] | (uint32_t)r[i + 18] << 8 |
				    (uint32_t)r[i + 19] << 16 | (uint32_t)r[i + 20] << 24);
				break;
			}
		}
		say("icespmi: 23f4b QCA version (EDL 0x19) after the download: status %d [%s]\n", st, hex);
	}
	m = f4_xfer(tx, rx, io, lver, (int)sizeof(lver), 60000, r, (int)sizeof(r), &framing, &gap);
	st = f4_cc(r, m, 0x1001, -1);
	f4_hex(hex, r, m, 32);
	say("icespmi: 23f4 Read_Local_Version: status %d [%s]\n", st, hex);
	f4_ok = st == 0 && patched;
	say("icespmi: 23f4 %s\n", st == 0 && patched ? "PASS (rampatch + NVM taken: build BTFW.BRAHMA, the controller answers HCI)" :
	    st == 0 ? "NOT PASSED: HCI answers but the build string is not the patched one" : "ended (see above)");
}

/* 23h: one command over the engine, its reply logged; the status of a command complete for opcode (rtype if >= 0) */
static int
h_cmd(const char *name, const uint8_t *b, int n, uint32_t cap_us, int opcode, int rtype)
{
	uint8_t r[96];
	char hex[96 * 3 + 1];
	int m, st, framing = 0;
	uint32_t gap = 0;

	m = f4_xfer2(0, 0, 0, b, n, NULL, 0, cap_us, r, (int)sizeof(r), &framing, &gap);
	st = opcode >= 0 ? f4_cc(r, m, (uint16_t)opcode, rtype) : -1;
	f4_hex(hex, r, m, 40);
	say("icegeni: 23h %s: %s, %d bytes [%s] status %d\n", name, framing < 0 ? "TX FAILED" : "sent", m, hex, st);
	return st;
}

/* the SE registers 23h / 23h0b write, saved first and put back as found */
static const uint32_t h_regs[] = { 0x28, 0xe30, 0x24, 0xe1c, 0x258, 0xe18, 0x810, 0x814, 0x614, 0x644, 0x260, 0x264, 0x284,
	                           0x288, 0x25c, 0x2a4, 0x280, 0x2a8, 0x268, 0x28c, 0x26c, 0x294, 0x22c, 0x7c, 0x48, 0x4c, 0x2ac };
#define H_NREGS         (sizeof(h_regs) / sizeof(h_regs[0]))

/* geni_se_init + FIFO mode + 8N1 UART at 115200, CTS ignored, RFR automatic, loopback = SE_UART_LOOPBACK_CFG */
static bool
h_setup(uint32_t *saved, uint32_t loopback)
{
	for (unsigned i = 0; i < H_NREGS; i++) {
		saved[i] = io_rd(h_se, h_regs[i]);
	}
	h_w(0x634, 1u << 1);                    /* S_GENI_CMD_ABORT: no read left running */
	delay(1000);
	h_w(0xe18, 0);
	h_w(0x618, 0xffffffffu);
	h_w(0x648, 0xffffffffu);
	h_w(0xc44, 0xffffffffu);
	h_w(0xd44, 0xffffffffu);
	h_w(0x28, io_rd(h_se, 0x28) | 0x7fu);
	h_w(0xe30, io_rd(h_se, 0xe30) | 0xfu);
	h_w(0x24, 0x7fu);
	h_w(0x20, 1u);                          /* FORCE_DEFAULT */
	h_w(0xe1c, io_rd(h_se, 0xe1c) | 0xfu);
	h_w(0x258, io_rd(h_se, 0x258) & ~1u);   /* FIFO mode */
	h_w(0x810, 2);
	h_w(0x814, h_rxdepth - 2);
	h_w(0x614, io_rd(h_se, 0x614) | 0x31u);
	h_w(0x644, io_rd(h_se, 0x644) | 0x21u);
	h_w(0x260, 0xf);
	h_w(0x264, 0);
	h_w(0x284, 0xf);
	h_w(0x288, 0);
	h_w(0x25c, 1u << 1);
	h_w(0x2a4, 0);
	h_w(0x280, 0);
	h_w(0x2a8, 0);
	h_w(0x268, 8);
	h_w(0x28c, 8);
	h_w(0x26c, 0);
	h_w(0x294, 16 * 10);
	h_w(0x22c, loopback);
	h_w(0x2ac, 0);                          /* RFR automatic */
	if (!h_baud(115200)) {
		return false;
	}
	h_w(0x630, 1u << 27);                   /* S: UART_START_READ */
	return true;
}

static void
h_restore(const uint32_t *saved)
{
	h_w(0x634, 1u << 1);                    /* S abort */
	h_w(0x604, 1u << 2);                    /* M cancel */
	delay(1000);
	h_w(0x618, 0xffffffffu);
	h_w(0x648, 0xffffffffu);
	for (unsigned i = 0; i < H_NREGS; i++) {
		h_w(h_regs[i], saved[i]);
	}
	h_rcg_restore();
}

/*
 * 23h0b (icegeni=4): SE5 in internal loopback (SE_UART_LOOPBACK_CFG = RX_TX_SORTED | CTS_RTS_SORTED, Linux's TIOCM_LOOP
 * value), bt-enable untouched, pads NOT muxed (they stay plain GPIOs): 16 bytes at 115200 and again at 3.2 Mbaud must
 * come back equal; every SE register put back as found, the s5 vote as found. The staged bring-up of the ios-v60
 * notes (read-only -> loopback -> one command); approach only.
 */
static void
h_loop(void)
{
	static const uint8_t pat[16] = { 0x01, 0x03, 0x0c, 0x00, 0x55, 0xaa, 0x00, 0xff, 0x0f, 0xf0, 0x31, 0x48, 0xfc, 0x7e, 0x80, 0x11 };
	uint32_t saved[H_NREGS], vote0 = 0;
	vm_offset_t gcc = ml_io_map_unmappable(GCC_PA, 0xb0000, VM_WIMG_IO);
	int proto = h0_probe(true, &vote0);
	uint8_t r[64];

	if (proto != 2 || gcc == 0 || h_txdepth == 0 || h_rxdepth < 4) {
		say("icegeni: 23h0b REFUSED: protocol %d (UART = 2), depths %u / %u: nothing written to the SE\n", proto, h_txdepth,
		    h_rxdepth);
	} else {
		bool ok = h_setup(saved, 3);
		static const uint32_t bauds[2] = { 115200, 3200000 };
		for (int k = 0; ok && k < 2; k++) {
			int m;
			char hex[64 * 3 + 1];
			if (k == 1 && !h_baud(bauds[k])) {
				break;
			}
			m = h_rx(2000, r, (int)sizeof(r));     /* drain */
			if (!h_tx(pat, (int)sizeof(pat), NULL, 0)) {
				say("icegeni: 23h0b %u baud: TX failed\n", bauds[k]);
				continue;
			}
			m = 0;
			{
				uint64_t dl, t0 = mach_absolute_time();
				nanoseconds_to_absolutetime(20000000ull, &dl);
				while (m < (int)sizeof(pat) && mach_absolute_time() - t0 < dl) {
					while (m < (int)sizeof(r) && (io_rd(h_se, 0x804) & 0x1ffffffu)) {
						r[m++] = (uint8_t)io_rd(h_se, 0x780);
					}
				}
			}
			f4_hex(hex, r, m, 64);
			say("icegeni: 23h0b %u baud loopback: sent 16, got %d [%s] -> %s\n", bauds[k], m, hex,
			    m == (int)sizeof(pat) && memcmp(r, pat, sizeof(pat)) == 0 ? "PASS" : "FAIL");
		}
		h_restore(saved);
		say("icegeni: 23h0b SE5 registers put back as found (%u); LOOPBACK_CFG %08x\n", (unsigned)H_NREGS, io_rd(h_se, 0x22c));
	}
	if (gcc != 0 && !((vote0 >> 17) & 1)) {
		*(volatile uint32_t *)(gcc + 0x52018) = vote0;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icegeni: gcc 0x52018 put back %08x (read back %08x)\n", vote0, io_rd(gcc, 0x52018));
	}
}

/*
 * 23rp2a (icegeni_hci=1): the first step of the bluetoothd transport (23rp2 / ios-apollo 23ap4 shims): after the
 * firmware is in (23h3), the standard HCI init reads a host stack does, over the engine at 3.2 Mbaud, each reply
 * logged in full - the facts the shim must answer or patch (Supported Commands bitmap, LMP / LE features, buffer
 * sizes, LE data length). Reads only (HCI informational / LE read commands). Read_BD_ADDR: status and "set / zero"
 * only - the address itself (unit data) is never logged.
 */
static void
h_hci_probe(void)
{
	static const struct {
		const char *name;
		uint8_t cmd[5];
		int len;
		uint16_t op;
	} c[] = {
		{ "Read_Local_Version", { 0x01, 0x01, 0x10, 0x00 }, 4, 0x1001 },
		{ "Read_Local_Supported_Commands", { 0x01, 0x02, 0x10, 0x00 }, 4, 0x1002 },
		{ "Read_Local_Supported_Features", { 0x01, 0x03, 0x10, 0x00 }, 4, 0x1003 },
		{ "Read_Local_Extended_Features p1", { 0x01, 0x04, 0x10, 0x01, 0x01 }, 5, 0x1004 },
		{ "Read_Buffer_Size", { 0x01, 0x05, 0x10, 0x00 }, 4, 0x1005 },
		{ "LE_Read_Buffer_Size", { 0x01, 0x02, 0x20, 0x00 }, 4, 0x2002 },
		{ "LE_Read_Local_Supported_Features", { 0x01, 0x03, 0x20, 0x00 }, 4, 0x2003 },
		{ "LE_Read_Maximum_Data_Length", { 0x01, 0x2f, 0x20, 0x00 }, 4, 0x202f },
		{ "LE_Read_Number_of_Supported_Advertising_Sets", { 0x01, 0x3b, 0x20, 0x00 }, 4, 0x203b },
	};
	static const uint8_t bdaddr[] = { 0x01, 0x09, 0x10, 0x00 };
	uint8_t r[96];
	char hex[96 * 3 + 1];
	int m, st, framing = 0;
	uint32_t gap = 0;

	for (unsigned i = 0; i < sizeof(c) / sizeof(c[0]); i++) {
		m = f4_xfer2(0, 0, 0, c[i].cmd, c[i].len, NULL, 0, 100000, r, (int)sizeof(r), &framing, &gap);
		st = f4_cc(r, m, c[i].op, -1);
		f4_hex(hex, r, m, 96);
		say("icegeni: 23rp2a %s: status %d, %d bytes [%s]\n", c[i].name, st, m, hex);
	}
	m = f4_xfer2(0, 0, 0, bdaddr, (int)sizeof(bdaddr), NULL, 0, 100000, r, (int)sizeof(r), &framing, &gap);
	st = f4_cc(r, m, 0x1009, -1);
	{
		bool set = false;
		for (int i = 0; i + 12 < m; i++) {
			if (r[i] == 0x04 && r[i + 1] == 0x0e && r[i + 4] == 0x09 && r[i + 5] == 0x10) {
				for (int k = 0; k < 6; k++) {
					set = set || r[i + 7 + k] != 0;
				}
				break;
			}
		}
		say("icegeni: 23rp2a Read_BD_ADDR: status %d, address %s (not logged)\n", st, set ? "set" : "zero / none");
	}
}

/*
 * ---- 23bt1 / 23bt2 (icegeni_bt=1 / 2, with icegeni=3 icewifi=2 icespmi=3): the controller fully up after 23h3's
 * firmware load, HCI only, over the engine at 3.2 Mbaud (CTS as 23h3 set it). Order as a host stack's init (BlueZ
 * hci_init1-4 subset; Bluetooth Core spec Vol 4 Part E for the opcodes / parameters, nothing copied):
 *   HCI_Reset; Set_Event_Mask (the common default ff ff fb ff 07 f8 bf 3d, LE Meta bit 61 on); LE_Set_Event_Mask (spec
 *   default 0x1f, LE Advertising Report on); Read_BD_ADDR (only the last two bytes logged, the rest masked);
 *   Read_Local_Version; Read_Local_Supported_Features; LE_Read_Local_Supported_Features; Read_Buffer_Size;
 *   LE_Read_Buffer_Size; Write_Scan_Enable 0 (no inquiry / page scan); LE_Set_Scan_Parameters PASSIVE (type 0,
 *   interval = window = 60 ms, public own address, accept all); LE_Set_Scan_Enable 1 (duplicates not filtered).
 * NO command here makes the radio transmit: a passive scan sends no SCAN_REQ; no advertising, inquiry, page,
 * connection or test-mode command is sent. Advertising reports are only COUNTED: reports, distinct addresses (64-bit
 * hashes kept in memory, never logged), event / address types, an RSSI histogram. Never an address, a name or AD data.
 *   23bt1: one 10 s passive scan, LE_Set_Scan_Enable 0, HCI_Reset.
 *   23bt2: soak, 120 s: one read every 100 ms (5 informational reads in turn) and in every 20 s a passive scan window
 *   from 5 s to 15 s. Counted: UART errors (S_IRQ RX overrun / GP0 parity / GP1 rx error / GP2-3 break / FIFO read
 *   error, M_IRQ TX errors), CTS stalls (TX longer than 1 ms; TX stuck = h_tx cancelled), timeouts (no Command
 *   Complete / Status in 100 ms), lost or damaged events (stray bytes, malformed events, unexpected or late Command
 *   Complete, Data Buffer Overflow, Hardware Error) -> STABLE / MARGINAL / UNSTABLE.
 * RX: the FIFO is drained while bytes come; after 300 us without a byte the thread sleeps 1 ms. RFR is automatic
 * (watermark depth - 2), so the chip is held off meanwhile and no byte is lost on our side; the largest FIFO fill is
 * logged. The S / M error interrupt-enable bits are set (registers 0x644 / 0x614 are in h_regs: put back as found).
 */
#define HB_S_ERR        ((1u << 9) | (1u << 10) | (1u << 11) | (1u << 12) | (1u << 24) | (1u << 25))
#define HB_M_ERR        ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 26) | (1u << 27))

static struct {
	uint32_t ev, cc, cs, nop, stray, malformed, unexpected, hwerr, bufovf, vendor, other, le_other;
	uint32_t adv, adv_et[6], adv_pub, adv_rand, rssi[8];
	uint32_t s_ovr, s_par, s_rxerr, s_brk, s_rderr, m_err, tx_fail, tx_slow, tx_max_us, fifo_max, cts_holds;
	uint32_t sent, ok, bad_status, timeout, lat[5], lat_max_us;
} hb;
static uint64_t hb_seen[1024];
static uint32_t hb_distinct;
static bool hb_full, hb_cts_was_off;
static uint8_t hb_buf[260];
static int hb_n;
static uint16_t hb_want;                /* the opcode waited for, 0 = none */
static int hb_st;                       /* its status, -1 = not yet */
static uint8_t hb_reply[64];            /* its return parameters (Num_HCI_Command_Packets, opcode, status, ...) */
static int hb_rlen;

static void
hb_seen_add(uint8_t at, const uint8_t *a)
{
	uint64_t h = 1469598103934665603ull;

	h = (h ^ at) * 1099511628211ull;
	for (int i = 0; i < 6; i++) {
		h = (h ^ a[i]) * 1099511628211ull;
	}
	if (h == 0) {
		h = 1;
	}
	for (unsigned i = 0, s = (unsigned)(h & 1023u); i < 1024; i++, s = (s + 1) & 1023u) {
		if (hb_seen[s] == h) {
			return;
		}
		if (hb_seen[s] == 0) {
			hb_seen[s] = h;
			hb_distinct++;
			return;
		}
	}
	hb_full = true;
}

/* one whole H4 event in e (04, code, length, parameters) */
static void
hb_event(const uint8_t *e)
{
	uint8_t ev = e[1], plen = e[2];
	const uint8_t *p = e + 3;

	hb.ev++;
	if (ev == 0x0e || ev == 0x0f) {
		uint16_t op;
		int st;
		if ((ev == 0x0e && plen < 3) || (ev == 0x0f && plen < 4)) {
			hb.malformed++;
			return;
		}
		if (ev == 0x0e) {
			hb.cc++;
			op = (uint16_t)(p[1] | p[2] << 8);
			st = plen >= 4 ? p[3] : 0;
		} else {
			hb.cs++;
			op = (uint16_t)(p[2] | p[3] << 8);
			st = p[0];
		}
		if (op == 0) {
			hb.nop++;                           /* command credits only */
			return;
		}
		if (hb_want != 0 && op == hb_want && hb_st < 0) {
			hb_st = st;
			hb_rlen = (int)plen < (int)sizeof(hb_reply) ? (int)plen : (int)sizeof(hb_reply);
			memcpy(hb_reply, p, (size_t)hb_rlen);
		} else {
			hb.unexpected++;
		}
		return;
	}
	if (ev == 0x3e) {
		int num, off = 2;
		if (plen < 2 || p[0] != 0x02) {
			hb.le_other++;
			return;
		}
		num = p[1];
		for (int k = 0; k < num; k++) {
			uint8_t et, at, dl;
			int8_t rssi;
			if (off + 9 > plen) {
				hb.malformed++;
				break;
			}
			et = p[off];
			at = p[off + 1];
			dl = p[off + 8];
			if (off + 9 + dl + 1 > plen) {
				hb.malformed++;
				break;
			}
			rssi = (int8_t)p[off + 9 + dl];
			hb.adv++;
			hb.adv_et[et < 5 ? et : 5]++;
			if (at & 1) {
				hb.adv_rand++;
			} else {
				hb.adv_pub++;
			}
			hb.rssi[rssi == 127 ? 7 : rssi >= -40 ? 0 : rssi >= -50 ? 1 : rssi >= -60 ? 2 : rssi >= -70 ? 3 :
			    rssi >= -80 ? 4 : rssi >= -90 ? 5 : 6]++;
			hb_seen_add(at, p + off + 2);
			off += 10 + dl;
		}
		return;
	}
	if (ev == 0x10) {
		if (hb.hwerr++ < 3) {
			say("icegeni: 23bt HARDWARE ERROR event, code %#x\n", plen >= 1 ? p[0] : 0xffu);
		}
		return;
	}
	if (ev == 0x1a) {
		hb.bufovf++;
		return;
	}
	if (ev == 0xff) {
		if (hb.vendor++ < 3) {
			say("icegeni: 23bt vendor event, %u bytes, first %02x\n", plen, plen >= 1 ? p[0] : 0);
		}
		return;
	}
	if (hb.other++ < 5) {
		say("icegeni: 23bt event %#x, %u bytes (not expected)\n", ev, plen);
	}
}

static void
hb_byte(uint8_t b)
{
	if (hb_n == 0 && b != 0x04) {
		hb.stray++;
		return;
	}
	hb_buf[hb_n++] = b;
	if (hb_n == 2 && (b == 0 || (b > 0x58 && b != 0xff))) {
		/* not an event code: the 04 was a stray byte (resync) */
		hb.stray++;
		hb_n = 0;
		if (b == 0x04) {
			hb_buf[hb_n++] = b;
		}
		return;
	}
	if (hb_n >= 3 && hb_n == 3 + hb_buf[2]) {
		hb_event(hb_buf);
		hb_n = 0;
	}
}

/* drain RX for up to us microseconds (to the first reply for hb_want when stop), counting the engine's errors */
static void
hb_pump(uint32_t us, bool stop)
{
	uint64_t dl, idle, t0 = mach_absolute_time(), last = t0, now;

	nanoseconds_to_absolutetime((uint64_t)us * 1000ull, &dl);
	nanoseconds_to_absolutetime(300000ull, &idle);
	for (;;) {
		uint32_t fill = io_rd(h_se, 0x804) & 0x1ffffffu, s;
		bool got = fill != 0, off;
		if (fill > hb.fifo_max) {
			hb.fifo_max = fill;
		}
		while (io_rd(h_se, 0x804) & 0x1ffffffu) {
			hb_byte((uint8_t)io_rd(h_se, 0x780));
		}
		s = io_rd(h_se, 0x640) & HB_S_ERR;
		if (s) {
			hb.s_par += (s >> 9) & 1;
			hb.s_rxerr += (s >> 10) & 1;
			hb.s_brk += ((s >> 11) | (s >> 12)) & 1;
			hb.s_rderr += (s >> 24) & 1;
			hb.s_ovr += (s >> 25) & 1;
			h_w(0x648, s);
		}
		off = (io_rd(h_se, 0x908) >> 1) & 1;
		if (off && !hb_cts_was_off) {
			hb.cts_holds++;
		}
		hb_cts_was_off = off;
		if (stop && hb_st >= 0) {
			return;
		}
		now = mach_absolute_time();
		if (now - t0 >= dl) {
			return;
		}
		if (got) {
			last = now;
		} else if (now - last > idle) {
			IOSleep(1);
		}
	}
}

/* one command; its status (-1 no reply within cap_us, -2 TX failed); the return parameters in hb_reply */
static int
hb_cmd(const uint8_t *b, int n, uint32_t cap_us)
{
	uint64_t t0, el;
	uint32_t me;

	hb_want = (uint16_t)(b[1] | b[2] << 8);
	hb_st = -1;
	hb_rlen = 0;
	hb.sent++;
	t0 = mach_absolute_time();
	if (!h_tx(b, n, NULL, 0)) {
		hb.tx_fail++;
		hb_want = 0;
		return -2;
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
	if (el / 1000 > hb.tx_max_us) {
		hb.tx_max_us = (uint32_t)(el / 1000);
	}
	if (el > 1000000ull) {
		hb.tx_slow++;
	}
	me = io_rd(h_se, 0x610) & HB_M_ERR;
	if (me) {
		hb.m_err++;
		h_w(0x618, me);
	}
	hb_pump(cap_us, true);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
	hb_want = 0;
	if (hb_st < 0) {
		hb.timeout++;
		return -1;
	}
	if (el / 1000 > hb.lat_max_us) {
		hb.lat_max_us = (uint32_t)(el / 1000);
	}
	hb.lat[el < 1000000ull ? 0 : el < 2000000ull ? 1 : el < 5000000ull ? 2 : el < 10000000ull ? 3 : 4]++;
	if (hb_st != 0) {
		hb.bad_status++;
	} else {
		hb.ok++;
	}
	return hb_st;
}

/* a bring-up step, logged: status and the first logb return bytes (0: none) */
static int
hb_step(const char *name, const uint8_t *b, int n, int logb)
{
	char hex[24 * 3 + 1];
	int st = hb_cmd(b, n, 200000);

	f4_hex(hex, hb_reply, logb && hb_rlen > 0 ? hb_rlen : 0, logb < 24 ? logb : 24);
	say("icegeni: 23bt %s: status %d%s [%s]\n", name, st, st == -1 ? " (TIMEOUT)" : st == -2 ? " (TX FAILED)" : "", hex);
	return st;
}

static const uint8_t hb_c_reset[] = { 0x01, 0x03, 0x0c, 0x00 };
static const uint8_t hb_c_lver[] = { 0x01, 0x01, 0x10, 0x00 };
static const uint8_t hb_c_feat[] = { 0x01, 0x03, 0x10, 0x00 };
static const uint8_t hb_c_lefeat[] = { 0x01, 0x03, 0x20, 0x00 };
static const uint8_t hb_c_buf[] = { 0x01, 0x05, 0x10, 0x00 };
static const uint8_t hb_c_lebuf[] = { 0x01, 0x02, 0x20, 0x00 };
static const uint8_t hb_c_scan_on[] = { 0x01, 0x0c, 0x20, 0x02, 0x01, 0x00 };
static const uint8_t hb_c_scan_off[] = { 0x01, 0x0c, 0x20, 0x02, 0x00, 0x00 };

static void
hb_scan_log(const char *what)
{
	say("icegeni: 23bt %s: %u advertising reports, %u distinct addresses%s (%u public-type / %u random-type reports; random "
	    "addresses rotate, so not a device count); types ADV_IND %u DIRECT %u SCAN_IND %u NONCONN %u SCAN_RSP %u other %u\n",
	    what, hb.adv, hb_distinct, hb_full ? "+ (table full)" : "", hb.adv_pub, hb.adv_rand, hb.adv_et[0], hb.adv_et[1],
	    hb.adv_et[2], hb.adv_et[3], hb.adv_et[4], hb.adv_et[5]);
	say("icegeni: 23bt %s RSSI dBm: >=-40 %u, -41..-50 %u, -51..-60 %u, -61..-70 %u, -71..-80 %u, -81..-90 %u, <-90 %u, "
	    "n/a %u\n", what, hb.rssi[0], hb.rssi[1], hb.rssi[2], hb.rssi[3], hb.rssi[4], hb.rssi[5], hb.rssi[6], hb.rssi[7]);
}

static void
hb_link_log(const char *what)
{
	say("icegeni: 23bt %s link: commands %u ok %u bad status %u TIMEOUTS %u; events %u (CC %u CS %u credits %u LE other %u "
	    "vendor %u other %u); stray bytes %u, malformed %u, unexpected / late CC %u, HW error %u, buffer overflow %u\n", what,
	    hb.sent, hb.ok, hb.bad_status, hb.timeout, hb.ev, hb.cc, hb.cs, hb.nop, hb.le_other, hb.vendor, hb.other, hb.stray,
	    hb.malformed, hb.unexpected, hb.hwerr, hb.bufovf);
	say("icegeni: 23bt %s UART: RX overrun %u, parity %u, rx error %u, break %u, FIFO read error %u, M TX errors %u; TX "
	    "failed (stuck) %u, CTS stalls (TX > 1 ms) %u, longest TX %u us, CTS holds seen %u; RX FIFO max fill %u of %u; "
	    "reply latency <1 ms %u, <2 %u, <5 %u, <10 %u, >=10 %u, max %u us\n", what, hb.s_ovr, hb.s_par, hb.s_rxerr, hb.s_brk,
	    hb.s_rderr, hb.m_err, hb.tx_fail, hb.tx_slow, hb.tx_max_us, hb.cts_holds, hb.fifo_max, h_rxdepth, hb.lat[0],
	    hb.lat[1], hb.lat[2], hb.lat[3], hb.lat[4], hb.lat_max_us);
}

/* the bring-up of 23bt1 / 23bt2; true when every step answered status 0 */
static bool
hb_bringup(void)
{
	static const uint8_t evmask[] = { 0x01, 0x01, 0x0c, 0x08, 0xff, 0xff, 0xfb, 0xff, 0x07, 0xf8, 0xbf, 0x3d };
	static const uint8_t leevmask[] = { 0x01, 0x01, 0x20, 0x08, 0x1f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00 };
	static const uint8_t bdaddr[] = { 0x01, 0x09, 0x10, 0x00 };
	static const uint8_t wscan0[] = { 0x01, 0x1a, 0x0c, 0x01, 0x00 };
	static const uint8_t scanpar[] = { 0x01, 0x0b, 0x20, 0x07, 0x00, 0x60, 0x00, 0x60, 0x00, 0x00, 0x00 };
	int bad = 0, st;

	bad += hb_step("HCI_Reset", hb_c_reset, (int)sizeof(hb_c_reset), 0) != 0;
	bad += hb_step("Set_Event_Mask (LE Meta on)", evmask, (int)sizeof(evmask), 0) != 0;
	bad += hb_step("LE_Set_Event_Mask 0x1f", leevmask, (int)sizeof(leevmask), 0) != 0;
	st = hb_cmd(bdaddr, (int)sizeof(bdaddr), 200000);
	bad += st != 0;
	if (st == 0 && hb_rlen >= 10) {
		say("icegeni: 23bt Read_BD_ADDR: status 0, address **:**:**:**:%02x:%02x (masked)\n", hb_reply[5], hb_reply[4]);
	} else {
		say("icegeni: 23bt Read_BD_ADDR: status %d, %d bytes\n", st, hb_rlen);
	}
	st = hb_cmd(hb_c_lver, (int)sizeof(hb_c_lver), 200000);
	bad += st != 0;
	if (st == 0 && hb_rlen >= 12) {
		say("icegeni: 23bt Read_Local_Version: HCI %#x rev %#x, LMP %#x subversion %#x, manufacturer %#x\n", hb_reply[4],
		    hb_reply[5] | hb_reply[6] << 8, hb_reply[7], hb_reply[10] | hb_reply[11] << 8, hb_reply[8] | hb_reply[9] << 8);
	} else {
		say("icegeni: 23bt Read_Local_Version: status %d\n", st);
	}
	st = hb_step("Read_Local_Supported_Features", hb_c_feat, (int)sizeof(hb_c_feat), 12);
	bad += st != 0;
	if (st == 0 && hb_rlen >= 12) {
		say("icegeni: 23bt LMP features: LE supported (controller) %u, BR/EDR not supported %u, simultaneous LE + BR/EDR %u\n",
		    (hb_reply[8] >> 6) & 1, (hb_reply[8] >> 5) & 1, (hb_reply[10] >> 1) & 1);
	}
	bad += hb_step("LE_Read_Local_Supported_Features", hb_c_lefeat, (int)sizeof(hb_c_lefeat), 12) != 0;
	st = hb_cmd(hb_c_buf, (int)sizeof(hb_c_buf), 200000);
	bad += st != 0;
	if (st == 0 && hb_rlen >= 11) {
		say("icegeni: 23bt Read_Buffer_Size: ACL %u bytes x %u, SCO %u bytes x %u\n", hb_reply[4] | hb_reply[5] << 8,
		    hb_reply[7] | hb_reply[8] << 8, hb_reply[6], hb_reply[9] | hb_reply[10] << 8);
	} else {
		say("icegeni: 23bt Read_Buffer_Size: status %d\n", st);
	}
	st = hb_cmd(hb_c_lebuf, (int)sizeof(hb_c_lebuf), 200000);
	bad += st != 0;
	if (st == 0 && hb_rlen >= 7) {
		say("icegeni: 23bt LE_Read_Buffer_Size: LE ACL %u bytes x %u%s\n", hb_reply[4] | hb_reply[5] << 8, hb_reply[6],
		    hb_reply[4] == 0 && hb_reply[5] == 0 ? " (shared with BR/EDR)" : "");
	} else {
		say("icegeni: 23bt LE_Read_Buffer_Size: status %d\n", st);
	}
	bad += hb_step("Write_Scan_Enable 0 (no inquiry / page scan)", wscan0, (int)sizeof(wscan0), 0) != 0;
	bad += hb_step("LE_Set_Scan_Parameters PASSIVE 60/60 ms", scanpar, (int)sizeof(scanpar), 0) != 0;
	say("icegeni: 23bt bring-up %s (%d steps not status 0)\n", bad ? "INCOMPLETE" : "complete", bad);
	return bad == 0;
}

static void
hb_soak(void)
{
	static const uint8_t *const rd[5] = { hb_c_lver, hb_c_buf, hb_c_lebuf, hb_c_feat, hb_c_lefeat };
	uint64_t t0, tick, now, el;
	uint32_t windows = 0, scan_bad = 0;
	bool scanning = false;
	int k = 0, st;

	nanoseconds_to_absolutetime(100000000ull, &tick);
	say("icegeni: 23bt2 soak: 120 s, one read every 100 ms, passive scan from 5 to 15 s of every 20 s\n");
	t0 = mach_absolute_time();
	for (uint32_t i = 0; i < 1200; i++) {
		if (i % 200 == 50) {
			st = hb_cmd(hb_c_scan_on, (int)sizeof(hb_c_scan_on), 100000);
			scanning = st == 0;
			scan_bad += st != 0;
			windows++;
		} else if (i % 200 == 150 && scanning) {
			st = hb_cmd(hb_c_scan_off, (int)sizeof(hb_c_scan_off), 100000);
			if (st == 0) {
				scanning = false;
			}
			scan_bad += st != 0;
		} else {
			(void)hb_cmd(rd[k], 4, 100000);
			k = (k + 1) % 5;
		}
		now = mach_absolute_time();
		if (now < t0 + (uint64_t)(i + 1) * tick) {
			absolutetime_to_nanoseconds(t0 + (uint64_t)(i + 1) * tick - now, &el);
			hb_pump((uint32_t)(el / 1000), false);
		}
		if (i % 200 == 199) {
			say("icegeni: 23bt2 at %u s: commands %u ok %u timeouts %u TX failed %u CTS stalls %u, UART errors %u, stray %u, "
			    "malformed %u, unexpected %u, reports %u\n", (i + 1) / 10, hb.sent, hb.ok, hb.timeout, hb.tx_fail, hb.tx_slow,
			    hb.s_ovr + hb.s_par + hb.s_rxerr + hb.s_brk + hb.s_rderr + hb.m_err, hb.stray, hb.malformed, hb.unexpected,
			    hb.adv);
		}
		if (hb.tx_fail >= 5) {
			say("icegeni: 23bt2 soak STOPPED at %u s: 5 TX failures (the chip holds CTS)\n", i / 10);
			break;
		}
	}
	if (scanning) {
		(void)hb_cmd(hb_c_scan_off, (int)sizeof(hb_c_scan_off), 200000);
	}
	hb_pump(50000, false);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
	say("icegeni: 23bt2 soak took %llu ms, %u scan windows (%u scan on / off not status 0)\n", el / 1000000, windows,
	    scan_bad);
	hb_scan_log("23bt2 scans");
	hb_link_log("23bt2");
	{
		uint32_t uart = hb.s_ovr + hb.s_par + hb.s_rxerr + hb.s_brk + hb.s_rderr + hb.m_err;
		uint32_t dmg = hb.timeout + hb.bad_status + hb.stray + hb.malformed + hb.unexpected + hb.bufovf + uart + scan_bad;
		const char *v = hb.hwerr == 0 && hb.tx_fail == 0 && dmg == 0 ? "STABLE" :
		    hb.hwerr == 0 && hb.tx_fail == 0 && dmg <= 3 ? "MARGINAL" : "UNSTABLE";
		say("icegeni: 23bt2 VERDICT %s: %u commands, lost replies (timeouts) %u, UART errors %u, CTS stalls %u, TX stuck %u, "
		    "damaged / unexpected events %u, HW errors %u\n", v, hb.sent, hb.timeout, uart, hb.tx_slow, hb.tx_fail,
		    hb.stray + hb.malformed + hb.unexpected + hb.bufovf, hb.hwerr);
	}
}

static void
h_bt_up(int level)
{
	bool up;
	int st;

	memset(&hb, 0, sizeof(hb));
	memset(hb_seen, 0, sizeof(hb_seen));
	hb_distinct = 0;
	hb_full = hb_cts_was_off = false;
	hb_n = 0;
	h_w(0x644, io_rd(h_se, 0x644) | HB_S_ERR);
	h_w(0x614, io_rd(h_se, 0x614) | HB_M_ERR);
	h_w(0x648, HB_S_ERR);
	h_w(0x618, HB_M_ERR);
	hb_pump(20000, false);
	say("icegeni: 23bt%d start (HCI only, passive scan, no transmit command); %u bytes left over from the download\n", level,
	    hb.stray + hb.ev);
	memset(&hb, 0, sizeof(hb));
	up = hb_bringup();
	if (!up) {
		say("icegeni: 23bt%d no scan: the bring-up was not clean\n", level);
	} else if (level == 1) {
		st = hb_cmd(hb_c_scan_on, (int)sizeof(hb_c_scan_on), 200000);
		say("icegeni: 23bt1 LE_Set_Scan_Enable 1 (passive): status %d\n", st);
		if (st == 0) {
			hb_pump(10000000, false);
			st = hb_cmd(hb_c_scan_off, (int)sizeof(hb_c_scan_off), 500000);
			say("icegeni: 23bt1 LE_Set_Scan_Enable 0: status %d\n", st);
			hb_pump(50000, false);
			up = st == 0;
		} else {
			up = false;
		}
		hb_scan_log("23bt1 10 s scan");
	} else {
		memset(&hb, 0, sizeof(hb));
		hb_soak();
	}
	st = hb_cmd(hb_c_reset, (int)sizeof(hb_c_reset), 500000);
	say("icegeni: 23bt%d final HCI_Reset: status %d\n", level, st);
	if (level == 1) {
		hb_link_log("23bt1");
		say("icegeni: 23bt1 %s\n", up && st == 0 && hb.adv > 0 ? "PASS (controller up; the passive scan heard advertisers; "
		    "nothing transmitted)" : up && st == 0 ? "PARTIAL (every command status 0, but no advertising report: the radio "
		    "receive path is unproven)" : "FAIL (see above)");
	}
}

/*
 * ---- 23bt3 / 23bt3s (scan40; icegeni_bt=3 / 4, with icegeni=3 icewifi=2 icespmi=3): the controller RESIDENT for iOS's
 * bluetoothd. After 23h3's firmware load (f4_ok) the bring-up is NOT put back: bt-enable stays high (f2_bt), gpio16 and
 * the rail / clock votes stay (wifi_power), the pads stay on qup3_se5, SE5 stays a 3.2 Mbaud UART with CTS / RFR flow
 * control, the S5 RCG and the S5 branch vote stay. Then: HCI_Reset, Read_BD_ADDR -> RedwoodBT's local-mac-address
 * (the 'bluetooth' service bluetoothd's FindLocalMacAddress reads; display order; only the last two bytes are ever
 * logged), and the Xiaomi port's transport (hakios_dada_wifi.c: /dev/uart.bluetooth + cu.bluetooth, the kernel control
 * com.apple.uart.sk.bluetooth, the Skywalk nexus of hakios_dada_btsk.c, the Broadcom vendor-command answers, the
 * Supported Commands patch) is bound to this engine: hakios_bt_bind_uart(hr_tx), and our pump thread feeds the chip's
 * bytes in with hakios_bt_rx_push. Nothing here makes the radio transmit: no command of ours after the bind; what
 * bluetoothd sends goes to the chip as it is (its vendor commands are answered in hakios_dada_wifi.c and never sent).
 * Monitor, never a parameter byte or an address: every distinct opcode bluetoothd sends (first time), its HCI_Resets
 * and their answers, the radio-relevant commands (scan enable values, LE scan type, advertising / scan enables,
 * inquiry / paging / connection attempts), refusals, commands left without Command Complete / Status for 2 s, the
 * chip's Hardware Error / Data Buffer Overflow events, UART errors (S / M error interrupts), TX stalls, stray bytes,
 * in-band sleep bytes (QCA IBS 0xfd / 0xfe / 0xfc at packet boundaries: answered / honoured, never passed up),
 * advertising reports (counted only) and connection events (counted). 23bt3: a summary every 30 s for 10 min after
 * the bind, then every 5 min. 23bt3s (=4): + a 120 s watch from bluetoothd's first byte, a summary every 10 s and a
 * VERDICT (STABLE / MARGINAL / UNSTABLE).
 * RX: as 23bt2's pump (proven STABLE for 1200 commands): the FIFO drained while bytes come, 1 ms sleeps after 300 us
 * without a byte (2 ms after 1 s quiet); RFR is automatic, so the chip waits meanwhile. The UART read command is
 * restarted only if the S sequencer stopped (GENI_STATUS bit 12 clear).
 */
#include <kern/locks.h>

extern void hakios_bt_bind_uart(bool (*tx)(const uint8_t *p, uint32_t n));
extern void hakios_bt_rx_push(const uint8_t *p, uint32_t n);
extern uint32_t hakios_bt_rx_lost(void);
extern uint32_t hakios_bt_connects(void);
extern void hakios_dada_bt_make_node(void);
extern void RedwoodBTSetAddress(const uint8_t *address);

static int hr_level;                    /* 3 / 4 */
static lck_mtx_t *hr_txlock, *hr_stlock;
static volatile int hr_asleep, hr_acked, hr_wake_req;
static uint64_t hr_t0, hr_first_tx, hr_last_cmd;
static struct {
	uint32_t h_bytes, h_cmd, h_acl, h_sco, h_iso, h_bad, h_reset, tx_fail, tx_slow, tx_max_us, m_err, wakes, wake_noack;
	uint32_t c_bytes, c_ev, c_acl, c_sco, c_iso, stray, ev_odd, ibs_wake, ibs_sleep, ibs_ack, cc, cs, refused, hwerr;
	uint32_t bufovf, vendor, le_adv, le_conn, conn, conn_req, disc, inq_res, ev_other, unanswered, rx_restart, fifo_max;
	uint32_t s_ovr, s_par, s_rxerr, s_brk, s_rderr;
	uint32_t inquiry, create_conn, le_create_conn, name_req, radio_lines, first_reset_st;
	int scan_en, le_scan_type, le_scan_on, le_adv_on, ext_adv_on;
} hr;
static struct {
	uint16_t op;
	uint32_t n;
} hr_ops[128];
static uint32_t hr_nops;
static struct {
	uint16_t op;
	uint64_t t;
} hr_out[8];

static uint32_t
hr_sec(uint64_t abs)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(abs, &ns);
	return (uint32_t)(ns / 1000000000ull);
}

static const char *
hr_name(uint16_t op)
{
	static const struct {
		uint16_t op;
		const char *name;
	} t[] = {
		{ 0x0c03, "HCI_Reset" }, { 0x0c01, "Set_Event_Mask" }, { 0x0c63, "Set_Event_Mask_Page_2" },
		{ 0x0c13, "Write_Local_Name" }, { 0x0c14, "Read_Local_Name" }, { 0x0c18, "Write_Page_Timeout" },
		{ 0x0c1a, "Write_Scan_Enable" }, { 0x0c1c, "Write_Page_Scan_Activity" }, { 0x0c1e, "Write_Inquiry_Scan_Activity" },
		{ 0x0c24, "Write_Class_Of_Device" }, { 0x0c33, "Host_Buffer_Size" }, { 0x0c45, "Write_Inquiry_Mode" },
		{ 0x0c52, "Write_Extended_Inquiry_Response" }, { 0x0c56, "Write_Simple_Pairing_Mode" },
		{ 0x0c5a, "Read_Default_Erroneous_Data_Reporting" }, { 0x0c5b, "Write_Default_Erroneous_Data_Reporting" },
		{ 0x0c6d, "Write_LE_Host_Support" }, { 0x0c7a, "Write_Secure_Connections_Host_Support" },
		{ 0x1001, "Read_Local_Version" }, { 0x1002, "Read_Local_Supported_Commands" }, { 0x1003, "Read_Local_Features" },
		{ 0x1004, "Read_Local_Extended_Features" }, { 0x1005, "Read_Buffer_Size" }, { 0x1009, "Read_BD_ADDR" },
		{ 0x0401, "Inquiry" }, { 0x0402, "Inquiry_Cancel" }, { 0x0403, "Periodic_Inquiry" }, { 0x0405, "Create_Connection" },
		{ 0x0419, "Remote_Name_Request" }, { 0x2001, "LE_Set_Event_Mask" }, { 0x2002, "LE_Read_Buffer_Size" },
		{ 0x2003, "LE_Read_Local_Features" }, { 0x2005, "LE_Set_Random_Address" }, { 0x2006, "LE_Set_Adv_Parameters" },
		{ 0x2008, "LE_Set_Adv_Data" }, { 0x2009, "LE_Set_Scan_Response_Data" }, { 0x200a, "LE_Set_Adv_Enable" },
		{ 0x200b, "LE_Set_Scan_Parameters" }, { 0x200c, "LE_Set_Scan_Enable" }, { 0x200d, "LE_Create_Connection" },
		{ 0x200f, "LE_Read_Accept_List_Size" }, { 0x2010, "LE_Clear_Accept_List" }, { 0x201c, "LE_Read_Supported_States" },
		{ 0x202f, "LE_Read_Max_Data_Length" }, { 0x2024, "LE_Write_Default_Data_Length" }, { 0x2031, "LE_Set_Default_PHY" },
		{ 0x2036, "LE_Set_Ext_Adv_Parameters" }, { 0x2039, "LE_Set_Ext_Adv_Enable" }, { 0x203b, "LE_Read_Num_Adv_Sets" },
		{ 0x2040, "LE_Set_Periodic_Adv_Enable" }, { 0x2041, "LE_Set_Ext_Scan_Parameters" },
		{ 0x2042, "LE_Set_Ext_Scan_Enable" }, { 0x2043, "LE_Ext_Create_Connection" }, { 0x204e, "LE_Set_Privacy_Mode" },
		{ 0x2027, "LE_Add_Device_To_Resolving_List" }, { 0x202d, "LE_Set_Address_Resolution_Enable" },
	};

	for (unsigned i = 0; i < sizeof(t) / sizeof(t[0]); i++) {
		if (t[i].op == op) {
			return t[i].name;
		}
	}
	return (op & 0xfc00) == 0xfc00 ? "(vendor)" : "";
}

/* a Command Complete / Status for op: the oldest outstanding one of that opcode is answered */
static void
hr_answered(uint16_t op)
{
	lck_mtx_lock(hr_stlock);
	for (unsigned i = 0; i < 8; i++) {
		if (hr_out[i].t != 0 && hr_out[i].op == op) {
			hr_out[i].t = 0;
			break;
		}
	}
	lck_mtx_unlock(hr_stlock);
}

/* one of the chip's events, whole: counted (an advertising report only counted, never its address or data) */
static void
hr_event(uint8_t code, uint8_t plen, const uint8_t *p, uint32_t have)
{
	hr.c_ev++;
	if (code == 0x0e || code == 0x0f) {
		uint16_t op;
		int st;

		if ((code == 0x0e && have < 3) || (code == 0x0f && have < 4)) {
			hr.ev_odd++;
			return;
		}
		if (code == 0x0e) {
			hr.cc++;
			op = (uint16_t)(p[1] | p[2] << 8);
			st = have >= 4 && plen >= 4 ? p[3] : 0;
		} else {
			hr.cs++;
			op = (uint16_t)(p[2] | p[3] << 8);
			st = p[0];
		}
		if (op == 0) {
			return;
		}
		hr_answered(op);
		if (st != 0) {
			hr.refused++;
		}
		if (op == 0x0c03 && hr.h_reset <= 12) {
			if (hr.h_reset == 1) {
				hr.first_reset_st = (uint32_t)st;
			}
			say("icebt: the chip answers bluetoothd's HCI_Reset #%u: status %d\n", hr.h_reset, st);
		}
		return;
	}
	switch (code) {
	case 0x10:
		if (hr.hwerr++ < 5) {
			say("icebt: HARDWARE ERROR event from the chip, code %#x\n", have >= 1 ? p[0] : 0xffu);
		}
		break;
	case 0x1a:
		hr.bufovf++;
		break;
	case 0xff:
		hr.vendor++;
		break;
	case 0x3e:
		if (have >= 1 && (p[0] == 0x02 || p[0] == 0x0d || p[0] == 0x0b)) {
			hr.le_adv += have >= 2 ? p[1] : 1;
		} else if (have >= 2 && (p[0] == 0x01 || p[0] == 0x0a)) {
			if (hr.le_conn++ < 5) {
				say("icebt: LE Connection Complete event (status %#x)\n", p[1]);
			}
		} else {
			hr.ev_other++;
		}
		break;
	case 0x03:
		if (hr.conn++ < 5) {
			say("icebt: Connection Complete event (status %#x)\n", have >= 1 ? p[0] : 0xffu);
		}
		break;
	case 0x04:
		hr.conn_req++;
		break;
	case 0x05:
		hr.disc++;
		break;
	case 0x02:
	case 0x22:
	case 0x2f:
		hr.inq_res++;
		break;
	default:
		hr.ev_other++;
		break;
	}
}

/* the H4 framing of the chip's bytes; false for a byte not passed up (in-band sleep byte, stray byte) */
static uint8_t hr_rh[6], hr_rev[16];
static uint32_t hr_rn, hr_rneed, hr_rleft, hr_revn;

static void
hr_rx_done(void)
{
	switch (hr_rh[0]) {
	case 0x04:
		hr_event(hr_rh[1], hr_rh[2], hr_rev, hr_revn);
		break;
	case 0x02:
		hr.c_acl++;
		break;
	case 0x03:
		hr.c_sco++;
		break;
	default:
		hr.c_iso++;
		break;
	}
	hr_rn = 0;
	hr_rleft = 0;
	hr_revn = 0;
}

static bool
hr_rx_byte(uint8_t b)
{
	if (hr_rn == 0) {
		switch (b) {
		case 0x04:
			hr_rneed = 3;
			break;
		case 0x02:
		case 0x05:
			hr_rneed = 5;
			break;
		case 0x03:
			hr_rneed = 4;
			break;
		case 0xfd:                      /* the chip wakes us: answered with 0xfc */
			hr.ibs_wake++;
			hr_asleep = 0;
			hr_wake_req = 1;
			return false;
		case 0xfe:                      /* the chip goes to sleep: the next TX wakes it first */
			hr.ibs_sleep++;
			hr_asleep = 1;
			return false;
		case 0xfc:                      /* our wake is acknowledged */
			hr.ibs_ack++;
			hr_acked = 1;
			hr_asleep = 0;
			return false;
		default:
			hr.stray++;
			return false;
		}
		hr_rh[0] = b;
		hr_rn = 1;
		return true;
	}
	if (hr_rn < hr_rneed) {
		hr_rh[hr_rn++] = b;
		if (hr_rn == hr_rneed) {
			if (hr_rh[0] == 0x04) {
				hr_rleft = hr_rh[2];
				if (hr_rh[1] == 0 || (hr_rh[1] > 0x58 && hr_rh[1] != 0xff)) {
					hr.ev_odd++;
				}
			} else if (hr_rh[0] == 0x03) {
				hr_rleft = hr_rh[3];
			} else if (hr_rh[0] == 0x02) {
				hr_rleft = (uint32_t)(hr_rh[3] | hr_rh[4] << 8);
			} else {
				hr_rleft = (uint32_t)(hr_rh[3] | hr_rh[4] << 8) & 0x3fffu;
			}
			hr_revn = 0;
			if (hr_rleft == 0) {
				hr_rx_done();
			}
		}
		return true;
	}
	if (hr_rh[0] == 0x04 && hr_revn < sizeof(hr_rev)) {
		hr_rev[hr_revn++] = b;
	}
	if (--hr_rleft == 0) {
		hr_rx_done();
	}
	return true;
}

/* one of bluetoothd's commands, whole (at most its first 8 parameter bytes in p, used only for the radio flags) */
static void
hr_cmd(uint16_t op, uint8_t plen, const uint8_t *p, uint32_t have)
{
	uint64_t now = mach_absolute_time();
	uint32_t t = hr_sec(now);
	bool known = false;

	hr.h_cmd++;
	hr_last_cmd = now;
	for (uint32_t i = 0; i < hr_nops; i++) {
		if (hr_ops[i].op == op) {
			hr_ops[i].n++;
			known = true;
			break;
		}
	}
	if (!known && hr_nops < 128) {
		hr_ops[hr_nops].op = op;
		hr_ops[hr_nops].n = 1;
		hr_nops++;
		say("icebt: bluetoothd sends %#06x %s (first time, %u parameter bytes) at %u s\n", op, hr_name(op), plen, t);
	}
	if (op != 0x0c35) {                 /* (Host_Number_Of_Completed_Packets has no answer) */
		uint64_t oldest = ~0ull;
		unsigned slot = 0;

		lck_mtx_lock(hr_stlock);
		for (unsigned i = 0; i < 8; i++) {
			if (hr_out[i].t == 0) {
				slot = i;
				oldest = 0;
				break;
			}
			if (hr_out[i].t < oldest) {
				oldest = hr_out[i].t;
				slot = i;
			}
		}
		hr_out[slot].op = op;
		hr_out[slot].t = now;
		lck_mtx_unlock(hr_stlock);
	}
#define HR_RADIO(...) do { if (hr.radio_lines++ < 60) say(__VA_ARGS__); } while (0)
	switch (op) {
	case 0x0c03:
		hr.h_reset++;
		if (hr.h_reset <= 12) {
			say("icebt: bluetoothd sends HCI_Reset #%u at %u s\n", hr.h_reset, t);
		}
		break;
	case 0x0c1a:
		if (have >= 1) {
			hr.scan_en = p[0];
			HR_RADIO("icebt: radio: Write_Scan_Enable %u (inquiry scan %s, page scan %s) at %u s\n", p[0],
			    (p[0] & 1) ? "ON" : "off", (p[0] & 2) ? "ON" : "off", t);
		}
		break;
	case 0x200b:
		if (have >= 1) {
			hr.le_scan_type = p[0];
			HR_RADIO("icebt: radio: LE_Set_Scan_Parameters type %u (%s) at %u s\n", p[0], p[0] ? "ACTIVE: scan requests" :
			    "passive", t);
		}
		break;
	case 0x2041:
		if (have >= 4) {
			hr.le_scan_type = p[3];
			HR_RADIO("icebt: radio: LE_Set_Ext_Scan_Parameters phys %#x, first type %u (%s) at %u s\n", p[2], p[3],
			    p[3] ? "ACTIVE: scan requests" : "passive", t);
		}
		break;
	case 0x200c:
	case 0x2042:
		if (have >= 1) {
			hr.le_scan_on = p[0];
			HR_RADIO("icebt: radio: %s %u at %u s\n", hr_name(op), p[0], t);
		}
		break;
	case 0x200a:
		if (have >= 1) {
			hr.le_adv_on = p[0];
			HR_RADIO("icebt: radio: LE_Set_Adv_Enable %u (%s) at %u s\n", p[0], p[0] ? "ADVERTISING" : "off", t);
		}
		break;
	case 0x2039:
		if (have >= 2) {
			hr.ext_adv_on = p[0];
			HR_RADIO("icebt: radio: LE_Set_Ext_Adv_Enable %u (%u sets; %s) at %u s\n", p[0], p[1], p[0] ? "ADVERTISING" :
			    "off", t);
		}
		break;
	case 0x2040:
		HR_RADIO("icebt: radio: LE_Set_Periodic_Adv_Enable %u at %u s\n", have >= 1 ? p[0] : 0xffu, t);
		break;
	case 0x0401:
	case 0x0403:
		hr.inquiry++;
		HR_RADIO("icebt: radio: %s (TRANSMITS inquiry packets) at %u s\n", hr_name(op), t);
		break;
	case 0x0405:
		hr.create_conn++;
		HR_RADIO("icebt: radio: Create_Connection (TRANSMITS pages) at %u s\n", t);
		break;
	case 0x0419:
		hr.name_req++;
		HR_RADIO("icebt: radio: Remote_Name_Request (TRANSMITS pages) at %u s\n", t);
		break;
	case 0x200d:
	case 0x2043:
		hr.le_create_conn++;
		HR_RADIO("icebt: radio: %s (initiates: TRANSMITS when the peer advertises) at %u s\n", hr_name(op), t);
		break;
	default:
		break;
	}
#undef HR_RADIO
}

/* the H4 framing of bluetoothd's bytes (called under hr_txlock) */
static uint8_t hr_hh[5], hr_hp[8];
static uint32_t hr_hn, hr_hneed, hr_hleft, hr_hpn;

static void
hr_host_done(void)
{
	switch (hr_hh[0]) {
	case 0x01:
		hr_cmd((uint16_t)(hr_hh[1] | hr_hh[2] << 8), hr_hh[3], hr_hp, hr_hpn);
		break;
	case 0x02:
		hr.h_acl++;
		break;
	case 0x03:
		hr.h_sco++;
		break;
	default:
		hr.h_iso++;
		break;
	}
	hr_hn = 0;
	hr_hleft = 0;
	hr_hpn = 0;
}

static void
hr_host_bytes(const uint8_t *p, uint32_t n)
{
	for (uint32_t i = 0; i < n; i++) {
		uint8_t b = p[i];

		hr.h_bytes++;
		if (hr_hn == 0) {
			hr_hneed = b == 0x01 ? 4 : b == 0x03 ? 4 : (b == 0x02 || b == 0x05) ? 5 : 0;
			if (hr_hneed == 0) {
				hr.h_bad++;             /* (not H4: passed on as it is) */
				continue;
			}
			hr_hh[0] = b;
			hr_hn = 1;
			continue;
		}
		if (hr_hn < hr_hneed) {
			hr_hh[hr_hn++] = b;
			if (hr_hn == hr_hneed) {
				hr_hleft = hr_hh[0] == 0x01 ? hr_hh[3] : hr_hh[0] == 0x03 ? hr_hh[3] :
				    hr_hh[0] == 0x02 ? (uint32_t)(hr_hh[3] | hr_hh[4] << 8) : (uint32_t)(hr_hh[3] | hr_hh[4] << 8) & 0x3fffu;
				hr_hpn = 0;
				if (hr_hleft == 0) {
					hr_host_done();
				}
			}
			continue;
		}
		if (hr_hh[0] == 0x01 && hr_hpn < sizeof(hr_hp)) {
			hr_hp[hr_hpn++] = b;
		}
		if (--hr_hleft == 0) {
			hr_host_done();
		}
	}
}

/* bluetoothd's bytes to the chip (hakios_dada_wifi.c bt_send); false when the UART did not take them */
static bool
hr_tx(const uint8_t *p, uint32_t n)
{
	static const uint8_t ibs_wake = 0xfd, ibs_ack = 0xfc;
	uint64_t t0, el;
	uint32_t me;
	bool ok;

	if (n == 0) {
		return true;
	}
	lck_mtx_lock(hr_txlock);
	if (hr_first_tx == 0) {
		hr_first_tx = mach_absolute_time();
		say("icebt: 23bt%s transport OPEN: bluetoothd's first bytes reach the chip at %u s (bound at %u s)\n",
		    hr_level == 4 ? "3s" : "3", hr_sec(hr_first_tx), hr_sec(hr_t0));
	}
	if (hr_wake_req) {
		hr_wake_req = 0;
		(void)h_tx(&ibs_ack, 1, NULL, 0);
	}
	if (hr_asleep) {
		hr_acked = 0;
		hr.wakes++;
		if (h_tx(&ibs_wake, 1, NULL, 0)) {
			for (int i = 0; i < 20 && !hr_acked; i++) {
				IOSleep(1);
			}
		}
		if (!hr_acked) {
			hr.wake_noack++;
		}
		hr_asleep = 0;
	}
	hr_host_bytes(p, n);
	t0 = mach_absolute_time();
	ok = h_tx(p, (int)n, NULL, 0);
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
	if (!ok) {
		hr.tx_fail++;
	}
	if (el / 1000 > hr.tx_max_us) {
		hr.tx_max_us = (uint32_t)(el / 1000);
	}
	if (el > 1000000ull + (uint64_t)n * 4000ull) {      /* > 1 ms beyond the wire time: CTS held us */
		hr.tx_slow++;
	}
	me = io_rd(h_se, 0x610) & HB_M_ERR;
	if (me) {
		hr.m_err++;
		h_w(0x618, me);
	}
	lck_mtx_unlock(hr_txlock);
	return ok;
}

static uint32_t
hr_uart_errors(void)
{
	return hr.s_ovr + hr.s_par + hr.s_rxerr + hr.s_brk + hr.s_rderr + hr.m_err;
}

static void
hr_summary(const char *tag)
{
	say("icebt: %s host: %u bytes, commands %u (HCI_Reset %u), ACL %u, SCO %u, ISO %u, not H4 %u; chip: %u bytes, events %u "
	    "(CC %u CS %u refused %u, vendor %u, other %u, odd %u), ACL %u; unanswered %u; ring lost %u; connects %u\n", tag,
	    hr.h_bytes, hr.h_cmd, hr.h_reset, hr.h_acl, hr.h_sco, hr.h_iso, hr.h_bad, hr.c_bytes, hr.c_ev, hr.cc, hr.cs,
	    hr.refused, hr.vendor, hr.ev_other, hr.ev_odd, hr.c_acl, hr.unanswered, hakios_bt_rx_lost(), hakios_bt_connects());
	say("icebt: %s link: UART errors %u (overrun %u parity %u rx %u break %u FIFO read %u, M TX %u), TX failed %u, CTS stalls "
	    "%u, longest TX %u us, RX FIFO max %u of %u, read restarts %u; stray %u; IBS wake / sleep / ack %u / %u / %u, our "
	    "wakes %u (no ack %u); HW errors %u, buffer overflow %u\n", tag, hr_uart_errors(), hr.s_ovr, hr.s_par, hr.s_rxerr,
	    hr.s_brk, hr.s_rderr, hr.m_err, hr.tx_fail, hr.tx_slow, hr.tx_max_us, hr.fifo_max, h_rxdepth, hr.rx_restart,
	    hr.stray, hr.ibs_wake, hr.ibs_sleep, hr.ibs_ack, hr.wakes, hr.wake_noack, hr.hwerr, hr.bufovf);
	say("icebt: %s radio as bluetoothd set it: Write_Scan_Enable %d (inquiry scan %s, page scan %s), LE scan %s (type %d), "
	    "LE adv %s, ext adv %s; inquiries %u, pages %u + name requests %u, LE connects %u; heard: LE adv reports %u, "
	    "inquiry results %u, connection requests %u; connections %u / LE %u, disconnections %u\n", tag, hr.scan_en,
	    hr.scan_en < 0 ? "-" : (hr.scan_en & 1) ? "ON" : "off", hr.scan_en < 0 ? "-" : (hr.scan_en & 2) ? "ON" : "off",
	    hr.le_scan_on < 0 ? "never set" : hr.le_scan_on ? "ON" : "off", hr.le_scan_type,
	    hr.le_adv_on < 0 ? "never set" : hr.le_adv_on ? "ON" : "off", hr.ext_adv_on < 0 ? "never set" : hr.ext_adv_on ? "ON" : "off",
	    hr.inquiry, hr.create_conn, hr.name_req, hr.le_create_conn, hr.le_adv, hr.inq_res, hr.conn_req, hr.conn, hr.le_conn,
	    hr.disc);
}

static void
hr_result(const char *tag)
{
	say("icebt: %s RESULT: transport %s, HCI_Reset from bluetoothd %u (the first answered status %d), %u distinct "
	    "commands, %u refused, %u unanswered, bluetoothd connects %u\n", tag, hr_first_tx ? "OPENED" : "NOT opened",
	    hr.h_reset, hr.h_reset ? (int)hr.first_reset_st : -1, hr_nops, hr.refused, hr.unanswered, hakios_bt_connects());
}

static void
hr_pump(void *arg __unused, wait_result_t w __unused)
{
	static const uint8_t ibs_ack = 0xfc;
	uint8_t out[512];
	uint64_t last = mach_absolute_time(), idle, quiet1s, quiet3s, two_s, next_sum = 0;
	uint32_t watch_next = 0, sums = 0, quiet_said = 0, said_out = 0;
	bool verdict = false, quiet = true;

	nanoseconds_to_absolutetime(300000ull, &idle);
	nanoseconds_to_absolutetime(1000000000ull, &quiet1s);
	nanoseconds_to_absolutetime(3000000000ull, &quiet3s);
	nanoseconds_to_absolutetime(2000000000ull, &two_s);
	for (;;) {
		uint32_t on = 0, fill = io_rd(h_se, 0x804) & 0x1ffffffu, s;
		uint64_t now;
		bool got = fill != 0;

		if (fill > hr.fifo_max) {
			hr.fifo_max = fill;
		}
		while (io_rd(h_se, 0x804) & 0x1ffffffu) {
			uint8_t b = (uint8_t)io_rd(h_se, 0x780);

			hr.c_bytes++;
			if (hr_rx_byte(b)) {
				out[on++] = b;
				if (on == sizeof(out)) {
					hakios_bt_rx_push(out, on);
					on = 0;
				}
			}
		}
		if (on != 0) {
			hakios_bt_rx_push(out, on);
		}
		s = io_rd(h_se, 0x640);
		if (s & HB_S_ERR) {
			hr.s_par += (s >> 9) & 1;
			hr.s_rxerr += (s >> 10) & 1;
			hr.s_brk += ((s >> 11) | (s >> 12)) & 1;
			hr.s_rderr += (s >> 24) & 1;
			hr.s_ovr += (s >> 25) & 1;
			h_w(0x648, s & HB_S_ERR);
		}
		if (s & 1u) {                   /* S_CMD_DONE: restart the read only if the S sequencer really stopped */
			h_w(0x648, 1u);
			if (!(io_rd(h_se, 0x40) & (1u << 12))) {
				h_w(0x630, 1u << 27);
				hr.rx_restart++;
			}
		}
		if (hr_wake_req && lck_mtx_try_lock(hr_txlock)) {
			if (hr_wake_req) {
				hr_wake_req = 0;
				(void)h_tx(&ibs_ack, 1, NULL, 0);
			}
			lck_mtx_unlock(hr_txlock);
		}
		now = mach_absolute_time();
		/* commands without an answer for 2 s */
		lck_mtx_lock(hr_stlock);
		for (unsigned i = 0; i < 8; i++) {
			if (hr_out[i].t != 0 && now - hr_out[i].t > two_s) {
				hr.unanswered++;
				if (said_out++ < 10) {
					say("icebt: no Command Complete / Status for %#06x %s within 2 s\n", hr_out[i].op, hr_name(hr_out[i].op));
				}
				hr_out[i].t = 0;
			}
		}
		lck_mtx_unlock(hr_stlock);
		/* bluetoothd's command stream went quiet for 3 s (its init done, or waiting): said with the radio state */
		if (hr_last_cmd != 0 && now - hr_last_cmd > quiet3s) {
			if (!quiet && quiet_said < 12) {
				quiet_said++;
				say("icebt: bluetoothd's commands quiet since %u s: %u commands so far, %u refused, %u unanswered\n",
				    hr_sec(hr_last_cmd), hr.h_cmd, hr.refused, hr.unanswered);
				hr_summary("quiet");
			}
			quiet = true;
		} else if (hr_last_cmd != 0) {
			quiet = false;
		}
		/* summaries: 23bt3 every 30 s for 10 min after the bind, then every 5 min */
		if (now >= next_sum) {
			uint64_t step;

			if (next_sum != 0) {
				char tag[40];

				snprintf(tag, sizeof(tag), "23bt%s +%u s", hr_level == 4 ? "3s" : "3", hr_sec(now - hr_t0));
				hr_summary(tag);
				hr_result(tag);
				sums++;
			}
			nanoseconds_to_absolutetime(sums < 20 ? 30000000000ull : 300000000000ull, &step);
			next_sum = now + step;
		}
		/* 23bt3s: the 120 s watch from bluetoothd's first byte */
		if (hr_level == 4 && hr_first_tx != 0 && !verdict) {
			uint32_t ws = hr_sec(now - hr_first_tx);

			if (ws >= watch_next) {
				char tag[40];

				snprintf(tag, sizeof(tag), "23bt3s watch +%u s", ws);
				hr_summary(tag);
				watch_next = ws + 10;
			}
			if (ws >= 120) {
				uint32_t uart = hr_uart_errors(), dmg = hr.stray + hr.ev_odd + hr.bufovf + hakios_bt_rx_lost();
				uint32_t resets = hr.h_reset > 1 ? hr.h_reset - 1 : 0, recon = hakios_bt_connects() > 1 ?
				    hakios_bt_connects() - 1 : 0;
				const char *v = hr.hwerr == 0 && hr.tx_fail == 0 && uart == 0 && dmg == 0 && hr.unanswered == 0 &&
				    resets == 0 && recon == 0 ? "STABLE" : hr.hwerr == 0 && hr.tx_fail == 0 &&
				    uart + dmg + hr.unanswered + resets + recon <= 3 ? "MARGINAL" : "UNSTABLE";

				verdict = true;
				hr_result("23bt3s watch end");
				say("icebt: 23bt3s VERDICT %s: 120 s from bluetoothd's first byte: UART errors %u, TX failed %u, CTS stalls "
				    "%u, unanswered commands %u, HW errors %u, damaged / lost (stray, odd events, buffer overflow, ring lost) "
				    "%u, extra HCI_Resets by bluetoothd %u, extra bluetoothd connects %u; %u commands, %u events\n", v, uart,
				    hr.tx_fail, hr.tx_slow, hr.unanswered, hr.hwerr, dmg, resets, recon, hr.h_cmd, hr.c_ev);
			}
		}
		if (got) {
			last = now;
		} else if (now - last > idle) {
			IOSleep(now - last > quiet1s ? 2 : 1);
		}
	}
}

/* the resident start, at the end of 23h3's bring-up (f4_ok): true = bound (nothing is put back from here on) */
static bool
hr_start(int level)
{
	static const uint8_t bdaddr[] = { 0x01, 0x09, 0x10, 0x00 };
	static const uint8_t qca_default[6] = { 0x00, 0x00, 0x00, 0x00, 0x5a, 0xad };   /* display order (btqca.c) */
	uint8_t a[6];
	thread_t th;
	bool zero = true;
	int st;

	memset(&hb, 0, sizeof(hb));
	hb_n = 0;
	h_w(0x644, io_rd(h_se, 0x644) | HB_S_ERR);
	h_w(0x614, io_rd(h_se, 0x614) | HB_M_ERR);
	h_w(0x648, HB_S_ERR);
	h_w(0x618, HB_M_ERR);
	hb_pump(20000, false);
	say("icegeni: 23bt%s resident start; %u bytes left over from the download\n", level == 4 ? "3s" : "3", hb.stray + hb.ev);
	memset(&hb, 0, sizeof(hb));
	st = hb_step("HCI_Reset", hb_c_reset, (int)sizeof(hb_c_reset), 0);
	if (st != 0) {
		return false;
	}
	st = hb_cmd(bdaddr, (int)sizeof(bdaddr), 200000);
	if (st != 0 || hb_rlen < 10) {
		say("icegeni: 23bt3 Read_BD_ADDR: status %d, %d bytes: not resident\n", st, hb_rlen);
		return false;
	}
	for (int i = 0; i < 6; i++) {
		a[i] = hb_reply[9 - i];         /* (LSB first on the wire -> display order) */
		zero = zero && a[i] == 0;
	}
	say("icegeni: 23bt3 Read_BD_ADDR: status 0, address **:**:**:**:%02x:%02x (masked)%s\n", a[4], a[5],
	    zero ? " ALL ZERO" : memcmp(a, qca_default, 6) == 0 ? " = the QCA NVM default (not unit-specific)" : "");
	if (zero) {
		return false;                   /* bluetoothd quits on an all-00s address */
	}
	{
		lck_grp_t *grp = lck_grp_alloc_init("icebt", LCK_GRP_ATTR_NULL);

		hr_txlock = lck_mtx_alloc_init(grp, LCK_ATTR_NULL);
		hr_stlock = lck_mtx_alloc_init(grp, LCK_ATTR_NULL);
		if (hr_txlock == NULL || hr_stlock == NULL) {
			return false;
		}
	}
	memset(&hr, 0, sizeof(hr));
	hr.scan_en = hr.le_scan_type = hr.le_scan_on = hr.le_adv_on = hr.ext_adv_on = -1;
	hr_level = level;
	hakios_dada_bt_make_node();             /* (made at kernel start already: a no-op then) */
	RedwoodBTSetAddress(a);
	hr_t0 = mach_absolute_time();
	hakios_bt_bind_uart(hr_tx);
	if (kernel_thread_start(hr_pump, NULL, &th) != KERN_SUCCESS) {
		say("icegeni: 23bt3 the pump thread did not start: the transport is bound but deaf\n");
		return true;                    /* (bound: the engine must stay as it is) */
	}
	thread_set_thread_name(th, "icebt-se5-pump");
	thread_deallocate(th);
	say("icegeni: 23bt%s RESIDENT at %u s: controller up, address on RedwoodBT, com.apple.uart.sk.bluetooth bound to SE5; "
	    "nothing put back from here on (bt-enable, gpio16, votes, pads, SE5, S5 RCG stay)\n", level == 4 ? "3s" : "3",
	    hr_sec(hr_t0));
	return true;
}

static void
h_bt(void)
{
	static const uint8_t hci_reset[] = { 0x01, 0x03, 0x0c, 0x00 };
	static const uint8_t ver[] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
	static const uint8_t bid[] = { 0x01, 0x00, 0xfc, 0x01, 0x23 };
	static const uint8_t ibs_wake[] = { 0xfd };
	static const uint8_t peri[] = { 0x31, 0x00, 0xf1, 0xff, 0x02, 0x02, 0x11 };
	static const uint8_t hbaud[] = { 0x01, 0x48, 0xfc, 0x01, 0x11 };
	uint32_t saved[H_NREGS], vote0 = 0, pad0[4], pull[4] = { 1, 1, 3, 3 };
	vm_offset_t pad[4], gcc = ml_io_map_unmappable(GCC_PA, 0xb0000, VM_WIMG_IO);
	int proto, st;
	bool high = false, ok = true;

	proto = h0_probe(true, &vote0);
	for (int i = 0; i < 4; i++) {
		pad[i] = ml_io_map_unmappable(TLMM_PA + 0x1000u * (24 + i), PAGE_SIZE, VM_WIMG_IO);
		pad0[i] = pad[i] ? io_rd(pad[i], 0) : 0xffffffffu;
	}
	if (proto != 2 || gcc == 0 || pad[0] == 0 || pad[1] == 0 || pad[2] == 0 || pad[3] == 0 || h_txdepth == 0 || h_rxdepth < 4 ||
	    ((pad0[0] | pad0[1] | pad0[2] | pad0[3]) >> 2 & 0xf) != 0) {
		say("icegeni: 23h REFUSED: protocol %d (UART = 2), pads gpio24-27 ctl %08x %08x %08x %08x (must be function 0), "
		    "depths %u / %u: nothing written to the SE or the pads\n", proto, pad0[0], pad0[1], pad0[2], pad0[3], h_txdepth,
		    h_rxdepth);
		ok = false;
		goto votes;
	}
	/* geni_se_init + FIFO mode (Linux's order), 1 byte per FIFO word, 8N1, CTS ignored, no loopback, 115200 */
	if (!h_setup(saved, 0)) {
		ok = false;
		goto restore;
	}
	/* pads to qup3_se5 (function 1), DT bias: 24 CTS / 25 RTS pull-down, 26 TX / 27 RX pull-up, 2 mA */
	for (int i = 0; i < 4; i++) {
		*(volatile uint32_t *)pad[i] = (pad0[i] & ~(0xfu << 2) & ~3u & ~(7u << 6) & ~(1u << 9)) | (1u << 2) | pull[i];
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	say("icegeni: 23h SE5 in UART mode at 115200; pads gpio24-27 -> qup3_se5: ctl %08x %08x %08x %08x (found %08x %08x %08x "
	    "%08x); IOS %08x (CTS in %u)\n", io_rd(pad[0], 0), io_rd(pad[1], 0), io_rd(pad[2], 0), io_rd(pad[3], 0), pad0[0], pad0[1],
	    pad0[2], pad0[3], io_rd(h_se, 0x908), (io_rd(h_se, 0x908) >> 1) & 1);
	IOSleep(5);
	{
		uint8_t junk[96];
		int j = h_rx(5000, junk, (int)sizeof(junk));
		say("icegeni: 23h quiet 5 ms after the mux: %d bytes\n", j);
	}
	f4_geni = 1;
	st = h_cmd("HCI_Reset at 115200", hci_reset, (int)sizeof(hci_reset), 100000, 0x0c03, -1);
	if (st != 0) {
		say("icegeni: 23h no HCI_Reset answer over the engine: stopping (the GPIO UART kits remain the route)\n");
		ok = false;
		goto restore;
	}
	h_cmd("QCA version at 115200", ver, (int)sizeof(ver), 100000, 0xfc00, 0x19);
	h_cmd("QCA board id at 115200", bid, (int)sizeof(bid), 100000, 0xfc00, 0x23);
	if (icegeni >= 3) {
		uint8_t junk[96];
		int j;
		/* hci_qca qca_setup for WCN7860: peri_set_baudrate, then qca_set_speed(OPER) */
		h_cmd("IBS wake 0xfd", ibs_wake, 1, 10000, -1, -1);
		h_cmd("peripheral baud 3.2M (31 00 f1 ff 02 02 11)", peri, (int)sizeof(peri), 100000, -1, -1);
		h_w(0x2ac, (1u << 31) | (1u << 1));     /* RFR not ready (flow off while both sides change speed) */
		if (!h_tx(hbaud, (int)sizeof(hbaud), NULL, 0)) {
			ok = false;
			goto restore;
		}
		say("icegeni: 23h HCI baud 01 48 fc 01 11 sent\n");
		IOSleep(5);
		if (!h_baud(3200000)) {
			ok = false;
			goto restore;
		}
		h_w(0x2ac, 0);                           /* RFR automatic again */
		j = h_rx(20000, junk, (int)sizeof(junk));
		say("icegeni: 23h 20 ms after the switch: %d bytes discarded (hci_qca QCA_DISCARD_RX); IOS %08x (CTS in %u)\n", j,
		    io_rd(h_se, 0x908), (io_rd(h_se, 0x908) >> 1) & 1);
		if (!((io_rd(h_se, 0x908) >> 1) & 1)) {
			h_w(0x25c, 0);                       /* the chip asserts CTS (IO2 low): honour it, as Linux's CRTSCTS */
			say("icegeni: 23h CTS asserted by the chip: flow control on\n");
		}
		st = h_cmd("QCA version at 3.2 Mbaud", ver, (int)sizeof(ver), 100000, 0xfc00, 0x19);
		if (st != 0) {
			say("icegeni: 23h no answer at 3.2 Mbaud: stopping\n");
			ok = false;
			goto restore;
		}
		high = true;
	}
	f4_nvm_keepbaud = high;
	say("icegeni: 23h firmware download over the engine at %s\n", high ? "3.2 Mbaud" : "115200");
	{
		uint64_t t0 = mach_absolute_time(), el;
		f4_download(0, 0, 0);
		absolutetime_to_nanoseconds(mach_absolute_time() - t0, &el);
		say("icegeni: 23h download + checks took %llu ms\n", el / 1000000);
	}
	{
		int hci = 0, bt = 0;
		PE_parse_boot_argn("icegeni_hci", &hci, sizeof(hci));
		PE_parse_boot_argn("icegeni_bt", &bt, sizeof(bt));
		if (hci) {
			h_hci_probe();
		}
		if ((bt == 1 || bt == 2) && f4_ok) {
			h_bt_up(bt);
		} else if ((bt == 3 || bt == 4) && f4_ok) {
			/* scan40: resident - on success NOTHING below is done (no put-back of pads, SE5, RCG or the S5 vote) */
			if (hr_start(bt)) {
				hr_on = true;
				f4_geni = 0;
				f4_nvm_keepbaud = 0;
				return;
			}
			say("icegeni: 23bt%s resident start FAILED: everything put back as 23h\n", bt == 4 ? "3s" : "3");
		} else if (bt) {
			say("icegeni: 23bt%d not run: %s\n", bt, f4_ok ? "icegeni_bt must be 1 to 4" :
			    "the firmware download did not end with its PASS line");
		}
	}
restore:
	f4_geni = 0;
	f4_nvm_keepbaud = 0;
	for (int i = 0; i < 4; i++) {
		*(volatile uint32_t *)pad[i] = pad0[i];
		__asm__ volatile ("dsb sy" ::: "memory");
	}
	h_restore(saved);
	say("icegeni: 23h put back: pads %08x %08x %08x %08x, SE5 registers as found (%u)\n", io_rd(pad[0], 0), io_rd(pad[1], 0),
	    io_rd(pad[2], 0), io_rd(pad[3], 0), (unsigned)H_NREGS);
votes:
	if (gcc != 0 && !((vote0 >> 17) & 1)) {
		*(volatile uint32_t *)(gcc + 0x52018) = vote0;
		__asm__ volatile ("dsb sy" ::: "memory");
		say("icegeni: gcc 0x52018 put back %08x (read back %08x)\n", vote0, io_rd(gcc, 0x52018));
	}
	say("icegeni: 23h %s\n", ok ? "ended (see the 23f4 PASS line)" : "stopped (see above)");
}

static void
f3_uart(void)
{
	static const uint8_t hci_reset[] = { 0x01, 0x03, 0x0c, 0x00 };
	static const uint8_t qca_ver[] = { 0x01, 0x00, 0xfc, 0x01, 0x19 };
	vm_offset_t gcc = ml_io_map_unmappable(GCC_PA, 0xb0000, VM_WIMG_IO);
	vm_offset_t tx = ml_io_map_unmappable(TLMM_PA + 0x1000u * F3_TX, PAGE_SIZE, VM_WIMG_IO);
	vm_offset_t rx = ml_io_map_unmappable(TLMM_PA + 0x1000u * F3_RX, PAGE_SIZE, VM_WIMG_IO);
	uint32_t ctl0, io0, v18, gap = 0;
	bool on = true;

	if (gcc != 0) {
		static const uint32_t cbcr[] = { 0x233f0, 0x233f4, 0x233f8, 0x2340c, 0xa8630 };
		v18 = io_rd(gcc, 0x52018);
		for (int i = 0; i < 5; i++) {
			on = on && !(io_rd(gcc, cbcr[i]) >> 31);
		}
		say("icespmi: 23f3 QUP wrap3 (reads): vote 0x52018 %08x (m_ahb %u s_ahb %u core %u core2x %u s5 %u); CBCR m_ahb %08x "
		    "s_ahb %08x core %08x core2x %08x s5 %08x\n", v18, (v18 >> 8) & 1, (v18 >> 9) & 1, (v18 >> 10) & 1, (v18 >> 11) & 1,
		    (v18 >> 17) & 1, io_rd(gcc, 0x233f0), io_rd(gcc, 0x233f4), io_rd(gcc, 0x233f8), io_rd(gcc, 0x2340c),
		    io_rd(gcc, 0xa8630));
		if (on) {
			vm_offset_t se = ml_io_map_unmappable(0x01994000u, PAGE_SIZE, VM_WIMG_IO);
			if (se != 0) {
				say("icespmi: 23f3 SE5 clocks all on: GENI_FW_REVISION_RO %08x (protocol %u; 2 = UART) GENI_STATUS %08x\n",
				    io_rd(se, 0x68), (io_rd(se, 0x68) >> 8) & 0xff, io_rd(se, 0x40));
			}
		} else {
			say("icespmi: 23f3 SE5 clocks not all on: the serial engine's registers are not read\n");
		}
	}
	if (tx == 0 || rx == 0) {
		say("icespmi: 23f3 REFUSED: TLMM not mapped\n");
		return;
	}
	ctl0 = io_rd(tx, 0);
	io0 = io_rd(tx, 4);
	if (((ctl0 >> 2) & 0xf) != 0 || ((io_rd(rx, 0) >> 2) & 0xf) != 0 || !(io_rd(rx, 4) & 1)) {
		say("icespmi: 23f3 REFUSED: gpio26 ctl %08x / gpio27 ctl %08x io %08x: not plain GPIOs or the chip's TX not idle "
		    "high\n", ctl0, io_rd(rx, 0), io_rd(rx, 4));
		return;
	}
	gap = 0;
	say("icespmi: 23f3 quiet capture: %d edges on RX in 5 ms\n", f3_txrx(tx, rx, io0 | 2u, NULL, 0, 5000, &gap));
	*(volatile uint32_t *)(tx + 4) = io0 | 2u;
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(tx + 0) = (ctl0 & ~(0xfu << 2) & ~3u & ~(7u << 6)) | (1u << 9);
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icespmi: 23f3 gpio26 (TX) idle high: wrote io %08x ctl %08x, read back ctl %08x io %08x\n", io0 | 2u,
	    (ctl0 & ~(0xfu << 2) & ~3u & ~(7u << 6)) | (1u << 9), io_rd(tx, 0), io_rd(tx, 4));
	IOSleep(2);
	f3_cmd("HCI_Reset", tx, rx, io0 | 2u, hci_reset, (int)sizeof(hci_reset), 30000);
	IOSleep(20);
	f3_cmd("QCA version (EDL 0x19)", tx, rx, io0 | 2u, qca_ver, (int)sizeof(qca_ver), 30000);
	IOSleep(20);
	if (f3_level_arg >= 5) {
		/* 23f3b: btqca qca_read_fw_board_id (EDL_GET_BID_REQ_CMD 0x23): bid = data[1] << 8 | data[2] after cresp / rtype
		 * -> the NVM file qca/brhbtnv20.b<bid> (else brhbtnv20.bin); and EDL_GET_BUILD_INFO (0x20, a string) */
		static const uint8_t qca_bid[] = { 0x01, 0x00, 0xfc, 0x01, 0x23 };
		static const uint8_t qca_build[] = { 0x01, 0x00, 0xfc, 0x01, 0x20 };
		f3_cmd("QCA board id (EDL 0x23)", tx, rx, io0 | 2u, qca_bid, (int)sizeof(qca_bid), 30000);
		IOSleep(20);
		f3_cmd("QCA build info (EDL 0x20)", tx, rx, io0 | 2u, qca_build, (int)sizeof(qca_build), 30000);
		IOSleep(20);
	}
	if (f3_level_arg >= 6) {
		f4_download(tx, rx, io0 | 2u);
		IOSleep(20);
	}
	f3_cmd("HCI_Reset again", tx, rx, io0 | 2u, hci_reset, (int)sizeof(hci_reset), 30000);
	/* undo: output off first, then the value */
	*(volatile uint32_t *)(tx + 0) = ctl0;
	__asm__ volatile ("dsb sy" ::: "memory");
	*(volatile uint32_t *)(tx + 4) = io0;
	__asm__ volatile ("dsb sy" ::: "memory");
	say("icespmi: 23f3 gpio26 put back: ctl %08x io %08x (as found %08x %08x)\n", io_rd(tx, 0), io_rd(tx, 4), ctl0, io0);
}

static void
f2_bt(void)
{
	int sub = f2_rd(0x8c05, NULL), mode = f2_rd(0x8c40, NULL), vin = f2_rd(0x8c41, NULL), pull = f2_rd(0x8c42, NULL);
	int src = f2_rd(0x8c44, NULL), outc = f2_rd(0x8c45, NULL), en = f2_rd(0x8c46, NULL);
	bool ok;

	say("icespmi: 23f2 as found (APID %d): SUBTYPE %02x MODE_CTL %02x DIG_VIN %02x DIG_PULL %02x DIG_OUT_SRC %02x "
	    "DIG_OUT_CTL %02x EN_CTL %02x\n", f2_apid, (uint32_t)sub & 0xff, (uint32_t)mode & 0xff, (uint32_t)vin & 0xff,
	    (uint32_t)pull & 0xff, (uint32_t)src & 0xff, (uint32_t)outc & 0xff, (uint32_t)en & 0xff);
	f2_pins("before");
	if (sub != 0x12 || en != 0x80 || mode != 0 || vin < 0 || pull < 0 || src < 0) {
		say("icespmi: 23f2 REFUSED: not an enabled LV_VIN2 GPIO left as an input (or a read failed): nothing written\n");
		return;
	}
	ok = f2_wr("DIG_VIN_CTL (power-source 1)", 0x8c41, 1) &&
	    f2_wr("DIG_PULL_CTL (bias-disable)", 0x8c42, 5) &&
	    f2_wr("MODE_CTL (digital output, low)", 0x8c40, 1);
	if (ok) {
		IOSleep(10);
		ok = f2_wr("LV_MV_DIG_OUT_SOURCE_CTL (bt-enable HIGH)", 0x8c44, (uint8_t)(0x80 | (src & 0x0f)));
	}
	if (ok) {
		say("icespmi: 23f2 bt-enable HIGH (pmh0104 GPIO 5 -> WCN7860 BT_EN): holding 3 s\n");
		IOSleep(50);
		f2_pins("+50 ms");
		IOSleep(450);
		f2_pins("+500 ms");
		if (icegeni == 2 || icegeni == 3) {
			h_bt();
			f2_pins("after 23h");
			if (hr_on) {
				/* scan40 (23bt3): the controller is resident - bt-enable stays HIGH, the pad as set */
				say("icespmi: 23f2 bt-enable stays HIGH: the BT controller is resident (23bt3), not put back\n");
				return;
			}
		} else if (f3_level_arg >= 4) {
			f3_uart();
			f2_pins("after 23f3");
		}
		IOSleep(2500);
		f2_pins("+3 s");
	} else {
		say("icespmi: 23f2: a write was not done or read back differently: undoing\n");
	}
	/* undo: output low first (as pwrseq power-off), then the pad as found */
	f2_wr("LV_MV_DIG_OUT_SOURCE_CTL (as found: low)", 0x8c44, (uint8_t)src);
	IOSleep(10);
	f2_wr("MODE_CTL (as found)", 0x8c40, (uint8_t)mode);
	f2_wr("DIG_PULL_CTL (as found)", 0x8c42, (uint8_t)pull);
	f2_wr("DIG_VIN_CTL (as found)", 0x8c41, (uint8_t)vin);
	say("icespmi: 23f2 put back: MODE_CTL %02x DIG_VIN %02x DIG_PULL %02x DIG_OUT_SRC %02x (found %02x %02x %02x %02x)\n",
	    (uint32_t)f2_rd(0x8c40, NULL) & 0xff, (uint32_t)f2_rd(0x8c41, NULL) & 0xff, (uint32_t)f2_rd(0x8c42, NULL) & 0xff,
	    (uint32_t)f2_rd(0x8c44, NULL) & 0xff, (uint32_t)mode, (uint32_t)vin, (uint32_t)pull, (uint32_t)src);
	f2_pins("after");
	say("icespmi: 23f2 %s\n", ok ? "PASS (bt-enable driven high 3 s and put back)" : "FAILED (put back)");
}

static void
spmi_probe(int level)
{
	vm_offset_t core = ml_io_map_unmappable(0x0c400000u, 0x3000, VM_WIMG_IO);
	vm_offset_t map = ml_io_map_unmappable(0x0c403000u, 0x8000, VM_WIMG_IO);
	vm_offset_t own = ml_io_map_unmappable(0x0c42a000u, 0x8000, VM_WIMG_IO);
	int apid = -1, said = 0;

	if (core == 0 || map == 0 || own == 0) {
		say("icespmi: not mapped\n");
		return;
	}
	say("icespmi: arbiter version %08x\n", io_rd(core, 0));
	for (uint32_t n = 0; n < 0x2000; n++) {
		uint32_t v = io_rd(map, 4 * n);
		uint32_t a = v & 0xfff, b = (v >> 8) & 0xfff;
		if (v == 0) {
			continue;
		}
		if (((a >> 8) == 9 || (b >> 8) == 9) && said++ < 24) {
			say("icespmi: apid %u: map %08x (ppid %03x / %03x) owner %08x\n", n, v, a, b, io_rd(own, 4 * n));
		}
		if ((a == 0x98c || b == 0x98c) && apid < 0) {
			apid = (int)n;
		}
	}
	if (apid < 0) {
		say("icespmi: PPID 0x98c (SID 9 GPIO 5) not in the channel map\n");
		return;
	}
	say("icespmi: SID 9 GPIO 5 (0x8c00) = APID %d, map %08x, owner EE %u (%08x)\n", apid, io_rd(map, 4 * apid),
	    io_rd(own, 4 * apid) & 7, io_rd(own, 4 * apid));
	if (level < 2) {
		return;
	}
	vm_offset_t obs = ml_io_map_unmappable(0x0c4c0000u + 0x20u * (uint32_t)apid - ((0x20u * (uint32_t)apid) & 0xfffu),
	    PAGE_SIZE, VM_WIMG_IO);
	if (obs == 0) {
		return;
	}
	obs += (0x20u * (uint32_t)apid) & 0xfffu;
	if (level >= 3) {
		f3_level_arg = level;
		f2_resolve(core, map);
		return;
	}
	static const struct { const char *name; uint16_t addr; } regs[] = {
		{ "SUBTYPE", 0x8c05 }, { "STATUS1", 0x8c08 }, { "MODE_CTL", 0x8c40 }, { "DIG_VIN", 0x8c41 },
		{ "DIG_PULL", 0x8c42 }, { "DIG_OUT_SRC", 0x8c44 }, { "DIG_OUT", 0x8c45 }, { "EN_CTL", 0x8c46 },
	};
	for (unsigned i = 0; i < sizeof(regs) / sizeof(regs[0]); i++) {
		uint32_t cmd = 1u << 27 | (uint32_t)(regs[i].addr & 0xff) << 4 | 0;
		int t;
		*(volatile uint32_t *)(obs + 0x0) = cmd;
		__asm__ volatile ("dsb sy" ::: "memory");
		for (t = 0; t < 100 && !(io_rd(obs, 0x8) & 1); t++) {
			delay(10);
		}
		say("icespmi: observer read %s %#x: cmd %08x -> status %08x data %02x\n", regs[i].name, regs[i].addr, cmd,
		    io_rd(obs, 0x8), io_rd(obs, 0x18) & 0xff);
	}
}

/* ---- iceidle=1/2 ------------------------------------------------------------------------------------------------ */

extern void hakios_iceland_idle_probe(void);
extern void hakios_iceland_idle_start(void);
extern void hakios_iceland_idle_log(void);

/* ---- the thread ------------------------------------------------------------------------------------------------- */

static int icedpu, iceidle, icehw, icewifi, icedsi, icespmi;

static void
harvest_thread(void *parameter, __unused wait_result_t result)
{
	(void)parameter;
	if (icehw || icewifi) {
		hw_probe();
	}
	if (icegeni == 1) {
		uint32_t v = 0;
		say("icegeni: 23h0 (reads + the S5 branch vote, put back)\n");
		h0_probe(false, &v);
	} else if (icegeni == 4) {
		say("icegeni: 23h0b (internal loopback at 115200 and 3.2 Mbaud; bt-enable and pads untouched)\n");
		h_loop();
	}
	if (icespmi) {
		spmi_probe(icespmi);
	}
	if (icewifi) {
		wifi_power(icewifi);
	}
	IOSleep(20 * 1000);
	say("iceh: 20 s step (icedpu=%d iceidle=%d)\n", icedpu, iceidle);
	if (icedpu) {
		dpu_probe("at 20 s");
	}
	if (icedsi) {
		dsi_probe("at 20 s");
	}
	if (iceidle >= 1) {
		hakios_iceland_idle_probe();
	}
	if (iceidle >= 2) {
		hakios_iceland_idle_start();
	}
	if (icedpu || icedsi) {
		IOSleep(40 * 1000);
		if (icedpu) {
			dpu_probe("at 60 s");
		}
		if (icedsi) {
			dsi_probe("at 60 s");
		}
	}
	while (iceidle >= 2) {
		IOSleep(15 * 1000);
		hakios_iceland_idle_log();
	}
}

/* ---- the ath12k board layer's getters (hakios_iceland_ath12k.c, the (B) route) ----
 * Exposed so the Linux ath12k driver (ath12k.o, UniXNU Ath12kWifi) can run on the WCN7860 with this bring-up. For
 * icepcie_lx=1 the harvest driver's MHI/QMI does NOT run, so the QMI arena (q_pa/q_va, 32 MB below 4 GB) is free for
 * the driver's DMA heap. iceland_ath12k_link() is called from the harvest thread right after the PCIe link is up and
 * the BAR / config space / MSI are set (before any MHI/QMI step). */
vm_offset_t iceland_ath12k_bar;      /* the endpoint's MHI BAR (e2_bar1m) */
vm_offset_t iceland_ath12k_conf;     /* the endpoint's config space (e2_cfg) */
uint64_t iceland_ath12k_dma_pa;      /* the DMA arena bus base (q_pa) */
vm_offset_t iceland_ath12k_dma_va;   /* the DMA arena mapping (q_va) */
uint32_t iceland_ath12k_dma_size;    /* the DMA arena length (Q_ARENA) */
uint64_t iceland_ath12k_msi;         /* the MSI sink (e2_iova + 0xf0000) */

const uint8_t *
iceland_ath12k_fw(const char *name, uint32_t *len)
{
	/* the firmware files in md1 fw/, sha256-pinned (iceland-firmware ath12k/WCN7860/hw2.0) */
	static const struct {
		const char *name, *sha;
	} files[] = {
		{ "ath12k_amss.bin", "23811bd6abe91a89ef00057e0a4d2e85ea3d0defcad377334cdef987ec4df820" },
		{ "ath12k_board.bin", "355578ce4162b885c9371e8df7eac20bb4bcd28c8b9d11cf0bdd5114ec6cfe3c" },
		{ "ath12k_m3.bin", "c1a1295b1808ba204676c03967aea91effc5d85b55a9d269ba858c5e80c92b9c" },
		{ "ath12k_aux_ucode.bin", "4db9df6fdac982752f71c513f174da7e22307a769a9d49fd336b054919c9451e" },
		{ "ath12k_qdss.cfg", "4683d8683437a11172723dc5820801aaaf5eb082336875a7664142582cc90cbb" },
		{ "ath12k_regdb.bin", "365026525f6a9a1ebf0668b8c61fb1300bfdb2450148e994b9a4ca66257e7e43" },
	};
	uint64_t size = 0;
	int disk = -1;
	const uint8_t *d;
	uint8_t dg[32];
	SHA256_CTX c;
	uint32_t i;

	for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		if (strcmp(name, files[i].name) == 0) {
			break;
		}
	}
	if (i == sizeof(files) / sizeof(files[0])) {
		return NULL;
	}
	d = redwood_image_file("fw", files[i].name, &size, &disk);
	if (d == NULL || size == 0 || size > (16u << 20)) {
		return NULL;
	}
	SHA256_Init(&c);
	SHA256_Update(&c, d, (size_t)size);
	SHA256_Final(dg, &c);
	{
		static const char h[] = "0123456789abcdef";
		char hex[65];

		for (uint32_t k = 0; k < 32; k++) {
			hex[2 * k] = h[dg[k] >> 4];
			hex[2 * k + 1] = h[dg[k] & 15];
		}
		hex[64] = 0;
		if (strcmp(hex, files[i].sha) != 0) {
			return NULL;
		}
	}
	if (len != NULL) {
		*len = (uint32_t)size;
	}
	return d;
}

void
iceland_ath12k_link(void)
{
	/* 23e2g: bus master on BOTH the endpoint and the root port. Linux's pci_set_master only turns on the endpoint
	 * (the board layer has no pci_enable_bridge); without the root port's Bus Master Enable the chip's PBL DMA
	 * completes as Unsupported Request and the PBL reports SYS_ERR (MHISTATUS 0xff04) instead of READY. */
	e2_bm_on(e2_cfg, "icepcie_lx handoff");
	/* the endpoint's MHI BAR, mapped here (e2_bar1m is only mapped inside e2_sw_reset(), which the (B) route skips) */
	iceland_ath12k_bar = ml_io_map_unmappable(0x40400000u, 0x200000, VM_WIMG_IO);
	iceland_ath12k_conf = e2_cfg;
	iceland_ath12k_dma_pa = q_pa;
	iceland_ath12k_dma_va = q_va;
	iceland_ath12k_dma_size = Q_ARENA;
	iceland_ath12k_msi = e2_iova + 0xf0000;
	say("icepcie: ath12k: link handed off (BAR %#lx, conf %#lx, dma %#llx %#lx %u B, msi %#llx)\n",
	    iceland_ath12k_bar, iceland_ath12k_conf, iceland_ath12k_dma_pa, iceland_ath12k_dma_va,
	    iceland_ath12k_dma_size, iceland_ath12k_msi);
}

/* (B) route: the ath12k driver calls this from its crash handler (MHI_CB_EE_RDDM) to read the SMMU bank-9 fault
 * registers, so a firmware Master Abort / translation fault leaves its faulting IOVA in FAR. Reads only. */
/*
/*
 * 46cn2m22: the endpoint's Device Control, read where it is still readable (kept for e2_bm_on).
 */
static void
e2_devctl_log(const char *when)
{
	if (e2_cfg != 0) {
		uint32_t cap = io_rd(e2_cfg, 0x34) & 0xfcu, devctl = 0, ncap = 0;

		for (uint32_t g = 0; cap >= 0x40 && cap <= 0xfc && g < 48; g++) {
			uint32_t w = io_rd(e2_cfg, cap);

			if (w == 0 || w == 0xffffffffu) {
				break;
			}
			ncap++;
			if ((w & 0xff) == 0x10) {
				devctl = (io_rd(e2_cfg, cap + 0x08) >> 16) & 0xffff;
				break;
			}
			cap = (w >> 8) & 0xfcu;
		}
		say("icepcie: ath12k: pcie %s: id %04x:%04x DevCtl %04x (%u caps walked; Enable No Snoop %s)\n",
		    when, io_rd(e2_cfg, 0x00) & 0xffff, io_rd(e2_cfg, 0x00) >> 16, devctl, ncap,
		    (devctl & (1u << 11)) ? "ENABLED" : "off");
	}
	/* the root port's own view (DBI window, still readable when the endpoint's config space is not): DLL link active,
	 * link speed/width, and the LTSSM state - did the link drop, and when did these disagree? */
	if (e2_dbi != 0) {
		uint32_t lnk = io_rd(e2_dbi, 0x80);

		say("icepcie: ath12k: rp %s: lnkctl/sta %08x (speed %u width x%u DLLLA %u) LTSSM %08x sec-status %04x\n",
		    when, lnk, (lnk >> 16) & 0xf, (lnk >> 20) & 0x3f, (lnk >> 29) & 1,
		    io_rd(e2_dbi, 0x728) & 0x3f, io_rd(e2_dbi, 0x1c) >> 16);
	}
}

void
iceland_smmu_fault_read(void)
{
	if (e5_cb == 0) {
		say("icepcie: ath12k: smmu fault read: bank 9 not mapped\n");
		return;
	}
	say("icepcie: ath12k: smmu bank %u FSR %08x (fault bits %08x) FAR %08x_%08x FSYNR0 %08x\n",
	    E2A_BANK, io_rd(e5_cb, 0x58), io_rd(e5_cb, 0x58) & ~0x600u,
	    io_rd(e5_cb, 0x64), io_rd(e5_cb, 0x60), io_rd(e5_cb, 0x68));
	/* the device-side attribute overrides: the CB's SCTLR/ACTLR (ACTLR can force cacheable/system-cache) and the
	 * SID 0x1400/0x1401 stream entry (SMR/S2CR: MTCFG/MEMATTR/SHCFG can override the page-table attrs) */
	say("icepcie: ath12k: smmu bank %u SCTLR %08x ACTLR %08x; SMR %08x S2CR %08x\n",
	    E2A_BANK, io_rd(e5_cb, 0x00), io_rd(e5_cb, 0x04),
	    e5_gr0 ? io_rd(e5_gr0, 0x800 + 4 * E2A_SMR) : 0,
	    e5_gr0 ? io_rd(e5_gr0, 0xc00 + 4 * E2A_SMR) : 0);
	e2_devctl_log("at the fault");
	/* a zero bank-9 CFSR only covers faults routed to bank 9: the global registers catch unmatched streams (USF) and
	 * the other banks catch faults we never expect; sweep them so "no SMMU fault" is not an assumption */
	if (e5_gr0 != 0) {
		say("icepcie: ath12k: smmu GFSR %08x GFSYNR0 %08x GFSYNR1 %08x\n",
		    io_rd(e5_gr0, 0x48), io_rd(e5_gr0, 0x50), io_rd(e5_gr0, 0x54));
	}
	if (e5_cbs != 0 && e5_cbs_count != 0) {
		uint32_t hit = 0;

		for (uint32_t b = 0; b < e5_cbs_count; b++) {
			uint32_t fsr = io_rd(e5_cbs + b * e5_cbs_stride, 0x58);

			if (fsr != 0) {
				say("icepcie: ath12k: smmu bank %u CFSR %08x FAR %08x_%08x\n", b, fsr,
				    io_rd(e5_cbs + b * e5_cbs_stride, 0x64), io_rd(e5_cbs + b * e5_cbs_stride, 0x60));
				hit++;
			}
		}
		if (hit == 0) {
			say("icepcie: ath12k: smmu banks 0..%u all CFSR 0 (no context bank reported a fault)\n",
			    e5_cbs_count - 1);
		}
	}
}

void
hakios_iceland_harvest_init(void)
{
	thread_t thread;
	char name[MAXCOMLEN + 1] = { 0 };

	if (PE_parse_boot_argn("icepathlog", name, sizeof(name)) && name[0] != 0) {
		strlcpy(pathlog_name, name, sizeof(pathlog_name));
		say("icepath: failed opens of %s logged (400 at most)\n", pathlog_name);
	}
	PE_parse_boot_argn("icedpu", &icedpu, sizeof(icedpu));
	PE_parse_boot_argn("iceidle", &iceidle, sizeof(iceidle));
	PE_parse_boot_argn("icehw", &icehw, sizeof(icehw));
	PE_parse_boot_argn("icewifi", &icewifi, sizeof(icewifi));
	PE_parse_boot_argn("icepcie", &icepcie, sizeof(icepcie));
	PE_parse_boot_argn("icepcie_lx", &icepcie_lx, sizeof(icepcie_lx));
	PE_parse_boot_argn("icedsi", &icedsi, sizeof(icedsi));
	PE_parse_boot_argn("icespmi", &icespmi, sizeof(icespmi));
	PE_parse_boot_argn("icegeni", &icegeni, sizeof(icegeni));
	if ((icegeni == 2 || icegeni == 3) && (icewifi < 2 || icespmi < 3)) {
		say("icegeni: 23h needs icewifi=2 icespmi=3 (the bt-enable hold): not run\n");
	}
	{
		/*
		 * scan40 (23bt3, icegeni_bt=3/4): /dev/cu.bluetooth + /dev/uart.bluetooth and RedwoodBT's 'bluetooth' service now,
		 * at kernel start, as the Xiaomi port does: bluetoothd looks for them as soon as it runs. The address and the
		 * kernel control follow when the controller is up (hr_start, ~1 min in).
		 */
		int bt = 0;

		PE_parse_boot_argn("icegeni_bt", &bt, sizeof(bt));
		if (bt == 3 || bt == 4) {
			if (icegeni == 3 && icewifi >= 2 && icespmi >= 3) {
				hakios_dada_bt_make_node();
			} else {
				say("icegeni: 23bt3 needs icegeni=3 icewifi=2 icespmi=3: no bluetooth node made\n");
			}
		}
	}
	if (icepcie && icewifi < 2) {
		say("icepcie: needs icewifi=2 in the same run (23c2): PCIe0 not touched\n");
	}
	if (!icedpu && !iceidle && !icehw && !icewifi && !icedsi && !icespmi && !icegeni) {
		return;
	}
	say("iceh: icedpu=%d iceidle=%d icehw=%d icewifi=%d (thread starts its steps at 20 s)\n", icedpu, iceidle, icehw,
	    icewifi);
	if (kernel_thread_start(harvest_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

#endif /* !defined(XNU_TARGET_OS_OSX) */
