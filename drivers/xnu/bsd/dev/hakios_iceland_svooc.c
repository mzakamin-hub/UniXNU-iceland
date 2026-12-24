/*
 * S12 IC-02 (14 Dec 2026): READ-ONLY telemetry of the Pad's two SC8547D charge pumps (VBUS / IBUS / VAC / VBAT / VOUT and the
 * device id). Word icesvooc (T10d, 23 Dec: code default 0, icesvooc=1 on; see below): one read 30 s after the start (a line
 * "icesvooc: ...") and the same text on demand, sysctl kern.icesvooc (cached).
 *
 * T10d (23 Dec 2026, survey/iceland-twin-2026-12-23 TWIN-REPORT.md T10 d, OURS-WRONG.md W37): this read never ran on the tablet.
 * Its board test (/arm-io device_type "iceland") never passes, because our device tree says "arm-io" there (0 "svooc" lines in
 * 209 results); the clock driver asks the same question and is saved only by the built-in icecpu=5, so its test is not taken.
 * The test is now psci_smp_hvc != 0 = not the tablet (QEMU's virt), as sound, Bluetooth, keys and camera do, asked inside
 * sv_thread 30 s after the start (psci_smp_init sets it later than this start). As it never ran on this tablet, the word's code
 * default is 0 until one RAM start with icesvooc=1 has shown its line. The ADC block's 0x19 is VOUT and 0x1b VBAT (our Linux
 * vooc_logic.h:394-395 vl_adc_decode); they were swapped. Id 0x49 is named SC8547D as our Linux does (TWIN-REPORT T10 d); any
 * other id is said as a number. Nothing of the twin's source is taken (methods only, BSD-2-Clause-Patent there).
 *
 * NOTHING is ever written to a pump: no register write at all (the register pointer is
 * the only byte sent). Not register 0x07 (the charge pump's enable), not the VOOC registers 0x21..0x34, not the ADC control
 * 0x11 either: the chip's ADC is read as the firmware left it, and the line says whether its enable bit is set. PD 9 V and the
 * PPS exclusion are untouched.
 *
 * Buses, from OUR device tree (the owner's kernel kaanapali-oneplus-iceland.dts + kaanapali.dtsi, GPL: facts only):
 *   24-006a  &i2c_hub_0 (i2c@980000, I2C hub 0 SE0), the primary pump + the VOOC PHY, address 0x6a, 400 kHz in the DT;
 *            hub_i2c0_data_clk: SDA gpio66, SCL gpio67, function i2chub0_se0, bias-pull-up, 2 mA; interrupt gpio0
 *   12-006a  &i2c12 (i2c@890000, QUP2 SE4), the secondary pump, address 0x6a; qup_i2c12_data_clk: SDA gpio208, SCL gpio209,
 *            function qup2_se4, bias-pull-up, 2 mA; interrupt gpio3
 *   Neither bus is in gpio-reserved-ranges (36-43, 74, 119, 120, 144-147). Both nodes are "disabled" in the DT: no driver binds.
 * Not taken from the peer: its serial-engine registers and its GCC clock votes (0x52008 / 0x52010; the shared-clock risk is
 * exactly what the IC list names). The bus is driven the way our backlight and amplifier drivers drive theirs: the two pins as
 * GPIOs, I2C by hand at ~100 kHz (the same quarter-period and open-drain method as bsd/dev/hakios_iceland_backlight.c), the
 * pins put back as found when a read ends.
 *
 * Registers (UniXNU-iceland package/power/IcelandSuperVooc.cpp at 4600ec2, BSD-2-Clause-Patent, read by object; the values
 * are the chip's, not another board's): ID 0x36 (0x49 SC8547D, our Linux's name); ADC control 0x11 (bit 7 = ADC enable);
 * ADC block 0x13..0x1c, 10 bytes = IBUS, VBUS, VAC, VOUT (0x19), VBAT (0x1b) as 12 bits (low nibble of the first byte of each
 * pair, then the second byte): IBUS x1.875 mA, VBUS x3.75 mV, VAC x5 mV, VBAT x1.25 mV, VOUT x1.25 mV. The peer freezes the latch
 * (0x11 bit 5, a write) before the block read; here there is no write, so a value may be one count off when the ADC
 * updates inside the read.
 *
 * What to expect (usb-5, CONFIRM-2): the pump's ADC is off outside a fast-charging session (the owner's Linux driver and the
 * maker's set 0x11 to 0 at its start and end), and this read never switches it on (that would be a write). So the expected good
 * answer per bus is "id 0x49 (SC8547D), adc off, values not valid (ctrl 0)": the numbers are then not printed. Only with the ADC
 * on are the values printed; then they may be checked against the battery manager's vbus_mv / battery mV (within 5 %).
 *
 * Safety guards (coordinator, 14 Dec): the pins may belong to someone else (firmware, a serial engine ABL left muxed), and even a
 * read sends a register-pointer write phase first. So, per bus, before anything is changed: the TLMM function select of both
 * pins is read; a pin that is not on the plain-GPIO function (0), or a line held low, means the bus is owned: skipped, line
 * "svooc: bus N owned (func f / line low), skipped". Then both lines must idle high for 1 ms. An arbitration loss (a 1 we
 * drove reads 0) or a NACK on the address byte ends the read at once (no STOP on a lost arbitration; the pins go back as
 * found). No retry at all. ONE read per boot, at 30 s; kern.icesvooc returns the cached text and never touches the bus.
 * DT evidence for 24-006a = i2c_hub_0: the owner's device-facts list (docs/device-facts/lineage-20260928/i2c-devices.txt)
 * names 24-006a as .../qcom,qupv3_i2c_geni_se@9c0000/i2c@980000/oplus,sc8547d@6A, and our kaanapali.dtsi:1141 has
 * i2c_hub_0: i2c@980000; 12-006a is .../qcom,qupv3_2_geni_se@8c0000/i2c@890000, kaanapali.dtsi i2c12: i2c@890000.
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/device_tree.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#define say(...) printf("icesvooc: " __VA_ARGS__)

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

void hakios_iceland_svooc_start(void);
extern void thread_terminate_self(void);         /* osfmk/kern/thread.h (MACH_KERNEL_PRIVATE) */

#define SV_TLMM_PHYS            0x0f100000UL
#define SV_TLMM_SIZE            0xe0000UL               /* up to gpio223: ours go to gpio209 */
#define SV_CTL(n)               (sv_tlmm + 0x1000UL * (n))
#define SV_IO(n)                (sv_tlmm + 0x1000UL * (n) + 4)
#define SV_CTL_OE               (1u << 9)
#define SV_CTL_EGPIO_PRESENT    (1u << 11)
#define SV_CTL_EGPIO_ENABLE     (1u << 12)
#define SV_PULL_UP              3

#define SC_ADDR                 0x6a
#define SC_REG_ADC_CTRL         0x11
#define SC_REG_ADC              0x13
#define SC_REG_ID               0x36

static const struct sv_bus {
	const char *name;
	unsigned n, sda, scl;
} sv_buses[2] = { { "24-006a primary (i2c_hub_0)", 24, 66, 67 }, { "12-006a secondary (i2c12)", 12, 208, 209 } };
static bool sv_lost;                    /* an arbitration loss in this read */
static char sv_cache[640] = "not read yet (one read, 30 s after the start)";

static vm_offset_t sv_tlmm;
static uint64_t sv_quarter;
static uint32_t sv_on;                  /* icesvooc: code default 0 (T10d) */
extern uint32_t psci_smp_hvc;           /* osfmk/arm64/psci_smp.c: 1 = QEMU's virt, not the Pad */

static LCK_GRP_DECLARE(sv_lck_grp, "icesvooc");
static LCK_MTX_DECLARE(sv_lock, &sv_lck_grp);

static inline uint32_t
sv_rd(vm_offset_t a)
{
	return *(volatile uint32_t *)a;
}

static inline void
sv_wr(vm_offset_t a, uint32_t v)
{
	*(volatile uint32_t *)a = v;
}

static inline void
sv_quarter_wait(void)
{
	uint64_t until = mach_absolute_time() + sv_quarter;

	while (mach_absolute_time() < until) {
	}
}

/* open drain: low = output enabled at 0, high = released (input, pulled up) */
static inline void
sv_line(unsigned pin, bool high)
{
	uint32_t v = sv_rd(SV_CTL(pin));

	sv_wr(SV_CTL(pin), high ? v & ~SV_CTL_OE : v | SV_CTL_OE);
	(void)sv_rd(SV_CTL(pin));
}

static inline bool
sv_level(unsigned pin)
{
	return sv_rd(SV_IO(pin)) & 1;
}

static bool
sv_scl_high(const struct sv_bus *b)
{
	uint64_t limit, start = mach_absolute_time();

	sv_line(b->scl, true);
	nanoseconds_to_absolutetime(2 * NSEC_PER_MSEC, &limit);
	while (!sv_level(b->scl)) {             /* the slave may stretch the clock */
		if (mach_absolute_time() - start > limit) {
			return false;
		}
	}
	sv_quarter_wait();
	return true;
}

static void
sv_start(const struct sv_bus *b)
{
	sv_line(b->sda, true);
	sv_scl_high(b);
	sv_line(b->sda, false);
	sv_quarter_wait();
	sv_line(b->scl, false);
	sv_quarter_wait();
}

static void
sv_stop(const struct sv_bus *b)
{
	sv_line(b->sda, false);
	sv_quarter_wait();
	sv_scl_high(b);
	sv_line(b->sda, true);
	sv_quarter_wait();
}

static bool
sv_out(const struct sv_bus *b, uint8_t byte)
{
	bool ack;

	for (int bit = 7; bit >= 0; bit--) {
		sv_line(b->sda, (byte >> bit) & 1);
		sv_quarter_wait();
		if (!sv_scl_high(b)) {
			return false;
		}
		if (((byte >> bit) & 1) && !sv_level(b->sda)) {      /* a 1 we released reads 0: another master drives the bus */
			sv_lost = true;
			return false;
		}
		sv_line(b->scl, false);
		sv_quarter_wait();
	}
	sv_line(b->sda, true);
	sv_quarter_wait();
	if (!sv_scl_high(b)) {
		return false;
	}
	ack = !sv_level(b->sda);
	sv_line(b->scl, false);
	sv_quarter_wait();
	return ack;
}

static uint8_t
sv_in(const struct sv_bus *b, bool ack)
{
	uint8_t byte = 0;

	sv_line(b->sda, true);
	for (int bit = 7; bit >= 0; bit--) {
		sv_quarter_wait();
		sv_scl_high(b);
		byte = (uint8_t)(byte << 1 | sv_level(b->sda));
		sv_line(b->scl, false);
		sv_quarter_wait();
	}
	sv_line(b->sda, !ack);
	sv_quarter_wait();
	sv_scl_high(b);
	sv_line(b->scl, false);
	sv_quarter_wait();
	sv_line(b->sda, true);
	return byte;
}

/*
 * N bytes from REG: the only byte ever sent to the chip is the register pointer (device address + write, the register
 * number), then a repeated start and the read. false: no acknowledge.
 */
static bool
sv_read(const struct sv_bus *b, uint8_t reg, uint8_t *out, unsigned n)
{
	bool ok;

	sv_start(b);
	ok = sv_out(b, SC_ADDR << 1) && sv_out(b, reg);
	if (ok) {
		sv_start(b);
		ok = sv_out(b, SC_ADDR << 1 | 1);
		for (unsigned i = 0; ok && i < n; i++) {
			out[i] = sv_in(b, i + 1 < n);
		}
	}
	if (sv_lost) {
		sv_line(b->sda, true);          /* arbitration lost: let go of both lines, no STOP */
		sv_line(b->scl, true);
	} else {
		sv_stop(b);
	}
	return ok;
}

static int
sv_snapshot(char *buf, size_t size)
{
	size_t at = 0;

	if (!sv_on) {
		return snprintf(buf, size, "icesvooc=0: off");
	}
	if (sv_tlmm == 0) {
		sv_tlmm = ml_io_map(SV_TLMM_PHYS, SV_TLMM_SIZE);
	}
	if (sv_tlmm == 0) {
		return snprintf(buf, size, "TLMM not mapped");
	}
	lck_mtx_lock(&sv_lock);
	for (unsigned i = 0; i < 2; i++) {
		const struct sv_bus *b = &sv_buses[i];
		uint32_t found[2], ctl[2];
		unsigned pins[2] = { b->sda, b->scl };
		uint8_t id = 0, adc_ctrl = 0, raw[10] = { 0 };
		bool ok, owned = false, busy = false;
		unsigned func = 0, low = 0;

		/*
		 * 1. nothing is changed yet: the function select, the output enable and the level of both pins. usb-4 (CONFIRM-2): a pin
		 * whose output is switched on (control bit 9) is driven by somebody, and one whose eGPIO is present but not enabled
		 * belongs to the low-power side: owned too, the bus is skipped (no output value or control word is touched then).
		 */
		for (unsigned k = 0; k < 2; k++) {
			const uint32_t c = sv_rd(SV_CTL(pins[k]));

			ctl[k] = c;
			if (((c >> 2) & 0xf) > func) {
				func = (c >> 2) & 0xf;
			}
			if (!sv_level(pins[k])) {
				low = 1;
			}
			if ((c & SV_CTL_OE) || (c & (SV_CTL_EGPIO_PRESENT | SV_CTL_EGPIO_ENABLE)) == SV_CTL_EGPIO_PRESENT) {
				low = 1;                /* driven by somebody, or the low-power side's: not ours */
			}
		}
		owned = func != 0 || low != 0;
		if (owned) {
			printf("svooc: bus %u owned (func %u / line low or driven %u; ctl %u=%#x %u=%#x), skipped\n", b->n, func, low,
			    pins[0], ctl[0], pins[1], ctl[1]);
			at += (size_t)snprintf(buf + at, size - at, "%sbus %u owned (func %u / line low or driven %u; ctl %u=%#x %u=%#x), "
			    "skipped", i ? "; " : "", b->n, func, low, pins[0], ctl[0], pins[1], ctl[1]);
			continue;
		}
		sv_lost = false;
		for (unsigned k = 0; k < 2; k++) {
			uint32_t v;

			found[k] = sv_rd(SV_CTL(pins[k]));
			sv_wr(SV_IO(pins[k]), 0);               /* the output value stays 0: only OE moves */
			v = (found[k] & ~0x3ffu) | SV_PULL_UP;    /* function gpio, input (released), pull-up, 2 mA */
			if (v & SV_CTL_EGPIO_PRESENT) {
				v |= SV_CTL_EGPIO_ENABLE;
			}
			sv_wr(SV_CTL(pins[k]), v);
		}
		/* 2. both lines idle high for 1 ms before the first START (sampled every 50 us) */
		for (unsigned t = 0; t < 20 && !busy; t++) {
			busy = !sv_level(pins[0]) || !sv_level(pins[1]);
			uint64_t until = mach_absolute_time() + sv_quarter * 20;

			while (mach_absolute_time() < until) {
			}
		}
		if (busy) {
			for (unsigned k = 0; k < 2; k++) {
				sv_wr(SV_CTL(pins[k]), found[k]);
			}
			printf("svooc: bus %u not idle for 1 ms, skipped\n", b->n);
			at += (size_t)snprintf(buf + at, size - at, "%sbus %u not idle for 1 ms, skipped", i ? "; " : "", b->n);
			continue;
		}
		ok = sv_read(b, SC_REG_ID, &id, 1);                 /* one attempt: no retry */
		if (ok) {
			ok = sv_read(b, SC_REG_ADC_CTRL, &adc_ctrl, 1) && sv_read(b, SC_REG_ADC, raw, sizeof(raw));
		}
		for (unsigned k = 0; k < 2; k++) {              /* the pins back to the serial engines as found */
			sv_wr(SV_CTL(pins[k]), found[k]);
		}
		if (!ok) {
			at += (size_t)snprintf(buf + at, size - at, "%s%s (ctl %u=%#x %u=%#x): %s at 0x%x, read ended (pump unpowered or "
			    "absent)", i ? "; " : "", b->name, pins[0], ctl[0], pins[1], ctl[1], sv_lost ? "arbitration lost" : "no acknowledge",
			    SC_ADDR);
			continue;
		}
		const uint32_t ibus = ((uint32_t)(raw[0] & 0x0f) << 8) | raw[1];
		const uint32_t vbus = ((uint32_t)(raw[2] & 0x0f) << 8) | raw[3];
		const uint32_t vac = ((uint32_t)(raw[4] & 0x0f) << 8) | raw[5];
		const uint32_t vout = ((uint32_t)(raw[6] & 0x0f) << 8) | raw[7];     /* 0x19 (T10d: was taken for VBAT) */
		const uint32_t vbat = ((uint32_t)(raw[8] & 0x0f) << 8) | raw[9];     /* 0x1b */

		if (!(adc_ctrl & 0x80)) {
			/* usb-5: the expected good answer outside a fast charge; the ADC block holds nothing valid then */
			at += (size_t)snprintf(buf + at, size - at, "%s%s (ctl %u=%#x %u=%#x): id %#x (%s), adc off, values not valid (ctrl "
			    "%#x; expected outside a fast charge)", i ? "; " : "", b->name, pins[0], ctl[0], pins[1], ctl[1], id,
			    id == 0x49 ? "SC8547D" : "not the id our Linux knows", adc_ctrl);
			if (at >= size) {
				at = size - 1;
				break;
			}
			continue;
		}
		at += (size_t)snprintf(buf + at, size - at,
		    "%s%s (ctl %u=%#x %u=%#x): id %#x (%s), adc %s (ctrl %#x): ibus %u mA vbus %u mV vac %u mV vbat %u mV vout %u mV", i ? "; " : "", b->name, pins[0], ctl[0], pins[1], ctl[1], id,
		    id == 0x49 ? "SC8547D" : "not the id our Linux knows", "on",
		    adc_ctrl, ibus * 1875 / 1000, vbus * 375 / 100, vac * 5, vbat * 125 / 100, vout * 125 / 100);
		if (at >= size) {
			at = size - 1;
			break;
		}
	}
	lck_mtx_unlock(&sv_lock);
	return (int)at;
}

static int
sysctl_icesvooc SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	/* the cached text of the one read at 30 s: this never touches the bus */
	return SYSCTL_OUT(req, sv_cache, strlen(sv_cache) + 1);
}
SYSCTL_PROC(_kern, OID_AUTO, icesvooc, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, 0, 0, sysctl_icesvooc, "A",
    "SC8547D charge pump telemetry (read only, cached)");

static void
sv_thread(__unused void *arg, __unused wait_result_t w)
{
	char buf[640];

	delay_for_interval(30 * 1000, NSEC_PER_MSEC);
	if (psci_smp_hvc != 0) {                /* T10d: QEMU's virt (asked here: set by psci_smp_init after this start) */
		strlcpy(sv_cache, "not the tablet (psci_smp_hvc): no read", sizeof(sv_cache));
		say("%s\n", sv_cache);
		thread_terminate_self();
	}
	(void)sv_snapshot(buf, sizeof(buf));
	strlcpy(sv_cache, buf, sizeof(sv_cache));
	say("%s\n", buf);
	thread_terminate_self();
}

void
hakios_iceland_svooc_start(void)
{
	static bool started;
	thread_t th;

	if (started) {
		return;
	}
	started = true;
	/* T10d: no board test here (the /arm-io one never passed on the tablet); sv_thread asks psci_smp_hvc 30 s after the start */
	(void)PE_parse_boot_argn("icesvooc", &sv_on, sizeof(sv_on));
	nanoseconds_to_absolutetime(2500, &sv_quarter);         /* 2.5 us: 100 kHz */
	if (sv_quarter == 0) {
		sv_quarter = 1;
	}
	if (!sv_on) {
		strlcpy(sv_cache, "icesvooc=0: off", sizeof(sv_cache));
		say("icesvooc=0: off (icesvooc=1: one read-only read of the two charge pumps 30 s after the start)\n");
		return;
	}
	say("icesvooc=1: read only, no register is written; one read 30 s after the start, kern.icesvooc returns it (cached) "
	    "(icesvooc=0 off)\n");
	if (kernel_thread_start(sv_thread, NULL, &th) == KERN_SUCCESS) {
		thread_deallocate(th);
	}
}
