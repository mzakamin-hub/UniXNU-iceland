/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") keys -- power, volume up, volume down -- as button records for
 * /dev/redwood-touch (sys/redwood_input.h). Only with boot-arg icebuttons=N; without it nothing here touches the
 * hardware. The method is redwood_buttons.c's (HakiOS: poll the PMIC inputs through the arbiter's observer channels,
 * a change believed after two looks in a row, a key believed only once it has been seen released); every value is the
 * Pad's own:
 *   pmk8850.dtsi                 PMK8850 on spmi_bus0, SID 0: pon@1300 "hlos" (qcom,pmk8350-pon): pwrkey = power,
 *                                resin = volume up (kaanapali-oneplus-iceland.dts: &pon_resin { linux,code =
 *                                KEY_VOLUMEUP })
 *   kaanapali-oneplus-iceland.dts gpio-keys key-volume-down: <&pmh0101_gpios 6 GPIO_ACTIVE_LOW>, input with pull-up
 *                                (key_vol_down_default); pmh0101.dtsi: PMH0101 on spmi_bus0, SID 1, gpio@8800 -- gpio6 is
 *                                pin 5 (pinctrl-spmi-gpio: DT number - 1), registers 0x8d00
 *   kaanapali.dtsi               arbiter@c400000 (qcom,glymur-spmi-pmic-arb = v8; Linux on this tablet: "PMIC arbiter
 *                                version v8 (0x80000001)"): core 0xc400000, chnls 0xc900000, obsrvr 0xc4c0000, chnl_map
 *                                0xc403000; spmi_bus0 cnfg 0xc426000, chnl_owner 0xc42a000; qcom,ee = 0
 *   spmi-pmic-arb.c (v8)         apid counts per bus in core FEATURES + 4 * bus ([12:0]); bus 0's apids first; chnl_map
 *                                + 4 * apid: [12:0] ppid (sid << 8 | peripheral), [31] irq owner; chnl_owner + 4 *
 *                                (apid - base): [2:0] owner ee; observer channel = obsrvr + 0x40000 * ee + 0x20 * apid:
 *                                CMD 0x00 = (op 1 "extended read long") << 27 | reg << 4 | (bytes - 1), STATUS 0x08
 *                                ([0] done, [1] failed, [2] denied, [3] dropped), RDATA0 0x18, RDATA1 0x1c
 *   pm8941-pwrkey.c              PON_RT_STS 0x10: [7] KPDPWR_N (power), [6] RESIN_N (volume up); type 0x01 subtype 0x09
 *   pinctrl-spmi-gpio.c          GPIO type 0x10, LV/MV subtypes 0x10..0x15; RT_STS 0x10 [0] the level; MODE_CTL 0x40,
 *                                DIG_PULL_CTL 0x42 ([2:0] 0..3 up, 4 down, 5 none), EN_CTL 0x46 ([7])
 *
 * READS, and only under iceskin=2 one write: the observer channels are read through their command words; the arming pass
 * of iceskin=2 (below, the owner's yes) writes twelve staging bytes, two clear registers and the trigger of SID 0's SDAM
 * page 0x090 and nothing else -- no other register of it, no other page, no other peripheral. Otherwise no PMIC write,
 * except under icebtn_irq=1 (PMT1): the interrupt registers 0x11..0x16 of the PON and of gpio6, our bits only (below).
 *
 *   icebuttons=1  map the arbiter, read its version and bus 0's apid range
 *   icebuttons=2  ... and find the two peripherals' channels
 *   icebuttons=3  ... and read their type / subtype (the first SPMI transfers)
 *   icebuttons=4  ... and how the inputs are set up, what they say now
 *   icebuttons=5  ... and watch them every 16 ms, posting REDWOOD_BUTTON_LOCK / _VOLUME_UP / _VOLUME_DOWN; on macOS each
 *                 change also goes to the HID keyboard (icehid=1): volume up and down as consumer keys
 *   icebtn_irq=1  (PMT1, with icebuttons=5; default 0) the looks are made on the PMIC's interrupt instead of every 16 ms;
 *                 the block "PMT1" above icebuttons_thread says how, and which PMIC registers it writes
 *   icebuttons_debounce=N  (w3-keys) a change is believed after N looks in a row that agree (2..8; default 3 = 48 ms).
 *                 Three, not the two of before: on the same SoC a USB unplug disturbs PMK's PON real-time status for two
 *                 polls, which two looks take for a power press (u0er/unixnu-xiaomi17u 009ae8a, xnu/patches/0479: a fact
 *                 only, that tree has no licence). The shortest real press seen here was 170 ms (kbd-1, 15 Nov: 5 volume
 *                 down, 3 volume up, 170..968 ms); 19 tablet runs with icebuttons=5 (13-15 Nov) logged no power press
 *                 and no key under 100 ms. The summary counts every raw change of each input: a clean press is two
 *                 (down, up), so "raw changes" above twice the presses is bounce the looks filtered out.
 *   iceskin=1     read the PMK8850 ADC's thermal-monitor results (the shell's skin, board, chg-cp, wlan thermistors);
 *                 READ ONLY -- Linux arms the ADC's TMs, so a warm reboot from Linux may show them, a cold PMIC 0
 *   iceskin=2     ... and, once, about 25 s in, arm slots 1 (xo), 2 (board), 4 (wlan) and 6 (skin) of page 0x090: the
 *                 owner's yes of 16 Nov 22:5x, these registers and nothing else -- 0x4f..0x5a (the twelve staging
 *                 bytes), 0x4c and 0x4d (a slot's clear flags), 0xe5 (the trigger). Refused instead: 0x10..0x18 (the
 *                 interrupt block), 0x40..0x44, 0xe6, any other register, page 0x091, any other peripheral, and an apid
 *                 whose chnl_owner is not our ee 0. Guards: only when 0x47 (TM_EN_STS) reads 0x00 (a reboot from Linux
 *                 may have armed them: then no writes at all), every staging byte read back and equal, the trigger
 *                 confirmed by the handshake; a failure disarms what was armed so far. One pass, never retried: the
 *                 thread goes on reading. A reset clears the arming (R2-R4 read TM_EN_STS 0 after every reboot).
 *                 Linux: qcom-spmi-adc-tm5-gen3.c:212-285 (arm), :168-208 (disarm), qcom-spmi-adc5-gen3.c:176-214
 *                 (handshake), qcom-adc5-gen3-common.h (the offsets).
 * Lines go to the kernel log, prefixed "icebuttons:" ("iceskin:" for the ADC probe).
 */
#include <kern/clock.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <mach/vm_param.h>
#include <pexpert/pexpert.h>
#include <sys/param.h>
#include <sys/errno.h>
#include <sys/redwood_input.h>
#include <sys/systm.h>

#include "hakios_iceland_tsens.h"     /* PMT1: hakios_iceland_tsens_irq_kick (a key ends the governor's long rest) */

#define say(...) printf("icebuttons: " __VA_ARGS__)
#define say_skin(...) printf("iceskin: " __VA_ARGS__)

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern uint32_t psci_smp_hvc;           /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */

void hakios_iceland_buttons_init(void);
int hakios_iceland_sleep_swallow(int pressed);  /* kit1-sleep: iokit/Native/IcelandSleep/IcelandSleep.cpp */
int hakios_iceland_backlight_input(void);       /* kit2 g-hw (U1): bsd/dev/hakios_iceland_backlight.c */
#if defined(XNU_TARGET_OS_OSX)
/* macOS: the keys as the HID keyboard's consumer keys (iokit/Native/IcelandHid/IcelandHidProbe.cpp; returns at once without icehid=1) */
extern void iceland_hid_button(uint32_t button, int pressed);
#endif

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

/* ---- the PMIC arbiter (v8) ------------------------------------------------------------------------------------- */

#define ARB_CORE_PHYS           0x0c400000UL
#define ARB_CORE_SIZE           0x3000UL
#define ARB_CHNL_MAP_PHYS       0x0c403000UL
#define ARB_CHNL_MAP_SIZE       0x8000UL
#define ARB_BUS0_OWNER_PHYS     0x0c42a000UL    /* spmi_bus0 "chnl_owner" */
#define ARB_BUS0_OWNER_SIZE     0x8000UL
#define ARB_OBSERVER_PHYS       0x0c4c0000UL
#define ARB_CHNLS_PHYS          0x0c900000UL    /* the write channels, 0x200 each (hakios_iceland_camera.c's sp_write) */
#define ARB_EE                  0               /* qcom,ee */
#define ARB_OBSERVER_SIZE       0x40000UL       /* ee 0's observer channels */
#define ARB_VERSION             0x000
#define ARB_FEATURES(bus)       (0x004 + 4 * (bus))
#define ARB_VERSION_8           0x80000000u
#define ARB_VERSION_9           0x90000000u
#define ARB_MAX_APIDS           8192

#define OBS_CMD                 0x00
#define OBS_STATUS              0x08
#define OBS_RDATA0              0x18
#define OBS_RDATA1              0x1c
#define STATUS_DONE             0x1
#define STATUS_ERRORS           0xfe
#define CMD_READ                (1u << 27)      /* PMIC_ARB_OP_EXT_READL */
#define READ_TIMEOUT_US         1000            /* PMIC_ARB_TIMEOUT_US */

static vm_offset_t arb_core, arb_map, arb_owner, arb_obs;
static uint32_t bus0_apids;

struct peripheral {
	const char *name;
	uint16_t ppid;                          /* sid << 8 | peripheral */
	uint16_t apid;
	uint8_t owner;                          /* its chnl_owner's ee, as find_apid read it */
	bool found;
};
static struct peripheral pon = { .name = "PMK8850 PON (hlos)", .ppid = 0x013 };     /* SID 0, 0x1300 */
static struct peripheral pin = { .name = "PMH0101 gpio6", .ppid = 0x18d };          /* SID 1, 0x8d00 */
static struct peripheral vadc0 = { .name = "PMK8850 vadc 0x90", .ppid = 0x090 };    /* SID 0, SDAM page 0x90 */
static struct peripheral vadc1 = { .name = "PMK8850 vadc 0x91", .ppid = 0x091 };    /* SID 0, SDAM page 0x91 */

static struct {
	uint64_t reads, failed, total_ns, longest_ns, last_ns;
} bus;

/*
 * The arbiter and bus 0's channel tables, mapped and checked once for both threads here: the buttons' steps and
 * iceskin's reads. arb_state: 0 not begun, 1 in progress, 2 mapped, 3 failed. The caller that is not first waits
 * 10 ms at a time -- both are kernel threads, so delay_for_interval is the wait -- until the first says which.
 * `who` ends the failure lines ("no buttons", "no iceskin"). ONLY READS: the core's registers and the tables.
 */
static volatile uint32_t arb_state;

static bool
arb_setup(const char *who)
{
	uint32_t state = 0, version;

	if (!__atomic_compare_exchange_n(&arb_state, &state, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		while (__atomic_load_n(&arb_state, __ATOMIC_ACQUIRE) == 1) {
			delay_for_interval(10, NSEC_PER_MSEC);
		}
		return arb_state == 2;
	}
	arb_core = ml_io_map(ARB_CORE_PHYS, ARB_CORE_SIZE);
	if (arb_core != 0) {
		version = rd(arb_core + ARB_VERSION);
		bus0_apids = rd(arb_core + ARB_FEATURES(0)) & 0x1fff;
		say("arbiter version %#x; bus 0: %u apids (from 0), bus 1: %u\n", version, bus0_apids,
		    rd(arb_core + ARB_FEATURES(1)) & 0x1fff);
		if (version < ARB_VERSION_8 || version >= ARB_VERSION_9) {
			say("not a version 8 arbiter: %s\n", who);
		} else if (bus0_apids == 0 || bus0_apids > ARB_MAX_APIDS || bus0_apids * 4 > ARB_CHNL_MAP_SIZE ||
		    bus0_apids * 0x20 > ARB_OBSERVER_SIZE) {
			say("bus 0's apid count %u is out of range: %s\n", bus0_apids, who);
		} else {
			arb_map = ml_io_map(ARB_CHNL_MAP_PHYS, ARB_CHNL_MAP_SIZE);
			arb_owner = ml_io_map(ARB_BUS0_OWNER_PHYS, ARB_BUS0_OWNER_SIZE);
			arb_obs = ml_io_map(ARB_OBSERVER_PHYS + 0x40000UL * ARB_EE, ARB_OBSERVER_SIZE);
			if (arb_map != 0 && arb_owner != 0 && arb_obs != 0) {
				__atomic_store_n(&arb_state, 2, __ATOMIC_RELEASE);
				return true;
			}
			say("no memory for the arbiter's registers: %s\n", who);
		}
	}
	__atomic_store_n(&arb_state, 3, __ATOMIC_RELEASE);
	return false;
}

static const char *
spmi_read(const struct peripheral *p, uint8_t reg, uint8_t *bytes, uint32_t count, uint32_t *status_out)
{
	vm_offset_t ch = arb_obs + 0x20UL * p->apid;
	uint64_t start = mach_absolute_time(), now, limit, taken;
	uint32_t status, data[2];
	const char *problem = NULL;

	nanoseconds_to_absolutetime(READ_TIMEOUT_US * (uint64_t)NSEC_PER_USEC, &limit);
	redwood_spmi_lock();
	wr(ch + OBS_CMD, CMD_READ | (uint32_t)reg << 4 | (count - 1));
	do {
		status = rd(ch + OBS_STATUS);
		now = mach_absolute_time();
	} while (!(status & STATUS_DONE) && now - start < limit);
	data[0] = rd(ch + OBS_RDATA0);
	data[1] = count > 4 ? rd(ch + OBS_RDATA1) : 0;
	redwood_spmi_unlock();

	if (status_out) {
		*status_out = status;
	}
	if (!(status & STATUS_DONE)) {
		problem = "no answer from the arbiter";
	} else if (status & 0x4) {
		problem = "denied";
	} else if (status & 0x2) {
		problem = "failed (nobody at that address?)";
	} else if (status & 0x8) {
		problem = "dropped";
	} else if (status & STATUS_ERRORS) {
		problem = "an error bit";
	} else {
		for (uint32_t i = 0; i < count; i++) {
			bytes[i] = (uint8_t)(data[i / 4] >> (8 * (i % 4)));
		}
	}
	absolutetime_to_nanoseconds(now - start, &taken);
	bus.reads++;
	bus.total_ns += taken;
	bus.last_ns = taken;
	if (taken > bus.longest_ns) {
		bus.longest_ns = taken;
	}
	if (problem != NULL) {
		bus.failed++;
	}
	return problem;
}

/* _pmic_arb_read_apid_map: the first apid of the ppid, unless a later one is written by our ee */
static void
find_apid(struct peripheral *p)
{
	for (uint32_t apid = 0; apid < bus0_apids; apid++) {
		uint32_t map = rd(arb_map + 4UL * apid), owner;

		if (map == 0 || (map & 0x1fff) != p->ppid) {
			continue;
		}
		owner = rd(arb_owner + 4UL * apid) & 7;
		say("apid %u is %s (map %#x): written by ee %u%s\n", apid, p->name, map, owner,
		    (map & 0x80000000u) ? ", irq owner" : "");
		if (!p->found || owner == ARB_EE) {
			p->found = true;
			p->apid = (uint16_t)apid;
			p->owner = (uint8_t)owner;
		}
	}
	if (!p->found) {
		say("no apid on bus 0 is %s (ppid %#x)\n", p->name, p->ppid);
	}
}

static bool
identify(const struct peripheral *p, uint8_t type, uint8_t sub_from, uint8_t sub_to)
{
	uint8_t is[2];
	uint32_t status;
	const char *problem;

	if (!p->found) {
		return false;
	}
	problem = spmi_read(p, 0x04, is, 2, &status);
	if (problem != NULL) {
		say("%s: reading its type: %s (status %#x)\n", p->name, problem, status);
		return false;
	}
	say("%s: type %#x, subtype %#x (%llu us)\n", p->name, is[0], is[1], bus.last_ns / 1000);
	if (is[0] != type || is[1] < sub_from || is[1] > sub_to) {
		say("%s: not the expected type %#x / subtype %#x..%#x: left alone\n", p->name, type, sub_from, sub_to);
		return false;
	}
	return true;
}

/* ---- the keys --------------------------------------------------------------------------------------------------- */

#define PON_KPDPWR              0x80
#define PON_RESIN               0x40
#define GPIO_LEVEL              0x01
#define POLL_MS                 16

static uint32_t debounce_looks = 3;     /* icebuttons_debounce */
/*
 * BUNDLE-687, icebuttons_hold=N (default 420 ms; 0 = the old way, 0..2000): the power key's release is reported no
 * earlier than N ms after its press. sheng #154 (UniXNU-sheng package/ButtonProbe.cpp, BSD-2-Clause-Patent; macOS 27.3
 * 26C5035r): loginwindow applies a 350 ms power-button debounce ("PBSleepsMachine:1, debounce:0.350000"), so a brief tap
 * is ignored and does not sleep; sheng holds kReportPower to 420 ms after an early release and clears the hold when its
 * wake swallow takes the key. Written fresh for this poll loop: a release inside the hold is kept back and reported by
 * the first look at or after press + N (16 ms polls); a press again inside it continues the same press; a wake swallow
 * reports the kept-back release first (never a key left down). macOS only.
 */
static uint32_t hold_ms = 420;          /* icebuttons_hold */

static struct button {
	const char *name;
	uint32_t record;
	bool usable, live, last, down;
	uint64_t since;
	uint64_t hold_until;                    /* BUNDLE-687: a power release kept back until then (0: none) */
	uint32_t presses;
	uint32_t same, flips;                   /* looks in a row that agree; raw changes of the input since it is believed */
	bool woke;                              /* kit2 g-hw (U1): this press lit the idle-dark panel: not reported */
} power = { .name = "power", .record = REDWOOD_BUTTON_LOCK },
    volume_up = { .name = "volume up", .record = REDWOOD_BUTTON_VOLUME_UP },
    volume_down = { .name = "volume down", .record = REDWOOD_BUTTON_VOLUME_DOWN };

static void
look(struct button *b, bool pressed)
{
	uint64_t now = mach_absolute_time(), held, up;
	bool steady;

	if (pressed == b->last) {
		b->same++;
	} else {
		b->same = 1;
		if (b->live) {
			b->flips++;
		}
	}
	steady = b->same >= debounce_looks;
	b->last = pressed;
	if (!b->usable || !steady) {
		return;
	}
	if (!b->live) {
		if (!pressed) {
			b->live = true;
			say("%s is released now: believed from here on\n", b->name);
		}
		return;
	}
	/*
	 * kit1-sleep (platform-sleep=1): after the power key woke the system, that press and its release are not reported;
	 * the first look at a released key ends it (iokit/Native/IcelandSleep/IcelandSleep.cpp; sheng ShengSleep.h:71-78
	 * sheng_sleep_swallow). Nothing otherwise.
	 */
	/* kit2 g-hw (U1, iceidle_panel=<min>): a key is input for the idle timer; a press that lit the idle-dark panel and its
	 * release are not reported (bsd/dev/hakios_iceland_backlight.c) */
	if (pressed != b->down && hakios_iceland_backlight_input() && pressed) {
		b->woke = true;
	}
	if (b == &power && hakios_iceland_sleep_swallow(pressed)) {
		if (b->hold_until != 0) {
			/* BUNDLE-687 (sheng #154 clears its hold here): the kept-back release goes out before the swallow */
			b->hold_until = 0;
			if (b->down) {
				b->down = false;
				say("%s release (kept back by icebuttons_hold) reported before the wake swallow\n", b->name);
				redwood_touch_post(REDWOOD_BUTTON_UP, b->record, 0, 0);
#if defined(XNU_TARGET_OS_OSX)
				iceland_hid_button(b->record, false);
#endif
			}
		}
		if (pressed != b->down) {
			say("%s %s at the wake: swallowed (it woke the system)\n", b->name, pressed ? "pressed" : "released");
		}
		b->down = pressed;
		b->woke = b->woke && pressed;
		return;
	}
	if (b->woke) {
		if (pressed != b->down) {
			say("%s %s: swallowed (it lit the idle-dark panel)\n", b->name, pressed ? "pressed" : "released");
		}
		b->down = pressed;
		b->woke = pressed;
		return;
	}
#if defined(XNU_TARGET_OS_OSX)
	if (b->hold_until != 0) {
		/* BUNDLE-687 (icebuttons_hold): a kept-back release; b->down is still true */
		if (pressed) {
			b->hold_until = 0;      /* pressed again inside the hold: the same press goes on */
			return;
		}
		if (now < b->hold_until) {
			return;
		}
		b->hold_until = 0;              /* the hold is over: the release is reported below */
	} else if (b == &power && hold_ms != 0 && !pressed && b->down) {
		uint64_t hold_abs;

		nanoseconds_to_absolutetime((uint64_t)hold_ms * NSEC_PER_MSEC, &hold_abs);
		if (now - b->since < hold_abs) {
			absolutetime_to_nanoseconds(now - b->since, &held);
			say("%s released after %llu ms: reported at %u ms (icebuttons_hold; loginwindow's debounce is 350 ms)\n",
			    b->name, held / NSEC_PER_MSEC, hold_ms);
			b->hold_until = b->since + hold_abs;
			return;
		}
	}
#endif
	if (pressed == b->down) {
		return;
	}
	b->down = pressed;
	absolutetime_to_nanoseconds(now, &up);
	if (pressed) {
		b->since = now;
		b->presses++;
		say("%s PRESSED at %llu.%03llu s\n", b->name, up / NSEC_PER_SEC, up / NSEC_PER_MSEC % 1000);
	} else {
		absolutetime_to_nanoseconds(now - b->since, &held);
		say("%s released at %llu.%03llu s, after %llu ms\n", b->name, up / NSEC_PER_SEC, up / NSEC_PER_MSEC % 1000,
		    held / NSEC_PER_MSEC);
	}
	hakios_iceland_tsens_irq_kick();        /* PMT1: a key ends the CPU governor's long rest (icetherm_irq=1; else nothing) */
	redwood_touch_post(pressed ? REDWOOD_BUTTON_DOWN : REDWOOD_BUTTON_UP, b->record, 0, 0);
#if defined(XNU_TARGET_OS_OSX)
	/* volume up / down: consumer usages 0xE9 / 0xEA; power is left out there unless icehid_power=1 (or 2..4: shortcuts) */
	iceland_hid_button(b->record, pressed);
	if (pressed) {
		extern void hakios_user_active(const char *why);

		hakios_user_active(b->name);    /* gains1 (P1): a dark display asks powerd for the user (IOPMrootDomain.cpp) */
	}
#endif
}

static void
pon_setup(void)
{
	uint8_t r[8];
	const char *problem = spmi_read(&pon, 0x10, r, 8, NULL);

	if (problem != NULL) {
		say("%s: %s\n", pon.name, problem);
		return;
	}
	say("PON: status %#x (power %s, volume up %s); interrupts: type %#x, high %#x, low %#x, enabled %#x\n", r[0],
	    (r[0] & PON_KPDPWR) ? "HELD" : "released", (r[0] & PON_RESIN) ? "HELD" : "released", r[1], r[2], r[3], r[5]);
	power.usable = volume_up.usable = true;
	power.last = r[0] & PON_KPDPWR;
	volume_up.last = r[0] & PON_RESIN;
}

static void
pin_setup(void)
{
	uint8_t c[8], status = 0;
	unsigned mode, pull;
	const char *problem = spmi_read(&pin, 0x40, c, 8, NULL);

	if (problem == NULL) {
		problem = spmi_read(&pin, 0x10, &status, 1, NULL);
	}
	if (problem != NULL) {
		say("%s: %s\n", pin.name, problem);
		return;
	}
	mode = c[0] & 3;
	pull = c[2] & 7;
	say("volume down's pin: mode %u, vin %u, pull %u, %s; 0x40.. %02x %02x %02x %02x %02x %02x %02x %02x; level %s\n",
	    mode, c[1] & 7, pull, (c[6] & 0x80) ? "enabled" : "DISABLED", c[0], c[1], c[2], c[3], c[4], c[5], c[6], c[7],
	    (status & GPIO_LEVEL) ? "high (released)" : "LOW (held)");
	if ((mode != 0 && mode != 2) || pull >= 4 || !(c[6] & 0x80)) {
		say("volume down's pin is not an enabled input with a pull-up; making it one is a PMIC write, not done here: "
		    "volume down left alone\n");
		return;
	}
	volume_down.usable = true;
	volume_down.last = !(status & GPIO_LEVEL);
}

static void
poll_once(void)
{
	static unsigned said;
	uint8_t s;
	const char *problem;

	if (power.usable) {
		problem = spmi_read(&pon, 0x10, &s, 1, NULL);
		if (problem == NULL) {
			look(&power, s & PON_KPDPWR);
			look(&volume_up, s & PON_RESIN);
		} else if (said++ < 8) {
			say("reading %s: %s\n", pon.name, problem);
		}
	}
	if (volume_down.usable) {
		problem = spmi_read(&pin, 0x10, &s, 1, NULL);
		if (problem == NULL) {
			look(&volume_down, !(s & GPIO_LEVEL));
		} else if (said++ < 8) {
			say("reading %s: %s\n", pin.name, problem);
		}
	}
}

/*
 * ---- PMT1 (01 Dec): icebtn_irq=1, the keys on the PMIC's interrupt -----------------------------------------------------
 * IRQ-PLAN P10 (build/survey/surv3-2026-12-01): icebuttons=5 looks at the three inputs every 16 ms (62 wakes a second, two
 * SPMI reads each). With icebtn_irq=1 (and icebuttons=5; default 0: the 16 ms poll exactly as before) the thread sleeps until
 * the PMIC says an input changed, looks every 16 ms only while a key is down, settling or its release is kept back
 * (icebuttons_hold), and looks once every icebtn_irq_backstop ms (default 1000, 250..10000) otherwise.
 *
 * Sheng's way: UniXNU/UniXNU-sheng c8f92b2 (research/refs/unixnu-sheng-2026-11-23-tip) package/ButtonProbe.cpp:74-93
 * (armPeripheral: SET_TYPE, POLARITY_HIGH, POLARITY_LOW, LATCHED_CLR, EN_SET of the key bits = both edges), :95-133 (the
 * arbiter walk in the handler, the thread woken), :175-178 / :187-213 (the attach of the summary line, the thread that reads
 * the levels and blocks until the next interrupt); elden's, Thxsry/unixnu-elden 373d3ce drivers/buttons/
 * EldenButtonsProbe.cpp:245-259 (the PON's arbiter channel ACC_ENABLE 0 and IRQ_CLEAR before INTID 778 is taken: here the
 * dispatcher's attach). Both SPDX-License-Identifier: BSD-2-Clause-Patent, Copyright their authors; ported with attribution, written
 * here on this kernel's SPMI dispatcher (osfmk/arm64/iceirq_spmi.c, IRQA I5: INTID 778 = PDC pin 1 -> SPI 746, the arbiter
 * MMIO only in interrupt context). Differences, by the contract of iceirq.h: no SPMI transaction in the handler (sheng writes
 * LATCHED_CLR there); this thread clears the latch of the bits the arbiter reported, then reads the levels, then waits.
 * Our values (not sheng's SM8550 ones, whose RESIN is volume down): the PON, PPID 0x013 (APID 465 on this tablet,
 * w2-login-2 15 Nov), bits 7 KPDPWR_N = power and 6 RESIN_N = volume up (pmk8850.dtsi pon pwrkey / resin;
 * kaanapali-oneplus-iceland.dts &pon_resin KEY_VOLUMEUP); volume down = PMH0101 gpio6, PPID 0x18d (APID 505), its one
 * interrupt bit 0; the v8 arbiter's per-APID write channel (0x0c900000 + 0x200 * APID: WDATA0 +0x10, CMD +0x00 = reg << 4,
 * IcelandSleep.cpp ponWrite's form). The interrupt registers (IcelandSleep.cpp:16-19, spmi-pmic-arb.c facts): 0x10 RT_STS,
 * 0x11 SET_TYPE, 0x12 POLARITY_HIGH, 0x13 POLARITY_LOW, 0x14 LATCHED_CLR, 0x15 EN_SET (reads: enabled), 0x16 EN_CLR,
 * 0x18 LATCHED_STS.
 *
 * PMIC WRITES (a new hardware-write kind: logged, minimal, read back, undone): of these two peripherals only, of 0x11..0x16
 * only, of our bits only (PON 0xc0, gpio6 0x01): SET_TYPE / POLARITY_HIGH / POLARITY_LOW |= bits, LATCHED_CLR = bits, EN_SET =
 * bits; then 0x11..0x15 read back: anything but our bits set on what was found refuses (all put back, the 16 ms poll). At each
 * interrupt LATCHED_CLR of the bits reported; at a backstop look LATCHED_STS is read and a stale latch cleared. Undone at the
 * run's end (hakios_iceland_buttons_stop from reset-after) or a fallback: EN_CLR of the bits that were not enabled, the three
 * bytes as found, LATCHED_CLR, the arbiter children masked. Never PD or charger registers, never another peripheral.
 * Guards: iceirq's (storm on INTID 778; the waiter's miss guard: a backstop look that finds a level the interrupt did not
 * announce, three in a row). Either: the bits put back and the 16 ms poll for the rest of the boot.
 * Lines "icebuttons: irq: ..." and iceirq's own ("iceirq: spmi: ...", the minute lines of icebtn-pon, icebtn-voldn, icebtn).
 */
#define INT_SET_TYPE            0x11
#define INT_POL_HIGH            0x12
#define INT_POL_LOW             0x13
#define INT_LATCHED_CLR         0x14
#define INT_EN_SET              0x15
#define INT_EN_CLR              0x16
#define INT_LATCHED_STS         0x18

/* osfmk/arm64/iceirq.h (ICEIRQ_API_VERSION 1), declared here: the header is not exported to bsd/ */
typedef struct iceirq iceirq_t;
typedef bool (*iceirq_handler_t)(void *ctx);
extern iceirq_t *iceirq_spmi_attach(const char *name, uint32_t bus, uint32_t sid, uint32_t periph, iceirq_handler_t handler,
    void *ctx);
extern uint32_t iceirq_spmi_status(iceirq_t *periph);
extern uint32_t iceirq_spmi_apid(iceirq_t *periph);
extern iceirq_t *iceirq_child(iceirq_t *parent, const char *name, void (*mask)(void *ctx, bool masked), void *ctx);
extern void iceirq_mask(iceirq_t *irq);
extern void iceirq_unmask(iceirq_t *irq);
extern bool iceirq_wait(iceirq_t *irq, uint32_t timeout_ms, uint32_t leeway_ms);
extern void iceirq_kick(iceirq_t *irq);
extern bool iceirq_polling(iceirq_t *irq);
extern void iceirq_note_pending(iceirq_t *irq, bool pending_at_timeout);
extern bool iceirq_wanted(const char *word);

static uint32_t chnl_done(vm_offset_t status_reg);

static struct btn_src {
	struct peripheral *p;
	const char *what, *irq_name;
	iceirq_t *irq;
	vm_offset_t chnl;                       /* its write channel, mapped at the first write */
	uint8_t bits;                           /* ours */
	uint8_t type, high, low, en;            /* 0x11, 0x12, 0x13, 0x15 as found */
	bool armed;
} btn_src[2] = {
	{ .p = &pon, .what = "PON", .irq_name = "icebtn-pon", .bits = PON_KPDPWR | PON_RESIN },
	{ .p = &pin, .what = "gpio6", .irq_name = "icebtn-voldn", .bits = GPIO_LEVEL },
};
static iceirq_t *btn_wait;                      /* the thread's waiter: a child of icebtn-pon, kicked by both handlers */
static uint32_t btn_on, btn_ended, btn_backstop_ms = 1000;
static uint32_t btn_wakes, btn_looks, btn_stale, btn_writes;

/* one byte to an interrupt register of ours, through the APID's write channel; true only on status exactly 1 */
static bool
btn_write(struct btn_src *b, uint8_t reg, uint8_t val)
{
	uint32_t status;

	if (reg < INT_SET_TYPE || reg > INT_EN_CLR || !b->p->found || b->p->owner != ARB_EE) {
		say("irq: %s reg %#x <- %02x REFUSED: not an interrupt register of an APID our ee 0 writes\n", b->what, reg, val);
		return false;
	}
	if (b->chnl == 0) {
		vm_offset_t phys = ARB_CHNLS_PHYS + 0x200UL * b->p->apid, page = phys & ~(vm_offset_t)PAGE_MASK;
		vm_offset_t v = ml_io_map(page, PAGE_SIZE);

		if (v == 0) {
			say("irq: %s: its write channel is not mapped: no write\n", b->what);
			return false;
		}
		b->chnl = v + (phys - page);
	}
	btn_writes++;
	redwood_spmi_lock();
	wr(b->chnl + 0x10, val);                                        /* WDATA0 */
	wr(b->chnl + 0x00, (uint32_t)reg << 4);                         /* EXT_WRITEL, one byte */
	status = chnl_done(b->chnl + 0x08);
	redwood_spmi_unlock();
	if (status != STATUS_DONE) {
		say("irq: %s reg %#x <- %02x: status %#x\n", b->what, reg, val, status);
	}
	return status == STATUS_DONE;
}

/* the interrupt registers back as found (EN_CLR only of the bits that were not enabled), latched cleared, read back */
static void
btn_disarm(struct btn_src *b, const char *when)
{
	uint8_t rb[5] = { 0 };
	const char *problem;
	bool ok;

	if (!b->armed) {
		return;
	}
	b->armed = false;
	ok = ((b->bits & ~b->en) == 0 || btn_write(b, INT_EN_CLR, b->bits & ~b->en)) && btn_write(b, INT_SET_TYPE, b->type) &&
	    btn_write(b, INT_POL_HIGH, b->high) && btn_write(b, INT_POL_LOW, b->low) && btn_write(b, INT_LATCHED_CLR, b->bits);
	problem = !ok ? "a write did not complete" : spmi_read(b->p, INT_SET_TYPE, rb, 5, NULL);
	if (problem == NULL && (rb[0] != b->type || rb[1] != b->high || rb[2] != b->low || rb[4] != b->en)) {
		problem = "THE READ-BACK DIFFERS";
	}
	say("irq: %s: %s: interrupt registers back as found (SET_TYPE %#x, POL_HIGH %#x, POL_LOW %#x, EN_SET %#x): %s "
	    "(read %#x %#x %#x %#x)\n", b->what, when, b->type, b->high, b->low, b->en, problem != NULL ? problem : "read back",
	    rb[0], rb[1], rb[2], rb[4]);
}

/* sheng's armPeripheral with our bits: both edges, the latch cleared, enabled; every byte read back */
static bool
btn_arm(struct btn_src *b)
{
	uint8_t r[5], rb[5] = { 0 };
	const uint8_t bits = b->bits;
	const char *problem = spmi_read(b->p, INT_SET_TYPE, r, 5, NULL);        /* 0x11..0x15 */
	bool ok;

	if (problem != NULL) {
		say("irq: %s: reading its interrupt registers: %s: refused\n", b->what, problem);
		return false;
	}
	b->type = r[0];
	b->high = r[1];
	b->low = r[2];
	b->en = r[4];
	b->armed = true;                        /* (from here a refusal puts the bytes back) */
	ok = btn_write(b, INT_SET_TYPE, b->type | bits) && btn_write(b, INT_POL_HIGH, b->high | bits) &&
	    btn_write(b, INT_POL_LOW, b->low | bits) && btn_write(b, INT_LATCHED_CLR, bits) && btn_write(b, INT_EN_SET, bits);
	problem = !ok ? "a write did not complete" : spmi_read(b->p, INT_SET_TYPE, rb, 5, NULL);
	if (problem == NULL && (rb[0] != (b->type | bits) || rb[1] != (b->high | bits) || rb[2] != (b->low | bits) ||
	    rb[4] != (b->en | bits))) {
		problem = "the read-back differs";
	}
	say("irq: %s (PPID %#x, APID %u): SET_TYPE %#x -> %#x, POL_HIGH %#x -> %#x, POL_LOW %#x -> %#x, EN_SET %#x -> %#x "
	    "(bits %#x, both edges): %s%s\n", b->what, b->p->ppid, b->p->apid, b->type, rb[0], b->high, rb[1], b->low, rb[2],
	    b->en, rb[4], bits, problem != NULL ? "REFUSED, put back: " : "read back", problem != NULL ? problem : "");
	if (problem != NULL) {
		btn_disarm(b, "refused");
		return false;
	}
	return true;
}

/* both peripherals' handler (interrupt context, after the dispatcher cleared the arbiter's status): the thread is woken */
static bool
btn_isr(__unused void *ctx)
{
	iceirq_kick(btn_wait);
	return true;
}

/* the run's end, a fallback or a refusal: the arbiter children masked, the PMIC bytes as found (once) */
static void
btn_irq_end(const char *when)
{
	if (__atomic_exchange_n(&btn_ended, 1, __ATOMIC_ACQ_REL) != 0) {
		return;
	}
	for (unsigned i = 0; i < 2; i++) {
		iceirq_mask(btn_src[i].irq);    /* (NULL: nothing) */
	}
	for (unsigned i = 0; i < 2; i++) {
		btn_disarm(&btn_src[i], when);
	}
	say("irq: %s: the arbiter children masked; %u PMIC writes in all (the interrupt registers of the PON and gpio6 only); "
	    "the 16 ms poll from here\n", when, btn_writes);
}

/* step 5 with icebtn_irq=1: the two APIDs through the dispatcher, the waiter, the PMIC armed, then the children unmasked */
static bool
btn_irq_setup(void)
{
	(void)PE_parse_boot_argn("icebtn_irq_backstop", &btn_backstop_ms, sizeof(btn_backstop_ms));
	btn_backstop_ms = btn_backstop_ms < 250 ? 250 : btn_backstop_ms > 10000 ? 10000 : btn_backstop_ms;
	if (!power.usable || !volume_down.usable) {
		say("irq: icebtn_irq=1: the PON and gpio6 are not both readable: the 16 ms poll\n");
		return false;
	}
	for (unsigned i = 0; i < 2; i++) {
		struct btn_src *b = &btn_src[i];

		if (b->p->owner != ARB_EE) {
			say("irq: %s: its APID %u is written by ee %u, not ours: refused, the 16 ms poll\n", b->what, b->p->apid,
			    b->p->owner);
			goto refused;
		}
		b->irq = iceirq_spmi_attach(b->irq_name, 0, b->p->ppid >> 8, b->p->ppid & 0xff, btn_isr, NULL);
		if (b->irq == NULL || iceirq_spmi_apid(b->irq) != b->p->apid) {
			say("irq: %s: the SPMI dispatcher %s: refused, the 16 ms poll\n", b->what, b->irq == NULL ?
			    "refused it" : "chose another APID");
			goto refused;
		}
	}
	btn_wait = iceirq_child(btn_src[0].irq, "icebtn", NULL, NULL);
	if (btn_wait == NULL) {
		say("irq: no waiter: refused, the 16 ms poll\n");
		goto refused;
	}
	for (unsigned i = 0; i < 2; i++) {
		if (!btn_arm(&btn_src[i])) {
			goto refused;
		}
	}
	for (unsigned i = 0; i < 2; i++) {
		(void)iceirq_spmi_status(btn_src[i].irq);       /* (anything gathered while masked is old) */
		iceirq_unmask(btn_src[i].irq);                  /* ACC_ENABLE 1; the first one also PDC pin 1 */
	}
	btn_on = 1;
	say("irq: icebtn_irq=1: power and volume up (PON bits 0xc0, APID %u) and volume down (gpio6 bit 0x1, APID %u) on the "
	    "PMIC interrupt, both edges, INTID 778 through iceirq's SPMI dispatcher (waiter icebtn); 16 ms looks only while a "
	    "key is down or settling, a backstop look every %u ms otherwise\n", pon.apid, pin.apid, btn_backstop_ms);
	return true;
refused:
	btn_irq_end("refused");
	return false;
}

/* every usable key released and settled, no release kept back: the thread may wait for the interrupt */
static bool
btn_settled(void)
{
	const struct button *keys[3] = { &power, &volume_up, &volume_down };

	for (unsigned i = 0; i < 3; i++) {
		const struct button *b = keys[i];

		if (b->usable && (b->same < debounce_looks || b->last || b->down || b->hold_until != 0)) {
			return false;
		}
	}
	return true;
}

/* before the looks: the latch of each bit the arbiter reported cleared (so the next edge interrupts again) */
static void
btn_ack(void)
{
	for (unsigned i = 0; i < 2; i++) {
		struct btn_src *b = &btn_src[i];
		const uint32_t st = iceirq_spmi_status(b->irq) & b->bits;

		if (st != 0) {
			(void)btn_write(b, INT_LATCHED_CLR, (uint8_t)st);
		}
	}
}

/*
 * A backstop look (the wait timed out): a latch left set (a status the sleep path or a lost interrupt took) is cleared, and
 * true when a level differs from the last look, i.e. a change the interrupt did not announce (for the miss guard).
 */
static bool
btn_backstop(void)
{
	uint8_t s = 0;
	bool moved = false;

	for (unsigned i = 0; i < 2; i++) {
		struct btn_src *b = &btn_src[i];

		if (spmi_read(b->p, INT_LATCHED_STS, &s, 1, NULL) == NULL && (s & b->bits) != 0) {
			btn_stale++;
			(void)btn_write(b, INT_LATCHED_CLR, s & b->bits);
		}
	}
	if (spmi_read(&pon, 0x10, &s, 1, NULL) == NULL) {
		moved |= (bool)(s & PON_KPDPWR) != power.last || (bool)(s & PON_RESIN) != volume_up.last;
	}
	if (spmi_read(&pin, 0x10, &s, 1, NULL) == NULL) {
		moved |= !(s & GPIO_LEVEL) != volume_down.last;
	}
	return moved;
}

/* the run's end (osfmk/arm64/psci_halt.c reset-after, thread context): the PMIC's interrupt bytes as found */
void hakios_iceland_buttons_stop(void);
void
hakios_iceland_buttons_stop(void)
{
	if (btn_on != 0) {
		btn_irq_end("the run's end");
	}
}

static void
summary(void)
{
	say("so far %u power, %u volume up, %u volume down presses; %llu reads, %llu us each (longest %llu), %llu failed\n",
	    power.presses, volume_up.presses, volume_down.presses, bus.reads, bus.reads ? bus.total_ns / bus.reads / 1000 : 0,
	    bus.longest_ns / 1000, bus.failed);
	if (power.flips + volume_up.flips + volume_down.flips != 0) {
		say("raw changes: power %u, volume up %u, volume down %u (two a clean press; more is bounce filtered by %u looks)\n",
		    power.flips, volume_up.flips, volume_down.flips, debounce_looks);
	}
	if (btn_on != 0) {
		say("irq: so far %u wakes by the interrupt, %u backstop looks (%u stale latches cleared), %u PMIC writes; mode %s\n",
		    btn_wakes, btn_looks, btn_stale, btn_writes, btn_ended ? "poll (ended)" : iceirq_polling(btn_wait) ? "poll" : "irq");
	}
}

static void
icebuttons_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t steps = (uint32_t)(uintptr_t)parameter;
	bool pon_ok, pin_ok;

	say("step 1: the arbiter (core %#lx, chnl_map %#lx, bus 0 owners %#lx, observer %#lx)\n", ARB_CORE_PHYS,
	    ARB_CHNL_MAP_PHYS, ARB_BUS0_OWNER_PHYS, ARB_OBSERVER_PHYS);
	if (!arb_setup("no buttons")) {
		return;
	}
	if (steps < 2) {
		return;
	}
	say("step 2: the peripherals' channels\n");
	find_apid(&pon);
	find_apid(&pin);
	if (steps < 3) {
		return;
	}
	say("step 3: what they are\n");
	pon_ok = identify(&pon, 0x01, 0x09, 0x09);
	pin_ok = identify(&pin, 0x10, 0x10, 0x15);
	if (steps < 4) {
		return;
	}
	say("step 4: the inputs\n");
	if (pon_ok) {
		pon_setup();
	}
	if (pin_ok) {
		pin_setup();
	}
	if (!power.usable && !volume_down.usable) {
		say("nothing readable: no buttons\n");
		return;
	}
	power.live = power.usable && !power.last;
	volume_up.live = volume_up.usable && !volume_up.last;
	volume_down.live = volume_down.usable && !volume_down.last;
	if (power.last || volume_up.last || volume_down.last) {
		say("held before watching:%s%s%s (believed once released)\n", power.last ? " power" : "",
		    volume_up.last ? " volume-up" : "", volume_down.last ? " volume-down" : "");
	}
	if (steps < 5) {
		summary();
		return;
	}
	/* PMT1: icebtn_irq=1 (the block above btn_write): the looks on the PMIC's interrupt; refused or off: the 16 ms poll */
	const bool irq = iceirq_wanted("icebtn_irq") && btn_irq_setup();
	uint64_t start = mach_absolute_time(), next_summary, minute;
	bool said_fall = false;

	say("step 5: watching%s%s%s every %u ms%s (power = the lock button)\n", power.usable ? " power" : "",
	    volume_up.usable ? " volume-up" : "", volume_down.usable ? " volume-down" : "", POLL_MS,
	    irq ? " while a key moves, else on the PMIC interrupt (icebtn_irq=1)" : "");
	/* the summary 10 s in, then every minute (it counted 16 ms ticks before PMT1: the same times) */
	nanoseconds_to_absolutetime(60 * NSEC_PER_SEC, &minute);
	nanoseconds_to_absolutetime(10 * NSEC_PER_SEC, &next_summary);
	next_summary += start;
	for (;;) {
		const bool waiting = irq && __atomic_load_n(&btn_ended, __ATOMIC_ACQUIRE) == 0;

		if (waiting) {
			btn_ack();              /* the latch cleared first, then the levels read (iceirq.h's order) */
		}
		poll_once();
		if (mach_absolute_time() >= next_summary) {
			summary();
			next_summary = next_summary - start < minute ? start + minute : next_summary + minute;
		}
		if (bus.failed >= 1000 && bus.failed * 2 > bus.reads) {
			say("more than half of %llu reads failed: giving up\n", bus.reads);
			if (irq) {
				btn_irq_end("giving up");
			}
			return;
		}
		if (waiting && iceirq_polling(btn_wait)) {
			if (!said_fall) {
				said_fall = true;
				say("irq: the interrupt fell back (a storm on INTID 778 or missed changes): the bits put back\n");
			}
			btn_irq_end("the fallback");
		} else if (waiting && btn_settled()) {
			if (iceirq_wait(btn_wait, btn_backstop_ms, btn_backstop_ms / 8)) {
				btn_wakes++;
			} else {
				btn_looks++;
				iceirq_note_pending(btn_wait, btn_backstop());
			}
			continue;
		}
		delay_for_interval(POLL_MS, NSEC_PER_MSEC);
	}
}

/* ---- the ADC's thermal monitors (iceskin) ----------------------------------------------------------------------- */

/*
 * iceskin: the shell's thermistors through the PMK8850's ADC (Linux's pmk8850 vadc, on the SPMI SDAM pages 0x90 and
 * 0x91), read through the same observer channels; written to only under iceskin=2 (the arming below). Page 0x90's slots
 * as Linux's thermal monitor arms them: 1 xo, 2 board, 3 flash, 4 wlan, 5 chg_cp, 6 skin, 7 usb_therm (slot 0 is the
 * shared immediate-conversion slot, ignored); page 0x91's 0 and 1: usb_temp_l / usb_temp_r.
 */
#define VADC_HS                 0x45                    /* handshake: [0] ready */
#define VADC_TM_EN_STS          0x47                    /* [n] slot n armed */
#define VADC_SLOT(n)            (0x5c + 2 * (n))        /* result slot n: a u16, little endian */
#define VADC_CLR_HI             0x4c                    /* a slot's high-threshold flag, [n] = slot n: write 1 to clear */
#define VADC_CLR_LO             0x4d                    /* its low-threshold flag */
#define VADC_STAGE              0x4f                    /* 0x4f..0x5a: the twelve staging bytes a trigger consumes */
#define VADC_TM_CTL             0x50                    /* [7] enabled, [2:0] the slot */
#define VADC_TM_INTERVAL        0x51                    /* the measurement interval's index */
#define VADC_DIG_PARAM          0x52                    /* [5:4] CAL_SEL, [3:2] DEC_RATIO_SEL */
#define VADC_CONV_REQ           0xe5                    /* the PBS trigger; it self-clears */
#define VADC_HS_TRIES           150                     /* Linux's 150 x 100 us = 15 ms */
#define VADC_HS_US              100

/* page 0x90's four slots as Linux's thermal monitor arms them, in the owner's order: slot, AMUX channel, SID byte */
static const struct tm_slot {
	uint8_t slot, chan, sid;
	const char *what;
} tm_slots[] = {
	{ 1, 0x44, 0x00, "xo" },
	{ 2, 0x48, 0x01, "board" },
	{ 4, 0x46, 0x01, "wlan" },
	{ 6, 0x44, 0x01, "skin" },
};
#define TM_SLOTS                (sizeof(tm_slots) / sizeof(tm_slots[0]))

static vm_offset_t vadc_chnl;                           /* page 0x90's write channel, mapped at its first write */
/* the proof of the allow-list: every write command sent, counted per register of page 0x90, and the refusals */
static uint16_t skin_wcount[256];
static uint32_t skin_refused;

/* one line: each register of page 0x90 written and how often, the refusals; skin_write is this file's only write path */
static void
skin_writes_report(void)
{
	char line[200];
	int at = 0;
	uint32_t total = 0;

	line[0] = 0;                            /* (snprintf terminates each piece; nothing written: an empty list) */

	for (unsigned reg = 0; reg < 256 && at >= 0 && (size_t)at < sizeof(line); reg++) {
		if (skin_wcount[reg] != 0) {
			at += snprintf(line + at, sizeof(line) - (size_t)at, " %02x:%u", reg, skin_wcount[reg]);
			total += skin_wcount[reg];
		}
	}
	say_skin("writes to page 0x90: %u (reg:count)%s; refused %u; no other page or peripheral\n", total, line,
	    skin_refused);
}

static uint32_t therm_ohm[5];                           /* skin, board, chg_cp, wlan, xo: as last read; 0 = none */

/* slot n's thermistor in ohms, a fraction of a 100 kOhm pull-up: code 0 = nothing measured, 0xffff = open */
static uint32_t
ntc_ohm(const uint8_t *b)
{
	uint32_t code = (uint32_t)b[0] | (uint32_t)b[1] << 8;
	uint64_t ohm;

	if (code == 0) {
		return 0;
	}
	if (code == 0xffff) {
		return 0xffffffffu;
	}
	ohm = (uint64_t)code * 100000 / (65535 - code);
	return ohm > 0xffffffffu ? 0xffffffffu : (uint32_t)ohm;
}

/* one read for the probe: on a problem one short line (at most 10 of them) and false; the next look comes anyway */
static bool
skin_read(const struct peripheral *p, uint8_t page, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	static unsigned said;
	const char *problem = spmi_read(p, reg, bytes, count, NULL);

	if (problem == NULL) {
		return true;
	}
	if (said++ < 10) {
		say_skin("reading %#x reg %#x: %s\n", page, reg, problem);
	}
	return false;
}

/* ---- iceskin=2's arming: the one write this file has ------------------------------------------------------------ */

/*
 * The owner approved exactly these writes to the PMK8850's ADC page 0x090 (SID 0, ppid 0x090; never page 0x091, never
 * another peripheral): the twelve staging bytes 0x4f..0x5a, the two clear registers 0x4c / 0x4d, and the trigger 0xe5.
 * The allow-list is in skin_writable(): anything else is refused before a channel is even mapped, so no other register
 * of the page (0x10..0x18 the interrupt block, 0x40..0x44, 0xe6) can be written by a mistake here.
 */

/* a command's status word, polled (no sleep: the bus lock is held) for at most 1 ms, as PMIC_ARB_TIMEOUT_US */
static uint32_t
chnl_done(vm_offset_t status_reg)
{
	uint64_t limit, start = mach_absolute_time();
	uint32_t status;

	nanoseconds_to_absolutetime(NSEC_PER_MSEC, &limit);
	do {
		status = rd(status_reg);
	} while (!(status & 1) && mach_absolute_time() - start < limit);
	return status;
}

/* the owner's list of registers, and only page 0x090's: the staging block, a slot's two clear flags, the trigger */
static bool
skin_writable(uint8_t reg)
{
	return (reg >= VADC_STAGE && reg <= 0x5a) || reg == VADC_CLR_HI || reg == VADC_CLR_LO || reg == VADC_CONV_REQ;
}

/* one byte to page 0x90, hakios_iceland_camera.c's sp_write: only to the apps' channel, true only on status exactly 1 */
static bool
skin_write(uint8_t reg, uint8_t val)
{
	vm_offset_t ch;
	uint32_t status;

	if (!skin_writable(reg)) {
		skin_refused++;
		say_skin("reg %#x <- %02x REFUSED: not an approved register\n", reg, val);
		return false;
	}
	if (!vadc0.found || vadc0.owner != ARB_EE) {
		skin_refused++;
		say_skin("reg %#x <- %02x REFUSED: not the apps' page\n", reg, val);
		return false;
	}
	skin_wcount[reg]++;                     /* every write command sent to the PMIC, by register (the summary line) */
	if (vadc_chnl == 0) {
		vm_offset_t phys = ARB_CHNLS_PHYS + 0x200UL * vadc0.apid, page = phys & ~(vm_offset_t)PAGE_MASK;
		vm_offset_t v = ml_io_map(page, PAGE_SIZE);

		if (v == 0) {
			say_skin("page 0x90's write channel is not mapped: no write\n");
			return false;
		}
		vadc_chnl = v + (phys - page);
	}
	ch = vadc_chnl;
	redwood_spmi_lock();
	wr(ch + 0x10, val);
	wr(ch + 0x00, (uint32_t)reg << 4);                              /* EXT_WRITEL, one byte */
	status = chnl_done(ch + 0x08);
	redwood_spmi_unlock();
	if (status != 1) {
		say_skin("reg %#x <- %02x: status %#x\n", reg, val, status);
	}
	return status == 1;
}

/* one byte of page 0x90 through the observer, as the read loop reads */
static bool
skin_byte(uint8_t reg, uint8_t *val)
{
	return skin_read(&vadc0, 0x90, reg, val, 1);
}

/* a staging byte: written, then read back through the observer; the difference is the failure */
static bool
skin_write_back(uint8_t reg, uint8_t val)
{
	uint8_t back = 0;

	if (!skin_write(reg, val)) {
		return false;
	}
	if (!skin_byte(reg, &back)) {
		return false;
	}
	if (back != val) {
		say_skin("reg %#x: %02x reads %02x\n", reg, val, back);
		return false;
	}
	return true;
}

/* Linux's vadc_handshake (qcom-spmi-adc5-gen3.c:176-214): ready 1 and the trigger consumed 0, 100 us apart, 150 tries */
static bool
wait_hs(void)
{
	uint8_t hs = 0, req = 0;

	for (unsigned tries = 0; tries < VADC_HS_TRIES; tries++) {
		if (skin_byte(VADC_HS, &hs) && skin_byte(VADC_CONV_REQ, &req) && hs == 0x01 && req == 0x00) {
			return true;
		}
		delay_for_interval(VADC_HS_US, NSEC_PER_USEC);
	}
	return false;
}

/*
 * One slot as qcom-spmi-adc-tm5-gen3.c:212-285 arms it: the twelve staging bytes (each read back), the trigger (no read
 * back: it self-clears), then the handshake again -- E5 back to 0 is the trigger consumed. `step` names where it stopped.
 */
static bool
arm_slot(const struct tm_slot *s, const char **step)
{
	struct {
		uint8_t reg, val;
	} block[] = {
		{ VADC_STAGE, s->sid },                                 /* TM_SID: the page's SID byte */
		{ VADC_TM_CTL, 0x80 | s->slot },                        /* enabled, this slot */
		{ VADC_TM_INTERVAL, 0x04 },                             /* 1 s */
		{ VADC_DIG_PARAM, 0x00 },                               /* below: the byte as it reads, two fields set */
		{ 0x53, 0x80 },                                         /* FAST_AVG enable */
		{ 0x54, s->chan },                                      /* the AMUX channel */
		{ 0x55, 0x02 },                                         /* settle: 200 us */
		{ 0x56, 0x00 },                                         /* CH_EN: no threshold interrupt */
		{ 0x57, 0x00 },
		{ 0x58, 0x00 },
		{ 0x59, 0x00 },
		{ 0x5a, 0xf0 },
	};
	uint8_t dig = 0;

	*step = "the handshake before it";
	if (!wait_hs()) {
		return false;
	}
	*step = "its DIG_PARAM";
	if (!skin_byte(VADC_DIG_PARAM, &dig)) {
		return false;
	}
	dig = (uint8_t)((dig & ~0x3cu) | 0x10 | 0x04);                  /* CAL_SEL 1 = ratiometric, DEC_RATIO_SEL 1 */
	block[3].val = dig;
	*step = "a staging byte";
	for (unsigned i = 0; i < sizeof(block) / sizeof(block[0]); i++) {
		if (!skin_write_back(block[i].reg, block[i].val)) {
			return false;
		}
	}
	*step = "the trigger";
	if (!skin_write(VADC_CONV_REQ, 0x01)) {
		return false;
	}
	*step = "the handshake after the trigger";
	return wait_hs();
}

/* adc_tm5_gen3_disable_channel (qcom-spmi-adc-tm5-gen3.c:168-208) for each slot armed so far, in its order */
static void
skin_disarm(uint32_t armed)
{
	for (uint8_t slot = 0; slot < 8; slot++) {
		bool ok = true;

		if (!(armed & 1u << slot)) {
			continue;
		}
		if (!wait_hs()) {
			ok = false;
		}
		if (ok) {
			ok = skin_write(VADC_CLR_HI, 1u << slot) && skin_write(VADC_CLR_LO, 1u << slot) &&
			    skin_write(VADC_TM_INTERVAL, 0x00) && skin_write(VADC_TM_CTL, 0x80 | slot) &&
			    skin_write(VADC_CONV_REQ, 0x01);
		}
		if (ok) {
			ok = wait_hs();
		}
		if (ok) {
			say_skin("disarmed slot %u\n", slot);
		} else {
			say_skin("slot %u: not disarmed\n", slot);
		}
	}
}

/*
 * iceskin=2's one arming pass (the owner's yes, 16 Nov 22:5x), before the read loop: the guards first, then the four
 * slots in order, then the check (TM_EN_STS's four bits, 2.5 s later a non-zero result in each slot). Any failure disarms
 * what was armed and stops: one pass, no retry, and the thread reads on. A reset clears the arming.
 */
static bool
skin_arm(void)
{
	uint32_t armed = 0;
	uint8_t sts = 0, r[2];
	const char *step = "";
	bool ok = true;

	if (psci_smp_hvc != 0) {
		say_skin("PSCI over hvc: not the Pad, no arming\n");
		return false;
	}
	if (!vadc0.found || vadc0.owner != ARB_EE) {
		say_skin("not the apps' page: no arming\n");
		return false;
	}
	if (!skin_byte(VADC_TM_EN_STS, &sts)) {
		return false;
	}
	if (sts != 0x00) {
		say_skin("TM already armed (%02x): no writes\n", sts);
		return false;
	}
	say_skin("TM_EN_STS before: %02x; arming slots 1 2 4 6\n", sts);
	for (unsigned i = 0; i < TM_SLOTS; i++) {
		/* counted as armed before the attempt: a slot that fails at or after its trigger is disarmed too (the
		 * disable sequence on a slot that was never armed only rewrites the staging block and triggers once more) */
		armed |= 1u << tm_slots[i].slot;
		if (!arm_slot(&tm_slots[i], &step)) {
			say_skin("slot %u (%s): %s: not armed\n", tm_slots[i].slot, tm_slots[i].what, step);
			ok = false;
			break;
		}
	}
	if (ok && !skin_byte(VADC_TM_EN_STS, &sts)) {
		ok = false;
	}
	if (ok && (sts & 0x56) != 0x56) {
		say_skin("TM_EN_STS %02x, not 0x56: not armed\n", sts);
		ok = false;
	}
	if (ok) {
		delay_for_interval(2500, NSEC_PER_MSEC);
		for (unsigned i = 0; i < TM_SLOTS; i++) {
			if (!skin_read(&vadc0, 0x90, VADC_SLOT(tm_slots[i].slot), r, 2) || (r[0] == 0 && r[1] == 0)) {
				say_skin("slot %u (%s) has no result: not armed\n", tm_slots[i].slot, tm_slots[i].what);
				ok = false;
				break;
			}
		}
	}
	if (!ok) {
		skin_disarm(armed);
		if (skin_byte(VADC_TM_EN_STS, &sts)) {
			say_skin("TM_EN_STS after the disarm: %02x\n", sts);
		}
		skin_writes_report();
		return false;
	}
	say_skin("armed slots 1 2 4 6 (TM_EN_STS after: %02x)\n", sts);
	skin_writes_report();
	return true;
}

static void
iceskin_thread(void *parameter, __unused wait_result_t result)
{
	uint8_t h[3], a[8], b[8], tm1, u[4];
	uint32_t v[8], level = (uint32_t)(uintptr_t)parameter;
	const char *how = "read only (no PMIC write)";
	unsigned lines = 0;

	delay_for_interval(25, NSEC_PER_SEC);   /* (the buttons have had the arbiter by then; the PMIC is long up) */
	/* QEMU's virt machine (PSCI over HVC) has no SPMI arbiter at these addresses: nothing is mapped, read or written */
	if (psci_smp_hvc != 0) {
		say_skin("PSCI over hvc: not the Pad, nothing mapped, read or written\n");
		return;
	}
	if (!arb_setup("no iceskin")) {
		say_skin("no arbiter: nothing to read\n");
		return;
	}
	find_apid(&vadc0);
	find_apid(&vadc1);
	if (!vadc0.found || !vadc1.found) {
		say_skin("the ADC is not on bus 0: nothing to read\n");
		return;
	}
	if (level >= 2 && skin_arm()) {
		how = "slots 1 2 4 6 armed by us";
	}
	say_skin("the ADC's thermal monitors every 5 s, %s\n", how);
	for (;;) {
		if (skin_read(&vadc0, 0x90, VADC_HS, h, 3) &&                /* 0x45..0x47 */
		    skin_read(&vadc0, 0x90, VADC_SLOT(0), a, 8) &&           /* slots 0..3 */
		    skin_read(&vadc0, 0x90, VADC_SLOT(4), b, 8) &&           /* slots 4..7 */
		    skin_read(&vadc1, 0x91, VADC_TM_EN_STS, &tm1, 1) &&
		    skin_read(&vadc1, 0x91, VADC_SLOT(0), u, 4)) {           /* usb_temp_l, usb_temp_r */
			for (unsigned n = 0; n < 4; n++) {
				v[n] = ntc_ohm(&a[2 * n]);
				v[4 + n] = ntc_ohm(&b[2 * n]);
			}
			therm_ohm[0] = v[6];            /* skin */
			therm_ohm[1] = v[2];            /* board */
			therm_ohm[2] = v[5];            /* the charge pump */
			therm_ohm[3] = v[4];            /* wlan */
			therm_ohm[4] = v[1];            /* xo */
			say_skin("hs %02x tm %02x/%02x xo %u board %u wlan %u cp %u skin %u usb %u %u %u (ohm)\n", h[0], h[2],
			    tm1, v[1], v[2], v[4], v[5], v[6], v[7], ntc_ohm(&u[0]), ntc_ohm(&u[2]));
		}
		lines++;
		delay_for_interval(lines < 60 ? 5000 : 30000, NSEC_PER_MSEC);
	}
}

/* the thermistors as last read (0 skin, 1 board, 2 chg_cp, 3 wlan, 4 xo; 0 = no reading), for later use */
uint32_t hakios_iceland_skin_ohm(unsigned which);
uint32_t
hakios_iceland_skin_ohm(unsigned which)
{
	return which < 5 ? therm_ohm[which] : 0;
}

/*
 * w5-shell: the thermistors' temperatures. The 100 kOhm NTC's resistance at each whole degree from -40 C (row i = -40 + i
 * C), the owner's Linux's adcmap7_100k (a2e1ea44d3c3 drivers/iio/adc/qcom-vadc-common.c:121-; its y is the temperature x
 * 1024, so a Linux reading is 2.4 % high; here the degree is the row). Plain static: __TEXT has little room. Linux's
 * qcom_vadc_map_voltage_temp interpolates linearly between two rows; so does this.
 */
static uint32_t ntc100k_ohm[] = {
	4250657, 3962085, 3694875, 3447322, 3217867, 3005082, 2807660, 2624405,
	2454218, 2296094, 2149108, 2012414, 1885232, 1766846, 1656598, 1553884,
	1458147, 1368873, 1285590, 1207863, 1135290, 1067501, 1004155, 944935,
	889550, 837731, 789229, 743813, 701271, 661405, 624032, 588982,
	556100, 525239, 496264, 469050, 443480, 419448, 396851, 375597,
	355598, 336775, 319052, 302359, 286630, 271806, 257829, 244646,
	232209, 220471, 209390, 198926, 189040, 179698, 170868, 162519,
	154622, 147150, 140079, 133385, 127046, 121042, 115352, 109960,
	104848, 100000, 95402, 91038, 86897, 82965, 79232, 75686,
	72316, 69114, 66070, 63176, 60423, 57804, 55312, 52940,
	50681, 48531, 46482, 44530, 42670, 40897, 39207, 37595,
	36057, 34590, 33190, 31853, 30577, 29358, 28194, 27082,
	26020, 25004, 24033, 23104, 22216, 21367, 20554, 19776,
	19031, 18318, 17636, 16982, 16355, 15755, 15180, 14628,
	14099, 13592, 13106, 12640, 12192, 11762, 11350, 10954,
	10574, 10209, 9858, 9521, 9197, 8886, 8587, 8299,
	8023, 7757, 7501, 7254, 7017, 6789, 6570, 6358,
	6155, 5959, 5770, 5588, 5412, 5243, 5080, 4923,
	4771, 4625, 4484, 4348, 4217, 4090, 3968, 3850,
	3736, 3626, 3519, 3417, 3317, 3221, 3129, 3039,
	2952, 2868, 2787, 2709, 2633, 2560, 2489, 2420,
};
#define NTC_ROWS        (sizeof(ntc100k_ohm) / sizeof(ntc100k_ohm[0]))

/* a thermistor's temperature in tenths of a degree C (which as hakios_iceland_skin_ohm); -1000: no reading or off the table */
int32_t hakios_iceland_skin_deci(unsigned which);
int32_t
hakios_iceland_skin_deci(unsigned which)
{
	const uint32_t r = hakios_iceland_skin_ohm(which);

	if (r == 0 || r == 0xffffffffu || r > ntc100k_ohm[0] || r < ntc100k_ohm[NTC_ROWS - 1]) {
		return -1000;
	}
	for (uint32_t i = 0; i + 1 < NTC_ROWS; i++) {
		const uint32_t hi = ntc100k_ohm[i], lo = ntc100k_ohm[i + 1];

		if (r <= hi && r >= lo) {
			return (-40 + (int32_t)i) * 10 + (int32_t)(((uint64_t)(hi - r) * 10 + (hi - lo) / 2) / (hi - lo));
		}
	}
	return -1000;
}

/*
 * ---- kit2 g-hw (K8): the reboot reason in the PMIC's SDAM cell --------------------------------------------------------
 * Sheng's way: UniXNU-sheng package/BootResetCore.h (MIT; research/refs/unixnu-sheng-2026-11-23-tip :1-87, the same file
 * in piano-macos-code002 e9ff4f0): the APID that serves the SDAM peripheral (the first mapping, replaced by one this EE
 * owns: :40-51), one byte read through this EE's observer channel and written through the APID's channel (:61-74), the
 * cell's bit 0 kept and the reason in bits 7:1, read back after the write (:76-86). Sheng's SM8550 values are PPID 0x071,
 * byte 0x48 on a v7 arbiter; ours, from the owner's DTS (linux a2e1ea44d3c3): pmk8850.dtsi:92-103 pmk8850_sdam_2
 * nvram@7100 on SID 0 (PPID 0x071), reboot-reason@48 reg <0x48 1>, bits <1 7>; :13-19 reboot-mode recovery 1, bootloader 2
 * (kaanapali-oneplus-iceland.dts:1591-1595: the stock DT keeps 0x48 the restart reason, U-Boot's reboot-bootloader writes it
 * too); the v8 arbiter as above (arb_setup, find_apid; kaanapali.dtsi:5226-5255).
 *
 * The reasons are ours, kept clear of the boot loader's 1 (recovery) and 2 (bootloader): 0x60 running (written once this
 * file starts: still there at the next boot = no orderly end, i.e. a watchdog bite, a hang reset, a power loss), 0x61 panic,
 * 0x62 the watchdog's pings ended on purpose (icewdt_test / reset-after + 30 s), 0x63 restart, 0x64 reset-after, 0x65 power
 * off, 0x66 the watchdog's bark taken and our PSCI reset made (osfmk/arm64/psci_halt.c icewdt_bark). The first reason after
 * "running" wins (a panic that then resets stays "panic"), except that a bark may follow 0x62. Fedora reads the same cell:
 * build/runs/kit2/g-hw/sdam-reason-fedora.sh (read only).
 *   (default)  READ ONLY: one line "icesdam: ..." at start with the cell as found (the previous run's reason), on the Pad
 *   icesdam=1  (OFF by default: a new kind of PMIC write, the owner decides) ... and the reasons written: "running" at start,
 *              then the end's reason from osfmk/arm64/psci_halt.c (hakios_iceland_sdam_reason). Only to an APID our EE 0
 *              owns, one byte, register 0x48 of PPID 0x071 and nothing else.
 *   icesdam=0  nothing at all (no line, no read)
 * A panic's write takes no lock (the other cores are stopped, maybe holding the bus lock); the SDAM's two channels are
 * used by nothing else here, one writer at a time (sdam_busy).
 */
#define SDAM_CELL               0x48
#define SDAM_RUNNING            0x60

static struct peripheral sdam = { .name = "PMK8850 SDAM 2", .ppid = 0x071 };       /* SID 0, 0x7100 */
static vm_offset_t sdam_chnl;
static volatile uint32_t sdam_armed, sdam_busy, sdam_state;     /* sdam_state: the reason this run wrote last */

static uint32_t
sdam_cmd(vm_offset_t ch, uint32_t cmd, bool lock)
{
	uint32_t status;

	if (lock) {
		redwood_spmi_lock();
	}
	wr(ch + OBS_CMD, cmd);
	status = chnl_done(ch + OBS_STATUS);
	if (lock) {
		redwood_spmi_unlock();
	}
	return status;
}

/* the cell through our observer channel; false when the arbiter did not answer 1 */
static bool
sdam_read(uint8_t *v, bool lock)
{
	vm_offset_t ch = arb_obs + 0x20UL * sdam.apid;

	if (sdam_cmd(ch, CMD_READ | SDAM_CELL << 4, lock) != STATUS_DONE) {
		return false;
	}
	*v = (uint8_t)rd(ch + OBS_RDATA0);
	return true;
}

/* BootResetCore.h br_set_bootloader's steps with our reason: read, bit 0 kept, write, read back; 0 or a step's code */
static int
sdam_write(uint32_t reason, bool lock)
{
	uint8_t before = 0, after = 0, next;

	if (!sdam_read(&before, lock)) {
		return 1;
	}
	next = (uint8_t)((before & 1) | reason << 1);
	wr(sdam_chnl + 0x10, next);             /* WDATA0 */
	if (sdam_cmd(sdam_chnl, (uint32_t)SDAM_CELL << 4, lock) != STATUS_DONE) {       /* EXT_WRITEL, one byte */
		return 2;
	}
	if (!sdam_read(&after, lock)) {
		return 3;
	}
	return after == next ? 0 : 4;
}

/* osfmk/arm64/psci_halt.c, before a reset / the end of a run: 0 written, ENODEV not armed, EALREADY a reason is there */
int hakios_iceland_sdam_reason(uint32_t reason, int from_panic);
int
hakios_iceland_sdam_reason(uint32_t reason, int from_panic)
{
	int rc;

	if (!sdam_armed || reason > 0x7f) {
		return ENODEV;
	}
	if (sdam_state != SDAM_RUNNING && !(sdam_state == 0x62 && reason == 0x66)) {
		return EALREADY;        /* (the one exception: the bark that follows the pings' end says it came) */
	}
	if (__atomic_exchange_n(&sdam_busy, 1, __ATOMIC_ACQUIRE) != 0) {
		return EBUSY;
	}
	rc = sdam_write(reason, !from_panic);
	if (rc == 0) {
		sdam_state = reason;
	}
	__atomic_store_n(&sdam_busy, 0, __ATOMIC_RELEASE);
	return rc == 0 ? 0 : EIO;
}

static const char *
sdam_name(uint32_t r)
{
	return r == 0 ? "none" : r == 1 ? "recovery" : r == 2 ? "bootloader" : r == 0x60 ? "running: no orderly end (a bite?)" :
	       r == 0x61 ? "panic" : r == 0x62 ? "watchdog pings ended" : r == 0x63 ? "restart" : r == 0x64 ? "reset-after" :
	       r == 0x65 ? "power off" : r == 0x66 ? "watchdog bark: PSCI reset" : "not ours";
}

static void
icesdam_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t mode = (uint32_t)(uintptr_t)parameter;
	uint8_t v = 0;
	int rc = -1;

	if (psci_smp_hvc != 0) {
		printf("icesdam: PSCI over hvc: not the Pad, nothing mapped, read or written\n");
		return;
	}
	if (!arb_setup("no icesdam")) {
		return;
	}
	find_apid(&sdam);
	if (!sdam.found || !sdam_read(&v, true)) {
		printf("icesdam: the SDAM cell is not readable (apid %s)\n", sdam.found ? "found" : "none");
		return;
	}
	if (mode == 1 && sdam.owner == ARB_EE) {
		vm_offset_t phys = ARB_CHNLS_PHYS + 0x200UL * sdam.apid, page = phys & ~(vm_offset_t)PAGE_MASK;
		vm_offset_t m = ml_io_map(page, PAGE_SIZE);

		if (m != 0) {
			sdam_chnl = m + (phys - page);
			sdam_state = SDAM_RUNNING;      /* (the gate below lets "running" itself through) */
			__atomic_store_n(&sdam_armed, 1, __ATOMIC_RELEASE);
			rc = hakios_iceland_sdam_reason(SDAM_RUNNING, 0);
			if (rc != 0) {
				sdam_armed = 0;         /* a write that did not read back: no more writes in this run */
			}
		}
	}
	printf("icesdam: reboot reason cell (PPID 0x071 +0x48, apid %u, ee %u) was %#x: reason %#x (%s), bit 0 %u; %s (%d)\n",
	    sdam.apid, sdam.owner, v, v >> 1, sdam_name(v >> 1), v & 1, mode != 1 ? "read only" :
	    sdam_armed ? "icesdam=1: running written" : "icesdam=1: NOT armed", rc);
}

/*
 * ---- GAINS-28 D: the PMIC power-on log (icepon=1, READ ONLY) -------------------------------------------------------
 * yukingai/UniXNU-sheng zus-plus-pon 5c554ecc package/BootReset.c boot_reset_ponlog (BSD-2-Clause-Patent; the logic
 * ported): the PBS firmware of a Gen3 PMIC (PMK8350 and later) appends its power-on, power-off, reset and fault events to
 * a FIFO in one of the SID 0 SDAM blocks. Register facts (downstream pmic-pon-log.c, GPL: facts only): SDAM peripheral
 * type 0x2e at 0x04, the FIFO's push pointer at 0x46, 4-byte entries {state, event, data1, data0} in 0x4b..0xbf. Which
 * SDAM holds it is not known here, so every SDAM-typed peripheral of SID 0 with PPID 0x070..0x09f has its 0x46 printed,
 * and the FIFO of each whose pointer lies in 0x4b..0xc0 is dumped raw (at most three), decoded off the device.
 * Arbiter: yukingai's code reads a v7 arbiter (BR_VERSION_V7_MIN..V8_MIN); ours is v8 (0x80000001, Linux on this tablet
 * and arb_setup above), so the PPID -> APID walk and the observer reads are this file's v8 ones (chnl_map + 4 * apid,
 * obsrvr + 0x20 * apid, the extended-read-long command), with the same first-mapping / our-EE rule as find_apid.
 * Every register access here is one plain 32-bit ldr or str (inline asm; Gunyah's no-syndrome rule). Reads only: the
 * only stores are the observer channel's command words, exactly as every spmi_read. Not on QEMU (psci over hvc).
 *   icepon=1   one "icepon: ponlog ptr ..." line and up to three "icepon: sdam 0xNN fifo ..." lines at start
 *   (default)  icepon=0: nothing
 */
static inline uint32_t
pon_rd(vm_offset_t a)
{
	uint32_t v;

	__asm__ volatile ("ldr %w0, [%1]" : "=r" (v) : "r" (a) : "memory");
	return v;
}

static inline void
pon_wr(vm_offset_t a, uint32_t v)
{
	__asm__ volatile ("str %w0, [%1]" : : "r" (v), "r" (a) : "memory");
}

/* up to 8 bytes from reg of the apid through our observer channel; false unless the arbiter said done, no error bit */
static bool
pon_read(uint32_t apid, uint8_t reg, uint8_t *bytes, uint32_t count)
{
	vm_offset_t ch = arb_obs + 0x20UL * apid;
	uint64_t start = mach_absolute_time(), limit;
	uint32_t status, data[2];

	nanoseconds_to_absolutetime(READ_TIMEOUT_US * (uint64_t)NSEC_PER_USEC, &limit);
	redwood_spmi_lock();
	pon_wr(ch + OBS_CMD, CMD_READ | (uint32_t)reg << 4 | (count - 1));
	do {
		status = pon_rd(ch + OBS_STATUS);
	} while (!(status & STATUS_DONE) && mach_absolute_time() - start < limit);
	data[0] = pon_rd(ch + OBS_RDATA0);
	data[1] = count > 4 ? pon_rd(ch + OBS_RDATA1) : 0;
	redwood_spmi_unlock();
	if (status != STATUS_DONE) {
		return false;
	}
	for (uint32_t i = 0; i < count; i++) {
		bytes[i] = (uint8_t)(data[i / 4] >> (8 * (i % 4)));
	}
	return true;
}

/*
 * ---- survey item 13: the wall clock from the PMIC at start (icertc, READ ONLY) ----------------------------------------
 * The method of UniXNU-sheng 763a74ecee package/BoardClock.cpp (BSD-2-Clause-Patent; it leaves it off): the RTC's raw
 * seconds plus the offset our Linux keeps. Values are this tablet's: the counter is PMK8850's RTC, PPID 0x061 (SID 0,
 * 0x6100), four bytes little endian at +0x48 (IcelandSleep.cpp rtcRaw; rtc-pm8xxx.c: the low byte read again for a
 * carry); the offset is 8 bytes little endian at +0x7c of SDAM 2, PPID 0x071 -- the block whose +0x48 icesdam reads
 * (iceland-linux patches 0281, 0282, 0337: real time = counter + offset, 0 = unset; facts only). Both through our
 * observer channel (pon_read: each read bounded by READ_TIMEOUT_US; two fixed-length APID scans and at most four
 * transfers, so the whole is bounded too -- the time it took is printed, never a reason to drop the date). NO PMIC write.
 * Used by iokit/Kernel/GenericARMPE.cpp findBootEpoch (after epoch=, before /chosen boot-epoch) only if the offset is
 * not 0 and the date lies from one day before the kernel's build (iceland_build_epoch: config/version.c, stamped by
 * newvers.pl at build time; never before this code's date) to less than 10 years after this code's date (the plan's
 * "less than 10 years later"; before 2036-12-22), and not before the loader's boot-epoch; otherwise the old way. One line:
 *   "icertc: counter N offset M date D (used | rejected: why)"
 * Word icertc: 1 (code default) = this, 0 = the old way (no read, no line).
 */
#define ICERTC_CNT_PPID         0x061
#define ICERTC_CNT_REG          0x48
#define ICERTC_OFS_PPID         0x071
#define ICERTC_OFS_REG          0x7c
#define ICERTC_MIN              1704067200ull   /* 2024-01-01 00:00:00 UTC: the floor if the build stamp is older */
#define ICERTC_CODE_DATE        1797897600ull   /* 2026-12-22 00:00:00 UTC: this code's date */
#define ICERTC_END              (ICERTC_CODE_DATE + 3653ull * 86400)    /* 2036-12-22 00:00:00 UTC: + 10 years */

extern const unsigned long long iceland_build_epoch;   /* config/version.c.template (newvers.pl) */
extern int psci_halt_conduit(void);     /* osfmk/arm64/psci_halt.c: 0 smc (the Pad), 1 hvc (QEMU), -1 none */

/*
 * NULL = use *date (counter + offset); else why not. built: the build's moment; the lower bound is one day before it
 * (margin for the build machine's clock), never before this code's date.
 */
static const char *
icertc_judge(uint32_t counter, uint64_t offset, uint64_t not_before, uint64_t built, uint64_t *date)
{
	const uint64_t build_day = built > ICERTC_CODE_DATE + 86400 ? built - 86400 : ICERTC_CODE_DATE;

	*date = offset < ICERTC_END ? (uint64_t)counter + offset : 0;
	if (offset == 0) {
		return "offset 0 (unset)";
	}
	if (offset >= ICERTC_END || *date >= ICERTC_END) {
		return "10 years or more after this code (2036-12-22 on)";
	}
	if (*date < ICERTC_MIN) {
		return "before 2024-01-01";
	}
	if (*date < build_day) {
		return "before the kernel's build date";
	}
	if (*date < not_before) {
		return "before the loader's boot-epoch";
	}
	return NULL;
}

/* seconds since 1970 as "YYYY-MM-DD hh:mm:ss UTC" (days to civil: H. Hinnant's algorithm) */
static void
icertc_civil(uint64_t t, char *buf, size_t size)
{
	const uint64_t z = t / 86400 + 719468, era = z / 146097, doe = z - era * 146097;
	const uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365, doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
	const uint64_t mp = (5 * doy + 2) / 153, d = doy - (153 * mp + 2) / 5 + 1, m = mp < 10 ? mp + 3 : mp - 9;
	const uint64_t y = yoe + era * 400 + (m <= 2), s = t % 86400;

	snprintf(buf, size, "%04llu-%02llu-%02llu %02llu:%02llu:%02llu UTC", y, m, d, s / 3600, s / 60 % 60, s % 60);
}

/* find_apid's rule (the first apid of the ppid, unless a later one is our ee's), without its lines */
static bool
icertc_apid(uint16_t ppid, uint32_t *apid)
{
	bool found = false;

	for (uint32_t a = 0; a < bus0_apids; a++) {
		uint32_t map = pon_rd(arb_map + 4UL * a);

		if (map == 0 || (map & 0x1fff) != ppid) {
			continue;
		}
		if (!found || (pon_rd(arb_owner + 4UL * a) & 7) == ARB_EE) {
			*apid = a;
			found = true;
		}
	}
	return found;
}

/* iokit/Kernel/GenericARMPE.cpp findBootEpoch: 1 and *date when the PMIC's clock is taken, else 0 */
int hakios_iceland_pmic_clock(uint64_t not_before, uint64_t *date);
int
hakios_iceland_pmic_clock(uint64_t not_before, uint64_t *date_out)
{
	uint32_t cnt_apid = 0, ofs_apid = 0, counter = 0;
	uint64_t offset = 0, date = 0, ns;
	const uint64_t t0 = mach_absolute_time();
	uint8_t c[4] = { 0 }, again = 0, o[8] = { 0 };
	const char *why = NULL;
	char when[40];

	/* psci_smp_hvc is not set yet this early (psci_smp_init runs later): the halt conduit is (STARTUP EARLY_BOOT) */
	if (psci_halt_conduit() != 0) {
		printf("icertc: PSCI conduit %d (not smc): not the Pad, nothing read (the old way)\n", psci_halt_conduit());
		return 0;
	}
	if (!arb_setup("no icertc")) {
		printf("icertc: the arbiter is not set up: nothing read (the old way)\n");
		return 0;
	}
	if (!icertc_apid(ICERTC_CNT_PPID, &cnt_apid) || !icertc_apid(ICERTC_OFS_PPID, &ofs_apid)) {
		why = "no apid for the RTC counter (0x061) or SDAM 2 (0x071)";
	} else if (!pon_read(cnt_apid, ICERTC_CNT_REG, c, 4) || !pon_read(cnt_apid, ICERTC_CNT_REG, &again, 1) ||
	    (again < c[0] && !pon_read(cnt_apid, ICERTC_CNT_REG, c, 4))) {
		why = "the counter was not read";
	} else if (!pon_read(ofs_apid, ICERTC_OFS_REG, o, 8)) {
		why = "the offset was not read";
	}
	counter = (uint32_t)c[0] | (uint32_t)c[1] << 8 | (uint32_t)c[2] << 16 | (uint32_t)c[3] << 24;
	for (int i = 7; i >= 0; i--) {
		offset = offset << 8 | o[i];
	}
	if (why == NULL) {
		why = icertc_judge(counter, offset, not_before, iceland_build_epoch, &date);
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	if (date != 0) {
		icertc_civil(date, when, sizeof(when));
	} else {
		strlcpy(when, "-", sizeof(when));
	}
	printf("icertc: counter %u offset %llu date %s (%s%s) (apids %u / %u, %llu us; read only)\n", counter, offset, when,
	    why != NULL ? "rejected: " : "used", why != NULL ? why : "", cnt_apid, ofs_apid, ns / NSEC_PER_USEC);
	if (why != NULL) {
		return 0;
	}
	*date_out = date;
	return 1;
}

#define PON_PPID_FROM           0x070
#define PON_PPID_COUNT          0x30            /* 0x070..0x09f */
#define PON_SDAM_TYPE           0x2e
#define PON_PUSH_PTR            0x46
#define PON_FIFO_FIRST          0x4b
#define PON_FIFO_LAST           0xbf

static void
icepon_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint16_t apid[PON_PPID_COUNT];
	char line[256];
	int n, dumped = 0, sdams = 0;

	if (psci_smp_hvc != 0) {
		printf("icepon: PSCI over hvc: not the Pad, nothing mapped or read\n");
		return;
	}
	if (!arb_setup("no icepon")) {
		printf("icepon: the arbiter is not set up: no ponlog\n");
		return;
	}
	for (int k = 0; k < PON_PPID_COUNT; k++) {
		apid[k] = 0xffff;
	}
	for (uint32_t a = 0; a < bus0_apids; a++) {
		uint32_t map = pon_rd(arb_map + 4UL * a), ppid = map & 0x1fff;

		if (map == 0 || ppid < PON_PPID_FROM || ppid >= PON_PPID_FROM + PON_PPID_COUNT) {
			continue;
		}
		if (apid[ppid - PON_PPID_FROM] == 0xffff || (pon_rd(arb_owner + 4UL * a) & 7) == ARB_EE) {
			apid[ppid - PON_PPID_FROM] = (uint16_t)a;
		}
	}
	n = snprintf(line, sizeof(line), "icepon: ponlog ptr (SID 0 SDAM ppid:push pointer 0x46)");
	for (int k = 0; k < PON_PPID_COUNT && n > 0 && n < (int)sizeof(line) - 8; k++) {
		uint8_t type = 0, ptr = 0;

		if (apid[k] == 0xffff || !pon_read(apid[k], 0x04, &type, 1) || type != PON_SDAM_TYPE ||
		    !pon_read(apid[k], PON_PUSH_PTR, &ptr, 1)) {
			continue;
		}
		sdams++;
		n += snprintf(line + n, sizeof(line) - (size_t)n, " %02x:%02x", PON_PPID_FROM + k, ptr);
	}
	printf("%s; %d SDAM blocks (v8 arbiter, %u apids)\n", line, sdams, bus0_apids);
	for (int k = 0; k < PON_PPID_COUNT && dumped < 3; k++) {
		uint8_t type = 0, ptr = 0, fifo[PON_FIFO_LAST - PON_FIFO_FIRST + 1 + 7];
		uint32_t bad = 0;
		char hex[2 * sizeof(fifo) + 1];

		if (apid[k] == 0xffff || !pon_read(apid[k], 0x04, &type, 1) || type != PON_SDAM_TYPE ||
		    !pon_read(apid[k], PON_PUSH_PTR, &ptr, 1) || ptr < PON_FIFO_FIRST || ptr > PON_FIFO_LAST + 1) {
			continue;
		}
		for (uint32_t r = PON_FIFO_FIRST; r <= PON_FIFO_LAST; r += 8) {
			uint32_t c = PON_FIFO_LAST + 1 - r < 8 ? PON_FIFO_LAST + 1 - r : 8;

			if (!pon_read(apid[k], (uint8_t)r, fifo + (r - PON_FIFO_FIRST), c)) {
				memset(fifo + (r - PON_FIFO_FIRST), 0, c);
				bad++;
			}
		}
		for (uint32_t i = 0; i <= PON_FIFO_LAST - PON_FIFO_FIRST; i++) {
			snprintf(hex + 2 * i, 3, "%02x", fifo[i]);
		}
		printf("icepon: sdam %02x (apid %u) push pointer %02x fifo 4b..bf (4-byte entries state,event,data1,data0)%s: %s\n",
		    PON_PPID_FROM + k, apid[k], ptr, bad ? " (some 8-byte reads failed: zeroes there)" : "", hex);
		dumped++;
	}
	if (dumped == 0) {
		printf("icepon: no SDAM block has a push pointer in 0x4b..0xc0: no FIFO dumped\n");
	}
}

/*
 * ---- S16-K7 / S15-27 step 1 (SURV15 FINDINGS): the PMIC's PS_HOLD reset type, READ ONLY -------------------------------
 * Under Gunyah the PSCI SYSTEM_OFF (psci_halt, including the ice_shutdown=1 thermal power-off, hakios_iceland_cpu.c) just lets
 * PS_HOLD drop, and the PMIC then does whatever PS_HOLD reset type the boot loader left in PON. With a warm- or hard-reset type
 * left there, a 120 C "off" would come back as a reboot into a hot SoC. This only LOOKS: one line at start says which type is
 * set. Step 2 (writing SHUTDOWN before SYSTEM_OFF) is a PMIC write and needs the owner's yes: not here.
 * Adaptation note (sheng's way, adapted): luckyday998/UniXNU-sheng package/BootReset.c reads and writes PS_HOLD_RST_CTL on ITS
 * PMK8550's PON (+0x52 / +0x53); those numbers are NOT used. Registers and type codes are our Linux reference a2e1ea44
 * (drivers/input/misc/pm8941-pwrkey.c, GPL: facts only): PON_REV2 +0x01, PON_SUBTYPE +0x05, PON_PS_HOLD_RST_CTL +0x5a (type in
 * [3:0]: 1 warm reset, 4 shutdown, 7 hard reset; downstream qpnp-power-on adds 5 DVDD shutdown, 8 DVDD hard reset), and
 * PON_PS_HOLD_RST_CTL2 +0x5b bit 7 = the enable (a PMIC with revision 0 has the enable in bit 7 of +0x5a itself).
 * Base: our PMK8850's PON is pon@1300 (hlos) in the tablet DT (kaanapali-oneplus-iceland.flat.dts:4205-4208), SID 0, the
 * same peripheral `pon` above reads its key status from (PPID 0x013); the read path is spmi_read, as every read here.
 *   (default)   icepshold=1: the one line "icepshold: ..." at start; icepshold=0: nothing (no read)
 */
#define PON_REV2                0x01
#define PON_PS_HOLD_RST_CTL     0x5a
#define PON_PS_HOLD_ENABLE      0x80
#define PON_PS_HOLD_TYPE_MASK   0x0f

static struct peripheral pshold = { .name = "PMK8850 PON (hlos) PS_HOLD", .ppid = 0x013 };      /* SID 0, 0x1300 */

static const char *
pshold_type_name(uint32_t type)
{
	switch (type) {
	case 1: return "WARM_RESET";
	case 4: return "SHUTDOWN";
	case 5: return "DVDD_SHUTDOWN";
	case 7: return "HARD_RESET";
	case 8: return "DVDD_HARD_RESET";
	default: return "not a known type";
	}
}

static void
icepshold_thread(__unused void *parameter, __unused wait_result_t result)
{
	uint8_t rev = 0, id[2] = { 0, 0 }, ctl[2] = { 0, 0 };
	uint32_t status = 0, type, enable;
	const char *problem;

	if (psci_smp_hvc != 0) {
		printf("icepshold: PSCI over hvc: not the Pad, nothing mapped or read\n");
		return;
	}
	if (!arb_setup("no icepshold")) {
		printf("icepshold: the arbiter is not set up: the PS_HOLD reset type is not read\n");
		return;
	}
	find_apid(&pshold);
	if (!pshold.found) {
		printf("icepshold: no apid for the PON (ppid %#x): the PS_HOLD reset type is not read\n", pshold.ppid);
		return;
	}
	problem = spmi_read(&pshold, PON_REV2, &rev, 1, &status);
	if (problem == NULL) {
		problem = spmi_read(&pshold, 0x04, id, 2, &status);
	}
	if (problem == NULL) {
		problem = spmi_read(&pshold, PON_PS_HOLD_RST_CTL, ctl, 2, &status);
	}
	if (problem != NULL) {
		printf("icepshold: reading %s: %s (status %#x): the PS_HOLD reset type is not known\n", pshold.name, problem, status);
		return;
	}
	type = ctl[0] & PON_PS_HOLD_TYPE_MASK;
	enable = (rev == 0 ? ctl[0] : ctl[1]) & PON_PS_HOLD_ENABLE ? 1 : 0;
	printf("icepshold: %s (apid %u, ee %u): rev2 %#x, type %#x subtype %#x; PS_HOLD_RST_CTL (+0x5a) %#x = reset type %u (%s), "
	    "PS_HOLD_RST_CTL2 (+0x5b) %#x, PS_HOLD reset %s; %s; READ ONLY, nothing written (icepshold=0 off)\n",
	    pshold.name, pshold.apid, pshold.owner, rev, id[0], id[1], ctl[0], type, pshold_type_name(type), ctl[1],
	    enable ? "enabled" : "NOT enabled",
	    type == 4 ? "a PS_HOLD drop here powers OFF (SHUTDOWN)" :
	    (type == 1 || type == 7 || type == 8) ? "a PS_HOLD drop here RESETS, so a thermal power-off would reboot (S15-27 step 2 needs the owner)" :
	    "not a type this kernel knows: read the value by hand");
}

/* the threads start once, whichever of the two boot args is on (redwood_input_init calls this once) */
static volatile uint32_t started;

void
hakios_iceland_buttons_init(void)
{
	uint32_t steps = 0, skin = 0, expected = 0;
	bool buttons, probe;
	thread_t thread;

	buttons = PE_parse_boot_argn("icebuttons", &steps, sizeof(steps)) && steps != 0;
	probe = PE_parse_boot_argn("iceskin", &skin, sizeof(skin)) && skin != 0;
	if (!__atomic_compare_exchange_n(&started, &expected, 1, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
		return;
	}
	{
		uint32_t sd = 2;        /* kit2 g-hw (K8): absent = read only (2), icesdam=1 writes, icesdam=0 nothing */

		(void)PE_parse_boot_argn("icesdam", &sd, sizeof(sd));
		if (sd != 0 && kernel_thread_start(icesdam_thread, (void *)(uintptr_t)sd, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
	{
		uint32_t pn = 0;        /* GAINS-28 D: icepon=1 the PMIC power-on log (read only); default off */

		(void)PE_parse_boot_argn("icepon", &pn, sizeof(pn));
		if (pn == 1 && kernel_thread_start(icepon_thread, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
	{
		uint32_t ph = 1;        /* S16-K7 / S15-27 step 1: built in on (READ ONLY), icepshold=0 off */

		(void)PE_parse_boot_argn("icepshold", &ph, sizeof(ph));
		if (ph != 0 && kernel_thread_start(icepshold_thread, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
	if (!buttons && !probe) {
		return;
	}
	if (buttons) {
		if (steps > 5) {
			steps = 5;
		}
		PE_parse_boot_argn("icebuttons_debounce", &debounce_looks, sizeof(debounce_looks));
		debounce_looks = debounce_looks < 2 ? 2 : debounce_looks > 8 ? 8 : debounce_looks;
		PE_parse_boot_argn("icebuttons_hold", &hold_ms, sizeof(hold_ms));       /* BUNDLE-687 */
		hold_ms = hold_ms > 2000 ? 2000 : hold_ms;
		if (kernel_thread_start(icebuttons_thread, (void *)(uintptr_t)steps, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	}
	if (probe && kernel_thread_start(iceskin_thread, (void *)(uintptr_t)skin, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
