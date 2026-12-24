/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") backlight: two Kinetic KTZ8869 (master + slave, I2C address 0x11
 * on two buses), the brightness only. Only with boot-arg icebl=N; without it nothing here touches the hardware.
 *
 * Every value is the Pad's own (q90t tree):
 *   kaanapali-oneplus-iceland.dts  &i2c14 { backlight@11 "kinetic,ktz8869a" (master), enable-gpios <&tlmm 1> },
 *                                  &i2c15 { backlight@11 "kinetic,ktz8869b" (slave) }
 *   kaanapali.dtsi                 i2c14 = QUP3 SE1 (0x1984000), qup_i2c14_data_clk: SDA gpio8, SCL gpio9;
 *                                  i2c15 = QUP3 SE2 (0x1988000), qup_i2c15_data_clk: SDA gpio12, SCL gpio13; 2 mA,
 *                                  bias-pull-up; none in gpio-reserved-ranges
 *   drivers/video/backlight/ktz8869_iceland.c  BL_BRT_LSB 0x04 = level & 0xf, BL_BRT_MSB 0x05 = level >> 4 (12-bit,
 *                                  0..4095; stock's manual range ends at 3542, above is its sunlight boost;
 *                                  default 1417), BACKLIGHT_ENABLE 0x01 = 1 on / 0 off, written to both ICs; DEVICE_ID
 *                                  0x00. Everything else (the LCD bias, the strings, the boost) ABL has configured and
 *                                  this driver never writes: the master's bias registers feed the panel.
 *
 * The bus: the four pins as GPIOs, I2C driven by hand (open drain: a line is pulled low by enabling the output at 0,
 * released by disabling it; the internal pull-up as the DT has, plus the board's), ~100 kHz, clock stretching honoured.
 * The QUP serial engines and their clocks are not touched. The enable line (gpio1) is left as ABL drives it.
 *
 *   icebl=1         read only: each IC's DEVICE_ID, BACKLIGHT_ENABLE and brightness registers
 *   icebl=2         ... and from then on the brightness can be set: sysctl kern.icebl_level (0..icebl_max), 0 = the
 *                   backlight off (BACKLIGHT_ENABLE 0; the panel keeps running), and the kernel function
 *                   hakios_iceland_backlight_set() for a display driver; nothing is written until somebody sets it
 *   icebl=3         ... and a test at the start: 1417 (stock's default), 400, 3000, 0 (off 1 s), back to what was found,
 *                   2 s each, with a read-back after every write
 *   icebl_max=N     the highest level accepted (default 3542, stock's manual range; at most 4095)
 *   icebl_auto=1    ... and the level follows the ambient light (w4-auto, below; needs icebl=2 or 3)
 *   icebl_auto_test=1  (with icebl_dry=1) a made-up light through the same entry, one PASS / FAIL line (w4-auto)
 *
 * w3-keys (macOS): the brightness as a control.
 *   hakios_iceland_backlight_step(n)   n steps up (n > 0) or down a ladder of 13 levels, 200 .. 3542, each 1.27 times the
 *                   one before (an even step for the eye); never off, never above icebl_max. For the HID keyboard's
 *                   brightness keys (iokit/Native/IcelandHid/IcelandHidProbe.cpp, icebl_keys=1), UniXNU-piano's method
 *                   (docs/drivers/backlight.md §5 at 613a209: the keys step the backlight in the kernel).
 *   hakios_iceland_backlight_power()   (below, the display's off / on) is also the power key's light off and on again on
 *                   macOS (IcelandHidProbe.cpp, icehid_power=4).
 *   hakios_iceland_backlight_restore() the level and on/off state found at the start, written back if anything here
 *                   changed them: the run's end (osfmk/arm64/loader_return.c).
 *   icebl_dry=1     no hardware (QEMU): no pin is mapped or moved, the ICs are a model that holds what is written to it
 *                   (found: on, 1417); everything above runs against it. With it the real ICs are never read or written.
 *
 * w4-auto (boot-arg icebl_auto=1, or kern.icebl_auto=1 at run time): the level follows the ambient light.
 *   The light: the sensor hub's STK36C01 through the sensors client (hakios_iceland_sensors.c, icesns=1), which hands
 *   every sample to hakios_iceland_backlight_lux(mlux, accuracy) on the DSP's pump thread. That side only drops the
 *   sample into a ring of 5 and returns: no I2C, no icebl_lock (it is held across the bit-banged writes -- whole
 *   milliseconds), nothing that sleeps, and a lock of its own (icebl_auto_lock) that is only ever held for a handful of
 *   stores. Samples with accuracy < 2 or a negative value are dropped.
 *   The work: one thread call every 250 ms (auto_tick, the fade's pattern). Per tick, if a sample came: the median of
 *   the ring, filtered += (median - filtered) / 8 (the first sample sets it), the curve below (milli-lux to permille),
 *   the user's offset, the ladder's own rungs (geometric, 200 at 4 % to icebl_max at 100 %), a hysteresis of 3 %
 *   (30 permille) on the target, then one ramp step: at most 4 % of the level it is at, 4 counts at least -- so a
 *   doubling takes 4.3 s and the whole 200 .. 3542 swing about 18 s.
 *   Nothing is written while the light is off: hakios_iceland_backlight_power(0) leaves level_now 0 and the level in
 *   level_kept, and the tick skips its write at 0 and picks up from level_kept when the light comes back.
 *   The manual controls while it is on: hakios_iceland_backlight_step() moves a user offset of one ladder rung a press
 *   (80 permille, -480 .. +480) instead of the level; a write to kern.icebl_level turns auto off first; the run's end
 *   (hakios_iceland_backlight_restore) turns it off and stops the thread call before it puts anything back.
 *   Lines "icebl: auto ...": on / off at each switch, and the target's moves, at most one every 5 s.
 *   kern.icebl_auto (0 / 1, read and write), kern.icebl_auto_lux (the filtered light, milli-lux, 0: no sample yet),
 *   kern.icebl_auto_target (the level the curve asks for now, 0: not evaluated yet).
 *   icebl_auto_test=1 (with icebl_dry=1 only: on the Pad it would move the real light) runs the whole thing from a
 *   made-up light: 6.5 lux for 8 s, 1234.5 lux for 12 s, 6.5 lux again for 12 s, then one sample of accuracy 0; the
 *   level once a second, and one "icebl: auto test PASS|FAIL: ..." line with the numbers it checked.
 * Lines go to the kernel log, prefixed "icebl:".
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <kern/thread_call.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/sysctl.h>
#include <sys/systm.h>

#define say(...) printf("icebl: " __VA_ARGS__)

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);

void hakios_iceland_backlight_init(void);
int hakios_iceland_backlight_set(uint32_t level);
void hakios_iceland_backlight_lux(int mlux, int accuracy);     /* w4-auto: from the DSP's pump thread */

static vm_offset_t tlmm;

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

#define TLMM_PHYS               0x0f100000UL
#define TLMM_SIZE               0x10000UL               /* gpio0..15 */
#define PIN_CTL(n)              (tlmm + 0x1000UL * (n))
#define PIN_IO(n)               (tlmm + 0x1000UL * (n) + 4)
#define CTL_OE                  (1u << 9)
#define CTL_EGPIO_PRESENT       (1u << 11)
#define CTL_EGPIO_ENABLE        (1u << 12)
#define PULL_UP                 3

#define KTZ_ADDR                0x11
#define REG_DEVICE_ID           0x00
#define REG_BL_ENABLE           0x01
#define REG_BRT_LSB             0x04
#define REG_BRT_MSB             0x05

static const struct i2c_bus {
	const char *name;
	unsigned sda, scl;
} buses[2] = { { "master (i2c14)", 8, 9 }, { "slave (i2c15)", 12, 13 } };

static uint32_t found_ctl[2][2];
static uint64_t quarter_ticks;          /* a quarter of a 100 kHz period, in timebase ticks */
static uint32_t level_max = 3542, level_now, found_level;
static uint32_t level_shown;            /* what the ICs were told last: level_now, or 0 while the panel is kept dark (set_locked) */
static bool ready, found_on;
static bool dry;                        /* icebl_dry=1: a model instead of the ICs */
static uint32_t writes, write_errors;   /* level writes since ready (each is both ICs) */
static bool retell;                     /* the next level is written whatever it is: an IC did not answer the last one, or the system slept */

static LCK_GRP_DECLARE(icebl_lck_grp, "icebl");
static LCK_MTX_DECLARE(icebl_lock, &icebl_lck_grp);
/* w4-auto: the pump thread's ring (a handful of stores, never held across an I2C write; see the state's comment) */
static LCK_MTX_DECLARE(icebl_auto_lock, &icebl_lck_grp);

static inline void
quarter(void)
{
	uint64_t until = mach_absolute_time() + quarter_ticks;

	while (mach_absolute_time() < until) {
	}
}

/* open drain: low = output enabled at 0, high = released (input, pulled up) */
static inline void
line(unsigned pin, bool high)
{
	uint32_t v = rd(PIN_CTL(pin));

	wr(PIN_CTL(pin), high ? v & ~CTL_OE : v | CTL_OE);
	(void)rd(PIN_CTL(pin));
}

static inline bool
level(unsigned pin)
{
	return rd(PIN_IO(pin)) & 1;
}

static bool
scl_high(const struct i2c_bus *b)
{
	uint64_t limit, start = mach_absolute_time();

	line(b->scl, true);
	nanoseconds_to_absolutetime(2 * NSEC_PER_MSEC, &limit);
	while (!level(b->scl)) {                /* the slave may stretch the clock */
		if (mach_absolute_time() - start > limit) {
			return false;
		}
	}
	quarter();
	return true;
}

static void
pins_setup(const struct i2c_bus *b, unsigned i)
{
	unsigned pins[2] = { b->sda, b->scl };

	for (unsigned k = 0; k < 2; k++) {
		uint32_t v;

		found_ctl[i][k] = rd(PIN_CTL(pins[k]));
		wr(PIN_IO(pins[k]), 0);                         /* the output value stays 0: only OE moves */
		v = (found_ctl[i][k] & ~0x3ffu) | PULL_UP | (0u << 2) | ((2 / 2 - 1) << 6);
		if (v & CTL_EGPIO_PRESENT) {
			v |= CTL_EGPIO_ENABLE;
		}
		wr(PIN_CTL(pins[k]), v);                        /* function gpio, input (released), pull-up, 2 mA */
	}
}

static void
i2c_start(const struct i2c_bus *b)
{
	line(b->sda, true);
	scl_high(b);
	line(b->sda, false);
	quarter();
	line(b->scl, false);
	quarter();
}

static void
i2c_stop(const struct i2c_bus *b)
{
	line(b->sda, false);
	quarter();
	scl_high(b);
	line(b->sda, true);
	quarter();
}

/* a byte out; true if the slave acknowledged it */
static bool
i2c_out(const struct i2c_bus *b, uint8_t byte)
{
	bool ack;

	for (int bit = 7; bit >= 0; bit--) {
		line(b->sda, (byte >> bit) & 1);
		quarter();
		if (!scl_high(b)) {
			return false;
		}
		line(b->scl, false);
		quarter();
	}
	line(b->sda, true);
	quarter();
	if (!scl_high(b)) {
		return false;
	}
	ack = !level(b->sda);
	line(b->scl, false);
	quarter();
	return ack;
}

static uint8_t
i2c_in(const struct i2c_bus *b, bool ack)
{
	uint8_t byte = 0;

	line(b->sda, true);
	for (int bit = 7; bit >= 0; bit--) {
		quarter();
		scl_high(b);
		byte = (uint8_t)(byte << 1 | level(b->sda));
		line(b->scl, false);
		quarter();
	}
	line(b->sda, !ack);
	quarter();
	scl_high(b);
	line(b->scl, false);
	quarter();
	line(b->sda, true);
	return byte;
}

static bool
reg_write(const struct i2c_bus *b, uint8_t reg, uint8_t val)
{
	bool ok;

	i2c_start(b);
	ok = i2c_out(b, KTZ_ADDR << 1) && i2c_out(b, reg) && i2c_out(b, val);
	i2c_stop(b);
	return ok;
}

static bool
reg_read(const struct i2c_bus *b, uint8_t reg, uint8_t *val)
{
	bool ok;

	i2c_start(b);
	ok = i2c_out(b, KTZ_ADDR << 1) && i2c_out(b, reg);
	if (ok) {
		i2c_start(b);                   /* repeated start */
		ok = i2c_out(b, KTZ_ADDR << 1 | 1);
		if (ok) {
			*val = i2c_in(b, false);
		}
	}
	i2c_stop(b);
	return ok;
}

static bool
ic_state(unsigned i, uint8_t *id, uint8_t *en, uint32_t *lvl)
{
	uint8_t lsb = 0, msb = 0;
	bool ok = reg_read(&buses[i], REG_DEVICE_ID, id) && reg_read(&buses[i], REG_BL_ENABLE, en) &&
	    reg_read(&buses[i], REG_BRT_LSB, &lsb) && reg_read(&buses[i], REG_BRT_MSB, &msb);

	*lvl = (uint32_t)msb << 4 | (lsb & 0xf);
	return ok;
}

/*
 * kit1-sleep (platform-sleep=1): while the system sleeps and until the display shows frames again after the wake, the
 * panel is dark whatever level is asked for; the level asked for is kept (level_now) and comes back with the light. As
 * sheng's backlight (research/refs/unixnu-sheng-2026-11-23-tip package/AppleARMBacklight.cpp:72-80, 299-303 setLevel;
 * LidClamshell.h:33-40 lid_backlight_level / lid_backlight_dark). Set by iokit/Native/IcelandSleep/IcelandSleep.cpp.
 */
static bool sleep_dark;

/*
 * P123-107d (22 Dec 2026): the dark of the idle timer (kit2 g-hw (U1), below) keeps a level in the same way. macOS sets a new level by itself, at
 * every change of the power source for one; shown at once it lit the dark panel, and the timer left it lit until somebody touched the tablet. It
 * is kept now and comes back with the light: with a touch or a key, or when the light is ordered on (hakios_iceland_backlight_power(1)).
 */
static volatile uint32_t idle_dark;     /* 1: the idle timer put the light out */
static volatile uint64_t idle_last;     /* the last use: the timer's minutes count from here */
static volatile bool level_lit;         /* a level alone lit the dark panel (the power key's dark): nobody used it, so pictures do not keep it lit */

/* the light is wanted: the timer's dark is over and its minutes start anew (the time first: idle_tick looks at it again after its idle_dark = 1) */
static void
idle_lit(void)
{
	level_lit = false;
	idle_last = mach_absolute_time();
	__atomic_store_n(&idle_dark, 0, __ATOMIC_RELEASE);
}

/* with icebl_lock held; level 0 = off */
static int
set_locked(uint32_t lvl)
{
	bool ok = true;
	uint32_t shown;

	if (lvl > level_max) {
		lvl = level_max;
	}
	shown = (sleep_dark || idle_dark) ? 0 : lvl;
	/*
	 * P123-W40: the ICs show this level already: nothing is written, it is only remembered. The six writes, driven by hand, keep a processor for
	 * about 2 ms; macOS repeats a level, and in the dark every level is a 0 once more. Never the first write: the two ICs may have been found
	 * at different levels.
	 */
	if (writes != 0 && shown == level_shown && !retell) {
		level_now = lvl;
		return 0;
	}
	writes++;
	retell = false;
	/*
	 * S16-K1 C2-M11 / OB S13-034, boot-arg icebl_vbl (code default 1, =0 off: as before): one frame is corrupted at each brightness
	 * step; the two ICs are written one after the other (LSB, MSB, enable each, whole milliseconds of bit-banged I2C), so the write
	 * lands anywhere in the scan and the panel's two halves are at different levels for a while. The write now starts just after
	 * the panel's next vsync edge (hakios_iceland_dpu_vbl_in_us: from the VSYNC interrupt's last edge, 0 = not known: written at
	 * once as before) and a step is not split by a wait in between. Only a change of the shown level waits (never the first
	 * write, a dry run, or the sleep path), at most one refresh. Method: ours (the vblank-synchronised write; UniXNU-sheng /
	 * UniXNU-caihong write the level from the display's own timing); values from our panel's measured period.
	 */
	{
		static int vbl = -1;
		if (vbl < 0) {
			uint32_t v = 1;
			(void)PE_parse_boot_argn("icebl_vbl", &v, sizeof(v));
			vbl = v != 0;
		}
		extern uint32_t hakios_iceland_dpu_vbl_in_us(void);
		if (vbl == 1 && !dry && writes > 1 && shown != level_shown && !sleep_dark) {
			const uint32_t us = hakios_iceland_dpu_vbl_in_us();

			if (us != 0 && us <= 9000) {
				delay_for_interval(us, NSEC_PER_USEC);
				static uint32_t waits;
				if (++waits <= 2) {
					printf("icebl: icebl_vbl=1: the level write waited %u us for the vblank (%u so far)\n", us, waits);
				}
			}
		}
	}
	for (unsigned i = 0; i < 2 && !dry; i++) {
		ok &= reg_write(&buses[i], REG_BRT_LSB, shown & 0xf);
		ok &= reg_write(&buses[i], REG_BRT_MSB, (shown >> 4) & 0xff);
		ok &= reg_write(&buses[i], REG_BL_ENABLE, shown ? 0x01 : 0x00);
		/*
		 * CHK D6, boot-arg icebl_verify=1 (default 0: no read-back, as before): each IC's level read back in the KTZ8869's
		 * 12-bit layout (LSB 0x04 bits 3:0, MSB 0x05 bits 11:4: linux a2e1ea44d3c3 drivers/video/backlight/ktz8869_iceland.c,
		 * facts; not caihong's 11-bit KTZ8866); a mismatch is written once more and counted, the first 8 said.
		 * UniXNU-caihong 9977d5de package/PadBacklight.cpp:353-354 reads its level back the same way (BSD-2-Clause-Patent).
		 */
		static int verify = -1;
		static uint32_t mismatches;
		if (verify < 0) {
			extern int hakios_chk_word(const char *name, unsigned int bit);   /* pexpert/arm/pe_builtin_args.c */
			verify = hakios_chk_word("icebl_verify", 0x80);
		}
		if (verify == 1) {
			uint8_t lsb = 0, msb = 0;
			const bool read = reg_read(&buses[i], REG_BRT_LSB, &lsb) && reg_read(&buses[i], REG_BRT_MSB, &msb);
			const uint32_t back = (uint32_t)msb << 4 | (lsb & 0xf);
			if (!read || back != shown) {
				mismatches++;
				ok &= reg_write(&buses[i], REG_BRT_LSB, shown & 0xf);
				ok &= reg_write(&buses[i], REG_BRT_MSB, (shown >> 4) & 0xff);
				if (mismatches <= 8) {
					printf("icebl: icebl_verify=1: %s reads %u (%s) after %u: written again (%u so far)\n", buses[i].name,
					    back, read ? "read" : "NOT read", shown, mismatches);
				}
			} else if (writes == 1) {
				printf("icebl: icebl_verify=1: %s reads back %u\n", buses[i].name, back);
			}
		}
	}
	level_now = lvl;
	level_shown = shown;
	if (!ok) {
		write_errors++;
		retell = true;
	}
	return ok ? 0 : EIO;
}

/*
 * w3-keys: the brightness keys' ladder. 200 * 1.2706^k, k = 0..12 (200 is 5 % of the 12-bit range; 3542 is the end of
 * stock's manual range, icebl_max's default). All inside what hw-1 set and read back on the tablet (400 .. 3000) or
 * stock's own range (1 .. 3542).
 */
static const uint16_t ladder[] = { 200, 254, 323, 410, 521, 662, 841, 1069, 1358, 1726, 2193, 2786, 3542 };
#define LADDER_N        (sizeof(ladder) / sizeof(ladder[0]))

/*
 * w4-auto: the automatic brightness's state, its curve, and the arithmetic the tick and the self-test share (the
 * feature itself is below, after hakios_iceland_backlight_power(); here only what hakios_iceland_backlight_step()
 * looks at).
 *
 * The ring (mlux, n, next, fresh) is icebl_auto_lock's: the pump thread's side, written with a try lock and never
 * holding it for more than a few stores. Everything else is icebl_lock's: the tick, the keys, the sysctls. No path
 * holds both and waits for the other (auto_set_locked and the tests are the only places with both, always
 * icebl_lock then icebl_auto_lock; the tick copies the ring out first and takes icebl_lock afterwards).
 */
#define AUTO_TICK_MS    250                     /* the thread call's period */
#define AUTO_SAMPLES    5                       /* the ring: the median of at most this many */
#define AUTO_STEP_PM    80                      /* one brightness-key press: one ladder rung, permille */
#define AUTO_OFFSET_MAX 480                     /* the keys' reach either way, permille (six rungs) */
#define AUTO_PM_MIN     40                      /* the curve's bottom, 4 % of full */
#define AUTO_PM_MAX     1000
#define AUTO_HYST       30                      /* a new target needs more than 3 % from the one now */
#define AUTO_RAMP       25                      /* 1 / 25 of the level a tick: 4 % */
#define AUTO_RAMP_MIN   4                       /* ... and at least this many counts */
#define AUTO_SAID_MS    5000                    /* at most one "the target moved" line this often */
#define AUTO_SETTLE     32                      /* the self-test: at most this many ticks after a phase, for the ramp */

/*
 * Milli-lux to permille of full brightness, piecewise linear between the points. The two ends are UniXNU-piano's
 * SensorsPolicy curve (0 lux 4 %, 10000 lux 100 %; docs/drivers/sensors.md at 613a209); the seven points between are
 * this driver's first guess -- the Pad's panel has not been measured -- so they are the first thing to tune.
 */
static const struct {
	int mlux, permille;
} lux_curve[] = {
	{        0,   40 }, {     5000,   90 }, {    20000,  160 }, {    50000,  240 }, {   100000,  320 },
	{   300000,  470 }, {  1000000,  660 }, {  3000000,  850 }, { 10000000, 1000 },
};
#define LUX_CURVE_N     (sizeof(lux_curve) / sizeof(lux_curve[0]))

static struct {
	int mlux[AUTO_SAMPLES];         /* the ring's samples, milli-lux */
	uint8_t n, next;                /* how many of them are valid, where the next one goes */
	uint8_t fresh, valid, force;    /* a sample came since the last tick; filtered has a value; no hysteresis once */
	int filtered;                   /* the exponential average, milli-lux */
	int offset;                     /* the brightness keys, permille */
	int permille;                   /* the permille behind target */
	int target;                     /* the level the curve asks for now */
	uint32_t evals;                 /* ticks that did the work (the self-test's ramp check) */
	uint32_t errors;                /* writes that failed since auto came on */
	uint64_t said_at;               /* when the last "the target moved" line was said */
} ab;
static volatile bool auto_on;           /* read without the lock on the pump thread: a stale 1 costs one sample */
static bool auto_want, auto_test;       /* boot-args icebl_auto=1, icebl_auto_test=1 (with icebl_dry=1) */
static thread_call_t auto_call;

static void auto_tick(thread_call_param_t p0, thread_call_param_t p1);
static void auto_set(bool on, const char *why);
static void auto_set_locked(bool on, const char *why);

/* the curve, clamped at both ends: milli-lux in, permille out */
static int
lux_permille(int mlux)
{
	unsigned i;

	if (mlux <= lux_curve[0].mlux) {
		return lux_curve[0].permille;
	}
	for (i = 1; i < LUX_CURVE_N; i++) {
		if (mlux < lux_curve[i].mlux) {
			int a = lux_curve[i - 1].permille, b = lux_curve[i].permille;
			int width = lux_curve[i].mlux - lux_curve[i - 1].mlux;

			return a + (b - a) * (mlux - lux_curve[i - 1].mlux) / width;
		}
	}
	return lux_curve[LUX_CURVE_N - 1].permille;
}

/* the curve and the user's offset, 40 .. 1000 permille */
static int
auto_permille(int mlux, int offset)
{
	int pm = lux_permille(mlux) + offset;

	return pm < AUTO_PM_MIN ? AUTO_PM_MIN : pm > AUTO_PM_MAX ? AUTO_PM_MAX : pm;
}

/*
 * Permille to a level on the ladder's own rungs: 12 equal geometric steps, so 40 permille is rung 0 (200) and 1000 is
 * rung 12 (3542); linear between two rungs, in sixteenths of a rung. Never above icebl_max (with icebl_max above the
 * ladder's top the curve still ends there: the top rung is the table's).
 */
static uint32_t
permille_level(int permille)
{
	unsigned u, i, f;
	uint32_t lvl;

	if (permille <= AUTO_PM_MIN) {
		return (uint32_t)ladder[0] > level_max ? level_max : ladder[0];
	}
	if (permille > AUTO_PM_MAX) {
		permille = AUTO_PM_MAX;
	}
	u = (unsigned)(permille - AUTO_PM_MIN) * 12u * 16u / 960u;      /* 0 .. 192: rung * 16 + fraction */
	i = u / 16u;
	f = u % 16u;
	if (i >= LADDER_N - 1) {
		lvl = ladder[LADDER_N - 1];
	} else {
		lvl = ladder[i] + (uint32_t)(ladder[i + 1] - ladder[i]) * f / 16u;
	}
	return lvl > level_max ? level_max : lvl;
}

/* one ramp step from where the level is: 4 % of it a tick, 4 counts at least */
static uint32_t
ramp_from(uint32_t from)
{
	uint32_t step = from / AUTO_RAMP;

	return step < AUTO_RAMP_MIN ? AUTO_RAMP_MIN : step;
}

/* the furthest ticks ramp steps from from could climb (the self-test's bound; a handful of ticks is all it sees) */
static uint32_t
ramp_bound(uint32_t from, uint32_t ticks)
{
	for (uint32_t k = 0; k < ticks && k < 8; k++) {
		from += ramp_from(from);
	}
	return from;
}

int hakios_iceland_backlight_step(int steps);
int hakios_iceland_backlight_restore(void);

/* n steps up or down the ladder from where the light is (off: from the level kept); the level set, or -errno */
int
hakios_iceland_backlight_step(int steps)
{
	uint32_t from, to;
	int at = 0, error, asked = steps;

	if (!ready) {
		return -ENODEV;
	}
	lck_mtx_lock(&icebl_lock);
	if (auto_on) {                          /* w4-auto: the keys move the offset, the curve the level */
		int offset = ab.offset + steps * AUTO_STEP_PM;

		offset = offset < -AUTO_OFFSET_MAX ? -AUTO_OFFSET_MAX : offset > AUTO_OFFSET_MAX ? AUTO_OFFSET_MAX : offset;
		ab.offset = offset;
		ab.force = 1;                   /* the next tick looks again at once: no hysteresis this once */
		to = level_now;
		lck_mtx_unlock(&icebl_lock);
		say("step %+d: auto on: offset %+d permille (%+d rungs); level %u is the curve's\n", asked, offset,
		    offset / AUTO_STEP_PM, to);
		return (int)to;
	}
	from = level_now != 0 ? level_now : (found_level != 0 ? found_level : 1417);
	/* the rung at or just under the level now; a step up from between two rungs lands on the upper one */
	for (unsigned i = 0; i < LADDER_N; i++) {
		if (ladder[i] <= from) {
			at = (int)i;
		}
	}
	if (steps < 0 && from > ladder[at]) {
		steps++;                        /* down from between two rungs: the lower one is the first step */
	}
	at += steps;
	at = at < 0 ? 0 : at >= (int)LADDER_N ? (int)LADDER_N - 1 : at;
	to = ladder[at] > level_max ? level_max : ladder[at];
	error = to == level_now ? 0 : set_locked(to);
	lck_mtx_unlock(&icebl_lock);
	say("step %+d: level %u -> %u (rung %d of %u)%s\n", asked, from, to, at + 1, (unsigned)LADDER_N, error ? ": WRITE FAILED" : "");
	return error ? -error : (int)to;
}

/* the run's end: what was found at the start, if this driver wrote anything since */
int
hakios_iceland_backlight_restore(void)
{
	uint32_t want;
	int error = 0;

	if (!ready) {
		return ENODEV;
	}
	auto_set(false, "the run's end");       /* w4-auto: off, and a tick still queued goes */
	lck_mtx_lock(&icebl_lock);
	idle_lit();                             /* P123-107d: nothing keeps the panel dark for U-Boot and the next system */
	sleep_dark = false;
	want = found_on ? found_level : 0;
	if (writes != 0 && level_shown != want) {
		error = set_locked(want);
		say("the run's end: level back to %u as found (%d); %u writes, %u failed\n", want, error, writes, write_errors);
	} else {
		say("the run's end: level %u as found, nothing to put back; %u writes, %u failed\n", level_now, writes, write_errors);
	}
	lck_mtx_unlock(&icebl_lock);
	return error;
}

int
hakios_iceland_backlight_set(uint32_t lvl)
{
	int error;

	if (!ready) {
		return ENODEV;
	}
	lck_mtx_lock(&icebl_lock);
	const bool was = level_shown != 0;

	error = set_locked(lvl);
	level_lit = level_shown != 0 && (level_lit || !was);
	lck_mtx_unlock(&icebl_lock);
	return error;
}

/* the level the panel shows (0: dark, for whatever reason, or before icebl>=2 found the ICs); for iokit/Kernel/HakiosIcelandBacklightUI.cpp
 * (icebl_ui=1) and the processor's floor while the panel is lit (hakios_iceland_cpu.c icecpu_floor) */
uint32_t hakios_iceland_backlight_level(void);
uint32_t
hakios_iceland_backlight_level(void)
{
	return ready ? level_shown : 0;
}

/*
 * For the display's power requests (MiniIOMobileFramebuffer, selector 12): off = the backlight off, the level kept;
 * on = the kept level back. ENODEV unless icebl>=2 found the ICs.
 *
 * 25ap1, boot-arg icebl_fade=MS (100..1000; 0 / absent = off): "off" fades the light out over MS ms in 16 steps on a
 * thread call instead of cutting it, and returns at once - so with 25hot1's fb_panelpower=1 (display-off right after
 * this call) the picture goes black at once and the light fades behind it, apollo's order; "on" stops a fade still
 * running and puts the kept level back. Lines "icebl: fade ...". After aTechGeekDev/ios-apollo c0b4400
 * xnu/patches/0149-apollo-fb-blank-not-fade.patch and 0151-apollo-backlight-fade-cpumask.patch (MIT; written here).
 */
static uint32_t level_kept;
static uint32_t fade_ms, fade_from;
static volatile uint32_t fade_gen;
static thread_call_t fade_call;

static void
fade_step(thread_call_param_t p0 __unused, thread_call_param_t p1)
{
	uint32_t gen = (uint32_t)(uintptr_t)p1, from = fade_from, last = from;
	uint64_t t0 = mach_absolute_time(), ns;

	for (uint32_t s = 1; s <= 16; s++) {
		delay_for_interval(fade_ms / 16, NSEC_PER_MSEC);
		lck_mtx_lock(&icebl_lock);
		if (fade_gen != gen) {
			lck_mtx_unlock(&icebl_lock);
			say("fade: stopped at step %u (level %u): the display came back on\n", s, last);
			return;
		}
		last = from * (16 - s) / 16;
		(void)set_locked(last);
		lck_mtx_unlock(&icebl_lock);
	}
	absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
	say("fade: from %u to 0 in %llu ms\n", from, ns / NSEC_PER_MSEC);
}

/*
 * kit1-sleep: dark = 1 from the system's will-sleep notification, 0 once the display shows frames after the wake
 * (iokit/Native/IcelandSleep/IcelandSleep.cpp; sheng AppleARMBacklight.cpp:243-297). The level kept is written again,
 * dark or not (set_locked; retell: what the ICs keep through a system sleep is not known). ENODEV unless icebl>=2 found the ICs.
 */
int hakios_iceland_backlight_sleep(int dark);

int
hakios_iceland_backlight_sleep(int dark)
{
	int error;

	if (!ready) {
		return ENODEV;
	}
	lck_mtx_lock(&icebl_lock);
	sleep_dark = dark != 0;
	retell = true;
	error = set_locked(level_now);
	lck_mtx_unlock(&icebl_lock);
	say("sleep: the panel %s (level %u kept) (%d)\n", dark ? "dark" : "lit again", level_now, error);
	return error;
}

int hakios_iceland_backlight_power(int on);

int
hakios_iceland_backlight_power(int on)
{
	int error;

	if (!ready) {
		return ENODEV;
	}
	lck_mtx_lock(&icebl_lock);
	if (on) {
		idle_lit();                             /* P123-107d: an order to light, whoever gives it */
	}
	if (fade_ms != 0 && fade_call != NULL) {        /* 25ap1 */
		fade_gen++;                             /* a fade still running stops at its next step */
		if (!on) {
			if (level_now != 0) {
				level_kept = level_now;
			}
			fade_from = level_now;
			error = 0;
			if (level_now != 0) {
				thread_call_enter1(fade_call, (thread_call_param_t)(uintptr_t)fade_gen);
			}
		} else {
			error = set_locked(level_kept != 0 ? level_kept : (level_now != 0 ? level_now : 1417));
		}
		lck_mtx_unlock(&icebl_lock);
		say("power %s: level %u, fade %u ms (%d)\n", on ? "on" : "off", on ? level_now : fade_from, fade_ms, error);
		return error;
	}
	if (!on) {
		if (level_now != 0) {
			level_kept = level_now;
		}
		error = set_locked(0);
	} else {
		error = set_locked(level_now != 0 ? level_now : (level_kept != 0 ? level_kept : 1417));
	}
	lck_mtx_unlock(&icebl_lock);
	say("power %s: level %u (%d)\n", on ? "on" : "off", level_now, error);
	return error;
}

/*
 * ---- kit2 g-hw (U1): the panel dark after N minutes without touch or key input ------------------------------------
 * iceidle_panel=<minutes> (1..240; 0 = off, the default: the idle-lock workaround is the owner's decision; lane g-user
 * builds the matching macOS settings). No donor: sheng and UniXNU never let the display sleep (UniXNU
 * make-macos-autologin-addon.py:42-43 pmset displaysleep 0 sleep 0, :117 caffeinate -d -i -s; survey-1125 user U1), so
 * the dark panel is the kernel's: every 10 s a thread call looks at the last input; past N minutes it puts the light out
 * (hakios_iceland_backlight_power(0): BACKLIGHT_ENABLE 0, the level kept; the panel keeps running). The next touch frame
 * or key press (iokit/Native/IcelandHid/IcelandHidProbe.cpp iceland_hid_touch / _button / _pointer call
 * hakios_iceland_backlight_input()) lights it again from a second thread call and is not passed on to macOS (a touch until
 * every finger is up, a key until its release), so waking the panel never taps what is under the finger. Only a dark
 * this timer made is undone by input; a light someone else put out (the power key's icehid_power=4, the system's sleep)
 * is left to them. A level set in this dark is kept for the light's return (P123-107d, above set_locked). Needs icebl=2 (or
 * icebl_dry=1's model). Lines "icebl: idle: ...".
 *
 * P123-106 (22 Dec 2026), boot-arg iceidle_busy (built in =1; =0 off: only a finger and the side keys count, as before). The light
 * went out in the middle of a film and while the owner typed on a Bluetooth keyboard. The same look every 10 s now also takes
 * for use:
 *   - moving pictures: IDLE_PICS or more new pictures in 10 s (the display's accepted swaps), two looks in a row. A film has 240
 *     and more; a slow animation (94 to 96 in 10 s for ten minutes in the log of 22 Dec) and the clock (one a minute) stay under
 *     it, and one burst (an app's start, a notification: 152 and 206 in that log) is no film: the light still goes out;
 *   - a Bluetooth or USB keyboard or mouse in use (native_gop_user_idle_ns, NativeGopDisplayProbe.cpp: macOS's own time since the
 *     last user event, asked for only while such a device is attached). Used in the dark it lights the panel, at most a second
 *     later; its key or click reaches macOS as before. Pictures alone never light a dark panel.
 * kern.icebl_idle says what the last look found.
 */
#define IDLE_TICK_S     10
#define IDLE_PICS       150

extern uint32_t native_gop_swaps_accepted(void);        /* iokit/Native/GopFramebuffer/NativeGopDisplayProbe.cpp */
extern uint64_t native_gop_user_idle_ns(void);          /* the same file */

static uint32_t idle_min;               /* (idle_dark and idle_last stand above set_locked) */
static thread_call_t idle_call, idle_on_call;
static struct {
	bool on, user, had;             /* iceidle_busy; a Bluetooth or USB keyboard or mouse is attached: at the last look; at any since the start */
	uint32_t seen, pics, row;       /* the display's picture count at the last look; pictures in 10 s then; looks in a row with IDLE_PICS */
	uint64_t at, dark_at;           /* when that look was; when this timer put the light out */
	uint32_t films, keys, lit;      /* looks that found a film; looks where a key or a mouse moved the timer; panels it lit */
} busy;

int hakios_iceland_backlight_input(void);
int
hakios_iceland_backlight_input(void)
{
	extern void hakios_iceland_dpu_awake(void);     /* bsd/dev/hakios_iceland_dpu.c */

	hakios_iceland_dpu_awake();             /* P123-64: icevrr: 120 Hz again before the picture that follows (nothing without the word) */
	if (idle_min == 0 || !ready) {
		return 0;
	}
	level_lit = false;
	idle_last = mach_absolute_time();
	if (__atomic_exchange_n(&idle_dark, 0, __ATOMIC_ACQ_REL) == 0) {
		return 0;
	}
	thread_call_enter(idle_on_call);        /* (the I2C writes take milliseconds: not on the input's thread) */
	return 1;
}

/* PWR EL-P5 (30 Nov): the panel is dark by this driver's idle timer or the system's display sleep (read only; for the battery's icebatt_dark) */
int hakios_iceland_backlight_dark(void);
int
hakios_iceland_backlight_dark(void)
{
	return ready && (idle_dark || sleep_dark);
}

static void
idle_on(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	say("idle: input: the panel lit again (%d)\n", hakios_iceland_backlight_power(1));
}

/* P123-106: a look's pictures against IDLE_PICS in 10 s, whatever the time since the look before (a late tick is no film) */
static bool
busy_film(uint32_t pics, uint64_t ns)
{
	return ns != 0 && (uint64_t)pics * IDLE_TICK_S * NSEC_PER_SEC >= (uint64_t)IDLE_PICS * ns;
}

/* P123-106: moving pictures or a Bluetooth / USB keyboard or mouse in use move the idle timer; true: used since the light went out */
static bool
busy_look(uint64_t now)
{
	const uint32_t seen = native_gop_swaps_accepted(), pics = seen - busy.seen;
	const uint64_t user = native_gop_user_idle_ns();
	uint64_t ns, slack, used = 0;

	absolutetime_to_nanoseconds(now - busy.at, &ns);
	busy.pics = ns != 0 ? (uint32_t)((uint64_t)pics * IDLE_TICK_S * NSEC_PER_SEC / ns) : 0;
	busy.seen = seen;
	busy.at = now;
	busy.row = busy_film(pics, ns) ? busy.row + 1 : 0;
	if (busy.row >= 2 && level_shown != 0 && !level_lit) {
		busy.films++;
		idle_last = now;
	}
	busy.user = user != UINT64_MAX;
	busy.had = busy.had || busy.user;
	if (busy.user) {
		nanoseconds_to_absolutetime(user, &used);
		used = used < now ? now - used : 0;
	}
	/* the same event read twice differs by the time the look takes: a newer one is newer by more than 100 ms */
	nanoseconds_to_absolutetime(100 * NSEC_PER_MSEC, &slack);
	if (used > idle_last + slack) {
		busy.keys++;
		level_lit = false;
		idle_last = used;
	}
	return used > busy.dark_at;
}

static void
idle_tick(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	uint64_t ns, deadline;

	if (busy.on && busy_look(mach_absolute_time()) && __atomic_exchange_n(&idle_dark, 0, __ATOMIC_ACQ_REL) != 0) {
		busy.lit++;
		idle_on(NULL, NULL);
	}
	const uint64_t last = idle_last;        /* before the clock: a touch in between must not look like the future */

	absolutetime_to_nanoseconds(mach_absolute_time() - last, &ns);
	if (!idle_dark && !sleep_dark && level_now != 0 && ns >= (uint64_t)idle_min * 60 * NSEC_PER_SEC) {
		busy.dark_at = mach_absolute_time();
		idle_dark = 1;                  /* first: an input from here on lights it again */
		__atomic_thread_fence(__ATOMIC_SEQ_CST);        /* against idle_lit() and an input: they see the 1, or this sees their time */
		if (idle_last != last || hakios_iceland_backlight_power(0) != 0) {
			(void)hakios_iceland_backlight_power(1);        /* used since the look above, or an IC did not answer: lit, the minutes anew */
		} else {
			say("idle: %u min without touch or key: the panel dark\n", idle_min);
			if (!idle_dark) {
				(void)hakios_iceland_backlight_power(1);        /* an input came during the write */
			}
		}
	}
	/* in the dark once there was a keyboard or mouse: a look a second, so its first key shows soon (a Bluetooth one drops its link when it is
	 * not used, and comes back with that key) */
	clock_interval_to_deadline(idle_dark && busy.had ? 1 : IDLE_TICK_S, NSEC_PER_SEC, &deadline);
	thread_call_enter_delayed(idle_call, deadline);
}

static void
idle_start(void)
{
	if (idle_min == 0 || !ready) {
		return;
	}
	idle_on_call = thread_call_allocate(idle_on, NULL);
	idle_call = thread_call_allocate(idle_tick, NULL);
	busy.seen = native_gop_swaps_accepted();
	idle_last = busy.at = busy.dark_at = mach_absolute_time();
	say("idle: the panel dark after %u min without touch or key (iceidle_panel)%s\n", idle_min,
	    busy.on ? "; a film and a Bluetooth or USB keyboard or mouse count too (iceidle_busy)" : "");
	thread_call_enter(idle_call);
}

/*
 * P123-106: kern.icebl_idle (read only; ask for it by name): the minutes (0: no timer), iceidle_busy, the panel dark by this timer, seconds
 * since the last use, then the last look: pictures in 10 s, a keyboard or mouse attached; since the start: looks that found
 * a film, looks where a keyboard or mouse moved the timer, panels it lit; the level set and the level the panel shows (0: dark); the times the
 * two ICs were written since the start (P123-W40: not for a level they show already).
 */
static int
sysctl_icebl_idle SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[192];
	uint64_t ns = 0;
	const uint64_t last = idle_last;

	if (idle_call != NULL) {
		absolutetime_to_nanoseconds(mach_absolute_time() - last, &ns);
	}
	const int n = scnprintf(text, sizeof(text), "min=%u busy=%u dark=%u idle_s=%llu pics=%u attached=%u films=%u keys=%u lit=%u level=%u shown=%u writes=%u",
	    idle_call != NULL ? idle_min : 0, busy.on, idle_dark, ns / NSEC_PER_SEC, busy.pics, busy.user, busy.films, busy.keys, busy.lit,
	    level_now, hakios_iceland_backlight_level(), writes);
	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icebl_idle, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0, sysctl_icebl_idle, "A",
    "the Pad 4's idle light timer (iceidle_panel, iceidle_busy) and what its last look found");

/*
 * ---- w4-auto: the level follows the ambient light ----------------------------------------------------------------
 * The switch, with icebl_lock held. "on" empties the ring, so nothing is written until the light is known. "off" stops
 * a tick still queued; a tick running at it is inside this same lock, so it finishes its one write (a few
 * milliseconds) and then sees auto_on false and does not arm again -- which is what keeps the thread call from being
 * left armed.
 */
static void
auto_set_locked(bool on, const char *why)
{
	uint64_t deadline;

	if (!on) {
		if (!auto_on) {
			return;
		}
		auto_on = false;
		if (auto_call != NULL) {
			thread_call_cancel(auto_call);
		}
		say("auto: off (%s): level %u, offset %+d, %u write%s failed\n", why, level_now, ab.offset, ab.errors,
		    ab.errors == 1 ? "" : "s");
		return;
	}
	if (auto_on) {
		return;
	}
	if (auto_call == NULL) {
		say("auto: on (%s) refused: no thread call\n", why);
		return;
	}
	lck_mtx_lock(&icebl_auto_lock);
	ab.n = 0;
	ab.next = 0;
	ab.fresh = 0;
	ab.valid = 0;
	ab.force = 0;
	ab.filtered = 0;
	lck_mtx_unlock(&icebl_auto_lock);
	ab.offset = 0;
	ab.permille = 0;
	ab.target = 0;
	ab.errors = 0;
	ab.said_at = 0;
	auto_on = true;
	clock_interval_to_deadline(AUTO_TICK_MS, NSEC_PER_MSEC, &deadline);
	thread_call_enter_delayed(auto_call, deadline);
	say("auto: on (%s): %u ms a tick, the median of %u samples, the curve from 40 permille, offset 0\n", why,
	    (unsigned)AUTO_TICK_MS, (unsigned)AUTO_SAMPLES);
}

static void
auto_set(bool on, const char *why)
{
	lck_mtx_lock(&icebl_lock);
	auto_set_locked(on, why);
	lck_mtx_unlock(&icebl_lock);
}

/*
 * The tick, every 250 ms while auto is on. The ring is copied out under its own lock first, then everything else
 * happens under icebl_lock -- the one the bit-banged write needs anyway, so a tick's write and a key's are never at
 * once.
 */
static void
auto_tick(thread_call_param_t p0 __unused, thread_call_param_t p1 __unused)
{
	int s[AUTO_SAMPLES], median, want, error;
	uint32_t n, i, j, now, step;
	bool fresh, forced;
	uint64_t deadline, said_every;

	lck_mtx_lock(&icebl_auto_lock);
	n = ab.n;
	for (i = 0; i < n; i++) {
		s[i] = ab.mlux[i];
	}
	fresh = ab.fresh != 0;
	ab.fresh = 0;
	lck_mtx_unlock(&icebl_auto_lock);

	lck_mtx_lock(&icebl_lock);
	if (!auto_on || !ready) {
		lck_mtx_unlock(&icebl_lock);
		return;                         /* no arm: the switch said off */
	}
	ab.evals++;                             /* the ramp runs on every tick: this is what it may move by */
	if (n != 0 && fresh) {
		for (i = 1; i < n; i++) {               /* an insertion sort of at most five */
			for (j = i; j > 0 && s[j - 1] > s[j]; j--) {
				int t = s[j - 1];

				s[j - 1] = s[j];
				s[j] = t;
			}
		}
		median = s[n / 2];
		if (!ab.valid) {
			ab.filtered = median;           /* the first sample is the average */
			ab.valid = 1;
		} else {
			ab.filtered += (median - ab.filtered) / 8;
		}
	}
	forced = ab.force != 0;
	ab.force = 0;
	if (ab.valid) {                         /* a sample has been filtered: the curve, the offset, the hysteresis */
		want = auto_permille(ab.filtered, ab.offset);
		if (forced || ab.target == 0 || want > ab.permille + AUTO_HYST || want < ab.permille - AUTO_HYST) {
			int was = ab.target;

			ab.permille = want;
			ab.target = (int)permille_level(want);
			nanoseconds_to_absolutetime((uint64_t)AUTO_SAID_MS * NSEC_PER_MSEC, &said_every);
			if (mach_absolute_time() - ab.said_at >= said_every) {
				ab.said_at = mach_absolute_time();
				say("auto: %d.%03d lux -> %d.%d %%, level %d (was %d), offset %+d\n", ab.filtered / 1000,
				    ab.filtered % 1000, want / 10, want % 10, ab.target, was, ab.offset);
			}
		}
	}
	/*
	 * The ramp. level_now 0 is the light off -- hakios_iceland_backlight_power(0) left the level to come back to in
	 * level_kept; nothing is written then, and when the light comes back the ramp carries on from there.
	 */
	now = level_now;
	if (now != 0 && ab.target != 0 && (uint32_t)ab.target != now) {
		uint32_t to = (uint32_t)ab.target;

		step = ramp_from(now);
		if (to > now) {
			now = to - now <= step ? to : now + step;
		} else {
			now = now - to <= step ? to : now - step;
		}
		error = set_locked(now);
		if (error != 0) {
			ab.errors++;
			if (ab.errors == 1) {
				say("auto: a write failed (%d): counted, said once (the count is in the off line)\n", error);
			}
		}
	}
	if (auto_on) {
		clock_interval_to_deadline(AUTO_TICK_MS, NSEC_PER_MSEC, &deadline);
		thread_call_enter_delayed(auto_call, deadline);
	}
	lck_mtx_unlock(&icebl_lock);
}

/*
 * The light, from the DSP's pump thread (hakios_iceland_sensors.c), about four times a second. It must not sleep, must
 * not touch the bus and must not wait for icebl_lock (held across the bit-banged writes), so: the cheap checks, then
 * a try lock on the ring's own mutex, a few stores, and back. If a tick holds the ring the sample is dropped -- the
 * next one is 250 ms away.
 */
void
hakios_iceland_backlight_lux(int mlux, int accuracy)
{
	if (!auto_on || !ready || accuracy < 2 || mlux < 0) {
		return;
	}
	if (!lck_mtx_try_lock(&icebl_auto_lock)) {
		return;
	}
	ab.mlux[ab.next] = mlux;
	ab.next = (uint8_t)((ab.next + 1) % AUTO_SAMPLES);
	if (ab.n < AUTO_SAMPLES) {
		ab.n++;
	}
	ab.fresh = 1;
	lck_mtx_unlock(&icebl_auto_lock);
}

/* the level, the filtered light, the target and the tick count at once (the self-test's reads) */
static void
auto_read(uint32_t *lvl, int *filtered, int *target, int *permille, uint32_t *evals)
{
	lck_mtx_lock(&icebl_lock);
	*lvl = level_now;
	*filtered = ab.filtered;
	*target = ab.target;
	*permille = ab.permille;
	*evals = ab.evals;
	lck_mtx_unlock(&icebl_lock);
}

/* within pct % of want (the self-test's tolerances) */
static bool
auto_near(int have, int want, int pct)
{
	int diff = have > want ? have - want : want - have;

	return diff * 100 <= want * pct;
}

/*
 * A phase's check: the level at the curve's answer for that light, within pct % -- or, since the target may by design
 * sit up to one hysteresis step (30 permille) short of the curve's permille, the level at that target.
 */
static bool
auto_ok(int lvl, int curve_level, int pct, int target_level, int target_pm, int curve_pm)
{
	if (auto_near(lvl, curve_level, pct)) {
		return true;
	}
	return lvl == target_level && curve_pm - target_pm <= AUTO_HYST && target_pm - curve_pm <= AUTO_HYST;
}

/*
 * icebl_auto_test=1 (with icebl_dry=1): a made-up light through the same entry the pump thread uses, so the curve, the
 * filter, the hysteresis, the ramp and the write all run, without a DSP. The level starts at the ladder's bottom (200)
 * rather than where the model found it (1417): the ramp's 4 % a tick needs 45 ticks (11.25 s) to come down to 237 and
 * phase 1 is 8 s long, so from 1417 the first check could only fail.
 * Each phase is as long as it says, but its check is taken when the ramp has arrived (at most AUTO_SETTLE ticks more):
 * phase 2's swing (237 -> 1358) is 46 ticks of pure geometric travel, and 12 s holds only 48. One line a second while
 * it runs, one at the end.
 */
static void
auto_test_thread(void *parameter __unused, __unused wait_result_t result)
{
	static const int test_mlux[3] = { 6500, 1234500, 6500 };
	int filtered = 0, target = 0, permille = 0, curve_pm, curve_level;
	int at[3] = { 0, 0, 0 }, settled[3] = { 0, 0, 0 }, bad_target = 0, bad_target2 = 0;
	uint32_t phase, i, samples, secs, lvl = 0, prev, ticks = 0, last = 0, climb = 0, down = 0, extra = 0;
	uint32_t bad_lvl = 0, bad_lvl2 = 0;
	uint64_t t0, ns;
	bool ok, pass[3] = { false, false, false };

	(void)hakios_iceland_backlight_set(ladder[0]);
	delay_for_interval(AUTO_TICK_MS, NSEC_PER_MSEC);
	prev = ladder[0];
	t0 = mach_absolute_time();
	say("auto test: from level %u: %d.%03d lux 8 s, %d.%03d lux 12 s, %d.%03d lux 12 s, then accuracy 0\n", prev,
	    test_mlux[0] / 1000, test_mlux[0] % 1000, test_mlux[1] / 1000, test_mlux[1] % 1000, test_mlux[2] / 1000,
	    test_mlux[2] % 1000);
	for (phase = 0; phase < 3; phase++) {
		curve_pm = auto_permille(test_mlux[phase], 0);
		curve_level = (int)permille_level(curve_pm);
		samples = (phase == 0 ? 8u : 12u) * 1000u / AUTO_TICK_MS;
		extra = 0;
		for (i = 0; i < samples + AUTO_SETTLE; i++) {
			hakios_iceland_backlight_lux(test_mlux[phase], 3);
			delay_for_interval(AUTO_TICK_MS, NSEC_PER_MSEC);
			auto_read(&lvl, &filtered, &target, &permille, &ticks);
			if (phase == 1) {               /* the ramp's law, and not a step back down */
				if (lvl > ramp_bound(prev, ticks - last)) {
					climb++;
				}
				if (lvl < prev) {
					down++;
				}
			}
			prev = lvl;
			last = ticks;
			if ((i + 1) % (1000 / AUTO_TICK_MS) == 0) {
				absolutetime_to_nanoseconds(mach_absolute_time() - t0, &ns);
				secs = (uint32_t)(ns / NSEC_PER_SEC);
				say("auto test: t %u s, %d.%03d lux in, filtered %d.%03d, target %d, level %u\n", secs,
				    test_mlux[phase] / 1000, test_mlux[phase] % 1000, filtered / 1000, filtered % 1000, target,
				    lvl);
			}
			if (i + 1 >= samples && auto_ok((int)lvl, curve_level, phase == 0 ? 3 : 5, target, permille,
			    curve_pm)) {
				extra = i + 1 - samples;
				break;
			}
		}
		at[phase] = (int)lvl;
		settled[phase] = (int)extra;
		pass[phase] = auto_ok(at[phase], curve_level, phase == 0 ? 3 : 5, target, permille, curve_pm);
	}
	auto_read(&bad_lvl, &filtered, &bad_target, &permille, &ticks);
	hakios_iceland_backlight_lux(50000000, 0);              /* accuracy 0: dropped before the ring */
	delay_for_interval(4 * AUTO_TICK_MS, NSEC_PER_MSEC);
	auto_read(&bad_lvl2, &filtered, &bad_target2, &permille, &ticks);
	curve_pm = auto_permille(test_mlux[0], 0);
	curve_level = (int)permille_level(curve_pm);
	ok = pass[0] && pass[1] && pass[2] && climb == 0 && down == 0 && bad_lvl2 == bad_lvl && bad_target2 == bad_target;
	say("auto test %s: 8 s level %d (the curve %d, +-3 %%, +%d ticks), ramps over the bound %u, down %u, 20 s level %d "
	    "(the curve %d, +-5 %%, +%d ticks), 32 s level %d (the curve %d, +-5 %%, +%d ticks), the accuracy-0 sample: "
	    "level %u -> %u, target %d -> %d\n", ok ? "PASS" : "FAIL", at[0], curve_level, settled[0], climb, down, at[1],
	    (int)permille_level(auto_permille(test_mlux[1], 0)), settled[1], at[2], curve_level, settled[2], bad_lvl,
	    bad_lvl2, bad_target, bad_target2);
}

/* the driver is ready: the two boot-args get their say (icebl_auto_test=1 only with icebl_dry=1: it moves the light) */
static void
auto_start(void)
{
	thread_t thread;

	if (!ready) {
		return;
	}
	if (auto_test) {
		auto_set(true, "icebl_auto_test=1");
		if (kernel_thread_start(auto_test_thread, NULL, &thread) == KERN_SUCCESS) {
			thread_deallocate(thread);
		}
	} else if (auto_want) {
		auto_set(true, "icebl_auto=1");
	}
}

static int
sysctl_icebl_auto SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = auto_on ? 1 : 0, error, changed = 0;

	error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value != 0 && value != 1) {
		return EINVAL;
	}
	if (!ready) {
		return ENODEV;
	}
	auto_set(value != 0, "kern.icebl_auto was written");
	return 0;
}

SYSCTL_PROC(_kern, OID_AUTO, icebl_auto, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    sysctl_icebl_auto, "I", "the Pad 4's backlight follows the ambient light, 1 = on (icebl_auto=1)");
SYSCTL_INT(_kern, OID_AUTO, icebl_auto_lux, CTLFLAG_RD | CTLFLAG_LOCKED, &ab.filtered, 0,
    "the Pad 4's filtered ambient light for the automatic backlight, milli-lux (0: no sample yet)");
SYSCTL_INT(_kern, OID_AUTO, icebl_auto_target, CTLFLAG_RD | CTLFLAG_LOCKED, &ab.target, 0,
    "the level the automatic backlight's curve asks for now (0: not evaluated yet)");

static int
sysctl_icebl_level SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = (int)level_now, error, changed = 0;

	error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	if (value < 0) {
		return EINVAL;
	}
	auto_set(false, "kern.icebl_level was written");        /* w4-auto: the level asked for by hand wins */
	return hakios_iceland_backlight_set((uint32_t)value);
}

SYSCTL_PROC(_kern, OID_AUTO, icebl_level, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    sysctl_icebl_level, "I", "the Pad 4's backlight level, 0 (off) .. icebl_max (icebl=2)");

static void
report(const char *when)
{
	for (unsigned i = 0; i < 2; i++) {
		uint8_t id = 0, en = 0;
		uint32_t lvl = 0;

		if (ic_state(i, &id, &en, &lvl)) {
			say("%s: %s: DEVICE_ID %#x, BACKLIGHT_ENABLE %#x, level %u\n", when, buses[i].name, id, en, lvl);
		} else {
			say("%s: %s: no acknowledge from 0x11 (SDA %u, SCL %u)\n", when, buses[i].name, level(buses[i].sda),
			    level(buses[i].scl));
		}
	}
}

static void
icebl_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t stage = (uint32_t)(uintptr_t)parameter;
	uint8_t id, en;
	uint32_t lvl;
	bool any = false;

	nanoseconds_to_absolutetime(2500, &quarter_ticks);      /* 2.5 us: 100 kHz */
	if (quarter_ticks == 0) {
		quarter_ticks = 1;
	}
	PE_parse_boot_argn("icebl_max", &level_max, sizeof(level_max));
	if (level_max == 0 || level_max > 4095) {
		level_max = 3542;
	}
	if (dry) {                              /* w3-keys: the model; no pin, no IC */
		found_level = level_now = level_shown = 1417;
		found_on = true;
		ready = stage >= 2;
		say("icebl_dry=1: NO HARDWARE, a model of the two ICs (found on, level 1417); %s, max %u\n",
		    ready ? "ready" : "icebl=1: read only", level_max);
		auto_start();                   /* w4-auto: icebl_auto=1 / icebl_auto_test=1 */
		idle_start();                   /* kit2 g-hw (U1): iceidle_panel=<min> */
		return;
	}
	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	if (tlmm == 0) {
		return;
	}
	say("stage %u; pins as found: gpio8 %#x, gpio9 %#x, gpio12 %#x, gpio13 %#x; enable gpio1 %#x/%u\n", stage,
	    rd(PIN_CTL(8)), rd(PIN_CTL(9)), rd(PIN_CTL(12)), rd(PIN_CTL(13)), rd(PIN_CTL(1)), rd(PIN_IO(1)) & 3);
	lck_mtx_lock(&icebl_lock);
	for (unsigned i = 0; i < 2; i++) {
		pins_setup(&buses[i], i);
		i2c_stop(&buses[i]);            /* a clean idle bus */
	}
	report("as found");
	for (unsigned i = 0; i < 2; i++) {
		if (ic_state(i, &id, &en, &lvl)) {
			if (!any) {
				found_level = lvl;
				found_on = en & 1;
			}
			any = true;
		}
	}
	if (!any || stage < 2) {
		/* the pins back to the serial engines */
		for (unsigned i = 0; i < 2; i++) {
			wr(PIN_CTL(buses[i].sda), found_ctl[i][0]);
			wr(PIN_CTL(buses[i].scl), found_ctl[i][1]);
		}
		lck_mtx_unlock(&icebl_lock);
		say("%s; pins put back\n", any ? "icebl=1: read only, stopping" : "no KTZ8869 answers: no backlight control");
		return;
	}
	level_now = level_shown = found_on ? found_level : 0;
	ready = true;
	lck_mtx_unlock(&icebl_lock);
	say("ready: level %u (%s), max %u; sysctl kern.icebl_level\n", level_now, found_on ? "on" : "off", level_max);
	if (stage >= 3) {
		static const uint32_t steps[] = { 1417, 400, 3000, 0 };

		for (unsigned s = 0; s < sizeof(steps) / sizeof(steps[0]); s++) {
			int error = hakios_iceland_backlight_set(steps[s]);

			lck_mtx_lock(&icebl_lock);
			report(steps[s] ? "test" : "test off");
			lck_mtx_unlock(&icebl_lock);
			say("test: level %u set (%d)\n", steps[s], error);
			delay_for_interval(steps[s] ? 2000 : 1000, NSEC_PER_MSEC);
		}
		hakios_iceland_backlight_set(found_on ? found_level : 0);
		say("test over: back to level %u\n", level_now);
	}
	auto_start();                           /* w4-auto: icebl_auto=1, after icebl=3's own test */
	idle_start();                           /* kit2 g-hw (U1): iceidle_panel=<min> */
}

void
hakios_iceland_backlight_init(void)
{
	uint32_t stage = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("icebl", &stage, sizeof(stage)) || stage == 0) {
		return;
	}
	if (stage > 3) {
		stage = 3;
	}
	{
		uint32_t d = 0;

		dry = PE_parse_boot_argn("icebl_dry", &d, sizeof(d)) && d == 1;
	}
	if (PE_parse_boot_argn("iceidle_panel", &idle_min, sizeof(idle_min)) && idle_min > 240) {   /* kit2 g-hw (U1) */
		idle_min = 240;
	}
	{
		uint32_t b = 0;

		busy.on = PE_parse_boot_argn("iceidle_busy", &b, sizeof(b)) && b != 0;     /* P123-106 */
	}
	if (PE_parse_boot_argn("icebl_fade", &fade_ms, sizeof(fade_ms)) && fade_ms != 0) {     /* 25ap1 */
		fade_ms = fade_ms < 100 ? 100 : fade_ms > 1000 ? 1000 : fade_ms;
		fade_call = thread_call_allocate(fade_step, NULL);
		say("fade: display off fades the light over %u ms\n", fade_ms);
	}
	{
		uint32_t a = 0, t = 0;

		/* w4-auto: the call is made whatever the boot-args say, so kern.icebl_auto can turn it on at run time */
		auto_want = PE_parse_boot_argn("icebl_auto", &a, sizeof(a)) && a == 1;
		auto_test = PE_parse_boot_argn("icebl_auto_test", &t, sizeof(t)) && t == 1;
		if (auto_test && !dry) {
			auto_test = false;
			say("icebl_auto_test=1 without icebl_dry=1: refused, it would move the real light\n");
		}
		if (auto_test) {
			auto_want = true;       /* the test implies it */
		}
		auto_call = thread_call_allocate(auto_tick, NULL);
	}
	if (kernel_thread_start(icebl_thread, (void *)(uintptr_t)stage, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}
