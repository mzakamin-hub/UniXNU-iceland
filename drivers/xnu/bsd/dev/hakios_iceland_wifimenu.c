/*
 * iceland icewifi_menu (default 1, with icewifi_net=1 or 2): macOS's own Wi-Fi menu on our Wi-Fi. en0 (iokit/Native/
 * NullEthernet, the carrier of the station's frames, hakios_iceland_net.c) is shown to macOS as a Wi-Fi interface,
 * airportd scans and joins through it, and the password typed in the menu is airportd's (its keychain on Data).
 *
 * The way is sheng's (UniXNU-sheng c8f92b2, BSD-2-Clause-Patent, ported with attribution; macOS 27.3 26C5035r layouts
 * as sheng read them; proof there: PR #86 scans error 0, 5-13 networks, associated; #134 + Ath12kWifi #9 wake scans):
 *   - identity (ShengEthernet.cpp:8-16, :201, :279-283): the controller carries IOClassNameOverride = "IO80211Controller"
 *     (SystemConfiguration classifies by IOObjectConformsTo), its medium is IEEE 802.11 auto, the interface has
 *     IO80211InterfaceRole = Infrastructure, IOInterfaceName, the ifnet subfamily Wi-Fi, NativeSandboxGrantProcess =
 *     airportd,sharingd,wifivelocityd. Here: NativeNullEthernet.cpp, bsd/net/kpi_interface.c (the subfamily at the
 *     ifnet's allocation, where sheng's setInterfaceSubType puts it), iokit/Kernel/IOUserClient.cpp (the grant).
 *   - the requests (WifiNet.cpp:499-760, WifiScan.h, WifiScanResult.h, WifiScanPolicy.h): Apple80211 gets and sets as
 *     ioctls on en0 (bsd/net/if.c) and through the type-0 user client (ShengEthernet.cpp:76-212; here
 *     iokit/Kernel/HakiosIcelandWifiMenu.cpp), answered from our station (hakios_iceland_ath12k.c, ath12k.o's nw_wifi_*);
 *     events of class 6 subclass 1 to the framework (kev_post_msg).
 *   - joins: airportd's ASSOCIATE carries the passphrase (cipher 10) or a PMK (cipher 6). The PMK of a passphrase is made
 *     here (hakios_iceland_pbkdf2.h, PBKDF2-HMAC-SHA1 4096, host-tested) and goes to the station as 64 hex digits, as the
 *     private-record join (W2) does; a PMK passes through. WPA2-PSK and open networks only: the access point's RSN element
 *     is read and any other security is refused with a log line.
 *   - the fallback (sheng's wifi-aj=2): W2's join from the private records stays. airportd's join always wins (W2's
 *     association is left first); while airportd joins, holds a network or left one less than 60 s ago, and while the
 *     radio is off from the menu, W2 does not join. airportd's request to leave W2's network (it did not make it) is not
 *     carried out (sheng run108: the daemon leaves a foreign association within seconds).
 * Threads: requests come on the daemons' threads; the station is driven only from the driver's thread (its request slot
 * holds one request: a scan must not replace a join), through the mailbox below (hakios_iceland_wifimenu_poll).
 * Never in the log: a network's name, an address (BSSID, MAC), a passphrase, a PMK.
 *
 * WIFI-JOIN (install-6.8.8), boot-arg icewifi_menu_gaps (default 0xf; 0 = install-6.8.7's answers): what airportd needs
 * before its ASSOCIATE that sheng's set (proved on a CCMP-only network) does not give. 6.8.7 listed the networks, but a
 * join from the menu never reached the kernel ("move closer"): IO80211.framework's Apple80211Associate2 builds the
 * 656-byte request in airportd and stops on its own when the card cannot do the network's security.
 *   0x1 CARD_CAPABILITIES (12): bit 1 TKIP and bit 13 WPA as well, the 23-byte bitmap 27.3 asks for. Associate2's RSN
 *       branch for a TKIP group cipher (a WPA/WPA2 mixed network) tests bit 1 and returns -3903 without it; bit 13 is its
 *       WPA fallback, bit 14 (sheng's) the WPA2 gate (UniXNU-piano 5964bddd, BSD-2-Clause-Patent; 27.3 at 0x1c4648bf8 /
 *       0x1c4647bec). The station takes a TKIP group key (nw_sta.c; hakios_iceland_ath12k.c 0x01).
 *   0x2 CHANNELS_INFO (207, 10016 bytes): airportd's copyChanInfoListForInterfaceWithName ("Failed to query current
 *       ChannelInfoList, returned error code -3903" at every scan) got EOPNOTSUPP. Answered with the layout of
 *       redwood_apple80211.c / piano's fillChannelsInfo (16-bit count at 0x0c, a byte per channel in six rows from
 *       0x32e, a 32-bit flags word per channel at 0x12d0). The channel set (here and SUPPORTED_CHANNELS 27): the station
 *       scans every enabled 2.4 and 5 GHz channel of its wiphy (nw_sta.c do_scan, 6 GHz left out); 2.4 GHz 1-13 and the
 *       5 GHz non-radar channels (piano's 22), and every channel a held network was heard on.
 *   0x4 DRIVER_AVAILABLE (event 55, a 0xf8-byte record, available at +8): airportd's device node starts unavailable
 *       and its joins are refused while it is (piano 246da770): posted at the first request after the framework's
 *       connection opens and when the radio is turned on or off from the menu.
 *   0x8 RSN_IE (46) set accepted, as AUTH_TYPE and CIPHER_KEY are (the security sets Associate2 may send first; piano's
 *       handler accepts them, the join request carries the security itself).
 * POWER_DEBUG_INFO (115, 2600 bytes, a diagnostic get) stays refused, as redwood and piano refuse it.
 * Each ASSOCIATE logs "associate requested (security X, auth L/U)" before anything else (no name, no key).
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_time.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kern_event.h>
#include <sys/kern_event_private.h>
#include <sys/param.h>
#include <sys/systm.h>
#include "hakios_iceland_pbkdf2.h"

#define say(...) printf("icewifi_menu: " __VA_ARGS__)
extern uint32_t hakios_icequiet(uint32_t family);       /* osfmk/arm64/loader_return.c */

/* iokit/Native/NullEthernet/NativeNullEthernet.cpp */
extern int native_null_ethernet_is_iface(const void *softc);
extern int native_null_ethernet_name(char *name, size_t size);

/* the station (ath12k.o, as hakios_iceland_ath12k.c declares it); weak: a kernel without the object still links */
struct nw_bss_info {
	uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32];
	uint32_t freq_mhz; int8_t signal_dbm; uint16_t caps, beacon_int; uint32_t age_ms;
	uint16_t ie_len; uint8_t ie[1536];
};
struct nw_wifi_status {
	uint32_t state; int32_t result; uint8_t bssid[6]; uint8_t ssid_len; uint8_t ssid[32]; uint32_t freq_mhz; int8_t signal_dbm;
	uint8_t mac[6]; uint32_t channels;
};
/* (a newer station adds tx_rate_100kbps behind: read into a zeroed 128-byte place, offset 64 is the rate or 0) */
union wm_status {
	struct nw_wifi_status s;
	uint8_t raw[128];
};
extern int nw_wifi_scan(const uint8_t *ssid, size_t len) __attribute__((weak));
extern int nw_wifi_scan_chan(const uint8_t *ssid, size_t len, const uint32_t *freqs, size_t n) __attribute__((weak));
extern int nw_wifi_bss_count(void) __attribute__((weak));
extern int nw_wifi_bss_get(int i, struct nw_bss_info *out) __attribute__((weak));
extern int nw_wifi_connect(const uint8_t *ssid, size_t len, const uint8_t *bssid, const char *pass, size_t plen) __attribute__((weak));
extern void nw_wifi_disconnect(void) __attribute__((weak));
extern void nw_wifi_status_get(struct nw_wifi_status *st) __attribute__((weak));
/*
 * WIFIRACE W1 icewifi_phy (built in =1; 0 = the fixed answers below, as sheng's WifiNet.cpp:682): the station's own
 * snapshot of its link (hakios wifirace tools/ath12k-phy.py, a new call: struct nw_wifi_status cannot grow). mode: 0 none,
 * 1 a, 2 b, 3 g, 4 n, 5 ac, 6 ax (icewifi_he), 7 be (icewifi_eht); rate_from: 1 the driver's transmit rate, 2 the last unicast data frame received.
 * Apple80211's PHY mode bits (apple80211_var.h as itlwm and piano carry it): 0x1 auto, 0x2 11a, 0x4 11b, 0x8 11g,
 * 0x10 11n, 0x80 11ac, 0x100 11ax (itlwm's apple80211_var.h). Supported = what this station negotiates: 11ax
 * with icewifi_he (the driver object sends its HE element to an HE access point). 802.11be has no bit of its own
 * in that header: an EHT link (icewifi_eht) is answered 0x100 and named 802.11be in the log.
 */
struct nw_wifi_phy {
	uint32_t size; uint8_t mode, nss, mcs, gi; uint16_t width_mhz; uint8_t rate_from, pad;
	uint32_t rate_100kbps, tx_100kbps, rx_100kbps;
};
extern void nw_wifi_phy_get(struct nw_wifi_phy *p) __attribute__((weak));
extern int hakios_iceland_wifi_phy(void);
extern int hakios_iceland_wifi_he(void);
extern int hakios_iceland_wifi_fj(void);
enum { NW_STA_OFF, NW_STA_IDLE, NW_STA_SCANNING, NW_STA_AUTH, NW_STA_ASSOC, NW_STA_KEYS, NW_STA_UP };
enum { NW_RES_OK = 0, NW_RES_NOT_FOUND = 1, NW_RES_TIMEOUT = 2, NW_RES_REJECTED = 3, NW_RES_BAD_KEY = 4 };

int hakios_iceland_wifimenu_on(void);
void hakios_iceland_wifimenu_init(void);
int hakios_iceland_wifimenu_ifp(const void *softc);
int hakios_iceland_wifimenu_ioctl(unsigned long cmd, void *data, int superuser);
int hakios_iceland_wifimenu_kreq(unsigned long cmd, void *req, void *buffer, uint32_t capacity);
int hakios_iceland_wifimenu_poll(void);
int hakios_iceland_wifimenu_holds(void);
void hakios_iceland_wifimenu_event(int kind, int value);
void hakios_iceland_wifimenu_opened(void);
void hakios_iceland_wifimenu_close(void);

#define WM_SET 0x802869c8ul     /* SIOCSA80211, _IOW('i', 200, struct apple80211req) */
#define WM_GET 0xc02869c9ul     /* SIOCGA80211, _IOWR('i', 201, struct apple80211req) */

struct wm_req {
	char name[16];
	int32_t type, val;
	uint32_t len;
	uint32_t kern;          /* the layout's padding: 1 when data is a kernel buffer (the user client's) */
	uint64_t data;
};
_Static_assert(sizeof(struct wm_req) == 40 && __builtin_offsetof(struct wm_req, data) == 32, "apple80211req");

enum {
	kSsid = 1, kAuthType = 2, kCipherKey = 3, kChannel = 4, kPowerSave = 5, kTxPower = 7, kRate = 8, kBssid = 9, kScanReq = 10,
	kScanResult = 11, kCardCaps = 12, kState = 13, kPhyMode = 14, kOpMode = 15, kRssi = 16, kNoise = 17, kPower = 19,
	kAssociate = 20, kAssociateResult = 21, kDisassociate = 22, kSupportedChannels = 27, kLocale = 28, kDeauth = 29,
	kDriverVersion = 43, kHardwareVersion = 44, kRsnIe = 46, kCountryCode = 51, kScanReqMultiple = 86, kScanCacheClear = 90,
	kCurrentNetwork = 103, kPowerDebugInfo = 115, kChannelsInfo = 207, kHwSupportedChannels = 254, kAbortScan = 382,
};
enum { kEvPower = 1, kEvSsid = 2, kEvBssid = 3, kEvLink = 4, kEvAssocDone = 9, kEvScanDone = 10, kEvDriverAvailable = 55 };
/* icewifi_menu_gaps (the top of the file) */
enum { GAP_CAPS = 0x1, GAP_CHANINFO = 0x2, GAP_AVAILABLE = 0x4, GAP_RSNIE = 0x8, GAP_ALL = 0xf };
enum { kAssocPending = 0, kAssocOk = 1, kAssocFailed = 2, kAssocTimeout = 9, kAssocBadKey = 21 };

struct wm_chan { uint32_t version, channel, flags; };
struct wm_result {                      /* 26C5035r scan record (sheng WifiScanResult.h) */
	uint32_t version; struct wm_chan ch; uint16_t noise_known; int16_t noise, snr, rssi; uint16_t beacon_interval, capability;
	uint8_t bssid[6]; uint8_t rate_count, unused0; uint32_t rates[15]; uint8_t ssid_length, ssid[32], unused1[3]; uint32_t age_ms;
	uint8_t flags, unused2; uint16_t elements_length; uint8_t elements[2048];
	uint8_t unused3[68];
	uint64_t timestamp;
	uint8_t unused4[16];
};
_Static_assert(sizeof(struct wm_result) == 0x8e8 && __builtin_offsetof(struct wm_result, ssid_length) == 0x60 &&
    __builtin_offsetof(struct wm_result, age_ms) == 0x84 && __builtin_offsetof(struct wm_result, elements) == 0x8c &&
    __builtin_offsetof(struct wm_result, timestamp) == 0x8d0, "scan record");
struct wm_net {
	uint32_t ssid_length; uint8_t ssid[32]; uint8_t bssid[6], unused[2];
	uint32_t key_version, key_length, key_cipher; uint16_t key_flags, key_index; uint8_t key[64];
};
struct wm_assoc {                       /* legacy: 592 bytes */
	uint32_t version; uint16_t mode, auth_lower, auth_upper, unused;
	struct wm_net net; uint8_t rest[0x250 - 0x88];
};
struct wm_assoc27 {                     /* 26C5035r __performAssociation: 656 bytes, 32-bit authentication fields */
	uint32_t version; uint16_t mode, unused; uint32_t auth_lower, auth_upper;
	struct wm_net net; uint8_t rest[0x290 - 0x8c];
};
struct wm_assoc_event {                 /* _dispatchAsyncAssocEvent: ten 52-byte AP records, result at 0x214 */
	uint8_t attempts[10][52];
	uint32_t reserved[2], reason, result, has_result;
};
struct wm_link_event {
	uint8_t down, u0[3]; int32_t rssi; uint16_t snr, noise; uint8_t u1[4]; uint8_t involuntary, u2[3]; uint32_t reason, subreason;
	uint8_t u3[4];
};
struct wm_chans { uint32_t version, count; struct wm_chan list[401]; uint32_t unused; };
/* CHANNELS_INFO (207): 10016 bytes (redwood_apple80211.c struct apple80211_channels_info; piano kChannelsInfo*) */
struct wm_chaninfo {
	uint8_t unknown0[12];
	uint16_t count;
	uint8_t unknown1[800];
	uint8_t number[400], indoor[400], dfs[400], passive[400], wide40[400], wide80[400];
	uint8_t unknown2[1602];
	uint32_t flags[400];
	uint8_t unknown3[3600];
} __attribute__((packed));
_Static_assert(sizeof(struct wm_chaninfo) == 0x2720 && __builtin_offsetof(struct wm_chaninfo, count) == 0x0c &&
    __builtin_offsetof(struct wm_chaninfo, number) == 0x32e && __builtin_offsetof(struct wm_chaninfo, dfs) == 0x64e &&
    __builtin_offsetof(struct wm_chaninfo, passive) == 0x7de && __builtin_offsetof(struct wm_chaninfo, flags) == 0x12d0,
    "channels info");
/* DRIVER_AVAILABLE (event 55): 0xf8 bytes, available at +8 (piano DriverAvailability; flags 0: nothing else is parsed) */
struct wm_avail {
	uint32_t version, flags, available, unused0, reason, subreason;
	uint8_t unused1[0xf8 - 24];
};
_Static_assert(sizeof(struct wm_avail) == 0xf8 && __builtin_offsetof(struct wm_avail, available) == 8, "driver available");
_Static_assert(sizeof(struct wm_net) == 0x7c && __builtin_offsetof(struct wm_net, key) == 0x3c &&
    __builtin_offsetof(struct wm_net, key_length) == 0x30 && __builtin_offsetof(struct wm_net, key_cipher) == 0x34, "network");
_Static_assert(sizeof(struct wm_assoc) == 592 && __builtin_offsetof(struct wm_assoc, net) == 0x0c, "legacy join");
_Static_assert(sizeof(struct wm_assoc27) == 656 && __builtin_offsetof(struct wm_assoc27, net) == 0x10, "27.3 join");
_Static_assert(sizeof(struct wm_assoc_event) == 540 && __builtin_offsetof(struct wm_assoc_event, result) == 0x214, "event");
_Static_assert(sizeof(struct wm_link_event) == 32 && sizeof(struct wm_chans) == 4824, "link event, channels");

/* the scan policy (sheng WifiScanPolicy.h): held networks older than 60 s are not handed out; a scan while joining, or
 * on a link younger than 15 s, or within 20 s of the last on-air scan, is answered from the held networks */
#define WM_HELD_MS      60000u
#define WM_SETTLE_MS    15000u
#define WM_RESCAN_MS    20000u
#define WM_SCAN_WAIT_MS 10000u          /* an on-air scan still running then: the held networks go out (airportd waits 12 s) */
#define WM_GRACE_MS     60000u          /* after airportd's join or loss: W2's fallback join waits this long */

enum { JOB_JOIN = 1, JOB_LEAVE = 2, JOB_SCAN = 4 };

struct wm_state {
	bool power, suppress, modern, pending, inflight, draining, keyed;
	bool announce;                  /* DRIVER_AVAILABLE goes out at the next request (a connection opened) */
	bool closed;                    /* WIFI1: the run's end: the station is going, nothing reaches it (wm_lock) */
	uint32_t closed_refused;        /* WIFI1: requests refused since */
	uint32_t gaps;                  /* icewifi_menu_gaps */
	uint8_t owner;                 /* the association's maker: 0 none, 1 W2 (private records), 2 airportd */
	int result;
	uint32_t cursor, scanning, tc_mode, shown, logged[8], refused_leaves;
	uint32_t scan_mhz[8], scan_nmhz, fj_phase;   /* icewifi_fj bit 1: 0 none, 1 channel-first running, 2 full fallback */
	uint64_t done_ms, up_ms, menu_ms, issued_ms, drain_ms;
	/* the driver thread's mailbox */
	uint32_t job;
	uint8_t ssid[32], ssid_len, bssid[6], has_bssid, key_len, scan_ssid[32], scan_ssid_len;
	char key[65];
	thread_call_t tc;
};

static LCK_GRP_DECLARE(wm_grp, "icewifi_menu");
static LCK_MTX_DECLARE(wm_lock, &wm_grp);
static struct wm_state *wm;

static uint64_t
wm_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000ull;
}

int
hakios_iceland_wifimenu_on(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 1, net = 0;

		(void)PE_parse_boot_argn("icewifi_menu", &v, sizeof(v));
		(void)PE_parse_boot_argn("icewifi_net", &net, sizeof(net));
		on = v != 0 && (net == 1 || net == 2);
	}
	return on;
}

int
hakios_iceland_wifimenu_ifp(const void *softc)
{
	return wm != NULL && native_null_ethernet_is_iface(softc);
}

static void
wm_status(union wm_status *u)
{
	bzero(u, sizeof(*u));
	if (nw_wifi_status_get != NULL) {
		nw_wifi_status_get(&u->s);
	}
}

/* what the framework is shown: nothing while the radio is off or an asked-for leave drains */
static void
wm_visible(struct wm_state *w, union wm_status *u)
{
	wm_status(u);
	if (w->suppress && u->s.state < NW_STA_AUTH) {
		w->suppress = false;
	}
	if (!w->power || w->suppress) {
		u->s.state = w->power ? NW_STA_IDLE : NW_STA_OFF;
		u->s.ssid_len = 0;
		u->s.freq_mhz = 0;
		u->s.signal_dbm = 0;
	}
}

/* ---- events: class IEEE 802.11 (6), subclass 1, the interface's name first ---- */
static void
wm_post(uint32_t code, const void *data, uint32_t len)
{
	struct kev_msg m;
	char name[16] = "en0";
	int e;

	bzero(&m, sizeof(m));
	(void)native_null_ethernet_name(name, sizeof(name));
	m.vendor_code = KEV_VENDOR_APPLE;
	m.kev_class = KEV_IEEE80211_CLASS;
	m.kev_subclass = 1;
	m.event_code = code;
	m.dv[0].data_length = sizeof(name);
	m.dv[0].data_ptr = name;
	if (len != 0) {
		m.dv[1].data_length = len;
		m.dv[1].data_ptr = __DECONST(void *, data);
	}
	e = kev_post_msg(&m);
	if (e != 0 || (code != kEvScanDone && wm->shown < 200)) {
		say("event %u (%u B) -> %d\n", code, len, e);
	}
}

static void
wm_post_link(bool up, bool involuntary, int reason, int rssi)
{
	struct wm_link_event ev;

	bzero(&ev, sizeof(ev));
	ev.down = !up;
	ev.involuntary = involuntary;
	ev.reason = (uint32_t)reason;
	ev.rssi = rssi;
	ev.noise = (uint16_t)-95;
	ev.snr = up && rssi > -95 ? (uint16_t)(rssi + 95) : 0;
	wm_post(kEvLink, &ev, sizeof(ev));
	wm_post(kEvSsid, NULL, 0);
	wm_post(kEvBssid, NULL, 0);
}

/* DRIVER_AVAILABLE (55): airportd's device node takes "available" from +8 (icewifi_menu_gaps 0x4) */
static void
wm_post_available(struct wm_state *w, bool available)
{
	struct wm_avail a;

	if (!(w->gaps & GAP_AVAILABLE)) {
		return;
	}
	bzero(&a, sizeof(a));
	a.available = available ? 1 : 0;
	say("driver available: %u\n", a.available);
	wm_post(kEvDriverAvailable, &a, sizeof(a));
}

/* the join's outcome to the framework (event 9; the 27.3 layout when the request was the 656-byte one) */
static void
wm_finish(struct wm_state *w, int station_result)
{
	w->result = station_result == NW_RES_OK ? kAssocOk : station_result == NW_RES_BAD_KEY ? kAssocBadKey :
	    station_result == NW_RES_TIMEOUT ? kAssocTimeout : kAssocFailed;
	if (!w->pending) {
		return;
	}
	w->pending = false;
	if (w->modern) {
		struct wm_assoc_event ev;
		union wm_status u;

		bzero(&ev, sizeof(ev));
		ev.result = (uint32_t)w->result;
		ev.has_result = 1;
		wm_status(&u);
		memcpy(ev.attempts[0], u.s.bssid, 6);
		wm_post(kEvAssocDone, &ev, sizeof(ev));
		bzero(&ev, sizeof(ev));
	} else {
		wm_post(kEvAssocDone, NULL, 0);
	}
}

/* the delayed scan-done: 1 an answer from the held networks, 2 an on-air scan that is still running after 10 s */
static void
wm_tc(__unused thread_call_param_t p0, __unused thread_call_param_t p1)
{
	struct wm_state *w = wm;

	lck_mtx_lock(&wm_lock);
	if (w->tc_mode == 1 || (w->tc_mode == 2 && w->scanning)) {
		if (w->tc_mode == 2) {
			say("an on-air scan runs %u s: the networks held so far go out\n", WM_SCAN_WAIT_MS / 1000);
		}
		w->cursor = 0;
		w->fj_phase = 0;
		w->scan_nmhz = 0;
		wm_post(kEvScanDone, NULL, 0);
	}
	w->tc_mode = 0;
	lck_mtx_unlock(&wm_lock);
}

static void
wm_tc_arm(struct wm_state *w, uint32_t mode, uint32_t ms)
{
	uint64_t at;

	w->tc_mode = mode;
	clock_interval_to_deadline(ms, NSEC_PER_MSEC, &at);
	(void)thread_call_enter_delayed(w->tc, at);
}

/* ---- copies between the request's buffer and ours ---- */
static int
wm_out(const struct wm_req *rq, const void *src, size_t size)
{
	size_t n;

	if (rq->len == 0 || rq->data == 0) {
		return EINVAL;
	}
	n = rq->len < size ? rq->len : size;
	if (rq->kern) {
		memcpy((void *)(uintptr_t)rq->data, src, n);
		return 0;
	}
	return copyout(src, (user_addr_t)rq->data, n);
}

/* raw bytes, their length in len */
static int
wm_bytes(struct wm_req *rq, const void *src, uint32_t size)
{
	uint32_t n;

	if (rq->data == 0) {
		return EINVAL;
	}
	n = rq->len < size ? rq->len : size;
	rq->len = size;
	if (rq->kern) {
		memcpy((void *)(uintptr_t)rq->data, src, n);
		return 0;
	}
	return copyout(src, (user_addr_t)rq->data, n);
}

/* a get without a buffer takes the value in val; one with a buffer gets {version, value} */
static int
wm_value(struct wm_req *rq, uint32_t value)
{
	uint32_t v[2] = { 1, value };

	if (rq->len == 0 || rq->data == 0) {
		rq->val = (int32_t)value;
		return 0;
	}
	return wm_out(rq, v, sizeof(v));
}

static int
wm_in(const struct wm_req *rq, void *dst, size_t size)
{
	size_t n;

	bzero(dst, size);
	if (rq->data == 0) {
		return EINVAL;
	}
	n = rq->len < size ? rq->len : size;
	if (rq->kern) {
		memcpy(dst, (const void *)(uintptr_t)rq->data, n);
		return 0;
	}
	return copyin((user_addr_t)rq->data, dst, n);
}

/* W1 icewifi_phy: the link as the station has it; false = the word is off, or no link is known */
static bool
wm_phy(struct nw_wifi_phy *p)
{
	bzero(p, sizeof(*p));
	if (!hakios_iceland_wifi_phy() || nw_wifi_phy_get == NULL) {
		return false;
	}
	p->size = sizeof(*p);
	nw_wifi_phy_get(p);
	return p->mode >= 1 && p->mode <= 7;   /* 6: 802.11ax (icewifi_he), 7: 802.11be (icewifi_eht) */
}

static uint32_t
wm_u32(const uint8_t *p)
{
	uint32_t v;

	memcpy(&v, p, 4);
	return v;
}

/* ---- the networks ---- */
static void
wm_chan_fill(struct wm_chan *c, uint32_t mhz)
{
	c->version = 1;
	if (mhz >= 4900) {
		c->channel = (mhz - 5000) / 5;
		c->flags = 0x2 | 0x10;
	} else {
		c->channel = mhz == 2484 ? 14 : mhz > 2407 ? (mhz - 2407) / 5 : 0;
		c->flags = 0x2 | 0x8;
	}
}

static void
wm_result_fill(struct wm_result *r, const struct nw_bss_info *b, uint32_t room)
{
	uint64_t now;
	uint32_t ie_room = room > 0x8c ? room - 0x8c : 0;

	bzero(r, sizeof(*r));
	r->version = 1;
	wm_chan_fill(&r->ch, b->freq_mhz);
	r->noise_known = 1;
	r->noise = -95;
	r->rssi = b->signal_dbm;
	r->snr = (int16_t)(b->signal_dbm + 95);
	r->beacon_interval = b->beacon_int;
	r->capability = b->caps;
	memcpy(r->bssid, b->bssid, 6);
	r->ssid_length = b->ssid_len > 32 ? 32 : b->ssid_len;
	memcpy(r->ssid, b->ssid, 32);
	r->age_ms = b->age_ms;
	absolutetime_to_nanoseconds(mach_continuous_time(), &now);
	r->timestamp = now > (uint64_t)b->age_ms * 1000000ull ? now - (uint64_t)b->age_ms * 1000000ull : 0;
	r->elements_length = (uint16_t)(b->ie_len < ie_room ? b->ie_len : ie_room);
	if (r->elements_length > sizeof(b->ie)) {
		r->elements_length = sizeof(b->ie);
	}
	memcpy(r->elements, b->ie, r->elements_length);
}

static int
wm_bss_count(void)
{
	return nw_wifi_bss_count != NULL && nw_wifi_bss_get != NULL ? nw_wifi_bss_count() : 0;
}

/* the AKM suites of the RSN element (00-0F-AC-n -> bit n), bit 16 a WPA1 element; returns 0 WPA2-PSK, 1 open, -1 other */
static int
wm_security(const struct nw_bss_info *b, uint32_t *mask)
{
	bool rsn = false;
	uint32_t m = 0;
	unsigned n = b->ie_len < sizeof(b->ie) ? b->ie_len : sizeof(b->ie);

	for (unsigned o = 0; o + 2 <= n && o + 2u + b->ie[o + 1] <= n; o += 2u + b->ie[o + 1]) {
		const uint8_t *e = b->ie + o + 2;
		unsigned l = b->ie[o + 1];

		if (b->ie[o] == 48 && l >= 8) {
			unsigned at = 2 + 4, pc, ac;

			rsn = true;
			pc = e[at] | e[at + 1] << 8;
			at += 2 + 4 * pc;
			if (at + 2 > l) {
				continue;
			}
			ac = e[at] | e[at + 1] << 8;
			at += 2;
			for (unsigned i = 0; i < ac && at + 4 <= l; i++, at += 4) {
				if (e[at] == 0x00 && e[at + 1] == 0x0f && e[at + 2] == 0xac && e[at + 3] < 16) {
					m |= 1u << e[at + 3];
				}
			}
		} else if (b->ie[o] == 221 && l >= 4 && e[0] == 0x00 && e[1] == 0x50 && e[2] == 0xf2 && e[3] == 1) {
			m |= 1u << 16;
		}
	}
	*mask = m;
	if (rsn) {
		return (m & (1u << 2)) ? 0 : -1;
	}
	return (m & (1u << 16)) || (b->caps & 0x10) ? -1 : 1;
}

/* the country the strongest access point announces (802.11d element 7), else "XX" */
static void
wm_country(struct nw_bss_info *b, char cc[3])
{
	int best = -200;

	cc[0] = 'X'; cc[1] = 'X'; cc[2] = 0;
	for (int i = 0, n = wm_bss_count(); i < n; i++) {
		unsigned len;

		if (nw_wifi_bss_get(i, b) != 0 || b->signal_dbm <= best) {
			continue;
		}
		len = b->ie_len < sizeof(b->ie) ? b->ie_len : sizeof(b->ie);
		for (unsigned o = 0; o + 4 <= len && o + 2u + b->ie[o + 1] <= len; o += 2u + b->ie[o + 1]) {
			if (b->ie[o] == 7 && b->ie[o + 1] >= 2 && b->ie[o + 2] >= 'A' && b->ie[o + 2] <= 'Z' && b->ie[o + 3] >= 'A' &&
			    b->ie[o + 3] <= 'Z') {
				cc[0] = (char)b->ie[o + 2]; cc[1] = (char)b->ie[o + 3]; best = b->signal_dbm;
				break;
			}
		}
	}
}

static uint32_t
wm_state_of(uint32_t s)
{
	return s == NW_STA_SCANNING ? 1 : s == NW_STA_AUTH ? 2 : s == NW_STA_ASSOC || s == NW_STA_KEYS ? 3 : s == NW_STA_UP ? 4 : 0;
}

/* the place one request works in: the largest answer (the channels' description) and a network record */
#define WM_CHANS_MAX 64
struct wm_work {
	union {
		uint8_t raw[sizeof(struct wm_chaninfo)];
		struct wm_chans chans;
		struct wm_chaninfo info;
		struct wm_result res;
		struct wm_assoc legacy;
		struct wm_assoc27 current;
	} o;
	struct nw_bss_info b;
	uint8_t pmk[32];
	char pass[64];
	uint16_t mhz[WM_CHANS_MAX];
};
_Static_assert(sizeof(((struct wm_work *)0)->o) == 0x2720, "the largest answer");

static bool
wm_radar(uint32_t mhz)
{
	return mhz >= 5260 && mhz <= 5720;       /* 5 GHz channels 52-144 */
}

/* the channels: sheng's 20 (icewifi_menu_gaps without 0x2); with it 2.4 GHz 1-13 and the 5 GHz non-radar channels (piano's
 * 22: what the station scans outside radar), and every 2.4 / 5 GHz channel a held network was heard on (its own scans).
 * Ascending; returns the count. */
static unsigned
wm_channels(struct wm_state *w, struct wm_work *k)
{
	static const uint16_t sheng[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 5180, 5200, 5220,
		                          5240, 5745, 5765, 5785, 5805, 5825 };
	static const uint16_t base[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472, 5180,
		                         5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825 };
	const uint16_t *from = (w->gaps & GAP_CHANINFO) ? base : sheng;
	unsigned n = (w->gaps & GAP_CHANINFO) ? sizeof(base) / sizeof(base[0]) : sizeof(sheng) / sizeof(sheng[0]);

	memcpy(k->mhz, from, n * sizeof(k->mhz[0]));
	if (!(w->gaps & GAP_CHANINFO)) {
		return n;
	}
	for (int i = 0, c = wm_bss_count(); i < c && n < WM_CHANS_MAX; i++) {
		uint32_t f;
		unsigned at;

		if (nw_wifi_bss_get(i, &k->b) != 0) {
			continue;
		}
		f = k->b.freq_mhz;
		if (!((f >= 2412 && f <= 2484) || (f >= 5150 && f <= 5895))) {
			continue;
		}
		for (at = 0; at < n && k->mhz[at] < f; at++) {
		}
		if (at < n && k->mhz[at] == f) {
			continue;
		}
		memmove(&k->mhz[at + 1], &k->mhz[at], (n - at) * sizeof(k->mhz[0]));
		k->mhz[at] = (uint16_t)f;
		n++;
	}
	return n;
}

/* ---- sets ---- */
static void
wm_leave(struct wm_state *w, const char *why)
{
	w->job = (w->job & ~(uint32_t)(JOB_JOIN | JOB_SCAN)) | JOB_LEAVE;
	w->fj_phase = 0;
	w->scan_nmhz = 0;
	bzero(w->key, sizeof(w->key));
	w->suppress = true;
	if (w->owner == 2) {
		w->menu_ms = wm_ms();
	}
	w->owner = 0;
	say("leave (%s)\n", why);
	wm_post_link(false, false, 0, 0);
	if (w->pending) {
		wm_finish(w, -1);
	}
}

static int
wm_scan(struct wm_state *w, struct wm_req *rq, struct wm_work *k)
{
	uint8_t *r = k->o.raw;
	uint32_t type = 0, slen = 0;
	const uint8_t *ssid = NULL;
	union wm_status u;
	uint64_t now = wm_ms();
	int held = wm_bss_count();
	bool joining, settling, recent;

	if (!w->power) {
		return ENETDOWN;
	}
	if (rq->type == kScanReq) {
		if (wm_in(rq, r, 0x48)) {
			return EFAULT;
		}
		slen = wm_u32(r + 16);
		ssid = r + 20;
		type = wm_u32(r + 0x34);
	} else {
		/* the request that names networks (0x14e8 B): count at 0x8, 40-byte entries from 0xc, type at 0x200 */
		uint32_t count, named = 0, wildcard = 0;

		if (wm_in(rq, r, 0x204) || rq->len < 0x204) {
			return EINVAL;
		}
		count = wm_u32(r + 8);
		if (count > 10) {
			return EINVAL;
		}
		for (uint32_t i = 0; i < count; i++) {
			uint32_t l = wm_u32(r + 0xc + i * 40 + 4);

			if (l > 32) {
				return EINVAL;
			}
			if (l == 0) {
				wildcard = 1;
			} else if (named++ == 0) {
				ssid = r + 0xc + i * 40 + 8;
				slen = l;
			}
		}
		if (named != 1 || wildcard) {
			ssid = NULL;
			slen = 0;
		}
		type = wm_u32(r + 0x200);
	}
	if (slen > 32) {
		slen = 0;
	}
	if (type == 3 && held > 0) {            /* the held results, read at once */
		w->cursor = 0;
		return 0;
	}
	wm_visible(w, &u);
	if (u.s.state != NW_STA_UP) {
		w->up_ms = 0;
	} else if (w->up_ms == 0) {
		w->up_ms = now;
	}
	joining = u.s.state >= NW_STA_AUTH && u.s.state < NW_STA_UP;
	settling = u.s.state == NW_STA_UP && now - w->up_ms < WM_SETTLE_MS;
	recent = w->done_ms != 0 && now - w->done_ms < WM_RESCAN_MS;
	if ((held > 0 && (joining || settling || (recent && slen == 0))) || nw_wifi_scan == NULL) {
		w->cursor = 0;
		wm_tc_arm(w, 1, 1500);
		return 0;
	}
	w->cursor = 0;
	if (!w->scanning) {
		w->scanning = 1;
		w->scan_ssid_len = (uint8_t)slen;
		bzero(w->scan_ssid, sizeof(w->scan_ssid));
		if (slen) {
			memcpy(w->scan_ssid, ssid, slen);
		}
		w->scan_nmhz = 0;
		w->fj_phase = 0;
		if ((hakios_iceland_wifi_fj() & 1) && slen > 0) {
			for (int i = 0; i < held && w->scan_nmhz < 8; i++) {
				uint32_t f;
				bool dup = false;

				if (nw_wifi_bss_get(i, &k->b) != 0 || k->b.ssid_len != slen ||
				    memcmp(k->b.ssid, ssid, slen) != 0) {
					continue;
				}
				f = k->b.freq_mhz;
				if (!((f >= 2412 && f <= 2484) || (f >= 5150 && f <= 5895))) {
					continue;
				}
				for (uint32_t j = 0; j < w->scan_nmhz; j++) {
					if (w->scan_mhz[j] == f) {
						dup = true;
					}
				}
				if (!dup) {
					w->scan_mhz[w->scan_nmhz++] = f;
				}
			}
			if (w->scan_nmhz > 0) {
				w->fj_phase = 1;
			}
		}
		w->job |= JOB_SCAN;
		wm_tc_arm(w, 2, WM_SCAN_WAIT_MS);
	}
	return 0;
}

static int
wm_join(struct wm_state *w, struct wm_req *rq, struct wm_work *k)
{
	struct wm_net *n;
	uint32_t mask = 0;
	int sec = 2, found = -1;
	bool has_bssid, keyed;
	int e = 0;

	if (rq->len != sizeof(struct wm_assoc) && rq->len != sizeof(struct wm_assoc27)) {
		say("join: a %u-byte request is not a known layout: refused\n", rq->len);
		return EINVAL;
	}
	if (wm_in(rq, &k->o, rq->len)) {
		return EFAULT;
	}
	n = rq->len == sizeof(struct wm_assoc27) ? &k->o.current.net : &k->o.legacy.net;
	/* the one line the tablet looks for: airportd's ASSOCIATE arrived (its security only: no name, no address, no key) */
	say("associate requested (security %s, auth %u/%#x)\n", n->key_length == 0 ? "open" : n->key_cipher == 10 ?
	    "wpa2-personal passphrase" : n->key_cipher == 6 ? "wpa2-personal pmk" : "other key",
	    rq->len == sizeof(struct wm_assoc27) ? k->o.current.auth_lower : k->o.legacy.auth_lower,
	    rq->len == sizeof(struct wm_assoc27) ? k->o.current.auth_upper : k->o.legacy.auth_upper);
	if ((rq->len == sizeof(struct wm_assoc27) ? k->o.current.version : k->o.legacy.version) != 1 || n->ssid_length == 0 ||
	    n->ssid_length > 32 || n->key_length > 64) {
		e = EINVAL;
		goto out;
	}
	if (!w->power) {
		e = ENETDOWN;
		goto out;
	}
	keyed = n->key_length != 0;
	if (keyed && !((n->key_cipher == 6 && n->key_length == 32) || (n->key_cipher == 10 && n->key_length >= 8 &&
	    n->key_length <= 63))) {
		say("join refused: key cipher %u length %u is not a WPA2-PSK passphrase or PMK\n", n->key_cipher, n->key_length);
		e = ENOTSUP;
		goto out;
	}
	has_bssid = (n->bssid[0] | n->bssid[1] | n->bssid[2] | n->bssid[3] | n->bssid[4] | n->bssid[5]) != 0;
	/* the access point's security, from what the scan heard (a network not heard, a hidden one: the key decides) */
	for (int i = 0, c = wm_bss_count(), best = -200; i < c; i++) {
		if (nw_wifi_bss_get(i, &k->b) != 0) {
			continue;
		}
		if (has_bssid ? memcmp(k->b.bssid, n->bssid, 6) == 0 :
		    k->b.ssid_len == n->ssid_length && memcmp(k->b.ssid, n->ssid, n->ssid_length) == 0 && k->b.signal_dbm > best) {
			found = i;
			best = k->b.signal_dbm;
			sec = wm_security(&k->b, &mask);
			if (has_bssid) {
				break;
			}
		}
	}
	if (sec < 0 || (sec == 0 && !keyed) || (sec == 1 && keyed)) {
		say("join refused: the network is %s (AKM mask %#x); WPA2-PSK and open networks only\n", sec < 0 ? "neither WPA2-PSK "
		    "nor open" : sec == 0 ? "WPA2-PSK and no key was given" : "open and a key was given", mask);
		e = ENOTSUP;
		goto out;
	}
	bzero(w->key, sizeof(w->key));
	w->key_len = 0;
	if (keyed) {
		static const char x[] = "0123456789abcdef";

		if (n->key_cipher == 10) {
			memcpy(k->pass, n->key, n->key_length);
			ice_wpa2_pmk(k->pass, n->key_length, n->ssid, n->ssid_length, k->pmk);
		} else {
			memcpy(k->pmk, n->key, 32);
		}
		for (int i = 0; i < 32; i++) {
			w->key[2 * i] = x[k->pmk[i] >> 4];
			w->key[2 * i + 1] = x[k->pmk[i] & 15];
		}
		w->key_len = 64;
	}
	memcpy(w->ssid, n->ssid, n->ssid_length);
	w->ssid_len = (uint8_t)n->ssid_length;
	w->has_bssid = has_bssid;
	if (has_bssid) {
		memcpy(w->bssid, n->bssid, 6);
	}
	w->keyed = keyed;
	w->job = (w->job & ~(uint32_t)JOB_LEAVE) | JOB_JOIN;
	w->suppress = false;
	w->modern = rq->len == sizeof(struct wm_assoc27);
	w->pending = true;
	w->result = kAssocPending;
	w->menu_ms = wm_ms();
	say("join (airportd's): layout %u, name %u B, access point %s, %s, %s; the private-record join steps aside\n", rq->len,
	    n->ssid_length, has_bssid ? "named" : "any", !keyed ? "open" : n->key_cipher == 10 ? "passphrase -> PMK here" :
	    "PMK given", found < 0 ? "not in the held networks" : "heard");
out:
	bzero(&k->o, sizeof(k->o));
	bzero(k->pmk, sizeof(k->pmk));
	bzero(k->pass, sizeof(k->pass));
	return e;
}

static int
wm_set(struct wm_state *w, struct wm_req *rq, struct wm_work *k)
{
	switch (rq->type) {
	case kPower: {
		uint32_t in[6];

		if (wm_in(rq, in, sizeof(in))) {
			return EFAULT;
		}
		if ((in[2] != 0) != w->power) {
			say("radio %s from the menu\n", in[2] ? "on" : "off");
			if (!in[2]) {
				wm_leave(w, "radio off");
			}
			w->power = in[2] != 0;
			wm_post(kEvPower, NULL, 0);
			wm_post_available(w, w->power);
		}
		return 0;
	}
	case kScanReq:
	case kScanReqMultiple:
		return wm_scan(w, rq, k);
	case kAssociate:
		return wm_join(w, rq, k);
	case kDisassociate:
	case kDeauth:
		if (w->owner == 1) {
			/* sheng's wifi-aj=2: the private-record join keeps its network; airportd did not make it */
			if (w->refused_leaves++ < 8) {
				say("airportd's leave of the private-record join's network is not carried out\n");
			}
			return 0;
		}
		wm_leave(w, "airportd");
		return 0;
	case kScanCacheClear: case kLocale: case kCountryCode: case kPowerSave: case kAuthType: case kCipherKey: case kAbortScan:
		return 0;
	case kRsnIe:                    /* the join request carries the security itself (icewifi_menu_gaps 0x8) */
		return (w->gaps & GAP_RSNIE) ? 0 : EOPNOTSUPP;
	default:
		return EOPNOTSUPP;
	}
}

/* ---- gets ---- */
static int
wm_get(struct wm_state *w, struct wm_req *rq, struct wm_work *k)
{
	union wm_status u;
	uint32_t *v = (uint32_t *)(void *)k->o.raw;
	const struct nw_wifi_status *st = &u.s;

	wm_visible(w, &u);
	switch (rq->type) {
	case kPower:
		v[0] = 1; v[1] = 1; v[2] = w->power && st->state != NW_STA_OFF ? 1 : 0;
		return wm_out(rq, v, 24);
	case kState:
		return wm_value(rq, w->power ? wm_state_of(st->state) : 0);
	case kOpMode:
		return wm_value(rq, 1);
	case kAuthType:
		v[0] = 1; v[1] = 1; v[2] = w->keyed ? 0x10 : 0; v[3] = 0;
		return wm_out(rq, v, 16);
	case kPowerSave:
		return wm_value(rq, 0);
	case kCardCaps: {
		/* sheng's (WifiScan.h: AES, AES-CCM, power management, short slot and preamble, WPA2, WME, short guard interval,
		 * named scans 22, the scan-done event 46); icewifi_menu_gaps 0x1: TKIP 1 and WPA 13 too, 23 bytes (piano) */
		static const uint8_t has[] = { 2, 3, 6, 9, 10, 14, 17, 19, 22, 46 };
		static const uint8_t mixed[] = { 1, 13 };

		for (unsigned i = 0; i < sizeof(has); i++) {
			k->o.raw[has[i] / 8] |= (uint8_t)(1u << (has[i] % 8));
		}
		if (w->gaps & GAP_CAPS) {
			for (unsigned i = 0; i < sizeof(mixed); i++) {
				k->o.raw[mixed[i] / 8] |= (uint8_t)(1u << (mixed[i] % 8));
			}
		}
		return wm_bytes(rq, k->o.raw, (w->gaps & GAP_CAPS) ? 23 : 12);
	}
	case kPhyMode: {
		static const uint16_t bit[8] = { 0, 0x2, 0x4, 0x8, 0x10, 0x80, 0x100, 0x100 };
		static const char *const name[8] = { "none", "802.11a", "802.11b", "802.11g", "802.11n", "802.11ac", "802.11ax",
		    "802.11be" };
		static uint32_t told = 0xffffffffu;
		struct nw_wifi_phy ph;

		v[0] = 1; v[1] = 0x7f; v[2] = st->state == NW_STA_UP ? 0x8 : 0;
		if (hakios_iceland_wifi_phy()) {
			v[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x80 | (hakios_iceland_wifi_he() ? 0x100 : 0);   /* icewifi_he: 11ax */
			if (st->state == NW_STA_UP && wm_phy(&ph) && ph.mode < sizeof(bit) / sizeof(bit[0])) {
				v[2] = bit[ph.mode];
				if (told != (v[2] | (uint32_t)ph.width_mhz << 16 | (uint32_t)ph.nss << 12)) {
					told = v[2] | (uint32_t)ph.width_mhz << 16 | (uint32_t)ph.nss << 12;
					say("icewifi_phy=1: PHY mode answered 0x%x (%s, %u MHz, %u stream%s); supported 0x%x\n", v[2],
					    name[ph.mode], ph.width_mhz, ph.nss, ph.nss == 1 ? "" : "s", v[1]);
				}
			}
		}
		return wm_out(rq, v, 12);
	}
	case kSsid:
		return st->state < NW_STA_ASSOC ? ENOENT : wm_bytes(rq, st->ssid, st->ssid_len > 32 ? 32 : st->ssid_len);
	case kBssid:
		return st->state < NW_STA_ASSOC ? ENOENT : wm_bytes(rq, st->bssid, 6);
	case kChannel:
		if (st->state < NW_STA_AUTH) {
			return ENOENT;
		}
		v[0] = 1;
		wm_chan_fill((struct wm_chan *)(void *)(k->o.raw + 4), st->freq_mhz);
		return wm_out(rq, v, 16);
	case kRssi:
	case kNoise: {
		uint32_t x = (uint32_t)(rq->type == kRssi ? (int32_t)st->signal_dbm : -95);

		if (rq->type == kRssi && st->state != NW_STA_UP) {
			return ENOENT;
		}
		v[0] = 1; v[1] = 1; v[2] = 0;
		for (int i = 3; i < 13; i++) {
			v[i] = x;
		}
		return wm_out(rq, v, 13 * 4);
	}
	case kRate: {
		static uint32_t asked, told;
		struct nw_wifi_phy ph;

		if (st->state == NW_STA_UP && wm_phy(&ph)) {
			uint32_t mbit = (ph.rate_100kbps + 5) / 10;

			asked++;
			if (asked <= 4 || (asked & 63) == 0 || (told == 0) != (mbit == 0)) {
				say("icewifi_phy=1: rate answered %u Mbit/s (the station's %u.%u, from %s) (%u so far)\n", mbit,
				    ph.rate_100kbps / 10, ph.rate_100kbps % 10, ph.rate_from == 1 ? "the driver's transmit rate" :
				    ph.rate_from == 2 ? "the last received data frame" : "nothing yet", asked);
			}
			told = mbit;
			return wm_value(rq, mbit);
		}
		return wm_value(rq, st->state == NW_STA_UP ? wm_u32(u.raw + 64) / 10 : 0);
	}
	case kTxPower:
		return wm_value(rq, 15);
	case kDriverVersion:
	case kHardwareVersion:
		strlcpy((char *)k->o.raw, rq->type == kDriverVersion ? "iceland ath12k 1" : "WCN7860", 256);
		return wm_out(rq, k->o.raw, 256);
	case kCountryCode: {
		char cc[3];

		wm_country(&k->b, cc);
		return wm_bytes(rq, cc, 3);
	}
	case kAssociateResult:
		return wm_value(rq, (uint32_t)w->result);
	case kSupportedChannels:
	case kHwSupportedChannels: {
		unsigned n = wm_channels(w, k);

		k->o.chans.version = 1;
		for (unsigned i = 0; i < n; i++) {
			wm_chan_fill(&k->o.chans.list[i], k->mhz[i]);
			k->o.chans.list[i].flags |= wm_radar(k->mhz[i]) ? 0x100 : 0x80;
		}
		k->o.chans.count = n;
		return wm_out(rq, &k->o.chans, sizeof(k->o.chans));
	}
	case kChannelsInfo: {
		/* copyChanInfoListForInterfaceWithName's request (icewifi_menu_gaps 0x2): the same channels, one byte of each in
		 * the rows, its flags word; radar channels marked DFS and passive (heard there, never sent on first) */
		unsigned n;

		if (!(w->gaps & GAP_CHANINFO)) {
			return EOPNOTSUPP;
		}
		n = wm_channels(w, k);
		k->o.info.count = (uint16_t)n;
		for (unsigned i = 0; i < n; i++) {
			struct wm_chan c;
			bool radar = wm_radar(k->mhz[i]);

			wm_chan_fill(&c, k->mhz[i]);
			k->o.info.number[i] = (uint8_t)c.channel;
			k->o.info.dfs[i] = radar;
			k->o.info.passive[i] = radar;
			k->o.info.flags[i] = c.flags | (radar ? 0x100 : 0x80);
		}
		return wm_out(rq, &k->o.info, sizeof(k->o.info));
	}
	case kPowerDebugInfo:           /* a diagnostic get (2600 B), refused as redwood and piano refuse it */
		return EOPNOTSUPP;
	case kScanResult: {
		int c = wm_bss_count();

		do {
			if (w->cursor >= (uint32_t)c || nw_wifi_bss_get((int)w->cursor, &k->b) != 0) {
				w->cursor = 0;
				return EIO;             /* after the last record */
			}
			w->cursor++;
		} while (k->b.age_ms > WM_HELD_MS);
		wm_result_fill(&k->o.res, &k->b, rq->len);
		return wm_out(rq, &k->o.res, sizeof(k->o.res));
	}
	case kCurrentNetwork:
		if (st->state < NW_STA_ASSOC) {
			return ENOENT;
		}
		for (int i = 0, c = wm_bss_count(); i < c; i++) {
			if (nw_wifi_bss_get(i, &k->b) == 0 && memcmp(k->b.bssid, st->bssid, 6) == 0) {
				wm_result_fill(&k->o.res, &k->b, rq->len);
				k->o.res.rssi = st->signal_dbm;
				k->o.res.snr = st->signal_dbm > -95 && st->signal_dbm < 0 ? (int16_t)(st->signal_dbm + 95) : 0;
				return wm_out(rq, &k->o.res, sizeof(k->o.res));
			}
		}
		return ENOENT;
	default:
		return EOPNOTSUPP;
	}
}

static int
wm_request(bool set, struct wm_req *rq, const char *via)
{
	struct wm_state *w = wm;
	struct wm_work *k;
	uint32_t len = rq->len;
	int e, type = rq->type;
	bool first;

	k = kalloc_data(sizeof(*k), Z_WAITOK | Z_ZERO);
	if (k == NULL) {
		return ENOMEM;
	}
	lck_mtx_lock(&wm_lock);
	if (w->closed) {
		/* WIFI1: the run's end: the station is being taken down (nw_wifi_stop frees the driver's hw): nothing is read */
		if (w->closed_refused++ == 0) {
			say("the station is closing (the run's end): airportd's %s type %d refused from here on (ENXIO)\n",
			    set ? "set" : "get", type);
		}
		lck_mtx_unlock(&wm_lock);
		kfree_data(k, sizeof(*k));
		return ENXIO;
	}
	e = set ? wm_set(w, rq, k) : wm_get(w, rq, k);
	first = type >= 0 && type < 256 && !(w->logged[type / 32] & (1u << (type % 32)));
	if (type >= 0 && type < 256) {
		w->logged[type / 32] |= 1u << (type % 32);
	}
	/* S12-014 icequiet family 0x100 (repeating traces): the same lines every few ms in every RAM boot; with icequiet=0 they print as before, icequiet=0x100 (or the default 1) leaves them out (the repeats; the first request of each type and association / power requests still print) */
	if ((w->shown < 64 && !(hakios_icequiet(0x100u) && !first && type != kAssociate && type != kDisassociate && type != kPower)) || first ||
	    type == kAssociate || type == kDisassociate || type == kPower) {
		w->shown++;
		say("req %u %s %s type %d len %u -> %d (len %u val %d)\n", w->shown, via, set ? "set" : "get", type, len, e, rq->len,
		    rq->val);
	}
	if (w->announce) {
		/* the first request on a new connection: airportd has the interface (piano: "on airportd adoption") */
		w->announce = false;
		wm_post_available(w, w->power);
	}
	lck_mtx_unlock(&wm_lock);
	bzero(k, sizeof(*k));
	kfree_data(k, sizeof(*k));
	return e;
}

/* bsd/net/if.c: SIOCSA80211 / SIOCGA80211 on en0 (data: the 40-byte request in a kernel copy); a set needs root */
int
hakios_iceland_wifimenu_ioctl(unsigned long cmd, void *data, int superuser)
{
	struct wm_req *rq = data;

	if (wm == NULL) {
		return ENXIO;
	}
	if (cmd == WM_SET && !superuser) {
		return EPERM;
	}
	rq->kern = 0;
	return wm_request(cmd == WM_SET, rq, "ioctl");
}

/* iokit/Kernel/HakiosIcelandWifiMenu.cpp: the user client's request, its data in a kernel buffer of `capacity` bytes */
int
hakios_iceland_wifimenu_kreq(unsigned long cmd, void *req, void *buffer, uint32_t capacity)
{
	struct wm_req rq;
	int e;

	if (wm == NULL) {
		return ENXIO;
	}
	if (cmd != WM_SET && cmd != WM_GET) {
		return EOPNOTSUPP;
	}
	memcpy(&rq, req, sizeof(rq));
	rq.kern = 1;
	rq.data = (uint64_t)(uintptr_t)buffer;
	if (rq.len > capacity) {
		rq.len = capacity;
	}
	if (rq.len == 0) {
		rq.data = 0;
	}
	e = wm_request(cmd == WM_SET, &rq, "uc");
	((struct wm_req *)req)->val = rq.val;
	((struct wm_req *)req)->len = rq.len;
	return e;
}

/* ---- the driver's thread (hakios_iceland_ath12k.c w2_poll): the mailbox. Returns 1 a join was handed to the station,
 * 2 the association was left (W2: en0's link down), 3 both ---- */
int
hakios_iceland_wifimenu_poll(void)
{
	struct wm_state *w = wm;
	union wm_status u;
	uint64_t now;
	int did = 0;

	if (w == NULL || w->closed || (w->job == 0 && !w->inflight)) {
		return 0;
	}
	now = wm_ms();
	lck_mtx_lock(&wm_lock);
	wm_status(&u);
	if (w->inflight && now - w->issued_ms > 30000) {
		w->inflight = false;
		say("airportd's join gave no result in 30 s\n");
		wm_finish(w, NW_RES_TIMEOUT);
	}
	if (w->job & JOB_LEAVE) {
		w->job &= ~(uint32_t)JOB_LEAVE;
		if (nw_wifi_disconnect != NULL) {
			nw_wifi_disconnect();
		}
		did |= 2;
	} else if (w->job & JOB_JOIN) {
		if (u.s.state >= NW_STA_AUTH && (!w->draining || now - w->drain_ms < 2000)) {
			if (!w->draining) {
				w->draining = true;
				w->drain_ms = now;
				if (nw_wifi_disconnect != NULL) {
					nw_wifi_disconnect();
				}
				did |= 2;
			}
		} else {
			int r = -1;

			w->draining = false;
			w->job &= ~(uint32_t)JOB_JOIN;
			if (nw_wifi_connect != NULL) {
				r = nw_wifi_connect(w->ssid, w->ssid_len, w->has_bssid ? w->bssid : NULL, w->key_len ? w->key : NULL, w->key_len);
			}
			bzero(w->key, sizeof(w->key));
			if (r == 0) {
				w->inflight = true;
				w->issued_ms = now;
				did |= 1;
			} else {
				say("the station refused the join (%d)\n", r);
				wm_finish(w, -1);
			}
		}
	} else if ((w->job & JOB_SCAN) && !(u.s.state >= NW_STA_AUTH && u.s.state < NW_STA_UP)) {
		int r;

		w->job &= ~(uint32_t)JOB_SCAN;
		if (w->fj_phase == 1 && nw_wifi_scan_chan != NULL) {
			say("icewifi_fj: join-channel scan on %u channel(s)\n", w->scan_nmhz);
			r = nw_wifi_scan_chan(w->scan_ssid_len ? w->scan_ssid : NULL, w->scan_ssid_len, w->scan_mhz,
			    w->scan_nmhz);
			if (r != 0) {
				w->fj_phase = 0;        /* a plain scan follows: no fallback is judged on it */
				r = nw_wifi_scan(w->scan_ssid_len ? w->scan_ssid : NULL, w->scan_ssid_len);
			}
		} else {
			w->fj_phase = w->fj_phase == 1 ? 0 : w->fj_phase;   /* no channel call in this object */
			r = nw_wifi_scan(w->scan_ssid_len ? w->scan_ssid : NULL, w->scan_ssid_len);
		}
		if (r != 0) {
			w->scanning = 0;
			w->fj_phase = 0;
			w->scan_nmhz = 0;
		}
	}
	lck_mtx_unlock(&wm_lock);
	return did;
}

/* W2's join waits: the radio is off from the menu, or airportd joins / holds / left a network less than 60 s ago */
int
hakios_iceland_wifimenu_holds(void)
{
	struct wm_state *w = wm;

	return w != NULL && (!w->power || w->inflight || w->job != 0 || w->owner == 2 ||
	       (w->menu_ms != 0 && wm_ms() - w->menu_ms < WM_GRACE_MS));
}

/* icewifi_fj bit 1 (gain W1): was the join network heard in the channel-first scan (under 3 s old)? The check works
 * in a heap place (kalloc_data, as wm_request's wm_work), not on the stack: the record carries the information
 * elements; no place for it: not heard, and the full scan follows */
static bool
wm_fj_heard(struct wm_state *w)
{
	struct nw_bss_info *b = kalloc_data(sizeof(*b), Z_WAITOK);
	bool heard = false;

	if (b == NULL) {
		return false;
	}
	for (int i = 0, c = wm_bss_count(); i < c && !heard; i++) {
		if (nw_wifi_bss_get(i, b) == 0 && b->ssid_len == w->scan_ssid_len &&
		    memcmp(b->ssid, w->scan_ssid, w->scan_ssid_len) == 0 && b->age_ms < 3000) {
			heard = true;
		}
	}
	kfree_data(b, sizeof(*b));
	return heard;
}

/* the station's events (W2's callbacks, the driver's thread): 0 a scan ended, 1 a join ended (value: NW_RES_*), 2 the
 * link was lost (value: the reason) */
void
hakios_iceland_wifimenu_event(int kind, int value)
{
	struct wm_state *w = wm;
	union wm_status u;

	if (w == NULL || w->closed) {
		return;                 /* (WIFI1: closed: the driver's teardown reports nothing to airportd) */
	}
	lck_mtx_lock(&wm_lock);
	if (kind == 0) {
		bool fj_fallback = false;

		if (w->fj_phase == 1) {
			if (wm_fj_heard(w)) {
				w->fj_phase = 0;
				w->scan_nmhz = 0;
			} else {
				fj_fallback = true;
			}
		}
		if (fj_fallback) {
			w->fj_phase = 2;
			w->scan_nmhz = 0;
			w->job |= JOB_SCAN;
			w->scanning = 1;
			wm_tc_arm(w, 2, WM_SCAN_WAIT_MS);
			say("icewifi_fj: not heard on the held channels: full scan\n");
		} else {
			if (w->fj_phase == 2) {
				w->fj_phase = 0;
				w->scan_nmhz = 0;
			}
			w->scanning = 0;
			w->done_ms = wm_ms();
			w->cursor = 0;
			wm_post(kEvScanDone, NULL, 0);
		}
	} else if (kind == 1) {
		bool menu = w->inflight;

		w->inflight = false;
		if (!w->power || (w->suppress && !menu)) {
			say("a join's end (%d) after a leave: not shown\n", value);
		} else {
			if (value == NW_RES_OK) {
				w->owner = menu ? 2 : 1;
				w->up_ms = wm_ms();
			}
			say("join ended: %d (%s)\n", value, menu ? "airportd's" : "the private-record join's");
			if (menu) {
				wm_finish(w, value);
			} else {
				w->result = value == NW_RES_OK ? kAssocOk : kAssocFailed;
			}
			if (value == NW_RES_OK) {
				wm_status(&u);
				w->keyed = menu ? w->keyed : true;
				wm_post_link(true, false, 0, u.s.signal_dbm);
			}
		}
	} else if (kind == 2) {
		if (w->owner == 2) {
			w->menu_ms = wm_ms();
		}
		w->owner = 0;
		say("link lost: reason %d\n", value);
		wm_post_link(false, true, value, 0);
	}
	lck_mtx_unlock(&wm_lock);
}

/* from hakios_iceland_net_init() (before launchd) */
void
hakios_iceland_wifimenu_init(void)
{
	struct wm_state *w;

	if (!hakios_iceland_wifimenu_on() || wm != NULL) {
		return;
	}
	w = kalloc_type(struct wm_state, Z_WAITOK | Z_ZERO | Z_NOFAIL);
	w->power = true;
	w->announce = true;
	w->gaps = GAP_ALL;
	(void)PE_parse_boot_argn("icewifi_menu_gaps", &w->gaps, sizeof(w->gaps));
	w->gaps &= GAP_ALL;
	w->tc = thread_call_allocate(wm_tc, NULL);
	wm = w;
	say("en0 is a Wi-Fi interface for macOS (IO80211Controller, Apple80211, airportd's user client); joins: airportd's "
	    "first (WPA2-PSK, PBKDF2 here), the private-record join as the fallback\n");
	say("icewifi_menu_gaps=%#x: TKIP/WPA card bits %s, CHANNELS_INFO %s, DRIVER_AVAILABLE %s, RSN_IE set %s\n", w->gaps,
	    (w->gaps & GAP_CAPS) ? "on" : "off", (w->gaps & GAP_CHANINFO) ? "answered" : "refused",
	    (w->gaps & GAP_AVAILABLE) ? "posted" : "not posted", (w->gaps & GAP_RSNIE) ? "accepted" : "refused");
}

/* iokit/Kernel/HakiosIcelandWifiMenu.cpp: the framework's connection to en0 opened (DRIVER_AVAILABLE at its first request) */
void
hakios_iceland_wifimenu_opened(void)
{
	struct wm_state *w = wm;

	if (w == NULL) {
		return;
	}
	lck_mtx_lock(&wm_lock);
	w->announce = true;
	lck_mtx_unlock(&wm_lock);
}

/*
 * WIFI1 (01 Dec 2026): the end-of-run kernel data abort. From the driver's thread (hakios_iceland_ath12k.c) at the run's end,
 * before nw_wifi_stop(). airportd's requests come on its own threads and read the station (nw_wifi_status_get,
 * nw_wifi_bss_*): one that came during or after the driver's exit read the freed hw (nw_wifi_status_get + 0xb4,
 * g_hw->wiphy->bands[0], FAR 0x108; runs dp4c, dp4s2, nxar40, nxb2, nxb1b). The request inside the station (wm_lock held)
 * finishes first; every later one is refused with ENXIO and the mailbox and the events are not served any more. A plain
 * fix, no word: it acts only at the run's end, once the driver's loop has ended.
 */
void
hakios_iceland_wifimenu_close(void)
{
	struct wm_state *w = wm;

	if (w == NULL) {
		return;
	}
	lck_mtx_lock(&wm_lock);
	if (!w->closed) {
		w->closed = true;
		w->job = 0;
		w->inflight = false;
		bzero(w->key, sizeof(w->key));
		say("closed at the run's end: the station is taken down next; airportd's requests are refused from here on\n");
	}
	lck_mtx_unlock(&wm_lock);
}
