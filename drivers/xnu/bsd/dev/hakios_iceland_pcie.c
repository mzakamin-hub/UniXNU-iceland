/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/*
 * hakios_iceland_pcie.c - macOS: the Pad 4's PCIe0 and WCN7860 brought up for the ath12k driver, and put back.
 *
 * Boot-arg icepcie_lx=1 (default off: nothing here is mapped, read or written). The iPadOS target does this in
 * hakios_iceland_harvest.c's thread (wifi_power, pcie_d1, pcie_d2, pcie_e1, pcie_e2a), one boot-arg per step; this
 * is the same sequence with the values of the last run that reached the scan there through this boot chain
 * (runs/p4-1/20261113-032100: icewifi=2 icewifi_hpm=1 icepcie=5 icepcie_sid=1 icepcie_lowdma=1 icepcie_sn4=1),
 * without the steps the ath12k route never uses (harvest's own BHI / MHI / QMI and their arenas). Register names
 * and values are Linux's (gcc-kaanapali.c, pcie-qcom.c ops_1_9_0, phy-qcom-qmp-pcie.c, pwrseq-qcom-wcn.c,
 * arm-smmu.c), as harvest.c's comments say step by step.
 *
 *   hakios_iceland_pcie_up()       from the driver's thread: true = the link is up and handed to the driver
 *   hakios_iceland_pcie_stop()     from a thread at the run's end (reset-after): the driver stopped, then the undo
 *   hakios_iceland_pcie_quiesce()  from loader_return() (A3 re-entry, a panic's end): the undo, no waiting on a thread
 *
 * The undo leaves what the bring-up found: bus master off, the apps SMMU's stream 13 invalid again and bank 9
 * off, the endpoint's BAR and the root port's window, the iATU, the BDF-to-SID table, LTSSM off, PERST# asserted,
 * the PHY in reset, the clock votes, both GDSCs collapsed, WLAN_EN (gpio16) low. Kept: the RPMh regulator votes
 * (shared rails, counted with the Bluetooth half: hakios_iceland_wcn_rails_get / _put; a release could take the boot
 * chain's vote with it, harvest.c:10598-10607) and the bank's CBAR /
 * CBA2R (the hypervisor refuses the write back to a stage-2 type from EL1, hakios_iceland_adsp.c:3275-3281).
 *
 * The apps SMMU (0x15000000) is shared with the UFS (stream 0x60: SMR 0, bank 0). Written here: SMR 13, S2CR 13,
 * CBAR 9, CBA2R 9 and context bank 9, nothing else; never sCR0 or a global TLB command. SMR 0 / S2CR 0 and bank
 * 0's SCTLR / TTBR0 are read before the first write and after the undo and compared.
 *
 * The firmware and the private network list are not files here (the macOS kit has no md1): the private build links
 * one packed object (XNU_WIFI_PACK_OBJECT, made outside every repository) into __BOOTDATA, which the kernel gives
 * back at lockdown; with icepcie_lx=1 it is copied out before that. No object: no firmware, nothing is touched.
 */
#if defined(XNU_TARGET_OS_OSX)
#include <stdint.h>
#include <stdbool.h>
#include <string.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <kern/clock.h>
#include <kern/startup.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <machine/machine_routines.h>
#include <mach/vm_param.h>
#include <vm/memory_types.h>
#include <vm/vm_kern.h>
#include <vm/vm_kern_xnu.h>
#include <libkern/crypto/sha2.h>

extern vm_offset_t ml_io_map_unmappable(vm_offset_t, vm_size_t, unsigned int);
extern vm_offset_t ml_io_map_wcomb(vm_offset_t phys_addr, vm_size_t size);
extern uint64_t kvtophys(vm_offset_t va);
extern void IOSleep(unsigned int milliseconds);
extern unsigned long gPhysBase, gPhysSize;
extern boolean_t pmap_valid_page(ppnum_t pn);
extern uint64_t hakios_normal_nc_lo, hakios_normal_nc_hi;       /* osfmk/arm/pmap/pmap.c */
extern uint32_t psci_smp_hvc;                                    /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */
extern int hakios_iceland_rpmh_vote(const char *name, int32_t mode, uint32_t uv, bool enable);
extern int hakios_iceland_rpmh_release(const char *name);
extern int hakios_iceland_rpmh_bcm(const char *name, bool up);

bool hakios_iceland_pcie_up(void);
int hakios_iceland_wcn_rails_get(const char *who);
void hakios_iceland_wcn_rails_put(const char *who);
void hakios_iceland_pcie_stop(void);
void hakios_iceland_pcie_quiesce(void);
int hakios_iceland_pcie_stopping(void);
void hakios_iceland_pcie_driver_done(void);
const uint8_t *hakios_iceland_wifi_blob(const char *name, uint64_t *size);
const uint8_t *iceland_ath12k_fw(const char *name, uint32_t *len);
void iceland_smmu_fault_read(void);
int hakios_iceland_pcie_imsi_on(uint32_t bits);
uint32_t hakios_iceland_pcie_imsi_take(void);
void hakios_iceland_pcie_imsi_unmask(void);
uint32_t hakios_iceland_pcie_imsi_pending(void);
void hakios_iceland_pcie_imsi_off(const char *why);

#include "hakios_iceland_pcie_tbl.h"

/* ---- the packed private object: { char name[32]; uint64_t size; data, padded to 8 } ..., weak and empty by default ---- */
__attribute__((weak, visibility("hidden"))) const uint8_t native_wifi_pack[8] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t native_wifi_pack_size = 0;
static const uint8_t *pack;
static uint64_t pack_size;

static void
wifi_pack_keep(void)
{
	uint32_t lx = 0, bt = 0;
	vm_offset_t va = 0;
	uint64_t n = native_wifi_pack_size;

	/* kept for the Wi-Fi driver (icepcie_lx=1) or the Bluetooth download (icebt>=2: hakios_iceland_bt.c) */
	PE_parse_boot_argn("icepcie_lx", &lx, sizeof(lx));
	PE_parse_boot_argn("icebt", &bt, sizeof(bt));
	if (n == 0 || (lx == 0 && bt < 2)) {
		return;
	}
	/*
	 * P123-T4.3 (twin report T4; method: UniXNU-iceland audio/IcelandAdspProbe.cpp:758-763, BSD-2-Clause-Patent): no copy. The
	 * pack lies in __BOOTDATA (__icefw), which the kernel keeps for good (osfmk/arm64/arm_vm_init.c, kc-segment-release's
	 * comment: "arm_vm_prot_finalize()'s request for it is dropped"), so the readers take it in place: 8341744 B of wired memory
	 * not taken at every start. icepcie_packcopy=1 = the copy as before (the old line "pack kept"); built in 0.
	 */
	uint32_t copy = 0;

	PE_parse_boot_argn("icepcie_packcopy", &copy, sizeof(copy));
	if (copy == 0) {
		pack = native_wifi_pack;
		pack_size = n;
		printf("icepcie: pack in place: %llu B (no copy; icepcie_packcopy=1 copies it as before)\n", n);
		return;
	}
	if (kmem_alloc(kernel_map, &va, round_page(n), KMA_KOBJECT | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("icepcie: pack: no memory for %llu B\n", n);
		return;
	}
	memcpy((void *)va, native_wifi_pack, (size_t)n);
	pack = (const uint8_t *)va;
	pack_size = n;
	printf("icepcie: pack kept: %llu B\n", n);
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, wifi_pack_keep);

const uint8_t *
hakios_iceland_wifi_blob(const char *name, uint64_t *size)
{
	uint64_t o = 0;

	while (pack != NULL && o + 40 <= pack_size) {
		uint64_t n;

		memcpy(&n, pack + o + 32, 8);
		if (pack[o] == 0 || pack[o + 31] != 0 || n > pack_size - o - 40) {
			break;
		}
		if (strcmp((const char *)pack + o, name) == 0) {
			*size = n;
			return pack + o + 40;
		}
		o += 40 + ((n + 7) & ~7ull);
	}
	return NULL;
}

const uint8_t *
iceland_ath12k_fw(const char *name, uint32_t *len)
{
	/* sha256-pinned (iceland-firmware ath12k/WCN7860/hw2.0), as the iPadOS target's md1 fw/ files */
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
	static const char h[] = "0123456789abcdef";
	uint64_t size = 0;
	const uint8_t *d;
	uint8_t dg[32];
	char hex[65];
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
	d = hakios_iceland_wifi_blob(files[i].name, &size);
	if (d == NULL || size == 0 || size > (16u << 20)) {
		return NULL;
	}
	SHA256_Init(&c);
	SHA256_Update(&c, d, (size_t)size);
	SHA256_Final(dg, &c);
	for (uint32_t k = 0; k < 32; k++) {
		hex[2 * k] = h[dg[k] >> 4];
		hex[2 * k + 1] = h[dg[k] & 15];
	}
	hex[64] = 0;
	if (strcmp(hex, files[i].sha) != 0) {
		return NULL;
	}
	if (len != NULL) {
		*len = (uint32_t)size;
	}
	return d;
}

/*
 * ---- the driver object's interface (nw_abi.h: nw_wifi_*), weak and inert ----
 * ld64 does not link the kernel with an undefined weak reference (run w2-wifi trial 1: 29 "Undefined symbols",
 * every nw_wifi_* the board layer and hakios_iceland_wlan.c declare weak), so a kernel without ath12k.o - every
 * build but the private one - needs definitions. The private build's ath12k.o defines the same names strong and
 * wins, as the GPU firmware's images do (hidden for the same reason, hakios_iceland_gpu.c:860-879). Absent is told
 * by nw_wifi_stats.stage, which the real driver starts at 0.
 */
#define NW_WEAK         __attribute__((weak, visibility("hidden")))
#define NW_ABSENT       0x6e6f6c78u
struct nw_stats_shape { uint32_t stage, scans, frames, beacons, bss_seen; int last_err; };
NW_WEAK struct nw_stats_shape nw_wifi_stats = { .stage = NW_ABSENT };
NW_WEAK volatile uint64_t nw_wifi_where[4];
NW_WEAK unsigned long long nw_wifi_om_ready_us, nw_wifi_om_step_max;
NW_WEAK unsigned int nw_wifi_om_ext[16], nw_wifi_om_ext_poll[16], nw_wifi_om_ext_work[16], nw_wifi_om_ce_svc[16];
NW_WEAK unsigned int nw_wifi_om_ce_rx[16], nw_wifi_om_ce_tx[16], nw_wifi_om_irq_num[64], nw_wifi_om_irq_calls[64];
NW_WEAK unsigned char nw_wifi_om_irq_dp[64];
NW_WEAK unsigned int nw_wifi_om_step_hist[6], nw_wifi_om_cmds, nw_wifi_om_evts, nw_wifi_om_quiet;
#define NW_NONE(name)   NW_WEAK int name(void); NW_WEAK int name(void) { return -1; }
NW_NONE(nw_wifi_start) NW_NONE(nw_wifi_step) NW_NONE(nw_wifi_scan) NW_NONE(nw_wifi_bss_count) NW_NONE(nw_wifi_bss_get)
NW_NONE(nw_wifi_connect) NW_NONE(nw_wifi_disconnect) NW_NONE(nw_wifi_tx)
#define NW_VOID(name)   NW_WEAK void name(void); NW_WEAK void name(void) { }
NW_VOID(nw_wifi_stop) NW_VOID(nw_wifi_set_events) NW_VOID(nw_wifi_status_get) NW_VOID(nw_wifi_tx_reasons)
NW_VOID(nw_wifi_phy_get)        /* WIFIRACE W1 icewifi_phy: nothing filled in = no link known */
NW_NONE(nw_wifi_txq_taken)      /* WIFIRACE icewifi_spin: a constant = no frame taken from en0's queue */
NW_NONE(nw_wifi_chan_list)      /* P123-K5: -1 = the object has no channel list: the menu keeps its fixed one */
NW_NONE(nw_wifi_country)        /* P123-K6: -1 = the object cannot be asked for a country */
NW_NONE(nw_wifi_scan_chan)      /* SURV10G W1 icewifi_fj: -1 = no channel call here: the menu sends the plain scan */
NW_VOID(nw_wifi_awdl_set_events) NW_VOID(nw_wifi_awdl_status_get) NW_VOID(nw_wifi_awdl_sleep_quiesce)
NW_NONE(nw_wifi_awdl_configure) NW_NONE(nw_wifi_awdl_tx) NW_NONE(nw_wifi_awdl_set_chanseq)
NW_NONE(nw_wifi_awdl_tx_action) NW_NONE(nw_wifi_awdl_set_service_tlvs)

/* INST17R7D (icewifi_eapol): the two calls eapolclient's keys need (hakios_iceland_wifimenu.c states them). A kernel whose object lacks them
 * gets these stubs: -4096, which wifimenu.c reads as "absent" (a real object refuses the probe's invalid cipher with another value). */
NW_WEAK int nw_wifi_connect_eapol(const uint8_t *ssid, size_t len, const uint8_t *bssid, uint32_t akm_mask);
NW_WEAK int
nw_wifi_connect_eapol(__unused const uint8_t *ssid, __unused size_t len, __unused const uint8_t *bssid, __unused uint32_t akm_mask)
{
	return -4096;
}
/* P123-WPA3 (icewifi_sae): the same for a join by WPA3 (a real object answers the probe's empty name with -1) */
NW_WEAK int nw_wifi_connect_sae(const uint8_t *ssid, size_t len, const uint8_t *bssid, const uint8_t *pass, size_t plen);
NW_WEAK int
nw_wifi_connect_sae(__unused const uint8_t *ssid, __unused size_t len, __unused const uint8_t *bssid, __unused const uint8_t *pass,
    __unused size_t plen)
{
	return -4096;
}
NW_WEAK int nw_wifi_regdomain(uint8_t cc[2]);   /* INST17R7D: the firmware's confirmed country: 0 = not known (no object) */
NW_WEAK int
nw_wifi_regdomain(__unused uint8_t cc[2])
{
	return 0;
}
NW_WEAK int nw_wifi_install_key(uint32_t cipher, uint32_t index, const uint8_t *mac, const uint8_t *key, size_t key_len, const uint8_t *rsc,
    size_t rsc_len);
NW_WEAK int
nw_wifi_install_key(__unused uint32_t cipher, __unused uint32_t index, __unused const uint8_t *mac, __unused const uint8_t *key,
    __unused size_t key_len, __unused const uint8_t *rsc, __unused size_t rsc_len)
{
	return -4096;
}

/* ---- the board layer's getters (hakios_iceland_ath12k.c) ---- */
vm_offset_t iceland_ath12k_bar;      /* the endpoint's MHI BAR */
vm_offset_t iceland_ath12k_conf;     /* the endpoint's config space */
uint64_t iceland_ath12k_dma_pa;      /* the DMA arena's bus base (IOVA == PA) */
vm_offset_t iceland_ath12k_dma_va;
uint32_t iceland_ath12k_dma_size;
uint64_t iceland_ath12k_msi;         /* the MSI sink (inside the 1 MB buffer) */

/* ---- registers ---- */
#define GCC_PA          0x00100000u
#define TLMM_PA         0x0f100000u
#define SMMU_PA         0x15000000u
#define SMR_N           13u
#define BANK_N          9u
#define ASID_N          10u
#define CBAR_OURS       (1u << 16 | 3u << 8 | 0xfu << 12)       /* 0x1f300: stage 1, stage 2 bypass, NSH, WB */
#define BUF_SIZE        (1u << 20)
#define Q_ARENA         (52u << 20)
#define EP_ID           0x110e17cbu

/* what is done, for the undo */
#define D_PWR   0x001u  /* gpio16 high */
#define D_GDSC  0x002u
#define D_CLK   0x004u
#define D_D2    0x008u  /* PERST# driven, the rchng RCG changed */
#define D_PHY   0x010u
#define D_LTSSM 0x020u
#define D_SID   0x040u
#define D_ATU0  0x080u
#define D_E1    0x100u
#define D_SMMU  0x200u
#define D_BM    0x400u
#define D_SN4   0x800u
#define D_RAIL  0x1000u /* the PMU's rails taken (hakios_iceland_wcn_rails_get) */
#define D_PIPEF 0x2000u /* STAB: the pipe clock's two force bits set (icepcie_force=1) */
#define PIPE_FORCE      (1u << 14 | 1u << 13)
static uint32_t pipe_found;             /* the pipe CBCR as found (STAB) */

static vm_offset_t gcc, tcsr, parf, phy, dbi, atu, cfg, p16, p18, p102, gr0, gr1, cb, cb0;
static struct {
	uint32_t c16, i16, c102, i102, rcg, mux, pd, g0, g1, v0, v8, v18, t0, sidcfg, smr, s2cr, epcmd, bar0, bar1, rpcmd,
	    rpwin, xcap, ufs[4];
	bool bar64;
} f;                                    /* as found */
static uint32_t sidtbl[256];
static volatile uint32_t done, down_once, stop_req, drv_done, drv_run, up_busy;
static uint64_t buf_pa, q_pa;
static vm_offset_t q_va;

static inline uint32_t
rd(vm_offset_t b, uint32_t o)
{
	return *(volatile uint32_t *)(b + o);
}

/* every write: the value before, the value written, the read-back */
static void
pw(vm_offset_t b, const char *n, uint32_t o, uint32_t v)
{
	uint32_t was = rd(b, o);

	*(volatile uint32_t *)(b + o) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
	printf("icepcie: %s +%x %08x > %08x = %08x\n", n, o, was, v, rd(b, o));
}

static vm_offset_t
iomap(uint64_t pa, vm_size_t n)
{
	return ml_io_map_unmappable((vm_offset_t)pa, n, VM_WIMG_IO);
}

static void
clean(vm_offset_t va, vm_size_t size)
{
	for (vm_offset_t l = va & ~63ul; l < va + size; l += 64) {
		__asm__ volatile ("dc civac, %0" : : "r" (l) : "memory");
	}
	__asm__ volatile ("dsb sy" ::: "memory");
}

static bool
link_is_up(void)
{
	return dbi != 0 && f.xcap != 0 && ((rd(dbi, f.xcap + 0x10) >> 29) & 1);
}

/* ---- the apps SMMU: SMR 13 -> bank 9 for PCIe0's streams 0x1400 / 0x1401 (harvest.c pcie_e2a) ---- */
static void
ufs_census(const char *when, bool compare)
{
	uint32_t v[4] = { rd(gr0, 0x800), rd(gr0, 0xc00), cb0 ? rd(cb0, 0x0) : 0, cb0 ? rd(cb0, 0x20) : 0 };

	printf("icepcie: smmu UFS %s: SMR0 %08x S2CR0 %08x bank0 SCTLR %08x TTBR0 %08x%s\n", when, v[0], v[1], v[2], v[3],
	    !compare ? "" : memcmp(v, f.ufs, sizeof(v)) == 0 ? " (unchanged)" : " (CHANGED)");
	if (!compare) {
		memcpy(f.ufs, v, sizeof(v));
	}
}

static bool
smmu_on(void)
{
	uint32_t id0, id1, nsmr, ncb, page, numpage, cbar0, sctlr0;
	uint64_t low = 0, mb = 0, *l1, *l2, *l3, *lq;
	vm_offset_t tables = 0, qt = 0, buf;

	gr0 = iomap(SMMU_PA, 0x1000);
	if (gr0 == 0) {
		return false;
	}
	id0 = rd(gr0, 0x20);
	id1 = rd(gr0, 0x24);
	nsmr = id0 & 0xff;
	ncb = id1 & 0xff;
	page = (id1 & (1u << 31)) ? 0x10000 : 0x1000;
	numpage = 1u << (((id1 >> 28) & 7) + 1);
	gr1 = iomap(SMMU_PA + page, 0x1000);
	cb = iomap(SMMU_PA + (uint64_t)(numpage + BANK_N) * page, 0x1000);
	if (gr1 == 0 || cb == 0 || SMR_N >= nsmr || BANK_N >= ncb) {
		printf("icepcie: smmu REFUSED: %u SMRs, %u banks\n", nsmr, ncb);
		return false;
	}
	/* the UFS's bank (S2CR 0's), for the census's reads */
	if (((rd(gr0, 0xc00) >> 16) & 3) == 0 && (rd(gr0, 0xc00) & 0xff) < ncb) {
		cb0 = iomap(SMMU_PA + (uint64_t)(numpage + (rd(gr0, 0xc00) & 0xff)) * page, 0x1000);
	}
	f.smr = rd(gr0, 0x800 + 4 * SMR_N);
	f.s2cr = rd(gr0, 0xc00 + 4 * SMR_N);
	cbar0 = rd(gr1, 4 * BANK_N);
	sctlr0 = rd(cb, 0);
	printf("icepcie: smmu as found: SMR%u %08x S2CR %08x; bank %u CBAR %08x SCTLR %08x (%u SMRs, %u banks)\n", SMR_N, f.smr,
	    f.s2cr, BANK_N, cbar0, sctlr0, nsmr, ncb);
	if ((f.smr >> 31) || (sctlr0 & 1) || (cbar0 != 0 && cbar0 != CBAR_OURS)) {
		printf("icepcie: smmu REFUSED: SMR %u or bank %u not free\n", SMR_N, BANK_N);
		return false;
	}
	for (uint32_t i = 0; i < nsmr; i++) {
		uint32_t smr = rd(gr0, 0x800 + 4 * i), s2cr = rd(gr0, 0xc00 + 4 * i);

		if (!(smr >> 31)) {
			continue;
		}
		if ((((0x1400u ^ smr) & ~(smr >> 16) & 0x7fff) == 0) || (((0x1401u ^ smr) & ~(smr >> 16) & 0x7fff) == 0) ||
		    (((s2cr >> 16) & 3) == 0 && (s2cr & 0xff) == BANK_N)) {
			printf("icepcie: smmu REFUSED: SMR %u (%08x, S2CR %08x) has PCIe0's streams or bank %u\n", i, smr, s2cr, BANK_N);
			return false;
		}
	}
	/* the arenas: the loader's lowdma window, outside everything the kernel manages */
	if (!PE_parse_boot_argn("lowdma", &low, sizeof(low)) || !PE_parse_boot_argn("lowdma_mb", &mb, sizeof(mb)) ||
	    low == 0 || (low & 0x1fffff) || mb < 80 || low + (mb << 20) > 0x100000000ULL) {
		printf("icepcie: REFUSED: no lowdma= / lowdma_mb= (2 MB aligned, 80 MB or more, below 4 GB)\n");
		return false;
	}
	buf_pa = low + (4ull << 20);
	q_pa = low + (24ull << 20);
	for (uint64_t pa = buf_pa; pa < q_pa + Q_ARENA; pa += 0x100000) {
		if ((pa >= gPhysBase && pa < (uint64_t)gPhysBase + gPhysSize) || pmap_valid_page((ppnum_t)atop_64(pa))) {
			printf("icepcie: REFUSED: lowdma page %#llx is the kernel's memory\n", pa);
			return false;
		}
	}
	if ((buf_pa >> 30) != ((q_pa + Q_ARENA - 1) >> 30)) {
		printf("icepcie: REFUSED: lowdma crosses a 1 GB slot\n");
		return false;
	}
	hakios_normal_nc_lo = buf_pa;
	hakios_normal_nc_hi = q_pa + Q_ARENA;
	buf = ml_io_map_wcomb((vm_offset_t)buf_pa, BUF_SIZE);
	q_va = ml_io_map_wcomb((vm_offset_t)q_pa, Q_ARENA);
	/* 4 KB tables whatever the kernel's page size: level 1 / 2 / 3 (the buffer), 26 level-3 tables (the arena) */
	if (buf == 0 || q_va == 0 ||
	    kmem_alloc(kernel_map, &tables, 3 * 0x1000, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS ||
	    kmem_alloc(kernel_map, &qt, 26 * 0x1000, KMA_KOBJECT | KMA_ZERO | KMA_DATA, VM_KERN_MEMORY_IOKIT) != KERN_SUCCESS) {
		printf("icepcie: REFUSED: arenas or tables not mapped\n");
		return false;
	}
	bzero((void *)buf, BUF_SIZE);
	bzero((void *)q_va, Q_ARENA);
	l1 = (uint64_t *)tables;
	l2 = (uint64_t *)(tables + 0x1000);
	l3 = (uint64_t *)(tables + 0x2000);
	lq = (uint64_t *)qt;
	l1[(buf_pa >> 30) & 0x1ff] = kvtophys(tables + 0x1000) | 3;
	l2[(buf_pa >> 21) & 0x1ff] = kvtophys(tables + 0x2000) | 3;
	/* Normal non-cacheable (AttrIndx 0), outer shareable, access flag, read/write, nG, XN; IOVA == PA */
	for (uint32_t i = 0; i < BUF_SIZE / 0x1000; i++) {
		l3[((buf_pa >> 12) & 0x1ff) + i] = (buf_pa + i * 0x1000ull) | 3 | 1ull << 10 | 2ull << 8 | 1ull << 6 | 1ull << 11 |
		    3ull << 53;
	}
	for (uint32_t k = 0; k < Q_ARENA >> 21; k++) {
		l2[((q_pa >> 21) & 0x1ff) + k] = kvtophys(qt + k * 0x1000) | 3;
	}
	for (uint32_t i = 0; i < Q_ARENA / 0x1000; i++) {
		lq[i] = (q_pa + i * 0x1000ull) | 3 | 1ull << 10 | 2ull << 8 | 1ull << 6 | 1ull << 11 | 3ull << 53;
	}
	clean(tables, 3 * 0x1000);
	clean(qt, 26 * 0x1000);
	printf("icepcie: arenas: 1 MB at %#llx, %u MB at %#llx, tables %#llx\n", buf_pa, Q_ARENA >> 20, q_pa,
	    (uint64_t)kvtophys(tables));
	ufs_census("before", false);
	/* a census that reads all-ones is not a census: stop before the first write */
	if (f.ufs[0] == 0xffffffffu || f.ufs[1] == 0xffffffffu || (cb0 != 0 && (f.ufs[2] == 0xffffffffu || f.ufs[3] == 0xffffffffu))) {
		printf("icepcie: smmu REFUSED: the UFS census reads all-ones: nothing written\n");
		return false;
	}
	done |= D_SMMU;
	pw(gr1, "CBA2R", 0x800 + 4 * BANK_N, 1);
	pw(gr1, "CBAR", 4 * BANK_N, CBAR_OURS);
	pw(cb, "TCR2", 0x10, 2u | 7u << 15);
	pw(cb, "TTBR0lo", 0x20, (uint32_t)kvtophys(tables));
	pw(cb, "TTBR0hi", 0x24, (uint32_t)(kvtophys(tables) >> 32) | ASID_N << 16);
	pw(cb, "TCR", 0x30, 1u << 23 | 3u << 12 | 1u << 10 | 1u << 8 | 32u);
	pw(cb, "MAIR0", 0x38, 0x44u | 0xffu << 8 | 0x04u << 16 | 0xf4u << 24);
	pw(cb, "MAIR1", 0x3c, 0);
	pw(cb, "TLBIASID", 0x610, ASID_N);
	pw(cb, "TLBSYNC", 0x7f0, 0);
	for (int i = 0; i < 1000 && (rd(cb, 0x7f4) & 1); i++) {
		delay(10);
	}
	pw(cb, "FSR", 0x58, rd(cb, 0x58));
	pw(cb, "SCTLR", 0x0, 1u << 5 | 1u << 2 | 1u << 1 | 1u << 0 | 1u << 12);
	pw(gr0, "S2CR", 0xc00 + 4 * SMR_N, BANK_N);
	pw(gr0, "SMR", 0x800 + 4 * SMR_N, 1u << 31 | 1u << 16 | 0x1400u);
	/* SMR-READBACK: the hypervisor vets SMR writes (an unlisted SID reads back 0); a fixed slot: no other to try */
	if (rd(gr0, 0x800 + 4 * SMR_N) != (1u << 31 | 1u << 16 | 0x1400u)) {
		printf("icepcie: smmu REFUSED: SMR %u read back %08x: not taken (the hypervisor vets SMRs)\n", SMR_N,
		    rd(gr0, 0x800 + 4 * SMR_N));
		return false;
	}
	IOSleep(100);
	/* FSR bits 10:9 are the format, not a fault */
	if ((rd(cb, 0x58) & ~0x600u) != 0) {
		printf("icepcie: smmu FAULT on bank %u: FSR %08x FAR %08x_%08x\n", BANK_N, rd(cb, 0x58), rd(cb, 0x64), rd(cb, 0x60));
		return false;
	}
	printf("icepcie: smmu PASS: SMR %u -> bank %u, no fault\n", SMR_N, BANK_N);
	return true;
}

/* SMR invalid first (the streams fault again, as found), S2CR as found, the bank off; CBAR / CBA2R stay (see the top) */
static void
smmu_off(void)
{
	pw(gr0, "SMR", 0x800 + 4 * SMR_N, f.smr);
	pw(gr0, "S2CR", 0xc00 + 4 * SMR_N, f.s2cr);
	pw(cb, "SCTLR", 0x0, 0);
	pw(cb, "TLBIASID", 0x610, ASID_N);
	pw(cb, "TLBSYNC", 0x7f0, 0);
	for (int i = 0; i < 1000 && (rd(cb, 0x7f4) & 1); i++) {
		delay(10);
	}
	pw(cb, "FSR", 0x58, rd(cb, 0x58));
	pw(cb, "TTBR0lo", 0x20, 0);
	pw(cb, "TTBR0hi", 0x24, 0);
	pw(cb, "TCR", 0x30, 0);
	pw(cb, "TCR2", 0x10, 0);
	pw(cb, "MAIR0", 0x38, 0);
	ufs_census("after", true);
}

/* the ath12k driver's crash handler: reads only */
void
iceland_smmu_fault_read(void)
{
	if (cb == 0 || gr0 == 0) {
		return;
	}
	printf("icepcie: smmu bank %u FSR %08x FAR %08x_%08x FSYNR0 %08x; GFSR %08x GFSYNR0 %08x GFSYNR1 %08x\n", BANK_N,
	    rd(cb, 0x58), rd(cb, 0x64), rd(cb, 0x60), rd(cb, 0x68), rd(gr0, 0x48), rd(gr0, 0x50), rd(gr0, 0x54));
	if (link_is_up()) {
		printf("icepcie: rp lnk %08x ltssm %02x; ep id %08x\n", rd(dbi, f.xcap + 0x10), rd(dbi, 0x728) & 0x3f, rd(cfg, 0));
	}
}

/* ---- the BDF -> stream table (PARF + 0x2000, CFG + 0x2c00), after link-up, as qcom_pcie_config_sid_1_9_0 ---- */
static uint8_t
sid_crc8(uint16_t rid)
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
sid_on(void)
{
	static const uint16_t rid[2] = { 0x0000, 0x0100 };
	vm_offset_t t = parf + 0x2000;

	f.sidcfg = rd(t, 0xc00);
	for (int i = 0; i < 256; i++) {
		sidtbl[i] = rd(t, 4 * i);
	}
	done |= D_SID;
	pw(t, "sidcfg", 0xc00, f.sidcfg & ~1u);
	for (int i = 0; i < 256; i++) {
		*(volatile uint32_t *)(t + 4 * i) = 0;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	for (int j = 0; j < 2; j++) {
		uint8_t h = sid_crc8(rid[j]);
		uint32_t v = rd(t, 4 * h);

		while (v != 0) {
			uint8_t cur = h++;

			if (!(v & 0xff)) {
				*(volatile uint32_t *)(t + 4 * cur) = v | h;
			}
			v = rd(t, 4 * h);
		}
		pw(t, "sid", 4 * h, (uint32_t)rid[j] << 16 | (uint32_t)j << 8);
	}
}

static void
sid_off(void)
{
	vm_offset_t t = parf + 0x2000;

	for (int i = 0; i < 256; i++) {
		*(volatile uint32_t *)(t + 4 * i) = sidtbl[i];
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	pw(t, "sidcfg", 0xc00, f.sidcfg);
}

/*
 * ---- WIFI1 (01 Dec 2026): PCIe0's own MSI receiver, for icewifi_irq=1 (hakios_iceland_ath12k.c wifi1_*) ----
 * The endpoint's MSIs already go to the sink (iceland_ath12k_msi = buf_pa + 0xf0000, in SMMU bank 9, IOVA == PA). With the
 * receiver's address set to that sink, the controller takes those writes itself instead of memory: bit <data> of its
 * controller 0's status is set, and PCIe0's "msi0" line (SPI 141 = INTID 173, level high) is up while an unmasked status
 * bit is set. Facts: kaanapali.dtsi pcie@1c00000 interrupts / interrupt-names (msi0..msi7 = SPI 141..148, global 140);
 * Linux pcie-designware.h PCIE_MSI_ADDR_LO 0x820, ADDR_HI 0x824, INTR0_ENABLE 0x828, INTR0_MASK 0x82c, INTR0_STATUS 0x830
 * (write one to clear). The way is sheng's (UniXNU-sheng main 9a69dc2 package/WifiProbe.cpp msiIrq / msiAttach,
 * SPDX-License-Identifier: BSD-2-Clause-Patent, ported with attribution): the receiver's address is the target the endpoint
 * was already given, so nothing changes for the driver. elden's Msi.c is GPL-2.0-only: its checks are taken as facts only
 * (a receiver found running is not ours; each write read back; only the bits observed are cleared).
 * A new hardware-write kind: the DBI's five iMSI registers only, while the controller's clocks are on. Every write is
 * logged (pw: before, value, read-back); ENABLE holds only the endpoint's vectors; a read-back that is not the value written
 * puts everything back and refuses; the undo (hakios_iceland_pcie_imsi_off: from the driver's thread before the driver
 * stops, and again as pcie_down's first step) puts the five registers back as found. The handler side
 * (hakios_iceland_pcie_imsi_take, interrupt context) touches the DBI only while imsi_live, which the undo clears first.
 */
#define IMSI_ADDR_LO    0x820u
#define IMSI_ADDR_HI    0x824u
#define IMSI_ENABLE     0x828u
#define IMSI_MASK       0x82cu
#define IMSI_STATUS     0x830u
static struct { uint32_t lo, hi, en, mask; } imsi_found;
static volatile uint32_t imsi_state;            /* 0 never programmed, 1 programmed (the undo is due), 2 undone */
static volatile uint32_t imsi_live;             /* 1: the interrupt side may touch the DBI */
static uint32_t imsi_bits;                      /* the endpoint's vectors (status bit = MSI data) */

void
hakios_iceland_pcie_imsi_off(const char *why)
{
	if (!__sync_bool_compare_and_swap(&imsi_state, 1, 2)) {
		return;
	}
	imsi_live = 0;
	__asm__ volatile ("dsb sy" ::: "memory");
	pw(dbi, "imsi mask", IMSI_MASK, 0xffffffffu);
	pw(dbi, "imsi enable (as found)", IMSI_ENABLE, imsi_found.en);
	pw(dbi, "imsi status (cleared)", IMSI_STATUS, 0xffffffffu);
	pw(dbi, "imsi addr lo (as found)", IMSI_ADDR_LO, imsi_found.lo);
	pw(dbi, "imsi addr hi (as found)", IMSI_ADDR_HI, imsi_found.hi);
	pw(dbi, "imsi mask (as found)", IMSI_MASK, imsi_found.mask);
	printf("icepcie: imsi off (%s): addr %08x_%08x enable %08x mask %08x status %08x%s\n", why, rd(dbi, IMSI_ADDR_HI),
	    rd(dbi, IMSI_ADDR_LO), rd(dbi, IMSI_ENABLE), rd(dbi, IMSI_MASK), rd(dbi, IMSI_STATUS),
	    rd(dbi, IMSI_ENABLE) == imsi_found.en && rd(dbi, IMSI_ADDR_LO) == imsi_found.lo && rd(dbi, IMSI_ADDR_HI) == imsi_found.hi &&
	    rd(dbi, IMSI_MASK) == imsi_found.mask ? " (as found)" : " (NOT as found)");
}

/* thread context, after the driver programmed the endpoint's MSI capability: BITS = the status bits of its vectors */
int
hakios_iceland_pcie_imsi_on(uint32_t bits)
{
	const uint32_t lo = (uint32_t)iceland_ath12k_msi, hi = (uint32_t)(iceland_ath12k_msi >> 32);
	uint32_t st;

	if (dbi == 0 || iceland_ath12k_msi == 0 || bits == 0 || stop_req || imsi_state != 0 || !link_is_up() ||
	    (iceland_ath12k_msi & 3)) {
		printf("icepcie: imsi REFUSED: %s\n", dbi == 0 || iceland_ath12k_msi == 0 ? "no controller or no sink" : bits == 0 ?
		    "no vectors" : stop_req ? "the run's end has begun" : imsi_state != 0 ? "once per boot" : !link_is_up() ?
		    "the link is down" : "the sink is not word aligned");
		return -1;
	}
	imsi_found.lo = rd(dbi, IMSI_ADDR_LO);
	imsi_found.hi = rd(dbi, IMSI_ADDR_HI);
	imsi_found.en = rd(dbi, IMSI_ENABLE);
	imsi_found.mask = rd(dbi, IMSI_MASK);
	st = rd(dbi, IMSI_STATUS);
	printf("icepcie: imsi as found: addr %08x_%08x enable %08x mask %08x status %08x; asked: addr %08x_%08x (the sink) "
	    "enable %08x\n", imsi_found.hi, imsi_found.lo, imsi_found.en, imsi_found.mask, st, hi, lo, bits);
	if (imsi_found.en == 0xffffffffu && imsi_found.mask == 0xffffffffu && imsi_found.lo == 0xffffffffu) {
		printf("icepcie: imsi REFUSED: the DBI reads all-ones: nothing written\n");
		return -2;
	}
	if (imsi_found.en & ~imsi_found.mask) {
		printf("icepcie: imsi REFUSED: a receiver runs (enable %08x unmasked): not ours, nothing written\n",
		    imsi_found.en & ~imsi_found.mask);
		return -2;
	}
	imsi_state = 1;
	pw(dbi, "imsi mask", IMSI_MASK, 0xffffffffu);
	pw(dbi, "imsi enable", IMSI_ENABLE, 0);
	pw(dbi, "imsi addr lo (the sink)", IMSI_ADDR_LO, lo);
	pw(dbi, "imsi addr hi (the sink)", IMSI_ADDR_HI, hi);
	pw(dbi, "imsi enable", IMSI_ENABLE, bits);
	if (rd(dbi, IMSI_MASK) != 0xffffffffu || rd(dbi, IMSI_ADDR_LO) != lo || rd(dbi, IMSI_ADDR_HI) != hi ||
	    rd(dbi, IMSI_ENABLE) != bits) {
		printf("icepcie: imsi REFUSED: a read-back is not the value written (mask %08x addr %08x_%08x enable %08x)\n",
		    rd(dbi, IMSI_MASK), rd(dbi, IMSI_ADDR_HI), rd(dbi, IMSI_ADDR_LO), rd(dbi, IMSI_ENABLE));
		hakios_iceland_pcie_imsi_off("refused");
		return -3;
	}
	pw(dbi, "imsi status (cleared)", IMSI_STATUS, 0xffffffffu);
	imsi_bits = bits;
	__asm__ volatile ("dsb sy" ::: "memory");
	imsi_live = 1;
	return 0;
}

/*
 * interrupt context (iceirq's primary handler, CPU0): the status bits of the endpoint's vectors, 0 = not ours (nothing
 * touched). Ours: the receiver is masked (the device-side mask: an MSI that comes now still sets its status bit) and the
 * bits read are cleared, so the level line drops before the end of interrupt; the driver's thread unmasks before it sleeps.
 */
uint32_t
hakios_iceland_pcie_imsi_take(void)
{
	uint32_t st;

	if (!imsi_live) {
		return 0;
	}
	st = rd(dbi, IMSI_STATUS) & imsi_bits;
	if (st == 0) {
		return 0;
	}
	*(volatile uint32_t *)(dbi + IMSI_MASK) = 0xffffffffu;
	*(volatile uint32_t *)(dbi + IMSI_STATUS) = st;
	__asm__ volatile ("dsb sy" ::: "memory");
	return st;
}

/* thread context, before the driver's thread sleeps: what came while masked is latched and raises the line at once */
void
hakios_iceland_pcie_imsi_unmask(void)
{
	if (imsi_live) {
		*(volatile uint32_t *)(dbi + IMSI_MASK) = ~imsi_bits;
		__asm__ volatile ("dsb sy" ::: "memory");
	}
}

/* thread context: the endpoint's status bits now (the miss guard's question after a timed-out sleep) */
uint32_t
hakios_iceland_pcie_imsi_pending(void)
{
	return imsi_live ? rd(dbi, IMSI_STATUS) & imsi_bits : 0;
}

/*
 * ---- the WCN7860 PMU's inputs, shared with the Bluetooth half (hakios_iceland_bt.c), counted ----
 * The DT's wcn7860-pmu supplies and RPMH_RF_CLK1. Each half takes them before its own enable pin goes high
 * (WLAN_EN gpio16 here, bt-enable PMIC GPIO 5 there) and gives them back after that pin is low again. Every take
 * sends the seven votes (the same commands again if the other half sent them; hakios_iceland_rpmh_vote serialises).
 * When the count returns to 0 the votes are still KEPT: a release could take the boot chain's vote with it
 * (harvest.c:10598-10607). So no undo of either half can take a rail from the other, and the log shows the count.
 * Atomics only: the give runs in pcie_down / bt_down, also at a panic's end with the other cores stopped.
 */
static volatile uint32_t wcn_rail_users;

int
hakios_iceland_wcn_rails_get(const char *who)
{
	static const struct {
		const char *name;
		int32_t mode;
		uint32_t uv;
	} rails[] = {
		{ "L2G_E0", 5, 1800000 }, { "L3G_E0", 5, 1200000 }, { "S1J_E1", 7, 0 }, { "S2J_E1", 7, 0 }, { "S7F_E0", 7, 0 },
		{ "S8F_E0", 7, 0 }, { "C1A_E0", -1, 0 },
	};

	for (unsigned i = 0; i < sizeof(rails) / sizeof(rails[0]); i++) {
		int r = hakios_iceland_rpmh_vote(rails[i].name, rails[i].mode, rails[i].uv, true);

		if (r != 0) {
			printf("wcnpmu: %s: vote %s -> %d: not taken\n", who, rails[i].name, r);
			return r;
		}
	}
	printf("wcnpmu: %s takes L2G L3G S1J S2J S7F S8F C1A: users %u\n", who, __sync_add_and_fetch(&wcn_rail_users, 1));
	return 0;
}

void
hakios_iceland_wcn_rails_put(const char *who)
{
	uint32_t n = wcn_rail_users;

	while (n != 0 && !__sync_bool_compare_and_swap(&wcn_rail_users, n, n - 1)) {
		n = wcn_rail_users;
	}
	printf("wcnpmu: %s gives the rails back: users %u%s\n", who, n ? n - 1 : 0,
	    n == 0 ? " (it held none)" : n == 1 ? "; the votes are kept (boot chain)" : "");
}

/* ---- the chip's power (pwrseq-qcom-wcn; harvest.c wifi_power level 2 with icewifi_hpm=1) ---- */
static bool
wcn_power(void)
{
	p16 = iomap(TLMM_PA + 0x1000u * 16, 0x1000);
	p18 = iomap(TLMM_PA + 0x1000u * 18, 0x1000);
	p102 = iomap(TLMM_PA + 0x1000u * 102, 0x1000);
	if (p16 == 0 || p18 == 0 || p102 == 0) {
		return false;
	}
	f.c16 = rd(p16, 0);
	f.i16 = rd(p16, 4);
	printf("icepcie: as found: gpio16 %08x/%08x gpio18 %08x/%08x\n", f.c16, f.i16, rd(p18, 0), rd(p18, 4));
	if (((f.c16 >> 2) & 0xf) != 0 || (((f.c16 >> 9) & 1) && ((f.i16 >> 1) & 1))) {
		printf("icepcie: REFUSED: gpio16 is not a plain GPIO left low\n");
		return false;
	}
	if (hakios_iceland_wcn_rails_get("icepcie") != 0) {
		printf("icepcie: REFUSED: the PMU's rails are not voted\n");
		return false;
	}
	done |= D_RAIL;
	IOSleep(20);
	done |= D_PWR;
	pw(p16, "gpio16io", 4, f.i16 | 2u);
	pw(p16, "gpio16", 0, (f.c16 & ~(0xfu << 2)) | (1u << 9));
	IOSleep(50);
	printf("icepcie: gpio18 (sw_ctrl) %08x\n", rd(p18, 4));
	if (!(rd(p18, 4) & 1)) {
		printf("icepcie: REFUSED: the chip's power-up did not hold\n");
		return false;
	}
	return true;
}

/* ---- PCIe0's power and clocks (harvest.c pcie_d1) ---- */
static bool
gdsc_on(uint32_t off)
{
	pw(gcc, "gdsc", off, rd(gcc, off) & ~1u);
	for (int i = 0; i < 1000; i++) {
		if (rd(gcc, off) >> 31) {
			return true;
		}
		delay(100);
	}
	printf("icepcie: gdsc +%x NOT on (%08x)\n", off, rd(gcc, off));
	return false;
}

static bool
pcie_power(void)
{
	gcc = iomap(GCC_PA, 0x70000);
	tcsr = iomap(0x01fc0000u + 0x15000u, 0x1000);
	if (gcc == 0 || tcsr == 0) {
		return false;
	}
	f.g0 = rd(gcc, 0x6b004);
	f.g1 = rd(gcc, 0x6c000);
	f.v0 = rd(gcc, 0x52000);
	f.v8 = rd(gcc, 0x52008);
	f.v18 = rd(gcc, 0x52018);
	f.t0 = rd(tcsr, 0x44);
	printf("icepcie: as found: gdsc %08x phy gdsc %08x votes %08x %08x %08x clkref %08x\n", f.g0, f.g1, f.v0, f.v8, f.v18,
	    f.t0);
	if ((f.g0 >> 31) || (f.g1 >> 31)) {
		printf("icepcie: REFUSED: a PCIe GDSC is already on\n");
		return false;
	}
	/*
	 * STAB (B-S6): gcc_pcie_0_pipe_clk's CBCR (0x6b064) FORCE_MEM_CORE_ON (bit 14) and FORCE_MEM_PERIPH_ON (bit 13): without
	 * them the link can come up while the endpoint cannot reach host memory (an EP completion timeout while the host still
	 * reads config space), seen on Kaanapali (linux c75b3d3d gcc-kaanapali.c clk_kaanapali_regs_configure; 7b225a54
	 * clk-branch.h:66-67, gcc-kaanapali.c:1682-1683 halt_reg 0x6b064; set at the clock controller's probe, before any PCIe step). icepcie_force=1 sets both (read-modify-write,
	 * read back; the undo puts the two bits back as found); default 0: the value is only logged.
	 */
	{
		uint32_t force = 0;

		(void)PE_parse_boot_argn("icepcie_force", &force, sizeof(force));
		pipe_found = rd(gcc, 0x6b064);
		printf("icepcie: pipe cbcr %08x: force mem core %u, force mem periph %u%s\n", pipe_found, (pipe_found >> 14) & 1,
		    (pipe_found >> 13) & 1, force ? "" : " (icepcie_force=0: logged only)");
		if (force && (pipe_found & PIPE_FORCE) != PIPE_FORCE) {
			done |= D_PIPEF;
			pw(gcc, "pipe cbcr (icepcie_force=1)", 0x6b064, rd(gcc, 0x6b064) | PIPE_FORCE);
		}
	}
	if (hakios_iceland_rpmh_vote("L3I_E0", 5, 880000, true) != 0 || hakios_iceland_rpmh_vote("L1D_E0", 5, 1200000, true) != 0) {
		printf("icepcie: REFUSED: a PHY supply vote was not done\n");
		return false;
	}
	done |= D_GDSC;
	if (!gdsc_on(0x6b004) || !gdsc_on(0x6c000)) {
		return false;
	}
	done |= D_CLK;
	pw(tcsr, "clkref", 0x44, f.t0 | 1u);
	/*
	 * KERNEL-C4-FIX (22 Dec 2026, storagestart review RM-3): the three vote registers are shared with the GPU driver
	 * (hakios_iceland_gpu.c sets GCC_GPLL0_VOTE bit 16 at about the same moment). Read each again at its write, so a vote
	 * made while the supplies and GDSCs above came up is kept; f.v0 / f.v8 / f.v18 stay the values as found, for the undo.
	 */
	pw(gcc, "gcc", 0x52008, rd(gcc, 0x52008) | 0x6fu);
	pw(gcc, "gcc", 0x52000, rd(gcc, 0x52000) | (1u << 12) | (1u << 19) | (1u << 22));
	pw(gcc, "gcc", 0x52018, rd(gcc, 0x52018) | (1u << 31));
	delay(1000);
	/* cfg_ahb, aux, phy_aux, phy_rchng running and the PHY's GDSC on, or the PHY's registers are not touched */
	if ((rd(gcc, 0x6b040) >> 31) || (rd(gcc, 0x6b044) >> 31) || (rd(gcc, 0x6b054) >> 31) || (rd(gcc, 0x6b074) >> 31) ||
	    !(rd(gcc, 0x6c000) >> 31)) {
		printf("icepcie: REFUSED: clocks %08x %08x %08x %08x phy gdsc %08x\n", rd(gcc, 0x6b040), rd(gcc, 0x6b044),
		    rd(gcc, 0x6b054), rd(gcc, 0x6b074), rd(gcc, 0x6c000));
		return false;
	}
	return true;
}

/* ---- the PHY, PERST#, the link, the config window, the BAR (harvest.c pcie_d2, pcie_e1) ---- */
static bool
pcie_link(void)
{
	static const uint32_t blk[5][2] = { { 0x1000, 0x1000 }, { 0x0000, 0x0800 }, { 0x0200, 0x0a00 }, { 0x1400, 0x1400 },
		                            { 0x1800, 0x1800 } };
	uint32_t lnk = 0, size, v;
	int i;

	parf = iomap(0x01c00000u, 0x3000);
	phy = iomap(0x01c06000u, 0x2000);
	dbi = iomap(0x40000000u, 0x2000);
	if (parf == 0 || phy == 0 || dbi == 0) {
		return false;
	}
	atu = dbi + 0x1000;
	f.c102 = rd(p102, 0);
	f.i102 = rd(p102, 4);
	f.rcg = rd(gcc, 0x6b07c);
	f.mux = rd(gcc, 0x6b090);
	f.pd = rd(phy, 0x1440);
	done |= D_D2;
	/* PERST# asserted; rchng 100 MHz */
	pw(p102, "gpio102io", 4, f.i102 & ~2u);
	pw(p102, "gpio102", 0, (f.c102 & ~(0xfu << 2)) | (1u << 9));
	pw(gcc, "gcc", 0x6b07c, (f.rcg & ~0x7ffu) | 0x605u);
	pw(gcc, "gcc", 0x6b078, rd(gcc, 0x6b078) | 1u);
	for (i = 0; i < 100 && (rd(gcc, 0x6b078) & 1u); i++) {
		delay(100);
	}
	if (rd(gcc, 0x6b078) & 1u) {
		printf("icepcie: rchng update NOT done\n");
		return false;
	}
	done |= D_PHY;
	/* PHY and controller resets, PARF */
	pw(gcc, "gcc", 0x6c01c, 1);
	pw(gcc, "gcc", 0x6c028, 1);
	delay(1000);
	pw(gcc, "gcc", 0x6c01c, 0);
	pw(gcc, "gcc", 0x6b000, 1);
	delay(1000);
	pw(gcc, "gcc", 0x6b000, 0);
	delay(1000);
	pw(parf, "parf", 0x1000, 4);
	pw(parf, "parf", 0x40, rd(parf, 0x40) & ~1u);
	pw(parf, "parf", 0x350, 0x40000000u);
	pw(parf, "parf", 0x354, 0);
	pw(parf, "parf", 0x634, 0x40001000u);
	pw(parf, "parf", 0x638, 0);
	pw(parf, "parf", 0x358, 0);
	pw(parf, "parf", 0x35c, 0x80000000u);
	pw(parf, "parf", 0x0, rd(parf, 0x0) & ~(1u << 29));
	pw(parf, "parf", 0x174, rd(parf, 0x174) | (1u << 4));
	pw(parf, "parf", 0x20, rd(parf, 0x20) & ~(1u << 5));
	pw(parf, "parf", 0x1a8, rd(parf, 0x1a8) | (1u << 31));
	/* the PHY: its table (not logged line by line: hakios_iceland_pcie_tbl.h), the pipe clock, start */
	pw(phy, "phy", 0x1440, rd(phy, 0x1440) | 3u);
	for (unsigned t = 0; t < sizeof(pcie0_phy_tbl) / sizeof(pcie0_phy_tbl[0]); t++) {
		unsigned b = pcie0_phy_tbl[t].block, lanes = (b == QB_TX || b == QB_RX) ? 2 : 1;

		for (unsigned l = 0; l < lanes; l++) {
			if (pcie0_phy_tbl[t].lane != 0 && pcie0_phy_tbl[t].lane != l + 1) {
				continue;
			}
			*(volatile uint32_t *)(phy + blk[b][l] + pcie0_phy_tbl[t].off) = pcie0_phy_tbl[t].val;
			__asm__ volatile ("dsb sy" ::: "memory");
		}
	}
	pw(gcc, "gcc", 0x6b090, 0);
	pw(gcc, "gcc", 0x52008, rd(gcc, 0x52008) | (1u << 4));
	pw(gcc, "gcc", 0x6c028, 0);
	pw(phy, "phy", 0x1400, rd(phy, 0x1400) & ~1u);
	pw(phy, "phy", 0x1444, rd(phy, 0x1444) | 3u);
	delay(1000);
	for (i = 0; i < 100 && (rd(phy, 0x1414) & 0x80u); i++) {
		delay(100);
	}
	if (rd(phy, 0x1414) & 0x80u) {
		printf("icepcie: PHY NOT ready (%08x)\n", rd(phy, 0x1414));
		return false;
	}
	/* bus numbers; PERST# released after 100 ms; LTSSM on */
	pw(dbi, "dbi", 0x18, 0x00ff0100u);
	f.xcap = rd(dbi, 0x34) & 0xfc;
	for (int n = 0; f.xcap != 0 && n < 16 && (rd(dbi, f.xcap) & 0xff) != 0x10; n++) {
		f.xcap = (rd(dbi, f.xcap) >> 8) & 0xfc;
	}
	IOSleep(100);
	pw(p102, "gpio102io", 4, rd(p102, 4) | 2u);
	done |= D_LTSSM;
	pw(parf, "parf", 0x1b0, rd(parf, 0x1b0) | (1u << 8));
	for (i = 0; i < 200; i++) {
		lnk = f.xcap ? rd(dbi, f.xcap + 0x10) >> 16 : 0;
		if (lnk & (1u << 13)) {
			break;
		}
		delay(1000);
	}
	printf("icepcie: link %s after %d ms: lnksta %04x (speed %u, width x%u) ltssm %#x\n",
	    (lnk & (1u << 13)) ? "UP" : "NOT up", i, lnk, lnk & 0xf, (lnk >> 4) & 0x3f, rd(parf, 0x1b0) & 0x3f);
	if (!(lnk & (1u << 13))) {
		return false;
	}
	sid_on();
	/* the config window: iATU region 0, CFG0, bus 1 dev 0 */
	done |= D_ATU0;
	pw(atu, "atu", 0x08, 0x40100000u);
	pw(atu, "atu", 0x0c, 0);
	pw(atu, "atu", 0x10, 0x401fffffu);
	pw(atu, "atu", 0x14, 0x01000000u);
	pw(atu, "atu", 0x18, 0);
	pw(atu, "atu", 0x00, 4);
	pw(atu, "atu", 0x04, 1u << 31);
	cfg = iomap(0x40100000u, 0x1000);
	v = cfg ? rd(cfg, 0) : 0;
	printf("icepcie: bus 1 dev 0: %08x%s\n", v, v == EP_ID ? " = the WCN7860" : " (not 17cb:110e)");
	if (v != EP_ID) {
		return false;
	}
	/* BAR0 at 0x40400000 (2 MB), the root port's window, iATU region 1, memory decoding */
	f.bar0 = rd(cfg, 0x10);
	f.bar1 = rd(cfg, 0x14);
	f.epcmd = rd(cfg, 0x04) & 0xffff;
	f.rpcmd = rd(dbi, 0x04);
	f.rpwin = rd(dbi, 0x20);
	done |= D_E1;
	pw(cfg, "ep", 0x10, 0xffffffffu);
	size = rd(cfg, 0x10);
	pw(cfg, "ep", 0x10, f.bar0);
	if ((size & 1) || (~(size & ~0xfu) + 1) > 0x200000u) {
		printf("icepcie: REFUSED: BAR0 sizing %08x\n", size);
		return false;
	}
	f.bar64 = (size & 6) == 4;
	pw(cfg, "ep", 0x10, 0x40400000u | (f.bar0 & 0xfu));
	if (f.bar64) {
		pw(cfg, "ep", 0x14, 0);
	}
	pw(dbi, "rp", 0x20, 0x405f4040u);
	pw(dbi, "rp", 0x04, f.rpcmd | 2u);
	pw(atu, "atu", 0x208, 0x40400000u);
	pw(atu, "atu", 0x20c, 0);
	pw(atu, "atu", 0x210, 0x405fffffu);
	pw(atu, "atu", 0x214, 0x40400000u);
	pw(atu, "atu", 0x218, 0);
	pw(atu, "atu", 0x200, 0);
	pw(atu, "atu", 0x204, 1u << 31);
	pw(cfg, "ep", 0x04, (rd(cfg, 0x04) & 0xffff0000u) | f.epcmd | 2u);
	return true;
}

/* ---- the undo, in reverse; only delay(), no lock: it also runs at a panic's end with the other cores off ---- */
static void
pcie_down(const char *why)
{
	uint32_t d = done;
	bool up;

	if (d == 0 || !__sync_bool_compare_and_swap(&down_once, 0, 1)) {
		return;
	}
	up = (d & D_LTSSM) && link_is_up();
	printf("icepcie: undo (%s): done %#x, link %s\n", why, d, up ? "up" : "down");
	hakios_iceland_pcie_imsi_off(why);      /* WIFI1: the iMSI receiver as found first, the controller still clocked (once) */
	if ((d & D_BM) && up && rd(cfg, 0) == EP_ID) {
		pw(cfg, "ep", 0x04, rd(cfg, 0x04) & 0xfffbu);  /* bus master off first: no DMA from here on */
	}
	if (d & D_BM) {
		pw(dbi, "rp", 0x04, rd(dbi, 0x04) & ~4u);
	}
	iceland_ath12k_bar = 0;
	if (d & D_SMMU) {
		smmu_off();
	}
	if (d & D_E1) {
		if (up && rd(cfg, 0) == EP_ID) {
			pw(cfg, "ep", 0x04, (rd(cfg, 0x04) & 0xffff0000u) | f.epcmd);
			if (f.bar64) {
				pw(cfg, "ep", 0x14, f.bar1);
			}
			pw(cfg, "ep", 0x10, f.bar0);
		}
		pw(atu, "atu", 0x204, 0);
		pw(dbi, "rp", 0x04, f.rpcmd);
		pw(dbi, "rp", 0x20, f.rpwin);
	}
	if (d & D_ATU0) {
		pw(atu, "atu", 0x04, 0);
	}
	if (d & D_SID) {
		sid_off();              /* before the LTSSM goes off, the PHY still up */
	}
	if (d & D_LTSSM) {
		pw(parf, "parf", 0x1b0, rd(parf, 0x1b0) & ~(1u << 8));
	}
	if (d & D_D2) {
		pw(p102, "gpio102io", 4, rd(p102, 4) & ~2u);    /* PERST# asserted */
		if (d & D_PHY) {
			pw(phy, "phy", 0x1444, 0);
			pw(phy, "phy", 0x1400, rd(phy, 0x1400) | 1u);
			pw(phy, "phy", 0x1440, f.pd);
			pw(gcc, "gcc", 0x6c028, 1);
			pw(gcc, "gcc", 0x6c01c, 1);
			delay(100);
			pw(gcc, "gcc", 0x6c01c, 0);
			pw(gcc, "gcc", 0x6c028, 0);
			pw(gcc, "gcc", 0x6b090, f.mux);
		}
		pw(gcc, "gcc", 0x6b07c, f.rcg);
		pw(gcc, "gcc", 0x6b078, rd(gcc, 0x6b078) | 1u);
		pw(p102, "gpio102", 0, f.c102);
		pw(p102, "gpio102io", 4, f.i102);
	}
	if (d & D_CLK) {
		/* only the bits this file set and did not find set: another driver's votes since then stay */
		pw(gcc, "gcc", 0x52018, rd(gcc, 0x52018) & ~((1u << 31) & ~f.v18));
		pw(gcc, "gcc", 0x52000, rd(gcc, 0x52000) & ~(((1u << 12) | (1u << 19) | (1u << 22)) & ~f.v0));
		pw(gcc, "gcc", 0x52008, rd(gcc, 0x52008) & ~(0x7fu & ~f.v8));
		pw(tcsr, "clkref", 0x44, f.t0);
	}
	if (d & D_GDSC) {
		pw(gcc, "gdsc", 0x6c000, f.g1);
		pw(gcc, "gdsc", 0x6b004, f.g0);
	}
	if (d & D_PIPEF) {
		/* STAB (B-S6): only the two force bits, back as found (after the GDSCs, the reverse of the bring-up) */
		pw(gcc, "pipe cbcr (as found)", 0x6b064, (rd(gcc, 0x6b064) & ~PIPE_FORCE) | (pipe_found & PIPE_FORCE));
	}
	if (d & D_PWR) {
		pw(p16, "gpio16io", 4, f.i16 & ~2u);    /* WLAN_EN low: the chip off */
		pw(p16, "gpio16", 0, f.c16);
		pw(p16, "gpio16io", 4, f.i16);
	}
	if (d & D_RAIL) {
		hakios_iceland_wcn_rails_put("icepcie");        /* after WLAN_EN is low; the votes stay */
	}
	printf("icepcie: undo done: gdsc %08x %08x gpio16 %08x/%08x gpio102 %08x/%08x\n", gcc ? rd(gcc, 0x6b004) : 0,
	    gcc ? rd(gcc, 0x6c000) : 0, p16 ? rd(p16, 0) : 0, p16 ? rd(p16, 4) : 0, p102 ? rd(p102, 0) : 0,
	    p102 ? rd(p102, 4) : 0);
}

/* ---- entry points ---- */
bool
hakios_iceland_pcie_up(void)
{
	uint32_t len = 0;

	if (psci_smp_hvc) {
		printf("icepcie: PSCI is over hvc here: not the Pad, no PCIe card, nothing touched\n");
		return false;
	}
	if (nw_wifi_stats.stage == NW_ABSENT || iceland_ath12k_fw("ath12k_amss.bin", &len) == NULL) {
		printf("icepcie: no %s in this kernel: nothing touched\n",
		    nw_wifi_stats.stage == NW_ABSENT ? "driver object" : "firmware");
		return false;
	}
	drv_run = 1;
	up_busy = 1;
	if (stop_req || !wcn_power() || !pcie_power() || !pcie_link() || !smmu_on()) {
		goto fail;
	}
	/* the PCIe0 -> DDR NoC (BCM SN4), held while the chip may DMA, as Linux's pcie-mem interconnect vote */
	if (hakios_iceland_rpmh_bcm("SN4", true) != 0) {
		printf("icepcie: REFUSED: no SN4 vote\n");
		goto fail;
	}
	done |= D_SN4;
	if (stop_req) {
		goto fail;
	}
	/* bus master on both ends (Linux's pci_set_master does the endpoint only), then the driver's getters */
	done |= D_BM;
	pw(dbi, "rp", 0x04, rd(dbi, 0x04) | 4u);
	pw(cfg, "ep", 0x04, rd(cfg, 0x04) | 4u);
	iceland_ath12k_conf = cfg;
	iceland_ath12k_dma_pa = q_pa;
	iceland_ath12k_dma_va = q_va;
	iceland_ath12k_dma_size = Q_ARENA;
	iceland_ath12k_msi = buf_pa + 0xf0000;
	iceland_ath12k_bar = iomap(0x40400000u, 0x200000);
	if (iceland_ath12k_bar == 0) {
		goto fail;
	}
	printf("icepcie: handed to ath12k: MHI VER %08x STATUS %08x\n", rd(iceland_ath12k_bar, 0x8), rd(iceland_ath12k_bar, 0x48));
	up_busy = 0;
	return true;
fail:
	pcie_down("bring-up failed");
	if (done & D_SN4) {
		(void)hakios_iceland_rpmh_bcm("SN4", false);
	}
	drv_run = 0;
	up_busy = 0;
	return false;
}

int
hakios_iceland_pcie_stopping(void)
{
	return stop_req != 0;
}

void
hakios_iceland_pcie_driver_done(void)
{
	drv_done = 1;
}

/*
 * DUMP (7 Dec 2026, runs kinv0, kgst1, wb1: the end-of-run reset landed the SoC in Qualcomm's crash-dump mode, USB
 * 05C6:900E). In all three the driver thread's WLAN mode OFF (QMIDUMP id 34) got no answer, and the console ended
 * 5.94-5.97 s after it with no line from the undo: this function's 5 s wait ran out with the driver thread still inside
 * nw_wifi_stop() (ath12k waits 10 s for that answer: ATH12K_QMI_WLANFW_TIMEOUT_MS, Linux qmi.h, a fact), and pcie_down()
 * then put PERST#, the PHY, the clocks and the GDSCs away under it. That thread's runtime offers every interrupt
 * handler a look once a millisecond in every wait (Ath12kWifi f6bf561f shim/src/lx_rt.c lx_pump), and the handlers read
 * the chip's BAR: a read of an unclocked, powered-down PCIe0 is a bus error the kernel never sees.
 * icepcie_stopsafe=1 (built in; =0 as before): the wait covers the driver's own worst case (12 s: the 10 s answer, then
 * the MHI power-down), and a driver that still has not ended keeps PCIe0 as it is: hakios_iceland_pcie_quiesce() puts it
 * away in loader_return(), after psci_smp_stop_others() has switched the driver thread's processor off. The pings of
 * icewdt run to reset-after + 30 s, so 12 s here stays inside them.
 * Sheng first (UniXNU-sheng c8f92b2 package/BootReset.c:195-216, the method only): the timed end writes the reboot reason
 * and calls PSCI SYSTEM_RESET with no driver taken down under a running thread. No hardware value.
 */
static uint32_t
pcie_stop_safe(void)
{
	uint32_t safe = 0;

	(void)PE_parse_boot_argn("icepcie_stopsafe", &safe, sizeof(safe));
	return safe;
}

/* the run's end, from a thread: the driver's loop ends and stops the chip itself (5 s at most; 12 s with DUMP), then the undo */
void
hakios_iceland_pcie_stop(void)
{
	uint32_t safe;
	int looks;

	stop_req = 1;           /* first: a bring-up that has not begun yet must not begin after this */
	if (done == 0 || down_once) {
		return;
	}
	safe = pcie_stop_safe();
	looks = safe ? 240 : 100;       /* 50 ms each: 12 s (DUMP) or 5 s */
	for (int i = 0; i < looks && (up_busy || (drv_run && !drv_done)); i++) {
		IOSleep(50);
	}
	if (safe && (up_busy || (drv_run && !drv_done))) {
		printf("icepcie: stop: the driver did not end in %d ms: PCIe0 left up, put away by the quiesce once the other "
		    "processors are off (icepcie_stopsafe)\n", looks * 50);
		return;
	}
	pcie_down(drv_done || !drv_run ? "stop" : "stop, the driver did not end");
	if (done & D_SN4) {
		(void)hakios_iceland_rpmh_bcm("SN4", false);
	}
}

void
hakios_iceland_pcie_quiesce(void)
{
	stop_req = 1;
	pcie_down("quiesce");
}
#endif /* XNU_TARGET_OS_OSX */
