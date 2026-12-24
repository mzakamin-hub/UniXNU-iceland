/*
 * iceland w3-net: the Pad 4's Wi-Fi link handed to macOS's own network stack. Boot-arg icewifi_net, default off.
 *
 * The interface is the one macOS has already: the built-in en0 of iokit/Native/NullEthernet (an IOEthernetController of
 * the collection's own IONetworkingFamily, Ethernet as far as macOS can tell). configd has a service for it and asks for
 * a DHCP lease on it from the first boot on (runs/wifi-2/20261115-053935: "bpf0 attached to en0 by configd" every ~8 s,
 * every packet dropped). With icewifi_net that controller carries frames instead of dropping them, and this file is what
 * stands between it and the station of hakios_iceland_ath12k.c (W2: the join from the private PMK record):
 *
 *   en0's output  -> NativeNullEthernet::outputPacket -> hakios_iceland_net_output() -> nw_wifi_tx()
 *   the station's rx (w2_rx) -> hakios_iceland_net_rx() -> native_null_ethernet_input() -> en0's input
 *   joined (keys in, port open) -> en0 takes the radio's address, then its link goes up: configd's DHCP follows
 *   link lost / the run's end   -> en0's link goes down
 *
 * The design is UniXNU piano's (lenzhang/UniXNU-xiaomipad8pro dcfbe72, package/PianoWifi/PianoWifiEthernet.cpp and
 * docs/drivers/wifi.md section 5.2 B: "an Ethernet-like interface, not a Wi-Fi one"; BSD-2-Clause-Patent; ideas, no code
 * copied): no IO80211, no airportd, nothing in user space. piano makes a second controller and takes en0 over from its
 * null one; here the null controller itself becomes the carrier, so there is one interface from the start and nothing to
 * take over.
 *
 *   icewifi_net=1   the station's frames on en0. Implies the W2 join (icewifi_join=1); the in-kernel DHCP, ARP and ping
 *                   of W2 are then left out (one DHCP client per address: configd's). icewifi_join=1 alone stays what
 *                   it was, the in-kernel test with no interface.
 *   icewifi_net=2   the self-test, for QEMU and any kernel without the radio: no station; a DHCP server and a gateway
 *                   are played here (192.0.2.0/24, the documentation network) behind the same two calls, so that the
 *                   whole path through the controller, the stack and configd runs with no hardware and no network.
 *   icewifi_net_lan=1   with either: nothing en0 sends leaves the lease's subnet. IPv4 to a host outside it and IPv6
 *                   that is neither link-local nor multicast are held back here and counted. The lease, ARP, the
 *                   gateway and a resolver inside the subnet work; macOS's daemons do not reach the internet. For a
 *                   first run on a real network.
 *   icewifi_txerr=1     with either (w5-wifi, default off): a frame en0 cannot send is refused with its errno (ENOBUFS when
 *                   the station's queue is full), not kIOReturnOutputDropped, which the stack reads as ENOENT and which
 *                   ended uploads at the queue's first full moment (NativeNullEthernet.cpp; piano's finding, 8164c23).
 *
 * Never in the log: an Ethernet address, a network's name, a key. IPv4 addresses as x.x.x.N. A DNS question's name is
 * reduced to its last two labels, and only under com, net, org and arpa.
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <net/if.h>
#include <net/kpi_interface.h>
#include <netinet/in.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/kpi_mbuf.h>
#include <sys/socket.h>
#include <sys/systm.h>
#include "hakios_iceland_net_lqm.h"   /* KERNWA #3: the pure LQM target/decision (host-tested) */

#define say(...) printf("icenet: " __VA_ARGS__)
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)
#define NET_FRAME_MAX   1514

/* iokit/Native/NullEthernet/NativeNullEthernet.cpp */
extern volatile int native_null_ethernet_state;
extern int native_null_ethernet_link(int up);
extern int native_null_ethernet_input(const uint8_t *frame, uint32_t length);
/* SURV11 HM-16 (icewifi_rxbatch): frames are chained and handed to en0 in one inputPacket(); flush = hand over what is held */
extern void native_null_ethernet_rxbatch(uint32_t frames);
extern void native_null_ethernet_flush(void);
extern void native_null_ethernet_rxstats(uint64_t *frames, uint64_t *flushes, uint32_t *max_held);
static uint32_t net_rxbatch;            /* icewifi_rxbatch: 0 = one inputPacket() per frame (as before) */
extern int native_null_ethernet_input_csum(const uint8_t *frame, uint32_t length, uint32_t performed, uint32_t value);
extern int native_null_ethernet_name(char *name, size_t size);
extern int native_null_ethernet_address(const uint8_t *address);
extern void native_null_ethernet_counts(uint64_t *enables, uint64_t *sent, uint64_t *dropped);
/* the driver object's station (hakios_iceland_ath12k.c): weak, a kernel without ath12k.o still links */
extern int nw_wifi_tx(const uint8_t *eth, size_t len) __attribute__((weak));
extern void hakios_iceland_wifi_kick(void);     /* CHK W1 (hakios_iceland_ath12k.c) */
/* icewifi_lqm (below) reads its word itself since the KERNWA flip (absent = on); hakios_chk_word is gone from here */
/* the driver's transmit completion counts as text, "... tqm A B C ...": C is TQM's CMD_REMOVE_TX (sent, never acknowledged) */
extern void nw_wifi_tx_reasons(char *text, int size) __attribute__((weak));
/* hakios_iceland_wifimenu.c */
extern void hakios_iceland_wifimenu_init(void);

uint32_t hakios_iceland_net_mode(void);
void hakios_iceland_net_init(void);
int hakios_iceland_net_output(mbuf_t packet);
void hakios_iceland_net_rx(const uint8_t *eth, size_t len);
void hakios_iceland_net_joined(const uint8_t *mac);
void hakios_iceland_net_lost(void);
void hakios_iceland_net_poll(void);
void hakios_iceland_net_stop(void);
uint32_t hakios_iceland_net_leases(void);
void hakios_iceland_net_dhcp(uint32_t *questions, uint32_t *answers, uint64_t *frames_out, uint64_t *frames_in, uint64_t *up_ms);
int hakios_iceland_net_has_address(void);
void hakios_iceland_net_dhcp_eat(int on);

static LCK_GRP_DECLARE(net_grp, "icenet");
static LCK_MTX_DECLARE(net_tx_lock, &net_grp);
static uint32_t net_mode, net_lan;
static bool net_mode_read;
static volatile int net_up;             /* frames pass */
static volatile int net_want;           /* the driver's events: 1 joined, 2 lost; hakios_iceland_net_poll() does the work */
static bool net_pending;                /* the link is to go up as soon as macOS has named the interface */
static uint8_t net_mac[6];
static uint32_t net_leases;             /* WIFI3: DHCP ACKs that came in for net_mac (hakios_iceland_net_leases) */
static bool net_have_mac;
static bool net_dhcp_eat;               /* P123-101 test (icewifi_dhcpfix=2): the router's DHCP answers are thrown away */
static char net_name[IFNAMSIZ] = "en?";
static uint64_t net_up_ms, net_try_ms, net_said_ms, net_asked_ms;
static uint64_t net_ref_ms;             /* P123-101-fix: when en0's address was first refused after a join (0: not yet) */
/* the frame buffers are allocated by hakios_iceland_net_init() only when icewifi_net asks for them: the kernel's __DATA
 * has little room left before the collection's retained segments (orchestrator, 15 Nov) */
static uint8_t *net_tx_frame;           /* NET_FRAME_MAX bytes, under net_tx_lock */
static uint32_t net_ip, net_mask, net_gw;       /* the lease that passed (host order): for "inside / outside the subnet" */

/* ---- icewifi_txq=1 (w7-wifi): the shim's own transmit queue between en0 and the driver's station queue of 128 ----
 * The driver's nw_wifi_tx refuses with -2 when its queue is full, and until now the stack saw ENOBUFS at once: TCP
 * then drops its send window to one segment (piano 8164c23's finding) and, with the driver's own drain stalled,
 * frames out froze (run w6-conn-1/20261117-200432: 89901 frames out, then nothing for minutes, link still up).
 * Here the refused packet is duplicated and parked (a ring of NET_TXQ_MAX), and hakios_iceland_net_poll() drains it
 * once per pass of the driver's loop; ENOBUFS reaches the stack only when the park itself is full. All the queue's
 * storage is on the heap (the kernel's __DATA has none to spare). */
static uint32_t net_txq_max = 256;      /* SURV11 HM-16 icewifi_txring: 256 (as before) up to 2048 slots (heap pointers only) */
#define NET_TXQ_MAX net_txq_max
static bool net_txq_read;              /* icewifi_txq read once */
static int net_txq_on;                  /* the gate */
static mbuf_t *net_txq;                 /* NET_TXQ_MAX slots, heap, under net_txq_lock */
static unsigned net_txq_head, net_txq_n;
static LCK_MTX_DECLARE(net_txq_lock, &net_grp);

/*
 * ---- icewifi_csum (WIFI9 W6, built in =1; icewifi_csum=0 = every checksum in software, as before) ----
 * TCP / UDP checksums by the radio both ways, sheng's way: huanmeng's d789c90 in sheng's tree (BSD-2-Clause-Patent,
 * ShengEthernet getChecksumSupport, WifiNet on_rx_packet_ex / if_output, off-word wifi-hw-csum=0; method only).
 *   en0 (iokit/Native/NullEthernet) tells the stack: out TCP / UDP over IPv4 and IPv6 (the IPv4 header's own sum stays
 *   the stack's), in IP + TCP / UDP. Only with icewifi_net=1 (the station's frames; the self-test is left as it is).
 *   TX: while a frame is handed to the driver (nw_wifi_tx, under net_tx_lock) hakios_iceland_net_txcsum() says whether
 *   the stack left its TCP / UDP sum to the hardware; the driver object (hakios wifi9 tools/ath12k-csum.py) sends it
 *   CHECKSUM_PARTIAL and the TCL computes it.
 *   RX: the driver tells hakios_iceland_net_rxcsum() the hardware's verdict (no IP / L4 error) right before it hands a
 *   frame over; that verdict holds for that one frame, and the mbuf is marked only for an IPv4 frame (20 B header, not a
 *   fragment) or an IPv6 one carrying TCP or UDP (a UDP sum of 0 = none: not marked as checked).
 */
static int net_csum = -1;
static uint32_t net_csum_tx_now;        /* under net_tx_lock: the frame being handed over asks for it */
static int net_csum_rx_next;            /* the driver's thread: the verdict for the next hakios_iceland_net_rx() frame */
static uint64_t net_csum_out, net_csum_in, net_csum_in_ip;
int hakios_iceland_net_csum(void);
int hakios_iceland_net_txcsum(void);
void hakios_iceland_net_rxcsum(int verified);

int
hakios_iceland_net_csum(void)
{
	if (net_csum < 0) {
		uint32_t v = 0, mode = 0;

		(void)PE_parse_boot_argn("icewifi_csum", &v, sizeof(v));   /* default 0 here; built in =1 */
		(void)PE_parse_boot_argn("icewifi_net", &mode, sizeof(mode));
		net_csum = v != 0 && mode == 1;
		if (net_csum) {
			printf("icenet: icewifi_csum=1: TCP / UDP checksums by the radio both ways (out: TCP / UDP over IPv4 and IPv6; "
			    "in: IP + TCP / UDP the hardware found good)\n");
		} else {
			printf("icenet: icewifi_csum=%u: as before: every checksum in software%s\n", v != 0,
			    v != 0 ? " (only with icewifi_net=1)" : "");
		}
	}
	return net_csum;
}

int
hakios_iceland_net_txcsum(void)
{
	return net_csum_tx_now != 0;
}

void
hakios_iceland_net_rxcsum(int verified)
{
	net_csum_rx_next = net_csum == 1 && verified;
}

/* the stack's ask for this frame (TCP / UDP left to the hardware), with the word on */
static uint32_t
net_csum_asked(mbuf_t packet)
{
	mbuf_csum_request_flags_t req = 0;
	uint32_t value = 0;

	if (net_csum != 1) {
		return 0;
	}
	(void)mbuf_get_csum_requested(packet, &req, &value);
	return (req & (MBUF_CSUM_REQ_TCP | MBUF_CSUM_REQ_UDP | MBUF_CSUM_REQ_TCPIPV6 | MBUF_CSUM_REQ_UDPIPV6)) != 0;
}

/* the mbuf marks for a received frame the hardware found good (sheng's checks), 0 = none */
static uint32_t
net_csum_marks(const uint8_t *e, size_t len)
{
	const uint32_t l4 = MBUF_CSUM_DID_DATA | MBUF_CSUM_PSEUDO_HDR;

	if (len >= 34 && e[12] == 0x08 && e[13] == 0x00) {
		const uint8_t *ip = e + 14;
		const uint32_t total = (uint32_t)ip[2] << 8 | ip[3], frag = ((uint32_t)ip[6] << 8 | ip[7]) & 0x3fffu;

		if (ip[0] != 0x45 || frag != 0 || total < 20 || 14 + (size_t)total > len) {
			return 0;
		}
		if (ip[9] == 6 && total >= 40) {
			return MBUF_CSUM_DID_IP | MBUF_CSUM_IP_GOOD | l4;
		}
		if (ip[9] == 17 && total >= 28 && (e[40] | e[41]) != 0) {
			return MBUF_CSUM_DID_IP | MBUF_CSUM_IP_GOOD | l4;
		}
		return MBUF_CSUM_DID_IP | MBUF_CSUM_IP_GOOD;
	}
	if (len >= 62 && e[12] == 0x86 && e[13] == 0xdd && (e[14] >> 4) == 6) {
		const uint32_t plen = (uint32_t)e[18] << 8 | e[19];

		if (14 + 40 + (size_t)plen > len) {
			return 0;
		}
		if (e[20] == 6 && plen >= 20) {
			return l4;
		}
		if (e[20] == 17 && plen >= 8 && (e[60] | e[61]) != 0) {
			return l4;
		}
	}
	return 0;
}

/*
 * ---- PEER1 item 4.2 (8 Dec 2026), boot-arg icenet_txst (built in =1; icenet_txst=0 = as before) ----
 * SKYWALK TX stats on en0, yzddmr6 813422a (BSD-2-Clause-Patent; method only, written fresh here): on macOS 27 the
 * compatibility Skywalk netif nexus attaches to the family's IOEthernetInterface (IFCAP_SKYWALK in its capabilities)
 * and the legacy accounting stops: in this kernel dlil_input_stats_sync() no longer runs for such an interface
 * (bsd/net/dlil_input.c, IFCAP_SKYWALK), and outbound packets likewise stay 0 in ifi_opackets while bytes are counted
 * on dequeue, so netstat -ib / Activity Monitor show en0 sending nothing. Ours: when en0 carries IFCAP_SKYWALK, add
 * 1 packet (bytes 0, as theirs: already accounted) for each frame this file counts out (nc.out: a direct send in
 * hakios_iceland_net_output, a parked frame only when net_txq_drain hands it to the driver, never at the park).
 * The IFCAP_SKYWALK guard is what keeps a kernel where the family still counts from counting twice. RX needs none of
 * this: icewifi_rx2 bit 0 (below) already measures en0's input count against ours and adds only the deficit. One
 * line when the word is read, one when en0's capability is first seen, and the count in net_status.
 * gain W2 (13 Dec 2026): a frame this file drops (every nc.out_drop++ below) is also one error on en0's counters
 * (ifnet_stat_increment_out(ifp, 0, 0, 1); sheng #165, BSD-2-Clause-Patent, method only, written fresh in
 * net_txerr_count): the same gate and the same IFCAP_SKYWALK guard (where the family still accounts, it counts
 * the error itself), never a frame parked by net_txq_put and never the held-back lan case, which are not drops.
 */
static int net_txst_on = -1;            /* icenet_txst gate (-1: unread) */
static ifnet_t net_tx_ifp;              /* en0's ifnet, cached (the reference kept: en0 lives as long as the system, like net_rx_ifp) */
static uint64_t net_txst_counted;       /* outbound packets added here */
static uint64_t net_txerr_counted;      /* TX drops added here as errors (gain W2) */
static int net_txst_said;               /* en0's capability said once (1 counted, 2 nothing counted) */

static int
net_txst_gate(void)
{
	if (net_txst_on < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icenet_txst", &v, sizeof(v));   /* default 0 here; built in =1 */
		net_txst_on = v != 0;
		say("icenet_txst=%u: %s\n", net_txst_on, net_txst_on ?
		    "outbound packets counted here when en0 carries IFCAP_SKYWALK (the family's dequeue bytes stand)" :
		    "as before: en0's outbound packets are not counted here");
	}
	return net_txst_on;
}

/* one outbound packet on en0's counters, under IFCAP_SKYWALK only (see above) */
static void
net_txst_count(void)
{
	ifnet_t ifp = net_tx_ifp;

	if (!net_txst_gate()) {
		return;
	}
	if (ifp == NULL) {
		if (ifnet_find_by_name(net_name, &ifp) != 0 || ifp == NULL) {
			return;         /* en0 not named yet (before the link up there is nothing out anyway) */
		}
		net_tx_ifp = ifp;
	}
	if ((ifnet_capabilities_supported(ifp) & IFCAP_SKYWALK) == 0) {
		if (net_txst_said == 0) {
			net_txst_said = 2;
			say("%s: icenet_txst=1: no IFCAP_SKYWALK on %s: nothing counted (the legacy accounting stands)\n",
			    net_name, net_name);
		}
		return;
	}
	if (net_txst_said == 0) {
		net_txst_said = 1;
		say("%s: icenet_txst=1: %s carries IFCAP_SKYWALK: outbound packets counted here from now on\n", net_name, net_name);
	}
	(void)ifnet_stat_increment_out(ifp, 1, 0, 0);
	net_txst_counted++;
}

/* one TX drop as one error on en0's counters, gain W2 (see the block above): the sibling of net_txst_count --
 * the same ifnet cache, gate and IFCAP_SKYWALK guard -- called only where nc.out_drop++ happens */
static void
net_txerr_count(void)
{
	ifnet_t ifp = net_tx_ifp;

	if (!net_txst_gate()) {
		return;
	}
	if (ifp == NULL) {
		if (ifnet_find_by_name(net_name, &ifp) != 0 || ifp == NULL) {
			return;         /* en0 not named yet (as in net_txst_count) */
		}
		net_tx_ifp = ifp;
	}
	if ((ifnet_capabilities_supported(ifp) & IFCAP_SKYWALK) == 0) {
		if (net_txst_said == 0) {
			net_txst_said = 2;
			say("%s: icenet_txst=1: no IFCAP_SKYWALK on %s: nothing counted (the legacy accounting stands)\n",
			    net_name, net_name);
		}
		return;
	}
	if (net_txst_said == 0) {
		net_txst_said = 1;
		say("%s: icenet_txst=1: %s carries IFCAP_SKYWALK: outbound packets counted here from now on\n", net_name, net_name);
	}
	(void)ifnet_stat_increment_out(ifp, 0, 0, 1);
	net_txerr_counted++;
}

static int
net_txq_gate(void)
{
	if (!net_txq_read) {
		net_txq_read = true;
		(void)PE_parse_boot_argn("icewifi_txq", &net_txq_on, sizeof(net_txq_on));
		if (net_txq_on) {
			/*
			 * SURV11 HM-16, boot-arg icewifi_txring=<256..2048> (default 0 = 256, as before): the park holds that many frames.
			 * Method: Ath12kWifi 9f32a5e (its TX ring expanded for bulk traffic; no LICENSE, facts only) and sheng's
			 * 2048-slot TX ring (UniXNU-sheng f1ef8960 package/WifiNet.cpp via huanmeng); values here are ours: each slot
			 * is one heap mbuf copy of a frame (at most 1514 B + header), so 2048 slots = 16 KB of pointers and at most
			 * about 3.3 MB of frames, and the parked frames are the stack's own TCP backlog.
			 */
			uint32_t ring = 0;

			if (PE_parse_boot_argn("icewifi_txring", &ring, sizeof(ring)) && ring >= 256 && ring <= 2048) {
				net_txq_max = ring;
			}
			printf("icenet: icewifi_txq=1: en0's output parks in a ring of %u frames and drains on the driver's pass\n",
			    NET_TXQ_MAX);
		}
	}
	return net_txq_on;
}

static struct {
	uint64_t out, out_drop, out_full, in, in_drop, held, out_bytes, in_bytes;
	int out_last;
	uint32_t out_txq_parked, out_txq_stalls, out_txq_lost;   /* icewifi_txq: parked, drains that hit a full driver, lost there */
	uint32_t eapol, ups, downs;
	uint32_t dhcp_disc, dhcp_req, dhcp_offer, dhcp_ack, dhcp_nak;
	uint32_t dhcp_own;              /* P123-101: answers (offer, ack, nak) that carry the station's own client address */
	uint32_t arp_out, arp_in, arp_gw;
	uint32_t dns_q, dns_a, ntp_out, ntp_in;
	uint32_t syn_out, syn_far, synack_in, synack_far;
	uint32_t echo_out, echo_in, echo_far;
	uint32_t v6_out, v6_in, other_out, other_in;
} nc;

/* park a refused packet (a duplicate; the caller's packet stays its own). 0 parked, -1 no room or no memory */
static int
net_txq_put(mbuf_t packet)
{
	mbuf_t dup = NULL;
	int r = -1;

	if (net_txq == NULL || net_txq_n >= NET_TXQ_MAX || mbuf_dup(packet, MBUF_DONTWAIT, &dup) != 0) {
		return -1;
	}
	lck_mtx_lock(&net_txq_lock);
	if (net_txq_n < NET_TXQ_MAX) {
		net_txq[(net_txq_head + net_txq_n) % NET_TXQ_MAX] = dup;
		net_txq_n++;
		r = 0;
	}
	lck_mtx_unlock(&net_txq_lock);
	if (r != 0) {
		mbuf_free(dup);
	}
	return r;
}

/* the ring's frames: the driver takes what it can; what it still refuses goes back to the head and the pass ends.
 * Called from hakios_iceland_net_poll() (the driver's loop thread), outside net_tx_lock's callers. */
static void
net_txq_drain(void)
{
	while (net_txq_n != 0) {
		mbuf_t packet;

		lck_mtx_lock(&net_txq_lock);
		packet = net_txq[net_txq_head];
		net_txq[net_txq_head] = NULL;
		net_txq_head = (net_txq_head + 1) % NET_TXQ_MAX;
		net_txq_n--;
		lck_mtx_unlock(&net_txq_lock);
		if (packet == NULL) {
			continue;
		}
		{
			size_t length = mbuf_pkthdr_len(packet);
			int r = -1;

			if (length >= 14 && length <= NET_FRAME_MAX) {
				lck_mtx_lock(&net_tx_lock);
				if (mbuf_copydata(packet, 0, length, net_tx_frame) == 0 && nw_wifi_tx != NULL) {
					net_csum_tx_now = net_csum_asked(packet);       /* icewifi_csum */
					r = nw_wifi_tx(net_tx_frame, length);
					net_csum_out += r == 0 && net_csum_tx_now != 0;
					net_csum_tx_now = 0;
				}
				lck_mtx_unlock(&net_tx_lock);
			}
			if (r == 0) {
				nc.out++;
				nc.out_bytes += length;
				net_txst_count();       /* PEER1 4.2: a parked frame leaves here, not at the park */
				mbuf_free(packet);
			} else {
				nc.out_txq_stalls++;
				if (length >= 14 && length <= NET_FRAME_MAX && net_txq_put(packet) == 0) {
					return;         /* the driver is still full: the rest of the ring stays parked */
				}
				mbuf_free(packet);
				nc.out_drop++;
				net_txerr_count();      /* gain W2: a drop here (the parked case returned above) is one error */
				nc.out_last = -2;
				nc.out_txq_lost++;
			}
		}
	}
}

/* the ring's frames out (the link is down): everything freed, the counts said once */
static void
net_txq_flush(const char *why)
{
	unsigned n = 0;

	lck_mtx_lock(&net_txq_lock);
	for (unsigned i = 0; i < NET_TXQ_MAX; i++) {
		if (net_txq[i] != NULL) {
			mbuf_free(net_txq[i]);
			net_txq[i] = NULL;
			n++;
		}
	}
	net_txq_head = 0;
	net_txq_n = 0;
	lck_mtx_unlock(&net_txq_lock);
	if (n) {
		say("icewifi_txq: %u parked frame%s freed at the %s\n", n, n == 1 ? "" : "s", why);
	}
}

static uint64_t
net_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000ull;
}

uint32_t
hakios_iceland_net_mode(void)
{
	if (!net_mode_read) {
		uint32_t v = 0;

		net_mode_read = true;
		if (PE_parse_boot_argn("icewifi_net", &v, sizeof(v)) && (v == 1 || v == 2)) {
			net_mode = v;
		}
		v = 0;
		if (PE_parse_boot_argn("icewifi_net_lan", &v, sizeof(v)) && v == 1) {
			net_lan = 1;
		}
	}
	return net_mode;
}

static uint32_t
get32(const uint8_t *p)
{
	return (uint32_t)p[0] << 24 | (uint32_t)p[1] << 16 | (uint32_t)p[2] << 8 | p[3];
}

static void
put32(uint8_t *p, uint32_t v)
{
	p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static bool
far(uint32_t ip)
{
	return net_mask != 0 && ((ip ^ net_ip) & net_mask) != 0;
}

/* ---- what goes through, for the log: kinds and counts, nothing that names the network or its hosts ---- */

/* a DNS question's name -> its last two labels under com / net / org / arpa, else "(other)" */
static void
dns_name(const uint8_t *q, const uint8_t *end, char *out, size_t size)
{
	const uint8_t *label[2] = { NULL, NULL };
	unsigned n = 0;
	size_t o = 0;

	strlcpy(out, "(other)", size);
	while (q < end && *q != 0) {
		if (*q > 63 || q + 1 + *q > end) {
			return;
		}
		label[0] = label[1];
		label[1] = q;
		n++;
		q += 1 + *q;
	}
	if (n < 2 || q >= end) {
		return;
	}
	if (!((label[1][0] == 3 && (memcmp(label[1] + 1, "com", 3) == 0 || memcmp(label[1] + 1, "net", 3) == 0 ||
	    memcmp(label[1] + 1, "org", 3) == 0)) || (label[1][0] == 4 && memcmp(label[1] + 1, "arpa", 4) == 0))) {
		return;
	}
	for (unsigned i = 0; i < 2; i++) {
		for (unsigned k = 0; k < label[i][0] && o + 2 < size; k++) {
			uint8_t c = label[i][1 + k];

			out[o++] = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' ? (char)c : '?';
		}
		if (i == 0 && o + 1 < size) {
			out[o++] = '.';
		}
	}
	out[o] = 0;
}

static const uint8_t *
dhcp_option(const uint8_t *bp, uint32_t blen, uint8_t want, uint8_t *len)
{
	uint32_t o = 240;

	while (o + 2 <= blen && bp[o] != 255) {
		if (bp[o] == 0) {
			o++;
			continue;
		}
		if (o + 2u + bp[o + 1] > blen) {
			break;
		}
		if (bp[o] == want) {
			*len = bp[o + 1];
			return bp + o + 2;
		}
		o += 2u + bp[o + 1];
	}
	return NULL;
}

static void
note_dhcp(const uint8_t *bp, uint32_t blen, bool out)
{
	uint8_t l = 0;
	const uint8_t *t;

	if (blen < 244 || get32(bp + 236) != 0x63825363 || (t = dhcp_option(bp, blen, 53, &l)) == NULL || l < 1) {
		return;
	}
	if (out) {
		uint32_t *c = t[0] == 1 ? &nc.dhcp_disc : t[0] == 3 ? &nc.dhcp_req : NULL;

		if (c != NULL && ++*c <= 2) {
			say("DHCP %s out (%s's own client, configd) at %llu ms\n", t[0] == 1 ? "DISCOVER" : "REQUEST", net_name, net_ms());
		}
		return;
	}
	if ((t[0] == 2 || t[0] == 5 || t[0] == 6) && memcmp(bp + 28, net_mac, 6) == 0) {
		nc.dhcp_own++;          /* P123-101: not another device's answer, which the router sends to everyone */
	}
	if (t[0] == 2) {
		if (++nc.dhcp_offer <= 2) {
			say("DHCP OFFER in: address x.x.x.%u at %llu ms\n", bp[19], net_ms());
		}
	} else if (t[0] == 5) {
		uint32_t mask = 0, gw = 0, lease = 0, prefix = 0;
		unsigned dns = 0;
		const uint8_t *v;

		if ((v = dhcp_option(bp, blen, 1, &l)) != NULL && l >= 4) {
			mask = get32(v);
		}
		if ((v = dhcp_option(bp, blen, 3, &l)) != NULL && l >= 4) {
			gw = get32(v);
		}
		if ((v = dhcp_option(bp, blen, 6, &l)) != NULL) {
			dns = l / 4;
		}
		if ((v = dhcp_option(bp, blen, 51, &l)) != NULL && l >= 4) {
			lease = get32(v);
		}
		for (uint32_t m = mask; m & 0x80000000u; m <<= 1) {
			prefix++;
		}
		net_ip = get32(bp + 16);
		net_mask = mask;
		net_gw = gw;
		if (memcmp(bp + 28, net_mac, 6) == 0) {
			net_leases++;           /* the client hardware address is the station's: en0's own lease */
		}
		if (++nc.dhcp_ack <= 4) {
			say("DHCP ACK in: LEASE x.x.x.%u/%u, gateway x.x.x.%u, %u DNS server(s), lease %u s at %llu ms\n", net_ip & 0xff,
			    prefix, gw & 0xff, dns, lease, net_ms());
		}
	} else if (t[0] == 6) {
		if (++nc.dhcp_nak <= 2) {
			say("DHCP NAK in at %llu ms\n", net_ms());
		}
	}
}

/* one frame, Ethernet header first, `n` bytes of it in `f` */
static bool
net_note(const uint8_t *f, size_t n, bool out)
{
	uint16_t type = (uint16_t)(f[12] << 8 | f[13]);
	const uint8_t *ip = f + 14, *l4, *end = f + n;
	uint32_t ihl, peer;

	if (type == 0x0806 && n >= 14 + 28) {
		if (out) {
			nc.arp_out++;
		} else {
			nc.arp_in++;
			if (ip[7] == 2 && net_gw != 0 && get32(ip + 14) == net_gw && nc.arp_gw++ == 0) {
				say("the gateway x.x.x.%u answered ARP at %llu ms\n", net_gw & 0xff, net_ms());
			}
		}
		return false;
	}
	if (type == 0x86dd) {
		if (out) {
			nc.v6_out++;
		} else {
			nc.v6_in++;
		}
		return false;
	}
	if (type != 0x0800 || n < 14 + 20 || (ihl = (ip[0] & 15) * 4u) < 20 || n < 14 + ihl + 8) {
		if (out) {
			nc.other_out++;
		} else {
			nc.other_in++;
		}
		return false;
	}
	l4 = ip + ihl;
	peer = get32(ip + (out ? 16 : 12));
	if (ip[9] == 17) {
		uint16_t sport = (uint16_t)(l4[0] << 8 | l4[1]), dport = (uint16_t)(l4[2] << 8 | l4[3]);

		if (!out && dport == 68 && net_dhcp_eat) {
			return true;           /* P123-101 test: not counted, not delivered */
		}
		if ((out && dport == 67) || (!out && dport == 68)) {
			note_dhcp(l4 + 8, (uint32_t)(end - (l4 + 8)), out);
		} else if (out && dport == 53 && l4 + 8 + 12 < end) {
			if (++nc.dns_q <= 24) {
				char name[80];
				const uint8_t *q = l4 + 8 + 12;

				dns_name(q, end, name, sizeof(name));
				say("DNS question %u out (a resolver in user space asks the lease's server): %s at %llu ms\n", nc.dns_q, name,
				    net_ms());
			}
		} else if (!out && sport == 53 && l4 + 8 + 12 <= end) {
			if (++nc.dns_a <= 8) {
				say("DNS answer %u in: rcode %u, %u answer record(s) at %llu ms\n", nc.dns_a, l4[8 + 3] & 15,
				    l4[8 + 6] << 8 | l4[8 + 7], net_ms());
			}
		} else if (out && dport == 123) {
			nc.ntp_out++;
		} else if (!out && sport == 123) {
			if (++nc.ntp_in <= 2) {
				say("NTP answer in at %llu ms (%s)\n", net_ms(), far(peer) ? "a host outside the subnet" : "inside the subnet");
			}
		}
	} else if (ip[9] == 6 && l4 + 14 <= end) {
		uint8_t flags = l4[13] & 0x12;

		if (out && flags == 0x02) {
			nc.syn_far += far(peer);
			if (++nc.syn_out <= 8) {
				say("TCP SYN %u out to port %u (%s) at %llu ms\n", nc.syn_out, l4[2] << 8 | l4[3],
				    far(peer) ? "a host outside the subnet" : "inside the subnet", net_ms());
			}
		} else if (!out && flags == 0x12) {
			nc.synack_far += far(peer);
			if (++nc.synack_in <= 8) {
				say("TCP SYN-ACK %u in from port %u (%s) at %llu ms%s\n", nc.synack_in, l4[0] << 8 | l4[1],
				    far(peer) ? "a host outside the subnet" : "inside the subnet", net_ms(),
				    far(peer) ? ": user space reaches the internet through en0" : "");
			}
		}
	} else if (ip[9] == 1) {
		if (out && l4[0] == 8) {
			if (++nc.echo_out <= 4) {
				say("ICMP echo request %u out (%s) at %llu ms\n", nc.echo_out, far(peer) ? "a host outside the subnet" :
				    peer == net_gw ? "the gateway" : "inside the subnet", net_ms());
			}
		} else if (!out && l4[0] == 0) {
			nc.echo_far += far(peer);
			if (++nc.echo_in <= 8) {
				say("ICMP echo reply %u in (%s) at %llu ms\n", nc.echo_in, far(peer) ? "a host outside the subnet" :
				    peer == net_gw ? "the gateway" : "inside the subnet", net_ms());
			}
		}
	}
	return false;
}

/* ---- the self-test's network (icewifi_net=2): a DHCP server and a gateway at 192.0.2.1, one client address ---- */

#define ST_NET          0xc0000200u     /* 192.0.2.0/24 (RFC 5737: never routed) */
#define ST_GW           (ST_NET | 1)
#define ST_CLIENT       (ST_NET | 2)
#define ST_Q            8
#define ST_FRAME        360             /* >= the DHCP answer's 342 bytes */
static const uint8_t st_gw_mac[6] = { 0x02, 0x49, 0x43, 0x45, 0x4c, 0xfe };    /* made up, locally administered */
static struct {
	uint8_t (*frame)[ST_FRAME];     /* ST_Q frames, allocated with the self-test */
	uint16_t len[ST_Q];
	unsigned head, tail;
} stq;                                  /* under net_tx_lock */
static uint8_t *st_rx_frame;            /* ST_FRAME bytes: the self-test thread's copy of the next answer */

static uint16_t
ip_sum(const uint8_t *p, uint32_t n)
{
	uint32_t s = 0;

	for (uint32_t i = 0; i + 1 < n; i += 2) {
		s += (uint32_t)p[i] << 8 | p[i + 1];
	}
	while (s >> 16) {
		s = (s & 0xffff) + (s >> 16);
	}
	return (uint16_t)~s;
}

static uint8_t *
st_slot(uint16_t len)
{
	uint8_t *f;

	if (stq.head - stq.tail >= ST_Q) {
		return NULL;
	}
	f = stq.frame[stq.head % ST_Q];
	stq.len[stq.head % ST_Q] = len;
	stq.head++;
	bzero(f, ST_FRAME);
	return f;
}

/* en0 sent this frame (under net_tx_lock): the answers of the played network are queued for the self-test's thread */
static int
st_tx(const uint8_t *f, size_t n)
{
	uint16_t type = (uint16_t)(f[12] << 8 | f[13]);
	const uint8_t *ip = f + 14;

	if (type == 0x0806 && n >= 14 + 28 && ip[7] == 1 && get32(ip + 24) == ST_GW) {
		uint8_t *r = st_slot(60);

		if (r != NULL) {
			memcpy(r, f + 6, 6);
			memcpy(r + 6, st_gw_mac, 6);
			r[12] = 0x08; r[13] = 0x06;
			r[14 + 1] = 1; r[14 + 2] = 0x08; r[14 + 4] = 6; r[14 + 5] = 4; r[14 + 7] = 2;
			memcpy(r + 14 + 8, st_gw_mac, 6);
			put32(r + 14 + 14, ST_GW);
			memcpy(r + 14 + 18, ip + 8, 6);
			memcpy(r + 14 + 24, ip + 14, 4);
		}
	} else if (type == 0x0800 && n >= 14 + 20 + 8 + 244 && ip[9] == 17) {
		uint32_t ihl = (ip[0] & 15) * 4u;
		const uint8_t *udp = ip + ihl, *bp = udp + 8, *t, *want;
		uint32_t blen;
		uint8_t l = 0, kind;
		uint8_t *r, *rip, *rbp;
		uint16_t c;
		enum { bootp = 300, total = 14 + 20 + 8 + bootp };

		if (ihl < 20 || n < 14 + ihl + 8 + 244 || udp[2] != 0 || udp[3] != 67 || bp[0] != 1) {
			return 0;
		}
		blen = (uint32_t)(n - 14 - ihl - 8);
		if (get32(bp + 236) != 0x63825363 || (t = dhcp_option(bp, blen, 53, &l)) == NULL || l < 1 || (t[0] != 1 && t[0] != 3)) {
			return 0;
		}
		kind = t[0] == 1 ? 2 : 5;       /* DISCOVER -> OFFER, REQUEST -> ACK */
		want = dhcp_option(bp, blen, 50, &l);
		if (t[0] == 3 && ((want != NULL && l >= 4 && get32(want) != ST_CLIENT) || (want == NULL && get32(bp + 12) != ST_CLIENT))) {
			kind = 6;               /* a REQUEST for another address (an old lease): NAK */
		}
		if ((r = st_slot(total)) == NULL) {
			return 0;
		}
		memset(r, 0xff, 6);
		memcpy(r + 6, st_gw_mac, 6);
		r[12] = 0x08;
		rip = r + 14;
		rip[0] = 0x45;
		rip[2] = (uint8_t)((20 + 8 + bootp) >> 8); rip[3] = (uint8_t)(20 + 8 + bootp);
		rip[8] = 64; rip[9] = 17;
		put32(rip + 12, ST_GW);
		put32(rip + 16, 0xffffffffu);
		c = ip_sum(rip, 20);
		rip[10] = (uint8_t)(c >> 8); rip[11] = (uint8_t)c;
		rip[20 + 1] = 67; rip[20 + 3] = 68;
		rip[20 + 4] = (uint8_t)((8 + bootp) >> 8); rip[20 + 5] = (uint8_t)(8 + bootp);    /* (UDP checksum 0: none) */
		rbp = rip + 28;
		rbp[0] = 2; rbp[1] = 1; rbp[2] = 6;
		memcpy(rbp + 4, bp + 4, 4);             /* xid */
		memcpy(rbp + 10, bp + 10, 2);           /* flags */
		if (kind != 6) {
			put32(rbp + 16, ST_CLIENT);
			put32(rbp + 20, ST_GW);
		}
		memcpy(rbp + 28, bp + 28, 16);          /* chaddr */
		put32(rbp + 236, 0x63825363);
		{
			uint8_t *o = rbp + 240;

			*o++ = 53; *o++ = 1; *o++ = kind;
			*o++ = 54; *o++ = 4; put32(o, ST_GW); o += 4;
			if (kind != 6) {
				*o++ = 51; *o++ = 4; put32(o, 3600); o += 4;
				*o++ = 1; *o++ = 4; put32(o, 0xffffff00u); o += 4;
				*o++ = 3; *o++ = 4; put32(o, ST_GW); o += 4;
				*o++ = 6; *o++ = 4; put32(o, ST_GW); o += 4;
			}
			*o = 255;
		}
	}
	return 0;
}

/* ---- en0's two directions ---- */

/* icewifi_net_lan=1: would this frame leave the lease's subnet? (Before a lease there is no route out of it.) */
static bool
net_leaves(const uint8_t *f, size_t n)
{
	uint16_t type = (uint16_t)(f[12] << 8 | f[13]);

	if (type == 0x0800 && n >= 14 + 20) {
		uint32_t dst = get32(f + 14 + 16);

		return dst != 0xffffffffu && (dst >> 28) != 0xe && far(dst);
	}
	if (type == 0x86dd && n >= 14 + 40) {
		const uint8_t *d = f + 14 + 24;

		return !(d[0] == 0xff || (d[0] == 0xfe && (d[1] & 0xc0) == 0x80));
	}
	return false;
}

/*
 * NativeNullEthernet::outputPacket: the stack has a frame to send. The packet stays the caller's. 0 = on its way; refused:
 * ENETDOWN (no link), EMSGSIZE, ENOBUFS (the station's queue of 128 is full: nw_wifi_tx -2, or no copy), or -1 for a frame
 * icewifi_net_lan held back. With icewifi_txerr=1 the controller hands the errno to the stack (w5-wifi, piano's 8164c23).
 */
extern int hakios_iceland_wifimenu_eapol_blocked(void);   /* hakios_iceland_wifimenu.c: INST17R7D */
extern int hakios_iceland_wifimenu_eapol_owned(void);

int
hakios_iceland_net_output(mbuf_t packet)
{
	size_t length = mbuf_pkthdr_len(packet);
	int r = -1;
	bool held = false;
	bool eap = false;       /* INST17R7D: eapolclient's frame while it owns the association passes before the link is up */

	if (length >= 14 && length <= NET_FRAME_MAX && net_tx_frame != NULL && hakios_iceland_wifimenu_eapol_owned()) {
		uint8_t h[14];

		eap = mbuf_copydata(packet, 0, 14, h) == 0 && h[12] == 0x88 && h[13] == 0x8e;
	}
	if ((!net_up && !eap) || net_tx_frame == NULL || length < 14 || length > NET_FRAME_MAX) {
		nc.out_drop++;
		net_txerr_count();
		return !net_up || net_tx_frame == NULL ? ENETDOWN : EMSGSIZE;
	}
	lck_mtx_lock(&net_tx_lock);
	if (!net_up && !eap) {
		/* WIFI1: the link went down while this send waited for the lock (the run's end: the station goes next) */
		lck_mtx_unlock(&net_tx_lock);
		nc.out_drop++;
		net_txerr_count();
		return ENETDOWN;
	}
	if (mbuf_copydata(packet, 0, length, net_tx_frame) == 0) {
		(void)net_note(net_tx_frame, length, true);
		if (net_tx_frame[12] == 0x88 && net_tx_frame[13] == 0x8e && hakios_iceland_wifimenu_eapol_blocked()) {
			/* INST17R7D: the interlock: eapolclient's frame while our supplicant owns the association: dropped, said as sent */
			lck_mtx_unlock(&net_tx_lock);
			return 0;
		}
		if (net_lan && net_leaves(net_tx_frame, length)) {
			held = true;
			if (nc.held++ == 0) {
				say("icewifi_net_lan=1: the first frame for a host outside the subnet is held back at %llu ms (counted from here on)\n",
				    net_ms());
			}
		} else if (net_mode == 2) {
			r = st_tx(net_tx_frame, length);
		} else if (nw_wifi_tx != NULL) {
			net_csum_tx_now = net_csum_asked(packet);       /* icewifi_csum */
			r = nw_wifi_tx(net_tx_frame, length);   /* copies the frame into the station's queue */
			net_csum_out += r == 0 && net_csum_tx_now != 0;
			net_csum_tx_now = 0;
			if (r != 0 && net_txq_gate() && net_txq_put(packet) == 0) {
				/* icewifi_txq: the driver's queue is full, the frame is parked; the stack is told it is on its way */
				lck_mtx_unlock(&net_tx_lock);
				nc.out_txq_parked++;
				return 0;
			}
		}
	}
	lck_mtx_unlock(&net_tx_lock);
	if (r == 0) {
		hakios_iceland_wifi_kick();     /* CHK W1: icewifi_idle=1's waiting pump goes at once */
		nc.out++;
		nc.out_bytes += length;
		net_txst_count();               /* PEER1 4.2 (the parked early return above counts in the drain) */
	} else if (!held) {
		nc.out_drop++;
		net_txerr_count();
		nc.out_last = r;
		nc.out_full += r == -2;
	}
	return r == 0 ? 0 : held ? -1 : ENOBUFS;
}

/*
 * BUNDLE-687, icewifi_rx2 (default 1; bits): sheng #151 (UniXNU-sheng package/WifiNet.cpp + WifiRaFilter.h,
 * BSD-2-Clause-Patent; macOS 27.3 26C5035r), written fresh:
 *   bit 0  RX accounting: sheng adds ifnet_stat_increment_in() per batch (else configd / symptomsd see en0 as dead RX).
 *          Here en0 is the family's IONetworkInterface (NativeNullEthernet), whose inputPacket() hands dlil its own stats;
 *          dlil (ifnet_input_common) passes a caller's stats struct on as given, so they may be 0. Not guessed: after 64
 *          delivered frames en0's own input count is compared with ours; below a quarter, ours are added from then on
 *          (and the deficit once). Line "icewifi_rx2: ...".
 *   bit 1  scrub ULA-only router adverts (icewifi_rx2=3): an ICMPv6 RA whose prefixes (PIO 3 / RIO 24) are all fc00::/7
 *          with no 2000::/3 one gets router lifetime 0, the ULA PIOs' L/A flags and lifetimes cleared, the RIOs' lifetimes
 *          0 and the checksum redone (sheng: routers advertising fd00::/8 without IPv6 WAN stall Safari's Happy Eyeballs).
 * IFF_ALLMULTI (Ath12kWifi #14, no licence stated: facts only) is the driver object's netdev flag (ath12k.o, prebuilt):
 * not settable from here; this side already passes every frame up (no filter of ours).
 */
static uint32_t net_rx2 = UINT32_MAX;
static int net_rx_acc;                  /* 0 undecided, 1 ours added, 2 en0 counts by itself */
static ifnet_t net_rx_ifp;
static uint32_t net_ra_scrubbed;

static uint32_t
net_rx2_bits(void)
{
	if (net_rx2 == UINT32_MAX) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icewifi_rx2", &v, sizeof(v));
		net_rx2 = v;
		say("icewifi_rx2=%u: RX accounting %s, ULA-only router adverts %s\n", v, (v & 1) ? "checked (ours added if en0 "
		    "does not count)" : "off", (v & 2) ? "scrubbed" : "passed as they are");
	}
	return net_rx2;
}

static uint16_t
net_icmp6_sum(const uint8_t *ip6, const uint8_t *icmp, size_t plen)
{
	uint32_t sum = 58u + (uint32_t)(plen >> 16) + (uint32_t)(plen & 0xffff);

	for (size_t i = 8; i < 40; i += 2) {
		sum += (uint32_t)ip6[i] << 8 | ip6[i + 1];
	}
	for (size_t i = 0; i + 1 < plen; i += 2) {
		if (i != 2) {
			sum += (uint32_t)icmp[i] << 8 | icmp[i + 1];
		}
	}
	if (plen & 1) {
		sum += (uint32_t)icmp[plen - 1] << 8;
	}
	while (sum >> 16) {
		sum = (sum & 0xffff) + (sum >> 16);
	}
	sum = ~sum & 0xffff;
	return sum == 0 ? 0xffff : (uint16_t)sum;
}

/* a ULA-only RA in f (len bytes, a copy of ours): scrubbed in place, true; anything else untouched, false */
static bool
net_ra_scrub(uint8_t *f, size_t len)
{
	uint8_t *ip6 = f + 14, *ra = f + 54;
	size_t plen, off;
	bool global = false, ula = false;

	if (len < 70 || f[12] != 0x86 || f[13] != 0xdd || (ip6[0] >> 4) != 6 || ip6[6] != 58) {
		return false;
	}
	plen = (size_t)ip6[4] << 8 | ip6[5];
	if (plen < 16 || 54 + plen > len || ra[0] != 134 || ra[1] != 0) {
		return false;
	}
	for (off = 16; off + 2 <= plen; off += (size_t)ra[off + 1] * 8) {
		const size_t ol = (size_t)ra[off + 1] * 8;
		const uint8_t *p = NULL;

		if (ol == 0 || off + ol > plen) {
			return false;
		}
		if (ra[off] == 3 && ol == 32) {
			p = ra + off + 16;
		} else if (ra[off] == 24 && ol >= 16 && ra[off + 2] != 0) {
			p = ra + off + 8;
		}
		if (p != NULL) {
			global = global || (p[0] & 0xe0) == 0x20;
			ula = ula || (p[0] & 0xfe) == 0xfc;
		}
	}
	if (!ula || global) {
		return false;
	}
	ra[6] = ra[7] = 0;                      /* router lifetime 0: no default route through it */
	for (off = 16; off + 2 <= plen; off += (size_t)ra[off + 1] * 8) {
		const size_t ol = (size_t)ra[off + 1] * 8;

		if (ra[off] == 3 && ol == 32 && (ra[off + 16] & 0xfe) == 0xfc) {
			ra[off + 3] &= (uint8_t)~0xc0;  /* L and A off */
			bzero(ra + off + 4, 8);         /* valid and preferred lifetimes */
		} else if (ra[off] == 24 && ol >= 16 && (ra[off + 2] == 0 || (ra[off + 8] & 0xfe) == 0xfc)) {
			bzero(ra + off + 4, 4);         /* route lifetime */
		}
	}
	const uint16_t s = net_icmp6_sum(ip6, ra, plen);

	ra[2] = (uint8_t)(s >> 8);
	ra[3] = (uint8_t)s;
	return true;
}

/* bit 0: from the poll (net_step), once 64 frames went up: does en0 count them itself? */
static void
net_rx_acc_decide(void)
{
	ifnet_t ifp = NULL;
	struct ifnet_stats_param sp;
	uint64_t own;

	if (net_rx_acc != 0 || !(net_rx2_bits() & 1) || nc.in < 64 || ifnet_find_by_name(net_name, &ifp) != 0 || ifp == NULL) {
		return;
	}
	bzero(&sp, sizeof(sp));
	(void)ifnet_stat(ifp, &sp);             /* (the KPI has no ifnet_stat_input_packets: BUNDLE-687 compile fix) */
	own = sp.packets_in;
	if (own * 4 < nc.in) {
		const uint64_t bytes = sp.bytes_in;

		(void)ifnet_stat_increment_in(ifp, (uint32_t)(nc.in - own), (uint32_t)(nc.in_bytes > bytes ? nc.in_bytes - bytes : 0), 0);
		net_rx_ifp = ifp;               /* (the reference kept: en0 lives as long as the system) */
		net_rx_acc = 1;
	} else {
		ifnet_release(ifp);
		net_rx_acc = 2;
	}
	say("icewifi_rx2: %s counted %llu of %llu frames delivered: %s\n", net_name, own, nc.in, net_rx_acc == 1 ?
	    "ours are added from here on (the deficit once)" : "it counts them itself, nothing added");
}

static void
net_input(const uint8_t *eth, size_t len)
{
	uint8_t copy[1024];
	const uint32_t marks = net_csum_rx_next ? net_csum_marks(eth, len) : 0;   /* icewifi_csum: before any scrub */

	net_csum_rx_next = 0;
	net_csum_in_ip += marks != 0;
	net_csum_in += (marks & MBUF_CSUM_DID_DATA) != 0;

	if ((net_rx2_bits() & 2) && len <= sizeof(copy) && len >= 70 && eth[12] == 0x86 && eth[13] == 0xdd && eth[20] == 58 &&
	    eth[54] == 134) {
		memcpy(copy, eth, len);
		if (net_ra_scrub(copy, len)) {
			eth = copy;
			if (++net_ra_scrubbed <= 8) {
				say("icewifi_rx2: a ULA-only router advert scrubbed (%u)\n", net_ra_scrubbed);
			}
		}
	}
	if (net_note(eth, len, false)) {
		nc.in_drop++;
		return;
	}
	if ((marks != 0 ? native_null_ethernet_input_csum(eth, (uint32_t)len, marks, 0xffffu) :
	    native_null_ethernet_input(eth, (uint32_t)len)) == 0) {
		nc.in++;
		nc.in_bytes += len;
		if (net_rx_acc == 1) {
			(void)ifnet_stat_increment_in(net_rx_ifp, 1, (uint32_t)len, 0);
		}
	} else {
		nc.in_drop++;
	}
}

/* the station received a frame (the driver's thread; Ethernet header first; the buffer stays the caller's) */
void
hakios_iceland_net_rx(const uint8_t *eth, size_t len)
{
	if (len >= 14 && len <= NET_FRAME_MAX && eth[12] == 0x88 && eth[13] == 0x8e && hakios_iceland_wifimenu_eapol_owned()) {
		net_input(eth, len);    /* INST17R7D: the access point's EAPOL for eapolclient: en0's input, link up or not */
		return;
	}
	if (!net_up || len < 14 || len > NET_FRAME_MAX) {
		nc.in_drop++;
		return;
	}
	if (eth[12] == 0x88 && eth[13] == 0x8e) {
		nc.eapol++;                     /* the port's own (a group rekey): the station's, not the stack's */
		return;
	}
	net_input(eth, len);
}

/* ---- the link ---- */

/* the third number after " tqm " in the driver's transmit completion text (TQM's CMD_REMOVE_TX), or -1 */
static long
net_unacked(void)
{
	char t[200];
	const char *p = NULL;
	long v = -1;

	t[0] = 0;
	if (nw_wifi_tx_reasons == NULL) {
		return -1;
	}
	nw_wifi_tx_reasons(t, sizeof(t));
	t[sizeof(t) - 1] = 0;
	for (const char *s = t; *s; s++) {
		if (s[0] == ' ' && s[1] == 't' && s[2] == 'q' && s[3] == 'm' && s[4] == ' ') {
			p = s + 4;
			break;
		}
	}
	for (int k = 0; p != NULL && k < 3; k++) {
		while (*p == ' ') {
			p++;
		}
		if (*p < '0' || *p > '9') {
			return -1;
		}
		for (v = 0; *p >= '0' && *p <= '9'; p++) {
			v = v * 10 + (*p - '0');
		}
	}
	return p != NULL ? v : -1;
}

/* en0's state for the log: its flags and its IPv4 address as x.x.x.N, and what has passed */
static void
net_status(const char *why)
{
	ifnet_t ifp = NULL;
	ifaddr_t *list = NULL;
	char v4[72] = "no IPv4 address";
	uint64_t enables = 0, sent = 0, dropped = 0;
	uint32_t flags = 0;

	if (ifnet_find_by_name(net_name, &ifp) == 0 && ifp != NULL) {
		flags = ifnet_flags(ifp);
		if (ifnet_get_address_list_family(ifp, &list, AF_INET) == 0 && list != NULL) {
			if (list[0] != NULL) {
				struct sockaddr_in a = { 0 }, m = { 0 };

				if (ifaddr_address(list[0], (struct sockaddr *)&a, sizeof(a)) == 0) {
					const uint8_t *b = (const uint8_t *)&a.sin_addr;
					uint32_t prefix = 0, ip = get32(b);

					if (ifaddr_netmask(list[0], (struct sockaddr *)&m, sizeof(m)) == 0) {
						for (uint32_t k = get32((const uint8_t *)&m.sin_addr); k & 0x80000000u; k <<= 1) {
							prefix++;
						}
					}
					snprintf(v4, sizeof(v4), "IPv4 x.x.x.%u/%u (%s)", b[3], prefix, b[0] == 169 && b[1] == 254 ?
					    "self-assigned: DHCP was not answered" : ip == net_ip ? "the DHCP lease's" : "not the lease seen here");
				}
			}
			ifnet_free_address_list(list);
		}
		ifnet_release(ifp);
	}
	native_null_ethernet_counts(&enables, &sent, &dropped);
	if (net_lan) {
		say("icewifi_net_lan=1: %llu frames for hosts outside the subnet held back so far\n", nc.held);
	}
	if (net_mode == 1) {
		say("%s: bytes out %llu in %llu; the radio's transmissions never acknowledged (TQM CMD_REMOVE_TX) %ld; queue full %llu\n",
		    net_name, nc.out_bytes, nc.in_bytes, net_unacked(), nc.out_full);
		if (net_txq_on) {
			say("%s: icewifi_txq: parked now %u (of %u), parked once %u, drains that hit a full driver %u, lost there %u\n",
			    net_name, net_txq_n, NET_TXQ_MAX, nc.out_txq_parked, nc.out_txq_stalls, nc.out_txq_lost);
		}
		if (net_csum == 1) {
			say("%s: icewifi_csum: frames out with the TCP / UDP sum left to the radio %llu; frames in marked checked: IP %llu, "
			    "TCP / UDP %llu\n", net_name, net_csum_out, net_csum_in_ip, net_csum_in);
		}
	} else {
		say("%s: bytes out %llu in %llu\n", net_name, nc.out_bytes, nc.in_bytes);
	}
	if (net_txst_on == 1) {
		say("%s: icenet_txst: outbound packets counted under IFCAP_SKYWALK %llu\n", net_name, net_txst_counted);
	}
	say("%s: %s flags %#x (UP %u, RUNNING %u), link %s, %s; enables %llu; frames out %llu (refused %llu, errors counted %llu, last %d) in %llu "
	    "(dropped %llu); DHCP out D%u R%u in O%u A%u N%u; ARP out %u in %u (gateway %u); DNS questions %u answers %u; "
	    "TCP SYN out %u (outside %u) SYN-ACK in %u (outside %u); ICMP echo out %u replies %u (outside %u); NTP out %u in %u; "
	    "IPv6 out %u in %u; other out %u in %u; EAPOL kept %u; ups %u downs %u at %llu ms\n", why, net_name, flags,
	    (flags & IFF_UP) != 0, (flags & IFF_RUNNING) != 0, net_up ? "up" : "down", v4, enables, nc.out, nc.out_drop, net_txerr_counted, nc.out_last,
	    nc.in, nc.in_drop, nc.dhcp_disc, nc.dhcp_req, nc.dhcp_offer, nc.dhcp_ack, nc.dhcp_nak, nc.arp_out, nc.arp_in, nc.arp_gw,
	    nc.dns_q, nc.dns_a, nc.syn_out, nc.syn_far, nc.synack_in, nc.synack_far, nc.echo_out, nc.echo_in, nc.echo_far,
	    nc.ntp_out, nc.ntp_in, nc.v6_out, nc.v6_in, nc.other_out, nc.other_in, nc.eapol, nc.ups, nc.downs, net_ms());
}

/* CHK W1 (hakios_iceland_ath12k.c): en0's link for icewifi_idle=1's wait, and the kick of the pump */
void hakios_iceland_wifi_kick(void);
bool hakios_iceland_net_linked(void);
bool
hakios_iceland_net_linked(void)
{
	return net_up != 0;
}

/* WIFI3 (hakios_iceland_ath12k.c, icewifi_rxwd): the DHCP ACKs en0 received for the station's address since boot.
 * Written and read on the driver's thread (the station's receive callback, w2_poll). */
uint32_t
hakios_iceland_net_leases(void)
{
	return net_leases;
}

/*
 * P123-101 (hakios_iceland_ath12k.c, icewifi_dhcpfix): what en0 has sent and received, since boot: DHCP questions out
 * (DISCOVER + REQUEST), DHCP answers in (OFFER + ACK + NAK), frames given to the radio and frames given up to macOS. Only the
 * driver's thread reads it; the caller takes the difference against its own mark.
 */
void
hakios_iceland_net_dhcp(uint32_t *questions, uint32_t *answers, uint64_t *frames_out, uint64_t *frames_in, uint64_t *up_ms)
{
	*questions = nc.dhcp_disc + nc.dhcp_req;
	*answers = nc.dhcp_own;         /* only answers for the station's own client address */
	*up_ms = net_up ? net_up_ms : 0;        /* when en0's link went up for this join (0: it is not up) */
	*frames_out = nc.out;
	*frames_in = nc.in;
}

/*
 * P123-101: does en0 hold an address that works: an IPv4 address outside 169.254/16 and not 0.0.0.0, or an IPv6 address in the
 * global unicast range 2000::/3 (CR-5: not link-local, not a unique-local fd00::/8 one a router advert may hand out on its own,
 * not loopback, not multicast)? A network without IPv4 DHCP service, or a fixed address, is then not a failed join. Asked once
 * per join, only when the DHCP rule says yes.
 */
int
hakios_iceland_net_has_address(void)
{
	ifnet_t ifp = NULL;
	ifaddr_t *list = NULL;
	int ok = 0;

	if (ifnet_find_by_name(net_name, &ifp) != 0 || ifp == NULL) {
		return 0;
	}
	if (ifnet_get_address_list_family(ifp, &list, AF_INET) == 0 && list != NULL) {
		for (int i = 0; list[i] != NULL && !ok; i++) {
			struct sockaddr_in a = { 0 };

			if (ifaddr_address(list[i], (struct sockaddr *)&a, sizeof(a)) == 0) {
				const uint8_t *b = (const uint8_t *)&a.sin_addr;

				ok = !(b[0] == 169 && b[1] == 254) && get32(b) != 0;
			}
		}
		ifnet_free_address_list(list);
		list = NULL;
	}
	if (!ok && ifnet_get_address_list_family(ifp, &list, AF_INET6) == 0 && list != NULL) {
		for (int i = 0; list[i] != NULL && !ok; i++) {
			struct sockaddr_in6 a = { 0 };

			if (ifaddr_address(list[i], (struct sockaddr *)&a, sizeof(a)) == 0) {
				const uint8_t *b = a.sin6_addr.s6_addr;
				ok = (b[0] & 0xe0) == 0x20;     /* CR-5: 2000::/3 only */
			}
		}
		ifnet_free_address_list(list);
	}
	ifnet_release(ifp);
	return ok;
}

/* icewifi_dhcpfix=2 (a test): the DHCP answers of the first join are thrown away until the station has left once */
void
hakios_iceland_net_dhcp_eat(int on)
{
	net_dhcp_eat = on != 0;
}

/*
 * CHK W2 / KERNWA #3 (yzddmr6 PR190 7a02ceffd, BSD-2-Clause-Patent; method re-implemented in our terms):
 * en0's BSD link quality metric with its authorized link, 100 (IFNET_LQM_THRESH_GOOD, bsd/net/if_private.h:484) at
 * up and -2 (IFNET_LQM_THRESH_OFF, :479) at down, as UniXNU-caihong 9977d5de patches/wifi/ShengEthernet.patch:369
 * does (BSD-2-Clause-Patent): apsd and CloudKit wait for a link of known quality. Against the CHK W2 form, two
 * changes, both PR190's:
 *  - default ON since KERNWA (the EN11A flip pattern: v inits to 1, icewifi_lqm=0 is off exactly as before; the
 *    icechk 0x40 mask bit no longer gates it, an absent word is on);
 *  - reconciled, not edge-only: the current value is read back and written only when it differs, and net_step()
 *    re-asks on its periodic passes (PR190's associationTick, serialized there by fSyncLock; here every caller is
 *    on the net_poll / self-test thread through net_step(), net_try_up(), net_down(), the station's joins and losses
 *    arriving only as net_want, our snapshot path), so a write refused at the up edge (ENXIO before the ifnet is
 *    fully attached: bsd/net/kpi_interface.c ifnet_set_link_quality) or a later overwrite converges instead of
 *    sticking at -2/-1 until the next transition. IFF_RUNNING is never consulted: the family can set it on enable
 *    while LQM is stale, and matching flags must not suppress the LQM write (PR190: IOEthernetInterface::inputEvent
 *    skips the LQM update for IEEE 802.11 media, and our carrier presents as Wi-Fi with icewifi_menu=1). One say
 *    line per attempted write; a value already at target is silent (bsd/net/dlil.c if_lqm_update is a no-op there).
 */
static bool
net_lqm_on(void)
{
	uint32_t v = 1;

	(void)PE_parse_boot_argn("icewifi_lqm", &v, sizeof(v));   /* KERNWA flip: absent = on, =0 off */
	return v != 0;
}

/* INST17R7A W-10: icewifi_rssi5 (code default 1; =0 = the quality is 100 / -2 only, as before); the signal comes from the 5 s tick of
 * hakios_iceland_wifimenu_poll (hakios_iceland_wifimenu.c) */
static volatile int net_sig_dbm;
static bool
net_rssi5_on(void)
{
	static int on = -1;

	if (on < 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("icewifi_rssi5", &v, sizeof(v));
		on = v != 0;
	}
	return on;
}

void hakios_iceland_net_signal(int dbm);
void
hakios_iceland_net_signal(int dbm)
{
	if (net_rssi5_on()) {
		net_sig_dbm = dbm;
	}
}

static void
net_lqm(bool authorized)
{
	ifnet_t ifp = NULL;
	int quality = hakios_net_lqm_target(authorized);

	if (!net_lqm_on() || ifnet_find_by_name(net_name, &ifp) != 0 || ifp == NULL) {
		return;
	}
	if (net_rssi5_on()) {
		quality = hakios_net_lqm_quality(authorized, net_sig_dbm, ifnet_link_quality(ifp));
	}
	if (ifnet_link_quality(ifp) != quality) {
		const errno_t e = ifnet_set_link_quality(ifp, quality);

		say("%s: icewifi_lqm: link quality %d (errno %d)\n", net_name, quality, e);
	}
	ifnet_release(ifp);
}

/* the authorized link as net_step() last consumed it (net_up): the reconcile target */
static void
net_lqm_sync(void)
{
	net_lqm(net_up != 0);
}

/* the link goes up once macOS has named NullEthernet's interface (configd, about when the station joins); false: not yet */
static bool
net_try_up(void)
{
	ifnet_t ifp = NULL;
	errno_t e = 0;

	if (native_null_ethernet_state != 1 || native_null_ethernet_name(net_name, sizeof(net_name)) != 0 ||
	    ifnet_find_by_name(net_name, &ifp) != 0 || ifp == NULL) {
		strlcpy(net_name, "en?", sizeof(net_name));
		return false;
	}
	if (net_have_mac) {
		/* the station's frames carry the radio's address: the interface takes it (compared and set, never printed) */
		(void)native_null_ethernet_address(net_mac);
		e = ifnet_set_lladdr(ifp, net_mac, sizeof(net_mac));
		/* 20 Nov (macos-diag-1): the set can be refused right after macOS names the interface; with the made-up
		 * address kept, the router's DHCP answers never reach en0 (169.254 self-assigned, no SSH). Not up yet:
		 * net_step() asks again every 100 ms for 10 s before the link goes up on the made-up address. No new
		 * state (the kernel's __DATA has no room): the window is measured from net_ref_ms.
		 * P123-101-fix: the 10 s count from the FIRST refusal, not from the join. en0 is named only 8 to 10 s after the join and
		 * refuses its first 0.3 s (errno 6): counted from the join, the window had run out on 3 of the 10 newest starts, and the
		 * start of 22 Dec 09:31 went up on the made-up address and never got a DHCP answer. */
		if (e != 0 && net_ref_ms == 0) {
			net_ref_ms = net_ms();
		}
		if (e != 0 && net_ms() - net_ref_ms < 10000) {
			if ((net_ms() - net_ref_ms) % 2000 < 100) {
				say("%s: the radio's address refused (errno %d) at %llu ms: asked again every 100 ms for 10 s\n",
				    net_name, e, net_ms() - net_ref_ms);
			}
			ifnet_release(ifp);
			return false;
		}
	}
	ifnet_release(ifp);
	net_up = 1;
	net_up_ms = net_said_ms = net_ms();
	nc.ups++;
	say("%s: %s (errno %d); the link goes up at %llu ms (%llu ms after it was asked): configd's DHCP is next\n", net_name,
	    !net_have_mac ? "its own address kept" : e == 0 ? "it takes the radio's address (not printed)" :
	    "the radio's address was REFUSED for 10 s (frames for it will not arrive)", e, net_up_ms, net_up_ms - net_asked_ms);
	if (native_null_ethernet_link(1) != 0) {
		say("%s: the controller did not take the link's state\n", net_name);
	}
	net_lqm(true);                  /* KERNWA #3: authorized */
	return true;
}

static void
net_down(const char *why)
{
	net_pending = false;
	if (!net_up) {
		return;
	}
	net_up = 0;
	nc.downs++;
	if (net_txq_on) {
		net_txq_flush(why);
	}
	if (net_rxbatch) {
		native_null_ethernet_flush();   /* the frames held for the batch go up before the link does */
	}
	(void)native_null_ethernet_link(0);
	net_lqm(false);                 /* KERNWA #3: down */
	say("%s: the link goes down (%s) at %llu ms\n", net_name, why, net_ms());
	net_status("at the link's down");
}

/* the driver's events, on its thread inside nw_wifi_step(): noted only */
void
hakios_iceland_net_joined(const uint8_t *mac)
{
	if (hakios_iceland_net_mode() != 1) {
		return;
	}
	memcpy(net_mac, mac, 6);
	net_have_mac = true;
	net_want = 1;
}

void
hakios_iceland_net_lost(void)
{
	if (hakios_iceland_net_mode() != 1) {
		return;
	}
	net_want = 2;
}

/* what the events asked, the wait for the interface's name, and en0's state every 10 s (the first minute) or 30 s */
static void
net_step(void)
{
	int want = net_want;
	uint64_t now = net_ms();

	if (want != 0) {
		net_want = 0;
		if (want == 1) {
			if (net_up) {
				net_down("a new join");
			}
			net_pending = true;
			net_asked_ms = now;
			net_ref_ms = 0;         /* P123-101-fix: the 10 s of refusals count again from this join's first one */
			net_try_ms = 0;
		} else {
			net_down("the station lost the network");
		}
	}
	if (net_pending && now - net_try_ms >= 100) {
		net_try_ms = now;
		if (net_try_up()) {
			net_pending = false;
		} else if (now - net_asked_ms >= 5000 && (now - net_asked_ms) % 10000 < 100) {
			say("the link waits for macOS to name NullEthernet's interface (state %d, %llu ms so far)\n",
			    native_null_ethernet_state, now - net_asked_ms);
		}
	}
	if (net_up && now - net_said_ms >= (now - net_up_ms < 60000 ? 10000u : 30000u)) {
		net_said_ms = now;
		if (!hakios_icequiet(ICEQUIET_STATS)) {
			net_status("en0");
		}
		net_lqm_sync();             /* KERNWA #3: converge a refused/stale 100 on this cadence */
	}
	if (!net_up && !net_pending && now - net_said_ms >= 10000u) {
		net_said_ms = now;
		net_lqm_sync();             /* KERNWA #3: down converges to -2 (a stuck 100 or -1) */
	}
	if (net_up && net_rx_acc == 0) {
		net_rx_acc_decide();            /* BUNDLE-687 icewifi_rx2 bit 0 */
	}
}

/* once per pass of the driver's loop (hakios_iceland_ath12k.c), outside nw_wifi_step() */
void
hakios_iceland_net_poll(void)
{
	if (hakios_iceland_net_mode() == 1) {
		if (net_rxbatch) {
			native_null_ethernet_rxbatch(net_rxbatch);      /* R5 B3: set again each pass (the carrier may start after this module's init) */
			native_null_ethernet_flush();   /* HM-16: end of the pass: what nw_wifi_step() received goes up now */
			{       /* INST17R5C: one counter line every 10 s while frames move */
				static uint64_t last_ms, last_frames;
				uint64_t fr = 0, fl = 0;
				uint32_t mh = 0;

				native_null_ethernet_rxstats(&fr, &fl, &mh);
				if (fr != last_frames && net_ms() - last_ms >= 10000) {
					last_ms = net_ms();
					last_frames = fr;
					say("icewifi_rxbatch: %llu frames queued, %llu flushes (%llu frames per flush), max held %u\n", fr, fl,
					    fl ? fr / fl : 0, mh);
				}
			}
		}
		net_step();
		if (net_txq_on && net_txq_n != 0) {
			net_txq_drain();
		}
	}
}

/* before nw_wifi_stop(): the link down, and what passed said once more */
void
hakios_iceland_net_stop(void)
{
	if (hakios_iceland_net_mode() != 1) {
		return;
	}
	net_want = 0;
	if (net_up) {
		net_down("the run's end");
	} else {
		net_pending = false;
		net_status("at the run's end (the link never went up)");
	}
	/* WIFI1: a send that passed the link check before it went down finishes here, before nw_wifi_stop() (en0's output
	 * re-checks the link under the lock) */
	lck_mtx_lock(&net_tx_lock);
	lck_mtx_unlock(&net_tx_lock);
}

/* icewifi_net=2: the played network instead of the station, on a thread of its own */
static void
st_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint8_t *frame = st_rx_frame;
	uint32_t waited = 0;

	while (native_null_ethernet_state != 1 || native_null_ethernet_name(net_name, sizeof(net_name)) != 0) {
		if (native_null_ethernet_state < 0 || native_null_ethernet_state == 2 || waited >= 600) {
			say("self-test: no interface from NullEthernet (state %d) after %u s: nothing is done\n", native_null_ethernet_state,
			    waited);
			return;
		}
		delay_for_interval(1000, NSEC_PER_MSEC);
		waited++;
	}
	say("self-test (icewifi_net=2): no radio; a DHCP server and a gateway at x.x.x.1 (192.0.2.0/24) are played behind %s; its "
	    "link goes up in 10 s\n", net_name);
	delay_for_interval(10000, NSEC_PER_MSEC);
	net_want = 1;
	for (;;) {
		uint16_t len = 0;

		net_step();
		lck_mtx_lock(&net_tx_lock);
		if (stq.tail != stq.head) {
			len = stq.len[stq.tail % ST_Q];
			memcpy(frame, stq.frame[stq.tail % ST_Q], len);
			stq.tail++;
		}
		lck_mtx_unlock(&net_tx_lock);
		if (len != 0) {
			net_input(frame, len);
		} else {
			delay_for_interval(10, NSEC_PER_MSEC);
		}
	}
}

/* from hakios_iceland_ath12k_init() (redwood_input_init, before launchd) */
void
hakios_iceland_net_init(void)
{
	thread_t thread;
	uint32_t mode = hakios_iceland_net_mode();

	if (mode == 0) {
		return;
	}
	hakios_iceland_wifimenu_init();         /* icewifi_menu (default 1): en0 as Wi-Fi for macOS's own menu */
	(void)hakios_iceland_net_csum();        /* icewifi_csum: the word read and said once */
	net_tx_frame = kalloc_data(NET_FRAME_MAX, Z_WAITOK | Z_ZERO);
	if (mode == 1) {
		/*
		 * R5 B3 (16 Dec 2026): on by default (64). Why it was off: HM-16 (14 Dec, 4bfaa022) was written opt-in; con2 (rxbatch=64) then
		 * ended "ssh No route to host" on a 5 GHz join (tx 945 frames out against 10004 in), and con3 = con2 WITHOUT rxbatch failed
		 * the same way (runs/auto/LOG.md 14 Dec 20:30 / 20:46: the 5 GHz link at -73 dBm, the unacknowledged-transmit power
		 * problem of cwifi5, not the batch); later lines dropped the word only to save line bytes and it never had a clean run on a
		 * working link. So it is exonerated, not proven: the RAM test row watches "icewifi_rxbatch=64" and the receive counters.
		 * SURV11 HM-16, boot-arg icewifi_rxbatch=<2..128> (R5: default 64, 0 = off, one inputPacket() per frame as before): the
		 * frames the driver receives in one pass are chained and handed to en0 together, at the pass's end or at N frames.
		 * Method: sheng WifiNet.cpp (UniXNU-sheng f1ef8960, BSD-2-Clause-Patent) flush_rx(): batch of up to 128 frames in
		 * one ifnet_input(), flushed when the batch is full or the receive pass ends (huanmeng 0a1655c wifi-hw-csum
		 * series). Ours: the pass boundary is hakios_iceland_net_poll() (same thread as nw_wifi_step()); per-frame
		 * counts in net_input() stay. Only matters when a pass delivers more than a few frames: a fast 5 GHz link.
		 */
		/*
		 * INST17R5C (16 Dec 2026): default 0 again (R5 B3 had made it 64): the chained path is REMOVED. cwifi7 (rxbatch=64, chains)
		 * gave 1.7-2.2 Mbit/s down, 17 % ping loss, Oerrs 288 against cwifi8a (rxbatch=0) 19-21 down, 39-41 up, 0 % loss. The family says
		 * a chain to inputPacket() is unsupported. Now icewifi_rxbatch=N (2..128) queues each frame on the interface's input queue
		 * (kInputOptionQueuePacket) and flushes once per pass or at N held frames: opp Sm8750WifiEthernet.cpp netRx / netFlush
		 * (BSD-2-Clause-Patent, method). Default stays 0 until a RAM test (cwifi9) proves it.
		 */
		uint32_t b = 64;        /* INST17R5E (16 Dec 2026): default 64 on the queue+flush path (cwifi9: 20.5-20.8 Mbit/s down, 0 % loss); icewifi_rxbatch=0 = one inputPacket() per frame */

		(void)PE_parse_boot_argn("icewifi_rxbatch", &b, sizeof(b));
		if (b == 1) {
			b = 64;
		}
		if (b >= 2) {
			net_rxbatch = b > 128 ? 128 : b;
			native_null_ethernet_rxbatch(net_rxbatch);
		}
		say("icewifi_rxbatch=%u: %s\n", b, net_rxbatch ? "queue+flush per pass (each frame its own packet on the input queue, one flush at the pass's end), cap N" :
		    "as before: one inputPacket() per frame");
	}
	if (mode == 1 && net_txq_gate()) {
		net_txq = kalloc_data(NET_TXQ_MAX * sizeof(mbuf_t), Z_WAITOK | Z_ZERO);
		if (net_txq == NULL) {
			net_txq_on = 0;         /* the ring is a nicety, not a requirement */
			say("icewifi_txq: no memory for the ring: the output path is as before\n");
		}
	}
	if (mode == 2) {
		stq.frame = kalloc_data(ST_Q * ST_FRAME, Z_WAITOK | Z_ZERO);
		st_rx_frame = kalloc_data(ST_FRAME, Z_WAITOK | Z_ZERO);
	}
	if (net_tx_frame == NULL || (mode == 2 && (stq.frame == NULL || st_rx_frame == NULL))) {
		/* never given back: a few KB for the life of the system, as the interface itself */
		say("icewifi_net=%u: no memory for the frame buffers: en0 carries nothing (its link stays down)\n", mode);
		net_mode = 0;
		return;
	}
	say("icewifi_net=%u: %s\n", mode, mode == 1 ?
	    "NullEthernet's built-in interface carries the Wi-Fi station's frames; its link is down until a network is joined" :
	    "the self-test: NullEthernet's built-in interface on a played network, no radio");
	if (net_lan) {
		say("icewifi_net_lan=1: frames for hosts outside the lease's subnet are held back\n");
	}
	say("icewifi_net=%u: icewifi_lqm=%u (KERNWA #3: 100 authorized / -2 down, reconciled)\n", mode, net_lqm_on() ? 1u : 0u);
	if (mode == 2 && kernel_thread_start(st_thread, NULL, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
