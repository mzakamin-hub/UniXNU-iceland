/* SPDX-License-Identifier: BSD-3-Clause-Clear */
/*
 * hakios_iceland_ath12k.c - run the Linux ath12k driver (ath12k.o, UniXNU Ath12kWifi) on the WCN7860.
 *
 * This is the (B) route for Wi-Fi: instead of the hand-written datapath in hakios_iceland_harvest.c, the real Linux
 * driver (with its own MHI / QMI / WMI / datapath, compiled by tools/mk-ath12k.sh) runs. Its tx completions, TKIP group
 * cipher and broadcast handling are correct by construction.
 *
 * The boundary is nw_abi.h (struct lx_platform + struct nw_board + the nw_wifi_* calls); the structs are re-declared
 * here, exactly as hakios_dada_wifi.c does, so this file does not need the ath12k build tree's header.
 *
 * Gated on boot-arg icepcie_lx=1. It reuses the harvest driver's PCIe bring-up through the getters iceland_ath12k_*
 * (exported at the end of hakios_iceland_harvest.c): the endpoint BAR, the config space, the MSI sink, a DMA arena
 * below 4 GB, and the firmware files in md1 fw/ (ath12k_*.bin). The ath12k driver's own MHI/QMI then does
 * BHI/BHIe -> FW_READY -> WLAN_CFG/MISSION -> CE/WMI -> the 802.11 station.
 */
#include <stdint.h>
#include <stddef.h>
#include <stdbool.h>
#include <string.h>
#include <sys/param.h>
#include <sys/systm.h>
#include <mach/mach_types.h>
#include <kern/thread.h>
#include <kern/kalloc.h>
#include <kern/clock.h>
#include <machine/machine_routines.h>
#include <mach/vm_param.h>
#include <vm/vm_kern.h>
#include <vm/memory_types.h>
#include <pexpert/pexpert.h>
#include <stdarg.h>
#include <sys/sysctl.h>             /* FIX43: kern.icewifi_rxfill, kern.icewifi_rxfail */
#include <sys/random.h>             /* P123-WPA3: read_random() */
#include <kern/startup.h>           /* FIX43: their boot words read at TUNABLES */

/*
 * ---- 46cn4e (kernel scan239): the Wi-Fi log buffer. 46cn4a's 8 MB kernel ring kept only 160-300 s (userland os_log and a
 * DMA-out flood overwrote the bring-up). Every line this file prints and harvest.c's icepcie / icewifi lines
 * (hakios_iceland_wifilog_add) are also kept here, with a ms time: the first 2 MB as they come, then the last 1 MB in a
 * ring. Dumped as "icewifi-log:" lines at the first SYS_ERR / RDDM and at 285 s (then only what came after the first
 * dump), so the record is the newest thing in the kernel ring when the run ends.
 */
#define WL_HEAD (2u << 20)
#define WL_TAIL (1u << 20)
#if defined(XNU_TARGET_OS_OSX)
/*
 * (macOS: never allocated. The prelinked collection's __DATA has no room for 3 MB of log, and the driver cannot
 * start here at all (hakios_iceland_ath12k_init() returns), so these stay NULL and the record writes nothing.)
 */
static char *wl_head, *wl_tail;
#else
static char wl_head[WL_HEAD], wl_tail[WL_TAIL];
#endif
static uint64_t wl_total, wl_dumped;
static uint32_t wl_head_len;
static volatile uint32_t wl_lock;
void hakios_iceland_wifilog_add(const char *line);

static void
wl_add_raw(const char *p, size_t n)
{
#if defined(XNU_TARGET_OS_OSX)
	if (wl_head == NULL) {
		return;
	}
#endif
	while (!__sync_bool_compare_and_swap(&wl_lock, 0, 1)) {
	}
	if (wl_total == wl_head_len && wl_head_len + n <= WL_HEAD) {
		memcpy(wl_head + wl_head_len, p, n);
		wl_head_len += (uint32_t)n;
	} else {
		for (size_t i = 0; i < n; i++) {
			wl_tail[(wl_total + i - wl_head_len) % WL_TAIL] = p[i];
		}
	}
	wl_total += n;
	__sync_lock_release(&wl_lock);
}

void
hakios_iceland_wifilog_add(const char *line)
{
	char b[1100];
	uint64_t ns;
	int n;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	n = snprintf(b, sizeof(b), "[%llu.%03llu] %s", ns / 1000000000ull, (ns / 1000000ull) % 1000ull, line);
	if (n <= 0) {
		return;
	}
	if (n > (int)sizeof(b) - 2) {
		n = (int)sizeof(b) - 2;
	}
	if (b[n - 1] != '\n') {
		b[n++] = '\n';
	}
	wl_add_raw(b, (size_t)n);
}

static int om_printf(const char *fmt, ...) __printflike(1, 2);
static int
om_printf(const char *fmt, ...)
{
	char b[1024];
	va_list ap;

	va_start(ap, fmt);
	vsnprintf(b, sizeof(b), fmt, ap);
	va_end(ap);
	printf("%s", b);
	hakios_iceland_wifilog_add(b);
	return 0;
}
#define printf(...) om_printf(__VA_ARGS__)
static uint64_t lx_now_ms(void);

/* the record as "icewifi-log:" lines, from global byte index lo (the real printf: not kept again) */
static void
wl_dump(const char *why)
{
	char line[1200];
	uint64_t lo = wl_dumped, total, tail0;
	uint32_t ln = 0;

#if defined(XNU_TARGET_OS_OSX)
	if (wl_head == NULL) {
		return;
	}
#endif
	while (!__sync_bool_compare_and_swap(&wl_lock, 0, 1)) {
	}
	total = wl_total;
	__sync_lock_release(&wl_lock);
	tail0 = total > wl_head_len + WL_TAIL ? total - WL_TAIL : wl_head_len;
	(printf)("icewifi-log: ==== Wi-Fi record (%s): bytes %llu..%llu of %llu (first %u B kept whole, last %u B in a ring; %llu B "
	    "dropped between) ====\n", why, lo, total, total, wl_head_len, WL_TAIL, tail0 > wl_head_len ? tail0 - wl_head_len : 0ull);
	for (uint64_t i = lo; i < total; i++) {
		char c;

		if (i >= wl_head_len && i < tail0) {
			if (ln) {
				line[ln] = 0;
				(printf)("icewifi-log: %s\n", line);
				ln = 0;
			}
			(printf)("icewifi-log: ==== %llu B not kept ====\n", tail0 - i);
			i = tail0;
			/* the first line in the ring may be cut: skip to its end */
			while (i < total && wl_tail[(i - wl_head_len) % WL_TAIL] != '\n') {
				i++;
			}
			continue;
		}
		c = i < wl_head_len ? wl_head[i] : wl_tail[(i - wl_head_len) % WL_TAIL];
		if (c == '\n' || ln >= sizeof(line) - 2) {
			line[ln] = 0;
			(printf)("icewifi-log: %s\n", line);
			ln = 0;
			continue;
		}
		line[ln++] = c;
	}
	if (ln) {
		line[ln] = 0;
		(printf)("icewifi-log: %s\n", line);
	}
	(printf)("icewifi-log: ==== end of the Wi-Fi record (%s) ====\n", why);
	wl_dumped = total;
}

/* these two are not visible under the kernel's current feature set: declare them as the harvest driver does */
extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern void IOSleep(unsigned int milliseconds);

/* ---- the harvest driver's primitives (exported from hakios_iceland_harvest.c) ---- */
extern vm_offset_t iceland_ath12k_bar;      /* the endpoint's MHI BAR, mapped */
extern vm_offset_t iceland_ath12k_conf;     /* the endpoint's config space, mapped */
extern uint64_t iceland_ath12k_dma_pa;      /* the DMA arena's bus base (below 4 GB) */
extern vm_offset_t iceland_ath12k_dma_va;   /* the DMA arena's mapping */
extern uint32_t iceland_ath12k_dma_size;    /* the DMA arena's length */
extern uint64_t iceland_ath12k_msi;         /* the MSI sink the chip writes to raise vector 0 */
extern const uint8_t *iceland_ath12k_fw(const char *name, uint32_t *len);  /* a firmware file from md1 fw/, or NULL */

/* ---- the nw_abi.h boundary, re-declared (as hakios_dada_wifi.c does) ---- */
/*
 * The pointers this file hands to the driver object. ath12k.o is compiled without
 * -fptrauth-function-pointer-type-discrimination (tools/mk-ath12k.sh:741-743) and calls them with blraaz: IA key,
 * discriminator 0. The macOS kernel is compiled with that flag (base/xnu-clang-ld956:25-29), so a plain function
 * pointer field here would be signed with its type's discriminator and the driver's first call through one fails
 * authentication (run wifi-1/20261115-043859: "PAC failure from kernel with IA key while branching to x8" in
 * pci_register_driver + 0x90, the call of nw_board.cfg_read). The qualifier makes every store and every static
 * initialiser of these fields sign as the driver expects. iOS: no qualifier, as before.
 */
#if defined(XNU_TARGET_OS_OSX) && __has_feature(ptrauth_calls)
#include <ptrauth.h>
#define NW_FP __ptrauth(ptrauth_key_function_pointer, 0, 0)
#else
#define NW_FP
#endif
struct lx_platform {
	uint64_t (*NW_FP now_ms)(void);
	void (*NW_FP sleep_ms)(unsigned int ms);
	void (*NW_FP poll)(void);
	void (*NW_FP log)(int level, const char *line);
	void (*NW_FP halt)(void);
	void *(*NW_FP alloc)(size_t n);
	void (*NW_FP free)(void *p);
	void *(*NW_FP dma_alloc)(size_t n, uint64_t *bus);
	void (*NW_FP dma_free)(size_t n, void *p, uint64_t bus);
	uint64_t (*NW_FP dma_map)(void *p, size_t n, int dir);
	void (*NW_FP dma_sync)(uint64_t bus, size_t n, int dir);
	int (*NW_FP fw_get)(const char *name, const uint8_t **data, size_t *size);
};
struct nw_board {
	void *bar;
	size_t bar_len;
	uint16_t device_id, msi_cap;
	int irq_base;
	int (*NW_FP cfg_read)(int off, int size, uint32_t *v);
	int (*NW_FP cfg_write)(int off, int size, uint32_t v);
	int (*NW_FP msi_target)(uint32_t *lo, uint32_t *hi, uint32_t *data);
	void *(*NW_FP map_phys)(uint64_t pa, size_t n);
};
struct nw_wifi_stats { uint32_t stage, scans, frames, beacons, bss_seen; int last_err; };

/* weak: a kernel built without ath12k.o still links; driver() finds nw_wifi_start NULL and says so */
extern struct nw_wifi_stats nw_wifi_stats __attribute__((weak));
extern volatile uint64_t nw_wifi_where[4] __attribute__((weak));
extern int nw_wifi_start(const struct lx_platform *p, const struct nw_board *b) __attribute__((weak));
extern void sheng_wifi_awdl_start(const uint8_t primary_mac[6]) __attribute__((weak));
extern void sheng_wifi_awdl_sleep_quiesce(void) __attribute__((weak));
extern int nw_wifi_step(void) __attribute__((weak));
extern void nw_wifi_stop(void) __attribute__((weak));

/* ---- kit K2 (boot-arg icewifi_ios=1): en0 / Apple80211 / the station for iPadOS (hakios_iceland_wlan.c) ---- */
extern bool hakios_iceland_wlan_owns(void);
extern bool hakios_iceland_wlan_fw_mac(const uint8_t **data, size_t *size);
extern void hakios_iceland_wlan_early(void);
extern void hakios_iceland_wlan_events(void);
extern void hakios_iceland_wlan_poll(void);
extern void hakios_iceland_wlan_stop(void);

/* ---- w3-net (boot-arg icewifi_net=1, macOS): the joined station's frames on macOS's own en0 (hakios_iceland_net.c) ---- */
extern uint32_t hakios_iceland_net_mode(void);
extern void hakios_iceland_net_init(void);
extern void hakios_iceland_net_rx(const uint8_t *eth, size_t len);
extern void hakios_iceland_net_joined(const uint8_t *mac);
extern void hakios_iceland_net_lost(void);
extern void hakios_iceland_net_poll(void);
extern void hakios_iceland_net_stop(void);
extern void hakios_iceland_net_dhcp(uint32_t *questions, uint32_t *answers, uint64_t *frames_out, uint64_t *frames_in, uint64_t *up_ms);
extern int hakios_iceland_net_has_address(void);
extern void hakios_iceland_net_dhcp_eat(int on);
extern uint32_t hakios_iceland_net_leases(void);        /* WIFI3: DHCP ACKs en0 received for the station's address */

/*
 * ---- kit 46cn4a "omnibus" (kernel scan237, 7 Nov 2026): dadawifi_omni=MASK (default 0x1ef), dadawifi_poll=N ms ----
 *   0x001 A1  the driver's per-millisecond "ext irq" line counted, not printed; a counter summary every 10 s (here)
 *   0x002 A2  a rate limiter on the driver's lines (lx_log): more than 30 lines of one shape in 10 s are counted, not
 *             printed; the 46cn / W2 / QMIDUMP / stuck / rddm lines are never limited (they are bounded at the source)
 *   0x004 B   WMI command / event trace, the dump at the first WMI timeout (driver, tools/ath12k-omni.py)
 *   0x008 C   the DP ext groups polled every dadawifi_poll ms (default 5), CE / MHI every round; counters (driver)
 *   0x010 E   (OFF) the driver's recovery queued once after the first WMI timeout dump ("46cn4a retry 1")
 *   0x020 G1  the RDDM upload awaited 2 s at a firmware crash, its strings (the Q6-SFR reason) printed (driver)
 *   0x040 G2  the code store check at the WMI timeout and at 120 s (driver); the arena allocation map + overlap check
 *             once after WMI READY (here)
 *   0x080 G4  a config write whose read-modify-write read all-ones is not written (a dead config window)
 *   0x100 G5  with dadawifi_pcie bit 4, the runtime's MRRS 128 write (nw_pci.c) keeps MRRS 512
 *   0x200 G6  (OFF; 46cn4b, owner's yes) lmx.lvl ARC at Peach's 384 (harvest.c); SN7 / CESTA not applicable / unverified
 *   0x400 G7  (OFF; 46cn4b, owner's yes) the link forced to x1 as Peach: DBI 0x714 bit 5, 0x80c lanes 1, before training
 *   0x800 G8  (OFF, NOT BUILT) the arena cacheable
 *   0x1000 G9 (OFF; 46cn4b, owner's yes) L3K_E1 1200 mV mode 7 (harvest.c, before WLAN_EN)
 *   0x2000 G10 (OFF, NOT BUILT) popsicle's MHI channel / event ring set
 * G3 = dadawifi_cfgprobe (default 0: no sampler); with 1: change lines only, at most 300, stops 5 s after WMI READY
 * unless a SYS_ERR came first (then 2 s after it).
 */
/*
 * ---- 46cn4g (kernel scan241): dadawifi_grp=MASK (default 0x10; 0x34 since scan243) - the group-addressed RX tests ----
 *   0x01 the TKIP GTK without the Michael swap (driver, nw_sta.c gtk_take)
 *   0x02 the M3 key RSC given as the GTK's key_rsc_counter, as Peach (driver, mac.c)
 *   0x04 native-wifi RX decap instead of Ethernet (driver, nw_sta.c; Ethernet TX encap kept)
 *   0x08 the WPA vendor IE left out of the IEs given to the driver: no NEED_GTK_2_WAY peer flag (driver, nw_sta.c)
 *   0x10 DHCP without the broadcast flag (the OFFER / ACK come unicast), a gratuitous ARP after the gateway's ARP answer
 *   0x20 (46cn4m) native-wifi TX encap too (driver, nw_sta.c tx_eth_nwifi): vdev params 48 = 91 = 1, as Fedora
 *   0x40 (w5-wifi) on 5 GHz a legacy 20 MHz association, no HT or VHT (driver, nw_sta.c: hakios-macos w5-wifi's
 *        tools/ath12k-w5wifi.py; an older object ignores it)
 *   0x80 (w5-wifi) on 5 GHz HT at 20 MHz, no VHT (the same)
 *   0x100 (w5-wifi) the access point's ADDBA requests answered: receive block-ack agreements (the same; without it they
 *        are counted and the first three logged)
 *   0x200 (w6-conn) on 5 GHz HT at 40 MHz, no VHT (driver, nw_sta.c: hakios-macos w6-conn's tools/ath12k-w6conn.py;
 *        0x40 / 0x80 win when set): the width half of the VHT80 A/B
 *   0x400 (w6-conn) on 5 GHz VHT at 20 MHz (the same): the VHT half of the A/B
 *   0x800 (w6-conn) diagnostics only: action frames counted by category, each way, and transmit completions by TQM
 *        reason, logged with the per-second statistics while they change
 *
 * WIFI9 W1 (8 Dec 2026), boot-arg icewifi_ba (built in =1; icewifi_ba=0 = dadawifi_grp alone decides, as before): 0x100
 * is set on top of the mask, so the access point's ADDBA requests are answered and frames come in A-MPDUs with block
 * acks (w5-wifi's answer: ath12k's ampdu_action RX_START, window <= 64, or 256 on HE with icewifi_ba256). Before: the
 * proven 0x34 had it off and every run logged "w5 ADDBA request 1..3, not answered". Sheng answers no ADDBA (c8f92b2 /
 * 9a69dc2); the method is piano's e108b9a (BSD-2-Clause-Patent at that commit, WifiBa.h: piano-wifi-rxba=1 "accepted" is
 * its default; its boot 10r: 4.3 Mbit/s of TCP with the requests unanswered) and Linux mac80211's ADDBA handling (facts).
 * Not lenzhang's REO aggregation f77ea0d (reverted there, known bad): nothing here changes the reorder unit's setup.
 */
static uint32_t ice_grp = 0xffffffffu;
int hakios_iceland_grp(int bit);

int
hakios_iceland_grp(int bit)
{
	if (ice_grp == 0xffffffffu) {
		uint32_t m = 0x34;      /* 46cn4n: the proven set (46cn4k / 46cn4m): DHCP unicast + native wifi both ways */

		(void)PE_parse_boot_argn("dadawifi_grp", &m, sizeof(m));
		ice_grp = m & 0x7fffu;  /* w7-wifi: the mask is open to 0x4000 (the object's new bits are logged below) */
		{
			uint32_t ba = 0;

			(void)PE_parse_boot_argn("icewifi_ba", &ba, sizeof(ba));   /* WIFI9 W1: default 0 here; built in =1 */
			if (ba != 0) {
				ice_grp |= 0x100u;
			}
			printf("icepcie: ath12k: icewifi_ba=%u: %s\n", ba != 0, ba != 0 ?
			    "the access point's ADDBA requests are answered (dadawifi_grp 0x100 set)" :
			    "as before: dadawifi_grp alone decides 0x100");
		}
		printf("icepcie: ath12k: 46cn4g dadawifi_grp %#x: 0x01 no Michael swap %u, 0x02 M3 RSC %u, 0x04 native-wifi decap %u, "
		    "0x08 WPA IE stripped %u, 0x10 DHCP unicast + gratuitous ARP %u, 0x20 native-wifi tx encap %u, 0x40 5 GHz legacy20 %u, "
		    "0x80 5 GHz HT20 %u, 0x100 rx BA %u, 0x200 5 GHz HT40 %u, 0x400 5 GHz VHT20 %u, 0x800 action/TQM counts %u, "
		    "0x1000 reserved %u, 0x2000 driver tx backpressure %u, 0x4000 reserved %u\n",
		    ice_grp, ice_grp & 1, (ice_grp >> 1) & 1, (ice_grp >> 2) & 1, (ice_grp >> 3) & 1, (ice_grp >> 4) & 1,
		    (ice_grp >> 5) & 1, (ice_grp >> 6) & 1, (ice_grp >> 7) & 1, (ice_grp >> 8) & 1, (ice_grp >> 9) & 1,
		    (ice_grp >> 10) & 1, (ice_grp >> 11) & 1, (ice_grp >> 12) & 1, (ice_grp >> 13) & 1, (ice_grp >> 14) & 1);
	}
	return (ice_grp & (uint32_t)bit) != 0;
}

/*
 * GAINS-LD W1, boot-arg icewifi_scanprio (default 0: the driver sends what it always sent). The driver object (hakios
 * gainsld-wifi tools/ath12k-scanprio.py) asks here at each WMI scan start whether to put the priority it computed on the
 * wire: LOW, or MEDIUM while the firmware's 11d scan is about to run. Linux v7.0.14 (the pinned tree) computes it into
 * arg->scan_priority only, so every scan reaches the firmware as 0, WMI_SCAN_PRIORITY_VERY_LOW, and loses to the 11d scan
 * (START_FAILED / INTERNAL_FAILURE storms at bring-up). Fact and fix: linux adae6549 drivers/net/wireless/ath/ath12k/
 * wmi.c:2762 (BSD-3-Clause-Clear). One line at the first scan it acts on, then every 64th.
 */
static uint32_t ice_scanprio = 0xffffffffu, ice_scanprio_n;
int hakios_iceland_wifi_scanprio(uint32_t prio);

int
hakios_iceland_wifi_scanprio(uint32_t prio)
{
	if (ice_scanprio == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_scanprio", &v, sizeof(v));
		ice_scanprio = v == 1;
	}
	if (!ice_scanprio) {
		return 0;
	}
	if ((ice_scanprio_n++ & 63) == 0) {
		printf("icepcie: ath12k: icewifi_scanprio=1: scan start %u sent at priority %u (adae6549; was 0)\n", ice_scanprio_n, prio);
	}
	return 1;
}

/*
 * PWR EL-P1 (30 Nov 2026), boot-arg icewifi_ps (default 0: station power save stays off, as before: Linux v7.0.14's
 * ath12k_mac_vdev_create sends STA_POWERSAVE_MODE disabled (mac.c:10432) and our station layer never raised
 * BSS_CHANGED_PS). The driver object (hakios pwr-wifi tools/ath12k-pwr.py) asks here after each association, once the
 * station is authorized: 0 = nothing; N = hw->conf.dynamic_ps_timeout N ms + vif->cfg.ps + BSS_CHANGED_PS, so ath12k's own
 * ath12k_mac_vif_setup_ps (mac.c:4437, from bss_info_changed :5034; QCC2072 supports_sta_ps) sends STA_PS_PARAM
 * INACTIVITY_TIME N ms, then STA_POWERSAVE_MODE 1. icewifi_ps=1 = 100 ms (elden f190ba8's dynamic PS timeout, facts only);
 * 2..1000 = that many ms. Sheng: none (WifiNet.cpp answers power save 0). One line per association it acts on.
 */
static uint32_t ice_wifips = 0xffffffffu;
int hakios_iceland_wifi_ps(void);

int
hakios_iceland_wifi_ps(void)
{
	if (ice_wifips == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_ps", &v, sizeof(v));
		ice_wifips = v == 1 ? 100 : v <= 1000 ? v : 0;
	}
	if (ice_wifips != 0) {
		printf("icepcie: ath12k: icewifi_ps: power save on, %u ms\n", ice_wifips);
	}
	return (int)ice_wifips;
}

/*
 * APP3W R7 (5 Dec 2026), boot-arg iceath_pid0 (built in =1, pexpert/arm/pe_builtin_args.c; iceath_pid0=0 = Linux v7.0.14 as
 * it is). The firmware's HTT peer map event can give a peer the id 0, a valid index of the driver's data-path peer table
 * (ATH12K_DP_PEER_ID_INVALID is 0x3fff), but v7.0.14's ath12k_dp_peer_find_by_peerid (dp_peer.c:422) refuses id 0 and
 * ath12k_dp_rx_h_find_link_peer (dp_rx.c:1170) never looks it up: RX, TX completion and TX rate lookups of that peer
 * found nothing. The driver object (hakios app3w tools/ath12k-pid0.py) asks here each time it looks an id 0 up: 1 = look
 * it up, 0 = refuse it as before. Method: caihong a0c8c16 (BSD-2-Clause-Patent); sheng: none. Every call is an id-0
 * lookup, so the count says whether our firmware hands out id 0 at all: the first 8 and every 4096th are logged.
 */
static uint32_t ice_pid0 = 0xffffffffu, ice_pid0_n;
int hakios_iceland_ath_pid0(void);

int
hakios_iceland_ath_pid0(void)
{
	if (ice_pid0 == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("iceath_pid0", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_pid0 = v != 0;
	}
	ice_pid0_n++;
	if (ice_pid0_n <= 8 || (ice_pid0_n & 4095) == 0) {
		printf("icepcie: ath12k: iceath_pid0=%u: peer id 0 %s (%u so far)\n", ice_pid0,
		    ice_pid0 ? "looked up" : "refused, as v7.0.14", ice_pid0_n);
	}
	return (int)ice_pid0;
}

/*
 * WIFIRACE W1 (5 Dec 2026), boot-arg icewifi_phy (built in =1, pexpert/arm/pe_builtin_args.c; icewifi_phy=0 = as before).
 * The station (Ath12kWifi nw_sta.c) negotiates HT / VHT and told nobody what link it made: struct nw_wifi_status cannot
 * grow (64 bytes on its callers' stacks), so Apple80211's PHY mode was a fixed "11g" and the rate 0 (sheng c8f92b2
 * WifiNet.cpp:682 answers the same fixed mode). The driver object (hakios wifirace tools/ath12k-phy.py) asks here once:
 * 1 = it keeps a snapshot of the link (mode, width, streams, MCS, rate) for nw_wifi_phy_get, read by
 * hakios_iceland_wifimenu.c for PHY_MODE and RATE, and logs the radio's capability per band (once), what the joined
 * access point announces (per join) and the link (on change): "icepcie: ath12k: wifi: icewifi_phy: ...". No network name
 * and no address is in those lines. 0 = no snapshot, no lines, the fixed answers. Read only: no frame or setting changes.
 */
static uint32_t ice_wphy = 0xffffffffu;
int hakios_iceland_wifi_phy(void);

int
hakios_iceland_wifi_phy(void)
{
	if (ice_wphy == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_phy", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_wphy = v != 0;
		printf("icepcie: ath12k: icewifi_phy=%u: the station %s\n", ice_wphy,
		    ice_wphy ? "reports its link (mode, width, streams, rate) and logs the radio's and the access point's capability" :
		    "reports nothing more: PHY mode and rate as before");
	}
	return (int)ice_wphy;
}

/*
 * WRJ C (6 Dec 2026), boot-arg icewifi_cc=XX (two capital letters, the ISO 3166 country of the place the tablet is used
 * in). No word, icewifi_cc=0, or anything that is not two capital letters: nothing changes (the off switch is the
 * word's absence: a country cannot be built in, it would be a guess).
 * Seen in runs int4a, wifi1e2, wifi1e3 and wifiend1: the radio stays in the firmware's built-in domain ("Country US, CFG
 * Regdomain FCC") while the access point it joins announces another country, and nothing ever sends one: no
 * WMI_SET_CURRENT_COUNTRY leaves this kernel (ath12k sends it only from a country its 802.11d scan or a cfg80211 hint
 * wrote; neither exists here). The domain's rules also never reached the channels (max_reg_power 0 on every channel).
 * The driver object (hakios wrj-1 tools/ath12k-cc.py) asks here: at its registration, and whenever the firmware
 * reports a regulatory domain. 1 = cc[] holds the country: ath12k's own registration block sends
 * WMI_SET_CURRENT_COUNTRY (after the firmware's first regulatory event, before the radio starts and so before the
 * channel list), and the domain the firmware confirms for that country is put on the radio's channels (flags and
 * power from its rules); a refusal leaves the firmware's domain and the channels as they were, and the object says so.
 * Method: yzddmr6/onepluspad-2pro-macos 73b8136 + 1c3a814 (BSD-2-Clause-Patent, same WCN7860; the method only: the
 * country from a boot word, the command before the channel list, the list from the confirmed domain). sheng: PR #169
 * and Ath12kWifi PR #16 are open, nothing merged. No value of another device: the word is the owner's, the rules are
 * our firmware's answer.
 */
static int ice_wcc = -1;
static uint8_t ice_wcc_v[2];
int hakios_iceland_wifi_cc(uint8_t cc[2]);

int
hakios_iceland_wifi_cc(uint8_t cc[2])
{
	if (ice_wcc < 0) {
		char s[8];

		bzero(s, sizeof(s));
		ice_wcc = 0;
		if (PE_parse_boot_arg_str("icewifi_cc", s, sizeof(s)) && s[0] >= 'A' && s[0] <= 'Z' && s[1] >= 'A' &&
		    s[1] <= 'Z' && s[2] == 0) {
			ice_wcc_v[0] = (uint8_t)s[0];
			ice_wcc_v[1] = (uint8_t)s[1];
			ice_wcc = 1;
			printf("icepcie: ath12k: icewifi_cc=%c%c: the firmware is asked for this country before the channel list, "
			    "and the domain it confirms is put on the radio's channels\n", s[0], s[1]);
		} else {
			printf("icepcie: ath12k: icewifi_cc: no country on the line: none is sent, the firmware's own domain stays "
			    "(as before)\n");
		}
	}
	if (ice_wcc) {
		cc[0] = ice_wcc_v[0];
		cc[1] = ice_wcc_v[1];
	}
	return ice_wcc;
}

/*
 * INST17R5 B2 / W-1 (16 Dec 2026), boot-arg icewifi_regpwr (code default 1; icewifi_regpwr=0 = as before): with no icewifi_cc the
 * domain the firmware itself confirmed gives the radio's channels their regulatory power (cwifi5: max_reg_power 0 on every
 * channel, every management frame unacknowledged), and a power of 0 is never sent (no rule, or a rule without power: 20 dBm).
 * The channel set and the scan flags stay the driver table's. With icewifi_cc the asked country's domain is applied as before,
 * with the same 20 dBm floor. The driver object's tools/ath12k-cc.py (hakios inst17r5-wifi) asks here. Method:
 * yzddmr6/onepluspad-2pro-macos 73b8136e44 / 7c5844e1c8 (BSD-2-Clause-Patent): the channel list always carries the power of the
 * firmware's domain; the values are our firmware's rules.
 */
static uint32_t ice_regpwr = 0xffffffffu;
int hakios_iceland_wifi_regpwr(void);

int
hakios_iceland_wifi_regpwr(void)
{
	if (ice_regpwr == 0xffffffffu) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icewifi_regpwr", &v, sizeof(v));   /* code default 1 */
		ice_regpwr = v != 0;
		printf("icepcie: ath12k: icewifi_regpwr=%u: %s\n", ice_regpwr,
		    ice_regpwr ? "the firmware's own confirmed domain gives the channels their power (never 0 dBm)" :
		    "as before: without icewifi_cc the channels keep max_reg_power 0");
	}
	return (int)ice_regpwr;
}

/*
 * P123 O3/O4 (23 Dec 2026), boot-arg icewifi_regx (bit mask, default 0 = exactly as before; the driver object ath12k-w5g reads it):
 *   1  the firmware's own domain gives the channels the rule's flags (radar, listen only, no 80/160 MHz); no rule = listen only
 *   2  the domain decides the width (a forbidden primary channel is not joined; 160 -> 80 -> 40 -> 20 until all parts are allowed)
 *   4  transmit power = the smaller of the regulatory table's and the access point's own limit (never above the table)
 *   8  the 160 MHz form of VHT Operation announced since 2016 is joined at 160 MHz
 * Use 7, never 15, for the first start with this word: bit 8 has not been joined at 160 MHz on the tablet (object 2fb5fe3c computed a wrong
 * 160 MHz centre for every channel, REVIEW-C6 CHIP-1; the object 2c05606f has the repair, tested by the review on a copy).
 * An object without these edits never asks. Method: Linux reg rules, UniXNU nw_mainline.c facts, yzddmr6 / lenzhang (BSD) ideas;
 * values are our firmware's. Off: icewifi_regx=0 or no word.
 */
static uint32_t ice_regx = 0xffffffffu;
int hakios_iceland_wifi_regx(void);

int
hakios_iceland_wifi_regx(void)
{
	if (ice_regx == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_regx", &v, sizeof(v));   /* default 0 */
		ice_regx = v & 15;
		printf("icepcie: ath12k: icewifi_regx=%u: %s\n", ice_regx, ice_regx ?
		    "the place's rules: flags 1, width 2, power 4, 160 MHz 8 (bits set)" : "the place's rules are as before");
	}
	return (int)ice_regx;
}

/*
 * WIFIRACE loop fix (5 Dec 2026), boot-arg icewifi_spin (built in =1, pexpert/arm/pe_builtin_args.c; icewifi_spin=0 = as
 * before). Runs d5soak and saf2a: from the join / leave race on, the driver's loop below ran ~50 000 steps a second
 * (the "46cn4a 10s" lines: 480 000 - 620 000 steps per 10 s instead of 500 - 15 000) and held one CPU cluster at its top
 * clock for the rest of the run. Cause: the loop waits only when nw_wifi_step() returns 0, and that returns
 * "frames moved || nw_sta_tx_pending()" (Ath12kWifi src/nw_wifi.c); the station takes frames from its transmit queue
 * only in a state of AUTH or later (src/nw_sta.c nw_sta_run), so a frame en0 queued for an idle or scanning station was
 * pending for ever (en0's "frames out" stops at the queue's 128, "last -2"). Two parts:
 *   1. the driver object (hakios wifirace tools/ath12k-spin.py) asks here once: 1 = the station takes its queue in every
 *      state (a frame with no association is dropped and counted), 0 = as before.
 *   2. a guard in the loop that does not depend on the object's reason: when ICE_SPIN_STEPS steps in a row over
 *      ICE_SPIN_MS or more said "busy" while no frame came in (nw_wifi_stats.frames) and none was taken from en0's
 *      queue (nw_wifi_txq_taken), nothing is moving: the loop waits ICE_SPIN_WAIT ms for an MSI or a frame from en0, and
 *      from then on after every ICE_SPIN_AGAIN such steps until something moves. A step that receives or takes a frame
 *      ends it, so real traffic (either direction) never meets it. Counted, one line at most every 10 s.
 * Sheng's way: UniXNU-sheng c8f92b2 package/WifiProbe.cpp:1243-1256 (the loop waits on the MSI whenever the step was
 * not busy, and gives the CPU away between sustained batches; BSD-2-Clause-Patent, the method).
 */
#define ICE_SPIN_STEPS  64u
#define ICE_SPIN_AGAIN  4u
#define ICE_SPIN_MS     2u
#define ICE_SPIN_WAIT   10u     /* ms */
static uint32_t ice_wspin = 0xffffffffu;
int hakios_iceland_wifi_spin(void);
extern unsigned nw_wifi_txq_taken(void) __attribute__((weak));

int
hakios_iceland_wifi_spin(void)
{
	if (ice_wspin == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_spin", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_wspin = v != 0;
		printf("icepcie: ath12k: icewifi_spin=%u: %s\n", ice_wspin,
		    ice_wspin ? "the station takes en0's frames from its queue in every state (dropped with no association), and a "
		    "loop that is busy with nothing moving waits for an interrupt" :
		    "as before: the loop does not wait while a frame is queued");
	}
	return (int)ice_wspin;
}

/*
 * WIFI8 (8 Dec 2026), boot-arg icewifi_wmiwd (built in =1; icewifi_wmiwd=0 = as before): the WCN7860 firmware that
 * stops answering (runs cam3t, elda, i76g: WMI credits 0, then its own assert line#4375 ~145 s later) is recovered by the
 * driver object (hakios wifi8 tools/ath12k-wmiwd.py): the first WMI command timeout's "stuck" dump arms a watchdog; WMI
 * credits still 0 five seconds later = the device is put in its RAM dump state (MHI SYS_ERR) and ath12k's own recovery
 * (ath12k_core_reset) restarts the firmware, the station joins again; no reset 10 s later = ath12k's reset_work is
 * queued directly; at most 3 per boot. ath10k's method (wmi.c: "wmi command timeout,
 * restarting hardware"); sheng has no firmware recovery. 0 = the dump only, the firmware left as it is.
 */
static uint32_t ice_wmiwd = 0xffffffffu;
int hakios_iceland_wifi_wmiwd(void);

int
hakios_iceland_wifi_wmiwd(void)
{
	if (ice_wmiwd == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_wmiwd", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_wmiwd = v != 0;
		printf("icepcie: ath12k: icewifi_wmiwd=%u: %s\n", ice_wmiwd,
		    ice_wmiwd ? "a firmware that stops answering WMI is put in its RAM dump state and restarted by ath12k's recovery" :
		    "as before: a firmware that stops answering WMI is dumped once and left as it is");
	}
	return (int)ice_wmiwd;
}

/*
 * WIFI8 (8 Dec 2026), boot-arg icewifi_he (built in =1; icewifi_he=0 = as before): with an access point that announces
 * HE (802.11ax) the driver object's station (hakios wifi8 tools/ath12k-he.py) joins as HE on 2.4 / 5 GHz: its request
 * carries the radio's HE capabilities, ath12k gets the met peer capability, the HE operation and the BSS colour.
 * An access point without HE is joined as before. Sheng / piano / caihong: no HE (HT / VHT stations); ath12k (BSD)
 * as the reader, the values the radio's and the access point's.
 */
static uint32_t ice_he = 0xffffffffu;
int hakios_iceland_wifi_he(void);

int
hakios_iceland_wifi_he(void)
{
	if (ice_he == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_he", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_he = v != 0;
		printf("icepcie: ath12k: icewifi_he=%u: %s\n", ice_he,
		    ice_he ? "an access point that announces HE is joined as 802.11ax" : "as before: every access point joined as HT / VHT");
	}
	return (int)ice_he;
}

/*
 * INST17R5 B1 (16 Dec 2026), boot-arg icewifi_smps (code default 1; icewifi_smps=0 = as before): the HT Capabilities element of the
 * association request says SM power save DISABLED instead of the radio's own STATIC, so the access point does not shrink its
 * downlink to one spatial stream for this station (the driver object's tools/ath12k-smps.py, hakios inst17r5-wifi). Method:
 * yzddmr6/onepluspad-2pro-macos WifiHtVht.h:23-27 (BSD-2-Clause-Patent); the value is IEEE 802.11's, not a device's.
 */
static uint32_t ice_smps = 0xffffffffu;
int hakios_iceland_wifi_smps(void);

int
hakios_iceland_wifi_smps(void)
{
	if (ice_smps == 0xffffffffu) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icewifi_smps", &v, sizeof(v));   /* code default 1 */
		ice_smps = v != 0;
		printf("icepcie: ath12k: icewifi_smps=%u: %s\n", ice_smps,
		    ice_smps ? "the association request advertises HT SM power save disabled" : "as before: the radio's own field (static)");
	}
	return (int)ice_smps;
}

/*
 * INST17R5 B4 / F-109 (16 Dec 2026), boot-arg icewifi_vhtcap (code default 1; icewifi_vhtcap=0 = as before): the VHT Capabilities
 * element of the association request carries only what the host implements: the radio's own element with the beamformer /
 * beamformee, beamformee STS and sounding-dimension bits cleared (the driver object's tools/ath12k-vhtcap.py, hakios inst17r5-wifi).
 * Method: yzddmr6/onepluspad-2pro-macos WifiHtVht.h (BSD-2-Clause-Patent).
 */
static uint32_t ice_vhtcap = 0xffffffffu;
int hakios_iceland_wifi_vhtcap(void);

int
hakios_iceland_wifi_vhtcap(void)
{
	if (ice_vhtcap == 0xffffffffu) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icewifi_vhtcap", &v, sizeof(v));   /* code default 1 */
		ice_vhtcap = v != 0;
		printf("icepcie: ath12k: icewifi_vhtcap=%u: %s\n", ice_vhtcap,
		    ice_vhtcap ? "the VHT capability of the request has no beamforming bits" : "as before: the radio's own VHT element");
	}
	return (int)ice_vhtcap;
}

/*
 * WIFI8 (8 Dec 2026), boot-arg icewifi_twt (built in =1; icewifi_twt=0 = as before): with an HE access point that is a
 * TWT responder the station says it is a TWT requester and ath12k enables the firmware's Target Wake Time (hakios
 * wifi8 tools/ath12k-twt.py; needs icewifi_he). The radio's TWT requester bit and the access point's responder bits
 * decide; nothing typed.
 */
static uint32_t ice_twt = 0xffffffffu;
int hakios_iceland_wifi_twt(void);

int
hakios_iceland_wifi_twt(void)
{
	if (ice_twt == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_twt", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_twt = v != 0;
		printf("icepcie: ath12k: icewifi_twt=%u: %s\n", ice_twt,
		    ice_twt ? "TWT requester with a TWT-responding HE access point" : "as before: no TWT");
	}
	return (int)ice_twt;
}

/*
 * WIFI8 (8 Dec 2026), boot-arg icewifi_eht (built in =1; icewifi_eht=0 = as before): with an access point that announces
 * EHT (802.11be) on a link of 40 MHz or more and punctures nothing, the station joins as EHT on that one link (hakios
 * wifi8 tools/ath12k-eht.py; needs icewifi_he). No multi-link, no 6 GHz / 320 MHz. Built, not testable at home (no
 * Wi-Fi 7 access point).
 */
static uint32_t ice_eht = 0xffffffffu;
int hakios_iceland_wifi_eht(void);

int
hakios_iceland_wifi_eht(void)
{
	if (ice_eht == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_eht", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_eht = v != 0;
		printf("icepcie: ath12k: icewifi_eht=%u: %s\n", ice_eht,
		    ice_eht ? "an access point that announces EHT is joined as 802.11be on one link" : "as before: no EHT");
	}
	return (int)ice_eht;
}

/*
 * WIFI9 W2 (8 Dec 2026), boot-arg icewifi_txlen (built in =1; icewifi_txlen=0 = 128, as before): the driver object's
 * station queue (nw_wifi_tx, hakios wifi9 tools/ath12k-txlen.py) holds 512 frames instead of 128 before en0 hears
 * ENOBUFS. Heap copies of at most 2000 B each (lx_alloc), not the DMA arena. Sheng keeps Ath12kWifi's queue; the method
 * is Ath12kWifi a42666a (its TX queue grown) and yzddmr6 e4a9b69 (frames kept in front of a full driver queue).
 */
static uint32_t ice_txlen = 0xffffffffu;
int hakios_iceland_wifi_txlen(void);

int
hakios_iceland_wifi_txlen(void)
{
	if (ice_txlen == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_txlen", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_txlen = v != 0;
		printf("icepcie: ath12k: icewifi_txlen=%u: %s\n", ice_txlen,
		    ice_txlen ? "the station's transmit queue holds 512 frames" : "as before: the station's transmit queue holds 128 frames");
	}
	return (int)ice_txlen;
}

/*
 * WIFI9 W4 (8 Dec 2026), boot-arg icewifi_rxring (built in =1; icewifi_rxring=0 = 512, as before): the RX refill ring's
 * buffers, asked by the driver object at the ring's setup (hakios wifi9 tools/ath12k-rxring.py; mk-ath12k.sh step 1
 * made it 512 for the small arena): 0 -> 512, 1 -> 1024, 2048 -> 2048 (the ports' value, a line value for the A/B).
 * Our arena (runs i76g / i76g2, 10 s DMA lines): 54525952 B, live 46608384, high-water 48627712; a buffer is one
 * 4096 B block: 2048 = +6.3 MB (high-water past the arena), 1024 = +2.1 MB (3.8 MB left). Sheng has no ring size of
 * its own; the method is Ath12kWifi a42666a / yzddmr6 8e98fdf (rings back towards Linux ath12k's).
 */
static uint32_t ice_rxring;
int hakios_iceland_wifi_rxring(void);

int
hakios_iceland_wifi_rxring(void)
{
	if (ice_rxring == 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_rxring", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_rxring = v == 2048 ? 2048 : v != 0 ? 1024 : 512;
		printf("icepcie: ath12k: icewifi_rxring=%u: the RX refill ring holds %u buffers (%u KB of the DMA arena)%s\n", v,
		    ice_rxring, ice_rxring * 4, v == 0 ? ": as before" : "");
	}
	return (int)ice_rxring;
}

/*
 * FIX43 (22 Dec 2026; survey 2026-12-22 item 43): radio memory and the receive refill, asked by the driver object
 * (hakios fix43-ath12k tools/ath12k-rxfill.py, mk-ath12k.sh step 79). Every word at its code default = as before.
 *
 * icewifi_monring (boot only: the ring is made once, at the driver's start): the monitor status ring's buffers,
 * 1024 (default, as before), 512, 256 or 128. 1024 x 2 rings x 4096 B = 8.4 MB of the 54525952 B arena hold packet
 * sniffing buffers macOS cannot ask for here; 128 gives back 7.3 MB (nx789j runs 128 on this chip; method only).
 */
static uint32_t ice_monring;
int hakios_iceland_wifi_monring(void);

int
hakios_iceland_wifi_monring(void)
{
	if (ice_monring == 0) {
		uint32_t v = 1024;

		(void)PE_parse_boot_argn("icewifi_monring", &v, sizeof(v));
		ice_monring = (v == 128 || v == 256 || v == 512) ? v : 1024;
		printf("icepcie: ath12k: icewifi_monring=%u: the monitor status ring holds %u buffers per ring%s\n", v, ice_monring,
		    ice_monring == 1024 ? " (as before)" : "");
	}
	return (int)ice_monring;
}

/*
 * icewifi_rxfill (code default 0 = as before; built in =3 since kernel C, pexpert/arm/pe_builtin_args.c, icewifi_rxfill=0 on a
 * line = as before; also kern.icewifi_rxfill, read-write, root): bit 1 = the RX refill ring's
 * shortfall (allocations that failed in ath12k_dp_rx_bufs_replenish, kept as refill_pending) is topped up after each
 * driver-loop pass, at most 64 buffers a pass, before the station sends (not on a ring that is gone, not during a firmware
 * restart; a new ring owes nothing); bit 2 = the send limit, on an open link only: send_queued stops taking frames while
 * fewer than 512 blocks of the arena are free (one receive round alone can ask for 4 rings x 64) or 1024 frames are in
 * flight, but never while fewer than 64 are in flight (num_tx_pending can be stale), and after 2 s held with no completion
 * it lets 32 through; EAPOL frames always pass (review list 1, 22 Dec 2026); bit 4 = the refill ring's level check, once a
 * second: when more than half of the ring is free although the shortfall is 0 (buffers the hardware keeps are no refused
 * refill), (free - 286) more buffers are posted and one line "wifi: icewifi_rxfill: refill ring F of 1024 free with no
 * shortfall ..." says so (review list 2, Q). The driver loop reaches the ring and the frames in flight through pointers of
 * its own, never through the freed hw after a failed firmware restart (review list 2, M; tools/ath12k-rxfill.py).
 * The driver object counts the frames it could not make a buffer for ("sends lost" in the rx rings line) and, with either
 * word set, prints "wifi: icewifi_rxfill: rx refused ..." when a counter changed, at most every 2 s.
 * icewifi_rxfail=N (default 0 = off; also kern.icewifi_rxfail): a TEST: every Nth receive-buffer allocation of the refill
 * is refused on purpose, so a boot can show the shortfall coming back to 0 ("wifi: rx rings ... refill free F pending P
 * refused R"); never during the ring's first fill, so N on the boot line does not empty the ring from the start. The driver object reads each once per refill pass / send_queued call, so both may change while traffic
 * runs: a 32-bit load, no lock.
 */
static uint32_t ice_rxfill;
static uint32_t ice_rxfail;
SYSCTL_UINT(_kern, OID_AUTO, icewifi_rxfill, CTLFLAG_RW | CTLFLAG_LOCKED, &ice_rxfill, 0,
    "icewifi_rxfill: bit 1 RX refill retry, bit 2 send limit, bit 4 refill level check (0 = as before)");
SYSCTL_UINT(_kern, OID_AUTO, icewifi_rxfail, CTLFLAG_RW | CTLFLAG_LOCKED, &ice_rxfail, 0,
    "icewifi_rxfail: TEST, refuse every Nth receive-buffer allocation (0 = off)");
int hakios_iceland_wifi_rxfill(void);
int hakios_iceland_wifi_rxfail(void);

static void
ice_rxfill_init(void)
{
	uint32_t v = 0;

	(void)PE_parse_boot_argn("icewifi_rxfill", &v, sizeof(v));
	ice_rxfill = v & 7u;
	v = 0;
	(void)PE_parse_boot_argn("icewifi_rxfail", &v, sizeof(v));
	ice_rxfail = v;
}
STARTUP(TUNABLES, STARTUP_RANK_MIDDLE, ice_rxfill_init);

/*
 * The words are parsed at TUNABLES, but printf takes the log lock, which exists only from LOCKS on: a print in
 * ice_rxfill_init panics a DEVELOPMENT kernel ("Invalid ticket lock") as soon as either word is on the line. The line
 * is printed at EARLY_BOOT, as csr_ice_log does (review list 2, item L).
 */
static void
ice_rxfill_log(void)
{
	if (ice_rxfill != 0 || ice_rxfail != 0) {
		printf("icepcie: ath12k: icewifi_rxfill=%u (bit 1 refill retry, bit 2 send limit, bit 4 level check), icewifi_rxfail=%u (test: every "
		    "Nth receive buffer refused; 0 = off); kern.icewifi_rxfill / kern.icewifi_rxfail change them at run time\n",
		    ice_rxfill, ice_rxfail);
	}
}
STARTUP(EARLY_BOOT, STARTUP_RANK_LAST, ice_rxfill_log);

int
hakios_iceland_wifi_rxfill(void)
{
	return (int)(*(volatile uint32_t *)&ice_rxfill & 7u);
}

int
hakios_iceland_wifi_rxfail(void)
{
	const uint32_t v = *(volatile uint32_t *)&ice_rxfail;

	return v > 0x7fffffffu ? 0x7fffffff : (int)v;
}

/*
 * FIX44 (22 Dec 2026; survey 2026-12-22 item 44), asked by the driver object (hakios fix43-ath12k tools/ath12k-wmm.py,
 * mk-ath12k.sh step 80). Both boot only, code default 0 = as before; both built in =1 since kernel C
 * (pexpert/arm/pe_builtin_args.c), =0 on a line = as before:
 * icewifi_wmm=1: the association request ends with the WMM Information Element (dd 07 00 50 f2 02 00 01 00) when the
 *   access point's beacon has WMM, and its WMM parameters (four queue settings) go to the driver through conf_tx. The
 *   home router sent no block-ack request in 185 joins without it (hostapd strips HT / VHT from a station without WMM).
 *   Review list 2 (N, O, P; the driver object): all four queue classes at every join (the beacon's values, or the standard
 *   BE 3/15/1023/0, BK 7/15/1023/0, VI 2/7/15/94, VO 2/3/7/47); the association response's set only when it differs and
 *   only once the keys are in; "the router took us as a WMM station: yes / no" is logged with icewifi_wmm=0 too; after a
 *   refused association whose request carried the element, later requests of the boot leave it out.
 * icewifi_rts=1: the radio's RTS threshold is off ((u32)-1, mac80211's default) instead of 0 (an RTS before every frame;
 *   every boot logs "WMI vdev id 0x0 set param 1 value 0").
 */
static uint32_t ice_wmm = 0xffffffffu;
static uint32_t ice_rts = 0xffffffffu;
int hakios_iceland_wifi_wmm(void);
int hakios_iceland_wifi_rts(void);

int
hakios_iceland_wifi_wmm(void)
{
	if (ice_wmm == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_wmm", &v, sizeof(v));
		ice_wmm = v != 0;
		printf("icepcie: ath12k: icewifi_wmm=%u: %s\n", ice_wmm, ice_wmm ?
		    "the association request carries the WMM element when the access point has WMM; its queue settings go to the driver" :
		    "as before: no WMM element in the association request");
	}
	return (int)ice_wmm;
}

/*
 * P123-WPA3 (icewifi_sae): the station's random numbers, for the two secrets of a WPA3 handshake and its nonces: the kernel's own generator
 * (seeded by the boot loader, then by the interrupts' times). 0 = filled. Asked for only by a WPA3 join.
 */
int hakios_iceland_wifi_random(void *p, size_t n);
int
hakios_iceland_wifi_random(void *p, size_t n)
{
	read_random(p, (u_int)n);
	return 0;
}

int
hakios_iceland_wifi_rts(void)
{
	if (ice_rts == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_rts", &v, sizeof(v));
		ice_rts = v != 0;
		printf("icepcie: ath12k: icewifi_rts=%u: %s\n", ice_rts, ice_rts ? "RTS threshold off ((u32)-1)" :
		    "as before: RTS threshold 0");
	}
	return (int)ice_rts;
}

/*
 * WIFI9 W5 (8 Dec 2026), boot-arg icewifi_ba256 (built in =1; icewifi_ba256=0 = 64 everywhere, as before): on an HE
 * link the driver object's ADDBA answer (hakios wifi9 tools/ath12k-ba256.py) takes block-ack windows up to 256, as the
 * access point asks; HT / VHT links keep 64. ath12k made each TID's reorder queue for 1024. Sheng answers no ADDBA; the
 * method is yzddmr6 994c2e8 (BSD-2-Clause-Patent). Inert on the home access point (HT / VHT).
 */
static uint32_t ice_ba256 = 0xffffffffu;
int hakios_iceland_wifi_ba256(void);

int
hakios_iceland_wifi_ba256(void)
{
	if (ice_ba256 == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_ba256", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_ba256 = v != 0;
		printf("icepcie: ath12k: icewifi_ba256=%u: %s\n", ice_ba256,
		    ice_ba256 ? "block-ack windows up to 256 on an HE link (64 on HT / VHT)" : "as before: block-ack windows up to 64");
	}
	return (int)ice_ba256;
}

/*
 * GAIN8 item 2 (8 Dec 2026), boot-arg icewifi_rekey (built in =1; icewifi_rekey=0 = as before): the driver object's key
 * handshake (hakios wifi-gain8 tools/ath12k-rekey.py, mk-ath12k.sh step 72) keeps the link through the router's group-key
 * (GTK) and pairwise-key (PTK) rekeys: once the PTK is in, EAPOL goes out encrypted with it; a replaced key is disabled
 * first; a stale message 1 is dropped while up; a PTK rekey is installed while up; 802.3 EAPOL reaches the handshake;
 * one line per rekey and one for deauth reason 15 / 16. Sheng has none; facts from GIT-LINCC/nx789j-hakios-ios26
 * 131f7de42e (no licence: re-implemented). Inert with a Wi-Fi object older than wifi-gain8 (it never asks).
 */
static uint32_t ice_rekey = 0xffffffffu;
int hakios_iceland_wifi_rekey(void);

int
hakios_iceland_wifi_rekey(void)
{
	if (ice_rekey == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_rekey", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_rekey = v != 0;
		printf("icepcie: ath12k: icewifi_rekey=%u: %s\n", ice_rekey,
		    ice_rekey ? "GTK / PTK rekeys kept while up (EAPOL encrypted after the PTK)" : "as before: rekeys as the first handshake");
	}
	return (int)ice_rekey;
}

/*
 * KERN-P2 item 1 / PERF rank 9 (10 Dec 2026), boot-arg icewifi_m1rt (default ON since EN11A; icewifi_m1rt=0 off): the driver
 * object's handshake (hakios wifi-perf11b tools/ath12k-m1rt.py, mk-ath12k.sh step 73) keeps the SNonce/PTK when
 * the access point repeats message 1 with the pending ANonce (its message 2 was lost; an in-flight message 3
 * then still verifies), drops a replay rollback, and makes install_key() a no-op when (index, length, key) is
 * already installed. Facts from GIT-LINCC/nx789j-hakios-ios26 b972e37 (MPL-2.0 since 10 Dec: facts only,
 * re-derived). Sheng: nothing. Stateless on purpose (the object caches the answer): no new __DATA, no built-in.
 * Inert with an older Wi-Fi object (it never asks).
 */
int hakios_iceland_wifi_m1rt(void);

int
hakios_iceland_wifi_m1rt(void)
{
	uint32_t v = 1;

	(void)PE_parse_boot_argn("icewifi_m1rt", &v, sizeof(v));   /* EN11A: default 1: absent=on, =0 off */
	printf("icepcie: ath12k: icewifi_m1rt=%u: %s\n", v != 0,
	    v != 0 ? "M1 retransmit keeps SNonce/PTK, install_key idempotent" : "as before: M1 re-derives, install_key always SET_KEYs");
	return v != 0;
}

/*
 * gain W1 (13 Dec 2026), boot-arg icewifi_fj (built in =3, pexpert/arm/pe_builtin_args.c; icewifi_fj=0 on a line =
 * as before): wake / boot auto-join was flaky because every on-air scan covered all channels. Bit 1 (the menu,
 * bsd/dev/hakios_iceland_wifimenu.c): a join scans the join network's held channel(s) first, and a full scan only
 * follows if it was not heard there (method: itlwm #44, GPL -- the method only, written fresh). Bit 2 (the driver
 * object only): scans are held while the firmware recovers. Asked by the driver object and the menu; cached here,
 * said once. Inert with a Wi-Fi object older than gain W1 for bit 2 (it never asks).
 */
static uint32_t ice_fj = 0xffffffffu;
int hakios_iceland_wifi_fj(void);

int
hakios_iceland_wifi_fj(void)
{
	if (ice_fj == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_fj", &v, sizeof(v));   /* default 0 here; built in =3 */
		ice_fj = v & 3u;
		printf("icepcie: ath12k: icewifi_fj=%u: channel-first join scan %s, scans held while the firmware recovers %s\n",
		    ice_fj, (ice_fj & 1u) ? "on" : "off", (ice_fj & 2u) ? "on" : "off");
	}
	return (int)ice_fj;
}

/*
 * gain W2 (13 Dec 2026), boot-arg icewifi_ie (built in =1536, pexpert/arm/pe_builtin_args.c; icewifi_ie=384 on a line =
 * as before): an access point's information elements were cut at 384 bytes in the record both sides share
 * (struct nw_bss_info below, and in hakios_iceland_wifimenu.c / hakios_iceland_wlan.c), too small for a full
 * beacon's elements. The record's ie grew to 1536 bytes; the driver object copies at most min(ie_len, what this
 * answers) bytes into it. Asked by the driver object only; cached here, said once. Inert with a Wi-Fi object older
 * than gain W2 (it never asks, and its 384-byte record is never written past what it holds).
 */
static uint32_t ice_ie = 0xffffffffu;
int hakios_iceland_wifi_ie(void);

int
hakios_iceland_wifi_ie(void)
{
	if (ice_ie == 0xffffffffu) {
		uint32_t v = 384;

		(void)PE_parse_boot_argn("icewifi_ie", &v, sizeof(v));   /* default 384 here; built in =1536 */
		if (v < 384) {
			v = 384;
		} else if (v > 1536) {
			v = 1536;
		}
		ice_ie = v;
		printf("icepcie: ath12k: icewifi_ie=%u: an access point's information elements are kept up to this many bytes\n",
		    ice_ie);
	}
	return (int)ice_ie;
}

/*
 * PEER1 item 4.1 (8 Dec 2026), boot-arg icewifi_msisl (built in =1; icewifi_msisl=0 = as before): the driver object's
 * runtime sleeps (the platform sleep_ms behind lx_idle / lx_delay_ms and the wait_for_completion_timeout shape, inside
 * nw_wifi_step) end on the chip's MSI instead of a blind IOSleep. Method: sheng c59b0a2 (UniXNU-sheng, in PR #178;
 * BSD-2-Clause-Patent): WifiProbe.cpp's pSleep routes to msiWait(ms) when an MSI is attached and ms > 0, so a wait wakes
 * the moment the completion lands. Ours: lx_sleep_ms waits on WIFI1's iceirq (wf1, needs icewifi_irq=1 live in set 2)
 * and returns early on an MSI or an en0 kick; the caller rechecks its condition or deadline, exactly as after a blind
 * sleep it rechecks and sleeps again. No object change: sleep_ms is this file's callback. Off, refused, storm-masked
 * or given back (the run's end): IOSleep, as before. Counted in the icewifi_irq minute line (runtime sleeps).
 */
static uint32_t ice_msisl = 0xffffffffu;
int hakios_iceland_wifi_msisl(void);

int
hakios_iceland_wifi_msisl(void)
{
	if (ice_msisl == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_msisl", &v, sizeof(v));   /* default 0 here; built in =1 */
		ice_msisl = v != 0;
		printf("icepcie: ath12k: icewifi_msisl=%u: %s\n", ice_msisl,
		    ice_msisl ? "the runtime's sleeps end on the MSI (needs icewifi_irq=1 live)" : "as before: the runtime's sleeps are IOSleep");
	}
	return (int)ice_msisl;
}

/* ICE_SPIN_GUARD_BEGIN (the decision alone, no kernel call: runs/wifirace/scripts/t-spin-guard.c compiles these lines) */
static struct {
	uint32_t frames, taken;         /* the progress marks at the last step that moved something */
	uint32_t run, need;             /* "busy" steps in a row with no progress; how many make a hit */
	uint64_t since;                 /* ms, the first of them */
	uint32_t hits;
} ice_sg = { .need = ICE_SPIN_STEPS };

/* one step said "busy": true = nothing has moved for long enough, wait */
static bool
ice_spin_step(uint32_t frames, uint32_t taken, uint64_t now_ms)
{
	if (frames != ice_sg.frames || taken != ice_sg.taken) {
		ice_sg.frames = frames;
		ice_sg.taken = taken;
		ice_sg.run = 0;
		ice_sg.need = ICE_SPIN_STEPS;
		return false;
	}
	if (ice_sg.run++ == 0) {
		ice_sg.since = now_ms;
	}
	if (ice_sg.run < ice_sg.need || (ice_sg.need == ICE_SPIN_STEPS && now_ms - ice_sg.since < ICE_SPIN_MS)) {
		return false;
	}
	ice_sg.run = 0;
	ice_sg.need = ICE_SPIN_AGAIN;   /* still nothing moving after the wait: again after a few steps */
	ice_sg.hits++;
	return true;
}
/* ICE_SPIN_GUARD_END */

#if defined(XNU_TARGET_OS_OSX)
/* macOS (bsd/dev/hakios_iceland_pcie.c): the bring-up before the driver, and the run's end, which stops the loop */
extern bool hakios_iceland_pcie_up(void);
extern int hakios_iceland_pcie_stopping(void);
extern void hakios_iceland_pcie_driver_done(void);
#else
/* 46cn4g: the driver stops 15 s before the loader's return (loader_return_after, default 300): K2 runs get a longer window */
static uint64_t
om_stop_ms(void)
{
	static uint64_t ms;

	if (ms == 0) {
		uint32_t lra = 300;

		(void)PE_parse_boot_argn("loader_return_after", &lra, sizeof(lra));
		ms = (lra > 60 ? lra - 15 : 285) * 1000ull;
		printf("icepcie: ath12k: 46cn4g the driver stops at %llu s (loader_return_after %u)\n", ms / 1000, lra);
	}
	return ms;
}
#endif

#if defined(XNU_TARGET_OS_OSX)
#define ICE_OMNI_DEFAULT 0x1ebu /* macOS: no WMI trace (B): its lines and hex dumps would fill the one kernel log */
#else
#define ICE_OMNI_DEFAULT 0x1efu
#endif
static uint32_t ice_omni = 0xffffffffu, ice_poll = 0xffffffffu;
int hakios_iceland_omni(int bit);
unsigned int hakios_iceland_poll_ms(void);
extern unsigned long long nw_wifi_om_ready_us __attribute__((weak));
extern unsigned int nw_wifi_om_ext[16] __attribute__((weak));
extern unsigned int nw_wifi_om_ext_poll[16] __attribute__((weak));
extern unsigned int nw_wifi_om_ext_work[16] __attribute__((weak));
extern unsigned int nw_wifi_om_ce_svc[16] __attribute__((weak));
extern unsigned int nw_wifi_om_ce_rx[16] __attribute__((weak));
extern unsigned int nw_wifi_om_ce_tx[16] __attribute__((weak));
extern unsigned int nw_wifi_om_irq_num[64] __attribute__((weak));
extern unsigned int nw_wifi_om_irq_calls[64] __attribute__((weak));
extern unsigned char nw_wifi_om_irq_dp[64] __attribute__((weak));
extern unsigned int nw_wifi_om_step_hist[6] __attribute__((weak));
extern unsigned long long nw_wifi_om_step_max __attribute__((weak));
extern unsigned int nw_wifi_om_cmds __attribute__((weak));
extern unsigned int nw_wifi_om_evts __attribute__((weak));
extern unsigned int nw_wifi_om_quiet __attribute__((weak));

int
hakios_iceland_omni(int bit)
{
	if (ice_omni == 0xffffffffu) {
		uint32_t m = ICE_OMNI_DEFAULT;

		(void)PE_parse_boot_argn("dadawifi_omni", &m, sizeof(m));
		ice_omni = m & 0x17ffu; /* 46cn4b: G6 0x200, G7 0x400, G9 0x1000 built; G8 0x800 / G10 0x2000 not (ignored) */
		printf("icepcie: ath12k: 46cn4a dadawifi_omni %#x (asked %#x): A1 ext-irq counted %u, A2 log limiter %u, B wmi trace %u, "
		    "C dp poll split %u, E retry %u, G1 rddm %u, G2 code store + arena map %u, G4 no all-ones write-back %u, G5 mrrs "
		    "512 %u; 46cn4b G6 lmx %u, G7 x1 %u, G9 L3K_E1 %u; G8 / G10 not built\n", ice_omni, m, ice_omni & 1,
		    (ice_omni >> 1) & 1, (ice_omni >> 2) & 1, (ice_omni >> 3) & 1, (ice_omni >> 4) & 1, (ice_omni >> 5) & 1,
		    (ice_omni >> 6) & 1, (ice_omni >> 7) & 1, (ice_omni >> 8) & 1, (ice_omni >> 9) & 1, (ice_omni >> 10) & 1,
		    (ice_omni >> 12) & 1);
	}
	return (ice_omni & (uint32_t)bit) != 0;
}

#if defined(XNU_TARGET_OS_OSX)
static bool wifi1_live(void);           /* WIFI1 (below): icewifi_irq=1's interrupt is live */
#endif

unsigned int
hakios_iceland_poll_ms(void)
{
	if (ice_poll == 0xffffffffu) {
		uint32_t p = 5;

		(void)PE_parse_boot_argn("dadawifi_poll", &p, sizeof(p));
		ice_poll = hakios_iceland_omni(8) ? (p > 100 ? 100 : p) : 0;
		printf("icepcie: ath12k: 46cn4a DP ext groups polled every %u ms (0 = every round); CE / MHI every round\n", ice_poll);
	}
#if defined(XNU_TARGET_OS_OSX)
	/*
	 * WIFI1: while the pump sleeps on the iMSI, every round it makes follows a wake (an MSI, en0's kick, the backstop) or
	 * work, so the DP groups (the RX rings' vectors) are offered a look every round, as the CE / MHI ones are: an RX MSI
	 * must not wake a round that skips the RX handlers. Back to dadawifi_poll once the interrupt falls back to polling.
	 */
	if (wifi1_live()) {
		return 0;
	}
#endif
	return ice_poll;
}

/* ---- the station interface of nw_abi.h, re-declared (kit 46cn3a, W2) ---- */
struct nw_bss_info {
	uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32];
	uint32_t freq_mhz; int8_t signal_dbm; uint16_t caps, beacon_int; uint32_t age_ms;
	uint16_t ie_len; uint8_t ie[1536];
};
struct nw_wifi_status {
	uint32_t state; int32_t result; uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32]; uint32_t freq_mhz; int8_t signal_dbm;
	uint8_t mac[6]; uint32_t channels;
};
struct nw_wifi_events {
	void (*NW_FP scan_done)(void);
	void (*NW_FP connect_done)(int result);
	void (*NW_FP link_lost)(int reason);
	void (*NW_FP rx)(const uint8_t *eth, size_t len);
};
extern void nw_wifi_set_events(const struct nw_wifi_events *ev) __attribute__((weak));
extern int nw_wifi_scan(const uint8_t *ssid, size_t len) __attribute__((weak));
extern int nw_wifi_bss_count(void) __attribute__((weak));
extern int nw_wifi_bss_get(int i, struct nw_bss_info *out) __attribute__((weak));
extern int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid, const char *pass, size_t plen) __attribute__((weak));
extern int nw_wifi_tx(const uint8_t *eth, size_t len) __attribute__((weak));
extern void nw_wifi_status_get(struct nw_wifi_status *st) __attribute__((weak));
extern void nw_wifi_tx_reasons(char *text, int size) __attribute__((weak));
extern const uint8_t *redwood_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);
#if defined(XNU_TARGET_OS_OSX)
extern const uint8_t *hakios_iceland_wifi_blob(const char *name, uint64_t *size);
#endif
/* K2 (hakios_iceland_wlan.c: hakios_iceland_wlan_owns(), boot-arg icewifi_ios bit 0): when the iOS userland owns the
 * station, K1's test join and DHCP stay off (the runtime has one station event slot). Read here from the boot arg until
 * K2 lands (a weak reference does not link in the kernel); K2 can replace this with its own function. */
static int
w2_ios_owns(void)
{
	static int owns = -1;

	if (owns < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_ios", &v, sizeof(v));
		owns = (v & 1) != 0 && hakios_iceland_wlan_owns();     /* K2 compiled in: its own answer */
	}
	return owns;
}

/*
 * ---- kit K1 (46cn3a, 6 Nov 2026): the Peach-parity switches, one boot arg ----
 * dadawifi_peach=MASK, default 0x3f (all on). The driver object (tools/mk-ath12k.sh 42-52, tools/ath12k-peach.py) asks
 * for one bit at a time:
 *   0x01 W1.1 HOST_CAP as Peach (DDR range TLV 0x1F = this arena; no MLO / on-demand / cstate / mem_cfg_mode)
 *   0x02 W1.2 WMI connected before HTT
 *   0x04 W1.3 shadow registers off + Peach's target CE table and service map (CE2/CE3 3520 B)
 *   0x08 W1.4 CE0/CE3 bounce buffers in the arena + the out-of-arena guard
 *   0x10 W1.5 cold-boot calibration (despite dadawifi_nocbc=1) + the MAC over QMI before WLAN_CFG
 *   0x20 W2   join the private test network, DHCP, ARP, ping (this file)
 */
#if defined(XNU_TARGET_OS_OSX)
#define ICE_PEACH_DEFAULT 0x08u /* macOS: the set of the last run that reached the scan (runs/p4-1: 40) without W2 */
#else
#define ICE_PEACH_DEFAULT 0x3fu
#endif
static uint32_t ice_peach = 0xffffffffu;

int hakios_iceland_peach(int bit);
unsigned long long hakios_iceland_us(void);
void hakios_iceland_ddr(unsigned long long *start, unsigned long long *size);

int
hakios_iceland_peach(int bit)
{
	if (ice_peach == 0xffffffffu) {
		uint32_t m = ICE_PEACH_DEFAULT;

		(void)PE_parse_boot_argn("dadawifi_peach", &m, sizeof(m));
#if defined(XNU_TARGET_OS_OSX)
		{
			uint32_t join = 0;      /* macOS: W2 (bit 0x20: join, DHCP, ARP, ping) is its own boot-arg, default off */

			if (PE_parse_boot_argn("icewifi_join", &join, sizeof(join)) && join == 1) {
				m |= 0x20u;
			}
			if (hakios_iceland_net_mode() == 1) {
				m |= 0x20u;     /* w3-net: icewifi_net=1 needs the join; the frames then go to en0 (w2_net) */
			}
		}
#endif
		ice_peach = m & 0xffu;
		printf("icepcie: ath12k: 46cn3a dadawifi_peach mask %#x: W1.1 hostcap %u, W1.2 wmi-first %u, W1.3 shadow-off+ce-table %u, "
		    "W1.4 bounce+guard %u, W1.5 cbc+mac %u, W2 station %u\n", ice_peach, ice_peach & 1, (ice_peach >> 1) & 1,
		    (ice_peach >> 2) & 1, (ice_peach >> 3) & 1, (ice_peach >> 4) & 1, (ice_peach >> 5) & 1);
	}
	return (ice_peach & (uint32_t)bit) != 0;
}

unsigned long long
hakios_iceland_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000ull;
}

/*
 * The HOST_CAP DDR range (W1.1) and the W1.4 guard: the loader's whole low-DMA window (lowdma= / lowdma_mb=, the same
 * boot args harvest.c's arenas are carved from; else 0xf4800000 + 128 MB, ending at the framebuffer 0xfc800000), as
 * Peach declares one window covering all its DMA. 46cn3h declared only the 52 MB arena: the firmware accepted HOST_CAP
 * and faulted 152 ms after RESPOND_MEM; the arena alone leaves out the MSI sink (0xf4cf0000), the BHIe arena
 * (0xf5000000) and the RDDM arena (0xf9400000+), all of which the chip is told about. (46cn3i)
 */
void
hakios_iceland_ddr(unsigned long long *start, unsigned long long *size)
{
	static uint64_t lo, n;

	if (n == 0) {
		uint64_t low = 0, mb = 0;
		const char *from = "lowdma= / lowdma_mb=";

		if (!PE_parse_boot_argn("lowdma", &low, sizeof(low)) || !PE_parse_boot_argn("lowdma_mb", &mb, sizeof(mb)) ||
		    low == 0 || mb < 64 || low + (mb << 20) > 0x100000000ULL) {
			low = 0xf4800000ull;
			mb = 128;
			from = "fallback constants";
		}
		lo = low;
		n = mb << 20;
		printf("icepcie: ath12k: 46cn3i DDR range (HOST_CAP 0x1F, W1.4 guard): %#llx + %#llx (%llu MB, %s); arena %#llx + %#x\n",
		    lo, n, n >> 20, from, iceland_ath12k_dma_pa, iceland_ath12k_dma_size);
	}
	*start = lo;
	*size = n;
}

/*
 * 46cn3j..m (scan231): what W1.1's HOST_CAP carries, so one kernel separates the causes. 46cn3h / 46cn3i (W1.1 on,
 * range = arena / low-DMA window) faulted 152 ms after RESPOND_MEM, where the first-boot calibration starts; with W1.1
 * off (46cn3g) the calibration passed.
 *   dadawifi_ddr=N (default 2): the DDR range TLV 0x1F: 0 none, 1 the 52 MB arena, 2 the low-DMA window (as scan230),
 *                               3 0 + 4 GB, 4 0xf0000000 + 256 MB
 *   dadawifi_hc=MASK (default 0): W1.1 fields back to Linux's: 1 MLO fields, 2 on-demand, 4 nm_modem/cstate,
 *                                 8 mem_cfg_mode, 16 M3 cache
 * Returns the hc mask; *size 0 = no 0x1F TLV. The W1.4 guard keeps the low-DMA window (hakios_iceland_ddr).
 */
unsigned int hakios_iceland_hostcap(unsigned long long *start, unsigned long long *size);

unsigned int
hakios_iceland_hostcap(unsigned long long *start, unsigned long long *size)
{
	static uint32_t ddr = 0xffffffffu, hc;
	static unsigned long long s, n;

	if (ddr == 0xffffffffu) {
		uint32_t d = 2;

		(void)PE_parse_boot_argn("dadawifi_ddr", &d, sizeof(d));
		(void)PE_parse_boot_argn("dadawifi_hc", &hc, sizeof(hc));
		hc &= 0x1f;
		ddr = d;
		switch (d) {
		case 0:
			s = 0; n = 0;
			break;
		case 1:
			s = iceland_ath12k_dma_pa; n = iceland_ath12k_dma_size;
			break;
		case 3:
			s = 0; n = 0x100000000ull;
			break;
		case 4:
			s = 0xf0000000ull; n = 0x10000000ull;
			break;
		default:
			ddr = 2;
			hakios_iceland_ddr(&s, &n);
			break;
		}
		printf("icepcie: ath12k: 46cn3j HOST_CAP: dadawifi_ddr %u (0x1F %s %#llx + %#llx), dadawifi_hc %#x (as Linux: mlo %u, "
		    "on-demand %u, nm_modem %u, mem_cfg_mode %u, m3 cache %u)\n", ddr, n ? "range" : "NOT SENT", s, n, hc, hc & 1,
		    (hc >> 1) & 1, (hc >> 2) & 1, (hc >> 3) & 1, (hc >> 4) & 1);
	}
	*start = s;
	*size = n;
	return hc;
}

/* ---- the DMA heap: a first-fit free-list over the exported arena. dma_free returns blocks, so the ath12k
 * calibration power-down/up (which frees the image + QMI segments and re-allocates them) does not run the 32 MB
 * arena out the way the bump-only first version did ("MHI did not load image over BHI, ret: -12"). ---- */
#define LX_DMA_FREE_MAX 2048       /* 46cn4e: 128-byte blocks fragment more than 4 KB pages */
static uint32_t lx_dma_used;
static uint64_t om_dma_out_first;      /* 46cn4e: the first DMA out (ms) */

/* 46cn4f: the alignment (and length step) of blocks under 64 KB; default 4096 as Linux's coherent allocations */
static uint32_t
om_small_align(void)
{
	static uint32_t a;

	if (a == 0) {
		uint32_t v = 4096;

		(void)PE_parse_boot_argn("dadawifi_small_align", &v, sizeof(v));
		if (v < 128 || v > 4096 || (v & (v - 1))) {
			v = 4096;
		}
		a = v;
		printf("icepcie: ath12k: 46cn4f DMA blocks under 64 KB aligned to %u B (dadawifi_small_align; 4096 = Linux "
		    "coherent pages)\n", a);
	}
	return a;
}
static uint32_t om_dma_lost;
static struct {
	uint32_t off, len;
} lx_freelist[LX_DMA_FREE_MAX];
static int lx_dma_free_n;

/*
 * WIFI9 W3 (8 Dec 2026), boot-arg icewifi_dmacache (built in =1; icewifi_dmacache=0 = as before): a last-in first-out
 * cache of freed small blocks in front of the first-fit free list. The data path frees and asks for the same few sizes
 * all the time (a receive buffer = one 4096 B block: 3445 of the 3572 live blocks of run i76g's 10 s DMA lines); a
 * freed block of 1..4 alignment units goes on its size's stack (at most 256 each) and the next request of that size
 * takes it back at once, instead of a walk of the free list and its merges. The cache is emptied into the free list
 * before a request would fail ("DMA out"), and the request tried again once. The stacks are heap (8 KB at the driver's
 * start; __DATA has no room). Sheng has none (d789c90 in its tree grows its arena's block table); the method is
 * Ath12kWifi a42666a's per-size pool (nw_net.c; no SPDX there: the idea only, written here for our first-fit arena).
 */
#define OM_DC_CLASSES   4u
#define OM_DC_DEPTH     256u
static uint32_t *om_dc;                 /* [class][OM_DC_DEPTH] offsets; NULL = off */
static uint32_t om_dc_n[OM_DC_CLASSES];
static uint32_t om_dc_on = 0xffffffffu;
static uint32_t om_dc_hits, om_dc_misses, om_dc_kept, om_dc_flushes;
static bool om_dc_flushing;
static void lx_dma_free0(size_t n, void *p, uint64_t bus);

static int
om_dc_word(void)
{
	if (om_dc_on == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_dmacache", &v, sizeof(v));   /* default 0 here; built in =1 */
		om_dc_on = v != 0;
		printf("icepcie: ath12k: icewifi_dmacache=%u: %s\n", om_dc_on, om_dc_on ?
		    "freed DMA blocks of 1..4 alignment units are kept on a stack per size (256 each) and taken back first" :
		    "as before: every DMA request walks the free list");
	}
	return (int)om_dc_on;
}

/* the cache into the free list (before a request fails); 1 = something was given back */
static int
om_dc_flush(void)
{
	uint32_t given = 0;

	if (om_dc == NULL) {
		return 0;
	}
	om_dc_flushing = true;
	for (uint32_t c = 0; c < OM_DC_CLASSES; c++) {
		while (om_dc_n[c] != 0) {
			uint32_t off = om_dc[c * OM_DC_DEPTH + --om_dc_n[c]];

			lx_dma_free0((size_t)(c + 1) * om_small_align(), (void *)(iceland_ath12k_dma_va + off), iceland_ath12k_dma_pa + off);
			given++;
		}
	}
	om_dc_flushing = false;
	if (given != 0) {
		om_dc_flushes++;
		printf("icepcie: ath12k: icewifi_dmacache: %u cached blocks given back to the free list before a request would fail "
		    "(%u times)\n", given, om_dc_flushes);
	}
	return given != 0;
}

/*
 * FIX43 icewifi_rxfill bit 2 (the send limit in the driver object's send_queued): the arena's free blocks of the small
 * alignment (4096 B by default; one transmit frame or receive buffer each): the part never handed out, the free list
 * and the icewifi_dmacache stacks. Called from the driver loop, the thread that allocates, once per send_queued call.
 */
unsigned int hakios_iceland_wifi_dma_free_blocks(void);

unsigned int
hakios_iceland_wifi_dma_free_blocks(void)
{
	uint64_t freeb = 0;

	if (iceland_ath12k_dma_va == 0) {
		return 0;
	}
	if (lx_dma_used < iceland_ath12k_dma_size) {
		freeb = iceland_ath12k_dma_size - lx_dma_used;
	}
	for (int i = 0; i < lx_dma_free_n; i++) {
		freeb += lx_freelist[i].len;
	}
	if (om_dc != NULL) {
		for (uint32_t c = 0; c < OM_DC_CLASSES; c++) {
			freeb += (uint64_t)om_dc_n[c] * (c + 1) * om_small_align();
		}
	}
	return (unsigned int)(freeb / om_small_align());
}

static void *
lx_dma_alloc0(size_t n, uint64_t *bus)
{
	uint32_t a = 0x1000, off, len;
	int i;
	static uint32_t align_mode = 0xffffffffu;

	/*
	 * 46cn3n: dadawifi_align=1 (default) aligns every block to its size rounded up to a power of two, with no cap, as
	 * Linux's dma_alloc_coherent does (Fedora's capture: the 7405568 B segment at 0xfa000000, the 4145152 B one at
	 * 0xf9c00000) and as Peach does (the Q6 maps host memory with large pages). dadawifi_align=0: the old 2 MB cap.
	 */
	if (align_mode == 0xffffffffu) {
		align_mode = 1;
		(void)PE_parse_boot_argn("dadawifi_align", &align_mode, sizeof(align_mode));
		printf("icepcie: ath12k: 46cn3n DMA alignment: %s (dadawifi_align=%u)\n",
		    align_mode ? "size rounded up to a power of two, no cap (as Linux)" : "capped at 2 MB", align_mode);
	}
	if (n < 0x10000) {
		/* 46cn4f: small blocks page aligned by default (46cn4e's 128 B broke the DP SPT pages) */
		a = om_small_align();
		len = (uint32_t)((n + a - 1) & ~(size_t)(a - 1));
	} else {
		while (a < n && (align_mode || a < (2u << 20)) && a < (1u << 30)) {
			a <<= 1;
		}
		len = (uint32_t)((n + 0xfffu) & ~0xfffu);
	}
	if (iceland_ath12k_dma_va == 0 || n == 0) {
		return NULL;
	}
	if (om_dc != NULL && n < 0x10000) {
		uint32_t c = len / a - 1;       /* icewifi_dmacache: the size's stack first */

		if (c < OM_DC_CLASSES && om_dc_n[c] != 0) {
			off = om_dc[c * OM_DC_DEPTH + --om_dc_n[c]];
			om_dc_hits++;
			bzero((void *)(iceland_ath12k_dma_va + off), n);
			if (bus != NULL) {
				*bus = iceland_ath12k_dma_pa + off;
			}
			return (void *)(iceland_ath12k_dma_va + off);
		}
		om_dc_misses++;
	}
	for (i = 0; i < lx_dma_free_n; i++) {
		uint32_t foff = (lx_freelist[i].off + a - 1) & ~(a - 1);
		uint32_t fend = lx_freelist[i].off + lx_freelist[i].len;

		if (foff + len > fend) {
			continue;
		}
		off = foff;
		if (foff + len == fend) {
			lx_freelist[i] = lx_freelist[--lx_dma_free_n];
		} else if (foff == lx_freelist[i].off) {
			lx_freelist[i].off += len;
			lx_freelist[i].len -= len;
		} else {
			lx_freelist[i].len = foff - lx_freelist[i].off;
			if (lx_dma_free_n < LX_DMA_FREE_MAX) {
				lx_freelist[lx_dma_free_n].off = foff + len;
				lx_freelist[lx_dma_free_n].len = fend - (foff + len);
				lx_dma_free_n++;
			}
		}
		bzero((void *)(iceland_ath12k_dma_va + off), n);
		if (bus != NULL) {
			*bus = iceland_ath12k_dma_pa + off;
		}
		if (n >= (1u << 20)) {
			printf("icepcie: ath12k: 46cn3n DMA %zu B (align %#x) at %#llx from the free list\n", n, a,
			    iceland_ath12k_dma_pa + off);
		}
		return (void *)(iceland_ath12k_dma_va + off);
	}
	off = (lx_dma_used + a - 1) & ~(a - 1);
	if ((off > iceland_ath12k_dma_size || len > iceland_ath12k_dma_size - off) && om_dc_flush()) {
		return lx_dma_alloc0(n, bus);   /* icewifi_dmacache: once more with the cache emptied (it stays empty here) */
	}
	if (off > iceland_ath12k_dma_size || len > iceland_ath12k_dma_size - off) {
		uint32_t freeb = 0;
		for (i = 0; i < lx_dma_free_n; i++) {
			freeb += lx_freelist[i].len;
		}
		{
			/* 46cn4e: at most one line a second, with the count; the first one asks for the live map */
			static uint64_t last_ms;
			static uint32_t since;
			uint64_t t = lx_now_ms();

			since++;
			if (om_dma_out_first == 0) {
				om_dma_out_first = t ? t : 1;
			}
			if (t - last_ms >= 1000) {
				printf("icepcie: ath12k: DMA out: want %zu (align %#x), used %u of %u, free-list %d blocks / %u B (%u refusals "
				    "since the last line)\n", n, a, lx_dma_used, iceland_ath12k_dma_size, lx_dma_free_n, freeb, since);
				last_ms = t;
				since = 0;
			}
		}
		return NULL;
	}
	if (off > lx_dma_used && off <= iceland_ath12k_dma_size && lx_dma_free_n < LX_DMA_FREE_MAX) {
		/* 46cn3n: the alignment gap is not lost: smaller blocks take it from the free list */
		lx_freelist[lx_dma_free_n].off = lx_dma_used;
		lx_freelist[lx_dma_free_n].len = off - lx_dma_used;
		lx_dma_free_n++;
	}
	lx_dma_used = off + len;
	if (n >= (1u << 20)) {
		printf("icepcie: ath12k: 46cn3n DMA %zu B (align %#x) at %#llx; arena used %u of %u\n", n, a,
		    iceland_ath12k_dma_pa + off, lx_dma_used, iceland_ath12k_dma_size);
	}
	bzero((void *)(iceland_ath12k_dma_va + off), n);
	if (bus != NULL) {
		*bus = iceland_ath12k_dma_pa + off;
	}
	return (void *)(iceland_ath12k_dma_va + off);
}

static void
lx_dma_free0(size_t n, void *p, uint64_t bus)
{
	uint32_t off, len;
	int i, j;

	(void)bus;
	if (p == NULL || iceland_ath12k_dma_va == 0 || n == 0) {
		return;
	}
	off = (uint32_t)((vm_offset_t)p - iceland_ath12k_dma_va);
	len = (uint32_t)n;      /* 46cn4e: the exact block length, from the live table (lx_dma_free) */
	if (off >= iceland_ath12k_dma_size || off + len > iceland_ath12k_dma_size) {
		return;
	}
	if (om_dc != NULL && !om_dc_flushing && len < 0x10000) {
		uint32_t sa = om_small_align(), c = len / sa - 1;   /* icewifi_dmacache: kept for the next request of its size */

		if (len % sa == 0 && c < OM_DC_CLASSES && om_dc_n[c] < OM_DC_DEPTH) {
			om_dc[c * OM_DC_DEPTH + om_dc_n[c]++] = off;
			om_dc_kept++;
			return;
		}
	}
	for (i = 0; i < lx_dma_free_n; i++) {
		if (lx_freelist[i].off + lx_freelist[i].len == off) {  /* merge with the block before */
			lx_freelist[i].len += len;
			for (j = 0; j < lx_dma_free_n; j++) {
				if (j != i && lx_freelist[j].off == lx_freelist[i].off + lx_freelist[i].len) {
					lx_freelist[i].len += lx_freelist[j].len;  /* and the block after */
					lx_freelist[j] = lx_freelist[--lx_dma_free_n];
					break;
				}
			}
			return;
		}
		if (off + len == lx_freelist[i].off) {  /* merge with the block after */
			lx_freelist[i].off = off;
			lx_freelist[i].len += len;
			return;
		}
	}
	if (lx_dma_free_n < LX_DMA_FREE_MAX) {
		lx_freelist[lx_dma_free_n].off = off;
		lx_freelist[lx_dma_free_n].len = len;
		lx_dma_free_n++;
	} else {
		om_dma_lost += len;     /* 46cn4e: a full free list loses the block (counted) */
	}
}

/*
 * 46cn4a G2 / 46cn4e: the live blocks in an open-addressed table (offset -> exact length, caller tag). THE LEAK (46cn4a:
 * "DMA out" from 162 s): the runtime frees skb data and QRTR buffers with a size of 0 (nw_net.c kfree_skb, lx_dma_kfree,
 * nw_qrtr_mhi.c) and lx_dma_free0 returned early on n == 0, so every received frame's buffer stayed allocated. The size
 * now comes from this table.
 */
#define OM_H 32768u
#if defined(XNU_TARGET_OS_OSX)
/* (macOS: the collection's __DATA has no room; allocated when the driver starts, iceland_ath12k_driver()) */
static struct om_ent { uint32_t key, len; uint16_t tag; } *om_h;
#else
static struct { uint32_t key, len; uint16_t tag; } om_h[OM_H];        /* key = offset + 1; 0 = empty */
#endif
static uint32_t om_live_n, om_untracked, om_free_unknown, om_allocs, om_frees;
static uintptr_t om_tag_pc[16];
static uint32_t om_tag_allocs[16];

static uint32_t
om_hix(uint32_t off)
{
	return ((off >> 7) * 2654435761u) >> 17;
}

static void
om_put(uint32_t off, uint32_t len, uint16_t tag)
{
	uint32_t i = om_hix(off);

#if defined(XNU_TARGET_OS_OSX)
	if (om_h == NULL) {
		om_untracked++;
		return;
	}
#endif

	if (om_live_n >= OM_H - OM_H / 8) {
		om_untracked++;
		return;
	}
	while (om_h[i].key) {
		i = (i + 1) & (OM_H - 1);
	}
	om_h[i].key = off + 1;
	om_h[i].len = len;
	om_h[i].tag = tag;
	om_live_n++;
}

static bool
om_take(uint32_t off, uint32_t *len)
{
	uint32_t i = om_hix(off), j, k;

#if defined(XNU_TARGET_OS_OSX)
	if (om_h == NULL) {
		return false;
	}
#endif

	while (om_h[i].key) {
		if (om_h[i].key == off + 1) {
			*len = om_h[i].len;
			om_h[i].key = 0;
			om_live_n--;
			/* backward-shift deletion (linear probing) */
			for (j = (i + 1) & (OM_H - 1); om_h[j].key; j = (j + 1) & (OM_H - 1)) {
				k = om_hix(om_h[j].key - 1);
				if ((j > i && (k <= i || k > j)) || (j < i && (k <= i && k > j))) {
					om_h[i] = om_h[j];
					om_h[j].key = 0;
					i = j;
				}
			}
			return true;
		}
		i = (i + 1) & (OM_H - 1);
	}
	return false;
}

static uint16_t
om_tag(uintptr_t pc)
{
	for (uint16_t t = 0; t < 15; t++) {
		if (om_tag_pc[t] == pc || om_tag_pc[t] == 0) {
			om_tag_pc[t] = pc;
			om_tag_allocs[t]++;
			return t;
		}
	}
	om_tag_allocs[15]++;
	return 15;
}

static void *
lx_dma_alloc(size_t n, uint64_t *bus)
{
	void *p = lx_dma_alloc0(n, bus);

	if (p != NULL) {
		uint32_t sa = om_small_align();
		uint32_t len = n < 0x10000 ? (uint32_t)((n + sa - 1) & ~(size_t)(sa - 1)) : (uint32_t)((n + 0xfffu) & ~0xfffu);

		om_put((uint32_t)((vm_offset_t)p - iceland_ath12k_dma_va), len, om_tag((uintptr_t)__builtin_return_address(0)));
		om_allocs++;
	}
	return p;
}

static void
lx_dma_free(size_t n, void *p, uint64_t bus)
{
	uint32_t len = 0;

	if (p == NULL || iceland_ath12k_dma_va == 0) {
		return;
	}
	if (!om_take((uint32_t)((vm_offset_t)p - iceland_ath12k_dma_va), &len)) {
		om_free_unknown++;      /* not a block of ours (or untracked): left alone */
		return;
	}
	(void)n;
	om_frees++;
	lx_dma_free0(len, p, bus);
}

/* the live blocks sorted and merged (adjacent runs), at most 80 lines + the overlap check */
#if defined(XNU_TARGET_OS_OSX)
static struct om_srt { uint32_t off, len; } *om_sorted;
#else
static struct { uint32_t off, len; } om_sorted[OM_H];
#endif

static void
om_arena_map_why(const char *why)
{
	uint32_t n = 0, runs = 0, overlaps = 0, shown = 0;
	uint64_t total = 0;

#if defined(XNU_TARGET_OS_OSX)
	if (om_h == NULL || om_sorted == NULL) {
		return;
	}
#endif
	for (uint32_t i = 0; i < OM_H; i++) {
		if (om_h[i].key) {
			om_sorted[n].off = om_h[i].key - 1;
			om_sorted[n].len = om_h[i].len;
			n++;
		}
	}
	for (uint32_t gap = n / 2; gap > 0; gap /= 2) {       /* shell sort by offset */
		for (uint32_t i = gap; i < n; i++) {
			uint32_t o = om_sorted[i].off, l = om_sorted[i].len, j = i;

			for (; j >= gap && om_sorted[j - gap].off > o; j -= gap) {
				om_sorted[j] = om_sorted[j - gap];
			}
			om_sorted[j].off = o;
			om_sorted[j].len = l;
		}
	}
	for (uint32_t i = 0; i < n;) {
		uint32_t o = om_sorted[i].off, e = o + om_sorted[i].len, cnt = 1;

		for (i++; i < n && om_sorted[i].off <= e; i++) {
			if (om_sorted[i].off < e) {
				overlaps++;
			}
			if (om_sorted[i].off + om_sorted[i].len > e) {
				e = om_sorted[i].off + om_sorted[i].len;
			}
			cnt++;
		}
		total += e - o;
		runs++;
		if (shown < 80) {
			printf("icepcie: ath12k: 46cn4e DMA map (%s): %#llx + %#x (%u blocks)\n", why, iceland_ath12k_dma_pa + o, e - o, cnt);
			shown++;
		}
	}
	printf("icepcie: ath12k: 46cn4e DMA map (%s): %u live blocks in %u runs (%u shown), %llu B, %u OVERLAPS; high-water %u of "
	    "%u B; free list %d blocks; lost %u B; untracked %u, unknown frees %u\n", why, n, runs, shown, total, overlaps,
	    lx_dma_used, iceland_ath12k_dma_size, lx_dma_free_n, om_dma_lost, om_untracked, om_free_unknown);
}

static void
om_arena_map(void)
{
	om_arena_map_why("after WMI READY");
}

/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x04 = the Wi-Fi statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_WIFI   0x04u
/* asked by the driver object (hakios tools/ath12k-quiet.py): 1 = no heartbeat statistics lines, no firmware statistics request */
int hakios_iceland_wifi_quiet(void);
int
hakios_iceland_wifi_quiet(void)
{
	return hakios_icequiet(ICEQUIET_WIFI) != 0;
}

/* every 10 s: live blocks by size class and by caller, allocs / frees since the last line */
static void
om_dma_stats(void)
{
	static uint32_t la, lf, ltag[16];
	uint32_t cls[4] = { 0 }, tl[16] = { 0 };
	uint64_t live = 0, freeb = 0;
	char b[400];
	int o;

	if (hakios_icequiet(ICEQUIET_WIFI)) {
		return;
	}
	for (uint32_t i = 0; i < OM_H; i++) {
		if (om_h[i].key) {
			uint32_t l = om_h[i].len;

			live += l;
			cls[l <= 4096 ? 0 : l <= 65536 ? 1 : l <= (1u << 20) ? 2 : 3]++;
			tl[om_h[i].tag]++;
		}
	}
	for (int i = 0; i < lx_dma_free_n; i++) {
		freeb += lx_freelist[i].len;
	}
	printf("icepcie: ath12k: 46cn4e 10s DMA: live %u blocks / %llu B (<=4K %u, <=64K %u, <=1M %u, >1M %u); high-water %u of %u; "
	    "free list %d / %llu B; allocs %u frees %u since the last line; lost %u B, untracked %u, unknown frees %u\n", om_live_n,
	    live, cls[0], cls[1], cls[2], cls[3], lx_dma_used, iceland_ath12k_dma_size, lx_dma_free_n, freeb, om_allocs - la,
	    om_frees - lf, om_dma_lost, om_untracked, om_free_unknown);
	la = om_allocs;
	lf = om_frees;
	if (om_dc != NULL) {
		printf("icepcie: ath12k: icewifi_dmacache: hits %u, misses %u, kept %u, held now %u / %u / %u / %u (1..4 units), "
		    "emptied %u times\n", om_dc_hits, om_dc_misses, om_dc_kept, om_dc_n[0], om_dc_n[1], om_dc_n[2], om_dc_n[3],
		    om_dc_flushes);
	}
	o = snprintf(b, sizeof(b), "live blocks by caller (pc - &nw_wifi_step, live / allocs since):");
	for (int t = 0; t < 16 && o < (int)sizeof(b) - 40; t++) {
		if (om_tag_pc[t] || (t == 15 && om_tag_allocs[15])) {
			o += snprintf(b + o, sizeof(b) - o, " %s%#lx %u/%u", t == 15 ? "other " : "",
			    t == 15 ? 0ul : (unsigned long)(om_tag_pc[t] - (uintptr_t)nw_wifi_step), tl[t], om_tag_allocs[t] - ltag[t]);
			ltag[t] = om_tag_allocs[t];
		}
	}
	printf("icepcie: ath12k: 46cn4e 10s DMA %s\n", b);
}

static uint64_t
lx_dma_map(void *p, size_t n __unused, int dir __unused)
{
	if ((vm_offset_t)p < iceland_ath12k_dma_va ||
	    (vm_offset_t)p >= iceland_ath12k_dma_va + iceland_ath12k_dma_size) {
		static uint32_t refused;

		if (refused++ < 8) {    /* 46cn3a W1.4: an address outside the arena is refused, and now said */
			printf("icepcie: ath12k: 46cn3a W1.4 dma_map refused %p (+%zu B): outside the DMA arena (%u so far)\n",
			    p, n, refused);
		}
		return 0;               /* only memory already in the window is reachable */
	}
	return iceland_ath12k_dma_pa + (uint64_t)((vm_offset_t)p - iceland_ath12k_dma_va);
}

static void
lx_dma_sync(uint64_t bus __unused, size_t n __unused, int dir __unused)
{
	__asm__ volatile ("dsb sy" ::: "memory");
}

/*
 * ---- 46cn3p (kernel scan233, 7 Nov 2026): dadawifi_pcie=MASK - Fedora's PCIe link settings, one bit each ----
 * 46cn3n: QMI HOST_CAP / WLAN_CFG / IND_REGISTER byte-identical to Fedora's, yet the firmware still faults (MHI SYS_ERR,
 * EE 3) ~55 ms after the first HTC CONNECT on CE0. Below QMI only the PCIe settings still differ from Fedora (lspci on
 * this tablet, wifi-k1/fedcap/wificap-20261106-230312): Fedora has on BOTH ends LnkCtl ASPM L0s+L1 + CommClk, DevCtl
 * MRRS 512 + the four error-reporting enables, DevCtl2 LTR, the L1SS enables with LTR_L1.2_THRESHOLD 156672 ns and
 * T_PwrOn 80 us, and runs x1 (the device narrowed the link itself). Default 0 = as before (nothing written).
 * Applied at link-up (in iceland_ath12k_driver before nw_wifi_start: Linux sets them at enumeration, before ath12k
 * probes), in Linux's enumeration order 4, 2, 1, 16, 32; bit 8 when the driver restores ASPM (ath12k_pci_start ->
 * ath12k_pci_aspm_restore = the driver's 2nd LnkCtl write, right before the HTC connects):
 *   0x01 Common Clock Configuration (LnkCtl bit 6), endpoint then root port (pcie_aspm_configure_common_clock), then a
 *        link retrain (root port LnkCtl bit 5; Link Training clear awaited up to 1 s before and after, DLLLA, LnkSta
 *        logged). Link not back -> the driver is NOT started.
 *   0x02 the endpoint's LTR max snoop / no-snoop latency = Fedora's (LTR cap +4 = 0x00000000), then DevCtl2 LTR
 *        Mechanism Enable (bit 10) root port, then endpoint (pci_configure_ltr); refused unless both DevCap2 say LTR.
 *   0x04 DevCtl as Fedora: MRRS 512 (bits 14:12 = 2) + CorrErr / NonFatal / Fatal / UnsupReq reporting (bits 3:0),
 *        root port then endpoint; MPS (bits 7:5) and every other bit as found.
 *   0x08 ASPM L0s + L1 (LnkCtl bits 1:0 = 3) at the driver's ASPM restore: the root port first, then the endpoint (the
 *        driver's own write with the two bits added) - Linux enables upstream first.
 *   0x10 L1 PM substates as Fedora: any enable set is cleared first (endpoint, root port); T_POWER_ON ctl2 0x41 (80 us)
 *        root port then endpoint; root port ctl1 CM restore 70 us + LTR_L1.2_THRESHOLD 0x4099 (156672 ns), endpoint
 *        ctl1 the threshold; then the four enables root port then endpoint (final rp 0x4099460f, ep 0x4099000f).
 *   0x20 LnkCtl Hardware Autonomous Width Disable (bit 9) cleared on both ends if set, and both LnkSta logged every 5 s
 *        for 60 s from link-up (does the link narrow to x1 as on Fedora?).
 *   0x40 (PWR EL-P2, 30 Nov) ASPM L1 ONLY, never L0s (LnkCtl bits 1:0 = 2), at the same point as 0x08 and instead of it:
 *        the root port first, then the driver's own endpoint write with L0s cleared and L1 set. Refused unless both
 *        LnkCap say L1 (bit 11). Then PARF_PM_CTRL (+0x20) bit 5 REQ_NOT_ENTR_L1: harvest.c's bring-up clears it at
 *        link-up (pcie_d2 step d); here it is read and cleared again only if set. Every 60 s a read-only line: PARF's L1 /
 *        L0s entry counters (+0xc0c / +0xc10) and the LTSSM (+0x1b0 bits 5:0; 0x14 = L1 idle), read on the root side so
 *        the endpoint is not woken. Facts: Linux pcie-qcom.c (cfg_1_9_0 no_l0s; PARF_PM_CTRL / REQ_NOT_ENTR_L1 cleared at
 *        init; PARF_DEBUG_CNT_PM_LINKST_IN_L1 0xc0c), elden f190ba8 (L1 only, root port first; GPL: facts only). Sheng:
 *        none (WifiProbe.cpp keeps ASPM off during the load).
 * Every write is logged with the value before and its read-back, and both ends' state before / after. No undo: the
 * loader's reset at ~300 s and Fedora's enumeration rewrite all of it.
 */
extern vm_offset_t ml_io_map_unmappable(vm_offset_t, vm_size_t, unsigned int);
#define ICE_RP_DBI_PA   0x40000000u     /* the root port's DBI = its config space (harvest.c's e2_dbi mapping) */
#define ICE_EP_ID       0x110e17cbu
#define ICE_L1SS_CTL2   0x00000041u     /* T_POWER_ON 80 us: scale 1 (10 us), value 8 */
#define ICE_L1SS_THR    0x40990000u     /* LTR_L1.2_THRESHOLD 156672 ns: scale 2 (1024 ns), value 153 */
#define ICE_L1SS_CM     70u             /* the root port's Common_Mode_Restore_Time, us */
#define ICE_LTR_FEDORA  0x00000000u     /* Fedora's endpoint LTR cap +4 (max snoop 0 ns, max no-snoop 0 ns) */
static uint32_t ice_pcie;
static vm_offset_t ice_rp;
static vm_offset_t ice_parf;            /* PWR EL-P2 (0x40): PARF's first page, mapped at link-up */
static uint32_t ice_xe, ice_xr, ice_l1e, ice_l1r, ice_ltre, ice_lnk_writes;

static inline uint32_t
ice_rd(vm_offset_t b, uint32_t o)
{
	return *(volatile uint32_t *)(b + o);
}

static void
ice_wr(vm_offset_t b, const char *who, const char *what, uint32_t o, uint32_t v)
{
	uint32_t was = ice_rd(b, o);

	*(volatile uint32_t *)(b + o) = v;
	__asm__ volatile ("dsb sy" ::: "memory");
	printf("icepcie: ath12k: 46cn3p pcie write %s %s +%#x: %08x -> %08x, read back %08x\n", who, what, o, was, v,
	    ice_rd(b, o));
}

/* standard capability (0 = none), bounded to the 256-byte header and aligned (device memory) */
static uint32_t
ice_cap(vm_offset_t b, uint32_t id)
{
	uint32_t p = ice_rd(b, 0x34) & 0xfc;

	for (int i = 0; p >= 0x40 && p <= 0xfc && i < 48; i++) {
		uint32_t h = ice_rd(b, p);

		if (h == 0xffffffffu) {
			return 0;
		}
		if ((h & 0xff) == id) {
			return p;
		}
		p = (h >> 8) & 0xfc;
	}
	return 0;
}

/* extended capability (0x100 on, below 0x1000) */
static uint32_t
ice_extcap(vm_offset_t b, uint32_t id)
{
	uint32_t x = 0x100;

	for (int i = 0; x >= 0x100 && x <= 0xffc && i < 64; i++) {
		uint32_t h = ice_rd(b, x);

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

static void
ice_pcie_end(const char *when, const char *who, vm_offset_t b, uint32_t x, uint32_t l1, uint32_t ltr)
{
	uint32_t l = x ? ice_rd(b, x + 0x10) : 0;

	printf("icepcie: ath12k: 46cn3p pcie %s %s: DevCtl/Sta %08x LnkCtl %04x (ASPM %u CCC %u HAWD %u) LnkSta %04x (speed %u "
	    "width x%u training %u DLLLA %u ABWMgmt %u) DevCtl2 %08x L1SS ctl1 %08x ctl2 %08x LTR %08x\n", when, who,
	    x ? ice_rd(b, x + 8) : 0, l & 0xffff, l & 3, (l >> 6) & 1, (l >> 9) & 1, l >> 16, (l >> 16) & 0xf, (l >> 20) & 0x3f,
	    (l >> 27) & 1, (l >> 29) & 1, (l >> 31) & 1, x ? ice_rd(b, x + 0x28) : 0, l1 ? ice_rd(b, l1 + 8) : 0,
	    l1 ? ice_rd(b, l1 + 0xc) : 0, ltr ? ice_rd(b, ltr + 4) : 0);
}

static void
ice_pcie_state(const char *when)
{
	ice_pcie_end(when, "endpoint", iceland_ath12k_conf, ice_xe, ice_l1e, ice_ltre);
	ice_pcie_end(when, "root port", ice_rp, ice_xr, ice_l1r, 0);
}

/* 0x20: both ends' link width every 5 s for 60 s (reads only; an all-ones endpoint = its config access dropped) */
static void
ice_pcie_watch(void)
{
	for (int i = 1; i <= 12; i++) {
		uint32_t r, e;

		IOSleep(5000);
		r = ice_rd(ice_rp, ice_xr + 0x10) >> 16;
		e = ice_rd(iceland_ath12k_conf, ice_xe + 0x10);
		printf("icepcie: ath12k: 46cn3p pcie width watch +%d s: root port LnkSta %04x (speed %u width x%u DLLLA %u ABWMgmt "
		    "%u) LTSSM %02x; endpoint LnkSta %04x (width x%u)%s\n", 5 * i, r, r & 0xf, (r >> 4) & 0x3f, (r >> 13) & 1,
		    (r >> 15) & 1, ice_rd(ice_rp, 0x728) & 0x3f, e >> 16, (e >> 20) & 0x3f,
		    e == 0xffffffffu ? " (endpoint config space all-ones)" : "");
	}
}

/* at link-up, before nw_wifi_start; false = the link did not come back from 0x01's retrain (driver not started) */
static bool
ice_pcie_linkup(void)
{
	vm_offset_t ep = iceland_ath12k_conf, rp;
	uint32_t a, b;
	int i;

#if defined(XNU_TARGET_OS_OSX)
	ice_pcie = 0x27;        /* macOS: the default is the last scan-reaching run's dadawifi_pcie=39 (runs/p4-1) */
#endif
	(void)PE_parse_boot_argn("dadawifi_pcie", &ice_pcie, sizeof(ice_pcie));
	ice_pcie &= 0x7fu;              /* PWR: 0x40 L1 only */
	if (ice_pcie == 0) {
		printf("icepcie: ath12k: 46cn3p dadawifi_pcie 0: PCIe link settings as before (nothing written)\n");
		return true;
	}
	rp = ice_rp = ml_io_map_unmappable(ICE_RP_DBI_PA, 0x2000, VM_WIMG_IO);
	if (ice_pcie & 0x40) {
		ice_parf = ml_io_map_unmappable(0x01c00000u, 0x1000, VM_WIMG_IO);   /* PWR EL-P2: DT parf, its first page */
	}
	ice_xe = ice_cap(ep, 0x10);
	ice_l1e = ice_extcap(ep, 0x1e);
	ice_ltre = ice_extcap(ep, 0x18);
	if (rp != 0) {
		ice_xr = ice_cap(rp, 0x10);
		ice_l1r = ice_extcap(rp, 0x1e);
	}
	printf("icepcie: ath12k: 46cn3p dadawifi_pcie %#x: 1 common clock + retrain %u, 2 LTR %u, 4 DevCtl %u, 8 ASPM at hif start "
	    "%u, 16 L1SS %u, 32 width %u; endpoint %08x express +%#x L1SS +%#x LTR +%#x; root port %08x class %08x express "
	    "+%#x L1SS +%#x\n", ice_pcie, ice_pcie & 1, (ice_pcie >> 1) & 1, (ice_pcie >> 2) & 1, (ice_pcie >> 3) & 1,
	    (ice_pcie >> 4) & 1, (ice_pcie >> 5) & 1, ice_rd(ep, 0), ice_xe, ice_l1e, ice_ltre, rp ? ice_rd(rp, 0) : 0,
	    rp ? ice_rd(rp, 8) : 0, ice_xr, ice_l1r);
	/*
	 * 46cn3t (scan234): the Qualcomm DWC root port's class reads 0xff00 under XNU (46cn3p: class ff000000) - Linux's
	 * qcom PCIe driver reprograms it to 0x0604 at init, we never do (and do not write it here): accept either
	 */
	if (rp == 0 || (ice_rd(rp, 0) & 0xffff) != 0x17cb ||
	    ((ice_rd(rp, 8) >> 16) != 0x0604 && (ice_rd(rp, 8) >> 16) != 0xff00) || ice_rd(ep, 0) != ICE_EP_ID ||
	    ice_xe == 0 || ice_xr == 0) {
		printf("icepcie: ath12k: 46cn3p pcie REFUSED: root port mapping / ids (class 0x0604 or 0xff00) / express "
		    "capabilities not as expected: nothing written\n");
		ice_pcie = 0;
		return true;
	}
	ice_pcie_state("before (link-up)");
	if (ice_pcie & 4) {
		a = ice_rd(rp, ice_xr + 8) & 0xffff;
		ice_wr(rp, "root port", "DevCtl (MRRS 512 + error reporting)", ice_xr + 8, (a & ~0x7000u) | 0x2000u | 0xfu);
		b = ice_rd(ep, ice_xe + 8) & 0xffff;
		ice_wr(ep, "endpoint", "DevCtl (MRRS 512 + error reporting)", ice_xe + 8, (b & ~0x7000u) | 0x2000u | 0xfu);
	}
	if (ice_pcie & 2) {
		if (!((ice_rd(ep, ice_xe + 0x24) >> 11) & 1) || !((ice_rd(rp, ice_xr + 0x24) >> 11) & 1)) {
			printf("icepcie: ath12k: 46cn3p pcie 0x02 REFUSED: DevCap2 LTR not supported on both (endpoint %08x root port "
			    "%08x)\n", ice_rd(ep, ice_xe + 0x24), ice_rd(rp, ice_xr + 0x24));
		} else {
			if (ice_ltre != 0) {
				ice_wr(ep, "endpoint", "LTR max snoop / no-snoop latency (Fedora's)", ice_ltre + 4, ICE_LTR_FEDORA);
			}
			ice_wr(rp, "root port", "DevCtl2 (LTR enable)", ice_xr + 0x28, (ice_rd(rp, ice_xr + 0x28) & 0xffff) | 1u << 10);
			ice_wr(ep, "endpoint", "DevCtl2 (LTR enable)", ice_xe + 0x28, (ice_rd(ep, ice_xe + 0x28) & 0xffff) | 1u << 10);
		}
	}
	if (ice_pcie & 1) {
		uint32_t st = 0;

		a = ice_rd(ep, ice_xe + 0x10) & 0xffff;
		b = ice_rd(rp, ice_xr + 0x10) & 0xffff;
		ice_wr(ep, "endpoint", "LnkCtl (Common Clock Configuration)", ice_xe + 0x10, a | 1u << 6);
		ice_wr(rp, "root port", "LnkCtl (Common Clock Configuration)", ice_xr + 0x10, b | 1u << 6);
		for (i = 0; i < 1000 && ((ice_rd(rp, ice_xr + 0x10) >> 27) & 1); i++) {
			IOSleep(1);
		}
		ice_wr(rp, "root port", "LnkCtl (Retrain Link)", ice_xr + 0x10, b | 1u << 6 | 1u << 5);
		for (i = 0; i < 1000; i++) {
			IOSleep(1);
			st = ice_rd(rp, ice_xr + 0x10) >> 16;
			if (!((st >> 11) & 1) && ((st >> 13) & 1)) {
				break;
			}
		}
		printf("icepcie: ath12k: 46cn3p pcie retrain: root port LnkSta %04x after ~%d ms (speed %u, width x%u, training %u, "
		    "DLLLA %u); endpoint id %08x\n", st, i, st & 0xf, (st >> 4) & 0x3f, (st >> 11) & 1, (st >> 13) & 1,
		    ice_rd(ep, 0));
		if (i >= 1000 || ice_rd(ep, 0) != ICE_EP_ID) {
			printf("icepcie: ath12k: 46cn3p pcie LINK NOT BACK after the retrain: the driver is not started\n");
			ice_pcie_state("link lost");
			return false;
		}
	}
	if (ice_pcie & 0x10) {
		uint32_t ecap = ice_l1e ? ice_rd(ep, ice_l1e + 4) : 0, rcap = ice_l1r ? ice_rd(rp, ice_l1r + 4) : 0;

		if (ice_l1e == 0 || ice_l1r == 0 || (ecap & rcap & 0x1f) != 0x1f) {
			printf("icepcie: ath12k: 46cn3p pcie 0x10 REFUSED: L1SS endpoint +%#x cap %08x, root port +%#x cap %08x (need "
			    "all four substates on both)\n", ice_l1e, ecap, ice_l1r, rcap);
		} else {
			a = ice_rd(ep, ice_l1e + 8);
			b = ice_rd(rp, ice_l1r + 8);
			if ((a | b) & 0xf) {
				/* pcie_config_aspm_l1ss: enables off downstream first, then upstream, before reprogramming */
				ice_wr(ep, "endpoint", "L1SS ctl1 (enables off first)", ice_l1e + 8, a & ~0xfu);
				ice_wr(rp, "root port", "L1SS ctl1 (enables off first)", ice_l1r + 8, b & ~0xfu);
			}
			ice_wr(rp, "root port", "L1SS ctl2 (T_POWER_ON 80 us)", ice_l1r + 0xc,
			    (ice_rd(rp, ice_l1r + 0xc) & ~0xfbu) | ICE_L1SS_CTL2);
			ice_wr(ep, "endpoint", "L1SS ctl2 (T_POWER_ON 80 us)", ice_l1e + 0xc,
			    (ice_rd(ep, ice_l1e + 0xc) & ~0xfbu) | ICE_L1SS_CTL2);
			ice_wr(rp, "root port", "L1SS ctl1 (CM restore 70 us + LTR_L1.2_THRESHOLD 156672 ns)", ice_l1r + 8,
			    (ice_rd(rp, ice_l1r + 8) & ~(0xfu | 0xffu << 8 | 0x3ffu << 16 | 7u << 29)) | ICE_L1SS_CM << 8 | ICE_L1SS_THR);
			ice_wr(ep, "endpoint", "L1SS ctl1 (LTR_L1.2_THRESHOLD 156672 ns)", ice_l1e + 8,
			    (ice_rd(ep, ice_l1e + 8) & ~(0xfu | 0x3ffu << 16 | 7u << 29)) | ICE_L1SS_THR);
			ice_wr(rp, "root port", "L1SS ctl1 (enables PCI-PM L1.2 / L1.1, ASPM L1.2 / L1.1)", ice_l1r + 8,
			    ice_rd(rp, ice_l1r + 8) | 0xfu);
			ice_wr(ep, "endpoint", "L1SS ctl1 (enables PCI-PM L1.2 / L1.1, ASPM L1.2 / L1.1)", ice_l1e + 8,
			    ice_rd(ep, ice_l1e + 8) | 0xfu);
		}
	}
	if (ice_pcie & 0x20) {
		thread_t t;

		a = ice_rd(rp, ice_xr + 0x10) & 0xffff;
		b = ice_rd(ep, ice_xe + 0x10) & 0xffff;
		if (a & 1u << 9) {
			ice_wr(rp, "root port", "LnkCtl (Hardware Autonomous Width Disable off)", ice_xr + 0x10, a & ~(1u << 9));
		}
		if (b & 1u << 9) {
			ice_wr(ep, "endpoint", "LnkCtl (Hardware Autonomous Width Disable off)", ice_xe + 0x10, b & ~(1u << 9));
		}
		printf("icepcie: ath12k: 46cn3p pcie HAWD: root port LnkCtl %04x, endpoint LnkCtl %04x as found (bit 9 %s); width "
		    "watch every 5 s for 60 s\n", a, b, ((a | b) >> 9) & 1 ? "was set: cleared" : "already clear on both");
		if (kernel_thread_start((thread_continue_t)ice_pcie_watch, NULL, &t) == KERN_SUCCESS) {
			thread_deallocate(t);
		}
	}
	ice_pcie_state("after (link-up)");
	return true;
}

/*
 * ---- 46cn3x (kernel scan235, 7 Nov 2026): dadawifi_cfgprobe=1 - READ-ONLY probe of the endpoint's config access ----
 * 46cn3t: at hif start the endpoint's config space reads all-ones while the root port reads fine; at the driver's
 * aspm_disable (power-up) it still read. Default 0 = nothing. With 1, reads only:
 *  1. a sampler thread from link-up until 2 s after the first MHI SYS_ERR (MHISTATUS bit 2; at most until 280 s), every
 *     ~1 ms (IOSleep(1), its own thread, so the driver's pump is not touched): EP config dword 0 (the normal config
 *     path), RP DevSta, RP Type-1 status (0x04 high), RP secondary status (0x1c high), RP LnkSta, RP 0x728 (LTSSM),
 *     RP AER uncorrectable / correctable / root error status, iATU region 0 CTRL1 / CTRL2 (the config window), EP
 *     MHISTATUS + EXECENV via BAR0. A line on every change (us timestamp) + a heartbeat every 100 ms; the driver's own
 *     lines (QMIDUMP ids, MHI state changes) interleave with the same kernel timestamps.
 *  2. all 8 unrolled iATU regions (ATU = DBI + 0x1000, PARF ATU base 0x40001000; per region outbound +0x0..+0x20,
 *     inbound +0x100..+0x120) at link-up, on every EXECENV change (mission mode), at hif start, at the first SYS_ERR and
 *     at the end.
 *  3. once: the config path (the mapping VA, PA 0x40100000, iATU region 0 as found).
 */
#define ICE_ATU         0x1000u         /* the unrolled iATU inside the DBI mapping (harvest.c: atu = dbi + 0x1000) */
static uint32_t ice_cfgprobe;
static volatile int ice_probe_hif_seen;

static void
ice_probe_iatu(const char *when)
{
	for (uint32_t r = 0; r < 8; r++) {
		vm_offset_t o = ice_rp + ICE_ATU + r * 0x200, in = o + 0x100;

		printf("icepcie: ath12k: 46cn3x iatu %s region %u: out ctrl1 %08x ctrl2 %08x base %08x_%08x limit %08x_%08x target "
		    "%08x_%08x | in ctrl1 %08x ctrl2 %08x base %08x_%08x limit %08x target %08x_%08x\n", when, r, ice_rd(o, 0),
		    ice_rd(o, 4), ice_rd(o, 0xc), ice_rd(o, 8), ice_rd(o, 0x20), ice_rd(o, 0x10), ice_rd(o, 0x18), ice_rd(o, 0x14),
		    ice_rd(in, 0), ice_rd(in, 4), ice_rd(in, 0xc), ice_rd(in, 8), ice_rd(in, 0x10), ice_rd(in, 0x18),
		    ice_rd(in, 0x14));
	}
}

struct ice_smp {
	uint32_t ep0, rdevsta, rsts, rsec, rlnksta, ltssm, aer_unc, aer_cor, aer_root, atu1, atu2, mhist, ee;
};

static void
ice_probe_sample(struct ice_smp *s, uint32_t xr, uint32_t aer)
{
	vm_offset_t bar = iceland_ath12k_bar;
	uint32_t bhi = *(volatile uint32_t *)(bar + 0x28);

	s->ep0 = ice_rd(iceland_ath12k_conf, 0);
	s->rdevsta = ice_rd(ice_rp, xr + 8) >> 16;
	s->rsts = ice_rd(ice_rp, 0x04) >> 16;
	s->rsec = ice_rd(ice_rp, 0x1c) >> 16;
	s->rlnksta = ice_rd(ice_rp, xr + 0x10) >> 16;
	s->ltssm = ice_rd(ice_rp, 0x728);
	s->aer_unc = aer ? ice_rd(ice_rp, aer + 4) : 0;
	s->aer_cor = aer ? ice_rd(ice_rp, aer + 0x10) : 0;
	s->aer_root = aer ? ice_rd(ice_rp, aer + 0x30) : 0;
	s->atu1 = ice_rd(ice_rp, ICE_ATU);
	s->atu2 = ice_rd(ice_rp, ICE_ATU + 4);
	s->mhist = *(volatile uint32_t *)(bar + 0x48);
	s->ee = (bhi != 0 && bhi < 0x1000 && !(bhi & 3)) ? *(volatile uint32_t *)(bar + bhi + 0x28) : 0xdeadu;
}

static void
ice_probe_thread(void)
{
	uint32_t xr = ice_cap(ice_rp, 0x10), aer = ice_extcap(ice_rp, 0x0001), lines = 0;
	unsigned long long t0 = hakios_iceland_us(), last = 0, now, syserr = 0;
	struct ice_smp p, c;
	int first = 1;

	memset(&p, 0, sizeof(p));
	printf("icepcie: ath12k: 46cn3x probe sampler start: root port express +%#x AER +%#x; fields ep0 rp-devsta rp-status "
	    "rp-secsta rp-lnksta rp-0x728 aer-unc aer-cor aer-root atu0-ctrl1 atu0-ctrl2 mhistatus execenv\n", xr, aer);
	for (;;) {
		ice_probe_sample(&c, xr, aer);
		now = hakios_iceland_us();
		if (first || memcmp(&c, &p, sizeof(c)) != 0) {        /* 46cn4a G3: no heartbeat */
			bool chg = first || memcmp(&c, &p, sizeof(c)) != 0;

			if (lines < 300) {
				printf("icepcie: ath12k: 46cn3x probe +%llu us %s: ep0 %08x rp devsta %04x status %04x secsta %04x lnksta %04x "
				    "728 %08x aer unc %08x cor %08x root %08x atu0 %08x %08x mhistatus %08x ee %08x%s\n", now - t0,
				    chg ? "CHANGE" : "beat", c.ep0, c.rdevsta, c.rsts, c.rsec, c.rlnksta, c.ltssm, c.aer_unc, c.aer_cor,
				    c.aer_root, c.atu1, c.atu2, c.mhist, c.ee, c.ep0 == 0xffffffffu && p.ep0 != 0xffffffffu && !first ?
				    " <- FIRST all-ones config read" : "");
				lines += chg;
			}
			last = now;
		}
		if (!first && c.ee != p.ee) {
			ice_probe_iatu("at EXECENV change");
		}
		if (syserr == 0 && (c.mhist & 4u) && c.mhist != 0xffffffffu) {
			syserr = now;
			printf("icepcie: ath12k: 46cn3x probe first SYS_ERR at +%llu us (mhistatus %08x ee %08x)\n", now - t0, c.mhist,
			    c.ee);
			ice_probe_iatu("at the first SYS_ERR");
		}
		p = c;
		first = 0;
		if ((syserr != 0 && now - syserr >= 2000000) || hakios_iceland_us() >= 280000000ull ||
		    (syserr == 0 && &nw_wifi_om_ready_us != NULL && nw_wifi_om_ready_us != 0 &&
		    hakios_iceland_us() >= nw_wifi_om_ready_us + 5000000ull)) {
			break;
		}
		IOSleep(1);
	}
	ice_probe_iatu("at the end");
	printf("icepcie: ath12k: 46cn3x probe sampler end at +%llu us (%u change lines)\n", hakios_iceland_us() - t0, lines);
}

/* at link-up, after ice_pcie_linkup; reads only */
static void
ice_probe_start(void)
{
	thread_t t;

	(void)PE_parse_boot_argn("dadawifi_cfgprobe", &ice_cfgprobe, sizeof(ice_cfgprobe));
	if (ice_cfgprobe == 0) {
		return;
	}
	if (ice_rp == 0) {
		ice_rp = ml_io_map_unmappable(ICE_RP_DBI_PA, 0x2000, VM_WIMG_IO);
	}
	if (ice_rp == 0 || iceland_ath12k_bar == 0) {
		printf("icepcie: ath12k: 46cn3x probe: no root port / BAR mapping: off\n");
		ice_cfgprobe = 0;
		return;
	}
	printf("icepcie: ath12k: 46cn3x probe config path: endpoint config space = mapping %#lx of PA 0x40100000 (harvest.c "
	    "e2_cfg, iATU region 0 CFG0 -> bus 1 dev 0), read 32-bit; root port = DBI PA %#x mapped at %#lx, iATU at DBI + %#x; "
	    "region 0 now ctrl1 %08x ctrl2 %08x base %08x limit %08x target %08x\n", iceland_ath12k_conf, ICE_RP_DBI_PA, ice_rp,
	    ICE_ATU, ice_rd(ice_rp, ICE_ATU), ice_rd(ice_rp, ICE_ATU + 4), ice_rd(ice_rp, ICE_ATU + 8),
	    ice_rd(ice_rp, ICE_ATU + 0x10), ice_rd(ice_rp, ICE_ATU + 0x14));
	ice_probe_iatu("at link-up");
	if (kernel_thread_start((thread_continue_t)ice_probe_thread, NULL, &t) == KERN_SUCCESS) {
		thread_deallocate(t);
	}
}

/*
 * PWR EL-P2 (dadawifi_pcie 0x40): PARF (DT parf 0x01c00000, its first page) on the root side: PM_CTRL bit 5 cleared only if
 * set (with read-back), then one read-only line: the L1 / L0s entry counters, the LTSSM, PM_CTRL. Called at hif start and
 * every 60 s from the driver loop.
 */
static uint32_t ice_parf_l1n;

static void
ice_parf_l1(void)
{
	uint32_t l1;

	if (ice_parf == 0) {
		return;         /* (mapped at link-up, in ice_pcie_linkup's thread context) */
	}
	if (ice_rd(ice_parf, 0x20) & 0x20u) {
		ice_wr(ice_parf, "parf", "PM_CTRL (REQ_NOT_ENTR_L1 off)", 0x20, ice_rd(ice_parf, 0x20) & ~0x20u);
	}
	l1 = ice_rd(ice_parf, 0xc0c);
	printf("icepcie: ath12k: pwr: L1 %u (+%u) L0s %u ltssm %02x pm %02x\n", l1, l1 - ice_parf_l1n, ice_rd(ice_parf, 0xc10),
	    ice_rd(ice_parf, 0x1b0) & 0x3f, ice_rd(ice_parf, 0x20) & 0xff);
	ice_parf_l1n = l1;
}

/* 0x08: the driver's 2nd LnkCtl write is ath12k_pci_aspm_restore (ath12k_pci_start = hif start, before the HTC
 * connects); the root port gets ASPM L0s + L1 first, then the driver's own endpoint write carries the two bits */
static uint32_t
ice_pcie_hifstart(uint32_t v)
{
	uint32_t a;

	if (ice_cfgprobe != 0 && ice_lnk_writes == 2) {
		printf("icepcie: ath12k: 46cn3x probe hif start (the driver's ASPM restore write), endpoint dword 0 %08x\n",
		    ice_rd(iceland_ath12k_conf, 0));
		ice_probe_iatu("at hif start");
		ice_probe_hif_seen = 1;
	}
	if (ice_pcie == 0 || ice_lnk_writes != 2) {
		return v;
	}
	ice_pcie_state("at hif start (before the driver's ASPM restore)");
	if (ice_pcie & 0x40) {
		/* PWR EL-P2: L1 only, root port first; both ends must support L1 (LnkCap bit 11) */
		if (!((ice_rd(ice_rp, ice_xr + 0xc) & ice_rd(iceland_ath12k_conf, ice_xe + 0xc)) & 1u << 11)) {
			printf("icepcie: ath12k: pwr: 0x40 refused (LnkCap: no L1)\n");
			return v;
		}
		a = ice_rd(ice_rp, ice_xr + 0x10) & 0xffff;
		ice_wr(ice_rp, "root port", "LnkCtl (ASPM L1 only)", ice_xr + 0x10, (a & ~3u) | 2u);
		ice_parf_l1();
		return (v & ~3u) | 2u;
	}
	if (!(ice_pcie & 8)) {
		return v;
	}
	a = ice_rd(ice_rp, ice_xr + 0x10) & 0xffff;
	ice_wr(ice_rp, "root port", "LnkCtl (ASPM L0s + L1, at hif start)", ice_xr + 0x10, a | 3u);
	printf("icepcie: ath12k: 46cn3p pcie endpoint LnkCtl: the driver's ASPM restore %04x -> %04x (ASPM L0s + L1)\n",
	    v & 0xffff, (v | 3u) & 0xffff);
	return v | 3u;
}

/* ---- config space ---- */
static uint16_t lx_cfg_pcie;

static int
lx_cfg_read(int off, int size, uint32_t *v)
{
	uint32_t real = (off & 0x80000000u) ? (uint32_t)lx_cfg_pcie + (off & 0xffff) : (uint32_t)off;
	uint32_t word;

	if (iceland_ath12k_conf == 0 || real + 4 > 0x1000) {
		return 1;
	}
	word = *(volatile uint32_t *)(iceland_ath12k_conf + (real & ~3u));
	*v = size >= 4 ? word : (word >> ((real & 3) * 8)) & ((1u << (size * 8)) - 1);
	return 0;
}

static int
lx_cfg_write(int off, int size, uint32_t v)
{
	uint32_t real = (off & 0x80000000u) ? (uint32_t)lx_cfg_pcie + (off & 0xffff) : (uint32_t)off;
	volatile uint32_t *w;
	bool lnk = (uint32_t)off == (0x80000000u | 0x10u) && size == 2;   /* PCI_EXP_LNKCTL (46cn3p) */

	if (iceland_ath12k_conf == 0 || real + 4 > 0x1000) {
		return 1;
	}
	if (lnk) {
		ice_lnk_writes++;
		v = ice_pcie_hifstart(v);
	}
	w = (volatile uint32_t *)(iceland_ath12k_conf + (real & ~3u));
	if (size < 4 && *w == 0xffffffffu && hakios_iceland_omni(0x80)) {
		/* 46cn4a G4: a dead config window reads all-ones; its read-modify-write would write ~0 back */
		printf("icepcie: ath12k: 46cn4a G4 config write +%#x (%d B, value %#x) NOT written: the word reads all-ones\n", real,
		    size, v);
		return 1;
	}
	if ((uint32_t)off == (0x80000000u | 0x08u) && size == 2 && (ice_pcie & 4) && hakios_iceland_omni(0x100)) {
		/* 46cn4a G5: the runtime asks for MRRS 128 (nw_pci.c); dadawifi_pcie bit 4 set 512 at link-up and keeps it */
		printf("icepcie: ath12k: 46cn4a G5 DevCtl write %04x -> %04x (MRRS 512 kept)\n", v & 0xffff, (v & ~0x7000u) | 0x2000u);
		v = (v & ~0x7000u) | 0x2000u;
	}
	if (size >= 4) {
		*w = v;
	} else {
		uint32_t shift = (real & 3) * 8, mask = ((1u << (size * 8)) - 1) << shift;
		*w = (*w & ~mask) | ((v << shift) & mask);
	}
	if (lnk && ice_pcie != 0) {
		printf("icepcie: ath12k: 46cn3p pcie driver LnkCtl write #%u (%s): %04x, endpoint LnkCtl/Sta read back %08x\n",
		    ice_lnk_writes, ice_lnk_writes == 1 ? "aspm_disable" : ice_lnk_writes == 2 ? "aspm_restore = hif start" : "later",
		    v & 0xffff, *(volatile uint32_t *)(iceland_ath12k_conf + (real & ~3u)));
		if (ice_lnk_writes == 2) {
			ice_pcie_state("at hif start (after)");
		}
	}
	return 0;
}

static int
lx_msi_target(uint32_t *lo, uint32_t *hi, uint32_t *data)
{
	if (iceland_ath12k_msi == 0) {
		return 1;
	}
	*lo = (uint32_t)iceland_ath12k_msi;
	*hi = (uint32_t)(iceland_ath12k_msi >> 32);
	*data = 0;
	return 0;
}

static void *
lx_map_phys(uint64_t pa, size_t n)
{
	return (void *)ml_io_map((vm_offset_t)pa, (vm_size_t)n);
}

/* ---- firmware ---- */
static int
lx_fw_get(const char *name, const uint8_t **data, size_t *size)
{
	const char *base = name, *p;
	uint32_t len = 0;
	const uint8_t *d;

	for (p = name; *p; p++) {
		if (*p == '/') {
			base = p + 1;
		}
	}
	/* the names Linux asks for -> the files in md1 fw/ (iceland-firmware's ath12k set) */
	if (strcmp(base, "amss.bin") == 0) {
		d = iceland_ath12k_fw("ath12k_amss.bin", &len);
	} else if (strcmp(base, "m3.bin") == 0) {
		d = iceland_ath12k_fw("ath12k_m3.bin", &len);
	} else if (strcmp(base, "aux_ucode.bin") == 0) {
		d = iceland_ath12k_fw("ath12k_aux_ucode.bin", &len);
	} else if (strcmp(base, "board.bin") == 0 || strcmp(base, "board-2.bin") == 0) {
		d = iceland_ath12k_fw("ath12k_board.bin", &len);
	} else if (strcmp(base, "regdb.bin") == 0) {
		d = iceland_ath12k_fw("ath12k_regdb.bin", &len);
	} else if (strcmp(base, "qdss.cfg") == 0 || strcmp(base, "qdss_trace_config.cfg") == 0) {
		d = iceland_ath12k_fw("ath12k_qdss.cfg", &len);
	} else if (strcmp(base, "wlan_mac.bin") == 0 && hakios_iceland_wlan_fw_mac(data, size)) {
		return 0;       /* K2: the address en0 was made with; the radio takes it (mk-ath12k.sh 13) */
	} else {
		/* wlan_mac.bin / anything else: not present; the driver falls back */
		return 2;
	}
	if (d == NULL) {
		return 2;
	}
	*data = d;
	*size = len;
	return 0;
}

/* ---- the platform callbacks ---- */
static uint64_t
lx_now_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000ull;
}

#if defined(XNU_TARGET_OS_OSX)
/* PEER1 4.1 (icewifi_msisl, reader above; defined with WIFI1 below): true = slept on the iMSI, false = IOSleep */
static bool wifi_msisl_wait(unsigned int ms);
#endif

static void
lx_sleep_ms(unsigned int n)
{
#if defined(XNU_TARGET_OS_OSX)
	if (wifi_msisl_wait(n)) {
		return;
	}
#endif
	IOSleep(n ? n : 1);
}

static void
lx_poll(void)
{
}

/* 46cn4a A2: the shape of a line = its first 40 characters with digits as '#'; > 30 of one shape in a 10 s window are
 * counted, not printed; the counts are said when the window closes */
#define OM_LIM_N 64
static struct { char key[41]; uint32_t n, dropped; } om_lim[OM_LIM_N];
static uint64_t om_lim_win;
static uint32_t om_lim_total;

static bool
om_has(const char *s, const char *t)
{
	for (; *s; s++) {
		const char *a = s, *b = t;

		while (*a && *b && *a == *b) {
			a++;
			b++;
		}
		if (!*b) {
			return true;
		}
	}
	return false;
}

static bool
om_exempt(const char *line)
{
	return om_has(line, "46cn") || om_has(line, "W0 ") || om_has(line, "W1") || om_has(line, "W2") ||
	       om_has(line, "QMIDUMP") || om_has(line, "stuck") || om_has(line, "rddm") || om_has(line, "timeout");
}

static void
om_lim_flush(void)
{
	for (int i = 0; i < OM_LIM_N; i++) {
		if (om_lim[i].dropped) {
			printf("icepcie: ath12k: 46cn4a A2 %u lines like '%s' not printed in the last 10 s (%u printed)\n",
			    om_lim[i].dropped, om_lim[i].key, om_lim[i].n - om_lim[i].dropped);
		}
	}
	bzero(om_lim, sizeof(om_lim));
}

static bool
om_limit(const char *line)
{
	char k[41];
	int i, j, free_i = -1;
	uint64_t now = lx_now_ms();

	if (now - om_lim_win >= 10000) {
		om_lim_flush();
		om_lim_win = now;
	}
	for (i = 0; i < 40 && line[i]; i++) {
		k[i] = (line[i] >= '0' && line[i] <= '9') ? '#' : line[i];
	}
	k[i] = 0;
	for (j = 0; j < OM_LIM_N; j++) {
		if (om_lim[j].key[0] == 0) {
			if (free_i < 0) {
				free_i = j;
			}
			continue;
		}
		if (strcmp(om_lim[j].key, k) == 0) {
			break;
		}
	}
	if (j == OM_LIM_N) {
		if (free_i < 0) {
			return false;   /* table full: printed */
		}
		j = free_i;
		strlcpy(om_lim[j].key, k, sizeof(om_lim[j].key));
	}
	if (++om_lim[j].n > 30) {
		om_lim[j].dropped++;
		om_lim_total++;
		return true;
	}
	return false;
}

/* 46cn4a: the run's timeline - the first time each step is seen in the driver's lines; said in a few lines at 285 s */
static const struct {
	const char *name, *pat;
} om_tl_pat[] = {
	{ "mhi-bhi", "BHIe programming" }, { "mhi-mission", "MHI_CB_EE_MISSION_MODE" }, { "qmi-hostcap", "QMIDUMP id 52 " },
	{ "qmi-wlan-cfg", "QMIDUMP id 35 " }, { "qmi-wlan-mode", "QMIDUMP id 34 " }, { "htc-ready", "HTC_CONNECT: Control entry" },
	{ "htt-connect-sent", "HTT Data request sent" }, { "htt-connect-resp", "HTT Data response" },
	{ "wmi-connect-resp", "CONNECT_SERVICE_RESP" }, { "wmi-ready", " READY len" }, { "svc-ready-ext", "SERVICE_READY_EXT " },
	{ "reg-chan-list", "REG_CHAN_LIST" }, { "first-scan", "scan starts" }, { "scan-failed", "scan request failed" },
	{ "first-wmi-timeout", "wmi command" }, { "sys-err", "SYS_ERR" }, { "rddm", "MHI_CB_EE_RDDM" },
};
#define OM_TL_N (sizeof(om_tl_pat) / sizeof(om_tl_pat[0]))
static uint64_t om_tl_ms[OM_TL_N];

static int om_syserr_seen;      /* 46cn4e: 1 = seen, the loop dumps the record; 2 = dumped */

static void
om_timeline_tap(const char *line)
{
	if (!om_syserr_seen && (om_has(line, "MHI_CB_EE_RDDM") || om_has(line, "SYS_ERR"))) {
		om_syserr_seen = 1;
	}
	for (unsigned i = 0; i < OM_TL_N; i++) {
		if (om_tl_ms[i] == 0 && om_has(line, om_tl_pat[i].pat)) {
			om_tl_ms[i] = lx_now_ms();
		}
	}
}

/* "hh:hh:hh:hh:hh:hh" starts at s */
static bool
lx_mac_at(const char *s)
{
	for (int i = 0; i < 17; i++) {
		char c = s[i];

		if (i % 3 == 2 ? c != ':' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
			return false;
		}
	}
	return true;
}

/*
 * w3-net: the driver object names the access point in "wifi: connecting to <bssid> on N MHz" (runs/w3-net-2), and no
 * Ethernet address may reach the log. A line with one is printed with every such address as xx:xx:xx:xx:xx:xx (on the
 * stack: such lines are short; a longer one is cut at 255 characters).
 */
static void
lx_print_masked(const char *line)
{
	char b[256];
	size_t o = 0;
	bool masked = false;

	for (const char *p = line; *p; p++) {
		if (lx_mac_at(p)) {
			masked = true;
			break;
		}
	}
	if (!masked) {
		printf("icepcie: ath12k: %s\n", line);
		return;
	}
	for (const char *p = line; *p && o + 1 < sizeof(b);) {
		if (lx_mac_at(p) && o + 17 < sizeof(b)) {
			memcpy(b + o, "xx:xx:xx:xx:xx:xx", 17);
			o += 17;
			p += 17;
		} else {
			b[o++] = *p++;
		}
	}
	b[o] = 0;
	printf("icepcie: ath12k: %s\n", b);
}

static void
lx_log(int level __unused, const char *line)
{
	om_timeline_tap(line);
#if defined(XNU_TARGET_OS_OSX)
	{
		/*
		 * macOS has one 1 MB message buffer for the whole run, and the driver's per-packet lines wrapped it
		 * (runs/wifi-2/20261115-053935: 10747 icepcie lines, 8477 of them these four shapes; A2's limit is 30 a
		 * shape in 10 s, and "event mgmt rx skb 0x..." is a new shape for every pointer). They are counted in the
		 * 10 s line's "log lines held back", never printed; the stage, W2 per-second and summary lines stay.
		 */
		static const char *const chatter[] = { "rx ce pipe ", "tx ce pipe ", "event mgmt rx ", "mgmt rx event status" };

		for (size_t k = 0; k < sizeof(chatter) / sizeof(chatter[0]); k++) {
			if (om_has(line, chatter[k])) {
				om_lim_total++;
				return;
			}
		}
	}
#endif
	if (hakios_icequiet(ICEQUIET_WIFI)) {
		/*
		 * QUIET8: the station's once-a-second and ten-second statistics, the firmware's statistics answers and the link
		 * report (int3a: 33 % of the steady log bytes). A driver object built before tools/ath12k-quiet.py still makes
		 * them, so they are dropped here by shape; errors, the stage lines and the join / leave lines are not in the list.
		 * Kernel C2 a: the two icewifi_rxfill counter lines (built in since kernel C) join it, "rx refused ..." (at most every
		 * 2 s) and "send limit held the queue ..." (at most every 10 s), or an install logs them all through a long upload. They
		 * print whenever the family is on (icequiet=0, or a mask without 0x04 such as the RAM boots' 0xf8). Not in the list:
		 * "send limit held N ms with no completion" (a fault) and "refill ring ... with no shortfall" (bit 4).
		 */
		static const char *const stats[] = { "wifi: firmware stat", "wifi: last second ", "wifi: rx rings", "wifi: tx src ",
			                             "wifi: rings exc ", "wifi: rings free ", "wifi: 46cn4g rx pdev fw", "dp_htt rx msg type",
			                             "wifi: icewifi_phy: ", "wifi: icewifi_rxfill: rx refused ",
			                             "wifi: icewifi_rxfill: send limit held the queue " };

		for (size_t k = 0; k < sizeof(stats) / sizeof(stats[0]); k++) {
			if (strncmp(line, stats[k], strlen(stats[k])) == 0) {
				om_lim_total++;
				return;
			}
		}
	}
	if (hakios_iceland_omni(2) && !om_exempt(line) && om_limit(line)) {
		return;
	}
	lx_print_masked(line);
}

static void
lx_halt(void)
{
}

static void *
lx_alloc(size_t n)
{
	uint64_t total = n + 16;
	uint8_t *p = kalloc_data((vm_size_t)total, Z_WAITOK | Z_ZERO);

	if (p == NULL) {
		return NULL;
	}
	memcpy(p, &total, 8);
	return p + 16;
}

static void
lx_free(void *p)
{
	uint64_t total;
	uint8_t *base;

	if (p == NULL) {
		return;
	}
	base = (uint8_t *)p - 16;
	memcpy(&total, base, 8);
	kfree_data(base, (vm_size_t)total);
}

/*
 * ---- W2 (46cn3a, bit 0x20): join, then DHCP, ARP and ping, in the kernel, through the runtime's station ----
 * The network comes from the same private mechanism route A used (46cn1b2/1b3): md1 fw/wifi-pmk.bin, made on the PC
 * from private-records, records of (FNV-1a hash of the SSID, 32 B PMK). A scanned network whose SSID hashes to a
 * record is joined with that PMK (handed to the station as 64 hex digits, wiped after). Nothing identifying is logged:
 * no SSID, BSSID, MAC, PMK; addresses as x.x.x.N. Everything here runs on the driver thread (nw_wifi_step's caller),
 * which is also where the station's events arrive.
 */
static const char *const w2_names[] = {
	"none", "driver started", "radio registered (WMI ready, services up)", "station interface up", "first scan done",
	"test network found", "joined (keys in, port open)", "DHCP OFFER", "DHCP ACK: lease", "gateway ARP answered",
	"gateway ping answered",
};
static struct {
	int stage, st, joins, scans_asked, connect_result, connected;
	uint32_t scan_mark;              /* the join waits for a scan finished after this count */
	uint64_t t, t0, stage_ms[11];
	uint8_t mac[6], gw_mac[6];
	uint32_t xid, my_ip, srv_ip, gw_ip, prefix, lease;
	uint32_t tries, ping_sent, ping_ok, rx, rx_ip, rx_arp, rx_bcast, rx_dhcp, tx, tx_fail;
	uint32_t c_ucast, c_mcast, c_bcast, c_eapol, c_arp, c_ip, c_udp, c_dhcp, c_other;   /* 46cn4e: per-second rx classes */
	uint32_t disc_sent, uni_sent;
	uint64_t disc_first, sec_t;
	int sec_lines;
	uint64_t ping_at[8];
	int summary_done;
	int left;                       /* WIFIRACE: a leave was handed to the station after the last join was */
	uint32_t race_stale, race_lost; /* WIFIRACE: joins that ended after a leave; joined states found with no association */
	int join_base;                  /* WIFI3: the joins counted when en0 last got a DHCP lease: the budget counts from here */
	uint32_t lease_mark;            /* WIFI3: en0's DHCP leases when the last join ended */
	int wd_asked;                   /* WIFI3: icewifi_rxwd asked the station to leave; the loss is said once it has */
	uint64_t dh_ms;                 /* P123-101: when the station was handed to en0 */
	uint32_t dh_q, dh_a;            /* P123-101: en0's DHCP questions out / answers in at that moment */
	uint32_t band_pick;             /* P123-5G: the band chosen for the join (2 or 5), when icewifi_5g decides */
	uint32_t cur_band;              /* P123-5G: the band of the last join that succeeded (0: none yet) */
	uint64_t cur_ms;                /* P123-5G: when that join ended */
	uint32_t join_mhz;              /* P123-5G: the frequency of the join in flight */
	uint32_t b5_said;               /* P123-5G: the band named in the last decision line */
	int b5_failed;                  /* P123-5G: a join on 5 GHz failed: 2.4 GHz for the rest of the start */
	int dh_skip;                    /* P123-101: this join was found to have a working address: no repair for it */
	uint32_t b5_losses;             /* P123-5G: links lost on 5 GHz */
	uint32_t b5_low;                /* P123-5G: checks in a row (every 10 s) with the joined 5 GHz access point below -76 dBm */
	int b5_left;                    /* P123-5G: the station has left 5 GHz once for a weak signal (once a start) */
	int b5_leaving;                 /* P123-5G: that leave is in flight: its loss is not a failed link */
	int b5_have24;                  /* P123-5G: the last decision knew a 2.4 GHz access point of the list */
	int b5own;                      /* P123-MA-2: the link is our own join (w2_join_b), not airportd's */
	int b5t;                        /* P123-K7(d) test value icewifi_5g=N: 0 idle, 1 scan while connected, 2 left for 5 GHz, 3 on 5 GHz, 4 left for 2.4 GHz, 5 done */
	uint32_t b5t_scans;
	uint64_t b5t_ms;
} w2;
static bool w2_b5_auto;                   /* P123-5G: icewifi_5g decides the band of each join (set by w2_band) */

/*
 * w3-net (icewifi_net=1, macOS only): after the join the station is en0's. State 8, "handed over": the frames go to
 * macOS's stack (hakios_iceland_net.c) and configd asks for the lease, so the DHCP, ARP and ping below are left out
 * (two DHCP clients behind one address would take each other's answers). A lost link scans and joins again.
 */
#define W2_NET  8
static int
w2_net(void)
{
#if defined(XNU_TARGET_OS_OSX)
	return hakios_iceland_net_mode() == 1;
#else
	return 0;
#endif
}

static void
w2_stage(int s)
{
	if (s <= w2.stage) {
		return;
	}
	w2.stage = s;
	w2.stage_ms[s] = lx_now_ms();
	printf("icepcie: ath12k: 46cn3a W2 stage %d: %s at %llu ms\n", s, w2_names[s], w2.stage_ms[s]);
}

/*
 * KBT G1 (27 Nov): the Bluetooth half's start gate (hakios_iceland_bt.c, icebt_wgate) reads how far the Wi-Fi side got:
 * W2's furthest stage (2 = radio registered), or -1 once it will not get there (icepcie_lx off, no PCIe link, the
 * driver's start failed). sheng's BluetoothProbe.cpp:449-461 reads native_wifi_stats[0] the same way (negative =
 * failed). Read only; nothing here waits.
 */
static int w2_gone;
int hakios_iceland_ath12k_w2_stage(void);

int
hakios_iceland_ath12k_w2_stage(void)
{
	return w2_gone ? -1 : w2.stage;
}

static uint32_t
w2_fnv(const uint8_t *b, uint32_t n)
{
	uint32_t h = 0x811c9dc5u;

	for (uint32_t i = 0; i < n; i++) {
		h = (h ^ b[i]) * 0x01000193u;
	}
	return h;
}

static void
w2_be32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static uint32_t
w2_get32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static uint16_t
w2_csum(const uint8_t *p, uint32_t n)
{
	uint32_t s = 0;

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

static uint32_t
w2_eth(uint8_t *f, const uint8_t *dst, uint16_t type)
{
	memcpy(f, dst, 6);
	memcpy(f + 6, w2.mac, 6);
	f[12] = (uint8_t)(type >> 8);
	f[13] = (uint8_t)type;
	return 14;
}

static void
w2_ip(uint8_t *ip, uint32_t src, uint32_t dst, uint8_t proto, uint32_t plen)
{
	uint16_t c;

	bzero(ip, 20);
	ip[0] = 0x45;
	ip[2] = (uint8_t)((20 + plen) >> 8);
	ip[3] = (uint8_t)(20 + plen);
	ip[6] = 0x40;
	ip[8] = 64;
	ip[9] = proto;
	w2_be32(ip + 12, src);
	w2_be32(ip + 16, dst);
	c = w2_csum(ip, 20);
	ip[10] = (uint8_t)(c >> 8);
	ip[11] = (uint8_t)c;
}

static void
w2_send(const uint8_t *f, uint32_t n, const char *what)
{
	int r = nw_wifi_tx(f, n);

	if (r == 0) {
		w2.tx++;
	} else {
		w2.tx_fail++;
	}
	printf("icepcie: ath12k: 46cn3a W2 tx %s (%u B): %s at %llu ms\n", what, n, r == 0 ? "queued" : "REFUSED", lx_now_ms());
}

static const uint8_t w2_bcast[6] = { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff };

static void
w2_dhcp_send(int type)
{
	uint8_t f[400];
	uint32_t o = w2_eth(f, w2_bcast, 0x0800), b = 240, n;
	uint8_t *udp = f + o + 20, *bp = udp + 8;

	bzero(udp, 8 + 300);
	bp[0] = 1;
	bp[1] = 1;
	bp[2] = 6;
	w2_be32(bp + 4, w2.xid);
	bp[10] = hakios_iceland_grp(0x10) ? 0 : 0x80;   /* 46cn4g 0x10: no broadcast flag -> the server answers unicast */
	memcpy(bp + 28, w2.mac, 6);
	w2_be32(bp + 236, 0x63825363);
	bp[b++] = 53; bp[b++] = 1; bp[b++] = (uint8_t)type;
	if (type == 3) {
		bp[b++] = 50; bp[b++] = 4; w2_be32(bp + b, w2.my_ip); b += 4;
		bp[b++] = 54; bp[b++] = 4; w2_be32(bp + b, w2.srv_ip); b += 4;
	}
	bp[b++] = 55; bp[b++] = 3; bp[b++] = 1; bp[b++] = 3; bp[b++] = 6;
	bp[b++] = 255;
	if (b < 300) {
		b = 300;
	}
	n = 8 + b;
	udp[1] = 68;
	udp[3] = 67;
	udp[4] = (uint8_t)(n >> 8);
	udp[5] = (uint8_t)n;
	w2_ip(f + o, 0, 0xffffffffu, 17, n);
	if (type == 1 && w2.disc_sent++ == 0) {
		/* 46cn4e: the DISCOVER's bytes once (the address bytes of the station are the radio's own: kept in the private log) */
		w2.disc_first = lx_now_ms();
		for (uint32_t k = 0; k < o + 20 + n; k += 48) {
			char hx[100];
			int h = 0;

			for (uint32_t j = k; j < o + 20 + n && j < k + 48; j++) {
				h += snprintf(hx + h, sizeof(hx) - h, "%02x", f[j]);
			}
			printf("icepcie: ath12k: 46cn4e W2 DISCOVER +%u: %s\n", k, hx);
		}
	}
	w2_send(f, o + 20 + n, type == 1 ? "DHCP DISCOVER" : "DHCP REQUEST");
	if (type == 1 && w2.disc_first && lx_now_ms() - w2.disc_first >= 10000 && w2.uni_sent < 3 && nw_wifi_status_get != NULL) {
		/* 46cn4e: no OFFER in 10 s: the same DISCOVER as a unicast frame to the AP (the pairwise-key TX path instead
		 * of the group one). An ARP to the gateway needs the gateway's address, which only the lease gives. */
		struct nw_wifi_status st;

		bzero(&st, sizeof(st));
		nw_wifi_status_get(&st);
		memcpy(f, st.bssid, 6);
		w2.uni_sent++;
		w2_send(f, o + 20 + n, "DHCP DISCOVER unicast to the AP (46cn4e: no OFFER in 10 s)");
	}
}

static void
w2_arp_send(int op, const uint8_t *tha, uint32_t tip)
{
	uint8_t f[60];
	uint32_t o = w2_eth(f, op == 1 ? w2_bcast : tha, 0x0806);
	uint8_t *a = f + o;

	bzero(f + o, sizeof(f) - o);
	a[1] = 1; a[2] = 8; a[4] = 6; a[5] = 4; a[7] = (uint8_t)op;
	memcpy(a + 8, w2.mac, 6);
	w2_be32(a + 14, w2.my_ip);
	if (op == 2) {
		memcpy(a + 18, tha, 6);
	}
	w2_be32(a + 24, tip);
	w2_send(f, 60, op == 1 ? "ARP request (gateway)" : "ARP reply");
}

static void
w2_ping_send(void)
{
	uint8_t f[14 + 20 + 40];
	uint32_t o = w2_eth(f, w2.gw_mac, 0x0800);
	uint8_t *ic = f + o + 20;
	uint16_t c;

	bzero(ic, 40);
	ic[0] = 8;
	ic[4] = 0x3c; ic[5] = 0x0a;             /* identifier */
	ic[7] = (uint8_t)(w2.ping_sent + 1);
	for (int i = 8; i < 40; i++) {
		ic[i] = (uint8_t)i;
	}
	c = w2_csum(ic, 40);
	ic[2] = (uint8_t)(c >> 8);
	ic[3] = (uint8_t)c;
	w2_ip(f + o, w2.my_ip, w2.gw_ip, 1, 40);
	if (w2.ping_sent < 8) {
		w2.ping_at[w2.ping_sent] = hakios_iceland_us();
	}
	w2.ping_sent++;
	w2_send(f, sizeof(f), "ICMP echo request (gateway)");
}

/* received frames, Ethernet header first (the station hands them up once its keys are in) */
static void
w2_rx(const uint8_t *e, size_t len)
{
	uint16_t type;

	if (len < 14) {
		return;
	}
	w2.rx++;
	if (e[0] & 1) {
		w2.rx_bcast++;
	}
	type = (uint16_t)(e[12] << 8 | e[13]);
	/* 46cn4e: rx classes, counted per second (w2_poll's DHCP-window line) */
	if (memcmp(e, w2_bcast, 6) == 0) {
		w2.c_bcast++;
	} else if (e[0] & 1) {
		w2.c_mcast++;
	} else {
		w2.c_ucast++;
	}
	if (type == 0x888e) {
		w2.c_eapol++;
	} else if (type == 0x0806) {
		w2.c_arp++;
	} else if (type == 0x0800 && len >= 14 + 20) {
		w2.c_ip++;
		if (e[14 + 9] == 17) {
			uint32_t ihl = (e[14] & 15) * 4u;

			w2.c_udp++;
			if (len >= 14 + ihl + 4 && (e[14 + ihl + 3] == 68 || e[14 + ihl + 3] == 67)) {
				w2.c_dhcp++;
			}
		}
	} else {
		w2.c_other++;
	}
	if (w2.st == W2_NET) {
		hakios_iceland_net_rx(e, len);  /* w3-net: en0's, as it came */
		return;
	}
	if (type == 0x0806 && len >= 14 + 28) {
		const uint8_t *a = e + 14;
		uint32_t spa = w2_get32(a + 14), tpa = w2_get32(a + 24);

		w2.rx_arp++;
		if (a[7] == 2 && w2.gw_ip && spa == w2.gw_ip && w2.st == 5) {
			memcpy(w2.gw_mac, a + 8, 6);
			w2_stage(9);
			if (hakios_iceland_grp(0x10)) {
				/* 46cn4g: a gratuitous ARP (who-has our own address) so the gateway and the AP learn us */
				w2_arp_send(1, w2_bcast, w2.my_ip);
				printf("icepcie: ath12k: 46cn4g W2 gratuitous ARP for x.x.x.%u sent at %llu ms\n", w2.my_ip & 0xff, lx_now_ms());
			}
			w2.st = 6;
			w2.t = 0;
		} else if (a[7] == 1 && w2.my_ip && tpa == w2.my_ip) {
			w2_arp_send(2, a + 8, spa);    /* the gateway asks who we are before it answers a ping */
		}
		return;
	}
	if (type != 0x0800 || len < 14 + 20) {
		return;
	}
	w2.rx_ip++;
	{
		const uint8_t *ip = e + 14;
		uint32_t ihl = (ip[0] & 15) * 4u;

		if (len < 14 + ihl + 8) {
			return;
		}
		if (ip[9] == 17 && ip[ihl + 2] == 0 && ip[ihl + 3] == 68) {     /* UDP to port 68: DHCP */
			const uint8_t *bp = ip + ihl + 8;
			uint32_t blen = (uint32_t)(len - 14 - ihl - 8), o = 240, mt = 0, srv = 0, gw = 0, mask = 0, lease = 0;

			if (blen < 244 || bp[0] != 2 || w2_get32(bp + 4) != w2.xid || w2_get32(bp + 236) != 0x63825363) {
				return;
			}
			w2.rx_dhcp++;
			while (o + 2 <= blen && bp[o] != 255) {
				uint8_t t = bp[o], l;

				if (t == 0) {
					o++;
					continue;
				}
				l = bp[o + 1];
				if (o + 2 + l > blen) {
					break;
				}
				if (t == 53 && l >= 1) {
					mt = bp[o + 2];
				} else if (t == 54 && l >= 4) {
					srv = w2_get32(bp + o + 2);
				} else if (t == 3 && l >= 4) {
					gw = w2_get32(bp + o + 2);
				} else if (t == 1 && l >= 4) {
					mask = w2_get32(bp + o + 2);
				} else if (t == 51 && l >= 4) {
					lease = w2_get32(bp + o + 2);
				}
				o += 2u + l;
			}
			if (mt == 2 && w2.st == 3) {
				w2.my_ip = w2_get32(bp + 16);
				w2.srv_ip = srv;
				printf("icepcie: ath12k: 46cn3a W2 DHCP OFFER: address x.x.x.%u from server x.x.x.%u at %llu ms\n",
				    w2.my_ip & 0xff, srv & 0xff, lx_now_ms());
				w2_stage(7);
				w2.st = 4;
				w2.tries = 0;
				w2.t = 0;
			} else if (mt == 5 && w2.st == 4) {
				uint32_t p = 0;

				for (uint32_t m = mask; m & 0x80000000u; m <<= 1) {
					p++;
				}
				w2.my_ip = w2_get32(bp + 16);
				w2.gw_ip = gw;
				w2.prefix = p;
				w2.lease = lease;
				printf("icepcie: ath12k: 46cn3a W2 DHCP ACK: LEASE address x.x.x.%u, gateway x.x.x.%u, prefix /%u, lease %u s at %llu ms\n",
				    w2.my_ip & 0xff, gw & 0xff, p, lease, lx_now_ms());
				w2_stage(8);
				w2.st = gw ? 5 : 7;
				w2.tries = 0;
				w2.t = 0;
			} else if (mt == 6) {
				printf("icepcie: ath12k: 46cn3a W2 DHCP NAK at %llu ms: DISCOVER again\n", lx_now_ms());
				w2.st = 3;
				w2.t = 0;
			}
			return;
		}
		if (ip[9] == 1 && w2.gw_ip && w2_get32(ip + 12) == w2.gw_ip) {
			const uint8_t *ic = ip + ihl;

			if (ic[0] == 0 && ic[4] == 0x3c && ic[5] == 0x0a) {
				uint32_t seq = ic[7];
				uint64_t rtt = seq >= 1 && seq <= 8 ? hakios_iceland_us() - w2.ping_at[seq - 1] : 0;

				w2.ping_ok++;
				printf("icepcie: ath12k: 46cn3a W2 PING reply %u from the gateway x.x.x.%u: rtt %llu.%03llu ms\n", seq,
				    w2.gw_ip & 0xff, rtt / 1000, rtt % 1000);
				w2_stage(10);
			} else if (ic[0] == 8) {
				/* the gateway pinging us: answered by nobody here, counted only */
			}
		}
	}
}

/* icewifi_menu (hakios_iceland_wifimenu.c): airportd's join / leave / scan on this thread, and the station's events */
extern int hakios_iceland_wifimenu_poll(void);
extern int hakios_iceland_wifimenu_holds(void);
extern void hakios_iceland_wifimenu_event(int kind, int value);
extern void hakios_iceland_wifimenu_close(void);        /* WIFI1: before nw_wifi_stop() */
static volatile int w2_closing;         /* WIFI1: the driver's loop has ended: its stop's callbacks ask nothing of the station */

/*
 * WIFIRACE (5 Dec 2026), boot-arg icewifi_race (built in =1, pexpert/arm/pe_builtin_args.c; icewifi_race=0 = as before).
 * Runs saf2a and d5soak lost Wi-Fi receive for good: en0's link was up on a station with no association. A leave
 * (airportd's DISASSOCIATE, or the radio turned off) reaches the station as a request in its one slot
 * (nw_wifi_disconnect, from hakios_iceland_wifimenu_poll in w2_poll), and w2_poll counts the association as left at
 * once. The station serves that slot at the END of its next step (nw_wifi_step: the interrupts, the timers, then
 * nw_sta_run), and a requested leave is silent there (teardown with no link_lost event). When the key timer of a join
 * in progress fires in that same step (300 ms after handshake message 4), "connected" and connect_done(OK) come first:
 * the station was handed to en0 (W2_NET, link up), then torn down without a word, and nothing joined again (w2_poll
 * joins only from state 0).
 * Two parts, sheng's way (UniXNU-sheng c8f92b2 package/WifiNet.cpp, BSD-2-Clause-Patent, the method only):
 *   1. on_connect_done (:252-260) ignores a join's completion after an explicit disconnect and an authorization without
 *      an active link. Here: a join that ends OK after a leave was handed to the station is not handed to en0; the leave
 *      is asked once more (the slot holds one request) and the menu is told the join failed. The next join runs from
 *      state 0, as after any leave.
 *   2. sheng's own join (autoJoin :970-983) and its link state (:620, :951) go by the station's state, never by a flag
 *      of their own. Here: w2_poll compares its "joined" with the station's state on every pass; joined with a station
 *      that is not up is a lost link (en0's link down, the menu told, a scan and the join again).
 * Linux for the facts (linux-next 20261009 net/mac80211/mlme.c ieee80211_mgd_deauth, net/wireless/sme.c
 * cfg80211_disconnect): a deauthentication during a join destroys the join's data under the same lock, so no
 * completion can follow it; pending events are processed before a disconnect is reasoned about. No hardware value.
 */
extern void nw_wifi_disconnect(void) __attribute__((weak));
static int
w2_race(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_race", &v, sizeof(v));   /* default 0 here; built in =1 */
		on = v != 0;
		printf("icepcie: ath12k: icewifi_race=%d: a join that ends after a leave %s\n", on,
		    on ? "is not handed to en0; joined with no association joins again" : "is handed to en0, as before");
	}
	return on;
}

/*
 * WIFI3 (5 Dec 2026), boot-arg icewifi_rxwd (built in =1, pexpert/arm/pe_builtin_args.c; icewifi_rxwd=0 = as before).
 * Install 7.5, 20:23 (runs/s75/wifi-drop3.txt): the station stopped receiving while joined and still sending; the loss
 * was said only 2.7 min later, when the firmware reported a beacon miss (the station's only trigger: nw_sta_link_lost,
 * then 5 s with fewer than 2 frames). The same stall is in three earlier runs' own per-second lines ("wifi: last second
 * 0 frames 0 beacons, quiet N"): cam3t 166 s, elda 182 s, each ended by that report, and elda 601 s, g3dsp 70 s,
 * cam3t 28 s still stalled when the log ends (the firmware never reported). Two parts:
 *   1. the watchdog, in w2_poll (the driver's thread): joined and handed to en0, and nw_wifi_stats.frames unchanged for
 *      ICE_RXWD_MS = a lost link. That counter takes every received frame, the access point's beacons included, so an
 *      idle link moves it. Measured on this tablet's saved runs (runs/wifi3/logs/p01-quiet.txt, p02-spells.txt: 98 runs,
 *      7778 ten-second samples, every quiet second logged): about 10 beacons a second (2 with icewifi_ps=1); 493 quiet
 *      spells outside the stalls, 473 of 1 s, 19 of 2 s, one of 5 s; the five spells of 8 s or more are the stalls
 *      above. One line, then the station is asked to leave (nw_wifi_disconnect, the request the menu's leave and radio
 *      off use); when it has left, the loss is said the way the firmware's report says it (w2_link_lost: en0's link
 *      down, the menu told, a scan and the join again: the path that joined at 20:26:31). No radio or firmware restart.
 *      A pass that comes more than ICE_RXWD_GAP_MS after the one before (the loop itself did not run) starts the wait
 *      again: only a receive side that is silent while the loop runs counts.
 *   2. the join budget: w2_poll's fallback join stops at 12 joins per boot (3 without en0). With the word, the 12 are
 *      counted from the last DHCP lease en0 got on a join (an ACK for the station's address, hakios_iceland_net.c), so
 *      a long uptime keeps its recovery joins; 12 joins in a row without a lease still end it. Without en0: 3, as before.
 * Sheng's way: UniXNU-sheng c8f92b2 package/WifiNet.cpp:891-910 (check_input: once a second a received-frame count is
 * compared with the second before, a silent side is acted on after a bounded number of seconds, and one quiet second
 * is not a stall; BSD-2-Clause-Patent, the method only: sheng's case is its input thread, kicked). The 8 s and the
 * beacon rate are this tablet's. Linux for the fact only (linux-next 20261009 net/mac80211/mlme.c): the host keeps a
 * connection monitor of its own beside the firmware's beacon-loss event. Limit: a scan while joined receives other
 * networks' beacons, which move the same counter.
 */
static int
w2_rxwd(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_rxwd", &v, sizeof(v));   /* default 0 here; built in =1 */
		on = v != 0;
		printf("icepcie: ath12k: icewifi_rxwd=%d: joined with no frame received for 8 s %s\n", on,
		    on ? "is a lost link: the station leaves and joins again (no radio restart); 12 joins from each DHCP lease" :
		    "is left to the firmware's beacon-miss report, as before; 12 joins per boot");
	}
	return on;
}

/* ICE_RXWD_BEGIN (the decision alone, no kernel call: runs/wifi3/scripts/t01-rxwd.c compiles these lines) */
#define ICE_RXWD_MS     8000u   /* joined and nothing received for this long: lost (longest good spell measured: 5 s) */
#define ICE_RXWD_GAP_MS 1000u   /* passes further apart than this: the loop did not run, the wait starts again */
static struct {
	uint32_t frames;        /* nw_wifi_stats.frames at the last pass that saw it move */
	uint64_t moved_ms;      /* that pass; 0 = not joined */
	uint64_t pass_ms;       /* the last pass */
	uint32_t hits;
} ice_rw;

/* one pass of the driver's loop. 1 = joined, the loop running, and no frame received for ICE_RXWD_MS */
static int
ice_rxwd_step(int joined, uint32_t frames, uint64_t now)
{
	if (!joined) {
		ice_rw.moved_ms = 0;
		return 0;
	}
	if (ice_rw.moved_ms == 0 || frames != ice_rw.frames || now - ice_rw.pass_ms > ICE_RXWD_GAP_MS) {
		ice_rw.frames = frames;
		ice_rw.moved_ms = now ? now : 1;
		ice_rw.pass_ms = now;
		return 0;
	}
	ice_rw.pass_ms = now;
	if (now - ice_rw.moved_ms < ICE_RXWD_MS) {
		return 0;
	}
	ice_rw.moved_ms = now;          /* a station that has not left by then is asked again a whole wait later */
	ice_rw.hits++;
	return 1;
}
/* ICE_RXWD_END */

/*
 * P123-101, boot-arg icewifi_dhcpfix (built in =1; 0 = as before; 2 = test: the router's DHCP answers of the first join are
 * thrown away, so the repair has to act). One start in 170 joined with full bars and never got an address (it7b, 22 Dec: "DHCP
 * out D60 R0 in O0" after 762 s, 17,704 frames in, the access point acknowledged every frame): icewifi_rxwd keeps quiet
 * because other devices' broadcasts move the received-frame count. So: handed to en0 for 15 s, at least 4 DHCP questions
 * out and no DHCP answer in = the station leaves and joins again, at most 3 times per start, one line with the counters.
 * CR-4: the wait doubles with each repair of the start (15 s, then 30 s, then 60 s) for slow DHCP servers; an answer in gives the
 * three repairs back (ice_dh_done = 0) and the wait starts at 15 s again. CR-3: with icewifi_dhcpfix=2 the answers are thrown away
 * for the first join only: ice_dh_eaten is set the first time hakios_iceland_net_dhcp_eat(1) is called and never cleared, so the
 * test cannot be armed again after an answer came in.
 * A network with a fixed address sends no DHCP question and is not touched. Method: Linux's connection monitor idea only
 * (a link is judged by an answer, not by traffic); the numbers are this tablet's.
 */
static int
w2_dhfix(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_dhcpfix", &v, sizeof(v));   /* default 0 here; built in =1 */
		on = (int)(v > 2 ? 1 : v);
		printf("icepcie: ath12k: icewifi_dhcpfix=%d: %s\n", on, on == 0 ? "no repair when a join gets no DHCP answer, as before" :
		    "15 s joined, 4 DHCP questions out, no answer in: the station leaves and joins again (3 times at most)");
	}
	return on;
}

/* ICE_DH_BEGIN (the decision alone, no kernel call: compiled by the host test) */
#define ICE_DH_AFTER_MS 15000u  /* joined this long (en0 has asked for an address by then: the offer comes after 2 s) */
#define ICE_DH_QUESTIONS 4u     /* DHCP questions out since the join (configd asks again after 1, 2, 4 ... s) */
#define ICE_DH_MAX      3u      /* repairs per start: a network without DHCP service is left alone after these */
static uint32_t ice_dh_done;
static uint32_t ice_dh_eaten;           /* CR-3: icewifi_dhcpfix=2 has thrown the answers away once (never cleared in a start) */

static int
ice_dh_step(int joined, uint64_t since_ms, uint32_t questions, uint32_t answers, uint32_t done)
{
	return joined && since_ms >= ((uint64_t)ICE_DH_AFTER_MS << (done < ICE_DH_MAX ? done : 0)) && questions >= ICE_DH_QUESTIONS && answers == 0 && done < ICE_DH_MAX;
}
/* ICE_DH_END */

static void w2_link_lost(int reason);

/* icewifi_rxwd in w2_poll, a pass with nothing from the menu: the watchdog (part 1) and the join budget (part 2) */
static void
w2_rxwd_poll(uint64_t now)
{
	if ((!w2_rxwd() && !w2_dhfix()) || nw_wifi_disconnect == NULL || nw_wifi_status_get == NULL) {
		return;
	}
	if (w2.wd_asked) {
		struct nw_wifi_status rs;

		nw_wifi_status_get(&rs);
		if (!w2.connected) {
			w2.wd_asked = 0;        /* a leave or a loss from elsewhere came first */
		} else if (rs.state != 6) {     /* 6 = NW_STA_UP: the station has left */
			w2.wd_asked = 0;
			w2_link_lost(0);
		}
	}
	if (w2_dhfix() && !w2.wd_asked) {
		uint32_t q, a;
		uint64_t fo, fi, up;

		hakios_iceland_net_dhcp(&q, &a, &fo, &fi, &up);
		if (a != w2.dh_a) {
			ice_dh_done = 0;        /* an answer came in for this join: the three repairs are given back */
		}
		/* the 15 s count from the later of the join and en0's link going up (en0 appears 8 to 10 s after the join) */
		if (!w2.dh_skip && ice_dh_step(w2.connected && w2.st == W2_NET && up != 0, now - (up > w2.dh_ms ? up : w2.dh_ms),
		    q - w2.dh_q, a - w2.dh_a, ice_dh_done)) {
			if (hakios_iceland_net_has_address()) {
				w2.dh_skip = 1;         /* IPv6 only, or a fixed address: a working connection is not cut */
				printf("icepcie: ath12k: icewifi_dhcpfix=%d: no DHCP answer, but en0 holds a working address: no repair "
				    "for this join\n", w2_dhfix());
				return;
			}
			ice_dh_done++;
			if (w2.cur_band == 5) {
				w2.b5_failed = 1;       /* P123-5G: a 5 GHz join without an answer counts as a failed 5 GHz join */
			}
			printf("icepcie: ath12k: icewifi_dhcpfix=%d: joined for %llu s, %u DHCP questions out, %u answers in (en0 frames "
			    "out %llu, in %llu; radio frames in %u, beacons %u): the station leaves and joins again (%u of %u) at %llu ms\n",
			    w2_dhfix(), (now - (up > w2.dh_ms ? up : w2.dh_ms)) / 1000, q - w2.dh_q, a - w2.dh_a, fo, fi, nw_wifi_stats.frames,
			    nw_wifi_stats.beacons, ice_dh_done, ICE_DH_MAX, now);
			hakios_iceland_net_dhcp_eat(0);
			nw_wifi_disconnect();
			w2.wd_asked = 1;
		}
	}
	if (w2_rxwd() && ice_rxwd_step(w2.connected && w2.st == W2_NET, nw_wifi_stats.frames, now)) {
		printf("icepcie: ath12k: icewifi_rxwd=1: nothing received for %u s while joined (frames %u, beacons %u): the link "
		    "is lost, the station leaves and joins again (%u so far) at %llu ms\n", ICE_RXWD_MS / 1000, nw_wifi_stats.frames,
		    nw_wifi_stats.beacons, ice_rw.hits, now);
		nw_wifi_disconnect();
		w2.wd_asked = 1;
	}
	if (w2_rxwd() && w2.connected && w2.st == W2_NET && w2.joins != w2.join_base && hakios_iceland_net_leases() != w2.lease_mark) {
		printf("icepcie: ath12k: icewifi_rxwd=1: a DHCP lease after join %d: the next loss has 12 joins again (%d used "
		    "since the lease before)\n", w2.joins, w2.joins - w2.join_base);
		w2.join_base = w2.joins;
	}
}

/* ICE_B5_BEGIN (the decision alone, no kernel call: compiled by the host test) */
#define ICE_B5_ON_DBM  (-72)   /* 5 GHz at this signal or better: taken (this tablet heard it at -73 to -78 dBm at its usual place) */
#define ICE_B5_OFF_DBM (-76)   /* once on 5 GHz: left only below this (4 dB of hysteresis) */
#define ICE_B5_HOLD_MS 30000u  /* after a join the band is kept this long */
#define ICE_B5_MARGIN  20      /* 5 GHz only if it is not more than this many dB weaker than the 2.4 GHz access point of the list */
/* the radar channels (DFS, 5260 to 5720 MHz): the station's scans are active there only after the access point was heard */
static int
ice_b5_radar(uint32_t mhz)
{
	return mhz >= 5260 && mhz <= 5720;
}

/* the band of a link that came up: the link's own frequency, else the one the join asked for (0: unknown = 2.4 GHz) */
static uint32_t
ice_b5_band_of(uint32_t status_mhz, uint32_t join_mhz)
{
	uint32_t f = status_mhz != 0 ? status_mhz : join_mhz;

	return f >= 4900 ? 5 : 2;
}

/* a 5 GHz link was lost: failed if it was not up yet, or it is the second loss, or it lived under 60 s */
static int
ice_b5_lost_fails(int was_up, uint32_t losses_so_far, uint64_t lived_ms)
{
	return !was_up || losses_so_far >= 2 || lived_ms < 60000;
}

static uint32_t
ice_b5_pick(uint32_t word, int have5, int sig5, int have24, int sig24, uint32_t cur, uint64_t since_ms, int failed5)
{
	if (word == 0 || !have5 || failed5) {
		return 2;
	}
	if (cur != 0 && since_ms < ICE_B5_HOLD_MS) {
		return cur;
	}
	if (have24 && sig5 + ICE_B5_MARGIN < sig24) {
		return 2;       /* the near 2.4 GHz access point beats a far 5 GHz one */
	}
	return sig5 >= (cur == 5 ? ICE_B5_OFF_DBM : ICE_B5_ON_DBM) ? 5 : 2;
}
/* ICE_B5_END */

static uint32_t w2_b5_test_n(void);       /* P123-K7(d), below */

/*
 * P123-5G: a join on 5 GHz that has become weak is left once. Every 10 s, 30 s after the join, the joined access point's scan
 * entry (fresh: under 15 s old) is read; below -76 dBm three times in a row and a 2.4 GHz access point of the list known at the
 * decision: the station leaves and the next join chooses again (once a start; the loss is not counted as a failed link).
 */
static void
w2_b5_poll(uint64_t now)
{
	static uint64_t next;
	struct nw_wifi_status s;
	struct nw_bss_info *bp;
	int sig = 0, have = 0;

	{       /* P123-K7(d): the test value */
		uint32_t tn = w2_b5_test_n();

		if (tn != 0 && w2_b5_auto && w2.connected && w2.st == W2_NET && w2.b5own && nw_wifi_disconnect != NULL && nw_wifi_scan != NULL) {
			if (w2.b5t == 0 && w2.cur_band == 2 && now - w2.cur_ms >= 60000) {
				w2.b5t = 1;
				w2.b5t_scans = nw_wifi_stats.scans;
				w2.b5t_ms = now;
				printf("icepcie: ath12k: icewifi_5g=%u: test: leaves 2.4 GHz after 60 s for 5 GHz: a scan while connected first\n", tn);
				(void)nw_wifi_scan(NULL, 0);
			} else if (w2.b5t == 1 && nw_wifi_stats.scans > w2.b5t_scans) {
				w2.b5t = 2;
				w2.b5_leaving = 1;
				printf("icepcie: ath12k: icewifi_5g=%u: test: the scan is done: the station leaves and joins at once, with no scan in between\n", tn);
				nw_wifi_disconnect();
			} else if (w2.b5t == 1 && now - w2.b5t_ms > 20000) {
				w2.b5t = 5;
				printf("icepcie: ath12k: icewifi_5g=%u: test: the scan while connected gave no result in 20 s: test dropped\n", tn);
			} else if (w2.b5t == 3 && w2.cur_band == 5 && now - w2.cur_ms >= (uint64_t)tn * 1000) {
				w2.b5t = 4;
				w2.b5_leaving = 1;
				printf("icepcie: ath12k: icewifi_5g=%u: test: leaves 5 GHz after %u s for 2.4 GHz\n", tn, tn);
				nw_wifi_disconnect();
			}
		}
	}
	if (!w2_b5_auto || w2.cur_band != 5 || !w2.connected || w2.st != W2_NET || w2.b5_left || !w2.b5_have24 || w2.wd_asked ||
	    w2.b5t == 3 ||      /* P123-MA-1: the test holds 5 GHz for its N seconds: the weak-signal rule waits */

	    nw_wifi_status_get == NULL || nw_wifi_disconnect == NULL || now < next) {
		return;
	}
	next = now + 10000;
	if (now - w2.cur_ms < ICE_B5_HOLD_MS || (bp = kalloc_data(sizeof(*bp), Z_WAITOK | Z_ZERO)) == NULL) {
		return;
	}
	nw_wifi_status_get(&s);
	for (int i = 0, n = nw_wifi_bss_count(); i < n; i++) {
		if (nw_wifi_bss_get(i, bp) == 0 && memcmp(bp->bssid, s.bssid, 6) == 0 && bp->age_ms < 15000) {
			have = 1;
			sig = bp->signal_dbm;
			break;
		}
	}
	kfree_data(bp, sizeof(*bp));
	if (!have || sig >= ICE_B5_OFF_DBM) {
		w2.b5_low = 0;
		return;
	}
	if (++w2.b5_low >= 3) {
		w2.b5_left = 1;
		w2.b5_leaving = 1;
		w2.wd_asked = 1;
		printf("icepcie: ath12k: icewifi_5g: the 5 GHz access point is heard at %d dBm (below %d for 30 s): the station leaves "
		    "and the next join chooses again (once a start)\n", sig, ICE_B5_OFF_DBM);
		nw_wifi_disconnect();
	}
}

static void
w2_connect_done(int result)
{
	if (w2_closing) {
		return;
	}
	if (result == 0 && w2.left && w2_race()) {
		/* the leave is still in the station's slot, or was replaced there: asked again, served at this step's end */
		if (nw_wifi_disconnect != NULL) {
			nw_wifi_disconnect();
		}
		hakios_iceland_wifimenu_event(1, 6);
		w2.connect_result = 6;
		printf("icepcie: ath12k: icewifi_race=1: a join's end after a leave: not handed to en0, the station leaves "
		    "(%u so far) at %llu ms\n", ++w2.race_stale, lx_now_ms());
		return;
	}
	hakios_iceland_wifimenu_event(1, result);
	w2.connect_result = result;
	printf("icepcie: ath12k: 46cn3a W2 join result %d (%s) at %llu ms\n", result,
	    result == 0 ? "OK" : result == 1 ? "not found" : result == 2 ? "timeout" : result == 3 ? "rejected" :
	    result == 4 ? "bad key" : result == 5 ? "unsupported" : "failed", lx_now_ms());
	if (result == 0) {
		struct nw_wifi_status s;

		nw_wifi_status_get(&s);
		memcpy(w2.mac, s.mac, 6);
		w2.connected = 1;
		if (s.freq_mhz != 0) {
			w2.join_mhz = s.freq_mhz;       /* the link's own frequency (also for a join airportd asked for) */
		}
		w2.cur_band = ice_b5_band_of(s.freq_mhz, w2.join_mhz);     /* P123-5G: the hold and the hysteresis count from here */
		w2.cur_ms = lx_now_ms();
		w2.b5_low = 0;
		if (w2.b5t == 2) {      /* P123-K7(d) */
			w2.b5t = w2.cur_band == 5 ? 3 : 5;
			printf("icepcie: ath12k: icewifi_5g: test: the join after the leave is on %s\n", w2.cur_band == 5 ? "5 GHz" : "2.4 GHz: the test ends");
		} else if (w2.b5t == 4) {
			w2.b5t = 5;
		}
		w2_stage(6);
		if (w2_net()) {
			w2.st = W2_NET;
			hakios_iceland_net_joined(s.mac);
			w2.lease_mark = hakios_iceland_net_leases();    /* WIFI3: a lease after this join makes the budget whole */
			if (w2_dhfix()) {
				uint64_t fo, fi, up;

				w2.dh_ms = lx_now_ms();             /* P123-101: the count of the DHCP questions starts here */
				w2.dh_skip = 0;
				hakios_iceland_net_dhcp(&w2.dh_q, &w2.dh_a, &fo, &fi, &up);
				{       /* CR-3: only the first join of the start has its answers thrown away */
					int eat = w2_dhfix() == 2 && ice_dh_done == 0 && ice_dh_eaten == 0;

					ice_dh_eaten |= eat;
					hakios_iceland_net_dhcp_eat(eat);
				}
			}
			printf("icepcie: ath12k: w3-net W2 the station is handed to en0 (icewifi_net=1): no in-kernel DHCP at %llu ms\n",
			    lx_now_ms());
			return;
		}
		w2.st = 3;
		w2.t = 0;
		w2.tries = 0;
		w2.xid = (uint32_t)mach_absolute_time() ^ 0x4e3a0001u;
	} else {
		if (w2.b5t == 2 || w2.b5t == 4) {
			w2.b5t = 5;     /* P123-K7(d): the test ends */
		}
		if (w2_b5_auto && w2.join_mhz >= 4900) {
			w2.b5_failed = 1;       /* P123-5G: 2.4 GHz for the rest of the start */
		}
		w2.st = 0;                      /* scan again, then try again (at most 3 joins) */
		w2.t = lx_now_ms();
		w2.scan_mark = nw_wifi_stats.scans;
		(void)nw_wifi_scan(NULL, 0);
	}
}

static void
w2_link_lost(int reason)
{
	if (w2_closing) {
		return;
	}
	hakios_iceland_wifimenu_event(2, reason);
	printf("icepcie: ath12k: 46cn3a W2 link lost (reason %d) at %llu ms\n", reason, lx_now_ms());
	if (w2_b5_auto && w2.join_mhz >= 4900 && !w2.b5_leaving) {
		/* P123-5G: a 5 GHz link that is lost counts as failed: on the second loss, within 60 s of its join, or before it was up */
		w2.b5_losses++;
		if (ice_b5_lost_fails(w2.connected, w2.b5_losses, lx_now_ms() - w2.cur_ms)) {
			w2.b5_failed = 1;
		}
	}
	w2.b5_leaving = 0;
	w2.connected = 0;
	if (w2.st == W2_NET) {
		hakios_iceland_net_lost();      /* w3-net: en0's link down; then a scan and the join again (w2_poll, case 0) */
		w2.st = 0;
		if (w2.b5t == 2 && nw_wifi_stats.scans > 0) {   /* P123-K7(d): macOS's order: the scan was done while connected, the join follows at once */
			w2.t = lx_now_ms() - 1500;
			w2.scan_mark = nw_wifi_stats.scans - 1;
		} else {
			w2.t = lx_now_ms();
			w2.scan_mark = nw_wifi_stats.scans;
			(void)nw_wifi_scan(NULL, 0);
		}
	} else if (w2.st < 7) {
		w2.st = 0;
		w2.t = lx_now_ms();
	}
}

/*
 * P123-K6, boot-arg icewifi_cc=auto (default off: only the two capital letters and 0 meant anything before; "auto" was no country):
 * after a scan with no link, the country most access points announce (Country element 7, the two letters) is asked of the firmware
 * (nw_wifi_country, the driver object's WMI_SET_CURRENT_COUNTRY), at most 3 times a start; the domain it confirms then reaches the
 * channels like icewifi_cc's. At least two access points must agree and be more than half of those that announce one; XX and ZZ do not
 * vote. A join waits up to 1 s for the domain to be the asked one. Method: lenzhang WifiReg11d.h (BSD), UniXNU nw_mainline.c (a fact:
 * the strongest access point's country once a start); the vote and the limits are ours.
 */
extern int nw_wifi_country(const uint8_t cc[2]) __attribute__((weak));
extern int nw_wifi_regdomain(uint8_t cc[2]) __attribute__((weak));
static int ice_wcc_auto = -1;

static int
hakios_iceland_wifi_cc_auto(void)
{
	if (ice_wcc_auto < 0) {
		char s[8];

		bzero(s, sizeof(s));
		ice_wcc_auto = PE_parse_boot_arg_str("icewifi_cc", s, sizeof(s)) && strcmp(s, "auto") == 0;
		if (ice_wcc_auto) {
			printf("icepcie: ath12k: icewifi_cc=auto: the country is voted from the access points' Country elements (two agree, more than half), "
			    "asked of the firmware with no link, at most 3 times a start\n");
		}
	}
	return ice_wcc_auto;
}

/* cc: one code per access point (two letters, 0 = none announced). 1 = at least two agree and they are more than half of those that announce one */
static int
ice_cc_vote(const uint8_t (*cc)[2], int n, uint8_t out[2], int *agree, int *voters_out)
{
	int voters = 0, best = 0;

	for (int i = 0; i < n; i++) {
		if (cc[i][0] < 'A' || cc[i][0] > 'Z' || cc[i][1] < 'A' || cc[i][1] > 'Z' || (cc[i][0] == cc[i][1] && (cc[i][0] == 'X' || cc[i][0] == 'Z'))) {
			continue;       /* none announced, or a code no country has (XX, ZZ) */
		}
		voters++;
	}
	for (int i = 0; i < n; i++) {
		int same = 0;

		if (cc[i][0] < 'A' || cc[i][0] > 'Z' || cc[i][1] < 'A' || cc[i][1] > 'Z' || (cc[i][0] == cc[i][1] && (cc[i][0] == 'X' || cc[i][0] == 'Z'))) {
			continue;
		}
		for (int j = 0; j < n; j++) {
			same += cc[j][0] == cc[i][0] && cc[j][1] == cc[i][1];
		}
		if (same > best) {
			best = same;
			out[0] = cc[i][0];
			out[1] = cc[i][1];
		}
	}
	*agree = best;
	*voters_out = voters;
	return best >= 2 && 2 * best > voters;
}

static uint8_t ice_cc_last[2];
static uint64_t ice_cc_ms;      /* when the last country was asked (0: none) */

/* P123-CHIP-3: the firmware's confirmed domain is this country */
static bool
ice_cc_domain_is(const uint8_t *c)
{
	uint8_t d[2];

	return nw_wifi_regdomain != NULL && nw_wifi_regdomain(d) == 1 && d[0] == c[0] && d[1] == c[1];
}

static void
ice_cc_auto(void)
{
	static int asks;
	uint8_t (*cc)[2];
	uint8_t out[2] = { 0, 0 };
	struct nw_bss_info *bp;
	struct nw_wifi_status st;
	int n, m = 0, agree = 0, voters = 0, r;

	if (!hakios_iceland_wifi_cc_auto() || nw_wifi_country == NULL || nw_wifi_bss_count == NULL || nw_wifi_bss_get == NULL || asks >= 3 ||
	    w2.connected || w2.st != 0 || nw_wifi_status_get == NULL) {   /* P123-MA-4: st != 0 = a join (macOS's or ours) is handed over: no country change before it */
		return;
	}
	bzero(&st, sizeof(st));
	nw_wifi_status_get(&st);
	if (st.state >= 3) {
		return;         /* a link (airportd's join, or ours): no country change under it */
	}
	n = nw_wifi_bss_count();
	if (n <= 0 || n > 64) {
		n = n > 64 ? 64 : n;
		if (n <= 0) {
			return;
		}
	}
	bp = kalloc_data(sizeof(*bp), Z_WAITOK | Z_ZERO);
	cc = kalloc_data((size_t)n * 2, Z_WAITOK | Z_ZERO);
	if (bp == NULL || cc == NULL) {
		if (bp != NULL) {
			kfree_data(bp, sizeof(*bp));
		}
		if (cc != NULL) {
			kfree_data(cc, (size_t)n * 2);
		}
		return;
	}
	for (int i = 0; i < n; i++) {
		if (nw_wifi_bss_get(i, bp) != 0 || bp->age_ms > 60000u) {
			continue;
		}
		for (unsigned o = 0; o + 2 <= bp->ie_len && o + 2u + bp->ie[o + 1] <= bp->ie_len; o += 2u + bp->ie[o + 1]) {
			if (bp->ie[o] == 7 && bp->ie[o + 1] >= 2) {
				cc[m][0] = bp->ie[o + 2];
				cc[m][1] = bp->ie[o + 3];
				break;
			}
		}
		m++;
	}
	if (ice_cc_vote((const uint8_t (*)[2])cc, m, out, &agree, &voters) &&
	    (out[0] != ice_cc_last[0] || out[1] != ice_cc_last[1] || !ice_cc_domain_is(out))) {   /* P123-CHIP-3: a code asked but never confirmed is asked again (<= 3 asks) */
		r = nw_wifi_country(out);
		if (r == 0 || r == 1) {
			ice_cc_last[0] = out[0];
			ice_cc_last[1] = out[1];
			asks++;
			if (r == 0) {
				ice_cc_ms = lx_now_ms();
			}
		}
		printf("icepcie: ath12k: icewifi_cc: auto: %d of %d access points announce %c%c (%d heard): asked of the firmware (%d of 3), result %d\n",
		    agree, voters, out[0], out[1], m, asks, r);
	}
	kfree_data(bp, sizeof(*bp));
	kfree_data(cc, (size_t)n * 2);
}

/* a join waits (at most 1 s) until the firmware's domain is the one asked */
static int
ice_cc_wait(void)
{
	uint8_t d[2];
	uint64_t now = lx_now_ms();

	if (ice_cc_ms == 0 || now - ice_cc_ms >= 1000) {
		return 0;
	}
	if (nw_wifi_regdomain != NULL && nw_wifi_regdomain(d) == 1 && d[0] == ice_cc_last[0] && d[1] == ice_cc_last[1]) {
		return 0;
	}
	return 1;
}

static void
w2_scan_done(void)
{
	hakios_iceland_wifimenu_event(0, 0);
	ice_cc_auto();   /* P123-K6 */
}

/*
 * w3-net, boot-arg icewifi_band=2 (2.4 GHz), 5 (5 GHz) or 0 (any band, the strongest): which band W2 prefers. With the
 * word on the line, that is the owner's choice and nothing below it decides. Absent: icewifi_5g=1 (P123-5G; built in =0 until
 * one RAM start has shown 5 GHz) chooses the band for each join by the signal (ice_b5_pick); icewifi_5g=0 = 2.4 GHz only with
 * icewifi_net=1, else any band, with the same radio calls at the same times as before this word existed.
 * With the preference, three scans look for the asked band before any band is taken.
 * Why 2.4 GHz was the default: run w3-net-2 (15 Nov) joined 5180 MHz (VHT, 80 MHz, -75 dBm) and its unicast frames were
 * never acknowledged (TQM release reason CMD_REMOVE_TX 45; none on 2462 MHz): no DNS answer. That was blamed on the 5 GHz
 * band and the default was set "until 5 GHz transmission is understood". Run cwifi6 (16 Dec) joined 5180 MHz (VHT, 80 MHz,
 * -74 dBm) with icewifi_band=5: DHCP ACK, 30 of 30 pings, 17 / 31 Mbit/s. That run was before the join change of 16 Dec and had
 * icewifi_cc on the line, and 17 / 31 Mbit/s is slower than 2.4 GHz is today: it shows that a 5 GHz join was possible with the
 * power repair, not that today's driver joins 5 GHz. It never has since: icewifi_5g stays 0 until one RAM start has shown it.
 */
static uint32_t
w2_b5_word(void)
{
	uint32_t v = 0;

	(void)PE_parse_boot_argn("icewifi_5g", &v, sizeof(v));     /* built in =0 until one RAM start has shown 5 GHz; 1 = on */
	return v != 0;
}

/*
 * P123-K7(d), test value icewifi_5g=N with N >= 60 (any other non-zero value is the plain =1): 60 s after OUR OWN join on 2.4 GHz, the station
 * changes to the list's 5 GHz access point at any signal in macOS's order: a scan while connected, a leave, the join at once with no scan in
 * between (the virtual device and the old join rate are kept: the case the driver object's basic-rate repair is for, tested with nobody).
 * It stays N s on 5 GHz, then leaves the normal way and joins 2.4 GHz. Both leaves set b5_leaving: nothing counts as a failed link. Once a
 * start. Off: icewifi_5g=0, =1 or no word. Lines: "icewifi_5g=N: test: ...".
 */
static uint32_t
w2_b5_test_n(void)
{
	static uint32_t n = 0xffffffffu;

	if (n == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_5g", &v, sizeof(v));
		n = v >= 60 ? v : 0;
		if (n != 0) {
			printf("icepcie: ath12k: icewifi_5g=%u: test value: after our own join on 2.4 GHz the station changes to 5 GHz at any signal after 60 s "
			    "(macOS's order: scan while connected, leave, join at once) and back to 2.4 GHz after %u s\n", n, n);
		}
	}
	return n;
}

/*
 * P123-5G-air: airportd's join names the network only (name, "access point any": p2 of 22 Dec, "join (airportd's): ... access point
 * any"), and the driver then takes the strongest access point of that name, which is the 2.4 GHz one when it is the nearer. With
 * icewifi_5g=1 (and no icewifi_band) the same band choice as W2's own join (ice_b5_pick) decides for it: when it says 5 GHz the
 * strongest 5 GHz access point of that name is returned and the join is made with its address. Returns 1 and the address, else 0
 * (the join stays as airportd asked). One line at each change; no name, no address in it.
 */
int hakios_iceland_b5_pick_ap(const uint8_t *ssid, size_t len, uint8_t *bssid_out, uint32_t *mhz_out, struct nw_bss_info *bp);
void hakios_iceland_b5_air_failed(void);
static uint32_t w2_band(void);

/* AV-5: the shape of an entry's security: bit 0 privacy, bit 1 an RSN element (48), bit 2 a WPA element (vendor 00:50:f2 type 1) */
static int
ice_b5_sec(const struct nw_bss_info *b)
{
	int v = (b->caps & 0x10) ? 1 : 0;

	for (unsigned o = 0; o + 2 <= b->ie_len && o + 2 + b->ie[o + 1] <= b->ie_len; o += 2 + b->ie[o + 1]) {
		if (b->ie[o] == 48) {
			v |= 2;
		} else if (b->ie[o] == 221 && b->ie[o + 1] >= 4 && b->ie[o + 2] == 0x00 && b->ie[o + 3] == 0x50 && b->ie[o + 4] == 0xf2 &&
		    b->ie[o + 5] == 1) {
			v |= 4;
		}
	}
	return v;
}

int
hakios_iceland_b5_pick_ap(const uint8_t *ssid, size_t len, uint8_t *bssid_out, uint32_t *mhz_out, struct nw_bss_info *bp)
{
	static uint32_t said;
	uint32_t bandarg = 0, pick, f5 = 0;
	int have5 = 0, sig5 = -128, have24 = 0, sig24 = -128, n;
	uint8_t a5[6] = { 0 };
	int sec_first = -1, sec5 = -1;       /* P123-5G-fix3 (AV-5): the security shape of the first entry of the name and of the 5 GHz one */

	if (!w2_b5_word() || PE_parse_boot_argn("icewifi_band", &bandarg, sizeof(bandarg)) || len == 0 || len > 32 ||
	    nw_wifi_bss_count == NULL || nw_wifi_bss_get == NULL) {
		return 0;
	}
	(void)w2_band();              /* says the icewifi_5g=1 line once, also when W2 never joins */
	n = nw_wifi_bss_count();      /* bp: the caller's scratch record (wm_join holds a lock: no allocation here) */
	for (int i = 0; i < n; i++) {
		if (nw_wifi_bss_get(i, bp) != 0 || bp->ssid_len != len || memcmp(bp->ssid, ssid, len) != 0 || bp->age_ms > 60000u) {
			continue;       /* P123-5G-fix3 (AV-5): an entry older than 60 s does not count */
		}
		if (sec_first < 0) {
			sec_first = ice_b5_sec(bp);
		}
		if (bp->freq_mhz >= 4900 && bp->freq_mhz < 5900 && !ice_b5_radar(bp->freq_mhz)) {
			if (!have5 || bp->signal_dbm > sig5) {
				sec5 = ice_b5_sec(bp);
				have5 = 1;
				sig5 = bp->signal_dbm;
				f5 = bp->freq_mhz;
				memcpy(a5, bp->bssid, 6);
			}
		} else if (bp->freq_mhz >= 2400 && bp->freq_mhz < 2500 && (!have24 || bp->signal_dbm > sig24)) {
			have24 = 1;
			sig24 = bp->signal_dbm;
		}
	}
	pick = ice_b5_pick(1, have5, sig5, have24, sig24, 0, 0, w2.b5_failed);
	if (pick == 5 && sec5 != sec_first) {
		pick = 2;       /* AV-5: another security than the first entry of the name: no pick, airportd's join stays as asked */
		printf("icepcie: ath12k: icewifi_5g: airportd's join: the 5 GHz entry has another security than the name's first entry: no pick\n");
	}
	if (said != pick + 1) {
		said = pick + 1;
		printf("icepcie: ath12k: icewifi_5g: airportd's join names the network only: %s (5 GHz %s%s; 2.4 GHz %s)\n",
		    pick == 5 ? "the 5 GHz access point is chosen" : "the strongest access point stays (2.4 GHz)",
		    have5 ? "heard" : "not heard", w2.b5_failed ? ", a 5 GHz join failed before" : "", have24 ? "heard" : "not heard");
		if (have5) {
			printf("icepcie: ath12k: icewifi_5g: airportd's join: 5 GHz at %d dBm, 2.4 GHz at %d dBm (needs %d, within %d dB)\n", sig5,
			    have24 ? sig24 : -128, ICE_B5_ON_DBM, ICE_B5_MARGIN);
		}
	}
	if (pick != 5) {
		return 0;
	}
	memcpy(bssid_out, a5, 6);
	*mhz_out = f5;
	return 1;
}

/* a join made with the 5 GHz choice above failed, or airportd had to join again within 60 s: 2.4 GHz for the rest of the start */
void
hakios_iceland_b5_air_failed(void)
{
	if (!w2.b5_failed) {
		w2.b5_failed = 1;
		printf("icepcie: ath12k: icewifi_5g: airportd's 5 GHz join failed or was repeated within 60 s: 2.4 GHz for the rest of the start\n");
	}
}

static uint32_t
w2_band(void)
{
	static uint32_t band;
	static bool read;

	if (!read) {
		read = true;
		if (!PE_parse_boot_argn("icewifi_band", &band, sizeof(band))) {
			band = w2_net() ? 2 : 0;
			if (band == 2 && w2_b5_word()) {
				w2_b5_auto = true;
				w2.band_pick = 2;
				printf("icepcie: ath12k: icewifi_5g=1: the join takes 5 GHz at %d dBm or better (kept down to %d dBm, %u s hold), "
				    "else 2.4 GHz; one failed 5 GHz join = 2.4 GHz for the rest of the start\n", ICE_B5_ON_DBM, ICE_B5_OFF_DBM,
				    ICE_B5_HOLD_MS / 1000);
			} else if (band == 2) {
				printf("icepcie: ath12k: icewifi_5g=0: the join prefers 2.4 GHz only, as before\n");
			}
		} else if (band != 2 && band != 5) {
			band = 0;
		}
		if (band != 0 && !w2_b5_auto) {
			printf("icepcie: ath12k: w3-net W2 icewifi_band=%u: the join prefers %s\n", band, band == 2 ? "2.4 GHz" : "5 GHz");
		}
	}
	return w2_b5_auto ? w2.band_pick : band;
}

static bool
w2_band_ok(uint32_t mhz)
{
	return w2_band() == 2 ? mhz >= 2400 && mhz < 2500 :
	    w2_band() == 5 ? mhz >= 4900 && mhz < 5900 && !(w2_b5_auto && ice_b5_radar(mhz)) : true;
}

/*
 * INST17R4 (16 Dec 2026, cwifi5), only with icewifi_cc on the line: what each scanned network of the private list looks like, once
 * a scan (freq, signal, HE / VHT / EHT, the last two bytes of the BSSID; no name, no full address), and at the join the channel
 * the beacon itself names (the DS parameter set, else the HT operation's primary) against the frequency it was heard on.
 * cwifi5 could not tell the router from an extender, nor whether a BSS heard on a channel is on it. Method: yzddmr6/
 * onepluspad-2pro-macos WifiWmi.h:915-925 (the channel from the DS set, then the HT primary; BSD-2-Clause-Patent): the idea
 * only, written here. Log only: nothing in the join changes.
 */
static const uint8_t *
w2_bss_ie(const struct nw_bss_info *b, uint8_t id, uint8_t ext, uint8_t *len)
{
	uint32_t n = b->ie_len > sizeof(b->ie) ? (uint32_t)sizeof(b->ie) : b->ie_len;

	for (uint32_t i = 0; i + 2 <= n;) {
		uint32_t l = b->ie[i + 1];

		if (i + 2 + l > n) {
			break;
		}
		if (b->ie[i] == id && (id != 255 || (l >= 1 && b->ie[i + 2] == ext))) {
			*len = (uint8_t)l;
			return &b->ie[i + 2];
		}
		i += 2 + l;
	}
	return NULL;
}

/* the frequency the beacon names (0: none): DS parameter set (3), else the HT operation's primary channel (61) */
static uint32_t
w2_bss_named_mhz(const struct nw_bss_info *b, uint32_t *ch_out)
{
	uint8_t l = 0, ch = 0;
	const uint8_t *p = w2_bss_ie(b, 3, 0, &l);

	if (p != NULL && l >= 1) {
		ch = p[0];
	} else if ((p = w2_bss_ie(b, 61, 0, &l)) != NULL && l >= 1) {
		ch = p[0];
	}
	*ch_out = ch;
	return ch == 0 ? 0 : ch <= 13 ? 2407 + 5 * (uint32_t)ch : ch == 14 ? 2484 : 5000 + 5 * (uint32_t)ch;
}

static void
w2_cc_bss_line(const struct nw_bss_info *b, int i, int rec, uint32_t scan)
{
	uint8_t l = 0;
	uint32_t ch = 0, named = w2_bss_named_mhz(b, &ch);

	printf("icepcie: ath12k: icewifi_cc: scan %u: private list network %d: bss %d: %u MHz, %d dBm, HT %s VHT %s HE %s EHT %s, "
	    "bssid ..:%02x:%02x, beacon names channel %u (%u MHz)%s, age %u ms\n", scan, rec + 1, i, b->freq_mhz, b->signal_dbm,
	    w2_bss_ie(b, 45, 0, &l) != NULL ? "yes" : "no", w2_bss_ie(b, 191, 0, &l) != NULL ? "yes" : "no",
	    w2_bss_ie(b, 255, 35, &l) != NULL ? "yes" : "no", w2_bss_ie(b, 255, 108, &l) != NULL ? "yes" : "no",
	    b->bssid[4], b->bssid[5], ch, named, named != 0 && named != b->freq_mhz ? " (NOT the heard frequency)" : "", b->age_ms);
}

/* the join: a scanned network whose SSID hashes to a record of fw/wifi-pmk.bin */
static void
w2_join_b(struct nw_bss_info *bp)
{
	uint64_t size = 0;

	w2.b5own = 1;                           /* P123-MA-2: our own join */
	int disk = -1, best = -1, n = nw_wifi_bss_count(), rec = -1;
	int8_t best_sig = -128;
	int8_t recsig[8] = { -128, -128, -128, -128, -128, -128, -128, -128 };     /* P123-100: each record's strongest access point */
#if defined(XNU_TARGET_OS_OSX)
	/* macOS has no md1: the same records come from the private build's pack (hakios_iceland_pcie.c), or not at all */
	const uint8_t *d = hakios_iceland_wifi_blob("wifi-pmk.bin", &size);
#else
	const uint8_t *d = redwood_image_file("fw", "wifi-pmk.bin", &size, &disk);
#endif
	char hex[65];

	if (d == NULL || size < 36 || size % 36) {
		printf("icepcie: ath12k: 46cn3a W2 STOP: fw/wifi-pmk.bin not in md1 (or not 36 B records)\n");
		w2.st = 7;
		return;
	}
	{
		uint8_t ccv[2];

		if (hakios_iceland_wifi_cc(ccv) != 0) {   /* INST17R4: icewifi_cc only: every network of the private list, once a scan */
			for (int i = 0; i < n; i++) {
				if (nw_wifi_bss_get(i, bp) != 0 || bp->ssid_len == 0 || bp->ssid_len > 32) {
					continue;
				}
				uint32_t h = w2_fnv(bp->ssid, bp->ssid_len);

				for (uint64_t o = 0; o + 36 <= size; o += 36) {
					uint32_t r = d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24;

					if (r == h) {
						w2_cc_bss_line(bp, i, (int)(o / 36), nw_wifi_stats.scans);
						break;
					}
				}
			}
		}
	}
	(void)w2_band();
	if (w2_b5_auto) {
		/* P123-5G: the strongest access point of the private list on each band decides the band of this join */
		int have5 = 0, sig5 = -128, have24 = 0, sig24 = -128;
		uint32_t pick;
		uint64_t since = lx_now_ms() - w2.cur_ms;

		for (int i = 0; i < n; i++) {
			int is5, is24;

			if (nw_wifi_bss_get(i, bp) != 0 || bp->ssid_len == 0 || bp->ssid_len > 32 || bp->age_ms > 60000u) {
				continue;       /* P123-5G-fix3 (AV-5): an entry older than 60 s does not count */
			}
			is5 = bp->freq_mhz >= 4900 && bp->freq_mhz < 5900 && !ice_b5_radar(bp->freq_mhz);
			is24 = bp->freq_mhz >= 2400 && bp->freq_mhz < 2500;
			if (!is5 && !is24) {
				continue;
			}
			uint32_t h = w2_fnv(bp->ssid, bp->ssid_len);

			for (uint64_t o = 0; o + 36 <= size; o += 36) {
				uint32_t r = d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24;

				if (r != h) {
					continue;
				}
				if (is5 && (!have5 || bp->signal_dbm > sig5)) {
					have5 = 1;
					sig5 = bp->signal_dbm;
				}
				if (is24 && (!have24 || bp->signal_dbm > sig24)) {
					have24 = 1;
					sig24 = bp->signal_dbm;
				}
			}
		}
		pick = ice_b5_pick(1, have5, sig5, have24, sig24, w2.cur_band, since, w2.b5_failed);
		w2.b5_have24 = have24;
		if (w2.b5t == 2 && have5) {     /* P123-K7(d): the test leaves for 5 GHz at any signal, and back to 2.4 GHz after its time */
			pick = 5;
		} else if (w2.b5t == 4) {
			pick = 2;
		}
		if (pick != w2.b5_said) {
			w2.b5_said = pick;
			if (w2.b5_failed) {
				printf("icepcie: ath12k: icewifi_5g: join band 2.4 GHz (a 5 GHz join failed before)\n");
			} else if (!have5) {
				printf("icepcie: ath12k: icewifi_5g: join band 2.4 GHz (5 GHz not heard)\n");
			} else {
				printf("icepcie: ath12k: icewifi_5g: join band %s (5 GHz heard at %d dBm; needs %d, kept to %d, and within %d dB of 2.4 GHz%s)\n",
				    pick == 5 ? "5 GHz" : "2.4 GHz", sig5, ICE_B5_ON_DBM, ICE_B5_OFF_DBM, ICE_B5_MARGIN,
				    have24 ? "" : " (none heard)");
			}
		}
		w2.band_pick = pick;
	}
	for (int pass = w2_band() ? 0 : 1; pass < 2 && best < 0; pass++) {
		/* icewifi_band: pass 0 takes only the asked band; pass 1 (or no icewifi_band) any band */
		for (int i = 0; i < n; i++) {
			if (nw_wifi_bss_get(i, bp) != 0 || bp->ssid_len == 0 || bp->ssid_len > 32 ||
			    (pass == 0 && !w2_band_ok(bp->freq_mhz))) {
				continue;
			}
			uint32_t h = w2_fnv(bp->ssid, bp->ssid_len);

			for (uint64_t o = 0; o + 36 <= size; o += 36) {
				uint32_t r = d[o] | (uint32_t)d[o + 1] << 8 | (uint32_t)d[o + 2] << 16 | (uint32_t)d[o + 3] << 24;

				if (r == h && o / 36 < 8 && bp->signal_dbm > recsig[o / 36]) {
					recsig[o / 36] = bp->signal_dbm;
				}
				if (r == h && (best < 0 || bp->signal_dbm > best_sig)) {
					best = i;
					best_sig = bp->signal_dbm;
					rec = (int)(o / 36);
				}
			}
		}
		if (pass == 0 && best < 0 && w2.scans_asked < 3) {
			printf("icepcie: ath12k: w3-net W2 icewifi_band=%u: no network of the private list on that band among %d "
			    "scanned (scan %u): scanning again\n", w2_band(), n, w2.scans_asked);
			w2.scans_asked++;
			w2.scan_mark = nw_wifi_stats.scans;
			(void)nw_wifi_scan(NULL, 0);
			w2.t = lx_now_ms();
			return;
		}
	}
	if (best < 0) {
		printf("icepcie: ath12k: 46cn3a W2 no network of the private list among %d scanned (scan %u): scanning again\n", n,
		    w2.scans_asked);
		if (w2.scans_asked++ < 6) {
			w2.scan_mark = nw_wifi_stats.scans;
			(void)nw_wifi_scan(NULL, 0);
		} else {
			w2.st = 7;
		}
		w2.t = lx_now_ms();
		return;
	}
	(void)nw_wifi_bss_get(best, bp);
	for (int i = 0; i < 32; i++) {
		static const char x[] = "0123456789abcdef";
		uint8_t v = d[(uint64_t)rec * 36 + 4 + (uint64_t)i];

		hex[2 * i] = x[v >> 4];
		hex[2 * i + 1] = x[v & 15];
	}
	hex[64] = 0;
	w2_stage(5);
	printf("icepcie: ath12k: 46cn3a W2 joining network %d of the private list: %u MHz, signal %d dBm, %u networks seen (join %d)\n",
	    rec + 1, bp->freq_mhz, bp->signal_dbm, n, w2.joins + 1);
	if (size / 36 > 1) {
		/*
		 * P123-100: with more than one network in the private list the strongest access point of any of them is joined (the
		 * near one, not the far one). One line a join, only then, in one printf: how many networks, the band, and how each was
		 * heard on that band. Numbers only, no name.
		 */
		char nl[160];
		size_t o = 0;

		nl[0] = 0;
		for (uint64_t k = 0; k < size / 36 && k < 8 && o < sizeof(nl); k++) {
			if (recsig[k] == -128) {
				o += (size_t)snprintf(nl + o, sizeof(nl) - o, " network %llu not heard;", k + 1);
			} else {
				o += (size_t)snprintf(nl + o, sizeof(nl) - o, " network %llu %d dBm;", k + 1, recsig[k]);
			}
		}
		printf("icepcie: ath12k: icewifi_nets: %llu networks in the private list; network %d chosen on %s (%u MHz); "
		    "strongest heard there:%s\n", size / 36, rec + 1, bp->freq_mhz >= 4900 ? "5 GHz" : "2.4 GHz", bp->freq_mhz, nl);
	}
	{
		uint8_t ccv[2];

		if (hakios_iceland_wifi_cc(ccv) != 0) {   /* INST17R4: icewifi_cc only: the channel the beacon itself names */
			uint32_t ch = 0, named = w2_bss_named_mhz(bp, &ch);

			printf("icepcie: ath12k: icewifi_cc: join %d: heard on %u MHz, the beacon names channel %u (%u MHz)%s\n", w2.joins + 1,
			    bp->freq_mhz, ch, named, named == 0 ? " (no DS / HT element)" : named == bp->freq_mhz ? ": the same" : ": NOT the heard frequency");
		}
	}
	w2.joins++;
	w2.st = 1;
	w2.t = lx_now_ms();
	w2.left = 0;                            /* WIFIRACE: a new join: a leave before it is not this join's */
	w2.join_mhz = bp->freq_mhz;
	/* icewifi_band: the access point chosen here, not the driver's own pick of the strongest of that name (any band) */
	(void)nw_wifi_connect(bp->ssid, bp->ssid_len, w2_band() ? bp->bssid : NULL, hex, 64);
	bzero(hex, sizeof(hex));
	bzero(bp, sizeof(*bp));
}

/* gain W2 (icewifi_ie): the record is 1536 B of information elements now: a heap place, not 1.1 KB more __DATA */
static void
w2_join(void)
{
	struct nw_bss_info *bp = kalloc_data(sizeof(*bp), Z_WAITOK | Z_ZERO);

	if (bp == NULL) {
		return;
	}
	w2_join_b(bp);
	kfree_data(bp, sizeof(*bp));
}

static void
w2_summary(const char *why)
{
	char tx[200];

	tx[0] = 0;
	if (nw_wifi_tx_reasons != NULL) {
		nw_wifi_tx_reasons(tx, sizeof(tx));
	}
	printf("icepcie: ath12k: 46cn3a summary (%s): furthest stage %d (%s); driver stage %u, scans %u, networks %u, last error %d; "
	    "joins %d (result %d); rx %u (IPv4 %u, ARP %u, broadcast %u, DHCP %u); tx %u queued, %u refused; ping %u of %u\n",
	    why, w2.stage, w2_names[w2.stage], nw_wifi_stats.stage, nw_wifi_stats.scans, nw_wifi_stats.bss_seen,
	    nw_wifi_stats.last_err, w2.joins, w2.connect_result, w2.rx, w2.rx_ip, w2.rx_arp, w2.rx_bcast, w2.rx_dhcp, w2.tx,
	    w2.tx_fail, w2.ping_ok, w2.ping_sent);
	printf("icepcie: ath12k: 46cn3a tx completions: %s\n", tx);
}

/* once per driver loop pass */
static void
w2_poll(void)
{
	uint64_t now = lx_now_ms();
	uint32_t s = nw_wifi_stats.stage;
	int menu = hakios_iceland_wifimenu_poll();

	/* icewifi_menu: 2 the association was left (airportd's leave, or before airportd's join), 1 airportd's join went out */
	if (menu & 2) {
		if (w2.st == W2_NET) {
			hakios_iceland_net_lost();
		}
		w2.connected = 0;
		w2.st = 0;
		w2.t = now;
		w2.left = 1;                    /* WIFIRACE: until the next join is handed to the station */
	}
	if (menu & 1) {
		if (w2.st == W2_NET) {
			hakios_iceland_net_lost();      /* airportd's own join after our repair's leave: en0's link goes down first */
		}
		w2.st = 1;
		w2.t = now;
		w2.left = 0;
		w2.b5own = 0;                   /* P123-MA-2: airportd's join: the test leaves it alone */
		w2.join_mhz = 0;                /* P123-5G: airportd's join: the frequency is read when it ends */
		if (w2_race()) {
			w2.connected = 0;       /* WIFIRACE: airportd's join begins: the old association is gone */
		}
	}
	if (menu == 0) {
		w2_rxwd_poll(now);              /* WIFI3: before WIFIRACE 2, which would say the station's leave its own way */
		w2_b5_poll(now);
	}
	if (w2_race() && menu == 0 && w2.connected && nw_wifi_status_get != NULL) {
		/* WIFIRACE 2: joined here, but the station is not up (6 = NW_STA_UP): a link lost without its event */
		struct nw_wifi_status rs;

		nw_wifi_status_get(&rs);
		if (rs.state != 6) {
			printf("icepcie: ath12k: icewifi_race=1: joined, but the station has no association (state %u): the link "
			    "is lost, joining again (%u so far)\n", rs.state, ++w2.race_lost);
			w2_link_lost(0);
		}
	}
	if (s >= 3) {
		w2_stage(2);
	}
	if (s >= 4) {
		w2_stage(3);
	}
	if (nw_wifi_stats.scans >= 1) {
		w2_stage(4);
	}
	if (!hakios_iceland_peach(0x20) || w2.summary_done || w2_ios_owns()) {
		return;
	}
	if (w2.st >= 1 && w2.st <= 6 && now - w2.sec_t >= 1000 && w2.sec_lines < 90) {
		/* 46cn4e: from the join to the pings, once a second (at most 90 lines): rx by class, tx, the driver's tx
		 * completion reasons (release source / status / queue manager) */
		char tr[160];

		tr[0] = 0;
		if (nw_wifi_tx_reasons != NULL) {
			nw_wifi_tx_reasons(tr, sizeof(tr));
		}
		printf("icepcie: ath12k: 46cn4e W2 second (st %d): rx ucast %u mcast %u bcast %u eapol %u arp %u ipv4 %u udp %u dhcp %u "
		    "other %u; tx %u fail %u; frames %u beacons %u; tx completions: %s\n", w2.st, w2.c_ucast, w2.c_mcast, w2.c_bcast,
		    w2.c_eapol, w2.c_arp, w2.c_ip, w2.c_udp, w2.c_dhcp, w2.c_other, w2.tx, w2.tx_fail, nw_wifi_stats.frames,
		    nw_wifi_stats.beacons, tr);
		w2.c_ucast = w2.c_mcast = w2.c_bcast = w2.c_eapol = w2.c_arp = w2.c_ip = w2.c_udp = w2.c_dhcp = w2.c_other = 0;
		w2.sec_t = now;
		w2.sec_lines++;
	}
	switch (w2.st) {
	case 0:         /* waiting for a finished scan */
		if (nw_wifi_stats.scans > w2.scan_mark && now - w2.t >= 1500 && w2.joins - w2.join_base < (w2_net() ? 12 : 3) &&
		    !hakios_iceland_wifimenu_holds() && !ice_cc_wait()) {    /* icewifi_menu: airportd's join first; this one is the fallback */
			w2_join();
		}
		break;
	case 1:         /* the station joins; connect_done moves on */
		if (now - w2.t > 30000) {
			printf("icepcie: ath12k: 46cn3a W2 join gave no result in 30 s\n");
			if (w2_b5_auto && w2.join_mhz >= 4900) {
				w2.b5_failed = 1;       /* P123-5G: 2.4 GHz for the rest of the start */
			}
			w2.st = 0;
			w2.t = now;
			w2.scan_mark = nw_wifi_stats.scans;
			(void)nw_wifi_scan(NULL, 0);
		}
		break;
	case 3:         /* DISCOVER */
	case 4:         /* REQUEST */
		if (w2.t == 0 || now - w2.t >= 3000) {
			if (w2.tries++ >= 10) {
				printf("icepcie: ath12k: 46cn3a W2 no DHCP %s after 10 tries\n", w2.st == 3 ? "OFFER" : "ACK");
				w2.st = 7;
				break;
			}
			w2_dhcp_send(w2.st == 3 ? 1 : 3);
			w2.t = now;
		}
		break;
	case 5:         /* ARP for the gateway */
		if (w2.t == 0 || now - w2.t >= 1000) {
			if (w2.tries++ >= 8) {
				printf("icepcie: ath12k: 46cn3a W2 the gateway never answered ARP\n");
				w2.st = 7;
				break;
			}
			w2_arp_send(1, w2_bcast, w2.gw_ip);
			w2.t = now;
		}
		break;
	case 6:         /* five pings, one a second */
		if (w2.t == 0 || now - w2.t >= 1000) {
			if (w2.ping_sent >= 5) {
				w2.st = 7;
				break;
			}
			w2_ping_send();
			w2.t = now;
		}
		break;
	default:
		break;
	}
	if (w2.st == 7 && !w2.summary_done) {
		w2.summary_done = 1;
		printf("icepcie: ath12k: 46cn3a %s\n", w2.ping_ok ? "PASS: lease + gateway ping" : "W2 ended before a gateway ping");
		w2_summary("W2 done");
	}
}

/* 46cn4a A1 / C: counters since the last summary, every 10 s (only the moving ones) */
static void
om_summary(void)
{
	static unsigned int ext[16], extp[16], extw[16], svc[16], rx[16], tx[16], calls[64], hist[6];
	char b[400];
	int o;

	if (&nw_wifi_om_ext[0] == NULL || &nw_wifi_om_irq_calls[0] == NULL || hakios_icequiet(ICEQUIET_WIFI)) {
		return;
	}
	o = snprintf(b, sizeof(b), "ext-irq/poll/work by group:");
	for (int g = 0; g < 16; g++) {
		if (nw_wifi_om_ext[g] != ext[g] || nw_wifi_om_ext_poll[g] != extp[g]) {
			o += snprintf(b + o, sizeof(b) - o, " g%d %u/%u/%u", g, nw_wifi_om_ext[g] - ext[g], nw_wifi_om_ext_poll[g] - extp[g],
			    nw_wifi_om_ext_work[g] - extw[g]);
		}
		ext[g] = nw_wifi_om_ext[g];
		extp[g] = nw_wifi_om_ext_poll[g];
		extw[g] = nw_wifi_om_ext_work[g];
	}
	printf("icepcie: ath12k: 46cn4a 10s %s\n", b);
	o = snprintf(b, sizeof(b), "ce service/rx/tx:");
	for (int c = 0; c < 16; c++) {
		if (nw_wifi_om_ce_svc[c] != svc[c]) {
			o += snprintf(b + o, sizeof(b) - o, " ce%d %u/%u/%u", c, nw_wifi_om_ce_svc[c] - svc[c], nw_wifi_om_ce_rx[c] - rx[c],
			    nw_wifi_om_ce_tx[c] - tx[c]);
		}
		svc[c] = nw_wifi_om_ce_svc[c];
		rx[c] = nw_wifi_om_ce_rx[c];
		tx[c] = nw_wifi_om_ce_tx[c];
	}
	printf("icepcie: ath12k: 46cn4a 10s %s\n", b);
	o = snprintf(b, sizeof(b), "handler calls by vector:");
	for (int i = 0; i < 64 && o < (int)sizeof(b) - 24; i++) {
		if (nw_wifi_om_irq_calls[i] != calls[i]) {
			o += snprintf(b + o, sizeof(b) - o, " %u%s %u", nw_wifi_om_irq_num[i], nw_wifi_om_irq_dp[i] ? "dp" : "",
			    nw_wifi_om_irq_calls[i] - calls[i]);
		}
		calls[i] = nw_wifi_om_irq_calls[i];
	}
	printf("icepcie: ath12k: 46cn4a 10s %s\n", b);
	printf("icepcie: ath12k: 46cn4a 10s step us <50 %u <200 %u <1000 %u <5000 %u <20000 %u more %u (max %llu); wmi cmds %u events %u "
	    "quiet %u; log lines held back %u\n", nw_wifi_om_step_hist[0] - hist[0], nw_wifi_om_step_hist[1] - hist[1],
	    nw_wifi_om_step_hist[2] - hist[2], nw_wifi_om_step_hist[3] - hist[3], nw_wifi_om_step_hist[4] - hist[4],
	    nw_wifi_om_step_hist[5] - hist[5], nw_wifi_om_step_max, nw_wifi_om_cmds, nw_wifi_om_evts, nw_wifi_om_quiet, om_lim_total);
	for (int i = 0; i < 6; i++) {
		hist[i] = nw_wifi_om_step_hist[i];
	}
}

static void
om_timeline(const char *when)
{
	char b[400];
	int o = 0, k = 0;

	for (unsigned i = 0; i < OM_TL_N; i++) {
		if (om_tl_ms[i] == 0) {
			continue;
		}
		o += snprintf(b + o, sizeof(b) - o, " %s %llu", om_tl_pat[i].name, om_tl_ms[i]);
		if (++k == 6) {
			printf("icepcie: ath12k: 46cn4a timeline (%s, ms):%s\n", when, b);
			o = k = 0;
		}
	}
	if (k) {
		printf("icepcie: ath12k: 46cn4a timeline (%s, ms):%s\n", when, b);
	}
	o = snprintf(b, sizeof(b), "station stages:");
	for (int s = 1; s < (int)(sizeof(w2.stage_ms) / sizeof(w2.stage_ms[0])); s++) {
		if (w2.stage_ms[s]) {
			static const char *const sn[11] = { "", "drv", "radio", "iface", "scan", "found", "joined", "offer", "ack", "arp",
				                            "ping" };
			o += snprintf(b + o, sizeof(b) - o, " %d-%s %llu", s, sn[s], w2.stage_ms[s]);
		}
	}
	printf("icepcie: ath12k: 46cn4a timeline (%s, ms): %s; never seen:%s%s%s%s\n", when, b,
	    om_tl_ms[9] ? "" : " wmi-ready", om_tl_ms[12] ? "" : " first-scan", om_tl_ms[7] ? "" : " htt-connect-resp",
	    om_tl_ms[1] ? "" : " mhi-mission");
}

/*
 * CHK W1, boot-arg icewifi_idle=1 (default 0: IOSleep(1) whenever the pump had nothing to do, as before): the adaptive wait of
 * UniXNU-caihong 9977d5de package/PadWifiRuntime.cpp:236-262 (BSD-2-Clause-Patent). 1 ms while anything moves; en0's link up
 * and quiet for 32 ms: 4 ms; no link and quiet for 128 ms: 16 ms. A frame en0 hands the station (hakios_iceland_net.c,
 * hakios_iceland_wifi_kick) ends the wait at once. One line when it starts, a count every 60 s.
 */
#include <kern/sched_prim.h>        /* CHK W1: assert_wait_timeout, thread_block, thread_wakeup (as hakios_iceland_gpu.c) */
extern int hakios_chk_word(const char *name, unsigned int bit);  /* pexpert/arm/pe_builtin_args.c */

static struct {
	int on;                         /* -1 not read yet */
	uint64_t quiet_since, said;
	uint32_t waits[3], kicks;       /* 1 / 4 / 16 ms waits; kicks that ended one */
} w1 = { .on = -1 };
static int w1_event;

#if defined(XNU_TARGET_OS_OSX)
extern bool hakios_iceland_net_linked(void);   /* hakios_iceland_net.c */

/*
 * ---- WIFI1 (01 Dec 2026, IRQ-PLAN P3), boot-arg icewifi_irq=1 (default 0: the pump exactly as before) ----
 * The pump sleeps until the chip raises an MSI instead of waking every millisecond. The endpoint's MSIs (16 vectors here,
 * data 0..15: "MSI vectors: 16", "msi base data is 0"; Linux ath12k's MHI / CE / WAKE / DP users, all in DesignWare
 * controller 0's group) already go to the sink; hakios_iceland_pcie.c points PCIe0's own receiver (iMSI) at that sink, so
 * each MSI sets a status bit and raises PCIe0's msi0 line, SPI 141 = INTID 173 (level), taken here through the kernel's
 * iceirq (osfmk/arm64/iceirq.h, kit2-irqa, ICEIRQ_API_VERSION 1; its model loop and rules). The way is sheng's (UniXNU-sheng
 * main 9a69dc2 package/WifiProbe.cpp msiIrq / msiWait and its loop, BSD-2-Clause-Patent, ported with attribution): the
 * handler clears the status and wakes the thread; a frame en0 queues wakes it too (hakios_iceland_wifi_kick).
 * Our runtime (Ath12kWifi f6bf561f lx_rt.c lx_pump) offers its interrupt handlers a look only when the millisecond changed
 * since its last round, and the DP groups only every dadawifi_poll ms: so a wake is followed by WIFI1_TAIL more 1 ms rounds,
 * and hakios_iceland_poll_ms() answers 0 (the DP groups every round) while the interrupt is live. The longest sleep is
 * WIFI1_BACKSTOP ms (the runtime's timers; an MSI vector that never comes). iceirq's guards: a storm (the line up with
 * nothing to clear) masks it and the pump polls again; three timed-out sleeps in a row with a status bit pending (an
 * interrupt that is not delivered) mark it dead and the pump polls for good: in both cases w1_wait, the old loop. And a
 * silent guard here: a minute without one MSI while frames moved right after a backstop 3 times or more (MSIs that never
 * reach the receiver) also puts the old loop back for good.
 * Teardown (the run's end): wifi1_stop first (the line masked and given back, the receiver as found), then the driver's
 * stop; the chip's MSIs go to the sink in RAM again, which is never freed (the lowdma window).
 * Lines: one at the start, "icepcie: ath12k: icewifi_irq: ..." every 60 s, iceirq's own "iceirq: icewifi: ..." minute line.
 */
typedef struct iceirq iceirq_t;     /* osfmk/arm64/iceirq.h is not an exported header: the calls this file makes */
extern iceirq_t *iceirq_attach(const char *name, uint32_t intid, uint32_t flags, bool (*handler)(void *ctx), void *ctx);
extern void iceirq_detach(iceirq_t *irq);
extern void iceirq_mask(iceirq_t *irq);
extern bool iceirq_wait(iceirq_t *irq, uint32_t timeout_ms, uint32_t leeway_ms);
extern void iceirq_kick(iceirq_t *irq);
extern bool iceirq_polling(iceirq_t *irq);
extern void iceirq_note_pending(iceirq_t *irq, bool pending_at_timeout);
extern bool iceirq_wanted(const char *word);
#define WIFI1_ICEIRQ_LEVEL      0x01u   /* iceirq.h ICEIRQ_LEVEL */
extern int hakios_iceland_pcie_imsi_on(uint32_t bits);
extern uint32_t hakios_iceland_pcie_imsi_take(void);
extern void hakios_iceland_pcie_imsi_unmask(void);
extern uint32_t hakios_iceland_pcie_imsi_pending(void);
extern void hakios_iceland_pcie_imsi_off(const char *why);

#define WIFI1_INTID     173u    /* PCIe0 msi0, SPI 141 */
#define WIFI1_BACKSTOP  50u     /* ms */
#define WIFI1_TAIL      2u      /* ms of 1 ms rounds after a wake by the interrupt or en0, or after work */

static struct {
	iceirq_t *volatile irq;         /* NULL: no interrupt (the word off, refused, or given back at the run's end) */
	volatile uint32_t seen;         /* the status bits the handler took since the last line */
	volatile uint32_t msis;         /* the handler's takes since the last line */
	bool started, after_timeout;
	bool gave_up;                   /* a minute without one MSI while frames came after backstops: the old loop for good */
	uint64_t busy_ms, said_ms;
	uint32_t sleeps, woken, timeouts, late_work, tails, txkicks;
	uint32_t msisl_sleeps, msisl_woken, msisl_timeouts;   /* PEER1 4.1: runtime sleeps on the iMSI and how they ended */
} wf1;

static bool
wifi1_live(void)
{
	iceirq_t *irq = wf1.irq;

	return irq != NULL && !wf1.gave_up && !iceirq_polling(irq);
}

/*
 * PEER1 4.1: lx_sleep_ms on the iMSI. Only the pump thread calls it (the object's work all runs on this thread, one
 * waiter per iceirq), and only while WIFI1 is live; the receiver is unmasked first, as wifi1_wait does, so a latched
 * MSI raises the line at once. The timeout is the caller's ms (0 kept as the old 1 ms), leeway 1/8 from 20 ms up, as
 * the spin guard waits. Early return is the point: the caller (lx_idle's loops, a completion wait) rechecks and
 * sleeps again if nothing landed; iceirq_wait's kick-since-last-wait rule makes a wake that raced the check show up
 * here instead of being lost. The miss guard stays fed only by wifi1_wait's 50 ms backstop: a 1 ms runtime timeout
 * with a bit pending is ordinary latency, not a lost interrupt. False: nothing slept here, the caller IOSleeps.
 */
static bool
wifi_msisl_wait(unsigned int ms)
{
	iceirq_t *irq;
	unsigned int wait_ms;

	if (!hakios_iceland_wifi_msisl() || !wifi1_live()) {
		return false;
	}
	irq = wf1.irq;
	wait_ms = ms ? ms : 1;
	hakios_iceland_pcie_imsi_unmask();
	wf1.msisl_sleeps++;
	if (iceirq_wait(irq, wait_ms, wait_ms >= 20 ? wait_ms / 8 : 0)) {
		wf1.msisl_woken++;
	} else {
		wf1.msisl_timeouts++;
	}
	return true;
}
#endif

void hakios_iceland_wifi_kick(void);
void
hakios_iceland_wifi_kick(void)
{
	if (w1.on == 1) {
		thread_wakeup((event_t)&w1_event);
	}
#if defined(XNU_TARGET_OS_OSX)
	{
		iceirq_t *irq = wf1.irq;        /* (iceirq never frees a client: a kick that races the teardown is harmless) */

		if (irq != NULL) {
			wf1.txkicks++;
			iceirq_kick(irq);       /* WIFI1: en0's frame goes now, not at the next MSI or the backstop */
		}
	}
#endif
}

#if defined(XNU_TARGET_OS_OSX)
static void
w1_wait(void)
{
	if (w1.on < 0) {
		w1.on = hakios_chk_word("icewifi_idle", 0x20);
		if (w1.on) {
			printf("icepcie: ath12k: icewifi_idle=1: the pump waits 1 ms, 4 ms linked and quiet 32 ms, 16 ms unlinked and quiet "
			    "128 ms; en0's frames wake it\n");
		}
	}
	if (w1.on != 1) {
		IOSleep(1);
		return;
	}
	const uint64_t now = lx_now_ms();
	const bool linked = hakios_iceland_net_linked();
	unsigned ms = 1, k = 0;

	if (w1.quiet_since == 0) {
		w1.quiet_since = now;
	}
	if (linked && now - w1.quiet_since >= 32) {
		ms = 4;
		k = 1;
	} else if (!linked && now - w1.quiet_since >= 128) {
		ms = 16;
		k = 2;
	}
	w1.waits[k]++;
	assert_wait_timeout((event_t)&w1_event, THREAD_UNINT, ms, NSEC_PER_MSEC);
	if (thread_block(THREAD_CONTINUE_NULL) == THREAD_AWAKENED) {
		w1.kicks++;
		w1.quiet_since = 0;
	}
	if (now - w1.said >= 60000) {
		w1.said = now;
		printf("icepcie: ath12k: icewifi_idle=1: waits 1 ms %u, 4 ms %u, 16 ms %u; woken by en0 %u\n", w1.waits[0], w1.waits[1],
		    w1.waits[2], w1.kicks);
	}
}

/* WIFI1: iceirq's primary handler (interrupt context, CPU0): ours when the receiver had a status bit of the endpoint's */
static bool
wifi1_primary(__unused void *ctx)
{
	const uint32_t st = hakios_iceland_pcie_imsi_take();    /* masked at the receiver, the bits cleared: the line drops */

	if (st == 0) {
		return false;
	}
	__sync_fetch_and_or(&wf1.seen, st);
	__sync_fetch_and_add(&wf1.msis, 1u);
	return true;
}

/* WIFI1: the line every 60 s (and once at the end): the pump's sleeps and what ended them */
static void
wifi1_said(uint64_t now, const char *last)
{
	iceirq_t *irq = wf1.irq;

	uint32_t msis;

	if (!wf1.started || (last == NULL && (now - wf1.said_ms < 60000 || hakios_icequiet(ICEQUIET_WIFI)))) {
		return;
	}
	msis = __sync_fetch_and_and(&wf1.msis, 0u);
	printf("icepcie: ath12k: icewifi_irq: %llu s%s%s: MSIs %u, sleeps %u (ended by an MSI or en0 %u, by the %u ms backstop %u; "
	    "frames moved right after a backstop %u), 1 ms rounds after a wake %u, en0 kicks %u, runtime sleeps %u "
	    "(icewifi_msisl: ended by an MSI or en0 %u, by their timeout %u), iMSI bits seen %#x, mode %s\n",
	    (now - wf1.said_ms) / 1000, last != NULL ? ", " : "", last != NULL ? last : "", msis, wf1.sleeps, wf1.woken,
	    WIFI1_BACKSTOP, wf1.timeouts, wf1.late_work, wf1.tails, wf1.txkicks, wf1.msisl_sleeps, wf1.msisl_woken,
	    wf1.msisl_timeouts, __sync_fetch_and_and(&wf1.seen, 0u),
	    last != NULL ? "off (given back)" : irq == NULL ? "off" : wf1.gave_up ? "poll (no MSI)" : iceirq_polling(irq) ? "poll" :
	    "irq");
	/*
	 * The silent guard (iceirq's miss guard sees only a status bit that did not interrupt; this one an MSI that never
	 * comes, e.g. a receiver that does not take the sink's writes): a whole period without one MSI while frames came right
	 * after a backstop three times or more: the old loop for good, the line masked.
	 */
	if (last == NULL && irq != NULL && !wf1.gave_up && msis == 0 && wf1.late_work >= 3) {
		wf1.gave_up = true;
		iceirq_mask(irq);
		printf("icepcie: ath12k: icewifi_irq: no MSI in %llu s while frames moved right after %u backstops: the pump polls "
		    "(the old loop) for good\n", (now - wf1.said_ms) / 1000, wf1.late_work);
	}
	wf1.said_ms = now;
	wf1.sleeps = wf1.woken = wf1.timeouts = wf1.late_work = wf1.tails = wf1.txkicks = 0;
	wf1.msisl_sleeps = wf1.msisl_woken = wf1.msisl_timeouts = 0;
}

/*
 * WIFI1: after nw_wifi_start(): the endpoint's MSI capability as the driver programmed it (Ath12kWifi nw_pci.c
 * pci_alloc_irq_vectors: the sink's address, base data, Multiple Message Enable), its vectors' status bits, the receiver,
 * the line. Anything unexpected: the pump keeps polling (said once).
 */
static void
wifi1_start(uint16_t cap)
{
	uint32_t ctl, lo, hi, data, n, bits;
	bool is64;
	iceirq_t *irq;

	if (!iceirq_wanted("icewifi_irq")) {
		return;
	}
	if (cap == 0 || iceland_ath12k_conf == 0) {
		printf("icepcie: ath12k: icewifi_irq=1: no MSI capability: the pump polls\n");
		return;
	}
	ctl = *(volatile uint32_t *)(iceland_ath12k_conf + cap);
	is64 = (ctl >> 23) & 1;
	lo = *(volatile uint32_t *)(iceland_ath12k_conf + cap + 4);
	hi = is64 ? *(volatile uint32_t *)(iceland_ath12k_conf + cap + 8) : 0;
	data = *(volatile uint32_t *)(iceland_ath12k_conf + cap + (is64 ? 12 : 8)) & 0xffffu;
	n = 1u << ((ctl >> 20) & 7);
	printf("icepcie: ath12k: icewifi_irq=1: the endpoint's MSI: control %04x (enabled %u, 64-bit %u, %u vectors), address "
	    "%08x_%08x, data %#x (the sink %#llx)\n", ctl >> 16, (ctl >> 16) & 1, (unsigned)is64, n, hi, lo, data, iceland_ath12k_msi);
	if (!((ctl >> 16) & 1) || ctl == 0xffffffffu || n > 32 || data + n > 32 || lo != (uint32_t)iceland_ath12k_msi ||
	    hi != (uint32_t)(iceland_ath12k_msi >> 32)) {
		printf("icepcie: ath12k: icewifi_irq=1: the MSI is not the sink's or not in controller 0's group: the pump polls\n");
		return;
	}
	bits = (n == 32 ? 0xffffffffu : (1u << n) - 1) << data;
	if (hakios_iceland_pcie_imsi_on(bits) != 0) {
		printf("icepcie: ath12k: icewifi_irq=1: the receiver was not set up: the pump polls\n");
		return;
	}
	irq = iceirq_attach("icewifi", WIFI1_INTID, WIFI1_ICEIRQ_LEVEL, wifi1_primary, NULL);
	if (irq == NULL) {
		hakios_iceland_pcie_imsi_off("the line was refused");
		printf("icepcie: ath12k: icewifi_irq=1: INTID %u refused: the receiver as found, the pump polls\n", WIFI1_INTID);
		return;
	}
	wf1.busy_ms = wf1.said_ms = lx_now_ms();
	wf1.started = true;
	wf1.irq = irq;
	printf("icepcie: ath12k: icewifi_irq=1: live: iMSI bits %#x on INTID %u; the pump sleeps until an MSI, a frame from en0 or "
	    "%u ms; %u ms of 1 ms rounds after each wake; DP groups every round\n", bits, WIFI1_INTID, WIFI1_BACKSTOP, WIFI1_TAIL);
}

/* WIFI1: the run's end, before anything of the driver stops: the line masked and given back, then the receiver as found */
static void
wifi1_stop(const char *why)
{
	iceirq_t *irq = wf1.irq;

	if (irq == NULL) {
		return;
	}
	wf1.irq = NULL;                 /* the pump and en0's kick stop using it */
	iceirq_mask(irq);
	iceirq_detach(irq);             /* the handler is not called any more once this returns */
	hakios_iceland_pcie_imsi_off(why);
	wifi1_said(lx_now_ms(), why);
}

/*
 * P123-W44 (twin report W44; method: UniXNU-sheng WifiProbe.cpp waits on the MSI and not on a short timer, BSD-2-Clause-Patent):
 * the pump woke 430 to 540 times a minute only because of its 50 ms limit and found nothing. icewifi_backstop=N (ms, 51..1000,
 * default 0 = 50 ms as before): while the station is joined and nothing has moved for 2 s, the sleep's limit is N ms instead of
 * 50 (a frame, an MSI or en0's kick still wake it at once; the runtime's own timers can run up to N ms late then, which is why it
 * is a test word: watch DHCP renewals, the loss watchdog and the first frame after a rest). The first sleep that uses it says so.
 */
static uint32_t
wifi1_backstop_ms(uint64_t now)
{
	static uint32_t word = 0xffffffffu;
	static bool said;

	if (word == 0xffffffffu) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_backstop", &v, sizeof(v));
		word = v > WIFI1_BACKSTOP && v <= 1000 ? v : 0;
		printf("icepcie: ath12k: icewifi_backstop=%u: %s\n", word, word ?
		    "a joined station that has moved nothing for 2 s sleeps up to that many ms (MSI, frame or en0's kick wake it at once)" :
		    "as before: 50 ms");
	}
	if (word == 0 || !w2.connected || now - wf1.busy_ms < 2000) {
		return WIFI1_BACKSTOP;
	}
	if (!said) {
		said = true;
		printf("icepcie: ath12k: icewifi_backstop: the first long sleep (%u ms)\n", word);
	}
	return word;
}

/* WIFI1: the pump had nothing to do. icewifi_irq off, refused or fallen back: w1_wait, the old loop exactly */
static void
wifi1_wait(void)
{
	iceirq_t *irq = wf1.irq;
	uint64_t now;

	wf1.after_timeout = false;
	now = lx_now_ms();
	wifi1_said(now, NULL);          /* (nothing before icewifi_irq=1 went live) */
	if (irq == NULL || wf1.gave_up || iceirq_polling(irq)) {
		w1_wait();
		return;
	}
	if (now - wf1.busy_ms < WIFI1_TAIL) {
		wf1.tails++;
		IOSleep(1);             /* the runtime's handlers get their look at the next millisecond */
		return;
	}
	hakios_iceland_pcie_imsi_unmask();
	wf1.sleeps++;
	if (iceirq_wait(irq, wifi1_backstop_ms(now), wifi1_backstop_ms(now) / 8)) {
		wf1.woken++;
		wf1.busy_ms = lx_now_ms();
	} else {
		wf1.timeouts++;
		wf1.after_timeout = true;
		iceirq_note_pending(irq, hakios_iceland_pcie_imsi_pending() != 0);      /* iceirq's miss guard */
	}
}

/* WIFI1: the pump moved frames */
static void
wifi1_moved(void)
{
	if (wf1.after_timeout) {
		wf1.late_work++;        /* work no MSI announced (the evidence for an MSI vector that never comes) */
		wf1.after_timeout = false;
	}
	wf1.busy_ms = lx_now_ms();
}

/*
 * icewifi_spin part 2: the step said "busy". True = it has said so for long enough with nothing moving and the loop
 * waited here (an MSI, a frame from en0 or ICE_SPIN_WAIT ms): the caller starts the next step.
 */
static bool
ice_spin_guard(void)
{
	static uint64_t said_ms;
	static uint32_t said_hits;
	iceirq_t *irq;
	uint64_t now;

	if (!hakios_iceland_wifi_spin()) {
		return false;
	}
	now = lx_now_ms();
	if (!ice_spin_step(nw_wifi_stats.frames, nw_wifi_txq_taken != NULL ? nw_wifi_txq_taken() : 0, now)) {
		return false;
	}
	if (said_ms == 0 || now - said_ms >= 10000) {
		printf("icepcie: ath12k: icewifi_spin=1: the loop was busy with nothing moving (no frame in, none taken from en0's "
		    "queue): it waits %u ms for an interrupt or a frame (%u waits since the last line, %u so far)\n", ICE_SPIN_WAIT,
		    ice_sg.hits - said_hits, ice_sg.hits);
		said_ms = now ? now : 1;
		said_hits = ice_sg.hits;
	}
	irq = wf1.irq;
	if (irq != NULL && !wf1.gave_up && !iceirq_polling(irq)) {
		hakios_iceland_pcie_imsi_unmask();
		(void)iceirq_wait(irq, ICE_SPIN_WAIT, ICE_SPIN_WAIT / 4);
	} else {
		assert_wait_timeout((event_t)&w1_event, THREAD_UNINT, ICE_SPIN_WAIT, NSEC_PER_MSEC);
		(void)thread_block(THREAD_CONTINUE_NULL);
	}
	return true;
}
#endif

/*
 * WIFIEND (06 Dec 2026): the end-of-run kernel data abort of run wifi1e3 (nw_ath12k_txrate + 0x28, called from the
 * station's phy_tick + 0x120, FAR 0x1a, on this thread, right after "Triggering MHI Reset in device"). The run's end
 * stopped the driver with the station still joined. nw_wifi_stop()'s driver exit frees the hw first (ath12k_mac_destroy:
 * ieee80211_free_hw) and then waits: for the WLAN mode OFF answer, in the MHI reset's 25 ms polls. Every wait of the
 * runtime runs its due timers (lx_pump), and a joined station keeps its 100 ms timer armed: a one-second heartbeat that
 * fell due inside those waits asked the driver for the transmit rate through the freed hw, whose bytes read 0 (hw->priv
 * NULL, ->num_radio at 0x1a). WIFI1's abort (nw_wifi_status_get + 0xb4) was airportd's read of the same freed hw.
 * A plain fix, no word, the run's end only: the station leaves before the driver's exit, the way the menu's radio-off
 * leaves it (nw_wifi_disconnect, served by the station's next step: the keys off, the peer deleted in the firmware, the
 * channel context removed). A station that has left arms no timer, so nothing of it runs in the exit's waits. One that
 * does not leave in 2000 ms keeps its hw: the driver's exit is skipped (as nw_wifi_stop skips it on a firmware that does
 * not answer) and the PCIe undo takes the chip down.
 * Sheng first (UniXNU-sheng c8f92b2 package/WifiNet.cpp drain_disconnect, BSD-2-Clause-Patent, the method only): a leave
 * is waited for, up to 2000 ms in 10 ms looks, until the station's state is below "authenticating", before anything else
 * is asked of the station; sheng has no driver exit at all. Here the wait is this thread's own steps (it is the thread
 * that serves the station), and the leave is asked on every step: the station's one slot may hold a join that waited
 * for a scan.
 * Linux for the facts (linux-next 20261009 net/mac80211/main.c ieee80211_unregister_hw: ieee80211_remove_interfaces
 * first; drivers/net/wireless/ath/ath12k/pci.c ath12k_pci_remove: ath12k_core_hw_group_cleanup, then
 * ath12k_core_deinit): the interfaces are closed, a joined station left and its timers gone, before the driver frees
 * the hw and powers the bus down. The runtime's ieee80211_unregister_hw does nothing. No hardware value.
 */
static int
wifiend_leave(void)
{
	struct nw_wifi_status st;
	uint64_t t0 = lx_now_ms();
	uint32_t steps = 0, first;

	if (nw_wifi_status_get == NULL || nw_wifi_disconnect == NULL) {
		return 1;
	}
	bzero(&st, sizeof(st));
	nw_wifi_status_get(&st);
	first = st.state;
	if (first < 3) {                /* 3 = NW_STA_AUTH: off, idle or scanning: no timer of the station is armed */
		printf("icepcie: ath12k: the run's end: no association to leave (state %u)\n", first);
		return 1;
	}
	for (;;) {
		nw_wifi_disconnect();
		(void)nw_wifi_step();
		steps++;
		nw_wifi_status_get(&st);
		if (st.state < 3) {
			printf("icepcie: ath12k: the run's end: the station has left (state %u -> %u, %u steps, %llu ms)\n",
			    first, st.state, steps, lx_now_ms() - t0);
			return 1;
		}
		if (lx_now_ms() - t0 >= 2000) {
			break;
		}
		IOSleep(1);
	}
	printf("icepcie: ath12k: the run's end: the station did not leave in %llu ms (state %u): the driver's exit is skipped\n",
	    lx_now_ms() - t0, st.state);
	return 0;
}

/* ---- the driver: set up and pump ---- */
static void
iceland_ath12k_driver(void)
{
	static const struct lx_platform plat = {
		lx_now_ms, lx_sleep_ms, lx_poll, lx_log, lx_halt, lx_alloc, lx_free,
		lx_dma_alloc, lx_dma_free, lx_dma_map, lx_dma_sync, lx_fw_get,
	};
	static struct nw_board board;
	uint32_t cap, guard;

	if (nw_wifi_start == NULL) {
		printf("icepcie: ath12k: the driver's object is not in this kernel (tools/mk-ath12k.sh)\n");
		return;
	}
#if defined(XNU_TARGET_OS_OSX)
	/* the live-block table and its sorted copy: without the table no DMA block is ever given back (om_take) */
	if (om_h == NULL) {
		om_h = kalloc_data(OM_H * sizeof(*om_h), Z_WAITOK | Z_ZERO);
		om_sorted = kalloc_data(OM_H * sizeof(*om_sorted), Z_WAITOK | Z_ZERO);
	}
	if (om_dc == NULL && om_dc_word()) {
		om_dc = kalloc_data(OM_DC_CLASSES * OM_DC_DEPTH * sizeof(*om_dc), Z_WAITOK | Z_ZERO);   /* NULL: no cache */
	}
	if (om_h == NULL) {
		printf("icepcie: ath12k: no memory for the DMA block table: not started\n");
		return;
	}
#endif
	/* wait for the harvest driver's link-up (iceland_ath12k_link, from its thread after the PCIe link is up) */
	for (uint32_t waited = 0; iceland_ath12k_bar == 0 && waited < 120; waited++) {
		IOSleep(1000);
	}
	if (iceland_ath12k_bar == 0 || iceland_ath12k_conf == 0) {
		printf("icepcie: ath12k: the link never came up (icepcie_lx needs icewifi / icepcie in the same run)\n");
		return;
	}
	/* the configuration-space capability list: the MSI capability (0x05) and the PCI Express capability (0x10) */
	cap = *(volatile uint32_t *)(iceland_ath12k_conf + 0x34) & 0xff;
	for (guard = 0; cap >= 0x40 && cap + 4 <= 0x1000 && guard < 48; guard++) {
		uint32_t w = *(volatile uint32_t *)(iceland_ath12k_conf + cap);

		if ((w & 0xff) == 0x05) {
			board.msi_cap = (uint16_t)cap;
		} else if ((w & 0xff) == 0x10) {
			lx_cfg_pcie = (uint16_t)cap;
		}
		cap = (w >> 8) & 0xff;
	}
	board.bar = (void *)iceland_ath12k_bar;
	board.bar_len = 0x200000;       /* 2 MB, the endpoint's BAR (matches the Fedora BAR 0 size) */
	board.device_id = 0x110e;
	board.irq_base = 1;
	board.cfg_read = lx_cfg_read;
	board.cfg_write = lx_cfg_write;
	board.msi_target = lx_msi_target;
	board.map_phys = lx_map_phys;
	printf("icepcie: ath12k: start (BAR msi %#x pcie %#x, dma %u KB at %#llx)\n",
	    board.msi_cap, lx_cfg_pcie, iceland_ath12k_dma_size >> 10, iceland_ath12k_dma_pa);
	if (!ice_pcie_linkup()) {               /* 46cn3p: dadawifi_pcie, Fedora's link settings at link-up */
		return;
	}
	ice_probe_start();                      /* 46cn3x: dadawifi_cfgprobe, read-only config-access probe */
	(void)hakios_iceland_peach(0);          /* 46cn3a: the mask said once, before the driver asks */
	(void)hakios_iceland_grp(0);            /* 46cn4g: the group-RX switches said once */
#if !defined(XNU_TARGET_OS_OSX)
	(void)om_stop_ms();
#endif
	if (nw_wifi_set_events != NULL && !w2_ios_owns()) {
		static const struct nw_wifi_events ev = { w2_scan_done, w2_connect_done, w2_link_lost, w2_rx };

		nw_wifi_set_events(&ev);
	}
	hakios_iceland_wlan_events();   /* K2: scan / join / link / frames to en0 and Apple80211 (before the start) */
	(void)hakios_iceland_omni(0);           /* 46cn4a: the switches said once */
	(void)hakios_iceland_poll_ms();
	if (nw_wifi_start(&plat, &board) != 0) {
		printf("icepcie: ath12k: start failed (stage %u, last error %d)\n",
		    nw_wifi_stats.stage, nw_wifi_stats.last_err);
		return;
	}
	w2_stage(1);
#if defined(XNU_TARGET_OS_OSX)
	wifi1_start(board.msi_cap);             /* WIFI1: icewifi_irq=1, the iMSI on INTID 173 (default off: nothing) */
	(void)hakios_iceland_wifi_spin();       /* icewifi_spin: said once, before the first step */
	(void)hakios_iceland_wifi_wmiwd();      /* icewifi_wmiwd: said once, before the first step */
	(void)hakios_iceland_wifi_he();         /* icewifi_he: said once, before the first step */
	(void)hakios_iceland_wifi_twt();        /* icewifi_twt: said once, before the first step */
	(void)hakios_iceland_wifi_eht();        /* icewifi_eht: said once, before the first step */
	(void)hakios_iceland_wifi_msisl();      /* PEER1 4.1: said once, before the first step */
	if (sheng_wifi_awdl_start != NULL) {
		uint8_t awdl_pmac[6] = {0};
		struct nw_wifi_status st_awdl;
		bzero(&st_awdl, sizeof(st_awdl));
		if (nw_wifi_status_get != NULL) { nw_wifi_status_get(&st_awdl); memcpy(awdl_pmac, st_awdl.mac, 6); }
		sheng_wifi_awdl_start(awdl_pmac);
	}
#endif
	for (;;) {
#if defined(XNU_TARGET_OS_OSX)
		if (hakios_iceland_pcie_stopping()) {   /* the run's end (reset-after): stop cleanly, then the PCIe undo */
			if (sheng_wifi_awdl_sleep_quiesce != NULL) { sheng_wifi_awdl_sleep_quiesce(); }
			break;
		}
#else
		if (lx_now_ms() >= om_stop_ms()) {     /* 46cn4g: 15 s before loader_return_after */
			break;  /* the loader hard-resets back to Fedora at ~300 s; stop cleanly first */
		}
#endif
		int moved = nw_wifi_step();

		w2_poll();
		hakios_iceland_wlan_poll();     /* K2: the station attached once the driver's interface is up */
#if defined(XNU_TARGET_OS_OSX)
		hakios_iceland_net_poll();      /* w3-net: what the join / the loss asked of en0's link, and en0's state */
#endif
		{
			static uint64_t om_last;
			static int om_mapped;
			uint64_t t = lx_now_ms();

			if (t - om_last >= 10000) {     /* 46cn4a: the counters every 10 s */
				static uint32_t pwr_tick;

				om_last = t;
				if (hakios_iceland_omni(1)) {
					om_summary();
				}
				om_dma_stats();         /* 46cn4e */
				if (ice_parf != 0 && (ice_pcie & 0x40) && ++pwr_tick % 6 == 0) {
					ice_parf_l1();  /* PWR EL-P2: the L1 counters every 60 s (0x40 only) */
				}
			}
			{
				static int map120, mapout;

				if (!map120 && t >= 120000) {
					map120 = 1;
					om_arena_map_why("at 120 s");
				}
				if (!mapout && om_dma_out_first) {
					mapout = 1;
					om_arena_map_why("at the first DMA out");
				}
				if (om_syserr_seen == 1) {
					om_syserr_seen = 2;
					wl_dump("first SYS_ERR / RDDM");
				}
			}
			if (!om_mapped && &nw_wifi_om_ready_us != NULL && nw_wifi_om_ready_us != 0 && hakios_iceland_omni(0x40)) {
				om_mapped = 1;
				om_arena_map();         /* 46cn4a G2: once after WMI READY */
			}
		}
		if (!moved) {
#if defined(XNU_TARGET_OS_OSX)
			wifi1_wait();           /* WIFI1: icewifi_irq=1 sleeps on the iMSI; else CHK W1's w1_wait as before */
#else
			IOSleep(1);
#endif
#if defined(XNU_TARGET_OS_OSX)
		} else if (ice_spin_guard()) {
			/* icewifi_spin: "busy" for long enough with nothing moving: the guard waited */
#endif
		} else {
			w1.quiet_since = 0;
#if defined(XNU_TARGET_OS_OSX)
			wifi1_moved();
#endif
		}
	}
	/*
	 * WIFI1, the run's end (the end-of-run kernel data abort of dp4c, dp4s2, nxar40, nxb2, nxb1b, gpu3, chgms, stabr, rst1o:
	 * all in nw_wifi_status_get + 0xb4, a load of g_hw->wiphy->bands[0] at FAR 0x108 after nw_wifi_stop()'s driver exit
	 * freed the hw; by every reading of the code, airportd's Apple80211 request through the Wi-Fi menu, on its own thread):
	 * first the iMSI (no interrupt from here on; the chip's MSIs go to the sink in RAM, which is never freed), then the
	 * station's callbacks quiet and the Wi-Fi menu closed (a request inside the station finishes, later ones are refused),
	 * then en0 (its link down, a send in flight finished), then the station leaves (WIFIEND, wifiend_leave above), then the
	 * driver's own Linux order (WLAN mode OFF, MHI power down, the IRQs and DMA freed), then the PCIe undo.
	 */
#if defined(XNU_TARGET_OS_OSX)
	wifi1_stop("the run's end");
#endif
	w2_closing = 1;
	hakios_iceland_wifimenu_close();
	if (!w2.summary_done) {
		w2.summary_done = 1;
		w2_summary("at 285 s");
	}
	om_lim_flush();
	if (hakios_iceland_omni(1)) {
		om_summary();
	}
	om_timeline("at 285 s");
	om_dma_stats();
	om_arena_map_why("at 285 s");
	wl_dump("at 285 s");
	hakios_iceland_wlan_stop();     /* K2: link down and the Apple80211 summary before the driver stops */
#if defined(XNU_TARGET_OS_OSX)
	hakios_iceland_net_stop();      /* w3-net: en0's link down before the station goes */
#endif
	if (wifiend_leave()) {          /* WIFIEND: no joined station inside the driver's exit */
		nw_wifi_stop();
		printf("icepcie: ath12k: stopped cleanly at ~%llu ms\n", lx_now_ms());
	}
}

#if defined(XNU_TARGET_OS_OSX)
/* macOS: one thread, the PCIe0 / WCN7860 bring-up (hakios_iceland_pcie.c) and then the driver on what it handed over */
static void
iceland_ath12k_macos(void)
{
	if (hakios_iceland_pcie_up()) {
		iceland_ath12k_driver();
	}
	if (w2.stage < 2) {
		w2_gone = 1;                    /* KBT G1: never registered: the Bluetooth gate stops waiting */
	}
	hakios_iceland_pcie_driver_done();
}
#endif

/* ---- init, gated on icepcie_lx=1 (default off: nothing is mapped, allocated or started) ---- */
void
hakios_iceland_ath12k_init(void)
{
	uint32_t lx = 0;
	thread_t thread;

#if defined(XNU_TARGET_OS_OSX)
	hakios_iceland_net_init();      /* w3-net: boot-arg icewifi_net (default off: returns at once); =2 needs no radio */
#endif
	if (!PE_parse_boot_argn("icepcie_lx", &lx, sizeof(lx)) || lx == 0) {
		w2_gone = 1;                    /* KBT G1: no Wi-Fi side this boot: the Bluetooth gate does not wait */
		return;
	}
#if defined(XNU_TARGET_OS_OSX)
	if (kernel_thread_start((thread_continue_t)iceland_ath12k_macos, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
#else
	hakios_iceland_wlan_early();    /* K2 (icewifi_ios=1): en0 now, before iPadOS's Wi-Fi side looks for it */
	if (kernel_thread_start((thread_continue_t)iceland_ath12k_driver, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
#endif
}
