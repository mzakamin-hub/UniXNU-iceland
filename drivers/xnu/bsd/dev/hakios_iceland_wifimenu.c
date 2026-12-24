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
 *     is read and any other security is refused with a log line (WPA3-Personal: icewifi_sae, below).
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
 * INST17R7D native Wi-Fi D: the calls the driver object (ath12k.o, hakios inst17r7-wifi, tools/ath12k-eapol.py) exports so Apple's eapolclient can own
 * the keys; ath12k-r5 has none of them (nm), so icewifi_eapol stays 0 there and says so. Also nw_wifi_regdomain(cc): the firmware's confirmed country.
 *   int nw_wifi_connect_eapol(ssid, len, bssid, akm_mask): authenticate + associate to a PSK (akm bit 2) or 802.1X (bits 1, 5)
 *       network with NO key and NO supplicant of the object's: the port stays closed, EAPOL frames pass to en0 and from it
 *       (the 0x888e frames hakios_iceland_net.c drops from the host while our supplicant owns the association), and the object
 *       reports the join's end as nw_wifi's connect-done event once the keys are in.
 *   int nw_wifi_install_key(cipher, index, mac, key, key_len, rsc, rsc_len): the PTK / GTK / IGTK eapolclient hands over with
 *       SET CIPHER_KEY (148 B), opening the port when the pairwise key is in (a generation check is the object's).
 */
extern int nw_wifi_connect_eapol(const uint8_t *ssid, size_t len, const uint8_t *bssid, uint32_t akm_mask) __attribute__((weak));
extern int nw_wifi_regdomain(uint8_t cc[2]) __attribute__((weak));
/* P123-K5 (the driver object ath12k-w5g): the radio's own channels; flags 1 radar, 2 listen only, 4 not allowed here; width in 20 MHz units */
struct nw_wifi_chan { uint16_t mhz; uint8_t flags, width; };
extern int nw_wifi_chan_list(struct nw_wifi_chan *o, int max) __attribute__((weak));
extern int nw_wifi_install_key(uint32_t cipher, uint32_t index, const uint8_t *mac, const uint8_t *key, size_t key_len,
    const uint8_t *rsc, size_t rsc_len) __attribute__((weak));
/*
 * P123-WPA3 icewifi_sae (built in =0: nothing below happens, as before): networks with WPA3-Personal, by the driver object's
 * nw_wifi_connect_sae() (hakios base/tools/ath12k-sae.py: SAE, the keys of AKM 8, protected management frames).
 *   1  networks that offer WPA3 only (without the word macOS shows them and cannot join them)
 *   2  also networks that offer WPA2 and WPA3 under one name: WPA3 first, and when that fails the same join once more by WPA2
 * macOS asks a driver for WPA3 only when its card says two things (26C5035r IO80211 Apple80211IsAuthSelAllowed, second source
 * yzddmr6/onepluspad-2pro-macos 58e912b, BSD-2-Clause-Patent): bit 48 protected management frames, bit 75 WPA3-SAE. Then the join
 * request carries the password itself (cipher 10) and the authentication 0x1000; the 32-octet key of WPA2 cannot do SAE. With the bits
 * a WPA2 network's request carries the password too; the key is made from it here, as it already was for such requests.
 * The password: macOS keeps it (its keychain); here it lies in w->key from the request until the driver's thread hands it to the
 * station, which overwrites its copy as soon as its first frame is made. It is in no log line, no file and no boot word. The private-record
 * join (W2) holds such a 32-octet key only: it stays WPA2.
 */
extern int nw_wifi_connect_sae(const uint8_t *ssid, size_t len, const uint8_t *bssid, const uint8_t *pass, size_t plen) __attribute__((weak));
/*
 * WIFIRACE W1 icewifi_phy (built in =1; 0 = the fixed answers below, as sheng's WifiNet.cpp:682): the station's own
 * snapshot of its link (hakios wifirace tools/ath12k-phy.py, a new call: struct nw_wifi_status cannot grow). mode: 0 none,
 * 1 a, 2 b, 3 g, 4 n, 5 ac, 6 ax (icewifi_he), 7 be (icewifi_eht); rate_from: 1 the driver's transmit rate, 2 the last unicast data frame received.
 * Apple80211's PHY mode bits (apple80211_var.h as itlwm and piano carry it): 0x1 auto, 0x2 11a, 0x4 11b, 0x8 11g,
 * 0x10 11n, 0x80 11ac, 0x100 11ax (itlwm's apple80211_var.h). Supported = what this station negotiates: 11ax
 * with icewifi_he (the driver object sends its HE element to an HE access point). 802.11be has no bit of its own
 * in that header; sheng's WifiLink.h (BSD-2-Clause-Patent) gives it 0x200: an EHT link (icewifi_eht) is answered 0x200 and named
 * 802.11be in the log (P123-5G-adv K1; icewifi_phy=0 = the fixed answers as before).
 */
struct nw_wifi_phy {
	uint32_t size; uint8_t mode, nss, mcs, gi; uint16_t width_mhz; uint8_t rate_from, pad;
	uint32_t rate_100kbps, tx_100kbps, rx_100kbps;
};
extern void nw_wifi_phy_get(struct nw_wifi_phy *p) __attribute__((weak));
extern int hakios_iceland_wifi_phy(void);
extern int hakios_iceland_b5_pick_ap(const uint8_t *ssid, size_t len, uint8_t *bssid_out, uint32_t *mhz_out, struct nw_bss_info *scratch);   /* P123-5G-air */
extern void hakios_iceland_b5_air_failed(void);
extern int hakios_iceland_wifi_he(void);
extern int hakios_iceland_wifi_eht(void);
extern int hakios_iceland_wifi_fj(void);
extern int hakios_iceland_wifi_cc(uint8_t cc[2]);       /* hakios_iceland_ath12k.c: icewifi_cc, 1 = the line names the country */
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
	kDriverVersion = 43, kHardwareVersion = 44, kRsnIe = 46, kCountryCode = 51, kMcs = 57, kScanReqMultiple = 86, kScanCacheClear = 90,
	kCurrentNetwork = 103, kPowerDebugInfo = 115, kChannelsInfo = 207, kHwSupportedChannels = 254, kAbortScan = 382,
	kMcsVht = 195, kMcsHe = 588, kMcsBe = 589, kGuardInt = 55, kStreams = 353,   /* P123-K3: the details of a 5 GHz / 6 / 7 link */
};
enum { kEvPower = 1, kEvSsid = 2, kEvBssid = 3, kEvLink = 4, kEvAssocDone = 9, kEvScanDone = 10, kEvDriverAvailable = 55 };
/* icewifi_menu_gaps (the top of the file) */
enum { GAP_CAPS = 0x1, GAP_CHANINFO = 0x2, GAP_AVAILABLE = 0x4, GAP_RSNIE = 0x8, GAP_BANDS = 0x10, GAP_CHANLIST = 0x20, GAP_ALL = 0x1f };   /* P123: 0x10 card bits 18 and 29; 0x20 (off unless set) the radio's channel list */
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
	/* INST17R7A: icewifi_w2wait N s; airportd's first DRIVER_AVAILABLE and its first ASSOCIATE; which one-time lines were said */
	uint32_t w2wait_s;
	uint32_t scans_seen, assoc_seen_n;   /* INST17R7E: airportd's scan and associate requests so far (said once when W2 may go) */
	uint64_t init_ms, avail_ms;
	bool assoc_seen;
	bool pwr_set;                   /* INST17R7E: airportd has set the radio power (its adoption is done) */
	uint32_t avail_skipped;
	bool avail_said;
	bool availonce;                 /* INST17R7E: icewifi_availonce (code default 1) */
	bool w2hold;                    /* INST17R7A: icewifi_w2show: the user left / turned the radio off; W2 stays off until airportd's next ASSOCIATE */
	uint8_t w2_said;
	bool w2show;                    /* INST17R7A: icewifi_w2show (code default 1; =0: W2's joins are told to airportd only by link events, as before) */
	/* INST17R8F: icewifi_rejoin (code default 1; =0 as before): a radio off/on cycle from airportd that dropped W2's association while airportd
	 * had never associated itself; rj_drop_ms the off (0: none pending), rj_on_ms the on that followed (0: the radio is still off), rj_n the
	 * rejoins so far (at most 3 a boot), rj_wait a rejoin's join result is still to be said */
	bool rejoin, rj_wait;
	uint32_t rj_n;
	uint64_t rj_drop_ms, rj_on_ms;
	/* INST17R7D: icewifi_eapol (0 our supplicant as now, 1 eapolclient for 802.1X only, 2 for PSK too); eapol_eff = the word where the object can do it */
	uint8_t eapol, eapol_eff, supp; /* supp: the association's supplicant: 0 none, 1 ours, 2 Apple's eapolclient (the interlock) */
	bool use_eapol;                 /* the pending join goes to nw_wifi_connect_eapol */
	bool ext_said;                  /* the association-done event of a host-supplicant join was sent at the association */
	uint32_t keys_ignored, keys_taken, eapol_dropped;
	bool rssi5;                     /* INST17R7A W-10: icewifi_rssi5 (code default 1; =0 off) */
	bool live;                      /* P123-K8: icewifi_live (default 0): the joined access point's fresh scan entry gives the signal, noise -96 */
	int live_dbm;
	uint8_t live_bssid[6];          /* P123-MA-7: the access point the remembered signal belongs to */
	uint64_t live_ms;
	uint64_t tick_ms;
	int tick_class;
	bool gets_on;                   /* INST17R7A: icewifi_gets (code default 1; =0 refuses LOCALE / COUNTRY_CODE / MCS gets as before) */
	int result;
	uint32_t cursor, scanning, tc_mode, shown, logged[20], refused_leaves;
	uint32_t scan_mhz[8], scan_nmhz, fj_phase;   /* icewifi_fj bit 1: 0 none, 1 channel-first running, 2 full fallback; 3 icewifi_scanask: the asked channels only */
	bool scanask;                   /* P123-MA-5: icewifi_scanask (default 0) */
	uint64_t done_ms, up_ms, menu_ms, issued_ms, drain_ms;
	/* the driver thread's mailbox */
	uint32_t job;
	uint8_t ssid[32], ssid_len, bssid[6], has_bssid, key_len, scan_ssid[32], scan_ssid_len;
	uint8_t b5_air;                 /* P123-5G-air: the pending airportd join got a 5 GHz access point from icewifi_5g */
	char key[65];
	uint8_t sae;                    /* P123-WPA3: icewifi_sae, 0 when the driver object has no such call */
	bool use_sae, by_sae;           /* the join under way is by WPA3; the link that is up was made by it */
	char alt[65];                   /* icewifi_sae=2: the WPA2 key of a mixed network, for the second try; empty = none */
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

static bool wm_phy(struct nw_wifi_phy *p);
static void wm_chan_fillw(struct wm_chan *c, uint32_t mhz, uint32_t width, bool above);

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
	if (wm != NULL && wm->gets_on) {        /* P123-K9: "access point changed" with its 28-byte record (macOS refused the empty one: expected 28, actual 0) */
		static const uint16_t phybit[8] = { 0, 0x2, 0x4, 0x8, 0x10, 0x80, 0x100, 0x200 };
		struct { uint8_t bssid[6], pad[2]; struct wm_chan ch; uint32_t phy, reason; } r;
		union wm_status u;
		struct nw_wifi_phy ph;

		_Static_assert(sizeof(r) == 28, "the access point changed record");
		bzero(&r, sizeof(r));
		r.reason = up ? 3 : 2;           /* 3 joined, 2 link down (the address is zero then) */
		if (up) {
			wm_status(&u);
			memcpy(r.bssid, u.s.bssid, 6);
			wm_chan_fillw(&r.ch, u.s.freq_mhz, 20, false);
			if (wm_phy(&ph) && ph.mode < 8) {
				r.phy = phybit[ph.mode];
				wm_chan_fillw(&r.ch, u.s.freq_mhz, ph.width_mhz, false);
			}
		}
		wm_post(kEvBssid, &r, sizeof(r));
	} else {
		wm_post(kEvBssid, NULL, 0);
	}
}

static void wm_w2_sync(struct wm_state *w);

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
	w->avail_said = true;
	if (available && w->avail_ms == 0) {
		w->avail_ms = wm_ms();          /* INST17R7A: icewifi_w2wait counts from here */
	}
	wm_post(kEvDriverAvailable, &a, sizeof(a));
	if (available && w->w2show) {
		wm_w2_sync(w);
	}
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

/*
 * INST17R7A native Wi-Fi A item 3, icewifi_w2show (code default 1; =0 = as before). The private-record join (W2) is a real
 * association: airportd must see it, or the menu shows no network and "Network Service Inactive" while en0 carries traffic
 * (16 Dec storage boot, 456 MB). So a W2 join that ends well is announced as an airportd join is: the link, SSID and BSSID events
 * (as before) and now the association-done event with the result (27.3 layout, the first access point's address); a leave that
 * was asked while W2's join was still running no longer hides the association once it is up; and when airportd's connection
 * opens (DRIVER_AVAILABLE) with the link already up, the same events go out once so airportd reads the state it missed. The
 * SSID / BSSID / STATE / CHANNEL / RSSI / CURRENT_NETWORK gets follow the station for every association (they already did unless
 * a leave had hidden it: wm_visible). Method: yzddmr6/onepluspad-2pro-macos WifiApple80211.h:650 ("ASSOC_DONE as soon as the
 * association is made", BSD-2-Clause-Patent) and UniXNU-sheng's WifiNet (BSD-2-Clause-Patent): the events follow the link, not
 * who asked for it.
 */
static void
wm_post_assoc_ok(struct wm_state *w)
{
	struct wm_assoc_event ev;
	union wm_status u;

	bzero(&ev, sizeof(ev));
	ev.result = kAssocOk;
	ev.has_result = 1;
	wm_status(&u);
	memcpy(ev.attempts[0], u.s.bssid, 6);
	w->result = kAssocOk;
	wm_post(kEvAssocDone, &ev, sizeof(ev));
}

static void
wm_w2_sync(struct wm_state *w)
{
	union wm_status u;

	wm_status(&u);
	if (u.s.state != NW_STA_UP || w->owner != 1 || !w->power) {
		return;     /* INST17R7E: only W2's association is re-told; one airportd made itself is not (a repeated ASSOCIATE_DONE / link-up with no request pending: cwn3's 'not associated') */
	}
	say("icewifi_w2show=1: airportd's connection opened with the link up (made by %s): its events go out once\n",
	    w->owner == 1 ? "the private-record join" : "airportd");
	wm_post_link(true, false, 0, u.s.signal_dbm);
	wm_post_assoc_ok(w);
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
	if (rq->len == 4 && wm != NULL && wm->gets_on) {       /* P123-K3: a 4-byte buffer takes the bare value, not the version */
		return wm_out(rq, &value, sizeof(value));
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

/* P123-K2 (icewifi_phy): the width a network runs, from its own elements: 20, 40, 80, 160 MHz; *above: the second 20 MHz lies above the
 * first (40 MHz only). HT Operation (61), VHT Operation (192, both 160 MHz forms). Host-checked as wifi5/plan-work/snippets.h. */
static uint32_t
wm_ie_width(const uint8_t *ie, uint32_t len, uint32_t mhz, bool *above)
{
	uint32_t w = 20;

	*above = false;
	for (uint32_t o = 0; o + 2 <= len && o + 2u + ie[o + 1] <= len; o += 2u + ie[o + 1]) {
		const uint8_t *d = ie + o + 2;
		uint32_t l = ie[o + 1];

		if (ie[o] == 61 && l >= 2 && (d[1] & 4) && ((d[1] & 3) == 1 || (d[1] & 3) == 3)) {
			w = w < 40 ? 40 : w;
			*above = (d[1] & 3) == 1;
		} else if (ie[o] == 192 && l >= 3 && mhz >= 4900 && d[0] != 0) {
			w = d[0] >= 2 || (d[2] != 0 && (d[2] == d[1] + 8 || d[1] == d[2] + 8)) ? 160 : 80;
		}
	}
	return w;
}

/* Apple80211 channel flags of a width (27.3 ChanSpecConvToApple80211Channel): 0x2 20, 0x4 40 (0x204 the second half above), 0x400 80, 0x800 160 */
static void
wm_chan_fillw(struct wm_chan *c, uint32_t mhz, uint32_t width, bool above)
{
	wm_chan_fill(c, mhz);
	if (width > 20 && hakios_iceland_wifi_phy()) {
		c->flags = (c->flags & ~0x2u) | (width >= 160 ? 0x800u : width == 80 ? 0x400u : width == 40 ? (above ? 0x204u : 0x4u) : 0x2u);
	}
}

/* the guard interval in ns: HT and VHT 800 or 400; HE and EHT 800 << gi */
static uint32_t
wm_gi_ns(const struct nw_wifi_phy *p)
{
	return p->mode >= 6 ? 800u << (p->gi & 3) : p->gi ? 400u : 800u;
}

static void
wm_result_fill(struct wm_result *r, const struct nw_bss_info *b, uint32_t room)
{
	uint64_t now;
	uint32_t ie_room = room > 0x8c ? room - 0x8c : 0;

	bzero(r, sizeof(*r));
	r->version = 1;
	{
		bool above = false;
		uint32_t wd = hakios_iceland_wifi_phy() ?
		    wm_ie_width(b->ie, b->ie_len < sizeof(b->ie) ? b->ie_len : sizeof(b->ie), b->freq_mhz, &above) : 20;

		wm_chan_fillw(&r->ch, b->freq_mhz, wd, above);
	}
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

/*
 * INST17R7A native Wi-Fi A item 2, icewifi_gets (code default 1; =0 = as before: refused): the three gets airportd was refused at
 * every connection (cwifi5 / t716: 28 LOCALE and 57 MCS with EOPNOTSUPP, 51 COUNTRY_CODE with EINVAL; each arrives with no buffer,
 * the value is wanted in val, as the other value gets are answered; with a buffer, the layouts below).
 *  - COUNTRY_CODE: the country the line names (icewifi_cc, the one the firmware is asked for and confirms), else the one the
 *    strongest access point announces (802.11d), else "XX" as before. 3 bytes, a C string (opp WifiApple80211.h:430, :1335;
 *    sheng's answer); with no buffer val = first letter | second letter << 8. The driver object has no call that returns the
 *    firmware's own domain when no word names one (nm of ath12k-r5: no regdomain export): that part is owed to the driver lane.
 *  - LOCALE: {version 1, locale}, the regulatory family of the country: 1 FCC, 2 ETSI, 3 Japan, 4 Korea, 6 rest of the world
 *    (apple80211_var.h's APPLE80211_LOCALE_* as AirportItlwm carries them; getLOCALE there answers FCC).
 *  - MCS: the station's MCS index of the link (nw_wifi_phy_get, icewifi_phy), 0 when no link is up (opp WifiApple80211.h:1250,
 *    :827: the value in val, 4-byte gets raw, else {1, value}).
 * Method: yzddmr6/onepluspad-2pro-macos WifiApple80211.h (BSD-2-Clause-Patent) and itlwm's getLOCALE / getCOUNTRY_CODE (GPL-2.0:
 * method only, no code). Values are ours: our station's link, our line's country.
 */
/* the country's source: 1 the line's icewifi_cc, 2 the domain the firmware confirmed for itself (nw_wifi_regdomain), 0 the 802.11d element / XX */
static int
wm_country_pick(struct nw_bss_info *b, char cc[3])
{
	uint8_t named[2];

	if (hakios_iceland_wifi_cc(named) == 1 || (nw_wifi_regdomain != NULL && nw_wifi_regdomain(named) == 1)) {
		const int line = hakios_iceland_wifi_cc((uint8_t[2]){ 0, 0 }) == 1;

		cc[0] = (char)named[0]; cc[1] = (char)named[1]; cc[2] = 0;
		return line ? 1 : 2;
	}
	wm_country(b, cc);
	return 0;
}

static uint32_t
wm_locale_of(const char cc[3])
{
	static const char eu[] = "AT BE BG CH CY CZ DE DK EE ES FI FR GB GR HR HU IE IS IT LI LT LU LV MT NL NO PL PT RO SE SI SK TR UA ";
	const char key[2] = { cc[0], cc[1] };

	if (cc[0] == 'X') {
		return 6;
	}
	if ((cc[0] == 'U' && cc[1] == 'S') || (cc[0] == 'C' && cc[1] == 'A')) {
		return 1;
	}
	if (cc[0] == 'J' && cc[1] == 'P') {
		return 3;
	}
	if (cc[0] == 'K' && cc[1] == 'R') {
		return 4;
	}
	for (const char *p = eu; *p != 0; p += 3) {
		if (p[0] == key[0] && p[1] == key[1]) {
			return 2;
		}
	}
	return 6;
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
	uint8_t cfl[WM_CHANS_MAX];      /* P123-K5: the radio's flags of each channel when the list comes from it */
	bool from_radio;
};
_Static_assert(sizeof(((struct wm_work *)0)->o) == 0x2720, "the largest answer");

static bool
wm_radar(uint32_t mhz)
{
	return mhz >= 5260 && mhz <= 5720;       /* 5 GHz channels 52-144 */
}

/* channel i of the work's list: radar (the radio's flag when the list is its own, else the fixed range) */
static bool
wm_is_radar(const struct wm_work *k, unsigned i)
{
	return (k->from_radio && (k->cfl[i] & 1) != 0) || wm_radar(k->mhz[i]);   /* P123-CHIP-8: the radio's mark, and today's fixed range too (no country = no mark) */
}

/* the channels: sheng's 20 (icewifi_menu_gaps without 0x2); with it 2.4 GHz 1-13 and the 5 GHz non-radar channels (piano's
 * 22: what the station scans outside radar), and every 2.4 / 5 GHz channel a held network was heard on (its own scans).
 * Ascending; returns the count. */
static unsigned
wm_channels(struct wm_state *w, struct wm_work *k, bool all)
{
	static const uint16_t sheng[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 5180, 5200, 5220,
		                          5240, 5745, 5765, 5785, 5805, 5825 };
	static const uint16_t base[] = { 2412, 2417, 2422, 2427, 2432, 2437, 2442, 2447, 2452, 2457, 2462, 2467, 2472, 5180,
		                         5200, 5220, 5240, 5745, 5765, 5785, 5805, 5825 };
	const uint16_t *from = (w->gaps & GAP_CHANINFO) ? base : sheng;

	k->from_radio = false;
	if ((w->gaps & GAP_CHANLIST) && nw_wifi_chan_list != NULL) {    /* P123-K5 (icewifi_menu_gaps 0x20): the radio's list; none = today's */
		struct nw_wifi_chan cl[WM_CHANS_MAX];
		int m = nw_wifi_chan_list(cl, WM_CHANS_MAX);
		unsigned c = 0;

		for (int i = 0; i < m && i < WM_CHANS_MAX; i++) {
			if (!all && (cl[i].flags & 4)) {
				continue;       /* not allowed here: not offered (254 lists all the radio has) */
			}
			k->mhz[c] = cl[i].mhz;
			k->cfl[c] = cl[i].flags;
			c++;
		}
		if (c != 0) {
			k->from_radio = true;
			return c;
		}
	}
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
/* P123-WPA3: a join is over: nothing is left of its choice and of its second key (a join asked for meanwhile keeps its own) */
static void
wm_sae_end(struct wm_state *w)
{
	if (!(w->job & JOB_JOIN)) {
		bzero(w->alt, sizeof(w->alt));
		w->use_sae = false;
	}
}

static void
wm_leave(struct wm_state *w, const char *why)
{
	w->job = (w->job & ~(uint32_t)(JOB_JOIN | JOB_SCAN)) | JOB_LEAVE;
	wm_sae_end(w);
	w->fj_phase = 0;
	w->scan_nmhz = 0;
	bzero(w->key, sizeof(w->key));
	w->suppress = true;
	if (w->owner == 2) {
		w->menu_ms = wm_ms();
	}
	w->owner = 0;
	w->supp = 0;
	say("leave (%s)\n", why);
	wm_post_link(false, false, 0, 0);
	if (w->pending) {
		wm_finish(w, -1);
	}
}

/*
 * P123-MA-5: the channels a scan request names, as macOS 27.3's own code fills them (REVIEW-C6): request 10 has the count at 0x44 and
 * entries of 12 bytes {version 1, channel, flags} from 0x48; request 86 (the named-network scan) has the count at 0x210 and the same
 * entries from 0x214. Flags 0x8 = 2.4 GHz, 0x10 = 5 GHz. Returns the count the request states (0 = none), and fills up to WM_ASK_MAX
 * valid frequencies in mhz (*n); *ok is false when the count does not fit the request's length or an entry is not a 2.4 / 5 GHz channel.
 */
#define WM_ASK_MAX 8
#define WM_ASK_BYTES 12
static uint32_t
wm_ask_list(const struct wm_req *rq, const uint8_t *r, uint32_t cnt_off, uint32_t ent_off, uint32_t *mhz, uint32_t *n, bool *ok)
{
	uint32_t count;

	*n = 0;
	*ok = true;
	if (rq->len < cnt_off + 4) {
		return 0;
	}
	count = wm_u32(r + cnt_off);
	if (count == 0) {
		return 0;
	}
	if (count > 64 || ent_off + count * WM_ASK_BYTES > rq->len) {
		*ok = false;            /* the count does not fit the request: nothing is read from it */
		return count;
	}
	for (uint32_t i = 0; i < count; i++) {
		const uint8_t *e = r + ent_off + i * WM_ASK_BYTES;
		uint32_t ch = wm_u32(e + 4), fl = wm_u32(e + 8), f = 0;

		if (wm_u32(e) != 1 || ch == 0 || ch > 233) {
			*ok = false;
			continue;
		}
		if ((fl & 0x8) || (!(fl & 0x10) && ch <= 14)) {
			f = ch == 14 ? 2484 : ch <= 13 ? 2407 + 5 * ch : 0;
		} else {
			f = ch >= 32 && ch <= 177 ? 5000 + 5 * ch : 0;
		}
		if (f == 0) {
			*ok = false;
			continue;
		}
		if (*n < WM_ASK_MAX) {
			mhz[(*n)++] = f;
		}
	}
	return count;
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
	uint32_t ask_mhz[WM_ASK_MAX], ask_n = 0, ask_count = 0;   /* P123-MA-5 */
	bool ask_ok = true;

	if (!w->power) {
		return ENETDOWN;
	}
	if (rq->type == kScanReq) {
		if (wm_in(rq, r, 0x48 + WM_ASK_BYTES * 64)) {
			return EFAULT;
		}
		slen = wm_u32(r + 16);
		ssid = r + 20;
		type = wm_u32(r + 0x34);
		ask_count = wm_ask_list(rq, r, 0x44, 0x48, ask_mhz, &ask_n, &ask_ok);
	} else {
		/* the request that names networks (0x14e8 B): count at 0x8, 40-byte entries from 0xc, type at 0x200 */
		uint32_t count, named = 0, wildcard = 0;

		if (wm_in(rq, r, 0x214 + WM_ASK_BYTES * 64) || rq->len < 0x204) {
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
		ask_count = wm_ask_list(rq, r, 0x210, 0x214, ask_mhz, &ask_n, &ask_ok);
	}
	if (slen > 32) {
		slen = 0;
	}
	{       /* P123-T12 (log only, icequiet family 0x100): the channels airportd asks for in each scan request. Request 10: count at 0x44, entries of
		 * 12 bytes from 0x48; request 86: count at 0x210, entries from 0x214 (REVIEW-C6 MA-5, read from macOS 27.3's own code).
		 * One line per request, the first 40, no name, no address. */
		static uint32_t asked_lines;

		if (asked_lines < 40 && !hakios_icequiet(0x100u)) {
			asked_lines++;
			say("icewifi_scan: request %u (%s): type %u, %s, asks for %u channel(s)%s (request %u B); we scan %u held, %s\n",
			    asked_lines, rq->type == kScanReq ? "10" : "86", type, slen ? "one name" : "any name", ask_count, ask_ok ? "" : " (the count does not fit the request: ignored)",
			    (unsigned)rq->len, (unsigned)held, w->scanask && ask_ok && ask_n > 0 && ask_n == ask_count ? "only the asked ones when no join-channel scan runs (icewifi_scanask=1)" : "all channels");
		}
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
		if (w->fj_phase == 0 && w->scanask && ask_ok && ask_n > 0 && ask_n == ask_count) {   /* P123-MA-5 (icewifi_scanask=1): only the asked channels */
			memcpy(w->scan_mhz, ask_mhz, ask_n * sizeof(ask_mhz[0]));
			w->scan_nmhz = ask_n;
			w->fj_phase = 3;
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
	bool has_bssid, keyed, ext, sae;
	int e = 0;

	if (rq->len != sizeof(struct wm_assoc) && rq->len != sizeof(struct wm_assoc27)) {
		say("join: a %u-byte request is not a known layout: refused\n", rq->len);
		return EINVAL;
	}
	if (wm_in(rq, &k->o, rq->len)) {
		return EFAULT;
	}
	n = rq->len == sizeof(struct wm_assoc27) ? &k->o.current.net : &k->o.legacy.net;
	if (w->rj_drop_ms != 0) {       /* INST17R8F: airportd joins itself: no rejoin of W2 */
		say("icewifi_rejoin: airportd asked to associate %llu ms after the radio off: W2 does not join again\n",
		    wm_ms() - w->rj_drop_ms);
		w->rj_drop_ms = w->rj_on_ms = 0;
	}
	w->w2hold = false;
	w->assoc_seen = true;           /* INST17R7A: icewifi_w2wait: airportd asks for the joins; W2 steps aside for good */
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
	/* INST17R7D: a join with no key to a secured network goes to the host's supplicant (eapolclient): 802.1X (AKM 1 / 5) with icewifi_eapol=1 or 2, PSK with 2 */
	ext = w->eapol_eff != 0 && !keyed && ((sec < 0 && (mask & ((1u << 1) | (1u << 5))) != 0) || (sec == 0 && w->eapol_eff == 2));
	/* P123-WPA3: AKM 8 and the password itself; a network that offers WPA2 too only with icewifi_sae=2 */
	sae = w->sae != 0 && keyed && n->key_cipher == 10 && (mask & (1u << 8)) != 0 && (sec != 0 || w->sae == 2);
	if (!ext && !sae && (sec < 0 || (sec == 0 && !keyed) || (sec == 1 && keyed))) {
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
	w->b5_air = 0;          /* P123-5G-fix3 (AV-7): no 60 s repeat rule: a failed join, a lost link and a missing DHCP answer count; picking another network must not */
	if (!has_bssid) {
		uint32_t mhz = 0;
		uint8_t pick[6];

		if (hakios_iceland_b5_pick_ap(n->ssid, n->ssid_length, pick, &mhz, &k->b)) {   /* icewifi_5g=1: the band choice of W2's own join, here too */
			memcpy(w->bssid, pick, 6);
			w->has_bssid = 1;
			w->b5_air = 1;
		}
	}
	w->keyed = keyed;
	w->use_eapol = false;
	w->ext_said = false;
	w->use_sae = sae;
	bzero(w->alt, sizeof(w->alt));
	if (!sae && (ext || (w->eapol_eff != 0 && keyed && n->key_cipher == 10 && w->eapol_eff == 2))) {
		w->use_eapol = true;            /* INST17R7D: icewifi_eapol=2: eapolclient does this PSK join's 4-way; no key goes to the station */
		bzero(w->key, sizeof(w->key));
		w->key_len = 0;
	}
	if (sae) {
		if (sec == 0) {
			memcpy(w->alt, w->key, sizeof(w->alt));         /* mixed: WPA2's key is the second try's */
		}
		bzero(w->key, sizeof(w->key));
		memcpy(w->key, n->key, n->key_length);
		w->key_len = (uint8_t)n->key_length;
	}
	if (w->w2show) {
		union wm_status cur;

		wm_status(&cur);
		if (cur.s.state >= NW_STA_AUTH && w->power && !w->suppress && w->owner == 1) {
			/* INST17R7E (cwn3, 17 Dec): only for W2's association that airportd never left itself: airportd's own leave (it sends one before every ASSOCIATE; wm_leave posted the link-down for it) already ended the old one, and this second link-down, arriving after airportd had started its new join, left airportd 'not associated' (networksetup / system_profiler at 275 s) while en0 carried traffic.
			 * INST17R7A (cwn1, 17 Dec): airportd joins another network while the station still holds W2's one: the
			 * old association ends first, said as such (link down, SSID and BSSID changed), so the framework drops what it knew and reads
			 * the new network when the join ends (its events follow: association done, link up, SSID, BSSID) */
			say("icewifi_w2show=1: airportd joins another network while one is up: the old association is told ended\n");
			wm_post_link(false, false, 0, 0);
		}
	}
	w->job = (w->job & ~(uint32_t)JOB_LEAVE) | JOB_JOIN;
	w->suppress = false;
	w->modern = rq->len == sizeof(struct wm_assoc27);
	w->pending = true;
	w->result = kAssocPending;
	w->menu_ms = wm_ms();
	say("join (airportd's): layout %u, name %u B, access point %s, %s, %s; 4-way by %s; the private-record join steps aside\n", rq->len,
	    n->ssid_length, has_bssid ? "named" : w->b5_air ? "any (5 GHz chosen by icewifi_5g)" : "any", !keyed ? "open" : sae ? (sec == 0 ? "WPA3, then WPA2" : "WPA3") : n->key_cipher == 10 ? "passphrase -> PMK here" :
	    "PMK given", found < 0 ? "not in the held networks" : "heard", w->use_eapol ? "eapolclient" : keyed ? "our driver" : "none (open)");
out:
	bzero(&k->o, sizeof(k->o));
	bzero(k->pmk, sizeof(k->pmk));
	bzero(k->pass, sizeof(k->pass));
	return e;
}

/*
 * INST17R7D, SET CIPHER_KEY (3): eapolclient's (or airportd's) keys. Layout read as wm_net's key part: version, key length, cipher type,
 * flags (u16), index (u16), the key; the 148-byte request of 27.3 starts the same way (piano wifi-menu.md section 8.4 B; opp
 * WifiApple80211.h:1158-1165 acknowledges and ignores it while its own supplicant owns the join, and takes the MSK of an
 * 802.1X join through it, PR #305). The interlock: the keys are installed only while Apple's eapolclient owns the association
 * (supp 2, nw_wifi_install_key present); while our supplicant owns it (every join today) the set is acknowledged and ignored,
 * counted, one line, so eapolclient and our 4-way never both write keys. No key bytes in any line.
 */
static int
wm_cipher_key(struct wm_state *w, struct wm_req *rq, struct wm_work *k)
{
	const uint8_t *r = k->o.raw;
	uint32_t klen, cipher, index;

	if (wm_in(rq, k->o.raw, 0x40) && rq->data != 0) {
		return EFAULT;
	}
	klen = wm_u32(r + 4);
	cipher = wm_u32(r + 8);
	index = (uint32_t)r[14] | (uint32_t)r[15] << 8;
	if (w->supp == 2 && nw_wifi_install_key != NULL && klen > 0 && klen <= 48 && rq->len >= 0x10 + klen) {
		union wm_status u;
		const uint32_t flags = (uint32_t)r[12] | (uint32_t)r[13] << 8;   /* apple80211_key_flags: 1 unicast, 2 multicast */
		int e;

		wm_status(&u);
		e = nw_wifi_install_key(cipher, index, (flags & 2) != 0 ? NULL : u.s.bssid, r + 0x10, klen, NULL, 0);
		w->keys_taken++;
		say("icewifi_eapol: key set by eapolclient: cipher %u index %u length %u -> %d (%u so far)\n", cipher, index, klen, e,
		    w->keys_taken);
		return e == 0 ? 0 : EIO;
	}
	if (w->keys_ignored++ < 4) {
		say("icewifi_eapol: interlock: a key set (cipher %u, length %u) is ignored, %s\n", cipher, klen, w->supp == 1 ?
		    "our supplicant owns this association" : "no association made for it");
	}
	return 0;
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
		w->pwr_set = true;
		if ((in[2] != 0) != w->power) {
			say("radio %s from the menu\n", in[2] ? "on" : "off");
			if (!in[2]) {
				/* INST17R8F icewifi_rejoin: an off that drops W2's association before airportd has ever associated itself */
				if (w->rejoin && w->owner == 1 && !w->assoc_seen && w->rj_n < 3) {
					w->rj_drop_ms = wm_ms();
				}
				w->rj_on_ms = 0;        /* off again (a real Wi-Fi off): no rejoin until the next on */
				if (w->w2show) {
					w->w2hold = true;
					say("icewifi_w2show=1: Wi-Fi turned off by the user: the private-record join stays off until airportd asks to associate\n");
				}
				wm_leave(w, "radio off");
			} else if (w->rj_drop_ms != 0) {
				w->rj_on_ms = wm_ms();  /* INST17R8F: the on of the cycle: W2 may join again 8 s from here if airportd does not */
			}
			w->power = in[2] != 0;
			wm_post(kEvPower, NULL, 0);
			wm_post_available(w, w->power);
		}
		return 0;
	}
	case kScanReq:
	case kScanReqMultiple:
		w->scans_seen++;
		return wm_scan(w, rq, k);
	case kAssociate:
		return wm_join(w, rq, k);
	case kDisassociate:
	case kDeauth:
		if (w->owner == 1 && (!w->w2show || !w->assoc_seen)) {
			/* sheng's wifi-aj=2: the private-record join keeps its network; airportd did not make it. INST17R7E (cwn1 and cwn3 of 17 Dec): airportd
			 * sends a reflex leave about 5 s after W2's join (get 207, scan, get 11, leave; it does not take an association it did not ask for as its
			 * own), cwn3's at 5.2 s, just past the old time grace. Not carried out while airportd has never itself associated this boot, whatever
			 * the time: an installed boot (w2wait 0, W2 early) must never end offline. Once airportd has joined once it can join again, and then
			 * a leave is carried out (the user's Disconnect), W2 stays off (w2hold) until airportd's next ASSOCIATE. */
			if (w->refused_leaves++ < 8) {
				say("airportd's leave of the private-record join's network is not carried out\n");
			}
			return 0;
		}
		if (w->owner == 1) {
			w->w2hold = true;
			say("icewifi_w2show=1: a leave from airportd, which has associated itself this boot, is carried out; the private-record join stays off until airportd asks to associate\n");
		}
		wm_leave(w, "airportd");
		return 0;
	case kScanCacheClear: case kLocale: case kCountryCode: case kPowerSave: case kAuthType: case kAbortScan:
		return 0;
	case kCipherKey:
		return wm_cipher_key(w, rq, k);
	case kRsnIe:                    /* the join request carries the security itself (icewifi_menu_gaps 0x8) */
		return (w->gaps & GAP_RSNIE) ? 0 : EOPNOTSUPP;
	default:
		return EOPNOTSUPP;
	}
}

/* P123-K8 (icewifi_live): the signal and noise the gets show */
static int
wm_sig(const struct wm_state *w, const struct nw_wifi_status *st)
{
	return w->live && w->live_ms != 0 && wm_ms() - w->live_ms < 15000 && memcmp(w->live_bssid, st->bssid, 6) == 0 ? w->live_dbm : st->signal_dbm;
}

static int
wm_noise(const struct wm_state *w)
{
	return w->live ? -96 : -95;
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
		v[0] = 1; v[1] = 1; v[2] = !w->keyed ? 0 : w->by_sae ? 0x1000 : 0x10; v[3] = 0;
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
		if (w->gaps & GAP_BANDS) {      /* P123-K4: 18 dual band (a and b/g), 29 short guard interval at 40 MHz (yzddmr6 sets 29) */
			k->o.raw[18 / 8] |= (uint8_t)(1u << (18 % 8));
			k->o.raw[29 / 8] |= (uint8_t)(1u << (29 % 8));
		}
		if (w->gaps & GAP_CAPS) {
			for (unsigned i = 0; i < sizeof(mixed); i++) {
				k->o.raw[mixed[i] / 8] |= (uint8_t)(1u << (mixed[i] % 8));
			}
		}
		if (w->sae != 0) {              /* P123-WPA3: 48 protected management frames, 75 WPA3-SAE */
			k->o.raw[48 / 8] |= (uint8_t)(1u << (48 % 8));
			k->o.raw[75 / 8] |= (uint8_t)(1u << (75 % 8));
		}
		return wm_bytes(rq, k->o.raw, (w->gaps & GAP_CAPS) ? 23 : 12);
	}
	case kPhyMode: {
		static const uint16_t bit[8] = { 0, 0x2, 0x4, 0x8, 0x10, 0x80, 0x100, 0x200 };   /* P123-5G-adv K1: 802.11be has its own bit */
		static const char *const name[8] = { "none", "802.11a", "802.11b", "802.11g", "802.11n", "802.11ac", "802.11ax",
		    "802.11be" };
		static uint32_t told = 0xffffffffu;
		struct nw_wifi_phy ph;

		v[0] = 1; v[1] = 0x7f; v[2] = st->state == NW_STA_UP ? 0x8 : 0;
		if (hakios_iceland_wifi_phy()) {
			v[1] = 0x1 | 0x2 | 0x4 | 0x8 | 0x10 | 0x80 | (hakios_iceland_wifi_he() ? 0x100 : 0) |
			    (hakios_iceland_wifi_he() && hakios_iceland_wifi_eht() ? 0x200 : 0);   /* icewifi_he: 11ax; icewifi_eht: 11be (K1) */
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
		{
			struct nw_wifi_phy ph;
			uint32_t wd = 20;
			bool above = false;

			if (st->state == NW_STA_UP && wm_phy(&ph) && ph.width_mhz > 20) {      /* P123-K2: the link's true width */
				wd = ph.width_mhz;
				for (int i = 0, c = wd == 40 ? wm_bss_count() : 0; i < c; i++) {
					if (nw_wifi_bss_get(i, &k->b) == 0 && memcmp(k->b.bssid, st->bssid, 6) == 0) {
						(void)wm_ie_width(k->b.ie, k->b.ie_len < sizeof(k->b.ie) ? k->b.ie_len : sizeof(k->b.ie), k->b.freq_mhz, &above);
						break;
					}
				}
			}
			wm_chan_fillw((struct wm_chan *)(void *)(k->o.raw + 4), st->freq_mhz, wd, above);
		}
		return wm_out(rq, v, 16);
	case kRssi:
	case kNoise: {
		uint32_t x = (uint32_t)(rq->type == kRssi ? (int32_t)wm_sig(w, st) : wm_noise(w));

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
		static bool said;

		if (!w->gets_on) {
			wm_country(&k->b, cc);
			return wm_bytes(rq, cc, 3);
		}
		const int src = wm_country_pick(&k->b, cc);
		if (!said) {
			said = true;
			say("icewifi_gets=1: COUNTRY_CODE answered %c%c (%s)\n", cc[0], cc[1], cc[0] == 'X' ? "no country known: world" :
			    src == 1 ? "the line's icewifi_cc" : src == 2 ? "the domain the firmware confirmed" : "the access points' 802.11d element");
		}
		if (rq->len == 0 || rq->data == 0) {
			return wm_value(rq, (uint32_t)(uint8_t)cc[0] | (uint32_t)(uint8_t)cc[1] << 8);
		}
		return wm_bytes(rq, cc, 3);
	}
	case kLocale: {
		char cc[3];
		uint32_t loc;
		static bool said;

		if (!w->gets_on) {
			return EOPNOTSUPP;
		}
		wm_country_pick(&k->b, cc);
		loc = wm_locale_of(cc);
		if (!said) {
			said = true;
			say("icewifi_gets=1: LOCALE answered %u (1 FCC, 2 ETSI, 3 Japan, 4 Korea, 6 rest of the world)\n", loc);
		}
		return wm_value(rq, loc);
	}
	case kMcs: {
		struct nw_wifi_phy ph;
		static bool said;

		if (!w->gets_on) {
			return EOPNOTSUPP;
		}
		if (!said) {
			said = true;
			say("icewifi_gets=1: MCS answered from the station's link (0 while no link)\n");
		}
		return wm_value(rq, st->state == NW_STA_UP && wm_phy(&ph) ?
		    (ph.mode == 4 && ph.nss > 1 ? ph.mcs + 8u * (ph.nss - 1u) : ph.mcs) : 0);       /* P123-K3: 802.11n counts 8 per extra stream */
	}
	case kMcsVht:                   /* P123-K3: the 5 GHz (VHT) / HE / EHT link's MCS record: version, index, streams, width in MHz, guard interval in ns [, dcm] */
	case kMcsHe:
	case kMcsBe: {
		struct nw_wifi_phy ph;
		uint32_t o[8], n = rq->type == kMcsVht ? 20 : rq->type == kMcsHe ? 24 : 32;

		if (!w->gets_on || st->state != NW_STA_UP || !wm_phy(&ph)) {
			return EOPNOTSUPP;
		}
		bzero(o, sizeof(o));
		o[0] = 1; o[1] = ph.mcs; o[2] = ph.nss; o[3] = ph.width_mhz != 0 ? ph.width_mhz : 20; o[4] = wm_gi_ns(&ph);
		return wm_out(rq, o, n);
	}
	case kGuardInt:
	case kStreams: {
		struct nw_wifi_phy ph;

		if (!w->gets_on || st->state != NW_STA_UP || !wm_phy(&ph)) {
			return EOPNOTSUPP;
		}
		return wm_value(rq, rq->type == kStreams ? ph.nss : wm_gi_ns(&ph));
	}
	case kAssociateResult:
		return wm_value(rq, (uint32_t)w->result);
	case kSupportedChannels:
	case kHwSupportedChannels: {
		unsigned n = wm_channels(w, k, rq->type == kHwSupportedChannels);

		k->o.chans.version = 1;
		for (unsigned i = 0; i < n; i++) {
			wm_chan_fill(&k->o.chans.list[i], k->mhz[i]);
			k->o.chans.list[i].flags |= wm_is_radar(k, i) ? 0x100 : 0x80;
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
		n = wm_channels(w, k, false);
		k->o.info.count = (uint16_t)n;
		for (unsigned i = 0; i < n; i++) {
			struct wm_chan c;
			bool radar = wm_is_radar(k, i);
			bool listen = k->from_radio && (k->cfl[i] & 2) != 0;     /* P123-K5: listen only = passive too */

			wm_chan_fill(&c, k->mhz[i]);
			k->o.info.number[i] = (uint8_t)c.channel;
			k->o.info.dfs[i] = radar;
			k->o.info.passive[i] = radar || listen;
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
				k->o.res.rssi = (int16_t)wm_sig(w, st);
				k->o.res.snr = wm_sig(w, st) > wm_noise(w) && wm_sig(w, st) < 0 ? (int16_t)(wm_sig(w, st) - wm_noise(w)) : 0;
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
	first = type >= 0 && type < 640 && !(w->logged[type / 32] & (1u << (type % 32)));
	if (type >= 0 && type < 640) {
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
		if (w->availonce && w->pwr_set && w->avail_said) {
			/* INST17R7E (cwn3): airportd opens a new connection after every join event (82.6, 86.3, 86.9, 96.3 s ...), and each got
			 * DRIVER_AVAILABLE and W2's events again; right after the 86.3 s one airportd read the channels (207), scanned and left the
			 * association. Its adoption is done once it has set the power: later connections are not announced. */
			if (w->avail_skipped++ < 4) {
				say("icewifi_availonce=1: a later connection after airportd's power set is not announced (%u so far)\n", w->avail_skipped);
			}
		} else {
			wm_post_available(w, w->power);
		}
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
/*
 * INST17R7A W-10, icewifi_rssi5 (code default 1; =0 off): every 5 s, on the driver's thread, the signal of an up link goes to
 * en0's link quality (hakios_iceland_net_signal): 100 from -75 dBm, 50 from -82, 20 below, the way macOS decides to roam. The
 * station's own signal (nw_wifi_status_get) is what the RSSI / CURRENT_NETWORK gets answer too; whether the driver object
 * refreshes it while associated is the object's (opp 0.9.1 had to add its 5 s counters to do that). A line at each change of
 * stage: "icewifi_rssi5: signal N dBm: stage S". Method: yzddmr6/onepluspad-2pro-macos CHANGELOG 0.9.1 (#190 link quality, the
 * 5 s signal) and WifiApple80211.h linkQuality() (BSD-2-Clause-Patent); thresholds as theirs, nothing else of theirs.
 */
/* INST17R7D: a host-supplicant join (eapolclient) is associated when the station reaches the key wait: airportd is told then (association-done), so
 * eapolclient starts; the link comes up when its keys are in and the join ends. */
static void
wm_ext_assoc(struct wm_state *w)
{
	union wm_status u;

	if (w->supp != 2 || w->ext_said || !w->inflight) {
		return;
	}
	wm_status(&u);
	if (u.s.state == NW_STA_KEYS) {
		w->ext_said = true;
		say("icewifi_eapol: associated, waiting for the host's keys: association-done sent so eapolclient starts\n");
		wm_post_assoc_ok(w);
	}
}

static void
wm_tick5(struct wm_state *w)
{
	extern void hakios_iceland_net_signal(int dbm);
	const uint64_t now = wm_ms();
	union wm_status u;
	int dbm = 0, cls;

	if (!w->rssi5 || now - w->tick_ms < 5000) {
		return;
	}
	w->tick_ms = now;
	wm_status(&u);
	if (w->live && u.s.state == NW_STA_UP && nw_wifi_bss_count != NULL && nw_wifi_bss_get != NULL) {      /* P123-K8: the joined access point's fresh entry */
		static struct nw_bss_info e;    /* only this tick (one thread) uses it */

		for (int i = 0, c = nw_wifi_bss_count(); i < c; i++) {
			if (nw_wifi_bss_get(i, &e) == 0 && memcmp(e.bssid, u.s.bssid, 6) == 0 && e.age_ms < 15000 && e.signal_dbm < 0) {
				lck_mtx_lock(&wm_lock);         /* P123-MA-7: readers hold it */
				w->live_dbm = e.signal_dbm;
				memcpy(w->live_bssid, e.bssid, 6);
				w->live_ms = now;
				lck_mtx_unlock(&wm_lock);
				u.s.signal_dbm = e.signal_dbm;
				break;
			}
		}
	}
	if (u.s.state == NW_STA_UP && u.s.signal_dbm < 0) {
		dbm = u.s.signal_dbm;
	}
	hakios_iceland_net_signal(dbm);
	cls = dbm == 0 ? 0 : dbm >= -75 ? 1 : dbm >= -82 ? 2 : 3;
	if (cls != w->tick_class) {
		w->tick_class = cls;
		say("icewifi_rssi5: signal %d dBm: stage %s\n", dbm, cls == 0 ? "none (link down or no reading)" : cls == 1 ? "good" :
		    cls == 2 ? "poor" : "minimally viable");
	}
}

static bool wm_rejoin_due(struct wm_state *w);

int
hakios_iceland_wifimenu_poll(void)
{
	struct wm_state *w = wm;
	union wm_status u;
	uint64_t now;
	int did = 0;

	if (w != NULL && !w->closed) {
		bool rj;

		wm_tick5(w);
		wm_ext_assoc(w);
		lck_mtx_lock(&wm_lock);
		rj = wm_rejoin_due(w);
		lck_mtx_unlock(&wm_lock);
		if (rj && nw_wifi_scan != NULL) {
			/* INST17R8F: a fresh scan, as at boot: W2's case 0 joins once it has finished (ath12k.c w2_poll) */
			(void)nw_wifi_scan(NULL, 0);
		}
	}
	if (w == NULL || w->closed || (w->job == 0 && !w->inflight)) {
		return 0;
	}
	now = wm_ms();
	lck_mtx_lock(&wm_lock);
	wm_status(&u);
	if (w->inflight && now - w->issued_ms > 30000) {
		w->inflight = false;
		say("airportd's join gave no result in 30 s\n");
		w->owner = 0;           /* CR-8 */
		w->assoc_seen = false;  /* P123-MA-3: macOS's next leave must not bar W2 for good */
		w->menu_ms = now;
		if (w->b5_air) {
			w->b5_air = 0;
			hakios_iceland_b5_air_failed();     /* P123-5G-fix3 (AV-3): a 5 GHz join without an answer is a failed 5 GHz join */
			w->assoc_seen = false;      /* AV-2: W2 may join after its grace again */
		}
		wm_sae_end(w);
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
			if (w->use_eapol && nw_wifi_connect_eapol != NULL) {
				w->supp = 2;    /* the interlock: from here our supplicant does not run on this association */
				say("icewifi_eapol=%u: this join is eapolclient's: no key goes to the station, our 4-way stays off\n", w->eapol_eff);
				r = nw_wifi_connect_eapol(w->ssid, w->ssid_len, w->has_bssid ? w->bssid : NULL, 1u << 2);
			} else if (w->use_sae && nw_wifi_connect_sae != NULL) {
				w->supp = 1;
				r = nw_wifi_connect_sae(w->ssid, w->ssid_len, w->has_bssid ? w->bssid : NULL, (const uint8_t *)w->key, w->key_len);
			} else if (nw_wifi_connect != NULL) {
				w->supp = 1;
				r = nw_wifi_connect(w->ssid, w->ssid_len, w->has_bssid ? w->bssid : NULL, w->key_len ? w->key : NULL, w->key_len);
			}
			bzero(w->key, sizeof(w->key));
			if (r == 0) {
				w->inflight = true;
				w->issued_ms = now;
				did |= 1;
			} else {
				say("the station refused the join (%d)\n", r);
				w->owner = 0;           /* CR-8 */
				w->assoc_seen = false;  /* P123-MA-3: macOS's next leave must not bar W2 for good */
				w->menu_ms = now;
				if (w->b5_air) {
					w->b5_air = 0;
					hakios_iceland_b5_air_failed();     /* P123-5G-fix3 (AV-3) */
					w->assoc_seen = false;      /* AV-2 */
				}
				wm_sae_end(w);
				wm_finish(w, -1);
			}
		}
	} else if ((w->job & JOB_SCAN) && !(u.s.state >= NW_STA_AUTH && u.s.state < NW_STA_UP)) {
		int r;

		w->job &= ~(uint32_t)JOB_SCAN;
		if ((w->fj_phase == 1 || w->fj_phase == 3) && nw_wifi_scan_chan != NULL) {
			if (w->fj_phase == 3) {
				say("icewifi_scanask: scan on the %u asked channel(s)\n", w->scan_nmhz);
			} else {
				say("icewifi_fj: join-channel scan on %u channel(s)\n", w->scan_nmhz);
			}
			r = nw_wifi_scan_chan(w->scan_ssid_len ? w->scan_ssid : NULL, w->scan_ssid_len, w->scan_mhz,
			    w->scan_nmhz);
			if (r != 0) {
				w->fj_phase = 0;        /* a plain scan follows: no fallback is judged on it */
				r = nw_wifi_scan(w->scan_ssid_len ? w->scan_ssid : NULL, w->scan_ssid_len);
			}
		} else {
			w->fj_phase = (w->fj_phase == 1 || w->fj_phase == 3) ? 0 : w->fj_phase;   /* no channel call in this object */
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

/*
 * INST17R7A native Wi-Fi A, icewifi_w2wait=N (default 0 = as before; the RAM test uses 60): W2's private-record join waits N s
 * after airportd's first DRIVER_AVAILABLE (the first request on its connection), is skipped for good once airportd has sent an
 * ASSOCIATE, and still joins after N s when airportd never asks, so SSH stays reachable. Until airportd's first request the clock
 * is the boot's 120 s (airportd starts late; N counts after them), so the longest wait with no airportd at all is 120 s + N.
 * Method: yzddmr6/onepluspad-2pro-macos userland/wifi-services (BSD-2-Clause-Patent) sm8750-airportd-kick.sh:11-91 and
 * sm8750-wifi-join.m:475-525: the boot join belongs to airportd (Known Network + its own auto-join) and the private join no longer
 * races it; here the kernel's join steps aside for it. The clause is hakios_iceland_wifimenu_holds()'s, which ath12k.c:3577 asks
 * before W2 joins. One line at each change of the clause: "icewifi_w2wait: ...".
 */
static bool
wm_w2wait(struct wm_state *w)
{
	const uint64_t now = wm_ms();
	uint64_t ref;

	if (w->w2wait_s == 0) {
		return false;
	}
	if (w->assoc_seen) {
		if (!(w->w2_said & 1)) {
			w->w2_said |= 1;
			say("icewifi_w2wait=%u: airportd's ASSOCIATE was seen: the private-record join is skipped for good\n", w->w2wait_s);
		}
		return true;
	}
	ref = w->avail_ms != 0 ? w->avail_ms : w->init_ms + 120000ull;
	if (now < ref + (uint64_t)w->w2wait_s * 1000ull) {
		if (!(w->w2_said & 2)) {
			w->w2_said |= 2;
			say("icewifi_w2wait=%u: the private-record join waits for airportd (%s)\n", w->w2wait_s,
			    w->avail_ms != 0 ? "its first request came" : "no request from it yet");
		}
		return true;
	}
	if (!(w->w2_said & 4)) {
		w->w2_said |= 4;
		say("icewifi_w2wait=%u: %u s without an ASSOCIATE from airportd: the private-record join may go (airportd's scan requests so far %u, associate requests %u)\n", w->w2wait_s,
		    w->w2wait_s, w->scans_seen, w->assoc_seen_n);
	}
	return false;
}

/*
 * INST17R8F icewifi_rejoin (code default 1; =0: as before). cr8g / cr8e of 17 Dec: about 1.5 s after W2's link came up airportd
 * turned the radio off and on again 160 ms later, untouched by anyone ("radio off from the menu", "leave (radio off)", "radio on
 * from the menu"); the off set w2hold, airportd then sent no ASSOCIATE, and en0 stayed down for the whole run (3 of 6 boots).
 * When such an off dropped W2's association while airportd had never associated itself, and the radio came back on, W2 is let go
 * once more 8 s after the on if airportd has not asked to associate by then: w2hold is cleared, a scan is started
 * (hakios_iceland_wifimenu_poll, on the driver's thread) and ath12k.c's w2_poll joins through its boot path (case 0, w2_join). At most 3 a boot. Never while the radio is off: an off with no on after it (the user's
 * Wi-Fi off) keeps the radio off and W2 held; an ASSOCIATE from airportd cancels it (wm_join). Method: ours (wm_w2wait's clock);
 * opp's sm8750-airportd-kick.sh (yzddmr6/onepluspad-2pro-macos, BSD-2-Clause-Patent) kicks a join again when airportd leaves
 * en0 idle - method only.
 */
static bool
wm_rejoin_due(struct wm_state *w)
{
	/*
	 * P123-94-fix: with Bluetooth ready early, airportd switched the radio off and on by itself in 7 of 72 starts (0 of 82 with
	 * Bluetooth late), 0.6 to 1.2 s after the Bluetooth device was opened, and W2 then waited 8 s before it joined. Such a
	 * cycle within the first minute after the start waits 2 s; later ones keep the 8 s.
	 */
	if (w->rj_on_ms == 0 || !w->power || w->assoc_seen || wm_ms() - w->rj_on_ms < (w->rj_on_ms < 60000 ? 2000u : 8000u)) {
		return false;
	}
	w->rj_n++;
	w->w2hold = false;
	w->rj_wait = true;
	say("icewifi_rejoin: radio off/on cycle at %llu ms dropped W2's association; no airportd join in %u s: W2 joins again (%u of 3)\n",
	    w->rj_drop_ms, w->rj_on_ms < 60000 ? 2u : 8u, w->rj_n);
	w->rj_drop_ms = w->rj_on_ms = 0;
	return true;
}

/* W2's join waits: the radio is off from the menu, or airportd joins / holds / left a network less than 60 s ago */
int
hakios_iceland_wifimenu_holds(void)
{
	struct wm_state *w = wm;

	return w != NULL && (!w->power || w->inflight || w->job != 0 || w->owner == 2 || w->supp == 2 ||
	       (w->menu_ms != 0 && wm_ms() - w->menu_ms < WM_GRACE_MS) || (w->w2show && w->w2hold) || wm_w2wait(w));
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
			if (w->fj_phase == 2 || w->fj_phase == 3) {
				w->fj_phase = 0;
				w->scan_nmhz = 0;
			}
			w->scanning = 0;
			w->done_ms = wm_ms();
			w->cursor = 0;
			wm_post(kEvScanDone, NULL, 0);
		}
	} else if (kind == 1 && value != NW_RES_OK && w->inflight && w->use_sae && w->alt[0] != 0 && !(w->job & (JOB_JOIN | JOB_LEAVE))) {
		/* P123-WPA3 icewifi_sae=2: a mixed network WPA3 did not open: the same join by WPA2, as without the word */
		say("icewifi_sae=2: WPA3 did not open this network (%d): the same join by WPA2\n", value);
		memcpy(w->key, w->alt, sizeof(w->key));
		w->key_len = 64;
		wm_sae_end(w);
		w->inflight = false;
		w->job |= JOB_JOIN;
	} else if (kind == 1) {
		bool menu = w->inflight;

		w->inflight = false;
		w->by_sae = menu && w->use_sae && value == NW_RES_OK;
		wm_sae_end(w);
		if (w->w2show && !menu && w->power && w->suppress && value == NW_RES_OK) {
			w->suppress = false;    /* INST17R7A: a leave asked while W2's join ran does not hide the association that came up */
			say("icewifi_w2show=1: a leave was asked while this join ran; the association is up and is shown\n");
		}
		if (!w->power || (w->suppress && !menu)) {
			say("a join's end (%d) after a leave: not shown\n", value);
		} else {
			if (value == NW_RES_OK) {
				w->owner = menu ? 2 : 1;
				w->up_ms = wm_ms();
			}
			say("join ended: %d (%s)\n", value, menu ? "airportd's" : "the private-record join's");
			if (!menu && w->rj_wait) {
				w->rj_wait = value != NW_RES_OK;   /* INST17R8F: a failed rejoin retries through W2's own budget; said each time */
				say("icewifi_rejoin: W2's join again ended: %d (%s)\n", value, value == NW_RES_OK ? "joined" : "failed");
			}
			if (menu && value != NW_RES_OK) {
					w->owner = 0;           /* CR-8: airportd's join failed: nobody owns the link, and W2's grace counts from now */
					w->assoc_seen = false;  /* P123-MA-3: macOS's next leave must not bar W2 for good */
					w->menu_ms = wm_ms();
				}
				if (menu && w->b5_air && value != NW_RES_OK) {
				w->b5_air = 0;
				hakios_iceland_b5_air_failed();     /* P123-5G-air */
				w->assoc_seen = false;      /* AV-2: the 5 GHz join failed: W2 may join after its grace again */
			}
			if (menu) {
				wm_finish(w, value);
			} else {
				w->result = value == NW_RES_OK ? kAssocOk : kAssocFailed;
			}
			if (value == NW_RES_OK) {
				wm_status(&u);
				w->keyed = menu ? w->keyed : true;
				wm_post_link(true, false, 0, u.s.signal_dbm);
				if (!menu && w->w2show) {
					wm_post_assoc_ok(w);   /* INST17R7A: the association-done event W2's join never sent */
				}
			}
		}
	} else if (kind == 2) {
		if (w->owner == 2) {
			w->menu_ms = wm_ms();
		}
		w->owner = 0;
		w->supp = 0;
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
	w->init_ms = wm_ms();
	(void)PE_parse_boot_argn("icewifi_w2wait", &w->w2wait_s, sizeof(w->w2wait_s));
	w->w2wait_s = w->w2wait_s > 600 ? 600 : w->w2wait_s;
	{
		uint32_t g = 1;

		(void)PE_parse_boot_argn("icewifi_gets", &g, sizeof(g));
		w->gets_on = g != 0;
	}
	{
		uint32_t g = 1;

		(void)PE_parse_boot_argn("icewifi_w2show", &g, sizeof(g));
		w->w2show = g != 0;
		g = 1;
		(void)PE_parse_boot_argn("icewifi_availonce", &g, sizeof(g));
		w->availonce = g != 0;
		g = 1;
		(void)PE_parse_boot_argn("icewifi_rssi5", &g, sizeof(g));
		w->rssi5 = g != 0;
		g = 0;
		(void)PE_parse_boot_argn("icewifi_live", &g, sizeof(g));
		w->live = g != 0;
		g = 0;
		(void)PE_parse_boot_argn("icewifi_scanask", &g, sizeof(g));
		w->scanask = g != 0;
		g = 1;
		(void)PE_parse_boot_argn("icewifi_rejoin", &g, sizeof(g));
		w->rejoin = g != 0;     /* INST17R8F (see wm_rejoin_due) */
	}
	{
		uint32_t e = 0;

		(void)PE_parse_boot_argn("icewifi_eapol", &e, sizeof(e));
		w->eapol = e > 2 ? 0 : (uint8_t)e;
		/* the probe: an install_key call with an invalid cipher (0xffffffff): a real object refuses it without effect; the stub of
		 * hakios_iceland_pcie.c answers -4096 = the object has no such call */
		w->eapol_eff = (w->eapol != 0 && nw_wifi_connect_eapol != NULL && nw_wifi_install_key != NULL &&
		    nw_wifi_install_key(0xffffffffu, 0, NULL, NULL, 0, NULL, 0) != -4096) ? w->eapol : 0;
	}
	{
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icewifi_sae", &v, sizeof(v));
		/* the probe: a call without a name: an object that has the call says -1, the stub of hakios_iceland_pcie.c -4096 */
		w->sae = v == 0 || v > 2 || nw_wifi_connect_sae == NULL || nw_wifi_connect_sae(NULL, 0, NULL, NULL, 0) == -4096 ? 0 : (uint8_t)v;
		say("icewifi_sae=%u: %s\n", v, w->sae == 1 ? "networks that offer WPA3 only are joined by WPA3; mixed ones by WPA2, as before" :
		    w->sae == 2 ? "WPA3 networks are joined by WPA3; mixed ones by WPA3 first, then by WPA2" :
		    v == 0 ? "WPA2-PSK and open networks only, as before" : "not a known value or no such call in the driver object: as before");
	}
	(void)PE_parse_boot_argn("icewifi_menu_gaps", &w->gaps, sizeof(w->gaps));
	w->gaps &= (GAP_ALL | GAP_CHANLIST);
	w->tc = thread_call_allocate(wm_tc, NULL);
	wm = w;
	say("en0 is a Wi-Fi interface for macOS (IO80211Controller, Apple80211, airportd's user client); joins: airportd's "
	    "first (WPA2-PSK, PBKDF2 here), the private-record join as the fallback\n");
	say("icewifi_w2show=%u: the private-record join's association is told to airportd (events and answers) %s\n", w->w2show,
	    w->w2show ? "as an airportd join is" : "off: link events only, as before");
	say("icewifi_eapol=%u: %s\n", w->eapol, w->eapol == 0 ? "our supplicant does every 4-way (as before); EAPOL frames from the host stack are dropped (interlock)" :
	    w->eapol_eff != 0 ? "armed: a join airportd gives with NO key (802.1X; PSK too with =2) is Apple's eapolclient's 4-way; a join that carries a PMK or passphrase (what airportd gives a PSK network) is our driver's 4-way (the join line says which)" :
	    "asked for, but the driver object has no nw_wifi_connect_eapol / nw_wifi_install_key: our supplicant does the 4-way (eapolclient never runs beside it)");
	say("icewifi_rssi5=%u: en0's link quality follows the signal every 5 s %s\n", w->rssi5, w->rssi5 ? "(100 / 50 / 20 at -75 / -82 dBm)" :
	    "off: 100 / -2 only, as before");
	say("icewifi_scanask=%u: %s\n", w->scanask, w->scanask ? "a scan request that names up to 8 channels scans only them (a count that does not fit the request is ignored)" :
	    "off: every scan covers all channels, as before");
	say("icewifi_live=%u: %s\n", w->live, w->live ? "RSSI, CURRENT_NETWORK and en0's quality follow the joined access point's scan entry (under 15 s old), noise -96" :
	    "off: the signal of the join for the whole link, noise -95, as before");
	say("icewifi_rejoin=%u: %s\n", w->rejoin, w->rejoin ? "after airportd's radio off/on cycle drops W2's association, W2 joins again if airportd does not in 8 s (2 s for a cycle in the first minute; 3 a boot)" :
	    "off: W2 stays off after any radio off, as before");
	say("icewifi_gets=%u: LOCALE, COUNTRY_CODE and MCS gets are %s\n", w->gets_on, w->gets_on ? "answered" : "refused as before");
	say("icewifi_w2wait=%u: %s\n", w->w2wait_s, w->w2wait_s != 0 ? "the private-record join waits for airportd (see the lines below)" :
	    "off: the private-record join as before");
	say("icewifi_menu_gaps=%#x: TKIP/WPA card bits %s, CHANNELS_INFO %s, DRIVER_AVAILABLE %s, RSN_IE set %s\n", w->gaps,
	    (w->gaps & GAP_CAPS) ? "on" : "off", (w->gaps & GAP_CHANINFO) ? "answered" : "refused",
	    (w->gaps & GAP_AVAILABLE) ? "posted" : "not posted", (w->gaps & GAP_RSNIE) ? "accepted" : "refused");
	say("icewifi_menu_gaps=%#x: card bits 18 (dual band) and 29 (short guard interval) %s; the channel list from the radio %s\n", w->gaps,
	    (w->gaps & GAP_BANDS) ? "on" : "off", (w->gaps & GAP_CHANLIST) ? "on (bit 0x20)" : "off (a fixed list, as before)");
}

/*
 * INST17R7D, the hard interlock (hakios_iceland_net.c, en0's output): an EAPOL frame (0x888e) from the host stack is dropped unless
 * Apple's eapolclient owns the association (supp 2). With our supplicant (icewifi_eapol=0, or the object cannot hand the keys over)
 * eapolclient's frames would run a second 4-way beside ours on the same association. One line at the first drop, then at 16 and 256.
 */
int hakios_iceland_wifimenu_eapol_owned(void);
int hakios_iceland_wifimenu_eapol_blocked(void);
int
hakios_iceland_wifimenu_eapol_owned(void)
{
	return wm != NULL && wm->supp == 2;     /* Apple's eapolclient owns the association: its EAPOL frames pass both ways */
}

int
hakios_iceland_wifimenu_eapol_blocked(void)
{
	struct wm_state *w = wm;

	if (w == NULL || w->supp == 2) {
		return 0;
	}
	w->eapol_dropped++;
	if (w->eapol_dropped == 1 || w->eapol_dropped == 16 || w->eapol_dropped == 256) {
		say("icewifi_eapol: interlock: an EAPOL frame from the host stack is dropped, our supplicant owns this association (%u so far)\n",
		    w->eapol_dropped);
	}
	return 1;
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
		wm_sae_end(w);
		say("closed at the run's end: the station is taken down next; airportd's requests are refused from here on\n");
	}
	lck_mtx_unlock(&wm_lock);
}
