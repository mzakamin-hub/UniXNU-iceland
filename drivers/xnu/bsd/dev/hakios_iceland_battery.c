/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") battery, as its charger firmware tells it: the SoCCP (the charger
 * and USB-PD co-processor, started by the boot chain; Linux only attaches) runs the battery manager, reached over
 * GLINK in shared memory on the channel PMIC_RTR_SOCCP_APPS (pmic_glink). Only with boot-arg icebatt=N; without it
 * nothing here is touched. Up to icebatt=4 it only ASKS the charger (property / gauge reads): no set, no limit, no
 * notice; icebatt=5 (below) may raise the charger's limits.
 *
 * Every value is the Pad's own (q90t tree):
 *   kaanapali.dtsi   smem@81d00000 (0x200000, qcom,smem; hwlock tcsr_mutex 3 -- never taken here: nothing is allocated);
 *                    remoteproc_soccp: remoteproc@d00000 { glink-edge { mboxes = <&ipcc IPCC_MPROC_SOCCP (13)
 *                    IPCC_MPROC_SIGNAL_GLINK_QMP (0)>; qcom,remote-pid = <19>; label = "soccp" } };
 *                    ipcc: mailbox@1106000 (qcom-ipcc.c: SEND_ID 0x0c = client << 16 | signal)
 *   qcom_smem.c      the partition table at the region's end - 4 KB ("$TOC"), a partition ("$PRT") per host pair, here
 *                    0 (us) and 19; items uncached from the header up, cached from the top down
 *   qcom_glink_smem.c items 478 (descriptor, 32 bytes: our queue's tail, head; theirs tail, head), 479 (our queue,
 *                    16 KB), 480 (theirs); on attach Linux sets their tail and our head to 0, then speaks
 *   qcom_glink_native.c the commands (version 1, feature intent-reuse), open / open-ack, intents, data, done
 *   pmic_glink.c     "PMIC_RTR_SOCCP_APPS" (no PDR on this edge)
 *   qcom_battmgr.c   header owner 32778 (battmgr), type 1 (request / response); the OPLUS variant's gauge read
 *                    (opcode 0x10000, size 512) answered with 128 words: [0] temperature 0.1 C, [1] current mA
 *                    (Linux reports -value), [2] voltage mV, [3] state of charge 0.01 %, [5] cycles, [6] full charge
 *                    mAh, [8] health %; property gets 0x30 (battery) / 0x32 (USB) with battery 0, property, 0 ->
 *                    property, value, result. Design capacity 13380 mAh (the DT's battery node).
 * The method (shared-memory items, the GLINK queues, polled, no interrupt) follows HakiOS's redwood_adsp.c / redwood_wifi.c.
 *
 *   icebatt=1  read only: the SMEM partition with processor 19, its items, GLINK's descriptor and queue sizes
 *   icebatt=2  ... and what waits in the SoCCP's queue (the first message headers), still not consumed
 *   icebatt=3  ... and GLINK spoken: their tail / our head reset as Linux does, version, the channel opened (answering
 *              theirs, or opening ours after 3 s), our intents; channel list and states logged
 *   icebatt=4  ... and the battery asked every icebatt_s seconds (default 30): the gauge, the battery status, USB
 *              online; reported to the kernel's battery state (redwood_battery_report() -> iOS's power source)
 *
 * w4-battery (16 Nov), still reads only with icebatt=4:
 *   - the gauge is also read every 5 s between the rounds (stock's gauge period, oplus,topic-update-interval 5000 ms),
 *     and a round gives the mean, lowest and highest current of its samples: one 1 Hz reading every 30 s said little
 *     (-1.0 .. -3.1 A within one run, runs/w3-power-wake/20261115-215228);
 *   - a second line per round, "icebatt: power N: ...": what the USB port gives (voltage, current, the input limit in
 *     force, the source's maximum, the type and the adapter type: USB property gets 1, 3, 5, 4, 6, 7) and what the
 *     charger is allowed (battery property gets 10, the charge current limit, and 3, the charge type); from them the
 *     power in, the power into or out of the battery, and their difference: what the tablet takes;
 *   - the status handed to the power source follows the mean current, as the owner's Linux driver does (charger in and
 *     100 % -> full; mean above +20 mA -> charging; below -20 mA -> discharging; else not charging): the firmware's
 *     status says "charging" whenever a cable is in, also at -3 A.
 *   icebatt_load=S  S seconds after the first round, once: the mean current over 15 s, the same with the backlight
 *              off (hakios_iceland_backlight_power(0), the display sleep's own call), the same with it on again:
 *              "icebatt: load: ..." names what the backlight takes. Only with icebl>=2 and a lit backlight. The one
 *              write is the backlight's level (i2c14 / i2c15, the kind icebl=2 and the display sleep make).
 *   icebatt=5  ... and the charger's limits RAISED where the source gives more than the firmware took; never lowered
 *              (the rule and its facts: hakios_iceland_charger_plan.h; the first icebatt=5 set every limit from a
 *              table as Linux does, and on stage A's port that would have taken the input from the firmware's
 *              2000 mA down to 500 mA). On a computer's port, a plain charger, an unknown or "BrickID" source:
 *              NO WRITE, one line says why. On a Type-C or PD source, requests to the charger firmware over the
 *              channel that is already open (no register, no bus): for PD at 5 V with the battery under 4.5 V the
 *              9 V request (0x300 / 71 = 9000; never 12 V), taken back (= 5000) if it does not hold; the input
 *              current limit up in stock's steps (0x300 / 5) to what the source gives, at most 2000 mA. Every 5 s:
 *              USB online and the adapter type again (a new attach or a changed type is looked at again, at most 5
 *              changes an attach), and this driver's own guard: outside 12 .. 45 C no raise, and its own raises
 *              taken back; no charging below -10 C, from 53 C, above 4508 mV at the battery or 11 V at the port
 *              (0x300 / 70 = 0), on again inside. Nothing is put back at the run's end: the firmware starts every
 *              attach with its defaults.
 *   icebatt=6  (w6-charge) ... and charging turned ON, which nobody did under macOS: stock's hardware init and the
 *              owner's Linux set OPLUS 70 = 1 at every boot / attach, and every icebatt=4 run showed the battery flat
 *              at -3 .. -8 mA with charge type 1 (none) while the port had room. At every attach, the charge enable
 *              is read as found (0x301 / 70), then set (0x300 / 70 = 1) and read back, but only inside the owner's
 *              stage B guard (hakios_iceland_charger_plan.h icechg_enable_want(): 12 .. 45 C, battery <= 4508 mV,
 *              VBUS <= 11 V, on a fresh gauge reading). The guard then runs every 5 s, and one reading out of range
 *              or not answered sets 70 = 0. The charge current limit is LOWERED to stock's row for the type
 *              (0x31 / 10: SDP 600, CDP 1600, PD 3300, else 2200 mA) where the firmware's is above it, then read
 *              back. icebatt=5's 9 V and its raise-only input limit stay as they are; its wider -10 / 53 C stop
 *              guard gives way to this one.
 * Lines go to the kernel log, prefixed "icebatt:".
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>
#include <sys/reboot.h>
#include <sys/systm.h>

#include "hakios_iceland_charger_plan.h"

#define say(...) printf("icebatt: " __VA_ARGS__)
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)
#define LESSER(a, b) ((a) < (b) ? (a) : (b))

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

void hakios_iceland_battery_init(void);

static inline uint32_t
rd(vm_offset_t a)
{
	return *(volatile uint32_t *)a;
}

static inline void
wr(vm_offset_t a, uint32_t v)
{
	*(volatile uint32_t *)a = v;
}

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

/* ---- shared memory ------------------------------------------------------------------------------------------- */

#define SMEM_PHYS               0x81d00000UL
#define SMEM_SIZE               0x00200000u
#define HOST_APPS               0
#define HOST_SOCCP              19
#define SMEM_CANARY             0xa5a5
#define ITEM_GLINK_DESCRIPTOR   478
#define ITEM_GLINK_OUR_QUEUE    479
#define ITEM_GLINK_THEIR_QUEUE  480

static vm_offset_t smem;

/*
 * SMEM is the SoC's own memory, never pages the kernel manages. On the Pad it lies outside DarwinBoot's window and
 * outside the adopted runs. On QEMU's A3 route (DarwinBoot's window 0x53804000 + 3 GiB) 0x81d00000 is plain RAM:
 * ml_io_map would leave a permanent kernel mapping (Device-GRE, attr 7) on pages the VM hands out, and
 * pmap_assert_free panics when one of them is recycled (runs/s8 182651 and 184004, at fsck's start).
 */
extern boolean_t pmap_valid_page(ppnum_t pn);

static bool
kernel_memory(uint64_t pa, uint64_t size)
{
	for (uint64_t page = trunc_page_64(pa); page < pa + size; page += PAGE_SIZE) {
		if (pmap_valid_page((ppnum_t)atop_64(page))) {
			return true;
		}
	}
	return false;
}

struct toc_entry {
	uint32_t offset, size, flags;
	uint16_t host0, host1;
	uint32_t cacheline, reserved[7];
};
struct partition_header {
	uint8_t magic[4];
	uint16_t host0, host1;
	uint32_t size, free_uncached, free_cached, reserved[3];
};
struct item_header {
	uint16_t canary, item;
	uint32_t size;
	uint16_t padding_data, padding_header;
	uint32_t reserved;
};

static void
peek(uint32_t offset, void *to, uint32_t size)
{
	for (uint32_t i = 0; i < size; i++) {
		((uint8_t *)to)[i] = offset + i < SMEM_SIZE ? *(volatile uint8_t *)(smem + offset + i) : 0;
	}
}

static uint32_t
word(uint32_t offset)
{
	return rd(smem + offset);
}

static void
poke(uint32_t offset, uint32_t value)
{
	wr(smem + offset, value);
	__asm__ volatile ("dsb sy" ::: "memory");
}

static uint32_t part_offset, part_size, part_cacheline;

static bool
find_partition(void)
{
	uint8_t magic[4];
	uint32_t version, count;

	peek(SMEM_SIZE - 0x1000, magic, 4);
	version = word(SMEM_SIZE - 0x1000 + 4);
	count = word(SMEM_SIZE - 0x1000 + 8);
	if (memcmp(magic, "$TOC", 4) != 0 || version != 1 || count > 64) {
		say("no partition table (magic %02x%02x%02x%02x, version %u, %u entries)\n", magic[0], magic[1], magic[2], magic[3],
		    version, count);
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		struct toc_entry e;
		struct partition_header h;

		peek(SMEM_SIZE - 0x1000 + 32 + i * (uint32_t)sizeof(e), &e, sizeof(e));
		if (e.offset == 0 || e.size == 0) {
			continue;
		}
		if (!((e.host0 == HOST_APPS && e.host1 == HOST_SOCCP) || (e.host0 == HOST_SOCCP && e.host1 == HOST_APPS))) {
			continue;
		}
		peek(e.offset, &h, sizeof(h));
		if ((uint64_t)e.offset + e.size > SMEM_SIZE - 0x1000 || memcmp(h.magic, "$PRT", 4) != 0 || h.size != e.size) {
			say("partition entry %u for 0/19 at %#x is not a partition\n", i, e.offset);
			return false;
		}
		part_offset = e.offset;
		part_size = e.size;
		part_cacheline = e.cacheline;
		say("partition 0/19: entry %u of %u, at %#lx, %#x bytes, cacheline %#x; free uncached %#x cached %#x\n", i, count,
		    SMEM_PHYS + e.offset, e.size, e.cacheline, h.free_uncached, h.free_cached);
		return true;
	}
	say("no partition for us (0) and the SoCCP (19) among %u\n", count);
	return false;
}

/* an item of the 0/19 partition: where, and its size; 0 if not there. With `list`, every item said. */
static uint32_t
find_item(uint32_t want, uint32_t *size, bool list)
{
	struct partition_header h;
	struct item_header e;
	uint32_t at, found = 0;
	char line[200];
	int n = 0;

	peek(part_offset, &h, sizeof(h));
	if (h.free_uncached > h.size || h.free_cached > h.size) {
		return 0;
	}
	line[0] = 0;
	for (at = sizeof(h); at + sizeof(e) <= h.free_uncached;) {
		peek(part_offset + at, &e, sizeof(e));
		if (e.canary != SMEM_CANARY || e.size > h.size) {
			break;
		}
		if (list && n < (int)sizeof(line) - 20) {
			n += snprintf(line + n, sizeof(line) - (size_t)n, " %u(%u)", e.item, e.size - e.padding_data);
		}
		if (e.item == want && found == 0) {
			found = part_offset + at + (uint32_t)sizeof(e) + e.padding_header;
			*size = e.size - e.padding_data;
		}
		at += (uint32_t)sizeof(e) + e.padding_header + e.size;
	}
	if (part_cacheline != 0 && !(part_cacheline & (part_cacheline - 1))) {
		uint32_t back = ((uint32_t)sizeof(e) + part_cacheline - 1) & ~(part_cacheline - 1);

		for (at = h.size - back; at > h.free_cached && at < h.size;) {
			peek(part_offset + at, &e, sizeof(e));
			if (e.canary != SMEM_CANARY || e.size > at) {
				break;
			}
			if (list && n < (int)sizeof(line) - 20) {
				n += snprintf(line + n, sizeof(line) - (size_t)n, " %u(%u)c", e.item, e.size - e.padding_data);
			}
			if (e.item == want && found == 0) {
				found = part_offset + at - e.size;
				*size = e.size - e.padding_data;
			}
			if (e.size + back > at) {
				break;
			}
			at -= e.size + back;
		}
	}
	if (list) {
		say("items (bytes):%s\n", line);
	}
	return found;
}

/* ---- the doorbell ------------------------------------------------------------------------------------------------ */

#define IPCC_PHYS               0x01106000UL
#define IPCC_SEND_ID            0x0c
#define IPCC_CLIENT_SOCCP       13
#define IPCC_SIGNAL_GLINK       0

static vm_offset_t ipcc;

static void
ring(void)
{
	wr(ipcc + IPCC_SEND_ID, IPCC_CLIENT_SOCCP << 16 | IPCC_SIGNAL_GLINK);
}

/* ---- GLINK ------------------------------------------------------------------------------------------------------- */

#define D_OUR_TAIL              0
#define D_OUR_HEAD              4
#define D_THEIR_TAIL            8
#define D_THEIR_HEAD            12
#define RESERVE                 16

enum {
	G_VERSION = 0, G_VERSION_ACK = 1, G_OPEN = 2, G_CLOSE = 3, G_OPEN_ACK = 4, G_INTENT = 5, G_DONE = 6,
	G_INTENT_REQUEST = 7, G_INTENT_REQUEST_ACK = 8, G_DATA = 9, G_CLOSE_ACK = 11, G_DATA_MORE = 12, G_READ_NOTIFY = 13,
	G_DONE_REUSE = 14, G_SIGNALS = 15,
};
#define FEATURE_INTENT_REUSE    1u
#define CHANNEL_NAME            "PMIC_RTR_SOCCP_APPS"
#define OUR_CHANNEL             1
#define INTENTS                 6
#define INTENT_SIZE             0x400

struct gmsg {
	uint16_t command, param1;
	uint32_t param2;
};

static uint32_t desc, ours, ours_size, theirs, theirs_size;
static uint32_t features = FEATURE_INTENT_REUSE, said, heard, trace = 40;
static bool agreed, broken, asked, acked, open;
static uint32_t their_channel;
static struct {
	uint32_t id, size;
	bool there, in_use;
} their_intents[32];
static uint8_t our_buf[INTENTS][INTENT_SIZE];
static uint32_t our_fill[INTENTS];
static bool offered;
static char others[4][33];

/* the answer the battery thread waits for */
static uint8_t answer[INTENT_SIZE];
static uint32_t answer_length, answers;

static const char *
gname(unsigned c)
{
	static const char *const n[] = { "version", "version-ack", "open", "close", "open-ack", "intent", "done",
		                         "intent-req", "intent-req-ack", "data", "10", "close-ack", "data-more", "read-notify",
		                         "done-reuse", "signals" };

	return c < 16 ? n[c] : "?";
}

static uint32_t
waiting(void)
{
	uint32_t head = word(desc + D_THEIR_HEAD), tail = word(desc + D_THEIR_TAIL);

	if (head >= theirs_size || tail >= theirs_size) {
		return 0;
	}
	return head >= tail ? head - tail : theirs_size - tail + head;
}

static void
gpeek(void *to, uint32_t offset, uint32_t count)
{
	uint32_t at = (word(desc + D_THEIR_TAIL) + offset) % theirs_size;

	for (uint32_t i = 0; i < count; i++) {
		((uint8_t *)to)[i] = *(volatile uint8_t *)(smem + theirs + (at + i) % theirs_size);
	}
}

static void
gadvance(uint32_t count)
{
	poke(desc + D_THEIR_TAIL, (word(desc + D_THEIR_TAIL) + count) % theirs_size);
}

static uint32_t
room(void)
{
	uint32_t head = word(desc + D_OUR_HEAD), tail = word(desc + D_OUR_TAIL), r;

	if (head >= ours_size || tail >= ours_size) {
		return 0;
	}
	r = tail <= head ? ours_size - head + tail : tail - head;
	return r < RESERVE ? 0 : r - RESERVE;
}

static bool
gput(const void *a, uint32_t al, const void *b, uint32_t bl)
{
	uint32_t head = word(desc + D_OUR_HEAD), len = al + bl, padded = (len + 7) & ~7u;

	if (room() < padded) {
		return false;
	}
	for (uint32_t i = 0; i < padded; i++) {
		uint8_t v = i < al ? ((const uint8_t *)a)[i] : i < len ? ((const uint8_t *)b)[i - al] : 0;

		*(volatile uint8_t *)(smem + ours + (head + i) % ours_size) = v;
	}
	__asm__ volatile ("dsb sy" ::: "memory");
	poke(desc + D_OUR_HEAD, (head + padded) % ours_size);
	ring();
	said++;
	return true;
}

static void
gsay(unsigned command, uint32_t p1, uint32_t p2, const void *more, uint32_t more_len)
{
	struct gmsg m = { (uint16_t)command, (uint16_t)p1, p2 };
	bool sent = gput(&m, sizeof(m), more, more_len);

	if (trace > 0 || !sent) {
		trace -= trace > 0;
		say("> %s %u %#x%s\n", gname(command), p1, p2, sent ? "" : ": NO ROOM, not sent");
	}
}

static void
send_open(void)
{
	char name[40];
	uint32_t len = (uint32_t)strlen(CHANNEL_NAME) + 1;

	bzero(name, sizeof(name));
	strlcpy(name, CHANNEL_NAME, sizeof(name));
	gsay(G_OPEN, OUR_CHANNEL, len, name, (len + 7) & ~7u);
	asked = true;
}

/* ---- icetypec=1 (w7-usb, 18 Nov): stage H0 of survey/USB-C-HOST-OTG-DP-2026-11-17.md ----
 * Linux's pmic_glink multiplexes every client on this one GLINK channel: each message's 8-byte header (the
 * reassembled intent's first bytes) carries the owner — 32778 = the battery manager, 32779 = UCSI (the Type-C
 * connector state machine), 32780 = the altmode/PAN side. The SoCCP sends the other owners' messages whenever
 * it decides to (a plug, a role switch, a partner's altmodes); until now they were reassembled, swallowed by
 * the request loop and forgotten. With this: another owner's completed message is counted, and with the gate
 * decoded — type, length, and the first payload bytes, one line per message class (rate-limited). Nothing is
 * answered, nothing is written, the battery manager's own answers never pass through here: stage H0 observes
 * only. The counts are said at the run's end. */
static bool typec_read;
static int typec_on;
static uint32_t typec_msgs, typec_ucsi, typec_pan, typec_other, typec_said;
static uint32_t typec_rd_len;           /* gains1 (U2): the length of the last UCSI read-buffer answer (0 none) */
static uint32_t usbh_bits;              /* lane E: iceusbh= (0: none of it; below icebatt_thread) */
static bool usbh_apple, usbh_own_said;  /* USBH-B: iceusbh 0x80 + 0x04 (macOS's host stack); the guard's last answer */
static bool usbh_own_bus(void);
static bool usbh_pd_contract(void);     /* S16 K6 DK-04 */
static bool usbh_queue(const uint8_t *p, uint32_t n, uint32_t owner, uint32_t type, uint32_t opcode);
static void usbh_service(void);
/* INST17R6 S19-36 (iceucsi_ppmwait): UCSI's start (PPM_RESET) waits for the first battmgr refresh */
static bool usbh_ppm_pending, usbh_batt_refreshed;
static uint64_t usbh_ppm_at;
/* DP4 (30 Nov 2026, bsd/dev/hakios_iceland_dp.c): icedp 0x01 sets the flag (0 without icedp: nothing changes here) */
extern volatile uint32_t hakios_iceland_dp_pan_on;
extern void hakios_iceland_dp_pan(const uint8_t *p, uint32_t n);
/* DOCK1 (8 Dec 2026): 1 while the last PAN said DisplayPort on the plug; read by hakios_iceland_usbcon.c ss_up */
extern volatile uint32_t hakios_iceland_usbh_pan_dp;
volatile uint32_t hakios_iceland_usbh_pan_dp;

static bool
typec_gate(void)
{
	if (!typec_read) {
		typec_read = true;
		(void)PE_parse_boot_argn("icetypec", &typec_on, sizeof(typec_on));
		if (typec_on == 1) {
			say("icetypec=1: the Type-C owners' traffic (UCSI 32779, altmode 32780) is decoded; nothing is answered\n");
		} else if (typec_on >= 2) {
			say("icetypec=%d: the Type-C owners' traffic is decoded, and UCSI and the altmode side are ASKED once the "
			    "channel is open (UCSI read, PPM_RESET, SET_NOTIFICATION_ENABLE, GET_CONNECTOR_STATUS 1; PAN enable)\n",
			    typec_on);
		}
	}
	return typec_on;
}

/*
 * gains1: the message header is Linux's struct pmic_glink_hdr -- __le32 owner, __le32 type, __le32 opcode (12 bytes,
 * include/linux/soc/qcom/pmic_glink.h; the battery code's own requests and its answer checks use the same layout:
 * q[] = { OWNER_BATTMGR, TYPE_REQUEST, opcode, ... }, the opcode at +8). The w7-usb observer read the owner at +4 (the
 * TYPE word) and so took EVERY battery-manager answer (owner 32778 = 0x800a, type 1) for "an owner this does not know
 * (1): type 10" and swallowed it before the battery code saw it: the "35 rounds, zero answers" since 18 Nov (the
 * w7-usb-1 and diag captures carry exactly that line). Now the owner is read at +0; a message shorter than the header
 * goes to the battery code as before.
 */
static bool
typec_seen(const uint8_t *p, uint32_t n)
{
	uint32_t owner, type, opcode;

	if (n < 12) {
		return false;
	}
	memcpy(&owner, p, 4);
	memcpy(&type, p + 4, 4);
	memcpy(&opcode, p + 8, 4);
	if (owner == 32780u && hakios_iceland_dp_pan_on) {
		hakios_iceland_dp_pan(p, n);    /* DP4 (icedp 0x01, hakios_iceland_dp.c): a copy for its thread; nothing else */
	}
	if (owner == 32778u) {
		return usbh_bits != 0 && usbh_queue(p, n, owner, type, opcode);        /* lane E VBUS: its notifications */
	}
	typec_msgs++;
	if (usbh_bits != 0 && (owner == 32779u || owner == 32780u) && usbh_queue(p, n, owner, type, opcode) &&
	    typec_on == 0) {
		if (owner == 32779u) {
			typec_ucsi++;
		} else {
			typec_pan++;
		}
		return true;                    /* lane E's (iceusbh TC / DP): acted on by usbh_service() */
	}
	if (owner == 32779u) {
		typec_ucsi++;
		if (opcode == 0x11) {
			typec_rd_len = n;       /* a read-buffer answer: its size says the UCSI version's buffer (v1 / v2) */
		}
	} else if (owner == 32780u) {
		typec_pan++;
	} else {
		typec_other++;
		if (typec_other <= 3) {
			say("icetypec: an owner this does not know (%u): type %u opcode %#x, %u bytes (counted, left alone)\n",
			    owner, type, opcode, n);
		}
		return true;                    /* observed, skipped, not the battery's answer */
	}
	if (typec_gate() && typec_said < (typec_on >= 2 ? 80u : 40u)) {
		char hex[3 * 16 + 1];
		uint32_t j = 0, first = n - 12 < 16 ? n - 12 : 16;

		typec_said++;
		for (uint32_t i = 0; i < first; i++) {
			j += (uint32_t)snprintf(hex + j, sizeof(hex) - j, "%s%02x", i ? " " : "", p[12 + i]);
		}
		say("icetypec: < %s type %u opcode %#x%s, %u bytes: %s%s\n", owner == 32779u ? "UCSI" : "PAN", type, opcode,
		    owner == 32779u ? (opcode == 0x11 ? " (read buffer)" : opcode == 0x12 ? " (write answer)" :
		    opcode == 0x13 ? " (notify)" : "") : (opcode == 0x15 ? " (command answer)" : opcode == 0x16 ? " (notify)" : ""),
		    n, first ? hex : "(no payload)", n - 12 > first ? " ..." : "");
		if (owner == 32779u && opcode == 0x11 && n >= 12 + 8) {
			uint16_t version;
			uint32_t cci;

			memcpy(&version, p + 12, 2);
			memcpy(&cci, p + 16, 4);
			say("icetypec: UCSI version %x.%x, CCI %#x (connector %u, length %u%s%s%s%s%s)\n", version >> 8,
			    (version >> 4) & 0xf, cci, (cci >> 1) & 0x7f, (cci >> 8) & 0xff, cci & (1u << 31) ? ", command complete" : "",
			    cci & (1u << 30) ? ", ERROR" : "", cci & (1u << 27) ? ", reset complete" : "", cci & (1u << 28) ? ", busy" : "",
			    cci & (1u << 25) ? ", not supported" : "");
		}
	}
	return true;
}

/*
 * BUNDLE-687, iceglink_ireq=1 (default; iceglink_ireq=0 on a line = the old way): when none of the SoCCP's intents is free
 * and big enough for a send, ask it for one (RX_INTENT_REQ, command 7: our channel id, the size), as Linux's qcom_glink
 * (qcom_glink_request_intent) and sheng's QcomGlink.c (qcom_glink_send: one request per channel while c->intent_asked;
 * cleared by the next RX_INTENT from the remote or by a refusing RX_INTENT_REQ_ACK; BSD-2-Clause-Patent, also piano
 * PianoPower/QcomGlink.c:601) do. Written fresh. Sheng's way: one outstanding request at a time; the new intent arrives as
 * an ordinary RX_INTENT (handled by pump()) and the sender's existing wait picks it up. The wait is the caller's own
 * budget (request(): its ms, glink_send(): 1 s) -- nothing waits longer than before; a request with no answer in 2 s is
 * forgotten so a later send may ask again (Linux waits 10 s, then -ETIMEDOUT). Lines "iceglink: ...".
 */
static int ireq_on = -1;
static bool ireq_asked;
static uint64_t ireq_when;
static uint32_t ireq_tx, ireq_granted, ireq_refused, ireq_intents, ireq_lost, ireq_size;

static bool
ireq_enabled(void)
{
	if (ireq_on < 0) {
		uint32_t v = 1;

		(void)PE_parse_boot_argn("iceglink_ireq", &v, sizeof(v));
		ireq_on = v != 0;
		say("iceglink: iceglink_ireq=%u: %s\n", v, v ? "a send with no free intent of the SoCCP's big enough asks for "
		    "one (RX_INTENT_REQ)" : "no intent requests (the old way)");
	}
	return ireq_on != 0;
}

static void
intent_ask(uint32_t length)
{
	struct gmsg m = { G_INTENT_REQUEST, OUR_CHANNEL, length };
	uint64_t now = mach_absolute_time(), ns = 0;

	if (!ireq_enabled() || !open || broken) {
		return;
	}
	if (ireq_asked) {
		absolutetime_to_nanoseconds(now - ireq_when, &ns);
		if (ns < 2000000000ull) {
			return;                 /* one outstanding request (sheng: c->intent_asked) */
		}
		ireq_asked = false;             /* no answer in 2 s: forgotten, may ask again */
		ireq_lost++;
		say("iceglink: the intent request for %u bytes had no answer in 2 s (%u so far)\n", ireq_size, ireq_lost);
	}
	if (!gput(&m, sizeof(m), NULL, 0)) {
		return;                         /* no room in our queue: the next try asks */
	}
	ireq_asked = true;
	ireq_when = now;
	ireq_size = length;
	ireq_tx++;
	if (ireq_tx <= 8 || ireq_tx % 50 == 0) {
		say("iceglink: > intent request %u for %u bytes (no free intent of the SoCCP's that big; granted %u, refused %u, "
		    "intents after a request %u)\n", ireq_tx, length, ireq_granted, ireq_refused, ireq_intents);
	}
}

static void
offer_intents(void)
{
	for (uint32_t i = 0; i < INTENTS; i++) {
		uint32_t w[2] = { INTENT_SIZE, i + 1 };

		our_fill[i] = 0;
		gsay(G_INTENT, OUR_CHANNEL, 1, w, sizeof(w));
	}
	offered = true;
}

/* what the SoCCP has queued, acted on (qcom_glink_native_rx) */
static void
pump(void)
{
	while (!broken) {
		struct gmsg m;
		uint32_t w[2] = { 0, 0 }, avail = waiting(), len = sizeof(m);
		char name[33];

		if (avail < sizeof(m)) {
			return;
		}
		gpeek(&m, 0, sizeof(m));
		if (m.command == G_OPEN) {
			len += m.param2;
		} else if (m.command == G_INTENT) {
			len += 8 * m.param2;
		} else if (m.command == G_DATA || m.command == G_DATA_MORE) {
			if (avail < 16) {
				return;
			}
			gpeek(w, 8, 8);
			len = 16 + w[0];
		}
		len = (len + 7) & ~7u;
		if (len > theirs_size - 8) {
			say("a message of %u bytes (%s %u %#x): not believed; nothing more is read\n", len, gname(m.command),
			    m.param1, m.param2);
			broken = true;
			return;
		}
		if (avail < len) {
			return;
		}
		heard++;
		if (trace > 0 && m.command != G_DATA && m.command != G_INTENT) {
			trace--;
			say("< %s %u %#x\n", gname(m.command), m.param1, m.param2);
		}
		switch (m.command) {
		case G_VERSION:
			gadvance(len);
			if (m.param1 == 1) {
				features &= m.param2;
			}
			gsay(G_VERSION_ACK, 1, features, NULL, 0);
			break;
		case G_VERSION_ACK:
			gadvance(len);
			if (m.param1 == 1 && m.param2 == features) {
				agreed = true;
			} else if (m.param1 != 0) {
				features &= m.param2;
				gsay(G_VERSION, 1, features, NULL, 0);
			}
			break;
		case G_OPEN:
			bzero(name, sizeof(name));
			gpeek(name, sizeof(m), m.param2 < sizeof(name) - 1 ? m.param2 : sizeof(name) - 1);
			gadvance(len);
			if (strcmp(name, CHANNEL_NAME) != 0) {
				say("the SoCCP opens \"%s\" (its %u): not ours, left unanswered\n", name, m.param1);
				for (unsigned i = 0; i < 4; i++) {
					if (others[i][0] == 0) {
						strlcpy(others[i], name, sizeof(others[i]));
						break;
					}
				}
				break;
			}
			say("the SoCCP opens \"%s\" as its channel %u: acknowledged\n", name, m.param1);
			their_channel = m.param1;
			gsay(G_OPEN_ACK, their_channel, 0, NULL, 0);
			if (!asked) {
				send_open();
			}
			break;
		case G_OPEN_ACK:
			gadvance(len);
			if (m.param1 == OUR_CHANNEL) {
				acked = true;
			}
			break;
		case G_INTENT:
			for (uint32_t i = 0; m.param1 == their_channel && i < m.param2; i++) {
				uint32_t iw[2];

				gpeek(iw, 8 + 8 * i, 8);
				unsigned n = 0;

				for (; n < 32; n++) {
					if (!their_intents[n].there || their_intents[n].id == iw[1]) {
						break;
					}
				}
				if (n == 32 && ireq_on > 0) {
					/* BUNDLE-687 (sheng's QcomGlink.c: "Full: a larger intent replaces the smallest idle one"):
					 * the table is full -- the asked-for bigger intent is not lost */
					for (unsigned k = 0; k < 32; k++) {
						if (!their_intents[k].in_use && their_intents[k].size < iw[0] &&
						    (n == 32 || their_intents[k].size < their_intents[n].size)) {
							n = k;
						}
					}
				}
				if (n < 32) {
					their_intents[n].there = true;
					their_intents[n].in_use = false;
					their_intents[n].size = iw[0];
					their_intents[n].id = iw[1];
				}
			}
			if (m.param1 == their_channel && ireq_asked) {
				ireq_asked = false;     /* sheng: an RX_INTENT clears c->intent_asked */
				ireq_intents++;
				if (ireq_intents <= 8 || ireq_intents % 50 == 0) {
					say("iceglink: < %u intent%s from the SoCCP after the request for %u bytes (%u so far)\n", m.param2,
					    m.param2 == 1 ? "" : "s", ireq_size, ireq_intents);
				}
			}
			gadvance(len);
			break;
		case G_DONE:
		case G_DONE_REUSE:
			for (unsigned n = 0; m.param1 == their_channel && n < 32; n++) {
				if (their_intents[n].there && their_intents[n].id == m.param2) {
					their_intents[n].in_use = false;
					their_intents[n].there = m.command == G_DONE_REUSE;
				}
			}
			gadvance(len);
			break;
		case G_INTENT_REQUEST:
			gadvance(len);
			/* all our intents are offered at the start; a request for more is refused */
			gsay(G_INTENT_REQUEST_ACK, OUR_CHANNEL, 0, NULL, 0);
			break;
		case G_DATA:
		case G_DATA_MORE: {
			uint32_t intent = m.param2 - 1;

			if (m.param1 != their_channel || intent >= INTENTS || w[0] > INTENT_SIZE - our_fill[intent]) {
				say("< data of %u bytes on %u for intent %u: not ours or too much, dropped\n", w[0], m.param1, m.param2);
				gadvance(len);
				break;
			}
			gpeek(our_buf[intent] + our_fill[intent], 16, w[0]);
			our_fill[intent] += w[0];
			gadvance(len);
			if (w[1] == 0) {
				if (typec_seen(our_buf[intent], our_fill[intent])) {
					/* the message is another owner's (UCSI / altmode): observed, not the battery manager's answer */
					our_fill[intent] = 0;
					gsay(G_DONE_REUSE, OUR_CHANNEL, m.param2, NULL, 0);
					break;
				}
				memcpy(answer, our_buf[intent], our_fill[intent]);
				answer_length = our_fill[intent];
				answers++;
				our_fill[intent] = 0;
				gsay(G_DONE_REUSE, OUR_CHANNEL, m.param2, NULL, 0);
			}
			break;
		}
		case G_READ_NOTIFY:
			gadvance(len);
			ring();
			break;
		case G_CLOSE:
			gadvance(len);
			gsay(G_CLOSE_ACK, m.param1, 0, NULL, 0);
			if (m.param1 == their_channel) {
				say("THE SoCCP CLOSES \"%s\"\n", CHANNEL_NAME);
				their_channel = 0;
				open = false;
				ireq_asked = false;
			}
			break;
		case G_INTENT_REQUEST_ACK:
			gadvance(len);
			/* BUNDLE-687: the answer to our RX_INTENT_REQ (param1 = their channel id, param2 = granted); a grant is
			 * followed by the intent itself (RX_INTENT), a refusal clears the request (sheng: !param2 -> intent_asked = 0) */
			if (m.param1 == their_channel && ireq_asked) {
				if (m.param2 != 0) {
					ireq_granted++;
				} else {
					ireq_refused++;
					ireq_asked = false;
				}
				if (ireq_granted + ireq_refused <= 8 || (ireq_granted + ireq_refused) % 50 == 0) {
					say("iceglink: < intent request for %u bytes %s (granted %u, refused %u)\n", ireq_size,
					    m.param2 ? "GRANTED" : "refused", ireq_granted, ireq_refused);
				}
			}
			break;
		case G_CLOSE_ACK:
		case G_SIGNALS:
			gadvance(len);
			break;
		default:
			say("a command this does not know (%u, %u, %#x): nothing more is read\n", m.command, m.param1, m.param2);
			broken = true;
			return;
		}
		if (their_channel != 0 && acked && !open) {
			open = true;
			say("\"%s\" IS OPEN both ways (ours %u, theirs %u): offering %u intents of %u bytes\n", CHANNEL_NAME,
			    OUR_CHANNEL, their_channel, INTENTS, INTENT_SIZE);
			if (!offered) {
				offer_intents();
			}
		}
	}
}

/*
 * gains1 (N7), icebatt_reask=1 (built in for the gains kit; icebatt_reask=0 on a line turns it off): Reixo0's kaanapali
 * lesson (nx809j-mainline patches 0285/0286, pmic_glink altmode and UCSI): the SoCCP firmware can hold a request that
 * arrives just after its GLINK channel opens until ANOTHER message arrives, and then answers both. Here a request with
 * no answer in its time is sent once more -- the same read-only request (a property get or the gauge read), on
 * another of the SoCCP's intents -- and the channel is watched for the same time again. The messages that come are
 * counted and said: none (the firmware is silent, re-asked or not), one, or two (the held first and the second: the
 * 0285 ordering). The Type-C owners' messages a second message might release are counted by icetypec's own counters
 * (typec_seen; the UCSI side asks nothing here, so it has nothing to re-ask). Lines "icebatt: re-ask ...".
 */
static uint32_t reask_n, reask_none, reask_one, reask_two;

static bool
reask_on(void)
{
	uint32_t v = 0;

	return PE_parse_boot_argn("icebatt_reask", &v, sizeof(v)) && v != 0;
}

static bool
request_again(const void *data, uint32_t length, uint32_t want_opcode, uint32_t ms)
{
	struct {
		struct gmsg m;
		uint32_t size, left;
	} h = { { G_DATA, OUR_CHANNEL, 0 }, length, 0 };
	int found = -1;
	uint32_t at, last, came;
	bool mine = false;

	reask_n++;
	for (unsigned n = 0; n < 32; n++) {
		if (their_intents[n].there && !their_intents[n].in_use && their_intents[n].size >= length &&
		    (found < 0 || their_intents[n].size < their_intents[found].size)) {
			found = (int)n;
		}
	}
	if (found < 0 || room() < ((length + sizeof(h) + 7) & ~7u)) {
		reask_none++;
		if (reask_n <= 20 || reask_n % 20 == 0) {
			say("re-ask %u: opcode %#x silent %u ms; no free intent of the SoCCP's for a second message (so far: none %u, "
			    "one %u, two %u)\n", reask_n, want_opcode, ms, reask_none, reask_one, reask_two);
		}
		return false;
	}
	their_intents[found].in_use = true;
	h.m.param2 = their_intents[found].id;
	at = answers;
	last = at;
	gput(&h, sizeof(h), data, length);
	for (uint32_t t = 0; t < ms && answers - at < 2; t++) {
		pump();
		if (answers != last) {
			mine = mine || (answer_length >= 12 && *(uint32_t *)(answer + 8) == want_opcode);
			last = answers;
		}
		sleep_ms(1);
	}
	came = answers - at;
	if (came == 0) {
		reask_none++;
	} else if (came == 1) {
		reask_one++;
	} else {
		reask_two++;
	}
	if (reask_n <= 20 || reask_n % 20 == 0 || came >= 2) {
		say("re-ask %u: opcode %#x silent %u ms, asked again: %u message%s after it%s (so far: none %u, one %u, two %u)\n",
		    reask_n, want_opcode, ms, came, came == 1 ? "" : "s", mine ? ", the asked opcode among them" : "",
		    reask_none, reask_one, reask_two);
	}
	return mine;
}

/* one request on the channel and its answer (pumping meanwhile); false if none within `ms` */
static bool
request(const void *data, uint32_t length, uint32_t want_opcode, uint32_t ms)
{
	struct {
		struct gmsg m;
		uint32_t size, left;
	} h = { { G_DATA, OUR_CHANNEL, 0 }, length, 0 };
	int found = -1;
	uint32_t before = answers;

	for (uint32_t t = 0; t < ms; t++) {
		pump();
		if (!open || broken) {
			return false;
		}
		found = -1;
		for (unsigned n = 0; n < 32; n++) {
			if (their_intents[n].there && !their_intents[n].in_use && their_intents[n].size >= length &&
			    (found < 0 || their_intents[n].size < their_intents[found].size)) {
				found = (int)n;
			}
		}
		if (found >= 0 && room() >= ((length + sizeof(h) + 7) & ~7u)) {
			break;
		}
		if (found < 0) {
			intent_ask(length);     /* BUNDLE-687: iceglink_ireq (inside this wait's own budget) */
		}
		found = -1;
		sleep_ms(1);
	}
	if (found < 0) {
		say("no intent of the SoCCP's for %u bytes (iceglink: asked %u, granted %u, refused %u, intents after %u)\n",
		    length, ireq_tx, ireq_granted, ireq_refused, ireq_intents);
		return false;
	}
	their_intents[found].in_use = true;
	h.m.param2 = their_intents[found].id;
	gput(&h, sizeof(h), data, length);
	for (uint32_t t = 0; t < ms; t++) {
		pump();
		if (answers != before) {
			uint32_t op = answer_length >= 12 ? *(uint32_t *)(answer + 8) : 0;

			if (op == want_opcode) {
				return true;
			}
			if (answer_length >= 12) {
				say("< a message of opcode %#x (type %u, %u bytes) while waiting for %#x\n", op, *(uint32_t *)(answer + 4),
				    answer_length, want_opcode);
			}
			before = answers;
		}
		sleep_ms(1);
	}
	/* gains1 (N7): reads only -- the battery / USB property gets (0x30, 0x32), the OPLUS get (0x301) and the OPLUS gauge
	 * read (0x10000), never a set (icebatt=5/6's 0x31 / 0x300 go out once, as before) */
	if (open && !broken && (want_opcode == 0x30 || want_opcode == 0x32 || want_opcode == 0x301 || want_opcode == 0x10000) &&
	    reask_on()) {
		return request_again(data, length, want_opcode, ms);
	}
	return false;
}

/* ---- the battery manager --------------------------------------------------------------------------------------- */

#define OWNER_BATTMGR           32778
#define TYPE_REQUEST            1
#define OP_BAT_PROPERTY_GET     0x30
#define OP_USB_PROPERTY_GET     0x32
#define OP_OPLUS_GAUGE_READ     0x10000
#define GAUGE_WORDS             128
#define BATT_STATUS             0
#define USB_ONLINE              0
#define DESIGN_UAH              13380000

static bool
get_property(uint32_t opcode, uint32_t property, uint32_t *value)
{
	uint32_t q[6] = { OWNER_BATTMGR, TYPE_REQUEST, opcode, 0, property, 0 };

	if (!request(q, sizeof(q), opcode, 1000) || answer_length != 24) {      /* (Linux: exactly property, value, result) */
		return false;
	}
	/* hdr, property, value, result */
	if (*(uint32_t *)(answer + 12) != property || *(uint32_t *)(answer + 20) != 0) {
		say("property %u of %#x: answered property %u, result %u\n", property, opcode, *(uint32_t *)(answer + 12),
		    *(uint32_t *)(answer + 20));
		return false;
	}
	*value = *(uint32_t *)(answer + 16);
	return true;
}

static bool usbh_top_wait;              /* USBH-D: inside the battery thread's own 5 s wait (not a charger step's) */
static void usbh_vbus_due(void);

/* DSP1 (bsd/dev/hakios_iceland_ipcc.c, icedsp_irq=1): the SoCCP's IPCC doorbell instead of the 10 ms poll */
extern bool hakios_iceland_ipcc_batt_live(void);
extern void hakios_iceland_ipcc_batt_wait(uint32_t ms, bool (*pending)(void));

/* a whole message of the SoCCP's waits in its FIFO (the doorbell's miss check) */
static bool
batt_glink_waiting(void)
{
	return desc != 0 && theirs_size != 0 && waiting() >= 8;
}

/* the channel pumped for `ms` (a sleep that keeps reading what the SoCCP sends) */
static void
wait_pumping(uint32_t ms)
{
	if (hakios_iceland_ipcc_batt_live()) {
		/* DSP1: pumped at each doorbell and at least every second, exactly ms in all (the poll's 10 ms steps otherwise) */
		const uint64_t t0 = mach_absolute_time();

		for (;;) {
			uint64_t ns = 0;

			pump();
			if (usbh_bits != 0) {
				usbh_service();
				if (usbh_top_wait) {
					usbh_vbus_due();
				}
			}
			absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
			if (ns / 1000000 >= ms) {
				return;
			}
			if (!hakios_iceland_ipcc_batt_live()) {
				sleep_ms(10);   /* (it fell back to polling inside this wait: the 10 ms steps again) */
				continue;
			}
			hakios_iceland_ipcc_batt_wait(ms - (uint32_t)(ns / 1000000), batt_glink_waiting);
		}
	}
	for (uint32_t t = 0; t < ms; t += 10) {
		pump();
		if (usbh_bits != 0) {
			usbh_service();         /* lane E (iceusbh=): its queued UCSI / PAN messages */
			if (usbh_top_wait) {
				usbh_vbus_due();        /* USBH-D: the VBUS rule when the firmware speaks, not on the 5 s tick only */
			}
		}
		sleep_ms(10);
	}
}

/*
 * gains1 (U2), icetypec=2 (a line word; icetypec=1 still only listens): we ASK the Type-C owners, as Linux's clients do
 * at service-up -- the SoCCP does not talk UCSI or altmode to a host that never registered (UKE-PIANO-SWEEP U2: uke's
 * DP alt-mode on XNU works only after the host acts as the OPM). The messages, from Linux's ucsi_glink.c and
 * pmic_glink_altmode.c (facts only) and Allenwdk/QcomDwc3 QcomUcsi.h (BSD-2-Clause-Patent):
 *   UCSI (owner 32779, type 1): read buffer = opcode 0x11, the header alone; the answer carries VERSION (+0), CCI (+4),
 *     MESSAGE_IN (+16) and a ret_code. Write buffer = opcode 0x12, the header + the UCSI buffer (48 B for UCSI 1.x,
 *     528 B for 2.x: picked by the read answer's size, as Linux picks it) + a reserved word, the 64-bit command at
 *     CONTROL (+8): PPM_RESET 0x01; SET_NOTIFICATION_ENABLE 0x05 | UCSI_ENABLE_NTFY_ALL 0xdbe70000; then
 *     GET_CONNECTOR_STATUS 0x12 | connector 1 << 16; after each completed command ACK_CC_CI 0x04 | command complete
 *     (bit 17). After every write the buffer is read again (the CCI).
 *   altmode (owner 32780, type 1): opcode 0x15 (USBC_CMD_WRITE_REQ), cmd 0x10 (PAN enable), arg 0, reserved 0.
 * Every answer is logged by typec_seen ("icetypec: < UCSI ..."; the CCI decoded). Nothing else is written; the
 * charger is not touched. This also answers whether the SoCCP takes writes at all on this channel.
 */
static bool
glink_send(const void *data, uint32_t length)
{
	struct {
		struct gmsg m;
		uint32_t size, left;
	} h = { { G_DATA, OUR_CHANNEL, 0 }, length, 0 };
	int found = -1;

	for (uint32_t t = 0; t < 1000 && found < 0; t++) {
		pump();
		for (unsigned n = 0; n < 32; n++) {
			if (their_intents[n].there && !their_intents[n].in_use && their_intents[n].size >= length &&
			    (found < 0 || their_intents[n].size < their_intents[found].size)) {
				found = (int)n;
			}
		}
		if (found < 0) {
			intent_ask(length);     /* BUNDLE-687: iceglink_ireq (inside this wait's own 1 s) */
		}
		if (found >= 0 && room() < ((length + sizeof(h) + 7) & ~7u)) {
			found = -1;
		}
		if (found < 0) {
			sleep_ms(1);
		}
	}
	if (found < 0) {
		return false;
	}
	their_intents[found].in_use = true;
	h.m.param2 = their_intents[found].id;
	return gput(&h, sizeof(h), data, length);
}

static void
typec_ucsi_read(const char *why)
{
	const uint32_t q[3] = { 32779u, 1, 0x11 };
	const uint32_t before = typec_ucsi;

	say("icetypec: > UCSI read buffer (%s): %s\n", why, glink_send(q, sizeof(q)) ? "sent" : "NOT sent (no intent)");
	wait_pumping(1500);
	say("icetypec: %u UCSI message%s in 1.5 s\n", typec_ucsi - before, typec_ucsi - before == 1 ? "" : "s");
}

static void
typec_ucsi_command(uint64_t command, const char *what, bool v2)
{
	struct {
		uint32_t hdr[3];
		uint8_t buf[528];
		uint32_t reserved;
	} w;
	const uint32_t buf_len = v2 ? 528u : 48u, before = typec_ucsi;

	bzero(&w, sizeof(w));
	w.hdr[0] = 32779u;
	w.hdr[1] = 1;
	w.hdr[2] = 0x12;
	memcpy(w.buf + 8, &command, sizeof(command));              /* UCSI_CONTROL; the reserved word after the buffer stays 0 */
	say("icetypec: > UCSI %s (command %#llx, %u-byte buffer): %s\n", what, command, buf_len,
	    glink_send(&w, 12 + buf_len + 4) ? "sent" : "NOT sent (no intent)");
	wait_pumping(1500);
	say("icetypec: %u UCSI message%s in 1.5 s after %s\n", typec_ucsi - before, typec_ucsi - before == 1 ? "" : "s", what);
	typec_ucsi_read(what);
}

static void
typec_ask(void)
{
	(void)typec_gate();
	if (typec_on < 2) {
		return;
	}
	const uint32_t at_ucsi = typec_ucsi, at_pan = typec_pan;
	const uint32_t pan[6] = { 32780u, 1, 0x15, 0x10, 0, 0 };
	uint32_t before;
	bool v2;

	typec_rd_len = 0;
	typec_ucsi_read("version and CCI");
	v2 = typec_rd_len > 12 + 48 + 4;
	say("icetypec: the read answer is %u bytes: UCSI %s buffers\n", typec_rd_len, typec_rd_len == 0 ? "1.x (no answer: assumed)" :
	    v2 ? "2.x (528-byte)" : "1.x (48-byte)");
	typec_ucsi_command(0x01, "PPM_RESET", v2);
	typec_ucsi_command(0xdbe70005ull, "SET_NOTIFICATION_ENABLE (all)", v2);
	typec_ucsi_command(0x20004ull, "ACK_CC_CI (command complete)", v2);
	typec_ucsi_command(0x06ull, "GET_CAPABILITY", v2);  /* (piano 97ac828's PPM init order, PAD8PRO-SWEEP P5) */
	typec_ucsi_command(0x20004ull, "ACK_CC_CI (command complete)", v2);
	typec_ucsi_command(0x12ull | 1ull << 16, "GET_CONNECTOR_STATUS 1", v2);
	typec_ucsi_command(0x20004ull, "ACK_CC_CI (command complete)", v2);
	before = typec_pan;
	say("icetypec: > PAN enable (owner 32780, opcode 0x15, cmd 0x10): %s\n", glink_send(pan, sizeof(pan)) ? "sent" :
	    "NOT sent (no intent)");
	wait_pumping(3000);
	say("icetypec: asked: %u UCSI and %u PAN message%s came back (%u PAN in the 3 s after the enable)\n",
	    typec_ucsi - at_ucsi, typec_pan - at_pan, typec_ucsi - at_ucsi + typec_pan - at_pan == 1 ? "" : "s",
	    typec_pan - before);
}

/* ---- the gauge, and the mean of its current -------------------------------------------------------------------- */

static uint32_t gauge[GAUGE_WORDS], gauge_bytes;
static bool gauge_ok;   /* the last read_gauge() was answered (icebatt=6's guard needs a fresh reading) */
static struct {
	int64_t sum;
	int32_t low, high;
	uint32_t n;
} mean;

/*
 * K3 R11 (5 Dec), icebat_avg=1 (built in; icebat_avg=0 = before): the power source's times (AvgTimeToEmpty / ToFull,
 * TimeRemaining in RedwoodBattery.cpp) from the mean current of the gauge readings of the last 60 s instead of the
 * round's mean, and that window emptied when the charger comes or goes (the round that sees the change keeps only its
 * own reading). The readings are the ones this driver already takes: every 5 s between the rounds (icebatt_s, default
 * 30 s), fewer while dark with icebatt_dark=S; nothing new is asked of the SoCCP. Amperage, the status and the rest
 * still follow the round's mean. Source: the idea of oosexgang 5b1f065b (no licence: facts only), written here.
 * Lines "icebatt: icebat_avg: ..." (the first 8 rounds and at each plug change).
 */
#define AVG_WINDOW_S    60
#define AVG_SLOTS       16
static bool icebat_avg, icebat_hlth;    /* the K3 words, read once by the thread */
static struct {
	int32_t ma[AVG_SLOTS];
	uint32_t at_s[AVG_SLOTS];       /* uptime, s */
	uint32_t next, used;
} avg;

static uint32_t
uptime_s(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return (uint32_t)(ns / NSEC_PER_SEC);
}

static void
avg_push(int32_t ma)
{
	if (!icebat_avg) {
		return;
	}
	avg.ma[avg.next] = ma;
	avg.at_s[avg.next] = uptime_s();
	avg.next = (avg.next + 1) % AVG_SLOTS;
	if (avg.used < AVG_SLOTS) {
		avg.used++;
	}
}

/* the mean of the readings of the last AVG_WINDOW_S seconds (at least the newest one); *n = how many */
static int32_t
avg_mean(uint32_t *n)
{
	uint32_t now = uptime_s(), k = 0;
	int64_t sum = 0;

	for (uint32_t i = 0; i < avg.used; i++) {
		uint32_t slot = (avg.next + AVG_SLOTS - 1 - i) % AVG_SLOTS;

		if (i != 0 && now - avg.at_s[slot] > AVG_WINDOW_S) {
			break;
		}
		sum += avg.ma[slot];
		k++;
	}
	*n = k;
	return k != 0 ? (int32_t)(sum / (int64_t)k) : 0;
}

/* a plug change: only the newest reading stays */
static void
avg_reset(void)
{
	if (avg.used != 0) {
		uint32_t newest = (avg.next + AVG_SLOTS - 1) % AVG_SLOTS;

		avg.ma[0] = avg.ma[newest];
		avg.at_s[0] = avg.at_s[newest];
		avg.next = 1 % AVG_SLOTS;
		avg.used = 1;
	}
}

static bool
read_gauge(void)
{
	uint32_t q[4] = { OWNER_BATTMGR, TYPE_REQUEST, OP_OPLUS_GAUGE_READ, GAUGE_WORDS * 4 };
	int32_t ma;

	gauge_ok = false;
	if (!request(q, sizeof(q), OP_OPLUS_GAUGE_READ, 1000) || answer_length < 12 + 9 * 4) {
		return false;
	}
	gauge_ok = true;
	bzero(gauge, sizeof(gauge));
	memcpy(gauge, answer + 12, LESSER(answer_length - 12, sizeof(gauge)));
	gauge_bytes = answer_length;
	ma = -(int32_t)gauge[1];
	if (mean.n == 0 || ma < mean.low) {
		mean.low = ma;
	}
	if (mean.n == 0 || ma > mean.high) {
		mean.high = ma;
	}
	mean.sum += ma;
	mean.n++;
	avg_push(ma);
	return true;
}

/* the mean current of `n` gauge readings `every_ms` apart, mA (charging > 0) */
static int32_t
mean_of(unsigned n, uint32_t every_ms)
{
	int64_t sum = 0;
	unsigned got = 0;

	for (unsigned i = 0; i < n; i++) {
		wait_pumping(every_ms);
		if (read_gauge()) {
			sum += -(int32_t)gauge[1];
			got++;
		}
	}
	return got != 0 ? (int32_t)(sum / got) : 0;
}

/* ---- the charger (icebatt=5) ----------------------------------------------------------------------------------- */

/*
 * The decision is hakios_iceland_charger_plan.h's (its head has the rule, stage A's numbers and the adapter types):
 * the firmware's own limits stand, nothing of them is lowered, and a limit goes up only for a Type-C or PD source,
 * up to what the firmware says the source gives. Here are the reads, the writes and this driver's guard.
 *
 * WRITES, each a request to the charger firmware over the open channel, and only these:
 *   0x300 / 71 = 9000    9 V from a PD source (never 12 V), when the plan says so
 *   0x300 / 71 = 5000    that request taken back: 9 V did not come or did not hold (2 s later VBUS under 7500 mV, a
 *                        VBUS collapse, the source naming less current than the limit in force, or a value not
 *                        answered); the guard; the battery at 4500 mV; a changed adapter type
 *   0x300 / 5  = uA      the input limit one of stock's steps up (500 900 1200 1350 1500 1750 2000 mA), 50 ms a step,
 *                        each step checked (no VBUS collapse, VBUS at or above the point); a step that does not hold:
 *                        the last one that did, or the firmware's own value, again
 *   0x300 / 70 = 0, 1    the guard only: charging off below -10 C, from 53 C, above 4508 mV at the battery or 11 V
 *                        at the port twice in a row; on again inside
 * icebatt=6 adds, and only these:
 *   0x300 / 70 = 1       charging on: at every attach and when the guard lets it go on again (icechg_enable_want())
 *   0x300 / 70 = 0       charging off: one reading out of 12 .. 45 C / 4508 mV / 11 V, or a value not answered
 *   0x31  / 10 = uA      the charge current limit LOWERED to stock's row for the type (icechg_fcc_lower_ma())
 *   each followed by a read-back (0x301 / 70, 0x30 / 10)
 * Never written: the charge current limit at icebatt=5, or above the firmware's own; the input unsuspend word
 * (0xffffffff; an input the firmware suspended is left alone); an input limit below the firmware's; 12 V.
 * This driver's own guard (not stock's, not Linux's): outside 12 .. 45 C nothing is raised and what was raised here
 * is taken back.
 */
#define OP_BAT_PROPERTY_SET     0x31
#define OP_OPLUS_SET            0x300
#define OP_OPLUS_GET            0x301
#define BATT_CHG_TYPE           3
#define BATT_CHG_CTRL_LIM       10
#define BATT_TTF_AVG            19
#define BATT_TTE_AVG            20
#define USB_VOLT_NOW            1
#define USB_CURR_NOW            3
#define USB_CURR_MAX            4
#define USB_INPUT_CURR_LIMIT    5
#define USB_TYPE                6
#define USB_ADAP_TYPE           7
#define OPLUS_INPUT_CURR_LIMIT  5
#define OPLUS_VBUS_COLLAPSE     9
#define OPLUS_CHG_EN            70
#define OPLUS_SET_PDO           71
#define TYPE_CHANGES_MAX        5

static struct {
	bool seen;              /* this attach was looked at */
	bool stopped, low;      /* the guard: charging off; no raise */
	bool ours_9v;           /* 9 V is in force by this driver's request */
	bool failed_9v;         /* a 9 V request of this attach did not hold */
	uint32_t ours_icl_ma;   /* not 0: the input limit this driver raised it to */
	uint32_t fw_icl_ua;     /* the firmware's own input limit, as read before any raise */
	uint32_t adapter, changes, writes, refused, over, vbus_uv;
	/* icebatt=6 */
	bool en_done;           /* the charge enable was set in this attach (to !stopped) */
	bool stop_mv;           /* the guard stopped charging for the battery's voltage */
	uint32_t en_writes;     /* charge enable writes this boot, both ways */
} chg;

static uint32_t chg_stage;      /* the icebatt= stage, 5 or 6 here */

/* the adapter type as the power source's type: 0-9 as they are, VOOC .. SVOOC as DCP */
static uint32_t
usb_type_of(uint32_t adapter)
{
	return adapter <= 9 ? adapter : adapter <= 13 ? 2 : 0;
}

static bool
set_property(uint32_t opcode, uint32_t property, uint32_t value, const char *what)
{
	uint32_t q[6] = { OWNER_BATTMGR, TYPE_REQUEST, opcode, 0, property, value };

	chg.writes++;
	if (!request(q, sizeof(q), opcode, 1000)) {
		chg.refused++;
		say("charger: %s (%#x / %u = %u): NO ANSWER\n", what, opcode, property, value);
		return false;
	}
	/* stock: a reply of property, value, result with a result other than 0 is an error */
	if (answer_length == 24 && *(uint32_t *)(answer + 20) != 0) {
		chg.refused++;
		say("charger: %s (%#x / %u = %u): REFUSED by the firmware, result %u\n", what, opcode, property, value,
		    *(uint32_t *)(answer + 20));
		return false;
	}
	say("charger: WRITE %s (%#x / %u = %u)\n", what, opcode, property, value);
	return true;
}

/* what the firmware has in force; the input limit also as it was read (uA), the rest for the log only */
static void
read_state(struct icechg_state *s, uint32_t *icl_ua, uint32_t *fcc_ma, uint32_t *usb_type)
{
	uint32_t v = 0;
	bool have = read_gauge();

	bzero(s, sizeof(*s));
	s->batt_mv = have ? gauge[2] : 0;
	have = get_property(OP_USB_PROPERTY_GET, USB_ADAP_TYPE, &s->adapter) && have;
	if (get_property(OP_USB_PROPERTY_GET, USB_VOLT_NOW, &v)) {
		s->vbus_mv = v / 1000;
	} else {
		have = false;
	}
	if (get_property(OP_USB_PROPERTY_GET, USB_CURR_MAX, &v)) {
		s->source_ma = v / 1000;
	} else {
		have = false;
	}
	*icl_ua = 0;
	if (get_property(OP_USB_PROPERTY_GET, USB_INPUT_CURR_LIMIT, icl_ua)) {
		s->icl_ma = *icl_ua / 1000;
	} else {
		have = false;
	}
	*fcc_ma = get_property(OP_BAT_PROPERTY_GET, BATT_CHG_CTRL_LIM, &v) ? v / 1000 : 0;
	*usb_type = get_property(OP_USB_PROPERTY_GET, USB_TYPE, &v) ? v : 0;
	s->have = have;
	s->hold = chg.low || chg.stopped;
	s->tried_9v = chg.ours_9v || chg.failed_9v;
	s->pd_contract = usbh_pd_contract();    /* S16 K6 DK-04: icebatt_pd9any (code default 1) */
	{
		static int sdp_word = -1;

		if (sdp_word < 0) {
			uint32_t w = 1;

			(void)PE_parse_boot_argn("icebatt_sdp900", &w, sizeof(w));      /* S17: code default 1, =0 off */
			sdp_word = w != 0;
		}
		s->sdp900 = sdp_word == 1;
	}
}

/* the step just written holds: no VBUS collapse, and VBUS at or above the point */
static bool
step_held(uint32_t point_mv, bool *collapse_asked, uint32_t *mv)
{
	uint32_t v = 0;

	wait_pumping(50);
	if (*collapse_asked) {
		if (!get_property(OP_OPLUS_GET, OPLUS_VBUS_COLLAPSE, &v)) {
			*collapse_asked = false;        /* not answered: not asked again in this ladder */
		} else if (v != 0) {
			return false;
		}
	}
	if (!get_property(OP_USB_PROPERTY_GET, USB_VOLT_NOW, &v)) {
		return false;                           /* VBUS not readable: the step does not count */
	}
	*mv = v / 1000;
	return *mv >= point_mv;
}

/* this driver's own raises taken back: the firmware's input limit and 5 V again */
static void
take_back(const char *why)
{
	if (chg.ours_icl_ma == 0 && !chg.ours_9v) {
		return;
	}
	say("charger: this driver's raise is taken back (%s)\n", why);
	if (chg.ours_icl_ma != 0) {
		(void)set_property(OP_OPLUS_SET, OPLUS_INPUT_CURR_LIMIT, chg.fw_icl_ua, "input current limit, the firmware's own again");
		chg.ours_icl_ma = 0;
	}
	if (chg.ours_9v) {
		(void)set_property(OP_OPLUS_SET, OPLUS_SET_PDO, ICECHG_5V_MV, "5 V again");
		chg.ours_9v = false;
	}
}

/* 9 V asked of a PD source; 2 s later it holds, or the request is taken back */
static void
ask_9v(void)
{
	uint32_t v = 0, collapse = 0, source = 0, icl = 0;
	enum icechg_9v outcome = ICECHG_9V_TAKE_BACK;
	bool seen;

	(void)set_property(OP_OPLUS_SET, OPLUS_SET_PDO, ICECHG_9V_MV, "9 V request");
	wait_pumping(2000);
	(void)get_property(OP_OPLUS_GET, OPLUS_VBUS_COLLAPSE, &collapse);
	seen = get_property(OP_USB_PROPERTY_GET, USB_VOLT_NOW, &v);
	seen = get_property(OP_USB_PROPERTY_GET, USB_CURR_MAX, &source) && seen;
	seen = get_property(OP_USB_PROPERTY_GET, USB_INPUT_CURR_LIMIT, &icl) && seen;
	if (seen) {
		outcome = icechg_9v_outcome(v / 1000, collapse != 0, source / 1000, icl / 1000);
	}
	say("charger: 2 s after the 9 V request: VBUS %u mV, collapse %u, source max %u mA, input limit %u mA%s: %s\n", v / 1000,
	    collapse, source / 1000, icl / 1000, seen ? "" : " (a value NOT ANSWERED)",
	    outcome == ICECHG_9V_HELD ? "9 V HOLDS" : outcome == ICECHG_9V_STAYED_5V ? "the source stayed at 5 V" :
	    "9 V does NOT hold");
	if (outcome == ICECHG_9V_HELD) {
		chg.ours_9v = true;
		return;
	}
	chg.failed_9v = true;
	(void)set_property(OP_OPLUS_SET, OPLUS_SET_PDO, ICECHG_5V_MV, "5 V again (the 9 V request taken back)");
}

/* the input limit up from the firmware's value towards `to_ma`, in stock's steps, each one checked */
static void
raise_input(const struct icechg_state *s, uint32_t icl_ua, uint32_t to_ma)
{
	uint32_t point = icechg_hold_mv(s->vbus_mv, s->batt_mv), held = s->icl_ma, step, mv = 0;
	bool collapse_asked = true, ok = true;

	for (step = icechg_next_step(held, to_ma); step != 0; step = icechg_next_step(step, to_ma)) {
		ok = set_property(OP_OPLUS_SET, OPLUS_INPUT_CURR_LIMIT, step * 1000, "input current limit, a step up") &&
		    step_held(point, &collapse_asked, &mv);
		if (!ok) {
			break;
		}
		held = step;
	}
	if (!ok) {
		/* back to the last step that held; if none did, to the value that was in force */
		(void)set_property(OP_OPLUS_SET, OPLUS_INPUT_CURR_LIMIT, held == s->icl_ma ? icl_ua : held * 1000,
		    "input current limit, the last one that held");
	}
	if (held != s->icl_ma) {
		chg.ours_icl_ma = held;
	}
	say("charger: the input limit %u -> %u mA (asked %u mA; the point %u mV, VBUS at the last step %u mV)\n", s->icl_ma, held,
	    to_ma, point, mv);
}

/* icebatt=6: the charge current limit lowered to stock's row for the type, where the firmware's is above it */
static void
fcc_lower(uint32_t adapter, uint32_t fw_fcc_ma)
{
	uint32_t to_ma = icechg_fcc_lower_ma(adapter, fw_fcc_ma), v = 0;
	bool back;

	if (to_ma == 0) {
		say("charger: fcc %u mA stands (row %u)\n", fw_fcc_ma, icechg_fcc_row_ma(adapter));
		return;
	}
	(void)set_property(OP_BAT_PROPERTY_SET, BATT_CHG_CTRL_LIM, to_ma * 1000, "fcc down");
	back = get_property(OP_BAT_PROPERTY_GET, BATT_CHG_CTRL_LIM, &v);
	say("charger: fcc %u -> %u mA, back %u%s\n", fw_fcc_ma, to_ma, v / 1000, back ? "" : " ?");
}

/*
 * icebatt=6: the charge enable set to `on`, the firmware's value read before (the first time in an attach) and after.
 * True if the firmware took the set.
 */
static bool
charge_enable(bool on, const char *why)
{
	uint32_t before = 0, after = 0;
	bool have_before = false, have_after, ok;

	if (!chg.en_done) {
		have_before = get_property(OP_OPLUS_GET, OPLUS_CHG_EN, &before);
	}
	ok = set_property(OP_OPLUS_SET, OPLUS_CHG_EN, on ? 1 : 0, "chg_en");
	chg.en_writes++;
	have_after = get_property(OP_OPLUS_GET, OPLUS_CHG_EN, &after);
	say("charger: CHARGING %s (%s): found %d, set %s, back %d (%u)\n", on ? "ON" : "OFF", why,
	    chg.en_done ? -2 : have_before ? (int)before : -1, ok ? "ok" : "NOT TAKEN", have_after ? (int)after : -1,
	    chg.en_writes);
	return ok;
}

/* an attach, a changed type, or the guard's end: what the firmware has, and what (if anything) is raised */
static void
charger_decide(void)
{
	struct icechg_state s;
	struct icechg_plan p;
	uint32_t icl_ua = 0, fcc_ma = 0, usb_type = 0, writes = chg.writes;

	read_state(&s, &icl_ua, &fcc_ma, &usb_type);
	if (s.have && chg.ours_icl_ma == 0) {
		chg.fw_icl_ua = icl_ua;
	}
	chg.seen = true;
	chg.adapter = s.adapter;
	say("charger: AS FOUND: adapter %u (%s), usb type %u, VBUS %u mV, source max %u mA, input limit %u mA, charge limit "
	    "%u mA, battery %u mV%s\n", s.adapter, icechg_adapter_name(s.adapter), usb_type, s.vbus_mv, s.source_ma, s.icl_ma,
	    fcc_ma, s.batt_mv, s.have ? "" : " (a value NOT ANSWERED)");
	if (chg_stage >= 6) {
		fcc_lower(s.adapter, fcc_ma);
	}
	icechg_plan(&s, &p);
	if (p.ask_9v) {
		say("charger: %s\n", p.why);
		ask_9v();
		read_state(&s, &icl_ua, &fcc_ma, &usb_type);
		icechg_plan(&s, &p);
	}
	if (p.icl_ma != 0 && !p.ask_9v) {
		say("charger: %s\n", p.why);
		raise_input(&s, icl_ua, p.icl_ma);
		if (s.sdp900 && s.adapter == 1 && icechg_kind_of(s.adapter) == ICECHG_NONE && p.icl_ma == 900) {
			/* S17 icebatt_sdp900: the one line: before, the request, the firmware's answer read back (a refusal is left alone) */
			uint32_t back_ua = 0;
			bool have_back = get_property(OP_USB_PROPERTY_GET, USB_INPUT_CURR_LIMIT, &back_ua);

			say("charger: sdp900: SDP port, source max %u mA: input limit before %u mA, asked %u mA, the firmware answers %u mA%s: %s\n",
			    s.source_ma, s.icl_ma, p.icl_ma, back_ua / 1000, have_back ? "" : " (NOT ANSWERED)",
			    have_back && back_ua / 1000 >= p.icl_ma ? "taken" : "REFUSED, left as the firmware has it");
		}
	}
	if (chg.writes == writes) {
		say("charger: NO WRITE: %s\n", p.why);
	} else {
		say("charger: DONE: 9 V %s, the input limit %s (the firmware's own %u mA); %u writes so far, %u not taken; then: %s\n",
		    chg.ours_9v ? "in force by this driver" : chg.failed_9v ? "asked and taken back" : "not asked",
		    chg.ours_icl_ma != 0 ? "raised" : "as the firmware has it", chg.fw_icl_ua / 1000, chg.writes, chg.refused, p.why);
	}
}

/* every 5 s, after a gauge reading: a new attach, a changed type, and the guard */
static void
charger_poll(void)
{
	uint32_t online = 0, adapter = 0, v = 0;
	int32_t t = (int32_t)gauge[0];          /* 0.1 C */
	bool stop, low, have_v, again = false;

	if (usbh_own_bus()) {
		return;                         /* USBH-B: our own VBUS on the port: no charger write (piano's own-bus guard) */
	}
	if (!get_property(OP_USB_PROPERTY_GET, USB_ONLINE, &online)) {
		/* icebatt=6: a value not answered is out of range: charging off if this driver has it on */
		if (chg_stage >= 6 && chg.en_done && !chg.stopped) {
			take_back("online ?");
			if (charge_enable(false, "online ?")) {
				chg.stopped = true;
				chg.stop_mv = false;
			}
		}
		return;
	}
	if (!online) {
		if (chg.seen) {
			say("charger: gone (after %u type changes); the firmware starts the next attach with its defaults\n", chg.changes);
		}
		chg.seen = chg.stopped = chg.low = chg.ours_9v = chg.failed_9v = chg.en_done = chg.stop_mv = false;
		chg.ours_icl_ma = chg.fw_icl_ua = chg.changes = chg.over = 0;
		return;
	}
	/* too much at the battery or at the port twice in a row counts, a single reading does not */
	have_v = get_property(OP_USB_PROPERTY_GET, USB_VOLT_NOW, &v);
	if (!have_v) {
		v = chg.vbus_uv;                /* not answered: the last reading stands (icebatt=6: out of range) */
	}
	chg.vbus_uv = v;
	chg.over = icechg_guard_over(gauge[2], v / 1000) ? chg.over + 1 : 0;
	stop = chg_stage >= 6 ? chg.stopped : icechg_guard_stop(chg.stopped, t, gauge[2], v / 1000, chg.over);
	low = icechg_guard_low(chg.low, t);
	if (stop != chg.stopped) {
		chg.stopped = stop;
		say("charger: guard: charging %s (battery %d.%u C, %u mV; VBUS %u mV)\n", stop ? "OFF" : "on again", t / 10,
		    (uint32_t)(t < 0 ? -t : t) % 10, gauge[2], v / 1000);
		if (stop) {
			take_back("the guard stops charging");
		}
		(void)set_property(OP_OPLUS_SET, OPLUS_CHG_EN, !stop, "charge enable");
		again = !stop;
	}
	if (low != chg.low) {
		chg.low = low;
		say("charger: guard: %s (battery %d.%u C)\n", low ? "NO RAISE outside 12 .. 45 C" : "inside 14 .. 43 C again", t / 10,
		    (uint32_t)(t < 0 ? -t : t) % 10);
		if (low) {
			take_back("the battery's temperature");
		} else {
			again = true;
		}
	}
	if (chg.ours_9v && gauge[2] >= ICECHG_9V_BATT_MV) {
		take_back("the battery is at 4500 mV: stock's end of 9 V");
	}
	if (get_property(OP_USB_PROPERTY_GET, USB_ADAP_TYPE, &adapter) && chg.seen && adapter != chg.adapter) {
		if (icechg_kind_of(adapter) != icechg_kind_of(chg.adapter)) {
			take_back("the adapter type changed");
			chg.failed_9v = false;
		}
		if (chg.changes < TYPE_CHANGES_MAX) {
			chg.changes++;
			say("charger: the adapter type changed, %u -> %u (change %u of this attach)\n", chg.adapter, adapter, chg.changes);
			again = true;
		}
		chg.adapter = adapter;
	}
	if (!chg.seen) {
		wait_pumping(500);              /* stock's and Linux's grace after an attach */
		again = true;
	}
	if (chg_stage >= 6) {
		/* the owner's stage B guard; at the attach's first poll the charge enable is set either way */
		bool fresh = gauge_ok && have_v;
		bool want = icechg_enable_want(chg.stopped, chg.stop_mv, fresh, t, gauge[2], v / 1000);

		if (!chg.en_done || want == chg.stopped) {
			bool was_stopped = chg.stopped, by_mv = fresh && gauge[2] > ICECHG_EN_BATT_MV;

			say("charger: guard %s (%d.%u C, %u mV, VBUS %u mV%s)\n", want ? "in" : "OUT", t / 10,
			    (uint32_t)(t < 0 ? -t : t) % 10, gauge[2], v / 1000, fresh ? "" : ", a value ?");
			if (!want) {
				take_back("guard");
			}
			if (charge_enable(want, !chg.en_done ? "attach" : "guard")) {
				chg.en_done = true;
				chg.stopped = !want;
				chg.stop_mv = !want && by_mv;
				again = again || (want && was_stopped);
			}
		}
	}
	if (again) {
		charger_decide();
	}
}

/* ---- what the backlight takes (icebatt_load=S) ------------------------------------------------------------------ */

extern uint32_t hakios_iceland_backlight_level(void);
extern int hakios_iceland_backlight_power(int on);

static void
load_test(void)
{
	uint32_t level = hakios_iceland_backlight_level();
	int32_t with, without, again;
	int error;
	__typeof__(mean) kept = mean;           /* the round's mean does not take the dark seconds */

	if (level == 0) {
		say("load: the backlight is off or not driven (icebl=2 needed): no test\n");
		return;
	}
	with = mean_of(10, 1500);
	if (hakios_iceland_backlight_level() == 0 || (error = hakios_iceland_backlight_power(0)) != 0) {
		say("load: the backlight went off by itself or cannot be turned off: no test\n");
		mean = kept;
		return;
	}
	wait_pumping(3000);
	without = mean_of(10, 1500);
	error = hakios_iceland_backlight_power(1);
	wait_pumping(3000);
	again = mean_of(10, 1500);
	mean = kept;
	say("load: backlight level %u: battery %d mA with it, %d mA without it, %d mA with it again (15 s each, %u mV; "
	    "back on: %d): the backlight takes about %d mW; the rest of the load moved by %d mA meanwhile\n", level, with,
	    without, again, gauge[2], error, (int32_t)((int64_t)(without - (with + again) / 2) * gauge[2] / 1000), again - with);
}

/* ---- a low battery (P123-107) ------------------------------------------------------------------------------------ */

/*
 * P123-107: two things, each its own word, both code default 1 on this branch (=0 on a line = as before). In the kernels both
 * stay off: kernel-c4 / c5 carry the coordinator's 2d3a0d2e (both code defaults 0), and kernel-c6 takes this branch in with the
 * words off. P123-107 is no longer "not ready": its repairs (CR-1..CR-10, CU-2, CU-3, CU-3-1, CU-9) are in and RC's second check
 * passed (CONFIRM-2, 23 Dec); the words go on only on the lines of the RAM boots A to C (READY-usbpower.md), and become code
 * defaults only after those boots.
 * icebatt_weak: a source is in (a weak PC port gives 4.4 W while the tablet takes 6 to 12 W: 22 Dec, 1.7 % lost in 13 minutes
 * with macOS told "AC") but the battery falls: the round reports battery power (b.external 0), so RedwoodBattery's warn /
 * critical marks and macOS's own low-battery warnings work. Entered, for 30 s, on the mean of the last two rounds: below -100 mA
 * at 10 % or less, below -20 mA at 3 % or less, or (CR-5) below -20 mA with the pack at 3300 mV or less at any charge; the first
 * round after a plug is not used (CR-2). Left at once when the source is gone or clearly charges (+600 mA, mean or newest); at
 * 15 % only with the panel lit (CR-1) and the pack above 3450 mV (CR-5); after a long good stretch (10 rounds above +20 mA and 5
 * above +100 mA) only with the panel lit. Details at lowb_weak().
 * icebatt_halt: on battery power (also the weak case above), the marks (3 % or less with the pack under 3650 mV, or the pack at
 * 3300 mV or less at any charge, our device tree's lowest design voltage) in three rounds in a row and for 60 s: the root domain
 * gets the power emergency, which asks powerd for an orderly shutdown (IOPMrootDomain.cpp; powerd answers with reboot3(RB_HALT)).
 * macOS is told 2 % from the second reading under the marks (CR-4). Still up 60 s after powerd was asked (or 300 s after the first
 * ask if the root domain never sent it): the kernel halts itself, try 1 RB_HALT (CR-3: in its own thread with icebatt_haltthr=1),
 * try 2 60 s later RB_HALT | RB_QUICK, no try 3. A sane run of readings is needed first; a bad reading, a round without a gauge
 * answer, a source that carries the load, or a gain of more than 20000 mA s (from the current) since the first low reading (CR-6,
 * CU-2) restarts the count. Details at lowb_halt(). Reads and the root domain's message only: nothing is written to the charger or the PMIC.
 * The repairs of the 22 Dec review (CR-1..CR-6), each its own word: icebatt_darkhold, icebatt_plugskip, icebatt_mvsrc,
 * icebatt_warn2, icebatt_gainreset (code default 1, =0 the c5f20c03 behaviour), icebatt_haltthr (code default 0; run by RC in
 * CONFIRM-2: =1 on the first test lines, the code default after RAM boot C). One start line names them.
 * icebatt_testpct=N (1..100, tests only, not built in): N % stands in for the gauge's charge in the round (also for macOS)
 * and the voltage check is skipped, so an unattended RAM boot can show the warning and the shutdown.
 * Method: yzddmr6/onepluspad-2pro-macos 4bf785e47d (BSD-2-Clause-Patent) shuts down at 2 %; macOS's powerd answers the root
 * domain's request with reboot3(RB_HALT) (Apple's published PowerManagement, pmconfigd.m). The marks and times are ours.
 * Lines "icebatt: low battery: ...", rare.
 */
extern bool hakios_iceland_pm_emergency(void);       /* iokit/Kernel/IOPMrootDomain.cpp */
extern uint32_t hakios_iceland_pm_sent(void);
extern int hakios_iceland_backlight_dark(void);      /* hakios_iceland_backlight.c (declared again below) */
extern bool native_legacy_display_dark(void);        /* iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp (declared again below) */
#define LOWB_WEAK_S     30
#define LOWB_HALT_S     60
#define LOWB_FORCE_S    300     /* from the first ask: the kernel halts even if the root domain never sent the request */
#define LOWB_SANE_ROUNDS 5      /* sane readings in a row before anything is acted on */
#define LOWB_NONE       1000
static struct {
	bool read, weak_word, halt_word, weak, report2, last_ma_ok;
	bool darkhold, dark15_said;     /* CR-1 icebatt_darkhold; the 15 % hold has been said in this weak stretch */
	bool plugskip, had_ext;         /* CR-2 icebatt_plugskip; the round before had a source (true at the start) */
	bool haltthr;                   /* CR-3 icebatt_haltthr */
	bool warn2;                     /* CR-4 icebatt_warn2 */
	bool mvsrc;                     /* CR-5 icebatt_mvsrc */
	bool gainreset;                 /* CR-6 icebatt_gainreset */
	uint32_t testpct;
	uint32_t drain_since_s, up20_n, up100_n;
	int32_t last_ma;
	uint32_t good_n, last_pct, step_pct;
	uint32_t crit_n, crit_since_s;
	int64_t gain_mas;               /* CU-2 (CR-6): the charge gained since the first low reading, from the mean currents (mA s) */
	uint32_t gain_at_s;             /* the round the gain was last added up to */
	uint32_t asked_s, sent_base, sent_at_s, halt_tries;
} lowb = { .last_pct = LOWB_NONE, .step_pct = LOWB_NONE, .had_ext = true };

static void
lowb_words(void)
{
	uint32_t w;

	if (lowb.read) {
		return;
	}
	lowb.read = true;
	/*
	 * KERNEL-C4-FIX (22 Dec 2026, usbpower review; brought up to date at the kernel-c6 merge, 23 Dec): P123-107's repairs are
	 * in (p123-usbpower, RC's second check passed, CONFIRM-2), but both words stay off by default (code default 0) until the
	 * RAM boots A to C of READY-usbpower.md have run; icebatt_weak=1 / icebatt_halt=1 on a line turn them on for a test. The
	 * comment block above describes the words as on p123-usbpower (code default 1 there).
	 */
	w = 0;
	(void)PE_parse_boot_argn("icebatt_weak", &w, sizeof(w));
	lowb.weak_word = w != 0;
	w = 0;
	(void)PE_parse_boot_argn("icebatt_halt", &w, sizeof(w));
	lowb.halt_word = w != 0;
	w = 0;
	(void)PE_parse_boot_argn("icebatt_testpct", &w, sizeof(w));
	lowb.testpct = w >= 1 && w <= 100 ? w : 0;
	say("low battery: icebatt_weak=%u icebatt_halt=%u%s\n", lowb.weak_word, lowb.halt_word,
	    lowb.testpct != 0 ? " (icebatt_testpct set: the charge is pretended)" : "");
	w = 1;
	(void)PE_parse_boot_argn("icebatt_darkhold", &w, sizeof(w));
	lowb.darkhold = w != 0;
	w = 1;
	(void)PE_parse_boot_argn("icebatt_plugskip", &w, sizeof(w));
	lowb.plugskip = w != 0;
	w = 0;
	(void)PE_parse_boot_argn("icebatt_haltthr", &w, sizeof(w));
	lowb.haltthr = w != 0;
	w = 1;
	(void)PE_parse_boot_argn("icebatt_warn2", &w, sizeof(w));
	lowb.warn2 = w != 0;
	w = 1;
	(void)PE_parse_boot_argn("icebatt_mvsrc", &w, sizeof(w));
	lowb.mvsrc = w != 0;
	w = 1;
	(void)PE_parse_boot_argn("icebatt_gainreset", &w, sizeof(w));
	lowb.gainreset = w != 0;
	say("low battery: repairs icebatt_darkhold=%u icebatt_plugskip=%u icebatt_haltthr=%u icebatt_warn2=%u icebatt_mvsrc=%u "
	    "icebatt_gainreset=%u\n", lowb.darkhold, lowb.plugskip, lowb.haltthr, lowb.warn2, lowb.mvsrc, lowb.gainreset);
}

/*
 * P123-107 CR-1 (icebatt_darkhold, code default 1; =0: as c5f20c03): the panel is dark for whatever reason. Our idle timer or the
 * system's sleep (hakios_iceland_backlight_dark), the power key or any other light-off (hakios_iceland_backlight_level() 0: with the
 * display branch's P123-107d the level the panel shows, before it the level set; icebl=2 is built in, so after the driver's start 0
 * is not "no driver"), or macOS's own display sleep (native_legacy_display_dark). With the word 0 only the first, as before.
 * Pairs with P123-107d (runs/surv10g/p123/display 9f21fdee): that one keeps a level macOS writes into the dark, this one keeps the
 * weak state (and so the source change and macOS's brightness write that comes with it) from happening while the panel is dark.
 */
static bool
lowb_panel_dark(void)
{
	if (hakios_iceland_backlight_dark() != 0) {
		return true;
	}
	return lowb.darkhold && (hakios_iceland_backlight_level() == 0 || native_legacy_display_dark());
}

/* the marks ended (or never held): the countdown, the ask and the 2 % shown to macOS start again */
static void
lowb_clear_halt(void)
{
	lowb.crit_n = 0;
	lowb.crit_since_s = 0;
	lowb.asked_s = 0;
	lowb.sent_at_s = 0;
	lowb.halt_tries = 0;
	lowb.report2 = false;
}

/* a round that has no usable reading: nothing counts any more, the sane run starts again */
static void
lowb_unread(void)
{
	lowb.good_n = 0;
	lowb.last_pct = LOWB_NONE;
	lowb.last_ma_ok = false;
	lowb_clear_halt();
}

/*
 * true while a source is in but the battery falls at 10 % or less (or at 3300 mV or less): report battery power. The source changes
 * only rarely: on a PC port the real currents lie around the old +20 mA line (replay of 51 recorded starts at 8 %: 15 changes an
 * hour, each with a banner, a brightness write and the battery helper).
 *  - the first round with a source after one without is reported as the source and not used at all (CR-2, icebatt_plugskip);
 *  - enter: the mean of the last two rounds (60 s) below -100 mA at 10 % or less, at 3 % or less already below -20 mA, or below
 *    -20 mA with the pack at 3300 mV or less at any charge (CR-5, icebatt_mvsrc), for 30 s;
 *  - leave at once: the source is gone (the caller), or the source is clearly charging (+600 mA, mean or newest);
 *  - leave at 15 %: only with the panel lit (CR-1, icebatt_darkhold: lowb_panel_dark) and the pack above 3450 mV (CR-5);
 *  - leave after a long good stretch: 10 rounds in a row above +20 mA AND 5 in a row above +100 mA, and the panel not dark (a
 *    source change makes macOS write a brightness level; P123-107d of the display branch keeps it out of the idle timer's dark).
 */
static bool
lowb_weak(bool external, uint32_t pct, uint32_t mv, int32_t mean_ma, int32_t now_ma)
{
	const uint32_t now = uptime_s();
	const int32_t two_ma = lowb.last_ma_ok ? (int32_t)(((int64_t)mean_ma + lowb.last_ma) / 2) : mean_ma;
	/*
	 * CR-2 (icebatt_plugskip, code default 1; =0 as c5f20c03): the round in which a source comes in still holds the readings from
	 * before the plug. It is not used: neither for the 30 s nor in the next round's mean (reported as the source, as before).
	 */
	const bool first = lowb.plugskip && external && !lowb.had_ext;

	lowb.had_ext = external;
	lowb.last_ma = mean_ma;
	lowb.last_ma_ok = external && !first;
	if (first && lowb.weak_word && pct <= 10) {
		say("low battery: a source came in (%d mA, %u %%): its first round is not counted\n", mean_ma, pct);
	}
	if (!lowb.weak_word || !external || first) {
		lowb.weak = false;
		lowb.drain_since_s = 0;
		lowb.up20_n = lowb.up100_n = 0;
		return false;
	}
	if (lowb.weak) {
		const bool dark = lowb_panel_dark();
		/* CR-1: no leaving at 15 % while the panel is dark; CR-5: nor while the pack is at 3450 mV or less */
		const bool hold15 = (lowb.darkhold && dark) || (lowb.mvsrc && mv <= 3450);

		lowb.up20_n = mean_ma > 20 ? lowb.up20_n + 1 : 0;
		lowb.up100_n = mean_ma > 100 ? lowb.up100_n + 1 : 0;
		if ((pct >= 15 && !hold15) || mean_ma >= 600 || now_ma >= 600 ||
		    (lowb.up20_n >= 10 && lowb.up100_n >= 5 && !dark)) {
			lowb.weak = false;
			lowb.drain_since_s = 0;
			lowb.up20_n = lowb.up100_n = 0;
			lowb.dark15_said = false;
			say("low battery: the source carries the load again (%d mA, %u %%, panel %s): external power\n", mean_ma, pct,
			    dark ? "dark" : "lit");
		} else if (pct >= 15 && hold15 && !lowb.dark15_said) {
			lowb.dark15_said = true;
			say("low battery: %u %%, %u mV, panel %s: battery power stays until the panel is lit and the pack is above 3450 mV, "
			    "or the source gives +600 mA\n", pct, mv, dark ? "dark" : "lit");
		}
		return lowb.weak;
	}
	/*
	 * CR-5 (icebatt_mvsrc, code default 1; =0 as c5f20c03): the 3.30 V mark with a source in too. A gauge that reads too high
	 * (3.20 V at 12 or 25 %) on a weak port: the weak state also from 3300 mV or less while the battery loses more than 20 mA,
	 * so lowb_halt's 3.30 V mark (any charge, battery power) is reached; it is left at 15 % only above 3450 mV.
	 */
	if ((pct <= 10 && two_ma < (pct <= 3 ? -20 : -100)) || (lowb.mvsrc && mv != 0 && mv <= 3300 && two_ma < -20)) {
		if (lowb.drain_since_s == 0) {
			lowb.drain_since_s = now;
		} else if (now - lowb.drain_since_s >= LOWB_WEAK_S) {
			lowb.weak = true;
			lowb.dark15_said = false;
			lowb.up20_n = lowb.up100_n = 0;
			say("low battery: a source is in but the battery falls (%d mA, %u %%) for %u s: battery power\n", two_ma, pct,
			    now - lowb.drain_since_s);
		}
	} else {
		lowb.drain_since_s = 0;
	}
	return lowb.weak;
}

/* what macOS is told: during the countdown to the shutdown 2 %, so that its last warning (below 3 %) appears before the end */
static int32_t
lowb_report(int32_t percent_hundredths)
{
	return lowb.report2 && percent_hundredths > 200 ? 200 : percent_hundredths;
}

/*
 * one line per change of the shown percent at 10 % or less on battery power: a real run-down leaves its curve (CU-9, CONFIRM-2:
 * not "at most ten lines"; a charge hovering around a half percent gave up to 33 lines in 9 hours)
 */
static void
lowb_step(bool external, uint32_t soc_h, uint32_t mv, int32_t mean_ma)
{
	const uint32_t pct = (soc_h + 50) / 100;

	if (external || pct > 10) {
		lowb.step_pct = LOWB_NONE;
	} else if (pct != lowb.step_pct) {
		lowb.step_pct = pct;
		say("low battery: %u.%02u %%, %u mV, %d mA on battery power\n", soc_h / 100, soc_h % 100, mv, mean_ma);
	}
}

/*
 * The orderly shutdown; external is what the round reports (0 = battery power, the weak case included), charging: a source is in
 * and the round shows charging. Everything that can reach the shutdown request, and after it the kernel's own halt (reboot_kernel
 * RB_HALT), is in this function:
 *  - icebatt_halt on, and the round is a battery-power round: a round in which a source carries the load clears the count;
 *    a charging round of the weak state neither counts nor clears it, except that it ends a count when the marks no longer hold
 *    (CU-3, with icebatt_warn2) and its current adds to the gain (CU-2);
 *  - the gauge answered this round (a round without an answer calls lowb_unread) with a sane reading: charge 0..100 %, pack
 *    2800..4600 mV, and no drop of more than 10 points since the round before (a battery cannot lose 10 % in 30 s: that is a
 *    broken reading, zero, 0xFFFF or a jump); LOWB_SANE_ROUNDS sane rounds in a row since the thread's start or the last bad
 *    one before any action (a change of the source does not restart this run: the readings are still good);
 *  - the marks: 3 % or less with the pack under 3650 mV (a pack at 3 % is low; a charge reading of 0 beside 3.8 V is a lie), or the
 *    pack at 3300 mV or less (our device tree's lowest design voltage) at any charge (the gauge may read too high);
 *  - that held in 3 rounds in a row and for 60 s (a bad reading in between restarts it; so does a gain of more than 20000 mA s,
 *    added up from the mean currents since the first low reading, CR-6 / CU-2 icebatt_gainreset); from the second reading macOS is told 2 % (CR-4 icebatt_warn2);
 *  - then the root domain gets the emergency (repeated each round until it has really sent the shutdown request to powerd; it
 *    drops it while booting or shutting down). Powerd asked: 60 s later, with the marks still holding in that round, the kernel
 *    halts (RB_HALT; reboot_kernel lets only its first caller in, so try 2, 60 s later, is RB_HALT | RB_QUICK), at most 2 tries;
 *    the line comes before each call (CR-8); with icebatt_haltthr=1 try 1 runs in a thread of its own (CR-3).
 *    If the root domain has not sent the request LOWB_FORCE_S after the first ask (macOS never finished its start), the kernel
 *    halts the same way, from the same marks.
 * Nothing else calls hakios_iceland_pm_emergency or reboot_kernel from here.
 */
/*
 * CR-3 (icebatt_haltthr, code default 0 until a reviewer has run it; =1 on): try 1 of the kernel's halt in a kernel thread of its own.
 * If that call hangs (a volume that does not unmount), the battery thread is still free to make try 2 (RB_HALT | RB_QUICK, which
 * skips the unmount) 60 s later. Without the word the battery thread makes try 1 itself, as c5f20c03: a hang there leaves no try 2.
 */
extern void thread_terminate_self(void);        /* osfmk/kern/thread.h (MACH_KERNEL_PRIVATE) */

static void
lowb_halt_thread(void *param, __unused wait_result_t w)
{
	static char why1[] = "low battery";
	const int howto = (int)(uintptr_t)param;
	const int rc = reboot_kernel(howto, why1);

	say("low battery: halt try 1 (flags %#x, own thread) returned %d\n", howto, rc);
	thread_terminate_self();
}

static void
lowb_halt(bool external, uint32_t soc_h, uint32_t mv, int32_t mean_ma, bool charging)
{
	static char why[] = "low battery";
	const uint32_t now = uptime_s(), pct = (soc_h + 50) / 100;
	const bool range = soc_h <= 10000 && mv >= 2800 && mv <= 4600;
	const bool jump = lowb.last_pct != LOWB_NONE && lowb.last_pct > pct + 10;
	bool crit;

	if (!lowb.halt_word) {
		lowb.good_n = 0;
		lowb.last_pct = LOWB_NONE;
		lowb_clear_halt();
		return;
	}
	lowb.last_pct = range ? pct : LOWB_NONE;
	if (!range || jump) {
		if (lowb.crit_n != 0 || lowb.good_n != 0) {
			say("low battery: a reading that cannot be (%u.%02u %%, %u mV): the count starts again\n", soc_h / 100, soc_h % 100, mv);
		}
		lowb.good_n = 0;
		lowb_clear_halt();
		return;
	}
	if (lowb.good_n < LOWB_SANE_ROUNDS) {
		lowb.good_n++;
		if (lowb.good_n < LOWB_SANE_ROUNDS) {
			lowb_clear_halt();
			return;
		}
	}
	if (external) {
		lowb_clear_halt();
		return;
	}
	crit = (pct <= 3 && (lowb.testpct != 0 || mv < 3650)) || mv <= 3300;
	/*
	 * CR-6 / CU-2 (icebatt_gainreset, code default 1; =0 as c5f20c03): a battery that has gained more than 20000 mA s (5.5 mAh,
	 * about 0.04 %) since the first low reading is not running down: the count starts again. The gain is added up from the mean
	 * current of every round (charging rounds of the weak state too), not read from the gauge's percent: our gauge shows slow
	 * charging late (in 43 recorded charging stretches it never rose by more than 0.02 %).
	 */
	if (lowb.gainreset && lowb.crit_n != 0) {
		lowb.gain_mas += (int64_t)mean_ma * (int64_t)(now - lowb.gain_at_s);
		if (crit && lowb.gain_mas > 20000) {
			say("low battery: the battery has gained %u mAh since the first low reading (from the current): the count starts "
			    "again\n", (uint32_t)(lowb.gain_mas / 3600));
			lowb_clear_halt();
		}
	}
	lowb.gain_at_s = now;
	/*
	 * CU-3 (with CR-4's word icebatt_warn2; =0 as c5f20c03): "crit" is worked out before the charging return, so a charging
	 * round of the weak state in which the marks no longer hold ends the count and the 2 % (below); a charging round with the
	 * marks still holding, or with no count running, neither counts nor clears, as before. CU-3-1 (CONFIRM-3): nor does a
	 * charging round with the pack at 3450 mV or less: charging lifts the pack a little above 3300 mV, and a gauge that reads
	 * several points too high must not let those rounds clear the count of the 3.30 V mark (3450 mV: CR-5's leave mark).
	 */
	if (charging && (crit || lowb.crit_n == 0 || !lowb.warn2 || mv <= 3450)) {
		return;
	}
	if (!crit) {
		if (lowb.crit_n != 0) {
			say("low battery: %u %%, %u mV: above the marks again\n", pct, mv);
		}
		lowb_clear_halt();
		return;
	}
	if (lowb.crit_n == 0) {
		lowb.gain_mas = 0;
		lowb.crit_since_s = now;
		say("low battery: %u %%, %u mV on battery power: the shutdown comes after 3 readings and %u s\n", pct, mv, LOWB_HALT_S);
	}
	if (lowb.crit_n < 1000) {
		lowb.crit_n++;
	}
	/*
	 * CR-4 (icebatt_warn2, code default 1; =0 as c5f20c03, 2 % only with the request): macOS is told 2 % from the second low
	 * reading on, so its last warning (below 3 %) comes about 30 s before the shutdown request, not in the same moment.
	 */
	if (lowb.warn2 && lowb.crit_n >= 2 && !lowb.report2) {
		lowb.report2 = true;
		say("low battery: %u %%, %u mV: macOS is told 2 %% (its last warning); the shutdown request follows in about %u s\n", pct,
		    mv, now - lowb.crit_since_s < LOWB_HALT_S ? LOWB_HALT_S - (now - lowb.crit_since_s) : 0);
	}
	if (lowb.crit_n < 3 || now - lowb.crit_since_s < LOWB_HALT_S) {
		return;
	}
	lowb.report2 = true;
	if (lowb.sent_at_s == 0) {
		if (lowb.asked_s != 0 && hakios_iceland_pm_sent() != lowb.sent_base) {
			lowb.sent_at_s = now;           /* the root domain has sent the request to powerd: the 60 s start here */
			say("low battery: powerd has been asked for the shutdown\n");
			return;
		}
		if (lowb.asked_s != 0 && now - lowb.asked_s >= LOWB_FORCE_S) {
			say("low battery: the root domain has not sent the request in %u s: halting from the kernel\n", LOWB_FORCE_S);
			lowb.sent_at_s = now - LOWB_HALT_S;
		} else {
			if (lowb.asked_s == 0) {
				lowb.asked_s = now;
				lowb.sent_base = hakios_iceland_pm_sent();
				say("low battery: %u %%, %u mV: asking for an orderly shutdown; the kernel halts %u s after powerd has been asked, "
				    "if it still runs\n", pct, mv, LOWB_HALT_S);
			}
			if (!hakios_iceland_pm_emergency()) {
				say("low battery: the power root domain is not ready yet\n");
			}
			return;
		}
	}
	if (now - lowb.sent_at_s >= LOWB_HALT_S && lowb.halt_tries < 2) {
		const int howto = lowb.halt_tries == 0 ? RB_HALT : (RB_HALT | RB_QUICK);
		int rc;

		lowb.halt_tries++;
		lowb.sent_at_s = now;
		/* CR-8: the line before the call: a halt that works never returns, so a line after it is missing in exactly the good run */
		say("low battery: still running %u s after the request: halting from the kernel, try %u (flags %#x)%s\n", LOWB_HALT_S,
		    lowb.halt_tries, howto, lowb.halt_tries == 1 && lowb.haltthr ? " in its own thread" : "");
		if (lowb.halt_tries == 1 && lowb.haltthr) {
			thread_t th;

			if (kernel_thread_start(lowb_halt_thread, (void *)(uintptr_t)howto, &th) == KERN_SUCCESS) {
				thread_deallocate(th);
				return;                 /* try 2 from here, 60 s later, if the tablet still runs */
			}
			say("low battery: no thread for try 1: the battery thread makes it\n");
		}
		rc = reboot_kernel(howto, why);
		say("low battery: halt try %u (flags %#x) returned %d\n", lowb.halt_tries, howto, rc);
	}
}

/* ---- a round ----------------------------------------------------------------------------------------------------- */

static void
battery_round(unsigned round)
{
	uint32_t status = 0, online = 0, usb_uv = 0, usb_ua = 0, usb_max = 0, usb_limit = 0, usb_type = 0, adapter = 0;
	uint32_t fcc = 0, chg_type = 0, n;
	bool have_gauge, have_status, have_online, have_v, have_i, have_adapter;
	int32_t now_ma, mean_ma, low, high, in_mw, batt_mw;
	bool ext_real;
	struct redwood_battery_state b;
	const uint32_t *g = gauge;

	lowb_words();
	have_gauge = read_gauge();
	have_status = get_property(OP_BAT_PROPERTY_GET, BATT_STATUS, &status);
	have_online = get_property(OP_USB_PROPERTY_GET, USB_ONLINE, &online);
	if (!have_gauge) {
		lowb_unread();
		say("round %u: no gauge answer (status %s %u, usb online %s %u)\n", round, have_status ? "" : "?", status,
		    have_online ? "" : "?", online);
		return;
	}
	if (lowb.testpct != 0) {
		gauge[3] = lowb.testpct * 100;          /* P123-107 icebatt_testpct: tests only */
	}
	now_ma = -(int32_t)g[1];
	n = mean.n;
	mean_ma = (int32_t)(mean.sum / (int64_t)n);
	low = mean.low;
	high = mean.high;
	mean.sum = 0;
	mean.n = 0;
	icequiet_stat(say, "round %u: gauge (%u bytes): %u.%02u %%, %u mV, %d mA (charging > 0), %d.%u C, full %u mAh, cycles %u, "
	    "health %u %%; status %u%s, usb online %u%s\n", round, gauge_bytes, g[3] / 100, g[3] % 100, g[2],
	    now_ma, (int32_t)g[0] / 10, (uint32_t)((int32_t)g[0] < 0 ? -(int32_t)g[0] : (int32_t)g[0]) % 10, g[6], g[5], g[8],
	    status, have_status ? "" : "?", online,
	    have_online ? "" : "?");
	if (round <= 1) {
		say("gauge words 0-15: %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u %u\n", g[0], g[1], g[2], g[3], g[4], g[5],
		    g[6], g[7], g[8], g[9], g[10], g[11], g[12], g[13], g[14], g[15]);
	}
	/* what the port gives and what the charger may take: gets only */
	have_v = get_property(OP_USB_PROPERTY_GET, USB_VOLT_NOW, &usb_uv);
	have_i = get_property(OP_USB_PROPERTY_GET, USB_CURR_NOW, &usb_ua);
	(void)get_property(OP_USB_PROPERTY_GET, USB_INPUT_CURR_LIMIT, &usb_limit);
	(void)get_property(OP_USB_PROPERTY_GET, USB_CURR_MAX, &usb_max);
	(void)get_property(OP_USB_PROPERTY_GET, USB_TYPE, &usb_type);
	have_adapter = get_property(OP_USB_PROPERTY_GET, USB_ADAP_TYPE, &adapter);
	(void)get_property(OP_BAT_PROPERTY_GET, BATT_CHG_CTRL_LIM, &fcc);
	(void)get_property(OP_BAT_PROPERTY_GET, BATT_CHG_TYPE, &chg_type);
	in_mw = have_v && have_i ? (int32_t)((int64_t)(usb_uv / 1000) * (int32_t)usb_ua / 1000000) : 0;
	batt_mw = (int32_t)((int64_t)mean_ma * g[2] / 1000);
	icequiet_stat(say, "power %u: usb %u mV, %d mA%s (limit %u mA, source max %u mA, type %u, adapter %u) = %d mW in; battery mean "
	    "%d mA of %u samples (%d .. %d) = %d mW; the tablet takes %d mW; charge limit %u mA, charge type %u\n", round,
	    usb_uv / 1000, (int32_t)usb_ua / 1000, have_v && have_i ? "" : " ?", usb_limit / 1000, usb_max / 1000, usb_type,
	    adapter, in_mw, mean_ma, n, low, high, batt_mw, in_mw - batt_mw, fcc / 1000, chg_type);
	if (round <= 3) {
		/*
		 * The firmware's own time estimates (battery properties 19 and 20; Linux reads them as seconds): only
		 * said, to learn whether this firmware answers them and in what unit. The power source's times stay
		 * RedwoodBattery's, from the charge and the mean current (none within 10 mA of zero).
		 */
		uint32_t to_full = 0, to_empty = 0;
		bool have_full = get_property(OP_BAT_PROPERTY_GET, BATT_TTF_AVG, &to_full);
		bool have_empty = get_property(OP_BAT_PROPERTY_GET, BATT_TTE_AVG, &to_empty);

		say("times %u: the firmware's time to full %u%s, to empty %u%s (properties 19, 20, as answered)\n", round, to_full,
		    have_full ? "" : " ?", to_empty, have_empty ? "" : " ?");
	}
	bzero(&b, sizeof(b));
	b.size = sizeof(b);
	b.percent_hundredths = (int32_t)LESSER(g[3], 10000u);
	b.voltage_uv = (int32_t)g[2] * 1000;
	b.current_ua = mean_ma * 1000;
	b.temperature_hundredths = (int32_t)g[0] * 10;
	b.present = 1;
	ext_real = usbh_own_bus() ? 0 : have_online ? (online != 0) : (mean_ma > 0);   /* USBH-B: our own VBUS is no charger */
	b.external = ext_real && !lowb_weak(ext_real, (g[3] + 50) / 100, g[2], mean_ma, now_ma);   /* P123-107: a source that does not carry the load at <= 10 % */
	if (!ext_real) {
		(void)lowb_weak(false, 0, 0, 0, 0);
	}
	lowb_halt(b.external != 0, g[3], g[2], mean_ma, ext_real && (mean_ma > 20 || now_ma >= 600));
	lowb_step(b.external != 0, g[3], g[2], mean_ma);
	b.percent_hundredths = lowb_report(b.percent_hundredths);       /* the countdown shows 2 %: macOS's last warning */
	/* as the owner's Linux driver: the status follows the mean current, with 20 mA either side of 0 as "not charging" */
	b.status = !b.external ? 2 : g[3] >= 10000 ? 4 : mean_ma > 20 ? 1 : mean_ma < -20 ? 2 : 3;
	b.full_uah = (int32_t)g[6] * 1000;
	b.charge_uah = (int32_t)((uint64_t)g[6] * LESSER(g[3], 10000u) / 10);
	b.design_uah = DESIGN_UAH;
	b.cycles = (int32_t)g[5];
	if (b.external) {
		b.usb_type = have_adapter ? (int32_t)usb_type_of(adapter) : 0;
		b.usb_voltage_uv = have_v ? (int32_t)usb_uv : 0;
		b.usb_current_ua = have_i ? (int32_t)usb_ua : 0;
	}
	if (icebat_hlth) {
		/*
		 * K3 R9 (5 Dec), icebat_hlth=1 (built in; icebat_hlth=0 = before: [5] and [6] passed as read, [8] unused):
		 * the gauge's [5] cycles, [6] full charge mAh and [8] health % (the OPLUS gauge read above, battery.c's own
		 * words; which of them this firmware fills is still to be measured on the tablet) are handed on only when
		 * they look like this battery: cycles 1..9999, full 50..110 % of the 13380 mAh design (6690..14718 mAh),
		 * health 1..100 %. A value outside is NOT published (0: RedwoodBattery leaves its key alone) and said. Reads
		 * only: nothing more is asked of the SoCCP than the gauge read it already answers.
		 */
		static uint32_t said_mask = ~0u, said_n;
		uint32_t ok = 0;

		if (g[5] >= 1 && g[5] < 10000) {
			ok |= 1;
		} else {
			b.cycles = 0;
		}
		if ((uint64_t)g[6] * 1000 * 100 >= (uint64_t)DESIGN_UAH * 50 && (uint64_t)g[6] * 1000 * 100 <= (uint64_t)DESIGN_UAH * 110) {
			ok |= 2;
		} else {
			b.full_uah = 0;
			b.charge_uah = 0;
		}
		if (g[8] >= 1 && g[8] <= 100) {
			ok |= 4;
			b.health_pct = (int32_t)g[8];
		}
		if (ok != said_mask && said_n < 16) {
			said_mask = ok;
			said_n++;
			say("icebat_hlth: cycles %u%s, full %u mAh%s, design %u mAh, health %u %%%s\n", g[5],
			    ok & 1 ? "" : " (not published)", g[6], ok & 2 ? "" : " (not published)", (unsigned)(DESIGN_UAH / 1000), g[8],
			    ok & 4 ? "" : " (not published)");
		}
	}
	if (icebat_avg) {
		static int last_external = -1;
		static uint32_t said_r;
		uint32_t n = 0;
		bool change = last_external >= 0 && last_external != ext_real;

		if (change) {
			avg_reset();
		}
		last_external = ext_real;
		b.avg_ua = avg_mean(&n) * 1000;
		b.avg_n = (int32_t)n;
		if (said_r < 8 || change) {
			said_r++;
			say("icebat_avg: round %u: %d mA over %u reading%s of the last %u s (round mean %d mA)%s\n", round,
			    b.avg_ua / 1000, n, n == 1 ? "" : "s", AVG_WINDOW_S, mean_ma,
			    change ? (ext_real ? "; charger attached: window reset" : "; charger removed: window reset") : "");
		}
	}
	redwood_battery_report(&b);
}

/*
 * ---- lane E (24 Nov): iceusbh= TC / DP / VBUS on this channel (bsd/dev/hakios_iceland_usbh.h names every bit) ----------
 * Why w7-usb's usbh0 (20 Nov) saw no Type-C message: (1) its observer read the owner at +4 (the type word): every message
 * was "an owner this does not know (1)" (the three such lines of that run were battery answers; gains1 fixed it), and
 * (2) the SoCCP's port manager sends UCSI only to an OPM that has reset it and enabled notifications (Linux ucsi.c:
 * ucsi_init), and the PAN side only after PAN enable: icetypec=1 only listened, and icetypec=2 never ran on the tablet.
 * Here, with iceusbh's TC bit, the OPM is the UCSI state machine of hakios_iceland_ucsi.h (UniXNU QcomDwc3's, BSD-2-
 * Clause-Patent), run from this thread: the SoCCP's UCSI / PAN messages (and, with VBUS, the battery manager's
 * notifications) are queued by typec_seen() from inside pump() and acted on by usbh_service() between pumps.
 * Messages sent (all of them GLINK requests to the charger firmware on the already open channel; nothing else):
 *   TC   UCSI owner 32779 type 1: read buffer (0x11); write buffer (0x12) with PPM_RESET 0x01,
 *        SET_NOTIFICATION_ENABLE 0x05 (0, then 0xdbe70000), ACK_CC_CI 0x04 (bit 16 change, bit 17 command),
 *        GET_CONNECTOR_STATUS 0x12 (connector 1)
 *   DP   owner 32780 type 1 opcode 0x15: cmd 0x10 PAN enable (once), cmd 0x11 PAN ack (port) after each notification
 *   VBUS owner 32778: type 2 opcode 4 (notification request, as Linux's enable worker); OPLUS sets 0x300: 12 OTG AP
 *        enable = 1 (at start and as the attach retry, at most 3 an attach), 59 boost current = iceusbh_ma, 19 VBUS enable
 *        = 1 / 0, 13 OTG switch = 0 (detach); gets 0x301 / 16 (cable), 0x32 / 0 (USB online), the gauge
 * Linux facts (GPL-2.0, facts only, linux a2e1ea44d3c3): drivers/power/supply/qcom_battmgr.c:116-175 (OPLUS properties
 * and notifications 0x50 OTG enable / 0x51 disable / 0x53 cable), :2006-2018, :3172-3290 (the OTG rules: the boost only
 * after 0x50 -- earlier "wedges the port controller until reboot" --, off with a charger or no cable, the attach retry
 * 3 x 3 s), :583-610 (the notification request); drivers/soc/qcom/pmic_glink_altmode.c:1-80 (PAN messages and layout).
 */
#include <kern/kalloc.h>
#include "hakios_iceland_ucsi.h"
#include "hakios_iceland_usbh.h"

#define USBH_SLOTS      4
#define OPLUS_OTG_AP_ENABLE     12
#define OPLUS_OTG_SWITCH        13
#define OPLUS_CID_STATUS        16
#define OPLUS_OTG_VBUS_ENABLE   19
#define OPLUS_OTG_BOOST_MA      59

static struct usbh_mem {
	struct { uint8_t b[UCSI_KEEP]; uint32_t kept, len; } slot[USBH_SLOTS];
	uint8_t out[UCSI_MAX_MESSAGE];
	struct iceland_ucsi ucsi;
} *usbh;

/*
 * USBH-B (27 Nov 2026): the own-bus guard, piano lenzhang/UniXNU-xiaomipad8pro 8fa81796 (PianoPower ownBus, ChargePolicy.c
 * decide_inner; BSD-2-Clause-Patent; its rule, written here for our battery thread): only with iceusbh 0x80 (+ 0x04 and 0x01,
 * the host role and UCSI), while UCSI says a cable is in and WE are the power source (CONNECTOR_STATUS bit 20: an OTG adapter, a
 * bus-powered device), our own VBUS is no external power: the power source says "battery" (no AC from our own bus) and the
 * charger set-up makes no write. Said once at each change.
 */
static bool
usbh_own_bus(void)
{
	const struct iceland_ucsi *c;
	bool own;

	if (!usbh_apple || usbh == NULL || !(usbh_bits & ICEUSBH_TC)) {
		return false;
	}
	c = &usbh->ucsi;
	own = iceusbh_own_bus(1, c->status_valid && c->state != UCSI_FAILED, c->connected, c->source) != 0;
	if (own != usbh_own_said) {
		say("iceusbh: own-bus guard %s\n", own ? "ON: we source VBUS, battery power, no charger write" : "off");
		usbh_own_said = own;
	}
	return own;
}
/*
 * S16 K6 DK-04, icebatt_pd9any (code default 1; =0 off): UCSI says a PD contract (CONNECTOR_STATUS bits 18:16 power operation mode 3)
 * with a partner we SINK from (power direction 0, bit 20): the charger_plan treats such a source as PD even when the firmware's adapter
 * word says SDP / BrickID (hakios_iceland_charger_plan.h). 9 V fixed only: no PPS request and nothing above 9 V is added anywhere.
 */
static bool
usbh_pd_contract(void)
{
	static int word = -1;
	static bool said;
	const struct iceland_ucsi *c;
	bool pd;

	if (word < 0) {
		uint32_t w = 1;

		(void)PE_parse_boot_argn("icebatt_pd9any", &w, sizeof(w));
		word = w != 0;
	}
	if (word != 1 || usbh == NULL || !(usbh_bits & ICEUSBH_TC)) {
		return false;
	}
	c = &usbh->ucsi;
	pd = c->status_valid && c->state != UCSI_FAILED && c->connected && c->source == 0 && c->opmode == 3;
	if (pd && !said) {
		say("iceusbh: pd9any: UCSI reports a PD contract (we sink, RDO %#x): SDP / BrickID is planned as PD (9 V fixed, no PPS)\n", c->rdo);
	}
	said = pd;
	return pd;
}
static uint32_t usbh_head, usbh_tail, usbh_lost, usbh_busy, usbh_ticks, usbh_restarts, usbh_said_gen = ~0u, usbh_said_status;
static uint32_t usbh_ev_gen = ~0u, usbh_ev_status;     /* R5 A2: the last UCSI status handed on at once */
static uint32_t usbh_notif;             /* VBUS: battery manager notifications seen (bits: 0 OTG enable, 1 disable, 2 cable) */
/* Track B4 (OPPO-Pad-Mini PR #130, opt-in icebatt_slppoll=<ms>, default 0): dark-unplugged routine SOCCP notif throttle */
static uint32_t slppoll_ms, slppoll_throttled;
static uint64_t slppoll_last_us;
static bool slppoll_dark_unplugged;
static uint64_t usbh_last_rx;
static struct {
	uint32_t ma, limit_s, on_s, retries;
	bool started, on, sourcing, released, refused;
	/* USBH-D (iceusbh 0x100): when the rule runs next (0: only the 5 s tick), the boost time counted in ms, the last attach
	 * retry, and the one bus check 1 s after the boost */
	uint64_t due_ms, last_ms, retry_ms, check_ms;
	uint32_t on_ms;
} vb;

/* USBH-D: the rule soon (no later than `ms` from now); 0x100 only */
static void usbh_vbus_kick(uint32_t ms);

static uint64_t
usbh_ms(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000000;
}

static void
usbh_vbus_kick(uint32_t ms)
{
	uint64_t at;

	if (!(usbh_bits & ICEUSBH_VBUSNOW) || !(usbh_bits & ICEUSBH_VBUS)) {
		return;
	}
	at = usbh_ms() + ms;
	if (vb.due_ms == 0 || at < vb.due_ms) {
		vb.due_ms = at;
	}
}

/* from typec_seen(), inside pump(): a message of the UCSI or PAN owner, or a battery manager notification, kept */
static bool
usbh_queue(const uint8_t *p, uint32_t n, uint32_t owner, uint32_t type, uint32_t opcode)
{
	if (usbh == NULL) {
		return false;
	}
	if (owner == 32778u) {
		if (!(usbh_bits & ICEUSBH_VBUS) || type != 2 || opcode != 7 || n < 16) {
			return false;
		}
		uint32_t code = p[12];

		if (slppoll_ms != 0u && slppoll_dark_unplugged && (code == 0x80u || code == 0x30u || code == 0x81u)) {
			uint64_t ns = 0;
			absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
			const uint64_t now = ns / 1000ULL;
			if (slppoll_last_us != 0u && now - slppoll_last_us < (uint64_t)slppoll_ms * 1000ULL) {
				slppoll_throttled++;
				return true;
			}
			slppoll_last_us = now;
		}
		usbh_notif |= code == 0x50 ? 1u : code == 0x51 ? 2u : code == 0x53 ? 4u : 0u;
		if (code == 0x50) {
			vb.sourcing = true;
		} else if (code == 0x51) {
			vb.sourcing = false;
		}
		/* USBH-D (0x100): qcom_battmgr_oplus_notification(), 9045ca65 qcom_battmgr.c:2012-2035: the attach work at once
		 * on OTG enable, 500 ms (OPLUS_CID_GRACE_MS) after OTG disable or a cable event */
		if (code == 0x50 || code == 0x51 || code == 0x53) {
			usbh_vbus_kick(code == 0x50 ? 0 : 500);
		}
		return true;
	}
	if ((owner == 32779u && !(usbh_bits & ICEUSBH_TC)) || (owner == 32780u && !(usbh_bits & ICEUSBH_DP))) {
		return false;
	}
	if (usbh_head - usbh_tail >= USBH_SLOTS) {
		usbh_lost++;
		return true;
	}
	struct usbh_mem *m = usbh;
	uint32_t s = usbh_head % USBH_SLOTS, k = n < UCSI_KEEP ? n : UCSI_KEEP;

	memcpy(m->slot[s].b, p, k);
	m->slot[s].kept = k;
	m->slot[s].len = n;
	usbh_head++;
	(void)opcode;
	return true;
}

static void
usbh_send(uint32_t n)
{
	if (n != 0 && !glink_send(usbh->out, n)) {
		say("iceusbh: no intent (%u B)\n", n);
	}
}

static void
usbh_pan(const uint8_t *p, uint32_t n)
{
	uint32_t opcode = ucsi_get32(p + 8);

	/*
	 * DP4 (30 Nov 2026): Linux takes the opcode's low byte and the SVID from its high half (linux a2e1ea44d3c3
	 * drivers/soc/qcom/pmic_glink_altmode.c:585-586, facts only), so a DisplayPort notification arrives as 0xff010016 and
	 * the exact compare below dropped it unseen and unacknowledged. With icedp 0x01 the low byte decides and the
	 * notification is acknowledged as Linux does; without it, the exact compare as before.
	 */
	if ((hakios_iceland_dp_pan_on ? (opcode & 0xffu) : opcode) != 0x16 || n < 12 + 16) {
		return;
	}
	/* struct usbc_notify: port, orientation, mux (0 none, 1 USB3, 2 DP 4 lanes, 3 USB3 + DP), res, vid, svid, dp byte */
	say("iceusbh: pan port %u orient %u mux %u vid %04x svid %04x pin %u hpd %u irq %u\n", p[12], p[13], p[14],
	    p[16] | p[17] << 8, p[18] | p[19] << 8, p[20] & 0x3f, (p[20] >> 6) & 1, p[20] >> 7);
	/* DOCK1: DP alt mode on the plug (SVID ff01, mux 2 or 3) for usbcon.c ss_up (iceusbh_dock: USB 2 only); read only.
	 * DPX item 3: the mux itself (2 DP on 4 lanes, 3 USB3 + DP on 2), for iceusbh_ss_dp's USB3 beside DP; 0 none */
	hakios_iceland_usbh_pan_dp = ((p[18] | p[19] << 8) == 0xff01u && (p[14] == 2 || p[14] == 3)) ? p[14] : 0u;
	const uint32_t ack[6] = { 32780u, 1, 0x15, 0x11, p[12], 0 };

	if (!glink_send(ack, sizeof(ack))) {
		say("iceusbh: no intent (%u B)\n", (uint32_t)sizeof(ack));
	}
}

/*
 * INST17R6 S19-36, iceucsi_ppmwait (code default 1; =0 off = UCSI starts at the channel's open, as before). UCSI's first command
 * (PPM_RESET on owner 32779) went out at the channel's open, before the battery manager's (owner 32778) first refresh had read the
 * contract the bootloader handed over. Now the start waits for that first refresh, at least 250 ms and at most 1500 ms after the
 * open. Method: UniXNU/UniXNU-sheng PR #193 package/ShengBattery.cpp (BSD-2-Clause-Patent; open, not run on Darwin): the same
 * floor and fallback. Ours: the refresh is battery_round(1) of this thread; while the start is held the VBUS rule holds too
 * (usbh_vbus), so the r5 dock fix (icebatt_otgfast: no wait without a fresh status) cannot put VBUS out into a dock whose charger
 * UCSI has not been asked about yet. The PD 9 V request is not touched.
 */
static void
usbh_ppm_check(void)
{
	const uint64_t el = usbh_ms() - usbh_ppm_at;

	if (el < 250 || (!usbh_batt_refreshed && el < 1500)) {
		return;
	}
	usbh_ppm_pending = false;
	say("iceucsi_ppmwait: PPM_RESET after %llu ms (%s)\n", el, usbh_batt_refreshed ? "the first battmgr refresh is done" :
	    "the 1500 ms fallback");
	usbh_last_rx = usbh_ms();
	usbh_send(ucsi_start(&usbh->ucsi, usbh->out));
}

/* between pumps (wait_pumping): the queued messages, the UCSI poll every 20 ms and its 2 s watchdog */
static void
usbh_service(void)
{
	struct usbh_mem *m = usbh;

	if (m == NULL || usbh_busy) {
		return;
	}
	usbh_busy = 1;
	if (usbh_ppm_pending) {
		usbh_ppm_check();
	}
	while (usbh_tail != usbh_head) {
		uint32_t s = usbh_tail % USBH_SLOTS;

		usbh_tail++;
		usbh_last_rx = usbh_ms();
		if (ucsi_get32(m->slot[s].b) == 32780u) {
			usbh_pan(m->slot[s].b, m->slot[s].len);
		} else {
			usbh_send(ucsi_receive(&m->ucsi, m->slot[s].b, m->slot[s].kept, m->slot[s].len, m->out));
		}
	}
	/*
	 * R5 A2 (16 Dec 2026), iceusb_ucsiev (code default 1; =0 off = the 5 s tick alone): a new UCSI connector status goes to the
	 * USB thread and the VBUS rule at once, not at the next 5 s tick (the host session ended up to 5 s after the unplug, the boost
	 * waited up to 3 s for a status that had already come). Method: UniXNU/sheng QcomUcsi.h:61-130 (BSD-2-Clause-Patent): the
	 * role follows every status read, a not-connected one ends the session, and the connection generation de-duplicates (the gate
	 * in usbcon.c keeps its own generation rule). Said once per status.
	 */
	if ((usbh_bits & ICEUSBH_TC) && m->ucsi.status_valid && m->ucsi.state != UCSI_FAILED &&
	    (m->ucsi.generation != usbh_ev_gen || m->ucsi.status != usbh_ev_status)) {
		static int ev_word = -1;

		if (ev_word < 0) {
			uint32_t w = 1;

			(void)PE_parse_boot_argn("iceusb_ucsiev", &w, sizeof(w));
			ev_word = w != 0;
		}
		usbh_ev_gen = m->ucsi.generation;
		usbh_ev_status = m->ucsi.status;
		if (ev_word == 1) {
			hakios_iceland_usbh_cable(ucsi_wants_host(&m->ucsi), m->ucsi.partner, m->ucsi.generation,
			    m->ucsi.connected ? m->ucsi.source : -1);
			usbh_vbus_kick(0);
			say("iceusbh: ucsi event: gen %u con %u partner %u src %d mode %u: to the USB thread and the VBUS rule at once\n",
			    m->ucsi.generation, m->ucsi.connected, m->ucsi.partner, m->ucsi.connected ? m->ucsi.source : -1,
			    m->ucsi.opmode);
		}
	}
	if ((usbh_bits & ICEUSBH_TC) && m->ucsi.state != UCSI_IDLE && (++usbh_ticks & 1) == 0) {
		if (m->ucsi.state != UCSI_READY && m->ucsi.state != UCSI_FAILED && !m->ucsi.polling &&
		    usbh_ms() - usbh_last_rx > 2000) {
			m->ucsi.polling = 1;                    /* an answer lost (queue full, or never sent): read again */
			usbh_last_rx = usbh_ms();
		}
		usbh_send(ucsi_tick(&m->ucsi, m->out));
	}
	usbh_busy = 0;
}

/* the channel is open: the OPM and PAN starts */
static void
usbh_start(void)
{
	static const uint32_t pan_en[6] = { 32780u, 1, 0x15, 0x10, 0, 0 };
	static const uint32_t notif_req[7] = { OWNER_BATTMGR, 2, 4, 0, 0, 0, 0 };

	usbh = kalloc_data(sizeof(*usbh), Z_WAITOK | Z_ZERO);
	if (usbh == NULL) {
		say("iceusbh: no memory\n");
		return;
	}
	say("iceusbh: %#x on the channel\n", usbh_bits);
	if (usbh_bits & ICEUSBH_TC) {
		uint32_t w = 1;

		(void)PE_parse_boot_argn("iceucsi_ppmwait", &w, sizeof(w));
		usbh_last_rx = usbh_ms();
		if (w != 0) {
			usbh_ppm_pending = true;
			usbh_ppm_at = usbh_ms();
			say("iceucsi_ppmwait=1: UCSI's PPM_RESET waits for the first battmgr refresh (250 ms floor, 1500 ms fallback); iceucsi_ppmwait=0 starts it now\n");
		} else {
			usbh_send(ucsi_start(&usbh->ucsi, usbh->out));
		}
	}
	if ((usbh_bits & ICEUSBH_DP) && !glink_send(pan_en, sizeof(pan_en))) {
		say("iceusbh: no intent (%u B)\n", (uint32_t)sizeof(pan_en));
	}
	if ((usbh_bits & ICEUSBH_VBUS) && !glink_send(notif_req, sizeof(notif_req))) {
		say("iceusbh: no intent (%u B)\n", (uint32_t)sizeof(notif_req));
	}
	wait_pumping(1000);
}

static void usbh_vbus(void);

/* USBH-D (0x100): the VBUS rule now when it is due (a firmware notification, the 2 s attach poll, the 1 s bus check) */
static void
usbh_vbus_due(void)
{
	if ((usbh_bits & ICEUSBH_VBUSNOW) && vb.started && vb.due_ms != 0 && usbh_ms() >= vb.due_ms) {
		usbh_vbus();
	}
}

/* VBUS out, every 5 s: every rule of the header; any doubt -> off */
static void
usbh_vbus(void)
{
	static uint32_t said_s = ~0u;
	uint32_t cid = 0, online = 1, mv, soc, bus_uv = ~0u, bus_ua = ~0u;
	int32_t dc;
	bool have, ok;
	const bool now_bits = (usbh_bits & ICEUSBH_VBUSNOW) != 0;    /* USBH-D */
	const uint64_t t = usbh_ms();

	if (!vb.started) {
		vb.started = true;
		vb.ma = 2000;                   /* R5 A1: the owner's Linux asks 2000 mA before VBUS_ENABLE; iceusbh_ma=500 is the earlier default */
		/*
		 * P123-98: no time limit by default (0). An unpowered dock, stick or keyboard lost its power after 1200 s (16 Dec,
		 * "1200/1200 s ... bus 3 mV"). Every other guard of iceusbh_vbus_ok stays (3600 mV, 15 %, 0..45 C, no charger, no
		 * refusal), checked every 2 to 5 s. Our own Linux on this tablet has no time limit either (qcom_battmgr.c, GPL-2.0, fact only).
		 * iceusbh_vbus_s=1200 on a line is the old 20 minutes. With no limit the progress line comes every 10 minutes, not every minute.
		 */
		vb.limit_s = 0;
		PE_parse_boot_argn("iceusbh_ma", &vb.ma, sizeof(vb.ma));
		PE_parse_boot_argn("iceusbh_vbus_s", &vb.limit_s, sizeof(vb.limit_s));
		vb.ma = vb.ma < 100 ? 100 : vb.ma > 2000 ? 2000 : vb.ma;   /* (the owner's Linux asks 2000) */
		vb.limit_s = vb.limit_s > 3600 ? 3600 : vb.limit_s;
		(void)set_property(OP_OPLUS_SET, OPLUS_OTG_AP_ENABLE, 1, "otg ap");
	}
	have = get_property(OP_OPLUS_GET, OPLUS_CID_STATUS, &cid) && get_property(OP_USB_PROPERTY_GET, USB_ONLINE, &online);
	have = read_gauge() && have;
	mv = gauge[2];
	soc = gauge[3] / 100;
	dc = (int32_t)gauge[0] / 10;
	{
		struct iceusbh_vbus_in in = {
			.have = have, .cid = (int)cid, .online = (int)online, .sourcing = vb.sourcing, .refused = vb.refused,
			/* a computer or a charger on the other end (UCSI DFP): never */
			.partner_dfp = (usbh_bits & ICEUSBH_TC) && usbh->ucsi.status_valid && usbh->ucsi.connected &&
		            usbh->ucsi.partner == UCSI_PARTNER_DFP,
			.mv = (int)mv, .soc = (int)soc, .deg_c = dc, .on_s = vb.on_s, .limit_s = vb.limit_s,
		};

		ok = iceusbh_vbus_ok(&in);
		/*
		 * S16 K6 DK-03 (15 Dec 2026), icebatt_otgwait (code default 1; =0 off = the rule as before): VBUS out only after UCSI has said we are
		 * the source of a partner that is not a DFP. dock1 (13 Dec) wrote "boost ma" / "vbus on" at 304.26, 160 ms BEFORE UCSI's first
		 * connector status (304.42: partner 4, source 1): a dock with its charger connected sinks, and the tablet powered it instead.
		 * Method: yzddmr6 0aacd48 (BSD-2-Clause-Patent: the OTG boost waits for the port manager's own sink-only answer); here the
		 * answer is our UCSI state's CONNECTOR_STATUS power direction (c->source, 1 we source / 0 we sink / -1 unknown) with a
		 * fresh, connected status. Waits at most 3 s from the first cable reading (a UCSI that never answers: the rule as before),
		 * never with UCSI off (no TC bit). Lines "iceusbh: otgwait: ...".
		 */
		static uint64_t otgw_since;
		static int otgw_word = -1;
		static bool otgw_said;

		if (otgw_word < 0) {
			uint32_t w = 1;

			(void)PE_parse_boot_argn("icebatt_otgwait", &w, sizeof(w));
			otgw_word = w != 0;
		}
		if (!have || cid != 1) {
			otgw_since = 0;
			otgw_said = false;
		} else if (otgw_since == 0) {
			otgw_since = t != 0 ? t : 1;
		}
		if (otgw_word == 1 && ok && !vb.on && (usbh_bits & ICEUSBH_TC) && usbh != NULL) {
			const struct iceland_ucsi *uc = &usbh->ucsi;
			const bool fresh = uc->status_valid && uc->state != UCSI_FAILED && uc->connected;
			/*
			 * S16 K6 C1-05 (icebatt_ucsiinit, code default 1; =0 off): the first connector status comes out of the start-up order
			 * our UCSI client already runs (reset, enable, ACK, status, ACK change: hakios_iceland_ucsi.h; the same order as Linux's
			 * ucsi_init, tb710fu QcomUcsi.h 2f19e4f4da method). So no new commands are sent; what changes is the wait: while that start-up
			 * is still running (not idle, not ready, not failed) the boost waits up to 10 s, not 3 s, so no VBUS write precedes the
			 * first status (dock1: "WRITE boost" 160 ms before it). A ready or failed UCSI keeps the 3 s as DK-03 has it.
			 */
			static int uinit_word = -1;
			bool starting;
			uint64_t wait_ms = 3000;

			if (uinit_word < 0) {
				uint32_t w = 1;

				(void)PE_parse_boot_argn("icebatt_ucsiinit", &w, sizeof(w));
				uinit_word = w != 0;
			}
			starting = uc->state != UCSI_IDLE && uc->state != UCSI_READY && uc->state != UCSI_FAILED;
			if (uinit_word == 1 && starting) {
				wait_ms = 10000;
			}
			const bool waited = otgw_since != 0 && t - otgw_since >= wait_ms;

			/*
			 * R5 A1/A2 (16 Dec 2026), icebatt_otgfast (code default 1; =0 off = the wait and the veto exactly as before): an
			 * unpowered dock never entered DP alt mode in cdock6 (PAN only ff00 mux 1, "mode 1 rdo 0") because VBUS came only
			 * after the wait above. Method: the owner's Linux (qcom_battmgr.c, GPL-2.0, facts only) switches the boost on at
			 * the firmware's own 0x50 with no UCSI gate and 0 ms delay; UniXNU/sheng (BSD-2-Clause-Patent) has no VBUS wait or
			 * veto at all (the DSP owns the power role). So here: a fresh UCSI status with a connected sink partner (UFP, or
			 * cable + UFP), no power contract (power operation mode 0 default / 1 USB, no PD, no Type-C current) and the power
			 * direction "we sink" is an unpowered dock: nothing feeds us, so no wait. And "we sink" alone is no veto any more
			 * (a snapshot taken at the attach, before the firmware's source decision, said so and blocked VBUS for good): only
			 * "we sink" WITH a contract (mode >= 2, a charger in the dock) keeps the veto and the wait of DK-03.
			 */
			static int fast_word = -1;

			if (fast_word < 0) {
				uint32_t w = 1;

				(void)PE_parse_boot_argn("icebatt_otgfast", &w, sizeof(w));
				fast_word = w != 0;
			}
			if (fast_word == 1) {
				/* the one case that holds VBUS: a FRESH status with a real contract in which we sink (the dock's charger is in).
				 * Everything else -- no fresh status (cdock6: "UCSI has no fresh status, source -1"), source 1, source 0 with no
				 * contract (opmode <= 1) -- is acted on at once: no wait, no veto, no UCSI answer needed. */
				if (fresh && uc->source == 0 && uc->opmode >= 2) {
					ok = 0;
					if (!otgw_said) {
						otgw_said = true;
						say("iceusbh: otgfast: UCSI fresh, source 0, opmode %d, rdo %#x: a contract we sink from: no VBUS\n",
						    uc->opmode, uc->rdo);
					}
				} else if (!otgw_said) {
					otgw_said = true;
					say("iceusbh: otgfast: UCSI %s, source %d, opmode %d, rdo %#x, partner %d: VBUS now\n",
					    fresh ? "fresh" : "none", fresh ? uc->source : -1, fresh ? uc->opmode : -1, fresh ? uc->rdo : 0u,
					    fresh ? (int)uc->partner : -1);
				}
			} else if (fresh && uc->source == 1) {
				if (!otgw_said) {
					otgw_said = true;
					say("iceusbh: otgwait: UCSI says we source (partner %d): the boost may start\n", (int)uc->partner);
				}
			} else if (!waited) {
				ok = 0;
				if (!otgw_said) {
					otgw_said = true;
					say("iceusbh: otgwait: no VBUS yet (UCSI %s, source %d): waiting for it, at most 3 s\n",
					    fresh ? "answered" : "has no fresh status", fresh ? uc->source : -1);
				}
			} else if (!otgw_said) {
				otgw_said = true;
				say("iceusbh: otgwait: 3 s without UCSI saying we source (status %s, source %d): the rule as before\n",
				    fresh ? "fresh" : "none", fresh ? uc->source : -1);
				if (fresh && uc->source == 0) {
					ok = 0;         /* UCSI says we SINK (a dock with a charger): never source it */
				}
			}
			if (fast_word != 1 && fresh && uc->source == 0) {
				ok = 0;                 /* a sink: the charger is in, the power flows to us */
			}
		}
	}
	if (ok && usbh_ppm_pending) {
		ok = 0;         /* INST17R6 S19-36: UCSI has not been started yet (iceucsi_ppmwait): the rule waits for it, at most 1500 ms */
	}
	if (ok && !vb.on) {
		vb.on = set_property(OP_OPLUS_SET, OPLUS_OTG_BOOST_MA, vb.ma, "boost ma") &&
		    set_property(OP_OPLUS_SET, OPLUS_OTG_VBUS_ENABLE, 1, "vbus on");
		vb.refused = !vb.on;
		vb.released = false;
		if (vb.on && now_bits) {
			vb.check_ms = t + 1000; /* USBH-D: what the bus says 1 s later */
			vb.on_ms = vb.on_s * 1000;
		}
	} else if (!ok && vb.on) {
		(void)set_property(OP_OPLUS_SET, OPLUS_OTG_VBUS_ENABLE, 0, "vbus off");
		vb.on = false;
	}
	if (vb.on && now_bits) {
		/* USBH-D: the boost time from the clock (the rule runs more often than every 5 s) */
		vb.on_ms += vb.last_ms != 0 && t - vb.last_ms < 60000 ? (uint32_t)(t - vb.last_ms) : 0;
		vb.on_s = vb.on_ms / 1000;
	} else if (vb.on) {
		vb.on_s += 5;
	}
	vb.last_ms = t;
	if (have && cid != 1) {
		vb.on_s = 0;
		vb.on_ms = 0;
		said_s = ~0u;
		vb.retries = 0;
		vb.refused = false;
		vb.sourcing = false;
		if (!vb.released) {             /* (the firmware keeps an earlier kernel's boost: Linux releases it at no cable) */
			(void)set_property(OP_OPLUS_SET, OPLUS_OTG_VBUS_ENABLE, 0, "vbus off");
			(void)set_property(OP_OPLUS_SET, OPLUS_OTG_SWITCH, 0, "otg switch");
			vb.released = true;
		}
	} else if (have && online == 0 && !vb.sourcing && vb.retries < 3 && (!now_bits || t - vb.retry_ms >= 3000)) {
		vb.retries++;                   /* the firmware's source attach again (Linux: 3 times, 3 s apart) */
		vb.retry_ms = t;
		(void)set_property(OP_OPLUS_SET, OPLUS_OTG_AP_ENABLE, 1, "otg ap");
	}
	if (now_bits) {
		/* USBH-D: the bus as the firmware measures it (Fedora's qcom-battmgr-usb voltage_now / current_now); reads only */
		if (!get_property(OP_USB_PROPERTY_GET, USB_VOLT_NOW, &bus_uv)) {
			bus_uv = ~0u;
		}
		if (!get_property(OP_USB_PROPERTY_GET, USB_CURR_NOW, &bus_ua)) {
			bus_ua = ~0u;
		}
		if (vb.check_ms != 0 && t >= vb.check_ms && vb.on) {
			vb.check_ms = 0;
			say("iceusbh: vbus check 1 s after the boost: bus %d mV %d mA (Fedora hosting: 5079 mV)\n",
			    bus_uv == ~0u ? -1 : (int)(bus_uv / 1000), bus_ua == ~0u ? -1 : (int32_t)bus_ua / 1000);
		}
		/* qcom_battmgr_oplus_cid_work's next run (9045ca65 qcom_battmgr.c:3133-3161): 2 s while a cable is in and
		 * nothing charges, sooner for the next attach retry; otherwise the 5 s tick alone */
		vb.due_ms = 0;
		if (vb.check_ms != 0 && vb.on) {
			usbh_vbus_kick(vb.check_ms > t ? (uint32_t)(vb.check_ms - t) : 0);
		}
		if (have && cid == 1 && online == 0) {
			usbh_vbus_kick(!vb.sourcing && vb.retries < 3 ? 3000 : 2000);
		}
	}
	{
		static uint32_t said = ~0u;
		uint32_t now = (uint32_t)vb.on | cid << 1 | online << 3 | (uint32_t)vb.sourcing << 5 | usbh_notif << 6 |
		    (uint32_t)vb.refused << 10;

		if (now != said || (vb.on && vb.on_s / (vb.limit_s == 0 ? 600 : 60) != said_s)) {
			said = now;
			said_s = vb.on_s / (vb.limit_s == 0 ? 600 : 60);
			if (now_bits) {
				say("iceusbh: vbus %u cid %u on %u src %u n %x ref %u %u mV %u%% %d C %u/%u s %u mA; bus %d mV %d mA\n",
				    vb.on, cid, online, vb.sourcing, usbh_notif, vb.refused, mv, soc, dc, vb.on_s, vb.limit_s, vb.ma,
				    bus_uv == ~0u ? -1 : (int)(bus_uv / 1000), bus_ua == ~0u ? -1 : (int32_t)bus_ua / 1000);
			} else {
				say("iceusbh: vbus %u cid %u on %u src %u n %x ref %u %u mV %u%% %d C %u/%u s %u mA\n", vb.on, cid,
				    online, vb.sourcing, usbh_notif, vb.refused, mv, soc, dc, vb.on_s, vb.limit_s, vb.ma);
			}
		}
	}
}

/* every 5 s of the battery thread */
static void
usbh_tick5(void)
{
	struct iceland_ucsi *c;

	if (usbh == NULL) {
		return;
	}
	c = &usbh->ucsi;
	if (usbh_bits & ICEUSBH_TC) {
		if (c->state == UCSI_FAILED && usbh_restarts < 3) {
			say("iceusbh: ucsi failed (cci %08x), restart\n", c->cci);
			usbh_restarts++;
			usbh_last_rx = usbh_ms();
			usbh_send(ucsi_start(c, usbh->out));
		} else if (c->status_valid && (c->generation != usbh_said_gen || c->status != usbh_said_status)) {
			say("iceusbh: tc v%x gen %u con %u partner %u usb %u src %u mode %u rdo %08x chg %u err %u lost %u\n",
			    c->version, c->generation, c->connected, c->partner, c->usb, c->source, c->opmode, c->rdo, c->changes,
			    c->errors, usbh_lost);
			usbh_said_gen = c->generation;
			usbh_said_status = c->status;
		}
		hakios_iceland_usbh_cable(ucsi_wants_host(c), c->partner, c->generation,
		    c->status_valid && c->state != UCSI_FAILED && c->connected ? c->source : -1);
	}
	if (usbh_bits & ICEUSBH_VBUS) {
		usbh_vbus();
	}
}

/* ---- all of it together ---------------------------------------------------------------------------------------- */

extern int hakios_iceland_backlight_dark(void);        /* PWR EL-P5 (hakios_iceland_backlight.c) */
extern bool native_legacy_display_dark(void);           /* gains1 P1 (iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp) */

static void
icebatt_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t stage = (uint32_t)(uintptr_t)parameter, size = 0, every_s = 30, load_s = 0, waited_s = 0;
	uint32_t dark_s = 0, dark_w = 0;
	bool was_dark = false;

	/*
	 * PWR EL-P5 (30 Nov 2026), icebatt_dark=S (default 0: the gauge every 5 s as before): while the panel is dark
	 * (hakios_iceland_backlight_dark: the idle timer or the display sleep, or macOS's own display off,
	 * native_legacy_display_dark) the gauge between the rounds is read every S s (5..3600; S >= icebatt_s leaves only the
	 * rounds' own reads), and the charger poll that follows each read with it. Not while a 9 V request is in force
	 * (chg.ours_9v: PD 9 V stays exactly as it is, owner rule); the rounds, their charger poll and every guard stay as they
	 * are. Back to 5 s at once when the panel lights. Source: elden d101d44 ChargePoll (BSD-2-Clause-Patent; 5 s lit, 30 s
	 * dark). Sheng: none. One line at each change: "icebatt: dark 1|0".
	 */
	PE_parse_boot_argn("icebatt_dark", &dark_s, sizeof(dark_s));
	dark_s = dark_s < 5 || dark_s > 3600 ? 0 : dark_s;
	PE_parse_boot_argn("icebatt_slppoll", &slppoll_ms, sizeof(slppoll_ms));
	if (slppoll_ms != 0u) {
		if (slppoll_ms < 5000u) {
			slppoll_ms = 5000u;
		} else if (slppoll_ms > 300000u) {
			slppoll_ms = 300000u;
		}
		if (dark_s == 0u) {
			dark_s = slppoll_ms / 1000u;
		}
		say("icebatt_slppoll=%u ms (dark-unplugged SOCCP routine notif throttle active)\n", slppoll_ms);
	}
	PE_parse_boot_argn("icebatt_s", &every_s, sizeof(every_s));
	if (every_s < 5 || every_s > 3600) {
		every_s = 30;
	}
	every_s -= every_s % 5;
	PE_parse_boot_argn("icebatt_load", &load_s, sizeof(load_s));
	{
		/* K3 R9 / R11 (built in =1; name=0 on a line = before). Said before the RAM check, so QEMU shows it too. */
		uint32_t h = 0, a = 0;

		(void)PE_parse_boot_argn("icebat_hlth", &h, sizeof(h));
		(void)PE_parse_boot_argn("icebat_avg", &a, sizeof(a));
		icebat_hlth = h != 0;
		icebat_avg = a != 0;
		if (icebat_hlth || icebat_avg) {
			say("words: icebat_hlth=%u icebat_avg=%u\n", (unsigned)icebat_hlth, (unsigned)icebat_avg);
		}
	}
	(void)PE_parse_boot_argn("iceusbh", &usbh_bits, sizeof(usbh_bits));
	usbh_apple = (usbh_bits & ICEUSBH_APPLE) && (usbh_bits & ICEUSBH_HOST);   /* USBH-B: the own-bus guard's word */
	usbh_bits &= ICEUSBH_TC | ICEUSBH_DP | ICEUSBH_VBUS | ICEUSBH_VBUSNOW;   /* (this thread's bits; VBUS needs the rounds: icebatt>=4) */
	if (stage < 4) {
		usbh_bits &= ~ICEUSBH_VBUS;
	}
	if (!(usbh_bits & ICEUSBH_VBUS)) {
		usbh_bits &= ~ICEUSBH_VBUSNOW;          /* USBH-D: 0x100 only with the VBUS rule */
	}
	sleep_ms(3000);
	if (kernel_memory(SMEM_PHYS, SMEM_SIZE)) {
		say("stage %u: %#lx is kernel RAM here: not mapped\n", stage, SMEM_PHYS);
		return;
	}
	smem = ml_io_map(SMEM_PHYS, SMEM_SIZE);
	if (smem == 0) {
		say("cannot map the shared memory\n");
		return;
	}
	say("stage %u: shared memory %#lx (%#x bytes)\n", stage, SMEM_PHYS, SMEM_SIZE);
	if (!find_partition()) {
		return;
	}
	(void)find_item(0, &size, true);
	desc = find_item(ITEM_GLINK_DESCRIPTOR, &size, false);
	if (desc == 0 || size != 32) {
		say("GLINK's descriptor (item %u) is not there (or %u bytes): Linux would allocate it; not done here\n",
		    ITEM_GLINK_DESCRIPTOR, size);
		return;
	}
	ours = find_item(ITEM_GLINK_OUR_QUEUE, &ours_size, false);
	theirs = find_item(ITEM_GLINK_THEIR_QUEUE, &theirs_size, false);
	say("GLINK descriptor at %#lx: our queue tail %#x head %#x, theirs tail %#x head %#x; our queue %#lx (%u bytes), "
	    "theirs %#lx (%u bytes)\n", SMEM_PHYS + desc, word(desc + D_OUR_TAIL), word(desc + D_OUR_HEAD),
	    word(desc + D_THEIR_TAIL), word(desc + D_THEIR_HEAD), SMEM_PHYS + ours, ours_size, SMEM_PHYS + theirs,
	    theirs_size);
	if (ours == 0 || theirs == 0 || ours_size < 1024 || theirs_size < 1024 || (ours_size & 7) || (theirs_size & 7)) {
		say("the queues are not usable: stopping\n");
		return;
	}
	if (stage < 2) {
		return;
	}
	{
		uint32_t avail = waiting(), off = 0;

		say("the SoCCP's queue holds %u bytes not read by anybody\n", avail);
		for (unsigned n = 0; n < 8 && off + 8 <= avail; n++) {
			struct gmsg m;

			gpeek(&m, off, sizeof(m));
			say("  waiting %u at +%u: %s %u %#x\n", n, off, gname(m.command), m.param1, m.param2);
			if (m.command == G_OPEN) {
				off += (uint32_t)(sizeof(m) + m.param2 + 7) & ~7u;
			} else if (m.command == G_INTENT) {
				off += (uint32_t)(sizeof(m) + 8 * m.param2 + 7) & ~7u;
			} else if (m.command == G_DATA || m.command == G_DATA_MORE) {
				uint32_t dw[2];

				gpeek(dw, off + 8, 8);
				off += (16 + dw[0] + 7) & ~7u;
			} else {
				off += 8;
			}
		}
	}
	if (stage < 3) {
		return;
	}
	ipcc = ml_io_map(IPCC_PHYS, 0x1000);
	say("GLINK: their tail and our head set to 0 (as Linux's attach), then version 1 with intent reuse\n");
	poke(desc + D_THEIR_TAIL, 0);
	poke(desc + D_OUR_HEAD, 0);
	gsay(G_VERSION, 1, features, NULL, 0);
	for (uint32_t ms = 0; ms < 6000 && !open && !broken; ms++) {
		pump();
		if (ms == 3000 && !asked && agreed) {
			say("no open from the SoCCP in 3 s: opening \"%s\" ourselves\n", CHANNEL_NAME);
			send_open();
		}
		sleep_ms(1);
	}
	say("after 6 s: versions %s (features %#x), channel %s (theirs %u, our open %s, acked %s); %u sent, %u heard; "
	    "others opened: %s %s %s %s\n", agreed ? "agreed" : "NOT agreed", features, open ? "OPEN" : "NOT open",
	    their_channel, asked ? "sent" : "not sent", acked ? "yes" : "no", said, heard, others[0], others[1], others[2],
	    others[3]);
	say("icetypec: %u other-owner message%s so far (UCSI %u, PAN/altmode %u, other %u)%s\n", typec_msgs,
	    typec_msgs == 1 ? "" : "s", typec_ucsi, typec_pan, typec_other,
	    typec_msgs == 0 ? ": none seen (the SoCCP sends them on a plug or its own schedule)" : "");
	if (open && !broken && usbh_bits != 0) {
		usbh_start();                   /* lane E: iceusbh= TC / DP / VBUS */
	}
	if (open && !broken && !(usbh_bits & ICEUSBH_TC)) {
		typec_ask();                    /* gains1 (U2): icetypec>=2 only (lane E's TC is the OPM instead) */
	}
	if (open && stage < 4 && usbh != NULL && !(usbh_bits & ICEUSBH_VBUS)) {
		while (open && !broken) {       /* lane E at icebatt=3: the channel kept, no battery rounds */
			wait_pumping(5000);
			usbh_tick5();
		}
	}
	if (!open || stage < 4) {
		/* left as it is: Linux resets both marks again on its next attach */
		return;
	}
	chg_stage = stage;
	if (stage >= 5) {
		say("stage 5: the charger's limits may be raised from here, never lowered (requests to the charger firmware only)\n");
	}
	if (stage >= 6) {
		say("stage 6: charging on inside 12..45 C, <= %u mV, VBUS <= %u mV\n", ICECHG_EN_BATT_MV, ICECHG_EN_VBUS_MV);
	}
	for (unsigned round = 1;; round++) {
		battery_round(round);
		usbh_batt_refreshed = true;     /* INST17R6 S19-36: UCSI's start may go (iceucsi_ppmwait) */
		dark_w = 0;                     /* PWR EL-P5: the round read the gauge */
		if (stage >= 5) {
			charger_poll();         /* (the first one decides, right after the first round's lines) */
		}
		for (uint32_t s = 5; s <= every_s; s += 5) {
			usbh_top_wait = true;
			wait_pumping(5000);
			usbh_top_wait = false;
			if (usbh_bits != 0) {
				usbh_tick5();           /* lane E */
			}
			waited_s += 5;
			if (load_s != 0 && waited_s >= load_s) {
				load_s = 0;
				load_test();
			}
			if (s + 5 <= every_s) {         /* (the round itself reads the last one) */
				bool got;

				if (dark_s != 0) {      /* PWR EL-P5 + Track B4 icebatt_slppoll */
					bool dark = !chg.ours_9v && (hakios_iceland_backlight_dark() || native_legacy_display_dark());

					slppoll_dark_unplugged = dark && !chg.seen && chg.vbus_uv < 4000000u;
					if (dark != was_dark) {
						was_dark = dark;
						dark_w = 0;
						say("dark %u: gauge every %u s (slppoll_throttled=%u)\n", dark, dark ? dark_s : 5, slppoll_throttled);
					}
					if (dark && (dark_w += 5) < dark_s) {
						continue;
					}
					dark_w = 0;
				}
				got = read_gauge();

				/* icebatt=6 also polls without an answer: its guard turns charging off on one */
				if (stage >= 6 || (got && stage >= 5)) {
					charger_poll();
				}
			}
		}
		if (broken || !open) {
			say("the link is %s: stopping\n", broken ? "broken" : "closed");
			return;
		}
	}
}

void
hakios_iceland_battery_init(void)
{
	uint32_t stage = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("icebatt", &stage, sizeof(stage)) || stage == 0) {
		return;
	}
	if (stage > 6) {
		stage = 6;
	}
	if (kernel_thread_start(icebatt_thread, (void *)(uintptr_t)stage, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
