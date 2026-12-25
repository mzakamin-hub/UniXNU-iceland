/*
 * iceland's Wi-Fi for iPadOS: en0 and the station boundary on top of the Linux ath12k driver (icepcie_lx=1,
 * hakios_iceland_ath12k.c). Kit K2 of docs/IPADOS-WIFI-PLAN-2026-11-06.md. Gated on boot-arg icewifi_ios=1.
 *
 * Adapted from bsd/dev/hakios_dada_wlan.c (this tree; APSL-2.0 as the rest of the kernel). Ideas, not code, from
 * UniXNU-sheng package/WifiNet.cpp (BSD-2-Clause-Patent): a scan asked for while joined is answered from the last
 * results (an off-channel scan breaks the link and the handshake), and a join while joined first drains a disconnect.
 *
 * The parts iPadOS talks to are redwood's, already in this kernel:
 *   - en0:            bsd/dev/redwood_net.c (ifnet KPI, Ethernet family, Wi-Fi subfamily, NX_NOAUTO, BPF);
 *   - registry:       iokit/Kernel/RedwoodWLAN.cpp (IO80211Controller -> IO80211Interface/IONetworkInterface) and
 *                     iokit/Kernel/MiniIONetworkStack.cpp (IONetworkStack + user client, started by GenericARMPE);
 *   - Apple80211:     bsd/dev/redwood_apple80211.c (SIOCGA80211 / SIOCSA80211 and the class-6 kernel events);
 *   - station thread: bsd/dev/redwood_sta.c (one call at a time; scan / join block on it, not on the driver).
 * What is here is the link behind en0 and the station operations, done with the driver object's station interface
 * (Ath12kWifi f6bf561 include/nw_abi.h). Its calls only queue a request; the work, and the events that tell its end,
 * run on the driver's thread (nw_wifi_step in hakios_iceland_ath12k.c). The WPA2 handshake is the driver's own
 * (src/nw_sta.c, in the kernel): no wpa_supplicant job in userland.
 *
 *   hakios_iceland_wlan_early()   from hakios_iceland_ath12k_init(): en0 now, link down (wifid looks for it once, at
 *                                 its start, long before the firmware is up)
 *   hakios_iceland_wlan_events()  before nw_wifi_start(): scan done, join done, link lost, frames in
 *   hakios_iceland_wlan_poll()    from the driver's loop: the station is attached once the driver's interface exists
 *   hakios_iceland_wlan_stop()    before nw_wifi_stop(): link down, station detached, the Apple80211 summary
 *   hakios_iceland_wlan_fw_mac()  the driver's wlan_mac.bin: the address en0 was made with (mk-ath12k.sh 13)
 *
 * Never in the log: the address, the network's name, the access point, the passphrase or the key.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <libkern/libkern.h>
#include <libkern/crypto/sha2.h>
#include <mach/mach_types.h>
#include <net/if.h>
#include <net/kpi_interface.h>
#include <netinet/in.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kpi_mbuf.h>
#include <sys/redwood_net.h>
#include <sys/redwood_sta.h>
#include <sys/socket.h>
#include <sys/systm.h>

#define say(...) printf("icewlan: " __VA_ARGS__)
extern const uint8_t *redwood_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);
extern const char *redwood_apple80211_driver_name;      /* redwood_apple80211.c (DRIVER_VERSION / HARDWARE_VERSION) */

/* the driver object's station interface (Ath12kWifi include/nw_abi.h; by hand, plain C) -- weak, as in hakios_iceland_ath12k.c */
struct nw_bss_info {
	uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32];
	uint32_t freq_mhz; int8_t signal_dbm; uint16_t caps, beacon_int; uint32_t age_ms;
	uint16_t ie_len; uint8_t ie[1536];
};
enum { NW_STA_OFF, NW_STA_IDLE, NW_STA_SCANNING, NW_STA_AUTH, NW_STA_ASSOC, NW_STA_KEYS, NW_STA_UP };
enum { NW_RES_OK = 0, NW_RES_NOT_FOUND = 1, NW_RES_TIMEOUT = 2, NW_RES_REJECTED = 3, NW_RES_BAD_KEY = 4, NW_RES_UNSUPPORTED = 5,
       NW_RES_FAILED = 6 };
struct nw_wifi_status {
	uint32_t state; int32_t result; uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32]; uint32_t freq_mhz; int8_t signal_dbm;
	uint8_t mac[6]; uint32_t channels;
};
/* signed as the driver object calls them (IA key, discriminator 0): see hakios_iceland_ath12k.c's NW_FP */
#if defined(XNU_TARGET_OS_OSX) && __has_feature(ptrauth_calls)
#include <ptrauth.h>
#define NW_FP __ptrauth(ptrauth_key_function_pointer, 0, 0)
#else
#define NW_FP
#endif
struct nw_wifi_events {
	void (*NW_FP scan_done)(void);
	void (*NW_FP connect_done)(int result);
	void (*NW_FP link_lost)(int reason);
	void (*NW_FP rx)(const uint8_t *eth, size_t len);
};
struct nw_wifi_stats { uint32_t stage, scans, frames, beacons, bss_seen; int last_err; };
extern struct nw_wifi_stats nw_wifi_stats __attribute__((weak));
extern void nw_wifi_set_events(const struct nw_wifi_events *ev) __attribute__((weak));
extern int nw_wifi_scan(const uint8_t *ssid, size_t len) __attribute__((weak));
extern int nw_wifi_bss_count(void) __attribute__((weak));
extern int nw_wifi_bss_get(int i, struct nw_bss_info *out) __attribute__((weak));
extern int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid, const char *pass, size_t plen) __attribute__((weak));
extern void nw_wifi_disconnect(void) __attribute__((weak));
extern int nw_wifi_tx(const uint8_t *eth, size_t len) __attribute__((weak));
extern void nw_wifi_status_get(struct nw_wifi_status *st) __attribute__((weak));

/*
 * boot-arg icewifi_ios (0 or absent: all of K2 off, the kernel behaves as K1):
 *   bit 0 (1)  on: en0, registry, /arm-io/wlan, Apple80211, the station for iPadOS
 *   bit 1 (2)  a scan asked for while joined really scans (default: answered from the last results)
 *   bit 2 (4)  the association event always in the 540-byte iPadOS 27 form
 *   bit 3 (8)  the association event always without data (iOS 16.5 form); neither bit: by the join request's length
 */
#define ICEWLAN_ON              1u
#define ICEWLAN_SCAN_JOINED     2u
#define ICEWLAN_EVENT_27        4u
#define ICEWLAN_EVENT_LEGACY    8u
#define ICEWLAN_EVENT_EMPTY     0x10u   /* 46cn4h: force the join-done event without data */
extern int redwood_apple80211_assoc_event_form;         /* redwood_apple80211.c */
extern bool hakios_iceland_unit_id(char *id, size_t n);      /* hakios_iceland_bt.c (P123-102) */
#if defined(XNU_TARGET_OS_OSX)
extern const uint8_t *hakios_iceland_wifi_blob(const char *name, uint64_t *size);   /* hakios_iceland_pcie.c: the private pack */
#endif
static uint32_t wlan_args;
static bool wlan_args_read;
static uint8_t wlan_address[6];
static bool wlan_have_address, wlan_early_done, wlan_station_up, wlan_stopped, wlan_address_none;

static uint32_t
args(void)
{
	if (!wlan_args_read) {
		wlan_args_read = true;
		if (!PE_parse_boot_argn("icewifi_ios", &wlan_args, sizeof(wlan_args))) {
			wlan_args = 0;
		}
	}
	return wlan_args;
}

/* true when iPadOS's Wi-Fi side owns the station: an in-kernel test join (K1's) must then step aside */
bool
hakios_iceland_wlan_owns(void)
{
	return (args() & ICEWLAN_ON) != 0 && nw_wifi_tx != NULL;
}

static void
ms(uint32_t n)
{
	delay_for_interval(n, NSEC_PER_MSEC);
}

/* ---- the address ---- */

static int
hexval(uint8_t c)
{
	return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
}

/* Android's wlan_mac.bin (in md1 fw/, private): lines "Intf0MacAddress=001122334455"; the first interface's */
static bool
address_from_file(uint8_t *a)
{
	uint64_t size = 0;
	const uint8_t *d = redwood_image_file("fw", "wlan_mac.bin", &size, NULL);
	uint64_t at = 0;
	unsigned k = 0;

	if (d == NULL || size == 0) {
		return false;
	}
	while (at < size && d[at] != '=') {
		at++;
	}
	for (at++; at < size && k < 12; at++) {
		int v = hexval(d[at]);

		if (v < 0) {
			break;
		}
		a[k / 2] = (uint8_t)((k & 1) ? (a[k / 2] << 4 | v) : v);
		k++;
	}
	return k == 12 && !(a[0] & 1) && (a[0] | a[1] | a[2] | a[3] | a[4] | a[5]) != 0;
}

/*
 * P123-102, boot-arg icewifi_mac (built in =1; 0 = as before: the driver makes a random address at every start). On macOS
 * hakios_iceland_wlan_owns() is false (icewifi_ios is the iPadOS route), so the driver asked for wlan_mac.bin, got "not
 * present" and said "the firmware and the board give no address: a made-up one is used": the router saw a new device at
 * every start (5 starts, 5 addresses). Now the driver gets one address, the same every time: wifi_mac= if given, else the
 * file, else sha256("iceland-wifi:" unit id), the first 6 bytes, locally administered, not multicast; the unit id is the SoC
 * serial in SMEM that icebt_bdaddr uses (labelled apart, so the two addresses are unrelated). The log shows a 4-digit tag
 * of the address, never the address or the id. Without a unit id the driver keeps its random address.
 */
static bool
wlan_mac_fix(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_mac", &v, sizeof(v));   /* default 0 here; built in =1 */
		on = v != 0;
	}
	return on;
}

/*
 * P123-102 (review RW-9): the id is 32 bits, so an address made from it alone gives the serial back to anyone who knows the
 * recipe. When the private Wi-Fi pack carries wlan_salt.bin (16 random bytes the owner's add-network-key.sh put there, never
 * written by the kernel), they are mixed into the hash: nobody can get the serial back from the address, and it stays the same
 * every start. A pack without that entry gives today's address (the id alone).
 */
static bool
address_from_unit(uint8_t *a)
{
	char id[48];
	SHA256_CTX c;
	uint8_t d[32];
	const uint8_t *salt = NULL;
	uint64_t salt_size = 0;

	if (!hakios_iceland_unit_id(id, sizeof(id))) {
		return false;
	}
#if defined(XNU_TARGET_OS_OSX)
	salt = hakios_iceland_wifi_blob("wlan_salt.bin", &salt_size);
#endif
	SHA256_Init(&c);
	SHA256_Update(&c, "iceland-wifi:", 13);
	SHA256_Update(&c, id, strlen(id));
	if (salt != NULL && salt_size == 16) {
		SHA256_Update(&c, salt, 16);
	}
	SHA256_Final(d, &c);
	memcpy(a, d, 6);
	a[0] = (uint8_t)((a[0] | 0x02) & ~0x01);
	memset(id, 0, sizeof(id));
	memset(d, 0, sizeof(d));
	return true;
}

/*
 * The radio's own address from boot-arg wifi_mac (six bytes in hexadecimal with colons between), if one was given and it is
 * a station's (not multicast, not zero). The log says that one was given and how long it was, not which. K4b (R34): moved
 * here from redwood_wifi.c's redwood_wifi_radio_address (gone with that file); its lines were "wifi: N: ...".
 */
static bool
wlan_mac_word(uint8_t *out)
{
	char text[32] = "";
	uint8_t bytes[6];
	unsigned count = 0, digits = 0, value = 0;
	bool good;

	if (!PE_parse_boot_arg_str("wifi_mac", text, sizeof(text)) || text[0] == 0) {
		say("the driver asks for the radio's address: none was given (wifi_mac)\n");
		return false;
	}
	good = true;
	for (const char *c = text;; c++) {
		int digit = *c >= '0' && *c <= '9' ? *c - '0' : *c >= 'a' && *c <= 'f' ? *c - 'a' + 10 : *c >= 'A' && *c <= 'F' ?
		    *c - 'A' + 10 : -1;

		if (digit >= 0 && digits < 2) {
			value = value << 4 | (unsigned)digit;
			digits++;
		} else if ((*c == ':' || *c == 0) && digits != 0 && count < 6) {
			bytes[count++] = (uint8_t)value;
			digits = value = 0;
		} else {
			good = false;
		}
		if (*c == 0 || !good) {
			break;
		}
	}
	good = good && count == 6 && !(bytes[0] & 1) && (bytes[0] | bytes[1] | bytes[2] | bytes[3] | bytes[4] | bytes[5]) != 0;
	say("the driver asks for the radio's address: one was given, %lu characters, %s\n", (unsigned long)strlen(text),
	    good ? "six bytes: it is the radio's for this run" : "WHICH IS NOT A STATION'S ADDRESS: not used");
	if (good) {
		memcpy(out, bytes, sizeof(bytes));
	}
	return good;
}

/* op2pro/oppomini (iceappleid=1): use /chosen/mac-address-wifi0 (IDENTITY.BIN == NVRAM ROM) so Wi-Fi en0 MAC matches NVRAM ROM */
static bool
address_from_chosen_wifi0(uint8_t *out)
{
#if defined(XNU_TARGET_OS_OSX)
	uint32_t aid = 0;
	DTEntry chosen = NULL;
	const void *prop = NULL;
	unsigned int size = 0;

	if (!PE_parse_boot_argn("iceappleid", &aid, sizeof(aid)) || aid != 1) {
		return false;
	}
	if (SecureDTLookupEntry(NULL, "/chosen", &chosen) != kSuccess || chosen == NULL) {
		return false;
	}
	if (SecureDTGetProperty(chosen, "mac-address-wifi0", &prop, &size) != kSuccess || prop == NULL || size != 6) {
		return false;
	}
	const uint8_t *b = (const uint8_t *)prop;
	if ((b[0] & 0x01) != 0 || (b[0] | b[1] | b[2] | b[3] | b[4] | b[5]) == 0) {
		return false;
	}
	memcpy(out, b, 6);
	return true;
#else
	(void)out;
	return false;
#endif
}

/* en0's and the radio's address, the same: decided once (wifi_mac=, else md1 fw/wlan_mac.bin, else /chosen/mac-address-wifi0 under iceappleid=1, else unit id) */
static void
address(uint8_t *out)
{
	if (!wlan_have_address) {
		if (wlan_mac_word(wlan_address)) {
			say("the radio's address: given (wifi_mac)\n");
		} else if (address_from_file(wlan_address)) {
			say("the radio's address: the tablet's own (fw/wlan_mac.bin)\n");
		} else if (address_from_chosen_wifi0(wlan_address)) {
			say("the radio's address: /chosen/mac-address-wifi0 (iceappleid=1, matches NVRAM ROM)\n");
		} else if (wlan_mac_fix() && address_from_unit(wlan_address)) {
			say("the radio's address: made from the unit's id (icewifi_mac)\n");   /* no tag: with the Bluetooth tag it gave the serial away */
		} else if (!hakios_iceland_wlan_owns()) {
			wlan_address_none = true;       /* macOS without a unit id: no file, the driver keeps its random address */
			say("the radio's address: no unit id (icewifi_mac): the driver makes its own\n");
		} else {
			static const uint8_t made[6] = { 0x02, 0x1c, 0xe1, 0x00, 0x00, 0x01 };

			memcpy(wlan_address, made, 6);
			say("the radio's address: none known, a locally administered one is made (wifi_mac= gives one)\n");
		}
		wlan_have_address = true;
	}
	memcpy(out, wlan_address, 6);
}

/* the driver asks for wlan_mac.bin (lx_fw_get): the same address, in Android's form. false when K2 is off. */
bool
hakios_iceland_wlan_fw_mac(const uint8_t **data, size_t *size)
{
	static char text[40];
	uint8_t a[6];

	if (!hakios_iceland_wlan_owns() && !wlan_mac_fix()) {
		return false;
	}
	address(a);
	if (wlan_address_none) {
		return false;
	}
	snprintf(text, sizeof(text), "Intf0MacAddress=%02X%02X%02X%02X%02X%02X\n", a[0], a[1], a[2], a[3], a[4], a[5]);
	*data = (const uint8_t *)text;
	*size = strlen(text);
	return true;
}

/* ---- the link behind en0 ---- */

static uint8_t tx_frame[REDWOOD_NET_FRAME_MAX];
static uint64_t tx_frames, tx_dropped, rx_frames;

/* redwood_net.c calls this under its transmit lock: one at a time. nw_wifi_tx copies the frame into its queue. */
static bool
link_transmit(mbuf_t packet, size_t length)
{
	if (length > sizeof(tx_frame) || nw_wifi_tx == NULL || mbuf_copydata(packet, 0, length, tx_frame) != 0) {
		tx_dropped++;
		return false;
	}
	if (nw_wifi_tx(tx_frame, length) != 0) {
		tx_dropped++;
		return false;
	}
	tx_frames++;
	return true;
}

static struct redwood_net_link wlan_link = {
	.name = "the tablet's radio (ath12k, WCN7860)",
	.wireless = true,
	.up = false,
	.transmit = link_transmit,
};

/* from hakios_iceland_ath12k_init(), before the driver's thread: en0 is there before iPadOS's Wi-Fi side looks */
void
hakios_iceland_wlan_early(void)
{
	if (!(args() & ICEWLAN_ON)) {
		return;
	}
	if (nw_wifi_tx == NULL) {
		say("icewifi_ios=%u: the driver's object is not in this kernel: no en0\n", args());
		return;
	}
	if (wlan_early_done) {
		return;
	}
	wlan_early_done = true;
	redwood_apple80211_driver_name = "iceland: ath12k for the WCN7860";
	redwood_apple80211_assoc_event_form = (args() & ICEWLAN_EVENT_27) ? 1 : (args() & (ICEWLAN_EVENT_LEGACY | ICEWLAN_EVENT_EMPTY)) ? 2 : 0;
	address(wlan_link.address);
	say("icewifi_ios=%u: en0 %s\n", args(), redwood_net_attach(&wlan_link) ?
	    "made, the radio behind it (link down until a network is joined)" : "NOT MADE: there is another link behind en0");
}

/* ---- the driver's events (on its thread: no sleeping) ---- */

static volatile int ev_scan_done, ev_join_done, ev_join_result;

static void
ev_scan(void)
{
	ev_scan_done = 1;
}

static void
ev_join(int result)
{
	ev_join_result = result;
	ev_join_done = 1;
	if (result == NW_RES_OK) {
		redwood_net_link_state(true);   /* authorized: nw_sta.c reports OK only after the keys and AUTHORIZED */
	}
}

static void
ev_lost(int reason)
{
	say("the network is lost (reason %d)\n", reason);
	redwood_net_link_state(false);
	redwood_sta_lost(ECONNRESET);
}

static void
ev_rx(const uint8_t *eth, size_t len)
{
	rx_frames++;
	redwood_net_input(eth, len);
}

static const struct nw_wifi_events wlan_events = { ev_scan, ev_join, ev_lost, ev_rx };

/* before nw_wifi_start(): the events are iPadOS's */
void
hakios_iceland_wlan_events(void)
{
	if (hakios_iceland_wlan_owns() && nw_wifi_set_events != NULL) {
		nw_wifi_set_events(&wlan_events);
		say("the driver's events go to en0 and Apple80211\n");
	}
}

/* ---- the station's operations (on redwood_sta.c's thread: they may wait) ---- */

/* wait for a flag an event sets, at most `most` ms: true when it was set */
static bool
wait_flag(volatile int *flag, uint32_t most)
{
	for (uint32_t waited = 0; !*flag && waited < most; waited += 20) {
		ms(20);
	}
	return *flag != 0;
}

static uint32_t
station_state(void)
{
	struct nw_wifi_status s;

	if (nw_wifi_status_get == NULL) {
		return NW_STA_OFF;
	}
	nw_wifi_status_get(&s);
	return s.state;
}

static int
sta_power(bool on)
{
	say("power %s asked\n", on ? "on" : "off");
	if (!on && nw_wifi_disconnect != NULL) {
		nw_wifi_disconnect();
		redwood_net_link_state(false);
	}
	return 0;
}

static int
sta_scan(const struct redwood_sta_scan *what)
{
	static unsigned cached;
	uint32_t state = station_state();

	/* joining or joined: a scan takes the radio off its channel for seconds; the last results are answered (sheng) */
	if (state >= NW_STA_AUTH && !(args() & ICEWLAN_SCAN_JOINED)) {
		if (++cached <= 8 || cached % 64 == 0) {
			say("scan %u while joined (state %u): answered from the last results\n", cached, state);
		}
		return 0;
	}
	ev_scan_done = 0;
	(void)nw_wifi_scan(what != NULL && what->ssid_length ? what->ssid : NULL, what != NULL ? what->ssid_length : 0);
	/* a scan that runs already (the driver's own first one) ends as this one would */
	if (!wait_flag(&ev_scan_done, 15000)) {
		say("a scan did not end in 15 s: what was heard so far is answered\n");
	}
	return 0;
}

static struct redwood_sta_bss heard_one;

static void
sta_heard(void (*each)(const struct redwood_sta_bss *bss, void *context), void *context)
{
	struct nw_bss_info *bp = kalloc_data(sizeof(*bp), Z_WAITOK | Z_ZERO);   /* gain W2: 1536 B of elements: heap, not __DATA */
	int n = bp != NULL && nw_wifi_bss_count != NULL ? nw_wifi_bss_count() : 0, given = 0;

	for (int i = 0; i < n; i++) {
		if (nw_wifi_bss_get(i, bp) != 0) {
			continue;
		}
		bzero(&heard_one, sizeof(heard_one));
		memcpy(heard_one.bssid, bp->bssid, 6);
		heard_one.ssid_length = bp->ssid_len > 32 ? 32 : bp->ssid_len;
		memcpy(heard_one.ssid, bp->ssid, heard_one.ssid_length);
		heard_one.frequency = (uint16_t)bp->freq_mhz;
		heard_one.rssi = bp->signal_dbm;
		heard_one.beacon_interval = bp->beacon_int;
		heard_one.capability = bp->caps;
		heard_one.age_ms = bp->age_ms;
		heard_one.elements_length = bp->ie_len > sizeof(heard_one.elements) ? sizeof(heard_one.elements) : bp->ie_len;   /* gain W2 icewifi_ie: bp->ie grew to 1536, heard_one.elements holds 1024 */
		memcpy(heard_one.elements, bp->ie, heard_one.elements_length);
		each(&heard_one, context);
		given++;
	}
	if (bp != NULL) {
		kfree_data(bp, sizeof(*bp));
	}
	{
		static unsigned said;

		if (++said <= 16 || said % 32 == 0) {
			say("scan results for Apple80211: %d networks (scan %u)\n", given, said);
		}
	}
}

static int
sta_join(const struct redwood_sta_join *what)
{
	static const uint8_t none[6];
	char pass[65];
	size_t plen = 0;
	const uint8_t *bssid = memcmp(what->bssid, none, 6) != 0 ? what->bssid : NULL;

	/* joined or joining: the driver's one request slot must see the disconnect through before the connect (sheng) */
	if (station_state() >= NW_STA_AUTH && nw_wifi_disconnect != NULL) {
		say("a join while joined: the old network is left first\n");
		nw_wifi_disconnect();
		redwood_net_link_state(false);
		for (uint32_t waited = 0; station_state() >= NW_STA_AUTH && waited < 2000; waited += 10) {
			ms(10);
		}
	}
	if (what->security == REDWOOD_STA_WPA2_PSK) {
		if (what->passphrase_length != 0) {
			plen = what->passphrase_length > 63 ? 63 : what->passphrase_length;
			memcpy(pass, what->passphrase, plen);
		} else {
			/* the key itself (wifid's cipher 6): 64 hexadecimal digits are taken as the PMK (nw_sta.c) */
			for (int i = 0; i < 32; i++) {
				snprintf(pass + 2 * i, 3, "%02x", what->pmk[i]);
			}
			plen = 64;
		}
		pass[plen] = 0;
	}
	say("join asked: %s, %s access point, %s\n", what->security == REDWOOD_STA_WPA2_PSK ? "WPA2-PSK" : "open",
	    bssid != NULL ? "a given" : "any", plen == 64 ? "a PMK" : plen ? "a passphrase" : "no key");
	ev_join_done = 0;
	if (nw_wifi_connect(what->ssid, what->ssid_length, bssid, plen ? pass : NULL, plen) != 0) {
		memset_s(pass, sizeof(pass), 0, sizeof(pass));
		return EIO;
	}
	memset_s(pass, sizeof(pass), 0, sizeof(pass));
	if (!wait_flag(&ev_join_done, 30000)) {
		say("join: no answer from the driver in 30 s\n");
		return ETIMEDOUT;
	}
	say("join: the driver says %d\n", ev_join_result);
	switch (ev_join_result) {
	case NW_RES_OK:
		return 0;
	case NW_RES_NOT_FOUND:
		return ENOENT;
	case NW_RES_TIMEOUT:
		return ETIMEDOUT;
	case NW_RES_BAD_KEY:
		return EAUTH;
	case NW_RES_REJECTED:
		return ECONNREFUSED;
	case NW_RES_UNSUPPORTED:
		return ENOTSUP;
	default:
		return EIO;
	}
}

static int
sta_leave(void)
{
	say("leave asked\n");
	if (nw_wifi_disconnect != NULL) {
		nw_wifi_disconnect();
	}
	redwood_net_link_state(false);
	return 0;
}

static void
sta_state(struct redwood_sta_state *st)
{
	struct nw_wifi_status s;

	bzero(st, sizeof(*st));
	if (nw_wifi_status_get == NULL) {
		return;
	}
	nw_wifi_status_get(&s);
	switch (s.state) {
	case NW_STA_OFF:
		st->phase = REDWOOD_STA_OFF;
		break;
	case NW_STA_IDLE:
		st->phase = REDWOOD_STA_IDLE;
		break;
	case NW_STA_SCANNING:
		st->phase = REDWOOD_STA_SCANNING;
		break;
	case NW_STA_UP:
		st->phase = REDWOOD_STA_JOINED;
		break;
	default:
		st->phase = REDWOOD_STA_JOINING;
		break;
	}
	memcpy(st->bss.bssid, s.bssid, 6);
	st->bss.ssid_length = s.ssid_len > 32 ? 32 : s.ssid_len;
	memcpy(st->bss.ssid, s.ssid, st->bss.ssid_length);
	st->bss.frequency = (uint16_t)s.freq_mhz;
	st->bss.rssi = s.signal_dbm;
}

/* what the radio may tune to: 2.4 GHz 1-13, 5 GHz (52-64 and 100-144 passive, radar); 6 GHz is left out as the station
 * code leaves it out of its scans */
static unsigned
sta_channels(struct redwood_sta_channel *c, unsigned most)
{
	static const uint16_t five[] = { 5180, 5200, 5220, 5240, 5260, 5280, 5300, 5320, 5500, 5520, 5540, 5560, 5580, 5600,
		                         5620, 5640, 5660, 5680, 5700, 5720, 5745, 5765, 5785, 5805, 5825 };
	unsigned n = 0;

	for (unsigned ch = 1; ch <= 13 && n < most; ch++) {
		c[n].frequency = (uint16_t)(2407 + 5 * ch);
		c[n++].flags = 0;
	}
	for (unsigned i = 0; i < sizeof(five) / sizeof(five[0]) && n < most; i++) {
		bool radar = five[i] >= 5260 && five[i] <= 5720;

		c[n].frequency = five[i];
		c[n++].flags = radar ? REDWOOD_STA_CHANNEL_PASSIVE | REDWOOD_STA_CHANNEL_RADAR : 0;
	}
	return n;
}

static struct redwood_sta_ops wlan_ops = {
	.power = sta_power,
	.scan = sta_scan,
	.heard = sta_heard,
	.join = sta_join,
	.leave = sta_leave,
	.state = sta_state,
	.channels = sta_channels,
};

/* en0's IPv4 state for the log, without the address: whether there is one, self-assigned (DHCP failed) or not */
static void
say_en0(void)
{
	ifnet_t ifp = NULL;
	ifaddr_t *list = NULL;
	const char *what = "no IPv4 address";
	struct ifnet_stats_param stats = { 0 };

	if (ifnet_find_by_name("en0", &ifp) != 0 || ifp == NULL) {
		return;
	}
	if (ifnet_get_address_list_family(ifp, &list, AF_INET) == 0 && list != NULL) {
		if (list[0] != NULL) {
			struct sockaddr_in a = { 0 };

			if (ifaddr_address(list[0], (struct sockaddr *)&a, sizeof(a)) == 0) {
				const uint8_t *b = (const uint8_t *)&a.sin_addr;

				what = b[0] == 169 && b[1] == 254 ? "a self-assigned IPv4 address (169.254/16: DHCP was not answered)" :
				    "an IPv4 address from DHCP";
			}
		}
		ifnet_free_address_list(list);
	}
	(void)ifnet_stat(ifp, &stats);
	say("en0: %s, flags %#x; packets in %llu out %llu; radio frames: %llu sent, %llu dropped, %llu received\n", what,
	    ifnet_flags(ifp), stats.packets_in, stats.packets_out, tx_frames, tx_dropped, rx_frames);
	ifnet_release(ifp);
}

/* from the driver's loop: the station is attached once the driver's interface is up (stage 4) */
void
hakios_iceland_wlan_poll(void)
{
	static uint64_t said_at;
	uint64_t now = mach_absolute_time(), ns;

	if (!hakios_iceland_wlan_owns() || wlan_stopped) {
		return;
	}
	if (!wlan_station_up && &nw_wifi_stats != NULL && nw_wifi_stats.stage >= 4) {
		struct nw_wifi_status s;

		wlan_station_up = true;
		address(wlan_ops.address);
		if (nw_wifi_status_get != NULL) {
			nw_wifi_status_get(&s);
			/* (compared, never printed) */
			say("the radio's address %s en0's\n", memcmp(s.mac, wlan_ops.address, 6) == 0 ? "is" :
			    "IS NOT (frames for en0 will not arrive; mk-ath12k.sh 13 / wlan_mac.bin)");
		}
		redwood_sta_attach(&wlan_ops);
		say("the station is attached: iPadOS is told the radio is on\n");
	}
	absolutetime_to_nanoseconds(now - said_at, &ns);
	if (wlan_station_up && ns > 30ull * NSEC_PER_SEC) {
		said_at = now;
		say_en0();
	}
}

/* before nw_wifi_stop(): iPadOS sees the link go, the station leaves, and what was asked is said once */
void
hakios_iceland_wlan_stop(void)
{
	if (!hakios_iceland_wlan_owns() || wlan_stopped) {
		return;
	}
	wlan_stopped = true;
	say_en0();
	redwood_net_link_state(false);
	if (wlan_station_up) {
		redwood_sta_attach(NULL);
	}
	redwood_apple80211_summary();
	say("stopped\n");
}
