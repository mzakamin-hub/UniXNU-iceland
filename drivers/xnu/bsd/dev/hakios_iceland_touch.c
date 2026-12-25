/*
 * The OnePlus Pad 4's (iceland, SM8850P "kaanapali") touch screen: the touch half of the Novatek NT36536 TDDI (the
 * display driver IC with touch), on SPI, as a source of touches for /dev/redwood-touch (sys/redwood_input.h). Only
 * with boot-arg icetouch=N; without it nothing here touches the hardware.
 *
 * Every value is the Pad's own, from its mainline Linux (the tree that runs on this tablet in Fedora):
 *   kaanapali-oneplus-iceland.dts  &spi19 { touchscreen@0 { compatible = "novatek,NVT-ts-spi"; spi-max-frequency =
 *                                  12 MHz; irq-gpios = <&tlmm 158 ..>; novatek,pen-support; firmware-name =
 *                                  "novatek/novatek_nt36536_fw.bin" } }: no reset line and no supplies of its own --
 *                                  the touch half is powered and reset with the panel, which ABL has left on
 *   kaanapali.dtsi                 spi19: spi@1a80000 (QUP4 SE0), pins qup_spi19_data_clk = gpio48 MISO, gpio49 MOSI,
 *                                  gpio50 CLK, qup_spi19_cs = gpio51, function "qup4_se0", 6 mA, no bias;
 *                                  tlmm: pinctrl@f100000; gpio-reserved-ranges <36 8>, <74 1>, <119 2>, <144 4> (none
 *                                  of ours)
 *   pinctrl-kaanapali.c            a pin's registers at 0x1000 * n: ctl (+0: [1:0] pull, [5:2] function, [8:6] drive,
 *                                  [9] output enable, [11] egpio present, [12] egpio enable = "ours"), io (+4: [0] in,
 *                                  [1] out), intr_cfg (+8: [0] enable, [1] polarity, [3:2] detection, [4] raw status),
 *                                  intr_status (+0xc: [0], cleared by writing 0); function 0 = gpio, 1 = qup4_se0
 *   drivers/input/touchscreen/nt36536/nt36xxx.c, nt36xxx_fw_update.c, nt36xxx_mem_map.h: the chip's protocol, its
 *                                  identification (trim id 0x14/0x15 .. 0x23 0x65 0x03 = NT36536, NT36532_hw_info: CRC
 *                                  banks of 3 bytes, auto copy checked by TX_AUTO_COPY_EN), the firmware download into
 *                                  its SRAM (there is no flash: Linux downloads it at every panel enable), the report
 *                                  layout and the coordinate mapping (x = bytes 3-4, y = abs_y_max - 1 - bytes 1-2)
 *   Linux's log on this tablet:    "Cascade Chip", fw_ver 0x15, abs_x_max 33920, abs_y_max 24000
 *
 * The bus: on another SM8850 device the same serial engine (QUP4 SE0, 0x1a80000) has its FIFO interface disabled (GPI
 * DMA only, behind the SMMU), and Linux here declares GPI DMA channels for it. Reading the engine's own registers needs
 * its clocks and interconnect votes first; instead, until a GPI DMA driver exists, the four pins are driven by hand, as the HakiOS dada port does for the Xiaomi 15's touch screen
 * (hakios_dada_touch.c, the method only): SPI mode 0, MSB first, every pin write ordered by a read back. That is far
 * below the chip's 12 MHz, which a clocked serial slave does not mind; it costs a few seconds for the 252 KB firmware
 * and ~1-2 ms for a report.
 *
 * The interrupt line (gpio158, a rising edge for each new report) is not wired to an interrupt: its TLMM edge detector
 * latches (raw status on, interrupt enable off, so nothing reaches the GIC) and the thread looks at the latch every
 * 2 ms; besides, it reads the report every 25 ms while a finger is down and every 200 ms otherwise.
 *
 * Coordinates follow the display the kernel gives user space (fbrotate, iokit/Kernel/MiniIOMobileFramebuffer.cpp):
 * Linux's x runs along the panel's 3392-pixel side, its y along the 2400 -- turned 180 degrees against the boot
 * framebuffer the kernel draws into (measured, run ipad4): framebuffer column c = 1 - x, row r = 1 - y. With fbrotate=270
 * the upright picture's row y is framebuffer column y and its x goes up from the bottom row, so a touch at column c, row
 * r is at upright x = 1 - r, y = c (as fractions); with 90, x = r, y = 1 - c.
 *
 *   icetouch=1  pins as found, then the chip identified (bootloader reset + trim id; the pins as GPIOs meanwhile and
 *               put back after); nothing else
 *   icetouch=2  ... and the firmware downloaded (fw/novatek_nt36536_fw.bin of the small image, md1, or md0), its CRC
 *               state, the chip's own info (fw version, axes); then stop
 *   icetouch=3  ... and the touches: every report read, fingers posted to /dev/redwood-touch
 * macOS (27.3 has no touch screen interface): the firmware is the image linked into a private build (below; such a kernel
 * has no small image), looked for before any pin is touched, so a kernel without it says so and stops there; and at
 * icetouch=3 the first finger down is the pointer of iokit/Native/IcelandHid's absolute pointer device (icehid=1): its
 * position, and button 1 while it touches. Other fingers are left to /dev/redwood-touch alone until it lifts.
 *   icetouch_dig=1     macOS (w4-touch; 27.3 has a touch screen interface after all): no pointer; after every report the
 *                      whole finger set goes to IcelandHid's digitizer device instead (iceland_hid_touch(): slot n down at
 *                      x, y in 0..32767), which is then the only touch device there is
 *   icetouch_dry=1     macOS: stop after the firmware check, before any pin (QEMU has no such chip)
 *   icetouch_irq=1     (BTT1, default 0) the latch by the pin's interrupt: gpio158 through IRQA's TLMM dispatcher, the
 *                      thread asleep until a frame-ready edge (see "BTT1" below); the idle backstop is 1000 ms
 *   icetouch_flip=B    a correction on the display coordinates: 1 mirror x, 2 mirror y, 4 swap x and y (after 1/2)
 *   icetouch_trace=N   the first N reports dumped (default 4)
 *   icetouch_doze=S    after S seconds with no finger down the chip is asked back into its doze mode (default 0:
 *                      never), the host command the download path's family knows (our own Linux tree's nt36xxx.h
 *                      declares nvt_set_custom_cmd/nvt_set_doze_delay; ShengNovatekTouch's NvtProtocol.c runs the
 *                      same five-byte custom command, and its thread - device-verified - sends the doze command again
 *                      once three seconds pass without a finger: the controller leaves doze at a touch and then
 *                      streams every scan for good, ~0.38 s/s of CPU, until the host asks it back, after which the
 *                      thread has no CPU time again). While the chip is asked into doze the latch poll slows to
 *                      100 ms (the edge latch keeps any arriving touch; the 200-ms idle read cadence is unchanged,
 *                      so no touch is missed). The requests, the refused ones and the wakes after the last request
 *                      are counted and said every 30 s. The command on THIS chip's running firmware is the w8-gains
 *                      class of UNVERIFIED: a refusal is only counted (touch keeps working), and icetouch_doze=0
 *                      on a line turns the whole thing off. Bit 4 added to the seconds (T1-touch, sheng #164
 *                      method, BSD-2-Clause-Patent): icetouch_doze=7 is 3 s with a refused ask retried at
 *                      +50/+200/+1000 ms while still idle, =3 is 3 s without; word absent: retries on, doze
 *                      itself off as today (0 s).
 *   icetouch_drain=1   (PEER1 3.4, built in) stale-IRQ handling in IRQ mode: an edge-triggered read that brings
 *                      nothing new with no finger down (a handshake, or a report identical to the last) counts
 *                      stale; at 8 one queued report is drained, at 16+ the pin is masked across one re-doze
 *                      ask and a 16->32 ms back-off, IRQ mode kept (sheng 0b165bd via huanmeng 22e2e6d method).
 *                      icetouch_drain=0 on a line turns it off (the thread then behaves exactly as before).
 *   icetouch_noise=1   (HM-17, built in) widespread new-contact frames isolated at report level (method of
 *                      ShengNovatekTouch c5987b8, Apache-2.0; hakios_iceland_touch_noise.h): 7+ valid fingers
 *                      out of <= 3 the frame before, twice in a row, isolates -- held fingers get one clean
 *                      lift, frames are dropped until 4 consecutive non-widespread frames, the 4th processed
 *                      normally. icetouch_noise=0 on a line turns it off (reports then as before).
 *   icetouch_short=1   (S12-015, built in) cheaper report reads: the first 19 bytes only (the header and finger slots
 *                      0..2); the other 42 bytes (slots 3..9) are read only when slot 2 holds a finger. Our report
 *                      is already finger-only (61 bytes, no pen, nothing allocated), so the method of yz abbf51fc
 *                      (BSD-2-Clause-Patent, Nt36536.cpp: a short read when nothing needs the rest) is adapted to
 *                      the finger slots. It assumes the firmware fills slots from 0 up: every 16th short read is
 *                      checked by also reading the tail, and a finger found there turns the short read off for the
 *                      rest of the boot ("short: ... miss"). The counts and the mean read time are said every 30 s.
 *                      icetouch_short=0 on a line turns it off (every read is 61 bytes, as before).
 *   icetouchrl=1       (S12-017, built in) recovery after a display wake (disp-sleep): ~30 ms after the display comes
 *                      back on (the thread notices it at its next turn, within the idle backstop) the chip's firmware
 *                      info is read; if it is broken (the chip lost its firmware with the panel) the chip is reset and
 *                      the firmware downloaded again, as bring-up does. =2 is the test: the first wake forces that
 *                      recovery once. icetouchrl=0 on a line turns it off. Method: sheng 18528b1930
 *                      package/TouchProbe.cpp (BSD-2-Clause-Patent if merged), with this chip's registers.
 *   icepen=1           (S18-PEN, built in; macOS with icetouch_dig=1 only) the stylus. The DT says novatek,pen-support, and
 *                      our Linux nt36xxx.c reads the pen block after the fingers: report bytes 66..79 (register 65..78),
 *                      the same SPI read -- format id (0x01 a pen, 0xf0 the pen's id, 0xff none), x and y (16 bits each,
 *                      big endian, the finger frame's panel units), tip pressure (16 bits, 0..16384), tilt x and y (signed
 *                      bytes, +-60 degrees), hover distance (16 bits, 0/1), the buttons (bit 0 the first, bit 1 the
 *                      second), the pen's battery, and an additive checksum of the 14 bytes (0 when right; checked as
 *                      yzddmr6's NT36536 pen decode does, and given up for the boot when 16 blocks in a row fail with none
 *                      ever good). The pen is published as a stylus HID device (IcelandHid, product 5): in range, tip,
 *                      barrel and second barrel, x, y, pressure, tilt; a block that is "none" or has no pressure and no
 *                      distance lifts it. The read grows by the 14-byte block (a second SPI transfer after the head when
 *                      icetouch_short is on, else 80 bytes). Facts from OUR Linux tree and DT; the packet's use follows
 *                      yzddmr6/onepluspad-2pro-macos 7cd482ef03 (BSD-2-Clause-Patent, PR 242) as a method only.
 *                      icepen=0 on a line: no pen read, nothing changes from before.
 *   icepen_palm=1      (built in) while the pen's tip is on the glass, and 300 ms after, no finger frame reaches macOS (the
 *                      held fingers lift once; they come back at the first report after). Hovering never blocks a finger.
 *                      icepen_palm=0 on a line: fingers always pass.
 *   icepen_flip=B      a chip-frame correction of the pen: 1 mirror x, 2 mirror y (default 0: our Linux registers the pen
 *                      with no flip; the fingers' own y flip is not applied -- UNVERIFIED on the tablet, see READY.md)
 *   icepen_scan=N      (default 0: nothing sent, as our Linux) 1..6: the pen scan mode as a host command, 0x7f then
 *                      0x10/0x12/0x13/0x15/0x18/0x19 (yzddmr6's table from the OnePlus Pad 2 Pro's ColorOS driver; UNVERIFIED
 *                      on this chip), sent after the download and after every re-download. Only for a boot where the pen
 *                      counters stay 0 with a pen held to the glass.
 * Lines go to the kernel log, prefixed "icetouch:".
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <libkern/zlib.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/redwood_input.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include "hakios_iceland_touch_noise.h"	/* HM-17: the noise-isolation state machine (host-tested) */

#define say(...) printf("icetouch: " __VA_ARGS__)
/* kit2 QUIET8 (osfmk/arm64/loader_return.c): icequiet (default 1; icequiet=0 on a line: loud) turns a family of lines off; 0x02 = the periodic statistics */
extern uint32_t hakios_icequiet(uint32_t family);
#define ICEQUIET_STATS  0x02u
#define icequiet_stat(print, ...) do { if (!hakios_icequiet(ICEQUIET_STATS)) { print(__VA_ARGS__); } } while (0)

extern vm_offset_t ml_io_map(vm_offset_t phys_addr, vm_size_t size);
extern const uint8_t *redwood_image_file(const char *dir, const char *name, uint64_t *size, int *disk_out);

/*
 * BTT1 (01 Dec), icetouch_irq=1 (default 0: the latch poll exactly as before): the latch by the pin's interrupt (IRQ-PLAN P8).
 * The thread looked at gpio158's edge latch every 2 ms, every 100 ms while the chip was asked into doze,
 * and read a report every 200 ms idle: ~10 wakes a second at rest (runs: 147 reads per 30 s, 0 edges). Now gpio158 is
 * attached through IRQA I3's TLMM dispatcher (osfmk/arm64/iceirq_tlmm.c; the summary INTID 240), rising edge -- the edge this
 * driver latched all along and the one the chip's own driver asks for (Linux nt36xxx.h:48 INT_TRIGGER_TYPE
 * IRQ_TYPE_EDGE_RISING, nt36xxx.c:1416 with IRQF_ONESHOT; the DT's irq-gpios flags 0x2002 are GPIO flags the driver does not
 * use for the trigger: facts only, aoss b8ff7111) -- with target 3 (the AP; it read 7, 0x742 as found) set by the dispatcher.
 * This file then never writes gpio158's INTR_CFG: no latch word of its own, no INTR_CFG put back at the end (the pin is
 * masked there instead: enable off, the polled state); the latch is read and cleared through iceirq_tlmm_latched / _ack.
 * The shape is caihong's (UniXNU-caihong 5052611 package/PadTouchGpio.inc:40-60: the summary handler clears the pin's status
 * and wakes the thread; the route 3 << 8 written and read back) and sheng's (UniXNU-sheng 8b4da064 package/TouchProbe.cpp:
 * 712-736 touchIrq / armTouchIrq), piano's tlmm::Pin by way of iceirq_tlmm (UniXNU-piano 5ba8df86 PianoIrq.h); elden arms
 * its GPIO 162 the same way (EldenTouchProbe.cpp:476); SPDX-License-Identifier: BSD-2-Clause-Patent, the UniXNU authors.
 * The loop: the latch acknowledged at the turn's start (an edge: a read now), the report read, then the latch looked at again
 * and only then the pin unmasked and the thread asleep (iceirq.h's order): until the next edge, 25 ms while a finger is down
 * (the old read cadence: nothing is read later than before while touching), 1000 ms idle (the long backstop: the
 * report, the doze ask, the rebase look and the 30 s line happen at that pace while nothing touches). A backstop with the
 * latch set counts for iceirq's miss guard; the guard or the storm guard put the old poll back, through the same latch. The
 * bus stays bit-banged (no spi19 engine, so its SPI 856 line has nothing to say here). iceland_hid_touch's callers (this
 * file's touch_frame, IcelandHid's gesture player) are unchanged.
 */
typedef struct iceirq iceirq_t;         /* osfmk/arm64/iceirq.h (IRQA I7, ICEIRQ_API_VERSION 1; not an exported header) */
extern iceirq_t *iceirq_tlmm_attach(const char *name, uint32_t pin, uint32_t trigger, bool (*handler)(void *ctx), void *ctx);
extern bool iceirq_tlmm_latched(iceirq_t *pin);
extern void iceirq_tlmm_ack(iceirq_t *pin);
extern void iceirq_mask(iceirq_t *irq);
extern void iceirq_unmask(iceirq_t *irq);
extern bool iceirq_wait(iceirq_t *irq, uint32_t timeout_ms, uint32_t leeway_ms);
extern bool iceirq_polling(iceirq_t *irq);
extern void iceirq_note_pending(iceirq_t *irq, bool pending_at_timeout);
extern bool iceirq_wanted(const char *word);
#define TOUCH_IRQ_RISING        0x10u   /* ICEIRQ_EDGE_RISING */

void hakios_iceland_touch_init(void);
#if defined(XNU_TARGET_OS_OSX)
/* macOS: the first finger as the HID pointer (iokit/Native/IcelandHid/IcelandHidProbe.cpp; returns at once without one) */
extern void iceland_hid_pointer(uint32_t buttons, uint32_t x, uint32_t y);
/* ... or, with icetouch_dig=1, every finger as a contact of the HID digitizer (the same file; returns at once without one) */
extern void iceland_hid_touch(uint32_t mask, const uint16_t *xs, const uint16_t *ys);
static uint32_t dig_on;                 /* icetouch_dig=1 */
static uint32_t dig_last_mask;          /* the finger set last handed to the digitizer */
/* S18-PEN: the stylus device of the same file (flags: bit 0 tip, 1 barrel, 2 in range, 3 second barrel; x, y in 0..32767;
 * pressure 0..16384; tilts in degrees; returns at once without a pen device) */
extern void iceland_hid_pen(uint32_t flags, uint32_t x, uint32_t y, uint32_t pressure, int32_t tilt_x, int32_t tilt_y);
#define pen_hid(...)            iceland_hid_pen(__VA_ARGS__)
/* kit2 g-hw (U1, iceidle_panel=<min>): a touch is input for the idle timer; one that lit the idle-dark panel is dropped */
extern int hakios_iceland_backlight_input(void);       /* bsd/dev/hakios_iceland_backlight.c */
static bool idle_swallow;
#define TOUCH_SINK              (dig_on ? "the HID digitizer (pointer off)" : "the HID pointer")
/* S12-017: the primary display's off -> on edges so far (iokit/Native/GopFramebuffer/NativeLegacyDisplay.cpp) */
extern uint32_t native_legacy_display_wakes(void);
#define display_wakes()         native_legacy_display_wakes()
#else
#define TOUCH_SINK              "/dev/redwood-touch"
#define display_wakes()         0u
#define pen_hid(...)            ((void)0)       /* S18-PEN: no stylus device outside macOS */
#endif

/*
 * The firmware as symbols linked into the kernel, the way of the GPU's images (hakios_iceland_gpu.c: weak empty
 * defaults, hidden so that ld64 binds them inside the image; a private object's strong definitions take their place).
 * A zero size means none is linked. The bytes are the owner's iceland-firmware package's and are never committed.
 * Packed (a zlib stream, unpacked once into a buffer that stays): the file's 258,048 bytes fit none of the rooms the
 * macOS collection leaves this kernel (__DATA_CONST 60,008 B, __DATA 32,768 B, __TEXT 243,536 B: build/private/
 * merge1-gpu/build-053926d-strong/text.txt and runs/integ/scripts/dataroom.py, dcroom.py on it); packed they are about
 * 110 KB, which the private object put into __TEXT until SIZE1 (30 Nov, OD-SZ2): it now puts them into
 * __BOOTDATA,__icekeep, the one overflow section of every linked blob (runs/size1/scripts/fw-prep-size1.sh). __BOOTDATA
 * is never freed on this kernel (osfmk/arm64/arm_vm_init.c, kc-segment-release), so the bytes stay readable at the
 * address the symbol names; nothing here depends on the section. inflate() checks the stream's Adler-32.
 */
__attribute__((weak, visibility("hidden"))) const uint8_t iceland_touch_firmware_z[1] = { 0 };
__attribute__((weak, visibility("hidden"))) const uint64_t iceland_touch_firmware_z_size = 0;
__attribute__((weak, visibility("hidden"))) const uint64_t iceland_touch_firmware_size = 0;   /* unpacked */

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

static void
sleep_ms(uint32_t ms)
{
	delay_for_interval(ms, NSEC_PER_MSEC);
}

static uint64_t
now_us(void)
{
	uint64_t ns;

	absolutetime_to_nanoseconds(mach_absolute_time(), &ns);
	return ns / 1000;
}

/* ---- pins (TLMM, pinctrl-kaanapali.c) ------------------------------------------------------------------------ */

#define TLMM_PHYS               0x0f100000UL            /* tlmm: pinctrl@f100000 */
#define TLMM_SIZE               0xa0000UL               /* up to gpio159: ours are 48-51 and 158 */
#define PIN_CTL(n)              (tlmm + 0x1000UL * (n))
#define PIN_IO(n)               (tlmm + 0x1000UL * (n) + 0x4)
#define PIN_INTR_CFG(n)         (tlmm + 0x1000UL * (n) + 0x8)
#define PIN_INTR_STATUS(n)      (tlmm + 0x1000UL * (n) + 0xc)
#define CTL_EGPIO_PRESENT       (1u << 11)
#define CTL_EGPIO_ENABLE        (1u << 12)
#define INTR_ENABLE             (1u << 0)
#define INTR_POL_HIGH           (1u << 1)
#define INTR_DETECT_MASK        (3u << 2)
#define INTR_DETECT_RISING      (1u << 2)               /* detection width 2: 1 = positive edge */
#define INTR_RAW_STATUS_EN      (1u << 4)

#define PIN_MISO                48
#define PIN_MOSI                49
#define PIN_CLK                 50
#define PIN_CS                  51
#define PIN_INT                 158
#define FUNC_GPIO               0
#define FUNC_QUP4_SE0           1
#define PULL_NONE               0

static const unsigned our_pins[] = { PIN_MISO, PIN_MOSI, PIN_CLK, PIN_CS, PIN_INT };
static uint32_t found_ctl[5], found_intr_cfg;

static void
pin_config(unsigned pin, unsigned function, unsigned pull, unsigned ma, bool output)
{
	uint32_t v = rd(PIN_CTL(pin)) & ~0x3ffu;

	v |= pull | function << 2 | (ma / 2 - 1) << 6 | (output ? 1u << 9 : 0);
	if (v & CTL_EGPIO_PRESENT) {
		v |= CTL_EGPIO_ENABLE;          /* the pin is the application processor's, as msm_pinmux_set_mux claims it */
	}
	wr(PIN_CTL(pin), v);
}

static inline void
pin_set(unsigned pin, bool high)
{
	wr(PIN_IO(pin), high ? 2 : 0);
}

static inline uint32_t
pin_get(unsigned pin)
{
	return rd(PIN_IO(pin)) & 1;
}

static void
pins_report(const char *when)
{
	say("%s: gpio48 %#x/%u, gpio49 %#x/%u, gpio50 %#x/%u, gpio51 %#x/%u, gpio158 %#x/%u intr %#x status %u\n", when,
	    rd(PIN_CTL(48)), rd(PIN_IO(48)) & 3, rd(PIN_CTL(49)), rd(PIN_IO(49)) & 3, rd(PIN_CTL(50)), rd(PIN_IO(50)) & 3,
	    rd(PIN_CTL(51)), rd(PIN_IO(51)) & 3, rd(PIN_CTL(158)), rd(PIN_IO(158)) & 3, rd(PIN_INTR_CFG(158)),
	    rd(PIN_INTR_STATUS(158)) & 1);
}

/* the SPI pins as GPIOs, the bus idle: chip select high, clock low */
static void
pins_to_gpio(void)
{
	pin_set(PIN_CS, true);
	pin_set(PIN_CLK, false);
	pin_set(PIN_MOSI, false);
	pin_config(PIN_CS, FUNC_GPIO, PULL_NONE, 6, true);
	pin_config(PIN_CLK, FUNC_GPIO, PULL_NONE, 6, true);
	pin_config(PIN_MOSI, FUNC_GPIO, PULL_NONE, 6, true);
	pin_config(PIN_MISO, FUNC_GPIO, PULL_NONE, 6, false);
	/* the interrupt line: a GPIO input, its pull and drive as found */
	wr(PIN_CTL(PIN_INT), found_ctl[4] & ~(0xfu << 2 | 1u << 9));
	(void)rd(PIN_IO(PIN_CS));
}

/* the pins back as they were found (the SPI pins the serial engine's); gpio158's interrupt configuration too, unless the
 * pin is iceirq's (BTT1 icetouch_irq: masked instead, the polled state) */
static void
pins_restore(iceirq_t *irq)
{
	for (unsigned i = 0; i < 5; i++) {
		wr(PIN_CTL(our_pins[i]), found_ctl[i]);
	}
	if (irq != NULL) {
		iceirq_mask(irq);
	} else {
		wr(PIN_INTR_CFG(PIN_INT), found_intr_cfg);
	}
}

/* ---- SPI by hand: mode 0, MSB first ---------------------------------------------------------------------------- */

static void
spi_select(bool on)
{
	if (on) {
		pin_set(PIN_CS, false);
		(void)rd(PIN_IO(PIN_CS));
	} else {
		pin_set(PIN_CS, true);
		(void)rd(PIN_IO(PIN_CS));
	}
}

/*
 * One byte out (and in): data changed while the clock is low, the clock raised, the input sampled, the clock lowered.
 * Each write is read back before the next edge so that the posted writes reach the pins in order.
 */
static uint8_t
spi_byte(uint8_t out, bool want)
{
	uint8_t in = 0;

	for (int bit = 7; bit >= 0; bit--) {
		pin_set(PIN_MOSI, (out >> bit) & 1);
		(void)rd(PIN_IO(PIN_MOSI));
		pin_set(PIN_CLK, true);
		(void)rd(PIN_IO(PIN_CLK));
		if (want) {
			in = (uint8_t)(in << 1 | pin_get(PIN_MISO));
		}
		pin_set(PIN_CLK, false);
		(void)rd(PIN_IO(PIN_CLK));
	}
	return in;
}

/*
 * INST18WA U1, boot-arg icetouch_spirx=1 (code default 0: every byte through spi_byte as before). Method: OnePlus Pad 2 Pro PR #379
 * "split NT36536 GPIO SPI RX/TX paths" (Nt36536.cpp; their touch files are GPL-2.0-only: the method only, written here). A byte
 * the driver only reads does not need MOSI driven: spi_byte writes MOSI and reads it back before every clock, 2 of its 7 pin
 * accesses a bit, to send a 0 that is already on the line. With the word, the data bytes of ctp_read (the len - 1 bytes after
 * the address and the dummy byte) go through spi_byte_rx: MOSI is left where the dummy byte put it (0, which is what the data
 * bytes sent before), the clock is raised and read back (the edge reaches the pin before the sample, as before), MISO is
 * loaded, the clock lowered and read back. 5 pin accesses a bit instead of 7, the same clock edges in the same order.
 * The address and dummy bytes, ctp_write and the firmware download are untouched (the TX side of the PR is not taken: the
 * download's 215 KB is a once-per-boot cost and its MISO load is not read by it). The PR's MISO-anchored pacing (dropping the
 * clock read-back) is NOT taken: that changes the edge timing, which has to be measured on this bus first; the counters below
 * (bytes read the RX way, ctp_read count and time) are the measurement. Values: this file's own pins (PIN_MOSI / PIN_CLK /
 * PIN_MISO), no timing constant added. Line "icetouch_spirx: <0|1>" once, and every 30 s with the status
 * "icetouch_spirx: <0|1> ctp_reads N rx_bytes N mean_ctp_read_us N".
 */
static int spirx_word = -1;
static uint64_t spirx_bytes, spirx_reads, spirx_us;

static bool
spirx_on(void)
{
	if (spirx_word < 0) {
		uint32_t v = 0;

		(void)PE_parse_boot_argn("icetouch_spirx", &v, sizeof(v));
		spirx_word = v == 1;
		say("icetouch_spirx: %d (%s)\n", spirx_word,
		    spirx_word ? "read bytes by a pure-RX loop: MOSI not driven or read back per bit (U1)" : "every byte through spi_byte");
	}
	return spirx_word != 0;
}

static uint8_t
spi_byte_rx(void)
{
	uint8_t in = 0;

	for (int bit = 7; bit >= 0; bit--) {
		pin_set(PIN_CLK, true);
		(void)rd(PIN_IO(PIN_CLK));
		in = (uint8_t)(in << 1 | pin_get(PIN_MISO));
		pin_set(PIN_CLK, false);
		(void)rd(PIN_IO(PIN_CLK));
	}
	return in;
}

/* ---- the chip's SPI protocol (nt36xxx.c) ----------------------------------------------------------------------- */

/*
 * Track B2 (icetouch_geni=1, opt-in default 0): QUP4 SE0 GENI SPI pure PIO/FIFO transport for NT36536 on OPD2513
 * (SM8850P). Zero SMMU / DMA writes (Gunyah EL2 safe); board facts from zhangxucheng018/UniXNU-iceland
 * IcelandTouchBoard.h and FIFO protocol from UniXNU/QcomGeniSpi (BSD-2-Clause-Patent). Falls back cleanly to
 * GPIO bit-bang on any init, clock, or identify failure. State is heap-allocated only when icetouch_geni=1.
 */
#define GTB_GCC_BASE            0x00100000UL
#define GTB_GCC_VOTE_OFF        0x52018u
#define GTB_VOTE_ALL            0x07c00000u     /* wrap4 m_ahb, s_ahb, core, core_2x, s0 */
#define GTB_HALT_M_AHB          0x23548u
#define GTB_HALT_S_AHB          0x2354cu
#define GTB_HALT_CORE           0x23550u
#define GTB_HALT_CORE_2X        0x23564u
#define GTB_HALT_S0             0xa9004u
#define GTB_CBCR_CLK_OFF        (1u << 31)
#define GTB_S0_RCG              0xa9014u
#define GTB_QUP_WRAPPER_PA      0x01ac0000UL
#define GTB_SE_PA               0x01a80000UL
#define GTB_SE_SIZE             0x4000UL

#define GSE_FORCE_DEFAULT       0x20u
#define GSE_OUTPUT_CTRL         0x24u
#define GSE_CGC_CTRL            0x28u
#define GSE_SER_M_CLK_CFG       0x48u
#define GSE_IF_DISABLE_RO       0x64u
#define GSE_FW_REV_RO           0x68u
#define GSE_CLK_SEL             0x7cu
#define GSE_SPI_CPHA            0x224u
#define GSE_SPI_LOOPBACK        0x22cu
#define GSE_SPI_CPOL            0x230u
#define GSE_SPI_DEMUX_INV       0x24cu
#define GSE_SPI_DEMUX_SEL       0x250u
#define GSE_BYTE_GRAN           0x254u
#define GSE_DMA_MODE_EN         0x258u
#define GSE_SPI_TRANS_CFG       0x25cu
#define GSE_TX_PACK0            0x260u
#define GSE_TX_PACK1            0x264u
#define GSE_SPI_WORD_LEN        0x268u
#define GSE_SPI_TX_LEN          0x26cu
#define GSE_SPI_RX_LEN          0x270u
#define GSE_RX_PACK0            0x284u
#define GSE_RX_PACK1            0x288u
#define GSE_M_CMD0              0x600u
#define GSE_M_CMD_CTRL          0x604u
#define GSE_M_IRQ_STATUS        0x610u
#define GSE_M_IRQ_EN            0x614u
#define GSE_M_IRQ_CLEAR         0x618u
#define GSE_S_IRQ_EN            0x644u
#define GSE_S_IRQ_CLEAR         0x648u
#define GSE_TX_FIFO             0x700u
#define GSE_RX_FIFO             0x780u
#define GSE_TX_FIFO_STAT        0x800u
#define GSE_RX_FIFO_STAT        0x804u
#define GSE_TX_WM               0x80cu
#define GSE_RX_WM               0x810u
#define GSE_RX_RFR_WM           0x814u
#define GSE_DMA_TX_IRQ_CLR      0xc44u
#define GSE_DMA_RX_IRQ_CLR      0xd44u
#define GSE_GSI_EVENT_EN        0xe18u
#define GSE_IRQ_EN              0xe1cu
#define GSE_HW_PARAM_0          0xe24u
#define GSE_DMA_GEN_CFG         0xe30u

#define GM_CMD_DONE             (1u << 0)
#define GM_CMD_CANCEL_DONE      (1u << 4)
#define GM_CMD_ABORT_DONE       (1u << 5)
#define GM_RX_WM                (1u << 26)
#define GM_RX_LAST              (1u << 27)
#define GM_TX_WM                (1u << 30)
#define GM_ERRORS               ((1u << 1) | (1u << 2) | (1u << 3) | (1u << 24) | (1u << 25) | (1u << 28) | (1u << 29))

struct geni_touch {
	vm_offset_t gcc_vote, gcc_halt, gcc_s0, wrap, se;
	uint64_t dfs_hz[8];
	uint32_t tx_depth, os, cur_hz, xfers, errs;
	bool active;
};
static struct geni_touch *geni;         /* heap-allocated only when icetouch_geni=1 */

static inline uint32_t
grd(vm_offset_t b, uint32_t o)
{
	uint32_t v = *(volatile uint32_t *)(b + o);
	__asm__ volatile("dsb ld" ::: "memory");
	return v;
}

static inline void
gwr(vm_offset_t b, uint32_t o, uint32_t v)
{
	*(volatile uint32_t *)(b + o) = v;
	__asm__ volatile("dsb st" ::: "memory");
}

static uint64_t
geni_dfs_hz(uint32_t cfg, uint32_t mr, uint32_t nr)
{
	const unsigned src = (cfg >> 8) & 7u, mode = (cfg >> 12) & 3u, hid = cfg & 0x1fu;
	uint64_t rate = src == 0 ? 19200000ULL : src == 1 ? 600000000ULL : src == 6 ? 300000000ULL : 0ULL;

	if (hid != 0u) {
		rate = (rate * 2ULL) / (hid + 1u);
	}
	if (mode != 0u) {
		const uint32_t m = mr & 0xffffu;
		const uint32_t n = ((~nr) & 0xffffu) + m;
		if (n != 0u) {
			rate = (rate * m) / n;
		}
	}
	return rate;
}

static bool
geni_set_hz(struct geni_touch *g, uint32_t target_hz)
{
	unsigned best_l = 0, best_div = 0;
	uint64_t best_hz = 0;

	for (unsigned l = 0; l < 8; l++) {
		const uint64_t f = g->dfs_hz[l];
		if (f == 0) {
			continue;
		}
		uint64_t div = (f + (uint64_t)g->os * target_hz - 1ULL) / ((uint64_t)g->os * target_hz);
		if (div < 1ULL) {
			div = 1ULL;
		}
		if (div > 0xfffULL) {
			continue;
		}
		const uint64_t actual = f / (g->os * div);
		if (actual > target_hz) {
			continue;
		}
		if (best_hz == 0 || actual > best_hz || (actual == best_hz && div < best_div)) {
			best_l = l;
			best_div = (unsigned)div;
			best_hz = actual;
		}
	}
	if (best_hz == 0) {
		return false;
	}
	gwr(g->se, GSE_CLK_SEL, best_l);
	gwr(g->se, GSE_SER_M_CLK_CFG, (best_div << 4) | 1u);
	g->cur_hz = (uint32_t)best_hz;
	return true;
}

static void
geni_recover(struct geni_touch *g)
{
	gwr(g->se, GSE_TX_WM, 0);
	gwr(g->se, GSE_M_CMD_CTRL, 1u << 2);    /* CANCEL */
	for (unsigned i = 0; i < 10000; i++) {
		const uint32_t st = grd(g->se, GSE_M_IRQ_STATUS);
		if (st & (GM_CMD_CANCEL_DONE | GM_CMD_DONE)) {
			gwr(g->se, GSE_M_IRQ_CLEAR, st);
			return;
		}
		delay(1);
	}
	gwr(g->se, GSE_M_CMD_CTRL, 1u << 1);    /* ABORT */
	for (unsigned i = 0; i < 10000; i++) {
		const uint32_t st = grd(g->se, GSE_M_IRQ_STATUS);
		if (st & (GM_CMD_ABORT_DONE | GM_CMD_DONE)) {
			gwr(g->se, GSE_M_IRQ_CLEAR, st);
			return;
		}
		delay(1);
	}
}

/* Single GENI SPI PIO/FIFO segment: tx-only (rx==NULL) or rx-only (tx==NULL), keep_cs=1 asserts CS across next segment */
static bool
geni_spi_seg(struct geni_touch *g, const uint8_t *tx, uint8_t *rx, uint32_t len, bool keep_cs)
{
	if (len == 0 || len > 0xffffffu) {
		return false;
	}
	uint32_t tx_rem = tx != NULL ? len : 0u;
	uint32_t rx_rem = rx != NULL ? len : 0u;
	const uint32_t opcode = (tx != NULL && rx != NULL) ? 3u : (tx != NULL ? 1u : 2u);

	gwr(g->se, GSE_M_IRQ_CLEAR, 0xffffffffu);
	if (tx != NULL) {
		gwr(g->se, GSE_SPI_TX_LEN, len);
	}
	if (rx != NULL) {
		gwr(g->se, GSE_SPI_RX_LEN, len);
	}
	gwr(g->se, GSE_M_CMD0, (opcode << 27) | (keep_cs ? (1u << 2) : 0u));
	if (tx != NULL) {
		gwr(g->se, GSE_TX_WM, 1u);
	}
	for (unsigned poll = 0; poll < 500000u; poll++) {
		const uint32_t st = grd(g->se, GSE_M_IRQ_STATUS);
		if (st != 0u) {
			gwr(g->se, GSE_M_IRQ_CLEAR, st);
		}
		if (st & GM_ERRORS) {
			g->errs++;
			geni_recover(g);
			return false;
		}
		if ((st & (GM_RX_WM | GM_RX_LAST)) && rx_rem != 0u) {
			const uint32_t rfs = grd(g->se, GSE_RX_FIFO_STAT);
			uint32_t bytes = (rfs & 0x1ffffffu) * 4u;
			if (rfs & (1u << 31)) {
				const uint32_t valid = (rfs >> 28) & 7u;
				if (valid != 0u && valid < 4u && bytes >= 4u - valid) {
					bytes -= 4u - valid;
				}
			}
			if (bytes > rx_rem) {
				bytes = rx_rem;
			}
			uint8_t *dst = rx + (len - rx_rem);
			uint32_t i = 0;
			while (i < bytes) {
				const uint32_t w = grd(g->se, GSE_RX_FIFO);
				const uint32_t n = bytes - i < 4u ? bytes - i : 4u;
				for (uint32_t j = 0; j < n; j++) {
					dst[i++] = (uint8_t)(w >> (8u * j));
				}
			}
			rx_rem -= bytes;
		}
		if ((st & GM_TX_WM) && tx_rem != 0u) {
			const uint32_t tx_used = grd(g->se, GSE_TX_FIFO_STAT) & 0x1ffffffu;
			const uint32_t free_words = (tx_used < g->tx_depth) ? (g->tx_depth - tx_used) : 0u;
			uint32_t chunk = free_words * 4u;
			if (chunk > tx_rem) {
				chunk = tx_rem;
			}
			if (chunk != 0u) {
				const uint8_t *src = tx + (len - tx_rem);
				uint32_t i = 0;
				while (i < chunk) {
					uint32_t w = 0;
					const uint32_t n = chunk - i < 4u ? chunk - i : 4u;
					for (uint32_t j = 0; j < n; j++) {
						w |= (uint32_t)src[i++] << (8u * j);
					}
					gwr(g->se, GSE_TX_FIFO, w);
				}
				tx_rem -= chunk;
				if (tx_rem == 0u) {
					gwr(g->se, GSE_TX_WM, 0u);
				}
			}
		}
		if (st & GM_CMD_DONE) {
			while (rx_rem != 0u) {
				const uint32_t rfs = grd(g->se, GSE_RX_FIFO_STAT);
				uint32_t bytes = (rfs & 0x1ffffffu) * 4u;
				if (rfs & (1u << 31)) {
					const uint32_t valid = (rfs >> 28) & 7u;
					if (valid != 0u && valid < 4u && bytes >= 4u - valid) {
						bytes -= 4u - valid;
					}
				}
				if (bytes == 0u) {
					break;
				}
				if (bytes > rx_rem) {
					bytes = rx_rem;
				}
				uint8_t *dst = rx + (len - rx_rem);
				uint32_t i = 0;
				while (i < bytes) {
					const uint32_t w = grd(g->se, GSE_RX_FIFO);
					const uint32_t n = bytes - i < 4u ? bytes - i : 4u;
					for (uint32_t j = 0; j < n; j++) {
						dst[i++] = (uint8_t)(w >> (8u * j));
					}
				}
				rx_rem -= bytes;
			}
			g->xfers++;
			return tx_rem == 0u && rx_rem == 0u;
		}
		delay(1);
	}
	g->errs++;
	geni_recover(g);
	return false;
}

static bool
geni_init_bus(void)
{
	uint32_t want = 0;

	if (!PE_parse_boot_argn("icetouch_geni", &want, sizeof(want)) || want == 0u) {
		return false;
	}
	if (geni == NULL) {
		geni = kalloc_data(sizeof(*geni), Z_WAITOK | Z_ZERO);
		if (geni == NULL) {
			return false;
		}
		geni->gcc_vote = ml_io_map((vm_offset_t)(GTB_GCC_BASE + (GTB_GCC_VOTE_OFF & ~0xfffu)), 0x1000);
		geni->gcc_halt = ml_io_map((vm_offset_t)(GTB_GCC_BASE + (GTB_HALT_M_AHB & ~0xfffu)), 0x1000);
		geni->gcc_s0 = ml_io_map((vm_offset_t)(GTB_GCC_BASE + (GTB_HALT_S0 & ~0xfffu)), 0x1000);
		geni->wrap = ml_io_map((vm_offset_t)GTB_QUP_WRAPPER_PA, 0x1000);
		geni->se = ml_io_map((vm_offset_t)GTB_SE_PA, GTB_SE_SIZE);
	}
	if (geni->gcc_vote == 0 || geni->gcc_halt == 0 || geni->gcc_s0 == 0 || geni->wrap == 0 || geni->se == 0) {
		say("icetouch_geni: MMIO map failed; falling back to bit-bang\n");
		return false;
	}
	const uint32_t voff = GTB_GCC_VOTE_OFF & 0xfffu;
	gwr(geni->gcc_vote, voff, grd(geni->gcc_vote, voff) | GTB_VOTE_ALL);
	bool clk_ok = false;
	for (unsigned t = 0; t < 200u; t++) {
		if ((grd(geni->gcc_s0, GTB_HALT_S0 & 0xfffu) & GTB_CBCR_CLK_OFF) == 0u &&
		    (grd(geni->gcc_halt, GTB_HALT_M_AHB & 0xfffu) & GTB_CBCR_CLK_OFF) == 0u &&
		    (grd(geni->gcc_halt, GTB_HALT_S_AHB & 0xfffu) & GTB_CBCR_CLK_OFF) == 0u &&
		    (grd(geni->gcc_halt, GTB_HALT_CORE & 0xfffu) & GTB_CBCR_CLK_OFF) == 0u &&
		    (grd(geni->gcc_halt, GTB_HALT_CORE_2X & 0xfffu) & GTB_CBCR_CLK_OFF) == 0u) {
			clk_ok = true;
			break;
		}
		delay(20);
	}
	if (!clk_ok) {
		say("icetouch_geni: QUP4 clocks did not unhalt; falling back to bit-bang\n");
		return false;
	}
	const uint32_t rcg = GTB_S0_RCG & 0xfffu;
	for (unsigned l = 0; l < 8u; l++) {
		geni->dfs_hz[l] = geni_dfs_hz(grd(geni->gcc_s0, rcg + 0x1cu + 4u * l),
		    grd(geni->gcc_s0, rcg + 0x5cu + 4u * l), grd(geni->gcc_s0, rcg + 0x9cu + 4u * l));
	}
	/* Claim APPS TLMM ownership and mux GPIO 48..51 to QUP4 SE0 */
	pin_config(PIN_MISO, FUNC_QUP4_SE0, PULL_NONE, 6, false);
	pin_config(PIN_MOSI, FUNC_QUP4_SE0, PULL_NONE, 6, false);
	pin_config(PIN_CLK, FUNC_QUP4_SE0, PULL_NONE, 6, false);
	pin_config(PIN_CS, FUNC_QUP4_SE0, PULL_NONE, 6, false);
	wr(PIN_CTL(PIN_INT), found_ctl[4] & ~(0xfu << 2 | 1u << 9));

	const uint32_t fw_rev = grd(geni->se, GSE_FW_REV_RO);
	const uint32_t proto = (fw_rev >> 8) & 0xffu;
	const uint32_t qup_ver = grd(geni->wrap, 0x4u);
	const uint32_t hwp0 = grd(geni->se, GSE_HW_PARAM_0);
	const uint32_t maj = qup_ver >> 28, min = (qup_ver >> 16) & 0xfffu;
	const uint32_t dmask = ((maj == 3u && min >= 10u) || maj > 3u) ? 0xff0000u : 0x3f0000u;
	geni->tx_depth = (hwp0 & dmask) >> 16;
	const uint32_t fwidth = (hwp0 >> 24) & 0x3fu;
	geni->os = (maj == 1u && min == 0u) ? 2u : 1u;
	if (proto != 1u || geni->tx_depth < 4u || fwidth != 32u) {
		say("icetouch_geni: unsupported SE (proto=%u fifo=%ux%u qup=%#x); falling back\n",
		    proto, geni->tx_depth, fwidth, qup_ver);
		return false;
	}
	/* Pure PIO/FIFO mode, polled (SE_IRQ_EN=0 so GIC never sees an unhandled SE IRQ) */
	gwr(geni->se, GSE_GSI_EVENT_EN, 0u);
	gwr(geni->se, GSE_M_IRQ_CLEAR, 0xffffffffu);
	gwr(geni->se, GSE_S_IRQ_CLEAR, 0xffffffffu);
	gwr(geni->se, GSE_DMA_TX_IRQ_CLR, 0xffffffffu);
	gwr(geni->se, GSE_DMA_RX_IRQ_CLR, 0xffffffffu);
	gwr(geni->se, GSE_CGC_CTRL, grd(geni->se, GSE_CGC_CTRL) | 0x7fu);
	gwr(geni->se, GSE_DMA_GEN_CFG, grd(geni->se, GSE_DMA_GEN_CFG) | 0xfu);
	gwr(geni->se, GSE_OUTPUT_CTRL, 0x7fu);
	gwr(geni->se, GSE_FORCE_DEFAULT, 1u);
	gwr(geni->se, GSE_DMA_MODE_EN, grd(geni->se, GSE_DMA_MODE_EN) & ~1u);
	gwr(geni->se, GSE_RX_WM, geni->tx_depth - 3u);
	gwr(geni->se, GSE_RX_RFR_WM, geni->tx_depth - 2u);
	gwr(geni->se, GSE_M_IRQ_EN, GM_CMD_DONE | GM_TX_WM | GM_RX_WM | GM_RX_LAST | GM_ERRORS);
	gwr(geni->se, GSE_S_IRQ_EN, 0u);
	gwr(geni->se, GSE_SPI_LOOPBACK, 0u);
	gwr(geni->se, GSE_SPI_DEMUX_SEL, 0u);
	gwr(geni->se, GSE_SPI_CPHA, 0u);
	gwr(geni->se, GSE_SPI_CPOL, 0u);
	gwr(geni->se, GSE_SPI_DEMUX_INV, 0u);
	gwr(geni->se, GSE_SPI_TRANS_CFG, grd(geni->se, GSE_SPI_TRANS_CFG) & ~(1u << 1));
	/* 8-bit MSB-first, 4 bytes per 32-bit FIFO word */
	const uint32_t p0 = ((7u << 5) | (1u << 4) | (7u << 1)) | (((15u << 5) | (1u << 4) | (7u << 1)) << 10);
	const uint32_t p1 = ((23u << 5) | (1u << 4) | (7u << 1)) | (((31u << 5) | (1u << 4) | (7u << 1) | 1u) << 10);
	gwr(geni->se, GSE_TX_PACK0, p0);
	gwr(geni->se, GSE_TX_PACK1, p1);
	gwr(geni->se, GSE_RX_PACK0, p0);
	gwr(geni->se, GSE_RX_PACK1, p1);
	gwr(geni->se, GSE_BYTE_GRAN, 0u);
	gwr(geni->se, GSE_SPI_WORD_LEN, 8u - 4u);
	gwr(geni->se, GSE_IRQ_EN, 0u);
	if (!geni_set_hz(geni, 4000000u)) {
		say("icetouch_geni: clock setup failed; falling back to bit-bang\n");
		return false;
	}
	geni->active = true;
	say("icetouch_geni: QUP4 SE0 PIO/FIFO active (qup=%#x fifo=%u hz=%u)\n", qup_ver, geni->tx_depth, geni->cur_hz);
	return true;
}

/*
 * CTP_SPI_WRITE: buf[0] | 0x80, then buf[1..len-1]. CTP_SPI_READ: buf[0] & 0x7f, a dummy byte, and len - 1 bytes
 * into buf[1..] (Linux's transfer is len + 1 bytes, the data from rbuf[2]).
 */
static void
ctp_write(const uint8_t *buf, uint32_t len)
{
	if (geni != NULL && geni->active && len > 0u) {
		uint8_t cmd = buf[0] | 0x80u;
		if (len == 1u) {
			(void)geni_spi_seg(geni, &cmd, NULL, 1u, false);
		} else if (geni_spi_seg(geni, &cmd, NULL, 1u, true)) {
			(void)geni_spi_seg(geni, buf + 1, NULL, len - 1u, false);
		}
		return;
	}
	spi_select(true);
	spi_byte(buf[0] | 0x80, false);
	for (uint32_t i = 1; i < len; i++) {
		spi_byte(buf[i], false);
	}
	spi_select(false);
}

static void
ctp_read(uint8_t *buf, uint32_t len)
{
	const bool rx = spirx_on();
	uint64_t t0 = now_us();

	if (geni != NULL && geni->active && len > 0u) {
		uint8_t hdr[2] = { (uint8_t)(buf[0] & 0x7fu), 0u };
		if (len == 1u) {
			(void)geni_spi_seg(geni, hdr, NULL, 2u, false);
		} else if (geni_spi_seg(geni, hdr, NULL, 2u, true)) {
			(void)geni_spi_seg(geni, NULL, buf + 1, len - 1u, false);
		}
		spirx_reads++;
		spirx_us += now_us() - t0;
		return;
	}
	spi_select(true);
	spi_byte(buf[0] & 0x7f, false);
	spi_byte(0, false);
	for (uint32_t i = 1; i < len; i++) {
		buf[i] = rx ? spi_byte_rx() : spi_byte(0, true);
	}
	spi_select(false);
	spirx_reads++;
	spirx_us += now_us() - t0;
	if (rx && len > 1) {
		if (spirx_bytes == 0) {
			say("icetouch_spirx: first pure-RX read of %u bytes\n", len - 1);
		}
		spirx_bytes += len - 1;
	}
}

static void
nvt_set_page(uint32_t addr)
{
	uint8_t buf[3] = { 0xff, (uint8_t)(addr >> 15), (uint8_t)(addr >> 7) };

	ctp_write(buf, 3);
}

static void
nvt_write_addr(uint32_t addr, uint8_t data)
{
	uint8_t buf[2] = { (uint8_t)(addr & 0x7f), data };

	nvt_set_page(addr);
	ctp_write(buf, 2);
}

/* nt36xxx_mem_map.h: NT36536 (single and cascade maps agree on all of these), hw_reg_addr_info, NT36532_hw_info */
#define ENG_RST_ADDR            0x7fff80
#define CHIP_VER_TRIM_ADDR      0x1fb104
#define SWRST_SIF_ADDR          0x1fb43e
#define ENB_CASC_ADDR           0x1fb12c        /* bit 0: single chip */
#define EVENT_BUF_ADDR          0x130900
#define BOOT_RDY_ADDR           0x1fb50d
#define TX_AUTO_COPY_EN         0x1fc825
#define ILM_DES_ADDR            0x1fcc30
#define ILM_LENGTH_ADDR         0x1fcc34
#define G_ILM_CHECKSUM_ADDR     0x1fcc38
#define DLM_DES_ADDR            0x1fcc40
#define DLM_LENGTH_ADDR         0x1fcc44
#define G_DLM_CHECKSUM_ADDR     0x1fcc48
#define R_ILM_CHECKSUM_ADDR     0x1fcc7c
#define R_DLM_CHECKSUM_ADDR     0x1fcc80
#define BLD_ILM_DLM_CRC_ADDR    0x1fb532
#define HISTORY_SINGLE          0x12cb2c
#define HISTORY_CASCADE         0x124d7c

#define EVENT_MAP_HOST_CMD      0x50
#define EVENT_MAP_HANDSHAKING   0x51
#define EVENT_MAP_RESET_COMPLETE 0x60
#define EVENT_MAP_FWINFO        0x78
#define RESET_STATE_INIT        0xa0
#define RESET_STATE_REK         0xa1
#define RESET_STATE_MAX         0xaf

#define TOUCH_MAX_FINGER_NUM    10
#define NVT_TRANSFER_LEN        (63 * 1024)
#define FW_NAME                 "novatek_nt36536_fw.bin"

static bool cascade;
static uint16_t abs_x_max = 33920, abs_y_max = 24000;  /* TOUCH_DEFAULT_MAX_WIDTH / _HEIGHT, until the chip says */

static void
nvt_bootloader_reset(void)
{
	nvt_write_addr(SWRST_SIF_ADDR, 0x69);
	sleep_ms(5);
}

/* nvt_ts_check_chip_ver_trim with hw_reg_addr_info; only the NT36536 entries of trim_id_table are this tablet's */
static bool
nvt_identify(void)
{
	static const struct {
		uint8_t id[6], mask[6];
	} nt36536[] = {
		{ { 0x14, 0xff, 0xff, 0x23, 0x65, 0x03 }, { 1, 0, 0, 1, 1, 1 } },
		{ { 0x15, 0x0e, 0xff, 0x23, 0x65, 0x03 }, { 1, 1, 0, 1, 1, 1 } },
	};
	uint8_t buf[8];

	for (int retry = 0; retry < 5; retry++) {
		nvt_bootloader_reset();
		nvt_set_page(CHIP_VER_TRIM_ADDR);
		bzero(buf, sizeof(buf));
		buf[0] = CHIP_VER_TRIM_ADDR & 0x7f;
		ctp_write(buf, 7);
		bzero(buf, sizeof(buf));
		buf[0] = CHIP_VER_TRIM_ADDR & 0x7f;
		ctp_read(buf, 7);
		say("trim id (try %d): %02x %02x %02x %02x %02x %02x\n", retry, buf[1], buf[2], buf[3], buf[4], buf[5], buf[6]);
		for (unsigned t = 0; t < sizeof(nt36536) / sizeof(nt36536[0]); t++) {
			unsigned i;

			for (i = 0; i < 6; i++) {
				if (nt36536[t].mask[i] && buf[i + 1] != nt36536[t].id[i]) {
					break;
				}
			}
			if (i == 6) {
				uint8_t casc[2] = { ENB_CASC_ADDR & 0x7f, 0 };

				nvt_set_page(ENB_CASC_ADDR);
				ctp_read(casc, 2);
				cascade = !(casc[1] & 1);
				say("NT36536 (table entry %u), %s chip (ENB_CASC %#x)\n", t, cascade ? "cascade" : "single", casc[1]);
				return true;
			}
		}
		sleep_ms(10);
	}
	return false;
}

/* ---- the firmware download (nt36xxx_fw_update.c, the hw_crc path) ----------------------------------------------- */

#define FLASH_SECTOR_SIZE       4096
#define MAX_PARTITIONS          32

static const uint8_t *fw;
static uint64_t fw_size;
static uint32_t fw_need_write_size;
static struct {
	uint32_t bin, sram, size, crc;
} part[MAX_PARTITIONS];
static uint32_t partitions;
static bool cascade_2nd_header;

static uint32_t
word_at(uint64_t at)
{
	if (at + 4 > fw_size) {
		return 0;
	}
	return fw[at] | fw[at + 1] << 8 | fw[at + 2] << 16 | (uint32_t)fw[at + 3] << 24;
}

/* Crc32 of nt36xxx_fw_update.c: (len + 4) / 4 little-endian words, polynomial 0x04c11db7, MSB first */
static uint32_t
crc32_words(uint64_t at, uint32_t len)
{
	uint32_t c = 0xffffffff;

	len = (len + 4) / 4;
	for (uint32_t i = 0; i < len; i++) {
		c ^= word_at(at + 4ull * i);
		for (int j = 0; j < 32; j++) {
			c = (c & 0x80000000u) ? (c << 1) ^ 0x04c11db7u : c << 1;
		}
	}
	return c;
}

static bool
fw_check_and_parse(void)
{
	uint32_t pos, end, info_sec_num = 0, ovly_sec_num, ilm_dlm_num = 2;
	bool find_bin_header = false;

	/* nvt_get_fw_need_write_size: the last 4 KB sector ending in "NVT" or "MOD" */
	fw_need_write_size = 0;
	for (uint64_t i = fw_size / FLASH_SECTOR_SIZE; i > 0; i--) {
		const uint8_t *flag = fw + i * FLASH_SECTOR_SIZE - 3;

		if (memcmp(flag, "NVT", 3) == 0 || memcmp(flag, "MOD", 3) == 0) {
			fw_need_write_size = (uint32_t)(i * FLASH_SECTOR_SIZE);
			break;
		}
	}
	if (fw_need_write_size == 0) {
		say("firmware: no end flag NVT / MOD\n");
		return false;
	}
	if ((uint8_t)(fw[fw_need_write_size - FLASH_SECTOR_SIZE] + fw[fw_need_write_size - FLASH_SECTOR_SIZE + 1]) != 0xff) {
		say("firmware: FW_VER %#x + FW_VER_BAR %#x is not 0xff\n", fw[fw_need_write_size - FLASH_SECTOR_SIZE],
		    fw[fw_need_write_size - FLASH_SECTOR_SIZE + 1]);
		return false;
	}

	/* nvt_bin_header_parser */
	end = word_at(0);
	for (pos = 0x30; pos < end; pos += 0x10) {
		if (word_at(pos + 4) != 0 && word_at(pos + 8) == 0) {
			end = pos + 0x10;
			break;
		}
	}
	for (pos = 0x30; pos < end; pos += 0x10) {
		info_sec_num++;
	}
	cascade_2nd_header = (fw[0x20] & 0x02) != 0;
	if (cascade_2nd_header) {
		info_sec_num++;
		end *= 2;
	}
	ovly_sec_num = (fw[0x28] & 0x10) ? (fw[0x28] & 0x0f) : 0;
	partitions = ilm_dlm_num + ovly_sec_num + info_sec_num;
	if (partitions > MAX_PARTITIONS) {
		say("firmware: %u partitions: too many\n", partitions);
		return false;
	}
	for (uint32_t list = 0; list < partitions; list++) {
		if (list < ilm_dlm_num) {
			part[list].bin = word_at(0 + list * 12);
			part[list].sram = word_at(4 + list * 12);
			part[list].size = word_at(8 + list * 12);
			part[list].crc = crc32_words(part[list].bin, part[list].size);
		} else {
			if (list < ilm_dlm_num + info_sec_num) {
				if (!find_bin_header) {
					pos = 0x30 + 0x10 * (list - ilm_dlm_num);
				} else if (cascade_2nd_header) {
					pos = end - 0x10;
				}
			} else {
				pos = part[1].bin + 0x10 * (list - ilm_dlm_num - info_sec_num);
			}
			part[list].sram = word_at(pos);
			part[list].size = word_at(pos + 4);
			part[list].bin = word_at(pos + 8);
			part[list].crc = word_at(pos + 12);
			if (list < ilm_dlm_num + info_sec_num && part[list].bin < end && part[list].size != 0) {
				find_bin_header = true;
			}
		}
		if ((uint64_t)part[list].bin + part[list].size > fw_size) {
			say("firmware: partition %u (%#x + %#x) beyond the file's %llu bytes\n", list, part[list].bin,
			    part[list].size, fw_size);
			return false;
		}
	}
	say("firmware: %llu bytes, write size %#x, version %#x, %u partitions (%u info, %u overlay), cascade header %u; "
	    "ILM %#x+%#x -> %#x crc %#x, DLM %#x+%#x -> %#x crc %#x\n", fw_size, fw_need_write_size,
	    fw[fw_need_write_size - FLASH_SECTOR_SIZE], partitions, info_sec_num, ovly_sec_num, cascade_2nd_header,
	    part[0].bin, part[0].size, part[0].sram, part[0].crc, part[1].bin, part[1].size, part[1].sram, part[1].crc);
	return true;
}

/* nvt_set_bld_crc_bank, CRC banks of 3 bytes (HWCRC_LEN_3Bytes) */
static void
set_crc_bank(uint32_t des, uint32_t sram, uint32_t length_addr, uint32_t size, uint32_t g_checksum, uint32_t crc)
{
	uint8_t b[5];

	nvt_set_page(des);
	b[0] = des & 0x7f; b[1] = (uint8_t)sram; b[2] = (uint8_t)(sram >> 8); b[3] = (uint8_t)(sram >> 16);
	ctp_write(b, 4);
	b[0] = length_addr & 0x7f; b[1] = (uint8_t)size; b[2] = (uint8_t)(size >> 8); b[3] = (uint8_t)(size >> 16);
	ctp_write(b, 4);
	b[0] = g_checksum & 0x7f; b[1] = (uint8_t)crc; b[2] = (uint8_t)(crc >> 8); b[3] = (uint8_t)(crc >> 16);
	b[4] = (uint8_t)(crc >> 24);
	ctp_write(b, 5);
}

/* nvt_write_sram: chunks of NVT_TRANSFER_LEN, each "set page" and then offset byte + data in one selection */
static void
write_sram(uint32_t sram, uint32_t size, uint32_t bin)
{
	while (size > 0) {
		uint32_t len = size < NVT_TRANSFER_LEN ? size : NVT_TRANSFER_LEN;

		nvt_set_page(sram);
		if (geni != NULL && geni->active) {
			uint8_t cmd = (uint8_t)((sram & 0x7fu) | 0x80u);
			if (bin + len <= fw_size) {
				if (geni_spi_seg(geni, &cmd, NULL, 1u, true)) {
					(void)geni_spi_seg(geni, fw + bin, NULL, len, false);
				}
			} else {
				uint8_t z = 0;
				(void)geni_spi_seg(geni, &cmd, NULL, 1u, true);
				for (uint32_t i = 0; i < len; i++) {
					const uint8_t b = bin + i < fw_size ? fw[bin + i] : z;
					(void)geni_spi_seg(geni, &b, NULL, 1u, i + 1 < len);
				}
			}
		} else {
			spi_select(true);
			spi_byte((sram & 0x7f) | 0x80, false);
			for (uint32_t i = 0; i < len; i++) {
				spi_byte(bin + i < fw_size ? fw[bin + i] : 0, false);
			}
			spi_select(false);
		}
		sram += len;
		bin += len;
		size -= len;
	}
}

static int
check_reset_state(uint8_t state, int retries, uint8_t *seen)
{
	uint8_t buf[6];

	nvt_set_page(EVENT_BUF_ADDR);
	for (int i = 0;; i++) {
		bzero(buf, sizeof(buf));
		buf[0] = EVENT_MAP_RESET_COMPLETE;
		ctp_read(buf, 6);
		*seen = buf[1];
		if (buf[1] >= state && buf[1] <= RESET_STATE_MAX) {
			return i;
		}
		if (i >= retries) {
			return -1;
		}
		sleep_ms(10);
	}
}

static void
read_bld_crc(void)
{
	uint8_t b[5] = { BLD_ILM_DLM_CRC_ADDR & 0x7f };
	uint32_t g[2], r[2];
	static const uint32_t ga[2] = { G_ILM_CHECKSUM_ADDR, G_DLM_CHECKSUM_ADDR }, ra[2] = { R_ILM_CHECKSUM_ADDR,
		                                                                              R_DLM_CHECKSUM_ADDR };

	nvt_set_page(BLD_ILM_DLM_CRC_ADDR);
	ctp_read(b, 2);
	say("CRC flags %#x (done %u, ilm %u, dlm %u)\n", b[1], (b[1] >> 2) & 1, b[1] & 1, (b[1] >> 1) & 1);
	for (int k = 0; k < 2; k++) {
		nvt_set_page(ga[k]);
		bzero(b, sizeof(b)); b[0] = ga[k] & 0x7f;
		ctp_read(b, 5);
		g[k] = b[1] | b[2] << 8 | b[3] << 16 | (uint32_t)b[4] << 24;
		nvt_set_page(ra[k]);
		bzero(b, sizeof(b)); b[0] = ra[k] & 0x7f;
		ctp_read(b, 5);
		r[k] = b[1] | b[2] << 8 | b[3] << 16 | (uint32_t)b[4] << 24;
	}
	say("CRC: ILM bin %#x golden %#x result %#x; DLM bin %#x golden %#x result %#x\n", part[0].crc, g[0], r[0],
	    part[1].crc, g[1], r[1]);
}

static void
read_history(void)
{
	uint32_t addr = cascade ? HISTORY_CASCADE : HISTORY_SINGLE;
	uint8_t b[65] = { (uint8_t)(addr & 0x7f) };

	nvt_set_page(addr);
	ctp_read(b, 65);
	say("fw history %#x: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n", addr,
	    b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15], b[16]);
	nvt_set_page(EVENT_BUF_ADDR);
}

/* nvt_download_firmware_hw_crc, then nvt_get_fw_info and (as nvt_ts_resume) the wait for the baseline */
static bool
nvt_download(void)
{
	for (int retry = 0; retry < 3; retry++) {
		uint64_t t0 = now_us(), t1;
		uint64_t bytes = 0;
		uint8_t state = 0;
		int tries;

		nvt_bootloader_reset();
		set_crc_bank(ILM_DES_ADDR, part[0].sram, ILM_LENGTH_ADDR, part[0].size, G_ILM_CHECKSUM_ADDR, part[0].crc);
		set_crc_bank(DLM_DES_ADDR, part[1].sram, DLM_LENGTH_ADDR, part[1].size, G_DLM_CHECKSUM_ADDR, part[1].crc);
		if (cascade_2nd_header) {
			nvt_write_addr(TX_AUTO_COPY_EN, 0x56);  /* nvt_tx_auto_copy_mode, CHECK_TX_AUTO_COPY_EN */
		}
		for (uint32_t list = 0; list < partitions; list++) {
			if (part[list].size == 0) {
				continue;
			}
			write_sram(part[list].sram, part[list].size + 1, part[list].bin);   /* (size + 1, as Linux) */
			bytes += part[list].size + 1;
		}
		t1 = now_us();
		say("download %d: %llu bytes in %llu ms (%llu KB/s)\n", retry, bytes, (t1 - t0) / 1000,
		    t1 > t0 ? bytes * 1000 / (t1 - t0) : 0);
		if (cascade_2nd_header) {
			uint8_t b[2];
			int i;

			for (i = 0; i < 200; i++) {
				nvt_set_page(TX_AUTO_COPY_EN);
				b[0] = TX_AUTO_COPY_EN & 0x7f;
				b[1] = 0xff;
				ctp_read(b, 2);
				if (b[1] == 0) {
					break;
				}
				sleep_ms(1);
			}
			if (i == 200) {
				say("auto copy does not finish (%#x)\n", b[1]);
				if (geni != NULL && geni->active) {
					geni_recover(geni);
					if (retry >= 1) {
						say("icetouch_geni: download failed over GENI; falling back to bit-bang\n");
						geni->active = false;
						pins_to_gpio();
					}
				}
				continue;
			}
		}
		/* nvt_fw_crc_enable: clear the reset status, host command 0xae */
		{
			uint8_t clear[7] = { EVENT_MAP_RESET_COMPLETE, 0, 0, 0, 0, 0, 0 }, crc_on[3] = { EVENT_MAP_HOST_CMD, 0xae, 0 };

			nvt_set_page(EVENT_BUF_ADDR);
			ctp_write(clear, 7);
			ctp_write(crc_on, 3);
		}
		nvt_write_addr(BOOT_RDY_ADDR, 1);       /* nvt_boot_ready */
		sleep_ms(5);
		tries = check_reset_state(RESET_STATE_INIT, 10, &state);
		if (tries < 0) {
			say("download %d: the firmware does not start (reset state %#x)\n", retry, state);
			read_bld_crc();
			if (geni != NULL && geni->active) {
				geni_recover(geni);
				if (retry >= 1) {
					say("icetouch_geni: download failed over GENI; falling back to bit-bang\n");
					geni->active = false;
					pins_to_gpio();
				}
			}
			continue;
		}
		say("download %d: the firmware runs (reset state %#x after %d looks)\n", retry, state, tries);
		tries = check_reset_state(RESET_STATE_REK, 50, &state);
		say("baseline %s (reset state %#x)\n", tries >= 0 ? "ready" : "NOT ready after 500 ms", state);
		return true;
	}
	return false;
}

static bool
nvt_fw_info(void)
{
	uint8_t b[39];

	for (int retry = 0; retry < 4; retry++) {
		nvt_set_page(EVENT_BUF_ADDR);
		bzero(b, sizeof(b));
		b[0] = EVENT_MAP_FWINFO;
		ctp_read(b, 39);
		if ((uint8_t)(b[1] + b[2]) == 0xff) {
			abs_x_max = (uint16_t)(b[5] << 8 | b[6]);
			abs_y_max = (uint16_t)(b[7] << 8 | b[8]);
			say("fw info: version %#x, type %#x, PID %#06x, %u x %u sensors, axes %u x %u\n", b[1], b[14],
			    b[36] << 8 | b[35], b[3], b[4], abs_x_max, abs_y_max);
			if (abs_x_max == 0 || abs_y_max == 0) {
				abs_x_max = 33920;
				abs_y_max = 24000;
			}
			return true;
		}
		say("fw info broken: version %#x, ~version %#x\n", b[1], b[2]);
	}
	return false;
}

/* S12-017: the firmware info's version byte and its complement agree (what nvt_fw_info checks), three tries, nothing else touched */
static bool
nvt_fw_ok(void)
{
	uint8_t b[39];

	for (int retry = 0; retry < 3; retry++) {
		nvt_set_page(EVENT_BUF_ADDR);
		bzero(b, sizeof(b));
		b[0] = EVENT_MAP_FWINFO;
		ctp_read(b, 39);
		if ((uint8_t)(b[1] + b[2]) == 0xff) {
			return true;
		}
		sleep_ms(5);
	}
	return false;
}

/*
 * The custom host command of the doze class (NvtProtocol.c:330-340, the same protocol our own Linux tree's nt36xxx.h
 * declares as nvt_set_custom_cmd): five bytes {0xbf, cmd, 0x00, value lo, value hi} written at the event page's
 * host-command offset, then the status byte there read back until it is 0 (five tries, 20 ms apart). The doze mode
 * is cmd 0x01, value 0x02 - ShengNovatekTouch sends exactly that pair after the download and again after three
 * seconds without a finger, and on their hardware the thread then has no CPU time.
 */
static int
nvt_custom_cmd(uint8_t cmd, uint16_t value)
{
	uint8_t b[6] = { EVENT_MAP_HOST_CMD, 0xbf, cmd, 0x00, (uint8_t)value, (uint8_t)(value >> 8) };
	int i;

	sleep_ms(35);
	for (i = 0; i < 5; i++) {
		nvt_set_page(EVENT_BUF_ADDR);
		ctp_write(b, 6);
		sleep_ms(20);
		b[0] = EVENT_MAP_HOST_CMD;
		bzero(b + 1, 5);
		nvt_set_page(EVENT_BUF_ADDR);
		ctp_read(b, 2);
		if (b[1] == 0) {
			return 0;
		}
	}
	return -1;
}

/* ---- reports --------------------------------------------------------------------------------------------------- */

static uint32_t rotate, flip, trace = 4;
static struct tnoise noise;	/* HM-17 icetouch_noise: report-level noise isolation, zeroed */
static uint32_t noise_on;	/* icetouch_noise=1, read once in the thread (default 0 in code) */
static unsigned noise_iso_lines, noise_clean_lines;	/* HM-17: the first 12 lines of each transition kind */
static unsigned noise_shown;	/* HM-17: frames_fing of the last noise statistics line */
/*
 * INST18W12 K08 (port plan pr-port-2026-12-18), ShengNovatekTouch 6c307268 (lmj, Apache-2.0: methods with credit, no code
 * copied), taken to our NT36536 finger report (event layout, 10 slots, 60 x 40 nodes: Linux a2e1ea44
 * drivers/input/touchscreen/nt36536/nt36xxx.{c,h}, GPL facts only):
 *   icetouch_cm (code default 1; =0: HM-17's count test only): the noise isolation also needs a panel-wide span (see
 *     hakios_iceland_touch_noise.h tnoise_frame).
 *   icetouch_heal (code default 1; =0 off; =2 TEST: one heal forced after 10 s idle, like icetouchrl=2): sheng's auto-heal.
 *     An abnormal report is one no hand makes: all TOUCH_MAX_FINGER_NUM slots carry a contact (sheng's "all slots full";
 *     his node-delta criteria need the raw matrix our driver never reads). HEAL_FRAMES (sheng's NVT_HEAL_FRAMES 60) in a row
 *     lift every contact and rebuild the reference -- on our chip the reference lives in its firmware, so the rebuild is
 *     the proven icetouchrl recovery (ENG reset, identify, firmware download, REK wait), done in the thread.
 *   Not taken: the 64-byte THP peek and the 0x1d stylus-frame filter (no THP frames in report mode; the owner has no pen).
 */
#define HEAL_FRAMES 60u
static uint32_t heal_on;		/* icetouch_heal, read once in the thread */
static uint32_t cm_on;			/* icetouch_cm, read once in the thread */
static unsigned heal_run;		/* consecutive abnormal reports */
static bool heal_due;			/* read_report -> the thread: rebuild now */
static uint64_t heal_first_us;		/* the first abnormal report of the run */
static bool down[TOUCH_MAX_FINGER_NUM + 1];
static uint32_t last_x[TOUCH_MAX_FINGER_NUM + 1], last_y[TOUCH_MAX_FINGER_NUM + 1];
static struct {
	unsigned reads, reports, edges, handshakes, wdt, recoveries, bad, posted, downs, ups, pointer, frames;
	unsigned rebases;              /* icetouch_rebase: idle baseline looks (w8-gains) */
	unsigned shorts, tails, tailchk, tailmiss;      /* S12-015 icetouch_short */
	uint64_t rd_us;                /* S12-015: microseconds spent in the SPI read of read_report, all reads */
	uint32_t lx, ly, dx, dy;
} seen;
#if defined(XNU_TARGET_OS_OSX)
static int pointer_slot = -1;           /* the finger that is the HID pointer, from its landing to its lift */
#endif

/*
 * Linux's position -> the display's, 0..65535 each. Linux's frame (x along the panel's 3392-pixel side, y along its
 * 2400) is the boot framebuffer's that MiniIOMobileFramebuffer draws into (ABL's scan-out): framebuffer column = x,
 * row = y. Measured in run ipad6 (30 Oct): swipes up from the bottom middle of the upright fbrotate=270 picture began
 * at chip x ~33700, y ~12200 and went to smaller x; with the 180-degree turn that run ipad4's single tap had suggested
 * (taken with the tablet held another way than assumed) unlocking took a swipe down. Then rotateRow's turn is undone
 * (270: column = upright y, row = 1 - upright x; 180: both reversed).
 */
static void
to_display(uint32_t lx, uint32_t ly, uint32_t *x, uint32_t *y)
{
	uint64_t c = (uint64_t)lx * 65535 / (abs_x_max - 1), r = (uint64_t)ly * 65535 / (abs_y_max - 1);
	uint64_t ux, uy;

	if (c > 65535) {
		c = 65535;
	}
	if (r > 65535) {
		r = 65535;
	}
	/* (c: framebuffer column, 0 = its left edge; r: its row, 0 = its top) */
	if (rotate == 270) {
		ux = 65535 - r;
		uy = c;
	} else if (rotate == 90) {
		ux = r;
		uy = 65535 - c;
	} else if (rotate == 180) {
		ux = 65535 - c;
		uy = 65535 - r;
	} else {
		ux = c;
		uy = r;
	}
	if (flip & 1) {
		ux = 65535 - ux;
	}
	if (flip & 2) {
		uy = 65535 - uy;
	}
	if (flip & 4) {
		uint64_t t = ux;

		ux = uy;
		uy = t;
	}
	*x = (uint32_t)ux;
	*y = (uint32_t)uy;
}

static uint32_t coal_db;                /* icetouch_coal=<deadband> (UniXNU #441): drop static move jitter */

static void
post(unsigned slot, bool touching, uint32_t lx, uint32_t ly)
{
	if (touching) {
		uint32_t x, y;

		to_display(lx, ly, &x, &y);
		/* UniXNU #441 TouchCoalesce: deliver down/up immediately; drop stationary move micro-jitter */
		if (down[slot] && coal_db != 0u) {
			const uint32_t dx = x > last_x[slot] ? x - last_x[slot] : last_x[slot] - x;
			const uint32_t dy = y > last_y[slot] ? y - last_y[slot] : last_y[slot] - y;
			if (dx <= coal_db && dy <= coal_db) {
				return;
			}
		}
		/* every touch-down (up to 400), and the first 12 events of any kind */
		if ((!down[slot] && seen.downs++ < 400) || seen.posted < 12) {
			say("%s %u %s at %u, %u (chip %u, %u)\n", "finger", slot,
			    down[slot] ? "moves" : "down", x, y, lx, ly);
		}
		seen.posted++;
		seen.lx = lx; seen.ly = ly; seen.dx = x; seen.dy = y;
#if defined(XNU_TARGET_OS_OSX)
		/* the pointer's range is 0..32767; a landing first moves the pointer there, then presses button 1 */
		if (!dig_on && pointer_slot < 0 && !down[slot]) {
			pointer_slot = (int)slot;
			iceland_hid_pointer(0, x >> 1, y >> 1);
		}
		if (!dig_on && pointer_slot == (int)slot) {
			iceland_hid_pointer(1, x >> 1, y >> 1);
			seen.pointer++;
		}
#endif
		redwood_touch_post(down[slot] ? REDWOOD_TOUCH_MOVE : REDWOOD_TOUCH_DOWN, slot, x, y);
		last_x[slot] = x;
		last_y[slot] = y;
		down[slot] = true;
	} else if (down[slot]) {
		if (seen.ups++ < 400) {
			say("finger %u up at %u, %u\n", slot, last_x[slot], last_y[slot]);
		}
#if defined(XNU_TARGET_OS_OSX)
		if (pointer_slot == (int)slot) {
			iceland_hid_pointer(0, last_x[slot] >> 1, last_y[slot] >> 1);
			pointer_slot = -1;
		}
#endif
		redwood_touch_post(REDWOOD_TOUCH_UP, slot, last_x[slot], last_y[slot]);
		down[slot] = false;
	}
}

/* ---- the stylus (S18-PEN) -------------------------------------------------------------------------------------- */

/*
 * The pen block of a report, as our Linux nt36xxx.c reads it (point_data[66..79]; here p[k] is register k - 1, so p[66] is
 * register 65): [0] format id (0x01 pen, 0xf0 the pen's id, 0xff no pen), [1,2] x, [3,4] y (big endian, panel units: x
 * along the 33920 side, y along the 24000), [5,6] tip pressure (0..PEN_PRESSURE_MAX 16384), [7] tilt x, [8] tilt y (signed
 * bytes, +-60), [9,10] hover distance (PEN_DISTANCE_MAX 1), [11] buttons (bit 0, bit 1), [12] the pen's battery, [13] the
 * additive checksum of the 14 (0 when right: yzddmr6's decode, which our Linux does not check).
 */
#define PEN_OFF                 66u
#define PEN_LEN                 14u
#define READ_LEN_PEN            (PEN_OFF + PEN_LEN)     /* 80: p[0..79] */
#define PEN_PRESSURE_MAX        16384u
#define PEN_TILT_MAX            60
#define PEN_PALM_US             300000u                 /* palm rejection: while the tip is on the glass and this long after */
#define PEN_STALE_US            500000u                 /* a pen in range with no block for this long is lifted */

extern volatile uint64_t hakios_ui_touch_at;            /* defined below, at read_report */

static uint32_t pen_on;                 /* icepen (built in 1): the pen block is read and published; needs icetouch_dig=1 */
static uint32_t pen_palm = 1, pen_flip, pen_scan, pen_csum = 1;
static struct {
	unsigned blocks, samples, tips, releases, idblocks, unknown, badsum, goodsum, range, palmed, hidsent;
	unsigned scan_ok, scan_fail, lines;
	uint32_t x, y, pressure, pmax, btn, dx, dy;     /* the last sample: chip x, y; pressure; the largest; buttons; display */
	int32_t tx, ty;
	uint64_t at, tip_at;            /* now_us() of the last sample, and of the last one with the tip on the glass */
	bool in, tip;
} pen;

static void
pen_release(void)
{
	if (pen.in) {
		pen.in = false;
		pen.tip = false;
		pen.releases++;
		pen_hid(0, pen.dx, pen.dy, 0, 0, 0);
		if (pen.lines < 40) {
			pen.lines++;
			say("pen: out of range at %u, %u\n", pen.dx, pen.dy);
		}
	}
}

/* a pen in range that stopped reporting (the thread's turn): lifted, so no stroke stays down */
static void
pen_tick(uint64_t now)
{
	if (pen.in && now - pen.at > PEN_STALE_US) {
		say("pen: no block for %u ms with the pen in range: lifted\n", PEN_STALE_US / 1000u);
		pen_release();
	}
}

/* one report's pen block (p as read_report has it; p[PEN_OFF..READ_LEN_PEN - 1] valid) */
static void
pen_frame(const uint8_t *p)
{
	const uint8_t *b = p + PEN_OFF;
	uint32_t x, y, pr, dist, dx, dy, flags;
	int32_t tx, ty;

	pen.blocks++;
	if (b[0] == 0xff) {                     /* no pen */
		pen_release();
		return;
	}
	if (b[0] == 0xf0) {                     /* the pen's id: no sample in it */
		pen.idblocks++;
		return;
	}
	if (b[0] != 0x01) {
		if (pen.unknown++ < 8) {
			say("pen: block format %02x ignored\n", b[0]);
		}
		return;
	}
	if (pen_csum) {
		uint8_t sum = 0;

		for (unsigned i = 0; i < PEN_LEN; i++) {
			sum = (uint8_t)(sum + b[i]);
		}
		if (sum != 0) {
			pen.badsum++;
			if (pen.badsum <= 8) {
				say("pen: block checksum off by %02x: %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x %02x\n",
				    sum, b[0], b[1], b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13]);
			}
			if (pen.goodsum == 0 && pen.badsum >= 16) {
				pen_csum = 0;
				say("pen: %u blocks and none with a good checksum: the sum is not checked from here (icepen_csum)\n",
				    pen.badsum);
			} else {
				return;
			}
		} else {
			pen.goodsum++;
		}
	}
	x = (uint32_t)b[1] << 8 | b[2];
	y = (uint32_t)b[3] << 8 | b[4];
	pr = (uint32_t)b[5] << 8 | b[6];
	dist = (uint32_t)b[9] << 8 | b[10];
	tx = (int8_t)b[7];
	ty = (int8_t)b[8];
	if (pr > PEN_PRESSURE_MAX) {
		pr = PEN_PRESSURE_MAX;
	}
	if (pr == 0 && dist == 0) {             /* neither on the glass nor over it: out */
		pen_release();
		return;
	}
	if (x > (uint32_t)abs_x_max - 1 || y > (uint32_t)abs_y_max - 1) {
		pen.range++;
		return;
	}
	tx = tx > PEN_TILT_MAX ? PEN_TILT_MAX : tx < -PEN_TILT_MAX ? -PEN_TILT_MAX : tx;
	ty = ty > PEN_TILT_MAX ? PEN_TILT_MAX : ty < -PEN_TILT_MAX ? -PEN_TILT_MAX : ty;
	if (pen_flip & 1) {
		x = (uint32_t)abs_x_max - 1 - x;
	}
	if (pen_flip & 2) {
		y = (uint32_t)abs_y_max - 1 - y;
	}
	to_display(x, y, &dx, &dy);
	dx >>= 1;                               /* the digitizer's 0..32767 */
	dy >>= 1;
	flags = 4u | (pr ? 1u : 0u) | ((b[11] & 1u) ? 2u : 0u) | ((b[11] & 2u) ? 8u : 0u);
	pen.samples++;
	if (pr && !pen.tip) {
		pen.tips++;
	}
	if (pr > pen.pmax) {
		pen.pmax = pr;
	}
	if (pen.lines < 40 && (pen.samples <= 8 || (pr && !pen.tip))) {
		pen.lines++;
		say("pen: %s at chip %u, %u -> display %u, %u; pressure %u, tilt %d, %d, buttons %u, distance %u, battery %u\n",
		    pr ? (pen.tip ? "tip moves" : "tip down") : "hover", x, y, dx, dy, pr, tx, ty, b[11] & 3u, dist, b[12]);
	}
	if (pr) {
		extern void hakios_ui_kick(uint64_t);
		extern void hakios_user_active(const char *why);
		const uint64_t touch_before = hakios_ui_touch_at;

		hakios_ui_touch_at = mach_absolute_time();      /* a pen on the glass is a touch for the CPU / GPU floors */
		hakios_ui_kick(touch_before);
		hakios_user_active("icepen");
	}
	pen.in = true;
	pen.tip = pr != 0;
	pen.at = now_us();
	if (pr) {
		pen.tip_at = pen.at;
	}
	pen.x = x;
	pen.y = y;
	pen.pressure = pr;
	pen.btn = b[11] & 3u;
	pen.dx = dx;
	pen.dy = dy;
	pen.tx = tx;
	pen.ty = ty;
	pen.hidsent++;
	pen_hid(flags, dx, dy, pr, tx, ty);
}

/*
 * icepen_scan=N: the pen scan mode as the extended host command (nt36xxx's mailbox as yzddmr6's nvt_ext_cmd drives it: 0x7f
 * and the sub-command at the host-command register, up to five 20 ms looks until it reads 0). The table is the one of the
 * OnePlus Pad 2 Pro's stock driver; our Linux sends nothing and gets pen blocks, so the default is not to send.
 */
static bool
nvt_pen_scan(unsigned type)
{
	static const uint8_t sub[7] = { 0x11, 0x10, 0x12, 0x13, 0x15, 0x18, 0x19 };
	uint8_t state = 0xff;

	if (type == 0 || type > 6) {
		return false;
	}
	for (unsigned i = 0; i < 5; i++) {
		uint8_t b[3] = { EVENT_MAP_HOST_CMD, 0x7f, sub[type] };

		if (state != 0x7f) {
			nvt_set_page(EVENT_BUF_ADDR);
			ctp_write(b, 3);
		}
		sleep_ms(20);
		b[1] = 0;
		nvt_set_page(EVENT_BUF_ADDR);
		ctp_read(b, 2);
		state = b[1];
		if (state == 0) {
			return true;
		}
	}
	return false;
}

/* after a download (the firmware starts in its default scan mode): the scan mode asked for, if any */
static void
pen_rearm(void)
{
	if (!pen_on || pen_scan == 0) {
		return;
	}
	if (nvt_pen_scan(pen_scan)) {
		pen.scan_ok++;
		say("icepen_scan=%u: the chip took the pen scan command\n", pen_scan);
	} else {
		pen.scan_fail++;
		say("icepen_scan=%u: the chip did not answer the pen scan command (pen blocks stay as the firmware has them)\n", pen_scan);
	}
	nvt_set_page(EVENT_BUF_ADDR);
}

/*
 * icetouch_dig=1: the finger set as post() left it after a report (slots 0..9; the pen, when on, is slot 9), to the HID
 * digitizer. The display coordinates are 0..65535, the digitizer's 0..32767. An empty set is handed over once.
 */
static void
touch_frame(void)
{
#if defined(XNU_TARGET_OS_OSX)
	uint16_t xs[TOUCH_MAX_FINGER_NUM], ys[TOUCH_MAX_FINGER_NUM];
	uint32_t mask = 0;

	for (unsigned i = 0; i < TOUCH_MAX_FINGER_NUM; i++) {
		xs[i] = (uint16_t)(last_x[i] >> 1);
		ys[i] = (uint16_t)(last_y[i] >> 1);
		if (down[i]) {
			mask |= 1u << i;
		}
	}
	/* S18-PEN icepen_palm: no finger frame while the pen's tip is on the glass and for 300 ms after (hovering never blocks a finger); an empty set: the held fingers lift once */
	if (mask != 0 && pen_on && pen_palm && pen.in && (pen.tip || now_us() - pen.tip_at < PEN_PALM_US)) {
		mask = 0;
		pen.palmed++;
	}
	/* kit2 g-hw (U1): a touch that lit the idle-dark panel goes nowhere until every finger is up (macOS never saw it) */
	if (mask != 0 && hakios_iceland_backlight_input() && dig_on && dig_last_mask == 0) {
		idle_swallow = true;
	}
	if (!dig_on) {
		return;
	}
	if (idle_swallow) {
		idle_swallow = mask != 0;
		return;
	}
	if (mask == 0 && dig_last_mask == 0) {
		return;
	}
	dig_last_mask = mask;
	seen.frames++;
	iceland_hid_touch(mask, xs, ys);
#endif
}

static void
release_all(void)
{
	for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
		post(i, false, 0, 0);
	}
	touch_frame();
}

#define READ_LEN_FINGERS        (1 + 6 * TOUCH_MAX_FINGER_NUM)  /* the fingers: point_data[1..60] */
#define HEAD_SLOTS              3                               /* S12-015: the slots a short read looks at */
#define READ_LEN_HEAD           (1 + 6 * HEAD_SLOTS)            /* 19: point_data[1..18] */

static bool short_on;                   /* icetouch_short (built in 1): head first, the tail when slot 2 has a finger */

/* slot i of a report as read_report's decode sees it: an id 1..10 and a status of 1 (down) or 2 (move) */
static inline bool
slot_finger(const uint8_t *p, unsigned i)
{
	const unsigned id = p[1 + 6 * i] >> 3, status = p[1 + 6 * i] & 7;

	return id >= 1 && id <= TOUCH_MAX_FINGER_NUM && (status == 1 || status == 2);
}
static unsigned wdt_count;
/*
 * PEER1 item 3.4 (8 Dec), icetouch_drain=1 (built in; =0 on a line: as before): how the last read_report() ended,
 * for the thread's stale-IRQ accounting below. kind: 0 a report, 1 a handshake (0x77 x6: the chip signalled but
 * sent no report), 2 the watchdog/download path. fresh: a report whose bytes differ from the previous report's
 * (a hash, since the NT36536 frame here has no counter byte to peek -- sheng's nvt_peek_counter is its chip's THP
 * header; ours is the whole 61-byte report this driver already reads). The thread's own struct, on its stack, so
 * this adds no __DATA (the doze / IRQ state above's rule).
 */
struct touch_rep {
	unsigned kind;
	bool fresh, down, once;
	uint32_t hash;
};
/* 20u: when a finger was last down on the screen (read by hakios_iceland_cpu.c / hakios_iceland_gpu.c for the touch floors) */
volatile uint64_t hakios_ui_touch_at;

/* nvt_ts_work_func, one report; false when it asks for the firmware to be downloaded again.
 * rep (PEER1 3.4): filled with how this read ended; the thread passes its own, always. */
static bool
read_report(struct touch_rep *rep)
{
	uint8_t p[READ_LEN_PEN];	/* S18-PEN: the pen block's 14 bytes after the finger slots (p[66..79]); zero when the pen is off */
	bool pressed[TOUCH_MAX_FINGER_NUM] = { false };
	const uint32_t len = READ_LEN_FINGERS;
	unsigned fd = 0, hs = 0;
	const uint64_t rd_t0 = now_us();

	bzero(p, sizeof(p));
	p[0] = 0x00;
	if (short_on) {
		/*
		 * S12-015 icetouch_short: the header and slots 0..2 first. The rest (slots 3..9, register offset 18 on) is read
		 * when slot 2 holds a finger, and on every 16th empty-tailed read as a check that the firmware fills the slots
		 * from 0 up (a finger found out there turns this off for the boot). A handshake / watchdog frame needs no tail.
		 */
		bool tail = false;

		ctp_read(p, READ_LEN_HEAD);
		for (int i = 1; i < 7; i++) {
			fd += p[i] == 0xfd || p[i] == 0xfe;
			hs += p[i] == 0x77;
		}
		if (fd != 6 && hs != 6) {
			if (slot_finger(p, HEAD_SLOTS - 1)) {
				tail = true;
			} else if ((++seen.shorts & 15) == 0) {
				tail = true;
				seen.tailchk++;
			}
		}
		if (tail) {
			uint8_t t[READ_LEN_FINGERS - READ_LEN_HEAD + 1];

			bzero(t, sizeof(t));
			t[0] = (uint8_t)(READ_LEN_HEAD - 1);
			ctp_read(t, sizeof(t));
			memcpy(p + READ_LEN_HEAD, t + 1, READ_LEN_FINGERS - READ_LEN_HEAD);
			seen.tails++;
			if (!slot_finger(p, HEAD_SLOTS - 1)) {
				for (unsigned i = HEAD_SLOTS; i < TOUCH_MAX_FINGER_NUM; i++) {
					if (slot_finger(p, i)) {
						seen.tailmiss++;
						short_on = false;
						say("short: a finger in slot %u with slot %u empty: the firmware does not fill slots from 0 up; "
						    "short reads off\n", i, HEAD_SLOTS - 1);
						break;
					}
				}
			}
		}
		if (pen_on && fd != 6 && hs != 6) {
			/* S18-PEN: the pen block, registers 65..78, a transfer of its own (a finger-only frame costs 19 bytes + 14) */
			uint8_t q[PEN_LEN + 1];

			bzero(q, sizeof(q));
			q[0] = (uint8_t)(PEN_OFF - 1);
			ctp_read(q, sizeof(q));
			memcpy(p + PEN_OFF, q + 1, PEN_LEN);
		}
		fd = 0;
		hs = 0;
	} else {
		ctp_read(p, pen_on ? READ_LEN_PEN : len);
	}
	seen.reads++;
	seen.rd_us += now_us() - rd_t0;
	{
		uint32_t h = 5381;	/* PEER1 3.4: this report's fingerprint (see touch_rep above) */

		for (uint32_t i = 0; i < (short_on ? READ_LEN_HEAD : len); i++) {
			h = h * 33 + p[i];
		}
		for (uint32_t i = PEN_OFF; pen_on && i < READ_LEN_PEN; i++) {	/* S18-PEN: a pen that moves is a fresh report */
			h = h * 33 + p[i];
		}
		rep->kind = 0;
		rep->fresh = !rep->once || h != rep->hash;
		rep->down = false;
		rep->hash = h;
		rep->once = true;
	}
	for (int i = 1; i < 7; i++) {
		fd += p[i] == 0xfd || p[i] == 0xfe;
		hs += p[i] == 0x77;
	}
	/* ESD protection by the firmware's watchdog: 0xfd / 0xfe for more than ten reports in a row */
	if (fd == 6) {
		if (++wdt_count > 10) {
			wdt_count = 0;
			rep->kind = 2;	/* PEER1 3.4: the recovery path is not a stale read */
			seen.wdt++;
			say("the firmware has reset (%02x): history, then a new download\n", p[1]);
			if (p[1] == 0xfe) {
				nvt_write_addr(SWRST_SIF_ADDR, 0xaa);   /* nvt_sw_reset_idle */
				sleep_ms(15);
			}
			read_history();
			release_all();
			pen_release();	/* S18-PEN: the chip lost its state; so did the stroke */
			return false;
		}
	} else {
		wdt_count = 0;
	}
	if (hs == 6) {
		rep->kind = 1;			/* PEER1 3.4: signalled, but no report: a stale read */
		rep->fresh = false;
		seen.handshakes++;              /* ESD protection by handshake: not a report */
		return true;
	}
	seen.reports++;
	if (seen.reports <= trace) {
		say("report %u: %02x | %02x %02x %02x %02x %02x %02x | %02x %02x %02x %02x %02x %02x | pen %02x %02x %02x %02x %02x\n",
		    seen.reports, p[0], p[1], p[2], p[3], p[4], p[5], p[6], p[7], p[8], p[9], p[10], p[11], p[12], p[PEN_OFF],
		    p[PEN_OFF + 1], p[PEN_OFF + 2], p[PEN_OFF + 3], p[PEN_OFF + 4]);	/* S18-PEN: was p[66..70] of a 61-byte buffer */
	}
	if (pen_on && fd != 6) {
		pen_frame(p);			/* S18-PEN: before the finger noise isolation: the pen is not a finger */
		if (pen.in) {
			rep->down = true;	/* a pen in range is never a stale read */
		}
	}
	if (noise_on || heal_on) {
		/* HM-17: count the valid fingers first (the decode loop's validity test, no side effects) */
		unsigned n = 0, rows = 0, cols = 0;
		bool held = false, was = noise.isolated;
		int r;

		for (unsigned i = 0; i < TOUCH_MAX_FINGER_NUM; i++) {
			unsigned pos = 1 + 6 * i, id = p[pos] >> 3, status = p[pos] & 7;
			uint32_t lx, ly;

			if (id == 0 || id > TOUCH_MAX_FINGER_NUM || (status != 1 && status != 2)) {
				continue;
			}
			lx = (uint32_t)p[pos + 3] << 8 | p[pos + 4];
			ly = (uint32_t)p[pos + 1] << 8 | p[pos + 2];
			if (ly > (uint32_t)abs_y_max - 1 || lx > abs_x_max) {
				continue;
			}
			n++;
			rows |= 1u << (ly * 4u / abs_y_max);                    /* K08 icetouch_cm: 4 row bands (40 nodes / 10) */
			cols |= 1u << (lx * 6u / ((uint32_t)abs_x_max + 1u));   /* ... and 6 column bands (60 nodes / 10) */
		}
		/* K08 icetouch_heal: every slot full, HEAL_FRAMES reports in a row: lift all, the thread rebuilds the chip */
		if (heal_on) {
			if (n == TOUCH_MAX_FINGER_NUM) {
				if (heal_run++ == 0) {
					heal_first_us = now_us();
				}
				if (heal_run == HEAL_FRAMES && !heal_due) {
					heal_due = true;
					release_all();
					return true;	/* rep->down stays false */
				}
			} else {
				heal_run = 0;
			}
			if (heal_due) {
				return true;	/* until the thread has rebuilt: nothing posted */
			}
		}
		if (!noise_on) {
			goto decode;
		}
		for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
			held |= down[i];
		}
		r = tnoise_frame(&noise, n, held, !cm_on || (rows == 0xfu && cols == 0x3fu));
		if (!was && noise.isolated) {
			if (noise_iso_lines < 12) {
				noise_iso_lines++;
				say("noise: isolating (widespread frame twice, %u fingers): lift of held fingers %s\n", n, held ? "yes" : "no");
			}
		} else if (was && !noise.isolated) {
			if (noise_clean_lines < 12) {
				noise_clean_lines++;
				say("noise: clean, back to reports\n");
			}
		}
		/* frames_fing stands still on n == 0 reports: do not repeat the same line until it moves (a state change still prints) */
		if (tnoise_print_due(&noise) && (noise.changed || noise.frames_fing != noise_shown)) {
			say("noise: reports=%u fingerframes=%u n1=%u n2=%u n3-4=%u n5-6=%u n7+=%u wide=%u dropped=%u isolations=%u lifts=%u isolated=%u "
			    "narrow=%u\n", seen.reports, noise.frames_fing, noise.hist[0], noise.hist[1], noise.hist[2], noise.hist[3],
			    noise.hist[4], noise.wide, noise.dropped, noise.isolations, noise.lifts, noise.isolated ? 1 : 0, noise.narrow);
			noise_shown = noise.frames_fing;
		}
		noise.changed = false;
		if (r == TNOISE_LIFT) {
			release_all();
			return true;	/* rep->down stays false */
		}
		if (r == TNOISE_DROP) {
			return true;
		}
	}
decode:
	for (unsigned i = 0; i < TOUCH_MAX_FINGER_NUM; i++) {
		unsigned pos = 1 + 6 * i, id = p[pos] >> 3, status = p[pos] & 7;
		uint32_t lx, ly;

		if (id == 0 || id > TOUCH_MAX_FINGER_NUM || (status != 1 && status != 2)) {
			continue;
		}
		lx = (uint32_t)p[pos + 3] << 8 | p[pos + 4];
		ly = (uint32_t)p[pos + 1] << 8 | p[pos + 2];
		if (ly > (uint32_t)abs_y_max - 1) {
			seen.bad++;
			continue;
		}
		ly = (uint32_t)abs_y_max - 1 - ly;
		if (lx > abs_x_max) {
			seen.bad++;
			continue;
		}
		pressed[id - 1] = true;
		rep->down = true;		/* PEER1 3.4: a finger in this report is never stale */
		{
			/* KERNPERF #6: kick the CPU governor's tick here, at the raw finger-down stamp -- the pointer
			 * route (!dig_on) and the idle-swallow route never reach iceland_hid_touch's kick, and this is
			 * the earliest in-kernel evidence either way. hakios_ui_kick keeps its 50 ms throttle and its
			 * want-gating (bsd/dev/hakios_iceland_cpu.c), so a held finger's later reports cost nothing. */
			extern void hakios_ui_kick(uint64_t);

			const uint64_t touch_before = hakios_ui_touch_at;

			hakios_ui_touch_at = mach_absolute_time();  /* 20u: a finger is down (the CPU / GPU touch floors) */
			hakios_ui_kick(touch_before);
		}
		{
			extern void hakios_user_active(const char *why);

			hakios_user_active("icetouch");         /* gains1 (P1): only while the display is dark, once per 2 s */
		}
		post(id - 1, true, lx, ly);
	}
	for (unsigned i = 0; i < TOUCH_MAX_FINGER_NUM; i++) {
		if (!pressed[i]) {
			post(i, false, 0, 0);
		}
	}
	touch_frame();
	return true;
}

/* ---- all of it together ----------------------------------------------------------------------------------------- */

/* zlib's memory: the size in front of each block, for kfree_data */
static void *
fw_zalloc(__unused void *opaque, u_int items, u_int size)
{
	uint64_t total = (uint64_t)items * size + 16;
	uint64_t *p = kalloc_data(total, Z_WAITOK);

	if (p == NULL) {
		return NULL;
	}
	p[0] = total;
	return p + 2;
}

static void
fw_zfree(__unused void *opaque, void *ptr)
{
	uint64_t *p = (uint64_t *)ptr - 2;

	kfree_data(p, p[0]);
}

/* the firmware: the Data addon's firmware/ copy with icefw_addon=1 (w7-fw, sheng's route: the installer stages it
 * at /private/var/ngpu/firmware and this kernel no longer has to carry it; the addon reader waits for the addon
 * install itself, so a first look while it is still pending just waits there), else the image linked into this
 * kernel, else fw/novatek_nt36536_fw.bin of the small image (md1) or md0 */
static bool
fw_find(void)
{
	uint64_t size = 0;
	int disk = -1;

	{
		extern const uint8_t *redwood_addon_file(const char *dir, const char *name, uint64_t *size);

		uint64_t addon_size = 0;
		const uint8_t *addon = redwood_addon_file("firmware", FW_NAME, &addon_size);

		if (addon != NULL) {
			fw = addon;
			fw_size = addon_size;
			say("firmware fw/%s: %llu bytes from the Data addon (icefw_addon=1)\n", FW_NAME, fw_size);
			return true;
		}
	}
	if (iceland_touch_firmware_z_size != 0) {
		uint64_t raw = iceland_touch_firmware_size;
		uint8_t *buf = raw >= 2 * FLASH_SECTOR_SIZE && raw <= 4u << 20 ? kalloc_data(raw, Z_WAITOK) : NULL;
		z_stream zs;
		int rc = Z_MEM_ERROR;

		bzero(&zs, sizeof(zs));
		if (buf != NULL) {
			zs.zalloc = fw_zalloc;
			zs.zfree = fw_zfree;
			zs.next_in = (Bytef *)(uintptr_t)iceland_touch_firmware_z;
			zs.avail_in = (uInt)iceland_touch_firmware_z_size;
			zs.next_out = buf;
			zs.avail_out = (uInt)raw;
			rc = inflateInit(&zs);
			if (rc == Z_OK) {
				rc = inflate(&zs, Z_FINISH);
				inflateEnd(&zs);
			}
		}
		if (rc != Z_STREAM_END || zs.total_out != raw) {
			say("no firmware: the linked image does not unpack (%d, %llu of %llu bytes)\n", rc, (uint64_t)zs.total_out, raw);
			if (buf != NULL) {
				kfree_data(buf, raw);
			}
			return false;
		}
		fw = buf;                       /* kept: a watchdog reset downloads it again */
		fw_size = raw;
		say("firmware: %llu bytes linked in (%llu packed)\n", fw_size, iceland_touch_firmware_z_size);
		return true;
	}
	fw = redwood_image_file("fw", FW_NAME, &size, &disk);
	if (fw == NULL) {
		say("no firmware: none linked in, no fw/%s in the small image (md1) or md0\n", FW_NAME);
		return false;
	}
	fw_size = size;
	say("firmware fw/%s: %llu bytes from md%d\n", FW_NAME, fw_size, disk);
	return true;
}

static bool
bring_up(uint32_t stage)
{
	uint64_t t0;

	const bool try_geni = geni_init_bus();
	if (!try_geni) {
		pins_to_gpio();
		pins_report("pins as GPIOs");
	}
	/* nvt_ts_probe: eng reset before anything, 10 ms after it */
	nvt_write_addr(ENG_RST_ADDR, 0x5a);
	sleep_ms(11);
	t0 = now_us();
	if (!nvt_identify()) {
		if (try_geni && geni != NULL) {
			say("icetouch_geni: NT36536 did not answer over GENI SPI (%llu us); falling back to bit-bang\n", now_us() - t0);
			geni->active = false;
			pins_to_gpio();
			pins_report("pins as GPIOs");
			nvt_write_addr(ENG_RST_ADDR, 0x5a);
			sleep_ms(11);
			t0 = now_us();
			if (!nvt_identify()) {
				say("no NT36536 answers (the bus by hand, %llu us for the looks)\n", now_us() - t0);
				return false;
			}
		} else {
			say("no NT36536 answers (the bus by hand, %llu us for the looks)\n", now_us() - t0);
			return false;
		}
	} else if (geni != NULL && geni->active) {
		(void)geni_set_hz(geni, 8000000u);
		say("icetouch_geni: NT36536 identified over GENI SPI (%llu us); clock raised to %u Hz\n", now_us() - t0, geni->cur_hz);
	}
	if (stage < 2) {
		say("icetouch=1: identified; stopping here\n");
		return false;
	}
	if (fw == NULL && !fw_find()) {
		return false;
	}
	if (partitions == 0 && (fw_size < 2 * FLASH_SECTOR_SIZE || !fw_check_and_parse())) {
		return false;
	}
	if (!nvt_download()) {
		say("the firmware download failed three times\n");
		return false;
	}
	if (!nvt_fw_info()) {
		say("no firmware info: default axes %u x %u\n", abs_x_max, abs_y_max);
	}
	nvt_set_page(EVENT_BUF_ADDR);           /* reports are read at offset 0 of this page */
	return true;
}

static void
icetouch_thread(void *parameter, __unused wait_result_t result)
{
	uint32_t stage = (uint32_t)(uintptr_t)parameter, delay_s = 4, poll_us = 2000;
	uint64_t next_status, last_read = 0, idle_since;
	unsigned downloads = 1;
	uint32_t rebase_s = 0;
	/* INST18W12 K08 icetouch_heal: the heals done / failed, the test's force, the last heal's time (stack, no __DATA) */
	uint32_t heals = 0, heals_failed = 0;
	bool heal_forced = false;
	uint64_t heal_idle_since = 0;
	/* icetouch_doze: all state on the thread's stack, so the driver adds no __DATA */
	uint32_t doze_s = 0, doze_reqs = 0, doze_refused = 0;
	uint64_t doze_wakes = 0;
	bool doze_asked = false;
	/* T1-touch retry state (sheng #164 method, BSD-2-Clause-Patent; written fresh here): the next retry
	 * (1..3, 0 = none) and its deadline, the refusal it retries from, and their counts (+left awake) */
	uint32_t doze_retried = 0, doze_left = 0, doze_retry_lines = 0, doze_retry_k = 0;
	uint64_t doze_refused_at = 0, doze_retry_at = 0;
	bool doze_retry_on = true;
	const uint32_t doze_retry_ms[3] = { 50, 200, 1000 };
	/* BTT1 icetouch_irq: the pin's interrupt (NULL: the latch poll), the idle backstop and the counts, on the stack as well */
	iceirq_t *tirq = NULL;
	const uint32_t irq_ms = 1000;
	uint32_t irq_waits = 0, irq_edges = 0, irq_backstops = 0;
	/* PEER1 3.4 icetouch_drain: the stale-IRQ run, on the stack as well (method: sheng 0b165bd via
	 * huanmeng 22e2e6d, BSD-2-Clause-Patent, TouchProbe.cpp: 8 consecutive stale peeks drain one frame,
	 * 16+ mask the pin across one re-doze and a 16->32 ms back-off, IRQ mode kept -- here the fallback
	 * to polling is iceirq's own storm/miss guard, which this does not touch) */
	uint32_t drain_on = 0, stale_run = 0, stale_total = 0, drains = 0, backoffs = 0;
	bool stale_drained = false, stale_redozed = false;
	uint64_t contact_at = 0;	/* PEER1 3.4: last turn with a finger down (sheng's last_contact) */
	struct touch_rep rep = { 0 };	/* PEER1 3.4: the last read's outcome, this stack only */
	/* S12-017 icetouchrl: the display wake count last seen, when the check is due (0 = none), the counts, all on the stack */
	uint32_t rl_mode = 0, rl_seen = 0, rl_checks = 0, rl_bad = 0, rl_recov = 0, rl_failed = 0;
	uint64_t rl_at = 0;
	bool rl_forced = false;

	PE_parse_boot_argn("icetouch_flip", &flip, sizeof(flip));
	PE_parse_boot_argn("icetouch_trace", &trace, sizeof(trace));
	PE_parse_boot_argn("fbrotate", &rotate, sizeof(rotate));
	PE_parse_boot_argn("icetouch_rebase", &rebase_s, sizeof(rebase_s));
	if (rebase_s > 3600) {
		rebase_s = 3600;
	}
	/* T1-touch: bit 4 of the word's value is the retry switch, the rest stays the idle seconds
	 * (icetouch_doze=7: 3 s + retries; =3: 3 s, no retries, as before). Word absent: today's
	 * default (0 s, doze off) with the retry switch on. */
	doze_retry_on = !PE_parse_boot_argn("icetouch_doze", &doze_s, sizeof(doze_s)) || (doze_s & 4);
	doze_s &= ~4u;
	if (doze_s > 3600) {
		doze_s = 3600;
	}
	PE_parse_boot_argn("icetouch_drain", &drain_on, sizeof(drain_on));	/* PEER1 3.4, read once */
	drain_on = drain_on == 1;
	if (drain_on) {
		say("icetouch_drain=1: 8 stale edge reads drain one report, 16+ mask the pin across one re-doze "
		    "and a 16->32 ms back-off (IRQ mode kept; sheng 0b165bd via huanmeng 22e2e6d method)\n");
	}
	PE_parse_boot_argn("icetouch_noise", &noise_on, sizeof(noise_on));	/* HM-17, read once */
	noise_on = noise_on == 1;
	if (noise_on) {
		say("icetouch_noise=1: a burst of 7+ fingers out of <= 3 twice in a row isolates (one clean lift of held "
		    "fingers), frames dropped until 4 clean in a row (method of ShengNovatekTouch c5987b8, Apache-2.0)\n");
	}
	cm_on = 1;	/* INST18W12 K08: code default 1 */
	PE_parse_boot_argn("icetouch_cm", &cm_on, sizeof(cm_on));
	cm_on = cm_on == 1;
	heal_on = 1;	/* INST18W12 K08: code default 1; 2 = TEST */
	PE_parse_boot_argn("icetouch_heal", &heal_on, sizeof(heal_on));
	if (heal_on > 2) {
		heal_on = 1;
	}
	if (noise_on) {
		say("icetouch_cm=%u: %s (ShengNovatekTouch 6c307268 method); icetouch_cm=0 turns it off\n", cm_on,
		    cm_on ? "a 7+ burst is noise only when its contacts span all 4 row and 6 column bands of the panel" :
		    "HM-17's count test alone");
	}
	if (heal_on) {
		say("icetouch_heal=%u: %u reports in a row with all %u slots full lift every contact and rebuild the chip (reset, "
		    "identify, download: the icetouchrl steps; ShengNovatekTouch 6c307268 auto-heal method)%s; icetouch_heal=0 turns it "
		    "off\n", heal_on, HEAL_FRAMES, TOUCH_MAX_FINGER_NUM, heal_on == 2 ? " (TEST: one heal forced after 10 s idle)" : "");
	}
	{
		uint32_t sh = 0;

		PE_parse_boot_argn("icetouch_short", &sh, sizeof(sh));	/* S12-015: built in 1; =0 off */
		if (PE_parse_boot_argn("icetouch_coal", &coal_db, sizeof(coal_db)) && coal_db > 0u) {
			if (coal_db > 256u) { coal_db = 256u; }
			say("icetouch_coal=%u: TouchCoalesce stationary move deadband active (UniXNU #441)\n", coal_db);
		}
		short_on = sh == 1;
		if (short_on) {
			say("icetouch_short=1: reads of %u bytes (header + slots 0..%u); the other %u bytes only when slot %u has a "
			    "finger, and as a check on every 16th read (yz abbf51fc method, adapted); icetouch_short=0 turns it off\n",
			    READ_LEN_HEAD, HEAD_SLOTS - 1, READ_LEN_FINGERS - READ_LEN_HEAD, HEAD_SLOTS - 1);
		}
		PE_parse_boot_argn("icetouchrl", &rl_mode, sizeof(rl_mode));	/* S12-017: built in 1; 2 = test; 0 off */
		if (rl_mode > 2) {
			rl_mode = 1;
		}
		if (rl_mode) {
			say("icetouchrl=%u: ~30 ms after the display comes back on (seen at the thread's next turn) the firmware info "
			    "is read; broken: reset, identify and download again%s; icetouchrl=0 turns it off\n", rl_mode,
			    rl_mode == 2 ? " (TEST: the first wake forces that recovery once)" : "");
		}
	}
#if defined(XNU_TARGET_OS_OSX)
	PE_parse_boot_argn("icetouch_dig", &dig_on, sizeof(dig_on));
	dig_on = dig_on == 1;
	/* S18-PEN: the stylus needs the digitizer path (its device is made beside it); built in 1, =0 off */
	PE_parse_boot_argn("icepen", &pen_on, sizeof(pen_on));
	pen_on = pen_on == 1 && dig_on;
	if (pen_on) {
		PE_parse_boot_argn("icepen_palm", &pen_palm, sizeof(pen_palm));
		pen_palm = pen_palm != 0;
		PE_parse_boot_argn("icepen_flip", &pen_flip, sizeof(pen_flip));
		PE_parse_boot_argn("icepen_scan", &pen_scan, sizeof(pen_scan));
		if (pen_scan > 6) {
			pen_scan = 0;
		}
		PE_parse_boot_argn("icepen_csum", &pen_csum, sizeof(pen_csum));
		pen_csum = pen_csum != 0;
		say("icepen=1: the pen block (report bytes %u..%u, %u pressure steps) is read%s and published as a stylus; palm %s, "
		    "flip %u, scan command %u, checksum %s; icepen=0 turns it off\n", PEN_OFF, READ_LEN_PEN - 1, PEN_PRESSURE_MAX,
		    short_on ? " in a transfer of its own" : " with the finger slots", pen_palm ? "on" : "off", pen_flip & 3, pen_scan,
		    pen_csum ? "checked" : "not checked");
	}
#endif
	say("stage %u; first look in %u s (fbrotate %u, flip %u, pen %u, poll %u us, interrupt latch %u, half %u ns%s)\n",
	    stage, delay_s, rotate, flip, 0u, poll_us, 1u, 0u, rebase_s ? ", rebase at idle" : "");
	if (rebase_s) {
		say("icetouch_rebase=%u: after %u s with no finger down the chip's baseline state is read (G8, "
		    "ShengNovatekTouch a88c26d1's idle-gated idea; nothing else is written)\n", rebase_s, rebase_s);
	}
	if (doze_s) {
		say("icetouch_doze=%u: after %u s with no finger down the chip is asked back into doze (ShengNovatekTouch's "
		    "device-verified return, ~0.38 s/s of CPU to none; a refusal is only counted%s, and the idle read cadence "
		    "is kept so no touch is missed)\n", doze_s, doze_s,
		    doze_retry_on ? ", retried at +50/+200/+1000 ms" : "");
	}
	sleep_ms(delay_s * 1000);

#if defined(XNU_TARGET_OS_OSX)
	/*
	 * macOS: no firmware, no download: say so before any pin is touched (a kernel built without the private object).
	 * icetouch_dry=1 stops after that check (a machine without the chip: QEMU).
	 */
	if (stage >= 2) {
		uint32_t dry = 0;

		PE_parse_boot_argn("icetouch_dry", &dry, sizeof(dry));
		if (!fw_find() || fw_size < 2 * FLASH_SECTOR_SIZE || !fw_check_and_parse()) {
			say("icetouch=%u needs the firmware: nothing touched\n", stage);
			return;
		}
		if (dry) {
			say("icetouch_dry: the firmware is good; nothing touched\n");
			return;
		}
	}
#endif
	tlmm = ml_io_map(TLMM_PHYS, TLMM_SIZE);
	if (tlmm == 0) {
		say("cannot map the TLMM\n");
		return;
	}
	for (unsigned i = 0; i < 5; i++) {
		found_ctl[i] = rd(PIN_CTL(our_pins[i]));
	}
	found_intr_cfg = rd(PIN_INTR_CFG(PIN_INT));
	pins_report("as found");
	if (!bring_up(stage)) {
		pins_restore(NULL);
		pins_report("put back");
		say("no touch screen\n");
		return;
	}
	if (stage < 3) {
		pins_restore(NULL);
		say("icetouch=2: the firmware runs; stopping here (pins put back)\n");
		return;
	}
	if (iceirq_wanted("icetouch_irq")) {
		/* BTT1: gpio158 is the dispatcher's from here (it writes INTR_CFG: rising edge, raw status, target 3, masked) */
		tirq = iceirq_tlmm_attach("icetouch", PIN_INT, TOUCH_IRQ_RISING, NULL, NULL);
		if (tirq != NULL) {
			iceirq_tlmm_ack(tirq);
			say("icetouch_irq=1: gpio158's rising edge through the TLMM summary (INTID 240): the thread sleeps until a frame "
			    "is ready; backstop 25 ms with a finger down, %u ms idle; this driver no longer writes gpio158's INTR_CFG\n",
			    irq_ms);
		} else {
			say("icetouch_irq=1: gpio158 NOT attached (the iceirq line says why): the latch poll as before\n");
		}
	}
	if (tirq == NULL) {
		/* the edge detector latches the line's rising edges; the interrupt itself stays off (nothing to the GIC) */
		wr(PIN_INTR_CFG(PIN_INT), (found_intr_cfg & ~(INTR_ENABLE | INTR_DETECT_MASK)) | INTR_POL_HIGH |
		    INTR_DETECT_RISING | INTR_RAW_STATUS_EN);
		wr(PIN_INTR_STATUS(PIN_INT), 0);
	}
	pins_report("touch screen ready");
	say("touch screen ready: axes %u x %u, %s chip; reports to %s\n", abs_x_max, abs_y_max,
	    cascade ? "cascade" : "single", TOUCH_SINK);
	pen_rearm();	/* S18-PEN: icepen_scan (default 0: nothing is sent) */
	clock_interval_to_deadline(30, NSEC_PER_SEC, &next_status);
	idle_since = now_us();
	contact_at = idle_since;	/* PEER1 3.4 */
	for (;;) {
		uint64_t now = now_us();
		bool any_down = false, edge = false, due;

		for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
			any_down |= down[i];
		}
		if (pen_on) {
			pen_tick(now);		/* S18-PEN */
			any_down |= pen.in;	/* a pen in range: the 25 ms read cadence, no doze ask */
		}
		if (any_down) {
			contact_at = now;	/* PEER1 3.4 */
		}
		/*
		 * S12-017 icetouchrl: the display came back on (NativeLegacyDisplay counts its off -> on edges). ~30 ms later (the
		 * TDDI's own DISPON settle, sheng 18528b1930's wait) the chip's firmware info is read: a broken one means the chip
		 * lost its state with the panel, and it is reset, identified and given the firmware again. Our report has no
		 * frame counter, so "frames advance" cannot be asked; the firmware info (version byte and its complement) is the
		 * health sign here. =2: the first wake forces the recovery once, to prove it on the tablet.
		 */
		if (rl_mode) {
			const uint32_t w = display_wakes();

			if (w != rl_seen) {
				rl_seen = w;
				rl_at = now + 30000u;
			}
			if (rl_at != 0 && now >= rl_at) {
				bool bad;

				rl_at = 0;
				rl_checks++;
				if (rl_mode == 2 && !rl_forced) {
					rl_forced = true;
					bad = true;
					say("icetouchrl: wake %u: TEST, recovery forced\n", rl_seen);
				} else {
					bad = !nvt_fw_ok();
					if (rl_checks <= 40) {
						say("icetouchrl: wake %u: firmware info %s\n", rl_seen, bad ? "BROKEN" : "ok");
					}
				}
				if (bad) {
					rl_bad++;
					nvt_write_addr(ENG_RST_ADDR, 0x5a);
					sleep_ms(11);
					if (nvt_identify() && nvt_download()) {
						nvt_fw_info();
						nvt_set_page(EVENT_BUF_ADDR);
						release_all();
						pen_release();
						pen_rearm();
						doze_asked = false;
						doze_retry_k = 0;
						rl_recov++;
						say("icetouchrl: wake %u: chip reset, identified, firmware downloaded again (%u so far)\n", rl_seen,
						    rl_recov);
					} else {
						rl_failed++;
						nvt_set_page(EVENT_BUF_ADDR);
						say("icetouchrl: wake %u: the recovery FAILED (%u so far); touch may be dead until the next wake\n",
						    rl_seen, rl_failed);
					}
				}
			}
		}
		if (tirq != NULL) {
			if (iceirq_tlmm_latched(tirq)) {
				iceirq_tlmm_ack(tirq);  /* BTT1: the dispatcher's latch, acknowledged before the read */
				seen.edges++;
				edge = true;
			}
		} else if (rd(PIN_INTR_STATUS(PIN_INT)) & 1) {
			wr(PIN_INTR_STATUS(PIN_INT), 0);
			seen.edges++;
			edge = true;
		}
		due = edge || now - last_read >= (any_down ? 25000u : 200000u);
		if (due) {
			last_read = now;
			if (!read_report(&rep)) {
				if (downloads >= 4) {
					say("four downloads: giving up\n");
					release_all();
					pins_restore(tirq);
					pins_report("put back");
					return;
				}
				downloads++;
				seen.recoveries++;
				if (!nvt_download()) {
					say("the new download failed: giving up\n");
					pins_restore(tirq);
					pins_report("put back");
					return;
				}
				nvt_fw_info();
				nvt_set_page(EVENT_BUF_ADDR);
				pen_rearm();                   /* S18-PEN */
				doze_asked = false;            /* the re-downloaded firmware starts active: the doze is asked again */
				doze_retry_k = 0;              /* T1-touch: a re-download cancels the pending retries too */
			}
		}
		/*
		 * INST18W12 K08 icetouch_heal: read_report saw HEAL_FRAMES reports in a row with every slot full and lifted all
		 * contacts; the reference is rebuilt the way icetouchrl does it (ENG reset, identify, firmware download). =2: one
		 * forced heal after 10 s with no finger down, to prove the path on the tablet.
		 */
		if (heal_on) {
			bool forced = false;

			if (any_down || heal_idle_since == 0) {
				heal_idle_since = now;
			}
			if (heal_on == 2 && !heal_forced && !heal_due && now - heal_idle_since >= 10000000u) {
				heal_forced = true;
				forced = true;
				heal_due = true;
				heal_first_us = now;
				release_all();
				say("icetouch_heal: TEST, a heal forced after 10 s idle\n");
			}
			if (heal_due) {
				nvt_write_addr(ENG_RST_ADDR, 0x5a);
				sleep_ms(11);
				if (nvt_identify() && nvt_download()) {
					nvt_fw_info();
					nvt_set_page(EVENT_BUF_ADDR);
					release_all();
					pen_release();
					pen_rearm();
					doze_asked = false;
					doze_retry_k = 0;
					heals++;
					say("icetouch_heal: %s: chip reset, identified, firmware downloaded again in %llu ms from the first abnormal "
					    "report (%u heals, %u failed)\n", forced ? "TEST" : "all slots full", (now_us() - heal_first_us) / 1000u,
					    heals, heals_failed);
				} else {
					heals_failed++;
					nvt_set_page(EVENT_BUF_ADDR);
					say("icetouch_heal: the rebuild FAILED (%u heals, %u failed)\n", heals, heals_failed);
				}
				heal_run = 0;
				heal_due = false;
				heal_idle_since = now_us();
			}
		}
		/*
		 * PEER1 3.4 icetouch_drain (sheng 0b165bd / huanmeng 22e2e6d method, adapted to this driver):
		 * a stale read is an edge-triggered read that brought nothing new while no finger is down --
		 * a handshake, or a report byte-identical to the previous one (rep.fresh / rep.kind above;
		 * sheng's chip has a peek counter, ours does not, and a stationary finger's reports must never
		 * count, hence the no-finger gate). At 8 in a row, drain one queued report. The 16+ back-off
		 * is in the wait below. A fresh report, a finger down, or the recovery path ends the run, as
		 * sheng's counter change does. Polling mode (no tirq, or iceirq's guards fell back) has no
		 * stale peeks to count: nothing here runs then, exactly as before.
		 */
		if (drain_on && due) {
			bool stale = tirq != NULL && !iceirq_polling(tirq) && edge && !any_down && !rep.down &&
			    (rep.kind == 1 || (rep.kind == 0 && !rep.fresh));

			if (stale) {
				stale_run++;
				stale_total++;
				if (stale_run == 8 && !stale_drained) {
					stale_drained = true;
					drains++;
					if (drains <= 8) {
						say("icetouch_drain: 8 stale edge reads with no finger down: draining one report (%u so far)\n",
						    drains);
					}
					if (!read_report(&rep)) {	/* the drain: a queued frame, read once */
						stale_run = 0;	/* recovery path: the run is over */
						stale_drained = false;
						stale_redozed = false;
					} else if (rep.kind == 0 && (rep.fresh || rep.down)) {
						stale_run = 0;
						stale_drained = false;
						stale_redozed = false;
					}
				}
			} else if ((rep.kind == 0 && (rep.fresh || rep.down)) || rep.kind == 2) {
				stale_run = 0;
				stale_drained = false;
				stale_redozed = false;
			}
		}
		/*
		 * icetouch_rebase (w8-gains, G8 of survey/GAINS-DEEP-SCAN-2026-11-19.md): the idea read out of
		 * ShengNovatekTouch@a88c26d1 - a reference that only follows the panel while nothing touches it. Our
		 * NT36536 keeps its own baseline in its firmware and this driver reads processed reports, so the
		 * applicable part is the observation: after N idle seconds the chip's reset state (the byte the boot
		 * baseline wait checked, RESET_STATE_REK 0xa1) is read and said once; below it the wait is re-issued as
		 * at bring-up and the outcome said. Nothing else is written - the running-firmware re-reference
		 * command is UNVERIFIED for this chip (sheng probes its host commands on the NT36532), so this first
		 * logs the drift, and the watchdog/re-download recovery paths stay what they are.
		 */
		if (rebase_s != 0) {
			if (any_down) {
				idle_since = now;
			} else if (now - idle_since >= (uint64_t)rebase_s * 1000000u) {
				uint8_t state = 0;
				int looks = check_reset_state(RESET_STATE_REK, 1, &state);

				idle_since = now;
				seen.rebases++;
				if (looks >= 0) {
					say("icetouch_rebase: after %u s idle the baseline state is %#x: ready\n", rebase_s, state);
				} else {
					looks = check_reset_state(RESET_STATE_REK, 50, &state);
					say("icetouch_rebase: after %u s idle the state fell to %#x: %s after the wait (%u so far)\n",
					    rebase_s, state, looks >= 0 ? "ready again" : "still not ready", seen.rebases);
				}
			}
		}
		/*
		 * icetouch_doze (install6, the ShengNovatekTouch doze return): a touch controller that has left doze streams
		 * every scan for good and only the host can put it back - their thread sends the doze host command again
		 * once three seconds pass without a finger, and on their hardware the touch thread then has no CPU time.
		 * The ask is sent once per idle stretch (doze_asked stays set until a finger is seen, so the frames a wake
		 * announces before the finger's first one do not send the chip straight back); a new download resets it, a
		 * refusal is counted and (bit 4, T1-touch below) retried while the idle stretch holds. While the chip is asked
		 * into doze and nothing touches, the latch poll stretches
		 * to 100 ms: the edge latch keeps any arriving touch, and the 200-ms idle read cadence above is unchanged,
		 * so the first touch is still caught as today.
		 */
		if (doze_s != 0) {
			if (any_down) {
				idle_since = now;
				doze_asked = false;
				doze_retry_k = 0;	/* T1-touch: a touch cancels the pending retries */
			} else if (doze_retry_k != 0) {
				/*
				 * T1-touch (sheng #164, TouchDoze.h touch_doze_result, BSD-2-Clause-Patent, method;
				 * written fresh here): a refused ask is asked again through nvt_custom_cmd at
				 * +50/+200/+1000 ms (doze_retry_ms[k - 1]) while the idle stretch that started it
				 * still holds. A finger down -- looked for on the slots again, past this turn's
				 * read -- or an idle stretch that no longer holds cancels what is left.
				 */
				bool touching = false;

				for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
					touching |= down[i];
				}
				if (touching || now - idle_since < (uint64_t)doze_s * 1000000u) {
					doze_retry_k = 0;
				} else if (now >= doze_retry_at) {
					uint32_t k = doze_retry_k;

					if (k == 1) {
						doze_retried++;
						if (doze_retry_lines < 16) {
							doze_retry_lines++;
							say("doze retry %u after %u ms\n", k, doze_retry_ms[k - 1]);
						}
					}
					if (nvt_custom_cmd(0x01, 0x02) == 0) {
						doze_retry_k = 0;
						say("icetouch_doze: after %llu s idle the chip is asked back into doze (request %u, retry %u)\n",
						    (now - idle_since) / 1000000u, doze_reqs, k);
					} else if (k < 3) {
						doze_retry_k = k + 1;
						doze_retry_at = doze_refused_at + (uint64_t)doze_retry_ms[k] * 1000u;
					} else {
						doze_retry_k = 0;
						doze_left++;
					}
				} else {
					doze_wakes++;
				}
			} else if (!doze_asked && now - idle_since >= (uint64_t)doze_s * 1000000u) {
				doze_asked = true;
				doze_reqs++;
				if (nvt_custom_cmd(0x01, 0x02) == 0) {
					say("icetouch_doze: after %llu s idle the chip is asked back into doze (request %u)\n",
					    (now - idle_since) / 1000000u, doze_reqs);
				} else {
					doze_refused++;
					doze_refused_at = now_us();
					say("icetouch_doze: request %u was not taken (touch continues; the chip may not know doze)\n",
					    doze_reqs);
					if (doze_retry_on) {
						doze_retry_k = 1;
						doze_retry_at = doze_refused_at + (uint64_t)doze_retry_ms[0] * 1000u;
					}
				}
			} else if (doze_asked) {
				doze_wakes++;
			}
		}
		if (mach_absolute_time() >= next_status) {
			clock_interval_to_deadline(30, NSEC_PER_SEC, &next_status);
			icequiet_stat(say, "so far %u reads, %u reports, %u edges, %u handshakes, %u watchdog resets, %u bad positions, "
			    "%u posted, %u pointer, %u digitizer frames%s; last chip %u, %u -> display %u, %u\n", seen.reads, seen.reports,
			    seen.edges, seen.handshakes, seen.wdt, seen.bad, seen.posted, seen.pointer, seen.frames,
			    rebase_s ? ", %u rebase looks" : "", rebase_s ? seen.rebases : 0, seen.lx, seen.ly,
			    seen.dx, seen.dy);
			if (seen.reads != 0) {	/* S12-015: the same line with the word off is the A/B baseline (all reads 61 bytes) */
				icequiet_stat(say, "short: %s, %u short reads, %u tail reads, %u checks, %u misses; mean read %llu us over %u reads\n",
				    short_on ? "on" : "off", seen.shorts, seen.tails, seen.tailchk, seen.tailmiss, seen.rd_us / seen.reads,
				    seen.reads);
			}
			if (spirx_reads != 0) {	/* INST18WA U1: the same line with the word off is the A/B baseline */
				icequiet_stat(say, "icetouch_spirx: %d ctp_reads %llu rx_bytes %llu mean_ctp_read_us %llu\n", spirx_word,
				    spirx_reads, spirx_bytes, spirx_us / spirx_reads);
			}
			if (pen_on) {	/* S18-PEN: the self-test counters (also kern.icepen) */
				icequiet_stat(say, "pen: %u blocks, %u samples, %u tip downs, %u lifts, %u id blocks, %u unknown, %u bad sums "
				    "(%u good), %u out of range, %u fingers dropped by palm, %u to HID; in %u, tip %u, last chip %u, %u pressure %u "
				    "(max %u); scan %u ok %u failed\n", pen.blocks, pen.samples, pen.tips, pen.releases, pen.idblocks,
				    pen.unknown, pen.badsum, pen.goodsum, pen.range, pen.palmed, pen.hidsent, pen.in, pen.tip, pen.x, pen.y,
				    pen.pressure, pen.pmax, pen.scan_ok, pen.scan_fail);
			}
			if (heal_on) {	/* INST18W12 K08 */
				icequiet_stat(say, "icetouch_heal: %u heals, %u failed, %u abnormal reports in the current run\n", heals,
				    heals_failed, heal_run);
			}
			if (rl_mode) {	/* S12-017 */
				icequiet_stat(say, "icetouchrl: %u display wakes seen, %u checks, %u broken, %u recovered, %u failed\n", rl_seen,
				    rl_checks, rl_bad, rl_recov, rl_failed);
			}
			if (doze_s) {
				if (doze_retry_on) {
					icequiet_stat(say, "doze: %u requests, %u refused, %llu wakes after the last, idle %llu s, retried %u, "
					    "left awake %u\n", doze_reqs, doze_refused, doze_wakes, (now - idle_since) / 1000000u, doze_retried,
					    doze_left);
				} else {
					icequiet_stat(say, "doze: %u requests, %u refused, %llu wakes after the last, idle %llu s\n", doze_reqs,
					    doze_refused, doze_wakes, (now - idle_since) / 1000000u);
				}
			}
			if (tirq != NULL) {
				icequiet_stat(say, "irq: %u waits, %u ended by a frame-ready edge, %u by the backstop; mode %s\n", irq_waits, irq_edges,
				    irq_backstops, iceirq_polling(tirq) ? "poll (the latch poll as before)" : "irq");
			}
			if (drain_on) {	/* PEER1 3.4 */
				icequiet_stat(say, "drain: %u stale edge reads, %u drains, %u back-offs, run %u\n", stale_total,
				    drains, backoffs, stale_run);
			}
		}
		if (tirq != NULL && !iceirq_polling(tirq)) {
			/*
			 * PEER1 3.4 (above): 16+ stale in a row with no finger down: mask the pin across one
			 * re-doze ask (once per run, after icetouch_doze's idle or 3 s without one -- sheng's
			 * dozeAfter; on our firmware the ask has historically been refused, counted and said,
			 * and touch continues) and a 16 ms (32+ stale: 32 ms) sleep, then unmask. IRQ mode is
			 * kept: iceirq's own storm/miss guards still own the fallback to polling. An edge
			 * latched during the masked sleep is the next turn's at once (the latch check at the
			 * turn's start), which is sheng's post-unmask header peek in this driver's terms; a
			 * real touch still lands within the back-off.
			 */
			if (drain_on && stale_run >= 16 && !any_down) {
				iceirq_mask(tirq);
				if (!stale_redozed) {
					uint64_t need = (uint64_t)(doze_s ? doze_s : 3) * 1000000u;

					stale_redozed = true;
					if (now - contact_at >= need) {
						int rc = nvt_custom_cmd(0x01, 0x02);

						if (backoffs < 8) {
							say("icetouch_drain: %u stale edge reads: pin masked, chip asked back into doze (%s)\n",
							    stale_run, rc == 0 ? "taken" : "not taken");
						}
					}
				}
				sleep_ms(stale_run >= 32 ? 32 : 16);
				backoffs++;
				iceirq_tlmm_ack(tirq);
				iceirq_unmask(tirq);
			} else if (!iceirq_tlmm_latched(tirq)) {
				/*
				 * BTT1: acknowledged at the turn's start, read, now looked at again: an edge that came during the read is the
				 * next turn's at once; else the pin unmasked (enable on) and the thread asleep until the next edge or the
				 * backstop: 25 ms while a finger is down (now, after this turn's report), 1000 ms idle.
				 */
				uint32_t ms = irq_ms;

				for (unsigned i = 0; i <= TOUCH_MAX_FINGER_NUM; i++) {
					ms = down[i] ? 25 : ms;
				}
				ms = pen_on && pen.in ? 25 : ms;	/* S18-PEN */
				if (rl_at != 0) {	/* S12-017: wake for the recovery check, not past it */
					uint64_t t = now_us();
					uint32_t remain = rl_at > t ? (uint32_t)((rl_at - t) / 1000u) + 1 : 1;

					if (remain < ms) {
						ms = remain;
					}
				}
				if (doze_retry_k != 0) {	/* T1-touch: the idle backstop wakes for the next retry */
					uint64_t t = now_us();
					uint32_t remain = doze_retry_at > t ? (uint32_t)((doze_retry_at - t) / 1000u) : 0;

					if (remain == 0) {
						remain = 1;
					}
					if (remain < ms) {
						ms = remain;
					}
				}
				irq_waits++;
				iceirq_unmask(tirq);
				if (iceirq_wait(tirq, ms, ms / 8)) {
					irq_edges++;
				} else {
					irq_backstops++;
					iceirq_note_pending(tirq, iceirq_tlmm_latched(tirq));
				}
			}
		} else {
			uint32_t us = doze_asked && !any_down ? 100000u : poll_us;

			if (doze_retry_k != 0) {	/* T1-touch: wake for the next retry, not past it */
				uint64_t t = now_us();
				uint64_t remain = doze_retry_at > t ? doze_retry_at - t : 0;

				if (remain == 0) {
					us = poll_us;
				} else if (remain < us) {
					us = (uint32_t)remain;
				}
			}
			delay_for_interval(us, NSEC_PER_USEC);
		}
	}
}

void
hakios_iceland_touch_init(void)
{
	uint32_t stage = 0;
	thread_t thread;

	if (!PE_parse_boot_argn("icetouch", &stage, sizeof(stage)) || stage == 0) {
		return;
	}
	if (stage > 3) {
		stage = 3;
	}
	if (kernel_thread_start(icetouch_thread, (void *)(uintptr_t)stage, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
}

/*
 * FPAC (06 Dec): kern.icetouchlat, the touch-to-display latency counter's line (osfmk/arm64/hakios_touchlat.c; built in,
 * icetouchlat=0 turns the counter off). Read only, by name.
 */
extern int hakios_tl_text(char *buf, int size);

static int
sysctl_icetouchlat SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[320];
	const int n = hakios_tl_text(text, (int)sizeof(text));

	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icetouchlat, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_icetouchlat, "A", "");

/*
 * S18-PEN: kern.icepen, the stylus counters as one line (read only, by name): the RAM test's self-test counter. "off" without
 * icepen=1 and icetouch_dig=1. blocks = pen blocks read, samples = decoded pen samples, hid = samples handed to the stylus
 * device, tips = tip downs, pmax = the largest pressure seen (0..16384).
 */
static int
sysctl_icepen SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	char text[256];
	int n;

	if (!pen_on) {
		n = snprintf(text, sizeof(text), "off");
	} else {
		n = snprintf(text, sizeof(text), "on blocks=%u samples=%u hid=%u tips=%u lifts=%u pmax=%u in=%u tip=%u x=%u y=%u "
		    "pressure=%u badsum=%u goodsum=%u id=%u unk=%u range=%u palmed=%u scan_ok=%u scan_fail=%u",
		    pen.blocks, pen.samples, pen.hidsent, pen.tips, pen.releases, pen.pmax, pen.in ? 1u : 0u, pen.tip ? 1u : 0u,
		    pen.x, pen.y, pen.pressure, pen.badsum, pen.goodsum, pen.idblocks, pen.unknown, pen.range, pen.palmed,
		    pen.scan_ok, pen.scan_fail);
	}
	if (n < 0) {
		n = 0;
	} else if ((size_t)n >= sizeof(text)) {
		n = (int)sizeof(text) - 1;
	}
	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icepen, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_icepen, "A", "");

/*
 * FPAC (06 Dec): icewsmt=1 (osfmk/arm64/hakios_wsmt.c), a RAM-boot probe: kern.icewsmt_go=<1..10> runs the render server's
 * main-thread sampler for that many seconds (the call returns when the run is over; ENOTSUP without the word),
 * kern.icewsmt reads the last run's text. By name only.
 */
extern int hakios_wsmt_go(int seconds);
extern int hakios_wsmt_text(const char **text);

static int
sysctl_icewsmt_go SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	int value = 0, error, changed = 0;

	error = sysctl_io_number(req, value, sizeof(value), &value, &changed);
	if (error || !changed) {
		return error;
	}
	switch (hakios_wsmt_go(value)) {
	case 0:
		return 0;
	case 1:
		return ENOTSUP;
	case 2:
		return EINVAL;
	default:
		return EBUSY;
	}
}

SYSCTL_PROC(_kern, OID_AUTO, icewsmt_go, CTLTYPE_INT | CTLFLAG_RW | CTLFLAG_LOCKED | CTLFLAG_ANYBODY, NULL, 0,
    sysctl_icewsmt_go, "I", "");

static int
sysctl_icewsmt SYSCTL_HANDLER_ARGS
{
#pragma unused(oidp, arg1, arg2)
	const char *text = "";
	const int n = hakios_wsmt_text(&text);

	if (n <= 0) {
		return SYSCTL_OUT(req, "", 1);
	}
	return SYSCTL_OUT(req, text, (size_t)n + 1);
}

SYSCTL_PROC(_kern, OID_AUTO, icewsmt, CTLTYPE_STRING | CTLFLAG_RD | CTLFLAG_LOCKED, NULL, 0,
    sysctl_icewsmt, "A", "");
